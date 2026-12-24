#include "semantic/jsts_semantic_adapter.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>
#include <queue>
#include <tree_sitter/api.h>
#include <unordered_map>
#include <unordered_set>

#include "common/project_scope.h"
#include "vfs/readonly_vfs.h"

extern "C" {
const TSLanguage* tree_sitter_javascript(void);
const TSLanguage* tree_sitter_typescript(void);
const TSLanguage* tree_sitter_tsx(void);
}

#if defined(CODEREADER_HAS_OXC_FFI)
#include "codereader_rust_ffi.h"
#endif

namespace codereader::semantic {

namespace {

constexpr const char* kDynamicMsg = "动态类型未标注，无法静态确证该属性或方法的目标";
constexpr const char* kExternalMsg = "目标定义位于外部依赖（node_modules）或运行时内置库，当前项目无对应源码";
constexpr const char* kNotSymbolMsg = "当前位置非可导航代码符号";
constexpr const char* kAtDefMsg = "当前位置即为该符号的定义处";
constexpr const char* kNoImplMsg = "当前项目内未找到该符号的子类覆写或实现";

struct TsParserGuard {
    TSParser* p = nullptr;
    TsParserGuard() : p(ts_parser_new()) {}
    ~TsParserGuard() {
        if (p) ts_parser_delete(p);
    }
    TsParserGuard(const TsParserGuard&) = delete;
    TsParserGuard& operator=(const TsParserGuard&) = delete;
};

struct TsTreeGuard {
    TSTree* t = nullptr;
    explicit TsTreeGuard(TSTree* tree) : t(tree) {}
    ~TsTreeGuard() {
        if (t) ts_tree_delete(t);
    }
    TsTreeGuard(const TsTreeGuard&) = delete;
    TsTreeGuard& operator=(const TsTreeGuard&) = delete;
};

std::string Trim(const std::string& s) {
    size_t l = 0;
    while (l < s.size() && (s[l] == ' ' || s[l] == '\t' || s[l] == '\r' || s[l] == '\n')) l++;
    size_t r = s.size();
    while (r > l && (s[r - 1] == ' ' || s[r - 1] == '\t' || s[r - 1] == '\r' || s[r - 1] == '\n')) r--;
    return s.substr(l, r - l);
}

std::string NodeText(TSNode n, const std::string& src) {
    if (ts_node_is_null(n)) return "";
    uint32_t s = ts_node_start_byte(n);
    uint32_t e = ts_node_end_byte(n);
    if (s >= e || e > src.size()) return "";
    return src.substr(s, e - s);
}

bool IsNodeType(TSNode n, const char* type_name) {
    if (ts_node_is_null(n)) return false;
    const char* t = ts_node_type(n);
    return t && std::strcmp(t, type_name) == 0;
}

std::string FileExtensionLower(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot == std::string::npos) return "";
    return common::FoldAsciiLower(base.substr(dot));
}

const TSLanguage* SelectJsTsLanguage(const std::string& rel_path, LanguageId fallback_lang) {
    std::string ext = FileExtensionLower(rel_path);
    if (ext == ".tsx") return tree_sitter_tsx();
    if (ext == ".ts" || ext == ".mts" || ext == ".cts") return tree_sitter_typescript();
    if (ext == ".js" || ext == ".jsx" || ext == ".mjs" || ext == ".cjs") return tree_sitter_javascript();
    return (fallback_lang == LanguageId::JAVASCRIPT) ? tree_sitter_javascript() : tree_sitter_typescript();
}

std::string ModuleShortName(const std::string& rel_path) {
    size_t slash = rel_path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? rel_path : rel_path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

std::string UnquoteJsString(const std::string& raw) {
    std::string t = Trim(raw);
    if (t.size() >= 2 &&
        ((t.front() == '"' && t.back() == '"') ||
         (t.front() == '\'' && t.back() == '\'') ||
         (t.front() == '`' && t.back() == '`'))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

void FillNodeCoords(
    TSNode n,
    const std::string& src,
    const LineIndexTable& lit,
    uint32_t& out_start_line,
    uint32_t& out_start_col,
    uint32_t& out_end_line,
    uint32_t& out_end_col) {
    TSPoint sp = ts_node_start_point(n);
    TSPoint ep = ts_node_end_point(n);
    out_start_line = sp.row + 1;
    out_start_col = lit.ByteOffsetToCharCol(src, sp.row, ts_node_start_byte(n));
    out_end_line = (ep.column == 0 && ep.row > sp.row) ? ep.row : (ep.row + 1);
    out_end_line = std::max(out_start_line, out_end_line);
    out_end_col = lit.ByteOffsetToCharCol(src, ep.row, ts_node_end_byte(n));
}

SemanticLocation SymToLoc(const SymbolRecord& s) {
    SemanticLocation loc;
    loc.rel_path = s.rel_path;
    loc.line = s.start_line;
    loc.start_col = s.start_col;
    loc.end_col = s.end_col;
    loc.kind = s.kind;
    loc.container_name = s.container_name;
    loc.display_label = s.signature_hint.empty() ? s.name : s.signature_hint;
    return loc;
}

// ----------------------------------------------------------------------------
// Canonical USR helpers
// ----------------------------------------------------------------------------
std::string TypeUsr(const std::string& rel_path, const std::string& name) {
    return "jsts::type::" + rel_path + "::" + name;
}

std::string MethodUsr(const std::string& type_usr, const std::string& method_name) {
    return "jsts::method::" + type_usr + "::" + method_name;
}

std::string FieldUsr(const std::string& type_usr, const std::string& field_name) {
    return "jsts::field::" + type_usr + "::" + field_name;
}

std::string FnUsr(const std::string& rel_path, const std::string& name) {
    return "jsts::fn::" + rel_path + "::" + name;
}

std::string VarUsr(const std::string& rel_path, const std::string& name) {
    return "jsts::var::" + rel_path + "::" + name;
}

std::string LocalUsr(const std::string& rel_path, uint32_t scope_id, const std::string& name) {
    return "jsts::local::" + rel_path + "::s" + std::to_string(scope_id) + "::" + name;
}

bool SplitMemberUsr(const std::string& usr, std::string& out_type_usr, std::string& out_member) {
    const std::string m_pfx = "jsts::method::";
    const std::string f_pfx = "jsts::field::";
    size_t start = 0;
    if (usr.rfind(m_pfx, 0) == 0) start = m_pfx.size();
    else if (usr.rfind(f_pfx, 0) == 0) start = f_pfx.size();
    else return false;
    size_t sep = usr.rfind("::");
    if (sep == std::string::npos || sep <= start) return false;
    out_type_usr = usr.substr(start, sep - start);
    out_member = usr.substr(sep + 2);
    return !out_type_usr.empty() && !out_member.empty();
}

// ----------------------------------------------------------------------------
// Lightweight JSON / JSONC Parser (for tsconfig.json & oxc_resolver output)
// ----------------------------------------------------------------------------
std::string StripJsonCommentsAndTrailingCommas(const std::string& input) {
    std::string no_comments;
    no_comments.reserve(input.size());
    const size_t n = input.size();
    size_t i = 0;
    while (i < n) {
        char c = input[i];
        if (c == '"' || c == '\'') {
            char quote = c;
            no_comments.push_back(c);
            ++i;
            while (i < n) {
                char sc = input[i++];
                no_comments.push_back(sc);
                if (sc == '\\' && i < n) {
                    no_comments.push_back(input[i++]);
                } else if (sc == quote) {
                    break;
                }
            }
            continue;
        }
        if (c == '/' && i + 1 < n && input[i + 1] == '/') {
            i += 2;
            while (i < n && input[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && input[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(input[i] == '*' && input[i + 1] == '/')) {
                if (input[i] == '\n') no_comments.push_back('\n');
                ++i;
            }
            if (i + 1 < n) i += 2;
            continue;
        }
        no_comments.push_back(c);
        ++i;
    }

    // Strip trailing commas before '}' or ']'
    std::string out;
    out.reserve(no_comments.size());
    const size_t m = no_comments.size();
    i = 0;
    while (i < m) {
        char c = no_comments[i];
        if (c == '"' || c == '\'') {
            char quote = c;
            out.push_back(c);
            ++i;
            while (i < m) {
                char sc = no_comments[i++];
                out.push_back(sc);
                if (sc == '\\' && i < m) {
                    out.push_back(no_comments[i++]);
                } else if (sc == quote) {
                    break;
                }
            }
            continue;
        }
        if (c == ',') {
            size_t j = i + 1;
            while (j < m && (no_comments[j] == ' ' || no_comments[j] == '\t' ||
                             no_comments[j] == '\r' || no_comments[j] == '\n')) {
                ++j;
            }
            if (j < m && (no_comments[j] == '}' || no_comments[j] == ']')) {
                ++i;
                continue;
            }
        }
        out.push_back(c);
        ++i;
    }
    return out;
}

struct JsonValue {
    enum class Type { NULL_VAL, BOOL_VAL, NUMBER_VAL, STRING_VAL, ARRAY_VAL, OBJECT_VAL };
    Type type = Type::NULL_VAL;
    bool bool_val = false;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::vector<std::pair<std::string, JsonValue>> obj_val;

    const JsonValue* Get(const std::string& key) const {
        if (type != Type::OBJECT_VAL) return nullptr;
        for (const auto& kv : obj_val) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(const std::string& src) : src_(src) {}

    bool Parse(JsonValue& out) {
        SkipWs();
        if (!ParseValue(out, 0)) return false;
        SkipWs();
        return pos_ == src_.size();
    }

private:
    const std::string& src_;
    size_t pos_ = 0;

    void SkipWs() {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool ParseString(std::string& out) {
        if (pos_ >= src_.size() || (src_[pos_] != '"' && src_[pos_] != '\'')) return false;
        char quote = src_[pos_++];
        out.clear();
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == quote) return true;
            if (c == '\\') {
                if (pos_ >= src_.size()) return false;
                char esc = src_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\'': out.push_back('\''); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > src_.size()) return false;
                        uint32_t cp = 0;
                        for (int k = 0; k < 4; ++k) {
                            char h = src_[pos_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<uint32_t>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<uint32_t>(10 + h - 'a');
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<uint32_t>(10 + h - 'A');
                            else return false;
                        }
                        if (cp <= 0x7F) out.push_back(static_cast<char>(cp));
                        else if (cp <= 0x7FF) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseValue(JsonValue& out, int depth) {
        if (depth > 64) return false;
        SkipWs();
        if (pos_ >= src_.size()) return false;
        char c = src_[pos_];
        if (c == '"' || c == '\'') {
            out = JsonValue{};
            out.type = JsonValue::Type::STRING_VAL;
            return ParseString(out.str_val);
        }
        if (c == '{') {
            out = JsonValue{};
            out.type = JsonValue::Type::OBJECT_VAL;
            ++pos_;
            SkipWs();
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            while (pos_ < src_.size()) {
                SkipWs();
                std::string key;
                if (pos_ < src_.size() && (src_[pos_] == '"' || src_[pos_] == '\'')) {
                    if (!ParseString(key)) return false;
                } else {
                    size_t ks = pos_;
                    while (pos_ < src_.size() &&
                           (std::isalnum(static_cast<unsigned char>(src_[pos_])) ||
                            src_[pos_] == '_' || src_[pos_] == '$')) {
                        ++pos_;
                    }
                    if (pos_ == ks) return false;
                    key = src_.substr(ks, pos_ - ks);
                }
                SkipWs();
                if (pos_ >= src_.size() || src_[pos_] != ':') return false;
                ++pos_;
                JsonValue val;
                if (!ParseValue(val, depth + 1)) return false;
                out.obj_val.emplace_back(std::move(key), std::move(val));
                SkipWs();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == '}') {
                    ++pos_;
                    return true;
                }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
            return false;
        }
        if (c == '[') {
            out = JsonValue{};
            out.type = JsonValue::Type::ARRAY_VAL;
            ++pos_;
            SkipWs();
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            while (pos_ < src_.size()) {
                JsonValue elem;
                if (!ParseValue(elem, depth + 1)) return false;
                out.arr_val.push_back(std::move(elem));
                SkipWs();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == ']') {
                    ++pos_;
                    return true;
                }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
            return false;
        }
        if (src_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out = JsonValue{};
            out.type = JsonValue::Type::BOOL_VAL;
            out.bool_val = true;
            return true;
        }
        if (src_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out = JsonValue{};
            out.type = JsonValue::Type::BOOL_VAL;
            out.bool_val = false;
            return true;
        }
        if (src_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out = JsonValue{};
            out.type = JsonValue::Type::NULL_VAL;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t ns = pos_;
            if (src_[pos_] == '-') ++pos_;
            while (pos_ < src_.size() &&
                   (std::isdigit(static_cast<unsigned char>(src_[pos_])) ||
                    src_[pos_] == '.' || src_[pos_] == 'e' || src_[pos_] == 'E' ||
                    src_[pos_] == '+' || src_[pos_] == '-')) {
                ++pos_;
            }
            out = JsonValue{};
            out.type = JsonValue::Type::NUMBER_VAL;
            out.str_val = src_.substr(ns, pos_ - ns);
            return pos_ > ns;
        }
        return false;
    }
};

// ----------------------------------------------------------------------------
// Path & Module Resolution Helpers
// ----------------------------------------------------------------------------
bool NormalizeProjectRelPath(const std::string& raw, std::string& out_rel) {
    std::string p = raw;
    std::replace(p.begin(), p.end(), '\\', '/');
    std::vector<std::string> parts;
    size_t i = 0;
    while (i <= p.size()) {
        size_t sl = p.find('/', i);
        if (sl == std::string::npos) sl = p.size();
        std::string seg = p.substr(i, sl - i);
        if (seg == "..") {
            if (parts.empty()) return false;
            parts.pop_back();
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(std::move(seg));
        }
        if (sl == p.size()) break;
        i = sl + 1;
    }
    out_rel.clear();
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) out_rel.push_back('/');
        out_rel += parts[k];
    }
    return !out_rel.empty();
}

std::string DirOfRelPath(const std::string& rel_path) {
    size_t sl = rel_path.find_last_of('/');
    return (sl == std::string::npos) ? "" : rel_path.substr(0, sl);
}

bool IsInsideNodeModules(const std::string& rel_path) {
    if (rel_path.rfind("node_modules/", 0) == 0 || rel_path == "node_modules") return true;
    return rel_path.find("/node_modules/") != std::string::npos;
}

bool IsJsBuiltinOrRuntimeGlobal(const std::string& name) {
    static const std::unordered_set<std::string> kGlobals = {
        "console", "Promise", "Array", "Map", "Set", "WeakMap", "WeakSet",
        "JSON", "Math", "Object", "Number", "String", "Boolean", "Symbol", "BigInt",
        "Date", "RegExp", "Error", "TypeError", "RangeError", "SyntaxError",
        "ReferenceError", "Function", "Proxy", "Reflect", "Intl",
        "Buffer", "process", "global", "globalThis", "window", "document",
        "navigator", "fetch", "setTimeout", "clearTimeout", "setInterval", "clearInterval",
        "URL", "URLSearchParams", "TextEncoder", "TextDecoder",
        "Uint8Array", "Int32Array", "Float64Array", "ArrayBuffer", "DataView",
        "parseInt", "parseFloat", "isNaN", "isFinite", "encodeURIComponent", "decodeURIComponent",
        "module", "exports", "require", "__dirname", "__filename",
        "Partial", "Required", "Readonly", "Record", "Pick", "Omit", "Exclude", "Extract", "ReturnType"
    };
    return kGlobals.count(name) > 0;
}

bool IsTsPrimitiveTypeKeyword(const std::string& name) {
    static const std::unordered_set<std::string> kPrims = {
        "string", "number", "boolean", "void", "never", "null", "undefined",
        "object", "symbol", "bigint"
    };
    return kPrims.count(name) > 0;
}

struct ModuleResolutionResult {
    enum class Kind {
        UNRESOLVED = 0,
        PROJECT_FILE,
        EXTERNAL_MODULE
    };
    Kind kind = Kind::UNRESOLVED;
    std::string rel_path;
};

struct ModuleResolverContext {
    std::string root_path;
    std::string base_url;
    std::vector<TsConfigPathRule> paths;
    ISymbolLookupView* view_opt = nullptr;
    std::unordered_map<std::string, std::string> oxc_resolved_imports;

    bool CheckProjectFileExists(const std::string& candidate_rel, std::string& out_clean_rel) const {
        if (candidate_rel.empty() || IsInsideNodeModules(candidate_rel)) return false;
        if (view_opt) {
            FileRecord fr;
            if (view_opt->GetFileByRelPath(candidate_rel, fr)) {
                out_clean_rel = fr.rel_path;
                return true;
            }
        }
        if (root_path.empty()) return false;
        std::string full_path;
        std::string clean;
        if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, candidate_rel, full_path, clean)) {
            return false;
        }
        if (IsInsideNodeModules(clean)) return false;
        auto st = vfs::ReadOnlyVfs::StatFileReadOnly(root_path, clean);
        if (st.exists && !st.is_dir) {
            out_clean_rel = clean;
            return true;
        }
        return false;
    }

    bool TryResolveCandidate(const std::string& raw_rel, std::string& out_rel) const {
        std::string norm;
        if (!NormalizeProjectRelPath(raw_rel, norm)) return false;
        if (IsInsideNodeModules(norm)) return false;

        if (CheckProjectFileExists(norm, out_rel)) return true;

        static const char* kExts[] = {".ts", ".tsx", ".mts", ".cts", ".js", ".jsx", ".mjs", ".cjs", ".d.ts"};

        // Support TypeScript ESM import './foo.js' -> './foo.ts' / './foo.tsx'
        std::string ext = FileExtensionLower(norm);
        if (ext == ".js" || ext == ".jsx" || ext == ".mjs" || ext == ".cjs") {
            std::string stem = norm.substr(0, norm.size() - ext.size());
            for (const char* alt : {".ts", ".tsx", ".mts", ".cts"}) {
                if (CheckProjectFileExists(stem + alt, out_rel)) return true;
            }
        }

        for (const char* e : kExts) {
            if (CheckProjectFileExists(norm + e, out_rel)) return true;
        }
        for (const char* e : kExts) {
            if (CheckProjectFileExists(norm + "/index" + e, out_rel)) return true;
        }
        return false;
    }

    ModuleResolutionResult ResolveSpecifier(const std::string& from_rel_path, const std::string& specifier) const {
        ModuleResolutionResult res;
        if (specifier.empty()) return res;

        // 1. Prefer oxc_resolver result on OHOS when it resolves inside project root
        auto oxc_it = oxc_resolved_imports.find(specifier);
        if (oxc_it != oxc_resolved_imports.end() && !oxc_it->second.empty()) {
            std::string clean;
            if (CheckProjectFileExists(oxc_it->second, clean)) {
                res.kind = ModuleResolutionResult::Kind::PROJECT_FILE;
                res.rel_path = clean;
                return res;
            }
        }

        // 2. Relative specifiers (./, ../, ., ..)
        if (specifier == "." || specifier == ".." ||
            specifier.rfind("./", 0) == 0 || specifier.rfind("../", 0) == 0) {
            std::string base_dir = DirOfRelPath(from_rel_path);
            std::string joined = base_dir.empty() ? specifier : (base_dir + "/" + specifier);
            std::string resolved;
            if (TryResolveCandidate(joined, resolved)) {
                res.kind = ModuleResolutionResult::Kind::PROJECT_FILE;
                res.rel_path = resolved;
                return res;
            }
            res.kind = ModuleResolutionResult::Kind::EXTERNAL_MODULE;
            return res;
        }

        // 3. tsconfig.json / jsconfig.json paths aliases
        for (const auto& rule : paths) {
            std::string captured;
            bool matched = false;
            if (!rule.has_wildcard) {
                matched = (specifier == rule.alias_prefix);
            } else if (specifier.size() >= rule.alias_prefix.size() + rule.alias_suffix.size() &&
                       specifier.compare(0, rule.alias_prefix.size(), rule.alias_prefix) == 0 &&
                       specifier.compare(specifier.size() - rule.alias_suffix.size(),
                                         rule.alias_suffix.size(), rule.alias_suffix) == 0) {
                matched = true;
                captured = specifier.substr(
                    rule.alias_prefix.size(),
                    specifier.size() - rule.alias_prefix.size() - rule.alias_suffix.size());
            }
            if (!matched) continue;
            for (const auto& tmpl : rule.target_templates) {
                std::string target = tmpl;
                size_t star = target.find('*');
                if (star != std::string::npos) {
                    target.replace(star, 1, captured);
                }
                if (!base_url.empty() && base_url != ".") {
                    target = base_url + "/" + target;
                }
                std::string resolved;
                if (TryResolveCandidate(target, resolved)) {
                    res.kind = ModuleResolutionResult::Kind::PROJECT_FILE;
                    res.rel_path = resolved;
                    return res;
                }
            }
        }

        // 4. Explicit non-dot tsconfig baseUrl (e.g. "baseUrl": "src")
        if (!base_url.empty() && base_url != ".") {
            std::string resolved;
            if (TryResolveCandidate(base_url + "/" + specifier, resolved)) {
                res.kind = ModuleResolutionResult::Kind::PROJECT_FILE;
                res.rel_path = resolved;
                return res;
            }
        }

        // 5. Bare package / node:* / unresolved specifier -> external dependency
        res.kind = ModuleResolutionResult::Kind::EXTERNAL_MODULE;
        return res;
    }
};

#if defined(CODEREADER_HAS_OXC_FFI)
std::unordered_map<std::string, std::string> TryResolveImportWithOxc(
    const std::string& root_path,
    const std::string& rel_path,
    const std::string& utf8_content) {
    std::unordered_map<std::string, std::string> out;
    if (root_path.empty() || rel_path.empty()) return out;

    std::string full_path;
    std::string clean_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, rel_path, full_path, clean_rel)) {
        return out;
    }

    constexpr size_t kBufSize = 256ULL * 1024ULL;
    std::vector<char> buf(kBufSize, '\0');
    int32_t rc = cr_oxc_verify_ts_module(full_path.c_str(), utf8_content.c_str(), buf.data(), buf.size());
    if (rc == CR_OFC_ERR_BUFFER_TOO_SMALL || (rc != CR_OFC_OK && rc != CR_OFC_ERR_PARSE_FATAL)) {
        return out;
    }

    std::string json_text(buf.data());
    JsonValue root;
    MiniJsonParser parser(json_text);
    if (!parser.Parse(root)) return out;

    const JsonValue* resolver = root.Get("resolver");
    if (!resolver) return out;
    const JsonValue* imports = resolver->Get("imports");
    if (!imports || imports->type != JsonValue::Type::ARRAY_VAL) return out;

    std::string root_norm = root_path;
    std::replace(root_norm.begin(), root_norm.end(), '\\', '/');
    while (root_norm.size() > 1 && root_norm.back() == '/') {
        root_norm.pop_back();
    }
    std::string root_prefix = root_norm + "/";

    for (const auto& item : imports->arr_val) {
        const JsonValue* spec_v = item.Get("specifier");
        const JsonValue* ok_v = item.Get("ok");
        const JsonValue* res_v = item.Get("resolved");
        if (!spec_v || spec_v->type != JsonValue::Type::STRING_VAL ||
            !ok_v || ok_v->type != JsonValue::Type::BOOL_VAL || !ok_v->bool_val ||
            !res_v || res_v->type != JsonValue::Type::STRING_VAL) {
            continue;
        }
        std::string resolved = res_v->str_val;
        std::replace(resolved.begin(), resolved.end(), '\\', '/');
        if (resolved.rfind(root_prefix, 0) != 0) continue;
        std::string proj_rel = resolved.substr(root_prefix.size());
        std::string clean_proj_rel;
        if (NormalizeProjectRelPath(proj_rel, clean_proj_rel) && !IsInsideNodeModules(clean_proj_rel)) {
            out[spec_v->str_val] = clean_proj_rel;
        }
    }
    return out;
}
#endif

// ----------------------------------------------------------------------------
// Static Type Representation & Cross-File Export/Type Helpers
// ----------------------------------------------------------------------------
struct JsType {
    enum class Kind {
        DYNAMIC_UNKNOWN = 0,
        PRIMITIVE_OR_BUILTIN,
        EXTERNAL_MODULE,
        PROJECT_TYPE,
        MODULE_NAMESPACE
    };
    Kind kind = Kind::DYNAMIC_UNKNOWN;
    std::string value;       // type_usr, module_rel, or builtin name
    std::string promise_arg; // optional inner type_usr for Promise<T>
};

std::string EncodeTypeHint(const JsType& t) {
    switch (t.kind) {
        case JsType::Kind::PROJECT_TYPE:
            if (!t.value.empty()) return "type|" + t.value;
            return "";
        case JsType::Kind::MODULE_NAMESPACE:
            if (!t.value.empty()) return "mod|" + t.value;
            return "";
        case JsType::Kind::EXTERNAL_MODULE:
            return "ext|" + t.value;
        case JsType::Kind::PRIMITIVE_OR_BUILTIN:
            if (t.value == "Promise" && !t.promise_arg.empty()) {
                return "promise|" + t.promise_arg;
            }
            return "prim|" + t.value;
        case JsType::Kind::DYNAMIC_UNKNOWN:
            return "";
    }
    return "";
}

JsType DecodeTypeHint(const std::string& raw) {
    JsType t;
    if (raw.rfind("type|", 0) == 0) {
        t.kind = JsType::Kind::PROJECT_TYPE;
        t.value = raw.substr(5);
    } else if (raw.rfind("mod|", 0) == 0) {
        t.kind = JsType::Kind::MODULE_NAMESPACE;
        t.value = raw.substr(4);
    } else if (raw.rfind("ext|", 0) == 0) {
        t.kind = JsType::Kind::EXTERNAL_MODULE;
        t.value = raw.substr(4);
    } else if (raw.rfind("promise|", 0) == 0) {
        t.kind = JsType::Kind::PRIMITIVE_OR_BUILTIN;
        t.value = "Promise";
        t.promise_arg = raw.substr(8);
    } else if (raw.rfind("prim|", 0) == 0) {
        t.kind = JsType::Kind::PRIMITIVE_OR_BUILTIN;
        t.value = raw.substr(5);
    }
    return t;
}

std::string ResolveExportUsr(
    const std::string& target_rel,
    const std::string& export_name,
    ISymbolLookupView& view,
    int depth = 0,
    std::unordered_set<std::string>* visited = nullptr) {
    if (depth > 8 || target_rel.empty() || export_name.empty()) return "";
    std::unordered_set<std::string> local_vis;
    if (!visited) visited = &local_vis;
    std::string key = target_rel + "::" + export_name;
    if (!visited->insert(key).second) return "";

    std::string val = view.GetMetaValue("jsts_exp::" + key);
    if (!val.empty()) {
        if (val.rfind("reexp|", 0) == 0) {
            std::string rest = val.substr(6);
            size_t sep = rest.find('|');
            if (sep != std::string::npos) {
                return ResolveExportUsr(
                    rest.substr(0, sep), rest.substr(sep + 1), view, depth + 1, visited);
            }
            return "";
        }
        if (val.rfind("cjs_obj|", 0) == 0) {
            return "";
        }
        return val;
    }

    // Check `export * from './other'`
    auto star_entries = view.FindMetaByPrefix("jsts_star_exp::" + target_rel + "::");
    for (const auto& kv : star_entries) {
        std::string found = ResolveExportUsr(kv.second, export_name, view, depth + 1, visited);
        if (!found.empty()) return found;
    }

    // Direct fallback in target file symbols (for non-default named symbols)
    if (export_name != "default") {
        for (const std::string& cand : {
                 TypeUsr(target_rel, export_name),
                 FnUsr(target_rel, export_name),
                 VarUsr(target_rel, export_name)}) {
            if (!view.FindSymbolsByUsr(cand).empty()) return cand;
        }
    }
    return "";
}

bool ResolveMemberOnTypeUsr(
    const std::string& start_type_usr,
    const std::string& member_name,
    ISymbolLookupView& view,
    SymbolRecord& out_sym,
    const std::unordered_map<std::string, std::vector<std::string>>* extra_edges = nullptr) {
    if (start_type_usr.empty() || member_name.empty()) return false;
    std::queue<std::string> q;
    std::unordered_set<std::string> visited;
    q.push(start_type_usr);
    visited.insert(start_type_usr);

    while (!q.empty()) {
        std::string cur = q.front();
        q.pop();
        auto msyms = view.FindSymbolsByUsr(MethodUsr(cur, member_name));
        if (!msyms.empty()) {
            out_sym = msyms.front();
            return true;
        }
        auto fsyms = view.FindSymbolsByUsr(FieldUsr(cur, member_name));
        if (!fsyms.empty()) {
            out_sym = fsyms.front();
            return true;
        }

        if (extra_edges) {
            auto it = extra_edges->find(cur);
            if (it != extra_edges->end()) {
                for (const auto& sup : it->second) {
                    if (sup.rfind("jsts::type::", 0) == 0 && visited.insert(sup).second) {
                        q.push(sup);
                    }
                }
            }
        }

        auto rels = view.FindRelationsBySub(cur);
        for (const auto& r : rels) {
            if (r.relation_kind != RelationKind::EXTENDS &&
                r.relation_kind != RelationKind::IMPLEMENTS) {
                continue;
            }
            if (r.super_usr_key.rfind("jsts::type::", 0) == 0 &&
                visited.insert(r.super_usr_key).second) {
                q.push(r.super_usr_key);
            }
        }
    }
    return false;
}

// ----------------------------------------------------------------------------
// Lexical Scope Tree & Cursor Analysis State
// ----------------------------------------------------------------------------
enum class JsTsResolutionOutcome {
    NONE = 0,
    NOT_A_SYMBOL,
    DECL_SELF,
    RESOLVED_LOCAL,
    RESOLVED_SYMBOL,
    RESOLVED_MODULE_FILE,
    DYNAMIC_UNKNOWN,
    EXTERNAL_DEPENDENCY
};

struct JsTsCursorResult {
    JsTsResolutionOutcome outcome = JsTsResolutionOutcome::NONE;
    std::string symbol_name;
    std::string target_usr;
    std::string target_rel_path;
    SymbolKind target_kind = SymbolKind::VARIABLE;
    uint32_t local_line = 1;
    uint32_t local_start_col = 0;
    uint32_t local_end_col = 0;
    std::string local_display_label;
};

struct LocalBinding {
    std::string name;
    std::string usr;
    SymbolKind kind = SymbolKind::VARIABLE;
    uint32_t decl_start_byte = 0;
    uint32_t decl_end_byte = 0;
    uint32_t decl_line = 1;
    uint32_t decl_start_col = 0;
    uint32_t decl_end_col = 0;
    bool is_param = false;
    bool is_const = false;
    bool is_module_level = false;
    bool is_import = false;
    bool is_external_import = false;
    std::string import_target_usr;
    std::string import_module_rel;
    std::string raw_import_module;
    std::string raw_import_sym;
    JsType inferred_type;
};

struct ScopeNode {
    uint32_t scope_id = 0;
    int parent_idx = -1;
    uint32_t start_byte = 0;
    uint32_t end_byte = 0;
    bool is_function_scope = false;
    std::unordered_map<std::string, LocalBinding> bindings;
};

class JsTsFileAnalyzer {
public:
    enum class Mode {
        STAGE_A_EXTRACT = 0,
        STAGE_B_RESOLVE,
        CURSOR_QUERY
    };

    JsTsFileAnalyzer(
        Mode mode,
        int64_t file_id,
        const std::string& rel_path,
        const std::string& src,
        const LineIndexTable& lit,
        const ModuleResolverContext& resolver,
        ISymbolLookupView* view_opt,
        const std::atomic<bool>* cancel_opt = nullptr)
        : mode_(mode),
          file_id_(file_id),
          rel_path_(rel_path),
          src_(src),
          lit_(lit),
          resolver_(resolver),
          view_(view_opt),
          cancel_(cancel_opt) {}

    void SetCursor(uint32_t cursor_byte) {
        has_cursor_ = true;
        cursor_byte_ = cursor_byte;
    }

    FileIndexBatch stage_a_batch;
    std::vector<ReferenceRecord> stage_b_refs;
    std::vector<TypeRelationRecord> stage_b_relations;
    JsTsCursorResult cursor_res;

    void Analyze(TSNode root) {
        if (IsCancelled()) return;

        // Initialize root program scope (scope_id = 0)
        ScopeNode root_scope;
        root_scope.scope_id = next_scope_id_++;
        root_scope.parent_idx = -1;
        root_scope.start_byte = 0;
        root_scope.end_byte = static_cast<uint32_t>(src_.size());
        root_scope.is_function_scope = true;
        scopes_.push_back(std::move(root_scope));

        if (mode_ == Mode::CURSOR_QUERY) {
            CheckImmediateNonSymbolCursor(root);
            if (cursor_res.outcome == JsTsResolutionOutcome::NOT_A_SYMBOL) {
                return;
            }
        }

        // Pre-bind Stage B local type USRs from module scope for heritage resolution
        if (mode_ == Mode::STAGE_B_RESOLVE) {
            PreCollectModuleHeritage(root);
        }

        WalkStatementList(root, 0, "", "", true);

        if (mode_ == Mode::STAGE_B_RESOLVE) {
            EmitStageBRelations();
        }
    }

private:
    Mode mode_;
    int64_t file_id_ = 0;
    std::string rel_path_;
    const std::string& src_;
    const LineIndexTable& lit_;
    const ModuleResolverContext& resolver_;
    ISymbolLookupView* view_ = nullptr;
    const std::atomic<bool>* cancel_ = nullptr;

    bool has_cursor_ = false;
    uint32_t cursor_byte_ = 0;
    uint32_t next_scope_id_ = 0;
    std::vector<ScopeNode> scopes_;
    std::unordered_set<std::string> recorded_deps_;
    std::unordered_set<std::string> emitted_ref_keys_;

    // Raw heritage edges captured in this file for Stage B resolution
    struct RawHeritage {
        std::string sub_type_usr;
        std::string raw_super_name;
        RelationKind kind = RelationKind::EXTENDS;
    };
    std::vector<RawHeritage> raw_heritages_;
    std::unordered_map<std::string, std::vector<std::string>> resolved_type_edges_;

    // Local return-type cache within same file (usr -> JsType)
    std::unordered_map<std::string, JsType> local_fn_return_types_;
    std::unordered_map<std::string, JsType> local_type_aliases_;

    bool IsCancelled() const {
        return cancel_ && cancel_->load(std::memory_order_relaxed);
    }

    bool HitsCursor(TSNode n) const {
        if (!has_cursor_ || ts_node_is_null(n)) return false;
        uint32_t s = ts_node_start_byte(n);
        uint32_t e = ts_node_end_byte(n);
        return s <= cursor_byte_ && cursor_byte_ < e;
    }

    void CheckImmediateNonSymbolCursor(TSNode root) {
        TSNode leaf = ts_node_descendant_for_byte_range(root, cursor_byte_, cursor_byte_);
        if (ts_node_is_null(leaf)) {
            cursor_res.outcome = JsTsResolutionOutcome::NOT_A_SYMBOL;
            return;
        }
        const char* t = ts_node_type(leaf);
        if (!t) {
            cursor_res.outcome = JsTsResolutionOutcome::NOT_A_SYMBOL;
            return;
        }
        if (std::strcmp(t, "comment") == 0 ||
            std::strcmp(t, "number") == 0 ||
            std::strcmp(t, "regex") == 0 ||
            std::strcmp(t, "regex_pattern") == 0 ||
            std::strcmp(t, "true") == 0 ||
            std::strcmp(t, "false") == 0 ||
            std::strcmp(t, "null") == 0 ||
            std::strcmp(t, "undefined") == 0) {
            cursor_res.outcome = JsTsResolutionOutcome::NOT_A_SYMBOL;
            return;
        }
        // String literal is ONLY navigable when it's an import/export/require module specifier
        if (std::strcmp(t, "string") == 0 || std::strcmp(t, "string_fragment") == 0 ||
            std::strcmp(t, "template_string") == 0 || std::strcmp(t, "template_chars") == 0) {
            TSNode str_n = (std::strcmp(t, "string_fragment") == 0) ? ts_node_parent(leaf) : leaf;
            if (!IsModuleSpecifierStringNode(str_n)) {
                cursor_res.outcome = JsTsResolutionOutcome::NOT_A_SYMBOL;
            }
            return;
        }
        if (!ts_node_is_named(leaf)) {
            // Allow `this` and `super` which are anonymous/named keywords in some grammars
            std::string txt = NodeText(leaf, src_);
            if (txt != "this" && txt != "super") {
                cursor_res.outcome = JsTsResolutionOutcome::NOT_A_SYMBOL;
            }
        }
    }

    bool IsModuleSpecifierStringNode(TSNode str_node) const {
        if (!IsNodeType(str_node, "string")) return false;
        TSNode parent = ts_node_parent(str_node);
        if (ts_node_is_null(parent)) return false;
        if (IsNodeType(parent, "import_statement") || IsNodeType(parent, "export_statement")) {
            TSNode src_f = ts_node_child_by_field_name(parent, "source", 6);
            return !ts_node_is_null(src_f) && ts_node_eq(src_f, str_node);
        }
        if (IsNodeType(parent, "arguments")) {
            TSNode call = ts_node_parent(parent);
            if (IsNodeType(call, "call_expression")) {
                TSNode fn = ts_node_child_by_field_name(call, "function", 8);
                return IsNodeType(fn, "identifier") && NodeText(fn, src_) == "require";
            }
        }
        return false;
    }

    int PushScope(int parent_idx, TSNode node, bool is_fn_scope) {
        ScopeNode sc;
        sc.scope_id = next_scope_id_++;
        sc.parent_idx = parent_idx;
        sc.start_byte = ts_node_start_byte(node);
        sc.end_byte = ts_node_end_byte(node);
        sc.is_function_scope = is_fn_scope;
        int idx = static_cast<int>(scopes_.size());
        scopes_.push_back(std::move(sc));
        return idx;
    }

    int EffectiveScopeForVar(int scope_idx) const {
        int cur = scope_idx;
        while (cur >= 0) {
            if (scopes_[static_cast<size_t>(cur)].is_function_scope) return cur;
            cur = scopes_[static_cast<size_t>(cur)].parent_idx;
        }
        return 0;
    }

    void BindInScope(int scope_idx, LocalBinding b, bool is_var_hoist = false) {
        if (b.name.empty()) return;
        int target_idx = is_var_hoist ? EffectiveScopeForVar(scope_idx) : scope_idx;
        if (target_idx < 0 || target_idx >= static_cast<int>(scopes_.size())) return;
        ScopeNode& sc = scopes_[static_cast<size_t>(target_idx)];
        if (b.usr.empty()) {
            b.usr = LocalUsr(rel_path_, sc.scope_id, b.name);
        }
        sc.bindings[b.name] = std::move(b);
    }

    const LocalBinding* LookupBinding(int scope_idx, const std::string& name) const {
        int cur = scope_idx;
        while (cur >= 0 && cur < static_cast<int>(scopes_.size())) {
            const ScopeNode& sc = scopes_[static_cast<size_t>(cur)];
            auto it = sc.bindings.find(name);
            if (it != sc.bindings.end()) return &it->second;
            cur = sc.parent_idx;
        }
        return nullptr;
    }

    void AddDep(const std::string& target_rel) {
        if (target_rel.empty() || target_rel == rel_path_) return;
        if (recorded_deps_.insert(target_rel).second) {
            stage_a_batch.file_deps.push_back(target_rel);
        }
    }

    void AddSymbol(
        const std::string& usr,
        const std::string& name,
        SymbolKind kind,
        const std::string& container_name,
        const std::string& sig_hint,
        TSNode name_node) {
        if (mode_ != Mode::STAGE_A_EXTRACT || usr.empty() || name.empty() || ts_node_is_null(name_node)) return;
        SymbolRecord sr;
        sr.usr_key = usr;
        sr.name = name;
        sr.name_lower = common::FoldAsciiLower(name);
        sr.kind = kind;
        sr.container_name = container_name;
        sr.signature_hint = sig_hint;
        sr.file_id = file_id_;
        sr.rel_path = rel_path_;
        FillNodeCoords(name_node, src_, lit_, sr.start_line, sr.start_col, sr.end_line, sr.end_col);
        sr.is_definition = 1;
        stage_a_batch.symbols.push_back(std::move(sr));
    }

    void EmitRef(TSNode n, const std::string& target_usr, RefKind ref_kind) {
        if (mode_ != Mode::STAGE_B_RESOLVE || ts_node_is_null(n) || target_usr.empty()) return;
        uint32_t sl = 1, sc = 0, el = 1, ec = 0;
        FillNodeCoords(n, src_, lit_, sl, sc, el, ec);
        std::string key = target_usr + "|" + std::to_string(sl) + ":" + std::to_string(sc);
        if (!emitted_ref_keys_.insert(key).second) return;

        ReferenceRecord r;
        r.target_usr_key = target_usr;
        r.file_id = file_id_;
        r.rel_path = rel_path_;
        r.line = sl;
        r.start_col = sc;
        r.end_col = ec;
        r.ref_kind = ref_kind;
        r.line_snippet = lit_.GetLineSnippet(src_, sl);
        stage_b_refs.push_back(std::move(r));
    }

    void SetCursorDeclSelf(
        const std::string& sym_name,
        const std::string& target_usr,
        SymbolKind kind,
        TSNode n) {
        if (mode_ != Mode::CURSOR_QUERY || !HitsCursor(n)) return;
        cursor_res.outcome = JsTsResolutionOutcome::DECL_SELF;
        cursor_res.symbol_name = sym_name;
        cursor_res.target_usr = target_usr;
        cursor_res.target_kind = kind;
        uint32_t el = 1, ec = 0;
        FillNodeCoords(n, src_, lit_, cursor_res.local_line, cursor_res.local_start_col, el, ec);
        cursor_res.local_end_col = ec;
    }

    // Resolve type name string (e.g. "IWorker", "Ns.User", "any", "string") in given scope
    JsType ResolveTypeName(const std::string& raw_name, int scope_idx) {
        JsType t;
        std::string name = Trim(raw_name);
        if (name.empty()) return t;
        if (name == "any" || name == "unknown") {
            t.kind = JsType::Kind::DYNAMIC_UNKNOWN;
            return t;
        }
        if (IsTsPrimitiveTypeKeyword(name)) {
            t.kind = JsType::Kind::PRIMITIVE_OR_BUILTIN;
            t.value = name;
            return t;
        }
        if (IsJsBuiltinOrRuntimeGlobal(name)) {
            t.kind = JsType::Kind::PRIMITIVE_OR_BUILTIN;
            t.value = name;
            return t;
        }

        // Qualified type name `Ns.Foo`
        size_t dot = name.find('.');
        if (dot != std::string::npos) {
            std::string head = name.substr(0, dot);
            std::string tail = name.substr(dot + 1);
            const LocalBinding* b = LookupBinding(scope_idx, head);
            if (b && b->is_external_import) {
                t.kind = JsType::Kind::EXTERNAL_MODULE;
                t.value = name;
                return t;
            }
            if (b && !b->import_module_rel.empty() && view_) {
                std::string exp_usr = ResolveExportUsr(b->import_module_rel, tail, *view_);
                if (!exp_usr.empty()) {
                    t.kind = JsType::Kind::PROJECT_TYPE;
                    t.value = exp_usr;
                    return t;
                }
            }
            return t;
        }

        const LocalBinding* b = LookupBinding(scope_idx, name);
        if (b) {
            if (b->is_external_import) {
                t.kind = JsType::Kind::EXTERNAL_MODULE;
                t.value = name;
                return t;
            }
            if (b->is_import) {
                std::string target = ResolveBindingTargetUsr(*b);
                if (!target.empty()) {
                    // Check type alias redirection
                    if (view_) {
                        std::string alias_tgt = view_->GetMetaValue("jsts_alias::" + target);
                        if (!alias_tgt.empty()) return DecodeTypeHint(alias_tgt);
                    }
                    t.kind = JsType::Kind::PROJECT_TYPE;
                    t.value = target;
                    return t;
                }
                if (!b->import_module_rel.empty()) {
                    t.kind = JsType::Kind::MODULE_NAMESPACE;
                    t.value = b->import_module_rel;
                    return t;
                }
            }
            if (!b->usr.empty() && b->usr.rfind("jsts::type::", 0) == 0) {
                auto ait = local_type_aliases_.find(b->usr);
                if (ait != local_type_aliases_.end()) return ait->second;
                if (view_) {
                    std::string alias_tgt = view_->GetMetaValue("jsts_alias::" + b->usr);
                    if (!alias_tgt.empty()) return DecodeTypeHint(alias_tgt);
                }
                t.kind = JsType::Kind::PROJECT_TYPE;
                t.value = b->usr;
                return t;
            }
        }
        return t;
    }

    JsType ExtractTypeFromNode(TSNode tn, int scope_idx) {
        JsType empty;
        if (ts_node_is_null(tn)) return empty;
        const char* nt = ts_node_type(tn);
        if (!nt) return empty;

        if (std::strcmp(nt, "type_annotation") == 0 ||
            std::strcmp(nt, "parenthesized_type") == 0) {
            for (uint32_t i = 0; i < ts_node_named_child_count(tn); ++i) {
                JsType sub = ExtractTypeFromNode(ts_node_named_child(tn, i), scope_idx);
                if (sub.kind != JsType::Kind::DYNAMIC_UNKNOWN ||
                    Trim(NodeText(ts_node_named_child(tn, i), src_)) == "any" ||
                    Trim(NodeText(ts_node_named_child(tn, i), src_)) == "unknown") {
                    return sub;
                }
            }
            return empty;
        }
        if (std::strcmp(nt, "predefined_type") == 0 ||
            std::strcmp(nt, "type_identifier") == 0 ||
            std::strcmp(nt, "identifier") == 0 ||
            std::strcmp(nt, "nested_type_identifier") == 0) {
            return ResolveTypeName(NodeText(tn, src_), scope_idx);
        }
        if (std::strcmp(nt, "generic_type") == 0) {
            TSNode name_n = ts_node_child_by_field_name(tn, "name", 4);
            if (ts_node_is_null(name_n) && ts_node_named_child_count(tn) > 0) {
                name_n = ts_node_named_child(tn, 0);
            }
            std::string base = Trim(NodeText(name_n, src_));
            if (base == "Promise") {
                JsType pt;
                pt.kind = JsType::Kind::PRIMITIVE_OR_BUILTIN;
                pt.value = "Promise";
                TSNode targs = ts_node_child_by_field_name(tn, "type_arguments", 14);
                if (!ts_node_is_null(targs) && ts_node_named_child_count(targs) > 0) {
                    JsType inner = ExtractTypeFromNode(ts_node_named_child(targs, 0), scope_idx);
                    if (inner.kind == JsType::Kind::PROJECT_TYPE) {
                        pt.promise_arg = inner.value;
                    }
                }
                return pt;
            }
            return ResolveTypeName(base, scope_idx);
        }
        if (std::strcmp(nt, "array_type") == 0) {
            JsType at;
            at.kind = JsType::Kind::PRIMITIVE_OR_BUILTIN;
            at.value = "Array";
            return at;
        }
        if (std::strcmp(nt, "union_type") == 0) {
            JsType picked;
            int project_count = 0;
            for (uint32_t i = 0; i < ts_node_named_child_count(tn); ++i) {
                TSNode ch = ts_node_named_child(tn, i);
                std::string raw = Trim(NodeText(ch, src_));
                if (raw == "any" || raw == "unknown") return empty;
                if (raw == "null" || raw == "undefined" || raw == "void") continue;
                JsType sub = ExtractTypeFromNode(ch, scope_idx);
                if (sub.kind == JsType::Kind::PROJECT_TYPE) {
                    picked = sub;
                    project_count++;
                }
            }
            if (project_count == 1) return picked;
            return empty;
        }
        return empty;
    }

    std::string ResolveBindingTargetUsr(const LocalBinding& b) const {
        if (!b.is_import) return b.usr;
        if (!b.import_target_usr.empty()) return b.import_target_usr;
        if (view_ && !b.raw_import_module.empty() && !b.raw_import_sym.empty()) {
            auto mod = resolver_.ResolveSpecifier(rel_path_, b.raw_import_module);
            if (mod.kind == ModuleResolutionResult::Kind::PROJECT_FILE) {
                return ResolveExportUsr(mod.rel_path, b.raw_import_sym, *view_);
            }
        }
        return "";
    }

    void PreCollectModuleHeritage(TSNode root) {
        uint32_t cnt = ts_node_named_child_count(root);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_named_child(root, i);
            TSNode decl = ch;
            if (IsNodeType(ch, "export_statement")) {
                TSNode d = ts_node_child_by_field_name(ch, "declaration", 11);
                if (!ts_node_is_null(d)) decl = d;
            }
            if (IsNodeType(decl, "class_declaration") ||
                IsNodeType(decl, "abstract_class_declaration") ||
                IsNodeType(decl, "interface_declaration")) {
                TSNode nn = ts_node_child_by_field_name(decl, "name", 4);
                std::string tname = NodeText(nn, src_);
                if (tname.empty()) continue;
                std::string tusr = TypeUsr(rel_path_, tname);
                CollectHeritageFromNode(decl, tusr);
            }
        }
    }

    void CollectHeritageFromNode(TSNode decl, const std::string& sub_type_usr) {
        uint32_t cnt = ts_node_named_child_count(decl);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_named_child(decl, i);
            if (IsNodeType(ch, "class_heritage")) {
                // TS: contains extends_clause / implements_clause; JS: contains expression directly
                bool had_ts_clause = false;
                for (uint32_t j = 0; j < ts_node_named_child_count(ch); ++j) {
                    TSNode sub = ts_node_named_child(ch, j);
                    if (IsNodeType(sub, "extends_clause")) {
                        had_ts_clause = true;
                        TSNode val = ts_node_child_by_field_name(sub, "value", 5);
                        if (ts_node_is_null(val) && ts_node_named_child_count(sub) > 0) {
                            val = ts_node_named_child(sub, 0);
                        }
                        std::string bname = ExtractHeritageBaseName(val);
                        if (!bname.empty()) {
                            raw_heritages_.push_back({sub_type_usr, bname, RelationKind::EXTENDS});
                        }
                    } else if (IsNodeType(sub, "implements_clause")) {
                        had_ts_clause = true;
                        for (uint32_t k = 0; k < ts_node_named_child_count(sub); ++k) {
                            std::string iname = ExtractHeritageBaseName(ts_node_named_child(sub, k));
                            if (!iname.empty()) {
                                raw_heritages_.push_back({sub_type_usr, iname, RelationKind::IMPLEMENTS});
                            }
                        }
                    }
                }
                if (!had_ts_clause && ts_node_named_child_count(ch) > 0) {
                    std::string bname = ExtractHeritageBaseName(ts_node_named_child(ch, 0));
                    if (!bname.empty()) {
                        raw_heritages_.push_back({sub_type_usr, bname, RelationKind::EXTENDS});
                    }
                }
            } else if (IsNodeType(ch, "extends_type_clause")) {
                for (uint32_t k = 0; k < ts_node_named_child_count(ch); ++k) {
                    std::string bname = ExtractHeritageBaseName(ts_node_named_child(ch, k));
                    if (!bname.empty()) {
                        raw_heritages_.push_back({sub_type_usr, bname, RelationKind::EXTENDS});
                    }
                }
            }
        }
    }

    std::string ExtractHeritageBaseName(TSNode n) const {
        if (ts_node_is_null(n)) return "";
        if (IsNodeType(n, "generic_type")) {
            TSNode nn = ts_node_child_by_field_name(n, "name", 4);
            if (!ts_node_is_null(nn)) return Trim(NodeText(nn, src_));
        }
        if (IsNodeType(n, "identifier") || IsNodeType(n, "type_identifier") ||
            IsNodeType(n, "member_expression") || IsNodeType(n, "nested_type_identifier")) {
            return Trim(NodeText(n, src_));
        }
        return "";
    }

    void EmitStageBRelations() {
        if (!view_) return;
        // 1. Resolve raw heritage edges to canonical USRs
        for (const auto& rh : raw_heritages_) {
            JsType sup_t = ResolveTypeName(rh.raw_super_name, 0);
            std::string sup_usr = (sup_t.kind == JsType::Kind::PROJECT_TYPE && !sup_t.value.empty())
                                      ? sup_t.value
                                      : ("jsts_ext::" + rh.raw_super_name);
            stage_b_relations.push_back(
                TypeRelationRecord{0, rh.sub_type_usr, sup_usr, rh.kind, file_id_});
            if (sup_t.kind == JsType::Kind::PROJECT_TYPE && !sup_t.value.empty()) {
                resolved_type_edges_[rh.sub_type_usr].push_back(sup_t.value);
            }
        }

        // 2. For every method in this file, emit OVERRIDES_METHOD edges to ancestor methods
        auto my_syms = view_->FindSymbolsInFile(file_id_);
        for (const auto& s : my_syms) {
            if (s.kind != SymbolKind::METHOD) continue;
            std::string owner_type_usr;
            std::string mname;
            if (!SplitMemberUsr(s.usr_key, owner_type_usr, mname)) continue;

            std::queue<std::string> q;
            std::unordered_set<std::string> visited;
            visited.insert(owner_type_usr);

            auto enqueue_edges = [&](const std::string& tusr) {
                auto it = resolved_type_edges_.find(tusr);
                if (it != resolved_type_edges_.end()) {
                    for (const auto& sup : it->second) {
                        if (visited.insert(sup).second) q.push(sup);
                    }
                }
                auto rels = view_->FindRelationsBySub(tusr);
                for (const auto& r : rels) {
                    if (r.relation_kind != RelationKind::EXTENDS &&
                        r.relation_kind != RelationKind::IMPLEMENTS) {
                        continue;
                    }
                    if (r.super_usr_key.rfind("jsts::type::", 0) == 0 &&
                        visited.insert(r.super_usr_key).second) {
                        q.push(r.super_usr_key);
                    }
                }
            };

            enqueue_edges(owner_type_usr);
            while (!q.empty()) {
                std::string anc = q.front();
                q.pop();
                std::string anc_method_usr = MethodUsr(anc, mname);
                if (!view_->FindSymbolsByUsr(anc_method_usr).empty()) {
                    stage_b_relations.push_back(TypeRelationRecord{
                        0, s.usr_key, anc_method_usr, RelationKind::OVERRIDES_METHOD, file_id_});
                }
                enqueue_edges(anc);
            }
        }
    }

    // Pre-registers hoisted declarations (imports, functions, classes, interfaces, types, enums)
    // in `scope_idx` so forward references within the same scope resolve cleanly.
    void PreRegisterScopeDeclarations(
        TSNode container,
        int scope_idx,
        bool is_module_scope) {
        uint32_t cnt = ts_node_named_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            if (IsCancelled()) return;
            TSNode ch = ts_node_named_child(container, i);
            const char* ct = ts_node_type(ch);
            if (!ct) continue;

            if (std::strcmp(ct, "import_statement") == 0) {
                ProcessImportStatement(ch, scope_idx, true);
                continue;
            }

            bool is_export = false;
            bool is_default_export = false;
            TSNode decl = ch;
            if (std::strcmp(ct, "export_statement") == 0) {
                is_export = true;
                std::string etxt = NodeText(ch, src_);
                if (etxt.find("export default") != std::string::npos) {
                    is_default_export = true;
                }
                TSNode d = ts_node_child_by_field_name(ch, "declaration", 11);
                if (!ts_node_is_null(d)) {
                    decl = d;
                    ct = ts_node_type(decl);
                    if (!ct) continue;
                } else {
                    continue;
                }
            }

            if (std::strcmp(ct, "function_declaration") == 0 ||
                std::strcmp(ct, "generator_function_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(decl, "name", 4);
                std::string fname = NodeText(nn, src_);
                if (fname.empty()) continue;
                std::string usr = is_module_scope ? FnUsr(rel_path_, fname)
                                                  : LocalUsr(rel_path_, scopes_[scope_idx].scope_id, fname);
                LocalBinding b;
                b.name = fname;
                b.usr = usr;
                b.kind = SymbolKind::FUNCTION;
                b.is_module_level = is_module_scope;
                b.decl_start_byte = ts_node_start_byte(nn);
                b.decl_end_byte = ts_node_end_byte(nn);
                uint32_t el = 1;
                FillNodeCoords(nn, src_, lit_, b.decl_line, b.decl_start_col, el, b.decl_end_col);

                TSNode ret_n = ts_node_child_by_field_name(decl, "return_type", 11);
                if (!ts_node_is_null(ret_n)) {
                    JsType rt = ExtractTypeFromNode(ret_n, scope_idx);
                    if (rt.kind != JsType::Kind::DYNAMIC_UNKNOWN) {
                        local_fn_return_types_[usr] = rt;
                        if (mode_ == Mode::STAGE_A_EXTRACT) {
                            std::string enc = EncodeTypeHint(rt);
                            if (!enc.empty()) stage_a_batch.meta_entries.emplace_back("jsts_ret::" + usr, enc);
                        }
                    }
                }
                BindInScope(scope_idx, std::move(b));

                if (is_module_scope && mode_ == Mode::STAGE_A_EXTRACT) {
                    AddSymbol(usr, fname, SymbolKind::FUNCTION, ModuleShortName(rel_path_),
                              "function " + fname + "()", nn);
                    if (is_export) {
                        stage_a_batch.meta_entries.emplace_back("jsts_exp::" + rel_path_ + "::" + fname, usr);
                        if (is_default_export) {
                            stage_a_batch.meta_entries.emplace_back("jsts_exp::" + rel_path_ + "::default", usr);
                        }
                    }
                }
            } else if (std::strcmp(ct, "class_declaration") == 0 ||
                       std::strcmp(ct, "abstract_class_declaration") == 0 ||
                       std::strcmp(ct, "interface_declaration") == 0 ||
                       std::strcmp(ct, "enum_declaration") == 0 ||
                       std::strcmp(ct, "type_alias_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(decl, "name", 4);
                std::string tname = NodeText(nn, src_);
                if (tname.empty()) continue;
                std::string tusr = is_module_scope ? TypeUsr(rel_path_, tname)
                                                   : LocalUsr(rel_path_, scopes_[scope_idx].scope_id, tname);
                SymbolKind sk = SymbolKind::CLASS;
                std::string prefix = "class ";
                if (std::strcmp(ct, "interface_declaration") == 0) {
                    sk = SymbolKind::INTERFACE;
                    prefix = "interface ";
                } else if (std::strcmp(ct, "enum_declaration") == 0) {
                    sk = SymbolKind::ENUM;
                    prefix = "enum ";
                } else if (std::strcmp(ct, "type_alias_declaration") == 0) {
                    sk = SymbolKind::TYPE_ALIAS;
                    prefix = "type ";
                }
                LocalBinding b;
                b.name = tname;
                b.usr = tusr;
                b.kind = sk;
                b.is_module_level = is_module_scope;
                b.decl_start_byte = ts_node_start_byte(nn);
                b.decl_end_byte = ts_node_end_byte(nn);
                uint32_t el = 1;
                FillNodeCoords(nn, src_, lit_, b.decl_line, b.decl_start_col, el, b.decl_end_col);
                b.inferred_type = JsType{JsType::Kind::PROJECT_TYPE, tusr, ""};
                BindInScope(scope_idx, std::move(b));

                if (is_module_scope && mode_ == Mode::STAGE_A_EXTRACT) {
                    AddSymbol(tusr, tname, sk, ModuleShortName(rel_path_), prefix + tname, nn);
                    if (is_export) {
                        stage_a_batch.meta_entries.emplace_back("jsts_exp::" + rel_path_ + "::" + tname, tusr);
                        if (is_default_export) {
                            stage_a_batch.meta_entries.emplace_back("jsts_exp::" + rel_path_ + "::default", tusr);
                        }
                    }
                    if (sk == SymbolKind::TYPE_ALIAS) {
                        TSNode val_n = ts_node_child_by_field_name(decl, "value", 5);
                        JsType vt = ExtractTypeFromNode(val_n, scope_idx);
                        std::string enc = EncodeTypeHint(vt);
                        if (!enc.empty()) {
                            local_type_aliases_[tusr] = vt;
                            stage_a_batch.meta_entries.emplace_back("jsts_alias::" + tusr, enc);
                        }
                    }
                }
            }
        }
    }

    void WalkStatementList(
        TSNode container,
        int scope_idx,
        const std::string& cur_cls_usr,
        const std::string& cur_cls_name,
        bool is_module_scope) {
        PreRegisterScopeDeclarations(container, scope_idx, is_module_scope);

        uint32_t cnt = ts_node_named_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            if (IsCancelled()) return;
            TSNode ch = ts_node_named_child(container, i);
            WalkStatement(ch, scope_idx, cur_cls_usr, cur_cls_name, is_module_scope);
        }
    }

    void WalkStatement(
        TSNode node,
        int scope_idx,
        const std::string& cur_cls_usr,
        const std::string& cur_cls_name,
        bool is_module_scope) {
        if (ts_node_is_null(node) || IsCancelled()) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "import_statement") == 0) {
            ProcessImportStatement(node, scope_idx, false);
            return;
        }
        if (std::strcmp(t, "export_statement") == 0) {
            ProcessExportStatement(node, scope_idx, cur_cls_usr, cur_cls_name, is_module_scope);
            return;
        }
        if (std::strcmp(t, "lexical_declaration") == 0 ||
            std::strcmp(t, "variable_declaration") == 0) {
            ProcessVariableDeclaration(node, scope_idx, cur_cls_usr, is_module_scope, false, false);
            return;
        }
        if (std::strcmp(t, "function_declaration") == 0 ||
            std::strcmp(t, "generator_function_declaration") == 0) {
            ProcessFunctionDeclaration(node, scope_idx, cur_cls_usr, is_module_scope);
            return;
        }
        if (std::strcmp(t, "class_declaration") == 0 ||
            std::strcmp(t, "abstract_class_declaration") == 0) {
            ProcessClassDeclaration(node, scope_idx, is_module_scope);
            return;
        }
        if (std::strcmp(t, "interface_declaration") == 0) {
            ProcessInterfaceDeclaration(node, scope_idx, is_module_scope);
            return;
        }
        if (std::strcmp(t, "enum_declaration") == 0) {
            ProcessEnumDeclaration(node, scope_idx, is_module_scope);
            return;
        }
        if (std::strcmp(t, "type_alias_declaration") == 0) {
            TSNode nn = ts_node_child_by_field_name(node, "name", 4);
            std::string tname = NodeText(nn, src_);
            const LocalBinding* b = LookupBinding(scope_idx, tname);
            if (b) SetCursorDeclSelf(tname, b->usr, SymbolKind::TYPE_ALIAS, nn);
            TSNode val_n = ts_node_child_by_field_name(node, "value", 5);
            if (!ts_node_is_null(val_n)) WalkTypeNodeRefs(val_n, scope_idx);
            return;
        }
        if (std::strcmp(t, "statement_block") == 0) {
            int blk_scope = PushScope(scope_idx, node, false);
            WalkStatementList(node, blk_scope, cur_cls_usr, cur_cls_name, false);
            return;
        }
        if (std::strcmp(t, "for_statement") == 0) {
            int fscope = PushScope(scope_idx, node, false);
            TSNode init = ts_node_child_by_field_name(node, "initializer", 11);
            TSNode cond = ts_node_child_by_field_name(node, "condition", 9);
            TSNode incr = ts_node_child_by_field_name(node, "increment", 9);
            TSNode body = ts_node_child_by_field_name(node, "body", 4);
            if (!ts_node_is_null(init)) WalkStatement(init, fscope, cur_cls_usr, cur_cls_name, false);
            if (!ts_node_is_null(cond)) WalkExpression(cond, fscope, cur_cls_usr);
            if (!ts_node_is_null(incr)) WalkExpression(incr, fscope, cur_cls_usr);
            if (!ts_node_is_null(body)) WalkStatement(body, fscope, cur_cls_usr, cur_cls_name, false);
            return;
        }
        if (std::strcmp(t, "for_in_statement") == 0) {
            int fscope = PushScope(scope_idx, node, false);
            TSNode right = ts_node_child_by_field_name(node, "right", 5);
            TSNode left = ts_node_child_by_field_name(node, "left", 4);
            TSNode body = ts_node_child_by_field_name(node, "body", 4);
            if (!ts_node_is_null(right)) WalkExpression(right, scope_idx, cur_cls_usr);
            if (!ts_node_is_null(left)) {
                BindPattern(left, fscope, false, JsType{}, false, false);
            }
            if (!ts_node_is_null(body)) WalkStatement(body, fscope, cur_cls_usr, cur_cls_name, false);
            return;
        }
        if (std::strcmp(t, "catch_clause") == 0) {
            int cscope = PushScope(scope_idx, node, false);
            TSNode param = ts_node_child_by_field_name(node, "parameter", 9);
            TSNode ptype = ts_node_child_by_field_name(node, "type", 4);
            TSNode body = ts_node_child_by_field_name(node, "body", 4);
            JsType pt = ExtractTypeFromNode(ptype, cscope);
            if (!ts_node_is_null(param)) BindPattern(param, cscope, false, pt, true, false);
            if (!ts_node_is_null(body)) WalkStatement(body, cscope, cur_cls_usr, cur_cls_name, false);
            return;
        }
        if (std::strcmp(t, "expression_statement") == 0) {
            for (uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
                TSNode inner = ts_node_named_child(node, i);
                if (is_module_scope && IsNodeType(inner, "assignment_expression")) {
                    ProcessModuleLevelAssignment(inner, scope_idx);
                } else {
                    WalkExpression(inner, scope_idx, cur_cls_usr);
                }
            }
            return;
        }

