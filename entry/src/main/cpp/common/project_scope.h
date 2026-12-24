#ifndef CODEREADER_COMMON_PROJECT_SCOPE_H
#define CODEREADER_COMMON_PROJECT_SCOPE_H

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

#include "bridge/task_scheduler.h"

namespace codereader::common {

// Default 18 excluded directories per REQ-SCOPE-01.
const std::unordered_set<std::string>& DefaultExcludedDirs();

std::string FoldAsciiLower(const std::string& s);

struct GitignoreRule {
    std::string pattern;
    bool negated = false;
    bool dir_only = false;
    bool anchored = false;
};

struct GitignoreRuleSet {
    std::string base_rel; // "" for root, or "src/sub"
    std::vector<GitignoreRule> rules;
};

GitignoreRuleSet ParseGitignoreFile(const std::string& full_gitignore_path, const std::string& base_rel);

bool IsIgnoredByGitignoreStack(
    const std::vector<GitignoreRuleSet>& stack,
    const std::string& rel_path,
    const std::string& basename,
    bool is_dir);

struct ScopedFileEntry {
    std::string name;
    std::string full_path;
    std::string rel_path;
    uint64_t size_bytes = 0;
    int64_t mtime_ns = 0;
};

// Recursively walks start_full_dir (following REQ-SCOPE-01 excluded dirs & .gitignore when use_exclusions=true).
// Never follows symlinks. Returns false if cancelled.
bool WalkScopedFiles(
    const std::string& start_full_dir,
    const std::string& start_rel_dir,
    bool use_exclusions,
    bool allow_dot_git,
    const bridge::CancelToken& cancel_token,
    const std::function<bool(const ScopedFileEntry&)>& on_file);

// Encoding / binary detection helpers
bool DetectBomlessUtf16(const uint8_t* data, size_t sample_len, bool& out_le);
bool HasBinarySignature(const uint8_t* data, size_t len, bool check_ctrl);
void DecodeUtf16ToUtf8(const uint8_t* data, size_t len, bool le, std::string& out);

struct DecodedSourceFile {
    bool ok = false;
    bool not_found = false;
    bool is_binary = false;
    bool oversize_for_tier1 = false;
    bool has_encoding_warning = false;
    uint64_t file_size_bytes = 0;
    int64_t mtime_ns = 0;
    std::string utf8_normalized; // LF line endings, valid UTF-8 (invalid bytes replaced with U+FFFD)
};

// Opens full_path strictly via ReadOnlyVfs::OpenReadOnlyFd (O_RDONLY | O_CLOEXEC).
// Checks max_bytes (5 MB for L3 semantic Tier 1), binary signature, UTF-8 / UTF-16 decoding,
// and normalizes CRLF/CR to LF.
DecodedSourceFile ReadSourceFileForSemanticReadOnly(
    const std::string& full_path,
    uint64_t max_bytes = 5ULL * 1024ULL * 1024ULL);

} // namespace codereader::common

#endif // CODEREADER_COMMON_PROJECT_SCOPE_H
