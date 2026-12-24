#include "semantic/python_semantic_adapter.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <queue>
#include <tree_sitter/api.h>
#include <unordered_map>
#include <unordered_set>

#include "common/project_scope.h"

extern "C" {
const TSLanguage* tree_sitter_python(void);
}

namespace codereader::semantic {

namespace {

constexpr const char* kDynamicMsg = "动态类型未标注，无法静态确证该属性或方法的目标";
constexpr const char* kExternalMsg = "目标定义位于外部依赖或标准库，当前项目无对应源码";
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

std::string UnquoteString(const std::string& raw) {
    std::string t = Trim(raw);
    if (t.size() >= 2 && (t[0] == 'r' || t[0] == 'R' || t[0] == 'u' || t[0] == 'U' ||
                          t[0] == 'f' || t[0] == 'F' || t[0] == 'b' || t[0] == 'B')) {
        t = t.substr(1);
    }
    if (t.size() >= 6 &&
        ((t.rfind("\"\"\"", 0) == 0 && t.compare(t.size() - 3, 3, "\"\"\"") == 0) ||
         (t.rfind("'''", 0) == 0 && t.compare(t.size() - 3, 3, "'''") == 0))) {
        return t.substr(3, t.size() - 6);
    }
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') ||
                          (t.front() == '\'' && t.back() == '\''))) {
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

bool IsAllUpperIdent(const std::string& s) {
    if (s.empty()) return false;
    bool has_alpha = false;
    for (char c : s) {
        if (c >= 'a' && c <= 'z') return false;
        if (c >= 'A' && c <= 'Z') has_alpha = true;
    }
    return has_alpha;
}

std::string StripPyExtension(const std::string& rel_path) {
    for (const char* ext : {".pyi", ".pyw", ".py"}) {
        size_t elen = std::strlen(ext);
        if (rel_path.size() >= elen && rel_path.compare(rel_path.size() - elen, elen, ext) == 0) {
            return rel_path.substr(0, rel_path.size() - elen);
        }
    }
    return rel_path;
}

void DeriveModuleNames(const std::string& rel_path, std::string& out_mod, std::string& out_mod_no_src) {
    std::string stem = StripPyExtension(rel_path);
    if (stem == "__init__") {
        stem.clear();
    } else if (stem.size() > 9 && stem.compare(stem.size() - 9, 9, "/__init__") == 0) {
        stem = stem.substr(0, stem.size() - 9);
    }
    out_mod = stem;
    std::replace(out_mod.begin(), out_mod.end(), '/', '.');

    out_mod_no_src.clear();
    if (out_mod.rfind("src.", 0) == 0 && out_mod.size() > 4) {
        out_mod_no_src = out_mod.substr(4);
    }
}

std::string ModuleShortName(const std::string& rel_path) {
    std::string mod;
    std::string mod_no_src;
    DeriveModuleNames(rel_path, mod, mod_no_src);
    if (mod.empty()) return "__init__";
    size_t dot = mod.find_last_of('.');
    return (dot == std::string::npos) ? mod : mod.substr(dot + 1);
}

std::vector<std::string> SplitStr(const std::string& s, char delim) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t d = s.find(delim, pos);
        if (d == std::string::npos) {
            std::string part = s.substr(pos);
            if (!part.empty()) out.push_back(std::move(part));
            break;
        }
        if (d > pos) out.push_back(s.substr(pos, d - pos));
        pos = d + 1;
    }
    return out;
}

std::string JoinStr(const std::vector<std::string>& parts, char delim) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back(delim);
        out += parts[i];
    }
    return out;
}

std::string ComputeRelativeModule(
    const std::string& current_rel_path,
    size_t dot_count,
    const std::string& opt_mod) {
    if (dot_count == 0) return opt_mod;
    size_t slash = current_rel_path.find_last_of('/');
    std::string dir_str = (slash == std::string::npos) ? "" : current_rel_path.substr(0, slash);
    std::vector<std::string> dir_parts = SplitStr(dir_str, '/');
    size_t up = dot_count - 1;
    if (up > dir_parts.size()) {
        return "";
    }
    dir_parts.resize(dir_parts.size() - up);
    std::string base = JoinStr(dir_parts, '.');
    if (opt_mod.empty()) return base;
    if (base.empty()) return opt_mod;
    return base + "." + opt_mod;
}

const std::unordered_set<std::string>& PyKeywords() {
    static const std::unordered_set<std::string> kWords = {
        "False", "None", "True", "and", "as", "assert", "async", "await",
        "break", "class", "continue", "def", "del", "elif", "else", "except",
        "finally", "for", "from", "global", "if", "import", "in", "is",
        "lambda", "nonlocal", "not", "or", "pass", "raise", "return", "try",
        "while", "with", "yield", "match", "case"
    };
    return kWords;
}

const std::unordered_set<std::string>& PyBuiltinTypes() {
    static const std::unordered_set<std::string> kTypes = {
        "int", "float", "str", "bool", "bytes", "bytearray", "memoryview",
        "list", "dict", "set", "frozenset", "tuple", "range", "slice",
        "complex", "object", "type", "None", "NoneType",
        "Exception", "BaseException", "ValueError", "TypeError", "KeyError",
        "IndexError", "RuntimeError", "AttributeError", "NotImplementedError",
        "StopIteration", "OSError", "IOError", "FileNotFoundError", "AssertionError",
        "LookupError", "ArithmeticError", "ZeroDivisionError", "ImportError",
        "ModuleNotFoundError", "NameError", "SyntaxError", "Warning"
    };
    return kTypes;
}

const std::unordered_set<std::string>& PyBuiltinFunctions() {
    static const std::unordered_set<std::string> kFns = {
        "abs", "aiter", "all", "anext", "any", "ascii", "bin", "bool", "breakpoint",
        "bytearray", "bytes", "callable", "chr", "classmethod", "compile", "complex",
        "delattr", "dict", "dir", "divmod", "enumerate", "eval", "exec", "filter",
        "float", "format", "frozenset", "getattr", "globals", "hasattr", "hash",
        "help", "hex", "id", "input", "int", "isinstance", "issubclass", "iter",
        "len", "list", "locals", "map", "max", "memoryview", "min", "next", "object",
        "oct", "open", "ord", "pow", "print", "property", "range", "repr",
        "reversed", "round", "set", "setattr", "slice", "sorted", "staticmethod",
        "str", "sum", "super", "tuple", "type", "vars", "zip", "__import__"
    };
    return kFns;
}

const std::unordered_set<std::string>& PyTypingWrappers() {
    static const std::unordered_set<std::string> kTyping = {
        "Optional", "Union", "Annotated", "Final", "ClassVar",
        "List", "Dict", "Set", "FrozenSet", "Tuple", "Sequence", "Mapping",
        "MutableMapping", "MutableSequence", "Iterable", "Iterator", "Generator",
        "Callable", "Type", "Literal", "Protocol", "Generic", "TypeVar",
        "Awaitable", "Coroutine", "AsyncIterable", "AsyncIterator", "Any"
    };
    return kTyping;
}

bool IsBuiltinOrTypingName(const std::string& name) {
    return PyBuiltinTypes().count(name) > 0 ||
           PyBuiltinFunctions().count(name) > 0 ||
           PyTypingWrappers().count(name) > 0;
}

// Extracts an unwrapped PEP 484 type string from a `type` or expression node.
// Returns:
// - "" or "Any" for dynamic/unknown types (e.g. `Any`, multi-branch `Union[A, B]`)
// - simple or dotted type name (e.g. "Service", "models.User")
std::string ExtractPep484TypeName(TSNode n, const std::string& src) {
    if (ts_node_is_null(n)) return "";
    if (IsNodeType(n, "type") || IsNodeType(n, "parenthesized_expression")) {
        if (ts_node_named_child_count(n) > 0) {
            return ExtractPep484TypeName(ts_node_named_child(n, 0), src);
        }
        return "";
    }
    if (IsNodeType(n, "string")) {
        std::string inner = Trim(UnquoteString(NodeText(n, src)));
        if (inner == "None" || inner == "Any") return inner;
        return inner;
    }
    if (IsNodeType(n, "identifier") || IsNodeType(n, "none")) {
        return NodeText(n, src);
    }
    if (IsNodeType(n, "attribute") || IsNodeType(n, "member_type")) {
        return Trim(NodeText(n, src));
    }
    if (IsNodeType(n, "union_type") || IsNodeType(n, "binary_operator")) {
        if (IsNodeType(n, "binary_operator")) {
            TSNode op = ts_node_child_by_field_name(n, "operator", 8);
            if (NodeText(op, src) != "|") return "";
        }
        std::vector<std::string> branches;
        std::function<void(TSNode)> collect_union = [&](TSNode u) {
            if (ts_node_is_null(u)) return;
            if (IsNodeType(u, "type") && ts_node_named_child_count(u) > 0) {
                u = ts_node_named_child(u, 0);
            }
            if (IsNodeType(u, "union_type")) {
                uint32_t cnt = ts_node_named_child_count(u);
                for (uint32_t i = 0; i < cnt; ++i) collect_union(ts_node_named_child(u, i));
                return;
            }
            if (IsNodeType(u, "binary_operator")) {
                TSNode op = ts_node_child_by_field_name(u, "operator", 8);
                if (NodeText(op, src) == "|") {
                    collect_union(ts_node_child_by_field_name(u, "left", 4));
                    collect_union(ts_node_child_by_field_name(u, "right", 5));
                    return;
                }
            }
            std::string b = ExtractPep484TypeName(u, src);
            if (!b.empty() && b != "None" && b != "NoneType") {
                branches.push_back(b);
            }
        };
        collect_union(n);
        if (branches.size() == 1) return branches[0];
        return "";
    }
    if (IsNodeType(n, "generic_type") || IsNodeType(n, "subscript")) {
        std::string outer;
        std::vector<TSNode> args;
        if (IsNodeType(n, "generic_type")) {
            uint32_t cnt = ts_node_named_child_count(n);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_named_child(n, i);
                if (IsNodeType(ch, "type_parameter")) {
                    uint32_t acnt = ts_node_named_child_count(ch);
                    for (uint32_t j = 0; j < acnt; ++j) {
                        args.push_back(ts_node_named_child(ch, j));
                    }
                } else if (outer.empty()) {
                    outer = Trim(NodeText(ch, src));
                }
            }
        } else {
            TSNode val = ts_node_child_by_field_name(n, "value", 5);
            outer = Trim(NodeText(val, src));
            uint32_t cnt = ts_node_child_count(n);
            for (uint32_t i = 0; i < cnt; ++i) {
                const char* fn = ts_node_field_name_for_child(n, i);
                if (fn && std::strcmp(fn, "subscript") == 0) {
                    args.push_back(ts_node_child(n, i));
                }
            }
        }
        std::string short_outer = outer;
        if (short_outer.rfind("typing.", 0) == 0) {
            short_outer = short_outer.substr(7);
        }
        if ((short_outer == "Optional" || short_outer == "Annotated" ||
             short_outer == "Final" || short_outer == "ClassVar") && !args.empty()) {
            return ExtractPep484TypeName(args[0], src);
        }
        if (short_outer == "Union") {
            std::vector<std::string> non_none;
            for (TSNode a : args) {
                std::string an = ExtractPep484TypeName(a, src);
                if (!an.empty() && an != "None" && an != "NoneType") {
                    non_none.push_back(an);
                }
            }
            if (non_none.size() == 1) return non_none[0];
            return "";
        }
        return outer;
    }
    return "";
}

std::string BuildFunctionSigHint(TSNode fn_node, const std::string& name, const std::string& src) {
    std::string sig = "def " + name;
    TSNode params = ts_node_child_by_field_name(fn_node, "parameters", 10);
    sig += ts_node_is_null(params) ? "()" : Trim(NodeText(params, src));
    TSNode ret = ts_node_child_by_field_name(fn_node, "return_type", 11);
    if (!ts_node_is_null(ret)) {
        sig += " -> " + Trim(NodeText(ret, src));
    }
    return sig;
}

std::string ClassUsr(const std::string& rel_path, const std::string& cls_qual) {
    return "py::class::" + rel_path + "::" + cls_qual;
}

std::string MethodUsr(const std::string& rel_path, const std::string& cls_qual, const std::string& mname) {
    return "py::method::" + rel_path + "::" + cls_qual + "::" + mname;
}

