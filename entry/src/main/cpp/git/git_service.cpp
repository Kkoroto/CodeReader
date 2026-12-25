#include "git/git_service.h"

#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <sstream>
#include <sys/stat.h>
#include <vector>

#include "common/json_util.h"
#include "git/codereader_git_ffi.h"

namespace codereader::git {

namespace {

void MeasureDirRecursiveNoFollow(
    const std::string& dir_path,
    uint64_t early_stop_bytes,
    DotGitSizeStats& stats) {
    if (stats.exceeded_scan_cap) {
        return;
    }
    DIR* dir = ::opendir(dir_path.c_str());
    if (!dir) {
        return;
    }
    std::vector<std::string> subdirs;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        std::string child = dir_path + "/" + ent->d_name;
        struct stat st {};
        if (::lstat(child.c_str(), &st) != 0) {
            continue;
        }
        if (S_ISLNK(st.st_mode)) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            subdirs.push_back(std::move(child));
        } else if (S_ISREG(st.st_mode)) {
            stats.dot_git_files++;
            if (st.st_size > 0) {
                stats.dot_git_bytes += static_cast<uint64_t>(st.st_size);
            }
            if (early_stop_bytes > 0 && stats.dot_git_bytes >= early_stop_bytes) {
                stats.exceeded_scan_cap = true;
                break;
            }
        }
    }
    ::closedir(dir);

    for (const auto& sub : subdirs) {
        if (stats.exceeded_scan_cap) {
            break;
        }
        MeasureDirRecursiveNoFollow(sub, early_stop_bytes, stats);
    }
}

} // namespace

std::string DotGitSizeStats::ToJson() const {
    std::ostringstream oss;
    oss << "{\"hasDotGit\":" << (has_dot_git ? "true" : "false")
        << ",\"isGitFile\":" << (is_git_file ? "true" : "false")
        << ",\"dotGitBytes\":" << dot_git_bytes
        << ",\"dotGitFiles\":" << dot_git_files
        << ",\"exceededScanCap\":" << (exceeded_scan_cap ? "true" : "false")
        << "}";
    return oss.str();
}

GitService& GitService::Instance() {
    static GitService inst;
    return inst;
}

GitService::~GitService() {
    std::lock_guard<std::mutex> lk(mu_);
    if (dl_handle_) {
        ::dlclose(dl_handle_);
        dl_handle_ = nullptr;
    }
}

void GitService::SetLibraryPathOverride(const std::string& so_path) {
    std::lock_guard<std::mutex> lk(mu_);
    if (dl_handle_) {
        ::dlclose(dl_handle_);
        dl_handle_ = nullptr;
    }
    library_override_ = so_path;
    load_attempted_ = false;
    loaded_ok_ = false;
    abi_version_ = 0;
    last_load_error_.clear();
    fn_ = FfiTable{};
}

