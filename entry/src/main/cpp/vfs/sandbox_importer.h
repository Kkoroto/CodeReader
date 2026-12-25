#ifndef CODEREADER_VFS_SANDBOX_IMPORTER_H
#define CODEREADER_VFS_SANDBOX_IMPORTER_H

#include <cstdint>
#include <string>

#include "bridge/task_scheduler.h"

namespace codereader::vfs {

enum class ImportErrorCode {
    OK = 0,
    SIZE_LIMIT_EXCEEDED,
    DISK_SPACE_INSUFFICIENT,
    INVALID_ARCHIVE_MAGIC,
    ENCRYPTED_NOT_SUPPORTED,
    UNSAFE_PATH_TRAVERSAL,
    UNSAFE_SYMLINK,
    CORRUPT_ARCHIVE_OR_CRC,
    CANCELLED,
    IO_ERROR
};

const char* ImportErrorCodeToString(ImportErrorCode code);

struct ImportResult {
    bool ok = false;
    ImportErrorCode error_code = ImportErrorCode::IO_ERROR;
    std::string message;
    std::string project_path;
    uint64_t total_files = 0;
    uint64_t total_bytes = 0;

    std::string ToJson() const;
};

constexpr uint64_t kDefaultMinFreeDiskBytes = 200ULL * 1024ULL * 1024ULL; // 200 MB

class SandboxImporter {
public:
    // Pre-scans src_dir_path (preserving .git and hidden files unless skip_dot_git is true), short-circuits
    // with 0 sandbox writes if cumulative size >= max_bytes, copies into <filesDir>/projects/.staging_<taskId>,
    // supports mid-flight cancellation with 100% staging cleanup, and atomically renames to
    // <filesDir>/projects/<targetProjectName>.
    static ImportResult CopyDirectoryToSandbox(
        const std::string& task_id,
        const std::string& src_dir_path,
        const std::string& files_dir,
        const std::string& target_project_name,
        uint64_t max_bytes,
        const bridge::CancelToken& cancel_token = nullptr,
        const bridge::ProgressCallback& progress_cb = nullptr,
        uint64_t min_free_disk_bytes = kDefaultMinFreeDiskBytes,
        bool skip_dot_git = false);

    // Phase-2 supplementary copy of <src_dir_path>/.git (directory or worktree pointer file) into an existing
    // sandbox project directory via <target_project_dir>/.staging_git_<sanitized_task_id> + atomic rename.
    // Never touches any other file in target_project_dir on error or cancellation.
    static ImportResult CopyDotGitIntoSandboxProject(
        const std::string& task_id,
        const std::string& src_dir_path,
        const std::string& target_project_dir,
        uint64_t max_total_bytes,
        uint64_t existing_bytes,
        const bridge::CancelToken& cancel_token = nullptr,
        const bridge::ProgressCallback& progress_cb = nullptr,
        uint64_t min_free_disk_bytes = kDefaultMinFreeDiskBytes);

    // Extracts zip_file_path into <filesDir>/projects/<targetProjectName> via minizip-ng (ZLIB only)
    // enforcing all 7 security guards and atomic overwrite protection.
    static ImportResult ExtractZipToSandbox(
        const std::string& task_id,
        const std::string& zip_file_path,
        const std::string& files_dir,
        const std::string& target_project_name,
        bool overwrite_existing,
        uint64_t max_bytes,
        const bridge::CancelToken& cancel_token = nullptr,
        const bridge::ProgressCallback& progress_cb = nullptr,
        uint64_t min_free_disk_bytes = kDefaultMinFreeDiskBytes);
};

} // namespace codereader::vfs

#endif // CODEREADER_VFS_SANDBOX_IMPORTER_H