        // Generic statement containers: if_statement, return_statement, while_statement, switch_statement, try_statement, etc.
        uint32_t cnt = ts_node_named_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_named_child(node, i);
            const char* ct = ts_node_type(ch);
            if (!ct) continue;
            if (std::strcmp(ct, "statement_block") == 0 ||
                std::strcmp(ct, "if_statement") == 0 ||
                std::strcmp(ct, "else_clause") == 0 ||
                std::strcmp(ct, "for_statement") == 0 ||
                std::strcmp(ct, "for_in_statement") == 0 ||
                std::strcmp(ct, "while_statement") == 0 ||
                std::strcmp(ct, "do_statement") == 0 ||
                std::strcmp(ct, "try_statement") == 0 ||
                std::strcmp(ct, "catch_clause") == 0 ||
                std::strcmp(ct, "finally_clause") == 0 ||
                std::strcmp(ct, "switch_statement") == 0 ||
                std::strcmp(ct, "switch_body") == 0 ||
                std::strcmp(ct, "switch_case") == 0 ||
                std::strcmp(ct, "switch_default") == 0 ||
                std::strcmp(ct, "lexical_declaration") == 0 ||
                std::strcmp(ct, "variable_declaration") == 0 ||
                std::strcmp(ct, "function_declaration") == 0 ||
                std::strcmp(ct, "generator_function_declaration") == 0 ||
                std::strcmp(ct, "class_declaration") == 0 ||
                std::strcmp(ct, "expression_statement") == 0) {
                WalkStatement(ch, scope_idx, cur_cls_usr, cur_cls_name, false);
            } else {
                WalkExpression(ch, scope_idx, cur_cls_usr);
            }
        }
    }

    void ProcessImportStatement(TSNode stmt, int scope_idx, bool bind_only) {
        TSNode source_n = ts_node_child_by_field_name(stmt, "source", 6);
        std::string spec = UnquoteJsString(NodeText(source_n, src_));
        auto mod_res = resolver_.ResolveSpecifier(rel_path_, spec);
        bool is_project_mod = (mod_res.kind == ModuleResolutionResult::Kind::PROJECT_FILE);

        if (is_project_mod && mode_ == Mode::STAGE_A_EXTRACT) {
            AddDep(mod_res.rel_path);
        }

        if (!bind_only && !ts_node_is_null(source_n) && HitsCursor(source_n)) {
            cursor_res.symbol_name = spec;
            if (is_project_mod) {
                cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                cursor_res.target_rel_path = mod_res.rel_path;
                cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
            } else {
                cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
            }
            return;
        }

        uint32_t cnt = ts_node_named_child_count(stmt);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_named_child(stmt, i);
            if (!IsNodeType(ch, "import_clause")) continue;
            uint32_t icnt = ts_node_named_child_count(ch);
            for (uint32_t j = 0; j < icnt; ++j) {
                TSNode item = ts_node_named_child(ch, j);
                if (IsNodeType(item, "identifier")) {
                    // Default import: import Def from './mod'
                    std::string local_name = NodeText(item, src_);
                    HandleImportedBinding(item, TSNode{}, local_name, "default", spec, mod_res, scope_idx, bind_only);
                } else if (IsNodeType(item, "namespace_import")) {
                    // import * as ns from './mod'
                    TSNode id_n = ts_node_named_child_count(item) > 0 ? ts_node_named_child(item, 0) : TSNode{};
                    std::string local_name = NodeText(id_n, src_);
                    if (!local_name.empty()) {
                        if (bind_only) {
                            LocalBinding b;
                            b.name = local_name;
                            b.is_import = true;
                            b.is_module_level = true;
                            b.is_external_import = !is_project_mod;
                            b.import_module_rel = is_project_mod ? mod_res.rel_path : "";
                            b.raw_import_module = spec;
                            b.kind = SymbolKind::MODULE_OR_NAMESPACE;
                            b.inferred_type = is_project_mod
                                ? JsType{JsType::Kind::MODULE_NAMESPACE, mod_res.rel_path, ""}
                                : JsType{JsType::Kind::EXTERNAL_MODULE, spec, ""};
                            BindInScope(scope_idx, std::move(b));
                        } else if (HitsCursor(id_n)) {
                            cursor_res.symbol_name = local_name;
                            if (is_project_mod) {
                                cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                                cursor_res.target_rel_path = mod_res.rel_path;
                                cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                            } else {
                                cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                            }
                        }
                    }
                } else if (IsNodeType(item, "named_imports")) {
                    uint32_t ncnt = ts_node_named_child_count(item);
                    for (uint32_t k = 0; k < ncnt; ++k) {
                        TSNode sp = ts_node_named_child(item, k);
                        if (!IsNodeType(sp, "import_specifier")) continue;
                        TSNode orig_n = ts_node_child_by_field_name(sp, "name", 4);
                        TSNode alias_n = ts_node_child_by_field_name(sp, "alias", 5);
                        std::string orig_name = NodeText(orig_n, src_);
                        std::string local_name = ts_node_is_null(alias_n) ? orig_name : NodeText(alias_n, src_);
                        HandleImportedBinding(orig_n, alias_n, local_name, orig_name, spec, mod_res, scope_idx, bind_only);
                    }
                }
            }
        }
    }

    void HandleImportedBinding(
        TSNode orig_node,
        TSNode alias_node,
        const std::string& local_name,
        const std::string& export_name,
        const std::string& spec,
        const ModuleResolutionResult& mod_res,
        int scope_idx,
        bool bind_only) {
        if (local_name.empty()) return;
        bool is_project_mod = (mod_res.kind == ModuleResolutionResult::Kind::PROJECT_FILE);
        std::string resolved_usr;
        if (is_project_mod && view_) {
            resolved_usr = ResolveExportUsr(mod_res.rel_path, export_name, *view_);
        }

        if (bind_only) {
            LocalBinding b;
            b.name = local_name;
            b.is_import = true;
            b.is_module_level = true;
            b.is_external_import = !is_project_mod;
            b.import_module_rel = is_project_mod ? mod_res.rel_path : "";
            b.import_target_usr = resolved_usr;
            b.raw_import_module = spec;
            b.raw_import_sym = export_name;
            b.decl_start_byte = ts_node_start_byte(ts_node_is_null(alias_node) ? orig_node : alias_node);
            b.decl_end_byte = ts_node_end_byte(ts_node_is_null(alias_node) ? orig_node : alias_node);
            uint32_t el = 1;
            FillNodeCoords(ts_node_is_null(alias_node) ? orig_node : alias_node, src_, lit_,
                           b.decl_line, b.decl_start_col, el, b.decl_end_col);
            if (!is_project_mod) {
                b.inferred_type = JsType{JsType::Kind::EXTERNAL_MODULE, spec, ""};
            } else if (!resolved_usr.empty() && resolved_usr.rfind("jsts::type::", 0) == 0) {
                b.inferred_type = JsType{JsType::Kind::PROJECT_TYPE, resolved_usr, ""};
            } else if (resolved_usr.empty() && export_name == "default") {
                b.inferred_type = JsType{JsType::Kind::MODULE_NAMESPACE, mod_res.rel_path, ""};
            }
            BindInScope(scope_idx, std::move(b));
            return;
        }

        if (is_project_mod && !resolved_usr.empty()) {
            EmitRef(orig_node, resolved_usr, RefKind::READ_OR_TYPE_REF);
        }

        bool hit_orig = HitsCursor(orig_node);
        bool hit_alias = HitsCursor(alias_node);
        if (hit_orig || hit_alias) {
            cursor_res.symbol_name = hit_alias ? local_name : export_name;
            if (!is_project_mod) {
                cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
            } else if (!resolved_usr.empty()) {
                cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                cursor_res.target_usr = resolved_usr;
            } else {
                cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                cursor_res.target_rel_path = mod_res.rel_path;
                cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
            }
        }
    }

    void ProcessExportStatement(
        TSNode stmt,
        int scope_idx,
        const std::string& cur_cls_usr,
        const std::string& cur_cls_name,
        bool is_module_scope) {
        TSNode source_n = ts_node_child_by_field_name(stmt, "source", 6);
        std::string spec = ts_node_is_null(source_n) ? "" : UnquoteJsString(NodeText(source_n, src_));
        ModuleResolutionResult mod_res;
        bool has_source = !spec.empty();
        if (has_source) {
            mod_res = resolver_.ResolveSpecifier(rel_path_, spec);
            if (mod_res.kind == ModuleResolutionResult::Kind::PROJECT_FILE && mode_ == Mode::STAGE_A_EXTRACT) {
                AddDep(mod_res.rel_path);
            }
            if (HitsCursor(source_n)) {
                cursor_res.symbol_name = spec;
                if (mod_res.kind == ModuleResolutionResult::Kind::PROJECT_FILE) {
                    cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                    cursor_res.target_rel_path = mod_res.rel_path;
                    cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                } else {
                    cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                }
                return;
            }
        }

        TSNode decl = ts_node_child_by_field_name(stmt, "declaration", 11);
        if (!ts_node_is_null(decl)) {
            if (IsNodeType(decl, "lexical_declaration") || IsNodeType(decl, "variable_declaration")) {
                std::string etxt = NodeText(stmt, src_);
                bool is_def = etxt.find("export default") != std::string::npos;
                ProcessVariableDeclaration(decl, scope_idx, cur_cls_usr, is_module_scope, true, is_def);
            } else {
                WalkStatement(decl, scope_idx, cur_cls_usr, cur_cls_name, is_module_scope);
            }
            return;
        }

        TSNode val_n = ts_node_child_by_field_name(stmt, "value", 5);
        if (!ts_node_is_null(val_n)) {
            // `export default Foo;` or `export default class { ... }`
            if (IsNodeType(val_n, "identifier")) {
                std::string sym_name = NodeText(val_n, src_);
                if (mode_ == Mode::STAGE_A_EXTRACT) {
                    const LocalBinding* b = LookupBinding(scope_idx, sym_name);
                    if (b && !b->usr.empty()) {
                        stage_a_batch.meta_entries.emplace_back("jsts_exp::" + rel_path_ + "::default", b->usr);
                    }
                }
            }
            WalkExpression(val_n, scope_idx, cur_cls_usr);
            return;
        }

        // `export { a, b as c }` or `export { Foo } from './other'` or `export * from './other'`
        uint32_t cnt = ts_node_named_child_count(stmt);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_named_child(stmt, i);
            if (IsNodeType(ch, "namespace_export")) {
                if (has_source && mod_res.kind == ModuleResolutionResult::Kind::PROJECT_FILE &&
                    mode_ == Mode::STAGE_A_EXTRACT) {
                    stage_a_batch.meta_entries.emplace_back(
                        "jsts_star_exp::" + rel_path_ + "::" + mod_res.rel_path, mod_res.rel_path);
                }
                continue;
            }
            if (IsNodeType(ch, "export_clause")) {
                for (uint32_t k = 0; k < ts_node_named_child_count(ch); ++k) {
                    TSNode sp = ts_node_named_child(ch, k);
                    if (!IsNodeType(sp, "export_specifier")) continue;
                    TSNode orig_n = ts_node_child_by_field_name(sp, "name", 4);
                    TSNode alias_n = ts_node_child_by_field_name(sp, "alias", 5);
                    std::string orig_name = NodeText(orig_n, src_);
                    std::string exp_name = ts_node_is_null(alias_n) ? orig_name : NodeText(alias_n, src_);
                    if (has_source) {
                        if (mod_res.kind == ModuleResolutionResult::Kind::PROJECT_FILE) {
                            if (mode_ == Mode::STAGE_A_EXTRACT) {
                                stage_a_batch.meta_entries.emplace_back(
                                    "jsts_exp::" + rel_path_ + "::" + exp_name,
                                    "reexp|" + mod_res.rel_path + "|" + orig_name);
                            }
                            if (view_) {
                                std::string tgt = ResolveExportUsr(mod_res.rel_path, orig_name, *view_);
                                if (!tgt.empty()) {
                                    EmitRef(orig_n, tgt, RefKind::READ_OR_TYPE_REF);
                                    if (HitsCursor(orig_n) || HitsCursor(alias_n)) {
                                        cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                                        cursor_res.symbol_name = HitsCursor(alias_n) ? exp_name : orig_name;
                                        cursor_res.target_usr = tgt;
                                    }
                                } else if (HitsCursor(orig_n) || HitsCursor(alias_n)) {
                                    cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                                    cursor_res.symbol_name = exp_name;
                                    cursor_res.target_rel_path = mod_res.rel_path;
                                    cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                                }
                            }
                        } else if (HitsCursor(orig_n) || HitsCursor(alias_n)) {
                            cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                            cursor_res.symbol_name = exp_name;
                        }
                    } else {
                        // Local `export { a, b as c }`
                        const LocalBinding* b = LookupBinding(scope_idx, orig_name);
                        if (b && !b->usr.empty()) {
                            std::string tgt = ResolveBindingTargetUsr(*b);
                            if (tgt.empty()) tgt = b->usr;
                            if (mode_ == Mode::STAGE_A_EXTRACT) {
                                stage_a_batch.meta_entries.emplace_back(
                                    "jsts_exp::" + rel_path_ + "::" + exp_name, tgt);
                            }
                            EmitRef(orig_n, tgt, RefKind::READ_OR_TYPE_REF);
                            if (HitsCursor(orig_n) || HitsCursor(alias_n)) {
                                ResolveBindingToCursor(*b, orig_n, orig_name);
                            }
                        }
                    }
                }
            } else if (IsNodeType(ch, "identifier")) {
                // e.g. `export * from ...` might have `*` anonymous; handle if identifier
                std::string sym_name = NodeText(ch, src_);
                const LocalBinding* b = LookupBinding(scope_idx, sym_name);
                if (b && mode_ == Mode::STAGE_A_EXTRACT && !b->usr.empty()) {
                    stage_a_batch.meta_entries.emplace_back("jsts_exp::" + rel_path_ + "::default", b->usr);
                }
                WalkExpression(ch, scope_idx, cur_cls_usr);
            }
        }
        // Check for `export * from './other'` (anonymous `*`)
        if (has_source && mod_res.kind == ModuleResolutionResult::Kind::PROJECT_FILE &&
            mode_ == Mode::STAGE_A_EXTRACT) {
            std::string stmt_txt = NodeText(stmt, src_);
            if (stmt_txt.find("export *") != std::string::npos ||
                stmt_txt.find("export*") != std::string::npos) {
                stage_a_batch.meta_entries.emplace_back(
                    "jsts_star_exp::" + rel_path_ + "::" + mod_res.rel_path, mod_res.rel_path);
            }
        }
    }

    bool TryParseRequireCall(TSNode expr, std::string& out_spec, TSNode& out_arg_str) const {
        if (!IsNodeType(expr, "call_expression")) return false;
        TSNode fn = ts_node_child_by_field_name(expr, "function", 8);
        if (!IsNodeType(fn, "identifier") || NodeText(fn, src_) != "require") return false;
        TSNode args = ts_node_child_by_field_name(expr, "arguments", 9);
        if (ts_node_is_null(args) || ts_node_named_child_count(args) == 0) return false;
        TSNode arg0 = ts_node_named_child(args, 0);
        if (!IsNodeType(arg0, "string")) return false;
        out_arg_str = arg0;
        out_spec = UnquoteJsString(NodeText(arg0, src_));
        return true;
    }

    void ProcessVariableDeclaration(
        TSNode decl,
        int scope_idx,
        const std::string& cur_cls_usr,
        bool is_module_scope,
        bool is_exported,
        bool is_default_export) {
        std::string decl_txt = Trim(NodeText(decl, src_));
        bool is_const = (decl_txt.rfind("const", 0) == 0);
        bool is_var = IsNodeType(decl, "variable_declaration");

        uint32_t cnt = ts_node_named_child_count(decl);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode vd = ts_node_named_child(decl, i);
            if (!IsNodeType(vd, "variable_declarator")) continue;

            TSNode name_n = ts_node_child_by_field_name(vd, "name", 4);
            TSNode type_n = ts_node_child_by_field_name(vd, "type", 4);
            TSNode val_n = ts_node_child_by_field_name(vd, "value", 5);

            if (!ts_node_is_null(type_n)) {
                WalkTypeNodeRefs(type_n, scope_idx);
            }

            // Handle CommonJS `const mod = require('./helper')` & `const { calc } = require('./helper')`
            std::string req_spec;
            TSNode req_str_n{};
            if (!ts_node_is_null(val_n) && TryParseRequireCall(val_n, req_spec, req_str_n)) {
                auto mod_res = resolver_.ResolveSpecifier(rel_path_, req_spec);
                bool is_proj = (mod_res.kind == ModuleResolutionResult::Kind::PROJECT_FILE);
                if (is_proj && mode_ == Mode::STAGE_A_EXTRACT) {
                    AddDep(mod_res.rel_path);
                }
                if (HitsCursor(req_str_n)) {
                    cursor_res.symbol_name = req_spec;
                    if (is_proj) {
                        cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                        cursor_res.target_rel_path = mod_res.rel_path;
                        cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                    } else {
                        cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                    }
                    return;
                }
                if (IsNodeType(name_n, "identifier")) {
                    std::string vname = NodeText(name_n, src_);
                    std::string def_usr;
                    if (is_proj && view_) {
                        def_usr = ResolveExportUsr(mod_res.rel_path, "default", *view_);
                    }
                    LocalBinding b;
                    b.name = vname;
                    b.is_import = true;
                    b.is_module_level = is_module_scope;
                    b.is_external_import = !is_proj;
                    b.import_module_rel = is_proj ? mod_res.rel_path : "";
                    b.import_target_usr = def_usr;
                    b.raw_import_module = req_spec;
                    b.raw_import_sym = "default";
                    b.decl_start_byte = ts_node_start_byte(name_n);
                    b.decl_end_byte = ts_node_end_byte(name_n);
                    uint32_t el = 1;
                    FillNodeCoords(name_n, src_, lit_, b.decl_line, b.decl_start_col, el, b.decl_end_col);
                    if (!is_proj) {
                        b.inferred_type = JsType{JsType::Kind::EXTERNAL_MODULE, req_spec, ""};
                    } else if (!def_usr.empty() && def_usr.rfind("jsts::type::", 0) == 0) {
                        b.inferred_type = JsType{JsType::Kind::PROJECT_TYPE, def_usr, ""};
                    } else {
                        b.inferred_type = JsType{JsType::Kind::MODULE_NAMESPACE, mod_res.rel_path, ""};
                    }
                    BindInScope(scope_idx, std::move(b), is_var);

                    if (HitsCursor(name_n)) {
                        cursor_res.symbol_name = vname;
                        if (!is_proj) {
                            cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                        } else if (!def_usr.empty()) {
                            cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                            cursor_res.target_usr = def_usr;
                        } else {
                            cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                            cursor_res.target_rel_path = mod_res.rel_path;
                            cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                        }
                    }
                    continue;
                } else if (IsNodeType(name_n, "object_pattern")) {
                    BindRequireDestructure(name_n, req_spec, mod_res, scope_idx, is_var, is_module_scope);
                    continue;
                }
            }

            // Walk RHS initializer expression first so `const x = count` resolves `count` in outer scope
            JsType inferred;
            if (!ts_node_is_null(type_n)) {
                inferred = ExtractTypeFromNode(type_n, scope_idx);
            }
            if (inferred.kind == JsType::Kind::DYNAMIC_UNKNOWN && !ts_node_is_null(val_n)) {
                inferred = InferExprType(val_n, scope_idx, cur_cls_usr);
            }

            bool is_fn_val = !ts_node_is_null(val_n) &&
                             (IsNodeType(val_n, "arrow_function") || IsNodeType(val_n, "function_expression"));

            if (IsNodeType(name_n, "identifier")) {
                std::string vname = NodeText(name_n, src_);
                std::string usr;
                SymbolKind sk = SymbolKind::VARIABLE;
                if (is_module_scope) {
                    if (is_fn_val) {
                        usr = FnUsr(rel_path_, vname);
                        sk = SymbolKind::FUNCTION;
                    } else {
                        usr = VarUsr(rel_path_, vname);
                        sk = (is_exported && is_const) ? SymbolKind::CONSTANT : SymbolKind::VARIABLE;
                    }
                } else {
                    int target_sc = is_var ? EffectiveScopeForVar(scope_idx) : scope_idx;
                    usr = LocalUsr(rel_path_, scopes_[static_cast<size_t>(target_sc)].scope_id, vname);
                }

                LocalBinding b;
                b.name = vname;
                b.usr = usr;
                b.kind = sk;
                b.is_const = is_const;
                b.is_module_level = is_module_scope;
                b.inferred_type = inferred;
                b.decl_start_byte = ts_node_start_byte(name_n);
                b.decl_end_byte = ts_node_end_byte(name_n);
                uint32_t el = 1;
                FillNodeCoords(name_n, src_, lit_, b.decl_line, b.decl_start_col, el, b.decl_end_col);
                BindInScope(scope_idx, std::move(b), is_var);

                if (is_module_scope && mode_ == Mode::STAGE_A_EXTRACT) {
                    std::string sig = (is_const ? "const " : (is_var ? "var " : "let ")) + vname;
                    if (!ts_node_is_null(type_n)) sig += Trim(NodeText(type_n, src_));
                    AddSymbol(usr, vname, sk, ModuleShortName(rel_path_), sig, name_n);
                    if (is_exported) {
                        stage_a_batch.meta_entries.emplace_back("jsts_exp::" + rel_path_ + "::" + vname, usr);
                        if (is_default_export) {
                            stage_a_batch.meta_entries.emplace_back("jsts_exp::" + rel_path_ + "::default", usr);
                        }
                    }
                    std::string enc = EncodeTypeHint(inferred);
                    if (!enc.empty()) {
                        stage_a_batch.meta_entries.emplace_back("jsts_type::" + usr, enc);
                    }
                    if (is_fn_val) {
                        TSNode rtype = ts_node_child_by_field_name(val_n, "return_type", 11);
                        if (!ts_node_is_null(rtype)) {
                            JsType rt = ExtractTypeFromNode(rtype, scope_idx);
                            std::string renc = EncodeTypeHint(rt);
                            if (!renc.empty()) {
                                local_fn_return_types_[usr] = rt;
                                stage_a_batch.meta_entries.emplace_back("jsts_ret::" + usr, renc);
                            }
                        }
                    }
                }
                SetCursorDeclSelf(vname, usr, sk, name_n);
            } else if (!ts_node_is_null(name_n)) {
                BindPattern(name_n, scope_idx, is_var, inferred, false, is_const);
            }

            if (!ts_node_is_null(val_n)) {
                WalkExpression(val_n, scope_idx, cur_cls_usr);
            }
        }
    }

    void BindRequireDestructure(
        TSNode obj_pat,
        const std::string& req_spec,
        const ModuleResolutionResult& mod_res,
        int scope_idx,
        bool is_var,
        bool is_module_scope) {
        bool is_proj = (mod_res.kind == ModuleResolutionResult::Kind::PROJECT_FILE);
        uint32_t cnt = ts_node_named_child_count(obj_pat);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_named_child(obj_pat, i);
            TSNode orig_n{};
            TSNode local_n{};
            if (IsNodeType(ch, "shorthand_property_identifier_pattern")) {
                orig_n = ch;
                local_n = ch;
            } else if (IsNodeType(ch, "pair_pattern")) {
                orig_n = ts_node_child_by_field_name(ch, "key", 3);
                local_n = ts_node_child_by_field_name(ch, "value", 5);
            }
            std::string orig_name = NodeText(orig_n, src_);
            std::string local_name = NodeText(local_n, src_);
            if (local_name.empty() || orig_name.empty()) continue;

            std::string resolved_usr;
            if (is_proj && view_) {
                resolved_usr = ResolveExportUsr(mod_res.rel_path, orig_name, *view_);
            }
            LocalBinding b;
            b.name = local_name;
            b.is_import = true;
            b.is_module_level = is_module_scope;
            b.is_external_import = !is_proj;
            b.import_module_rel = is_proj ? mod_res.rel_path : "";
            b.import_target_usr = resolved_usr;
            b.raw_import_module = req_spec;
            b.raw_import_sym = orig_name;
            b.decl_start_byte = ts_node_start_byte(local_n);
            b.decl_end_byte = ts_node_end_byte(local_n);
            uint32_t el = 1;
            FillNodeCoords(local_n, src_, lit_, b.decl_line, b.decl_start_col, el, b.decl_end_col);
            if (!is_proj) {
                b.inferred_type = JsType{JsType::Kind::EXTERNAL_MODULE, req_spec, ""};
            } else if (!resolved_usr.empty() && resolved_usr.rfind("jsts::type::", 0) == 0) {
                b.inferred_type = JsType{JsType::Kind::PROJECT_TYPE, resolved_usr, ""};
            }
            BindInScope(scope_idx, std::move(b), is_var);

            if (is_proj && !resolved_usr.empty()) {
                EmitRef(orig_n, resolved_usr, RefKind::READ_OR_TYPE_REF);
            }
            if (HitsCursor(orig_n) || HitsCursor(local_n)) {
                cursor_res.symbol_name = HitsCursor(local_n) ? local_name : orig_name;
                if (!is_proj) {
                    cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                } else if (!resolved_usr.empty()) {
                    cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                    cursor_res.target_usr = resolved_usr;
                } else {
                    cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                    cursor_res.target_rel_path = mod_res.rel_path;
                    cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                }
            }
        }
    }

    void BindPattern(
        TSNode pat,
        int scope_idx,
        bool is_var,
        const JsType& type_hint,
        bool is_param,
        bool is_const) {
        if (ts_node_is_null(pat)) return;
        const char* pt = ts_node_type(pat);
        if (!pt) return;

        if (std::strcmp(pt, "identifier") == 0 ||
            std::strcmp(pt, "shorthand_property_identifier_pattern") == 0) {
            std::string name = NodeText(pat, src_);
            int target_sc = is_var ? EffectiveScopeForVar(scope_idx) : scope_idx;
            std::string usr = LocalUsr(rel_path_, scopes_[static_cast<size_t>(target_sc)].scope_id, name);
            LocalBinding b;
            b.name = name;
            b.usr = usr;
            b.kind = SymbolKind::VARIABLE;
            b.is_param = is_param;
            b.is_const = is_const;
            b.inferred_type = type_hint;
            b.decl_start_byte = ts_node_start_byte(pat);
            b.decl_end_byte = ts_node_end_byte(pat);
            uint32_t el = 1;
            FillNodeCoords(pat, src_, lit_, b.decl_line, b.decl_start_col, el, b.decl_end_col);
            BindInScope(scope_idx, std::move(b), is_var);
            SetCursorDeclSelf(name, usr, SymbolKind::VARIABLE, pat);
            return;
        }
        if (std::strcmp(pt, "assignment_pattern") == 0) {
            TSNode left = ts_node_child_by_field_name(pat, "left", 4);
            TSNode right = ts_node_child_by_field_name(pat, "right", 5);
            JsType eff = type_hint;
            if (eff.kind == JsType::Kind::DYNAMIC_UNKNOWN && !ts_node_is_null(right)) {
                eff = InferExprType(right, scope_idx, "");
            }
            BindPattern(left, scope_idx, is_var, eff, is_param, is_const);
            if (!ts_node_is_null(right)) WalkExpression(right, scope_idx, "");
            return;
        }
        if (std::strcmp(pt, "pair_pattern") == 0) {
            TSNode val = ts_node_child_by_field_name(pat, "value", 5);
            BindPattern(val, scope_idx, is_var, JsType{}, is_param, is_const);
            return;
        }
        uint32_t cnt = ts_node_named_child_count(pat);
        for (uint32_t i = 0; i < cnt; ++i) {
            BindPattern(ts_node_named_child(pat, i), scope_idx, is_var, JsType{}, is_param, is_const);
        }
    }

    void BindFunctionParameters(TSNode params_node, int fn_scope) {
        if (ts_node_is_null(params_node)) return;
        uint32_t cnt = ts_node_named_child_count(params_node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode p = ts_node_named_child(params_node, i);
            const char* pt = ts_node_type(p);
            if (!pt) continue;
            if (std::strcmp(pt, "required_parameter") == 0 ||
                std::strcmp(pt, "optional_parameter") == 0) {
                TSNode pat = ts_node_child_by_field_name(p, "pattern", 7);
                if (ts_node_is_null(pat)) pat = ts_node_child_by_field_name(p, "name", 4);
                TSNode ptype = ts_node_child_by_field_name(p, "type", 4);
                TSNode pval = ts_node_child_by_field_name(p, "value", 5);
                if (!ts_node_is_null(ptype)) WalkTypeNodeRefs(ptype, fn_scope);
                JsType jt = ExtractTypeFromNode(ptype, fn_scope);
                if (jt.kind == JsType::Kind::DYNAMIC_UNKNOWN && !ts_node_is_null(pval)) {
                    jt = InferExprType(pval, fn_scope, "");
                }
                BindPattern(pat, fn_scope, false, jt, true, false);
                if (!ts_node_is_null(pval)) WalkExpression(pval, fn_scope, "");
            } else {
                BindPattern(p, fn_scope, false, JsType{}, true, false);
            }
        }
    }

    void ProcessFunctionDeclaration(
        TSNode fn_node,
        int scope_idx,
        const std::string& cur_cls_usr,
        bool is_module_scope) {
        TSNode nn = ts_node_child_by_field_name(fn_node, "name", 4);
        std::string fname = NodeText(nn, src_);
        std::string usr;
        if (const LocalBinding* b = LookupBinding(scope_idx, fname)) {
            usr = b->usr;
        } else if (!fname.empty()) {
            usr = is_module_scope ? FnUsr(rel_path_, fname)
                                  : LocalUsr(rel_path_, scopes_[static_cast<size_t>(scope_idx)].scope_id, fname);
        }
        SetCursorDeclSelf(fname, usr, SymbolKind::FUNCTION, nn);

        TSNode ret_n = ts_node_child_by_field_name(fn_node, "return_type", 11);
        if (!ts_node_is_null(ret_n)) WalkTypeNodeRefs(ret_n, scope_idx);

        int fn_scope = PushScope(scope_idx, fn_node, true);
        TSNode params = ts_node_child_by_field_name(fn_node, "parameters", 10);
        BindFunctionParameters(params, fn_scope);

        TSNode body = ts_node_child_by_field_name(fn_node, "body", 4);
        if (!ts_node_is_null(body)) {
            WalkStatement(body, fn_scope, cur_cls_usr, "", false);
        }
    }

    void ProcessClassDeclaration(TSNode cls_node, int scope_idx, bool is_module_scope) {
        TSNode nn = ts_node_child_by_field_name(cls_node, "name", 4);
        std::string cname = NodeText(nn, src_);
        if (cname.empty()) return;
        std::string cusr = is_module_scope ? TypeUsr(rel_path_, cname)
                                           : LocalUsr(rel_path_, scopes_[static_cast<size_t>(scope_idx)].scope_id, cname);
        SetCursorDeclSelf(cname, cusr, SymbolKind::CLASS, nn);

        // Walk heritage references (extends / implements)
        for (uint32_t i = 0; i < ts_node_named_child_count(cls_node); ++i) {
            TSNode ch = ts_node_named_child(cls_node, i);
            if (!IsNodeType(ch, "class_heritage")) continue;
            if (mode_ == Mode::STAGE_A_EXTRACT) {
                for (uint32_t j = 0; j < ts_node_named_child_count(ch); ++j) {
                    TSNode sub = ts_node_named_child(ch, j);
                    if (IsNodeType(sub, "extends_clause")) {
                        TSNode val = ts_node_child_by_field_name(sub, "value", 5);
                        if (ts_node_is_null(val) && ts_node_named_child_count(sub) > 0) {
                            val = ts_node_named_child(sub, 0);
                        }
                        std::string bname = ExtractHeritageBaseName(val);
                        if (!bname.empty()) {
                            stage_a_batch.type_relations.push_back(TypeRelationRecord{
                                0, cusr, "jsts_raw_ext::" + rel_path_ + "::" + bname, RelationKind::EXTENDS, file_id_});
                        }
                    } else if (IsNodeType(sub, "implements_clause")) {
                        for (uint32_t k = 0; k < ts_node_named_child_count(sub); ++k) {
                            std::string iname = ExtractHeritageBaseName(ts_node_named_child(sub, k));
                            if (!iname.empty()) {
                                stage_a_batch.type_relations.push_back(TypeRelationRecord{
                                    0, cusr, "jsts_raw_imp::" + rel_path_ + "::" + iname, RelationKind::IMPLEMENTS, file_id_});
                            }
                        }
                    } else {
                        std::string bname = ExtractHeritageBaseName(sub);
                        if (!bname.empty()) {
                            stage_a_batch.type_relations.push_back(TypeRelationRecord{
                                0, cusr, "jsts_raw_ext::" + rel_path_ + "::" + bname, RelationKind::EXTENDS, file_id_});
                        }
                    }
                }
            }
            WalkTypeNodeRefs(ch, scope_idx);
        }

        TSNode body = ts_node_child_by_field_name(cls_node, "body", 4);
        if (ts_node_is_null(body)) return;

        uint32_t cnt = ts_node_named_child_count(body);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode mem = ts_node_named_child(body, i);
            const char* mt = ts_node_type(mem);
            if (!mt) continue;

            if (std::strcmp(mt, "field_definition") == 0 ||
                std::strcmp(mt, "public_field_definition") == 0) {
                TSNode mn = ts_node_child_by_field_name(mem, "name", 4);
                if (ts_node_is_null(mn)) mn = ts_node_child_by_field_name(mem, "property", 8);
                std::string fname = NodeText(mn, src_);
                if (!fname.empty()) {
                    std::string fusr = FieldUsr(cusr, fname);
                    TSNode ftype = ts_node_child_by_field_name(mem, "type", 4);
                    TSNode fval = ts_node_child_by_field_name(mem, "value", 5);
                    if (!ts_node_is_null(ftype)) WalkTypeNodeRefs(ftype, scope_idx);
                    JsType ft = ExtractTypeFromNode(ftype, scope_idx);
                    if (ft.kind == JsType::Kind::DYNAMIC_UNKNOWN && !ts_node_is_null(fval)) {
                        ft = InferExprType(fval, scope_idx, cusr);
                    }
                    if (mode_ == Mode::STAGE_A_EXTRACT) {
                        AddSymbol(fusr, fname, SymbolKind::FIELD, cname, cname + "." + fname, mn);
                        std::string enc = EncodeTypeHint(ft);
                        if (!enc.empty()) stage_a_batch.meta_entries.emplace_back("jsts_type::" + fusr, enc);
                    }
                    SetCursorDeclSelf(fname, fusr, SymbolKind::FIELD, mn);
                    if (!ts_node_is_null(fval)) WalkExpression(fval, scope_idx, cusr);
                }
            } else if (std::strcmp(mt, "method_definition") == 0 ||
                       std::strcmp(mt, "abstract_method_signature") == 0) {
                TSNode mn = ts_node_child_by_field_name(mem, "name", 4);
                std::string mname = NodeText(mn, src_);
                if (mname.empty()) continue;
                std::string musr = MethodUsr(cusr, mname);
                SymbolKind mk = (mname == "constructor") ? SymbolKind::CONSTRUCTOR : SymbolKind::METHOD;
                TSNode ret_n = ts_node_child_by_field_name(mem, "return_type", 11);
                if (!ts_node_is_null(ret_n)) WalkTypeNodeRefs(ret_n, scope_idx);
                if (mode_ == Mode::STAGE_A_EXTRACT) {
                    AddSymbol(musr, mname, mk, cname, cname + "." + mname + "()", mn);
                    if (!ts_node_is_null(ret_n)) {
                        JsType rt = ExtractTypeFromNode(ret_n, scope_idx);
                        std::string enc = EncodeTypeHint(rt);
                        if (!enc.empty()) stage_a_batch.meta_entries.emplace_back("jsts_ret::" + musr, enc);
                    }
                }
                SetCursorDeclSelf(mname, musr, mk, mn);

                int mscope = PushScope(scope_idx, mem, true);
                TSNode params = ts_node_child_by_field_name(mem, "parameters", 10);
                BindFunctionParameters(params, mscope);
                TSNode mbody = ts_node_child_by_field_name(mem, "body", 4);
                if (!ts_node_is_null(mbody)) {
                    WalkStatement(mbody, mscope, cusr, cname, false);
                }
            }
        }
    }

    void ProcessInterfaceDeclaration(TSNode iface_node, int scope_idx, bool is_module_scope) {
        TSNode nn = ts_node_child_by_field_name(iface_node, "name", 4);
        std::string iname = NodeText(nn, src_);
        if (iname.empty()) return;
        std::string iusr = is_module_scope ? TypeUsr(rel_path_, iname)
                                           : LocalUsr(rel_path_, scopes_[static_cast<size_t>(scope_idx)].scope_id, iname);
        SetCursorDeclSelf(iname, iusr, SymbolKind::INTERFACE, nn);

        for (uint32_t i = 0; i < ts_node_named_child_count(iface_node); ++i) {
            TSNode ch = ts_node_named_child(iface_node, i);
            if (!IsNodeType(ch, "extends_type_clause")) continue;
            if (mode_ == Mode::STAGE_A_EXTRACT) {
                for (uint32_t k = 0; k < ts_node_named_child_count(ch); ++k) {
                    std::string bname = ExtractHeritageBaseName(ts_node_named_child(ch, k));
                    if (!bname.empty()) {
                        stage_a_batch.type_relations.push_back(TypeRelationRecord{
                            0, iusr, "jsts_raw_ext::" + rel_path_ + "::" + bname, RelationKind::EXTENDS, file_id_});
                    }
                }
            }
            WalkTypeNodeRefs(ch, scope_idx);
        }

        TSNode body = ts_node_child_by_field_name(iface_node, "body", 4);
        if (ts_node_is_null(body)) return;

        for (uint32_t i = 0; i < ts_node_named_child_count(body); ++i) {
            TSNode mem = ts_node_named_child(body, i);
            const char* mt = ts_node_type(mem);
            if (!mt) continue;
            if (std::strcmp(mt, "method_signature") == 0) {
                TSNode mn = ts_node_child_by_field_name(mem, "name", 4);
                std::string mname = NodeText(mn, src_);
                if (mname.empty()) continue;
                std::string musr = MethodUsr(iusr, mname);
                TSNode ret_n = ts_node_child_by_field_name(mem, "return_type", 11);
                if (!ts_node_is_null(ret_n)) WalkTypeNodeRefs(ret_n, scope_idx);
                if (mode_ == Mode::STAGE_A_EXTRACT) {
                    AddSymbol(musr, mname, SymbolKind::METHOD, iname, iname + "." + mname + "()", mn);
                    if (!ts_node_is_null(ret_n)) {
                        JsType rt = ExtractTypeFromNode(ret_n, scope_idx);
                        std::string enc = EncodeTypeHint(rt);
                        if (!enc.empty()) stage_a_batch.meta_entries.emplace_back("jsts_ret::" + musr, enc);
                    }
                }
                SetCursorDeclSelf(mname, musr, SymbolKind::METHOD, mn);
                TSNode params = ts_node_child_by_field_name(mem, "parameters", 10);
                if (!ts_node_is_null(params)) WalkTypeNodeRefs(params, scope_idx);
            } else if (std::strcmp(mt, "property_signature") == 0) {
                TSNode mn = ts_node_child_by_field_name(mem, "name", 4);
                std::string pname = NodeText(mn, src_);
                if (pname.empty()) continue;
                std::string pusr = FieldUsr(iusr, pname);
                TSNode ptype = ts_node_child_by_field_name(mem, "type", 4);
                if (!ts_node_is_null(ptype)) WalkTypeNodeRefs(ptype, scope_idx);
                if (mode_ == Mode::STAGE_A_EXTRACT) {
                    AddSymbol(pusr, pname, SymbolKind::PROPERTY, iname, iname + "." + pname, mn);
                    JsType pt = ExtractTypeFromNode(ptype, scope_idx);
                    std::string enc = EncodeTypeHint(pt);
                    if (!enc.empty()) stage_a_batch.meta_entries.emplace_back("jsts_type::" + pusr, enc);
                }
                SetCursorDeclSelf(pname, pusr, SymbolKind::PROPERTY, mn);
            }
        }
    }

    void ProcessEnumDeclaration(TSNode enum_node, int scope_idx, bool is_module_scope) {
        TSNode nn = ts_node_child_by_field_name(enum_node, "name", 4);
        std::string ename = NodeText(nn, src_);
        if (ename.empty()) return;
        std::string eusr = is_module_scope ? TypeUsr(rel_path_, ename)
                                           : LocalUsr(rel_path_, scopes_[static_cast<size_t>(scope_idx)].scope_id, ename);
        SetCursorDeclSelf(ename, eusr, SymbolKind::ENUM, nn);

        TSNode body = ts_node_child_by_field_name(enum_node, "body", 4);
        if (ts_node_is_null(body)) return;
        for (uint32_t i = 0; i < ts_node_named_child_count(body); ++i) {
            TSNode ch = ts_node_named_child(body, i);
            TSNode mn{};
            if (IsNodeType(ch, "enum_assignment")) {
                mn = ts_node_child_by_field_name(ch, "name", 4);
            } else if (IsNodeType(ch, "property_identifier") || IsNodeType(ch, "identifier")) {
                mn = ch;
            }
            if (!ts_node_is_null(mn)) {
                std::string mname = NodeText(mn, src_);
                std::string musr = FieldUsr(eusr, mname);
                if (mode_ == Mode::STAGE_A_EXTRACT) {
                    AddSymbol(musr, mname, SymbolKind::ENUM_MEMBER, ename, ename + "." + mname, mn);
                }
                SetCursorDeclSelf(mname, musr, SymbolKind::ENUM_MEMBER, mn);
            }
        }
    }

    // Handles CommonJS: `module.exports = ...` and `exports.foo = ...`
    void ProcessModuleLevelAssignment(TSNode assign_node, int scope_idx) {
        TSNode left = ts_node_child_by_field_name(assign_node, "left", 4);
        TSNode right = ts_node_child_by_field_name(assign_node, "right", 5);
        if (IsNodeType(left, "member_expression")) {
            TSNode obj = ts_node_child_by_field_name(left, "object", 6);
            TSNode prop = ts_node_child_by_field_name(left, "property", 8);
            std::string obj_txt = Trim(NodeText(obj, src_));
            std::string prop_txt = Trim(NodeText(prop, src_));

            // `module.exports = ...`
            if (obj_txt == "module" && prop_txt == "exports") {
                if (IsNodeType(right, "object")) {
                    if (mode_ == Mode::STAGE_A_EXTRACT) {
                        stage_a_batch.meta_entries.emplace_back(
                            "jsts_exp::" + rel_path_ + "::default", "cjs_obj|" + rel_path_);
                    }
                    uint32_t ocnt = ts_node_named_child_count(right);
                    for (uint32_t i = 0; i < ocnt; ++i) {
                        TSNode elem = ts_node_named_child(right, i);
                        if (IsNodeType(elem, "shorthand_property_identifier")) {
                            std::string sname = NodeText(elem, src_);
                            const LocalBinding* b = LookupBinding(scope_idx, sname);
                            if (b) {
                                std::string tgt = ResolveBindingTargetUsr(*b);
                                if (tgt.empty()) tgt = b->usr;
                                if (mode_ == Mode::STAGE_A_EXTRACT && !tgt.empty()) {
                                    stage_a_batch.meta_entries.emplace_back(
                                        "jsts_exp::" + rel_path_ + "::" + sname, tgt);
                                }
                                if (!tgt.empty()) EmitRef(elem, tgt, RefKind::READ_OR_TYPE_REF);
                                if (HitsCursor(elem)) ResolveBindingToCursor(*b, elem, sname);
                            }
                        } else if (IsNodeType(elem, "pair")) {
                            TSNode k = ts_node_child_by_field_name(elem, "key", 3);
                            TSNode v = ts_node_child_by_field_name(elem, "value", 5);
                            std::string kname = UnquoteJsString(NodeText(k, src_));
                            if (IsNodeType(v, "identifier")) {
                                const LocalBinding* b = LookupBinding(scope_idx, NodeText(v, src_));
                                if (b && mode_ == Mode::STAGE_A_EXTRACT && !b->usr.empty()) {
                                    stage_a_batch.meta_entries.emplace_back(
                                        "jsts_exp::" + rel_path_ + "::" + kname, b->usr);
                                }
                            }
                            WalkExpression(v, scope_idx, "");
                        }
                    }
                    return;
                } else if (IsNodeType(right, "identifier")) {
                    std::string rname = NodeText(right, src_);
                    const LocalBinding* b = LookupBinding(scope_idx, rname);
                    if (b && mode_ == Mode::STAGE_A_EXTRACT && !b->usr.empty()) {
                        stage_a_batch.meta_entries.emplace_back(
                            "jsts_exp::" + rel_path_ + "::default", b->usr);
                    }
                    WalkExpression(right, scope_idx, "");
                    return;
                }
            }

            // `exports.foo = function(...) {}` or `module.exports.foo = ...`
            if ((obj_txt == "exports" || obj_txt == "module.exports") && !prop_txt.empty()) {
                bool is_fn = !ts_node_is_null(right) &&
                             (IsNodeType(right, "function_expression") || IsNodeType(right, "arrow_function"));
                std::string usr = is_fn ? FnUsr(rel_path_, prop_txt) : VarUsr(rel_path_, prop_txt);
                SymbolKind sk = is_fn ? SymbolKind::FUNCTION : SymbolKind::CONSTANT;
                if (mode_ == Mode::STAGE_A_EXTRACT) {
                    AddSymbol(usr, prop_txt, sk, ModuleShortName(rel_path_), "exports." + prop_txt, prop);
                    stage_a_batch.meta_entries.emplace_back("jsts_exp::" + rel_path_ + "::" + prop_txt, usr);
                    stage_a_batch.meta_entries.emplace_back(
                        "jsts_exp::" + rel_path_ + "::default", "cjs_obj|" + rel_path_);
                }
                SetCursorDeclSelf(prop_txt, usr, sk, prop);
                WalkExpression(right, scope_idx, "");
                return;
            }
        }
        WalkExpression(assign_node, scope_idx, "");
    }

    void WalkTypeNodeRefs(TSNode tn, int scope_idx) {
        if (ts_node_is_null(tn) || IsCancelled()) return;
        const char* nt = ts_node_type(tn);
        if (!nt) return;
        if (std::strcmp(nt, "type_identifier") == 0 || std::strcmp(nt, "identifier") == 0) {
            std::string name = NodeText(tn, src_);
            if (name == "any" || name == "unknown" || IsTsPrimitiveTypeKeyword(name) ||
                IsJsBuiltinOrRuntimeGlobal(name)) {
                if (HitsCursor(tn)) {
                    cursor_res.symbol_name = name;
                    cursor_res.outcome = (name == "any" || name == "unknown")
                                             ? JsTsResolutionOutcome::DYNAMIC_UNKNOWN
                                             : JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                }
                return;
            }
            const LocalBinding* b = LookupBinding(scope_idx, name);
            if (b) {
                if (b->is_external_import) {
                    if (HitsCursor(tn)) {
                        cursor_res.symbol_name = name;
                        cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                    }
                    return;
                }
                std::string tgt = ResolveBindingTargetUsr(*b);
                if (!tgt.empty()) {
                    EmitRef(tn, tgt, RefKind::READ_OR_TYPE_REF);
                    if (HitsCursor(tn)) {
                        cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = name;
                        cursor_res.target_usr = tgt;
                        cursor_res.target_kind = b->kind;
                    }
                }
            }
            return;
        }
        if (std::strcmp(nt, "nested_type_identifier") == 0 || std::strcmp(nt, "member_expression") == 0) {
            // `Ns.Type`
            if (ts_node_named_child_count(tn) >= 2) {
                TSNode obj = ts_node_named_child(tn, 0);
                TSNode prop = ts_node_named_child(tn, 1);
                WalkTypeNodeRefs(obj, scope_idx);
                std::string oname = NodeText(obj, src_);
                std::string pname = NodeText(prop, src_);
                const LocalBinding* b = LookupBinding(scope_idx, oname);
                if (b && b->is_external_import) {
                    if (HitsCursor(prop)) {
                        cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                        cursor_res.symbol_name = pname;
                    }
                    return;
                }
                if (b && !b->import_module_rel.empty() && view_) {
                    std::string tgt = ResolveExportUsr(b->import_module_rel, pname, *view_);
                    if (!tgt.empty()) {
                        EmitRef(prop, tgt, RefKind::READ_OR_TYPE_REF);
                        if (HitsCursor(prop)) {
                            cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                            cursor_res.symbol_name = pname;
                            cursor_res.target_usr = tgt;
                        }
                    }
                }
                return;
            }
        }
        uint32_t cnt = ts_node_named_child_count(tn);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkTypeNodeRefs(ts_node_named_child(tn, i), scope_idx);
        }
    }

    JsType InferExprType(TSNode expr, int scope_idx, const std::string& cur_cls_usr) {
        JsType t;
        if (ts_node_is_null(expr)) return t;
        const char* nt = ts_node_type(expr);
        if (!nt) return t;

        if (std::strcmp(nt, "parenthesized_expression") == 0 ||
            std::strcmp(nt, "non_null_expression") == 0) {
            if (ts_node_named_child_count(expr) > 0) {
                return InferExprType(ts_node_named_child(expr, 0), scope_idx, cur_cls_usr);
            }
            return t;
        }
        if (std::strcmp(nt, "as_expression") == 0 || std::strcmp(nt, "type_assertion") == 0) {
            for (uint32_t i = 0; i < ts_node_named_child_count(expr); ++i) {
                TSNode ch = ts_node_named_child(expr, i);
                if (IsNodeType(ch, "type_identifier") || IsNodeType(ch, "generic_type") ||
                    IsNodeType(ch, "predefined_type") || IsNodeType(ch, "nested_type_identifier")) {
                    return ExtractTypeFromNode(ch, scope_idx);
                }
            }
            return t;
        }
        if (std::strcmp(nt, "await_expression") == 0) {
            if (ts_node_named_child_count(expr) > 0) {
                JsType inner = InferExprType(ts_node_named_child(expr, 0), scope_idx, cur_cls_usr);
                if (inner.kind == JsType::Kind::PRIMITIVE_OR_BUILTIN &&
                    inner.value == "Promise" && !inner.promise_arg.empty()) {
                    return JsType{JsType::Kind::PROJECT_TYPE, inner.promise_arg, ""};
                }
                return inner;
            }
            return t;
        }
        if (std::strcmp(nt, "this") == 0) {
            if (!cur_cls_usr.empty()) {
                return JsType{JsType::Kind::PROJECT_TYPE, cur_cls_usr, ""};
            }
            return t;
        }
        if (std::strcmp(nt, "string") == 0 || std::strcmp(nt, "template_string") == 0) {
            return JsType{JsType::Kind::PRIMITIVE_OR_BUILTIN, "string", ""};
        }
        if (std::strcmp(nt, "number") == 0) {
            return JsType{JsType::Kind::PRIMITIVE_OR_BUILTIN, "number", ""};
        }
        if (std::strcmp(nt, "true") == 0 || std::strcmp(nt, "false") == 0) {
            return JsType{JsType::Kind::PRIMITIVE_OR_BUILTIN, "boolean", ""};
        }
        if (std::strcmp(nt, "array") == 0) {
            return JsType{JsType::Kind::PRIMITIVE_OR_BUILTIN, "Array", ""};
        }
        if (std::strcmp(nt, "identifier") == 0) {
            std::string name = NodeText(expr, src_);
            const LocalBinding* b = LookupBinding(scope_idx, name);
            if (b) {
                if (b->is_external_import) {
                    return JsType{JsType::Kind::EXTERNAL_MODULE, b->raw_import_module, ""};
                }
                if (b->inferred_type.kind != JsType::Kind::DYNAMIC_UNKNOWN) {
                    return b->inferred_type;
                }
                if (!b->import_target_usr.empty() && b->import_target_usr.rfind("jsts::type::", 0) == 0) {
                    return JsType{JsType::Kind::PROJECT_TYPE, b->import_target_usr, ""};
                }
                if (!b->import_module_rel.empty() && view_) {
                    std::string tgt = ResolveBindingTargetUsr(*b);
                    if (!tgt.empty() && tgt.rfind("jsts::type::", 0) == 0) {
                        return JsType{JsType::Kind::PROJECT_TYPE, tgt, ""};
                    }
                    if (tgt.empty()) {
                        return JsType{JsType::Kind::MODULE_NAMESPACE, b->import_module_rel, ""};
                    }
                }
                return t;
            }
            if (IsJsBuiltinOrRuntimeGlobal(name)) {
                return JsType{JsType::Kind::PRIMITIVE_OR_BUILTIN, name, ""};
            }
            return t;
        }
        if (std::strcmp(nt, "new_expression") == 0) {
            TSNode ctor = ts_node_child_by_field_name(expr, "constructor", 11);
            return InferConstructorOrTypeExpr(ctor, scope_idx);
        }
        if (std::strcmp(nt, "member_expression") == 0) {
            TSNode obj = ts_node_child_by_field_name(expr, "object", 6);
            TSNode prop = ts_node_child_by_field_name(expr, "property", 8);
            JsType obj_t = InferExprType(obj, scope_idx, cur_cls_usr);
            std::string pname = NodeText(prop, src_);
            if (obj_t.kind == JsType::Kind::EXTERNAL_MODULE ||
                obj_t.kind == JsType::Kind::PRIMITIVE_OR_BUILTIN) {
                return obj_t;
            }
            if (obj_t.kind == JsType::Kind::MODULE_NAMESPACE && view_) {
                std::string exp_usr = ResolveExportUsr(obj_t.value, pname, *view_);
                if (!exp_usr.empty()) {
                    if (exp_usr.rfind("jsts::type::", 0) == 0) {
                        return JsType{JsType::Kind::PROJECT_TYPE, exp_usr, ""};
                    }
                    std::string th = view_->GetMetaValue("jsts_type::" + exp_usr);
                    if (!th.empty()) return DecodeTypeHint(th);
                }
            }
            if (obj_t.kind == JsType::Kind::PROJECT_TYPE && view_) {
                SymbolRecord msym;
                if (ResolveMemberOnTypeUsr(obj_t.value, pname, *view_, msym)) {
                    std::string th = view_->GetMetaValue("jsts_type::" + msym.usr_key);
                    if (!th.empty()) return DecodeTypeHint(th);
                }
            }
            return t;
        }
        if (std::strcmp(nt, "call_expression") == 0) {
            std::string req_spec;
            TSNode req_str_n{};
            if (TryParseRequireCall(expr, req_spec, req_str_n)) {
                auto mr = resolver_.ResolveSpecifier(rel_path_, req_spec);
                if (mr.kind == ModuleResolutionResult::Kind::PROJECT_FILE) {
                    return JsType{JsType::Kind::MODULE_NAMESPACE, mr.rel_path, ""};
                }
                return JsType{JsType::Kind::EXTERNAL_MODULE, req_spec, ""};
            }
            TSNode fn = ts_node_child_by_field_name(expr, "function", 8);
            if (IsNodeType(fn, "identifier")) {
                std::string fname = NodeText(fn, src_);
                const LocalBinding* b = LookupBinding(scope_idx, fname);
                if (b) {
                    if (b->is_external_import) {
                        return JsType{JsType::Kind::EXTERNAL_MODULE, fname, ""};
                    }
                    std::string tgt = ResolveBindingTargetUsr(*b);
                    if (!tgt.empty()) {
                        auto it = local_fn_return_types_.find(tgt);
                        if (it != local_fn_return_types_.end()) return it->second;
                        if (view_) {
                            std::string rh = view_->GetMetaValue("jsts_ret::" + tgt);
                            if (!rh.empty()) return DecodeTypeHint(rh);
                        }
                    }
                }
            } else if (IsNodeType(fn, "member_expression")) {
                TSNode obj = ts_node_child_by_field_name(fn, "object", 6);
                TSNode prop = ts_node_child_by_field_name(fn, "property", 8);
                JsType obj_t = InferExprType(obj, scope_idx, cur_cls_usr);
                std::string pname = NodeText(prop, src_);
                if (obj_t.kind == JsType::Kind::EXTERNAL_MODULE ||
                    obj_t.kind == JsType::Kind::PRIMITIVE_OR_BUILTIN) {
                    return obj_t;
                }
                if (obj_t.kind == JsType::Kind::MODULE_NAMESPACE && view_) {
                    std::string exp_usr = ResolveExportUsr(obj_t.value, pname, *view_);
                    if (!exp_usr.empty()) {
                        std::string rh = view_->GetMetaValue("jsts_ret::" + exp_usr);
                        if (!rh.empty()) return DecodeTypeHint(rh);
                    }
                }
                if (obj_t.kind == JsType::Kind::PROJECT_TYPE && view_) {
                    SymbolRecord msym;
                    if (ResolveMemberOnTypeUsr(obj_t.value, pname, *view_, msym)) {
                        std::string rh = view_->GetMetaValue("jsts_ret::" + msym.usr_key);
                        if (!rh.empty()) return DecodeTypeHint(rh);
                    }
                }
            }
        }
        return t;
    }

    JsType InferConstructorOrTypeExpr(TSNode ctor, int scope_idx) {
        JsType t;
        if (ts_node_is_null(ctor)) return t;
        if (IsNodeType(ctor, "identifier")) {
            std::string cname = NodeText(ctor, src_);
            const LocalBinding* b = LookupBinding(scope_idx, cname);
            if (b) {
                if (b->is_external_import) {
                    return JsType{JsType::Kind::EXTERNAL_MODULE, cname, ""};
                }
                std::string tgt = ResolveBindingTargetUsr(*b);
                if (!tgt.empty()) {
                    return JsType{JsType::Kind::PROJECT_TYPE, tgt, ""};
                }
            } else if (IsJsBuiltinOrRuntimeGlobal(cname)) {
                return JsType{JsType::Kind::PRIMITIVE_OR_BUILTIN, cname, ""};
            }
        } else if (IsNodeType(ctor, "member_expression")) {
            TSNode obj = ts_node_child_by_field_name(ctor, "object", 6);
            TSNode prop = ts_node_child_by_field_name(ctor, "property", 8);
            JsType obj_t = InferExprType(obj, scope_idx, "");
            std::string pname = NodeText(prop, src_);
            if (obj_t.kind == JsType::Kind::MODULE_NAMESPACE && view_) {
                std::string exp_usr = ResolveExportUsr(obj_t.value, pname, *view_);
                if (!exp_usr.empty()) {
                    return JsType{JsType::Kind::PROJECT_TYPE, exp_usr, ""};
                }
            }
            if (obj_t.kind == JsType::Kind::EXTERNAL_MODULE) {
                return obj_t;
            }
        }
        return t;
    }

    void ResolveBindingToCursor(const LocalBinding& b, TSNode node, const std::string& sym_name) {
        if (!HitsCursor(node)) return;
        cursor_res.symbol_name = sym_name;
        if (b.is_external_import) {
            cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
            return;
        }
        if (b.is_import) {
            std::string tgt = ResolveBindingTargetUsr(b);
            if (!tgt.empty()) {
                cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                cursor_res.target_usr = tgt;
                cursor_res.target_kind = b.kind;
            } else if (!b.import_module_rel.empty()) {
                cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                cursor_res.target_rel_path = b.import_module_rel;
                cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
            } else {
                cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
            }
            return;
        }
        if (b.is_module_level) {
            cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
            cursor_res.target_usr = b.usr;
            cursor_res.target_kind = b.kind;
            return;
        }
        cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_LOCAL;
        cursor_res.target_usr = b.usr;
        cursor_res.target_kind = b.kind;
        cursor_res.local_line = b.decl_line;
        cursor_res.local_start_col = b.decl_start_col;
        cursor_res.local_end_col = b.decl_end_col;
        cursor_res.local_display_label = (b.is_param ? "param " : "local ") + b.name;
    }

    void WalkExpression(TSNode expr, int scope_idx, const std::string& cur_cls_usr) {
        if (ts_node_is_null(expr) || IsCancelled()) return;
        const char* nt = ts_node_type(expr);
        if (!nt) return;

        // Nested function expressions / arrow functions create their own lexical scope!
        if (std::strcmp(nt, "arrow_function") == 0 ||
            std::strcmp(nt, "function_expression") == 0) {
            int fscope = PushScope(scope_idx, expr, true);
            if (std::strcmp(nt, "function_expression") == 0) {
                TSNode nn = ts_node_child_by_field_name(expr, "name", 4);
                if (!ts_node_is_null(nn)) {
                    std::string fname = NodeText(nn, src_);
                    LocalBinding fb;
                    fb.name = fname;
                    fb.usr = LocalUsr(rel_path_, scopes_[static_cast<size_t>(fscope)].scope_id, fname);
                    fb.kind = SymbolKind::FUNCTION;
                    fb.decl_start_byte = ts_node_start_byte(nn);
                    fb.decl_end_byte = ts_node_end_byte(nn);
                    uint32_t el = 1;
                    FillNodeCoords(nn, src_, lit_, fb.decl_line, fb.decl_start_col, el, fb.decl_end_col);
                    SetCursorDeclSelf(fname, fb.usr, SymbolKind::FUNCTION, nn);
                    BindInScope(fscope, std::move(fb));
                }
            }
            TSNode single_p = ts_node_child_by_field_name(expr, "parameter", 9);
            if (!ts_node_is_null(single_p)) {
                BindPattern(single_p, fscope, false, JsType{}, true, false);
            }
            TSNode params = ts_node_child_by_field_name(expr, "parameters", 10);
            BindFunctionParameters(params, fscope);

            TSNode ret_n = ts_node_child_by_field_name(expr, "return_type", 11);
            if (!ts_node_is_null(ret_n)) WalkTypeNodeRefs(ret_n, fscope);

            TSNode body = ts_node_child_by_field_name(expr, "body", 4);
            if (!ts_node_is_null(body)) {
                if (IsNodeType(body, "statement_block")) {
                    WalkStatement(body, fscope, cur_cls_usr, "", false);
                } else {
                    WalkExpression(body, fscope, cur_cls_usr);
                }
            }
            return;
        }

        // `require('...')` call
        std::string req_spec;
        TSNode req_str_n{};
        if (TryParseRequireCall(expr, req_spec, req_str_n)) {
            if (HitsCursor(req_str_n)) {
                auto mr = resolver_.ResolveSpecifier(rel_path_, req_spec);
                cursor_res.symbol_name = req_spec;
                if (mr.kind == ModuleResolutionResult::Kind::PROJECT_FILE) {
                    cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_MODULE_FILE;
                    cursor_res.target_rel_path = mr.rel_path;
                    cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                } else {
                    cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                }
            }
            return;
        }

        // Member expression `obj.prop` (NEVER falls back to lexical scope or global search!)
        if (std::strcmp(nt, "member_expression") == 0) {
            TSNode obj = ts_node_child_by_field_name(expr, "object", 6);
            TSNode prop = ts_node_child_by_field_name(expr, "property", 8);
            WalkExpression(obj, scope_idx, cur_cls_usr);

            std::string pname = NodeText(prop, src_);
            if (pname.empty()) return;

            JsType obj_t = InferExprType(obj, scope_idx, cur_cls_usr);
            if (obj_t.kind == JsType::Kind::DYNAMIC_UNKNOWN) {
                // CRITICAL VETO: untyped dynamic receiver -> UNRESOLVED_DYNAMIC_TYPE (0 contamination!)
                if (HitsCursor(prop)) {
                    cursor_res.outcome = JsTsResolutionOutcome::DYNAMIC_UNKNOWN;
                    cursor_res.symbol_name = pname;
                }
                return;
            }
            if (obj_t.kind == JsType::Kind::EXTERNAL_MODULE ||
                obj_t.kind == JsType::Kind::PRIMITIVE_OR_BUILTIN) {
                if (HitsCursor(prop)) {
                    cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                    cursor_res.symbol_name = pname;
                }
                return;
            }
            if (obj_t.kind == JsType::Kind::MODULE_NAMESPACE && view_) {
                std::string exp_usr = ResolveExportUsr(obj_t.value, pname, *view_);
                if (!exp_usr.empty()) {
                    EmitRef(prop, exp_usr, RefKind::READ_OR_TYPE_REF);
                    if (HitsCursor(prop)) {
                        cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = pname;
                        cursor_res.target_usr = exp_usr;
                    }
                } else if (HitsCursor(prop)) {
                    cursor_res.outcome = JsTsResolutionOutcome::DYNAMIC_UNKNOWN;
                    cursor_res.symbol_name = pname;
                }
                return;
            }
            if (obj_t.kind == JsType::Kind::PROJECT_TYPE && view_) {
                SymbolRecord msym;
                if (ResolveMemberOnTypeUsr(obj_t.value, pname, *view_, msym)) {
                    TSNode parent = ts_node_parent(expr);
                    bool is_call = IsNodeType(parent, "call_expression") &&
                                   ts_node_eq(ts_node_child_by_field_name(parent, "function", 8), expr);
                    EmitRef(prop, msym.usr_key,
                            is_call ? RefKind::CALL_INVOCATION : RefKind::READ_OR_TYPE_REF);
                    if (HitsCursor(prop)) {
                        cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = pname;
                        cursor_res.target_usr = msym.usr_key;
                        cursor_res.target_kind = msym.kind;
                    }
                } else if (HitsCursor(prop)) {
                    cursor_res.outcome = JsTsResolutionOutcome::DYNAMIC_UNKNOWN;
                    cursor_res.symbol_name = pname;
                }
            }
            return;
        }

        // `this` keyword
        if (std::strcmp(nt, "this") == 0) {
            if (!cur_cls_usr.empty()) {
                EmitRef(expr, cur_cls_usr, RefKind::READ_OR_TYPE_REF);
                if (HitsCursor(expr)) {
                    cursor_res.outcome = JsTsResolutionOutcome::RESOLVED_SYMBOL;
                    cursor_res.symbol_name = "this";
                    cursor_res.target_usr = cur_cls_usr;
                    cursor_res.target_kind = SymbolKind::CLASS;
                }
            }
            return;
        }

        // Plain identifier reference (walk UP lexical scope tree; first matching scope wins!)
        if (std::strcmp(nt, "identifier") == 0 ||
            std::strcmp(nt, "shorthand_property_identifier") == 0) {
            std::string name = NodeText(expr, src_);
            const LocalBinding* b = LookupBinding(scope_idx, name);
            if (b) {
                if (b->is_external_import) {
                    if (HitsCursor(expr)) {
                        cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                        cursor_res.symbol_name = name;
                    }
                    return;
                }
                std::string tgt = ResolveBindingTargetUsr(*b);
                if (!tgt.empty()) {
                    TSNode parent = ts_node_parent(expr);
                    bool is_call = IsNodeType(parent, "call_expression") &&
                                   ts_node_eq(ts_node_child_by_field_name(parent, "function", 8), expr);
                    EmitRef(expr, tgt, is_call ? RefKind::CALL_INVOCATION : RefKind::READ_OR_TYPE_REF);
                }
                ResolveBindingToCursor(*b, expr, name);
                return;
            }
            if (IsJsBuiltinOrRuntimeGlobal(name)) {
                if (HitsCursor(expr)) {
                    cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                    cursor_res.symbol_name = name;
                }
                return;
            }
            if (HitsCursor(expr)) {
                cursor_res.outcome = JsTsResolutionOutcome::NOT_A_SYMBOL;
                cursor_res.symbol_name = name;
            }
            return;
        }

        // JSX component tag (`<MyComp />` or `<MyComp>`)
        if (std::strcmp(nt, "jsx_opening_element") == 0 ||
            std::strcmp(nt, "jsx_self_closing_element") == 0) {
            TSNode jname = ts_node_child_by_field_name(expr, "name", 4);
            if (IsNodeType(jname, "identifier")) {
                std::string cname = NodeText(jname, src_);
                if (!cname.empty() && cname[0] >= 'A' && cname[0] <= 'Z') {
                    WalkExpression(jname, scope_idx, cur_cls_usr);
                } else if (HitsCursor(jname)) {
                    cursor_res.outcome = JsTsResolutionOutcome::EXTERNAL_DEPENDENCY;
                    cursor_res.symbol_name = cname;
                }
            } else if (!ts_node_is_null(jname)) {
                WalkExpression(jname, scope_idx, cur_cls_usr);
            }
            for (uint32_t i = 0; i < ts_node_named_child_count(expr); ++i) {
                TSNode ch = ts_node_named_child(expr, i);
                if (!ts_node_is_null(jname) && ts_node_eq(ch, jname)) continue;
                WalkExpression(ch, scope_idx, cur_cls_usr);
            }
            return;
        }

        // Object literal `{ key: val, shorthand }`: skip non-shorthand `key` identifier lookup
        if (std::strcmp(nt, "pair") == 0) {
            TSNode val = ts_node_child_by_field_name(expr, "value", 5);
            if (!ts_node_is_null(val)) WalkExpression(val, scope_idx, cur_cls_usr);
            return;
        }

        uint32_t cnt = ts_node_named_child_count(expr);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkExpression(ts_node_named_child(expr, i), scope_idx, cur_cls_usr);
        }
    }
};

} // namespace

