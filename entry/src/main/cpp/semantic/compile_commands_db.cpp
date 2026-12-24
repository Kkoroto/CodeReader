#include "semantic/compile_commands_db.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <sys/stat.h>

#include "common/fs_util.h"
#include "common/project_scope.h"
#include "vfs/readonly_vfs.h"

namespace codereader::semantic {

namespace {

std::string AsciiLower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string NormalizeSlashesAndDots(const std::string& raw) {
    if (raw.empty()) return "";
    std::string s = raw;
    for (char& c : s) {
        if (c == '\\') c = '/';
    }

    bool is_unix_abs = (s[0] == '/');
    std::string win_drive;
    size_t start_idx = 0;
    if (!is_unix_abs && s.size() >= 2 &&
        std::isalpha(static_cast<unsigned char>(s[0])) && s[1] == ':') {
        win_drive = s.substr(0, 2);
        start_idx = 2;
        if (start_idx < s.size() && s[start_idx] == '/') {
            start_idx++;
        }
    }

    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = start_idx; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == '/') {
            if (!cur.empty()) {
                if (cur == ".") {
                    // skip
                } else if (cur == "..") {
                    if (!parts.empty() && parts.back() != "..") {
                        parts.pop_back();
                    } else if (!is_unix_abs && win_drive.empty()) {
                        parts.push_back("..");
                    }
                } else {
                    parts.push_back(cur);
                }
                cur.clear();
            }
        } else {
            cur.push_back(s[i]);
        }
    }

    std::string out;
    if (is_unix_abs) {
        out = "/";
    } else if (!win_drive.empty()) {
        out = win_drive + "/";
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('/');
        out += parts[i];
    }
    return out;
}

bool IsAbsolutePathLike(const std::string& norm) {
    if (norm.empty()) return false;
    if (norm[0] == '/') return true;
    return norm.size() >= 3 &&
           std::isalpha(static_cast<unsigned char>(norm[0])) &&
           norm[1] == ':' && norm[2] == '/';
}

std::string JoinAndNormalize(const std::string& base, const std::string& rel) {
    std::string n_rel = NormalizeSlashesAndDots(rel);
    if (n_rel.empty()) return NormalizeSlashesAndDots(base);
    if (IsAbsolutePathLike(n_rel) || base.empty()) {
        return n_rel;
    }
    std::string n_base = NormalizeSlashesAndDots(base);
    if (n_base == "/") {
        return NormalizeSlashesAndDots("/" + n_rel);
    }
    return NormalizeSlashesAndDots(n_base + "/" + n_rel);
}

std::string BasenameOf(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    return (slash == std::string::npos) ? path : path.substr(slash + 1);
}

std::string DirnameRel(const std::string& rel_path) {
    size_t slash = rel_path.find_last_of('/');
    return (slash == std::string::npos) ? "" : rel_path.substr(0, slash);
}

std::string ExtensionLower(const std::string& path) {
    std::string base = BasenameOf(path);
    size_t dot = base.find_last_of('.');
    if (dot == std::string::npos) return "";
    return AsciiLower(base.substr(dot));
}

