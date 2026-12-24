#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <future>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>

#include "bridge/task_scheduler.h"
#include "common/fs_util.h"
#include "common/json_util.h"
#include "mz.h"
#include "project/sandbox_persistence.h"
#include "text/preview_decoder.h"
#include "vfs/readonly_vfs.h"
#include "vfs/sandbox_importer.h"

namespace {

using codereader::bridge::CancelToken;
using codereader::bridge::ProgressEvent;
using codereader::bridge::TaskScheduler;
using codereader::project::SandboxPersistence;
using codereader::text::PreviewDecoder;
using codereader::text::PreviewEncoding;
using codereader::text::PreviewTier;
using codereader::vfs::ImportErrorCode;
using codereader::vfs::ReadOnlyVfs;
using codereader::vfs::SandboxImporter;

struct TestRunner {
    int passed = 0;
    int failed = 0;

    void Check(bool cond, const std::string& name, const std::string& detail = "") {
        if (cond) {
            passed++;
            std::cout << "[PASS] " << name << "\n";
        } else {
            failed++;
            std::cerr << "[FAIL] " << name;
            if (!detail.empty()) {
                std::cerr << " -> " << detail;
            }
            std::cerr << "\n";
        }
    }
};

bool WriteBytes(const std::string& path, const void* data, size_t len) {
    size_t slash = path.find_last_of('/');
    if (slash != std::string::npos) {
        codereader::fs::MkdirRecursive(path.substr(0, slash));
    }
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t off = 0;
    while (off < len) {
        ssize_t nw = ::write(fd, static_cast<const uint8_t*>(data) + off, len - off);
        if (nw <= 0) {
            ::close(fd);
            return false;
        }
        off += static_cast<size_t>(nw);
    }
    ::close(fd);
    return true;
}

bool WriteText(const std::string& path, const std::string& s) {
    return WriteBytes(path, s.data(), s.size());
}

std::string ReadText(const std::string& path) {
    std::string out;
    codereader::fs::ReadFileStringReadOnly(path, out);
    return out;
}

void WriteLe16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void WriteLe32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

struct RawZipEntry {
    std::string filename;
    std::string payload;
    uint16_t flags = 0;
    uint16_t method = 0; // 0=STORE, 8=DEFLATE, 99=AES
    uint32_t external_fa = 0;
    uint16_t version_madeby = (3 << 8) | 20;
    bool corrupt_crc = false;
};

bool CreateZipArchive(const std::string& path, const std::vector<RawZipEntry>& entries) {
    std::vector<uint8_t> out;
    struct CdRec {
        RawZipEntry e;
        uint32_t crc;
        std::vector<uint8_t> comp;
        uint32_t offset;
    };
    std::vector<CdRec> cds;

    for (const auto& e : entries) {
        CdRec rec;
        rec.e = e;
        rec.offset = static_cast<uint32_t>(out.size());
        rec.crc = static_cast<uint32_t>(::crc32(
            0L, reinterpret_cast<const Bytef*>(e.payload.data()), static_cast<uInt>(e.payload.size())));
        if (e.corrupt_crc) {
            rec.crc ^= 0xCAFEBABEU;
        }
        if (e.method == 8) {
            z_stream zs {};
            deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
            rec.comp.resize(deflateBound(&zs, static_cast<uLong>(e.payload.size())) + 64);
            zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(e.payload.data()));
            zs.avail_in = static_cast<uInt>(e.payload.size());
            zs.next_out = rec.comp.data();
            zs.avail_out = static_cast<uInt>(rec.comp.size());
            deflate(&zs, Z_FINISH);
            rec.comp.resize(zs.total_out);
            deflateEnd(&zs);
        } else {
            rec.comp.assign(e.payload.begin(), e.payload.end());
        }

        WriteLe32(out, 0x04034B50U);
        WriteLe16(out, 20);
        WriteLe16(out, e.flags);
        WriteLe16(out, e.method);
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe32(out, rec.crc);
        WriteLe32(out, static_cast<uint32_t>(rec.comp.size()));
        WriteLe32(out, static_cast<uint32_t>(e.payload.size()));
        WriteLe16(out, static_cast<uint16_t>(e.filename.size()));
        WriteLe16(out, 0);
        out.insert(out.end(), e.filename.begin(), e.filename.end());
        out.insert(out.end(), rec.comp.begin(), rec.comp.end());
        cds.push_back(std::move(rec));
    }