// ----------------------------------------------------------------------------
// JsTsSemanticAdapter Public Methods
// ----------------------------------------------------------------------------
JsTsSemanticAdapter::JsTsSemanticAdapter(LanguageId lang) : lang_(lang) {}

void JsTsSemanticAdapter::SetProjectContext(const std::string& root_path, const std::string& files_dir) {
    root_path_ = root_path;
    files_dir_ = files_dir;
    tsconfig_loaded_ = false;
    tsconfig_base_url_.clear();
    tsconfig_paths_.clear();
}

uint32_t JsTsSemanticAdapter::OxcFfiAbiVersion() {
#if defined(CODEREADER_HAS_OXC_FFI)
    return cr_oxc_ffi_abi_version();
#else
    return 0;
#endif
}

void JsTsSemanticAdapter::EnsureTsConfigLoaded() {
    if (tsconfig_loaded_) return;
    tsconfig_loaded_ = true;
    tsconfig_base_url_.clear();
    tsconfig_paths_.clear();
    if (root_path_.empty()) return;

    std::string cfg_content;
    for (const char* fname : {"tsconfig.json", "jsconfig.json"}) {
        std::string full_path;
        std::string clean_rel;
        if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path_, fname, full_path, clean_rel)) continue;
        auto dec = common::ReadSourceFileForSemanticReadOnly(full_path, 2ULL * 1024ULL * 1024ULL);
        if (dec.ok && !dec.is_binary) {
            cfg_content = std::move(dec.utf8_normalized);
            break;
        }
    }
    if (cfg_content.empty()) return;

    std::string clean_json = StripJsonCommentsAndTrailingCommas(cfg_content);
    JsonValue root;
    MiniJsonParser parser(clean_json);
    if (!parser.Parse(root)) return;

    const JsonValue* co = root.Get("compilerOptions");
    if (!co || co->type != JsonValue::Type::OBJECT_VAL) return;

    if (const JsonValue* bu = co->Get("baseUrl")) {
        if (bu->type == JsonValue::Type::STRING_VAL) {
            std::string norm;
            if (NormalizeProjectRelPath(bu->str_val, norm)) {
                tsconfig_base_url_ = norm;
            }
        }
    }

    const JsonValue* paths_obj = co->Get("paths");
    if (paths_obj && paths_obj->type == JsonValue::Type::OBJECT_VAL) {
        for (const auto& kv : paths_obj->obj_val) {
            if (kv.second.type != JsonValue::Type::ARRAY_VAL) continue;
            TsConfigPathRule rule;
            size_t star = kv.first.find('*');
            if (star != std::string::npos) {
                rule.has_wildcard = true;
                rule.alias_prefix = kv.first.substr(0, star);
                rule.alias_suffix = kv.first.substr(star + 1);
            } else {
                rule.has_wildcard = false;
                rule.alias_prefix = kv.first;
            }
            for (const auto& tv : kv.second.arr_val) {
                if (tv.type == JsonValue::Type::STRING_VAL && !tv.str_val.empty()) {
                    rule.target_templates.push_back(tv.str_val);
                }
            }
            if (!rule.target_templates.empty()) {
                tsconfig_paths_.push_back(std::move(rule));
            }
        }
        std::sort(tsconfig_paths_.begin(), tsconfig_paths_.end(),
                  [](const TsConfigPathRule& a, const TsConfigPathRule& b) {
                      if (a.has_wildcard != b.has_wildcard) return !a.has_wildcard;
                      return (a.alias_prefix.size() + a.alias_suffix.size()) >
                             (b.alias_prefix.size() + b.alias_suffix.size());
                  });
    }
}