std::string StemOf(const std::string& path) {
    std::string base = BasenameOf(path);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

bool IsHeaderExtension(const std::string& ext_lower) {
    return ext_lower == ".h" || ext_lower == ".hpp" || ext_lower == ".hh" ||
           ext_lower == ".hxx" || ext_lower == ".ipp" || ext_lower == ".tpp" ||
           ext_lower == ".inl";
}

bool IsCppExtension(const std::string& ext_lower) {
    return ext_lower == ".cpp" || ext_lower == ".cc" || ext_lower == ".cxx" ||
           ext_lower == ".hpp" || ext_lower == ".hh" || ext_lower == ".hxx" ||
           ext_lower == ".ipp" || ext_lower == ".tpp" || ext_lower == ".inl";
}

bool IsSourceFileExtension(const std::string& ext_lower) {
    return ext_lower == ".c" || ext_lower == ".cpp" || ext_lower == ".cc" ||
           ext_lower == ".cxx" || ext_lower == ".m" || ext_lower == ".mm" ||
           ext_lower == ".s";
}

bool IsRegularFileNoFollow(const std::string& full_path) {
    if (full_path.empty()) return false;
    struct stat st {};
    if (::lstat(full_path.c_str(), &st) != 0) return false;
    return S_ISREG(st.st_mode);
}

bool IsInsideRoot(const std::string& root_path, const std::string& candidate, std::string* out_rel = nullptr) {
    if (root_path.empty() || candidate.empty()) return false;
    if (candidate == root_path) {
        if (out_rel) out_rel->clear();
        return true;
    }
    std::string prefix = (root_path == "/") ? "/" : (root_path + "/");
    if (candidate.size() > prefix.size() &&
        candidate.compare(0, prefix.size(), prefix) == 0) {
        if (out_rel) *out_rel = candidate.substr(prefix.size());
        return true;
    }
    return false;
}

bool IsSystemHostDir(const std::string& norm_path) {
    static const char* const kSysPrefixes[] = {
        "/usr/", "/lib/", "/lib64/", "/etc/", "/System/", "/Applications/"
    };
    if (norm_path == "/usr" || norm_path == "/lib" || norm_path == "/lib64") return true;
    for (const char* p : kSysPrefixes) {
        size_t plen = std::strlen(p);
        if (norm_path.size() >= plen && norm_path.compare(0, plen, p) == 0) {
            return true;
        }
    }
    return false;
}

size_t CountSharedPrefixSegments(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return 0;
    size_t i = (a[0] == '/' && b[0] == '/') ? 1 : 0;
    size_t segs = 0;
    size_t min_len = std::min(a.size(), b.size());
    while (i < min_len) {
        size_t na = a.find('/', i);
        size_t nb = b.find('/', i);
        size_t ea = (na == std::string::npos) ? a.size() : na;
        size_t eb = (nb == std::string::npos) ? b.size() : nb;
        if (ea - i != eb - i || a.compare(i, ea - i, b, i, eb - i) != 0) {
            break;
        }
        segs++;
        if (na == std::string::npos || nb == std::string::npos) {
            break;
        }
        i = na + 1;
    }
    return segs;
}

// Finds the longest suffix of norm_abs that exists as a real file/dir inside root_path.
bool MatchLongestSuffixInProject(
    const std::string& root_path,
    const std::string& norm_abs,
    bool require_regular_file,
    std::string& out_rel_path,
    std::string& out_foreign_prefix) {
    out_rel_path.clear();
    out_foreign_prefix.clear();
    if (root_path.empty() || norm_abs.empty()) return false;

    size_t search_from = 0;
    if (norm_abs[0] == '/') {
        search_from = 1;
    } else if (norm_abs.size() >= 3 &&
               std::isalpha(static_cast<unsigned char>(norm_abs[0])) &&
               norm_abs[1] == ':' && norm_abs[2] == '/') {
        search_from = 3;
    }

    size_t pos = search_from;
    while (pos < norm_abs.size()) {
        std::string cand_rel = norm_abs.substr(pos);
        if (!cand_rel.empty()) {
            std::string full_p;
            std::string clean_rel;
            if (vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, cand_rel, full_p, clean_rel)) {
                bool exists = require_regular_file ? IsRegularFileNoFollow(full_p) : fs::PathExists(full_p);
                if (exists) {
                    out_rel_path = clean_rel;
                    if (pos > 0) {
                        size_t prefix_end = (norm_abs[pos - 1] == '/') ? (pos - 1) : pos;
                        out_foreign_prefix = norm_abs.substr(0, prefix_end);
                    }
                    return true;
                }
            }
        }
        size_t next_slash = norm_abs.find('/', pos);
        if (next_slash == std::string::npos) break;
        pos = next_slash + 1;
    }
    return false;
}

std::string RemapPathWithPrefix(
    const std::string& raw_path,
    const std::string& entry_dir,
    const std::string& foreign_prefix,
    const std::string& root_path) {
    if (raw_path.empty() || root_path.empty()) return "";
    std::string norm = JoinAndNormalize(entry_dir, raw_path);
    if (norm.empty()) return "";

    std::string rel;
    if (IsInsideRoot(root_path, norm, &rel)) {
        std::string full_p;
        std::string clean_rel;
        if (vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, rel, full_p, clean_rel)) {
            return full_p;
        }
        return "";
    }

    if (!foreign_prefix.empty()) {
        std::string suffix;
        if (norm == foreign_prefix) {
            suffix.clear();
        } else {
            std::string fp_slash = (foreign_prefix == "/") ? "/" : (foreign_prefix + "/");
            if (norm.size() > fp_slash.size() && norm.compare(0, fp_slash.size(), fp_slash) == 0) {
                suffix = norm.substr(fp_slash.size());
            }
        }
        if (!suffix.empty() || norm == foreign_prefix) {
            std::string full_p;
            std::string clean_rel;
            if (vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, suffix, full_p, clean_rel)) {
                return full_p;
            }
        }
    }

    if (!IsSystemHostDir(norm)) {
        bool allow_suffix = foreign_prefix.empty() || CountSharedPrefixSegments(norm, foreign_prefix) >= 2;
        if (allow_suffix) {
            std::string matched_rel;
            std::string unused_prefix;
            if (MatchLongestSuffixInProject(root_path, norm, false, matched_rel, unused_prefix)) {
                std::string full_p;
                std::string clean_rel;
                if (vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, matched_rel, full_p, clean_rel)) {
                    return full_p;
                }
            }
        }
    }

    return "";
}

bool TryResolveRelativeCandidate(
    const std::string& root_path,
    const std::string& base_rel_dir,
    const std::string& rel_spelling,
    std::string& out_rel_path) {
    std::string combined = base_rel_dir.empty() ? rel_spelling : (base_rel_dir + "/" + rel_spelling);
    std::string norm = NormalizeSlashesAndDots(combined);
    if (norm.empty() || norm == ".." || norm.compare(0, 3, "../") == 0 || norm[0] == '/') {
        return false;
    }
    std::string full_p;
    std::string clean_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, norm, full_p, clean_rel)) {
        return false;
    }
    if (!IsRegularFileNoFollow(full_p)) {
        return false;
    }
    out_rel_path = clean_rel;
    return true;
}

// ----------------------------------------------------------------------------
// Fault-tolerant compile_commands.json parser
// ----------------------------------------------------------------------------
struct RawCompileEntry {
    std::string directory;
    std::string file;
    std::string command;
    std::vector<std::string> arguments;
    bool has_arguments = false;
};