    uint32_t cd_start = static_cast<uint32_t>(out.size());
    for (const auto& rec : cds) {
        WriteLe32(out, 0x02014B50U);
        WriteLe16(out, rec.e.version_madeby);
        WriteLe16(out, 20);
        WriteLe16(out, rec.e.flags);
        WriteLe16(out, rec.e.method);
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe32(out, rec.crc);
        WriteLe32(out, static_cast<uint32_t>(rec.comp.size()));
        WriteLe32(out, static_cast<uint32_t>(rec.e.payload.size()));
        WriteLe16(out, static_cast<uint16_t>(rec.e.filename.size()));
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe32(out, rec.e.external_fa);
        WriteLe32(out, rec.offset);
        out.insert(out.end(), rec.e.filename.begin(), rec.e.filename.end());
    }
    uint32_t cd_size = static_cast<uint32_t>(out.size()) - cd_start;
    WriteLe32(out, 0x06054B50U);
    WriteLe16(out, 0);
    WriteLe16(out, 0);
    WriteLe16(out, static_cast<uint16_t>(cds.size()));
    WriteLe16(out, static_cast<uint16_t>(cds.size()));
    WriteLe32(out, cd_size);
    WriteLe32(out, cd_start);
    WriteLe16(out, 0);

    return WriteBytes(path, out.data(), out.size());
}

bool HasStagingEntries(const std::string& projects_dir) {
    DIR* dir = ::opendir(projects_dir.c_str());
    if (!dir) return false;
    bool found = false;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        std::string name(ent->d_name);
        if (name.rfind(".staging_", 0) == 0 || name.rfind(".old_bak_", 0) == 0) {
            found = true;
            break;
        }
    }
    ::closedir(dir);
    return found;
}

size_t CountDirEntries(const std::string& dir_path) {
    DIR* dir = ::opendir(dir_path.c_str());
    if (!dir) return 0;
    size_t cnt = 0;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        cnt++;
    }
    ::closedir(dir);
    return cnt;
}

void RunJsonAndSchedulerTests(TestRunner& t) {
    std::cout << "\n=== 1. JSON Utility & TaskScheduler Tests ===\n";

    std::string raw = "a\"b\\c\nd\re\tf\x01\x1f\xE4\xB8\xAD";
    raw.push_back(static_cast<char>(0xFF)); // invalid UTF-8 byte
    std::string esc = codereader::json::EscapeJsonString(raw);
    t.Check(esc.find("\\\"") != std::string::npos &&
                esc.find("\\\\") != std::string::npos &&
                esc.find("\\n") != std::string::npos &&
                esc.find("\\r") != std::string::npos &&
                esc.find("\\t") != std::string::npos &&
                esc.find("\\u0001") != std::string::npos &&
                esc.find("\\u001f") != std::string::npos &&
                esc.find("\xEF\xBF\xBD") != std::string::npos,
            "EscapeJsonString escapes control chars & replaces invalid UTF-8 with U+FFFD", esc);

    std::vector<std::string> parsed;
    bool arr_ok = codereader::json::ParseJsonStringArray(" [ \"id1\" , \"id\\\"2\", \"id3\" ] ", parsed);
    t.Check(arr_ok && parsed.size() == 3 && parsed[0] == "id1" && parsed[1] == "id\"2" && parsed[2] == "id3",
            "ParseJsonStringArray handles escapes and whitespace");
    t.Check(codereader::json::ParseJsonStringArray("[]", parsed) && parsed.empty(),
            "ParseJsonStringArray handles empty array");
    t.Check(!codereader::json::ParseJsonStringArray("[123]", parsed),
            "ParseJsonStringArray rejects non-string elements");

    // TaskScheduler dual-queue execution + CancellationRegistry
    std::atomic<int> hi_count{0};
    std::atomic<int> bg_count{0};
    std::vector<std::future<void>> futs;
    for (int i = 0; i < 6; ++i) {
        auto p = std::make_shared<std::promise<void>>();
        futs.push_back(p->get_future());
        TaskScheduler::Instance().SubmitInteractive([&hi_count, p]() {
            hi_count.fetch_add(1);
            p->set_value();
        });
    }
    for (int i = 0; i < 6; ++i) {
        auto p = std::make_shared<std::promise<void>>();
        futs.push_back(p->get_future());
        TaskScheduler::Instance().SubmitBackground([&bg_count, p]() {
            bg_count.fetch_add(1);
            p->set_value();
        });
    }
    for (auto& f : futs) f.get();
    t.Check(hi_count.load() == 6 && bg_count.load() == 6,
            "TaskScheduler dual-queue (2 interactive + 2 background) executes all tasks");

    auto tok = TaskScheduler::Instance().CancelRegistry().Register("task_abc");
    t.Check(!tok->load() && TaskScheduler::Instance().CancelRegistry().Cancel("task_abc") && tok->load(),
            "CancellationRegistry triggers cancel token by taskId");
    t.Check(!TaskScheduler::Instance().CancelRegistry().Cancel("nonexistent_task"),
            "CancellationRegistry returns false for unknown taskId");
    TaskScheduler::Instance().CancelRegistry().Unregister("task_abc", tok);
}

