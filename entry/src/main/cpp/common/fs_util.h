#ifndef CODEREADER_COMMON_FS_UTIL_H
#define CODEREADER_COMMON_FS_UTIL_H

#include <cstdint>
#include <string>
#include <sys/stat.h>

namespace codereader::fs {

// Checks whether a path exists using lstat (does not follow broken symlinks).
bool PathExists(const std::string& path);

// Checks whether a path is an existing directory (not a symlink).
bool IsDirectoryNoFollow(const std::string& path);

// Validates that a folder/ID segment is non-empty, not "." or "..", and contains no '/', '\', NUL, or control chars.
bool IsSafeSingleSegment(const std::string& name);

// Sanitizes an arbitrary ID into a safe filename token (alphanumeric, '_', '-').
std::string SanitizeTokenForFilename(const std::string& token);

// Recursively creates directories with mode 0700; rejects symlinks in intermediate components.
bool MkdirRecursive(const std::string& dir_path);

// Recursively removes files, symlinks, and directories (without following symlinks).
bool RemoveAllRecursive(const std::string& path);

// Computes total physical byte size of regular files inside a directory tree (lstat, no symlink follow).
uint64_t ComputeDirSizeBytes(const std::string& dir_path);

// Atomically writes content to target_path via temp sibling file + rename.
bool AtomicWriteFile(const std::string& target_path, const std::string& content);

// Reads entire file strictly using O_RDONLY | O_CLOEXEC; returns false if missing or unreadable.
bool ReadFileStringReadOnly(const std::string& file_path, std::string& out_content, size_t max_bytes = 64ULL * 1024ULL * 1024ULL);

// Formats struct stat mtime in nanoseconds as a decimal string to preserve 64-bit precision across JS bridge.
std::string FormatMtimeNs(const struct stat& st);

} // namespace codereader::fs

#endif // CODEREADER_COMMON_FS_UTIL_H