void SkipJsonWs(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) {
        ++i;
    }
}

void AppendCodepointUtf8(std::string& out, uint32_t cp) {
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

bool ParseHex4Digits(const std::string& s, size_t pos, uint16_t& val) {
    if (pos + 4 > s.size()) return false;
    uint16_t v = 0;
    for (size_t k = 0; k < 4; ++k) {
        char c = s[pos + k];
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') d = 10 + (c - 'A');
        if (d < 0) return false;
        v = static_cast<uint16_t>((v << 4) | d);
    }
    val = v;
    return true;
}

bool ParseJsonString(const std::string& s, size_t& i, std::string& out) {
    SkipJsonWs(s, i);
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        char c = s[i++];
        if (c == '"') return true;
        if (c == '\\') {
            if (i >= s.size()) return false;
            char esc = s[i++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint16_t u1 = 0;
                    if (!ParseHex4Digits(s, i, u1)) {
                        out.push_back('u');
                        break;
                    }
                    i += 4;
                    if (u1 >= 0xD800 && u1 <= 0xDBFF && i + 6 <= s.size() &&
                        s[i] == '\\' && s[i + 1] == 'u') {
                        uint16_t u2 = 0;
                        if (ParseHex4Digits(s, i + 2, u2) && u2 >= 0xDC00 && u2 <= 0xDFFF) {
                            i += 6;
                            uint32_t cp = 0x10000U + (((u1 - 0xD800U) << 10) | (u2 - 0xDC00U));
                            AppendCodepointUtf8(out, cp);
                            break;
                        }
                    }
                    AppendCodepointUtf8(out, u1);
                    break;
                }
                default:
                    out.push_back(esc);
                    break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool SkipJsonValue(const std::string& s, size_t& i, int depth = 0) {
    if (depth > 64) return false;
    SkipJsonWs(s, i);
    if (i >= s.size()) return false;
    char c = s[i];
    if (c == '"') {
        std::string dummy;
        return ParseJsonString(s, i, dummy);
    }
    if (c == '{') {
        ++i;
        SkipJsonWs(s, i);
        if (i < s.size() && s[i] == '}') { ++i; return true; }
        while (i < s.size()) {
            std::string key;
            if (!ParseJsonString(s, i, key)) return false;
            SkipJsonWs(s, i);
            if (i >= s.size() || s[i] != ':') return false;
            ++i;
            if (!SkipJsonValue(s, i, depth + 1)) return false;
            SkipJsonWs(s, i);
            if (i >= s.size()) return false;
            if (s[i] == '}') { ++i; return true; }
            if (s[i] != ',') return false;
            ++i;
        }
        return false;
    }
    if (c == '[') {
        ++i;
        SkipJsonWs(s, i);
        if (i < s.size() && s[i] == ']') { ++i; return true; }
        while (i < s.size()) {
            if (!SkipJsonValue(s, i, depth + 1)) return false;
            SkipJsonWs(s, i);
            if (i >= s.size()) return false;
            if (s[i] == ']') { ++i; return true; }
            if (s[i] != ',') return false;
            ++i;
        }
        return false;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' &&
           s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') {
        ++i;
    }
    return true;
}

bool ParseJsonStringArrayField(const std::string& s, size_t& i, std::vector<std::string>& out) {
    out.clear();
    SkipJsonWs(s, i);
    if (i >= s.size() || s[i] != '[') return false;
    ++i;
    SkipJsonWs(s, i);
    if (i < s.size() && s[i] == ']') {
        ++i;
        return true;
    }
    while (i < s.size()) {
        std::string item;
        if (!ParseJsonString(s, i, item)) return false;
        out.push_back(std::move(item));
        SkipJsonWs(s, i);
        if (i >= s.size()) return false;
        if (s[i] == ']') { ++i; return true; }
        if (s[i] != ',') return false;
        ++i;
        SkipJsonWs(s, i);
    }
    return false;
}

bool ParseCompileCommandsArray(const std::string& content, std::vector<RawCompileEntry>& out_entries) {
    out_entries.clear();
    size_t i = 0;
    SkipJsonWs(content, i);
    if (i >= content.size() || content[i] != '[') return false;
    ++i;
    SkipJsonWs(content, i);
    if (i < content.size() && content[i] == ']') return true;

    while (i < content.size()) {
        SkipJsonWs(content, i);
        if (i >= content.size()) break;
        if (content[i] != '{') {
            if (!SkipJsonValue(content, i)) break;
        } else {
            ++i;
            RawCompileEntry ent;
            SkipJsonWs(content, i);
            while (i < content.size() && content[i] != '}') {
                std::string key;
                if (!ParseJsonString(content, i, key)) return !out_entries.empty();
                SkipJsonWs(content, i);
                if (i >= content.size() || content[i] != ':') return !out_entries.empty();
                ++i;
                SkipJsonWs(content, i);

                if (key == "directory") {
                    ParseJsonString(content, i, ent.directory);
                } else if (key == "file") {
                    ParseJsonString(content, i, ent.file);
                } else if (key == "command") {
                    ParseJsonString(content, i, ent.command);
                } else if (key == "arguments") {
                    if (i < content.size() && content[i] == '[') {
                        ent.has_arguments = ParseJsonStringArrayField(content, i, ent.arguments);
                    } else {
                        SkipJsonValue(content, i);
                    }
                } else {
                    if (!SkipJsonValue(content, i)) return !out_entries.empty();
                }

                SkipJsonWs(content, i);
                if (i < content.size() && content[i] == ',') {
                    ++i;
                    SkipJsonWs(content, i);
                } else if (i < content.size() && content[i] == '}') {
                    break;
                }
            }
            if (i < content.size() && content[i] == '}') ++i;
            if (!ent.file.empty()) {
                out_entries.push_back(std::move(ent));
            }
        }
        SkipJsonWs(content, i);
        if (i >= content.size()) break;
        if (content[i] == ']') break;
        if (content[i] == ',') {
            ++i;
            continue;
        }
        break;
    }
    return !out_entries.empty();
}

bool StartsWith(const std::string& s, const char* prefix) {
    size_t n = std::strlen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

} // namespace

void CompileCommandsDb::LoadReadOnly(const std::string& root_path, const std::string& files_dir) {
    root_path_ = NormalizeSlashesAndDots(root_path);
    clang_resource_dir_.clear();
    detected_foreign_prefix_.clear();
    has_compile_commands_ = false;
    entries_by_rel_.clear();
    heuristic_include_dirs_.clear();

    if (root_path_.empty()) return;

    if (!files_dir.empty()) {
        std::string norm_files = NormalizeSlashesAndDots(files_dir);
        std::string candidate_res = (norm_files == "/") ? "/clang_resource" : (norm_files + "/clang_resource");
        if (fs::PathExists(candidate_res + "/include/stddef.h")) {
            clang_resource_dir_ = candidate_res;
        }
    }

    // Collect heuristic include directories (strictly under root_path_, max 32 unique dirs).
    std::unordered_set<std::string> seen_dirs;
    auto add_heuristic_dir = [&](const std::string& dir_abs) {
        if (heuristic_include_dirs_.size() >= 32 || dir_abs.empty()) return;
        if (seen_dirs.insert(dir_abs).second) {
            heuristic_include_dirs_.push_back(dir_abs);
        }
    };

    if (fs::IsDirectoryNoFollow(root_path_)) {
        add_heuristic_dir(root_path_);
    }
    for (const char* sub : {"include", "inc", "src"}) {
        std::string full_sub;
        std::string clean_rel;
        if (vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path_, sub, full_sub, clean_rel) &&
            fs::IsDirectoryNoFollow(full_sub)) {
            add_heuristic_dir(full_sub);
        }
    }

    common::WalkScopedFiles(
        root_path_,
        "",
        true,
        false,
        bridge::CancelToken{},
        [&](const common::ScopedFileEntry& fe) {
            if (IsHeaderExtension(ExtensionLower(fe.name))) {
                size_t slash = fe.full_path.find_last_of('/');
                std::string parent_dir = (slash == std::string::npos || slash == 0)
                                             ? root_path_
                                             : fe.full_path.substr(0, slash);
                add_heuristic_dir(parent_dir);
            }
            return heuristic_include_dirs_.size() < 32;
        });

    // Strictly read-only load of <root_path_>/compile_commands.json
    std::string cc_full;
    std::string cc_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path_, "compile_commands.json", cc_full, cc_rel)) {
        return;
    }
    common::DecodedSourceFile decoded =
        common::ReadSourceFileForSemanticReadOnly(cc_full, 16ULL * 1024ULL * 1024ULL);
    if (!decoded.ok || decoded.not_found || decoded.is_binary || decoded.oversize_for_tier1) {
        return;
    }

    std::vector<RawCompileEntry> raw_entries;
    if (!ParseCompileCommandsArray(decoded.utf8_normalized, raw_entries) || raw_entries.empty()) {
        return;
    }

    // Pass 1: Detect foreign root prefix across entries (for cross-machine compile_commands.json)
    std::unordered_map<std::string, size_t> prefix_counts;
    struct PreResolved {
        RawCompileEntry raw;
        std::string raw_dir;
        std::string raw_abs_file;
        std::string rel_path;
    };
    std::vector<PreResolved> pre_resolved;
    pre_resolved.reserve(raw_entries.size());

    for (auto& raw : raw_entries) {
        PreResolved pr;
        pr.raw_dir = NormalizeSlashesAndDots(raw.directory);
        pr.raw_abs_file = JoinAndNormalize(pr.raw_dir, raw.file);

        std::string local_rel;
        if (IsInsideRoot(root_path_, pr.raw_abs_file, &local_rel)) {
            std::string full_p;
            std::string clean_rel;
            if (vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path_, local_rel, full_p, clean_rel) &&
                IsRegularFileNoFollow(full_p)) {
                pr.rel_path = clean_rel;
            }
        } else {
            std::string matched_rel;
            std::string foreign_pfx;
            if (MatchLongestSuffixInProject(root_path_, pr.raw_abs_file, true, matched_rel, foreign_pfx)) {
                pr.rel_path = matched_rel;
                if (!foreign_pfx.empty()) {
                    prefix_counts[foreign_pfx]++;
                }
            } else if (!IsAbsolutePathLike(NormalizeSlashesAndDots(raw.file))) {
                std::string full_p;
                std::string clean_rel;
                if (vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path_, raw.file, full_p, clean_rel) &&
                    IsRegularFileNoFollow(full_p)) {
                    pr.rel_path = clean_rel;
                }
            }
        }
        pr.raw = std::move(raw);
        if (!pr.rel_path.empty()) {
            pre_resolved.push_back(std::move(pr));
        }
    }

    size_t best_count = 0;
    for (const auto& kv : prefix_counts) {
        if (kv.second > best_count ||
            (kv.second == best_count && kv.first.size() > detected_foreign_prefix_.size())) {
            best_count = kv.second;
            detected_foreign_prefix_ = kv.first;
        }
    }

    // Pass 2: Remap directory and sanitize compiler args for each resolved entry
    for (const auto& pr : pre_resolved) {
        CompileCommandEntry entry;
        entry.rel_path = pr.rel_path;
        entry.directory = RemapPathToProject(pr.raw_dir, pr.raw_dir);
        if (entry.directory.empty()) {
            entry.directory = root_path_;
        }

        std::vector<std::string> raw_args =
            pr.raw.has_arguments ? pr.raw.arguments : SplitShellCommand(pr.raw.command);

        bool is_cpp = IsCppExtension(ExtensionLower(entry.rel_path));
        SanitizeCompilerArgs(
            raw_args,
            pr.raw_dir,
            detected_foreign_prefix_,
            root_path_,
            entry.args,
            entry.include_dirs,
            entry.defines,
            is_cpp);
        entry.is_cpp = is_cpp;

        entries_by_rel_[entry.rel_path] = std::move(entry);
    }

    has_compile_commands_ = !entries_by_rel_.empty();
}