bool JsTsSemanticAdapter::ExtractFileDeclarations(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    FileIndexBatch& out_batch,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;
    EnsureTsConfigLoaded();

    const TSLanguage* ts_lang = SelectJsTsLanguage(rel_path, lang_);
    if (!ts_lang) return false;
    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, ts_lang)) return false;
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    out_batch.has_parse_error = ts_node_has_error(root);

    ModuleResolverContext resolver;
    resolver.root_path = root_path_;
    resolver.base_url = tsconfig_base_url_;
    resolver.paths = tsconfig_paths_;
#if defined(CODEREADER_HAS_OXC_FFI)
    resolver.oxc_resolved_imports = TryResolveImportWithOxc(root_path_, rel_path, utf8_content);
#endif

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    JsTsFileAnalyzer analyzer(
        JsTsFileAnalyzer::Mode::STAGE_A_EXTRACT,
        file_id, rel_path, utf8_content, lit, resolver, nullptr, &cancel_token);
    analyzer.Analyze(root);
    out_batch = std::move(analyzer.stage_a_batch);
    out_batch.has_parse_error = ts_node_has_error(root);
    return !cancel_token.load(std::memory_order_relaxed);
}

bool JsTsSemanticAdapter::ResolveFileReferences(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    ISymbolLookupView& project_view,
    std::vector<ReferenceRecord>& out_refs,
    std::vector<TypeRelationRecord>& out_stage_b_relations,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;
    EnsureTsConfigLoaded();

    const TSLanguage* ts_lang = SelectJsTsLanguage(rel_path, lang_);
    if (!ts_lang) return false;
    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, ts_lang)) return false;
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);

    ModuleResolverContext resolver;
    resolver.root_path = root_path_;
    resolver.base_url = tsconfig_base_url_;
    resolver.paths = tsconfig_paths_;
    resolver.view_opt = &project_view;