std::string AttrUsr(const std::string& rel_path, const std::string& cls_qual, const std::string& aname) {
    return "py::attr::" + rel_path + "::" + cls_qual + "::" + aname;
}

std::string FuncUsr(const std::string& rel_path, const std::string& fname) {
    return "py::fn::" + rel_path + "::" + fname;
}

std::string VarUsr(const std::string& rel_path, const std::string& vname) {
    return "py::var::" + rel_path + "::" + vname;
}

std::string ModUsr(const std::string& rel_path) {
    return "py::mod::" + rel_path;
}

bool SplitClassUsr(const std::string& usr, std::string& out_rel, std::string& out_cls_qual) {
    const std::string prefix = "py::class::";
    if (usr.rfind(prefix, 0) != 0) return false;
    std::string rest = usr.substr(prefix.size());
    size_t sep = rest.find("::");
    if (sep == std::string::npos) return false;
    out_rel = rest.substr(0, sep);
    out_cls_qual = rest.substr(sep + 2);
    return !out_rel.empty() && !out_cls_qual.empty();
}

// Forward declarations for type resolution
struct PyType {
    enum class Kind {
        DYNAMIC_UNKNOWN = 0,
        PROJECT_CLASS,
        PROJECT_MODULE,
        PROJECT_PACKAGE_PREFIX,
        PROJECT_CALLABLE_FN,
        EXTERNAL_OR_BUILTIN
    };
    Kind kind = Kind::DYNAMIC_UNKNOWN;
    std::string usr_or_name;
    std::string rel_path;
    std::string dotted_mod;
    bool is_class_ref = false;
};

struct PyLocalBinding {
    std::string name;
    PyType type;
    uint32_t decl_line = 1;
    uint32_t decl_start_col = 0;
    uint32_t decl_end_col = 0;
    bool is_param = false;
};

struct PyFileContext {
    std::string rel_path;
    std::string src;
    LineIndexTable lit;
    ISymbolLookupView& view;
};

std::string ResolveModuleRelPath(const std::string& dotted_mod, ISymbolLookupView& view) {
    if (dotted_mod.empty()) return "";
    std::string rp = view.GetMetaValue("py_mod::" + dotted_mod);
    if (!rp.empty()) return rp;
    rp = view.GetMetaValue("py_mod::src." + dotted_mod);
    if (!rp.empty()) return rp;

    std::string path_form = dotted_mod;
    std::replace(path_form.begin(), path_form.end(), '.', '/');
    FileRecord fr;
    for (const std::string& cand : {
             path_form + ".py",
             path_form + "/__init__.py",
             "src/" + path_form + ".py",
             "src/" + path_form + "/__init__.py",
             path_form + ".pyi",
             path_form + "/__init__.pyi"}) {
        if (view.GetFileByRelPath(cand, fr)) {
            return fr.rel_path;
        }
    }
    return "";
}

bool IsProjectPackagePrefix(const std::string& dotted_prefix, ISymbolLookupView& view) {
    if (dotted_prefix.empty()) return false;
    if (!ResolveModuleRelPath(dotted_prefix, view).empty()) return true;
    if (!view.FindMetaByPrefix("py_mod::" + dotted_prefix + ".").empty()) return true;
    if (!view.FindMetaByPrefix("py_mod::src." + dotted_prefix + ".").empty()) return true;
    return false;
}

bool FindModuleLevelSymbol(
    const std::string& mod_rel_path,
    const std::string& sym_name,
    ISymbolLookupView& view,
    SymbolRecord& out_sym) {
    if (mod_rel_path.empty() || sym_name.empty()) return false;
    for (const std::string& cand_usr : {
             ClassUsr(mod_rel_path, sym_name),
             FuncUsr(mod_rel_path, sym_name),
             VarUsr(mod_rel_path, sym_name)}) {
        auto syms = view.FindSymbolsByUsr(cand_usr);
        if (!syms.empty()) {
            out_sym = syms.front();
            return true;
        }
    }
    return false;
}

PyType SymbolToPyType(const SymbolRecord& sym, bool as_value = true) {
    if (sym.kind == SymbolKind::CLASS) {
        return {PyType::Kind::PROJECT_CLASS, sym.usr_key, sym.rel_path, "", as_value};
    }
    if (sym.kind == SymbolKind::FUNCTION) {
        return {PyType::Kind::PROJECT_CALLABLE_FN, sym.usr_key, sym.rel_path, "", false};
    }
    if (sym.kind == SymbolKind::MODULE_OR_NAMESPACE) {
        std::string m;
        std::string ms;
        DeriveModuleNames(sym.rel_path, m, ms);
        return {PyType::Kind::PROJECT_MODULE, sym.usr_key, sym.rel_path, m, false};
    }
    return {PyType::Kind::DYNAMIC_UNKNOWN, sym.usr_key, sym.rel_path, "", false};
}

// Resolves an imported name stored via `py_imp::<rel_path>::<local_name>`
// Returns true if `local_name` has an import entry in `owner_rel_path`.
bool ResolveImportMeta(
    const std::string& owner_rel_path,
    const std::string& local_name,
    ISymbolLookupView& view,
    PyType& out_type,
    std::string& out_target_usr,
    SymbolKind& out_target_kind,
    int depth = 0) {
    if (depth > 3) return false;
    std::string spec = view.GetMetaValue("py_imp::" + owner_rel_path + "::" + local_name);
    if (spec.empty()) return false;

    if (spec.rfind("mod|", 0) == 0) {
        std::string mod_dotted = spec.substr(4);
        std::string mod_rel = ResolveModuleRelPath(mod_dotted, view);
        if (!mod_rel.empty()) {
            out_target_usr = ModUsr(mod_rel);
            out_target_kind = SymbolKind::MODULE_OR_NAMESPACE;
            out_type = {PyType::Kind::PROJECT_MODULE, out_target_usr, mod_rel, mod_dotted, false};
            return true;
        }
        if (IsProjectPackagePrefix(mod_dotted, view)) {
            out_target_usr.clear();
            out_target_kind = SymbolKind::MODULE_OR_NAMESPACE;
            out_type = {PyType::Kind::PROJECT_PACKAGE_PREFIX, mod_dotted, "", mod_dotted, false};
            return true;
        }
        out_type = {PyType::Kind::EXTERNAL_OR_BUILTIN, mod_dotted, "", mod_dotted, false};
        out_target_usr.clear();
        return true;
    }

    if (spec.rfind("sym|", 0) == 0) {
        std::string rest = spec.substr(4);
        size_t sep = rest.find('|');
        if (sep == std::string::npos) return false;
        std::string mod_dotted = rest.substr(0, sep);
        std::string orig_sym = rest.substr(sep + 1);

        std::string mod_rel = ResolveModuleRelPath(mod_dotted, view);
        if (!mod_rel.empty()) {
            SymbolRecord sym;
            if (FindModuleLevelSymbol(mod_rel, orig_sym, view, sym)) {
                out_target_usr = sym.usr_key;
                out_target_kind = sym.kind;
                out_type = SymbolToPyType(sym, true);
                return true;
            }
            // Follow one hop if re-exported in target module (e.g. __init__.py)
            if (ResolveImportMeta(mod_rel, orig_sym, view, out_type, out_target_usr, out_target_kind, depth + 1)) {
                return true;
            }
        }

        // Could be submodule: `from pkg import service` -> `pkg.service`
        std::string sub_mod = mod_dotted.empty() ? orig_sym : (mod_dotted + "." + orig_sym);
        std::string sub_rel = ResolveModuleRelPath(sub_mod, view);
        if (!sub_rel.empty()) {
            out_target_usr = ModUsr(sub_rel);
            out_target_kind = SymbolKind::MODULE_OR_NAMESPACE;
            out_type = {PyType::Kind::PROJECT_MODULE, out_target_usr, sub_rel, sub_mod, false};
            return true;
        }
        if (IsProjectPackagePrefix(sub_mod, view)) {
            out_target_usr.clear();
            out_target_kind = SymbolKind::MODULE_OR_NAMESPACE;
            out_type = {PyType::Kind::PROJECT_PACKAGE_PREFIX, sub_mod, "", sub_mod, false};
            return true;
        }

        if (mod_rel.empty()) {
            out_type = {PyType::Kind::EXTERNAL_OR_BUILTIN, sub_mod, "", sub_mod, false};
            out_target_usr.clear();
            return true;
        }
        // Module exists in project, symbol not found inside it -> dynamic/unresolved
        out_type = {PyType::Kind::DYNAMIC_UNKNOWN, orig_sym, "", "", false};
        out_target_usr.clear();
        return true;
    }

    return false;
}

PyType ResolveTypeNameInFile(
    const std::string& raw_type_name,
    const std::string& owner_rel_path,
    ISymbolLookupView& view,
    int depth = 0);

PyType ResolveMetaStoredType(
    const std::string& meta_val,
    const std::string& owner_rel_path,
    ISymbolLookupView& view,
    int depth = 0) {
    if (meta_val.empty() || depth > 4) {
        return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
    }
    if (meta_val.rfind("call|", 0) == 0) {
        std::string callee = meta_val.substr(5);
        PyType t = ResolveTypeNameInFile(callee, owner_rel_path, view, depth + 1);
        if (t.kind == PyType::Kind::PROJECT_CLASS) {
            t.is_class_ref = false;
            return t;
        }
        if (t.kind == PyType::Kind::PROJECT_CALLABLE_FN) {
            std::string ret_raw = view.GetMetaValue("py_ret::" + t.usr_or_name);
            return ResolveMetaStoredType(ret_raw, t.rel_path, view, depth + 1);
        }
        if (t.kind == PyType::Kind::EXTERNAL_OR_BUILTIN) {
            return t;
        }
        return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
    }
    return ResolveTypeNameInFile(meta_val, owner_rel_path, view, depth + 1);
}

PyType ResolveTypeNameInFile(
    const std::string& raw_type_name,
    const std::string& owner_rel_path,
    ISymbolLookupView& view,
    int depth) {
    std::string t = Trim(raw_type_name);
    if (t.empty() || t == "Any" || t == "typing.Any" || depth > 4) {
        return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
    }

    // Handle dotted type like `models.User` or `pkg.models.User`
    size_t dot = t.find('.');
    if (dot != std::string::npos) {
        auto parts = SplitStr(t, '.');
        if (parts.empty()) return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
        PyType cur;
        std::string dummy_usr;
        SymbolKind dummy_kind = SymbolKind::CLASS;
        if (!ResolveImportMeta(owner_rel_path, parts[0], view, cur, dummy_usr, dummy_kind)) {
            if (IsBuiltinOrTypingName(parts[0])) {
                return {PyType::Kind::EXTERNAL_OR_BUILTIN, t, "", "", false};
            }
            return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
        }
        for (size_t i = 1; i < parts.size(); ++i) {
            if (cur.kind == PyType::Kind::EXTERNAL_OR_BUILTIN) {
                return cur;
            }
            if (cur.kind == PyType::Kind::PROJECT_MODULE) {
                SymbolRecord sym;
                if (FindModuleLevelSymbol(cur.rel_path, parts[i], view, sym)) {
                    cur = SymbolToPyType(sym, true);
                    continue;
                }
                std::string sub_mod = cur.dotted_mod.empty() ? parts[i] : (cur.dotted_mod + "." + parts[i]);
                std::string sub_rel = ResolveModuleRelPath(sub_mod, view);
                if (!sub_rel.empty()) {
                    cur = {PyType::Kind::PROJECT_MODULE, ModUsr(sub_rel), sub_rel, sub_mod, false};
                    continue;
                }
                if (IsProjectPackagePrefix(sub_mod, view)) {
                    cur = {PyType::Kind::PROJECT_PACKAGE_PREFIX, sub_mod, "", sub_mod, false};
                    continue;
                }
                return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
            }
            if (cur.kind == PyType::Kind::PROJECT_PACKAGE_PREFIX) {
                std::string sub_mod = cur.dotted_mod + "." + parts[i];
                std::string sub_rel = ResolveModuleRelPath(sub_mod, view);
                if (!sub_rel.empty()) {
                    cur = {PyType::Kind::PROJECT_MODULE, ModUsr(sub_rel), sub_rel, sub_mod, false};
                    continue;
                }
                if (IsProjectPackagePrefix(sub_mod, view)) {
                    cur = {PyType::Kind::PROJECT_PACKAGE_PREFIX, sub_mod, "", sub_mod, false};
                    continue;
                }
                return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
            }
            if (cur.kind == PyType::Kind::PROJECT_CLASS) {
                std::string crel, cqual;
                if (SplitClassUsr(cur.usr_or_name, crel, cqual)) {
                    auto nested = view.FindSymbolsByUsr(ClassUsr(crel, cqual + "." + parts[i]));
                    if (!nested.empty()) {
                        cur = SymbolToPyType(nested.front(), true);
                        continue;
                    }
                }
                return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
            }
            return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
        }
        if (cur.kind == PyType::Kind::PROJECT_CLASS) cur.is_class_ref = false;
        return cur;
    }

    // 1. Same-file class
    auto same_cls = view.FindSymbolsByUsr(ClassUsr(owner_rel_path, t));
    if (!same_cls.empty()) {
        return {PyType::Kind::PROJECT_CLASS, same_cls.front().usr_key, owner_rel_path, "", false};
    }

    // 2. Imported symbol in owner_rel_path
    PyType imp_type;
    std::string imp_usr;
    SymbolKind imp_kind = SymbolKind::CLASS;
    if (ResolveImportMeta(owner_rel_path, t, view, imp_type, imp_usr, imp_kind)) {
        if (imp_type.kind == PyType::Kind::PROJECT_CLASS) {
            imp_type.is_class_ref = false;
            return imp_type;
        }
        if (imp_type.kind == PyType::Kind::EXTERNAL_OR_BUILTIN) {
            return imp_type;
        }
        return imp_type;
    }

    // 3. Builtin type
    if (IsBuiltinOrTypingName(t)) {
        return {PyType::Kind::EXTERNAL_OR_BUILTIN, t, "", "", false};
    }

    return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
}