void RunSandboxPersistenceTests(TestRunner& t, const std::string& base) {
    std::cout << "\n=== 2. SandboxPersistence & Cold-Start Orphan Cleanup Tests ===\n";

    std::string files_dir = base + "/files";
    std::string cache_dir = base + "/cache";
    std::string temp_dir = base + "/temp";

    // Create orphan staging dirs and single_files remnants prior to cold start
    codereader::fs::MkdirRecursive(files_dir + "/projects/.staging_orphan_1/sub");
    WriteText(files_dir + "/projects/.staging_orphan_1/sub/a.txt", "stale");
    codereader::fs::MkdirRecursive(files_dir + "/projects/.staging_orphan_2");
    codereader::fs::MkdirRecursive(temp_dir + "/single_files/tmp_view_1");
    WriteText(temp_dir + "/single_files/tmp_view_1/main.gd", "stale single");
    WriteText(temp_dir + "/single_files/stray.json", "{}");

    auto init_res = SandboxPersistence::InitSandboxAndCleanOrphans(files_dir, cache_dir, temp_dir);
    std::string init_json = init_res.ToJson();
    t.Check(init_res.ok && init_res.cleaned_staging_count == 2 && init_res.cleaned_single_files_count == 2 &&
                !codereader::fs::PathExists(files_dir + "/projects/.staging_orphan_1") &&
                !codereader::fs::PathExists(files_dir + "/projects/.staging_orphan_2") &&
                CountDirEntries(temp_dir + "/single_files") == 0 &&
                codereader::fs::IsDirectoryNoFollow(files_dir + "/state/sessions") &&
                codereader::fs::IsDirectoryNoFollow(files_dir + "/indexes") &&
                codereader::fs::IsDirectoryNoFollow(cache_dir + "/engine_tmp"),
            "InitSandboxAndCleanOrphans cleans all .staging_* and single_files/*", init_json);

    // Conflict check
    auto c0 = SandboxPersistence::CheckSandboxProjectConflict(files_dir, "Demo");
    t.Check(!c0.exists && c0.suggested_rename == "Demo (2)",
            "CheckSandboxProjectConflict returns exists=false and Demo (2) when absent");
    codereader::fs::MkdirRecursive(files_dir + "/projects/Demo");
    WriteText(files_dir + "/projects/Demo/a.cs", "class A {}"); // 10 bytes
    auto c1 = SandboxPersistence::CheckSandboxProjectConflict(files_dir, "Demo");
    t.Check(c1.exists && c1.suggested_rename == "Demo (2)",
            "CheckSandboxProjectConflict detects existing Demo -> Demo (2)");
    codereader::fs::MkdirRecursive(files_dir + "/projects/Demo (2)");
    auto c2 = SandboxPersistence::CheckSandboxProjectConflict(files_dir, "Demo");
    t.Check(c2.exists && c2.suggested_rename == "Demo (3)",
            "CheckSandboxProjectConflict skips existing Demo (2) -> Demo (3)");

    // Index files & storage stats
    WriteText(files_dir + "/indexes/proj_demo.db", "12345678901234567890");      // 20 bytes
    WriteText(files_dir + "/indexes/proj_demo.db-wal", "12345");                 // 5 bytes
    WriteText(files_dir + "/indexes/proj_orphan.db", "1234567890");              // 10 bytes
    WriteText(files_dir + "/state/sessions/proj_demo.session.json", "{\"tabs\":[]}");
    WriteText(files_dir + "/state/sessions/proj_orphan.session.json", "{\"tabs\":[]}");

    auto stats = SandboxPersistence::GetSandboxStorageStats(files_dir);
    t.Check(stats.total_projects_bytes == 10 && stats.total_indexes_bytes == 35 &&
                stats.sandbox_projects.size() == 2 && stats.index_files.size() == 3,
            "GetSandboxStorageStats computes exact project & index byte totals", stats.ToJson());

    // Clear orphan caches
    int64_t cleared = SandboxPersistence::ClearAllOrphanCaches(files_dir, "[\"proj_demo\"]");
    t.Check(cleared == 2 &&
                !codereader::fs::PathExists(files_dir + "/indexes/proj_orphan.db") &&
                !codereader::fs::PathExists(files_dir + "/state/sessions/proj_orphan.session.json") &&
                codereader::fs::PathExists(files_dir + "/indexes/proj_demo.db"),
            "ClearAllOrphanCaches deletes orphan db/session while keeping active proj_demo");

    // Path traversal rejection in DeleteSandboxProjectCopy
    t.Check(!SandboxPersistence::DeleteSandboxProjectCopy(files_dir, "../files", "proj_demo"),
            "DeleteSandboxProjectCopy rejects '..' traversal");
    t.Check(!SandboxPersistence::DeleteSandboxProjectCopy(files_dir, "Demo/sub", "proj_demo"),
            "DeleteSandboxProjectCopy rejects '/' separator");

    // Delete valid sandbox project + index + session
    t.Check(SandboxPersistence::DeleteSandboxProjectCopy(files_dir, "Demo", "proj_demo") &&
                !codereader::fs::PathExists(files_dir + "/projects/Demo") &&
                !codereader::fs::PathExists(files_dir + "/indexes/proj_demo.db") &&
                !codereader::fs::PathExists(files_dir + "/indexes/proj_demo.db-wal") &&
                !codereader::fs::PathExists(files_dir + "/state/sessions/proj_demo.session.json"),
            "DeleteSandboxProjectCopy deletes project dir, .db*, and .session.json");

    // Registry and session atomic persistence round-trip
    t.Check(SandboxPersistence::LoadProjectsRegistry(files_dir).empty(),
            "LoadProjectsRegistry returns empty string when file absent");
    std::string reg_payload = "[{\"id\":\"p1\",\"name\":\"Demo\"}]";
    t.Check(SandboxPersistence::SaveProjectsRegistry(files_dir, reg_payload) &&
                SandboxPersistence::LoadProjectsRegistry(files_dir) == reg_payload,
            "SaveProjectsRegistry / LoadProjectsRegistry atomic round-trip");

    std::string sess_payload = "{\"activeTab\":\"src/Main.gd\",\"scrollLine\":80}";
    t.Check(SandboxPersistence::SaveProjectSession(files_dir, "p1", sess_payload) &&
                SandboxPersistence::LoadProjectSession(files_dir, "p1") == sess_payload,
            "SaveProjectSession / LoadProjectSession atomic round-trip");
    t.Check(!SandboxPersistence::SaveProjectSession(files_dir, "../evil", sess_payload),
            "SaveProjectSession rejects traversal projectId");
}

