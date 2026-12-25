#include "semantic/semantic_service.h"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>

#include "common/fs_util.h"
#include "common/json_util.h"
#include "common/project_scope.h"
#include "semantic/cpp_semantic_adapter.h"
#include "semantic/csharp_semantic_adapter.h"
#include "semantic/gdscript_semantic_adapter.h"
#include "semantic/java_semantic_adapter.h"
#include "semantic/jsts_semantic_adapter.h"
#include "semantic/python_semantic_adapter.h"
#include "semantic/rust_semantic_adapter.h"
#include "vfs/readonly_vfs.h"

namespace codereader::semantic {

namespace {

using Clock = std::chrono::steady_clock;

bool IsCancelled(const bridge::CancelToken& token) {
    return token && token->load(std::memory_order_relaxed);
}

bool IsIndexableLanguage(LanguageId lang) {
    return lang == LanguageId::GDSCRIPT || lang == LanguageId::CSHARP ||
           lang == LanguageId::CPP || lang == LanguageId::C_LANG ||
           lang == LanguageId::JAVA || lang == LanguageId::PYTHON ||
           lang == LanguageId::RUST || lang == LanguageId::JAVASCRIPT ||
           lang == LanguageId::TYPESCRIPT;
}

bool IsPendingMilestoneLanguage(LanguageId /*lang*/) {
    return false;
}

std::string ComputeCompileCommandsFingerprint(const std::string& root_path) {
    std::string full_path;
    std::string clean_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, "compile_commands.json", full_path, clean_rel)) {
        return "none";
    }
    struct stat st {};
    if (::lstat(full_path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        return "none";
    }
    int64_t mtime_ns = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000LL +
                       static_cast<int64_t>(st.st_mtim.tv_nsec);
    return std::to_string(static_cast<uint64_t>(st.st_size)) + ":" + std::to_string(mtime_ns);
}

std::string ComputeGodotConfigFingerprint(const std::string& root_path, std::string& out_content) {
    out_content.clear();
    std::string full_path;
    std::string clean_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, "project.godot", full_path, clean_rel)) {
        return "none";
    }
    auto dec = common::ReadSourceFileForSemanticReadOnly(full_path, 2ULL * 1024ULL * 1024ULL);
    if (!dec.ok) return "none";
    out_content = std::move(dec.utf8_normalized);
    return std::to_string(dec.file_size_bytes) + ":" + std::to_string(dec.mtime_ns);
}

void EmitSemanticProgress(
    const bridge::ProgressCallback& cb,
    const std::string& task_id,
    uint64_t files_done,
    uint64_t files_total,
    const std::string& current_file) {
    if (!cb) return;
    bridge::ProgressEvent ev;
    ev.task_id = task_id;
    ev.phase = "SEMANTIC_INDEX";
    ev.files_done = files_done;
    ev.files_total = files_total;
    ev.current_file = current_file;
    cb(ev);
}

std::unique_ptr<ILanguageSemanticAdapter> MakeAdapter(
    LanguageId lang,
    const std::string& root_path = "",
    const std::string& files_dir = "") {
    std::unique_ptr<ILanguageSemanticAdapter> adapter;
    if (lang == LanguageId::GDSCRIPT) adapter = std::make_unique<GdscriptSemanticAdapter>();
    else if (lang == LanguageId::CSHARP) adapter = std::make_unique<CSharpSemanticAdapter>();
    else if (lang == LanguageId::CPP || lang == LanguageId::C_LANG) {
        adapter = std::make_unique<CppSemanticAdapter>(lang);
    } else if (lang == LanguageId::JAVA) {
        adapter = std::make_unique<JavaSemanticAdapter>();
    } else if (lang == LanguageId::PYTHON) {
        adapter = std::make_unique<PythonSemanticAdapter>();
    } else if (lang == LanguageId::RUST) {
        adapter = std::make_unique<RustSemanticAdapter>();
    } else if (lang == LanguageId::JAVASCRIPT || lang == LanguageId::TYPESCRIPT) {
        adapter = std::make_unique<JsTsSemanticAdapter>(lang);
    }
    if (adapter && (!root_path.empty() || !files_dir.empty())) {
        adapter->SetProjectContext(root_path, files_dir);
    }
    return adapter;
}

} // namespace

