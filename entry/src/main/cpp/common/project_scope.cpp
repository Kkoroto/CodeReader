#include "common/project_scope.h"

#include <algorithm>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include "vfs/readonly_vfs.h"

namespace codereader::common {

namespace {

bool IsPrintableAsciiByte(uint8_t b) {
    return (b >= 0x20 && b <= 0x7E) || b == '\t' || b == '\n' || b == '\r';
}

bool GlobSegmentMatch(const char* pat, size_t plen, const char* str, size_t slen) {
    size_t pi = 0, si = 0;
    size_t star_p = std::string::npos, star_s = 0;
    while (si < slen) {
        if (pi < plen && (pat[pi] == '?' || pat[pi] == str[si])) {
            pi++;
            si++;
        } else if (pi < plen && pat[pi] == '*') {
            star_p = pi++;
            star_s = si;
        } else if (star_p != std::string::npos) {
            pi = star_p + 1;
            si = ++star_s;
        } else {
            return false;
        }
    }
    while (pi < plen && pat[pi] == '*') {
        pi++;
    }
    return pi == plen;
}

std::vector<std::string> SplitPathSegments(const std::string& p) {
    std::vector<std::string> segs;
    size_t start = 0;
    while (start <= p.size()) {
        size_t slash = p.find('/', start);
        if (slash == std::string::npos) {
            if (start < p.size()) segs.push_back(p.substr(start));
            break;
        }
        if (slash > start) segs.push_back(p.substr(start, slash - start));
        start = slash + 1;
    }
    return segs;
}

bool MatchSegmentsWithDoubleStar(
    const std::vector<std::string>& pat_segs,
    size_t pi,
    const std::vector<std::string>& path_segs,
    size_t si) {
    while (pi < pat_segs.size()) {
        if (pat_segs[pi] == "**") {
            while (pi + 1 < pat_segs.size() && pat_segs[pi + 1] == "**") {
                pi++;
            }
            if (pi + 1 == pat_segs.size()) {
                return true;
            }
            for (size_t k = si; k <= path_segs.size(); ++k) {
                if (MatchSegmentsWithDoubleStar(pat_segs, pi + 1, path_segs, k)) {
                    return true;
                }
            }
            return false;
        }
        if (si >= path_segs.size()) {
            return false;
        }
        if (!GlobSegmentMatch(pat_segs[pi].data(), pat_segs[pi].size(),
                              path_segs[si].data(), path_segs[si].size())) {
            return false;
        }
        pi++;
        si++;
    }
    return si == path_segs.size();
}

void AppendUtf8Cp(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

void SanitizeUtf8AndNormalizeLf(const std::string& raw, std::string& out, bool& out_has_warning) {
    out.clear();
    out.reserve(raw.size());
    out_has_warning = false;

    const size_t n = raw.size();
    size_t i = 0;
    while (i < n) {
        uint8_t b0 = static_cast<uint8_t>(raw[i]);
        if (b0 < 0x80) {
            if (b0 == '\r') {
                out.push_back('\n');
                if (i + 1 < n && raw[i + 1] == '\n') {
                    ++i;
                }
            } else {
                out.push_back(static_cast<char>(b0));
            }
            ++i;
        } else if (b0 >= 0xC2 && b0 <= 0xDF && i + 1 < n &&
                   (static_cast<uint8_t>(raw[i + 1]) & 0xC0) == 0x80) {
            out.append(raw.data() + i, 2);
            i += 2;
        } else if (b0 >= 0xE0 && b0 <= 0xEF && i + 2 < n &&
                   (static_cast<uint8_t>(raw[i + 1]) & 0xC0) == 0x80 &&
                   (static_cast<uint8_t>(raw[i + 2]) & 0xC0) == 0x80 &&
                   !(b0 == 0xE0 && static_cast<uint8_t>(raw[i + 1]) < 0xA0) &&
                   !(b0 == 0xED && static_cast<uint8_t>(raw[i + 1]) >= 0xA0)) {
            if (b0 == 0xEF && static_cast<uint8_t>(raw[i + 1]) == 0xBF &&
                static_cast<uint8_t>(raw[i + 2]) == 0xBD) {
                out_has_warning = true;
            }
            out.append(raw.data() + i, 3);
            i += 3;
        } else if (b0 >= 0xF0 && b0 <= 0xF4 && i + 3 < n &&
                   (static_cast<uint8_t>(raw[i + 1]) & 0xC0) == 0x80 &&
                   (static_cast<uint8_t>(raw[i + 2]) & 0xC0) == 0x80 &&
                   (static_cast<uint8_t>(raw[i + 3]) & 0xC0) == 0x80 &&
                   !(b0 == 0xF0 && static_cast<uint8_t>(raw[i + 1]) < 0x90) &&
                   !(b0 == 0xF4 && static_cast<uint8_t>(raw[i + 1]) >= 0x90)) {
            out.append(raw.data() + i, 4);
            i += 4;
        } else {
            out_has_warning = true;
            AppendUtf8Cp(out, 0xFFFD);
            ++i;
        }
    }
}

int64_t StatMtimeNsInt64(const struct stat& st) {
#if defined(__APPLE__)
    return static_cast<int64_t>(st.st_mtimespec.tv_sec) * 1000000000LL +
           static_cast<int64_t>(st.st_mtimespec.tv_nsec);
#else
    return static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000LL +
           static_cast<int64_t>(st.st_mtim.tv_nsec);
#endif
}

bool WalkDirImpl(
    const std::string& full_dir,
    const std::string& rel_dir,
    bool use_exclusions,
    bool allow_dot_git,
    const bridge::CancelToken& cancel_token,
    std::vector<GitignoreRuleSet>& gitignore_stack,
    const std::function<bool(const ScopedFileEntry&)>& on_file) {
    if (cancel_token && cancel_token->load(std::memory_order_relaxed)) {
        return false;
    }

    DIR* dir = ::opendir(full_dir.c_str());
    if (!dir) return true;

    bool pushed_gitignore = false;
    if (use_exclusions) {
        std::string gi_path = (full_dir == "/") ? "/.gitignore" : (full_dir + "/.gitignore");
        struct stat gi_st {};
        if (::lstat(gi_path.c_str(), &gi_st) == 0 && S_ISREG(gi_st.st_mode)) {
            GitignoreRuleSet rs = ParseGitignoreFile(gi_path, rel_dir);
            if (!rs.rules.empty()) {
                gitignore_stack.push_back(std::move(rs));
                pushed_gitignore = true;
            }
        }
    }

    struct ChildEntry {
        std::string name;
        std::string full_path;
        std::string rel_path;
        bool is_dir = false;
        bool is_reg = false;
        uint64_t size_bytes = 0;
        int64_t mtime_ns = 0;
    };
    std::vector<ChildEntry> children;

    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        std::string name = ent->d_name;
        std::string child_full = (full_dir == "/") ? ("/" + name) : (full_dir + "/" + name);
        struct stat st {};
        if (::lstat(child_full.c_str(), &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue; // never follow symlinks outside sandbox

        ChildEntry ce;
        ce.name = std::move(name);
        ce.full_path = std::move(child_full);
        ce.rel_path = rel_dir.empty() ? ce.name : (rel_dir + "/" + ce.name);
        ce.is_dir = S_ISDIR(st.st_mode);
        ce.is_reg = S_ISREG(st.st_mode);
        if (ce.is_reg) {
            ce.size_bytes = st.st_size >= 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
            ce.mtime_ns = StatMtimeNsInt64(st);
        }
        if (ce.is_dir || ce.is_reg) {
            children.push_back(std::move(ce));
        }
    }
    ::closedir(dir);

    std::sort(children.begin(), children.end(), [](const ChildEntry& a, const ChildEntry& b) {
        if (a.is_dir != b.is_dir) return a.is_dir < b.is_dir;
        return a.name < b.name;
    });

    const auto& excluded = DefaultExcludedDirs();
    bool keep_going = true;

    for (const auto& ch : children) {
        if (cancel_token && cancel_token->load(std::memory_order_relaxed)) {
            keep_going = false;
            break;
        }
        if (ch.is_dir) {
            if (use_exclusions) {
                if (excluded.find(ch.name) != excluded.end()) continue;
                if (IsIgnoredByGitignoreStack(gitignore_stack, ch.rel_path, ch.name, true)) continue;
            } else {
                if (!allow_dot_git && ch.name == ".git") continue;
            }
            if (!WalkDirImpl(ch.full_path, ch.rel_path, use_exclusions, allow_dot_git,
                             cancel_token, gitignore_stack, on_file)) {
                keep_going = false;
                break;
            }
        } else if (ch.is_reg) {
            if (use_exclusions) {
                if (IsIgnoredByGitignoreStack(gitignore_stack, ch.rel_path, ch.name, false)) continue;
            }
            ScopedFileEntry fe;
            fe.name = ch.name;
            fe.full_path = ch.full_path;
            fe.rel_path = ch.rel_path;
            fe.size_bytes = ch.size_bytes;
            fe.mtime_ns = ch.mtime_ns;
            if (!on_file(fe)) {
                keep_going = false;
                break;
            }
        }
    }

    if (pushed_gitignore) {
        gitignore_stack.pop_back();
    }
    return keep_going;
}

} // namespace

const std::unordered_set<std::string>& DefaultExcludedDirs() {
    static const std::unordered_set<std::string> kDirs = {
        ".git", "node_modules", "oh_modules", "build", "dist", "target",
        "vendor", ".godot", "bin", "obj", "out", "CMakeFiles",
        "__pycache__", ".gradle", ".idea", ".vscode", ".vs", ".hvigor"
    };
    return kDirs;
}

std::string FoldAsciiLower(const std::string& s) {
    std::string out = s;
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

GitignoreRuleSet ParseGitignoreFile(const std::string& full_gitignore_path, const std::string& base_rel) {
    GitignoreRuleSet rs;
    rs.base_rel = base_rel;

    int fd = vfs::ReadOnlyVfs::OpenReadOnlyFd(full_gitignore_path);
    if (fd < 0) return rs;

    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 1024 * 1024) {
        ::close(fd);
        return rs;
    }

    std::string content(static_cast<size_t>(st.st_size), '\0');
    size_t off = 0;
    while (off < content.size()) {
        ssize_t nr = ::read(fd, content.data() + off, content.size() - off);
        if (nr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (nr == 0) break;
        off += static_cast<size_t>(nr);
    }
    content.resize(off);
    ::close(fd);

    size_t pos = 0;
    while (pos < content.size()) {
        size_t eol = content.find('\n', pos);
        if (eol == std::string::npos) eol = content.size();
        std::string line = content.substr(pos, eol - pos);
        pos = (eol < content.size()) ? (eol + 1) : content.size();

        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
            if (line.size() >= 2 && line[line.size() - 2] == '\\') {
                line[line.size() - 2] = line.back();
                line.pop_back();
                break;
            }
            line.pop_back();
        }
        if (line.empty()) continue;
        if (line[0] == '#') continue;
        if (line.size() >= 2 && line[0] == '\\' && (line[1] == '#' || line[1] == '!')) {
            line.erase(0, 1);
        }

        GitignoreRule rule;
        if (line[0] == '!') {
            rule.negated = true;
            line.erase(0, 1);
        }
        if (line.empty()) continue;

        if (line.back() == '/') {
            rule.dir_only = true;
            while (!line.empty() && line.back() == '/') {
                line.pop_back();
            }
        }
        if (line.empty()) continue;

        if (line.front() == '/') {
            rule.anchored = true;
            while (!line.empty() && line.front() == '/') {
                line.erase(0, 1);
            }
        } else if (line.find('/') != std::string::npos) {
            rule.anchored = true;
        }
        if (line.empty()) continue;

        rule.pattern = std::move(line);
        rs.rules.push_back(std::move(rule));
    }
    return rs;
}

bool IsIgnoredByGitignoreStack(
    const std::vector<GitignoreRuleSet>& stack,
    const std::string& rel_path,
    const std::string& basename,
    bool is_dir) {
    bool ignored = false;
    for (const auto& rs : stack) {
        std::string rel_from_base;
        if (rs.base_rel.empty()) {
            rel_from_base = rel_path;
        } else if (rel_path.size() > rs.base_rel.size() &&
                   rel_path.compare(0, rs.base_rel.size(), rs.base_rel) == 0 &&
                   rel_path[rs.base_rel.size()] == '/') {
            rel_from_base = rel_path.substr(rs.base_rel.size() + 1);
        } else {
            continue;
        }

        std::vector<std::string> path_segs;
        bool segs_built = false;

        for (const auto& rule : rs.rules) {
            if (rule.dir_only && !is_dir) {
                continue;
            }
            bool matched = false;
            if (!rule.anchored && rule.pattern.find("**") == std::string::npos) {
                matched = GlobSegmentMatch(rule.pattern.data(), rule.pattern.size(),
                                           basename.data(), basename.size());
            } else {
                if (!segs_built) {
                    path_segs = SplitPathSegments(rel_from_base);
                    segs_built = true;
                }
                std::vector<std::string> pat_segs = SplitPathSegments(rule.pattern);
                matched = MatchSegmentsWithDoubleStar(pat_segs, 0, path_segs, 0);
            }
            if (matched) {
                ignored = !rule.negated;
            }
        }
    }
    return ignored;
}

bool WalkScopedFiles(
    const std::string& start_full_dir,
    const std::string& start_rel_dir,
    bool use_exclusions,
    bool allow_dot_git,
    const bridge::CancelToken& cancel_token,
    const std::function<bool(const ScopedFileEntry&)>& on_file) {
    std::vector<GitignoreRuleSet> gitignore_stack;
    return WalkDirImpl(start_full_dir, start_rel_dir, use_exclusions, allow_dot_git,
                       cancel_token, gitignore_stack, on_file);
}

bool DetectBomlessUtf16(const uint8_t* data, size_t sample_len, bool& out_le) {
    if (sample_len < 8 || (sample_len % 2) != 0) return false;
    if ((data[0] == 0x7F && data[1] == 'E' && data[2] == 'L' && data[3] == 'F') ||
        (data[0] == 'P' && data[1] == 'K' && data[2] == 0x03 && data[3] == 0x04)) {
        return false;
    }
    size_t even_zeros = 0, odd_zeros = 0, valid_le = 0, valid_be = 0;
    size_t pairs = sample_len / 2;
    for (size_t i = 0; i < pairs; ++i) {
        uint8_t b0 = data[2 * i], b1 = data[2 * i + 1];
        if (b0 == 0 && b1 == 0) return false;
        if (b0 == 0) { even_zeros++; if (IsPrintableAsciiByte(b1)) valid_be++; }
        if (b1 == 0) { odd_zeros++; if (IsPrintableAsciiByte(b0)) valid_le++; }
    }
    if (odd_zeros >= (pairs * 3) / 5 && even_zeros == 0 && valid_le == odd_zeros) {
        out_le = true;
        return true;
    }
    if (even_zeros >= (pairs * 3) / 5 && odd_zeros == 0 && valid_be == even_zeros) {
        out_le = false;
        return true;
    }
    return false;
}

bool HasBinarySignature(const uint8_t* data, size_t len, bool check_ctrl) {
    size_t ctrl = 0;
    for (size_t i = 0; i < len; ++i) {
        uint8_t b = data[i];
        if (b == 0x00) return true;
        if (check_ctrl && (b < 0x09 || (b > 0x0D && b < 0x20 && b != 0x1B))) {
            ctrl++;
        }
    }
    return check_ctrl && len >= 32 && ctrl * 10 > len * 3;
}

void DecodeUtf16ToUtf8(const uint8_t* data, size_t len, bool le, std::string& out) {
    out.clear();
    out.reserve(len);
    size_t i = 0;
    while (i + 1 < len) {
        uint16_t u1 = le ? static_cast<uint16_t>(data[i] | (data[i + 1] << 8))
                         : static_cast<uint16_t>((data[i] << 8) | data[i + 1]);
        i += 2;
        if (u1 >= 0xD800 && u1 <= 0xDBFF && i + 1 < len) {
            uint16_t u2 = le ? static_cast<uint16_t>(data[i] | (data[i + 1] << 8))
                             : static_cast<uint16_t>((data[i] << 8) | data[i + 1]);
            if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                i += 2;
                uint32_t cp = 0x10000U + (((u1 - 0xD800U) << 10) | (u2 - 0xDC00U));
                AppendUtf8Cp(out, cp);
                continue;
            }
        }
        AppendUtf8Cp(out, (u1 >= 0xD800 && u1 <= 0xDFFF) ? 0xFFFD : u1);
    }
}

DecodedSourceFile ReadSourceFileForSemanticReadOnly(const std::string& full_path, uint64_t max_bytes) {
    DecodedSourceFile res;
    int fd = vfs::ReadOnlyVfs::OpenReadOnlyFd(full_path);
    if (fd < 0) {
        res.not_found = true;
        return res;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        res.not_found = true;
        return res;
    }
    res.file_size_bytes = st.st_size >= 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
    res.mtime_ns = StatMtimeNsInt64(st);
    if (res.file_size_bytes > max_bytes) {
        ::close(fd);
        res.oversize_for_tier1 = true;
        return res;
    }
    if (res.file_size_bytes == 0) {
        ::close(fd);
        res.ok = true;
        return res;
    }

    std::vector<uint8_t> raw(static_cast<size_t>(res.file_size_bytes));
    size_t got = 0;
    while (got < raw.size()) {
        ssize_t nr = ::read(fd, raw.data() + got, raw.size() - got);
        if (nr < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return res;
        }
        if (nr == 0) break;
        got += static_cast<size_t>(nr);
    }
    ::close(fd);
    raw.resize(got);
    if (raw.empty()) {
        res.ok = true;
        return res;
    }

    size_t bom_off = 0;
    bool is_utf16 = false;
    bool utf16_le = true;
    if (raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) {
        bom_off = 3;
    } else if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        bom_off = 2;
        is_utf16 = true;
        utf16_le = true;
    } else if (raw.size() >= 2 && raw[0] == 0xFE && raw[1] == 0xFF) {
        bom_off = 2;
        is_utf16 = true;
        utf16_le = false;
    } else if (DetectBomlessUtf16(raw.data(), std::min<size_t>(raw.size(), 8192) & ~static_cast<size_t>(1), utf16_le)) {
        is_utf16 = true;
    } else if (HasBinarySignature(raw.data(), raw.size(), true)) {
        res.is_binary = true;
        return res;
    }

    if (is_utf16) {
        std::string decoded;
        DecodeUtf16ToUtf8(raw.data() + bom_off, raw.size() - bom_off, utf16_le, decoded);
        SanitizeUtf8AndNormalizeLf(decoded, res.utf8_normalized, res.has_encoding_warning);
    } else {
        std::string raw_utf8(reinterpret_cast<const char*>(raw.data() + bom_off), raw.size() - bom_off);
        SanitizeUtf8AndNormalizeLf(raw_utf8, res.utf8_normalized, res.has_encoding_warning);
    }

    res.ok = true;
    return res;
}

} // namespace codereader::common
