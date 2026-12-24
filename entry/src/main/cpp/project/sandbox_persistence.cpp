#include "project/sandbox_persistence.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>

#include "common/fs_util.h"
#include "common/json_util.h"

namespace codereader::project {

namespace {

bool StartsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool EndsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool ExtractProjectIdFromIndexFile(const std::string& file_name, std::string& out_project_id) {
    static const char* kSuffixes[] = {".db-wal", ".db-shm", ".db-journal", ".db"};
    for (const char* suf : kSuffixes) {
        std::string s(suf);
        if (EndsWith(file_name, s) && file_name.size() > s.size()) {
            out_project_id = file_name.substr(0, file_name.size() - s.size());
            return true;
        }
    }
    return false;
}

bool ExtractProjectIdFromSessionFile(const std::string& file_name, std::string& out_project_id) {
    const std::string suf = ".session.json";
    if (EndsWith(file_name, suf) && file_name.size() > suf.size()) {
        out_project_id = file_name.substr(0, file_name.size() - suf.size());
        return true;
    }
    return false;
}

bool RemoveIndexFilesForProject(const std::string& indexes_dir, const std::string& project_id) {
    if (!fs::IsDirectoryNoFollow(indexes_dir)) {
        return true;
    }
    bool ok = true;
    const std::string db_prefix = project_id + ".db";
    DIR* dir = ::opendir(indexes_dir.c_str());
    if (!dir) {
        return false;
    }
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        std::string fname(ent->d_name);
        if (fname == db_prefix ||
            fname == db_prefix + "-wal" ||
            fname == db_prefix + "-shm" ||
            fname == db_prefix + "-journal") {
            if (::unlink((indexes_dir + "/" + fname).c_str()) != 0) {
                ok = false;
            }
        }
    }
    ::closedir(dir);
    return ok;
}

} // namespace

std::string InitSandboxResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"cleanedStagingCount\":" << cleaned_staging_count
        << ",\"cleanedSingleFilesCount\":" << cleaned_single_files_count
        << "}";
    return oss.str();
}

std::string SandboxStorageStats::ToJson() const {
    std::ostringstream oss;
    oss << "{\"totalProjectsBytes\":" << total_projects_bytes
        << ",\"totalIndexesBytes\":" << total_indexes_bytes
        << ",\"sandboxProjects\":[";
    for (size_t i = 0; i < sandbox_projects.size(); ++i) {
        if (i > 0) oss << ',';
        const auto& p = sandbox_projects[i];
        oss << "{\"name\":" << json::QuoteJsonString(p.name)
            << ",\"path\":" << json::QuoteJsonString(p.path)
            << ",\"bytes\":" << p.bytes
            << "}";
    }
    oss << "],\"indexFiles\":[";
    for (size_t i = 0; i < index_files.size(); ++i) {
        if (i > 0) oss << ',';
        const auto& f = index_files[i];
        oss << "{\"projectId\":" << json::QuoteJsonString(f.project_id)
            << ",\"fileName\":" << json::QuoteJsonString(f.file_name)
            << ",\"bytes\":" << f.bytes
            << "}";
    }
    oss << "]}";
    return oss.str();
}

std::string ConflictCheckResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"exists\":" << (exists ? "true" : "false")
        << ",\"suggestedRename\":" << json::QuoteJsonString(suggested_rename)
        << "}";
    return oss.str();
}