std::string SemanticIndexResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"cancelled\":" << (cancelled ? "true" : "false")
        << ",\"reusedCachedIndex\":" << (reused_cached_index ? "true" : "false")
        << ",\"indexedFiles\":" << indexed_files
        << ",\"totalFiles\":" << total_files
        << ",\"totalSymbols\":" << total_symbols
        << ",\"elapsedMs\":" << std::fixed << std::setprecision(2) << elapsed_ms;
    if (!error_message.empty()) {
        oss << ",\"errorMessage\":" << json::QuoteJsonString(error_message);
    }
    oss << "}";
    return oss.str();
}

std::string ProjectIndexStatus::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"projectId\":" << json::QuoteJsonString(project_id)
        << ",\"state\":" << json::QuoteJsonString(state)
        << ",\"percent\":" << percent
        << ",\"indexedFiles\":" << indexed_files
        << ",\"totalFiles\":" << total_files
        << ",\"totalSymbols\":" << total_symbols
        << "}";
    return oss.str();
}

SemanticService& SemanticService::Instance() {
    static SemanticService inst;
    return inst;
}

void SemanticService::UpdateLiveStatus(const std::string& project_id, const ProjectIndexStatus& st) {
    std::lock_guard<std::mutex> lk(status_mu_);
    live_statuses_[project_id] = st;
}