void RunDirectoryCopyTests(TestRunner& t, const std::string& base) {
    std::cout << "\n=== 3. Directory Copy Pre-Scan, .git Preservation & Cancellation Tests ===\n";

    std::string files_dir = base + "/copy_files";
    std::string src_dir = base + "/src_repo";
    codereader::fs::MkdirRecursive(files_dir + "/projects");

    // Build source repo with .git, hidden files, empty subdir, and files totaling > 2 KB
    WriteText(src_dir + "/.git/HEAD", "ref: refs/heads/main\n");
    WriteText(src_dir + "/.gitignore", "*.log\nbuild/\n");
    WriteText(src_dir + "/.env", "API=dev\n");
    codereader::fs::MkdirRecursive(src_dir + "/empty_dir");
    std::string big_text(2048, 'X');
    WriteText(src_dir + "/src/big.gd", big_text);

    // 3a. AT-OPEN-03: Size limit exceeded during pre-scan -> 0 sandbox writes!
    auto r_limit = SandboxImporter::CopyDirectoryToSandbox(
        "copy_limit_1", src_dir, files_dir, "OverLimitProj", 1024 /* 1 KB cap */);
    t.Check(!r_limit.ok && r_limit.error_code == ImportErrorCode::SIZE_LIMIT_EXCEEDED &&
                CountDirEntries(files_dir + "/projects") == 0,
            "AT-OPEN-03: Directory pre-scan exceeding maxBytes aborts with 0 sandbox writes", r_limit.ToJson());

    // 3b. AT-OPEN-04: Normal copy preserving .git, hidden files, empty dirs, and progress phases
    std::vector<std::string> phases;
    auto r_ok = SandboxImporter::CopyDirectoryToSandbox(
        "copy_ok_1", src_dir, files_dir, "CopiedRepo", 10ULL * 1024ULL * 1024ULL, nullptr,
        [&phases](const ProgressEvent& ev) { phases.push_back(ev.phase); });
    t.Check(r_ok.ok && r_ok.error_code == ImportErrorCode::OK && r_ok.total_files == 4 &&
                !HasStagingEntries(files_dir + "/projects") &&
                ReadText(files_dir + "/projects/CopiedRepo/.git/HEAD") == "ref: refs/heads/main\n" &&
                ReadText(files_dir + "/projects/CopiedRepo/.gitignore") == "*.log\nbuild/\n" &&
                codereader::fs::IsDirectoryNoFollow(files_dir + "/projects/CopiedRepo/empty_dir") &&
                !phases.empty() && phases.front() == "SCANNING" && phases.back() == "DONE",
            "AT-OPEN-04: Directory copy preserves .git, hidden files, empty dirs, and atomic rename", r_ok.ToJson());

    // 3c. AT-OPEN-04: Mid-flight cancellation cleans 100% of .staging_*
    std::string multi_src = base + "/src_multi";
    for (int i = 0; i < 40; ++i) {
        WriteText(multi_src + "/f_" + std::to_string(i) + ".txt", std::string(4096, 'Y'));
    }
    auto cancel_tok = std::make_shared<std::atomic<bool>>(false);
    auto r_cancel = SandboxImporter::CopyDirectoryToSandbox(
        "copy_cancel_1", multi_src, files_dir, "CancelledRepo", 10ULL * 1024ULL * 1024ULL, cancel_tok,
        [&cancel_tok](const ProgressEvent& ev) {
            if (ev.phase == "COPYING" && ev.files_done >= 2) {
                cancel_tok->store(true, std::memory_order_release);
            }
        });
    t.Check(!r_cancel.ok && r_cancel.error_code == ImportErrorCode::CANCELLED &&
                !codereader::fs::PathExists(files_dir + "/projects/CancelledRepo") &&
                !HasStagingEntries(files_dir + "/projects"),
            "AT-OPEN-04: Mid-flight directory copy cancellation cleans 100% of .staging_*", r_cancel.ToJson());
}

