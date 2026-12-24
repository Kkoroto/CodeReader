#include "semantic/rust_semantic_adapter.h"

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
const TSLanguage* tree_sitter_rust(void);
}

namespace codereader::semantic {

namespace {

constexpr const char* kExternalCrateMsg =
    "目标定义位于外部 crate 或 Rust 标准库，当前项目无对应源码";
constexpr const char* kProcMacroDeriveMsg =
    "该符号由外部 crate 或过程宏（#[derive]）生成，当前项目无静态展开源码";
constexpr const char* kNotSymbolMsg = "当前位置非可导航代码符号";
constexpr const char* kAtDefMsg = "当前位置即为该符号的定义处";
constexpr const char* kNoImplMsg = "当前项目内未找到该符号的 trait 实现";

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

std::string NormalizeRelPath(const std::string& rel_path) {
    std::string p = rel_path;
    std::replace(p.begin(), p.end(), '\\', '/');
    while (p.rfind("./", 0) == 0) p = p.substr(2);
    while (!p.empty() && p.front() == '/') p.erase(p.begin());
    while (!p.empty() && p.back() == '/') p.pop_back();
    return p;
}

std::string DirName(const std::string& rel) {
    size_t slash = rel.find_last_of('/');
    return (slash == std::string::npos) ? "" : rel.substr(0, slash);
}

std::string BaseName(const std::string& rel) {
    size_t slash = rel.find_last_of('/');
    return (slash == std::string::npos) ? rel : rel.substr(slash + 1);
}

std::string FileStem(const std::string& rel) {
    std::string b = BaseName(rel);
    size_t dot = b.find_last_of('.');
    return (dot == std::string::npos) ? b : b.substr(0, dot);
}

std::string JoinRelPath(const std::string& dir, const std::string& child) {
    if (dir.empty()) return NormalizeRelPath(child);
    std::string c = NormalizeRelPath(child);
    if (c.empty()) return dir;
    return dir + "/" + c;
}

std::vector<std::string> SplitPathSegments(const std::string& mod_path) {
    std::vector<std::string> segs;
    size_t i = 0;
    while (i < mod_path.size()) {
        size_t next = mod_path.find("::", i);
        if (next == std::string::npos) {
            std::string s = Trim(mod_path.substr(i));
            if (!s.empty()) segs.push_back(s);
            break;
        }
        std::string s = Trim(mod_path.substr(i, next - i));
        if (!s.empty()) segs.push_back(s);
        i = next + 2;
    }
    return segs;
}

std::string JoinPathSegments(const std::vector<std::string>& segs) {
    std::string out;
    for (size_t i = 0; i < segs.size(); ++i) {
        if (i > 0) out += "::";
        out += segs[i];
    }
    return out;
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

// ============================================================================
// Crate Root & Module Tree Resolution (Cargo.toml + mod tree)
// ============================================================================

struct RustCrateModuleInfo {
    std::string crate_root;     // "" for project root, or "crates/engine"
    std::string crate_prefix;   // "crate" or "crates::engine::crate"
    std::string crate_name;     // package name (with '-' -> '_') if known
    std::string file_mod_path;  // e.g. "crate::engine::physics"
    std::string file_mod_dir;   // directory for child `mod foo;` at file root
    bool is_mod_root_file = false;
};

std::string ParseCargoPackageName(const std::string& cargo_toml) {
    bool in_package = false;
    size_t pos = 0;
    while (pos < cargo_toml.size()) {
        size_t nl = cargo_toml.find('\n', pos);
        if (nl == std::string::npos) nl = cargo_toml.size();
        std::string line = Trim(cargo_toml.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == '#') continue;
        if (line.front() == '[') {
            in_package = (line.rfind("[package]", 0) == 0);
            continue;
        }
        if (in_package && line.rfind("name", 0) == 0) {
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string val = Trim(line.substr(eq + 1));
            size_t q1 = val.find('"');
            if (q1 == std::string::npos) q1 = val.find('\'');
            if (q1 != std::string::npos) {
                char q = val[q1];
                size_t q2 = val.find(q, q1 + 1);
                if (q2 != std::string::npos && q2 > q1 + 1) {
                    std::string cname = val.substr(q1 + 1, q2 - q1 - 1);
                    std::replace(cname.begin(), cname.end(), '-', '_');
                    return cname;
                }
            }
        }
    }
    return "";
}

RustCrateModuleInfo ComputeCrateAndModuleInfo(
    const std::string& root_path,
    const std::string& rel_path_raw) {
    RustCrateModuleInfo info;
    std::string rel = NormalizeRelPath(rel_path_raw);
    std::string file_dir = DirName(rel);

    bool found_cargo = false;
    if (!root_path.empty()) {
        std::string cur_dir = file_dir;
        while (true) {
            std::string cargo_rel = JoinRelPath(cur_dir, "Cargo.toml");
            auto st = vfs::ReadOnlyVfs::StatFileReadOnly(root_path, cargo_rel);
            if (st.exists && !st.is_dir) {
                info.crate_root = cur_dir;
                found_cargo = true;
                std::string full_cargo;
                std::string clean_cargo;
                if (vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, cargo_rel, full_cargo, clean_cargo)) {
                    auto dec = common::ReadSourceFileForSemanticReadOnly(full_cargo, 512ULL * 1024ULL);
                    if (dec.ok) {
                        info.crate_name = ParseCargoPackageName(dec.utf8_normalized);
                    }
                }
                break;
            }
            if (cur_dir.empty()) break;
            cur_dir = DirName(cur_dir);
        }
    }

    if (!found_cargo) {
        if (rel.rfind("src/", 0) == 0) {
            info.crate_root = "";
        } else {
            size_t pos = rel.find("/src/");
            if (pos != std::string::npos) {
                info.crate_root = rel.substr(0, pos);
            } else {
                info.crate_root = "";
            }
        }
    }

    if (info.crate_root.empty()) {
        info.crate_prefix = "crate";
    } else {
        std::string dir_mod = info.crate_root;
        std::replace(dir_mod.begin(), dir_mod.end(), '/', ':');
        // Replace single ':' with '::'
        std::string colons;
        for (char c : dir_mod) {
            if (c == ':') colons += "::";
            else colons.push_back(c);
        }
        info.crate_prefix = colons + "::crate";
        if (info.crate_name.empty()) {
            std::string b = BaseName(info.crate_root);
            std::replace(b.begin(), b.end(), '-', '_');
            info.crate_name = b;
        }
    }

    std::string sub_rel = rel;
    if (!info.crate_root.empty() && rel.rfind(info.crate_root + "/", 0) == 0) {
        sub_rel = rel.substr(info.crate_root.size() + 1);
    }
    if (sub_rel.rfind("src/", 0) == 0) {
        sub_rel = sub_rel.substr(4);
    }

    if (sub_rel == "lib.rs" || sub_rel == "main.rs") {
        info.file_mod_path = info.crate_prefix;
        info.is_mod_root_file = true;
        info.file_mod_dir = file_dir;
        return info;
    }

    std::string stem_rel = sub_rel;
    if (stem_rel.size() >= 3 && stem_rel.compare(stem_rel.size() - 3, 3, ".rs") == 0) {
        stem_rel.resize(stem_rel.size() - 3);
    }

    if (stem_rel == "mod") {
        info.file_mod_path = info.crate_prefix;
        info.is_mod_root_file = true;
        info.file_mod_dir = file_dir;
        return info;
    }

    if (stem_rel.size() >= 4 && stem_rel.compare(stem_rel.size() - 4, 4, "/mod") == 0) {
        stem_rel.resize(stem_rel.size() - 4);
        info.is_mod_root_file = true;
        info.file_mod_dir = file_dir;
    } else {
        info.is_mod_root_file = false;
        info.file_mod_dir = JoinRelPath(file_dir, FileStem(rel));
    }

    std::string suffix;
    for (char c : stem_rel) {
        if (c == '/') suffix += "::";
        else suffix.push_back(c);
    }
    info.file_mod_path = suffix.empty() ? info.crate_prefix : (info.crate_prefix + "::" + suffix);
    return info;
}

// ============================================================================
// USR Builders & Rust Language Classification
// ============================================================================

std::string BuildTypeUsr(const std::string& mod_path, const std::string& name) {
    return "rs::type::" + mod_path + "::" + name;
}

std::string BuildFieldUsr(const std::string& type_usr, const std::string& field_name) {
    return "rs::field::" + type_usr + "::" + field_name;
}

std::string BuildTraitMethodUsr(const std::string& trait_usr, const std::string& method_name) {
    return "rs::trait_method::" + trait_usr + "::" + method_name;
}

std::string BuildMethodUsr(const std::string& type_usr, const std::string& method_name) {
    return "rs::method::" + type_usr + "::" + method_name;
}

std::string BuildImplMethodUsr(
    const std::string& type_usr,
    const std::string& trait_short_name,
    const std::string& method_name) {
    return "rs::impl_method::" + type_usr + "::" + trait_short_name + "::" + method_name;
}

std::string BuildFnUsr(const std::string& mod_path, const std::string& fn_name) {
    return "rs::fn::" + mod_path + "::" + fn_name;
}

std::string BuildConstUsr(const std::string& mod_path_or_type_usr, const std::string& name) {
    return "rs::const::" + mod_path_or_type_usr + "::" + name;
}

std::string BuildMacroUsr(const std::string& mod_path, const std::string& name) {
    return "rs::macro::" + mod_path + "::" + name;
}

std::string BuildModUsr(const std::string& mod_path) {
    return "rs::mod::" + mod_path;
}

const std::unordered_set<std::string>& RustKeywords() {
    static const std::unordered_set<std::string> kSet = {
        "as", "async", "await", "break", "const", "continue", "crate", "dyn",
        "else", "enum", "extern", "false", "fn", "for", "if", "impl", "in",
        "let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return",
        "self", "static", "struct", "super", "trait", "true", "type", "unsafe",
        "use", "where", "while", "abstract", "become", "box", "do", "final",
        "macro", "override", "priv", "try", "typeof", "unsized", "virtual",
        "yield", "macro_rules", "_"
    };
    return kSet;
}

const std::unordered_set<std::string>& RustPrimitiveTypes() {
    static const std::unordered_set<std::string> kSet = {
        "u8", "i8", "u16", "i16", "u32", "i32", "u64", "i64",
        "u128", "i128", "isize", "usize", "f32", "f64",
        "bool", "str", "char"
    };
    return kSet;
}

const std::unordered_set<std::string>& RustStdCrates() {
    static const std::unordered_set<std::string> kSet = {
        "std", "core", "alloc", "proc_macro", "test"
    };
    return kSet;
}

const std::unordered_set<std::string>& RustPreludeSymbols() {
    static const std::unordered_set<std::string> kSet = {
        "Vec", "String", "Option", "Result", "Box", "Rc", "Arc", "Cell", "RefCell",
        "Mutex", "RwLock", "Pin", "Cow", "HashMap", "HashSet", "BTreeMap", "BTreeSet",
        "VecDeque", "Path", "PathBuf", "OsStr", "OsString", "CStr", "CString",
        "Some", "None", "Ok", "Err",
        "Clone", "Copy", "Debug", "Default", "Display", "Drop", "Eq", "PartialEq",
        "Ord", "PartialOrd", "Hash", "Send", "Sync", "Sized", "Unpin",
        "From", "Into", "TryFrom", "TryInto", "AsRef", "AsMut", "Borrow", "ToOwned",
        "Deref", "DerefMut", "Iterator", "IntoIterator", "Extend", "FromIterator",
        "Fn", "FnMut", "FnOnce", "Future", "Error", "Read", "Write", "Seek", "BufRead",
        "ToString", "FromStr", "ToSocketAddrs",
        "println", "eprintln", "print", "eprint", "format", "vec", "panic",
        "assert", "assert_eq", "assert_ne", "debug_assert", "debug_assert_eq",
        "debug_assert_ne", "dbg", "todo", "unimplemented", "unreachable",
        "write", "writeln", "include_str", "include_bytes", "env", "option_env",
        "concat", "stringify", "cfg", "matches", "format_args", "file", "line", "column"
    };
    return kSet;
}

const std::unordered_set<std::string>& RustBuiltinDerives() {
    static const std::unordered_set<std::string> kSet = {
        "Clone", "Copy", "Debug", "Default", "Eq", "PartialEq",
        "Ord", "PartialOrd", "Hash", "Serialize", "Deserialize"
    };
    return kSet;
}

bool IsMethodFromDerive(const std::vector<std::string>& derives, const std::string& method_name) {
    static const std::unordered_map<std::string, std::unordered_set<std::string>> kDeriveMethods = {
        {"Clone", {"clone", "clone_from"}},
        {"Debug", {"fmt"}},
        {"Display", {"fmt"}},
        {"Default", {"default"}},
        {"PartialEq", {"eq", "ne"}},
        {"Eq", {"eq", "ne"}},
        {"PartialOrd", {"partial_cmp", "lt", "le", "gt", "ge"}},
        {"Ord", {"cmp", "max", "min", "clamp"}},
        {"Hash", {"hash", "hash_slice"}},
        {"Serialize", {"serialize"}},
        {"Deserialize", {"deserialize"}},
        {"From", {"from"}},
        {"Into", {"into"}},
        {"Error", {"source", "description", "cause"}}
    };
    for (const auto& d : derives) {
        auto it = kDeriveMethods.find(d);
        if (it != kDeriveMethods.end() && it->second.count(method_name) > 0) {
            return true;
        }
        // Common custom derive frameworks (e.g. Builder, Getters, Setters, Error)
        if (!RustBuiltinDerives().count(d)) {
            if (method_name == "builder" || method_name == "build") return true;
        }
    }
    return false;
}

std::vector<std::string> SplitCsv(const std::string& csv) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < csv.size()) {
        size_t c = csv.find(',', i);
        if (c == std::string::npos) {
            std::string t = Trim(csv.substr(i));
            if (!t.empty()) out.push_back(t);
            break;
        }
        std::string t = Trim(csv.substr(i, c - i));
        if (!t.empty()) out.push_back(t);
        i = c + 1;
    }
    return out;
}

std::string JoinCsv(const std::vector<std::string>& items) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += ",";
        out += items[i];
    }
    return out;
}

// Strips generic arguments `<...>`, lifetimes, references `&`/`&mut`, pointers `*const`/`*mut`,
// and whitespace to extract a clean path/type string.
std::string CleanRustTypePath(const std::string& raw) {
    std::string s = Trim(raw);
    while (!s.empty()) {
        if (s[0] == '&') {
            s = Trim(s.substr(1));
            if (!s.empty() && s[0] == '\'') {
                size_t sp = s.find_first_of(" \t\r\n");
                s = (sp == std::string::npos) ? "" : Trim(s.substr(sp));
            }
            if (s.rfind("mut ", 0) == 0 || s.rfind("mut\t", 0) == 0) {
                s = Trim(s.substr(3));
            }
            continue;
        }
        if (s.rfind("*const ", 0) == 0 || s.rfind("*const\t", 0) == 0) {
            s = Trim(s.substr(6));
            continue;
        }
        if (s.rfind("*mut ", 0) == 0 || s.rfind("*mut\t", 0) == 0) {
            s = Trim(s.substr(4));
            continue;
        }
        if (s.rfind("dyn ", 0) == 0 || s.rfind("dyn\t", 0) == 0) {
            s = Trim(s.substr(3));
            continue;
        }
        if (s.rfind("impl ", 0) == 0 || s.rfind("impl\t", 0) == 0) {
            s = Trim(s.substr(4));
            continue;
        }
        break;
    }

    // Strip balanced <...>
    std::string no_gen;
    no_gen.reserve(s.size());
    int angle = 0;
    for (char ch : s) {
        if (ch == '<') {
            angle++;
        } else if (ch == '>') {
            if (angle > 0) angle--;
        } else if (angle == 0 && !std::isspace(static_cast<unsigned char>(ch))) {
            no_gen.push_back(ch);
        }
    }
    return no_gen;
}

std::string LastPathSegment(const std::string& path) {
    std::string clean = CleanRustTypePath(path);
    size_t pos = clean.rfind("::");
    return (pos == std::string::npos) ? clean : clean.substr(pos + 2);
}

// ============================================================================
// Attribute Extraction (#[derive(...)], #[macro_export], #[path = "..."])
// ============================================================================

struct PendingAttrsInfo {
    std::vector<std::string> derives;
    bool has_macro_export = false;
    std::string path_override;
    std::vector<TSNode> attr_nodes;
};

