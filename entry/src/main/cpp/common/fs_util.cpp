#include "common/fs_util.h"

#include <atomic>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

namespace codereader::fs {

bool PathExists(const std::string& path) {
    if (path.empty()) return false;
    struct stat st {};
    return ::lstat(path.c_str(), &st) == 0;
}

bool IsDirectoryNoFollow(const std::string& path) {
    if (path.empty()) return false;
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) return false;
    return S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode);
}

bool IsSafeSingleSegment(const std::string& name) {
    if (name.empty() || name.size() > 255) return false;
    if (name == "." || name == "..") return false;
    for (unsigned char c : name) {
        if (c == '/' || c == '\\' || c < 0x20) {
            return false;
        }
    }
    return true;
}

std::string SanitizeTokenForFilename(const std::string& token) {
    std::string out;
    out.reserve(token.size());
    for (unsigned char c : token) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
        if (out.size() >= 96) break;
    }
    if (out.empty()) return "task";
    return out;
}

bool MkdirRecursive(const std::string& dir_path) {
    if (dir_path.empty()) return false;
    std::string cur;
    cur.reserve(dir_path.size());
    for (size_t i = 0; i < dir_path.size(); ++i) {
        char c = dir_path[i];
        cur.push_back(c);
        if ((c == '/' && i > 0) || i + 1 == dir_path.size()) {
            if (cur == "/") continue;
            struct stat st {};
            if (::lstat(cur.c_str(), &st) == 0) {
                if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
                    return false;
                }
            } else if (::mkdir(cur.c_str(), 0700) != 0 && errno != EEXIST) {
                return false;
            }
        }
    }
    return true;
}

bool RemoveAllRecursive(const std::string& path) {
    if (path.empty()) return false;
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) {
        return errno == ENOENT;
    }
    if (!S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) {
        return ::unlink(path.c_str()) == 0 || errno == ENOENT;
    }
    DIR* dir = ::opendir(path.c_str());
    if (!dir) {
        return false;
    }
    bool ok = true;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        std::string child = path + "/" + ent->d_name;
        if (!RemoveAllRecursive(child)) {
            ok = false;
        }
    }
    ::closedir(dir);
    if (::rmdir(path.c_str()) != 0 && errno != ENOENT) {
        ok = false;
    }
    return ok;
}

uint64_t ComputeDirSizeBytes(const std::string& dir_path) {
    struct stat st {};
    if (::lstat(dir_path.c_str(), &st) != 0) {
        return 0;
    }
    if (S_ISLNK(st.st_mode)) {
        return 0;
    }
    if (S_ISREG(st.st_mode)) {
        return st.st_size > 0 ? static_cast<uint64_t>(st.st_size) : 0;
    }
    if (!S_ISDIR(st.st_mode)) {
        return 0;
    }
    DIR* dir = ::opendir(dir_path.c_str());
    if (!dir) {
        return 0;
    }
    uint64_t total = 0;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        total += ComputeDirSizeBytes(dir_path + "/" + ent->d_name);
    }
    ::closedir(dir);
    return total;
}

bool AtomicWriteFile(const std::string& target_path, const std::string& content) {
    if (target_path.empty()) return false;
    size_t slash = target_path.find_last_of('/');
    if (slash != std::string::npos && slash > 0) {
        if (!MkdirRecursive(target_path.substr(0, slash))) {
            return false;
        }
    }
    static std::atomic<uint64_t> tmp_seq{1};
    uint64_t seq = tmp_seq.fetch_add(1, std::memory_order_relaxed);
    std::string tmp_path = target_path + ".tmp_" +
                           std::to_string(static_cast<uint64_t>(::getpid())) + "_" +
                           std::to_string(seq);

    int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    size_t off = 0;
    bool write_ok = true;
    while (off < content.size()) {
        ssize_t nw = ::write(fd, content.data() + off, content.size() - off);
        if (nw <= 0) {
            if (nw < 0 && errno == EINTR) continue;
            write_ok = false;
            break;
        }
        off += static_cast<size_t>(nw);
    }
    if (write_ok) {
        ::fsync(fd);
    }
    if (::close(fd) != 0) {
        write_ok = false;
    }
    if (!write_ok) {
        ::unlink(tmp_path.c_str());
        return false;
    }
    if (::rename(tmp_path.c_str(), target_path.c_str()) != 0) {
        ::unlink(tmp_path.c_str());
        return false;
    }
    return true;
}

bool ReadFileStringReadOnly(const std::string& file_path, std::string& out_content, size_t max_bytes) {
    out_content.clear();
    int fd = ::open(file_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return false;
    }
    if (st.st_size < 0 || static_cast<uint64_t>(st.st_size) > max_bytes) {
        ::close(fd);
        return false;
    }
    size_t size = static_cast<size_t>(st.st_size);
    out_content.resize(size);
    size_t off = 0;
    while (off < size) {
        ssize_t nr = ::read(fd, out_content.data() + off, size - off);
        if (nr < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            out_content.clear();
            return false;
        }
        if (nr == 0) break;
        off += static_cast<size_t>(nr);
    }
    ::close(fd);
    out_content.resize(off);
    return true;
}

std::string FormatMtimeNs(const struct stat& st) {
    int64_t sec = static_cast<int64_t>(st.st_mtim.tv_sec);
    int64_t nsec = static_cast<int64_t>(st.st_mtim.tv_nsec);
    int64_t total_ns = sec * 1000000000LL + nsec;
    return std::to_string(total_ns);
}

} // namespace codereader::fs