SemanticIndexResult SemanticService::StartProjectSemanticIndex(
    const std::string& task_id,
    const std::string& project_id,
    const std::string& root_path,
    const std::string& files_dir,
    bool force_rebuild,
    const bridge::CancelToken& cancel_token,
    const bridge::ProgressCallback& progress_cb) {
    auto t0 = Clock::now();
    SemanticIndexResult res;

    if (!fs::IsSafeSingleSegment(project_id) || files_dir.empty() || !fs::IsDirectoryNoFollow(root_path)) {
        res.error_message = "Invalid projectId, filesDir, or rootPath";
        return res;
    }

    ProjectIndexStatus live;
    live.project_id = project_id;
    live.state = "INDEXING";
    live.percent = 0;
    UpdateLiveStatus(project_id, live);

    // 1. Walk project files under REQ-SCOPE-01
    struct SourceItem {
        std::string full_path;
        std::string rel_path;
        uint64_t size_bytes = 0;
        int64_t mtime_ns = 0;
        LanguageId lang_id = LanguageId::UNKNOWN;
    };
    std::vector<SourceItem> current_files;

    bool walked = common::WalkScopedFiles(
        root_path, "", true, false, cancel_token,
        [&](const common::ScopedFileEntry& fe) -> bool {
            LanguageId lid = DetectLanguageId(fe.rel_path);
            if (IsIndexableLanguage(lid)) {
                current_files.push_back(SourceItem{fe.full_path, fe.rel_path, fe.size_bytes, fe.mtime_ns, lid});
            }
            return !IsCancelled(cancel_token);
        });

    if (!walked || IsCancelled(cancel_token)) {
        res.cancelled = true;
        live.state = "IDLE";
        live.percent = 0;
        UpdateLiveStatus(project_id, live);
        return res;
    }

    live.total_files = current_files.size();
    UpdateLiveStatus(project_id, live);

    // 2. Open SQLite writer
    auto writer = index::SqliteIndexStore::OpenWriter(files_dir, project_id, force_rebuild);
    if (!writer) {
        res.error_message = "Failed to open SQLite index database";
        live.state = "IDLE";
        UpdateLiveStatus(project_id, live);
        return res;
    }

    std::string godot_content;
    std::string godot_fp = ComputeGodotConfigFingerprint(root_path, godot_content);
    std::string compile_db_fp = ComputeCompileCommandsFingerprint(root_path);

    // 3. Check fingerprint match for cache reuse or incremental diff
    auto existing_files = writer->LoadAllFiles();
    std::unordered_map<std::string, FileRecord> existing_map;
    for (const auto& ef : existing_files) {
        existing_map[ef.rel_path] = ef;
    }

    std::unordered_set<std::string> current_rel_set;
    std::vector<const SourceItem*> changed_or_new;
    std::vector<const SourceItem*> unchanged;

    for (const auto& cf : current_files) {
        current_rel_set.insert(cf.rel_path);
        auto it = existing_map.find(cf.rel_path);
        if (it == existing_map.end() ||
            it->second.size_bytes != cf.size_bytes ||
            it->second.mtime_ns != cf.mtime_ns ||
            it->second.lang_id != cf.lang_id ||
            (it->second.index_stage != 2 && it->second.index_stage != 3)) {
            changed_or_new.push_back(&cf);
        } else {
            unchanged.push_back(&cf);
        }
    }

    std::vector<FileRecord> deleted_files;
    for (const auto& ef : existing_files) {
        if (current_rel_set.find(ef.rel_path) == current_rel_set.end()) {
            deleted_files.push_back(ef);
        }
    }

    bool godot_changed = (writer->GetMeta("godot_project_fp") != godot_fp);
    bool compile_db_changed = (writer->GetMeta("compile_db_fp") != compile_db_fp);
    std::string stored_root_path = writer->GetMeta("root_path");
    bool root_path_changed = (!stored_root_path.empty() && stored_root_path != root_path);
    if (root_path_changed) {
        // Guard against stale index DBs from another directory ever contaminating this project's symbol search.
        // Must reset() (not just Close()) to release SqliteIndexWriter's per-DB mutex before reopening.
        writer.reset();
        writer = index::SqliteIndexStore::OpenWriter(files_dir, project_id, true);
        if (!writer) {
            res.error_message = "Failed to reset SQLite index database for changed rootPath";
            live.state = "IDLE";
            UpdateLiveStatus(project_id, live);
            return res;
        }
        existing_files.clear();
        existing_map.clear();
        changed_or_new.clear();
        unchanged.clear();
        deleted_files.clear();
        for (const auto& cf : current_files) {
            changed_or_new.push_back(&cf);
        }
        force_rebuild = true;
    }
    bool index_was_complete = (!root_path_changed && writer->GetMeta("index_complete") == "1");

    if (!force_rebuild && index_was_complete && !godot_changed && !compile_db_changed &&
        changed_or_new.empty() && deleted_files.empty()) {
        if (stored_root_path.empty()) {
            writer->SetMeta("root_path", root_path);
        }
        uint64_t sym_cnt = writer->CountDeclarationSymbols();
        writer->Close();

        auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        res.ok = true;
        res.reused_cached_index = true;
        res.indexed_files = current_files.size();
        res.total_files = current_files.size();
        res.total_symbols = sym_cnt;
        res.elapsed_ms = elapsed;

        live.state = "READY";
        live.percent = 100;
        live.indexed_files = res.total_files;
        live.total_files = res.total_files;
        live.total_symbols = sym_cnt;
        live.stage_a_complete = true;
        UpdateLiveStatus(project_id, live);

        EmitSemanticProgress(progress_cb, task_id, res.total_files, res.total_files, "");
        return res;
    }

    // 4. Begin incremental / full update
    writer->SetMeta("index_complete", "0");
    writer->SetMeta("root_path", root_path);

    // Update [autoload] entries from project.godot & compile_commands.json fingerprint
    if (force_rebuild || godot_changed || compile_db_changed) {
        writer->BeginTransaction();
        if (force_rebuild || godot_changed) {
            writer->DeleteMetaByPrefix("gd_autoload::");
            auto autoloads = GdscriptSemanticAdapter::ParseProjectGodotAutoloads(godot_content);
            for (const auto& al : autoloads) {
                writer->SetMeta("gd_autoload::" + al.name, "gd::res://" + al.rel_path);
            }
            writer->SetMeta("godot_project_fp", godot_fp);
        }
        writer->SetMeta("compile_db_fp", compile_db_fp);
        writer->CommitTransaction();
    }
    if (compile_db_changed) {
        for (const auto& cf : current_files) {
            if (cf.lang_id == LanguageId::CPP || cf.lang_id == LanguageId::C_LANG) {
                bool already = false;
                for (const auto* item : changed_or_new) {
                    if (item->rel_path == cf.rel_path) {
                        already = true;
                        break;
                    }
                }
                if (!already) changed_or_new.push_back(&cf);
            }
        }
    }

    // Collect files needing Phase B (changed + reverse dependents)
    std::unordered_set<std::string> phase_b_set;
    if (!deleted_files.empty()) {
        writer->BeginTransaction();
        for (const auto& df : deleted_files) {
            auto deps = writer->FindReverseDependents(df.rel_path);
            for (const auto& d : deps) phase_b_set.insert(d);
            writer->DeleteFileById(df.file_id);
        }
        writer->CommitTransaction();
    }
    for (const auto* item : changed_or_new) {
        phase_b_set.insert(item->rel_path);
        auto deps = writer->FindReverseDependents(item->rel_path);
        for (const auto& d : deps) phase_b_set.insert(d);
    }

    // If godot_changed or any C#/GDScript declarations changed, also re-resolve unchanged files
    // whose types/usings might have shifted when files were added/modified
    if (force_rebuild || godot_changed || !changed_or_new.empty() || !deleted_files.empty()) {
        for (const auto& cf : current_files) {
            phase_b_set.insert(cf.rel_path);
        }
    }

    std::atomic<bool> dummy_cancel{false};
    const std::atomic<bool>& cancel_ref = cancel_token ? *cancel_token : dummy_cancel;

    std::unordered_map<std::string, int64_t> rel_to_file_id;
    for (const auto& ef : existing_files) {
        if (current_rel_set.count(ef.rel_path) > 0) {
            rel_to_file_id[ef.rel_path] = ef.file_id;
        }
    }

    // Cache decoded sources in memory during this run (for files <= 5MB) to avoid reading twice in Phase B
    std::unordered_map<std::string, common::DecodedSourceFile> decoded_cache;

    // Cache per-language adapters across this indexing run so CompileCommandsDb is loaded once
    std::unordered_map<uint8_t, std::unique_ptr<ILanguageSemanticAdapter>> adapter_pool;
    auto get_adapter = [&](LanguageId lid) -> ILanguageSemanticAdapter* {
        uint8_t k = static_cast<uint8_t>(lid);
        auto it = adapter_pool.find(k);
        if (it == adapter_pool.end()) {
            it = adapter_pool.emplace(k, MakeAdapter(lid, root_path, files_dir)).first;
        }
        return it->second.get();
    };

    // 5. Phase A: Extract declarations for changed/new files
    if (!changed_or_new.empty()) {
        writer->BeginTransaction();
        uint64_t done_a = 0;
        for (const auto* item : changed_or_new) {
            if (IsCancelled(cancel_token)) {
                writer->RollbackTransaction();
                writer->Close();
                res.cancelled = true;
                live.state = "IDLE";
                UpdateLiveStatus(project_id, live);
                return res;
            }
            auto dec = common::ReadSourceFileForSemanticReadOnly(item->full_path, 5ULL * 1024ULL * 1024ULL);
            int64_t fid = 0;
            if (!dec.ok || dec.oversize_for_tier1 || dec.is_binary || dec.has_encoding_warning) {
                writer->UpsertFile(item->rel_path, item->size_bytes, item->mtime_ns, item->lang_id, 3,
                                   dec.has_encoding_warning ? 1 : 0, fid);
                rel_to_file_id[item->rel_path] = fid;
                phase_b_set.erase(item->rel_path);
            } else {
                writer->UpsertFile(item->rel_path, item->size_bytes, item->mtime_ns, item->lang_id, 0, 0, fid);
                rel_to_file_id[item->rel_path] = fid;
                FileIndexBatch batch;
                auto* adapter = get_adapter(item->lang_id);
                if (adapter && adapter->ExtractFileDeclarations(fid, item->rel_path, dec.utf8_normalized, batch, cancel_ref)) {
                    writer->ReplaceFileStageAData(fid, batch);
                }
                decoded_cache[item->rel_path] = std::move(dec);
            }
            done_a++;
            live.percent = static_cast<uint32_t>((done_a * 50ULL) / std::max<uint64_t>(1, changed_or_new.size()));
            live.indexed_files = unchanged.size();
            UpdateLiveStatus(project_id, live);
            EmitSemanticProgress(progress_cb, task_id, done_a, current_files.size(), item->rel_path);
        }
        writer->CommitTransaction();
    }

    live.stage_a_complete = true;
    UpdateLiveStatus(project_id, live);

    // 6. Phase B: Resolve cross-file relations & references using ReadOnly WAL view
    std::string db_path;
    index::SqliteIndexStore::BuildSafeDbPath(files_dir, project_id, db_path);

    std::vector<const SourceItem*> phase_b_list;
    for (const auto& cf : current_files) {
        if (phase_b_set.count(cf.rel_path) > 0) {
            phase_b_list.push_back(&cf);
        }
    }

    if (!phase_b_list.empty()) {
        auto ro_view = index::SqliteIndexStore::OpenReadOnlyView(files_dir, project_id);
        if (ro_view) {
            writer->BeginTransaction();
            uint64_t done_b = 0;
            for (const auto* item : phase_b_list) {
                if (IsCancelled(cancel_token)) {
                    writer->RollbackTransaction();
                    writer->Close();
                    res.cancelled = true;
                    live.state = "IDLE";
                    UpdateLiveStatus(project_id, live);
                    return res;
                }
                int64_t fid = rel_to_file_id[item->rel_path];
                common::DecodedSourceFile dec_local;
                const common::DecodedSourceFile* dec_ptr = nullptr;
                auto cit = decoded_cache.find(item->rel_path);
                if (cit != decoded_cache.end()) {
                    dec_ptr = &cit->second;
                } else {
                    dec_local = common::ReadSourceFileForSemanticReadOnly(item->full_path, 5ULL * 1024ULL * 1024ULL);
                    if (dec_local.ok && !dec_local.oversize_for_tier1 && !dec_local.is_binary &&
                        !dec_local.has_encoding_warning) {
                        dec_ptr = &dec_local;
                    } else {
                        writer->UpdateFileStage(fid, 3, dec_local.has_encoding_warning ? 1 : 0);
                    }
                }

                if (dec_ptr) {
                    std::vector<ReferenceRecord> refs;
                    std::vector<TypeRelationRecord> stage_b_rels;
                    auto* adapter = get_adapter(item->lang_id);
                    if (adapter && adapter->ResolveFileReferences(
                                       fid, item->rel_path, dec_ptr->utf8_normalized, *ro_view,
                                       refs, stage_b_rels, cancel_ref)) {
                        writer->ReplaceFileStageBData(fid, refs, stage_b_rels);
                    }
                }
                done_b++;
                live.percent = 50U + static_cast<uint32_t>((done_b * 50ULL) / std::max<uint64_t>(1, phase_b_list.size()));
                live.indexed_files = unchanged.size() + done_b;
                UpdateLiveStatus(project_id, live);
                EmitSemanticProgress(progress_cb, task_id, done_b, phase_b_list.size(), item->rel_path);
            }
            writer->CommitTransaction();
        }
    }

    writer->SetMeta("index_complete", "1");
    uint64_t sym_cnt = writer->CountDeclarationSymbols();
    writer->Close();

    auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    res.ok = true;
    res.reused_cached_index = false;
    res.indexed_files = current_files.size();
    res.total_files = current_files.size();
    res.total_symbols = sym_cnt;
    res.elapsed_ms = elapsed;

    live.state = "READY";
    live.percent = 100;
    live.indexed_files = res.total_files;
    live.total_files = res.total_files;
    live.total_symbols = sym_cnt;
    live.stage_a_complete = true;
    UpdateLiveStatus(project_id, live);
    EmitSemanticProgress(progress_cb, task_id, res.total_files, res.total_files, "");

    return res;
}