void ExtractDerivesFromTokenTree(const std::string& tree_text, std::vector<std::string>& out_derives) {
    std::string inner = Trim(tree_text);
    if (inner.size() >= 2 && inner.front() == '(' && inner.back() == ')') {
        inner = inner.substr(1, inner.size() - 2);
    }
    size_t pos = 0;
    while (pos < inner.size()) {
        size_t comma = inner.find(',', pos);
        std::string item = (comma == std::string::npos)
                               ? Trim(inner.substr(pos))
                               : Trim(inner.substr(pos, comma - pos));
        if (!item.empty()) {
            size_t cc = item.rfind("::");
            std::string short_name = (cc == std::string::npos) ? item : Trim(item.substr(cc + 2));
            if (!short_name.empty()) {
                out_derives.push_back(short_name);
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
}

void AccumulateAttribute(TSNode attr_item, const std::string& src, PendingAttrsInfo& info) {
    info.attr_nodes.push_back(attr_item);
    TSNode attr{};
    uint32_t nc = ts_node_named_child_count(attr_item);
    for (uint32_t i = 0; i < nc; ++i) {
        TSNode ch = ts_node_named_child(attr_item, i);
        if (IsNodeType(ch, "attribute")) {
            attr = ch;
            break;
        }
    }
    if (ts_node_is_null(attr)) return;

    TSNode path_node = ts_node_named_child_count(attr) > 0 ? ts_node_named_child(attr, 0) : TSNode{};
    std::string attr_name = Trim(NodeText(path_node, src));
    if (attr_name == "derive") {
        TSNode args = ts_node_child_by_field_name(attr, "arguments", 9);
        if (!ts_node_is_null(args)) {
            ExtractDerivesFromTokenTree(NodeText(args, src), info.derives);
        }
    } else if (attr_name == "macro_export") {
        info.has_macro_export = true;
    } else if (attr_name == "path") {
        TSNode val = ts_node_child_by_field_name(attr, "value", 5);
        std::string raw = Trim(NodeText(val, src));
        if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
            info.path_override = raw.substr(1, raw.size() - 2);
        }
    }
}

bool HasPubVisibility(TSNode decl_node, const std::string& src) {
    uint32_t nc = ts_node_named_child_count(decl_node);
    for (uint32_t i = 0; i < nc; ++i) {
        TSNode ch = ts_node_named_child(decl_node, i);
        if (IsNodeType(ch, "visibility_modifier")) {
            std::string txt = Trim(NodeText(ch, src));
            if (txt.rfind("pub", 0) == 0) return true;
        }
    }
    return false;
}

// ============================================================================
// `use` Declaration Recursive Parsing & Path Resolution
// ============================================================================

struct RustUseEntry {
    std::string local_name;     // empty for wildcard
    std::string full_raw_path;  // e.g. "crate::engine::Sprite" or "serde::Serialize"
    bool is_wildcard = false;
    bool is_self_item = false;
    TSNode leaf_node{};         // token node for reference/cursor
    TSNode alias_node{};        // alias identifier if `as Alias`
};

struct ResolvedPathTarget {
    enum class Kind {
        LOCAL_PATH,      // resolved to canonical crate module/item path
        EXTERNAL_CRATE   // std, core, alloc, serde, tokio, etc.
    };
    Kind kind = Kind::LOCAL_PATH;
    std::string canonical_path; // e.g. "crate::engine::Sprite" or "serde::Serialize"
};

struct RustModuleScope {
    std::string mod_path;
    std::string crate_prefix;
    // local_name -> ResolvedPathTarget
    std::unordered_map<std::string, ResolvedPathTarget> bindings;
    // wildcard prefixes (resolved canonical prefixes or external)
    std::vector<ResolvedPathTarget> wildcards;
    // submodules declared inside this module (`mod foo;` or `mod foo { ... }`)
    std::unordered_set<std::string> declared_submods;
    // local declarations defined directly in this module: name -> kind tag ("type", "fn", "const", "macro", "mod")
    std::unordered_map<std::string, std::string> local_decl_usrs;
};

void CollectUseEntriesRec(
    TSNode clause,
    const std::string& prefix,
    const std::string& src,
    std::vector<RustUseEntry>& out) {
    if (ts_node_is_null(clause)) return;
    const char* t = ts_node_type(clause);
    if (!t) return;

    auto join_pfx = [&](const std::string& seg) -> std::string {
        if (seg.empty()) return prefix;
        if (prefix.empty()) return seg;
        return prefix + "::" + seg;
    };

    if (std::strcmp(t, "use_declaration") == 0) {
        TSNode arg = ts_node_child_by_field_name(clause, "argument", 8);
        if (!ts_node_is_null(arg)) {
            CollectUseEntriesRec(arg, "", src, out);
        }
        return;
    }

    if (std::strcmp(t, "scoped_use_list") == 0) {
        TSNode p = ts_node_child_by_field_name(clause, "path", 4);
        TSNode lst = ts_node_child_by_field_name(clause, "list", 4);
        std::string next_pfx = ts_node_is_null(p) ? prefix : join_pfx(Trim(NodeText(p, src)));
        CollectUseEntriesRec(lst, next_pfx, src, out);
        return;
    }

    if (std::strcmp(t, "use_list") == 0) {
        uint32_t nc = ts_node_named_child_count(clause);
        for (uint32_t i = 0; i < nc; ++i) {
            CollectUseEntriesRec(ts_node_named_child(clause, i), prefix, src, out);
        }
        return;
    }

    if (std::strcmp(t, "use_as_clause") == 0) {
        TSNode p = ts_node_child_by_field_name(clause, "path", 4);
        TSNode a = ts_node_child_by_field_name(clause, "alias", 5);
        std::string ptxt = Trim(NodeText(p, src));
        std::string atxt = Trim(NodeText(a, src));
        std::string full = (ptxt == "self") ? prefix : join_pfx(ptxt);
        TSNode leaf = p;
        if (IsNodeType(p, "scoped_identifier")) {
            TSNode n = ts_node_child_by_field_name(p, "name", 4);
            if (!ts_node_is_null(n)) leaf = n;
        }
        if (!full.empty() && !atxt.empty() && atxt != "_") {
            RustUseEntry e;
            e.local_name = atxt;
            e.full_raw_path = full;
            e.is_self_item = (ptxt == "self");
            e.leaf_node = leaf;
            e.alias_node = a;
            out.push_back(std::move(e));
        }
        return;
    }

    if (std::strcmp(t, "use_wildcard") == 0) {
        std::string raw = Trim(NodeText(clause, src));
        // Strip trailing "::*" or "*"
        std::string ptxt;
        if (raw.size() >= 3 && raw.compare(raw.size() - 3, 3, "::*") == 0) {
            ptxt = Trim(raw.substr(0, raw.size() - 3));
        } else if (raw == "*") {
            ptxt = "";
        } else {
            uint32_t nc = ts_node_named_child_count(clause);
            if (nc > 0) ptxt = Trim(NodeText(ts_node_named_child(clause, 0), src));
        }
        std::string full = join_pfx(ptxt);
        if (!full.empty()) {
            RustUseEntry e;
            e.full_raw_path = full;
            e.is_wildcard = true;
            e.leaf_node = clause;
            out.push_back(std::move(e));
        }
        return;
    }

    // Otherwise it's a _path: self, crate, super, identifier, scoped_identifier
    std::string ptxt = Trim(NodeText(clause, src));
    if (ptxt.empty()) return;
    if (ptxt == "self") {
        if (!prefix.empty()) {
            RustUseEntry e;
            e.local_name = LastPathSegment(prefix);
            e.full_raw_path = prefix;
            e.is_self_item = true;
            e.leaf_node = clause;
            out.push_back(std::move(e));
        }
        return;
    }
    std::string full = join_pfx(ptxt);
    TSNode leaf = clause;
    if (IsNodeType(clause, "scoped_identifier")) {
        TSNode n = ts_node_child_by_field_name(clause, "name", 4);
        if (!ts_node_is_null(n)) leaf = n;
    }
    RustUseEntry e;
    e.local_name = LastPathSegment(full);
    e.full_raw_path = full;
    e.leaf_node = leaf;
    out.push_back(std::move(e));
}

ResolvedPathTarget ResolveRawRustPath(
    const std::string& raw_path,
    const RustModuleScope& scope,
    ISymbolLookupView* view) {
    ResolvedPathTarget res;
    std::string cleaned = raw_path;
    if (cleaned.rfind("::", 0) == 0) {
        cleaned = cleaned.substr(2);
    }
    auto segs = SplitPathSegments(cleaned);
    if (segs.empty()) return res;

    const std::string& s0 = segs[0];
    if (RustStdCrates().count(s0) > 0) {
        res.kind = ResolvedPathTarget::Kind::EXTERNAL_CRATE;
        res.canonical_path = JoinPathSegments(segs);
        return res;
    }

    if (s0 == "crate") {
        auto base = SplitPathSegments(scope.crate_prefix);
        base.insert(base.end(), segs.begin() + 1, segs.end());
        res.kind = ResolvedPathTarget::Kind::LOCAL_PATH;
        res.canonical_path = JoinPathSegments(base);
        return res;
    }

    if (s0 == "self") {
        auto base = SplitPathSegments(scope.mod_path);
        base.insert(base.end(), segs.begin() + 1, segs.end());
        res.kind = ResolvedPathTarget::Kind::LOCAL_PATH;
        res.canonical_path = JoinPathSegments(base);
        return res;
    }

    if (s0 == "super") {
        auto base = SplitPathSegments(scope.mod_path);
        auto crate_segs = SplitPathSegments(scope.crate_prefix);
        size_t idx = 0;
        while (idx < segs.size() && segs[idx] == "super") {
            if (base.size() > crate_segs.size()) {
                base.pop_back();
            }
            idx++;
        }
        base.insert(base.end(), segs.begin() + idx, segs.end());
        res.kind = ResolvedPathTarget::Kind::LOCAL_PATH;
        res.canonical_path = JoinPathSegments(base);
        return res;
    }

    // Check if s0 is a local submodule declared in the current module
    if (scope.declared_submods.count(s0) > 0) {
        res.kind = ResolvedPathTarget::Kind::LOCAL_PATH;
        res.canonical_path = scope.mod_path + "::" + JoinPathSegments(segs);
        return res;
    }

    if (view) {
        std::string cand_sub = scope.mod_path + "::" + s0;
        if (!view->GetMetaValue("rs_mod::" + cand_sub).empty()) {
            res.kind = ResolvedPathTarget::Kind::LOCAL_PATH;
            res.canonical_path = scope.mod_path + "::" + JoinPathSegments(segs);
            return res;
        }
        // Check if s0 is a sibling workspace crate
        std::string other_crate = view->GetMetaValue("rs_crate::" + s0);
        if (!other_crate.empty()) {
            auto base = SplitPathSegments(other_crate);
            base.insert(base.end(), segs.begin() + 1, segs.end());
            res.kind = ResolvedPathTarget::Kind::LOCAL_PATH;
            res.canonical_path = JoinPathSegments(base);
            return res;
        }
    }

    // Check if s0 is an already-bound local import (e.g. `use crate::engine; use engine::Sprite;`)
    auto bit = scope.bindings.find(s0);
    if (bit != scope.bindings.end()) {
        if (bit->second.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) {
            res.kind = ResolvedPathTarget::Kind::EXTERNAL_CRATE;
            auto base = SplitPathSegments(bit->second.canonical_path);
            base.insert(base.end(), segs.begin() + 1, segs.end());
            res.canonical_path = JoinPathSegments(base);
            return res;
        }
        auto base = SplitPathSegments(bit->second.canonical_path);
        base.insert(base.end(), segs.begin() + 1, segs.end());
        res.kind = ResolvedPathTarget::Kind::LOCAL_PATH;
        res.canonical_path = JoinPathSegments(base);
        return res;
    }

    // Otherwise leading segment is an external crate (serde, tokio, anyhow, etc.)
    res.kind = ResolvedPathTarget::Kind::EXTERNAL_CRATE;
    res.canonical_path = JoinPathSegments(segs);
    return res;
}

std::string SerializeModuleUses(const std::vector<RustUseEntry>& entries, const RustModuleScope& scope) {
    std::string out;
    for (const auto& e : entries) {
        ResolvedPathTarget rt = ResolveRawRustPath(e.full_raw_path, scope, nullptr);
        if (e.is_wildcard) {
            out += (rt.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE ? "XW:" : "LW:");
            out += rt.canonical_path + "\n";
        } else {
            out += (rt.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE ? "XE:" : "LE:");
            out += e.local_name + "=" + rt.canonical_path + "\n";
        }
    }
    return out;
}

void DeserializeModuleUses(const std::string& blob, RustModuleScope& out_scope) {
    size_t pos = 0;
    while (pos < blob.size()) {
        size_t nl = blob.find('\n', pos);
        if (nl == std::string::npos) nl = blob.size();
        std::string line = blob.substr(pos, nl - pos);
        pos = nl + 1;
        if (line.size() < 4) continue;
        bool is_ext = (line[0] == 'X');
        bool is_wild = (line[1] == 'W');
        std::string rest = line.substr(3);
        ResolvedPathTarget::Kind k = is_ext
                                         ? ResolvedPathTarget::Kind::EXTERNAL_CRATE
                                         : ResolvedPathTarget::Kind::LOCAL_PATH;
        if (is_wild) {
            out_scope.wildcards.push_back(ResolvedPathTarget{k, rest});
        } else {
            size_t eq = rest.find('=');
            if (eq != std::string::npos) {
                out_scope.bindings[rest.substr(0, eq)] = ResolvedPathTarget{k, rest.substr(eq + 1)};
            }
        }
    }
}

// ============================================================================
// Phase B Symbol Lookup Helpers (following `pub use` re-exports)
// ============================================================================

// Follows `rs_reexport::` entries (including prefix module re-exports) up to 8 hops.
std::vector<std::string> ExpandReexportCandidates(
    const std::string& canonical_path,
    ISymbolLookupView& view) {
    std::vector<std::string> out;
    std::unordered_set<std::string> visited;
    std::queue<std::string> q;
    q.push(canonical_path);
    visited.insert(canonical_path);

    int depth = 0;
    while (!q.empty() && depth < 8) {
        size_t qsz = q.size();
        while (qsz--) {
            std::string cur = q.front();
            q.pop();
            out.push_back(cur);

            // Direct item re-export
            std::string redir = view.GetMetaValue("rs_reexport::" + cur);
            if (!redir.empty() && visited.insert(redir).second) {
                q.push(redir);
            }

            // Prefix module re-export: check prefixes `a::b::c` -> `rs_reexport::a::b` + `::c`
            auto segs = SplitPathSegments(cur);
            for (size_t split = segs.size(); split > 1; --split) {
                std::string pfx;
                for (size_t i = 0; i < split - 1; ++i) {
                    if (i > 0) pfx += "::";
                    pfx += segs[i];
                }
                std::string mod_redir = view.GetMetaValue("rs_reexport::" + pfx);
                if (!mod_redir.empty()) {
                    std::string next = mod_redir;
                    for (size_t i = split - 1; i < segs.size(); ++i) {
                        next += "::" + segs[i];
                    }
                    if (visited.insert(next).second) {
                        q.push(next);
                    }
                }
            }

            // Glob re-exports from parent module (`pub use sub::*;`)
            size_t last_cc = cur.rfind("::");
            if (last_cc != std::string::npos) {
                std::string parent_mod = cur.substr(0, last_cc);
                std::string item = cur.substr(last_cc + 2);
                std::string globs = view.GetMetaValue("rs_reexport_glob::" + parent_mod);
                if (!globs.empty()) {
                    size_t gp = 0;
                    while (gp < globs.size()) {
                        size_t nl = globs.find('\n', gp);
                        if (nl == std::string::npos) nl = globs.size();
                        std::string g = Trim(globs.substr(gp, nl - gp));
                        gp = nl + 1;
                        if (!g.empty()) {
                            std::string next = g + "::" + item;
                            if (visited.insert(next).second) {
                                q.push(next);
                            }
                        }
                    }
                }
            }
        }
        depth++;
    }
    return out;
}

bool LookupTypeByCanonicalPath(
    const std::string& canonical_path,
    ISymbolLookupView& view,
    SymbolRecord& out_sym) {
    auto cands = ExpandReexportCandidates(canonical_path, view);
    for (const auto& c : cands) {
        size_t cc = c.rfind("::");
        if (cc == std::string::npos) continue;
        std::string mod_p = c.substr(0, cc);
        std::string name = c.substr(cc + 2);
        auto syms = view.FindSymbolsByUsr(BuildTypeUsr(mod_p, name));
        if (!syms.empty()) {
            out_sym = syms.front();
            return true;
        }
    }
    return false;
}

bool LookupAnyItemByCanonicalPath(
    const std::string& canonical_path,
    ISymbolLookupView& view,
    SymbolRecord& out_sym) {
    auto cands = ExpandReexportCandidates(canonical_path, view);
    for (const auto& c : cands) {
        size_t cc = c.rfind("::");
        if (cc != std::string::npos) {
            std::string mod_p = c.substr(0, cc);
            std::string name = c.substr(cc + 2);
            for (const std::string& usr : {
                     BuildTypeUsr(mod_p, name),
                     BuildFnUsr(mod_p, name),
                     BuildConstUsr(mod_p, name),
                     BuildMacroUsr(mod_p, name),
                     BuildModUsr(c)}) {
                auto syms = view.FindSymbolsByUsr(usr);
                if (!syms.empty()) {
                    out_sym = syms.front();
                    return true;
                }
            }
            // Could also be Enum::Variant or Type::AssocMethod or Trait::Method
            std::string parent_type_usr = BuildTypeUsr("", mod_p);
            // Actually mod_p is "<mod>::<Type>", split once more:
            size_t cc2 = mod_p.rfind("::");
            if (cc2 != std::string::npos) {
                std::string owner_mod = mod_p.substr(0, cc2);
                std::string owner_type = mod_p.substr(cc2 + 2);
                std::string tusr = BuildTypeUsr(owner_mod, owner_type);
                for (const std::string& usr : {
                         BuildFieldUsr(tusr, name),
                         BuildMethodUsr(tusr, name),
                         BuildTraitMethodUsr(tusr, name),
                         BuildConstUsr(tusr, name),
                         BuildTypeUsr(tusr, name)}) {
                    auto syms = view.FindSymbolsByUsr(usr);
                    if (!syms.empty()) {
                        out_sym = syms.front();
                        return true;
                    }
                }
                auto impl_syms = view.FindSymbolsByUsrPrefix("rs::impl_method::" + tusr + "::");
                for (const auto& s : impl_syms) {
                    if (s.name == name) {
                        out_sym = s;
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

bool LookupModuleFileByCanonicalPath(
    const std::string& canonical_path,
    ISymbolLookupView& view,
    std::string& out_rel_path) {
    auto cands = ExpandReexportCandidates(canonical_path, view);
    for (const auto& c : cands) {
        std::string rel = view.GetMetaValue("rs_mod::" + c);
        if (!rel.empty()) {
            out_rel_path = rel;
            return true;
        }
    }
    return false;
}

// ============================================================================
// RustType & Scoped Type Tracking
// ============================================================================

struct RustType {
    enum class Kind {
        UNKNOWN = 0,
        PRIMITIVE,
        PROJECT_TYPE,      // struct / enum / trait / type alias defined in project
        TRAIT_OBJ_OR_IMPL, // &dyn Trait, &impl Trait, T: Trait
        EXTERNAL_CRATE
    };
    Kind kind = Kind::UNKNOWN;
    std::string usr_or_name;
    bool is_trait = false;
    std::string elem_hint_raw; // e.g. for Vec<Sprite> / Option<Sprite> / Result<Sprite, E>
};

struct RustLocalVar {
    std::string name;
    RustType type;
    uint32_t decl_line = 1;
    uint32_t decl_start_col = 0;
    uint32_t decl_end_col = 0;
    bool is_param = false;
};

struct RustFileContext {
    std::string rel_path;
    const std::string& src;
    LineIndexTable lit;
    ISymbolLookupView& view;
    RustCrateModuleInfo mod_info;
};

enum class RustCursorOutcome {
    NONE = 0,
    DECL_SELF,
    RESOLVED_SYMBOL,
    RESOLVED_MODULE_FILE,
    RESOLVED_LOCAL_VAR,
    EXTERNAL_CRATE,
    PROC_MACRO_OR_DERIVE,
    NOT_A_SYMBOL
};

struct RustCursorResult {
    RustCursorOutcome outcome = RustCursorOutcome::NONE;
    std::string symbol_name;
    std::string target_usr;
    std::string target_mod_rel_path;
    SymbolKind target_kind = SymbolKind::FUNCTION;
    uint32_t decl_line = 1;
    RustLocalVar local_target;
    std::vector<SemanticLocation> local_refs;
};

bool IsNonSymbolRustLeaf(TSNode leaf, const std::string& src) {
    if (ts_node_is_null(leaf)) return true;
    const char* t = ts_node_type(leaf);
    if (!t) return true;

    // Walk up ancestors to check if inside a comment or string literal
    TSNode cur = leaf;
    while (!ts_node_is_null(cur)) {
        const char* ct = ts_node_type(cur);
        if (ct && (std::strcmp(ct, "line_comment") == 0 ||
                   std::strcmp(ct, "block_comment") == 0 ||
                   std::strcmp(ct, "doc_comment") == 0 ||
                   std::strcmp(ct, "string_literal") == 0 ||
                   std::strcmp(ct, "raw_string_literal") == 0 ||
                   std::strcmp(ct, "char_literal") == 0)) {
            return true;
        }
        cur = ts_node_parent(cur);
    }

    if (std::strcmp(t, "integer_literal") == 0 ||
        std::strcmp(t, "float_literal") == 0 ||
        std::strcmp(t, "boolean_literal") == 0 ||
        std::strcmp(t, "primitive_type") == 0 ||
        std::strcmp(t, "mutable_specifier") == 0 ||
        std::strcmp(t, "crate") == 0 ||
        std::strcmp(t, "super") == 0 ||
        std::strcmp(t, "self") == 0 ||
        std::strcmp(t, "lifetime") == 0 ||
        std::strcmp(t, "shebang") == 0 ||
        std::strcmp(t, "metavariable") == 0) {
        return true;
    }

    if (!ts_node_is_named(leaf)) return true;

    std::string txt = NodeText(leaf, src);
    if (RustKeywords().count(txt) > 0 || RustPrimitiveTypes().count(txt) > 0) {
        return true;
    }

    return !(std::strcmp(t, "identifier") == 0 ||
             std::strcmp(t, "type_identifier") == 0 ||
             std::strcmp(t, "field_identifier") == 0);
}

TSNode FindLeafAtByte(TSNode root, uint32_t byte_pos) {
    TSNode cur = root;
    while (!ts_node_is_null(cur)) {
        uint32_t cnt = ts_node_child_count(cur);
        TSNode next{};
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(cur, i);
            uint32_t s = ts_node_start_byte(ch);
            uint32_t e = ts_node_end_byte(ch);
            if (s <= byte_pos && byte_pos < e) {
                next = ch;
                break;
            }
        }
        if (ts_node_is_null(next)) break;
        cur = next;
    }
    return cur;
}

std::string ExtractFirstGenericInner(const std::string& raw) {
    size_t lt = raw.find('<');
    if (lt == std::string::npos) return "";
    int depth = 1;
    size_t i = lt + 1;
    size_t comma_pos = std::string::npos;
    while (i < raw.size() && depth > 0) {
        if (raw[i] == '<') depth++;
        else if (raw[i] == '>') {
            depth--;
            if (depth == 0) break;
        } else if (raw[i] == ',' && depth == 1 && comma_pos == std::string::npos) {
            comma_pos = i;
        }
        i++;
    }
    size_t end = (comma_pos != std::string::npos) ? comma_pos : i;
    if (end <= lt + 1) return "";
    return Trim(raw.substr(lt + 1, end - lt - 1));
}

RustType ResolveRustTypeString(
    const std::string& raw_type,
    const RustModuleScope& scope,
    const RustType& self_type,
    const std::unordered_map<std::string, RustType>& generic_bounds,
    ISymbolLookupView& view) {
    std::string raw = Trim(raw_type);
    if (raw.empty()) return {};

    // Unwrap references & pointers & dyn/impl
    bool is_dyn_or_impl = false;
    {
        std::string s = raw;
        while (!s.empty()) {
            if (s[0] == '&') {
                s = Trim(s.substr(1));
                if (!s.empty() && s[0] == '\'') {
                    size_t sp = s.find_first_of(" \t\r\n");
                    s = (sp == std::string::npos) ? "" : Trim(s.substr(sp));
                }
                if (s.rfind("mut ", 0) == 0 || s.rfind("mut\t", 0) == 0) s = Trim(s.substr(3));
                continue;
            }
            if (s.rfind("*const ", 0) == 0) { s = Trim(s.substr(6)); continue; }
            if (s.rfind("*mut ", 0) == 0) { s = Trim(s.substr(4)); continue; }
            if (s.rfind("dyn ", 0) == 0 || s.rfind("dyn\t", 0) == 0) {
                is_dyn_or_impl = true;
                s = Trim(s.substr(3));
                continue;
            }
            if (s.rfind("impl ", 0) == 0 || s.rfind("impl\t", 0) == 0) {
                is_dyn_or_impl = true;
                s = Trim(s.substr(4));
                continue;
            }
            break;
        }
        raw = s;
    }

    if (raw == "Self") {
        return self_type;
    }

    std::string clean = CleanRustTypePath(raw);
    if (clean.empty()) return {};

    // Smart pointers & containers: Box<T>, Arc<T>, Rc<T>, Option<T>, Result<T, E>, Vec<T>
    std::string short_outer = LastPathSegment(clean);
    if (short_outer == "Box" || short_outer == "Arc" || short_outer == "Rc" ||
        short_outer == "Pin" || short_outer == "Mutex" || short_outer == "RwLock") {
        std::string inner = ExtractFirstGenericInner(raw);
        if (!inner.empty()) {
            RustType inner_t = ResolveRustTypeString(inner, scope, self_type, generic_bounds, view);
            if (inner_t.kind == RustType::Kind::PROJECT_TYPE ||
                inner_t.kind == RustType::Kind::TRAIT_OBJ_OR_IMPL) {
                return inner_t;
            }
        }
        return {RustType::Kind::EXTERNAL_CRATE, clean, false, ""};
    }

    if (short_outer == "Option" || short_outer == "Result" || short_outer == "Vec") {
        std::string inner = ExtractFirstGenericInner(raw);
        return {RustType::Kind::EXTERNAL_CRATE, clean, false, inner};
    }

    if (RustPrimitiveTypes().count(clean) > 0) {
        return {RustType::Kind::PRIMITIVE, clean, false, ""};
    }

    // Generic type parameter bound (e.g. T: Renderable)
    if (clean.find("::") == std::string::npos) {
        auto git = generic_bounds.find(clean);
        if (git != generic_bounds.end()) {
            return git->second;
        }
    }

    // Resolve via path or imports
    auto resolve_canonical = [&](const std::string& cpath) -> RustType {
        SymbolRecord sym;
        if (LookupTypeByCanonicalPath(cpath, view, sym)) {
            if (sym.kind == SymbolKind::TYPE_ALIAS) {
                std::string target_raw = view.GetMetaValue("rs_alias_target::" + sym.usr_key);
                if (!target_raw.empty() && CleanRustTypePath(target_raw) != clean) {
                    // Preserve alias usr if target isn't resolved or resolve target
                    std::string owner_mod = view.GetMetaValue("rs_type_mod::" + sym.usr_key);
                    RustModuleScope alias_scope;
                    alias_scope.mod_path = owner_mod;
                    alias_scope.crate_prefix = scope.crate_prefix;
                    std::string blob = view.GetMetaValue("rs_mod_uses::" + owner_mod);
                    if (!blob.empty()) DeserializeModuleUses(blob, alias_scope);
                    RustType aliased = ResolveRustTypeString(target_raw, alias_scope, {}, {}, view);
                    if (aliased.kind == RustType::Kind::PROJECT_TYPE ||
                        aliased.kind == RustType::Kind::TRAIT_OBJ_OR_IMPL) {
                        return aliased;
                    }
                }
            }
            if (is_dyn_or_impl || sym.kind == SymbolKind::TRAIT) {
                return {is_dyn_or_impl ? RustType::Kind::TRAIT_OBJ_OR_IMPL : RustType::Kind::PROJECT_TYPE,
                        sym.usr_key,
                        sym.kind == SymbolKind::TRAIT,
                        ""};
            }
            return {RustType::Kind::PROJECT_TYPE, sym.usr_key, false, ""};
        }
        return {};
    };

    if (clean.find("::") != std::string::npos) {
        ResolvedPathTarget rpt = ResolveRawRustPath(clean, scope, &view);
        if (rpt.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) {
            return {RustType::Kind::EXTERNAL_CRATE, rpt.canonical_path, false, ""};
        }
        RustType rt = resolve_canonical(rpt.canonical_path);
        if (rt.kind != RustType::Kind::UNKNOWN) return rt;
        return {};
    }

    // Single identifier: check explicit `use` bindings
    auto bit = scope.bindings.find(clean);
    if (bit != scope.bindings.end()) {
        if (bit->second.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) {
            return {RustType::Kind::EXTERNAL_CRATE, bit->second.canonical_path, false, ""};
        }
        RustType rt = resolve_canonical(bit->second.canonical_path);
        if (rt.kind != RustType::Kind::UNKNOWN) return rt;
    }

    // Check current module
    {
        RustType rt = resolve_canonical(scope.mod_path + "::" + clean);
        if (rt.kind != RustType::Kind::UNKNOWN) return rt;
    }

    // Check wildcard `use foo::*;`
    for (const auto& w : scope.wildcards) {
        if (w.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) continue;
        RustType rt = resolve_canonical(w.canonical_path + "::" + clean);
        if (rt.kind != RustType::Kind::UNKNOWN) return rt;
    }

    // Prelude or external wildcard
    if (RustPreludeSymbols().count(clean) > 0) {
        return {RustType::Kind::EXTERNAL_CRATE, clean, false, ""};
    }
    for (const auto& w : scope.wildcards) {
        if (w.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) {
            return {RustType::Kind::EXTERNAL_CRATE, w.canonical_path + "::" + clean, false, ""};
        }
    }
    return {};
}

// Resolves a stored return type / field type in the context of its declaring type or module.
RustType ResolveStoredType(
    const std::string& raw_type,
    const std::string& owner_mod,
    const std::string& crate_prefix,
    const RustType& self_type,
    ISymbolLookupView& view) {
    if (raw_type.empty()) return {};
    RustModuleScope owner_scope;
    owner_scope.mod_path = owner_mod;
    owner_scope.crate_prefix = crate_prefix;
    std::string blob = view.GetMetaValue("rs_mod_uses::" + owner_mod);
    if (!blob.empty()) {
        DeserializeModuleUses(blob, owner_scope);
    }
    std::unordered_map<std::string, RustType> empty_bounds;
    return ResolveRustTypeString(raw_type, owner_scope, self_type, empty_bounds, view);
}

std::vector<std::string> ExtractTypeDerives(const std::string& type_usr, ISymbolLookupView& view) {
    std::string blob = view.GetMetaValue("rs_derive::" + type_usr);
    return SplitCsv(blob);
}

bool FindMethodOnRustType(
    const RustType& recv_type,
    const std::string& method_name,
    ISymbolLookupView& view,
    SymbolRecord& out_sym,
    bool& out_is_derived_proc_macro,
    bool& out_is_external) {
    out_is_derived_proc_macro = false;
    out_is_external = false;

    if (recv_type.kind == RustType::Kind::EXTERNAL_CRATE ||
        recv_type.kind == RustType::Kind::PRIMITIVE) {
        out_is_external = true;
        return false;
    }

    if (recv_type.kind == RustType::Kind::TRAIT_OBJ_OR_IMPL ||
        (recv_type.kind == RustType::Kind::PROJECT_TYPE && recv_type.is_trait)) {
        auto syms = view.FindSymbolsByUsr(BuildTraitMethodUsr(recv_type.usr_or_name, method_name));
        if (!syms.empty()) {
            out_sym = syms.front();
            return true;
        }
        return false;
    }

    if (recv_type.kind != RustType::Kind::PROJECT_TYPE || recv_type.usr_or_name.empty()) {
        return false;
    }

    const std::string& type_usr = recv_type.usr_or_name;
    // 1. Inherent impl method
    {
        auto syms = view.FindSymbolsByUsr(BuildMethodUsr(type_usr, method_name));
        if (!syms.empty()) {
            out_sym = syms.front();
            return true;
        }
    }

    // 2. Trait impl method directly on this type_usr
    {
        auto impls = view.FindSymbolsByUsrPrefix("rs::impl_method::" + type_usr + "::");
        for (const auto& s : impls) {
            if (s.name == method_name) {
                out_sym = s;
                return true;
            }
        }
    }

    // 3. Trait impl method via IMPLEMENTS relation (handles `impl` in another file via `pub use`)
    {
        auto rels = view.FindRelationsBySub(type_usr);
        for (const auto& r : rels) {
            if (r.relation_kind != RelationKind::IMPLEMENTS) continue;
            std::string trait_m_usr = BuildTraitMethodUsr(r.super_usr_key, method_name);
            auto m_rels = view.FindRelationsBySuper(trait_m_usr, static_cast<int>(RelationKind::OVERRIDES_METHOD));
            std::string type_short = LastPathSegment(type_usr);
            for (const auto& mr : m_rels) {
                auto cands = view.FindSymbolsByUsr(mr.sub_usr_key);
                for (const auto& c : cands) {
                    if (c.container_name == type_short) {
                        out_sym = c;
                        return true;
                    }
                }
            }
        }
    }

    // 4. Fallback for inherent method if `impl` was in a file using `pub use` re-export
    {
        std::string type_short = LastPathSegment(type_usr);
        auto cands = view.FindSymbolsByName(method_name);
        for (const auto& c : cands) {
            if (c.kind == SymbolKind::METHOD && c.container_name == type_short &&
                c.usr_key.rfind("rs::method::", 0) == 0) {
                out_sym = c;
                return true;
            }
        }
    }

    // 5. Check #[derive(...)] proc-macro generated methods (e.g. .clone(), .serialize(), .fmt())
    auto derives = ExtractTypeDerives(type_usr, view);
    if (!derives.empty() && IsMethodFromDerive(derives, method_name)) {
        out_is_derived_proc_macro = true;
        return false;
    }

    return false;
}

bool FindFieldOnRustType(
    const RustType& recv_type,
    const std::string& field_name,
    ISymbolLookupView& view,
    SymbolRecord& out_sym) {
    if (recv_type.kind != RustType::Kind::PROJECT_TYPE || recv_type.usr_or_name.empty()) {
        return false;
    }
    auto syms = view.FindSymbolsByUsr(BuildFieldUsr(recv_type.usr_or_name, field_name));
    if (!syms.empty()) {
        out_sym = syms.front();
        return true;
    }
    return false;
}

// ============================================================================
// Phase B & Cursor Analyzer
// ============================================================================

class RustBodyAnalyzer {
public:
    RustBodyAnalyzer(
        int64_t file_id,
        const RustFileContext& ctx,
        bool collect_refs,
        uint32_t query_byte = UINT32_MAX)
        : file_id_(file_id), ctx_(ctx), collect_refs_(collect_refs), query_byte_(query_byte) {}

    std::vector<ReferenceRecord> refs;
    std::vector<TypeRelationRecord> stage_b_rels;
    RustCursorResult cursor_res;

    void Analyze(TSNode root) {
        auto my_syms = ctx_.view.FindSymbolsInFile(file_id_);
        for (const auto& s : my_syms) {
            if (s.kind == SymbolKind::METHOD && s.usr_key.rfind("rs::impl_method::", 0) == 0) {
                my_impl_methods_by_pos_[MakePosKey(s.start_line, s.start_col, s.name)] = s.usr_key;
            }
        }

        RustModuleScope top_scope;
        top_scope.mod_path = ctx_.mod_info.file_mod_path;
        top_scope.crate_prefix = ctx_.mod_info.crate_prefix;
        WalkDeclarationList(root, top_scope, {});

        if (collect_refs_ && refs.size() > 1) {
            DeduplicateRefs();
        }
    }

private:
    int64_t file_id_;
    const RustFileContext& ctx_;
    bool collect_refs_;
    uint32_t query_byte_;

    std::vector<RustLocalVar> locals_;
    std::unordered_map<std::string, RustType> generic_bounds_;
    std::unordered_map<std::string, std::string> my_impl_methods_by_pos_;
    std::vector<std::pair<std::string, SemanticLocation>> recorded_local_refs_;

    static std::string MakePosKey(uint32_t line, uint32_t col, const std::string& name) {
        return std::to_string(line) + ":" + std::to_string(col) + ":" + name;
    }

    bool HitsCursor(TSNode n) const {
        if (query_byte_ == UINT32_MAX || ts_node_is_null(n)) return false;
        return ts_node_start_byte(n) <= query_byte_ && query_byte_ < ts_node_end_byte(n);
    }

    void EmitRef(TSNode n, const std::string& target_usr, RefKind rk) {
        if (!collect_refs_ || target_usr.empty() || ts_node_is_null(n)) return;
        uint32_t sl = 1, sc = 0, el = 1, ec = 0;
        FillNodeCoords(n, ctx_.src, ctx_.lit, sl, sc, el, ec);
        ReferenceRecord r;
        r.target_usr_key = target_usr;
        r.file_id = file_id_;
        r.line = sl;
        r.start_col = sc;
        r.end_col = ec;
        r.ref_kind = rk;
        r.line_snippet = ctx_.lit.GetLineSnippet(ctx_.src, sl);
        refs.push_back(std::move(r));
    }

    void RecordLocalOccurrence(const RustLocalVar& lv, TSNode n) {
        if (query_byte_ == UINT32_MAX || ts_node_is_null(n)) return;
        SemanticLocation loc;
        loc.rel_path = ctx_.rel_path;
        uint32_t sl = 1, sc = 0, el = 1, ec = 0;
        FillNodeCoords(n, ctx_.src, ctx_.lit, sl, sc, el, ec);
        loc.line = sl;
        loc.start_col = sc;
        loc.end_col = ec;
        loc.kind = SymbolKind::VARIABLE;
        loc.display_label = ctx_.lit.GetLineSnippet(ctx_.src, sl);
        std::string key = lv.name + "@" + std::to_string(lv.decl_line) + ":" + std::to_string(lv.decl_start_col);
        recorded_local_refs_.emplace_back(std::move(key), std::move(loc));
    }

    void DeduplicateRefs() {
        std::unordered_set<std::string> seen;
        std::vector<ReferenceRecord> unique;
        unique.reserve(refs.size());
        for (auto& r : refs) {
            std::string key = r.target_usr_key + "#" + std::to_string(r.line) + ":" +
                              std::to_string(r.start_col) + ":" + std::to_string(r.end_col);
            if (seen.insert(key).second) {
                unique.push_back(std::move(r));
            }
        }
        refs = std::move(unique);
    }

    void SetCursorDeclSelf(const std::string& name, const std::string& usr, SymbolKind kind, TSNode n) {
        cursor_res.outcome = RustCursorOutcome::DECL_SELF;
        cursor_res.symbol_name = name;
        cursor_res.target_usr = usr;
        cursor_res.target_kind = kind;
        cursor_res.decl_line = ts_node_start_point(n).row + 1;
    }

    void SetCursorResolvedSymbol(const std::string& name, const std::string& usr, SymbolKind kind) {
        cursor_res.outcome = RustCursorOutcome::RESOLVED_SYMBOL;
        cursor_res.symbol_name = name;
        cursor_res.target_usr = usr;
        cursor_res.target_kind = kind;
    }

    void SetCursorResolvedModule(const std::string& name, const std::string& mod_rel_path) {
        cursor_res.outcome = RustCursorOutcome::RESOLVED_MODULE_FILE;
        cursor_res.symbol_name = name;
        cursor_res.target_mod_rel_path = mod_rel_path;
        cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
    }

    void SetCursorExternal(const std::string& name, bool is_proc_macro = false) {
        cursor_res.outcome = is_proc_macro ? RustCursorOutcome::PROC_MACRO_OR_DERIVE
                                           : RustCursorOutcome::EXTERNAL_CRATE;
        cursor_res.symbol_name = name;
    }

    void SetCursorLocalVar(const RustLocalVar& lv) {
        cursor_res.outcome = RustCursorOutcome::RESOLVED_LOCAL_VAR;
        cursor_res.symbol_name = lv.name;
        cursor_res.local_target = lv;
    }

    const RustLocalVar* FindLocalVar(const std::string& name) const {
        for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
            if (it->name == name) return &(*it);
        }
        return nullptr;
    }

    // Resolves a scoped or simple path expression/use target into a SymbolRecord or module file.
    bool ResolvePathTarget(
        const std::string& raw_path,
        const RustModuleScope& scope,
        SymbolRecord& out_sym,
        std::string& out_mod_rel_path,
        bool& out_is_external) {
        out_is_external = false;
        out_mod_rel_path.clear();

        std::string clean = raw_path;
        if (clean.rfind("::", 0) == 0) clean = clean.substr(2);
        auto segs = SplitPathSegments(clean);
        if (segs.empty()) return false;

        // 1. Check if single segment is a local binding / current mod / wildcard
        if (segs.size() == 1) {
            const std::string& name = segs[0];
            auto bit = scope.bindings.find(name);
            if (bit != scope.bindings.end()) {
                if (bit->second.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) {
                    out_is_external = true;
                    return false;
                }
                if (LookupAnyItemByCanonicalPath(bit->second.canonical_path, ctx_.view, out_sym)) {
                    return true;
                }
                if (LookupModuleFileByCanonicalPath(bit->second.canonical_path, ctx_.view, out_mod_rel_path)) {
                    return true;
                }
            }
            if (LookupAnyItemByCanonicalPath(scope.mod_path + "::" + name, ctx_.view, out_sym)) {
                return true;
            }
            if (LookupModuleFileByCanonicalPath(scope.mod_path + "::" + name, ctx_.view, out_mod_rel_path)) {
                return true;
            }
            for (const auto& w : scope.wildcards) {
                if (w.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) continue;
                if (LookupAnyItemByCanonicalPath(w.canonical_path + "::" + name, ctx_.view, out_sym)) {
                    return true;
                }
            }
            // Check #[macro_export] macro at crate root
            std::string m_usr = ctx_.view.GetMetaValue("rs_macro_export::" + scope.crate_prefix + "::" + name);
            if (!m_usr.empty()) {
                auto msyms = ctx_.view.FindSymbolsByUsr(m_usr);
                if (!msyms.empty()) {
                    out_sym = msyms.front();
                    return true;
                }
            }
            if (RustPreludeSymbols().count(name) > 0) {
                out_is_external = true;
                return false;
            }
            for (const auto& w : scope.wildcards) {
                if (w.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) {
                    out_is_external = true;
                    return false;
                }
            }
            return false;
        }

        // 2. Multi-segment path: check if segs[0] is an imported Type/Trait/Mod
        ResolvedPathTarget rpt;
        auto bit = scope.bindings.find(segs[0]);
        if (bit != scope.bindings.end() &&
            segs[0] != "crate" && segs[0] != "self" && segs[0] != "super") {
            rpt.kind = bit->second.kind;
            auto base = SplitPathSegments(bit->second.canonical_path);
            base.insert(base.end(), segs.begin() + 1, segs.end());
            rpt.canonical_path = JoinPathSegments(base);
        } else {
            rpt = ResolveRawRustPath(clean, scope, &ctx_.view);
        }

        if (rpt.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) {
            out_is_external = true;
            return false;
        }

        if (LookupAnyItemByCanonicalPath(rpt.canonical_path, ctx_.view, out_sym)) {
            return true;
        }
        if (LookupModuleFileByCanonicalPath(rpt.canonical_path, ctx_.view, out_mod_rel_path)) {
            return true;
        }

        // Check Type::method / Enum::Variant where Type was in current mod or wildcard
        if (segs.size() == 2) {
            RustType owner_t = ResolveRustTypeString(segs[0], scope, {}, generic_bounds_, ctx_.view);
            if (owner_t.kind == RustType::Kind::EXTERNAL_CRATE) {
                out_is_external = true;
                return false;
            }
            if (owner_t.kind == RustType::Kind::PROJECT_TYPE) {
                if (FindFieldOnRustType(owner_t, segs[1], ctx_.view, out_sym)) return true;
                bool is_der = false, is_ext = false;
                if (FindMethodOnRustType(owner_t, segs[1], ctx_.view, out_sym, is_der, is_ext)) {
                    return true;
                }
                if (is_der || is_ext) {
                    out_is_external = true;
                    return false;
                }
            }
        }

        return false;
    }

    // Walks a type node in CST, emitting READ_OR_TYPE_REF / INHERIT_REF refs and handling cursor.
    RustType WalkTypeNode(
        TSNode type_node,
        const RustModuleScope& scope,
        const RustType& self_type,
        RefKind rk) {
        if (ts_node_is_null(type_node)) return {};
        const char* t = ts_node_type(type_node);
        if (!t) return {};

        if (std::strcmp(t, "reference_type") == 0 || std::strcmp(t, "pointer_type") == 0) {
            TSNode inner = ts_node_child_by_field_name(type_node, "type", 4);
            return WalkTypeNode(inner, scope, self_type, rk);
        }

        if (std::strcmp(t, "dynamic_type") == 0 || std::strcmp(t, "abstract_type") == 0) {
            TSNode tr = ts_node_child_by_field_name(type_node, "trait", 5);
            RustType rt = WalkTypeNode(tr, scope, self_type, rk);
            if (rt.kind == RustType::Kind::PROJECT_TYPE) {
                rt.kind = RustType::Kind::TRAIT_OBJ_OR_IMPL;
                rt.is_trait = true;
            }
            return rt;
        }

        if (std::strcmp(t, "generic_type") == 0 || std::strcmp(t, "generic_type_with_turbofish") == 0) {
            TSNode base = ts_node_child_by_field_name(type_node, "type", 4);
            TSNode targs = ts_node_child_by_field_name(type_node, "type_arguments", 14);
            WalkTypeNode(base, scope, self_type, rk);
            if (!ts_node_is_null(targs)) {
                uint32_t nc = ts_node_named_child_count(targs);
                for (uint32_t i = 0; i < nc; ++i) {
                    WalkTypeNode(ts_node_named_child(targs, i), scope, self_type, RefKind::READ_OR_TYPE_REF);
                }
            }
            return ResolveRustTypeString(NodeText(type_node, ctx_.src), scope, self_type, generic_bounds_, ctx_.view);
        }

        if (std::strcmp(t, "tuple_type") == 0 || std::strcmp(t, "bounded_type") == 0) {
            uint32_t nc = ts_node_named_child_count(type_node);
            RustType first_t;
            for (uint32_t i = 0; i < nc; ++i) {
                RustType sub = WalkTypeNode(ts_node_named_child(type_node, i), scope, self_type, rk);
                if (first_t.kind == RustType::Kind::UNKNOWN) first_t = sub;
            }
            return first_t;
        }

        if (std::strcmp(t, "array_type") == 0) {
            TSNode el = ts_node_child_by_field_name(type_node, "element", 7);
            WalkTypeNode(el, scope, self_type, rk);
            return {};
        }

        if (std::strcmp(t, "type_binding") == 0) {
            TSNode tn = ts_node_child_by_field_name(type_node, "type", 4);
            WalkTypeNode(tn, scope, self_type, RefKind::READ_OR_TYPE_REF);
            return {};
        }

        if (std::strcmp(t, "function_type") == 0) {
            TSNode params = ts_node_child_by_field_name(type_node, "parameters", 10);
            TSNode ret = ts_node_child_by_field_name(type_node, "return_type", 11);
            if (!ts_node_is_null(params)) {
                uint32_t nc = ts_node_named_child_count(params);
                for (uint32_t i = 0; i < nc; ++i) {
                    WalkTypeNode(ts_node_named_child(params, i), scope, self_type, RefKind::READ_OR_TYPE_REF);
                }
            }
            if (!ts_node_is_null(ret)) {
                WalkTypeNode(ret, scope, self_type, RefKind::READ_OR_TYPE_REF);
            }
            return {};
        }

        if (std::strcmp(t, "type_identifier") == 0 || std::strcmp(t, "scoped_type_identifier") == 0) {
            std::string raw = Trim(NodeText(type_node, ctx_.src));
            TSNode leaf = type_node;
            if (std::strcmp(t, "scoped_type_identifier") == 0) {
                TSNode n = ts_node_child_by_field_name(type_node, "name", 4);
                if (!ts_node_is_null(n)) leaf = n;
                // Also resolve prefix module if cursor hits prefix segment
                TSNode p = ts_node_child_by_field_name(type_node, "path", 4);
                if (!ts_node_is_null(p) && HitsCursor(p)) {
                    WalkScopedPrefixCursor(p, scope);
                }
            }

            if (raw == "Self") {
                if (self_type.kind == RustType::Kind::PROJECT_TYPE ||
                    self_type.kind == RustType::Kind::TRAIT_OBJ_OR_IMPL) {
                    EmitRef(leaf, self_type.usr_or_name, rk);
                    if (HitsCursor(leaf)) {
                        SetCursorResolvedSymbol(
                            "Self", self_type.usr_or_name,
                            self_type.is_trait ? SymbolKind::TRAIT : SymbolKind::STRUCT);
                    }
                }
                return self_type;
            }

            RustType rt = ResolveRustTypeString(raw, scope, self_type, generic_bounds_, ctx_.view);
            if (rt.kind == RustType::Kind::PROJECT_TYPE || rt.kind == RustType::Kind::TRAIT_OBJ_OR_IMPL) {
                EmitRef(leaf, rt.usr_or_name, rk);
                if (HitsCursor(leaf)) {
                    SymbolKind sk = rt.is_trait ? SymbolKind::TRAIT : SymbolKind::STRUCT;
                    auto syms = ctx_.view.FindSymbolsByUsr(rt.usr_or_name);
                    if (!syms.empty()) sk = syms.front().kind;
                    SetCursorResolvedSymbol(LastPathSegment(raw), rt.usr_or_name, sk);
                }
            } else if (rt.kind == RustType::Kind::EXTERNAL_CRATE) {
                if (HitsCursor(leaf)) {
                    SetCursorExternal(LastPathSegment(raw), false);
                }
            }
            return rt;
        }

        return {};
    }

    void WalkScopedPrefixCursor(TSNode prefix_node, const RustModuleScope& scope) {
        if (ts_node_is_null(prefix_node) || !HitsCursor(prefix_node)) return;
        if (IsNodeType(prefix_node, "scoped_identifier")) {
            TSNode sub_p = ts_node_child_by_field_name(prefix_node, "path", 4);
            TSNode sub_n = ts_node_child_by_field_name(prefix_node, "name", 4);
            if (!ts_node_is_null(sub_p) && HitsCursor(sub_p)) {
                WalkScopedPrefixCursor(sub_p, scope);
                return;
            }
            if (!ts_node_is_null(sub_n) && HitsCursor(sub_n)) {
                SymbolRecord sym;
                std::string mod_rel;
                bool is_ext = false;
                if (ResolvePathTarget(NodeText(prefix_node, ctx_.src), scope, sym, mod_rel, is_ext)) {
                    if (!mod_rel.empty()) {
                        SetCursorResolvedModule(NodeText(sub_n, ctx_.src), mod_rel);
                    } else {
                        SetCursorResolvedSymbol(sym.name, sym.usr_key, sym.kind);
                    }
                } else if (is_ext) {
                    SetCursorExternal(NodeText(sub_n, ctx_.src), false);
                }
            }
            return;
        }
        if (IsNodeType(prefix_node, "identifier")) {
            SymbolRecord sym;
            std::string mod_rel;
            bool is_ext = false;
            std::string nm = NodeText(prefix_node, ctx_.src);
            if (ResolvePathTarget(nm, scope, sym, mod_rel, is_ext)) {
                if (!mod_rel.empty()) {
                    SetCursorResolvedModule(nm, mod_rel);
                } else {
                    SetCursorResolvedSymbol(sym.name, sym.usr_key, sym.kind);
                }
            } else if (is_ext) {
                SetCursorExternal(nm, false);
            }
        }
    }

    RustType EvaluateExprType(
        TSNode expr,
        const RustModuleScope& scope,
        const RustType& self_type) {
        if (ts_node_is_null(expr)) return {};
        const char* t = ts_node_type(expr);
        if (!t) return {};

        if (std::strcmp(t, "parenthesized_expression") == 0 ||
            std::strcmp(t, "reference_expression") == 0 ||
            std::strcmp(t, "try_expression") == 0 ||
            std::strcmp(t, "await_expression") == 0 ||
            std::strcmp(t, "unary_expression") == 0) {
            uint32_t nc = ts_node_named_child_count(expr);
            if (nc > 0) {
                RustType inner = EvaluateExprType(ts_node_named_child(expr, nc - 1), scope, self_type);
                if (std::strcmp(t, "try_expression") == 0 && !inner.elem_hint_raw.empty()) {
                    return ResolveRustTypeString(
                        inner.elem_hint_raw, scope, self_type, generic_bounds_, ctx_.view);
                }
                return inner;
            }
            return {};
        }

        if (std::strcmp(t, "self") == 0) {
            return self_type;
        }

        if (std::strcmp(t, "integer_literal") == 0) return {RustType::Kind::PRIMITIVE, "i32", false, ""};
        if (std::strcmp(t, "float_literal") == 0) return {RustType::Kind::PRIMITIVE, "f64", false, ""};
        if (std::strcmp(t, "boolean_literal") == 0) return {RustType::Kind::PRIMITIVE, "bool", false, ""};
        if (std::strcmp(t, "char_literal") == 0) return {RustType::Kind::PRIMITIVE, "char", false, ""};
        if (std::strcmp(t, "string_literal") == 0 || std::strcmp(t, "raw_string_literal") == 0) {
            return {RustType::Kind::PRIMITIVE, "str", false, ""};
        }

        if (std::strcmp(t, "type_cast_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(expr, "type", 4);
            return ResolveRustTypeString(NodeText(tn, ctx_.src), scope, self_type, generic_bounds_, ctx_.view);
        }

        if (std::strcmp(t, "struct_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(expr, "name", 4);
            return ResolveRustTypeString(NodeText(tn, ctx_.src), scope, self_type, generic_bounds_, ctx_.view);
        }

        if (std::strcmp(t, "index_expression") == 0) {
            if (ts_node_named_child_count(expr) > 0) {
                RustType base = EvaluateExprType(ts_node_named_child(expr, 0), scope, self_type);
                if (!base.elem_hint_raw.empty()) {
                    return ResolveRustTypeString(
                        base.elem_hint_raw, scope, self_type, generic_bounds_, ctx_.view);
                }
            }
            return {};
        }

        if (std::strcmp(t, "identifier") == 0) {
            std::string name = NodeText(expr, ctx_.src);
            if (const RustLocalVar* lv = FindLocalVar(name)) {
                return lv->type;
            }
            SymbolRecord sym;
            std::string mod_rel;
            bool is_ext = false;
            if (ResolvePathTarget(name, scope, sym, mod_rel, is_ext)) {
                if (sym.kind == SymbolKind::CONSTANT) {
                    std::string rtype = ctx_.view.GetMetaValue("rs_type::" + sym.usr_key);
                    return ResolveStoredType(rtype, sym.container_name, scope.crate_prefix, self_type, ctx_.view);
                }
            } else if (is_ext) {
                return {RustType::Kind::EXTERNAL_CRATE, name, false, ""};
            }
            return {};
        }

        if (std::strcmp(t, "scoped_identifier") == 0) {
            SymbolRecord sym;
            std::string mod_rel;
            bool is_ext = false;
            std::string raw = Trim(NodeText(expr, ctx_.src));
            if (ResolvePathTarget(raw, scope, sym, mod_rel, is_ext)) {
                if (sym.kind == SymbolKind::ENUM_MEMBER) {
                    // `rs::field::<enum_usr>::<Variant>`
                    size_t p1 = sym.usr_key.find("rs::field::");
                    size_t last = sym.usr_key.rfind("::");
                    if (p1 == 0 && last != std::string::npos && last > 11) {
                        return {RustType::Kind::PROJECT_TYPE, sym.usr_key.substr(11, last - 11), false, ""};
                    }
                }
                if (sym.kind == SymbolKind::CONSTANT) {
                    std::string rtype = ctx_.view.GetMetaValue("rs_type::" + sym.usr_key);
                    return ResolveStoredType(rtype, sym.container_name, scope.crate_prefix, self_type, ctx_.view);
                }
            } else if (is_ext) {
                return {RustType::Kind::EXTERNAL_CRATE, raw, false, ""};
            }
            return {};
        }

        if (std::strcmp(t, "field_expression") == 0) {
            TSNode val = ts_node_child_by_field_name(expr, "value", 5);
            TSNode fld = ts_node_child_by_field_name(expr, "field", 5);
            RustType rt = EvaluateExprType(val, scope, self_type);
            if (rt.kind == RustType::Kind::PROJECT_TYPE) {
                SymbolRecord fsym;
                if (FindFieldOnRustType(rt, NodeText(fld, ctx_.src), ctx_.view, fsym)) {
                    std::string raw_ft = ctx_.view.GetMetaValue("rs_type::" + fsym.usr_key);
                    std::string owner_mod = ctx_.view.GetMetaValue("rs_type_mod::" + rt.usr_or_name);
                    if (owner_mod.empty()) owner_mod = scope.mod_path;
                    return ResolveStoredType(raw_ft, owner_mod, scope.crate_prefix, rt, ctx_.view);
                }
            }
            return {};
        }

        if (std::strcmp(t, "call_expression") == 0) {
            TSNode fn_node = ts_node_child_by_field_name(expr, "function", 8);
            if (IsNodeType(fn_node, "generic_function")) {
                fn_node = ts_node_child_by_field_name(fn_node, "function", 8);
            }
            if (IsNodeType(fn_node, "field_expression")) {
                TSNode val = ts_node_child_by_field_name(fn_node, "value", 5);
                TSNode fld = ts_node_child_by_field_name(fn_node, "field", 5);
                std::string mname = NodeText(fld, ctx_.src);
                RustType recv_t = EvaluateExprType(val, scope, self_type);
                if (mname == "clone" && recv_t.kind == RustType::Kind::PROJECT_TYPE) {
                    return recv_t;
                }
                SymbolRecord msym;
                bool is_der = false, is_ext = false;
                if (FindMethodOnRustType(recv_t, mname, ctx_.view, msym, is_der, is_ext)) {
                    std::string raw_ret = ctx_.view.GetMetaValue("rs_ret::" + msym.usr_key);
                    std::string owner_mod = ctx_.view.GetMetaValue("rs_type_mod::" + recv_t.usr_or_name);
                    if (owner_mod.empty()) owner_mod = scope.mod_path;
                    return ResolveStoredType(raw_ret, owner_mod, scope.crate_prefix, recv_t, ctx_.view);
                }
                return {};
            }
            if (IsNodeType(fn_node, "scoped_identifier") || IsNodeType(fn_node, "identifier")) {
                std::string raw = Trim(NodeText(fn_node, ctx_.src));
                SymbolRecord fsym;
                std::string mod_rel;
                bool is_ext = false;
                if (ResolvePathTarget(raw, scope, fsym, mod_rel, is_ext)) {
                    if (fsym.kind == SymbolKind::ENUM_MEMBER) {
                        size_t last = fsym.usr_key.rfind("::");
                        if (fsym.usr_key.rfind("rs::field::", 0) == 0 && last != std::string::npos && last > 11) {
                            return {RustType::Kind::PROJECT_TYPE, fsym.usr_key.substr(11, last - 11), false, ""};
                        }
                    }
                    std::string raw_ret = ctx_.view.GetMetaValue("rs_ret::" + fsym.usr_key);
                    RustType owner_self = self_type;
                    std::string owner_mod = scope.mod_path;
                    if (IsNodeType(fn_node, "scoped_identifier")) {
                        TSNode p = ts_node_child_by_field_name(fn_node, "path", 4);
                        std::string ptxt = CleanRustTypePath(NodeText(p, ctx_.src));
                        RustType pt = ResolveRustTypeString(ptxt, scope, self_type, generic_bounds_, ctx_.view);
                        if (pt.kind == RustType::Kind::PROJECT_TYPE) {
                            owner_self = pt;
                            std::string m = ctx_.view.GetMetaValue("rs_type_mod::" + pt.usr_or_name);
                            if (!m.empty()) owner_mod = m;
                        }
                    }
                    return ResolveStoredType(raw_ret, owner_mod, scope.crate_prefix, owner_self, ctx_.view);
                }
            }
            return {};
        }

        if (std::strcmp(t, "block") == 0) {
            uint32_t nc = ts_node_named_child_count(expr);
            if (nc > 0) {
                TSNode last = ts_node_named_child(expr, nc - 1);
                if (!IsNodeType(last, "expression_statement") && !IsNodeType(last, "let_declaration")) {
                    return EvaluateExprType(last, scope, self_type);
                }
            }
            return {};
        }

        return {};
    }

    void BindPatternVars(
        TSNode pattern,
        const RustType& pat_type,
        bool is_param,
        const RustModuleScope& scope,
        const RustType& self_type) {
        if (ts_node_is_null(pattern)) return;
        const char* t = ts_node_type(pattern);
        if (!t) return;

        if (std::strcmp(t, "identifier") == 0) {
            std::string name = NodeText(pattern, ctx_.src);
            if (name.empty() || name == "_") return;
            RustLocalVar lv;
            lv.name = name;
            lv.type = pat_type;
            lv.is_param = is_param;
            uint32_t el = 1, ec = 0;
            FillNodeCoords(pattern, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, ec);
            lv.decl_end_col = ec;
            locals_.push_back(lv);
            if (HitsCursor(pattern)) {
                cursor_res.outcome = RustCursorOutcome::DECL_SELF;
                cursor_res.symbol_name = name;
                cursor_res.target_kind = SymbolKind::VARIABLE;
                cursor_res.local_target = lv;
            }
            return;
        }

        if (std::strcmp(t, "mut_pattern") == 0 || std::strcmp(t, "ref_pattern") == 0 ||
            std::strcmp(t, "reference_pattern") == 0) {
            uint32_t nc = ts_node_named_child_count(pattern);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode ch = ts_node_named_child(pattern, i);
                if (!IsNodeType(ch, "mutable_specifier")) {
                    BindPatternVars(ch, pat_type, is_param, scope, self_type);
                }
            }
            return;
        }

        if (std::strcmp(t, "captured_pattern") == 0) {
            uint32_t nc = ts_node_named_child_count(pattern);
            if (nc >= 1) BindPatternVars(ts_node_named_child(pattern, 0), pat_type, is_param, scope, self_type);
            if (nc >= 2) BindPatternVars(ts_node_named_child(pattern, 1), pat_type, is_param, scope, self_type);
            return;
        }

        if (std::strcmp(t, "tuple_pattern") == 0 || std::strcmp(t, "slice_pattern") == 0 ||
            std::strcmp(t, "or_pattern") == 0) {
            uint32_t nc = ts_node_named_child_count(pattern);
            for (uint32_t i = 0; i < nc; ++i) {
                BindPatternVars(ts_node_named_child(pattern, i), {}, is_param, scope, self_type);
            }
            return;
        }

        if (std::strcmp(t, "tuple_struct_pattern") == 0) {
            TSNode tp = ts_node_child_by_field_name(pattern, "type", 4);
            WalkExpression(tp, scope, self_type);
            RustType inner_t;
            std::string tp_txt = Trim(NodeText(tp, ctx_.src));
            if ((tp_txt == "Some" || tp_txt == "Ok") && !pat_type.elem_hint_raw.empty()) {
                inner_t = ResolveRustTypeString(
                    pat_type.elem_hint_raw, scope, self_type, generic_bounds_, ctx_.view);
            }
            uint32_t nc = ts_node_named_child_count(pattern);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode ch = ts_node_named_child(pattern, i);
                if (ts_node_start_byte(ch) == ts_node_start_byte(tp)) continue;
                BindPatternVars(ch, inner_t, is_param, scope, self_type);
            }
            return;
        }

        if (std::strcmp(t, "struct_pattern") == 0) {
            TSNode tp = ts_node_child_by_field_name(pattern, "type", 4);
            RustType st = WalkTypeNode(tp, scope, self_type, RefKind::READ_OR_TYPE_REF);
            uint32_t nc = ts_node_named_child_count(pattern);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode fp = ts_node_named_child(pattern, i);
                if (!IsNodeType(fp, "field_pattern")) continue;
                TSNode fn = ts_node_child_by_field_name(fp, "name", 4);
                TSNode sub_pat = ts_node_child_by_field_name(fp, "pattern", 7);
                RustType ft;
                if (!ts_node_is_null(fn) && st.kind == RustType::Kind::PROJECT_TYPE) {
                    SymbolRecord fsym;
                    if (FindFieldOnRustType(st, NodeText(fn, ctx_.src), ctx_.view, fsym)) {
                        EmitRef(fn, fsym.usr_key, RefKind::READ_OR_TYPE_REF);
                        std::string raw_ft = ctx_.view.GetMetaValue("rs_type::" + fsym.usr_key);
                        std::string omod = ctx_.view.GetMetaValue("rs_type_mod::" + st.usr_or_name);
                        if (omod.empty()) omod = scope.mod_path;
                        ft = ResolveStoredType(raw_ft, omod, scope.crate_prefix, st, ctx_.view);
                        if (HitsCursor(fn) && ts_node_is_null(sub_pat)) {
                            // Shorthand `Sprite { x }` -> navigate to field definition
                            SetCursorResolvedSymbol(fsym.name, fsym.usr_key, SymbolKind::FIELD);
                        }
                    }
                }
                if (!ts_node_is_null(sub_pat)) {
                    BindPatternVars(sub_pat, ft, is_param, scope, self_type);
                } else if (!ts_node_is_null(fn)) {
                    BindPatternVars(fn, ft, is_param, scope, self_type);
                }
            }
        }
    }

    void WalkExpression(TSNode expr, const RustModuleScope& scope, const RustType& self_type) {
        if (ts_node_is_null(expr)) return;
        const char* t = ts_node_type(expr);
        if (!t) return;

        if (std::strcmp(t, "line_comment") == 0 || std::strcmp(t, "block_comment") == 0 ||
            std::strcmp(t, "string_literal") == 0 || std::strcmp(t, "raw_string_literal") == 0 ||
            std::strcmp(t, "char_literal") == 0 || std::strcmp(t, "integer_literal") == 0 ||
            std::strcmp(t, "float_literal") == 0 || std::strcmp(t, "boolean_literal") == 0) {
            return;
        }

        if (std::strcmp(t, "block") == 0 || std::strcmp(t, "unsafe_block") == 0 ||
            std::strcmp(t, "async_block") == 0 || std::strcmp(t, "const_block") == 0 ||
            std::strcmp(t, "try_block") == 0) {
            TSNode blk = IsNodeType(expr, "block") ? expr : ts_node_child_by_field_name(expr, "body", 4);
            if (ts_node_is_null(blk) && ts_node_named_child_count(expr) > 0) {
                blk = ts_node_named_child(expr, ts_node_named_child_count(expr) - 1);
            }
            if (!ts_node_is_null(blk)) WalkBlock(blk, scope, self_type);
            return;
        }

        if (std::strcmp(t, "call_expression") == 0) {
            TSNode fn_node = ts_node_child_by_field_name(expr, "function", 8);
            TSNode args = ts_node_child_by_field_name(expr, "arguments", 9);

            TSNode inner_fn = fn_node;
            if (IsNodeType(inner_fn, "generic_function")) {
                TSNode targs = ts_node_child_by_field_name(inner_fn, "type_arguments", 14);
                if (!ts_node_is_null(targs)) {
                    uint32_t nc = ts_node_named_child_count(targs);
                    for (uint32_t i = 0; i < nc; ++i) {
                        WalkTypeNode(ts_node_named_child(targs, i), scope, self_type, RefKind::READ_OR_TYPE_REF);
                    }
                }
                inner_fn = ts_node_child_by_field_name(inner_fn, "function", 8);
            }

            if (IsNodeType(inner_fn, "field_expression")) {
                TSNode recv = ts_node_child_by_field_name(inner_fn, "value", 5);
                TSNode fld = ts_node_child_by_field_name(inner_fn, "field", 5);
                WalkExpression(recv, scope, self_type);

                std::string mname = NodeText(fld, ctx_.src);
                RustType rt = EvaluateExprType(recv, scope, self_type);
                SymbolRecord msym;
                bool is_der = false, is_ext = false;
                if (FindMethodOnRustType(rt, mname, ctx_.view, msym, is_der, is_ext)) {
                    EmitRef(fld, msym.usr_key, RefKind::CALL_INVOCATION);
                    if (HitsCursor(fld)) {
                        SetCursorResolvedSymbol(mname, msym.usr_key, msym.kind);
                    }
                } else if (HitsCursor(fld)) {
                    if (is_der) {
                        SetCursorExternal(mname, true);
                    } else if (is_ext) {
                        SetCursorExternal(mname, false);
                    }
                }
            } else if (IsNodeType(inner_fn, "scoped_identifier")) {
                WalkScopedIdentifier(inner_fn, scope, self_type, RefKind::CALL_INVOCATION);
            } else if (IsNodeType(inner_fn, "identifier")) {
                std::string fname = NodeText(inner_fn, ctx_.src);
                if (const RustLocalVar* lv = FindLocalVar(fname)) {
                    RecordLocalOccurrence(*lv, inner_fn);
                    if (HitsCursor(inner_fn)) SetCursorLocalVar(*lv);
                } else {
                    SymbolRecord fsym;
                    std::string mod_rel;
                    bool is_ext = false;
                    if (ResolvePathTarget(fname, scope, fsym, mod_rel, is_ext)) {
                        if (!fsym.usr_key.empty()) {
                            EmitRef(inner_fn, fsym.usr_key, RefKind::CALL_INVOCATION);
                            if (HitsCursor(inner_fn)) {
                                SetCursorResolvedSymbol(fsym.name, fsym.usr_key, fsym.kind);
                            }
                        }
                    } else if (is_ext && HitsCursor(inner_fn)) {
                        SetCursorExternal(fname, false);
                    }
                }
            } else {
                WalkExpression(inner_fn, scope, self_type);
            }

            if (!ts_node_is_null(args)) {
                uint32_t nc = ts_node_named_child_count(args);
                for (uint32_t i = 0; i < nc; ++i) {
                    WalkExpression(ts_node_named_child(args, i), scope, self_type);
                }
            }
            return;
        }

        if (std::strcmp(t, "struct_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(expr, "name", 4);
            TSNode body = ts_node_child_by_field_name(expr, "body", 4);
            RustType st = WalkTypeNode(tn, scope, self_type, RefKind::READ_OR_TYPE_REF);
            if (!ts_node_is_null(body)) {
                uint32_t nc = ts_node_named_child_count(body);
                for (uint32_t i = 0; i < nc; ++i) {
                    TSNode ch = ts_node_named_child(body, i);
                    if (IsNodeType(ch, "field_initializer")) {
                        TSNode fn = ts_node_child_by_field_name(ch, "field", 5);
                        TSNode val = ts_node_child_by_field_name(ch, "value", 5);
                        if (!ts_node_is_null(fn) && st.kind == RustType::Kind::PROJECT_TYPE) {
                            SymbolRecord fsym;
                            if (FindFieldOnRustType(st, NodeText(fn, ctx_.src), ctx_.view, fsym)) {
                                EmitRef(fn, fsym.usr_key, RefKind::READ_OR_TYPE_REF);
                                if (HitsCursor(fn)) {
                                    SetCursorResolvedSymbol(fsym.name, fsym.usr_key, SymbolKind::FIELD);
                                }
                            }
                        }
                        WalkExpression(val, scope, self_type);
                    } else if (IsNodeType(ch, "shorthand_field_initializer")) {
                        TSNode id{};
                        uint32_t sc = ts_node_named_child_count(ch);
                        for (uint32_t j = 0; j < sc; ++j) {
                            TSNode sch = ts_node_named_child(ch, j);
                            if (IsNodeType(sch, "identifier")) {
                                id = sch;
                                break;
                            }
                        }
                        if (!ts_node_is_null(id)) {
                            std::string fname = NodeText(id, ctx_.src);
                            if (const RustLocalVar* lv = FindLocalVar(fname)) {
                                RecordLocalOccurrence(*lv, id);
                            }
                            if (st.kind == RustType::Kind::PROJECT_TYPE) {
                                SymbolRecord fsym;
                                if (FindFieldOnRustType(st, fname, ctx_.view, fsym)) {
                                    EmitRef(id, fsym.usr_key, RefKind::READ_OR_TYPE_REF);
                                    if (HitsCursor(id)) {
                                        SetCursorResolvedSymbol(fsym.name, fsym.usr_key, SymbolKind::FIELD);
                                    }
                                }
                            }
                        }
                    } else if (IsNodeType(ch, "base_field_initializer")) {
                        uint32_t sc = ts_node_named_child_count(ch);
                        for (uint32_t j = 0; j < sc; ++j) {
                            WalkExpression(ts_node_named_child(ch, j), scope, self_type);
                        }
                    }
                }
            }
            return;
        }

        if (std::strcmp(t, "field_expression") == 0) {
            TSNode val = ts_node_child_by_field_name(expr, "value", 5);
            TSNode fld = ts_node_child_by_field_name(expr, "field", 5);
            WalkExpression(val, scope, self_type);
            RustType rt = EvaluateExprType(val, scope, self_type);
            if (rt.kind == RustType::Kind::PROJECT_TYPE) {
                SymbolRecord fsym;
                if (FindFieldOnRustType(rt, NodeText(fld, ctx_.src), ctx_.view, fsym)) {
                    EmitRef(fld, fsym.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (HitsCursor(fld)) {
                        SetCursorResolvedSymbol(fsym.name, fsym.usr_key, SymbolKind::FIELD);
                    }
                }
            } else if (rt.kind == RustType::Kind::EXTERNAL_CRATE && HitsCursor(fld)) {
                SetCursorExternal(NodeText(fld, ctx_.src), false);
            }
            return;
        }

        if (std::strcmp(t, "scoped_identifier") == 0) {
            WalkScopedIdentifier(expr, scope, self_type, RefKind::READ_OR_TYPE_REF);
            return;
        }

        if (std::strcmp(t, "identifier") == 0) {
            std::string name = NodeText(expr, ctx_.src);
            if (const RustLocalVar* lv = FindLocalVar(name)) {
                RecordLocalOccurrence(*lv, expr);
                if (HitsCursor(expr)) SetCursorLocalVar(*lv);
                return;
            }
            SymbolRecord sym;
            std::string mod_rel;
            bool is_ext = false;
            if (ResolvePathTarget(name, scope, sym, mod_rel, is_ext)) {
                if (!mod_rel.empty()) {
                    if (HitsCursor(expr)) SetCursorResolvedModule(name, mod_rel);
                } else {
                    EmitRef(expr, sym.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (HitsCursor(expr)) SetCursorResolvedSymbol(sym.name, sym.usr_key, sym.kind);
                }
            } else if (is_ext && HitsCursor(expr)) {
                SetCursorExternal(name, false);
            }
            return;
        }

        if (std::strcmp(t, "macro_invocation") == 0) {
            TSNode mac = ts_node_child_by_field_name(expr, "macro", 5);
            if (!ts_node_is_null(mac)) {
                std::string mraw = Trim(NodeText(mac, ctx_.src));
                TSNode leaf = mac;
                if (IsNodeType(mac, "scoped_identifier")) {
                    TSNode n = ts_node_child_by_field_name(mac, "name", 4);
                    if (!ts_node_is_null(n)) leaf = n;
                }
                SymbolRecord msym;
                std::string mod_rel;
                bool is_ext = false;
                if (ResolvePathTarget(mraw, scope, msym, mod_rel, is_ext) &&
                    msym.kind == SymbolKind::MACRO) {
                    EmitRef(leaf, msym.usr_key, RefKind::CALL_INVOCATION);
                    if (HitsCursor(leaf)) {
                        SetCursorResolvedSymbol(msym.name, msym.usr_key, SymbolKind::MACRO);
                    }
                } else if (HitsCursor(mac)) {
                    // External / std / proc-macro invocation (e.g. println!, serde_json::json!)
                    std::string short_m = LastPathSegment(mraw);
                    bool is_std = (RustPreludeSymbols().count(short_m) > 0 ||
                                   mraw.rfind("std::", 0) == 0 || mraw.rfind("core::", 0) == 0);
                    SetCursorExternal(short_m, !is_std);
                }
            }
            return;
        }

        if (std::strcmp(t, "type_cast_expression") == 0) {
            TSNode val = ts_node_child_by_field_name(expr, "value", 5);
            TSNode tn = ts_node_child_by_field_name(expr, "type", 4);
            WalkExpression(val, scope, self_type);
            WalkTypeNode(tn, scope, self_type, RefKind::READ_OR_TYPE_REF);
            return;
        }

        if (std::strcmp(t, "if_expression") == 0) {
            TSNode cond = ts_node_child_by_field_name(expr, "condition", 9);
            TSNode cons = ts_node_child_by_field_name(expr, "consequence", 11);
            TSNode alt = ts_node_child_by_field_name(expr, "alternative", 11);
            size_t saved = locals_.size();
            WalkCondition(cond, scope, self_type);
            if (!ts_node_is_null(cons)) WalkBlock(cons, scope, self_type);
            locals_.resize(saved);
            if (!ts_node_is_null(alt)) {
                uint32_t nc = ts_node_named_child_count(alt);
                for (uint32_t i = 0; i < nc; ++i) {
                    WalkExpression(ts_node_named_child(alt, i), scope, self_type);
                }
            }
            return;
        }

        if (std::strcmp(t, "while_expression") == 0) {
            TSNode cond = ts_node_child_by_field_name(expr, "condition", 9);
            TSNode body = ts_node_child_by_field_name(expr, "body", 4);
            size_t saved = locals_.size();
            WalkCondition(cond, scope, self_type);
            if (!ts_node_is_null(body)) WalkBlock(body, scope, self_type);
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "for_expression") == 0) {
            TSNode pat = ts_node_child_by_field_name(expr, "pattern", 7);
            TSNode val = ts_node_child_by_field_name(expr, "value", 5);
            TSNode body = ts_node_child_by_field_name(expr, "body", 4);
            WalkExpression(val, scope, self_type);
            RustType val_t = EvaluateExprType(val, scope, self_type);
            RustType elem_t;
            if (!val_t.elem_hint_raw.empty()) {
                elem_t = ResolveRustTypeString(
                    val_t.elem_hint_raw, scope, self_type, generic_bounds_, ctx_.view);
            }
            size_t saved = locals_.size();
            BindPatternVars(pat, elem_t, false, scope, self_type);
            if (!ts_node_is_null(body)) WalkBlock(body, scope, self_type);
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "match_expression") == 0) {
            TSNode val = ts_node_child_by_field_name(expr, "value", 5);
            TSNode body = ts_node_child_by_field_name(expr, "body", 4);
            WalkExpression(val, scope, self_type);
            RustType val_t = EvaluateExprType(val, scope, self_type);
            if (!ts_node_is_null(body)) {
                uint32_t nc = ts_node_named_child_count(body);
                for (uint32_t i = 0; i < nc; ++i) {
                    TSNode arm = ts_node_named_child(body, i);
                    if (!IsNodeType(arm, "match_arm")) continue;
                    size_t saved = locals_.size();
                    TSNode mpat = ts_node_child_by_field_name(arm, "pattern", 7);
                    TSNode mval = ts_node_child_by_field_name(arm, "value", 5);
                    if (!ts_node_is_null(mpat)) {
                        uint32_t pnc = ts_node_named_child_count(mpat);
                        if (pnc > 0) {
                            TSNode pat = ts_node_named_child(mpat, 0);
                            WalkPatternRefs(pat, scope, self_type);
                            BindPatternVars(pat, val_t, false, scope, self_type);
                        }
                        TSNode guard = ts_node_child_by_field_name(mpat, "condition", 9);
                        if (!ts_node_is_null(guard)) WalkCondition(guard, scope, self_type);
                    }
                    if (!ts_node_is_null(mval)) WalkExpression(mval, scope, self_type);
                    locals_.resize(saved);
                }
            }
            return;
        }

        if (std::strcmp(t, "closure_expression") == 0) {
            size_t saved = locals_.size();
            TSNode cparams = ts_node_child_by_field_name(expr, "parameters", 10);
            TSNode ret = ts_node_child_by_field_name(expr, "return_type", 11);
            TSNode body = ts_node_child_by_field_name(expr, "body", 4);
            if (!ts_node_is_null(cparams)) {
                uint32_t nc = ts_node_named_child_count(cparams);
                for (uint32_t i = 0; i < nc; ++i) {
                    TSNode ch = ts_node_named_child(cparams, i);
                    if (IsNodeType(ch, "parameter")) {
                        TSNode pat = ts_node_child_by_field_name(ch, "pattern", 7);
                        TSNode pt = ts_node_child_by_field_name(ch, "type", 4);
                        RustType rpt = WalkTypeNode(pt, scope, self_type, RefKind::READ_OR_TYPE_REF);
                        BindPatternVars(pat, rpt, true, scope, self_type);
                    } else {
                        BindPatternVars(ch, {}, true, scope, self_type);
                    }
                }
            }
            if (!ts_node_is_null(ret)) WalkTypeNode(ret, scope, self_type, RefKind::READ_OR_TYPE_REF);
            if (!ts_node_is_null(body)) WalkExpression(body, scope, self_type);
            locals_.resize(saved);
            return;
        }

        uint32_t nc = ts_node_named_child_count(expr);
        for (uint32_t i = 0; i < nc; ++i) {
            WalkExpression(ts_node_named_child(expr, i), scope, self_type);
        }
    }

    void WalkCondition(TSNode cond, const RustModuleScope& scope, const RustType& self_type) {
        if (ts_node_is_null(cond)) return;
        if (IsNodeType(cond, "let_condition")) {
            TSNode pat = ts_node_child_by_field_name(cond, "pattern", 7);
            TSNode val = ts_node_child_by_field_name(cond, "value", 5);
            WalkExpression(val, scope, self_type);
            RustType vt = EvaluateExprType(val, scope, self_type);
            WalkPatternRefs(pat, scope, self_type);
            BindPatternVars(pat, vt, false, scope, self_type);
            return;
        }
        if (IsNodeType(cond, "let_chain")) {
            uint32_t nc = ts_node_named_child_count(cond);
            for (uint32_t i = 0; i < nc; ++i) {
                WalkCondition(ts_node_named_child(cond, i), scope, self_type);
            }
            return;
        }
        WalkExpression(cond, scope, self_type);
    }

    void WalkPatternRefs(TSNode pat, const RustModuleScope& scope, const RustType& self_type) {
        if (ts_node_is_null(pat)) return;
        if (IsNodeType(pat, "scoped_identifier")) {
            WalkScopedIdentifier(pat, scope, self_type, RefKind::READ_OR_TYPE_REF);
            return;
        }
        if (IsNodeType(pat, "tuple_struct_pattern")) {
            TSNode tp = ts_node_child_by_field_name(pat, "type", 4);
            WalkExpression(tp, scope, self_type);
            uint32_t nc = ts_node_named_child_count(pat);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode ch = ts_node_named_child(pat, i);
                if (ts_node_start_byte(ch) != ts_node_start_byte(tp)) {
                    WalkPatternRefs(ch, scope, self_type);
                }
            }
            return;
        }
    }

    void WalkScopedIdentifier(
        TSNode scoped,
        const RustModuleScope& scope,
        const RustType& self_type,
        RefKind leaf_rk) {
        TSNode prefix = ts_node_child_by_field_name(scoped, "path", 4);
        TSNode name_node = ts_node_child_by_field_name(scoped, "name", 4);
        if (!ts_node_is_null(prefix)) {
            if (HitsCursor(prefix)) {
                WalkScopedPrefixCursor(prefix, scope);
            }
            // Emit type ref on prefix if prefix is a Type/Trait (e.g. `Sprite::new()`)
            std::string ptxt = CleanRustTypePath(NodeText(prefix, ctx_.src));
            if (!ptxt.empty() && ptxt != "crate" && ptxt != "self" && ptxt != "super") {
                RustType pt = ResolveRustTypeString(ptxt, scope, self_type, generic_bounds_, ctx_.view);
                if (pt.kind == RustType::Kind::PROJECT_TYPE || pt.kind == RustType::Kind::TRAIT_OBJ_OR_IMPL) {
                    TSNode p_leaf = prefix;
                    if (IsNodeType(prefix, "scoped_identifier")) {
                        TSNode pn = ts_node_child_by_field_name(prefix, "name", 4);
                        if (!ts_node_is_null(pn)) p_leaf = pn;
                    }
                    EmitRef(p_leaf, pt.usr_or_name, RefKind::READ_OR_TYPE_REF);
                }
            }
        }

        std::string full_raw = Trim(NodeText(scoped, ctx_.src));
        SymbolRecord sym;
        std::string mod_rel;
        bool is_ext = false;
        TSNode leaf = ts_node_is_null(name_node) ? scoped : name_node;
        if (ResolvePathTarget(full_raw, scope, sym, mod_rel, is_ext)) {
            if (!mod_rel.empty()) {
                if (HitsCursor(leaf)) SetCursorResolvedModule(NodeText(leaf, ctx_.src), mod_rel);
            } else {
                EmitRef(leaf, sym.usr_key, leaf_rk);
                if (HitsCursor(leaf)) SetCursorResolvedSymbol(sym.name, sym.usr_key, sym.kind);
            }
        } else if (is_ext && HitsCursor(leaf)) {
            SetCursorExternal(NodeText(leaf, ctx_.src), false);
        }
    }

    void WalkBlock(TSNode blk, const RustModuleScope& parent_scope, const RustType& self_type) {
        if (ts_node_is_null(blk)) return;
        size_t saved_locals = locals_.size();
        RustModuleScope local_scope = parent_scope;

        uint32_t nc = ts_node_named_child_count(blk);
        for (uint32_t i = 0; i < nc; ++i) {
            TSNode ch = ts_node_named_child(blk, i);
            const char* ct = ts_node_type(ch);
            if (!ct) continue;

            if (std::strcmp(ct, "use_declaration") == 0) {
                ProcessUseDeclaration(ch, local_scope, false);
            } else if (std::strcmp(ct, "let_declaration") == 0) {
                TSNode pat = ts_node_child_by_field_name(ch, "pattern", 7);
                TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                TSNode val = ts_node_child_by_field_name(ch, "value", 5);
                TSNode alt = ts_node_child_by_field_name(ch, "alternative", 11);

                RustType var_t;
                if (!ts_node_is_null(tn)) {
                    var_t = WalkTypeNode(tn, local_scope, self_type, RefKind::READ_OR_TYPE_REF);
                }
                if (!ts_node_is_null(val)) {
                    WalkExpression(val, local_scope, self_type);
                    if (var_t.kind == RustType::Kind::UNKNOWN) {
                        var_t = EvaluateExprType(val, local_scope, self_type);
                    }
                }
                WalkPatternRefs(pat, local_scope, self_type);
                BindPatternVars(pat, var_t, false, local_scope, self_type);
                if (!ts_node_is_null(alt)) WalkBlock(alt, local_scope, self_type);
            } else if (std::strcmp(ct, "expression_statement") == 0) {
                uint32_t enc = ts_node_named_child_count(ch);
                for (uint32_t j = 0; j < enc; ++j) {
                    WalkExpression(ts_node_named_child(ch, j), local_scope, self_type);
                }
            } else if (std::strcmp(ct, "function_item") == 0) {
                WalkFunctionItem(ch, local_scope, self_type, "");
            } else {
                WalkExpression(ch, local_scope, self_type);
            }
        }
        locals_.resize(saved_locals);
    }

    void CollectGenericBounds(
        TSNode owner_node,
        const RustModuleScope& scope,
        const RustType& self_type,
        std::unordered_map<std::string, RustType>& out_bounds) {
        TSNode tparams = ts_node_child_by_field_name(owner_node, "type_parameters", 15);
        if (!ts_node_is_null(tparams)) {
            uint32_t nc = ts_node_named_child_count(tparams);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode ch = ts_node_named_child(tparams, i);
                if (IsNodeType(ch, "constrained_type_parameter") ||
                    IsNodeType(ch, "optional_type_parameter")) {
                    TSNode left = IsNodeType(ch, "constrained_type_parameter")
                                      ? ts_node_child_by_field_name(ch, "left", 4)
                                      : ts_node_child_by_field_name(ch, "name", 4);
                    if (IsNodeType(left, "constrained_type_parameter")) {
                        TSNode inner_l = ts_node_child_by_field_name(left, "left", 4);
                        TSNode b = ts_node_child_by_field_name(left, "bounds", 6);
                        CollectBoundsFromTraitBounds(NodeText(inner_l, ctx_.src), b, scope, self_type, out_bounds);
                    } else {
                        TSNode b = ts_node_child_by_field_name(ch, "bounds", 6);
                        CollectBoundsFromTraitBounds(NodeText(left, ctx_.src), b, scope, self_type, out_bounds);
                    }
                    TSNode def_t = ts_node_child_by_field_name(ch, "default_type", 12);
                    if (!ts_node_is_null(def_t)) {
                        WalkTypeNode(def_t, scope, self_type, RefKind::READ_OR_TYPE_REF);
                    }
                }
            }
        }

        uint32_t onc = ts_node_named_child_count(owner_node);
        for (uint32_t i = 0; i < onc; ++i) {
            TSNode ch = ts_node_named_child(owner_node, i);
            if (!IsNodeType(ch, "where_clause")) continue;
            uint32_t wnc = ts_node_named_child_count(ch);
            for (uint32_t j = 0; j < wnc; ++j) {
                TSNode wp = ts_node_named_child(ch, j);
                if (!IsNodeType(wp, "where_predicate")) continue;
                TSNode left = ts_node_child_by_field_name(wp, "left", 4);
                TSNode b = ts_node_child_by_field_name(wp, "bounds", 6);
                CollectBoundsFromTraitBounds(Trim(NodeText(left, ctx_.src)), b, scope, self_type, out_bounds);
            }
        }
    }

    void CollectBoundsFromTraitBounds(
        const std::string& param_name,
        TSNode bounds_node,
        const RustModuleScope& scope,
        const RustType& self_type,
        std::unordered_map<std::string, RustType>& out_bounds) {
        if (ts_node_is_null(bounds_node)) return;
        uint32_t nc = ts_node_named_child_count(bounds_node);
        for (uint32_t i = 0; i < nc; ++i) {
            TSNode ch = ts_node_named_child(bounds_node, i);
            if (IsNodeType(ch, "lifetime")) continue;
            RustType tr = WalkTypeNode(ch, scope, self_type, RefKind::READ_OR_TYPE_REF);
            if (!param_name.empty() &&
                (tr.kind == RustType::Kind::PROJECT_TYPE || tr.kind == RustType::Kind::TRAIT_OBJ_OR_IMPL) &&
                out_bounds.find(param_name) == out_bounds.end()) {
                tr.kind = RustType::Kind::TRAIT_OBJ_OR_IMPL;
                tr.is_trait = true;
                out_bounds[param_name] = tr;
            }
        }
    }

    void WalkFunctionItem(
        TSNode fn_node,
        const RustModuleScope& scope,
        const RustType& self_type,
        const std::string& fn_usr) {
        TSNode nn = ts_node_child_by_field_name(fn_node, "name", 4);
        std::string fname = NodeText(nn, ctx_.src);
        if (!fn_usr.empty() && HitsCursor(nn)) {
            SymbolKind sk = (fn_usr.rfind("rs::fn::", 0) == 0) ? SymbolKind::FUNCTION : SymbolKind::METHOD;
            SetCursorDeclSelf(fname, fn_usr, sk, nn);
        }

        auto saved_bounds = generic_bounds_;
        size_t saved_locals = locals_.size();
        CollectGenericBounds(fn_node, scope, self_type, generic_bounds_);

        TSNode params = ts_node_child_by_field_name(fn_node, "parameters", 10);
        TSNode ret = ts_node_child_by_field_name(fn_node, "return_type", 11);
        TSNode body = ts_node_child_by_field_name(fn_node, "body", 4);

        if (!ts_node_is_null(params)) {
            uint32_t nc = ts_node_named_child_count(params);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode p = ts_node_named_child(params, i);
                if (IsNodeType(p, "parameter")) {
                    TSNode pat = ts_node_child_by_field_name(p, "pattern", 7);
                    TSNode pt_node = ts_node_child_by_field_name(p, "type", 4);
                    RustType pt = WalkTypeNode(pt_node, scope, self_type, RefKind::READ_OR_TYPE_REF);
                    BindPatternVars(pat, pt, true, scope, self_type);
                }
            }
        }
        if (!ts_node_is_null(ret)) {
            WalkTypeNode(ret, scope, self_type, RefKind::READ_OR_TYPE_REF);
        }
        if (!ts_node_is_null(body)) {
            WalkBlock(body, scope, self_type);
        }

        locals_.resize(saved_locals);
        generic_bounds_ = std::move(saved_bounds);
    }

    void ProcessUseDeclaration(TSNode use_node, RustModuleScope& scope, bool check_cursor) {
        std::vector<RustUseEntry> entries;
        CollectUseEntriesRec(use_node, "", ctx_.src, entries);
        for (const auto& e : entries) {
            ResolvedPathTarget rt = ResolveRawRustPath(e.full_raw_path, scope, &ctx_.view);
            if (e.is_wildcard) {
                scope.wildcards.push_back(rt);
                continue;
            }
            scope.bindings[e.local_name] = rt;

            if (rt.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) {
                if (check_cursor && (HitsCursor(e.leaf_node) || HitsCursor(e.alias_node))) {
                    SetCursorExternal(e.local_name, false);
                }
                continue;
            }

            SymbolRecord sym;
            std::string mod_rel;
            if (LookupAnyItemByCanonicalPath(rt.canonical_path, ctx_.view, sym)) {
                EmitRef(e.leaf_node, sym.usr_key, RefKind::READ_OR_TYPE_REF);
                if (check_cursor && (HitsCursor(e.leaf_node) || HitsCursor(e.alias_node))) {
                    SetCursorResolvedSymbol(sym.name, sym.usr_key, sym.kind);
                }
            } else if (LookupModuleFileByCanonicalPath(rt.canonical_path, ctx_.view, mod_rel)) {
                if (check_cursor && (HitsCursor(e.leaf_node) || HitsCursor(e.alias_node))) {
                    SetCursorResolvedModule(LastPathSegment(rt.canonical_path), mod_rel);
                }
            }
        }
        if (check_cursor && HitsCursor(use_node) && cursor_res.outcome == RustCursorOutcome::NONE) {
            // Check if cursor is on an intermediate module segment inside use_declaration
            TSNode arg = ts_node_child_by_field_name(use_node, "argument", 8);
            WalkUseIntermediateCursor(arg, "", scope);
        }
    }

    void WalkUseIntermediateCursor(TSNode node, const std::string& pfx, const RustModuleScope& scope) {
        if (ts_node_is_null(node) || !HitsCursor(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;
        auto join_p = [&](const std::string& s) -> std::string {
            return pfx.empty() ? s : (pfx + "::" + s);
        };
        if (std::strcmp(t, "scoped_use_list") == 0) {
            TSNode p = ts_node_child_by_field_name(node, "path", 4);
            TSNode l = ts_node_child_by_field_name(node, "list", 4);
            if (!ts_node_is_null(p) && HitsCursor(p)) {
                WalkUseIntermediateCursor(p, pfx, scope);
                return;
            }
            if (!ts_node_is_null(l) && HitsCursor(l)) {
                std::string np = ts_node_is_null(p) ? pfx : join_p(Trim(NodeText(p, ctx_.src)));
                WalkUseIntermediateCursor(l, np, scope);
            }
            return;
        }
        if (std::strcmp(t, "use_list") == 0 || std::strcmp(t, "use_as_clause") == 0) {
            uint32_t nc = ts_node_named_child_count(node);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode ch = ts_node_named_child(node, i);
                if (HitsCursor(ch)) {
                    WalkUseIntermediateCursor(ch, pfx, scope);
                    return;
                }
            }
            return;
        }
        if (std::strcmp(t, "scoped_identifier") == 0) {
            TSNode p = ts_node_child_by_field_name(node, "path", 4);
            if (!ts_node_is_null(p) && HitsCursor(p)) {
                WalkUseIntermediateCursor(p, pfx, scope);
                return;
            }
        }
        std::string full = join_p(Trim(NodeText(node, ctx_.src)));
        ResolvedPathTarget rt = ResolveRawRustPath(full, scope, &ctx_.view);
        if (rt.kind == ResolvedPathTarget::Kind::EXTERNAL_CRATE) {
            SetCursorExternal(LastPathSegment(full), false);
            return;
        }
        std::string mod_rel;
        if (LookupModuleFileByCanonicalPath(rt.canonical_path, ctx_.view, mod_rel)) {
            SetCursorResolvedModule(LastPathSegment(rt.canonical_path), mod_rel);
        }
    }

    void WalkAttributesForCursor(const PendingAttrsInfo& attrs, const RustModuleScope& scope) {
        if (query_byte_ == UINT32_MAX) return;
        for (TSNode an : attrs.attr_nodes) {
            if (!HitsCursor(an)) continue;
            // Inside #[derive(Serialize, Clone)] or external proc-macro attribute
            TSNode attr{};
            uint32_t nc = ts_node_named_child_count(an);
            for (uint32_t i = 0; i < nc; ++i) {
                if (IsNodeType(ts_node_named_child(an, i), "attribute")) {
                    attr = ts_node_named_child(an, i);
                    break;
                }
            }
            if (ts_node_is_null(attr)) continue;
            TSNode path_n = ts_node_named_child(attr, 0);
            std::string aname = Trim(NodeText(path_n, ctx_.src));
            TSNode leaf = FindLeafAtByte(an, query_byte_);
            std::string ltxt = NodeText(leaf, ctx_.src);
            if (aname == "derive" && !HitsCursor(path_n)) {
                // Check if derived macro is defined in project or external proc-macro
                SymbolRecord sym;
                std::string mod_rel;
                bool is_ext = false;
                if (ResolvePathTarget(ltxt, scope, sym, mod_rel, is_ext) && !sym.usr_key.empty()) {
                    SetCursorResolvedSymbol(sym.name, sym.usr_key, sym.kind);
                } else {
                    SetCursorExternal(ltxt, true);
                }
            } else {
                SetCursorExternal(ltxt.empty() ? aname : ltxt, true);
            }
        }
    }

    void WalkDeclarationList(
        TSNode container,
        RustModuleScope scope,
        const RustType& enclosing_self) {
        // First pass: register `mod` declarations and `use` declarations in this module scope
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(container, i);
            if (IsNodeType(ch, "mod_item")) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string mname = NodeText(nn, ctx_.src);
                if (!mname.empty()) scope.declared_submods.insert(mname);
            }
        }
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(container, i);
            if (IsNodeType(ch, "use_declaration")) {
                ProcessUseDeclaration(ch, scope, true);
            }
        }

        PendingAttrsInfo pending;
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(container, i);
            const char* ct = ts_node_type(ch);
            if (!ct) continue;

            if (std::strcmp(ct, "attribute_item") == 0) {
                AccumulateAttribute(ch, ctx_.src, pending);
                continue;
            }
            if (std::strcmp(ct, "line_comment") == 0 || std::strcmp(ct, "block_comment") == 0) {
                continue;
            }

            WalkAttributesForCursor(pending, scope);
            pending = PendingAttrsInfo{};

            if (std::strcmp(ct, "mod_item") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                std::string mname = NodeText(nn, ctx_.src);
                std::string child_mod_path = scope.mod_path + "::" + mname;
                if (ts_node_is_null(body)) {
                    if (HitsCursor(nn)) {
                        std::string mod_rel;
                        if (LookupModuleFileByCanonicalPath(child_mod_path, ctx_.view, mod_rel)) {
                            SetCursorResolvedModule(mname, mod_rel);
                        }
                    }
                } else {
                    if (HitsCursor(nn)) {
                        SetCursorDeclSelf(mname, BuildModUsr(child_mod_path), SymbolKind::MODULE_OR_NAMESPACE, nn);
                    }
                    RustModuleScope child_scope;
                    child_scope.mod_path = child_mod_path;
                    child_scope.crate_prefix = scope.crate_prefix;
                    WalkDeclarationList(body, std::move(child_scope), {});
                }
                continue;
            }

            if (std::strcmp(ct, "struct_item") == 0 || std::strcmp(ct, "union_item") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string tname = NodeText(nn, ctx_.src);
                std::string tusr = BuildTypeUsr(scope.mod_path, tname);
                RustType cur_self{RustType::Kind::PROJECT_TYPE, tusr, false, ""};
                if (HitsCursor(nn)) {
                    SetCursorDeclSelf(tname, tusr, SymbolKind::STRUCT, nn);
                }
                auto saved_bounds = generic_bounds_;
                CollectGenericBounds(ch, scope, cur_self, generic_bounds_);
                TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                if (!ts_node_is_null(body)) {
                    uint32_t bnc = ts_node_named_child_count(body);
                    for (uint32_t b = 0; b < bnc; ++b) {
                        TSNode fld = ts_node_named_child(body, b);
                        if (IsNodeType(fld, "field_declaration")) {
                            TSNode fn = ts_node_child_by_field_name(fld, "name", 4);
                            TSNode ft = ts_node_child_by_field_name(fld, "type", 4);
                            if (!ts_node_is_null(fn) && HitsCursor(fn)) {
                                SetCursorDeclSelf(
                                    NodeText(fn, ctx_.src),
                                    BuildFieldUsr(tusr, NodeText(fn, ctx_.src)),
                                    SymbolKind::FIELD,
                                    fn);
                            }
                            WalkTypeNode(ft, scope, cur_self, RefKind::READ_OR_TYPE_REF);
                        } else if (!ts_node_is_null(fld) && IsNodeType(body, "ordered_field_declaration_list")) {
                            WalkTypeNode(fld, scope, cur_self, RefKind::READ_OR_TYPE_REF);
                        }
                    }
                }
                generic_bounds_ = std::move(saved_bounds);
                continue;
            }

            if (std::strcmp(ct, "enum_item") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string tname = NodeText(nn, ctx_.src);
                std::string tusr = BuildTypeUsr(scope.mod_path, tname);
                RustType cur_self{RustType::Kind::PROJECT_TYPE, tusr, false, ""};
                if (HitsCursor(nn)) {
                    SetCursorDeclSelf(tname, tusr, SymbolKind::ENUM, nn);
                }
                auto saved_bounds = generic_bounds_;
                CollectGenericBounds(ch, scope, cur_self, generic_bounds_);
                TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                if (!ts_node_is_null(body)) {
                    uint32_t bnc = ts_node_named_child_count(body);
                    for (uint32_t b = 0; b < bnc; ++b) {
                        TSNode ev = ts_node_named_child(body, b);
                        if (!IsNodeType(ev, "enum_variant")) continue;
                        TSNode vn = ts_node_child_by_field_name(ev, "name", 4);
                        if (!ts_node_is_null(vn) && HitsCursor(vn)) {
                            SetCursorDeclSelf(
                                NodeText(vn, ctx_.src),
                                BuildFieldUsr(tusr, NodeText(vn, ctx_.src)),
                                SymbolKind::ENUM_MEMBER,
                                vn);
                        }
                        TSNode vbody = ts_node_child_by_field_name(ev, "body", 4);
                        if (!ts_node_is_null(vbody)) {
                            uint32_t vnc = ts_node_named_child_count(vbody);
                            for (uint32_t k = 0; k < vnc; ++k) {
                                TSNode vf = ts_node_named_child(vbody, k);
                                if (IsNodeType(vf, "field_declaration")) {
                                    WalkTypeNode(
                                        ts_node_child_by_field_name(vf, "type", 4),
                                        scope, cur_self, RefKind::READ_OR_TYPE_REF);
                                } else {
                                    WalkTypeNode(vf, scope, cur_self, RefKind::READ_OR_TYPE_REF);
                                }
                            }
                        }
                    }
                }
                generic_bounds_ = std::move(saved_bounds);
                continue;
            }

            if (std::strcmp(ct, "trait_item") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string tname = NodeText(nn, ctx_.src);
                std::string trait_usr = BuildTypeUsr(scope.mod_path, tname);
                RustType cur_self{RustType::Kind::TRAIT_OBJ_OR_IMPL, trait_usr, true, ""};
                if (HitsCursor(nn)) {
                    SetCursorDeclSelf(tname, trait_usr, SymbolKind::TRAIT, nn);
                }
                auto saved_bounds = generic_bounds_;
                CollectGenericBounds(ch, scope, cur_self, generic_bounds_);
                TSNode tbounds = ts_node_child_by_field_name(ch, "bounds", 6);
                if (!ts_node_is_null(tbounds)) {
                    CollectBoundsFromTraitBounds("", tbounds, scope, cur_self, generic_bounds_);
                }
                TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                if (!ts_node_is_null(body)) {
                    uint32_t bnc = ts_node_named_child_count(body);
                    for (uint32_t b = 0; b < bnc; ++b) {
                        TSNode mem = ts_node_named_child(body, b);
                        if (IsNodeType(mem, "function_signature_item") || IsNodeType(mem, "function_item")) {
                            TSNode mn = ts_node_child_by_field_name(mem, "name", 4);
                            std::string mname = NodeText(mn, ctx_.src);
                            WalkFunctionItem(mem, scope, cur_self, BuildTraitMethodUsr(trait_usr, mname));
                        } else if (IsNodeType(mem, "associated_type")) {
                            TSNode an = ts_node_child_by_field_name(mem, "name", 4);
                            std::string aname = NodeText(an, ctx_.src);
                            if (HitsCursor(an)) {
                                SetCursorDeclSelf(aname, BuildTypeUsr(trait_usr, aname), SymbolKind::TYPE_ALIAS, an);
                            }
                        } else if (IsNodeType(mem, "const_item")) {
                            TSNode cn = ts_node_child_by_field_name(mem, "name", 4);
                            std::string cname = NodeText(cn, ctx_.src);
                            if (HitsCursor(cn)) {
                                SetCursorDeclSelf(cname, BuildConstUsr(trait_usr, cname), SymbolKind::CONSTANT, cn);
                            }
                            WalkTypeNode(
                                ts_node_child_by_field_name(mem, "type", 4),
                                scope, cur_self, RefKind::READ_OR_TYPE_REF);
                        }
                    }
                }
                generic_bounds_ = std::move(saved_bounds);
                continue;
            }

            if (std::strcmp(ct, "type_item") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                std::string tname = NodeText(nn, ctx_.src);
                if (HitsCursor(nn)) {
                    SetCursorDeclSelf(tname, BuildTypeUsr(scope.mod_path, tname), SymbolKind::TYPE_ALIAS, nn);
                }
                WalkTypeNode(tn, scope, enclosing_self, RefKind::READ_OR_TYPE_REF);
                continue;
            }

            if (std::strcmp(ct, "impl_item") == 0) {
                TSNode trait_n = ts_node_child_by_field_name(ch, "trait", 5);
                TSNode type_n = ts_node_child_by_field_name(ch, "type", 4);
                TSNode body_n = ts_node_child_by_field_name(ch, "body", 4);

                auto saved_bounds = generic_bounds_;
                CollectGenericBounds(ch, scope, enclosing_self, generic_bounds_);

                RustType target_t = WalkTypeNode(type_n, scope, enclosing_self, RefKind::READ_OR_TYPE_REF);
                RustType trait_t;
                if (!ts_node_is_null(trait_n)) {
                    trait_t = WalkTypeNode(trait_n, scope, target_t, RefKind::INHERIT_REF);
                    if (collect_refs_ &&
                        target_t.kind == RustType::Kind::PROJECT_TYPE &&
                        (trait_t.kind == RustType::Kind::PROJECT_TYPE ||
                         trait_t.kind == RustType::Kind::TRAIT_OBJ_OR_IMPL)) {
                        stage_b_rels.push_back(TypeRelationRecord{
                            0, target_t.usr_or_name, trait_t.usr_or_name, RelationKind::IMPLEMENTS, file_id_});
                    }
                }

                if (!ts_node_is_null(body_n)) {
                    std::string trait_short = ts_node_is_null(trait_n)
                                                  ? ""
                                                  : LastPathSegment(NodeText(trait_n, ctx_.src));
                    uint32_t bnc = ts_node_named_child_count(body_n);
                    for (uint32_t b = 0; b < bnc; ++b) {
                        TSNode mem = ts_node_named_child(body_n, b);
                        if (IsNodeType(mem, "function_item")) {
                            TSNode mn = ts_node_child_by_field_name(mem, "name", 4);
                            std::string mname = NodeText(mn, ctx_.src);
                            std::string musr;
                            if (!trait_short.empty()) {
                                uint32_t sl = 1, sc = 0, el = 1, ec = 0;
                                FillNodeCoords(mn, ctx_.src, ctx_.lit, sl, sc, el, ec);
                                auto mit = my_impl_methods_by_pos_.find(MakePosKey(sl, sc, mname));
                                if (mit != my_impl_methods_by_pos_.end()) {
                                    musr = mit->second;
                                } else if (!target_t.usr_or_name.empty()) {
                                    musr = BuildImplMethodUsr(target_t.usr_or_name, trait_short, mname);
                                }
                                if (collect_refs_ && !musr.empty() && !trait_t.usr_or_name.empty()) {
                                    std::string trait_m_usr = BuildTraitMethodUsr(trait_t.usr_or_name, mname);
                                    if (!ctx_.view.FindSymbolsByUsr(trait_m_usr).empty()) {
                                        stage_b_rels.push_back(TypeRelationRecord{
                                            0, musr, trait_m_usr, RelationKind::OVERRIDES_METHOD, file_id_});
                                    }
                                }
                            } else if (!target_t.usr_or_name.empty()) {
                                musr = BuildMethodUsr(target_t.usr_or_name, mname);
                            }
                            WalkFunctionItem(mem, scope, target_t, musr);
                        } else if (IsNodeType(mem, "const_item")) {
                            TSNode cn = ts_node_child_by_field_name(mem, "name", 4);
                            if (HitsCursor(cn) && !target_t.usr_or_name.empty()) {
                                SetCursorDeclSelf(
                                    NodeText(cn, ctx_.src),
                                    BuildConstUsr(target_t.usr_or_name, NodeText(cn, ctx_.src)),
                                    SymbolKind::CONSTANT,
                                    cn);
                            }
                            WalkTypeNode(
                                ts_node_child_by_field_name(mem, "type", 4),
                                scope, target_t, RefKind::READ_OR_TYPE_REF);
                            WalkExpression(
                                ts_node_child_by_field_name(mem, "value", 5),
                                scope, target_t);
                        } else if (IsNodeType(mem, "type_item")) {
                            TSNode an = ts_node_child_by_field_name(mem, "name", 4);
                            if (HitsCursor(an) && !target_t.usr_or_name.empty()) {
                                SetCursorDeclSelf(
                                    NodeText(an, ctx_.src),
                                    BuildTypeUsr(target_t.usr_or_name, NodeText(an, ctx_.src)),
                                    SymbolKind::TYPE_ALIAS,
                                    an);
                            }
                            WalkTypeNode(
                                ts_node_child_by_field_name(mem, "type", 4),
                                scope, target_t, RefKind::READ_OR_TYPE_REF);
                        }
                    }
                }
                generic_bounds_ = std::move(saved_bounds);
                continue;
            }

            if (std::strcmp(ct, "function_item") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string fname = NodeText(nn, ctx_.src);
                WalkFunctionItem(ch, scope, enclosing_self, BuildFnUsr(scope.mod_path, fname));
                continue;
            }

            if (std::strcmp(ct, "const_item") == 0 || std::strcmp(ct, "static_item") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                TSNode val = ts_node_child_by_field_name(ch, "value", 5);
                std::string cname = NodeText(nn, ctx_.src);
                if (HitsCursor(nn)) {
                    SetCursorDeclSelf(cname, BuildConstUsr(scope.mod_path, cname), SymbolKind::CONSTANT, nn);
                }
                WalkTypeNode(tn, scope, enclosing_self, RefKind::READ_OR_TYPE_REF);
                if (!ts_node_is_null(val)) WalkExpression(val, scope, enclosing_self);
                continue;
            }

            if (std::strcmp(ct, "macro_definition") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string mname = NodeText(nn, ctx_.src);
                if (HitsCursor(nn)) {
                    SetCursorDeclSelf(mname, BuildMacroUsr(scope.mod_path, mname), SymbolKind::MACRO, nn);
                }
                continue;
            }

            if (std::strcmp(ct, "macro_invocation") == 0) {
                WalkExpression(ch, scope, enclosing_self);
                continue;
            }
        }
        WalkAttributesForCursor(pending, scope);
    }

public:
    std::vector<SemanticLocation> GetMatchingLocalRefs(const RustLocalVar& lv) const {
        std::string key = lv.name + "@" + std::to_string(lv.decl_line) + ":" + std::to_string(lv.decl_start_col);
        std::vector<SemanticLocation> out;
        for (const auto& kv : recorded_local_refs_) {
            if (kv.first == key) {
                out.push_back(kv.second);
            }
        }
        return out;
    }
};