std::string CompileCommandsDb::RemapPathToProject(
    const std::string& raw_path,
    const std::string& entry_dir) const {
    return RemapPathWithPrefix(raw_path, entry_dir, detected_foreign_prefix_, root_path_);
}

std::vector<std::string> CompileCommandsDb::SplitShellCommand(const std::string& cmd) {
    std::vector<std::string> out;
    std::string cur;
    bool in_token = false;
    bool in_single = false;
    bool in_double = false;

    for (size_t i = 0; i < cmd.size(); ++i) {
        char c = cmd[i];
        if (in_single) {
            if (c == '\'') {
                in_single = false;
            } else {
                cur.push_back(c);
            }
            continue;
        }
        if (in_double) {
            if (c == '"') {
                in_double = false;
            } else if (c == '\\' && i + 1 < cmd.size()) {
                char nxt = cmd[i + 1];
                if (nxt == '"' || nxt == '\\' || nxt == '$' || nxt == '`') {
                    cur.push_back(nxt);
                    ++i;
                } else {
                    cur.push_back(c);
                }
            } else {
                cur.push_back(c);
            }
            continue;
        }

        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (in_token) {
                out.push_back(std::move(cur));
                cur.clear();
                in_token = false;
            }
        } else if (c == '\'') {
            in_single = true;
            in_token = true;
        } else if (c == '"') {
            in_double = true;
            in_token = true;
        } else if (c == '\\' && i + 1 < cmd.size()) {
            cur.push_back(cmd[++i]);
            in_token = true;
        } else {
            cur.push_back(c);
            in_token = true;
        }
    }
    if (in_token) {
        out.push_back(std::move(cur));
    }
    return out;
}