InitSandboxResult SandboxPersistence::InitSandboxAndCleanOrphans(
    const std::string& files_dir,
    const std::string& cache_dir,
    const std::string& temp_dir) {
    InitSandboxResult res;
    if (files_dir.empty()) {
        return res;
    }

    const std::string state_dir = files_dir + "/state";
    const std::string sessions_dir = state_dir + "/sessions";
    const std::string projects_dir = files_dir + "/projects";
    const std::string indexes_dir = files_dir + "/indexes";

    bool dirs_ok = fs::MkdirRecursive(sessions_dir) &&
                   fs::MkdirRecursive(projects_dir) &&
                   fs::MkdirRecursive(indexes_dir);
    if (!cache_dir.empty()) {
        const std::string clang_tmp = cache_dir + "/engine_tmp/clang_tmpdir";
        dirs_ok = dirs_ok && fs::MkdirRecursive(clang_tmp);
        // AT-NFR-01: isolate libclang crash recovery & temp files strictly inside app cacheDir
        ::setenv("LIBCLANG_DISABLE_CRASH_RECOVERY", "1", 1);
        ::setenv("TMPDIR", clang_tmp.c_str(), 1);
    }
    if (!temp_dir.empty()) {
        dirs_ok = dirs_ok && fs::MkdirRecursive(temp_dir + "/single_files");
    }
    if (!dirs_ok) {
        return res;
    }

    // Clean orphaned .staging_* and .old_bak_* directories in <filesDir>/projects/
    if (DIR* pdir = ::opendir(projects_dir.c_str())) {
        struct dirent* ent = nullptr;
        while ((ent = ::readdir(pdir)) != nullptr) {
            if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            std::string name(ent->d_name);
            if (StartsWith(name, ".staging_")) {
                if (fs::RemoveAllRecursive(projects_dir + "/" + name)) {
                    res.cleaned_staging_count++;
                }
            } else if (StartsWith(name, ".old_bak_") || StartsWith(name, ".old_")) {
                fs::RemoveAllRecursive(projects_dir + "/" + name);
            }
        }
        ::closedir(pdir);
    }

    // Clean all remnants under <tempDir>/single_files/*
    if (!temp_dir.empty()) {
        const std::string single_dir = temp_dir + "/single_files";
        if (DIR* sdir = ::opendir(single_dir.c_str())) {
            struct dirent* ent = nullptr;
            while ((ent = ::readdir(sdir)) != nullptr) {
                if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
                    continue;
                }
                if (fs::RemoveAllRecursive(single_dir + "/" + ent->d_name)) {
                    res.cleaned_single_files_count++;
                }
            }
            ::closedir(sdir);
        }
    }

    res.ok = true;
    return res;
}