SemanticIndexResult SemanticService::ReindexSingleModifiedFile(
    const std::string& project_id,
    const std::string& root_path,
    const std::string& rel_file_path,
    const std::string& files_dir) {
    auto t0 = Clock::now();
    SemanticIndexResult res;

    if (!fs::IsSafeSingleSegment(project_id) || files_dir.empty() || !fs::IsDirectoryNoFollow(root_path)) {
        res.error_message = "Invalid projectId, filesDir, or rootPath";
        return res;
    }

    std::string full_path;
    std::string clean_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, rel_file_path, full_path, clean_rel)) {
        res.error_message = "Unsafe or invalid relFilePath";
        return res;
    }

    auto writer = index::SqliteIndexStore::OpenWriter(files_dir, project_id, false);
    if (!writer) {
        res.error_message = "Failed to open SQLite index database";
        return res;
    }

    std::atomic<bool> no_cancel{false};
    if (clean_rel == "project.godot") {
        std::string godot_content;
        std::string fp = ComputeGodotConfigFingerprint(root_path, godot_content);
        writer->BeginTransaction();
        writer->DeleteMetaByPrefix("gd_autoload::");
        auto autoloads = GdscriptSemanticAdapter::ParseProjectGodotAutoloads(godot_content);
        for (const auto& al : autoloads) {
            writer->SetMeta("gd_autoload::" + al.name, "gd::res://" + al.rel_path);
        }
        writer->SetMeta("godot_project_fp", fp);
        writer->CommitTransaction();
        res.ok = true;
        res.total_files = writer->CountFiles();
        res.total_symbols = writer->CountDeclarationSymbols();
        res.elapsed_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        writer->Close();
        return res;
    }

    LanguageId lang = DetectLanguageId(clean_rel);
    if (!IsIndexableLanguage(lang)) {
        res.ok = true;
        res.total_files = writer->CountFiles();
        res.total_symbols = writer->CountDeclarationSymbols();
        res.elapsed_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        writer->Close();
        return res;
    }

    auto existing_files = writer->LoadAllFiles();
    std::unordered_map<std::string, FileRecord> rel_map;
    for (const auto& ef : existing_files) {
        rel_map[ef.rel_path] = ef;
    }

    auto dec = common::ReadSourceFileForSemanticReadOnly(full_path, 5ULL * 1024ULL * 1024ULL);
    std::vector<std::string> cascade_rels = writer->FindReverseDependents(clean_rel);

    writer->BeginTransaction();
    int64_t target_fid = 0;
    bool file_active = false;
    if (dec.not_found) {
        auto it = rel_map.find(clean_rel);
        if (it != rel_map.end()) {
            writer->DeleteFileById(it->second.file_id);
        }
    } else if (!dec.ok || dec.oversize_for_tier1 || dec.is_binary || dec.has_encoding_warning) {
        writer->UpsertFile(clean_rel, dec.file_size_bytes, dec.mtime_ns, lang, 3,
                           dec.has_encoding_warning ? 1 : 0, target_fid);
    } else {
        writer->UpsertFile(clean_rel, dec.file_size_bytes, dec.mtime_ns, lang, 0, 0, target_fid);
        FileIndexBatch batch;
        auto adapter = MakeAdapter(lang, root_path, files_dir);
        if (adapter && adapter->ExtractFileDeclarations(target_fid, clean_rel, dec.utf8_normalized, batch, no_cancel)) {
            writer->ReplaceFileStageAData(target_fid, batch);
            file_active = true;
        }
    }
    writer->CommitTransaction();

    // Re-run Phase B for the modified file + its reverse dependents (and same-language files if needed)
    std::vector<std::string> phase_b_targets;
    std::unordered_set<std::string> seen;
    if (file_active && seen.insert(clean_rel).second) {
        phase_b_targets.push_back(clean_rel);
    }
    for (const auto& dep : cascade_rels) {
        if (seen.insert(dep).second) phase_b_targets.push_back(dep);
    }

    if (!phase_b_targets.empty()) {
        auto ro_view = index::SqliteIndexStore::OpenReadOnlyView(files_dir, project_id);
        if (ro_view) {
            writer->BeginTransaction();
            for (const auto& rpath : phase_b_targets) {
                FileRecord fr;
                if (!ro_view->GetFileByRelPath(rpath, fr) || fr.index_stage == 3) continue;
                std::string fpath;
                std::string crel;
                if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, rpath, fpath, crel)) continue;
                auto fdec = (rpath == clean_rel && file_active)
                                ? dec
                                : common::ReadSourceFileForSemanticReadOnly(fpath, 5ULL * 1024ULL * 1024ULL);
                if (!fdec.ok || fdec.oversize_for_tier1 || fdec.is_binary || fdec.has_encoding_warning) continue;

                std::vector<ReferenceRecord> refs;
                std::vector<TypeRelationRecord> rels;
                auto adapter = MakeAdapter(fr.lang_id, root_path, files_dir);
                if (adapter && adapter->ResolveFileReferences(
                                   fr.file_id, rpath, fdec.utf8_normalized, *ro_view, refs, rels, no_cancel)) {
                    writer->ReplaceFileStageBData(fr.file_id, refs, rels);
                }
            }
            writer->CommitTransaction();
        }
    }

    writer->SetMeta("index_complete", "1");
    uint64_t f_cnt = writer->CountFiles();
    uint64_t sym_cnt = writer->CountDeclarationSymbols();
    writer->Close();

    ProjectIndexStatus live;
    live.project_id = project_id;
    live.state = "READY";
    live.percent = 100;
    live.indexed_files = f_cnt;
    live.total_files = f_cnt;
    live.total_symbols = sym_cnt;
    live.stage_a_complete = true;
    UpdateLiveStatus(project_id, live);

    res.ok = true;
    res.indexed_files = phase_b_targets.size();
    res.total_files = f_cnt;
    res.total_symbols = sym_cnt;
    res.elapsed_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    return res;
}