void CompileCommandsDb::SanitizeCompilerArgs(
    const std::vector<std::string>& raw_args,
    const std::string& entry_dir,
    const std::string& foreign_prefix,
    const std::string& root_path,
    std::vector<std::string>& out_args,
    std::vector<std::string>& out_include_dirs,
    std::vector<std::string>& out_defines,
    bool& out_is_cpp) {
    out_args.clear();
    out_include_dirs.clear();
    out_defines.clear();

    if (raw_args.empty()) return;

    size_t start_idx = 1;
    std::string compiler_base = AsciiLower(BasenameOf(raw_args[0]));
    if ((compiler_base == "ccache" || compiler_base == "sccache" || compiler_base == "distcc") &&
        raw_args.size() > 1) {
        compiler_base = AsciiLower(BasenameOf(raw_args[1]));
        start_idx = 2;
    }
    if (compiler_base.find("++") != std::string::npos) {
        out_is_cpp = true;
    }

    auto add_unique_inc = [&](const std::string& dir) {
        if (dir.empty()) return;
        if (std::find(out_include_dirs.begin(), out_include_dirs.end(), dir) == out_include_dirs.end()) {
            out_include_dirs.push_back(dir);
        }
    };

    for (size_t i = start_idx; i < raw_args.size(); ++i) {
        const std::string& arg = raw_args[i];
        if (arg.empty()) continue;

        // Skip "--" separator and standalone flags with side effects / unsupported target flags
        if (arg == "--" || arg == "-c" || arg == "-S" || arg == "-E" ||
            arg == "-MD" || arg == "-MMD" || arg == "-M" || arg == "-MM" || arg == "-MP" ||
            arg == "-save-temps" || arg == "--save-temps" ||
            arg == "-fcolor-diagnostics" || arg == "-fno-color-diagnostics" ||
            arg == "-Werror" || arg == "-pipe" || arg == "-emit-pch" ||
            arg == "-v" || arg == "-###") {
            continue;
        }

        // Two-token flags to strip completely (flag + its argument)
        if (arg == "-o" || arg == "-MF" || arg == "-MT" || arg == "-MQ" || arg == "-MJ" ||
            arg == "-target" || arg == "-isysroot" || arg == "--sysroot" ||
            arg == "-include-pch" || arg == "-arch" || arg == "-B" || arg == "-Xclang") {
            if (i + 1 < raw_args.size()) ++i;
            continue;
        }

        // Joined-value flags to strip
        if (StartsWith(arg, "-o") || StartsWith(arg, "-MF") || StartsWith(arg, "-MT") ||
            StartsWith(arg, "-MQ") || StartsWith(arg, "-MJ") ||
            StartsWith(arg, "-fdiagnostics-") || StartsWith(arg, "-g") ||
            StartsWith(arg, "-O") || StartsWith(arg, "-W") ||
            StartsWith(arg, "-march=") || StartsWith(arg, "-mcpu=") ||
            StartsWith(arg, "-mtune=") || StartsWith(arg, "-mfpu=") ||
            StartsWith(arg, "-mfloat-abi=") || StartsWith(arg, "--target=") ||
            StartsWith(arg, "--sysroot=") || StartsWith(arg, "-isysroot") ||
            StartsWith(arg, "-ftime-trace") || StartsWith(arg, "-fsanitize=")) {
            continue;
        }

        // Language / standard flags
        if (StartsWith(arg, "-std=")) {
            std::string low = AsciiLower(arg);
            if (low.find("c++") != std::string::npos || low.find("gnu++") != std::string::npos) {
                out_is_cpp = true;
            } else if (low.find("c1") != std::string::npos || low.find("c9") != std::string::npos ||
                       low.find("c8") != std::string::npos || low.find("gnu1") != std::string::npos ||
                       low.find("gnu9") != std::string::npos || low.find("gnu8") != std::string::npos) {
                out_is_cpp = false;
            }
            out_args.push_back(arg);
            continue;
        }

        if (arg == "-x") {
            if (i + 1 < raw_args.size()) {
                const std::string& lang = raw_args[++i];
                std::string low = AsciiLower(lang);
                if (low.find("c++") != std::string::npos) out_is_cpp = true;
                else if (low == "c" || low == "c-header") out_is_cpp = false;
                out_args.push_back("-x");
                out_args.push_back(lang);
            }
            continue;
        }
        if (StartsWith(arg, "-x") && arg.size() > 2) {
            std::string lang = arg.substr(2);
            std::string low = AsciiLower(lang);
            if (low.find("c++") != std::string::npos) out_is_cpp = true;
            else if (low == "c" || low == "c-header") out_is_cpp = false;
            out_args.push_back(arg);
            continue;
        }

        // Macro defines / undefines
        if (arg == "-D") {
            if (i + 1 < raw_args.size()) {
                const std::string& def = raw_args[++i];
                out_args.push_back("-D");
                out_args.push_back(def);
                out_defines.push_back(def);
            }
            continue;
        }
        if (StartsWith(arg, "-D") && arg.size() > 2) {
            out_args.push_back(arg);
            out_defines.push_back(arg.substr(2));
            continue;
        }
        if (arg == "-U") {
            if (i + 1 < raw_args.size()) {
                out_args.push_back("-U");
                out_args.push_back(raw_args[++i]);
            }
            continue;
        }
        if (StartsWith(arg, "-U") && arg.size() > 2) {
            out_args.push_back(arg);
            continue;
        }

        // Include directories (-I, -isystem, -iquote, -F)
        if (arg == "-I") {
            if (i + 1 < raw_args.size()) {
                std::string remapped = RemapPathWithPrefix(raw_args[++i], entry_dir, foreign_prefix, root_path);
                if (!remapped.empty()) {
                    out_args.push_back("-I" + remapped);
                    add_unique_inc(remapped);
                }
            }
            continue;
        }
        if (StartsWith(arg, "-I") && arg.size() > 2) {
            std::string remapped = RemapPathWithPrefix(arg.substr(2), entry_dir, foreign_prefix, root_path);
            if (!remapped.empty()) {
                out_args.push_back("-I" + remapped);
                add_unique_inc(remapped);
            }
            continue;
        }
        if (arg == "-isystem") {
            if (i + 1 < raw_args.size()) {
                std::string remapped = RemapPathWithPrefix(raw_args[++i], entry_dir, foreign_prefix, root_path);
                if (!remapped.empty()) {
                    out_args.push_back("-isystem");
                    out_args.push_back(remapped);
                    add_unique_inc(remapped);
                }
            }
            continue;
        }
        if (StartsWith(arg, "-isystem") && arg.size() > 8) {
            std::string remapped = RemapPathWithPrefix(arg.substr(8), entry_dir, foreign_prefix, root_path);
            if (!remapped.empty()) {
                out_args.push_back("-isystem");
                out_args.push_back(remapped);
                add_unique_inc(remapped);
            }
            continue;
        }
        if (arg == "-iquote") {
            if (i + 1 < raw_args.size()) {
                std::string remapped = RemapPathWithPrefix(raw_args[++i], entry_dir, foreign_prefix, root_path);
                if (!remapped.empty()) {
                    out_args.push_back("-iquote");
                    out_args.push_back(remapped);
                    add_unique_inc(remapped);
                }
            }
            continue;
        }
        if (StartsWith(arg, "-iquote") && arg.size() > 7) {
            std::string remapped = RemapPathWithPrefix(arg.substr(7), entry_dir, foreign_prefix, root_path);
            if (!remapped.empty()) {
                out_args.push_back("-iquote");
                out_args.push_back(remapped);
                add_unique_inc(remapped);
            }
            continue;
        }
        if (arg == "-include") {
            if (i + 1 < raw_args.size()) {
                std::string remapped = RemapPathWithPrefix(raw_args[++i], entry_dir, foreign_prefix, root_path);
                if (!remapped.empty()) {
                    out_args.push_back("-include");
                    out_args.push_back(remapped);
                }
            }
            continue;
        }
        if (StartsWith(arg, "-include") && arg.size() > 8) {
            std::string remapped = RemapPathWithPrefix(arg.substr(8), entry_dir, foreign_prefix, root_path);
            if (!remapped.empty()) {
                out_args.push_back("-include");
                out_args.push_back(remapped);
            }
            continue;
        }
        if (arg == "-F") {
            if (i + 1 < raw_args.size()) {
                std::string remapped = RemapPathWithPrefix(raw_args[++i], entry_dir, foreign_prefix, root_path);
                if (!remapped.empty()) {
                    out_args.push_back("-F");
                    out_args.push_back(remapped);
                }
            }
            continue;
        }
        if (StartsWith(arg, "-F") && arg.size() > 2) {
            std::string remapped = RemapPathWithPrefix(arg.substr(2), entry_dir, foreign_prefix, root_path);
            if (!remapped.empty()) {
                out_args.push_back("-F" + remapped);
            }
            continue;
        }

        // Kept C/C++ semantic frontend flags
        if (arg == "-fexceptions" || arg == "-frtti" || arg == "-pthread" ||
            StartsWith(arg, "-fno-")) {
            out_args.push_back(arg);
            continue;
        }

        // Skip positional input source files (e.g., foo.cpp / /path/to/foo.c)
        if (arg[0] != '-') {
            continue;
        }
        // Any other unrecognized flag is dropped to keep libclang invocation safe and cross-platform.
        (void)IsSourceFileExtension;
    }
}