SandboxStorageStats SandboxPersistence::GetSandboxStorageStats(const std::string& files_dir) {
    SandboxStorageStats stats;
    if (files_dir.empty()) {
        return stats;
    }

    const std::string projects_dir = files_dir + "/projects";
    if (DIR* pdir = ::opendir(projects_dir.c_str())) {
        struct dirent* ent = nullptr;
        while ((ent = ::readdir(pdir)) != nullptr) {
            if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            std::string name(ent->d_name);
            if (StartsWith(name, ".staging_") || StartsWith(name, ".old_bak_") || StartsWith(name, ".old_")) {
                continue;
            }
            std::string full_path = projects_dir + "/" + name;
            uint64_t bytes = fs::ComputeDirSizeBytes(full_path);
            stats.total_projects_bytes += bytes;
            stats.sandbox_projects.push_back({name, full_path, bytes});
        }
        ::closedir(pdir);
    }

    const std::string indexes_dir = files_dir + "/indexes";
    if (DIR* idir = ::opendir(indexes_dir.c_str())) {
        struct dirent* ent = nullptr;
        while ((ent = ::readdir(idir)) != nullptr) {
            if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            std::string fname(ent->d_name);
            std::string full_path = indexes_dir + "/" + fname;
            struct stat st {};
            if (::lstat(full_path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
                continue;
            }
            uint64_t bytes = st.st_size > 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
            std::string pid;
            if (!ExtractProjectIdFromIndexFile(fname, pid)) {
                pid = fname;
            }
            stats.total_indexes_bytes += bytes;
            stats.index_files.push_back({pid, fname, bytes});
        }
        ::closedir(idir);
    }

    std::sort(stats.sandbox_projects.begin(), stats.sandbox_projects.end(),
              [](const SandboxProjectStatsItem& a, const SandboxProjectStatsItem& b) {
                  return a.name < b.name;
              });
    std::sort(stats.index_files.begin(), stats.index_files.end(),
              [](const IndexFileStatsItem& a, const IndexFileStatsItem& b) {
                  return a.file_name < b.file_name;
              });

    return stats;
}

bool SandboxPersistence::DeleteSandboxProjectCopy(
    const std::string& files_dir,
    const std::string& project_folder_name,
    const std::string& project_id) {
    if (files_dir.empty() || !fs::IsSafeSingleSegment(project_folder_name)) {
        return false;
    }
    const std::string project_path = files_dir + "/projects/" + project_folder_name;
    bool ok = fs::RemoveAllRecursive(project_path);

    if (!project_id.empty()) {
        if (!fs::IsSafeSingleSegment(project_id)) {
            return false;
        }
        if (!RemoveIndexFilesForProject(files_dir + "/indexes", project_id)) {
            ok = false;
        }
        const std::string session_path = files_dir + "/state/sessions/" + project_id + ".session.json";
        if (fs::PathExists(session_path) && ::unlink(session_path.c_str()) != 0) {
            ok = false;
        }
    }
    return ok;
}

bool SandboxPersistence::ClearProjectIndexCache(
    const std::string& files_dir,
    const std::string& project_id) {
    if (files_dir.empty() || !fs::IsSafeSingleSegment(project_id)) {
        return false;
    }
    return RemoveIndexFilesForProject(files_dir + "/indexes", project_id);
}

int64_t SandboxPersistence::ClearAllOrphanCaches(
    const std::string& files_dir,
    const std::string& active_project_ids_json) {
    if (files_dir.empty()) {
        return 0;
    }
    std::vector<std::string> id_list;
    if (!json::ParseJsonStringArray(active_project_ids_json, id_list)) {
        return 0;
    }
    std::unordered_set<std::string> active_ids(id_list.begin(), id_list.end());
    int64_t removed_count = 0;

    const std::string indexes_dir = files_dir + "/indexes";
    if (DIR* idir = ::opendir(indexes_dir.c_str())) {
        struct dirent* ent = nullptr;
        while ((ent = ::readdir(idir)) != nullptr) {
            if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            std::string fname(ent->d_name);
            std::string pid;
            if (ExtractProjectIdFromIndexFile(fname, pid) && active_ids.find(pid) == active_ids.end()) {
                if (::unlink((indexes_dir + "/" + fname).c_str()) == 0) {
                    removed_count++;
                }
            }
        }
        ::closedir(idir);
    }

    const std::string sessions_dir = files_dir + "/state/sessions";
    if (DIR* sdir = ::opendir(sessions_dir.c_str())) {
        struct dirent* ent = nullptr;
        while ((ent = ::readdir(sdir)) != nullptr) {
            if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            std::string fname(ent->d_name);
            std::string pid;
            if (ExtractProjectIdFromSessionFile(fname, pid) && active_ids.find(pid) == active_ids.end()) {
                if (::unlink((sessions_dir + "/" + fname).c_str()) == 0) {
                    removed_count++;
                }
            }
        }
        ::closedir(sdir);
    }

    return removed_count;
}

ConflictCheckResult SandboxPersistence::CheckSandboxProjectConflict(
    const std::string& files_dir,
    const std::string& base_project_name) {
    ConflictCheckResult res;
    std::string safe_base = fs::IsSafeSingleSegment(base_project_name)
                                ? base_project_name
                                : fs::SanitizeTokenForFilename(base_project_name);
    const std::string projects_dir = files_dir + "/projects";
    res.exists = !files_dir.empty() && fs::PathExists(projects_dir + "/" + safe_base);

    for (uint32_t suffix = 2; suffix < 100000; ++suffix) {
        std::string candidate = safe_base + " (" + std::to_string(suffix) + ")";
        if (files_dir.empty() || !fs::PathExists(projects_dir + "/" + candidate)) {
            res.suggested_rename = candidate;
            break;
        }
    }
    return res;
}

std::string SandboxPersistence::LoadProjectsRegistry(const std::string& files_dir) {
    if (files_dir.empty()) return "";
    std::string content;
    if (!fs::ReadFileStringReadOnly(files_dir + "/state/projects_registry.json", content)) {
        return "";
    }
    return content;
}

bool SandboxPersistence::SaveProjectsRegistry(const std::string& files_dir, const std::string& registry_json) {
    if (files_dir.empty()) return false;
    return fs::AtomicWriteFile(files_dir + "/state/projects_registry.json", registry_json);
}

std::string SandboxPersistence::LoadProjectSession(const std::string& files_dir, const std::string& project_id) {
    if (files_dir.empty() || !fs::IsSafeSingleSegment(project_id)) {
        return "";
    }
    std::string content;
    if (!fs::ReadFileStringReadOnly(files_dir + "/state/sessions/" + project_id + ".session.json", content)) {
        return "";
    }
    return content;
}

bool SandboxPersistence::SaveProjectSession(
    const std::string& files_dir,
    const std::string& project_id,
    const std::string& session_json) {
    if (files_dir.empty() || !fs::IsSafeSingleSegment(project_id)) {
        return false;
    }
    return fs::AtomicWriteFile(files_dir + "/state/sessions/" + project_id + ".session.json", session_json);
}

} // namespace codereader::project