// Collects ordered MRO-style ancestor class USRs (starting with start_class_usr)
std::vector<std::string> CollectClassAncestors(
    const std::string& start_class_usr,
    ISymbolLookupView& view,
    bool& out_has_external_base) {
    std::vector<std::string> chain;
    std::unordered_set<std::string> visited;
    out_has_external_base = false;
    if (start_class_usr.empty()) return chain;

    std::queue<std::string> q;
    q.push(start_class_usr);
    visited.insert(start_class_usr);

    while (!q.empty()) {
        std::string cur = q.front();
        q.pop();
        chain.push_back(cur);

        auto rels = view.FindRelationsBySub(cur);
        for (const auto& r : rels) {
            if (r.relation_kind != RelationKind::EXTENDS) continue;
            std::string sup = r.super_usr_key;
            if (sup.rfind("py_raw_base::", 0) == 0) {
                std::string rest = sup.substr(13);
                size_t sep = rest.find("::");
                if (sep == std::string::npos) continue;
                std::string owner_rel = rest.substr(0, sep);
                std::string base_name = rest.substr(sep + 2);
                PyType bt = ResolveTypeNameInFile(base_name, owner_rel, view);
                if (bt.kind == PyType::Kind::PROJECT_CLASS) {
                    sup = bt.usr_or_name;
                } else if (bt.kind == PyType::Kind::EXTERNAL_OR_BUILTIN) {
                    out_has_external_base = true;
                    continue;
                } else {
                    continue;
                }
            } else if (sup.rfind("py_ext::", 0) == 0) {
                out_has_external_base = true;
                continue;
            }
            if (sup.rfind("py::class::", 0) == 0 && visited.insert(sup).second) {
                q.push(sup);
            }
        }
    }
    return chain;
}

bool FindMemberInClassHierarchy(
    const std::string& class_usr,
    const std::string& member_name,
    ISymbolLookupView& view,
    SymbolRecord& out_sym,
    bool& out_has_external_base) {
    auto ancestors = CollectClassAncestors(class_usr, view, out_has_external_base);
    for (const auto& anc : ancestors) {
        std::string crel, cqual;
        if (!SplitClassUsr(anc, crel, cqual)) continue;
        for (const std::string& cand : {
                 MethodUsr(crel, cqual, member_name),
                 AttrUsr(crel, cqual, member_name),
                 ClassUsr(crel, cqual + "." + member_name)}) {
            auto syms = view.FindSymbolsByUsr(cand);
            if (!syms.empty()) {
                out_sym = syms.front();
                return true;
            }
        }
    }
    return false;
}

PyType ResolveCallableReturnType(const SymbolRecord& sym, ISymbolLookupView& view) {
    if (sym.kind == SymbolKind::CLASS) {
        return {PyType::Kind::PROJECT_CLASS, sym.usr_key, sym.rel_path, "", false};
    }
    std::string ret_raw = view.GetMetaValue("py_ret::" + sym.usr_key);
    if (ret_raw.empty()) {
        return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
    }
    return ResolveMetaStoredType(ret_raw, sym.rel_path, view);
}

PyType ResolveAttributeValueType(const SymbolRecord& sym, ISymbolLookupView& view) {
    if (sym.kind == SymbolKind::CLASS) {
        return {PyType::Kind::PROJECT_CLASS, sym.usr_key, sym.rel_path, "", true};
    }
    if (sym.kind == SymbolKind::METHOD) {
        // @property attribute access
        if (view.GetMetaValue("py_prop::" + sym.usr_key) == "1") {
            return ResolveCallableReturnType(sym, view);
        }
        return {PyType::Kind::DYNAMIC_UNKNOWN, sym.usr_key, sym.rel_path, "", false};
    }
    std::string raw = view.GetMetaValue("py_type::" + sym.usr_key);
    if (raw.empty()) {
        return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
    }
    return ResolveMetaStoredType(raw, sym.rel_path, view);
}

enum class PyResolutionOutcome {
    NONE = 0,
    DECL_SELF,
    RESOLVED_SYMBOL,
    RESOLVED_LOCAL_VAR,
    DYNAMIC_UNKNOWN,
    EXTERNAL_DEPENDENCY,
    NOT_A_SYMBOL
};

struct PyCursorResult {
    PyResolutionOutcome outcome = PyResolutionOutcome::NONE;
    std::string symbol_name;
    std::string target_usr;
    SymbolKind target_kind = SymbolKind::FUNCTION;
    PyLocalBinding local_target;
    std::vector<SemanticLocation> local_refs;
};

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