void RunZipSecurityAndOverwriteTests(TestRunner& t, const std::string& base) {
    std::cout << "\n=== 4. ZIP 7-Guard Security & Atomic Overwrite Protection Tests ===\n";

    std::string files_dir = base + "/zip_files";
    std::string zips_dir = base + "/zips";
    codereader::fs::MkdirRecursive(files_dir + "/projects");
    codereader::fs::MkdirRecursive(zips_dir);

    const uint64_t cap_1mb = 1024ULL * 1024ULL;

    // Guard 1: Invalid ZIP magic
    WriteBytes(zips_dir + "/bad_magic.zip", "\x7f" "ELFnotazip", 11);
    auto r_magic = SandboxImporter::ExtractZipToSandbox(
        "zip_g1", zips_dir + "/bad_magic.zip", files_dir, "BadMagic", false, cap_1mb);
    t.Check(!r_magic.ok && r_magic.error_code == ImportErrorCode::INVALID_ARCHIVE_MAGIC &&
                !HasStagingEntries(files_dir + "/projects"),
            "AT-OPEN-06 Guard 1: Non-ZIP magic rejected & 0 staging remnants");

    // Guard 2: Encrypted entry (PKWARE bit 0 & AES)
    CreateZipArchive(zips_dir + "/encrypted.zip", {
        {"secret.cs", "cipher", MZ_ZIP_FLAG_ENCRYPTED, 0, 0, (3 << 8) | 20, false}
    });
    auto r_enc = SandboxImporter::ExtractZipToSandbox(
        "zip_g2", zips_dir + "/encrypted.zip", files_dir, "EncProj", false, cap_1mb);
    t.Check(!r_enc.ok && r_enc.error_code == ImportErrorCode::ENCRYPTED_NOT_SUPPORTED &&
                !HasStagingEntries(files_dir + "/projects"),
            "AT-OPEN-06 Guard 2: Encrypted ZIP entry rejected & 0 staging remnants");

    // Guard 3: Zip Slip path traversal
    CreateZipArchive(zips_dir + "/zipslip.zip", {
        {"ok.txt", "hi", 0, 0, 0, (3 << 8) | 20, false},
        {"../../escape_pwned.txt", "pwned", 0, 0, 0, (3 << 8) | 20, false}
    });
    auto r_slip = SandboxImporter::ExtractZipToSandbox(
        "zip_g3", zips_dir + "/zipslip.zip", files_dir, "SlipProj", false, cap_1mb);
    t.Check(!r_slip.ok && r_slip.error_code == ImportErrorCode::UNSAFE_PATH_TRAVERSAL &&
                !codereader::fs::PathExists(files_dir + "/escape_pwned.txt") &&
                !codereader::fs::PathExists(base + "/escape_pwned.txt") &&
                !HasStagingEntries(files_dir + "/projects"),
            "AT-OPEN-06 Guard 3: Zip Slip ../../ rejected with 0 escape writes & 0 staging remnants");

    // Guard 4: Escaping symlink (/etc/passwd & ../../outside)
    CreateZipArchive(zips_dir + "/sym_escape.zip", {
        {"bad_link", "/etc/passwd", 0, 0, (0120777U << 16), (3 << 8) | 20, false}
    });
    auto r_sym = SandboxImporter::ExtractZipToSandbox(
        "zip_g4", zips_dir + "/sym_escape.zip", files_dir, "SymProj", false, cap_1mb);
    t.Check(!r_sym.ok && r_sym.error_code == ImportErrorCode::UNSAFE_SYMLINK &&
                !HasStagingEntries(files_dir + "/projects"),
            "AT-OPEN-06 Guard 4a: Escaping UNIX symlink (/etc/passwd) rejected");

    CreateZipArchive(zips_dir + "/sym_rel_escape.zip", {
        {"sub/rel_link", "../../outside.txt", 0, 0, (0120777U << 16), (3 << 8) | 20, false}
    });
    auto r_sym_rel = SandboxImporter::ExtractZipToSandbox(
        "zip_g4b", zips_dir + "/sym_rel_escape.zip", files_dir, "SymRelProj", false, cap_1mb);
    t.Check(!r_sym_rel.ok && r_sym_rel.error_code == ImportErrorCode::UNSAFE_SYMLINK &&
                !HasStagingEntries(files_dir + "/projects"),
            "AT-OPEN-06 Guard 4b: Relative escaping symlink (../../outside.txt) rejected");

    // Guard 5: Zip bomb streaming cutoff (2 MB payload vs 1 MB budget)
    CreateZipArchive(zips_dir + "/bomb.zip", {
        {"bomb.txt", std::string(2 * 1024 * 1024, 'B'), 0, 8, 0, (3 << 8) | 20, false}
    });
    auto r_bomb = SandboxImporter::ExtractZipToSandbox(
        "zip_g5", zips_dir + "/bomb.zip", files_dir, "BombProj", false, cap_1mb);
    t.Check(!r_bomb.ok && r_bomb.error_code == ImportErrorCode::SIZE_LIMIT_EXCEEDED &&
                !codereader::fs::PathExists(files_dir + "/projects/BombProj") &&
                !HasStagingEntries(files_dir + "/projects"),
            "AT-OPEN-07 Guard 5: Zip Bomb streaming cutoff & 0 staging remnants");

    // Guard 6 & 7 (AT-OPEN-05): Overwrite protection when new zip has corrupted CRC32!
    CreateZipArchive(zips_dir + "/demo_v1.zip", {
        {".git/HEAD", "ref: refs/heads/v1\n", 0, 8, 0, (3 << 8) | 20, false},
        {"v1.gd", "extends Node\nconst VER = 1\n", 0, 8, 0, (3 << 8) | 20, false}
    });
    auto r_v1 = SandboxImporter::ExtractZipToSandbox(
        "zip_v1", zips_dir + "/demo_v1.zip", files_dir, "Demo", false, cap_1mb);
    t.Check(r_v1.ok && r_v1.total_files == 2 &&
                ReadText(files_dir + "/projects/Demo/v1.gd") == "extends Node\nconst VER = 1\n",
            "AT-OPEN-05 Step 1: Valid Demo v1.zip extracted cleanly");

    CreateZipArchive(zips_dir + "/demo_corrupt.zip", {
        {"v2.gd", "extends Node\nconst VER = 2\n", 0, 8, 0, (3 << 8) | 20, true}
    });
    auto r_corrupt_overwrite = SandboxImporter::ExtractZipToSandbox(
        "zip_corrupt_ow", zips_dir + "/demo_corrupt.zip", files_dir, "Demo", true /* overwriteExisting */, cap_1mb);
    t.Check(!r_corrupt_overwrite.ok &&
                r_corrupt_overwrite.error_code == ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC &&
                !HasStagingEntries(files_dir + "/projects") &&
                ReadText(files_dir + "/projects/Demo/v1.gd") == "extends Node\nconst VER = 1\n" &&
                !codereader::fs::PathExists(files_dir + "/projects/Demo/v2.gd"),
            "AT-OPEN-05 Step 3: Overwrite with CRC-corrupt zip fails & preserves original Demo v1.gd 100% intact");

    CreateZipArchive(zips_dir + "/demo_v2.zip", {
        {"v2.gd", "extends Node\nconst VER = 2\n", 0, 8, 0, (3 << 8) | 20, false}
    });
    auto r_v2 = SandboxImporter::ExtractZipToSandbox(
        "zip_v2", zips_dir + "/demo_v2.zip", files_dir, "Demo", true /* overwriteExisting */, cap_1mb);
    t.Check(r_v2.ok && !HasStagingEntries(files_dir + "/projects") &&
                ReadText(files_dir + "/projects/Demo/v2.gd") == "extends Node\nconst VER = 2\n" &&
                !codereader::fs::PathExists(files_dir + "/projects/Demo/v1.gd"),
            "AT-OPEN-05 Step 4: Valid overwrite atomically replaces Demo with v2.gd");
}