ProjectIndexStatus SemanticService::GetProjectIndexStatus(
    const std::string& project_id,
    const std::string& files_dir) const {
    {
        std::lock_guard<std::mutex> lk(status_mu_);
        auto it = live_statuses_.find(project_id);
        if (it != live_statuses_.end()) {
            return it->second;
        }
    }

    ProjectIndexStatus st;
    st.project_id = project_id;
    if (!fs::IsSafeSingleSegment(project_id) || files_dir.empty()) {
        st.ok = false;
        return st;
    }

    auto stats = index::SqliteIndexStore::ReadPersistedStats(files_dir, project_id);
    if (!stats.exists || !stats.schema_valid) {
        st.state = "IDLE";
        st.percent = 0;
        return st;
    }
    st.total_files = stats.total_files;
    st.indexed_files = stats.indexed_files;
    st.total_symbols = stats.total_symbols;
    if (stats.index_complete) {
        st.state = "READY";
        st.percent = 100;
        st.stage_a_complete = true;
    } else if (stats.total_files > 0) {
        st.state = "IDLE";
        st.percent = static_cast<uint32_t>((stats.indexed_files * 100ULL) / stats.total_files);
    }
    return st;
}

index::SymbolSearchResult SemanticService::SearchProjectSymbols(
    const std::string& project_id,
    const std::string& files_dir,
    const std::string& query,
    bool case_sensitive,
    uint32_t max_results) const {
    ProjectIndexStatus st = GetProjectIndexStatus(project_id, files_dir);
    bool ready = (st.state == "READY");
    return index::SqliteIndexStore::SearchSymbols(
        files_dir, project_id, query, case_sensitive, max_results, ready, st.percent);
}