TSNode FindNodeAtByte(TSNode root, uint32_t byte_pos) {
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

bool IsNonSymbolTokenNode(TSNode node, const std::string& src) {
    if (ts_node_is_null(node)) return true;
    const char* t = ts_node_type(node);
    if (!t) return true;
    if (std::strcmp(t, "comment") == 0 ||
        std::strcmp(t, "string") == 0 ||
        std::strcmp(t, "string_start") == 0 ||
        std::strcmp(t, "string_content") == 0 ||
        std::strcmp(t, "string_end") == 0 ||
        std::strcmp(t, "escape_sequence") == 0 ||
        std::strcmp(t, "interpolation") == 0 ||
        std::strcmp(t, "integer") == 0 ||
        std::strcmp(t, "float") == 0 ||
        std::strcmp(t, "true") == 0 ||
        std::strcmp(t, "false") == 0 ||
        std::strcmp(t, "none") == 0 ||
        std::strcmp(t, "ellipsis") == 0) {
        return true;
    }
    if (!ts_node_is_named(node)) return true;
    std::string txt = NodeText(node, src);
    if (PyKeywords().count(txt) > 0) return true;
    return std::strcmp(t, "identifier") != 0;
}

// Unified CST walker for Phase B reference extraction and interactive cursor resolution
class PyBodyAnalyzer {
public:
    PyBodyAnalyzer(
        int64_t file_id,
        const PyFileContext& ctx,
        bool collect_refs,
        uint32_t query_byte = UINT32_MAX)
        : file_id_(file_id), ctx_(ctx), collect_refs_(collect_refs), query_byte_(query_byte) {}

    std::vector<ReferenceRecord> refs;
    PyCursorResult cursor_res;

    void Analyze(TSNode root) {
        // Load existing symbols in this file so we can distinguish self.attr definitions from usages
        if (file_id_ > 0) {
            auto my_syms = ctx_.view.FindSymbolsInFile(file_id_);
            for (const auto& s : my_syms) {
                def_pos_by_usr_[s.usr_key] = {s.start_line, s.start_col};
            }
        } else {
            FileRecord fr;
            if (ctx_.view.GetFileByRelPath(ctx_.rel_path, fr)) {
                auto my_syms = ctx_.view.FindSymbolsInFile(fr.file_id);
                for (const auto& s : my_syms) {
                    def_pos_by_usr_[s.usr_key] = {s.start_line, s.start_col};
                }
            }
        }
        WalkBlock(root, "", "", false);
    }

private:
    int64_t file_id_;
    const PyFileContext& ctx_;
    bool collect_refs_;
    uint32_t query_byte_;
    std::vector<PyLocalBinding> locals_;
    std::unordered_map<std::string, std::unordered_map<std::string, PyType>> class_attr_overrides_;
    std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> def_pos_by_usr_;

    bool HitsCursor(TSNode n) const {
        if (query_byte_ == UINT32_MAX || ts_node_is_null(n)) return false;
        return ts_node_start_byte(n) <= query_byte_ && query_byte_ < ts_node_end_byte(n);
    }

    bool IsExactDefPos(TSNode id_node, const std::string& usr) const {
        auto it = def_pos_by_usr_.find(usr);
        if (it == def_pos_by_usr_.end()) return false;
        uint32_t sl = 1, sc = 0, el = 1, ec = 0;
        FillNodeCoords(id_node, ctx_.src, ctx_.lit, sl, sc, el, ec);
        return sl == it->second.first && sc == it->second.second;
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

    void SetLocalBinding(const std::string& name, const PyType& type, TSNode id_node, bool is_param) {
        for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
            if (it->name == name) {
                it->type = type;
                return;
            }
        }
        PyLocalBinding b;
        b.name = name;
        b.type = type;
        b.is_param = is_param;
        if (!ts_node_is_null(id_node)) {
            uint32_t el = 1;
            FillNodeCoords(id_node, ctx_.src, ctx_.lit, b.decl_line, b.decl_start_col, el, b.decl_end_col);
        }
        locals_.push_back(std::move(b));
    }

    const PyLocalBinding* FindLocal(const std::string& name) const {
        for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
            if (it->name == name) return &(*it);
        }
        return nullptr;
    }

    PyType ResolveIdentifierType(
        const std::string& name,
        const std::string& cur_cls_usr,
        bool inside_func) {
        if (inside_func) {
            if (const PyLocalBinding* lb = FindLocal(name)) {
                return lb->type;
            }
        }
        // Check module-level symbol in current file
        SymbolRecord mod_sym;
        if (FindModuleLevelSymbol(ctx_.rel_path, name, ctx_.view, mod_sym)) {
            if (mod_sym.kind == SymbolKind::VARIABLE || mod_sym.kind == SymbolKind::CONSTANT) {
                return ResolveAttributeValueType(mod_sym, ctx_.view);
            }
            return SymbolToPyType(mod_sym, true);
        }
        // Check imports in current file
        PyType imp_t;
        std::string imp_usr;
        SymbolKind imp_kind = SymbolKind::CLASS;
        if (ResolveImportMeta(ctx_.rel_path, name, ctx_.view, imp_t, imp_usr, imp_kind)) {
            return imp_t;
        }
        // Check builtins
        if (IsBuiltinOrTypingName(name)) {
            return {PyType::Kind::EXTERNAL_OR_BUILTIN, name, "", "", false};
        }
        (void)cur_cls_usr;
        return {PyType::Kind::DYNAMIC_UNKNOWN, name, "", "", false};
    }

    PyType EvaluateExprType(TSNode expr, const std::string& cur_cls_usr, bool inside_func) {
        if (ts_node_is_null(expr)) return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
        const char* t = ts_node_type(expr);
        if (!t) return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};

        if (std::strcmp(t, "parenthesized_expression") == 0) {
            if (ts_node_named_child_count(expr) > 0) {
                return EvaluateExprType(ts_node_named_child(expr, 0), cur_cls_usr, inside_func);
            }
            return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
        }
        if (std::strcmp(t, "integer") == 0) return {PyType::Kind::EXTERNAL_OR_BUILTIN, "int", "", "", false};
        if (std::strcmp(t, "float") == 0) return {PyType::Kind::EXTERNAL_OR_BUILTIN, "float", "", "", false};
        if (std::strcmp(t, "string") == 0 || std::strcmp(t, "concatenated_string") == 0) {
            return {PyType::Kind::EXTERNAL_OR_BUILTIN, "str", "", "", false};
        }
        if (std::strcmp(t, "true") == 0 || std::strcmp(t, "false") == 0) {
            return {PyType::Kind::EXTERNAL_OR_BUILTIN, "bool", "", "", false};
        }
        if (std::strcmp(t, "list") == 0 || std::strcmp(t, "list_comprehension") == 0) {
            return {PyType::Kind::EXTERNAL_OR_BUILTIN, "list", "", "", false};
        }
        if (std::strcmp(t, "dictionary") == 0 || std::strcmp(t, "dictionary_comprehension") == 0) {
            return {PyType::Kind::EXTERNAL_OR_BUILTIN, "dict", "", "", false};
        }
        if (std::strcmp(t, "set") == 0 || std::strcmp(t, "set_comprehension") == 0) {
            return {PyType::Kind::EXTERNAL_OR_BUILTIN, "set", "", "", false};
        }
        if (std::strcmp(t, "tuple") == 0) {
            return {PyType::Kind::EXTERNAL_OR_BUILTIN, "tuple", "", "", false};
        }
        if (std::strcmp(t, "identifier") == 0) {
            return ResolveIdentifierType(NodeText(expr, ctx_.src), cur_cls_usr, inside_func);
        }

        if (std::strcmp(t, "attribute") == 0) {
            TSNode obj = ts_node_child_by_field_name(expr, "object", 6);
            TSNode attr = ts_node_child_by_field_name(expr, "attribute", 9);
            std::string attr_name = NodeText(attr, ctx_.src);
            PyType obj_t = EvaluateExprType(obj, cur_cls_usr, inside_func);

            if (obj_t.kind == PyType::Kind::EXTERNAL_OR_BUILTIN) {
                return obj_t;
            }
            if (obj_t.kind == PyType::Kind::PROJECT_MODULE) {
                SymbolRecord sym;
                if (FindModuleLevelSymbol(obj_t.rel_path, attr_name, ctx_.view, sym)) {
                    if (sym.kind == SymbolKind::VARIABLE || sym.kind == SymbolKind::CONSTANT) {
                        return ResolveAttributeValueType(sym, ctx_.view);
                    }
                    return SymbolToPyType(sym, true);
                }
                std::string sub_mod = obj_t.dotted_mod.empty() ? attr_name : (obj_t.dotted_mod + "." + attr_name);
                std::string sub_rel = ResolveModuleRelPath(sub_mod, ctx_.view);
                if (!sub_rel.empty()) {
                    return {PyType::Kind::PROJECT_MODULE, ModUsr(sub_rel), sub_rel, sub_mod, false};
                }
                if (IsProjectPackagePrefix(sub_mod, ctx_.view)) {
                    return {PyType::Kind::PROJECT_PACKAGE_PREFIX, sub_mod, "", sub_mod, false};
                }
                return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
            }
            if (obj_t.kind == PyType::Kind::PROJECT_PACKAGE_PREFIX) {
                std::string sub_mod = obj_t.dotted_mod + "." + attr_name;
                std::string sub_rel = ResolveModuleRelPath(sub_mod, ctx_.view);
                if (!sub_rel.empty()) {
                    return {PyType::Kind::PROJECT_MODULE, ModUsr(sub_rel), sub_rel, sub_mod, false};
                }
                if (IsProjectPackagePrefix(sub_mod, ctx_.view)) {
                    return {PyType::Kind::PROJECT_PACKAGE_PREFIX, sub_mod, "", sub_mod, false};
                }
                return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
            }
            if (obj_t.kind == PyType::Kind::PROJECT_CLASS) {
                // Check in-method self.attr assignment overrides first
                if (IsNodeType(obj, "identifier") && NodeText(obj, ctx_.src) == "self" && !cur_cls_usr.empty()) {
                    auto cit = class_attr_overrides_.find(cur_cls_usr);
                    if (cit != class_attr_overrides_.end()) {
                        auto ait = cit->second.find(attr_name);
                        if (ait != cit->second.end() && ait->second.kind != PyType::Kind::DYNAMIC_UNKNOWN) {
                            return ait->second;
                        }
                    }
                }
                SymbolRecord mem;
                bool has_ext = false;
                if (FindMemberInClassHierarchy(obj_t.usr_or_name, attr_name, ctx_.view, mem, has_ext)) {
                    if (mem.kind == SymbolKind::METHOD) {
                        if (ctx_.view.GetMetaValue("py_prop::" + mem.usr_key) == "1") {
                            return ResolveCallableReturnType(mem, ctx_.view);
                        }
                        return {PyType::Kind::PROJECT_CALLABLE_FN, mem.usr_key, mem.rel_path, "", false};
                    }
                    return ResolveAttributeValueType(mem, ctx_.view);
                }
                if (has_ext) return {PyType::Kind::EXTERNAL_OR_BUILTIN, attr_name, "", "", false};
            }
            return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
        }

        if (std::strcmp(t, "call") == 0) {
            TSNode fn = ts_node_child_by_field_name(expr, "function", 8);
            if (IsNodeType(fn, "identifier") && NodeText(fn, ctx_.src) == "super" && !cur_cls_usr.empty()) {
                bool has_ext = false;
                auto ancs = CollectClassAncestors(cur_cls_usr, ctx_.view, has_ext);
                if (ancs.size() > 1) {
                    std::string pre, pq;
                    SplitClassUsr(ancs[1], pre, pq);
                    return {PyType::Kind::PROJECT_CLASS, ancs[1], pre, "", false};
                }
                if (has_ext) {
                    return {PyType::Kind::EXTERNAL_OR_BUILTIN, "super", "", "", false};
                }
                return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
            }
            PyType fn_t = EvaluateExprType(fn, cur_cls_usr, inside_func);
            if (fn_t.kind == PyType::Kind::PROJECT_CLASS) {
                fn_t.is_class_ref = false;
                return fn_t;
            }
            if (fn_t.kind == PyType::Kind::PROJECT_CALLABLE_FN) {
                auto syms = ctx_.view.FindSymbolsByUsr(fn_t.usr_or_name);
                if (!syms.empty()) {
                    return ResolveCallableReturnType(syms.front(), ctx_.view);
                }
            }
            if (fn_t.kind == PyType::Kind::EXTERNAL_OR_BUILTIN) {
                return fn_t;
            }
            return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
        }

        return {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
    }

    // Walks type annotation AST nodes to emit TYPE references & support cursor navigation
    void WalkTypeNode(TSNode node, const std::string& cur_cls_usr, bool inside_func) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "identifier") == 0) {
            std::string name = NodeText(node, ctx_.src);
            bool hit = HitsCursor(node);
            if (name == "Any" || PyTypingWrappers().count(name) > 0 || PyBuiltinTypes().count(name) > 0) {
                if (hit) {
                    cursor_res.outcome = PyResolutionOutcome::EXTERNAL_DEPENDENCY;
                    cursor_res.symbol_name = name;
                }
                return;
            }
            SymbolRecord mod_sym;
            if (FindModuleLevelSymbol(ctx_.rel_path, name, ctx_.view, mod_sym)) {
                EmitRef(node, mod_sym.usr_key, RefKind::READ_OR_TYPE_REF);
                if (hit) {
                    cursor_res.outcome = IsExactDefPos(node, mod_sym.usr_key)
                                             ? PyResolutionOutcome::DECL_SELF
                                             : PyResolutionOutcome::RESOLVED_SYMBOL;
                    cursor_res.symbol_name = name;
                    cursor_res.target_usr = mod_sym.usr_key;
                    cursor_res.target_kind = mod_sym.kind;
                }
                return;
            }
            PyType imp_t;
            std::string imp_usr;
            SymbolKind imp_kind = SymbolKind::CLASS;
            if (ResolveImportMeta(ctx_.rel_path, name, ctx_.view, imp_t, imp_usr, imp_kind)) {
                if (!imp_usr.empty()) {
                    EmitRef(node, imp_usr, RefKind::READ_OR_TYPE_REF);
                    if (hit) {
                        cursor_res.outcome = PyResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = name;
                        cursor_res.target_usr = imp_usr;
                        cursor_res.target_kind = imp_kind;
                    }
                } else if (imp_t.kind == PyType::Kind::EXTERNAL_OR_BUILTIN && hit) {
                    cursor_res.outcome = PyResolutionOutcome::EXTERNAL_DEPENDENCY;
                    cursor_res.symbol_name = name;
                }
                return;
            }
            return;
        }

        if (std::strcmp(t, "attribute") == 0 || std::strcmp(t, "member_type") == 0) {
            WalkExpression(node, cur_cls_usr, inside_func, RefKind::READ_OR_TYPE_REF);
            return;
        }

        if (std::strcmp(t, "generic_type") == 0 || std::strcmp(t, "subscript") == 0) {
            uint32_t cnt = ts_node_named_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_named_child(node, i);
                if (std::strcmp(t, "generic_type") == 0 && i == 0) {
                    std::string oname = NodeText(ch, ctx_.src);
                    if (PyTypingWrappers().count(oname) > 0 || PyBuiltinTypes().count(oname) > 0) {
                        if (HitsCursor(ch)) {
                            cursor_res.outcome = PyResolutionOutcome::EXTERNAL_DEPENDENCY;
                            cursor_res.symbol_name = oname;
                        }
                        continue;
                    }
                }
                WalkTypeNode(ch, cur_cls_usr, inside_func);
            }
            return;
        }

        uint32_t cnt = ts_node_named_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkTypeNode(ts_node_named_child(node, i), cur_cls_usr, inside_func);
        }
    }

    void WalkExpression(
        TSNode node,
        const std::string& cur_cls_usr,
        bool inside_func,
        RefKind default_rk = RefKind::READ_OR_TYPE_REF) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "attribute") == 0 || std::strcmp(t, "member_type") == 0) {
            TSNode obj = ts_node_child_by_field_name(node, "object", 6);
            TSNode attr = ts_node_child_by_field_name(node, "attribute", 9);
            if (ts_node_is_null(obj) && ts_node_named_child_count(node) >= 2) {
                obj = ts_node_named_child(node, 0);
                attr = ts_node_named_child(node, 1);
            }
            WalkExpression(obj, cur_cls_usr, inside_func, RefKind::READ_OR_TYPE_REF);

            if (ts_node_is_null(attr)) return;
            std::string attr_name = NodeText(attr, ctx_.src);
            bool hit = HitsCursor(attr);
            PyType obj_t = EvaluateExprType(obj, cur_cls_usr, inside_func);

            if (obj_t.kind == PyType::Kind::DYNAMIC_UNKNOWN) {
                if (hit) {
                    cursor_res.outcome = PyResolutionOutcome::DYNAMIC_UNKNOWN;
                    cursor_res.symbol_name = attr_name;
                }
                return;
            }
            if (obj_t.kind == PyType::Kind::EXTERNAL_OR_BUILTIN) {
                if (hit) {
                    cursor_res.outcome = PyResolutionOutcome::EXTERNAL_DEPENDENCY;
                    cursor_res.symbol_name = attr_name;
                }
                return;
            }
            if (obj_t.kind == PyType::Kind::PROJECT_MODULE) {
                SymbolRecord sym;
                if (FindModuleLevelSymbol(obj_t.rel_path, attr_name, ctx_.view, sym)) {
                    EmitRef(attr, sym.usr_key, default_rk);
                    if (hit) {
                        cursor_res.outcome = IsExactDefPos(attr, sym.usr_key)
                                                 ? PyResolutionOutcome::DECL_SELF
                                                 : PyResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = attr_name;
                        cursor_res.target_usr = sym.usr_key;
                        cursor_res.target_kind = sym.kind;
                    }
                    return;
                }
                std::string sub_mod = obj_t.dotted_mod.empty() ? attr_name : (obj_t.dotted_mod + "." + attr_name);
                std::string sub_rel = ResolveModuleRelPath(sub_mod, ctx_.view);
                if (!sub_rel.empty()) {
                    std::string musr = ModUsr(sub_rel);
                    EmitRef(attr, musr, default_rk);
                    if (hit) {
                        cursor_res.outcome = PyResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = attr_name;
                        cursor_res.target_usr = musr;
                        cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                    }
                    return;
                }
                if (hit) {
                    cursor_res.outcome = PyResolutionOutcome::DYNAMIC_UNKNOWN;
                    cursor_res.symbol_name = attr_name;
                }
                return;
            }
            if (obj_t.kind == PyType::Kind::PROJECT_PACKAGE_PREFIX) {
                std::string sub_mod = obj_t.dotted_mod + "." + attr_name;
                std::string sub_rel = ResolveModuleRelPath(sub_mod, ctx_.view);
                if (!sub_rel.empty()) {
                    std::string musr = ModUsr(sub_rel);
                    EmitRef(attr, musr, default_rk);
                    if (hit) {
                        cursor_res.outcome = PyResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = attr_name;
                        cursor_res.target_usr = musr;
                        cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                    }
                    return;
                }
                if (hit) {
                    cursor_res.outcome = PyResolutionOutcome::DYNAMIC_UNKNOWN;
                    cursor_res.symbol_name = attr_name;
                }
                return;
            }
            if (obj_t.kind == PyType::Kind::PROJECT_CLASS) {
                SymbolRecord mem;
                bool has_ext = false;
                if (FindMemberInClassHierarchy(obj_t.usr_or_name, attr_name, ctx_.view, mem, has_ext)) {
                    bool is_def = IsExactDefPos(attr, mem.usr_key);
                    if (!is_def) {
                        EmitRef(attr, mem.usr_key, default_rk);
                    }
                    if (hit) {
                        cursor_res.outcome = is_def ? PyResolutionOutcome::DECL_SELF
                                                    : PyResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = attr_name;
                        cursor_res.target_usr = mem.usr_key;
                        cursor_res.target_kind = mem.kind;
                    }
                    return;
                }
                if (hit) {
                    cursor_res.outcome = has_ext ? PyResolutionOutcome::EXTERNAL_DEPENDENCY
                                                 : PyResolutionOutcome::DYNAMIC_UNKNOWN;
                    cursor_res.symbol_name = attr_name;
                }
                return;
            }
            return;
        }

        if (std::strcmp(t, "call") == 0) {
            TSNode fn = ts_node_child_by_field_name(node, "function", 8);
            WalkExpression(fn, cur_cls_usr, inside_func, RefKind::CALL_INVOCATION);
            TSNode args = ts_node_child_by_field_name(node, "arguments", 9);
            if (!ts_node_is_null(args)) {
                WalkExpression(args, cur_cls_usr, inside_func, RefKind::READ_OR_TYPE_REF);
            }
            return;
        }

        if (std::strcmp(t, "keyword_argument") == 0) {
            TSNode val = ts_node_child_by_field_name(node, "value", 5);
            if (!ts_node_is_null(val)) {
                WalkExpression(val, cur_cls_usr, inside_func, RefKind::READ_OR_TYPE_REF);
            }
            return;
        }

        if (std::strcmp(t, "identifier") == 0) {
            std::string name = NodeText(node, ctx_.src);
            bool hit = HitsCursor(node);
            if (inside_func) {
                if (const PyLocalBinding* lb = FindLocal(name)) {
                    if (hit) {
                        uint32_t sl = 1, sc = 0, el = 1, ec = 0;
                        FillNodeCoords(node, ctx_.src, ctx_.lit, sl, sc, el, ec);
                        if (sl == lb->decl_line && sc == lb->decl_start_col) {
                            cursor_res.outcome = PyResolutionOutcome::DECL_SELF;
                        } else {
                            cursor_res.outcome = PyResolutionOutcome::RESOLVED_LOCAL_VAR;
                        }
                        cursor_res.symbol_name = name;
                        cursor_res.local_target = *lb;
                    }
                    return;
                }
            }
            SymbolRecord mod_sym;
            if (FindModuleLevelSymbol(ctx_.rel_path, name, ctx_.view, mod_sym)) {
                bool is_def = IsExactDefPos(node, mod_sym.usr_key);
                if (!is_def) {
                    EmitRef(node, mod_sym.usr_key, default_rk);
                }
                if (hit) {
                    cursor_res.outcome = is_def ? PyResolutionOutcome::DECL_SELF
                                                : PyResolutionOutcome::RESOLVED_SYMBOL;
                    cursor_res.symbol_name = name;
                    cursor_res.target_usr = mod_sym.usr_key;
                    cursor_res.target_kind = mod_sym.kind;
                }
                return;
            }
            PyType imp_t;
            std::string imp_usr;
            SymbolKind imp_kind = SymbolKind::CLASS;
            if (ResolveImportMeta(ctx_.rel_path, name, ctx_.view, imp_t, imp_usr, imp_kind)) {
                if (!imp_usr.empty()) {
                    EmitRef(node, imp_usr, default_rk);
                    if (hit) {
                        cursor_res.outcome = PyResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = name;
                        cursor_res.target_usr = imp_usr;
                        cursor_res.target_kind = imp_kind;
                    }
                } else if (hit) {
                    cursor_res.outcome = (imp_t.kind == PyType::Kind::EXTERNAL_OR_BUILTIN)
                                             ? PyResolutionOutcome::EXTERNAL_DEPENDENCY
                                             : PyResolutionOutcome::DYNAMIC_UNKNOWN;
                    cursor_res.symbol_name = name;
                }
                return;
            }
            if (IsBuiltinOrTypingName(name)) {
                if (hit) {
                    cursor_res.outcome = PyResolutionOutcome::EXTERNAL_DEPENDENCY;
                    cursor_res.symbol_name = name;
                }
                return;
            }
            if (hit) {
                cursor_res.outcome = PyResolutionOutcome::DYNAMIC_UNKNOWN;
                cursor_res.symbol_name = name;
            }
            return;
        }

        uint32_t cnt = ts_node_named_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkExpression(ts_node_named_child(node, i), cur_cls_usr, inside_func, RefKind::READ_OR_TYPE_REF);
        }
    }

    void HandleImportStatement(TSNode stmt) {
        uint32_t cnt = ts_node_child_count(stmt);
        for (uint32_t i = 0; i < cnt; ++i) {
            const char* fn = ts_node_field_name_for_child(stmt, i);
            if (!fn || std::strcmp(fn, "name") != 0) continue;
            TSNode item = ts_node_child(stmt, i);
            TSNode mod_node = item;
            TSNode alias_node{};
            if (IsNodeType(item, "aliased_import")) {
                mod_node = ts_node_child_by_field_name(item, "name", 4);
                alias_node = ts_node_child_by_field_name(item, "alias", 5);
            }
            std::string mod_dotted = Trim(NodeText(mod_node, ctx_.src));
            std::string mod_rel = ResolveModuleRelPath(mod_dotted, ctx_.view);

            if (!mod_rel.empty()) {
                std::string musr = ModUsr(mod_rel);
                if (!ts_node_is_null(mod_node)) {
                    EmitRef(mod_node, musr, RefKind::READ_OR_TYPE_REF);
                    if (HitsCursor(mod_node)) {
                        cursor_res.outcome = PyResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = mod_dotted;
                        cursor_res.target_usr = musr;
                        cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                    }
                }
                if (!ts_node_is_null(alias_node) && HitsCursor(alias_node)) {
                    cursor_res.outcome = PyResolutionOutcome::RESOLVED_SYMBOL;
                    cursor_res.symbol_name = NodeText(alias_node, ctx_.src);
                    cursor_res.target_usr = musr;
                    cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                }
            } else if (HitsCursor(item)) {
                cursor_res.outcome = PyResolutionOutcome::EXTERNAL_DEPENDENCY;
                cursor_res.symbol_name = HitsCursor(alias_node) ? NodeText(alias_node, ctx_.src) : mod_dotted;
            }
        }
    }

    void HandleImportFromStatement(TSNode stmt) {
        TSNode mod_field = ts_node_child_by_field_name(stmt, "module_name", 11);
        std::string mod_dotted;
        if (IsNodeType(mod_field, "relative_import")) {
            size_t dot_count = 0;
            std::string opt_mod;
            uint32_t mcnt = ts_node_named_child_count(mod_field);
            for (uint32_t i = 0; i < mcnt; ++i) {
                TSNode mc = ts_node_named_child(mod_field, i);
                if (IsNodeType(mc, "import_prefix")) {
                    std::string ptxt = NodeText(mc, ctx_.src);
                    for (char ch : ptxt) {
                        if (ch == '.') dot_count++;
                    }
                } else if (IsNodeType(mc, "dotted_name")) {
                    opt_mod = Trim(NodeText(mc, ctx_.src));
                }
            }
            mod_dotted = ComputeRelativeModule(ctx_.rel_path, dot_count, opt_mod);
        } else {
            mod_dotted = Trim(NodeText(mod_field, ctx_.src));
        }

        std::string mod_rel = ResolveModuleRelPath(mod_dotted, ctx_.view);
        if (!ts_node_is_null(mod_field) && HitsCursor(mod_field)) {
            if (!mod_rel.empty()) {
                cursor_res.outcome = PyResolutionOutcome::RESOLVED_SYMBOL;
                cursor_res.symbol_name = mod_dotted;
                cursor_res.target_usr = ModUsr(mod_rel);
                cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
            } else {
                cursor_res.outcome = PyResolutionOutcome::EXTERNAL_DEPENDENCY;
                cursor_res.symbol_name = mod_dotted;
            }
            return;
        }
        if (!mod_rel.empty() && !ts_node_is_null(mod_field)) {
            EmitRef(mod_field, ModUsr(mod_rel), RefKind::READ_OR_TYPE_REF);
        }

        uint32_t cnt = ts_node_child_count(stmt);
        for (uint32_t i = 0; i < cnt; ++i) {
            const char* fn = ts_node_field_name_for_child(stmt, i);
            if (!fn || std::strcmp(fn, "name") != 0) continue;
            TSNode item = ts_node_child(stmt, i);
            TSNode sym_node = item;
            TSNode alias_node{};
            if (IsNodeType(item, "aliased_import")) {
                sym_node = ts_node_child_by_field_name(item, "name", 4);
                alias_node = ts_node_child_by_field_name(item, "alias", 5);
            }
            std::string sym_name = Trim(NodeText(sym_node, ctx_.src));
            std::string local_name = ts_node_is_null(alias_node) ? sym_name : Trim(NodeText(alias_node, ctx_.src));

            PyType imp_t;
            std::string imp_usr;
            SymbolKind imp_kind = SymbolKind::CLASS;
            bool ok = ResolveImportMeta(ctx_.rel_path, local_name, ctx_.view, imp_t, imp_usr, imp_kind);
            if (ok && !imp_usr.empty()) {
                EmitRef(sym_node, imp_usr, RefKind::READ_OR_TYPE_REF);
                if (HitsCursor(sym_node) || HitsCursor(alias_node)) {
                    cursor_res.outcome = PyResolutionOutcome::RESOLVED_SYMBOL;
                    cursor_res.symbol_name = HitsCursor(alias_node) ? local_name : sym_name;
                    cursor_res.target_usr = imp_usr;
                    cursor_res.target_kind = imp_kind;
                }
            } else if (HitsCursor(sym_node) || HitsCursor(alias_node)) {
                cursor_res.outcome = (imp_t.kind == PyType::Kind::EXTERNAL_OR_BUILTIN || mod_rel.empty())
                                         ? PyResolutionOutcome::EXTERNAL_DEPENDENCY
                                         : PyResolutionOutcome::DYNAMIC_UNKNOWN;
                cursor_res.symbol_name = HitsCursor(alias_node) ? local_name : sym_name;
            }
        }
    }

    void WalkAssignment(TSNode assign_node, const std::string& cur_cls_usr, bool inside_func) {
        TSNode left = ts_node_child_by_field_name(assign_node, "left", 4);
        TSNode type_n = ts_node_child_by_field_name(assign_node, "type", 4);
        TSNode right = ts_node_child_by_field_name(assign_node, "right", 5);

        if (!ts_node_is_null(type_n)) {
            WalkTypeNode(type_n, cur_cls_usr, inside_func);
        }
        if (!ts_node_is_null(right)) {
            WalkExpression(right, cur_cls_usr, inside_func, RefKind::READ_OR_TYPE_REF);
        }

        PyType val_type{PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};
        if (!ts_node_is_null(type_n)) {
            std::string tname = ExtractPep484TypeName(type_n, ctx_.src);
            val_type = ResolveTypeNameInFile(tname, ctx_.rel_path, ctx_.view);
        } else if (!ts_node_is_null(right)) {
            val_type = EvaluateExprType(right, cur_cls_usr, inside_func);
        }

        if (IsNodeType(left, "identifier")) {
            std::string vname = NodeText(left, ctx_.src);
            if (inside_func) {
                bool is_rebind = (FindLocal(vname) != nullptr);
                if (HitsCursor(left)) {
                    SetLocalBinding(vname, val_type, left, false);
                    const PyLocalBinding* lb = FindLocal(vname);
                    uint32_t sl = 1, sc = 0, el = 1, ec = 0;
                    FillNodeCoords(left, ctx_.src, ctx_.lit, sl, sc, el, ec);
                    cursor_res.outcome = (lb && sl == lb->decl_line && sc == lb->decl_start_col)
                                             ? PyResolutionOutcome::DECL_SELF
                                             : PyResolutionOutcome::RESOLVED_LOCAL_VAR;
                    cursor_res.symbol_name = vname;
                    if (lb) cursor_res.local_target = *lb;
                    (void)is_rebind;
                } else {
                    SetLocalBinding(vname, val_type, left, false);
                }
            } else {
                // Module-level or class-body variable/attr
                WalkExpression(left, cur_cls_usr, inside_func, RefKind::READ_OR_TYPE_REF);
            }
        } else if (IsNodeType(left, "attribute")) {
            if (!cur_cls_usr.empty() && inside_func) {
                TSNode obj = ts_node_child_by_field_name(left, "object", 6);
                TSNode attr = ts_node_child_by_field_name(left, "attribute", 9);
                if (IsNodeType(obj, "identifier") && NodeText(obj, ctx_.src) == "self" && !ts_node_is_null(attr)) {
                    if (val_type.kind != PyType::Kind::DYNAMIC_UNKNOWN) {
                        class_attr_overrides_[cur_cls_usr][NodeText(attr, ctx_.src)] = val_type;
                    }
                }
            }
            WalkExpression(left, cur_cls_usr, inside_func, RefKind::READ_OR_TYPE_REF);
        } else if (!ts_node_is_null(left)) {
            // Tuple / pattern unpacking -> bind individual identifiers as DYNAMIC_UNKNOWN
            std::function<void(TSNode)> bind_pat = [&](TSNode pat) {
                if (ts_node_is_null(pat)) return;
                if (IsNodeType(pat, "identifier")) {
                    if (inside_func) {
                        SetLocalBinding(NodeText(pat, ctx_.src),
                                        {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false}, pat, false);
                        if (HitsCursor(pat)) {
                            const PyLocalBinding* lb = FindLocal(NodeText(pat, ctx_.src));
                            cursor_res.outcome = PyResolutionOutcome::DECL_SELF;
                            cursor_res.symbol_name = NodeText(pat, ctx_.src);
                            if (lb) cursor_res.local_target = *lb;
                        }
                    }
                    return;
                }
                uint32_t cnt = ts_node_named_child_count(pat);
                for (uint32_t i = 0; i < cnt; ++i) bind_pat(ts_node_named_child(pat, i));
            };
            bind_pat(left);
        }
    }

    void WalkFunctionDef(
        TSNode fn_node,
        const std::string& cur_cls_usr,
        const std::string& cur_cls_qual,
        bool is_classmethod,
        bool is_staticmethod) {
        TSNode name_n = ts_node_child_by_field_name(fn_node, "name", 4);
        std::string fname = NodeText(name_n, ctx_.src);
        std::string fn_usr = cur_cls_qual.empty()
                                 ? FuncUsr(ctx_.rel_path, fname)
                                 : MethodUsr(ctx_.rel_path, cur_cls_qual, fname);

        if (!ts_node_is_null(name_n) && HitsCursor(name_n)) {
            cursor_res.outcome = PyResolutionOutcome::DECL_SELF;
            cursor_res.symbol_name = fname;
            cursor_res.target_usr = fn_usr;
            cursor_res.target_kind = cur_cls_qual.empty() ? SymbolKind::FUNCTION : SymbolKind::METHOD;
        }

        size_t saved_locals = locals_.size();
        TSNode params = ts_node_child_by_field_name(fn_node, "parameters", 10);
        if (!ts_node_is_null(params)) {
            uint32_t pcnt = ts_node_named_child_count(params);
            uint32_t param_idx = 0;
            for (uint32_t i = 0; i < pcnt; ++i) {
                TSNode p = ts_node_named_child(params, i);
                if (IsNodeType(p, "positional_separator") || IsNodeType(p, "keyword_separator")) continue;

                TSNode pid{};
                PyType ptype{PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false};

                if (IsNodeType(p, "identifier")) {
                    pid = p;
                    std::string pname = NodeText(pid, ctx_.src);
                    if (!cur_cls_usr.empty() && param_idx == 0 && !is_staticmethod) {
                        if (pname == "self") {
                            ptype = {PyType::Kind::PROJECT_CLASS, cur_cls_usr, ctx_.rel_path, "", false};
                        } else if (pname == "cls" && is_classmethod) {
                            ptype = {PyType::Kind::PROJECT_CLASS, cur_cls_usr, ctx_.rel_path, "", true};
                        }
                    }
                } else if (IsNodeType(p, "default_parameter")) {
                    pid = ts_node_child_by_field_name(p, "name", 4);
                    TSNode pval = ts_node_child_by_field_name(p, "value", 5);
                    if (!ts_node_is_null(pval)) WalkExpression(pval, cur_cls_usr, true);
                } else if (IsNodeType(p, "typed_parameter")) {
                    TSNode pt = ts_node_child_by_field_name(p, "type", 4);
                    for (uint32_t c = 0; c < ts_node_named_child_count(p); ++c) {
                        TSNode ch = ts_node_named_child(p, c);
                        if (IsNodeType(ch, "identifier")) {
                            pid = ch;
                            break;
                        }
                    }
                    if (!ts_node_is_null(pt)) {
                        WalkTypeNode(pt, cur_cls_usr, true);
                        std::string tname = ExtractPep484TypeName(pt, ctx_.src);
                        ptype = ResolveTypeNameInFile(tname, ctx_.rel_path, ctx_.view);
                    }
                } else if (IsNodeType(p, "typed_default_parameter")) {
                    pid = ts_node_child_by_field_name(p, "name", 4);
                    TSNode pt = ts_node_child_by_field_name(p, "type", 4);
                    TSNode pval = ts_node_child_by_field_name(p, "value", 5);
                    if (!ts_node_is_null(pt)) {
                        WalkTypeNode(pt, cur_cls_usr, true);
                        std::string tname = ExtractPep484TypeName(pt, ctx_.src);
                        ptype = ResolveTypeNameInFile(tname, ctx_.rel_path, ctx_.view);
                    }
                    if (!ts_node_is_null(pval)) WalkExpression(pval, cur_cls_usr, true);
                } else if (IsNodeType(p, "list_splat_pattern") || IsNodeType(p, "dictionary_splat_pattern")) {
                    if (ts_node_named_child_count(p) > 0) {
                        TSNode ch = ts_node_named_child(p, 0);
                        if (IsNodeType(ch, "identifier")) pid = ch;
                    }
                }

                if (!ts_node_is_null(pid)) {
                    SetLocalBinding(NodeText(pid, ctx_.src), ptype, pid, true);
                    if (HitsCursor(pid)) {
                        const PyLocalBinding* lb = FindLocal(NodeText(pid, ctx_.src));
                        cursor_res.outcome = PyResolutionOutcome::DECL_SELF;
                        cursor_res.symbol_name = NodeText(pid, ctx_.src);
                        if (lb) cursor_res.local_target = *lb;
                    }
                }
                param_idx++;
            }
        }

        TSNode ret_n = ts_node_child_by_field_name(fn_node, "return_type", 11);
        if (!ts_node_is_null(ret_n)) {
            WalkTypeNode(ret_n, cur_cls_usr, true);
        }

        TSNode body_n = ts_node_child_by_field_name(fn_node, "body", 4);
        if (!ts_node_is_null(body_n)) {
            WalkBlock(body_n, cur_cls_usr, cur_cls_qual, true);
        }
        locals_.resize(saved_locals);
    }

    void WalkClassDef(TSNode cls_node, const std::string& parent_cls_qual) {
        TSNode name_n = ts_node_child_by_field_name(cls_node, "name", 4);
        std::string cname = NodeText(name_n, ctx_.src);
        std::string cls_qual = parent_cls_qual.empty() ? cname : (parent_cls_qual + "." + cname);
        std::string cls_usr = ClassUsr(ctx_.rel_path, cls_qual);

        if (!ts_node_is_null(name_n) && HitsCursor(name_n)) {
            cursor_res.outcome = PyResolutionOutcome::DECL_SELF;
            cursor_res.symbol_name = cname;
            cursor_res.target_usr = cls_usr;
            cursor_res.target_kind = SymbolKind::CLASS;
        }

        TSNode supers = ts_node_child_by_field_name(cls_node, "superclasses", 12);
        if (!ts_node_is_null(supers)) {
            uint32_t cnt = ts_node_named_child_count(supers);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_named_child(supers, i);
                if (IsNodeType(ch, "keyword_argument")) {
                    TSNode kv = ts_node_child_by_field_name(ch, "value", 5);
                    if (!ts_node_is_null(kv)) WalkExpression(kv, "", false, RefKind::READ_OR_TYPE_REF);
                } else {
                    WalkExpression(ch, "", false, RefKind::INHERIT_REF);
                }
            }
        }

        TSNode body_n = ts_node_child_by_field_name(cls_node, "body", 4);
        if (!ts_node_is_null(body_n)) {
            WalkBlock(body_n, cls_usr, cls_qual, false);
        }
    }

    void WalkBlock(TSNode node, const std::string& cur_cls_usr, const std::string& cur_cls_qual, bool inside_func) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "import_statement") == 0) {
            HandleImportStatement(node);
            return;
        }
        if (std::strcmp(t, "import_from_statement") == 0) {
            HandleImportFromStatement(node);
            return;
        }
        if (std::strcmp(t, "decorated_definition") == 0) {
            bool is_cls_m = false;
            bool is_stat_m = false;
            uint32_t cnt = ts_node_named_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_named_child(node, i);
                if (IsNodeType(ch, "decorator")) {
                    std::string dtxt = Trim(NodeText(ch, ctx_.src));
                    if (dtxt == "@classmethod") is_cls_m = true;
                    else if (dtxt == "@staticmethod") is_stat_m = true;
                    if (ts_node_named_child_count(ch) > 0) {
                        WalkExpression(ts_node_named_child(ch, 0), cur_cls_usr, inside_func);
                    }
                }
            }
            TSNode def_n = ts_node_child_by_field_name(node, "definition", 10);
            if (IsNodeType(def_n, "function_definition")) {
                WalkFunctionDef(def_n, cur_cls_usr, cur_cls_qual, is_cls_m, is_stat_m);
            } else if (IsNodeType(def_n, "class_definition")) {
                WalkClassDef(def_n, cur_cls_qual);
            }
            return;
        }
        if (std::strcmp(t, "class_definition") == 0) {
            WalkClassDef(node, cur_cls_qual);
            return;
        }
        if (std::strcmp(t, "function_definition") == 0) {
            WalkFunctionDef(node, cur_cls_usr, cur_cls_qual, false, false);
            return;
        }
        if (std::strcmp(t, "assignment") == 0) {
            WalkAssignment(node, cur_cls_usr, inside_func);
            return;
        }
        if (std::strcmp(t, "augmented_assignment") == 0) {
            TSNode left = ts_node_child_by_field_name(node, "left", 4);
            TSNode right = ts_node_child_by_field_name(node, "right", 5);
            WalkExpression(left, cur_cls_usr, inside_func);
            WalkExpression(right, cur_cls_usr, inside_func);
            return;
        }
        if (std::strcmp(t, "for_statement") == 0) {
            TSNode left = ts_node_child_by_field_name(node, "left", 4);
            TSNode right = ts_node_child_by_field_name(node, "right", 5);
            WalkExpression(right, cur_cls_usr, inside_func);
            std::function<void(TSNode)> bind_loop = [&](TSNode pat) {
                if (ts_node_is_null(pat)) return;
                if (IsNodeType(pat, "identifier")) {
                    if (inside_func) {
                        SetLocalBinding(NodeText(pat, ctx_.src),
                                        {PyType::Kind::DYNAMIC_UNKNOWN, "", "", "", false}, pat, false);
                        if (HitsCursor(pat)) {
                            const PyLocalBinding* lb = FindLocal(NodeText(pat, ctx_.src));
                            cursor_res.outcome = PyResolutionOutcome::DECL_SELF;
                            cursor_res.symbol_name = NodeText(pat, ctx_.src);
                            if (lb) cursor_res.local_target = *lb;
                        }
                    }
                    return;
                }
                uint32_t cnt = ts_node_named_child_count(pat);
                for (uint32_t i = 0; i < cnt; ++i) bind_loop(ts_node_named_child(pat, i));
            };
            bind_loop(left);
            TSNode body = ts_node_child_by_field_name(node, "body", 4);
            WalkBlock(body, cur_cls_usr, cur_cls_qual, inside_func);
            TSNode alt = ts_node_child_by_field_name(node, "alternative", 11);
            WalkBlock(alt, cur_cls_usr, cur_cls_qual, inside_func);
            return;
        }
        if (std::strcmp(t, "attribute") == 0 ||
            std::strcmp(t, "call") == 0 ||
            std::strcmp(t, "identifier") == 0) {
            WalkExpression(node, cur_cls_usr, inside_func);
            return;
        }

        uint32_t cnt = ts_node_named_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkBlock(ts_node_named_child(node, i), cur_cls_usr, cur_cls_qual, inside_func);
        }
    }
};