#if defined(CODEREADER_HAS_OXC_FFI)
    resolver.oxc_resolved_imports = TryResolveImportWithOxc(root_path_, rel_path, utf8_content);
#endif

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    JsTsFileAnalyzer analyzer(
        JsTsFileAnalyzer::Mode::STAGE_B_RESOLVE,
        file_id, rel_path, utf8_content, lit, resolver, &project_view, &cancel_token);
    analyzer.Analyze(root);
    out_refs = std::move(analyzer.stage_b_refs);
    out_stage_b_relations = std::move(analyzer.stage_b_relations);
    return !cancel_token.load(std::memory_order_relaxed);
}

SemanticNavResponse JsTsSemanticAdapter::QueryDefinition(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    EnsureTsConfigLoaded();

    const TSLanguage* ts_lang = SelectJsTsLanguage(rel_path, lang_);
    if (!ts_lang) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, ts_lang)) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    uint32_t cursor_byte = lit.CharColToByteOffset(utf8_content, line_1based, char_col_0based);
    if (cursor_byte == UINT32_MAX || cursor_byte >= utf8_content.size()) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }

    ModuleResolverContext resolver;
    resolver.root_path = root_path_;
    resolver.base_url = tsconfig_base_url_;
    resolver.paths = tsconfig_paths_;
    resolver.view_opt = &view;