SemanticNavResponse SemanticService::DispatchSemanticQuery(
    QueryMode mode,
    const std::string& project_id,
    const std::string& root_path,
    const std::string& files_dir,
    const std::string& rel_file_path,
    uint32_t line_1based,
    uint32_t char_col_0based) const {
    SemanticNavResponse resp;
    if (!fs::IsSafeSingleSegment(project_id) || files_dir.empty() || root_path.empty()) {
        resp.ok = false;
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "无效的项目或路径参数";
        return resp;
    }

    std::string full_path;
    std::string clean_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, rel_file_path, full_path, clean_rel)) {
        resp.ok = false;
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "非法文件路径";
        return resp;
    }

    LanguageId lang = DetectLanguageId(clean_rel);
    if (lang == LanguageId::JSON || lang == LanguageId::JSON5) {
        resp.status = SemanticStatus::NOT_APPLICABLE_DATA_FORMAT;
        resp.user_hint_message = "JSON / JSON5 数据格式不适用符号定义与引用导航";
        return resp;
    }
    if (IsPendingMilestoneLanguage(lang)) {
        resp.status = SemanticStatus::LANGUAGE_PENDING_MILESTONE;
        resp.user_hint_message = "该语言的跨文件 L3 语义分析将在后续里程碑（M5~M7）接入";
        return resp;
    }
    if (!IsIndexableLanguage(lang)) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "当前位置非可导航代码符号";
        return resp;
    }

    auto dec = common::ReadSourceFileForSemanticReadOnly(full_path, 5ULL * 1024ULL * 1024ULL);
    if (!dec.ok || dec.oversize_for_tier1 || dec.is_binary || dec.has_encoding_warning) {
        resp.status = SemanticStatus::FILE_IN_LITE_OR_ERROR_MODE;
        resp.user_hint_message = "当前文件处于 >5MB 大文件精简模式或存在非法编码，已跳过语义分析";
        return resp;
    }

    ProjectIndexStatus st = GetProjectIndexStatus(project_id, files_dir);
    auto ro_view = index::SqliteIndexStore::OpenReadOnlyView(files_dir, project_id);
    if (!ro_view || (st.state == "INDEXING" && !st.stage_a_complete)) {
        resp.status = SemanticStatus::INDEX_BUILDING_TRY_AGAIN;
        resp.user_hint_message = "跨文件语义索引尚在构建关键依赖表，请稍后重试";
        return resp;
    }

    auto adapter = MakeAdapter(lang, root_path, files_dir);
    if (!adapter) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        return resp;
    }

    switch (mode) {
        case QueryMode::DEFINITION:
            return adapter->QueryDefinition(clean_rel, dec.utf8_normalized, line_1based, char_col_0based, *ro_view);
        case QueryMode::IMPLEMENTATION:
            return adapter->QueryImplementation(clean_rel, dec.utf8_normalized, line_1based, char_col_0based, *ro_view);
        case QueryMode::REFERENCES:
            return adapter->QueryReferences(clean_rel, dec.utf8_normalized, line_1based, char_col_0based, *ro_view);
    }
    return resp;
}