std::vector<std::string> CompileCommandsDb::BuildClangArgsForFile(
    const std::string& rel_path,
    bool treat_as_cpp,
    bool* out_used_compile_commands) const {
    std::string norm_rel = NormalizeSlashesAndDots(rel_path);
    const CompileCommandEntry* matched = nullptr;

    auto it = entries_by_rel_.find(norm_rel);
    if (it != entries_by_rel_.end()) {
        matched = &it->second;
    } else if (IsHeaderExtension(ExtensionLower(norm_rel)) && !entries_by_rel_.empty()) {
        // Header fallback: inherit flags from sibling TU with same stem, or same directory.
        std::string target_stem = StemOf(norm_rel);
        std::string target_dir = DirnameRel(norm_rel);
        const CompileCommandEntry* same_stem_match = nullptr;
        const CompileCommandEntry* same_dir_match = nullptr;
        for (const auto& kv : entries_by_rel_) {
            const CompileCommandEntry& cand = kv.second;
            std::string cand_dir = DirnameRel(cand.rel_path);
            if (StemOf(cand.rel_path) == target_stem) {
                if (cand_dir == target_dir) {
                    matched = &cand;
                    break;
                }
                if (!same_stem_match) same_stem_match = &cand;
            }
            if (!same_dir_match && cand_dir == target_dir) {
                same_dir_match = &cand;
            }
        }
        if (!matched) matched = same_stem_match ? same_stem_match : same_dir_match;
    }

    if (out_used_compile_commands) {
        *out_used_compile_commands = (matched != nullptr);
    }

    std::vector<std::string> args;
    args.push_back("-fsyntax-only");
    args.push_back("-Wno-everything");

    if (matched) {
        bool has_x_flag = false;
        for (const std::string& a : matched->args) {
            if (a == "-x" || StartsWith(a, "-x")) {
                has_x_flag = true;
            }
            args.push_back(a);
        }
        if (IsHeaderExtension(ExtensionLower(norm_rel)) && !has_x_flag) {
            args.push_back("-x");
            args.push_back(treat_as_cpp ? "c++" : "c");
        }
    } else {
        args.push_back("-x");
        args.push_back(treat_as_cpp ? "c++" : "c");
        args.push_back(treat_as_cpp ? "-std=c++17" : "-std=c11");
        for (const std::string& inc : heuristic_include_dirs_) {
            args.push_back("-I" + inc);
        }
    }

    if (!clang_resource_dir_.empty()) {
        args.push_back("-resource-dir=" + clang_resource_dir_);
        args.push_back("-isystem");
        args.push_back(clang_resource_dir_ + "/include");
    }

    return args;
}