#if defined(CODEREADER_HAS_OXC_FFI)
    resolver.oxc_resolved_imports = TryResolveImportWithOxc(root_path_, rel_path, utf8_content);
#endif

    JsTsFileAnalyzer analyzer(
        JsTsFileAnalyzer::Mode::CURSOR_QUERY, 0, rel_path, utf8_content, lit, resolver, &view);
    analyzer.SetCursor(cursor_byte);
    analyzer.Analyze(ts_tree_root_node(tree.t));

    const auto& cur = analyzer.cursor_res;
    resp.symbol_name = cur.symbol_name;

    switch (cur.outcome) {
        case JsTsResolutionOutcome::NONE:
        case JsTsResolutionOutcome::NOT_A_SYMBOL:
            resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
            resp.user_hint_message = kNotSymbolMsg;
            return resp;
        case JsTsResolutionOutcome::DYNAMIC_UNKNOWN:
            resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
            resp.user_hint_message = kDynamicMsg;
            return resp;
        case JsTsResolutionOutcome::EXTERNAL_DEPENDENCY:
            resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
            resp.user_hint_message = kExternalMsg;
            return resp;
        case JsTsResolutionOutcome::DECL_SELF:
            resp.status = SemanticStatus::ALREADY_AT_DEFINITION;
            resp.user_hint_message = kAtDefMsg;
            return resp;
        case JsTsResolutionOutcome::RESOLVED_LOCAL: {
            SemanticLocation loc;
            loc.rel_path = rel_path;
            loc.line = cur.local_line;
            loc.start_col = cur.local_start_col;
            loc.end_col = cur.local_end_col;
            loc.kind = cur.target_kind;
            loc.container_name = ModuleShortName(rel_path);
            loc.display_label = cur.local_display_label;
            resp.status = SemanticStatus::OK_SINGLE_TARGET;
            resp.locations.push_back(std::move(loc));
            return resp;
        }
        case JsTsResolutionOutcome::RESOLVED_MODULE_FILE: {
            SemanticLocation loc;
            loc.rel_path = cur.target_rel_path;
            loc.line = 1;
            loc.start_col = 0;
            loc.end_col = 0;
            loc.kind = SymbolKind::MODULE_OR_NAMESPACE;
            loc.container_name = ModuleShortName(cur.target_rel_path);
            loc.display_label = cur.target_rel_path;
            resp.status = SemanticStatus::OK_SINGLE_TARGET;
            resp.locations.push_back(std::move(loc));
            return resp;
        }
        case JsTsResolutionOutcome::RESOLVED_SYMBOL: {
            auto syms = view.FindSymbolsByUsr(cur.target_usr);
            if (syms.empty()) {
                resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
                resp.user_hint_message = kExternalMsg;
                return resp;
            }
            for (const auto& s : syms) {
                resp.locations.push_back(SymToLoc(s));
            }
            resp.status = (resp.locations.size() == 1)
                              ? SemanticStatus::OK_SINGLE_TARGET
                              : SemanticStatus::OK_MULTIPLE_CANDIDATES;
            return resp;
        }
    }
    return resp;
}