RustCursorResult AnalyzeCursorInRust(
    const std::string& root_path,
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    RustCursorResult res;
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    uint32_t byte_pos = lit.CharColToByteOffset(utf8_content, line_1based, char_col_0based);
    if (byte_pos == UINT32_MAX || byte_pos >= utf8_content.size()) {
        res.outcome = RustCursorOutcome::NOT_A_SYMBOL;
        return res;
    }

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_rust())) {
        res.outcome = RustCursorOutcome::NOT_A_SYMBOL;
        return res;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) {
        res.outcome = RustCursorOutcome::NOT_A_SYMBOL;
        return res;
    }

    TSNode root = ts_tree_root_node(tree.t);
    TSNode leaf = FindLeafAtByte(root, byte_pos);
    if (IsNonSymbolRustLeaf(leaf, utf8_content)) {
        res.outcome = RustCursorOutcome::NOT_A_SYMBOL;
        return res;
    }

    RustCrateModuleInfo mod_info = ComputeCrateAndModuleInfo(root_path, rel_path);
    RustFileContext ctx{rel_path, utf8_content, std::move(lit), view, std::move(mod_info)};
    RustBodyAnalyzer analyzer(0, ctx, false, byte_pos);
    analyzer.Analyze(root);
    res = analyzer.cursor_res;
    if (res.outcome == RustCursorOutcome::RESOLVED_LOCAL_VAR ||
        (res.outcome == RustCursorOutcome::DECL_SELF && res.target_kind == SymbolKind::VARIABLE)) {
        res.local_refs = analyzer.GetMatchingLocalRefs(res.local_target);
    }
    if (res.outcome == RustCursorOutcome::NONE) {
        res.outcome = RustCursorOutcome::NOT_A_SYMBOL;
    }
    return res;
}

} // namespace