void RunReadOnlyVfsTests(TestRunner& t, const std::string& base) {
    std::cout << "\n=== 5. ReadOnlyVfs Zero-Exclusion Listing & Stat Tests ===\n";

    std::string root = base + "/vfs_proj";
    WriteText(root + "/.gitignore", "*.log\nsecret_dir/\nbuild/\n");
    WriteText(root + "/.git/config", "[core]\n");
    WriteText(root + "/node_modules/pkg/index.js", "module.exports={};");
    WriteText(root + "/build/out.o", "obj");
    WriteText(root + "/secret_dir/key.cs", "class Key {}");
    WriteText(root + "/.env", "SECRET=1");
    WriteText(root + "/debug.log", "log");
    WriteText(root + "/Alpha.ts", "export const a = 1;");
    WriteText(root + "/beta.ts", "export const b = 2;");
    WriteText(root + "/Beta.ts", "export const B = 3;");
    WriteBytes(root + "/icon.png", "\x89PNG\r\n\x1a\n\x00\x00", 10);

    auto list_res = ReadOnlyVfs::ListDirectoryZeroExclusion(root, "");
    t.Check(list_res.ok && list_res.entries.size() == 11,
            "AT-TREE-01: ListDirectoryZeroExclusion returns all 11 entries ignoring .gitignore");

    // Verify directories precede files, and within each group sorted ASCII case-insensitive with strcmp fallback
    bool order_ok = list_res.entries.size() == 11 &&
                    list_res.entries[0].name == ".git" && list_res.entries[0].is_dir &&
                    list_res.entries[1].name == "build" && list_res.entries[1].is_dir &&
                    list_res.entries[2].name == "node_modules" && list_res.entries[2].is_dir &&
                    list_res.entries[3].name == "secret_dir" && list_res.entries[3].is_dir &&
                    list_res.entries[4].name == ".env" && !list_res.entries[4].is_dir &&
                    list_res.entries[5].name == ".gitignore" &&
                    list_res.entries[6].name == "Alpha.ts" &&
                    list_res.entries[7].name == "Beta.ts" &&
                    list_res.entries[8].name == "beta.ts" &&
                    list_res.entries[9].name == "debug.log" &&
                    list_res.entries[10].name == "icon.png";
    t.Check(order_ok, "AT-TREE-01: Folders first, files second, ASCII case-insensitive + strcmp tie-break");

    // Traversal rejection
    auto trav = ReadOnlyVfs::ListDirectoryZeroExclusion(root, "../");
    t.Check(!trav.ok, "ReadOnlyVfs rejects '..' directory traversal");
    auto abs_trav = ReadOnlyVfs::ListDirectoryZeroExclusion(root, "/etc");
    t.Check(!abs_trav.ok, "ReadOnlyVfs rejects leading '/' directory path");

    // StatFileReadOnly
    auto st_ok = ReadOnlyVfs::StatFileReadOnly(root, "secret_dir/key.cs");
    t.Check(st_ok.exists && !st_ok.is_dir && st_ok.size_bytes == 12 && !st_ok.mtime_ns.empty() && st_ok.mtime_ns != "0",
            "StatFileReadOnly returns exact sizeBytes and decimal mtimeNs string", st_ok.ToJson());
    auto st_trav = ReadOnlyVfs::StatFileReadOnly(root, "../../etc/passwd");
    t.Check(!st_trav.exists, "StatFileReadOnly rejects '..' traversal");
}