SemanticNavResponse JsTsSemanticAdapter::QueryImplementation(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    EnsureTsConfigLoaded();

    const TSLanguage* ts_lang = SelectJsTsLanguage(rel_path, lang_);
    if (!ts_lang) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, ts_lang)) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    uint32_t cursor_byte = lit.CharColToByteOffset(utf8_content, line_1based, char_col_0based);
    if (cursor_byte == UINT32_MAX || cursor_byte >= utf8_content.size()) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }

    ModuleResolverContext resolver;
    resolver.root_path = root_path_;
    resolver.base_url = tsconfig_base_url_;
    resolver.paths = tsconfig_paths_;
    resolver.view_opt = &view;
#if defined(CODEREADER_HAS_OXC_FFI)
    resolver.oxc_resolved_imports = TryResolveImportWithOxc(root_path_, rel_path, utf8_content);
#endif

    JsTsFileAnalyzer analyzer(
        JsTsFileAnalyzer::Mode::CURSOR_QUERY, 0, rel_path, utf8_content, lit, resolver, &view);
    analyzer.SetCursor(cursor_byte);
    analyzer.Analyze(ts_tree_root_node(tree.t));

    const auto& cur = analyzer.cursor_res;
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == JsTsResolutionOutcome::NONE || cur.outcome == JsTsResolutionOutcome::NOT_A_SYMBOL) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    if (cur.outcome == JsTsResolutionOutcome::DYNAMIC_UNKNOWN) {
        resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
        resp.user_hint_message = kDynamicMsg;
        return resp;
    }
    if (cur.outcome == JsTsResolutionOutcome::EXTERNAL_DEPENDENCY) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = kExternalMsg;
        return resp;
    }
    if (cur.target_usr.empty()) {
        resp.status = SemanticStatus::NO_IMPLEMENTATION_FOUND;
        resp.user_hint_message = kNoImplMsg;
        return resp;
    }

    const bool is_method_target = (cur.target_usr.rfind("jsts::method::", 0) == 0);
    std::vector<std::string> impl_usrs;
    std::unordered_set<std::string> visited;
    std::queue<std::string> q;
    q.push(cur.target_usr);
    visited.insert(cur.target_usr);

    while (!q.empty()) {
        std::string sup = q.front();
        q.pop();
        auto rels = is_method_target
                        ? view.FindRelationsBySuper(sup, static_cast<int>(RelationKind::OVERRIDES_METHOD))
                        : view.FindRelationsBySuper(sup);
        for (const auto& r : rels) {
            if (is_method_target) {
                if (r.relation_kind != RelationKind::OVERRIDES_METHOD) continue;
            } else {
                if (r.relation_kind != RelationKind::EXTENDS &&
                    r.relation_kind != RelationKind::IMPLEMENTS) {
                    continue;
                }
            }
            if (visited.insert(r.sub_usr_key).second) {
                impl_usrs.push_back(r.sub_usr_key);
                q.push(r.sub_usr_key);
            }
        }
    }

    std::unordered_set<std::string> seen_locs;
    for (const auto& u : impl_usrs) {
        auto syms = view.FindSymbolsByUsr(u);
        for (const auto& s : syms) {
            if (!is_method_target && s.kind == SymbolKind::INTERFACE) continue;
            std::string loc_key = s.rel_path + ":" + std::to_string(s.start_line) + ":" + std::to_string(s.start_col);
            if (seen_locs.insert(loc_key).second) {
                resp.locations.push_back(SymToLoc(s));
            }
        }
    }

    if (resp.locations.empty()) {
        resp.status = SemanticStatus::NO_IMPLEMENTATION_FOUND;
        resp.user_hint_message = kNoImplMsg;
    } else if (resp.locations.size() == 1) {
        resp.status = SemanticStatus::OK_SINGLE_TARGET;
    } else {
        resp.status = SemanticStatus::OK_MULTIPLE_CANDIDATES;
    }
    return resp;
}