// ============================================================================
// RustSemanticAdapter Public Methods
// ============================================================================

void RustSemanticAdapter::SetProjectContext(const std::string& root_path, const std::string& files_dir) {
    root_path_ = root_path;
    files_dir_ = files_dir;
}

bool RustSemanticAdapter::ExtractFileDeclarations(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    FileIndexBatch& out_batch,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_rust())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    out_batch.has_parse_error = ts_node_has_error(root);
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    RustCrateModuleInfo mod_info = ComputeCrateAndModuleInfo(root_path_, rel_path);

    if (!mod_info.crate_name.empty()) {
        out_batch.meta_entries.emplace_back("rs_crate::" + mod_info.crate_name, mod_info.crate_prefix);
    }

    auto add_sym = [&](const std::string& usr, const std::string& name, SymbolKind kind,
                       const std::string& container, const std::string& sig, TSNode n) {
        if (name.empty() || ts_node_is_null(n)) return;
        SymbolRecord sr;
        sr.usr_key = usr;
        sr.name = name;
        sr.name_lower = common::FoldAsciiLower(name);
        sr.kind = kind;
        sr.container_name = container;
        sr.signature_hint = sig;
        sr.file_id = file_id;
        sr.is_definition = 1;
        FillNodeCoords(n, utf8_content, lit, sr.start_line, sr.start_col, sr.end_line, sr.end_col);
        out_batch.symbols.push_back(std::move(sr));
    };

    std::function<void(TSNode, const std::string&, const std::string&)> extract_mod =
        [&](TSNode container, const std::string& cur_mod_path, const std::string& cur_mod_dir) {
            out_batch.meta_entries.emplace_back("rs_mod::" + cur_mod_path, rel_path);

            RustModuleScope mod_scope;
            mod_scope.mod_path = cur_mod_path;
            mod_scope.crate_prefix = mod_info.crate_prefix;

            uint32_t cnt = ts_node_child_count(container);
            // Collect declared submodules first so `use sub::Item;` resolves locally
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_child(container, i);
                if (IsNodeType(ch, "mod_item")) {
                    std::string mn = NodeText(ts_node_child_by_field_name(ch, "name", 4), utf8_content);
                    if (!mn.empty()) mod_scope.declared_submods.insert(mn);
                }
            }

            std::vector<RustUseEntry> all_uses;
            std::string glob_reexports;

            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_child(container, i);
                if (!IsNodeType(ch, "use_declaration")) continue;
                std::vector<RustUseEntry> entries;
                CollectUseEntriesRec(ch, "", utf8_content, entries);
                bool is_pub = HasPubVisibility(ch, utf8_content);
                for (auto& e : entries) {
                    ResolvedPathTarget rt = ResolveRawRustPath(e.full_raw_path, mod_scope, nullptr);
                    if (!e.is_wildcard) {
                        mod_scope.bindings[e.local_name] = rt;
                        if (is_pub && rt.kind == ResolvedPathTarget::Kind::LOCAL_PATH) {
                            out_batch.meta_entries.emplace_back(
                                "rs_reexport::" + cur_mod_path + "::" + e.local_name,
                                rt.canonical_path);
                        }
                    } else if (is_pub && rt.kind == ResolvedPathTarget::Kind::LOCAL_PATH) {
                        glob_reexports += rt.canonical_path + "\n";
                    }
                    all_uses.push_back(std::move(e));
                }
            }

            if (!all_uses.empty()) {
                out_batch.meta_entries.emplace_back(
                    "rs_mod_uses::" + cur_mod_path, SerializeModuleUses(all_uses, mod_scope));
            }
            if (!glob_reexports.empty()) {
                out_batch.meta_entries.emplace_back(
                    "rs_reexport_glob::" + cur_mod_path, glob_reexports);
            }

            // Helper to compute tentative canonical type_usr in Phase A
            auto resolve_tentative_type_usr = [&](const std::string& raw_t, std::string& out_short) -> std::string {
                std::string clean = CleanRustTypePath(raw_t);
                out_short = LastPathSegment(clean);
                if (clean.empty()) return "";
                if (RustPrimitiveTypes().count(clean) > 0) {
                    return "rs::prim::" + clean;
                }
                if (clean.find("::") != std::string::npos) {
                    ResolvedPathTarget rt = ResolveRawRustPath(clean, mod_scope, nullptr);
                    size_t cc = rt.canonical_path.rfind("::");
                    if (cc != std::string::npos) {
                        return BuildTypeUsr(rt.canonical_path.substr(0, cc), rt.canonical_path.substr(cc + 2));
                    }
                } else {
                    auto bit = mod_scope.bindings.find(clean);
                    if (bit != mod_scope.bindings.end() &&
                        bit->second.kind == ResolvedPathTarget::Kind::LOCAL_PATH) {
                        size_t cc = bit->second.canonical_path.rfind("::");
                        if (cc != std::string::npos) {
                            return BuildTypeUsr(
                                bit->second.canonical_path.substr(0, cc),
                                bit->second.canonical_path.substr(cc + 2));
                        }
                    }
                }
                return BuildTypeUsr(cur_mod_path, out_short);
            };

            PendingAttrsInfo pending;
            for (uint32_t i = 0; i < cnt; ++i) {
                if (cancel_token.load(std::memory_order_relaxed)) return;
                TSNode ch = ts_node_child(container, i);
                const char* ct = ts_node_type(ch);
                if (!ct) continue;

                if (std::strcmp(ct, "attribute_item") == 0) {
                    AccumulateAttribute(ch, utf8_content, pending);
                    continue;
                }
                if (std::strcmp(ct, "line_comment") == 0 || std::strcmp(ct, "block_comment") == 0) {
                    continue;
                }

                PendingAttrsInfo attrs = std::move(pending);
                pending = PendingAttrsInfo{};

                if (std::strcmp(ct, "mod_item") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                    std::string mname = NodeText(nn, utf8_content);
                    if (mname.empty()) continue;
                    std::string child_mod = cur_mod_path + "::" + mname;

                    if (ts_node_is_null(body)) {
                        std::string cand1, cand2;
                        if (!attrs.path_override.empty()) {
                            cand1 = JoinRelPath(DirName(rel_path), attrs.path_override);
                        } else {
                            cand1 = JoinRelPath(cur_mod_dir, mname + ".rs");
                            cand2 = JoinRelPath(cur_mod_dir, mname + "/mod.rs");
                        }
                        if (!root_path_.empty()) {
                            bool added = false;
                            if (!cand1.empty()) {
                                auto st1 = vfs::ReadOnlyVfs::StatFileReadOnly(root_path_, cand1);
                                if (st1.exists && !st1.is_dir) {
                                    out_batch.file_deps.push_back(cand1);
                                    added = true;
                                }
                            }
                            if (!added && !cand2.empty()) {
                                auto st2 = vfs::ReadOnlyVfs::StatFileReadOnly(root_path_, cand2);
                                if (st2.exists && !st2.is_dir) {
                                    out_batch.file_deps.push_back(cand2);
                                    added = true;
                                }
                            }
                            if (!added && !cand1.empty()) {
                                out_batch.file_deps.push_back(cand1);
                            }
                        } else {
                            if (!cand1.empty()) out_batch.file_deps.push_back(cand1);
                            if (!cand2.empty()) out_batch.file_deps.push_back(cand2);
                        }
                    } else {
                        add_sym(BuildModUsr(child_mod), mname, SymbolKind::MODULE_OR_NAMESPACE,
                                cur_mod_path, "mod " + mname, nn);
                        extract_mod(body, child_mod, JoinRelPath(cur_mod_dir, mname));
                    }
                    continue;
                }

                if (std::strcmp(ct, "struct_item") == 0 || std::strcmp(ct, "union_item") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string tname = NodeText(nn, utf8_content);
                    std::string tusr = BuildTypeUsr(cur_mod_path, tname);
                    std::string kw = (std::strcmp(ct, "union_item") == 0) ? "union " : "struct ";
                    add_sym(tusr, tname, SymbolKind::STRUCT, cur_mod_path, kw + tname, nn);
                    out_batch.meta_entries.emplace_back("rs_type_mod::" + tusr, cur_mod_path);
                    if (!attrs.derives.empty()) {
                        out_batch.meta_entries.emplace_back("rs_derive::" + tusr, JoinCsv(attrs.derives));
                    }
                    TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                    if (IsNodeType(body, "field_declaration_list")) {
                        uint32_t bnc = ts_node_named_child_count(body);
                        for (uint32_t b = 0; b < bnc; ++b) {
                            TSNode fld = ts_node_named_child(body, b);
                            if (!IsNodeType(fld, "field_declaration")) continue;
                            TSNode fn = ts_node_child_by_field_name(fld, "name", 4);
                            TSNode ft = ts_node_child_by_field_name(fld, "type", 4);
                            std::string fname = NodeText(fn, utf8_content);
                            std::string ftype = Trim(NodeText(ft, utf8_content));
                            std::string fusr = BuildFieldUsr(tusr, fname);
                            add_sym(fusr, fname, SymbolKind::FIELD, tname, fname + ": " + ftype, fn);
                            if (!ftype.empty()) {
                                out_batch.meta_entries.emplace_back("rs_type::" + fusr, ftype);
                            }
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "enum_item") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string tname = NodeText(nn, utf8_content);
                    std::string tusr = BuildTypeUsr(cur_mod_path, tname);
                    add_sym(tusr, tname, SymbolKind::ENUM, cur_mod_path, "enum " + tname, nn);
                    out_batch.meta_entries.emplace_back("rs_type_mod::" + tusr, cur_mod_path);
                    if (!attrs.derives.empty()) {
                        out_batch.meta_entries.emplace_back("rs_derive::" + tusr, JoinCsv(attrs.derives));
                    }
                    TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                    if (!ts_node_is_null(body)) {
                        uint32_t bnc = ts_node_named_child_count(body);
                        for (uint32_t b = 0; b < bnc; ++b) {
                            TSNode ev = ts_node_named_child(body, b);
                            if (!IsNodeType(ev, "enum_variant")) continue;
                            TSNode vn = ts_node_child_by_field_name(ev, "name", 4);
                            std::string vname = NodeText(vn, utf8_content);
                            add_sym(BuildFieldUsr(tusr, vname), vname, SymbolKind::ENUM_MEMBER,
                                    tname, tname + "::" + vname, vn);
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "trait_item") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string tname = NodeText(nn, utf8_content);
                    std::string trait_usr = BuildTypeUsr(cur_mod_path, tname);
                    add_sym(trait_usr, tname, SymbolKind::TRAIT, cur_mod_path, "trait " + tname, nn);
                    out_batch.meta_entries.emplace_back("rs_type_mod::" + trait_usr, cur_mod_path);

                    TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                    if (!ts_node_is_null(body)) {
                        uint32_t bnc = ts_node_named_child_count(body);
                        for (uint32_t b = 0; b < bnc; ++b) {
                            TSNode mem = ts_node_named_child(body, b);
                            if (IsNodeType(mem, "function_signature_item") || IsNodeType(mem, "function_item")) {
                                TSNode mn = ts_node_child_by_field_name(mem, "name", 4);
                                TSNode params_n = ts_node_child_by_field_name(mem, "parameters", 10);
                                TSNode ret_n = ts_node_child_by_field_name(mem, "return_type", 11);
                                std::string mname = NodeText(mn, utf8_content);
                                std::string musr = BuildTraitMethodUsr(trait_usr, mname);
                                std::string ret_s = Trim(NodeText(ret_n, utf8_content));
                                std::string sig = "fn " + mname + Trim(NodeText(params_n, utf8_content)) +
                                                  (ret_s.empty() ? "" : (" -> " + ret_s));
                                add_sym(musr, mname, SymbolKind::METHOD, tname, sig, mn);
                                if (!ret_s.empty()) {
                                    out_batch.meta_entries.emplace_back("rs_ret::" + musr, ret_s);
                                }
                            } else if (IsNodeType(mem, "associated_type")) {
                                TSNode an = ts_node_child_by_field_name(mem, "name", 4);
                                std::string aname = NodeText(an, utf8_content);
                                add_sym(BuildTypeUsr(trait_usr, aname), aname, SymbolKind::TYPE_ALIAS,
                                        tname, "type " + aname, an);
                            } else if (IsNodeType(mem, "const_item")) {
                                TSNode cn = ts_node_child_by_field_name(mem, "name", 4);
                                std::string cname = NodeText(cn, utf8_content);
                                std::string ct_str = Trim(NodeText(ts_node_child_by_field_name(mem, "type", 4), utf8_content));
                                std::string cusr = BuildConstUsr(trait_usr, cname);
                                add_sym(cusr, cname, SymbolKind::CONSTANT, tname, "const " + cname + ": " + ct_str, cn);
                                if (!ct_str.empty()) out_batch.meta_entries.emplace_back("rs_type::" + cusr, ct_str);
                            }
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "type_item") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    std::string tname = NodeText(nn, utf8_content);
                    std::string target_s = Trim(NodeText(tn, utf8_content));
                    std::string tusr = BuildTypeUsr(cur_mod_path, tname);
                    add_sym(tusr, tname, SymbolKind::TYPE_ALIAS, cur_mod_path,
                            "type " + tname + " = " + target_s, nn);
                    out_batch.meta_entries.emplace_back("rs_type_mod::" + tusr, cur_mod_path);
                    if (!target_s.empty()) {
                        out_batch.meta_entries.emplace_back("rs_alias_target::" + tusr, target_s);
                    }
                    continue;
                }

                if (std::strcmp(ct, "impl_item") == 0) {
                    TSNode trait_n = ts_node_child_by_field_name(ch, "trait", 5);
                    TSNode type_n = ts_node_child_by_field_name(ch, "type", 4);
                    TSNode body_n = ts_node_child_by_field_name(ch, "body", 4);
                    if (ts_node_is_null(type_n) || ts_node_is_null(body_n)) continue;

                    std::string type_short;
                    std::string type_usr = resolve_tentative_type_usr(NodeText(type_n, utf8_content), type_short);
                    if (type_usr.empty()) continue;

                    bool has_trait = !ts_node_is_null(trait_n);
                    std::string trait_short = has_trait ? LastPathSegment(NodeText(trait_n, utf8_content)) : "";

                    uint32_t bnc = ts_node_named_child_count(body_n);
                    for (uint32_t b = 0; b < bnc; ++b) {
                        TSNode mem = ts_node_named_child(body_n, b);
                        if (IsNodeType(mem, "function_item")) {
                            TSNode mn = ts_node_child_by_field_name(mem, "name", 4);
                            TSNode params_n = ts_node_child_by_field_name(mem, "parameters", 10);
                            TSNode ret_n = ts_node_child_by_field_name(mem, "return_type", 11);
                            std::string mname = NodeText(mn, utf8_content);
                            std::string musr = has_trait
                                                   ? BuildImplMethodUsr(type_usr, trait_short, mname)
                                                   : BuildMethodUsr(type_usr, mname);
                            std::string ret_s = Trim(NodeText(ret_n, utf8_content));
                            std::string sig = "fn " + mname + Trim(NodeText(params_n, utf8_content)) +
                                              (ret_s.empty() ? "" : (" -> " + ret_s));
                            add_sym(musr, mname, SymbolKind::METHOD, type_short, sig, mn);
                            if (!ret_s.empty()) {
                                out_batch.meta_entries.emplace_back("rs_ret::" + musr, ret_s);
                            }
                        } else if (IsNodeType(mem, "const_item")) {
                            TSNode cn = ts_node_child_by_field_name(mem, "name", 4);
                            std::string cname = NodeText(cn, utf8_content);
                            std::string ct_str = Trim(NodeText(ts_node_child_by_field_name(mem, "type", 4), utf8_content));
                            std::string cusr = BuildConstUsr(type_usr, cname);
                            add_sym(cusr, cname, SymbolKind::CONSTANT, type_short, "const " + cname + ": " + ct_str, cn);
                            if (!ct_str.empty()) out_batch.meta_entries.emplace_back("rs_type::" + cusr, ct_str);
                        } else if (IsNodeType(mem, "type_item")) {
                            TSNode an = ts_node_child_by_field_name(mem, "name", 4);
                            std::string aname = NodeText(an, utf8_content);
                            add_sym(BuildTypeUsr(type_usr, aname), aname, SymbolKind::TYPE_ALIAS,
                                    type_short, "type " + aname, an);
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "function_item") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode params_n = ts_node_child_by_field_name(ch, "parameters", 10);
                    TSNode ret_n = ts_node_child_by_field_name(ch, "return_type", 11);
                    std::string fname = NodeText(nn, utf8_content);
                    std::string fusr = BuildFnUsr(cur_mod_path, fname);
                    std::string ret_s = Trim(NodeText(ret_n, utf8_content));
                    std::string sig = "fn " + fname + Trim(NodeText(params_n, utf8_content)) +
                                      (ret_s.empty() ? "" : (" -> " + ret_s));
                    add_sym(fusr, fname, SymbolKind::FUNCTION, cur_mod_path, sig, nn);
                    if (!ret_s.empty()) {
                        out_batch.meta_entries.emplace_back("rs_ret::" + fusr, ret_s);
                    }
                    continue;
                }

                if (std::strcmp(ct, "const_item") == 0 || std::strcmp(ct, "static_item") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    std::string cname = NodeText(nn, utf8_content);
                    std::string ctype = Trim(NodeText(tn, utf8_content));
                    std::string cusr = BuildConstUsr(cur_mod_path, cname);
                    std::string kw = (std::strcmp(ct, "static_item") == 0) ? "static " : "const ";
                    add_sym(cusr, cname, SymbolKind::CONSTANT, cur_mod_path, kw + cname + ": " + ctype, nn);
                    if (!ctype.empty()) {
                        out_batch.meta_entries.emplace_back("rs_type::" + cusr, ctype);
                    }
                    continue;
                }

                if (std::strcmp(ct, "macro_definition") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string mname = NodeText(nn, utf8_content);
                    std::string musr = BuildMacroUsr(cur_mod_path, mname);
                    add_sym(musr, mname, SymbolKind::MACRO, cur_mod_path, "macro_rules! " + mname, nn);
                    if (attrs.has_macro_export) {
                        out_batch.meta_entries.emplace_back(
                            "rs_macro_export::" + mod_info.crate_prefix + "::" + mname, musr);
                    }
                    continue;
                }
            }
        };

    extract_mod(root, mod_info.file_mod_path, mod_info.file_mod_dir);
    return !cancel_token.load(std::memory_order_relaxed);
}

bool RustSemanticAdapter::ResolveFileReferences(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    ISymbolLookupView& project_view,
    std::vector<ReferenceRecord>& out_refs,
    std::vector<TypeRelationRecord>& out_stage_b_relations,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_rust())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    RustCrateModuleInfo mod_info = ComputeCrateAndModuleInfo(root_path_, rel_path);
    RustFileContext ctx{rel_path, utf8_content, std::move(lit), project_view, std::move(mod_info)};

    RustBodyAnalyzer analyzer(file_id, ctx, true);
    analyzer.Analyze(root);
    out_refs = std::move(analyzer.refs);
    out_stage_b_relations = std::move(analyzer.stage_b_rels);
    return !cancel_token.load(std::memory_order_relaxed);
}

SemanticNavResponse RustSemanticAdapter::QueryDefinition(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    RustCursorResult cur = AnalyzeCursorInRust(
        root_path_, rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    switch (cur.outcome) {
        case RustCursorOutcome::NOT_A_SYMBOL:
        case RustCursorOutcome::NONE:
            resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
            resp.user_hint_message = kNotSymbolMsg;
            return resp;
        case RustCursorOutcome::EXTERNAL_CRATE:
            resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
            resp.user_hint_message = kExternalCrateMsg;
            return resp;
        case RustCursorOutcome::PROC_MACRO_OR_DERIVE:
            resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
            resp.user_hint_message = kProcMacroDeriveMsg;
            return resp;
        case RustCursorOutcome::DECL_SELF:
            resp.status = SemanticStatus::ALREADY_AT_DEFINITION;
            resp.user_hint_message = kAtDefMsg;
            return resp;
        case RustCursorOutcome::RESOLVED_LOCAL_VAR: {
            SemanticLocation loc;
            loc.rel_path = rel_path;
            loc.line = cur.local_target.decl_line;
            loc.start_col = cur.local_target.decl_start_col;
            loc.end_col = cur.local_target.decl_end_col;
            loc.kind = SymbolKind::VARIABLE;
            loc.container_name = FileStem(rel_path);
            loc.display_label = (cur.local_target.is_param ? "param " : "let ") + cur.local_target.name;
            resp.status = SemanticStatus::OK_SINGLE_TARGET;
            resp.locations.push_back(std::move(loc));
            return resp;
        }
        case RustCursorOutcome::RESOLVED_MODULE_FILE: {
            SemanticLocation loc;
            loc.rel_path = cur.target_mod_rel_path;
            loc.line = 1;
            loc.start_col = 0;
            loc.end_col = 0;
            loc.kind = SymbolKind::MODULE_OR_NAMESPACE;
            loc.display_label = "mod " + cur.symbol_name;
            resp.status = SemanticStatus::OK_SINGLE_TARGET;
            resp.locations.push_back(std::move(loc));
            return resp;
        }
        case RustCursorOutcome::RESOLVED_SYMBOL: {
            auto syms = view.FindSymbolsByUsr(cur.target_usr);
            if (syms.empty()) {
                resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
                resp.user_hint_message = kExternalCrateMsg;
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

SemanticNavResponse RustSemanticAdapter::QueryImplementation(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    RustCursorResult cur = AnalyzeCursorInRust(
        root_path_, rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == RustCursorOutcome::NOT_A_SYMBOL || cur.outcome == RustCursorOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    if (cur.outcome == RustCursorOutcome::EXTERNAL_CRATE) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = kExternalCrateMsg;
        return resp;
    }
    if (cur.outcome == RustCursorOutcome::PROC_MACRO_OR_DERIVE) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = kProcMacroDeriveMsg;
        return resp;
    }
    if (cur.target_usr.empty()) {
        resp.status = SemanticStatus::NO_IMPLEMENTATION_FOUND;
        resp.user_hint_message = kNoImplMsg;
        return resp;
    }

    const bool is_trait_method = (cur.target_usr.rfind("rs::trait_method::", 0) == 0);
    std::vector<TypeRelationRecord> rels =
        is_trait_method
            ? view.FindRelationsBySuper(cur.target_usr, static_cast<int>(RelationKind::OVERRIDES_METHOD))
            : view.FindRelationsBySuper(cur.target_usr, static_cast<int>(RelationKind::IMPLEMENTS));

    std::unordered_set<std::string> seen_locs;
    for (const auto& r : rels) {
        auto syms = view.FindSymbolsByUsr(r.sub_usr_key);
        for (const auto& s : syms) {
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

SemanticNavResponse RustSemanticAdapter::QueryReferences(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    RustCursorResult cur = AnalyzeCursorInRust(
        root_path_, rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == RustCursorOutcome::NOT_A_SYMBOL || cur.outcome == RustCursorOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    if (cur.outcome == RustCursorOutcome::EXTERNAL_CRATE) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = kExternalCrateMsg;
        return resp;
    }
    if (cur.outcome == RustCursorOutcome::PROC_MACRO_OR_DERIVE) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = kProcMacroDeriveMsg;
        return resp;
    }
    if (cur.outcome == RustCursorOutcome::RESOLVED_LOCAL_VAR ||
        (cur.outcome == RustCursorOutcome::DECL_SELF && cur.target_kind == SymbolKind::VARIABLE)) {
        resp.locations = std::move(cur.local_refs);
        resp.status = SemanticStatus::OK_REFERENCES_LIST;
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