bool CompileCommandsDb::ResolveProjectInclude(
    const std::string& from_rel_path,
    const std::string& include_spelling,
    bool is_angled,
    std::string& out_rel_path) const {
    out_rel_path.clear();
    if (root_path_.empty() || include_spelling.empty()) return false;

    for (unsigned char uc : include_spelling) {
        if (uc < 0x20) return false;
    }

    std::string spelling = include_spelling;
    for (char& c : spelling) {
        if (c == '\\') c = '/';
    }
    if (IsAbsolutePathLike(spelling)) {
        return false;
    }

    std::string norm_from = NormalizeSlashesAndDots(from_rel_path);

    // 1. If not angled ("foo.h"), search directory of from_rel_path first.
    if (!is_angled) {
        std::string from_dir_rel = DirnameRel(norm_from);
        if (TryResolveRelativeCandidate(root_path_, from_dir_rel, spelling, out_rel_path)) {
            return true;
        }
    }

    // Helper to test an absolute include directory strictly under root_path_.
    auto try_abs_include_dir = [&](const std::string& abs_dir) -> bool {
        std::string dir_rel;
        if (!IsInsideRoot(root_path_, abs_dir, &dir_rel)) {
            return false;
        }
        return TryResolveRelativeCandidate(root_path_, dir_rel, spelling, out_rel_path);
    };

    // 2. Search include_dirs from compile_commands.json entry matching from_rel_path (or siblings).
    auto it = entries_by_rel_.find(norm_from);
    if (it != entries_by_rel_.end()) {
        for (const std::string& inc_dir : it->second.include_dirs) {
            if (try_abs_include_dir(inc_dir)) return true;
        }
    } else if (!entries_by_rel_.empty()) {
        for (const auto& kv : entries_by_rel_) {
            for (const std::string& inc_dir : kv.second.include_dirs) {
                if (try_abs_include_dir(inc_dir)) return true;
            }
        }
    }

    // 3. Search heuristic_include_dirs_.
    for (const std::string& inc_dir : heuristic_include_dirs_) {
        if (try_abs_include_dir(inc_dir)) return true;
    }

    // 4. Search root_path_ itself.
    if (TryResolveRelativeCandidate(root_path_, "", spelling, out_rel_path)) {
        return true;
    }

    return false;
}