PyCursorResult AnalyzeCursorInPython(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    PyCursorResult res;
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    uint32_t byte_pos = lit.CharColToByteOffset(utf8_content, line_1based, char_col_0based);
    if (byte_pos == UINT32_MAX || byte_pos >= utf8_content.size()) {
        res.outcome = PyResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_python())) {
        res.outcome = PyResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) {
        res.outcome = PyResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TSNode root = ts_tree_root_node(tree.t);
    TSNode leaf = FindNodeAtByte(root, byte_pos);
    if (IsNonSymbolTokenNode(leaf, utf8_content)) {
        res.outcome = PyResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    PyFileContext ctx{rel_path, utf8_content, std::move(lit), view};
    PyBodyAnalyzer analyzer(0, ctx, false, byte_pos);
    analyzer.Analyze(root);
    if (analyzer.cursor_res.outcome == PyResolutionOutcome::NONE) {
        analyzer.cursor_res.outcome = PyResolutionOutcome::NOT_A_SYMBOL;
    }
    return analyzer.cursor_res;
}

} // namespace

bool PythonSemanticAdapter::ExtractFileDeclarations(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    FileIndexBatch& out_batch,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_python())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    out_batch.has_parse_error = ts_node_has_error(root);

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    std::string mod_name;
    std::string mod_no_src;
    DeriveModuleNames(rel_path, mod_name, mod_no_src);
    if (!mod_name.empty()) {
        out_batch.meta_entries.emplace_back("py_mod::" + mod_name, rel_path);
    }
    if (!mod_no_src.empty()) {
        out_batch.meta_entries.emplace_back("py_mod::" + mod_no_src, rel_path);
    }

    std::unordered_set<std::string> seen_usrs;
    auto add_symbol = [&](const std::string& usr, const std::string& name, SymbolKind kind,
                          const std::string& container, const std::string& sig, TSNode n) {
        if (name.empty() || ts_node_is_null(n) || !seen_usrs.insert(usr).second) return;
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

    // Emit module symbol at line 1 col 0
    {
        SymbolRecord mod_sym;
        mod_sym.usr_key = ModUsr(rel_path);
        mod_sym.name = ModuleShortName(rel_path);
        mod_sym.name_lower = common::FoldAsciiLower(mod_sym.name);
        mod_sym.kind = SymbolKind::MODULE_OR_NAMESPACE;
        mod_sym.container_name = mod_name.empty() ? rel_path : mod_name;
        mod_sym.signature_hint = "module " + (mod_name.empty() ? mod_sym.name : mod_name);
        mod_sym.file_id = file_id;
        mod_sym.start_line = 1;
        mod_sym.start_col = 0;
        mod_sym.end_line = 1;
        mod_sym.end_col = 0;
        mod_sym.is_definition = 1;
        out_batch.symbols.push_back(std::move(mod_sym));
        seen_usrs.insert(ModUsr(rel_path));
    }

    auto add_mod_dep = [&](const std::string& dotted_mod) {
        if (dotted_mod.empty()) return;
        std::string p = dotted_mod;
        std::replace(p.begin(), p.end(), '.', '/');
        out_batch.file_deps.push_back(p + ".py");
        out_batch.file_deps.push_back(p + "/__init__.py");
        if (p.rfind("src/", 0) != 0) {
            out_batch.file_deps.push_back("src/" + p + ".py");
            out_batch.file_deps.push_back("src/" + p + "/__init__.py");
        }
    };

    auto infer_type_meta_from_assign = [&](TSNode type_n, TSNode right_n) -> std::string {
        if (!ts_node_is_null(type_n)) {
            return ExtractPep484TypeName(type_n, utf8_content);
        }
        if (ts_node_is_null(right_n)) return "";
        if (IsNodeType(right_n, "integer")) return "int";
        if (IsNodeType(right_n, "float")) return "float";
        if (IsNodeType(right_n, "string") || IsNodeType(right_n, "concatenated_string")) return "str";
        if (IsNodeType(right_n, "true") || IsNodeType(right_n, "false")) return "bool";
        if (IsNodeType(right_n, "list") || IsNodeType(right_n, "list_comprehension")) return "list";
        if (IsNodeType(right_n, "dictionary") || IsNodeType(right_n, "dictionary_comprehension")) return "dict";
        if (IsNodeType(right_n, "call")) {
            TSNode fn = ts_node_child_by_field_name(right_n, "function", 8);
            if (IsNodeType(fn, "identifier") || IsNodeType(fn, "attribute")) {
                return "call|" + Trim(NodeText(fn, utf8_content));
            }
        }
        return "";
    };

    // Walk method body ONLY to collect `self.<attr>` definitions (does not enter nested defs/classes)
    std::function<void(TSNode, const std::string&, const std::string&)> extract_self_attrs =
        [&](TSNode node, const std::string& cls_qual, const std::string& cls_name) {
            if (ts_node_is_null(node)) return;
            const char* t = ts_node_type(node);
            if (!t) return;
            if (std::strcmp(t, "class_definition") == 0 || std::strcmp(t, "function_definition") == 0) {
                return;
            }
            if (std::strcmp(t, "assignment") == 0) {
                TSNode left = ts_node_child_by_field_name(node, "left", 4);
                if (IsNodeType(left, "attribute")) {
                    TSNode obj = ts_node_child_by_field_name(left, "object", 6);
                    TSNode attr = ts_node_child_by_field_name(left, "attribute", 9);
                    if (IsNodeType(obj, "identifier") && NodeText(obj, utf8_content) == "self" && !ts_node_is_null(attr)) {
                        std::string aname = NodeText(attr, utf8_content);
                        std::string ausr = AttrUsr(rel_path, cls_qual, aname);
                        TSNode tn = ts_node_child_by_field_name(node, "type", 4);
                        TSNode rn = ts_node_child_by_field_name(node, "right", 5);
                        std::string sig = "self." + aname;
                        if (!ts_node_is_null(tn)) sig += ": " + Trim(NodeText(tn, utf8_content));
                        add_symbol(ausr, aname, SymbolKind::FIELD, cls_name, sig, attr);
                        std::string tmeta = infer_type_meta_from_assign(tn, rn);
                        if (!tmeta.empty()) {
                            out_batch.meta_entries.emplace_back("py_type::" + ausr, tmeta);
                        }
                    }
                }
                return;
            }
            uint32_t cnt = ts_node_named_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                extract_self_attrs(ts_node_named_child(node, i), cls_qual, cls_name);
            }
        };

    std::function<void(TSNode, const std::string&, const std::string&, bool)> extract_block =
        [&](TSNode container, const std::string& cls_qual, const std::string& container_name, bool in_class) {
            uint32_t cnt = ts_node_named_child_count(container);
            for (uint32_t i = 0; i < cnt; ++i) {
                if (cancel_token.load(std::memory_order_relaxed)) return;
                TSNode ch = ts_node_named_child(container, i);
                const char* ct = ts_node_type(ch);
                if (!ct) continue;

                if (std::strcmp(ct, "import_statement") == 0) {
                    uint32_t icnt = ts_node_child_count(ch);
                    for (uint32_t j = 0; j < icnt; ++j) {
                        const char* fn = ts_node_field_name_for_child(ch, j);
                        if (!fn || std::strcmp(fn, "name") != 0) continue;
                        TSNode item = ts_node_child(ch, j);
                        if (IsNodeType(item, "aliased_import")) {
                            TSNode mn = ts_node_child_by_field_name(item, "name", 4);
                            TSNode al = ts_node_child_by_field_name(item, "alias", 5);
                            std::string mtxt = Trim(NodeText(mn, utf8_content));
                            std::string atxt = Trim(NodeText(al, utf8_content));
                            if (!atxt.empty() && !mtxt.empty()) {
                                out_batch.meta_entries.emplace_back("py_imp::" + rel_path + "::" + atxt, "mod|" + mtxt);
                                add_mod_dep(mtxt);
                            }
                        } else {
                            std::string mtxt = Trim(NodeText(item, utf8_content));
                            auto parts = SplitStr(mtxt, '.');
                            if (!parts.empty()) {
                                out_batch.meta_entries.emplace_back(
                                    "py_imp::" + rel_path + "::" + parts[0], "mod|" + parts[0]);
                                add_mod_dep(mtxt);
                            }
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "import_from_statement") == 0) {
                    TSNode mf = ts_node_child_by_field_name(ch, "module_name", 11);
                    std::string mod_dotted;
                    if (IsNodeType(mf, "relative_import")) {
                        size_t dots = 0;
                        std::string opt;
                        for (uint32_t k = 0; k < ts_node_named_child_count(mf); ++k) {
                            TSNode mc = ts_node_named_child(mf, k);
                            if (IsNodeType(mc, "import_prefix")) {
                                for (char c : NodeText(mc, utf8_content)) {
                                    if (c == '.') dots++;
                                }
                            } else if (IsNodeType(mc, "dotted_name")) {
                                opt = Trim(NodeText(mc, utf8_content));
                            }
                        }
                        mod_dotted = ComputeRelativeModule(rel_path, dots, opt);
                    } else {
                        mod_dotted = Trim(NodeText(mf, utf8_content));
                    }
                    add_mod_dep(mod_dotted);

                    uint32_t icnt = ts_node_child_count(ch);
                    for (uint32_t j = 0; j < icnt; ++j) {
                        const char* fn = ts_node_field_name_for_child(ch, j);
                        if (!fn || std::strcmp(fn, "name") != 0) continue;
                        TSNode item = ts_node_child(ch, j);
                        std::string orig_sym;
                        std::string local_sym;
                        if (IsNodeType(item, "aliased_import")) {
                            orig_sym = Trim(NodeText(ts_node_child_by_field_name(item, "name", 4), utf8_content));
                            local_sym = Trim(NodeText(ts_node_child_by_field_name(item, "alias", 5), utf8_content));
                        } else {
                            orig_sym = Trim(NodeText(item, utf8_content));
                            local_sym = orig_sym;
                        }
                        if (!local_sym.empty() && !orig_sym.empty()) {
                            out_batch.meta_entries.emplace_back(
                                "py_imp::" + rel_path + "::" + local_sym,
                                "sym|" + mod_dotted + "|" + orig_sym);
                            if (!mod_dotted.empty()) {
                                add_mod_dep(mod_dotted + "." + orig_sym);
                            } else {
                                add_mod_dep(orig_sym);
                            }
                        }
                    }
                    continue;
                }

                bool is_property = false;
                TSNode def_node = ch;
                if (std::strcmp(ct, "decorated_definition") == 0) {
                    for (uint32_t d = 0; d < ts_node_named_child_count(ch); ++d) {
                        TSNode dec = ts_node_named_child(ch, d);
                        if (IsNodeType(dec, "decorator") && Trim(NodeText(dec, utf8_content)) == "@property") {
                            is_property = true;
                        }
                    }
                    def_node = ts_node_child_by_field_name(ch, "definition", 10);
                    ct = ts_node_is_null(def_node) ? "" : ts_node_type(def_node);
                }

                if (std::strcmp(ct, "class_definition") == 0) {
                    TSNode nn = ts_node_child_by_field_name(def_node, "name", 4);
                    std::string cname = NodeText(nn, utf8_content);
                    std::string sub_qual = cls_qual.empty() ? cname : (cls_qual + "." + cname);
                    std::string cusr = ClassUsr(rel_path, sub_qual);
                    add_symbol(cusr, cname, SymbolKind::CLASS, container_name, "class " + cname, nn);

                    TSNode supers = ts_node_child_by_field_name(def_node, "superclasses", 12);
                    if (!ts_node_is_null(supers)) {
                        uint32_t scnt = ts_node_named_child_count(supers);
                        for (uint32_t s = 0; s < scnt; ++s) {
                            TSNode base = ts_node_named_child(supers, s);
                            if (IsNodeType(base, "keyword_argument")) continue;
                            std::string btxt = ExtractPep484TypeName(base, utf8_content);
                            if (btxt.empty()) btxt = Trim(NodeText(base, utf8_content));
                            if (!btxt.empty()) {
                                out_batch.type_relations.push_back(TypeRelationRecord{
                                    0, cusr, "py_raw_base::" + rel_path + "::" + btxt, RelationKind::EXTENDS, file_id});
                            }
                        }
                    }

                    TSNode cbody = ts_node_child_by_field_name(def_node, "body", 4);
                    if (!ts_node_is_null(cbody)) {
                        extract_block(cbody, sub_qual, cname, true);
                    }
                    continue;
                }

                if (std::strcmp(ct, "function_definition") == 0) {
                    TSNode nn = ts_node_child_by_field_name(def_node, "name", 4);
                    std::string fname = NodeText(nn, utf8_content);
                    std::string usr = in_class ? MethodUsr(rel_path, cls_qual, fname) : FuncUsr(rel_path, fname);
                    SymbolKind sk = in_class ? SymbolKind::METHOD : SymbolKind::FUNCTION;
                    std::string sig = BuildFunctionSigHint(def_node, fname, utf8_content);
                    add_symbol(usr, fname, sk, container_name, sig, nn);

                    if (is_property) {
                        out_batch.meta_entries.emplace_back("py_prop::" + usr, "1");
                    }
                    TSNode ret_n = ts_node_child_by_field_name(def_node, "return_type", 11);
                    if (!ts_node_is_null(ret_n)) {
                        std::string ret_name = ExtractPep484TypeName(ret_n, utf8_content);
                        if (!ret_name.empty()) {
                            out_batch.meta_entries.emplace_back("py_ret::" + usr, ret_name);
                        }
                    }
                    if (in_class) {
                        TSNode fbody = ts_node_child_by_field_name(def_node, "body", 4);
                        if (!ts_node_is_null(fbody)) {
                            extract_self_attrs(fbody, cls_qual, container_name);
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "expression_statement") == 0 && ts_node_named_child_count(ch) > 0) {
                    TSNode inner = ts_node_named_child(ch, 0);
                    if (IsNodeType(inner, "assignment")) {
                        TSNode left = ts_node_child_by_field_name(inner, "left", 4);
                        TSNode tn = ts_node_child_by_field_name(inner, "type", 4);
                        TSNode rn = ts_node_child_by_field_name(inner, "right", 5);
                        if (IsNodeType(left, "identifier")) {
                            std::string vname = NodeText(left, utf8_content);
                            std::string usr = in_class ? AttrUsr(rel_path, cls_qual, vname) : VarUsr(rel_path, vname);
                            SymbolKind sk = in_class ? SymbolKind::FIELD
                                                     : (IsAllUpperIdent(vname) ? SymbolKind::CONSTANT : SymbolKind::VARIABLE);
                            std::string sig = vname;
                            if (!ts_node_is_null(tn)) sig += ": " + Trim(NodeText(tn, utf8_content));
                            add_symbol(usr, vname, sk, container_name, sig, left);
                            std::string tmeta = infer_type_meta_from_assign(tn, rn);
                            if (!tmeta.empty()) {
                                out_batch.meta_entries.emplace_back("py_type::" + usr, tmeta);
                            }
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "if_statement") == 0 ||
                    std::strcmp(ct, "try_statement") == 0 ||
                    std::strcmp(ct, "with_statement") == 0) {
                    extract_block(ch, cls_qual, container_name, in_class);
                }
            }
        };

    std::string root_container = mod_name.empty() ? ModuleShortName(rel_path) : mod_name;
    extract_block(root, "", root_container, false);
    return !cancel_token.load(std::memory_order_relaxed);
}

bool PythonSemanticAdapter::ResolveFileReferences(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    ISymbolLookupView& project_view,
    std::vector<ReferenceRecord>& out_refs,
    std::vector<TypeRelationRecord>& out_stage_b_relations,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_python())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    PyFileContext ctx{rel_path, utf8_content, std::move(lit), project_view};

    // 1. Canonicalize EXTENDS & emit OVERRIDES_METHOD edges
    auto my_syms = project_view.FindSymbolsInFile(file_id);
    for (const auto& s : my_syms) {
        if (s.kind == SymbolKind::CLASS) {
            auto raw_rels = project_view.FindRelationsBySub(s.usr_key);
            for (const auto& rr : raw_rels) {
                if (rr.file_id != file_id || rr.relation_kind != RelationKind::EXTENDS) continue;
                std::string sup = rr.super_usr_key;
                if (sup.rfind("py_raw_base::", 0) == 0) {
                    std::string rest = sup.substr(13);
                    size_t sep = rest.find("::");
                    if (sep != std::string::npos) {
                        std::string owner_rel = rest.substr(0, sep);
                        std::string base_name = rest.substr(sep + 2);
                        PyType bt = ResolveTypeNameInFile(base_name, owner_rel, project_view);
                        if (bt.kind == PyType::Kind::PROJECT_CLASS) {
                            sup = bt.usr_or_name;
                        } else if (bt.kind == PyType::Kind::EXTERNAL_OR_BUILTIN) {
                            sup = "py_ext::" + base_name;
                        }
                    }
                }
                out_stage_b_relations.push_back(
                    TypeRelationRecord{0, s.usr_key, sup, RelationKind::EXTENDS, file_id});
            }
        } else if (s.kind == SymbolKind::METHOD) {
            // py::method::<rel>::<ClassQual>::<methodName>
            const std::string pfx = "py::method::";
            if (s.usr_key.rfind(pfx, 0) == 0) {
                std::string rest = s.usr_key.substr(pfx.size());
                size_t sep1 = rest.find("::");
                size_t sep2 = (sep1 == std::string::npos) ? std::string::npos : rest.find("::", sep1 + 2);
                if (sep1 != std::string::npos && sep2 != std::string::npos) {
                    std::string crel = rest.substr(0, sep1);
                    std::string cqual = rest.substr(sep1 + 2, sep2 - (sep1 + 2));
                    std::string cls_usr = ClassUsr(crel, cqual);
                    bool has_ext = false;
                    auto ancs = CollectClassAncestors(cls_usr, project_view, has_ext);
                    for (size_t ai = 1; ai < ancs.size(); ++ai) {
                        std::string arel, aqual;
                        if (!SplitClassUsr(ancs[ai], arel, aqual)) continue;
                        std::string base_m_usr = MethodUsr(arel, aqual, s.name);
                        if (!project_view.FindSymbolsByUsr(base_m_usr).empty()) {
                            out_stage_b_relations.push_back(TypeRelationRecord{
                                0, s.usr_key, base_m_usr, RelationKind::OVERRIDES_METHOD, file_id});
                        }
                    }
                }
            }
        }
    }

    // 2. Collect statically confirmed references across CST
    PyBodyAnalyzer analyzer(file_id, ctx, true);
    analyzer.Analyze(root);
    out_refs = std::move(analyzer.refs);
    return !cancel_token.load(std::memory_order_relaxed);
}

SemanticNavResponse PythonSemanticAdapter::QueryDefinition(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    PyCursorResult cur = AnalyzeCursorInPython(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    switch (cur.outcome) {
        case PyResolutionOutcome::NOT_A_SYMBOL:
        case PyResolutionOutcome::NONE:
            resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
            resp.user_hint_message = kNotSymbolMsg;
            return resp;
        case PyResolutionOutcome::DYNAMIC_UNKNOWN:
            resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
            resp.user_hint_message = kDynamicMsg;
            return resp;
        case PyResolutionOutcome::EXTERNAL_DEPENDENCY:
            resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
            resp.user_hint_message = kExternalMsg;
            return resp;
        case PyResolutionOutcome::DECL_SELF:
            resp.status = SemanticStatus::ALREADY_AT_DEFINITION;
            resp.user_hint_message = kAtDefMsg;
            return resp;
        case PyResolutionOutcome::RESOLVED_LOCAL_VAR: {
            SemanticLocation loc;
            loc.rel_path = rel_path;
            loc.line = cur.local_target.decl_line;
            loc.start_col = cur.local_target.decl_start_col;
            loc.end_col = cur.local_target.decl_end_col;
            loc.kind = SymbolKind::VARIABLE;
            loc.container_name = ModuleShortName(rel_path);
            loc.display_label = (cur.local_target.is_param ? "param " : "var ") + cur.local_target.name;
            resp.status = SemanticStatus::OK_SINGLE_TARGET;
            resp.locations.push_back(std::move(loc));
            return resp;
        }
        case PyResolutionOutcome::RESOLVED_SYMBOL: {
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

SemanticNavResponse PythonSemanticAdapter::QueryImplementation(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    PyCursorResult cur = AnalyzeCursorInPython(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == PyResolutionOutcome::NOT_A_SYMBOL || cur.outcome == PyResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    if (cur.outcome == PyResolutionOutcome::DYNAMIC_UNKNOWN) {
        resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
        resp.user_hint_message = kDynamicMsg;
        return resp;
    }
    if (cur.outcome == PyResolutionOutcome::EXTERNAL_DEPENDENCY) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = kExternalMsg;
        return resp;
    }
    if (cur.target_usr.empty()) {
        resp.status = SemanticStatus::NO_IMPLEMENTATION_FOUND;
        resp.user_hint_message = kNoImplMsg;
        return resp;
    }

    std::vector<std::string> impl_usrs;
    std::unordered_set<std::string> visited;
    std::queue<std::string> q;
    q.push(cur.target_usr);
    visited.insert(cur.target_usr);

    while (!q.empty()) {
        std::string sup = q.front();
        q.pop();
        auto rels = view.FindRelationsBySuper(sup);
        for (const auto& r : rels) {
            if (r.relation_kind != RelationKind::EXTENDS &&
                r.relation_kind != RelationKind::OVERRIDES_METHOD) {
                continue;
            }
            if (visited.insert(r.sub_usr_key).second) {
                impl_usrs.push_back(r.sub_usr_key);
                q.push(r.sub_usr_key);
            }
        }
    }

    for (const auto& u : impl_usrs) {
        auto syms = view.FindSymbolsByUsr(u);
        for (const auto& s : syms) {
            resp.locations.push_back(SymToLoc(s));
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

SemanticNavResponse PythonSemanticAdapter::QueryReferences(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    PyCursorResult cur = AnalyzeCursorInPython(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == PyResolutionOutcome::NOT_A_SYMBOL || cur.outcome == PyResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = kNotSymbolMsg;
        return resp;
    }
    if (cur.outcome == PyResolutionOutcome::DYNAMIC_UNKNOWN) {
        resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
        resp.user_hint_message = kDynamicMsg;
        return resp;
    }
    if (cur.outcome == PyResolutionOutcome::EXTERNAL_DEPENDENCY) {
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
