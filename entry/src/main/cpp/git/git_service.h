#ifndef CODEREADER_GIT_GIT_SERVICE_H
#define CODEREADER_GIT_GIT_SERVICE_H

#include <cstdint>
#include <mutex>
#include <string>

namespace codereader::git {

struct DotGitSizeStats {
    bool has_dot_git = false;
    bool is_git_file = false; // e.g. worktree/submodule .git pointer file
    uint64_t dot_git_bytes = 0;
    uint64_t dot_git_files = 0;
    bool exceeded_scan_cap = false;

    std::string ToJson() const;
};

/**
 * Pure-offline, physically read-only Git runtime bridge.
 *
 * Dynamically loads `libcodereader_git_ffi.so` (gitoxide / gix, MIT OR Apache-2.0)
 * on first use via dlopen so that builds without the prebuilt `.so` degrade cleanly
 * instead of failing to launch.
 */
class GitService {
public:
    static GitService& Instance();

    // Optional override for host tests or custom runtime directory.
    void SetLibraryPathOverride(const std::string& so_path);

    bool IsRuntimeAvailable();
    uint32_t GetAbiVersion();

    // Fast read-only pre-scan helper for phone-side ".git size threshold" lightweight import prompt.
    static DotGitSizeStats MeasureDotGitDirectory(
        const std::string& root_path,
        uint64_t early_stop_bytes = 0);

    // Tier 1: Repository overview, branches/tags, commit log, commit detail
    std::string InspectRepo(const std::string& root_path);
    std::string ListCommits(
        const std::string& root_path,
        const std::string& ref_or_oid,
        const std::string& rel_file_path,
        uint32_t skip,
        uint32_t limit);
    std::string GetCommitDetail(
        const std::string& root_path,
        const std::string& commit_oid);

    // Tier 2: Unified diff, ref-to-ref diff, working tree status, working file diff + gutter markers
    std::string DiffCommitFile(
        const std::string& root_path,
        const std::string& commit_oid,
        const std::string& rel_path,
        uint32_t context_lines);
    std::string DiffRefs(
        const std::string& root_path,
        const std::string& base_ref_or_oid,
        const std::string& target_ref_or_oid,
        const std::string& rel_path,
        uint32_t context_lines);
    std::string WorkingTreeStatus(
        const std::string& root_path,
        uint32_t max_entries);
    std::string DiffWorkingFile(
        const std::string& root_path,
        const std::string& rel_path,
        uint32_t context_lines);

    // Tier 3: Historical in-memory read-only blob snapshot & line-level Blame
    std::string ReadBlobAtCommit(
        const std::string& root_path,
        const std::string& commit_oid,
        const std::string& rel_path,
        uint64_t max_bytes);
    std::string BlameFile(
        const std::string& root_path,
        const std::string& rev_or_null,
        const std::string& rel_path,
        uint32_t max_commits);

private:
    GitService() = default;
    ~GitService();

    GitService(const GitService&) = delete;
    GitService& operator=(const GitService&) = delete;

    struct FfiTable {
        using AbiVersionFn = uint32_t (*)();
        using FreeStringFn = void (*)(char*);
        using InspectRepoFn = char* (*)(const char*);
        using ListCommitsFn = char* (*)(const char*, const char*, const char*, uint32_t, uint32_t);
        using GetCommitDetailFn = char* (*)(const char*, const char*);
        using DiffCommitFileFn = char* (*)(const char*, const char*, const char*, uint32_t);
        using DiffRefsFn = char* (*)(const char*, const char*, const char*, const char*, uint32_t);
        using WorkingTreeStatusFn = char* (*)(const char*, uint32_t);
        using DiffWorkingFileFn = char* (*)(const char*, const char*, uint32_t);
        using ReadBlobAtCommitFn = char* (*)(const char*, const char*, const char*, uint64_t);
        using BlameFileFn = char* (*)(const char*, const char*, const char*, uint32_t);

        AbiVersionFn abi_version = nullptr;
        FreeStringFn free_string = nullptr;
        InspectRepoFn inspect_repo = nullptr;
        ListCommitsFn list_commits = nullptr;
        GetCommitDetailFn get_commit_detail = nullptr;
        DiffCommitFileFn diff_commit_file = nullptr;
        DiffRefsFn diff_refs = nullptr;
        WorkingTreeStatusFn working_tree_status = nullptr;
        DiffWorkingFileFn diff_working_file = nullptr;
        ReadBlobAtCommitFn read_blob_at_commit = nullptr;
        BlameFileFn blame_file = nullptr;
    };

    bool EnsureLoadedLocked();
    std::string TakeFfiString(char* raw_ptr) const;
    std::string BuildUnavailableJson() const;

    mutable std::mutex mu_;
    std::string library_override_;
    void* dl_handle_ = nullptr;
    bool load_attempted_ = false;
    bool loaded_ok_ = false;
    uint32_t abi_version_ = 0;
    std::string last_load_error_;
    FfiTable fn_{};
};

} // namespace codereader::git

#endif // CODEREADER_GIT_GIT_SERVICE_H