SemanticNavResponse SemanticService::QuerySemanticDefinition(
    const std::string& project_id,
    const std::string& root_path,
    const std::string& files_dir,
    const std::string& rel_file_path,
    uint32_t line_1based,
    uint32_t char_col_0based) const {
    return DispatchSemanticQuery(
        QueryMode::DEFINITION, project_id, root_path, files_dir, rel_file_path, line_1based, char_col_0based);
}

SemanticNavResponse SemanticService::QuerySemanticImplementation(
    const std::string& project_id,
    const std::string& root_path,
    const std::string& files_dir,
    const std::string& rel_file_path,
    uint32_t line_1based,
    uint32_t char_col_0based) const {
    return DispatchSemanticQuery(
        QueryMode::IMPLEMENTATION, project_id, root_path, files_dir, rel_file_path, line_1based, char_col_0based);
}

SemanticNavResponse SemanticService::QuerySemanticReferences(
    const std::string& project_id,
    const std::string& root_path,
    const std::string& files_dir,
    const std::string& rel_file_path,
    uint32_t line_1based,
    uint32_t char_col_0based) const {
    return DispatchSemanticQuery(
        QueryMode::REFERENCES, project_id, root_path, files_dir, rel_file_path, line_1based, char_col_0based);
}

} // namespace codereader::semantic