bool CompileCommandsDb::IsStandardSystemHeader(const std::string& include_spelling) {
    if (include_spelling.empty()) return false;
    std::string norm = NormalizeSlashesAndDots(include_spelling);

    static const char* const kSysPrefixes[] = {
        "sys/", "arpa/", "netinet/", "linux/", "asm/", "asm-generic/", "bits/", "gnu/"
    };
    for (const char* p : kSysPrefixes) {
        if (StartsWith(norm, p)) return true;
    }

    static const std::unordered_set<std::string> kStdHeaders = {
        // C standard library
        "assert.h", "complex.h", "ctype.h", "errno.h", "fenv.h", "float.h",
        "inttypes.h", "iso646.h", "limits.h", "locale.h", "math.h", "setjmp.h",
        "signal.h", "stdalign.h", "stdarg.h", "stdatomic.h", "stdbool.h", "stddef.h",
        "stdint.h", "stdio.h", "stdlib.h", "stdnoreturn.h", "string.h", "tgmath.h",
        "threads.h", "time.h", "uchar.h", "wchar.h", "wctype.h",
        // POSIX / Unix
        "dirent.h", "dlfcn.h", "fcntl.h", "fnmatch.h", "glob.h", "grp.h",
        "netdb.h", "poll.h", "pthread.h", "pwd.h", "regex.h", "sched.h",
        "semaphore.h", "syslog.h", "termios.h", "unistd.h", "utime.h",
        // C++ standard library
        "algorithm", "any", "array", "atomic", "barrier", "bit", "bitset",
        "cassert", "cctype", "cerrno", "cfenv", "cfloat", "charconv", "chrono",
        "cinttypes", "climits", "clocale", "cmath", "codecvt", "compare",
        "complex", "concepts", "condition_variable", "coroutine", "csetjmp",
        "csignal", "cstdarg", "cstddef", "cstdint", "cstdio", "cstdlib",
        "cstring", "ctime", "cuchar", "cwchar", "cwctype", "deque",
        "exception", "execution", "filesystem", "format", "forward_list",
        "fstream", "functional", "future", "initializer_list", "iomanip",
        "ios", "iosfwd", "iostream", "istream", "iterator", "latch", "limits",
        "list", "locale", "map", "memory", "memory_resource", "mutex", "new",
        "numbers", "numeric", "optional", "ostream", "queue", "random",
        "ranges", "ratio", "regex", "scoped_allocator", "semaphore", "set",
        "shared_mutex", "source_location", "span", "sstream", "stack",
        "stdexcept", "stop_token", "streambuf", "string", "string_view",
        "system_error", "thread", "tuple", "type_traits", "typeindex",
        "typeinfo", "unordered_map", "unordered_set", "utility", "valarray",
        "variant", "vector", "version",
        // Clang / compiler built-in intrinsics
        "arm_neon.h", "arm_acle.h", "arm_fp16.h", "arm_sve.h",
        "immintrin.h", "x86intrin.h", "xmmintrin.h", "emmintrin.h",
        "pmmintrin.h", "tmmintrin.h", "smmintrin.h", "nmmintrin.h",
        "avxintrin.h", "avx2intrin.h", "avx512fintrin.h",
        "cpuid.h", "intrin.h", "unwind.h", "varargs.h"
    };
    return kStdHeaders.find(norm) != kStdHeaders.end();
}

} // namespace codereader::semantic
