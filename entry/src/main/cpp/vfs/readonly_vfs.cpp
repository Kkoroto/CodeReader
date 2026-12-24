#include "vfs/readonly_vfs.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

#include "common/fs_util.h"
#include "common/json_util.h"

namespace codereader::vfs {

namespace {

std::string StripTrailingSlashes(const std::string& path) {
    if (path.size() <= 1) return path;
    size_t end = path.size();
    while (end > 1 && path[end - 1] == '/') {
        --end;
    }
    return path.substr(0, end);
}

bool IsPathInsideRealRoot(const std::string& real_root, const std::string& real_target) {
    if (real_root == "/") {
        return !real_target.empty() && real_target[0] == '/';
    }
    if (real_target == real_root) {
        return true;
    }
    return real_target.size() > real_root.size() &&
           real_target.compare(0, real_root.size(), real_root) == 0 &&
           real_target[real_root.size()] == '/';
}

int CompareAsciiCaseInsensitive(const std::string& a, const std::string& b) {
    const size_t min_len = std::min(a.size(), b.size());
    for (size_t i = 0; i < min_len; ++i) {
        unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
        unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca < cb) return -1;
        if (ca > cb) return 1;
    }
    if (a.size() < b.size()) return -1;
    if (a.size() > b.size()) return 1;
    return std::strcmp(a.c_str(), b.c_str());
}

} // namespace

std::string ListDirResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false") << ",\"entries\":[";
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) oss << ',';
        const auto& e = entries[i];
        oss << "{\"name\":" << json::QuoteJsonString(e.name)
            << ",\"relPath\":" << json::QuoteJsonString(e.rel_path)
            << ",\"isDir\":" << (e.is_dir ? "true" : "false")
            << ",\"isSymlink\":" << (e.is_symlink ? "true" : "false")
            << ",\"sizeBytes\":" << e.size_bytes
            << ",\"mtimeNs\":" << json::QuoteJsonString(e.mtime_ns)
            << "}";
    }
    oss << "]";
    if (!ok && !error.empty()) {
        oss << ",\"error\":" << json::QuoteJsonString(error);
    }
    oss << "}";
    return oss.str();
}

std::string FileStatResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"exists\":" << (exists ? "true" : "false")
        << ",\"isDir\":" << (is_dir ? "true" : "false")
        << ",\"sizeBytes\":" << size_bytes
        << ",\"mtimeNs\":" << json::QuoteJsonString(mtime_ns)
        << "}";
    return oss.str();
}

bool ReadOnlyVfs::ResolveSafeChildPath(
    const std::string& root_path,
    const std::string& rel_path,
    std::string& out_full_path,
    std::string& out_clean_rel) {
    out_full_path.clear();
    out_clean_rel.clear();
    if (root_path.empty()) {
        return false;
    }
    for (char c : root_path) {
        if (c == '\0') return false;
    }
    std::string clean_root = StripTrailingSlashes(root_path);

    if (!rel_path.empty()) {
        if (rel_path[0] == '/' || rel_path[0] == '\\') {
            return false;
        }
        std::vector<std::string> parts;
        std::string cur;
        for (size_t i = 0; i < rel_path.size(); ++i) {
            unsigned char uc = static_cast<unsigned char>(rel_path[i]);
            if (uc < 0x20 || rel_path[i] == '\\') {
                return false;
            }
            if (rel_path[i] == '/') {
                if (!cur.empty()) {
                    if (cur == "..") {
                        return false;
                    }
                    if (cur != ".") {
                        parts.push_back(cur);
                    }
                    cur.clear();
                }
            } else {
                cur.push_back(rel_path[i]);
            }
        }
        if (!cur.empty()) {
            if (cur == "..") {
                return false;
            }
            if (cur != ".") {
                parts.push_back(cur);
            }
        }
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0) out_clean_rel.push_back('/');
            out_clean_rel += parts[i];
        }
    }

    if (out_clean_rel.empty()) {
        out_full_path = clean_root;
    } else {
        out_full_path = (clean_root == "/") ? ("/" + out_clean_rel) : (clean_root + "/" + out_clean_rel);
    }

    // Verify resolved real path does not escape root_path through symlinks when target exists.
    char* real_root_c = ::realpath(clean_root.c_str(), nullptr);
    if (real_root_c) {
        std::string real_root(real_root_c);
        std::free(real_root_c);
        char* real_target_c = ::realpath(out_full_path.c_str(), nullptr);
        if (real_target_c) {
            std::string real_target(real_target_c);
            std::free(real_target_c);
            if (!IsPathInsideRealRoot(real_root, real_target)) {
                out_full_path.clear();
                out_clean_rel.clear();
                return false;
            }
        }
    }
    return true;
}

ListDirResult ReadOnlyVfs::ListDirectoryZeroExclusion(
    const std::string& root_path,
    const std::string& rel_dir_path) {
    ListDirResult res;
    std::string full_dir;
    std::string clean_rel;
    if (!ResolveSafeChildPath(root_path, rel_dir_path, full_dir, clean_rel)) {
        res.error = "Unsafe or invalid directory path";
        return res;
    }

    struct stat dir_st {};
    if (::stat(full_dir.c_str(), &dir_st) != 0 || !S_ISDIR(dir_st.st_mode)) {
        res.error = "Target is not an accessible directory";
        return res;
    }

    DIR* dir = ::opendir(full_dir.c_str());
    if (!dir) {
        res.error = "Failed to open directory";
        return res;
    }

    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        DirEntryInfo item;
        item.name = ent->d_name;
        item.rel_path = clean_rel.empty() ? item.name : (clean_rel + "/" + item.name);

        std::string child_full = (full_dir == "/") ? ("/" + item.name) : (full_dir + "/" + item.name);
        struct stat st {};
        if (::lstat(child_full.c_str(), &st) == 0) {
            item.is_symlink = S_ISLNK(st.st_mode);
            item.is_dir = S_ISDIR(st.st_mode);
            item.size_bytes = st.st_size >= 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
            item.mtime_ns = fs::FormatMtimeNs(st);
        }
        res.entries.push_back(std::move(item));
    }
    ::closedir(dir);

    std::stable_sort(res.entries.begin(), res.entries.end(), [](const DirEntryInfo& a, const DirEntryInfo& b) {
        if (a.is_dir != b.is_dir) {
            return a.is_dir > b.is_dir;
        }
        return CompareAsciiCaseInsensitive(a.name, b.name) < 0;
    });

    res.ok = true;
    return res;
}

FileStatResult ReadOnlyVfs::StatFileReadOnly(
    const std::string& root_path,
    const std::string& rel_file_path) {
    FileStatResult res;
    std::string full_path;
    std::string clean_rel;
    if (!ResolveSafeChildPath(root_path, rel_file_path, full_path, clean_rel)) {
        return res;
    }
    struct stat st {};
    if (::stat(full_path.c_str(), &st) != 0) {
        return res;
    }
    res.exists = true;
    res.is_dir = S_ISDIR(st.st_mode);
    res.size_bytes = st.st_size >= 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
    res.mtime_ns = fs::FormatMtimeNs(st);
    return res;
}

int ReadOnlyVfs::OpenReadOnlyFd(const std::string& full_file_path) {
    if (full_file_path.empty()) return -1;
    return ::open(full_file_path.c_str(), O_RDONLY | O_CLOEXEC);
}

} // namespace codereader::vfs