SemanticNavResponse JsTsSemanticAdapter::QueryReferences(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    EnsureTsConfigLoaded();

    const TSLanguage* ts_lang = SelectJsTsLanguage(rel_path, lang_);
    if (!ts_lang) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, ts_lang)) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    uint32_t cursor_byte = lit.CharColToByteOffset(utf8_content, line_1based, char_col_0based);
    if (cursor_byte == UINT32_MAX || cursor_byte >= utf8_content.size()) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }

    ModuleResolverContext resolver;
    resolver.root_path = root_path_;
    resolver.base_url = tsconfig_base_url_;
    resolver.paths = tsconfig_paths_;
    resolver.view_opt = &view;
#if defined(CODEREADER_HAS_OXC_FFI)
    resolver.oxc_resolved_imports = TryResolveImportWithOxc(root_path_, rel_path, utf8_content);
#endif

    JsTsFileAnalyzer analyzer(
        JsTsFileAnalyzer::Mode::CURSOR_QUERY, 0, rel_path, utf8_content, lit, resolver, &view);
    analyzer.SetCursor(cursor_byte);
    analyzer.Analyze(ts_tree_root_node(tree.t));

    const auto& cur = analyzer.cursor_res;
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == JsTsResolutionOutcome::NONE || cur.outcome == JsTsResolutionOutcome::NOT_A_SYMBOL) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    if (cur.outcome == JsTsResolutionOutcome::DYNAMIC_UNKNOWN) {
        resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
        resp.user_hint_message = kDynamicMsg;
        return resp;
    }
    if (cur.outcome == JsTsResolutionOutcome::EXTERNAL_DEPENDENCY) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = kExternalMsg;
        return resp;
    }
    if (cur.target_usr.empty()) {
        resp.status = SemanticStatus::OK_REFERENCES_LIST;
        return resp;
    }

    auto refs = view.FindReferencesByTarget(cur.target_usr);
    for (const auto& r : refs) {
        SemanticLocation loc;
        loc.rel_path = r.rel_path;
        loc.line = r.line;
        loc.start_col = r.start_col;
        loc.end_col = r.end_col;
        loc.kind = cur.target_kind;
        loc.display_label = r.line_snippet;
        resp.locations.push_back(std::move(loc));
    }
    resp.status = SemanticStatus::OK_REFERENCES_LIST;
    return resp;
}

} // namespace codereader::semantic