bool GitService::EnsureLoadedLocked() {
    if (load_attempted_) {
        return loaded_ok_;
    }
    load_attempted_ = true;

#if defined(CODEREADER_HAS_GIT_FFI)
    if (library_override_.empty()) {
        fn_.abi_version = &cr_git_ffi_abi_version;
        fn_.free_string = &cr_git_free_string;
        fn_.inspect_repo = &cr_git_inspect_repo;
        fn_.list_commits = &cr_git_list_commits;
        fn_.get_commit_detail = &cr_git_get_commit_detail;
        fn_.diff_commit_file = &cr_git_diff_commit_file;
        fn_.diff_refs = &cr_git_diff_refs;
        fn_.working_tree_status = &cr_git_working_tree_status;
        fn_.diff_working_file = &cr_git_diff_working_file;
        fn_.read_blob_at_commit = &cr_git_read_blob_at_commit;
        fn_.blame_file = &cr_git_blame_file;

        abi_version_ = fn_.abi_version();
        if (abi_version_ != CR_GIT_FFI_ABI_VERSION) {
            last_load_error_ = "Incompatible libcodereader_git_ffi.so ABI version";
            fn_ = FfiTable{};
            return false;
        }

        loaded_ok_ = true;
        return true;
    }
#endif

    std::vector<std::string> candidates;
    if (!library_override_.empty()) {
        candidates.push_back(library_override_);
    } else {
        candidates.push_back("libcodereader_git_ffi.so");
    }

    for (const auto& path : candidates) {
        ::dlerror();
        void* h = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (h) {
            dl_handle_ = h;
            break;
        }
        const char* err = ::dlerror();
        if (err) {
            last_load_error_ = err;
        }
    }

    if (!dl_handle_) {
        if (last_load_error_.empty()) {
            last_load_error_ = "libcodereader_git_ffi.so not found";
        }
        return false;
    }

    auto resolve = [&](const char* sym) -> void* {
        return ::dlsym(dl_handle_, sym);
    };

    fn_.abi_version = reinterpret_cast<FfiTable::AbiVersionFn>(resolve("cr_git_ffi_abi_version"));
    fn_.free_string = reinterpret_cast<FfiTable::FreeStringFn>(resolve("cr_git_free_string"));
    fn_.inspect_repo = reinterpret_cast<FfiTable::InspectRepoFn>(resolve("cr_git_inspect_repo"));
    fn_.list_commits = reinterpret_cast<FfiTable::ListCommitsFn>(resolve("cr_git_list_commits"));
    fn_.get_commit_detail = reinterpret_cast<FfiTable::GetCommitDetailFn>(resolve("cr_git_get_commit_detail"));
    fn_.diff_commit_file = reinterpret_cast<FfiTable::DiffCommitFileFn>(resolve("cr_git_diff_commit_file"));
    fn_.diff_refs = reinterpret_cast<FfiTable::DiffRefsFn>(resolve("cr_git_diff_refs"));
    fn_.working_tree_status = reinterpret_cast<FfiTable::WorkingTreeStatusFn>(resolve("cr_git_working_tree_status"));
    fn_.diff_working_file = reinterpret_cast<FfiTable::DiffWorkingFileFn>(resolve("cr_git_diff_working_file"));
    fn_.read_blob_at_commit = reinterpret_cast<FfiTable::ReadBlobAtCommitFn>(resolve("cr_git_read_blob_at_commit"));
    fn_.blame_file = reinterpret_cast<FfiTable::BlameFileFn>(resolve("cr_git_blame_file"));

    const bool all_present =
        fn_.abi_version && fn_.free_string && fn_.inspect_repo && fn_.list_commits &&
        fn_.get_commit_detail && fn_.diff_commit_file && fn_.diff_refs &&
        fn_.working_tree_status && fn_.diff_working_file && fn_.read_blob_at_commit &&
        fn_.blame_file;

    if (!all_present) {
        last_load_error_ = "Missing required cr_git_* symbols in libcodereader_git_ffi.so";
        ::dlclose(dl_handle_);
        dl_handle_ = nullptr;
        fn_ = FfiTable{};
        return false;
    }

    abi_version_ = fn_.abi_version();
    if (abi_version_ != CR_GIT_FFI_ABI_VERSION) {
        last_load_error_ = "Incompatible libcodereader_git_ffi.so ABI version";
        ::dlclose(dl_handle_);
        dl_handle_ = nullptr;
        fn_ = FfiTable{};
        return false;
    }

    loaded_ok_ = true;
    return true;
}

bool GitService::IsRuntimeAvailable() {
    std::lock_guard<std::mutex> lk(mu_);
    return EnsureLoadedLocked();
}

uint32_t GitService::GetAbiVersion() {
    std::lock_guard<std::mutex> lk(mu_);
    if (!EnsureLoadedLocked()) {
        return 0;
    }
    return abi_version_;
}

std::string GitService::TakeFfiString(char* raw_ptr) const {
    if (!raw_ptr) {
        return "{\"ok\":false,\"errorMessage\":\"Git FFI returned NULL\"}";
    }
    std::string out(raw_ptr);
    if (fn_.free_string) {
        fn_.free_string(raw_ptr);
    }
    return out;
}

std::string GitService::BuildUnavailableJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":false,\"available\":false,\"errorMessage\":"
        << json::QuoteJsonString(
               last_load_error_.empty()
                   ? "Git FFI runtime (libcodereader_git_ffi.so) not bundled"
                   : last_load_error_)
        << "}";
    return oss.str();
}

DotGitSizeStats GitService::MeasureDotGitDirectory(
    const std::string& root_path,
    uint64_t early_stop_bytes) {
    DotGitSizeStats stats;
    if (root_path.empty()) {
        return stats;
    }
    std::string dot_git = (root_path.back() == '/') ? (root_path + ".git") : (root_path + "/.git");
    struct stat st {};
    if (::lstat(dot_git.c_str(), &st) != 0) {
        return stats;
    }
    if (S_ISREG(st.st_mode)) {
        stats.has_dot_git = true;
        stats.is_git_file = true;
        stats.dot_git_files = 1;
        stats.dot_git_bytes = st.st_size > 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
        return stats;
    }
    if (!S_ISDIR(st.st_mode)) {
        return stats;
    }
    stats.has_dot_git = true;
    MeasureDirRecursiveNoFollow(dot_git, early_stop_bytes, stats);
    return stats;
}

