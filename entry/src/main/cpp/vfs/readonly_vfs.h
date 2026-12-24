#ifndef CODEREADER_VFS_READONLY_VFS_H
#define CODEREADER_VFS_READONLY_VFS_H

#include <cstdint>
#include <string>
#include <vector>

namespace codereader::vfs {

struct DirEntryInfo {
    std::string name;
    std::string rel_path;
    bool is_dir = false;
    bool is_symlink = false;
    uint64_t size_bytes = 0;
    std::string mtime_ns = "0";
};

struct ListDirResult {
    bool ok = false;
    std::vector<DirEntryInfo> entries;
    std::string error;

    std::string ToJson() const;
};

struct FileStatResult {
    bool exists = false;
    bool is_dir = false;
    uint64_t size_bytes = 0;
    std::string mtime_ns = "0";

    std::string ToJson() const;
};

// Strictly read-only VFS facade:
// All file descriptors opened through this class hardcode O_RDONLY | O_CLOEXEC.
// No write, truncate, create, unlink, or rename methods exist on this interface.
class ReadOnlyVfs {
public:
    // Validates and resolves a relative path inside root_path, rejecting traversal ('..', leading '/', '\', control chars).
    static bool ResolveSafeChildPath(
        const std::string& root_path,
        const std::string& rel_path,
        std::string& out_full_path,
        std::string& out_clean_rel);

    // 100% zero-exclusion directory listing (includes .git, node_modules, build, hidden files, binaries).
    // Never reads .gitignore. Sorts folders before files, ASCII case-insensitive with strcmp tie-breaker.
    static ListDirResult ListDirectoryZeroExclusion(
        const std::string& root_path,
        const std::string& rel_dir_path);

    // Queries file/directory metadata via stat().
    static FileStatResult StatFileReadOnly(
        const std::string& root_path,
        const std::string& rel_file_path);

    // Opens an existing file strictly with O_RDONLY | O_CLOEXEC. Returns -1 on error.
    static int OpenReadOnlyFd(const std::string& full_file_path);
};

} // namespace codereader::vfs

#endif // CODEREADER_VFS_READONLY_VFS_H