void RunPreviewDecoderTests(TestRunner& t, const std::string& base) {
    std::cout << "\n=== 6. PreviewDecoder Encoding, Binary & Tiering Tests ===\n";

    std::string dir = base + "/preview";
    codereader::fs::MkdirRecursive(dir);

    // 6a. Empty 0B file
    WriteText(dir + "/empty.py", "");
    auto r_empty = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/empty.py");
    t.Check(r_empty.ok && r_empty.tier == PreviewTier::TIER1_FULL && r_empty.total_lines == 1 &&
                r_empty.lines.size() == 1 && r_empty.lines[0].empty(),
            "AT-FILE-01: Empty 0B file returns TIER1_FULL with 1 empty line");

    // 6b. UTF-8 with mixed CRLF & LF
    WriteText(dir + "/mixed.gd", "line1\r\nline2\nline3");
    auto r_u8 = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/mixed.gd");
    t.Check(r_u8.ok && r_u8.tier == PreviewTier::TIER1_FULL && r_u8.encoding == PreviewEncoding::UTF8 &&
                !r_u8.has_encoding_warning && r_u8.total_lines == 3 &&
                r_u8.lines[0] == "line1" && r_u8.lines[1] == "line2" && r_u8.lines[2] == "line3",
            "AT-ENC-01/02: UTF-8 mixed CRLF/LF decoded with \\r stripped");

    // 6c. UTF-8 BOM stripped cleanly
    const uint8_t u8_bom[] = {0xEF, 0xBB, 0xBF, 'v', 'a', 'r', ' ', 'x'};
    WriteBytes(dir + "/bom.gd", u8_bom, sizeof(u8_bom));
    auto r_bom = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/bom.gd");
    t.Check(r_bom.ok && r_bom.encoding == PreviewEncoding::UTF8_BOM &&
                r_bom.lines.size() == 1 && r_bom.lines[0] == "var x",
            "AT-ENC-01: UTF-8 BOM stripped from line 1 col 1");

    // 6d. UTF-16 LE with BOM & UTF-16 BE without BOM
    const uint8_t u16le[] = {0xFF, 0xFE, 'a', 0x00, '\r', 0x00, '\n', 0x00, 'b', 0x00};
    WriteBytes(dir + "/u16le.cs", u16le, sizeof(u16le));
    auto r_16le = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/u16le.cs");
    t.Check(r_16le.ok && r_16le.tier == PreviewTier::TIER1_FULL &&
                r_16le.encoding == PreviewEncoding::UTF16_LE &&
                r_16le.lines.size() == 2 && r_16le.lines[0] == "a" && r_16le.lines[1] == "b",
            "AT-ENC-01: UTF-16 LE decoded accurately without binary false positive");

    const uint8_t u16be_nobom[] = {0x00, 'h', 0x00, 'e', 0x00, 'l', 0x00, 'l', 0x00, 'o'};
    WriteBytes(dir + "/u16be_nobom.txt", u16be_nobom, sizeof(u16be_nobom));
    auto r_16be = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/u16be_nobom.txt");
    t.Check(r_16be.ok && r_16be.encoding == PreviewEncoding::UTF16_BE &&
                r_16be.lines.size() == 1 && r_16be.lines[0] == "hello",
            "AT-ENC-01: BOMless UTF-16 BE detected and decoded");

    // 6e. Invalid UTF-8 bytes -> U+FFFD + hasEncodingWarning
    const uint8_t bad_gbk[] = {'i', 'n', 't', ' ', 0xC4, 0xE3, ';'};
    WriteBytes(dir + "/invalid_gbk.c", bad_gbk, sizeof(bad_gbk));
    auto r_bad = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/invalid_gbk.c");
    t.Check(r_bad.ok && r_bad.tier == PreviewTier::TIER1_FULL && r_bad.has_encoding_warning &&
                r_bad.lines.size() == 1 && r_bad.lines[0].find("\xEF\xBF\xBD") != std::string::npos &&
                r_bad.lines[0].rfind("int ", 0) == 0 && r_bad.lines[0].back() == ';',
            "AT-ENC-01: Invalid UTF-8 bytes replaced with U+FFFD & warning flag set");

    // 6f. Binary ELF rejection
    const uint8_t elf_bin[] = {0x7F, 'E', 'L', 'F', 0x02, 0x01, 0x01, 0x00, 0x00, 0x00};
    WriteBytes(dir + "/binary_elf.bin", elf_bin, sizeof(elf_bin));
    auto r_bin = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/binary_elf.bin");
    t.Check(r_bin.ok && r_bin.tier == PreviewTier::BINARY_REJECTED && r_bin.encoding == PreviewEncoding::BINARY,
            "AT-FILE-01: ELF binary accurately rejected as BINARY_REJECTED");

    // 6g. Single line > 10000 bytes -> TIER2_LARGE_LITE
    WriteText(dir + "/minified.js", std::string(15000, 'a') + "\nshort_line");
    auto r_min = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/minified.js", 4096);
    t.Check(r_min.ok && r_min.tier == PreviewTier::TIER2_LARGE_LITE && r_min.total_lines == 2 &&
                !r_min.lines.empty() && r_min.lines[0].size() <= 4096,
            "AT-FILE-02: Single line > 10000 bytes triggers TIER2_LARGE_LITE with preview cap");

    // 6h. 6 MB file -> TIER2_LARGE_LITE with exact totalLines & bounded preview
    {
        std::string line = "public void Tick() { /* 0123456789abcdef */ }\n"; // 48 bytes
        size_t target_lines = 130000; // ~6.24 MB
        std::string big_content;
        big_content.reserve(target_lines * line.size());
        for (size_t i = 0; i < target_lines; ++i) {
            big_content += line;
        }
        WriteText(dir + "/large_6mb.cs", big_content);
        auto r_6mb = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/large_6mb.cs", 8192);
        t.Check(r_6mb.ok && r_6mb.tier == PreviewTier::TIER2_LARGE_LITE &&
                    r_6mb.total_lines == target_lines + 1 && !r_6mb.lines.empty() &&
                    r_6mb.lines.size() < 300,
                "AT-FILE-02: 6 MB file returns TIER2_LARGE_LITE, bounded preview lines, exact totalLines=" +
                    std::to_string(r_6mb.total_lines));
    }

    // 6i. > 50 MB sparse file -> TIER3_OVERSIZE without reading payload into memory
    {
        std::string sparse_path = dir + "/oversize_55mb.log";
        int sfd = ::open(sparse_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (sfd >= 0) {
            ::ftruncate(sfd, static_cast<off_t>(55ULL * 1024ULL * 1024ULL));
            ::close(sfd);
        }
        auto r_55mb = PreviewDecoder::ReadPreviewTextReadOnly(sparse_path);
        t.Check(r_55mb.ok && r_55mb.tier == PreviewTier::TIER3_OVERSIZE &&
                    r_55mb.file_size_bytes == 55ULL * 1024ULL * 1024ULL &&
                    r_55mb.total_lines == 0 && r_55mb.lines.empty(),
                "AT-FILE-02: 55 MB file returns TIER3_OVERSIZE immediately without reading into RAM");
    }

    // 6j. Non-existent file -> NOT_FOUND
    auto r_missing = PreviewDecoder::ReadPreviewTextReadOnly(dir + "/does_not_exist.gd");
    t.Check(!r_missing.ok && r_missing.tier == PreviewTier::NOT_FOUND,
            "Non-existent file returns ok=false and NOT_FOUND");
}

} // namespace

int main() {
    auto t0 = std::chrono::steady_clock::now();
    std::string scratch = "/vol2/1000/code/Antigravity/CodeReader/build_host_m1/test_scratch_" +
                          std::to_string(static_cast<uint64_t>(::getpid()));
    codereader::fs::RemoveAllRecursive(scratch);
    codereader::fs::MkdirRecursive(scratch);

    TestRunner runner;
    RunJsonAndSchedulerTests(runner);
    RunSandboxPersistenceTests(runner, scratch);
    RunDirectoryCopyTests(runner, scratch);
    RunZipSecurityAndOverwriteTests(runner, scratch);
    RunReadOnlyVfsTests(runner, scratch);
    RunPreviewDecoderTests(runner, scratch);

    codereader::fs::RemoveAllRecursive(scratch);
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    std::cout << "\n========================================\n"
              << "M1 Core Automated Tests Summary: "
              << runner.passed << " passed, " << runner.failed << " failed ("
              << ms << " ms)\n"
              << "========================================\n";

    return runner.failed == 0 ? 0 : 1;
}