std::string GitService::InspectRepo(const std::string& root_path) {
    FfiTable::InspectRepoFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!EnsureLoadedLocked()) return BuildUnavailableJson();
        fn = fn_.inspect_repo;
    }
    return TakeFfiString(fn(root_path.c_str()));
}

std::string GitService::ListCommits(
    const std::string& root_path,
    const std::string& ref_or_oid,
    const std::string& rel_file_path,
    uint32_t skip,
    uint32_t limit) {
    FfiTable::ListCommitsFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!EnsureLoadedLocked()) return BuildUnavailableJson();
        fn = fn_.list_commits;
    }
    return TakeFfiString(fn(
        root_path.c_str(),
        ref_or_oid.empty() ? nullptr : ref_or_oid.c_str(),
        rel_file_path.empty() ? nullptr : rel_file_path.c_str(),
        skip,
        limit));
}

std::string GitService::GetCommitDetail(
    const std::string& root_path,
    const std::string& commit_oid) {
    FfiTable::GetCommitDetailFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!EnsureLoadedLocked()) return BuildUnavailableJson();
        fn = fn_.get_commit_detail;
    }
    return TakeFfiString(fn(root_path.c_str(), commit_oid.c_str()));
}

std::string GitService::DiffCommitFile(
    const std::string& root_path,
    const std::string& commit_oid,
    const std::string& rel_path,
    uint32_t context_lines) {
    FfiTable::DiffCommitFileFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!EnsureLoadedLocked()) return BuildUnavailableJson();
        fn = fn_.diff_commit_file;
    }
    return TakeFfiString(fn(root_path.c_str(), commit_oid.c_str(), rel_path.c_str(), context_lines));
}

std::string GitService::DiffRefs(
    const std::string& root_path,
    const std::string& base_ref_or_oid,
    const std::string& target_ref_or_oid,
    const std::string& rel_path,
    uint32_t context_lines) {
    FfiTable::DiffRefsFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!EnsureLoadedLocked()) return BuildUnavailableJson();
        fn = fn_.diff_refs;
    }
    return TakeFfiString(fn(
        root_path.c_str(),
        base_ref_or_oid.c_str(),
        target_ref_or_oid.c_str(),
        rel_path.empty() ? nullptr : rel_path.c_str(),
        context_lines));
}

std::string GitService::WorkingTreeStatus(
    const std::string& root_path,
    uint32_t max_entries) {
    FfiTable::WorkingTreeStatusFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!EnsureLoadedLocked()) return BuildUnavailableJson();
        fn = fn_.working_tree_status;
    }
    return TakeFfiString(fn(root_path.c_str(), max_entries));
}

std::string GitService::DiffWorkingFile(
    const std::string& root_path,
    const std::string& rel_path,
    uint32_t context_lines) {
    FfiTable::DiffWorkingFileFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!EnsureLoadedLocked()) return BuildUnavailableJson();
        fn = fn_.diff_working_file;
    }
    return TakeFfiString(fn(root_path.c_str(), rel_path.c_str(), context_lines));
}

std::string GitService::ReadBlobAtCommit(
    const std::string& root_path,
    const std::string& commit_oid,
    const std::string& rel_path,
    uint64_t max_bytes) {
    FfiTable::ReadBlobAtCommitFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!EnsureLoadedLocked()) return BuildUnavailableJson();
        fn = fn_.read_blob_at_commit;
    }
    return TakeFfiString(fn(root_path.c_str(), commit_oid.c_str(), rel_path.c_str(), max_bytes));
}

std::string GitService::BlameFile(
    const std::string& root_path,
    const std::string& rev_or_null,
    const std::string& rel_path,
    uint32_t max_commits) {
    FfiTable::BlameFileFn fn = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!EnsureLoadedLocked()) return BuildUnavailableJson();
        fn = fn_.blame_file;
    }
    return TakeFfiString(fn(
        root_path.c_str(),
        rev_or_null.empty() ? nullptr : rev_or_null.c_str(),
        rel_path.c_str(),
        max_commits));
}

} // namespace codereader::git
