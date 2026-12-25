#include "vfs/sandbox_importer.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>

#include "common/fs_util.h"
#include "common/json_util.h"
#include "mz.h"
#include "mz_os.h"
#include "mz_strm.h"
#include "mz_strm_os.h"
#include "mz_zip.h"

namespace codereader::vfs {

namespace {

using Clock = std::chrono::steady_clock;

bool IsCancelled(const bridge::CancelToken& token) {
    return token && token->load(std::memory_order_acquire);
}

bool HasEnoughDiskSpace(const std::string& path_in_fs, uint64_t min_free_bytes) {
    if (min_free_bytes == 0) return true;
    struct statvfs vfs {};
    if (::statvfs(path_in_fs.c_str(), &vfs) != 0) {
        return true; // If statvfs unavailable, let write surface real ENOSPC.
    }
    uint64_t avail = static_cast<uint64_t>(vfs.f_bavail) * static_cast<uint64_t>(vfs.f_frsize);
    return avail >= min_free_bytes;
}

void EmitProgress(
    const bridge::ProgressCallback& cb,
    const std::string& task_id,
    const std::string& phase,
    uint64_t files_done,
    uint64_t files_total,
    uint64_t bytes_done,
    uint64_t bytes_total,
    const std::string& current_file) {
    if (!cb) return;
    bridge::ProgressEvent ev;
    ev.task_id = task_id;
    ev.phase = phase;
    ev.files_done = files_done;
    ev.files_total = files_total;
    ev.bytes_done = bytes_done;
    ev.bytes_total = bytes_total;
    ev.current_file = current_file;
    cb(ev);
}

struct ScannedFile {
    std::string rel_path;
    uint64_t size_bytes = 0;
};

struct ScanPlan {
    std::vector<std::string> rel_dirs;
    std::vector<ScannedFile> files;
    uint64_t total_bytes = 0;
};

std::string JoinPath(const std::string& base, const std::string& child) {
    if (base.empty()) return child;
    return (base.back() == '/') ? (base + child) : (base + "/" + child);
}

ImportErrorCode ScanDirectoryRecursive(
    const std::string& root_dir,
    const std::string& rel_dir,
    uint64_t max_bytes,
    const bridge::CancelToken& cancel_token,
    const bridge::ProgressCallback& progress_cb,
    const std::string& task_id,
    Clock::time_point& last_emit,
    ScanPlan& out_plan,
    std::string& out_msg,
    bool skip_dot_git = false) {
    if (IsCancelled(cancel_token)) {
        out_msg = "Scan cancelled by user";
        return ImportErrorCode::CANCELLED;
    }

    std::string cur_full = rel_dir.empty() ? root_dir : (root_dir + "/" + rel_dir);
    DIR* dir = ::opendir(cur_full.c_str());
    if (!dir) {
        out_msg = "Cannot open source directory: " + cur_full;
        return ImportErrorCode::IO_ERROR;
    }

    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        if (IsCancelled(cancel_token)) {
            ::closedir(dir);
            out_msg = "Scan cancelled by user";
            return ImportErrorCode::CANCELLED;
        }

        std::string name(ent->d_name);
        if (skip_dot_git && rel_dir.empty() && name == ".git") {
            continue;
        }
        std::string child_rel = rel_dir.empty() ? name : (rel_dir + "/" + name);
        std::string child_full = cur_full + "/" + name;

        struct stat st {};
        if (::lstat(child_full.c_str(), &st) != 0) {
            continue;
        }
        if (S_ISLNK(st.st_mode)) {
            // Do not follow external symlinks during directory copy to avoid cycles/escape.
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            out_plan.rel_dirs.push_back(child_rel);
            ImportErrorCode sub_err = ScanDirectoryRecursive(
                root_dir, child_rel, max_bytes, cancel_token, progress_cb, task_id, last_emit, out_plan, out_msg, skip_dot_git);
            if (sub_err != ImportErrorCode::OK) {
                ::closedir(dir);
                return sub_err;
            }
        } else if (S_ISREG(st.st_mode)) {
            uint64_t fsize = st.st_size > 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
            if (max_bytes > 0 && (fsize >= max_bytes || out_plan.total_bytes + fsize >= max_bytes)) {
                ::closedir(dir);
                out_msg = "Source directory exceeds maximum allowed sandbox size limit";
                return ImportErrorCode::SIZE_LIMIT_EXCEEDED;
            }
            out_plan.total_bytes += fsize;
            out_plan.files.push_back({child_rel, fsize});

            if (progress_cb && (out_plan.files.size() % 16 == 0)) {
                auto now = Clock::now();
                if (now - last_emit >= std::chrono::milliseconds(40)) {
                    last_emit = now;
                    EmitProgress(progress_cb, task_id, "SCANNING",
                                 out_plan.files.size(), out_plan.files.size(),
                                 out_plan.total_bytes, out_plan.total_bytes, child_rel);
                }
            }
        }
    }
    ::closedir(dir);
    return ImportErrorCode::OK;
}

// Strict lexical relative path normalization; rejects leading '/', '\', ':', control chars, '\0', '..', oversize.
bool NormalizeSafeRelativeZipPath(
    const char* raw_name,
    uint16_t raw_len,
    std::string& out_rel,
    bool& out_trailing_slash) {
    out_rel.clear();
    out_trailing_slash = false;
    if (!raw_name || raw_len == 0 || raw_len >= 4096) {
        return false;
    }
    if (std::strlen(raw_name) != raw_len) {
        return false;
    }
    if (raw_name[0] == '/' || raw_name[0] == '\\') {
        return false;
    }
    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = 0; i < raw_len; ++i) {
        char c = raw_name[i];
        if (c == ':' && parts.empty()) {
            return false;
        }
        if (static_cast<unsigned char>(c) < 0x20) {
            return false;
        }
        if (c == '/' || c == '\\') {
            if (!cur.empty()) {
                if (cur == ".." || cur.size() > 255) {
                    return false;
                }
                if (cur != ".") {
                    parts.push_back(cur);
                }
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (raw_name[raw_len - 1] == '/' || raw_name[raw_len - 1] == '\\') {
        out_trailing_slash = true;
    }
    if (!cur.empty()) {
        if (cur == ".." || cur.size() > 255) {
            return false;
        }
        if (cur != ".") {
            parts.push_back(cur);
        }
    }
    if (parts.empty()) {
        return out_trailing_slash;
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out_rel.push_back('/');
        out_rel += parts[i];
    }
    return out_rel.size() < 2048;
}

bool VerifySymlinkTargetInsideRoot(const std::string& entry_rel_path, const std::string& link_target) {
    if (link_target.empty() || link_target[0] == '/' || link_target[0] == '\\') {
        return false;
    }
    std::vector<std::string> stack;
    size_t slash = entry_rel_path.find_last_of('/');
    if (slash != std::string::npos) {
        std::string dir = entry_rel_path.substr(0, slash);
        size_t pos = 0;
        while (pos < dir.size()) {
            size_t next = dir.find('/', pos);
            stack.push_back(dir.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
            if (next == std::string::npos) break;
            pos = next + 1;
        }
    }
    size_t pos = 0;
    while (pos < link_target.size()) {
        size_t next = link_target.find_first_of("/\\", pos);
        std::string seg = link_target.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        if (!seg.empty() && seg != ".") {
            if (seg == "..") {
                if (stack.empty()) {
                    return false;
                }
                stack.pop_back();
            } else {
                stack.push_back(seg);
            }
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return true;
}

std::string MakeStagingDirPath(const std::string& projects_root, const std::string& task_id) {
    std::string safe_id = fs::SanitizeTokenForFilename(task_id);
    return projects_root + "/.staging_" + safe_id;
}

} // namespace

const char* ImportErrorCodeToString(ImportErrorCode code) {
    switch (code) {
        case ImportErrorCode::OK: return "OK";
        case ImportErrorCode::SIZE_LIMIT_EXCEEDED: return "SIZE_LIMIT_EXCEEDED";
        case ImportErrorCode::DISK_SPACE_INSUFFICIENT: return "DISK_SPACE_INSUFFICIENT";
        case ImportErrorCode::INVALID_ARCHIVE_MAGIC: return "INVALID_ARCHIVE_MAGIC";
        case ImportErrorCode::ENCRYPTED_NOT_SUPPORTED: return "ENCRYPTED_NOT_SUPPORTED";
        case ImportErrorCode::UNSAFE_PATH_TRAVERSAL: return "UNSAFE_PATH_TRAVERSAL";
        case ImportErrorCode::UNSAFE_SYMLINK: return "UNSAFE_SYMLINK";
        case ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC: return "CORRUPT_ARCHIVE_OR_CRC";
        case ImportErrorCode::CANCELLED: return "CANCELLED";
        case ImportErrorCode::IO_ERROR: return "IO_ERROR";
    }
    return "IO_ERROR";
}

std::string ImportResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"errorCode\":" << json::QuoteJsonString(ImportErrorCodeToString(error_code))
        << ",\"message\":" << json::QuoteJsonString(message)
        << ",\"projectPath\":" << json::QuoteJsonString(project_path)
        << ",\"totalFiles\":" << total_files
        << ",\"totalBytes\":" << total_bytes
        << "}";
    return oss.str();
}

ImportResult SandboxImporter::CopyDirectoryToSandbox(
    const std::string& task_id,
    const std::string& src_dir_path,
    const std::string& files_dir,
    const std::string& target_project_name,
    uint64_t max_bytes,
    const bridge::CancelToken& cancel_token,
    const bridge::ProgressCallback& progress_cb,
    uint64_t min_free_disk_bytes,
    bool skip_dot_git) {
    ImportResult res;

    if (src_dir_path.empty() || files_dir.empty() || !fs::IsSafeSingleSegment(target_project_name)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Invalid source path or target project name";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }
    if (!fs::IsDirectoryNoFollow(src_dir_path)) {
        // Also check stat in case src_dir_path is a symlinked mount point
        struct stat st {};
        if (::stat(src_dir_path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
            res.error_code = ImportErrorCode::IO_ERROR;
            res.message = "Source directory does not exist or is unreadable";
            EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
            return res;
        }
    }

    std::string projects_root = files_dir + "/projects";
    if (!fs::MkdirRecursive(projects_root)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Cannot create sandbox projects root";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    std::string final_dir = projects_root + "/" + target_project_name;
    if (fs::PathExists(final_dir)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Target project directory already exists";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    // Phase 1: Pre-scan source directory (zero writes to sandbox!).
    EmitProgress(progress_cb, task_id, "SCANNING", 0, 0, 0, 0, "");
    ScanPlan plan;
    Clock::time_point last_emit = Clock::now();
    std::string scan_msg;
    ImportErrorCode scan_err = ScanDirectoryRecursive(
        src_dir_path, "", max_bytes, cancel_token, progress_cb, task_id, last_emit, plan, scan_msg, skip_dot_git);
    if (scan_err != ImportErrorCode::OK) {
        res.error_code = scan_err;
        res.message = scan_msg;
        EmitProgress(progress_cb, task_id, scan_err == ImportErrorCode::CANCELLED ? "CANCELLED" : "ERROR",
                     0, plan.files.size(), 0, plan.total_bytes, "");
        return res;
    }

    if (!HasEnoughDiskSpace(projects_root, min_free_disk_bytes)) {
        res.error_code = ImportErrorCode::DISK_SPACE_INSUFFICIENT;
        res.message = "Insufficient free disk space in sandbox";
        EmitProgress(progress_cb, task_id, "ERROR", 0, plan.files.size(), 0, plan.total_bytes, "");
        return res;
    }

    // Phase 2: Copy into .staging_<taskId>
    std::string staging_dir = MakeStagingDirPath(projects_root, task_id);
    fs::RemoveAllRecursive(staging_dir);
    if (!fs::MkdirRecursive(staging_dir)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Cannot create staging directory";
        EmitProgress(progress_cb, task_id, "ERROR", 0, plan.files.size(), 0, plan.total_bytes, "");
        return res;
    }

    auto fail_and_cleanup = [&](ImportErrorCode code, const std::string& msg,
                                uint64_t fdone, uint64_t bdone, const std::string& cur) -> ImportResult {
        fs::RemoveAllRecursive(staging_dir);
        res.ok = false;
        res.error_code = code;
        res.message = msg;
        EmitProgress(progress_cb, task_id, code == ImportErrorCode::CANCELLED ? "CANCELLED" : "ERROR",
                     fdone, plan.files.size(), bdone, plan.total_bytes, cur);
        return res;
    };

    for (const auto& rel_d : plan.rel_dirs) {
        if (IsCancelled(cancel_token)) {
            return fail_and_cleanup(ImportErrorCode::CANCELLED, "Copy cancelled by user", 0, 0, rel_d);
        }
        if (!fs::MkdirRecursive(staging_dir + "/" + rel_d)) {
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Failed creating staging subdirectory", 0, 0, rel_d);
        }
    }

    std::vector<uint8_t> buf(64 * 1024);
    uint64_t files_done = 0;
    uint64_t bytes_done = 0;
    uint32_t chunks_since_statvfs = 0;

    for (const auto& f : plan.files) {
        if (IsCancelled(cancel_token)) {
            return fail_and_cleanup(ImportErrorCode::CANCELLED, "Copy cancelled by user", files_done, bytes_done, f.rel_path);
        }

        std::string src_file = src_dir_path + "/" + f.rel_path;
        std::string dst_file = staging_dir + "/" + f.rel_path;

        size_t slash = dst_file.find_last_of('/');
        if (slash != std::string::npos && !fs::MkdirRecursive(dst_file.substr(0, slash))) {
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Failed creating parent directory in staging",
                                    files_done, bytes_done, f.rel_path);
        }

        int sfd = ::open(src_file.c_str(), O_RDONLY | O_CLOEXEC);
        if (sfd < 0) {
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Cannot read source file: " + f.rel_path,
                                    files_done, bytes_done, f.rel_path);
        }

        int dfd = ::open(dst_file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (dfd < 0) {
            ::close(sfd);
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Cannot create staging file: " + f.rel_path,
                                    files_done, bytes_done, f.rel_path);
        }

        while (true) {
            if (IsCancelled(cancel_token)) {
                ::close(sfd);
                ::close(dfd);
                return fail_and_cleanup(ImportErrorCode::CANCELLED, "Copy cancelled mid-file",
                                        files_done, bytes_done, f.rel_path);
            }

            if ((chunks_since_statvfs++ & 0x0F) == 0 && !HasEnoughDiskSpace(staging_dir, min_free_disk_bytes)) {
                ::close(sfd);
                ::close(dfd);
                return fail_and_cleanup(ImportErrorCode::DISK_SPACE_INSUFFICIENT, "Insufficient free disk space",
                                        files_done, bytes_done, f.rel_path);
            }

            ssize_t nr = ::read(sfd, buf.data(), buf.size());
            if (nr < 0) {
                if (errno == EINTR) continue;
                ::close(sfd);
                ::close(dfd);
                return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Read error copying file: " + f.rel_path,
                                        files_done, bytes_done, f.rel_path);
            }
            if (nr == 0) {
                break;
            }

            if (max_bytes > 0 && bytes_done + static_cast<uint64_t>(nr) >= max_bytes) {
                ::close(sfd);
                ::close(dfd);
                return fail_and_cleanup(ImportErrorCode::SIZE_LIMIT_EXCEEDED, "Copy exceeded max sandbox byte limit",
                                        files_done, bytes_done, f.rel_path);
            }

            size_t off = 0;
            while (off < static_cast<size_t>(nr)) {
                ssize_t nw = ::write(dfd, buf.data() + off, static_cast<size_t>(nr) - off);
                if (nw <= 0) {
                    if (nw < 0 && errno == EINTR) continue;
                    int werr = errno;
                    ::close(sfd);
                    ::close(dfd);
                    return fail_and_cleanup(
                        werr == ENOSPC ? ImportErrorCode::DISK_SPACE_INSUFFICIENT : ImportErrorCode::IO_ERROR,
                        "Write error to staging file", files_done, bytes_done, f.rel_path);
                }
                off += static_cast<size_t>(nw);
            }
            bytes_done += static_cast<uint64_t>(nr);
        }

        ::close(sfd);
        if (::close(dfd) != 0) {
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Close error on staging file",
                                    files_done, bytes_done, f.rel_path);
        }
        files_done++;

        if (progress_cb) {
            auto now = Clock::now();
            if (now - last_emit >= std::chrono::milliseconds(40) || files_done == plan.files.size()) {
                last_emit = now;
                EmitProgress(progress_cb, task_id, "COPYING",
                             files_done, plan.files.size(), bytes_done, plan.total_bytes, f.rel_path);
            }
        }
    }

    if (IsCancelled(cancel_token)) {
        return fail_and_cleanup(ImportErrorCode::CANCELLED, "Copy cancelled before commit",
                                files_done, bytes_done, "");
    }

    if (::rename(staging_dir.c_str(), final_dir.c_str()) != 0) {
        return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Failed atomic rename from staging to project directory",
                                files_done, bytes_done, "");
    }

    res.ok = true;
    res.error_code = ImportErrorCode::OK;
    res.message = "Directory copied to sandbox atomically";
    res.project_path = final_dir;
    res.total_files = files_done;
    res.total_bytes = bytes_done;
    EmitProgress(progress_cb, task_id, "DONE", files_done, plan.files.size(), bytes_done, bytes_done, "");
    return res;
}

ImportResult SandboxImporter::CopyDotGitIntoSandboxProject(
    const std::string& task_id,
    const std::string& src_dir_path,
    const std::string& target_project_dir,
    uint64_t max_total_bytes,
    uint64_t existing_bytes,
    const bridge::CancelToken& cancel_token,
    const bridge::ProgressCallback& progress_cb,
    uint64_t min_free_disk_bytes) {
    ImportResult res;

    if (src_dir_path.empty() || target_project_dir.empty()) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Invalid source directory or target project directory";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    if (!fs::IsDirectoryNoFollow(target_project_dir)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Target project directory does not exist";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    std::string final_dot_git = JoinPath(target_project_dir, ".git");
    if (fs::PathExists(final_dot_git)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Target project directory already contains .git";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    std::string src_dot_git = JoinPath(src_dir_path, ".git");
    struct stat src_git_st {};
    if (::lstat(src_dot_git.c_str(), &src_git_st) != 0) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Source .git does not exist or is unreadable";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    const bool is_git_file = S_ISREG(src_git_st.st_mode);
    const bool is_git_dir = S_ISDIR(src_git_st.st_mode);
    if (!is_git_file && !is_git_dir) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Source .git must be a regular directory or regular file";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    // Immediate quota guard with zero writes if existing project already hit max_total_bytes.
    if (max_total_bytes > 0 && existing_bytes >= max_total_bytes) {
        res.error_code = ImportErrorCode::SIZE_LIMIT_EXCEEDED;
        res.message = "Project already reached maximum allowed sandbox size limit";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }
    const uint64_t remaining_bytes = (max_total_bytes > 0) ? (max_total_bytes - existing_bytes) : 0ULL;

    std::string staging_path =
        JoinPath(target_project_dir, ".staging_git_" + fs::SanitizeTokenForFilename(task_id));

    EmitProgress(progress_cb, task_id, "SCANNING", 0, 0, 0, 0, "");

    if (IsCancelled(cancel_token)) {
        res.error_code = ImportErrorCode::CANCELLED;
        res.message = "Copy cancelled by user";
        EmitProgress(progress_cb, task_id, "CANCELLED", 0, 0, 0, 0, "");
        return res;
    }

    // Case 1: Regular .git pointer file (worktree / submodule)
    if (is_git_file) {
        uint64_t fsize = src_git_st.st_size > 0 ? static_cast<uint64_t>(src_git_st.st_size) : 0ULL;
        if (remaining_bytes > 0 && fsize >= remaining_bytes) {
            res.error_code = ImportErrorCode::SIZE_LIMIT_EXCEEDED;
            res.message = "Source .git exceeds remaining sandbox size limit";
            EmitProgress(progress_cb, task_id, "ERROR", 0, 1, 0, fsize, ".git");
            return res;
        }
        if (!HasEnoughDiskSpace(target_project_dir, min_free_disk_bytes)) {
            res.error_code = ImportErrorCode::DISK_SPACE_INSUFFICIENT;
            res.message = "Insufficient free disk space in sandbox";
            EmitProgress(progress_cb, task_id, "ERROR", 0, 1, 0, fsize, ".git");
            return res;
        }

        fs::RemoveAllRecursive(staging_path);
        auto fail_file = [&](ImportErrorCode code, const std::string& msg, uint64_t bdone) -> ImportResult {
            fs::RemoveAllRecursive(staging_path);
            res.ok = false;
            res.error_code = code;
            res.message = msg;
            EmitProgress(progress_cb, task_id, code == ImportErrorCode::CANCELLED ? "CANCELLED" : "ERROR",
                         0, 1, bdone, fsize, ".git");
            return res;
        };

        int sfd = ::open(src_dot_git.c_str(), O_RDONLY | O_CLOEXEC);
        if (sfd < 0) {
            return fail_file(ImportErrorCode::IO_ERROR, "Cannot read source .git file", 0);
        }
        int dfd = ::open(staging_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (dfd < 0) {
            ::close(sfd);
            return fail_file(ImportErrorCode::IO_ERROR, "Cannot create staging .git file", 0);
        }

        std::vector<uint8_t> buf(64 * 1024);
        uint64_t bytes_done = 0;
        while (true) {
            if (IsCancelled(cancel_token)) {
                ::close(sfd);
                ::close(dfd);
                return fail_file(ImportErrorCode::CANCELLED, "Copy cancelled mid-file", bytes_done);
            }
            ssize_t nr = ::read(sfd, buf.data(), buf.size());
            if (nr < 0) {
                if (errno == EINTR) continue;
                ::close(sfd);
                ::close(dfd);
                return fail_file(ImportErrorCode::IO_ERROR, "Read error copying .git file", bytes_done);
            }
            if (nr == 0) break;

            if (remaining_bytes > 0 && bytes_done + static_cast<uint64_t>(nr) >= remaining_bytes) {
                ::close(sfd);
                ::close(dfd);
                return fail_file(ImportErrorCode::SIZE_LIMIT_EXCEEDED,
                                 "Copy exceeded remaining sandbox byte limit", bytes_done);
            }

            size_t off = 0;
            while (off < static_cast<size_t>(nr)) {
                ssize_t nw = ::write(dfd, buf.data() + off, static_cast<size_t>(nr) - off);
                if (nw <= 0) {
                    if (nw < 0 && errno == EINTR) continue;
                    int werr = errno;
                    ::close(sfd);
                    ::close(dfd);
                    return fail_file(
                        werr == ENOSPC ? ImportErrorCode::DISK_SPACE_INSUFFICIENT : ImportErrorCode::IO_ERROR,
                        "Write error to staging .git file", bytes_done);
                }
                off += static_cast<size_t>(nw);
            }
            bytes_done += static_cast<uint64_t>(nr);
        }

        ::close(sfd);
        if (::close(dfd) != 0) {
            return fail_file(ImportErrorCode::IO_ERROR, "Close error on staging .git file", bytes_done);
        }

        EmitProgress(progress_cb, task_id, "COPYING", 1, 1, bytes_done, fsize, ".git");
        if (IsCancelled(cancel_token)) {
            return fail_file(ImportErrorCode::CANCELLED, "Copy cancelled before commit", bytes_done);
        }
        if (fs::PathExists(final_dot_git)) {
            return fail_file(ImportErrorCode::IO_ERROR, "Target project directory already contains .git", bytes_done);
        }
        if (::rename(staging_path.c_str(), final_dot_git.c_str()) != 0) {
            return fail_file(ImportErrorCode::IO_ERROR, "Failed atomic rename of staging .git file", bytes_done);
        }

        res.ok = true;
        res.error_code = ImportErrorCode::OK;
        res.message = ".git file copied into sandbox project atomically";
        res.project_path = target_project_dir;
        res.total_files = 1;
        res.total_bytes = bytes_done;
        EmitProgress(progress_cb, task_id, "DONE", 1, 1, bytes_done, bytes_done, "");
        return res;
    }

    // Case 2: Standard .git directory — Phase 1 pre-scan with zero writes to target_project_dir.
    ScanPlan plan;
    Clock::time_point last_emit = Clock::now();
    std::string scan_msg;
    ImportErrorCode scan_err = ScanDirectoryRecursive(
        src_dot_git, "", remaining_bytes, cancel_token, progress_cb, task_id, last_emit, plan, scan_msg, false);
    if (scan_err != ImportErrorCode::OK) {
        res.error_code = scan_err;
        res.message = scan_msg;
        EmitProgress(progress_cb, task_id, scan_err == ImportErrorCode::CANCELLED ? "CANCELLED" : "ERROR",
                     0, plan.files.size(), 0, plan.total_bytes, "");
        return res;
    }

    if (!HasEnoughDiskSpace(target_project_dir, min_free_disk_bytes)) {
        res.error_code = ImportErrorCode::DISK_SPACE_INSUFFICIENT;
        res.message = "Insufficient free disk space in sandbox";
        EmitProgress(progress_cb, task_id, "ERROR", 0, plan.files.size(), 0, plan.total_bytes, "");
        return res;
    }

    // Phase 2: Copy into <target_project_dir>/.staging_git_<sanitized_task_id>
    fs::RemoveAllRecursive(staging_path);
    if (!fs::MkdirRecursive(staging_path)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Cannot create .git staging directory";
        EmitProgress(progress_cb, task_id, "ERROR", 0, plan.files.size(), 0, plan.total_bytes, "");
        return res;
    }

    auto fail_and_cleanup = [&](ImportErrorCode code, const std::string& msg,
                                uint64_t fdone, uint64_t bdone, const std::string& cur) -> ImportResult {
        fs::RemoveAllRecursive(staging_path);
        res.ok = false;
        res.error_code = code;
        res.message = msg;
        EmitProgress(progress_cb, task_id, code == ImportErrorCode::CANCELLED ? "CANCELLED" : "ERROR",
                     fdone, plan.files.size(), bdone, plan.total_bytes, cur);
        return res;
    };

    for (const auto& rel_d : plan.rel_dirs) {
        if (IsCancelled(cancel_token)) {
            return fail_and_cleanup(ImportErrorCode::CANCELLED, "Copy cancelled by user", 0, 0, ".git/" + rel_d);
        }
        if (!fs::MkdirRecursive(staging_path + "/" + rel_d)) {
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Failed creating .git staging subdirectory",
                                    0, 0, ".git/" + rel_d);
        }
    }

    std::vector<uint8_t> buf(64 * 1024);
    uint64_t files_done = 0;
    uint64_t bytes_done = 0;
    uint32_t chunks_since_statvfs = 0;

    for (const auto& f : plan.files) {
        std::string cur_label = ".git/" + f.rel_path;
        if (IsCancelled(cancel_token)) {
            return fail_and_cleanup(ImportErrorCode::CANCELLED, "Copy cancelled by user",
                                    files_done, bytes_done, cur_label);
        }

        std::string src_file = src_dot_git + "/" + f.rel_path;
        std::string dst_file = staging_path + "/" + f.rel_path;

        size_t slash = dst_file.find_last_of('/');
        if (slash != std::string::npos && !fs::MkdirRecursive(dst_file.substr(0, slash))) {
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Failed creating parent directory in .git staging",
                                    files_done, bytes_done, cur_label);
        }

        int sfd = ::open(src_file.c_str(), O_RDONLY | O_CLOEXEC);
        if (sfd < 0) {
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Cannot read source file: " + cur_label,
                                    files_done, bytes_done, cur_label);
        }

        int dfd = ::open(dst_file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (dfd < 0) {
            ::close(sfd);
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Cannot create staging file: " + cur_label,
                                    files_done, bytes_done, cur_label);
        }

        while (true) {
            if (IsCancelled(cancel_token)) {
                ::close(sfd);
                ::close(dfd);
                return fail_and_cleanup(ImportErrorCode::CANCELLED, "Copy cancelled mid-file",
                                        files_done, bytes_done, cur_label);
            }

            if ((chunks_since_statvfs++ & 0x0F) == 0 && !HasEnoughDiskSpace(staging_path, min_free_disk_bytes)) {
                ::close(sfd);
                ::close(dfd);
                return fail_and_cleanup(ImportErrorCode::DISK_SPACE_INSUFFICIENT, "Insufficient free disk space",
                                        files_done, bytes_done, cur_label);
            }

            ssize_t nr = ::read(sfd, buf.data(), buf.size());
            if (nr < 0) {
                if (errno == EINTR) continue;
                ::close(sfd);
                ::close(dfd);
                return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Read error copying file: " + cur_label,
                                        files_done, bytes_done, cur_label);
            }
            if (nr == 0) {
                break;
            }

            if (remaining_bytes > 0 && bytes_done + static_cast<uint64_t>(nr) >= remaining_bytes) {
                ::close(sfd);
                ::close(dfd);
                return fail_and_cleanup(ImportErrorCode::SIZE_LIMIT_EXCEEDED,
                                        "Copy exceeded remaining sandbox byte limit",
                                        files_done, bytes_done, cur_label);
            }

            size_t off = 0;
            while (off < static_cast<size_t>(nr)) {
                ssize_t nw = ::write(dfd, buf.data() + off, static_cast<size_t>(nr) - off);
                if (nw <= 0) {
                    if (nw < 0 && errno == EINTR) continue;
                    int werr = errno;
                    ::close(sfd);
                    ::close(dfd);
                    return fail_and_cleanup(
                        werr == ENOSPC ? ImportErrorCode::DISK_SPACE_INSUFFICIENT : ImportErrorCode::IO_ERROR,
                        "Write error to .git staging file", files_done, bytes_done, cur_label);
                }
                off += static_cast<size_t>(nw);
            }
            bytes_done += static_cast<uint64_t>(nr);
        }

        ::close(sfd);
        if (::close(dfd) != 0) {
            return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Close error on .git staging file",
                                    files_done, bytes_done, cur_label);
        }
        files_done++;

        if (progress_cb) {
            auto now = Clock::now();
            if (now - last_emit >= std::chrono::milliseconds(40) || files_done == plan.files.size()) {
                last_emit = now;
                EmitProgress(progress_cb, task_id, "COPYING",
                             files_done, plan.files.size(), bytes_done, plan.total_bytes, cur_label);
            }
        }
    }

    if (IsCancelled(cancel_token)) {
        return fail_and_cleanup(ImportErrorCode::CANCELLED, "Copy cancelled before commit",
                                files_done, bytes_done, "");
    }
    if (fs::PathExists(final_dot_git)) {
        return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Target project directory already contains .git",
                                files_done, bytes_done, "");
    }

    if (::rename(staging_path.c_str(), final_dot_git.c_str()) != 0) {
        return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Failed atomic rename from .git staging to .git",
                                files_done, bytes_done, "");
    }

    res.ok = true;
    res.error_code = ImportErrorCode::OK;
    res.message = ".git directory copied into sandbox project atomically";
    res.project_path = target_project_dir;
    res.total_files = files_done;
    res.total_bytes = bytes_done;
    EmitProgress(progress_cb, task_id, "DONE", files_done, plan.files.size(), bytes_done, bytes_done, "");
    return res;
}

ImportResult SandboxImporter::ExtractZipToSandbox(
    const std::string& task_id,
    const std::string& zip_file_path,
    const std::string& files_dir,
    const std::string& target_project_name,
    bool overwrite_existing,
    uint64_t max_bytes,
    const bridge::CancelToken& cancel_token,
    const bridge::ProgressCallback& progress_cb,
    uint64_t min_free_disk_bytes) {
    ImportResult res;

    if (zip_file_path.empty() || files_dir.empty() || !fs::IsSafeSingleSegment(target_project_name)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Invalid zip path or target project name";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    // Guard 1: Strict read-only open & ZIP magic bytes check (PK\x03\x04 or PK\x05\x06)
    int src_fd = ::open(zip_file_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (src_fd < 0) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Cannot open zip file in O_RDONLY mode";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }
    uint8_t magic[4] = {0, 0, 0, 0};
    ssize_t n_magic = ::read(src_fd, magic, 4);
    ::close(src_fd);

    bool valid_magic = (n_magic == 4 && magic[0] == 'P' && magic[1] == 'K' &&
                        ((magic[2] == 0x03 && magic[3] == 0x04) ||
                         (magic[2] == 0x05 && magic[3] == 0x06)));
    if (!valid_magic) {
        res.error_code = ImportErrorCode::INVALID_ARCHIVE_MAGIC;
        res.message = "Invalid ZIP magic header";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    std::string projects_root = files_dir + "/projects";
    if (!fs::MkdirRecursive(projects_root)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Cannot create sandbox projects root";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    std::string final_dir = projects_root + "/" + target_project_name;
    if (!overwrite_existing && fs::PathExists(final_dir)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Target project directory already exists";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    if (!HasEnoughDiskSpace(projects_root, min_free_disk_bytes)) {
        res.error_code = ImportErrorCode::DISK_SPACE_INSUFFICIENT;
        res.message = "Insufficient free disk space in sandbox";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    std::string staging_dir = MakeStagingDirPath(projects_root, task_id);
    fs::RemoveAllRecursive(staging_dir);
    if (!fs::MkdirRecursive(staging_dir)) {
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Cannot create staging directory";
        EmitProgress(progress_cb, task_id, "ERROR", 0, 0, 0, 0, "");
        return res;
    }

    void* stream = mz_stream_os_create();
    void* zip_handle = mz_zip_create();
    uint64_t files_done = 0;
    uint64_t bytes_done = 0;
    uint64_t total_entries = 0;

    auto fail_and_cleanup = [&](ImportErrorCode code, const std::string& msg, const std::string& cur) -> ImportResult {
        if (zip_handle) {
            if (mz_zip_entry_is_open(zip_handle) == MZ_OK) {
                mz_zip_entry_close(zip_handle);
            }
            mz_zip_close(zip_handle);
            mz_zip_delete(&zip_handle);
        }
        if (stream) {
            mz_stream_os_close(stream);
            mz_stream_os_delete(&stream);
        }
        fs::RemoveAllRecursive(staging_dir);
        res.ok = false;
        res.error_code = code;
        res.message = msg;
        res.total_files = 0;
        res.total_bytes = 0;
        EmitProgress(progress_cb, task_id, code == ImportErrorCode::CANCELLED ? "CANCELLED" : "ERROR",
                     files_done, total_entries, bytes_done, 0, cur);
        return res;
    };

    if (!stream || !zip_handle) {
        return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Failed allocating minizip-ng handles", "");
    }
    if (mz_stream_os_open(stream, zip_file_path.c_str(), MZ_OPEN_MODE_READ) != MZ_OK) {
        return fail_and_cleanup(ImportErrorCode::IO_ERROR, "mz_stream_os_open failed", "");
    }
    if (mz_zip_open(zip_handle, stream, MZ_OPEN_MODE_READ) != MZ_OK) {
        return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC, "Corrupt ZIP central directory", "");
    }

    uint64_t entry_count_tmp = 0;
    if (mz_zip_get_number_entry(zip_handle, &entry_count_tmp) == MZ_OK) {
        total_entries = entry_count_tmp;
    }

    EmitProgress(progress_cb, task_id, "EXTRACTING", 0, total_entries, 0, 0, "");
    Clock::time_point last_emit = Clock::now();

    std::vector<uint8_t> chunk_buf(64 * 1024);
    int32_t err = mz_zip_goto_first_entry(zip_handle);
    if (err != MZ_OK && err != MZ_END_OF_LIST) {
        return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC, "Failed reading first ZIP entry", "");
    }

    while (err == MZ_OK) {
        if (IsCancelled(cancel_token)) {
            return fail_and_cleanup(ImportErrorCode::CANCELLED, "Extraction cancelled by user", "");
        }

        mz_zip_file* info = nullptr;
        if (mz_zip_entry_get_info(zip_handle, &info) != MZ_OK || !info) {
            return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC, "Cannot read entry metadata", "");
        }

        // Guard 2: Encrypted archive interception
        if ((info->flag & MZ_ZIP_FLAG_ENCRYPTED) != 0 ||
            info->aes_version != 0 ||
            info->compression_method == MZ_COMPRESS_METHOD_AES) {
            return fail_and_cleanup(ImportErrorCode::ENCRYPTED_NOT_SUPPORTED,
                                    "Encrypted ZIP entries are prohibited", "");
        }

        // Guard 3: Zip Slip path normalization
        std::string rel_path;
        bool trailing_slash = false;
        if (!NormalizeSafeRelativeZipPath(info->filename, info->filename_size, rel_path, trailing_slash)) {
            return fail_and_cleanup(ImportErrorCode::UNSAFE_PATH_TRAVERSAL,
                                    "Unsafe or traversal path detected in ZIP", "");
        }

        if (!rel_path.empty()) {
            std::string full_dest = staging_dir + "/" + rel_path;

            // Guard 4a: Intermediate symlink check
            if (mz_dir_has_unsafe_symlink(full_dest.c_str(), staging_dir.c_str()) != MZ_OK) {
                return fail_and_cleanup(ImportErrorCode::UNSAFE_SYMLINK,
                                        "Intermediate path component is an escaping symlink", rel_path);
            }

            // Guard 4b: Symlink entry target containment check
            bool is_unix_symlink = (((info->external_fa >> 16) & 0170000) == 0120000);
            if (mz_zip_entry_is_symlink(zip_handle) == MZ_OK || is_unix_symlink) {
                std::string link_target;
                if (info->linkname && info->linkname[0] != '\0') {
                    link_target = info->linkname;
                } else {
                    if (mz_zip_entry_read_open(zip_handle, 0, nullptr) != MZ_OK) {
                        return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC,
                                                "Cannot open symlink payload", rel_path);
                    }
                    char lbuf[4096];
                    int32_t ln = mz_zip_entry_read(zip_handle, lbuf, sizeof(lbuf) - 1);
                    mz_zip_entry_close(zip_handle);
                    if (ln < 0) {
                        return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC,
                                                "Cannot read symlink target", rel_path);
                    }
                    link_target.assign(lbuf, static_cast<size_t>(ln));
                }

                if (!VerifySymlinkTargetInsideRoot(rel_path, link_target) ||
                    mz_path_is_symlink_target_safe(full_dest.c_str(), link_target.c_str(), staging_dir.c_str()) != MZ_OK) {
                    return fail_and_cleanup(ImportErrorCode::UNSAFE_SYMLINK,
                                            "Symlink escapes project root: " + link_target, rel_path);
                }

                size_t last_slash = full_dest.find_last_of('/');
                if (last_slash != std::string::npos && !fs::MkdirRecursive(full_dest.substr(0, last_slash))) {
                    return fail_and_cleanup(ImportErrorCode::IO_ERROR,
                                            "Failed creating parent directory for symlink", rel_path);
                }
                if (::symlink(link_target.c_str(), full_dest.c_str()) != 0) {
                    return fail_and_cleanup(ImportErrorCode::IO_ERROR,
                                            "Failed creating safe intra-project symlink", rel_path);
                }
            } else if (mz_zip_entry_is_dir(zip_handle) == MZ_OK || trailing_slash) {
                if (!fs::MkdirRecursive(full_dest)) {
                    return fail_and_cleanup(ImportErrorCode::IO_ERROR,
                                            "Failed creating directory in staging", rel_path);
                }
            } else {
                if (info->compression_method != MZ_COMPRESS_METHOD_STORE &&
                    info->compression_method != MZ_COMPRESS_METHOD_DEFLATE) {
                    return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC,
                                            "Unsupported ZIP compression method", rel_path);
                }

                size_t last_slash = full_dest.find_last_of('/');
                if (last_slash != std::string::npos && !fs::MkdirRecursive(full_dest.substr(0, last_slash))) {
                    return fail_and_cleanup(ImportErrorCode::IO_ERROR,
                                            "Failed creating parent directory", rel_path);
                }

                if (mz_zip_entry_read_open(zip_handle, 0, nullptr) != MZ_OK) {
                    return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC,
                                            "Failed opening entry stream", rel_path);
                }

                int out_fd = ::open(full_dest.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
                if (out_fd < 0) {
                    mz_zip_entry_close(zip_handle);
                    return fail_and_cleanup(ImportErrorCode::IO_ERROR,
                                            "Failed creating staging output file", rel_path);
                }

                uLong running_crc = ::crc32(0L, Z_NULL, 0);
                uint64_t entry_written = 0;
                uint32_t chunks_since_statvfs = 0;

                // Guard 5: 64KB streaming decompression with byte limit & periodic statvfs
                while (true) {
                    if (IsCancelled(cancel_token)) {
                        ::close(out_fd);
                        return fail_and_cleanup(ImportErrorCode::CANCELLED,
                                                "Extraction cancelled mid-stream", rel_path);
                    }

                    if ((chunks_since_statvfs++ & 0x0F) == 0 && !HasEnoughDiskSpace(staging_dir, min_free_disk_bytes)) {
                        ::close(out_fd);
                        return fail_and_cleanup(ImportErrorCode::DISK_SPACE_INSUFFICIENT,
                                                "Insufficient free disk space", rel_path);
                    }

                    int32_t n_read = mz_zip_entry_read(zip_handle, chunk_buf.data(), static_cast<int32_t>(chunk_buf.size()));
                    if (n_read < 0) {
                        ::close(out_fd);
                        return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC,
                                                "Stream decompression error", rel_path);
                    }
                    if (n_read == 0) {
                        break;
                    }

                    if (max_bytes > 0 && bytes_done + static_cast<uint64_t>(n_read) >= max_bytes) {
                        ::close(out_fd);
                        return fail_and_cleanup(ImportErrorCode::SIZE_LIMIT_EXCEEDED,
                                                "Cumulative uncompressed bytes exceeded device limit", rel_path);
                    }

                    running_crc = ::crc32(running_crc, chunk_buf.data(), static_cast<uInt>(n_read));

                    size_t off = 0;
                    while (off < static_cast<size_t>(n_read)) {
                        ssize_t nw = ::write(out_fd, chunk_buf.data() + off, static_cast<size_t>(n_read) - off);
                        if (nw <= 0) {
                            if (nw < 0 && errno == EINTR) continue;
                            int werr = errno;
                            ::close(out_fd);
                            return fail_and_cleanup(
                                werr == ENOSPC ? ImportErrorCode::DISK_SPACE_INSUFFICIENT : ImportErrorCode::IO_ERROR,
                                "Write error to staging file", rel_path);
                        }
                        off += static_cast<size_t>(nw);
                    }

                    bytes_done += static_cast<uint64_t>(n_read);
                    entry_written += static_cast<uint64_t>(n_read);
                }

                if (::close(out_fd) != 0) {
                    mz_zip_entry_close(zip_handle);
                    return fail_and_cleanup(ImportErrorCode::IO_ERROR, "Failed closing staging output file", rel_path);
                }

                // Guard 6: CRC32 & uncompressed size verification
                int32_t close_err = mz_zip_entry_close(zip_handle);
                if (close_err != MZ_OK ||
                    static_cast<uint32_t>(running_crc) != info->crc ||
                    (info->uncompressed_size >= 0 && entry_written != static_cast<uint64_t>(info->uncompressed_size))) {
                    return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC,
                                            "CRC32 mismatch or truncated entry", rel_path);
                }

                files_done++;
                if (progress_cb) {
                    auto now = Clock::now();
                    if (now - last_emit >= std::chrono::milliseconds(40) || files_done == total_entries) {
                        last_emit = now;
                        EmitProgress(progress_cb, task_id, "EXTRACTING",
                                     files_done, total_entries, bytes_done, 0, rel_path);
                    }
                }
            }
        }

        err = mz_zip_goto_next_entry(zip_handle);
        if (err != MZ_OK && err != MZ_END_OF_LIST) {
            return fail_and_cleanup(ImportErrorCode::CORRUPT_ARCHIVE_OR_CRC,
                                    "Corrupt next entry in central directory", "");
        }
    }

    mz_zip_close(zip_handle);
    mz_zip_delete(&zip_handle);
    zip_handle = nullptr;
    mz_stream_os_close(stream);
    mz_stream_os_delete(&stream);
    stream = nullptr;

    if (IsCancelled(cancel_token)) {
        fs::RemoveAllRecursive(staging_dir);
        res.ok = false;
        res.error_code = ImportErrorCode::CANCELLED;
        res.message = "Extraction cancelled before atomic commit";
        EmitProgress(progress_cb, task_id, "CANCELLED", files_done, total_entries, bytes_done, bytes_done, "");
        return res;
    }

    // Guard 7: Atomic staging replacement (protects existing project if overwrite_existing == true)
    std::string backup_dir;
    if (fs::PathExists(final_dir)) {
        if (!overwrite_existing) {
            fs::RemoveAllRecursive(staging_dir);
            res.ok = false;
            res.error_code = ImportErrorCode::IO_ERROR;
            res.message = "Target project directory already exists";
            EmitProgress(progress_cb, task_id, "ERROR", files_done, total_entries, bytes_done, bytes_done, "");
            return res;
        }
        backup_dir = projects_root + "/.old_bak_" + fs::SanitizeTokenForFilename(task_id);
        fs::RemoveAllRecursive(backup_dir);
        if (::rename(final_dir.c_str(), backup_dir.c_str()) != 0) {
            fs::RemoveAllRecursive(staging_dir);
            res.ok = false;
            res.error_code = ImportErrorCode::IO_ERROR;
            res.message = "Failed moving existing project directory to backup";
            EmitProgress(progress_cb, task_id, "ERROR", files_done, total_entries, bytes_done, bytes_done, "");
            return res;
        }
    }

    if (::rename(staging_dir.c_str(), final_dir.c_str()) != 0) {
        if (!backup_dir.empty()) {
            ::rename(backup_dir.c_str(), final_dir.c_str());
        }
        fs::RemoveAllRecursive(staging_dir);
        res.ok = false;
        res.error_code = ImportErrorCode::IO_ERROR;
        res.message = "Atomic rename from staging failed";
        EmitProgress(progress_cb, task_id, "ERROR", files_done, total_entries, bytes_done, bytes_done, "");
        return res;
    }

    if (!backup_dir.empty()) {
        fs::RemoveAllRecursive(backup_dir);
    }

    res.ok = true;
    res.error_code = ImportErrorCode::OK;
    res.message = "Extraction succeeded atomically";
    res.project_path = final_dir;
    res.total_files = files_done;
    res.total_bytes = bytes_done;
    EmitProgress(progress_cb, task_id, "DONE", files_done, files_done, bytes_done, bytes_done, "");
    return res;
}

} // namespace codereader::vfs
