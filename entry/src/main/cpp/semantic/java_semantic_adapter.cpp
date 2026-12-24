#include "semantic/java_semantic_adapter.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>
#include <queue>
#include <tree_sitter/api.h>
#include <unordered_map>
#include <unordered_set>

#include "common/project_scope.h"

extern "C" {
const TSLanguage* tree_sitter_java(void);
}

namespace codereader::semantic {

namespace {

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

std::string FileStem(const std::string& rel_path) {
    size_t slash = rel_path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? rel_path : rel_path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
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

std::string InferPackageFromRelPath(const std::string& rel_path) {
    std::string p = rel_path;
    std::replace(p.begin(), p.end(), '\\', '/');
    static const char* kMarkers[] = {
        "src/main/java/",
        "src/test/java/",
        "src/main/",
        "src/test/",
        "src/",
        "java/",
    };
    std::string sub = p;
    for (const char* m : kMarkers) {
        std::string marker(m);
        if (p.rfind(marker, 0) == 0) {
            sub = p.substr(marker.size());
            break;
        }
        std::string mid = "/" + marker;
        size_t pos = p.find(mid);
        if (pos != std::string::npos) {
            sub = p.substr(pos + mid.size());
            break;
        }
    }
    size_t last_slash = sub.find_last_of('/');
    if (last_slash == std::string::npos) {
        return "";
    }
    std::string dir = sub.substr(0, last_slash);
    while (!dir.empty() && dir.front() == '/') dir.erase(dir.begin());
    while (!dir.empty() && dir.back() == '/') dir.pop_back();
    std::replace(dir.begin(), dir.end(), '/', '.');
    return dir;
}

// Removes @Annotation(...), generic <...>, whitespace, and normalizes varargs/arrays.
std::string CleanJavaTypeRaw(const std::string& raw, bool keep_arrays) {
    std::string s = Trim(raw);
    if (s.empty()) return "";

    // Strip leading annotations like @NonNull or @SuppressWarnings("x")
    while (!s.empty() && s.front() == '@') {
        size_t i = 1;
        while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_' || s[i] == '.')) {
            i++;
        }
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) i++;
        if (i < s.size() && s[i] == '(') {
            int depth = 1;
            i++;
            while (i < s.size() && depth > 0) {
                if (s[i] == '(') depth++;
                else if (s[i] == ')') depth--;
                i++;
            }
        }
        s = Trim(s.substr(i));
    }

    // Strip "final " prefix if present
    if (s.rfind("final ", 0) == 0 || s.rfind("final\t", 0) == 0) {
        s = Trim(s.substr(5));
    }

    // Strip balanced <...> generic arguments
    std::string no_gen;
    no_gen.reserve(s.size());
    int angle = 0;
    for (char ch : s) {
        if (ch == '<') {
            angle++;
        } else if (ch == '>') {
            if (angle > 0) angle--;
        } else if (angle == 0) {
            no_gen.push_back(ch);
        }
    }

    std::string compact;
    compact.reserve(no_gen.size());
    for (char ch : no_gen) {
        if (!std::isspace(static_cast<unsigned char>(ch))) {
            compact.push_back(ch);
        }
    }

    // Convert trailing "..." varargs to "[]"
    if (compact.size() >= 3 && compact.compare(compact.size() - 3, 3, "...") == 0) {
        compact.replace(compact.size() - 3, 3, "[]");
    }

    if (!keep_arrays) {
        size_t br = compact.find('[');
        if (br != std::string::npos) {
            compact = compact.substr(0, br);
        }
    }
    return compact;
}

std::string ExtractShortTypeName(const std::string& qualified) {
    std::string base = CleanJavaTypeRaw(qualified, false);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(dot + 1);
}

std::string NormalizeParamType(const std::string& raw, const std::string& extra_dims = "") {
    std::string clean = CleanJavaTypeRaw(raw, true);
    std::string dims;
    size_t br = clean.find('[');
    if (br != std::string::npos) {
        dims = clean.substr(br);
        clean = clean.substr(0, br);
    }
    if (!extra_dims.empty()) {
        std::string ed = CleanJavaTypeRaw(extra_dims, true);
        dims += ed;
    }
    size_t dot = clean.find_last_of('.');
    if (dot != std::string::npos) {
        clean = clean.substr(dot + 1);
    }
    return clean + dims;
}

const std::unordered_set<std::string>& JavaKeywords() {
    static const std::unordered_set<std::string> kSet = {
        "abstract", "assert", "boolean", "break", "byte", "case", "catch", "char",
        "class", "const", "continue", "default", "do", "double", "else", "enum",
        "extends", "final", "finally", "float", "for", "goto", "if", "implements",
        "import", "instanceof", "int", "interface", "long", "native", "new", "package",
        "private", "protected", "public", "return", "short", "static", "strictfp",
        "super", "switch", "synchronized", "this", "throw", "throws", "transient",
        "try", "void", "volatile", "while", "true", "false", "null", "var",
        "yield", "record", "sealed", "non-sealed", "permits"
    };
    return kSet;
}

const std::unordered_set<std::string>& JavaPrimitiveTypes() {
    static const std::unordered_set<std::string> kSet = {
        "void", "boolean", "byte", "short", "int", "long", "float", "double", "char"
    };
    return kSet;
}

bool IsExternalJavaPackagePrefix(const std::string& qname) {
    static const char* kPrefixes[] = {
        "java.", "javax.", "jakarta.", "sun.", "com.sun.",
        "org.w3c.", "org.xml.", "org.ietf.", "org.omg.",
        "android.", "androidx.", "kotlin.", "scala."
    };
    for (const char* pfx : kPrefixes) {
        std::string p(pfx);
        if (qname.rfind(p, 0) == 0 || qname == p.substr(0, p.size() - 1)) {
            return true;
        }
    }
    return false;
}

struct JavaHeaderInfo {
    std::string package_name;
    // simple_name -> qualified_type (from `import a.b.Foo;`)
    std::unordered_map<std::string, std::string> explicit_imports;
    // package_or_type (from `import a.b.*;`)
    std::vector<std::string> wildcard_imports;
    // member_name -> qualified_owner_type (from `import static a.b.Foo.bar;`)
    std::unordered_map<std::string, std::string> static_explicit_imports;
    // qualified_owner_type (from `import static a.b.Foo.*;`)
    std::vector<std::string> static_wildcard_imports;
};

JavaHeaderInfo ExtractHeaderInfo(TSNode root, const std::string& rel_path, const std::string& src) {
    JavaHeaderInfo info;
    bool found_package = false;
    uint32_t cnt = ts_node_child_count(root);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(root, i);
        if (IsNodeType(ch, "package_declaration")) {
            uint32_t pcnt = ts_node_named_child_count(ch);
            for (uint32_t j = 0; j < pcnt; ++j) {
                TSNode pch = ts_node_named_child(ch, j);
                if (IsNodeType(pch, "identifier") || IsNodeType(pch, "scoped_identifier")) {
                    info.package_name = Trim(NodeText(pch, src));
                    found_package = true;
                    break;
                }
            }
        } else if (IsNodeType(ch, "import_declaration")) {
            bool is_static = false;
            bool is_wildcard = false;
            std::string path;
            uint32_t icnt = ts_node_child_count(ch);
            for (uint32_t j = 0; j < icnt; ++j) {
                TSNode ich = ts_node_child(ch, j);
                if (!ts_node_is_named(ich)) {
                    if (NodeText(ich, src) == "static") is_static = true;
                } else if (IsNodeType(ich, "asterisk")) {
                    is_wildcard = true;
                } else if (IsNodeType(ich, "identifier") || IsNodeType(ich, "scoped_identifier")) {
                    path = Trim(NodeText(ich, src));
                }
            }
            if (path.empty()) continue;
            if (is_static) {
                if (is_wildcard) {
                    info.static_wildcard_imports.push_back(path);
                } else {
                    size_t dot = path.find_last_of('.');
                    if (dot != std::string::npos) {
                        std::string owner = path.substr(0, dot);
                        std::string member = path.substr(dot + 1);
                        info.static_explicit_imports[member] = owner;
                    }
                }
            } else {
                if (is_wildcard) {
                    info.wildcard_imports.push_back(path);
                } else {
                    size_t dot = path.find_last_of('.');
                    std::string simple = (dot == std::string::npos) ? path : path.substr(dot + 1);
                    info.explicit_imports[simple] = path;
                }
            }
        }
    }
    if (!found_package) {
        info.package_name = InferPackageFromRelPath(rel_path);
    }
    return info;
}

std::string SerializeHeaderImportsForMeta(const JavaHeaderInfo& h) {
    std::string out;
    for (const auto& kv : h.explicit_imports) {
        out += "E:" + kv.first + "=" + kv.second + "\n";
    }
    for (const auto& w : h.wildcard_imports) {
        out += "W:" + w + "\n";
    }
    return out;
}

void DeserializeHeaderImportsFromMeta(const std::string& blob, JavaHeaderInfo& out) {
    size_t pos = 0;
    while (pos < blob.size()) {
        size_t nl = blob.find('\n', pos);
        if (nl == std::string::npos) nl = blob.size();
        std::string line = blob.substr(pos, nl - pos);
        if (line.rfind("E:", 0) == 0) {
            size_t eq = line.find('=', 2);
            if (eq != std::string::npos) {
                out.explicit_imports[line.substr(2, eq - 2)] = line.substr(eq + 1);
            }
        } else if (line.rfind("W:", 0) == 0) {
            out.wildcard_imports.push_back(line.substr(2));
        }
        pos = nl + 1;
    }
}

struct MethodSigParts {
    uint32_t arity = 0;
    std::string norm_params_csv;
    std::vector<std::string> norm_params;
    std::vector<std::string> raw_params;
};

MethodSigParts ExtractMethodSigParts(TSNode params_node, const std::string& src) {
    MethodSigParts parts;
    if (ts_node_is_null(params_node)) return parts;
    uint32_t n = ts_node_named_child_count(params_node);
    for (uint32_t i = 0; i < n; ++i) {
        TSNode ch = ts_node_named_child(params_node, i);
        if (IsNodeType(ch, "formal_parameter")) {
            TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
            TSNode dim_n = ts_node_child_by_field_name(ch, "dimensions", 10);
            std::string raw_t = Trim(NodeText(tn, src));
            std::string dims = ts_node_is_null(dim_n) ? "" : Trim(NodeText(dim_n, src));
            std::string norm = NormalizeParamType(raw_t, dims);
            parts.arity++;
            parts.raw_params.push_back(raw_t + dims);
            parts.norm_params.push_back(norm);
        } else if (IsNodeType(ch, "spread_parameter")) {
            // Find the type child (first non-modifier, non-annotation, non-declarator child)
            std::string raw_t;
            uint32_t sc = ts_node_named_child_count(ch);
            for (uint32_t j = 0; j < sc; ++j) {
                TSNode sch = ts_node_named_child(ch, j);
                if (IsNodeType(sch, "modifiers") || IsNodeType(sch, "annotation") ||
                    IsNodeType(sch, "marker_annotation") || IsNodeType(sch, "variable_declarator")) {
                    continue;
                }
                raw_t = Trim(NodeText(sch, src));
                break;
            }
            std::string norm = NormalizeParamType(raw_t, "[]");
            parts.arity++;
            parts.raw_params.push_back(raw_t + "[]");
            parts.norm_params.push_back(norm);
        }
    }
    for (size_t i = 0; i < parts.norm_params.size(); ++i) {
        if (i > 0) parts.norm_params_csv.push_back(',');
        parts.norm_params_csv += parts.norm_params[i];
    }
    return parts;
}

std::string TypeUsrToQualified(const std::string& type_usr) {
    if (type_usr.rfind("java::type::", 0) == 0) {
        return type_usr.substr(12);
    }
    return type_usr;
}

std::string BuildTypeUsr(const std::string& pkg, const std::string& type_name) {
    return pkg.empty() ? ("java::type::" + type_name) : ("java::type::" + pkg + "." + type_name);
}

std::string BuildMethodUsr(
    const std::string& owner_type_usr,
    const std::string& method_name,
    uint32_t arity,
    const std::string& norm_params_csv) {
    return "java::method::" + TypeUsrToQualified(owner_type_usr) + "::" + method_name +
           "#" + std::to_string(arity) + "(" + norm_params_csv + ")";
}

std::string BuildFieldUsr(const std::string& owner_type_usr, const std::string& field_name) {
    return "java::field::" + TypeUsrToQualified(owner_type_usr) + "::" + field_name;
}

bool ParseMethodUsr(
    const std::string& method_usr,
    std::string& out_owner_type_usr,
    std::string& out_method_name,
    uint32_t& out_arity,
    std::string& out_norm_params_csv) {
    if (method_usr.rfind("java::method::", 0) != 0) return false;
    std::string rest = method_usr.substr(14);
    size_t sep = rest.rfind("::");
    if (sep == std::string::npos) return false;
    out_owner_type_usr = "java::type::" + rest.substr(0, sep);
    std::string mpart = rest.substr(sep + 2);
    size_t hash = mpart.find('#');
    size_t lp = mpart.find('(');
    size_t rp = mpart.rfind(')');
    if (hash == std::string::npos || lp == std::string::npos || rp == std::string::npos || lp < hash || rp < lp) {
        return false;
    }
    out_method_name = mpart.substr(0, hash);
    out_arity = static_cast<uint32_t>(std::stoul(mpart.substr(hash + 1, lp - hash - 1)));
    out_norm_params_csv = mpart.substr(lp + 1, rp - lp - 1);
    return true;
}

std::vector<std::string> SplitCsv(const std::string& csv) {
    std::vector<std::string> out;
    if (csv.empty()) return out;
    size_t pos = 0;
    while (pos <= csv.size()) {
        size_t comma = csv.find(',', pos);
        if (comma == std::string::npos) comma = csv.size();
        out.push_back(csv.substr(pos, comma - pos));
        if (comma == csv.size()) break;
        pos = comma + 1;
    }
    return out;
}

struct ModInfo {
    std::string text;
    bool is_abstract = false;
    bool is_static = false;
    bool is_final = false;
    bool is_default = false;
    bool has_override = false;
};

ModInfo CollectJavaModifiers(TSNode decl_node, const std::string& src) {
    ModInfo info;
    uint32_t cnt = ts_node_child_count(decl_node);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(decl_node, i);
        if (IsNodeType(ch, "modifiers")) {
            uint32_t mcnt = ts_node_child_count(ch);
            for (uint32_t j = 0; j < mcnt; ++j) {
                TSNode mch = ts_node_child(ch, j);
                if (IsNodeType(mch, "marker_annotation") || IsNodeType(mch, "annotation")) {
                    TSNode aname = ts_node_child_by_field_name(mch, "name", 4);
                    std::string atxt = Trim(NodeText(aname, src));
                    if (atxt == "Override" || atxt == "java.lang.Override") {
                        info.has_override = true;
                    }
                } else if (!ts_node_is_named(mch)) {
                    std::string kw = Trim(NodeText(mch, src));
                    if (!kw.empty()) {
                        if (!info.text.empty()) info.text.push_back(' ');
                        info.text += kw;
                        if (kw == "abstract") info.is_abstract = true;
                        else if (kw == "static") info.is_static = true;
                        else if (kw == "final") info.is_final = true;
                        else if (kw == "default") info.is_default = true;
                    }
                }
            }
        } else if (IsNodeType(ch, "marker_annotation") || IsNodeType(ch, "annotation")) {
            TSNode aname = ts_node_child_by_field_name(ch, "name", 4);
            std::string atxt = Trim(NodeText(aname, src));
            if (atxt == "Override" || atxt == "java.lang.Override") {
                info.has_override = true;
            }
        }
    }
    return info;
}

struct JavaType {
    enum class Kind {
        UNKNOWN = 0,
        PRIMITIVE,
        PROJECT_TYPE, // usr_key e.g. "java::type::com.example.MyService"
        EXTERNAL
    };
    Kind kind = Kind::UNKNOWN;
    std::string usr_or_name;
    std::string raw_dims; // e.g. "[]" if array type
};

struct JavaLocalVar {
    std::string name;
    JavaType type;
    uint32_t decl_line = 1;
    uint32_t decl_start_col = 0;
    uint32_t decl_end_col = 0;
    bool is_param = false;
};

struct JavaFileContext {
    std::string rel_path;
    std::string src;
    LineIndexTable lit;
    ISymbolLookupView& view;
    JavaHeaderInfo header;
};

std::string LookupTypePackage(const std::string& type_usr, ISymbolLookupView& view) {
    std::string pkg = view.GetMetaValue("java_pkg::" + type_usr);
    if (!pkg.empty()) return pkg;
    auto syms = view.FindSymbolsByUsr(type_usr);
    if (!syms.empty()) {
        // Fallback: if container_name looks like a package (not an outer class)
        // Check java_pkg_file or infer from rel_path if container is empty
        if (!syms.front().container_name.empty()) {
            // Check if container_name itself is a type in the same package
            std::string parent_usr = "java::type::" + syms.front().container_name;
            if (view.FindSymbolsByUsr(parent_usr).empty()) {
                return syms.front().container_name;
            }
        }
    }
    return "";
}

JavaType ResolveJavaTypeName(
    const std::string& raw_type,
    const std::string& enclosing_pkg,
    const std::string& enclosing_type_usr,
    const JavaHeaderInfo& header,
    ISymbolLookupView& view) {
    std::string clean_with_arr = CleanJavaTypeRaw(raw_type, true);
    std::string dims;
    size_t br = clean_with_arr.find('[');
    if (br != std::string::npos) {
        dims = clean_with_arr.substr(br);
    }
    std::string clean = CleanJavaTypeRaw(raw_type, false);
    if (clean.empty()) return {JavaType::Kind::UNKNOWN, "", dims};

    if (JavaPrimitiveTypes().count(clean) > 0) {
        return {JavaType::Kind::PRIMITIVE, clean, dims};
    }

    auto has_project_type = [&](const std::string& candidate_usr) -> bool {
        auto syms = view.FindSymbolsByUsr(candidate_usr);
        for (const auto& s : syms) {
            if (s.kind == SymbolKind::CLASS || s.kind == SymbolKind::INTERFACE ||
                s.kind == SymbolKind::ENUM || s.kind == SymbolKind::STRUCT) {
                return true;
            }
        }
        return false;
    };

    // 1. Qualified type name (e.g., com.example.Foo or Outer.Inner)
    if (clean.find('.') != std::string::npos) {
        if (IsExternalJavaPackagePrefix(clean)) {
            return {JavaType::Kind::EXTERNAL, clean, dims};
        }
        std::string exact_usr = "java::type::" + clean;
        if (has_project_type(exact_usr)) {
            return {JavaType::Kind::PROJECT_TYPE, exact_usr, dims};
        }
        if (!enclosing_type_usr.empty()) {
            std::string nested_usr = enclosing_type_usr + "." + clean;
            if (has_project_type(nested_usr)) {
                return {JavaType::Kind::PROJECT_TYPE, nested_usr, dims};
            }
        }
        if (!enclosing_pkg.empty()) {
            std::string pkg_usr = "java::type::" + enclosing_pkg + "." + clean;
            if (has_project_type(pkg_usr)) {
                return {JavaType::Kind::PROJECT_TYPE, pkg_usr, dims};
            }
        }
        // Check if first segment is an imported or same-package outer class: Outer.Inner
        size_t first_dot = clean.find('.');
        std::string head = clean.substr(0, first_dot);
        std::string tail = clean.substr(first_dot + 1);
        JavaType head_t = ResolveJavaTypeName(head, enclosing_pkg, enclosing_type_usr, header, view);
        if (head_t.kind == JavaType::Kind::PROJECT_TYPE) {
            std::string nested_usr = head_t.usr_or_name + "." + tail;
            if (has_project_type(nested_usr)) {
                return {JavaType::Kind::PROJECT_TYPE, nested_usr, dims};
            }
        }
        return {JavaType::Kind::EXTERNAL, clean, dims};
    }

    // 2. Simple type name:
    // 2a. Explicit import (`import a.b.Foo;`) has highest priority outside local nested types
    auto exp_it = header.explicit_imports.find(clean);
    if (exp_it != header.explicit_imports.end()) {
        const std::string& imp_q = exp_it->second;
        if (IsExternalJavaPackagePrefix(imp_q)) {
            return {JavaType::Kind::EXTERNAL, imp_q, dims};
        }
        std::string imp_usr = "java::type::" + imp_q;
        if (has_project_type(imp_usr)) {
            return {JavaType::Kind::PROJECT_TYPE, imp_usr, dims};
        }
        // Explicit import target does not exist in project -> external dependency (.jar), never fall back!
        return {JavaType::Kind::EXTERNAL, imp_q, dims};
    }

    // 2b. Nested type in enclosing type (walking outer classes up)
    if (!enclosing_type_usr.empty()) {
        std::string cur_outer = enclosing_type_usr;
        std::string pkg_prefix = enclosing_pkg.empty() ? "java::type::" : ("java::type::" + enclosing_pkg + ".");
        while (cur_outer.size() >= pkg_prefix.size()) {
            std::string try_nested = cur_outer + "." + clean;
            if (has_project_type(try_nested)) {
                return {JavaType::Kind::PROJECT_TYPE, try_nested, dims};
            }
            if (cur_outer.size() == pkg_prefix.size()) break;
            size_t dot = cur_outer.find_last_of('.');
            if (dot == std::string::npos || dot < pkg_prefix.size()) break;
            cur_outer = cur_outer.substr(0, dot);
        }
    }

    // 2c. Same package (including default package when enclosing_pkg is empty)
    std::string same_pkg_usr = BuildTypeUsr(enclosing_pkg, clean);
    if (has_project_type(same_pkg_usr)) {
        return {JavaType::Kind::PROJECT_TYPE, same_pkg_usr, dims};
    }

    // 2d. Wildcard imports (`import a.b.*;`)
    for (const auto& wpkg : header.wildcard_imports) {
        if (IsExternalJavaPackagePrefix(wpkg)) continue;
        std::string w_usr = "java::type::" + wpkg + "." + clean;
        if (has_project_type(w_usr)) {
            return {JavaType::Kind::PROJECT_TYPE, w_usr, dims};
        }
    }

    // 2e. Everything else (java.lang built-ins or unimported/missing third-party types) -> EXTERNAL
    return {JavaType::Kind::EXTERNAL, clean, dims};
}

JavaType ResolveJavaTypeName(
    const std::string& raw_type,
    const std::string& enclosing_pkg,
    const std::string& enclosing_type_usr,
    const JavaFileContext& ctx) {
    return ResolveJavaTypeName(raw_type, enclosing_pkg, enclosing_type_usr, ctx.header, ctx.view);
}

// Resolves a pending relation target ("java_pending::Foo") using the subtype's own package & saved imports.
JavaType ResolvePendingRelationTarget(
    const std::string& sub_type_usr,
    const std::string& pending_super,
    ISymbolLookupView& view) {
    std::string raw = pending_super;
    if (raw.rfind("java_pending::", 0) == 0) {
        raw = raw.substr(14);
    }
    std::string sub_pkg = LookupTypePackage(sub_type_usr, view);
    JavaHeaderInfo h;
    h.package_name = sub_pkg;
    std::string imp_blob = view.GetMetaValue("java_type_imports::" + sub_type_usr);
    if (!imp_blob.empty()) {
        DeserializeHeaderImportsFromMeta(imp_blob, h);
    }
    return ResolveJavaTypeName(raw, sub_pkg, sub_type_usr, h, view);
}

// BFS over EXTENDS and IMPLEMENTS from start_type_usr (resolving any unresolved java_pending:: edges on the fly).
std::vector<std::string> CollectJavaTypeAncestors(
    const std::string& start_type_usr,
    ISymbolLookupView& view,
    const std::vector<TypeRelationRecord>* extra_local_rels = nullptr) {
    std::vector<std::string> chain;
    if (start_type_usr.empty()) return chain;
    std::unordered_set<std::string> visited;
    std::queue<std::string> q;
    q.push(start_type_usr);
    visited.insert(start_type_usr);

    while (!q.empty()) {
        std::string cur = q.front();
        q.pop();
        chain.push_back(cur);

        auto push_sup = [&](const std::string& sup_key, RelationKind rk) {
            if (rk != RelationKind::EXTENDS && rk != RelationKind::IMPLEMENTS) return;
            std::string target = sup_key;
            if (target.rfind("java_pending::", 0) == 0) {
                JavaType rt = ResolvePendingRelationTarget(cur, target, view);
                if (rt.kind == JavaType::Kind::PROJECT_TYPE) {
                    target = rt.usr_or_name;
                } else {
                    return;
                }
            }
            if (target.rfind("java::type::", 0) == 0 && visited.insert(target).second) {
                q.push(target);
            }
        };

        if (extra_local_rels) {
            for (const auto& er : *extra_local_rels) {
                if (er.sub_usr_key == cur) {
                    push_sup(er.super_usr_key, er.relation_kind);
                }
            }
        }
        auto rels = view.FindRelationsBySub(cur);
        for (const auto& r : rels) {
            push_sup(r.super_usr_key, r.relation_kind);
        }
    }
    return chain;
}

std::string JavaTypeToNormParam(const JavaType& jt) {
    if (jt.kind == JavaType::Kind::UNKNOWN) return "";
    if (jt.kind == JavaType::Kind::PRIMITIVE) return jt.usr_or_name + jt.raw_dims;
    if (jt.kind == JavaType::Kind::PROJECT_TYPE) {
        return ExtractShortTypeName(TypeUsrToQualified(jt.usr_or_name)) + jt.raw_dims;
    }
    return ExtractShortTypeName(jt.usr_or_name) + jt.raw_dims;
}

bool IsNumericWideningOrBoxingMatch(const std::string& param_norm, const std::string& arg_norm) {
    if (param_norm == "Object" || param_norm == "T" || param_norm == "E" ||
        param_norm == "K" || param_norm == "V") {
        return true;
    }
    if (arg_norm == "int") {
        return param_norm == "long" || param_norm == "float" || param_norm == "double" ||
               param_norm == "Integer" || param_norm == "Number";
    }
    if (arg_norm == "long") {
        return param_norm == "float" || param_norm == "double" ||
               param_norm == "Long" || param_norm == "Number";
    }
    if (arg_norm == "float") {
        return param_norm == "double" || param_norm == "Float" || param_norm == "Number";
    }
    if (arg_norm == "double") {
        return param_norm == "Double" || param_norm == "Number";
    }
    if (arg_norm == "boolean") return param_norm == "Boolean";
    if (arg_norm == "char") return param_norm == "Character" || param_norm == "int";
    if (arg_norm == "byte") {
        return param_norm == "short" || param_norm == "int" || param_norm == "long" ||
               param_norm == "float" || param_norm == "double" || param_norm == "Byte" || param_norm == "Number";
    }
    if (arg_norm == "short") {
        return param_norm == "int" || param_norm == "long" || param_norm == "float" ||
               param_norm == "double" || param_norm == "Short" || param_norm == "Number";
    }
    if (arg_norm == "String") return param_norm == "CharSequence" || param_norm == "Comparable";
    if (arg_norm == "Integer") return param_norm == "int" || param_norm == "long" || param_norm == "Number";
    if (arg_norm == "Long") return param_norm == "long" || param_norm == "Number";
    if (arg_norm == "Double") return param_norm == "double" || param_norm == "Number";
    if (arg_norm == "Boolean") return param_norm == "boolean";
    return false;
}

int ScoreJavaArgVsParam(const std::string& param_norm, const JavaType& arg_t, ISymbolLookupView& view) {
    if (arg_t.kind == JavaType::Kind::UNKNOWN) return 1;
    std::string arg_norm = JavaTypeToNormParam(arg_t);
    if (arg_norm.empty()) return 1;
    if (param_norm == arg_norm) return 4;
    if (arg_t.kind == JavaType::Kind::PROJECT_TYPE) {
        auto ancs = CollectJavaTypeAncestors(arg_t.usr_or_name, view);
        for (const auto& a : ancs) {
            if (ExtractShortTypeName(TypeUsrToQualified(a)) + arg_t.raw_dims == param_norm) {
                return 3;
            }
        }
    }
    if (IsNumericWideningOrBoxingMatch(param_norm, arg_norm)) return 2;
    return 0;
}

bool FindMethodInJavaHierarchy(
    const std::string& start_type_usr,
    const std::string& method_name,
    uint32_t arity,
    const std::vector<JavaType>& arg_types,
    ISymbolLookupView& view,
    SymbolRecord& out_sym) {
    auto ancs = CollectJavaTypeAncestors(start_type_usr, view);
    if (ancs.empty()) return false;

    bool all_concrete = (arg_types.size() == arity);
    std::string exact_csv;
    if (all_concrete) {
        for (size_t i = 0; i < arg_types.size(); ++i) {
            std::string np = JavaTypeToNormParam(arg_types[i]);
            if (np.empty()) {
                all_concrete = false;
                break;
            }
            if (i > 0) exact_csv.push_back(',');
            exact_csv += np;
        }
    }

    // 1. Exact USR match across hierarchy
    if (all_concrete) {
        for (const auto& anc : ancs) {
            std::string exact_usr = BuildMethodUsr(anc, method_name, arity, exact_csv);
            auto syms = view.FindSymbolsByUsr(exact_usr);
            if (!syms.empty()) {
                out_sym = syms.front();
                return true;
            }
        }
    }

    // 2. Arity prefix match + best parameter-type scoring
    for (const auto& anc : ancs) {
        std::string prefix = "java::method::" + TypeUsrToQualified(anc) + "::" +
                             method_name + "#" + std::to_string(arity) + "(";
        auto cands = view.FindSymbolsByUsrPrefix(prefix);
        if (cands.empty()) continue;
        if (cands.size() == 1) {
            out_sym = cands.front();
            return true;
        }

        int best_score = -1;
        size_t best_idx = 0;
        for (size_t idx = 0; idx < cands.size(); ++idx) {
            std::string dummy_owner, dummy_name, pcsv;
            uint32_t dummy_arity = 0;
            if (!ParseMethodUsr(cands[idx].usr_key, dummy_owner, dummy_name, dummy_arity, pcsv)) {
                continue;
            }
            auto pvec = SplitCsv(pcsv);
            int score = 0;
            for (size_t i = 0; i < pvec.size() && i < arg_types.size(); ++i) {
                score += ScoreJavaArgVsParam(pvec[i], arg_types[i], view);
            }
            if (score > best_score) {
                best_score = score;
                best_idx = idx;
            }
        }
        out_sym = cands[best_idx];
        return true;
    }

    // 3. Fallback if varargs method exists on an ancestor
    for (const auto& anc : ancs) {
        std::string prefix = "java::method::" + TypeUsrToQualified(anc) + "::" + method_name + "#";
        auto cands = view.FindSymbolsByUsrPrefix(prefix);
        if (cands.size() == 1) {
            out_sym = cands.front();
            return true;
        }
    }
    return false;
}

bool FindConstructorInJavaType(
    const std::string& type_usr,
    uint32_t arity,
    const std::vector<JavaType>& arg_types,
    ISymbolLookupView& view,
    SymbolRecord& out_sym) {
    bool all_concrete = (arg_types.size() == arity);
    std::string exact_csv;
    if (all_concrete) {
        for (size_t i = 0; i < arg_types.size(); ++i) {
            std::string np = JavaTypeToNormParam(arg_types[i]);
            if (np.empty()) {
                all_concrete = false;
                break;
            }
            if (i > 0) exact_csv.push_back(',');
            exact_csv += np;
        }
    }
    if (all_concrete) {
        std::string exact_usr = BuildMethodUsr(type_usr, "<init>", arity, exact_csv);
        auto syms = view.FindSymbolsByUsr(exact_usr);
        if (!syms.empty()) {
            out_sym = syms.front();
            return true;
        }
    }

    std::string prefix = "java::method::" + TypeUsrToQualified(type_usr) + "::<init>#" +
                         std::to_string(arity) + "(";
    auto cands = view.FindSymbolsByUsrPrefix(prefix);
    if (cands.empty()) return false;
    if (cands.size() == 1) {
        out_sym = cands.front();
        return true;
    }
    int best_score = -1;
    size_t best_idx = 0;
    for (size_t idx = 0; idx < cands.size(); ++idx) {
        std::string dummy_owner, dummy_name, pcsv;
        uint32_t dummy_arity = 0;
        if (!ParseMethodUsr(cands[idx].usr_key, dummy_owner, dummy_name, dummy_arity, pcsv)) continue;
        auto pvec = SplitCsv(pcsv);
        int score = 0;
        for (size_t i = 0; i < pvec.size() && i < arg_types.size(); ++i) {
            score += ScoreJavaArgVsParam(pvec[i], arg_types[i], view);
        }
        if (score > best_score) {
            best_score = score;
            best_idx = idx;
        }
    }
    out_sym = cands[best_idx];
    return true;
}

bool FindFieldOrNestedInJavaHierarchy(
    const std::string& start_type_usr,
    const std::string& member_name,
    ISymbolLookupView& view,
    SymbolRecord& out_sym) {
    auto ancs = CollectJavaTypeAncestors(start_type_usr, view);
    for (const auto& anc : ancs) {
        std::string fusr = BuildFieldUsr(anc, member_name);
        auto syms = view.FindSymbolsByUsr(fusr);
        if (!syms.empty()) {
            out_sym = syms.front();
            return true;
        }
        auto nested = view.FindSymbolsByUsr(anc + "." + member_name);
        if (!nested.empty()) {
            out_sym = nested.front();
            return true;
        }
    }
    return false;
}

JavaType ResolveStoredJavaMemberType(
    const SymbolRecord& sym,
    const std::string& owner_type_usr,
    ISymbolLookupView& view) {
    if (sym.kind == SymbolKind::ENUM_MEMBER) {
        return {JavaType::Kind::PROJECT_TYPE, owner_type_usr, ""};
    }
    if (sym.kind == SymbolKind::CLASS || sym.kind == SymbolKind::INTERFACE ||
        sym.kind == SymbolKind::ENUM || sym.kind == SymbolKind::STRUCT) {
        return {JavaType::Kind::PROJECT_TYPE, sym.usr_key, ""};
    }
    std::string meta_key = (sym.kind == SymbolKind::METHOD || sym.kind == SymbolKind::FUNCTION)
                               ? ("java_ret::" + sym.usr_key)
                               : ("java_type::" + sym.usr_key);
    std::string raw_t = view.GetMetaValue(meta_key);
    if (raw_t.empty()) return {JavaType::Kind::UNKNOWN, "", ""};

    std::string owner_pkg = LookupTypePackage(owner_type_usr, view);
    JavaHeaderInfo h;
    h.package_name = owner_pkg;
    std::string imp_blob = view.GetMetaValue("java_type_imports::" + owner_type_usr);
    if (!imp_blob.empty()) {
        DeserializeHeaderImportsFromMeta(imp_blob, h);
    }
    return ResolveJavaTypeName(raw_t, owner_pkg, owner_type_usr, h, view);
}

std::string EnclosingOuterType(const std::string& type_usr, const std::string& pkg) {
    std::string prefix = pkg.empty() ? "java::type::" : ("java::type::" + pkg + ".");
    if (type_usr.size() <= prefix.size()) return "";
    size_t dot = type_usr.find_last_of('.');
    if (dot == std::string::npos || dot < prefix.size()) return "";
    return type_usr.substr(0, dot);
}

uint32_t CountArgumentList(TSNode arg_list) {
    if (ts_node_is_null(arg_list)) return 0;
    return ts_node_named_child_count(arg_list);
}

JavaType EvaluateJavaExprType(
    TSNode expr,
    const std::string& enclosing_pkg,
    const std::string& enclosing_type_usr,
    const std::vector<JavaLocalVar>& locals,
    const JavaFileContext& ctx);

std::vector<JavaType> EvaluateArgumentTypes(
    TSNode arg_list,
    const std::string& enclosing_pkg,
    const std::string& enclosing_type_usr,
    const std::vector<JavaLocalVar>& locals,
    const JavaFileContext& ctx) {
    std::vector<JavaType> out;
    if (ts_node_is_null(arg_list)) return out;
    uint32_t cnt = ts_node_named_child_count(arg_list);
    out.reserve(cnt);
    for (uint32_t i = 0; i < cnt; ++i) {
        out.push_back(EvaluateJavaExprType(
            ts_node_named_child(arg_list, i), enclosing_pkg, enclosing_type_usr, locals, ctx));
    }
    return out;
}

JavaType EvaluateJavaExprType(
    TSNode expr,
    const std::string& enclosing_pkg,
    const std::string& enclosing_type_usr,
    const std::vector<JavaLocalVar>& locals,
    const JavaFileContext& ctx) {
    if (ts_node_is_null(expr)) return {JavaType::Kind::UNKNOWN, "", ""};
    const char* t = ts_node_type(expr);
    if (!t) return {JavaType::Kind::UNKNOWN, "", ""};

    if (std::strcmp(t, "parenthesized_expression") == 0) {
        if (ts_node_named_child_count(expr) > 0) {
            return EvaluateJavaExprType(
                ts_node_named_child(expr, 0), enclosing_pkg, enclosing_type_usr, locals, ctx);
        }
    }
    if (std::strcmp(t, "this") == 0) {
        return {JavaType::Kind::PROJECT_TYPE, enclosing_type_usr, ""};
    }
    if (std::strcmp(t, "super") == 0) {
        auto rels = ctx.view.FindRelationsBySub(enclosing_type_usr);
        for (const auto& r : rels) {
            if (r.relation_kind == RelationKind::EXTENDS) {
                std::string sup = r.super_usr_key;
                if (sup.rfind("java_pending::", 0) == 0) {
                    JavaType rt = ResolvePendingRelationTarget(enclosing_type_usr, sup, ctx.view);
                    if (rt.kind == JavaType::Kind::PROJECT_TYPE) return rt;
                } else if (sup.rfind("java::type::", 0) == 0) {
                    return {JavaType::Kind::PROJECT_TYPE, sup, ""};
                }
            }
        }
        return {JavaType::Kind::EXTERNAL, "Object", ""};
    }
    if (std::strcmp(t, "decimal_integer_literal") == 0 ||
        std::strcmp(t, "hex_integer_literal") == 0 ||
        std::strcmp(t, "octal_integer_literal") == 0 ||
        std::strcmp(t, "binary_integer_literal") == 0) {
        std::string txt = NodeText(expr, ctx.src);
        if (!txt.empty() && (txt.back() == 'L' || txt.back() == 'l')) {
            return {JavaType::Kind::PRIMITIVE, "long", ""};
        }
        return {JavaType::Kind::PRIMITIVE, "int", ""};
    }
    if (std::strcmp(t, "decimal_floating_point_literal") == 0 ||
        std::strcmp(t, "hex_floating_point_literal") == 0) {
        std::string txt = NodeText(expr, ctx.src);
        if (!txt.empty() && (txt.back() == 'F' || txt.back() == 'f')) {
            return {JavaType::Kind::PRIMITIVE, "float", ""};
        }
        return {JavaType::Kind::PRIMITIVE, "double", ""};
    }
    if (std::strcmp(t, "true") == 0 || std::strcmp(t, "false") == 0 ||
        std::strcmp(t, "instanceof_expression") == 0) {
        return {JavaType::Kind::PRIMITIVE, "boolean", ""};
    }
    if (std::strcmp(t, "character_literal") == 0) {
        return {JavaType::Kind::PRIMITIVE, "char", ""};
    }
    if (std::strcmp(t, "string_literal") == 0 || std::strcmp(t, "text_block") == 0) {
        return {JavaType::Kind::EXTERNAL, "String", ""};
    }
    if (std::strcmp(t, "object_creation_expression") == 0) {
        TSNode tn = ts_node_child_by_field_name(expr, "type", 4);
        return ResolveJavaTypeName(NodeText(tn, ctx.src), enclosing_pkg, enclosing_type_usr, ctx);
    }
    if (std::strcmp(t, "array_creation_expression") == 0) {
        TSNode tn = ts_node_child_by_field_name(expr, "type", 4);
        JavaType base = ResolveJavaTypeName(NodeText(tn, ctx.src), enclosing_pkg, enclosing_type_usr, ctx);
        base.raw_dims += "[]";
        return base;
    }
    if (std::strcmp(t, "cast_expression") == 0) {
        TSNode tn = ts_node_child_by_field_name(expr, "type", 4);
        return ResolveJavaTypeName(NodeText(tn, ctx.src), enclosing_pkg, enclosing_type_usr, ctx);
    }
    if (std::strcmp(t, "array_access") == 0) {
        TSNode arr = ts_node_child_by_field_name(expr, "array", 5);
        JavaType at = EvaluateJavaExprType(arr, enclosing_pkg, enclosing_type_usr, locals, ctx);
        if (at.raw_dims.size() >= 2) {
            at.raw_dims.resize(at.raw_dims.size() - 2);
        }
        return at;
    }
    if (std::strcmp(t, "assignment_expression") == 0) {
        TSNode left = ts_node_child_by_field_name(expr, "left", 4);
        JavaType lt = EvaluateJavaExprType(left, enclosing_pkg, enclosing_type_usr, locals, ctx);
        if (lt.kind != JavaType::Kind::UNKNOWN) return lt;
        TSNode right = ts_node_child_by_field_name(expr, "right", 5);
        return EvaluateJavaExprType(right, enclosing_pkg, enclosing_type_usr, locals, ctx);
    }
    if (std::strcmp(t, "binary_expression") == 0) {
        TSNode op = ts_node_child_by_field_name(expr, "operator", 8);
        std::string ops = NodeText(op, ctx.src);
        if (ops == "==" || ops == "!=" || ops == "<" || ops == ">" ||
            ops == "<=" || ops == ">=" || ops == "&&" || ops == "||") {
            return {JavaType::Kind::PRIMITIVE, "boolean", ""};
        }
        TSNode l = ts_node_child_by_field_name(expr, "left", 4);
        TSNode r = ts_node_child_by_field_name(expr, "right", 5);
        JavaType lt = EvaluateJavaExprType(l, enclosing_pkg, enclosing_type_usr, locals, ctx);
        JavaType rt = EvaluateJavaExprType(r, enclosing_pkg, enclosing_type_usr, locals, ctx);
        if (ops == "+" && ((lt.kind == JavaType::Kind::EXTERNAL && lt.usr_or_name == "String") ||
                           (rt.kind == JavaType::Kind::EXTERNAL && rt.usr_or_name == "String"))) {
            return {JavaType::Kind::EXTERNAL, "String", ""};
        }
        if (lt.kind == JavaType::Kind::PRIMITIVE) return lt;
        return rt;
    }
    if (std::strcmp(t, "identifier") == 0) {
        std::string name = NodeText(expr, ctx.src);
        for (auto it = locals.rbegin(); it != locals.rend(); ++it) {
            if (it->name == name) return it->type;
        }
        // Enclosing class & outer classes fields
        std::string cur_t = enclosing_type_usr;
        while (!cur_t.empty()) {
            SymbolRecord mem;
            if (FindFieldOrNestedInJavaHierarchy(cur_t, name, ctx.view, mem)) {
                return ResolveStoredJavaMemberType(mem, cur_t, ctx.view);
            }
            cur_t = EnclosingOuterType(cur_t, enclosing_pkg);
        }
        // Static explicit import
        auto sit = ctx.header.static_explicit_imports.find(name);
        if (sit != ctx.header.static_explicit_imports.end()) {
            JavaType ot = ResolveJavaTypeName(sit->second, enclosing_pkg, enclosing_type_usr, ctx);
            if (ot.kind == JavaType::Kind::PROJECT_TYPE) {
                SymbolRecord mem;
                if (FindFieldOrNestedInJavaHierarchy(ot.usr_or_name, name, ctx.view, mem)) {
                    return ResolveStoredJavaMemberType(mem, ot.usr_or_name, ctx.view);
                }
            }
            return {JavaType::Kind::EXTERNAL, name, ""};
        }
        return ResolveJavaTypeName(name, enclosing_pkg, enclosing_type_usr, ctx);
    }
    if (std::strcmp(t, "field_access") == 0) {
        std::string full_txt = Trim(NodeText(expr, ctx.src));
        if (!full_txt.empty() && full_txt.find('(') == std::string::npos) {
            JavaType as_qtype = ResolveJavaTypeName(full_txt, enclosing_pkg, enclosing_type_usr, ctx);
            if (as_qtype.kind == JavaType::Kind::PROJECT_TYPE) {
                return as_qtype;
            }
            if (IsExternalJavaPackagePrefix(full_txt)) {
                return {JavaType::Kind::EXTERNAL, full_txt, ""};
            }
        }
        TSNode recv = ts_node_child_by_field_name(expr, "object", 6);
        TSNode fnode = ts_node_child_by_field_name(expr, "field", 5);
        std::string fname = NodeText(fnode, ctx.src);
        if (fname == "this" && !ts_node_is_null(recv)) {
            return ResolveJavaTypeName(NodeText(recv, ctx.src), enclosing_pkg, enclosing_type_usr, ctx);
        }
        JavaType rt = EvaluateJavaExprType(recv, enclosing_pkg, enclosing_type_usr, locals, ctx);
        if (rt.kind == JavaType::Kind::PROJECT_TYPE) {
            SymbolRecord mem;
            if (FindFieldOrNestedInJavaHierarchy(rt.usr_or_name, fname, ctx.view, mem)) {
                return ResolveStoredJavaMemberType(mem, rt.usr_or_name, ctx.view);
            }
            return {JavaType::Kind::EXTERNAL, fname, ""};
        }
        return {JavaType::Kind::EXTERNAL, fname, ""};
    }
    if (std::strcmp(t, "method_invocation") == 0) {
        TSNode obj = ts_node_child_by_field_name(expr, "object", 6);
        TSNode mnode = ts_node_child_by_field_name(expr, "name", 4);
        TSNode args = ts_node_child_by_field_name(expr, "arguments", 9);
        std::string mname = NodeText(mnode, ctx.src);
        uint32_t arity = CountArgumentList(args);
        auto arg_types = EvaluateArgumentTypes(args, enclosing_pkg, enclosing_type_usr, locals, ctx);

        if (ts_node_is_null(obj)) {
            std::string cur_t = enclosing_type_usr;
            while (!cur_t.empty()) {
                SymbolRecord mem;
                if (FindMethodInJavaHierarchy(cur_t, mname, arity, arg_types, ctx.view, mem)) {
                    return ResolveStoredJavaMemberType(mem, cur_t, ctx.view);
                }
                cur_t = EnclosingOuterType(cur_t, enclosing_pkg);
            }
            auto sit = ctx.header.static_explicit_imports.find(mname);
            if (sit != ctx.header.static_explicit_imports.end()) {
                JavaType ot = ResolveJavaTypeName(sit->second, enclosing_pkg, enclosing_type_usr, ctx);
                if (ot.kind == JavaType::Kind::PROJECT_TYPE) {
                    SymbolRecord mem;
                    if (FindMethodInJavaHierarchy(ot.usr_or_name, mname, arity, arg_types, ctx.view, mem)) {
                        return ResolveStoredJavaMemberType(mem, ot.usr_or_name, ctx.view);
                    }
                }
            }
            for (const auto& sw : ctx.header.static_wildcard_imports) {
                JavaType ot = ResolveJavaTypeName(sw, enclosing_pkg, enclosing_type_usr, ctx);
                if (ot.kind == JavaType::Kind::PROJECT_TYPE) {
                    SymbolRecord mem;
                    if (FindMethodInJavaHierarchy(ot.usr_or_name, mname, arity, arg_types, ctx.view, mem)) {
                        return ResolveStoredJavaMemberType(mem, ot.usr_or_name, ctx.view);
                    }
                }
            }
            return {JavaType::Kind::EXTERNAL, mname, ""};
        }

        JavaType rt = EvaluateJavaExprType(obj, enclosing_pkg, enclosing_type_usr, locals, ctx);
        if (rt.kind == JavaType::Kind::PROJECT_TYPE) {
            SymbolRecord mem;
            if (FindMethodInJavaHierarchy(rt.usr_or_name, mname, arity, arg_types, ctx.view, mem)) {
                return ResolveStoredJavaMemberType(mem, rt.usr_or_name, ctx.view);
            }
        }
        return {JavaType::Kind::EXTERNAL, mname, ""};
    }
    return {JavaType::Kind::UNKNOWN, "", ""};
}

enum class JavaResolutionOutcome {
    NONE = 0,
    DECL_SELF,
    RESOLVED_SYMBOL,
    RESOLVED_LOCAL_VAR,
    EXTERNAL_DEP,
    NOT_A_SYMBOL
};

struct JavaCursorResult {
    JavaResolutionOutcome outcome = JavaResolutionOutcome::NONE;
    std::string symbol_name;
    std::string target_usr;
    SymbolKind target_kind = SymbolKind::METHOD;
    uint32_t decl_line = 1;
    JavaLocalVar local_target;
};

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

bool IsNonSymbolJavaLeaf(TSNode leaf, const std::string& src) {
    if (ts_node_is_null(leaf)) return true;
    const char* t = ts_node_type(leaf);
    if (!t) return true;

    if (std::strcmp(t, "line_comment") == 0 ||
        std::strcmp(t, "block_comment") == 0 ||
        std::strcmp(t, "string_literal") == 0 ||
        std::strcmp(t, "character_literal") == 0 ||
        std::strcmp(t, "text_block") == 0 ||
        std::strcmp(t, "string_fragment") == 0 ||
        std::strcmp(t, "multiline_string_fragment") == 0 ||
        std::strcmp(t, "escape_sequence") == 0 ||
        std::strcmp(t, "decimal_integer_literal") == 0 ||
        std::strcmp(t, "hex_integer_literal") == 0 ||
        std::strcmp(t, "octal_integer_literal") == 0 ||
        std::strcmp(t, "binary_integer_literal") == 0 ||
        std::strcmp(t, "decimal_floating_point_literal") == 0 ||
        std::strcmp(t, "hex_floating_point_literal") == 0 ||
        std::strcmp(t, "true") == 0 ||
        std::strcmp(t, "false") == 0 ||
        std::strcmp(t, "null_literal") == 0 ||
        std::strcmp(t, "void_type") == 0 ||
        std::strcmp(t, "integral_type") == 0 ||
        std::strcmp(t, "floating_point_type") == 0 ||
        std::strcmp(t, "boolean_type") == 0 ||
        std::strcmp(t, "this") == 0 ||
        std::strcmp(t, "super") == 0) {
        return true;
    }
    if (!ts_node_is_named(leaf)) return true;

    std::string txt = NodeText(leaf, src);
    if (JavaKeywords().count(txt) > 0) return true;

    return !(std::strcmp(t, "identifier") == 0 || std::strcmp(t, "type_identifier") == 0);
}

class JavaBodyAnalyzer {
public:
    JavaBodyAnalyzer(
        int64_t file_id,
        const JavaFileContext& ctx,
        bool collect_refs,
        uint32_t query_byte = UINT32_MAX)
        : file_id_(file_id), ctx_(ctx), collect_refs_(collect_refs), query_byte_(query_byte) {}

    std::vector<ReferenceRecord> refs;
    JavaCursorResult cursor_res;

    void Analyze(TSNode root) {
        if (query_byte_ != UINT32_MAX) {
            CheckImportCursor(root);
            if (cursor_res.outcome != JavaResolutionOutcome::NONE) return;
        }
        WalkContainer(root, ctx_.header.package_name, "");
        if (collect_refs_ && refs.size() > 1) {
            DeduplicateRefs();
        }
    }

private:
    int64_t file_id_;
    const JavaFileContext& ctx_;
    bool collect_refs_;
    uint32_t query_byte_;
    std::vector<JavaLocalVar> locals_;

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

    void SetCursorResolvedSymbol(const std::string& name, const std::string& usr, SymbolKind kind) {
        cursor_res.outcome = JavaResolutionOutcome::RESOLVED_SYMBOL;
        cursor_res.symbol_name = name;
        cursor_res.target_usr = usr;
        cursor_res.target_kind = kind;
    }

    void CheckImportCursor(TSNode root) {
        uint32_t cnt = ts_node_child_count(root);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(root, i);
            if (!IsNodeType(ch, "import_declaration") || !HitsCursor(ch)) continue;

            bool is_static = false;
            bool is_wildcard = false;
            TSNode path_node{};
            uint32_t icnt = ts_node_child_count(ch);
            for (uint32_t j = 0; j < icnt; ++j) {
                TSNode ich = ts_node_child(ch, j);
                if (!ts_node_is_named(ich)) {
                    if (NodeText(ich, ctx_.src) == "static") is_static = true;
                } else if (IsNodeType(ich, "asterisk")) {
                    is_wildcard = true;
                } else if (IsNodeType(ich, "identifier") || IsNodeType(ich, "scoped_identifier")) {
                    path_node = ich;
                }
            }
            if (ts_node_is_null(path_node) || is_wildcard) {
                cursor_res.outcome = JavaResolutionOutcome::NOT_A_SYMBOL;
                return;
            }
            std::string path = Trim(NodeText(path_node, ctx_.src));
            if (IsExternalJavaPackagePrefix(path)) {
                cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                cursor_res.symbol_name = ExtractShortTypeName(path);
                return;
            }
            if (!is_static) {
                std::string tusr = "java::type::" + path;
                auto syms = ctx_.view.FindSymbolsByUsr(tusr);
                if (!syms.empty()) {
                    SetCursorResolvedSymbol(syms.front().name, tusr, syms.front().kind);
                } else {
                    cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                    cursor_res.symbol_name = ExtractShortTypeName(path);
                }
                return;
            }
            size_t dot = path.find_last_of('.');
            if (dot != std::string::npos) {
                std::string owner = path.substr(0, dot);
                std::string mem = path.substr(dot + 1);
                std::string owner_usr = "java::type::" + owner;
                SymbolRecord found;
                if (FindFieldOrNestedInJavaHierarchy(owner_usr, mem, ctx_.view, found)) {
                    SetCursorResolvedSymbol(mem, found.usr_key, found.kind);
                    return;
                }
                auto mlist = ctx_.view.FindSymbolsByUsrPrefix(
                    "java::method::" + owner + "::" + mem + "#");
                if (!mlist.empty()) {
                    SetCursorResolvedSymbol(mem, mlist.front().usr_key, mlist.front().kind);
                    return;
                }
                cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                cursor_res.symbol_name = mem;
            }
            return;
        }
    }

    static bool ShouldSkipNode(const char* t) {
        return std::strcmp(t, "line_comment") == 0 ||
               std::strcmp(t, "block_comment") == 0 ||
               std::strcmp(t, "string_literal") == 0 ||
               std::strcmp(t, "character_literal") == 0 ||
               std::strcmp(t, "text_block") == 0;
    }

    TSNode ExtractTypeLeafToken(TSNode type_node) {
        if (ts_node_is_null(type_node)) return type_node;
        if (IsNodeType(type_node, "scoped_type_identifier")) {
            uint32_t nc = ts_node_named_child_count(type_node);
            for (int i = static_cast<int>(nc) - 1; i >= 0; --i) {
                TSNode sub = ts_node_named_child(type_node, static_cast<uint32_t>(i));
                if (IsNodeType(sub, "type_identifier")) return sub;
                if (IsNodeType(sub, "generic_type")) return ExtractTypeLeafToken(sub);
            }
        }
        if (IsNodeType(type_node, "generic_type")) {
            uint32_t nc = ts_node_named_child_count(type_node);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode sub = ts_node_named_child(type_node, i);
                if (IsNodeType(sub, "type_identifier") || IsNodeType(sub, "scoped_type_identifier")) {
                    return ExtractTypeLeafToken(sub);
                }
            }
        }
        return type_node;
    }

    JavaType ResolveTypeRefNode(
        TSNode type_node,
        const std::string& pkg,
        const std::string& type_usr,
        RefKind rk) {
        if (ts_node_is_null(type_node)) return {JavaType::Kind::UNKNOWN, "", ""};
        const char* nt = ts_node_type(type_node);
        if (!nt) return {JavaType::Kind::UNKNOWN, "", ""};

        if (std::strcmp(nt, "array_type") == 0) {
            TSNode elem = ts_node_child_by_field_name(type_node, "element", 7);
            JavaType bt = ResolveTypeRefNode(elem, pkg, type_usr, rk);
            TSNode dim = ts_node_child_by_field_name(type_node, "dimensions", 10);
            bt.raw_dims += ts_node_is_null(dim) ? "[]" : Trim(NodeText(dim, ctx_.src));
            return bt;
        }
        if (std::strcmp(nt, "generic_type") == 0) {
            TSNode base_n{};
            uint32_t nc = ts_node_named_child_count(type_node);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode sub = ts_node_named_child(type_node, i);
                if (IsNodeType(sub, "type_arguments")) {
                    uint32_t ac = ts_node_named_child_count(sub);
                    for (uint32_t k = 0; k < ac; ++k) {
                        TSNode targ = ts_node_named_child(sub, k);
                        if (IsNodeType(targ, "wildcard")) {
                            uint32_t wc = ts_node_named_child_count(targ);
                            for (uint32_t w = 0; w < wc; ++w) {
                                ResolveTypeRefNode(ts_node_named_child(targ, w), pkg, type_usr, RefKind::READ_OR_TYPE_REF);
                            }
                        } else {
                            ResolveTypeRefNode(targ, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
                        }
                    }
                } else if (IsNodeType(sub, "type_identifier") || IsNodeType(sub, "scoped_type_identifier")) {
                    base_n = sub;
                }
            }
            if (!ts_node_is_null(base_n)) {
                return ResolveTypeRefNode(base_n, pkg, type_usr, rk);
            }
            return {JavaType::Kind::UNKNOWN, "", ""};
        }

        if (std::strcmp(nt, "void_type") == 0 ||
            std::strcmp(nt, "integral_type") == 0 ||
            std::strcmp(nt, "floating_point_type") == 0 ||
            std::strcmp(nt, "boolean_type") == 0) {
            return {JavaType::Kind::PRIMITIVE, NodeText(type_node, ctx_.src), ""};
        }

        std::string raw = NodeText(type_node, ctx_.src);
        JavaType jt = ResolveJavaTypeName(raw, pkg, type_usr, ctx_);
        TSNode ref_tok = ExtractTypeLeafToken(type_node);
        std::string short_n = ExtractShortTypeName(raw);

        if (jt.kind == JavaType::Kind::PROJECT_TYPE) {
            EmitRef(ref_tok, jt.usr_or_name, rk);
            if (HitsCursor(type_node)) {
                SymbolKind sk = SymbolKind::CLASS;
                auto syms = ctx_.view.FindSymbolsByUsr(jt.usr_or_name);
                if (!syms.empty()) sk = syms.front().kind;
                SetCursorResolvedSymbol(short_n, jt.usr_or_name, sk);
            }
        } else if (jt.kind == JavaType::Kind::EXTERNAL && HitsCursor(type_node)) {
            cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
            cursor_res.symbol_name = short_n;
        }
        return jt;
    }

    void ResolveUnqualifiedIdentifier(TSNode node, const std::string& pkg, const std::string& type_usr) {
        std::string name = NodeText(node, ctx_.src);
        bool hit = HitsCursor(node);

        // 1. Local variables / parameters
        for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
            if (it->name == name) {
                if (hit) {
                    cursor_res.outcome = JavaResolutionOutcome::RESOLVED_LOCAL_VAR;
                    cursor_res.symbol_name = name;
                    cursor_res.local_target = *it;
                }
                return;
            }
        }

        // 2. Class fields / enum constants / nested types across enclosing type(s) & ancestors
        std::string cur_t = type_usr;
        while (!cur_t.empty()) {
            SymbolRecord mem;
            if (FindFieldOrNestedInJavaHierarchy(cur_t, name, ctx_.view, mem)) {
                EmitRef(node, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                if (hit) SetCursorResolvedSymbol(name, mem.usr_key, mem.kind);
                return;
            }
            cur_t = EnclosingOuterType(cur_t, pkg);
        }

        // 3. Static imports (`import static Foo.BAR;`)
        auto sit = ctx_.header.static_explicit_imports.find(name);
        if (sit != ctx_.header.static_explicit_imports.end()) {
            JavaType ot = ResolveJavaTypeName(sit->second, pkg, type_usr, ctx_);
            if (ot.kind == JavaType::Kind::PROJECT_TYPE) {
                SymbolRecord mem;
                if (FindFieldOrNestedInJavaHierarchy(ot.usr_or_name, name, ctx_.view, mem)) {
                    EmitRef(node, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolvedSymbol(name, mem.usr_key, mem.kind);
                    return;
                }
            }
            if (hit) {
                cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                cursor_res.symbol_name = name;
            }
            return;
        }
        for (const auto& sw : ctx_.header.static_wildcard_imports) {
            JavaType ot = ResolveJavaTypeName(sw, pkg, type_usr, ctx_);
            if (ot.kind == JavaType::Kind::PROJECT_TYPE) {
                SymbolRecord mem;
                if (FindFieldOrNestedInJavaHierarchy(ot.usr_or_name, name, ctx_.view, mem)) {
                    EmitRef(node, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolvedSymbol(name, mem.usr_key, mem.kind);
                    return;
                }
            }
        }

        // 4. Project type name (e.g. Helper in Helper.calc())
        JavaType pt = ResolveJavaTypeName(name, pkg, type_usr, ctx_);
        if (pt.kind == JavaType::Kind::PROJECT_TYPE) {
            SymbolKind sk = SymbolKind::CLASS;
            auto syms = ctx_.view.FindSymbolsByUsr(pt.usr_or_name);
            if (!syms.empty()) sk = syms.front().kind;
            EmitRef(node, pt.usr_or_name, RefKind::READ_OR_TYPE_REF);
            if (hit) SetCursorResolvedSymbol(name, pt.usr_or_name, sk);
            return;
        }

        if (hit) {
            cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
            cursor_res.symbol_name = name;
        }
    }

    void WalkExpression(TSNode node, const std::string& pkg, const std::string& type_usr) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t || ShouldSkipNode(t)) return;

        if (std::strcmp(t, "object_creation_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(node, "type", 4);
            TSNode args = ts_node_child_by_field_name(node, "arguments", 9);
            uint32_t arity = CountArgumentList(args);
            auto arg_types = EvaluateArgumentTypes(args, pkg, type_usr, locals_, ctx_);

            if (!ts_node_is_null(tn)) {
                JavaType ct = ResolveJavaTypeName(NodeText(tn, ctx_.src), pkg, type_usr, ctx_);
                TSNode ref_tok = ExtractTypeLeafToken(tn);
                std::string short_n = ExtractShortTypeName(NodeText(tn, ctx_.src));
                if (ct.kind == JavaType::Kind::PROJECT_TYPE) {
                    EmitRef(ref_tok, ct.usr_or_name, RefKind::READ_OR_TYPE_REF);
                    SymbolRecord ctor_sym;
                    bool has_ctor = FindConstructorInJavaType(ct.usr_or_name, arity, arg_types, ctx_.view, ctor_sym);
                    if (has_ctor) {
                        EmitRef(ref_tok, ctor_sym.usr_key, RefKind::CALL_INVOCATION);
                    }
                    if (HitsCursor(tn)) {
                        if (has_ctor) {
                            SetCursorResolvedSymbol(short_n, ctor_sym.usr_key, SymbolKind::CONSTRUCTOR);
                        } else {
                            SymbolKind sk = SymbolKind::CLASS;
                            auto syms = ctx_.view.FindSymbolsByUsr(ct.usr_or_name);
                            if (!syms.empty()) sk = syms.front().kind;
                            SetCursorResolvedSymbol(short_n, ct.usr_or_name, sk);
                        }
                    }
                } else {
                    if (HitsCursor(tn)) {
                        cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                        cursor_res.symbol_name = short_n;
                    }
                }
            }
            if (!ts_node_is_null(args)) WalkExpression(args, pkg, type_usr);

            // Walk anonymous class body if present (`new Foo() { ... }`)
            uint32_t nc = ts_node_named_child_count(node);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode ch = ts_node_named_child(node, i);
                if (IsNodeType(ch, "class_body")) {
                    WalkContainer(ch, pkg, type_usr);
                } else if (IsNodeType(ch, "type_arguments")) {
                    uint32_t ac = ts_node_named_child_count(ch);
                    for (uint32_t k = 0; k < ac; ++k) {
                        ResolveTypeRefNode(ts_node_named_child(ch, k), pkg, type_usr, RefKind::READ_OR_TYPE_REF);
                    }
                }
            }
            return;
        }

        if (std::strcmp(t, "explicit_constructor_invocation") == 0) {
            TSNode ctor = ts_node_child_by_field_name(node, "constructor", 11);
            TSNode args = ts_node_child_by_field_name(node, "arguments", 9);
            uint32_t arity = CountArgumentList(args);
            auto arg_types = EvaluateArgumentTypes(args, pkg, type_usr, locals_, ctx_);
            std::string target_type = type_usr;
            if (IsNodeType(ctor, "super")) {
                JavaType st = EvaluateJavaExprType(ctor, pkg, type_usr, locals_, ctx_);
                target_type = (st.kind == JavaType::Kind::PROJECT_TYPE) ? st.usr_or_name : "";
            }
            if (!target_type.empty()) {
                SymbolRecord ctor_sym;
                if (FindConstructorInJavaType(target_type, arity, arg_types, ctx_.view, ctor_sym)) {
                    EmitRef(ctor, ctor_sym.usr_key, RefKind::CALL_INVOCATION);
                }
            }
            if (!ts_node_is_null(args)) WalkExpression(args, pkg, type_usr);
            return;
        }

        if (std::strcmp(t, "method_invocation") == 0) {
            TSNode obj = ts_node_child_by_field_name(node, "object", 6);
            TSNode mnode = ts_node_child_by_field_name(node, "name", 4);
            TSNode args = ts_node_child_by_field_name(node, "arguments", 9);
            std::string mname = NodeText(mnode, ctx_.src);
            uint32_t arity = CountArgumentList(args);
            auto arg_types = EvaluateArgumentTypes(args, pkg, type_usr, locals_, ctx_);
            bool hit = HitsCursor(mnode);

            if (ts_node_is_null(obj)) {
                bool resolved = false;
                std::string cur_t = type_usr;
                while (!cur_t.empty()) {
                    SymbolRecord mem;
                    if (FindMethodInJavaHierarchy(cur_t, mname, arity, arg_types, ctx_.view, mem)) {
                        EmitRef(mnode, mem.usr_key, RefKind::CALL_INVOCATION);
                        if (hit) SetCursorResolvedSymbol(mname, mem.usr_key, mem.kind);
                        resolved = true;
                        break;
                    }
                    cur_t = EnclosingOuterType(cur_t, pkg);
                }
                if (!resolved) {
                    auto sit = ctx_.header.static_explicit_imports.find(mname);
                    if (sit != ctx_.header.static_explicit_imports.end()) {
                        JavaType ot = ResolveJavaTypeName(sit->second, pkg, type_usr, ctx_);
                        if (ot.kind == JavaType::Kind::PROJECT_TYPE) {
                            SymbolRecord mem;
                            if (FindMethodInJavaHierarchy(ot.usr_or_name, mname, arity, arg_types, ctx_.view, mem)) {
                                EmitRef(mnode, mem.usr_key, RefKind::CALL_INVOCATION);
                                if (hit) SetCursorResolvedSymbol(mname, mem.usr_key, mem.kind);
                                resolved = true;
                            }
                        }
                    }
                }
                if (!resolved) {
                    for (const auto& sw : ctx_.header.static_wildcard_imports) {
                        JavaType ot = ResolveJavaTypeName(sw, pkg, type_usr, ctx_);
                        if (ot.kind == JavaType::Kind::PROJECT_TYPE) {
                            SymbolRecord mem;
                            if (FindMethodInJavaHierarchy(ot.usr_or_name, mname, arity, arg_types, ctx_.view, mem)) {
                                EmitRef(mnode, mem.usr_key, RefKind::CALL_INVOCATION);
                                if (hit) SetCursorResolvedSymbol(mname, mem.usr_key, mem.kind);
                                resolved = true;
                                break;
                            }
                        }
                    }
                }
                if (!resolved && hit) {
                    cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                    cursor_res.symbol_name = mname;
                }
            } else {
                WalkExpression(obj, pkg, type_usr);
                JavaType rt = EvaluateJavaExprType(obj, pkg, type_usr, locals_, ctx_);
                if (rt.kind == JavaType::Kind::PROJECT_TYPE) {
                    SymbolRecord mem;
                    if (FindMethodInJavaHierarchy(rt.usr_or_name, mname, arity, arg_types, ctx_.view, mem)) {
                        EmitRef(mnode, mem.usr_key, RefKind::CALL_INVOCATION);
                        if (hit) SetCursorResolvedSymbol(mname, mem.usr_key, mem.kind);
                    } else if (hit) {
                        cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                        cursor_res.symbol_name = mname;
                    }
                } else if (hit) {
                    cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                    cursor_res.symbol_name = mname;
                }
            }

            if (!ts_node_is_null(args)) {
                WalkExpression(args, pkg, type_usr);
            }
            return;
        }

        if (std::strcmp(t, "field_access") == 0) {
            std::string full_txt = Trim(NodeText(node, ctx_.src));
            TSNode recv = ts_node_child_by_field_name(node, "object", 6);
            TSNode fnode = ts_node_child_by_field_name(node, "field", 5);
            std::string fname = NodeText(fnode, ctx_.src);

            // Check if the entire expression is a qualified type name (e.g. com.example.Helper)
            if (!full_txt.empty() && full_txt.find('(') == std::string::npos) {
                JavaType qtype = ResolveJavaTypeName(full_txt, pkg, type_usr, ctx_);
                if (qtype.kind == JavaType::Kind::PROJECT_TYPE) {
                    SymbolKind sk = SymbolKind::CLASS;
                    auto syms = ctx_.view.FindSymbolsByUsr(qtype.usr_or_name);
                    if (!syms.empty()) sk = syms.front().kind;
                    EmitRef(fnode, qtype.usr_or_name, RefKind::READ_OR_TYPE_REF);
                    if (HitsCursor(node)) {
                        SetCursorResolvedSymbol(fname, qtype.usr_or_name, sk);
                    }
                    return;
                }
                if (IsExternalJavaPackagePrefix(full_txt)) {
                    if (HitsCursor(node)) {
                        cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                        cursor_res.symbol_name = fname;
                    }
                    return;
                }
            }

            WalkExpression(recv, pkg, type_usr);
            if (fname == "this" && !ts_node_is_null(recv)) {
                return;
            }
            JavaType rt = EvaluateJavaExprType(recv, pkg, type_usr, locals_, ctx_);
            bool hit = HitsCursor(fnode);
            if (rt.kind == JavaType::Kind::PROJECT_TYPE) {
                SymbolRecord mem;
                if (FindFieldOrNestedInJavaHierarchy(rt.usr_or_name, fname, ctx_.view, mem)) {
                    EmitRef(fnode, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolvedSymbol(fname, mem.usr_key, mem.kind);
                } else if (hit) {
                    cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                    cursor_res.symbol_name = fname;
                }
            } else if (hit) {
                cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                cursor_res.symbol_name = fname;
            }
            return;
        }

        if (std::strcmp(t, "method_reference") == 0) {
            uint32_t nc = ts_node_named_child_count(node);
            TSNode lhs{};
            TSNode rhs{};
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode ch = ts_node_named_child(node, i);
                if (IsNodeType(ch, "type_arguments")) continue;
                if (ts_node_is_null(lhs)) lhs = ch;
                else rhs = ch;
            }
            JavaType lt{JavaType::Kind::UNKNOWN, "", ""};
            if (!ts_node_is_null(lhs)) {
                if (IsNodeType(lhs, "type_identifier") || IsNodeType(lhs, "scoped_type_identifier") ||
                    IsNodeType(lhs, "generic_type")) {
                    lt = ResolveTypeRefNode(lhs, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
                } else {
                    WalkExpression(lhs, pkg, type_usr);
                    lt = EvaluateJavaExprType(lhs, pkg, type_usr, locals_, ctx_);
                }
            }
            if (!ts_node_is_null(rhs) && IsNodeType(rhs, "identifier")) {
                std::string mname = NodeText(rhs, ctx_.src);
                bool hit = HitsCursor(rhs);
                if (lt.kind == JavaType::Kind::PROJECT_TYPE) {
                    std::string pfx = "java::method::" + TypeUsrToQualified(lt.usr_or_name) + "::" + mname + "#";
                    auto cands = ctx_.view.FindSymbolsByUsrPrefix(pfx);
                    if (!cands.empty()) {
                        EmitRef(rhs, cands.front().usr_key, RefKind::CALL_INVOCATION);
                        if (hit) SetCursorResolvedSymbol(mname, cands.front().usr_key, cands.front().kind);
                    } else if (hit) {
                        cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                        cursor_res.symbol_name = mname;
                    }
                } else if (hit) {
                    cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                    cursor_res.symbol_name = mname;
                }
            }
            return;
        }

        if (std::strcmp(t, "lambda_expression") == 0) {
            size_t saved = locals_.size();
            TSNode params = ts_node_child_by_field_name(node, "parameters", 10);
            if (!ts_node_is_null(params)) {
                if (IsNodeType(params, "formal_parameters")) {
                    CollectFormalParams(params, pkg, type_usr);
                } else if (IsNodeType(params, "identifier")) {
                    AddLocalVar(params, {JavaType::Kind::UNKNOWN, "", ""}, true);
                } else if (IsNodeType(params, "inferred_parameters")) {
                    uint32_t pc = ts_node_named_child_count(params);
                    for (uint32_t i = 0; i < pc; ++i) {
                        TSNode id = ts_node_named_child(params, i);
                        if (IsNodeType(id, "identifier")) {
                            AddLocalVar(id, {JavaType::Kind::UNKNOWN, "", ""}, true);
                        }
                    }
                }
            }
            TSNode body = ts_node_child_by_field_name(node, "body", 4);
            if (!ts_node_is_null(body)) {
                if (IsNodeType(body, "block")) WalkStatement(body, pkg, type_usr);
                else WalkExpression(body, pkg, type_usr);
            }
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "cast_expression") == 0) {
            uint32_t cnt = ts_node_child_count(node);
            TSNode val = ts_node_child_by_field_name(node, "value", 5);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_child(node, i);
                if (!ts_node_is_null(val) && ts_node_eq(ch, val)) continue;
                if (IsNodeType(ch, "type_identifier") || IsNodeType(ch, "scoped_type_identifier") ||
                    IsNodeType(ch, "generic_type") || IsNodeType(ch, "array_type")) {
                    ResolveTypeRefNode(ch, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
                }
            }
            if (!ts_node_is_null(val)) WalkExpression(val, pkg, type_usr);
            return;
        }

        if (std::strcmp(t, "instanceof_expression") == 0) {
            TSNode left = ts_node_child_by_field_name(node, "left", 4);
            TSNode right = ts_node_child_by_field_name(node, "right", 5);
            TSNode pname = ts_node_child_by_field_name(node, "name", 4);
            WalkExpression(left, pkg, type_usr);
            JavaType rt{JavaType::Kind::UNKNOWN, "", ""};
            if (!ts_node_is_null(right)) {
                rt = ResolveTypeRefNode(right, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
            }
            if (!ts_node_is_null(pname) && IsNodeType(pname, "identifier")) {
                AddLocalVar(pname, rt, false);
            }
            return;
        }

        if (std::strcmp(t, "class_literal") == 0) {
            uint32_t nc = ts_node_named_child_count(node);
            for (uint32_t i = 0; i < nc; ++i) {
                ResolveTypeRefNode(ts_node_named_child(node, i), pkg, type_usr, RefKind::READ_OR_TYPE_REF);
            }
            return;
        }

        if (std::strcmp(t, "array_creation_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(node, "type", 4);
            if (!ts_node_is_null(tn)) {
                ResolveTypeRefNode(tn, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
            }
            uint32_t nc = ts_node_named_child_count(node);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode ch = ts_node_named_child(node, i);
                if (!ts_node_is_null(tn) && ts_node_eq(ch, tn)) continue;
                WalkExpression(ch, pkg, type_usr);
            }
            return;
        }

        if (std::strcmp(t, "type_identifier") == 0 ||
            std::strcmp(t, "scoped_type_identifier") == 0 ||
            std::strcmp(t, "generic_type") == 0) {
            ResolveTypeRefNode(node, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
            return;
        }

        if (std::strcmp(t, "identifier") == 0) {
            ResolveUnqualifiedIdentifier(node, pkg, type_usr);
            return;
        }

        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkExpression(ts_node_child(node, i), pkg, type_usr);
        }
    }

    void AddLocalVar(TSNode name_node, const JavaType& jt, bool is_param) {
        if (ts_node_is_null(name_node) || !IsNodeType(name_node, "identifier")) return;
        std::string vname = NodeText(name_node, ctx_.src);
        if (vname.empty() || vname == "_") return;
        JavaLocalVar lv;
        lv.name = vname;
        lv.type = jt;
        lv.is_param = is_param;
        uint32_t el = 1;
        FillNodeCoords(name_node, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, lv.decl_end_col);
        if (HitsCursor(name_node)) {
            cursor_res.outcome = JavaResolutionOutcome::DECL_SELF;
            cursor_res.symbol_name = vname;
            cursor_res.local_target = lv;
        }
        locals_.push_back(std::move(lv));
    }

    void WalkLocalVarDecl(TSNode node, const std::string& pkg, const std::string& type_usr) {
        TSNode tn = ts_node_child_by_field_name(node, "type", 4);
        std::string tstr = Trim(NodeText(tn, ctx_.src));
        bool is_var = (tstr == "var");
        JavaType explicit_t = is_var ? JavaType{} : ResolveTypeRefNode(tn, pkg, type_usr, RefKind::READ_OR_TYPE_REF);

        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (!IsNodeType(ch, "variable_declarator")) continue;
            TSNode vn = ts_node_child_by_field_name(ch, "name", 4);
            TSNode val = ts_node_child_by_field_name(ch, "value", 5);
            JavaType inferred_t = explicit_t;
            if (!ts_node_is_null(val)) {
                WalkExpression(val, pkg, type_usr);
                if (is_var) {
                    inferred_t = EvaluateJavaExprType(val, pkg, type_usr, locals_, ctx_);
                }
            }
            AddLocalVar(vn, inferred_t, false);
        }
    }

    void WalkStatement(TSNode node, const std::string& pkg, const std::string& type_usr) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t || ShouldSkipNode(t)) return;

        if (std::strcmp(t, "block") == 0 || std::strcmp(t, "constructor_body") == 0) {
            size_t saved = locals_.size();
            uint32_t cnt = ts_node_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                WalkStatement(ts_node_child(node, i), pkg, type_usr);
            }
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "local_variable_declaration") == 0) {
            WalkLocalVarDecl(node, pkg, type_usr);
            return;
        }

        if (std::strcmp(t, "enhanced_for_statement") == 0) {
            size_t saved = locals_.size();
            TSNode tn = ts_node_child_by_field_name(node, "type", 4);
            TSNode vn = ts_node_child_by_field_name(node, "name", 4);
            TSNode val = ts_node_child_by_field_name(node, "value", 5);
            TSNode body = ts_node_child_by_field_name(node, "body", 4);

            WalkExpression(val, pkg, type_usr);
            std::string tstr = Trim(NodeText(tn, ctx_.src));
            JavaType elem_t = (tstr == "var")
                                  ? JavaType{JavaType::Kind::UNKNOWN, "", ""}
                                  : ResolveTypeRefNode(tn, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
            AddLocalVar(vn, elem_t, false);
            if (!ts_node_is_null(body)) WalkStatement(body, pkg, type_usr);
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "for_statement") == 0) {
            size_t saved = locals_.size();
            uint32_t cnt = ts_node_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_child(node, i);
                if (IsNodeType(ch, "local_variable_declaration")) {
                    WalkLocalVarDecl(ch, pkg, type_usr);
                } else {
                    WalkStatement(ch, pkg, type_usr);
                }
            }
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "catch_clause") == 0) {
            size_t saved = locals_.size();
            uint32_t cnt = ts_node_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_child(node, i);
                if (IsNodeType(ch, "catch_formal_parameter")) {
                    TSNode pn = ts_node_child_by_field_name(ch, "name", 4);
                    JavaType ctype{JavaType::Kind::UNKNOWN, "", ""};
                    uint32_t pcnt = ts_node_named_child_count(ch);
                    for (uint32_t j = 0; j < pcnt; ++j) {
                        TSNode pch = ts_node_named_child(ch, j);
                        if (IsNodeType(pch, "catch_type")) {
                            uint32_t tcnt = ts_node_named_child_count(pch);
                            for (uint32_t k = 0; k < tcnt; ++k) {
                                JavaType jt = ResolveTypeRefNode(
                                    ts_node_named_child(pch, k), pkg, type_usr, RefKind::READ_OR_TYPE_REF);
                                if (ctype.kind == JavaType::Kind::UNKNOWN) ctype = jt;
                            }
                        }
                    }
                    AddLocalVar(pn, ctype, false);
                } else if (IsNodeType(ch, "block")) {
                    WalkStatement(ch, pkg, type_usr);
                }
            }
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "try_with_resources_statement") == 0) {
            size_t saved = locals_.size();
            TSNode res_spec = ts_node_child_by_field_name(node, "resources", 9);
            if (!ts_node_is_null(res_spec)) {
                uint32_t rc = ts_node_named_child_count(res_spec);
                for (uint32_t i = 0; i < rc; ++i) {
                    TSNode r = ts_node_named_child(res_spec, i);
                    if (!IsNodeType(r, "resource")) continue;
                    TSNode tn = ts_node_child_by_field_name(r, "type", 4);
                    TSNode vn = ts_node_child_by_field_name(r, "name", 4);
                    TSNode val = ts_node_child_by_field_name(r, "value", 5);
                    if (!ts_node_is_null(val)) WalkExpression(val, pkg, type_usr);
                    if (!ts_node_is_null(tn) && !ts_node_is_null(vn)) {
                        std::string tstr = Trim(NodeText(tn, ctx_.src));
                        JavaType rt = (tstr == "var")
                                          ? (!ts_node_is_null(val)
                                                 ? EvaluateJavaExprType(val, pkg, type_usr, locals_, ctx_)
                                                 : JavaType{})
                                          : ResolveTypeRefNode(tn, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
                        AddLocalVar(vn, rt, false);
                    } else {
                        uint32_t rnc = ts_node_named_child_count(r);
                        for (uint32_t k = 0; k < rnc; ++k) {
                            TSNode rch = ts_node_named_child(r, k);
                            if (IsNodeType(rch, "identifier") || IsNodeType(rch, "field_access")) {
                                WalkExpression(rch, pkg, type_usr);
                            }
                        }
                    }
                }
            }
            TSNode body = ts_node_child_by_field_name(node, "body", 4);
            if (!ts_node_is_null(body)) WalkStatement(body, pkg, type_usr);
            uint32_t nc = ts_node_named_child_count(node);
            for (uint32_t i = 0; i < nc; ++i) {
                TSNode ch = ts_node_named_child(node, i);
                if (IsNodeType(ch, "catch_clause") || IsNodeType(ch, "finally_clause")) {
                    WalkStatement(ch, pkg, type_usr);
                }
            }
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "class_declaration") == 0 ||
            std::strcmp(t, "interface_declaration") == 0 ||
            std::strcmp(t, "enum_declaration") == 0 ||
            std::strcmp(t, "record_declaration") == 0) {
            // Local class inside a method
            WalkContainer(node, pkg, type_usr);
            return;
        }

        if (std::strcmp(t, "method_invocation") == 0 ||
            std::strcmp(t, "field_access") == 0 ||
            std::strcmp(t, "object_creation_expression") == 0 ||
            std::strcmp(t, "explicit_constructor_invocation") == 0 ||
            std::strcmp(t, "method_reference") == 0 ||
            std::strcmp(t, "lambda_expression") == 0 ||
            std::strcmp(t, "cast_expression") == 0 ||
            std::strcmp(t, "instanceof_expression") == 0 ||
            std::strcmp(t, "class_literal") == 0 ||
            std::strcmp(t, "array_creation_expression") == 0 ||
            std::strcmp(t, "identifier") == 0) {
            WalkExpression(node, pkg, type_usr);
            return;
        }

        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkStatement(ts_node_child(node, i), pkg, type_usr);
        }
    }

    void CollectFormalParams(TSNode params_n, const std::string& pkg, const std::string& type_usr) {
        if (ts_node_is_null(params_n)) return;
        uint32_t pcnt = ts_node_named_child_count(params_n);
        for (uint32_t i = 0; i < pcnt; ++i) {
            TSNode p = ts_node_named_child(params_n, i);
            if (IsNodeType(p, "formal_parameter")) {
                TSNode ptype_n = ts_node_child_by_field_name(p, "type", 4);
                TSNode pname_n = ts_node_child_by_field_name(p, "name", 4);
                TSNode dim_n = ts_node_child_by_field_name(p, "dimensions", 10);
                JavaType pt = ResolveTypeRefNode(ptype_n, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
                if (!ts_node_is_null(dim_n)) {
                    pt.raw_dims += Trim(NodeText(dim_n, ctx_.src));
                }
                AddLocalVar(pname_n, pt, true);
            } else if (IsNodeType(p, "spread_parameter")) {
                JavaType pt{JavaType::Kind::UNKNOWN, "", ""};
                TSNode vn{};
                uint32_t sc = ts_node_named_child_count(p);
                for (uint32_t j = 0; j < sc; ++j) {
                    TSNode sch = ts_node_named_child(p, j);
                    if (IsNodeType(sch, "modifiers") || IsNodeType(sch, "annotation") ||
                        IsNodeType(sch, "marker_annotation")) {
                        continue;
                    }
                    if (IsNodeType(sch, "variable_declarator")) {
                        vn = ts_node_child_by_field_name(sch, "name", 4);
                    } else if (pt.kind == JavaType::Kind::UNKNOWN) {
                        pt = ResolveTypeRefNode(sch, pkg, type_usr, RefKind::READ_OR_TYPE_REF);
                        pt.raw_dims += "[]";
                    }
                }
                AddLocalVar(vn, pt, true);
            }
        }
    }

    void WalkParametersAndBody(
        TSNode params_n,
        TSNode body_n,
        const std::string& pkg,
        const std::string& type_usr) {
        size_t saved = locals_.size();
        CollectFormalParams(params_n, pkg, type_usr);
        if (!ts_node_is_null(body_n)) {
            WalkStatement(body_n, pkg, type_usr);
        }
        locals_.resize(saved);
    }

    void WalkAnnotationRefs(TSNode node, const std::string& pkg, const std::string& type_usr) {
        if (ts_node_is_null(node)) return;
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (IsNodeType(ch, "modifiers")) {
                WalkAnnotationRefs(ch, pkg, type_usr);
            } else if (IsNodeType(ch, "marker_annotation") || IsNodeType(ch, "annotation")) {
                TSNode aname = ts_node_child_by_field_name(ch, "name", 4);
                if (!ts_node_is_null(aname)) {
                    std::string raw = Trim(NodeText(aname, ctx_.src));
                    JavaType jt = ResolveJavaTypeName(raw, pkg, type_usr, ctx_);
                    TSNode tok = aname;
                    if (IsNodeType(aname, "scoped_identifier")) {
                        TSNode fn = ts_node_child_by_field_name(aname, "name", 4);
                        if (!ts_node_is_null(fn)) tok = fn;
                    }
                    if (jt.kind == JavaType::Kind::PROJECT_TYPE) {
                        EmitRef(tok, jt.usr_or_name, RefKind::READ_OR_TYPE_REF);
                        if (HitsCursor(aname)) {
                            SetCursorResolvedSymbol(ExtractShortTypeName(raw), jt.usr_or_name, SymbolKind::INTERFACE);
                        }
                    } else if (HitsCursor(aname)) {
                        cursor_res.outcome = JavaResolutionOutcome::EXTERNAL_DEP;
                        cursor_res.symbol_name = ExtractShortTypeName(raw);
                    }
                }
                TSNode aargs = ts_node_child_by_field_name(ch, "arguments", 9);
                if (!ts_node_is_null(aargs)) {
                    WalkExpression(aargs, pkg, type_usr);
                }
            }
        }
    }

    void WalkBaseTypeList(TSNode list_or_type, const std::string& pkg, const std::string& type_usr) {
        if (ts_node_is_null(list_or_type)) return;
        if (IsNodeType(list_or_type, "type_list")) {
            uint32_t nc = ts_node_named_child_count(list_or_type);
            for (uint32_t i = 0; i < nc; ++i) {
                ResolveTypeRefNode(ts_node_named_child(list_or_type, i), pkg, type_usr, RefKind::INHERIT_REF);
            }
        } else {
            ResolveTypeRefNode(list_or_type, pkg, type_usr, RefKind::INHERIT_REF);
        }
    }

    void WalkContainer(TSNode container, const std::string& pkg, const std::string& cur_type_usr) {
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(container, i);
            const char* ct = ts_node_type(ch);
            if (!ct || ShouldSkipNode(ct)) continue;

            if (std::strcmp(ct, "class_declaration") == 0 ||
                std::strcmp(ct, "interface_declaration") == 0 ||
                std::strcmp(ct, "enum_declaration") == 0 ||
                std::strcmp(ct, "record_declaration") == 0 ||
                std::strcmp(ct, "annotation_type_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string tname = NodeText(nn, ctx_.src);
                std::string next_type_usr = cur_type_usr.empty()
                                                ? BuildTypeUsr(pkg, tname)
                                                : (cur_type_usr + "." + tname);
                SymbolKind sk = SymbolKind::CLASS;
                if (std::strcmp(ct, "interface_declaration") == 0 ||
                    std::strcmp(ct, "annotation_type_declaration") == 0) {
                    sk = SymbolKind::INTERFACE;
                } else if (std::strcmp(ct, "enum_declaration") == 0) {
                    sk = SymbolKind::ENUM;
                }

                WalkAnnotationRefs(ch, pkg, next_type_usr);

                if (HitsCursor(nn)) {
                    cursor_res.outcome = JavaResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = tname;
                    cursor_res.target_usr = next_type_usr;
                    cursor_res.target_kind = sk;
                    cursor_res.decl_line = ts_node_start_point(nn).row + 1;
                }

                // Walk superclass / super_interfaces / extends_interfaces
                uint32_t mcnt = ts_node_child_count(ch);
                for (uint32_t j = 0; j < mcnt; ++j) {
                    TSNode mch = ts_node_child(ch, j);
                    if (IsNodeType(mch, "superclass")) {
                        if (ts_node_named_child_count(mch) > 0) {
                            ResolveTypeRefNode(
                                ts_node_named_child(mch, 0), pkg, next_type_usr, RefKind::INHERIT_REF);
                        }
                    } else if (IsNodeType(mch, "super_interfaces") || IsNodeType(mch, "extends_interfaces")) {
                        if (ts_node_named_child_count(mch) > 0) {
                            WalkBaseTypeList(ts_node_named_child(mch, 0), pkg, next_type_usr);
                        }
                    }
                }

                // Record parameters (`record Point(MyType a, int b)`)
                TSNode rec_params = ts_node_child_by_field_name(ch, "parameters", 10);
                if (!ts_node_is_null(rec_params)) {
                    uint32_t rpc = ts_node_named_child_count(rec_params);
                    for (uint32_t r = 0; r < rpc; ++r) {
                        TSNode rp = ts_node_named_child(rec_params, r);
                        if (!IsNodeType(rp, "formal_parameter")) continue;
                        TSNode ptn = ts_node_child_by_field_name(rp, "type", 4);
                        TSNode pnn = ts_node_child_by_field_name(rp, "name", 4);
                        ResolveTypeRefNode(ptn, pkg, next_type_usr, RefKind::READ_OR_TYPE_REF);
                        if (!ts_node_is_null(pnn) && HitsCursor(pnn)) {
                            std::string fn = NodeText(pnn, ctx_.src);
                            cursor_res.outcome = JavaResolutionOutcome::DECL_SELF;
                            cursor_res.symbol_name = fn;
                            cursor_res.target_usr = BuildFieldUsr(next_type_usr, fn);
                            cursor_res.target_kind = SymbolKind::FIELD;
                        }
                    }
                }

                TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                if (!ts_node_is_null(body)) {
                    WalkContainer(body, pkg, next_type_usr);
                }
                continue;
            }

            if (std::strcmp(ct, "enum_body") == 0 || std::strcmp(ct, "enum_body_declarations") == 0) {
                WalkContainer(ch, pkg, cur_type_usr);
                continue;
            }

            if (std::strcmp(ct, "enum_constant") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string ename = NodeText(nn, ctx_.src);
                WalkAnnotationRefs(ch, pkg, cur_type_usr);
                if (HitsCursor(nn)) {
                    cursor_res.outcome = JavaResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = ename;
                    cursor_res.target_usr = BuildFieldUsr(cur_type_usr, ename);
                    cursor_res.target_kind = SymbolKind::ENUM_MEMBER;
                }
                TSNode args = ts_node_child_by_field_name(ch, "arguments", 9);
                if (!ts_node_is_null(args)) WalkExpression(args, pkg, cur_type_usr);
                TSNode ebody = ts_node_child_by_field_name(ch, "body", 4);
                if (!ts_node_is_null(ebody)) WalkContainer(ebody, pkg, cur_type_usr);
                continue;
            }

            if (std::strcmp(ct, "method_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode ret_n = ts_node_child_by_field_name(ch, "type", 4);
                TSNode params_n = ts_node_child_by_field_name(ch, "parameters", 10);
                TSNode body_n = ts_node_child_by_field_name(ch, "body", 4);

                WalkAnnotationRefs(ch, pkg, cur_type_usr);
                ResolveTypeRefNode(ret_n, pkg, cur_type_usr, RefKind::READ_OR_TYPE_REF);

                std::string mname = NodeText(nn, ctx_.src);
                MethodSigParts sig_parts = ExtractMethodSigParts(params_n, ctx_.src);
                std::string musr = BuildMethodUsr(
                    cur_type_usr, mname, sig_parts.arity, sig_parts.norm_params_csv);

                if (HitsCursor(nn)) {
                    cursor_res.outcome = JavaResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = mname;
                    cursor_res.target_usr = musr;
                    cursor_res.target_kind = SymbolKind::METHOD;
                }

                // Walk throws clause if present
                uint32_t mcnt = ts_node_child_count(ch);
                for (uint32_t j = 0; j < mcnt; ++j) {
                    TSNode mch = ts_node_child(ch, j);
                    if (IsNodeType(mch, "throws")) {
                        uint32_t tc = ts_node_named_child_count(mch);
                        for (uint32_t k = 0; k < tc; ++k) {
                            ResolveTypeRefNode(
                                ts_node_named_child(mch, k), pkg, cur_type_usr, RefKind::READ_OR_TYPE_REF);
                        }
                    }
                }

                WalkParametersAndBody(params_n, body_n, pkg, cur_type_usr);
                continue;
            }

            if (std::strcmp(ct, "constructor_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode params_n = ts_node_child_by_field_name(ch, "parameters", 10);
                TSNode body_n = ts_node_child_by_field_name(ch, "body", 4);

                WalkAnnotationRefs(ch, pkg, cur_type_usr);
                MethodSigParts sig_parts = ExtractMethodSigParts(params_n, ctx_.src);
                std::string musr = BuildMethodUsr(
                    cur_type_usr, "<init>", sig_parts.arity, sig_parts.norm_params_csv);

                if (HitsCursor(nn)) {
                    cursor_res.outcome = JavaResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = NodeText(nn, ctx_.src);
                    cursor_res.target_usr = musr;
                    cursor_res.target_kind = SymbolKind::CONSTRUCTOR;
                }
                WalkParametersAndBody(params_n, body_n, pkg, cur_type_usr);
                continue;
            }

            if (std::strcmp(ct, "compact_constructor_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode body_n = ts_node_child_by_field_name(ch, "body", 4);
                TSNode parent_rec = ts_node_parent(container); // container is class_body, parent is record_declaration
                TSNode rec_params = ts_node_is_null(parent_rec)
                                        ? TSNode{}
                                        : ts_node_child_by_field_name(parent_rec, "parameters", 10);
                MethodSigParts sig_parts = ExtractMethodSigParts(rec_params, ctx_.src);
                std::string musr = BuildMethodUsr(
                    cur_type_usr, "<init>", sig_parts.arity, sig_parts.norm_params_csv);
                if (HitsCursor(nn)) {
                    cursor_res.outcome = JavaResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = NodeText(nn, ctx_.src);
                    cursor_res.target_usr = musr;
                    cursor_res.target_kind = SymbolKind::CONSTRUCTOR;
                }
                WalkParametersAndBody(rec_params, body_n, pkg, cur_type_usr);
                continue;
            }

            if (std::strcmp(ct, "field_declaration") == 0 || std::strcmp(ct, "constant_declaration") == 0) {
                WalkAnnotationRefs(ch, pkg, cur_type_usr);
                TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                ResolveTypeRefNode(tn, pkg, cur_type_usr, RefKind::READ_OR_TYPE_REF);
                uint32_t fcnt = ts_node_child_count(ch);
                for (uint32_t j = 0; j < fcnt; ++j) {
                    TSNode vd = ts_node_child(ch, j);
                    if (!IsNodeType(vd, "variable_declarator")) continue;
                    TSNode vn = ts_node_child_by_field_name(vd, "name", 4);
                    TSNode val = ts_node_child_by_field_name(vd, "value", 5);
                    std::string fname = NodeText(vn, ctx_.src);
                    if (HitsCursor(vn)) {
                        cursor_res.outcome = JavaResolutionOutcome::DECL_SELF;
                        cursor_res.symbol_name = fname;
                        cursor_res.target_usr = BuildFieldUsr(cur_type_usr, fname);
                        cursor_res.target_kind = SymbolKind::FIELD;
                    }
                    if (!ts_node_is_null(val)) {
                        WalkExpression(val, pkg, cur_type_usr);
                    }
                }
                continue;
            }

            if (std::strcmp(ct, "static_initializer") == 0 || std::strcmp(ct, "block") == 0) {
                WalkStatement(ch, pkg, cur_type_usr);
                continue;
            }
        }
    }
};

JavaCursorResult AnalyzeCursorInJava(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    JavaCursorResult res;
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    uint32_t byte_pos = lit.CharColToByteOffset(utf8_content, line_1based, char_col_0based);
    if (byte_pos == UINT32_MAX || byte_pos >= utf8_content.size()) {
        res.outcome = JavaResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_java())) {
        res.outcome = JavaResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) {
        res.outcome = JavaResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TSNode root = ts_tree_root_node(tree.t);
    TSNode leaf = FindLeafAtByte(root, byte_pos);
    if (IsNonSymbolJavaLeaf(leaf, utf8_content)) {
        res.outcome = JavaResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    JavaHeaderInfo header = ExtractHeaderInfo(root, rel_path, utf8_content);
    JavaFileContext ctx{rel_path, utf8_content, std::move(lit), view, std::move(header)};
    JavaBodyAnalyzer analyzer(0, ctx, false, byte_pos);
    analyzer.Analyze(root);
    if (analyzer.cursor_res.outcome == JavaResolutionOutcome::NONE) {
        analyzer.cursor_res.outcome = JavaResolutionOutcome::NOT_A_SYMBOL;
    }
    return analyzer.cursor_res;
}

const char* kExternalDepMsg = "目标定义位于外部 JDK 或第三方依赖（.jar），当前项目无对应源码";

} // namespace

bool JavaSemanticAdapter::ExtractFileDeclarations(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    FileIndexBatch& out_batch,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_java())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    out_batch.has_parse_error = ts_node_has_error(root);
    LineIndexTable lit = LineIndexTable::Build(utf8_content);

    JavaHeaderInfo header = ExtractHeaderInfo(root, rel_path, utf8_content);
    const std::string& pkg = header.package_name;
    const std::string serialized_imports = SerializeHeaderImportsForMeta(header);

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

    std::function<void(TSNode, const std::string&, const std::string&, bool)> extract_container =
        [&](TSNode container, const std::string& cur_type_usr, const std::string& cur_type_display, bool in_interface) {
            uint32_t cnt = ts_node_child_count(container);
            for (uint32_t i = 0; i < cnt; ++i) {
                if (cancel_token.load(std::memory_order_relaxed)) return;
                TSNode ch = ts_node_child(container, i);
                const char* ct = ts_node_type(ch);
                if (!ct) continue;

                if (std::strcmp(ct, "class_declaration") == 0 ||
                    std::strcmp(ct, "interface_declaration") == 0 ||
                    std::strcmp(ct, "enum_declaration") == 0 ||
                    std::strcmp(ct, "record_declaration") == 0 ||
                    std::strcmp(ct, "annotation_type_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string tname = NodeText(nn, utf8_content);
                    ModInfo mods = CollectJavaModifiers(ch, utf8_content);
                    std::string type_usr = cur_type_usr.empty()
                                               ? BuildTypeUsr(pkg, tname)
                                               : (cur_type_usr + "." + tname);

                    SymbolKind sk = SymbolKind::CLASS;
                    const char* kw = "class";
                    bool next_in_iface = false;
                    if (std::strcmp(ct, "interface_declaration") == 0) {
                        sk = SymbolKind::INTERFACE;
                        kw = "interface";
                        next_in_iface = true;
                    } else if (std::strcmp(ct, "annotation_type_declaration") == 0) {
                        sk = SymbolKind::INTERFACE;
                        kw = "@interface";
                        next_in_iface = true;
                    } else if (std::strcmp(ct, "enum_declaration") == 0) {
                        sk = SymbolKind::ENUM;
                        kw = "enum";
                    } else if (std::strcmp(ct, "record_declaration") == 0) {
                        sk = SymbolKind::CLASS;
                        kw = "record";
                    }

                    std::string sig = mods.text.empty() ? (std::string(kw) + " " + tname)
                                                        : (mods.text + " " + kw + " " + tname);
                    std::string container_disp = cur_type_display.empty() ? pkg : cur_type_display;
                    add_sym(type_usr, tname, sk, container_disp, sig, nn);

                    if (!pkg.empty()) {
                        out_batch.meta_entries.emplace_back("java_pkg::" + type_usr, pkg);
                    }
                    out_batch.meta_entries.emplace_back("java_pkg_file::" + pkg + "::" + tname, rel_path);
                    if (!serialized_imports.empty()) {
                        out_batch.meta_entries.emplace_back("java_type_imports::" + type_usr, serialized_imports);
                    }
                    if (mods.is_abstract || next_in_iface) {
                        out_batch.meta_entries.emplace_back("java_abstract::" + type_usr, "1");
                    }

                    // Extract preliminary EXTENDS / IMPLEMENTS edges
                    uint32_t mcnt = ts_node_child_count(ch);
                    for (uint32_t j = 0; j < mcnt; ++j) {
                        TSNode mch = ts_node_child(ch, j);
                        if (IsNodeType(mch, "superclass")) {
                            if (ts_node_named_child_count(mch) > 0) {
                                std::string bname = CleanJavaTypeRaw(
                                    NodeText(ts_node_named_child(mch, 0), utf8_content), false);
                                if (!bname.empty()) {
                                    out_batch.type_relations.push_back(TypeRelationRecord{
                                        0, type_usr, "java_pending::" + bname, RelationKind::EXTENDS, file_id});
                                }
                            }
                        } else if (IsNodeType(mch, "super_interfaces") || IsNodeType(mch, "extends_interfaces")) {
                            RelationKind rk = IsNodeType(mch, "extends_interfaces")
                                                  ? RelationKind::EXTENDS
                                                  : RelationKind::IMPLEMENTS;
                            if (ts_node_named_child_count(mch) > 0) {
                                TSNode tlist = ts_node_named_child(mch, 0);
                                uint32_t tc = ts_node_named_child_count(tlist);
                                for (uint32_t k = 0; k < tc; ++k) {
                                    std::string bname = CleanJavaTypeRaw(
                                        NodeText(ts_node_named_child(tlist, k), utf8_content), false);
                                    if (!bname.empty()) {
                                        out_batch.type_relations.push_back(TypeRelationRecord{
                                            0, type_usr, "java_pending::" + bname, rk, file_id});
                                    }
                                }
                            }
                        }
                    }

                    // Record components & canonical constructor (if not explicitly declared)
                    TSNode rec_params = ts_node_child_by_field_name(ch, "parameters", 10);
                    TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                    if (std::strcmp(ct, "record_declaration") == 0 && !ts_node_is_null(rec_params)) {
                        MethodSigParts rsig = ExtractMethodSigParts(rec_params, utf8_content);
                        bool has_explicit_canon = false;
                        std::unordered_set<std::string> explicit_zero_arg_methods;
                        if (!ts_node_is_null(body)) {
                            uint32_t bc = ts_node_child_count(body);
                            for (uint32_t b = 0; b < bc; ++b) {
                                TSNode bch = ts_node_child(body, b);
                                if (IsNodeType(bch, "compact_constructor_declaration")) {
                                    has_explicit_canon = true;
                                } else if (IsNodeType(bch, "constructor_declaration")) {
                                    MethodSigParts csig = ExtractMethodSigParts(
                                        ts_node_child_by_field_name(bch, "parameters", 10), utf8_content);
                                    if (csig.arity == rsig.arity && csig.norm_params_csv == rsig.norm_params_csv) {
                                        has_explicit_canon = true;
                                    }
                                } else if (IsNodeType(bch, "method_declaration")) {
                                    MethodSigParts msig = ExtractMethodSigParts(
                                        ts_node_child_by_field_name(bch, "parameters", 10), utf8_content);
                                    if (msig.arity == 0) {
                                        explicit_zero_arg_methods.insert(
                                            NodeText(ts_node_child_by_field_name(bch, "name", 4), utf8_content));
                                    }
                                }
                            }
                        }
                        if (!has_explicit_canon) {
                            std::string cusr = BuildMethodUsr(type_usr, "<init>", rsig.arity, rsig.norm_params_csv);
                            std::string csig = tname + Trim(NodeText(rec_params, utf8_content));
                            add_sym(cusr, tname, SymbolKind::CONSTRUCTOR, tname, csig, nn);
                        }
                        uint32_t rpc = ts_node_named_child_count(rec_params);
                        for (uint32_t r = 0; r < rpc; ++r) {
                            TSNode rp = ts_node_named_child(rec_params, r);
                            if (!IsNodeType(rp, "formal_parameter")) continue;
                            TSNode ptn = ts_node_child_by_field_name(rp, "type", 4);
                            TSNode pnn = ts_node_child_by_field_name(rp, "name", 4);
                            std::string rpt = Trim(NodeText(ptn, utf8_content));
                            std::string rpn = NodeText(pnn, utf8_content);
                            if (!rpn.empty()) {
                                std::string fusr = BuildFieldUsr(type_usr, rpn);
                                add_sym(fusr, rpn, SymbolKind::FIELD, tname, rpt + " " + rpn, pnn);
                                if (!rpt.empty()) out_batch.meta_entries.emplace_back("java_type::" + fusr, rpt);
                                if (explicit_zero_arg_methods.count(rpn) == 0) {
                                    std::string ausr = BuildMethodUsr(type_usr, rpn, 0, "");
                                    add_sym(ausr, rpn, SymbolKind::METHOD, tname, rpt + " " + rpn + "()", pnn);
                                    if (!rpt.empty()) out_batch.meta_entries.emplace_back("java_ret::" + ausr, rpt);
                                }
                            }
                        }
                    }

                    if (!ts_node_is_null(body)) {
                        extract_container(body, type_usr, tname, next_in_iface);
                    }
                    continue;
                }

                if (std::strcmp(ct, "enum_body") == 0 || std::strcmp(ct, "enum_body_declarations") == 0) {
                    extract_container(ch, cur_type_usr, cur_type_display, in_interface);
                    continue;
                }

                if (std::strcmp(ct, "enum_constant") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string ename = NodeText(nn, utf8_content);
                    add_sym(BuildFieldUsr(cur_type_usr, ename), ename, SymbolKind::ENUM_MEMBER,
                            cur_type_display, cur_type_display + "." + ename, nn);
                    continue;
                }

                if (std::strcmp(ct, "method_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode ret_n = ts_node_child_by_field_name(ch, "type", 4);
                    TSNode params_n = ts_node_child_by_field_name(ch, "parameters", 10);
                    TSNode body_n = ts_node_child_by_field_name(ch, "body", 4);

                    std::string mname = NodeText(nn, utf8_content);
                    std::string ret_str = Trim(NodeText(ret_n, utf8_content));
                    ModInfo mods = CollectJavaModifiers(ch, utf8_content);
                    MethodSigParts sig_parts = ExtractMethodSigParts(params_n, utf8_content);
                    std::string musr = BuildMethodUsr(
                        cur_type_usr, mname, sig_parts.arity, sig_parts.norm_params_csv);

                    std::string ptxt = Trim(NodeText(params_n, utf8_content));
                    std::string sig = (mods.text.empty() ? "" : (mods.text + " ")) + ret_str + " " + mname + ptxt;
                    add_sym(musr, mname, SymbolKind::METHOD, cur_type_display, Trim(sig), nn);

                    if (!ret_str.empty()) {
                        out_batch.meta_entries.emplace_back("java_ret::" + musr, ret_str);
                    }
                    if (mods.has_override) {
                        out_batch.meta_entries.emplace_back("java_override::" + musr, "1");
                    }
                    if (mods.is_abstract || (in_interface && ts_node_is_null(body_n) && !mods.is_default && !mods.is_static)) {
                        out_batch.meta_entries.emplace_back("java_abstract::" + musr, "1");
                    }
                    continue;
                }

                if (std::strcmp(ct, "constructor_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode params_n = ts_node_child_by_field_name(ch, "parameters", 10);
                    std::string cname = NodeText(nn, utf8_content);
                    ModInfo mods = CollectJavaModifiers(ch, utf8_content);
                    MethodSigParts sig_parts = ExtractMethodSigParts(params_n, utf8_content);
                    std::string musr = BuildMethodUsr(
                        cur_type_usr, "<init>", sig_parts.arity, sig_parts.norm_params_csv);
                    std::string sig = (mods.text.empty() ? "" : (mods.text + " ")) +
                                      cname + Trim(NodeText(params_n, utf8_content));
                    add_sym(musr, cname, SymbolKind::CONSTRUCTOR, cur_type_display, Trim(sig), nn);
                    continue;
                }

                if (std::strcmp(ct, "compact_constructor_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode parent_rec = ts_node_parent(container);
                    TSNode rec_params = ts_node_is_null(parent_rec)
                                            ? TSNode{}
                                            : ts_node_child_by_field_name(parent_rec, "parameters", 10);
                    std::string cname = NodeText(nn, utf8_content);
                    ModInfo mods = CollectJavaModifiers(ch, utf8_content);
                    MethodSigParts sig_parts = ExtractMethodSigParts(rec_params, utf8_content);
                    std::string musr = BuildMethodUsr(
                        cur_type_usr, "<init>", sig_parts.arity, sig_parts.norm_params_csv);
                    std::string sig = (mods.text.empty() ? "" : (mods.text + " ")) +
                                      cname + Trim(NodeText(rec_params, utf8_content));
                    add_sym(musr, cname, SymbolKind::CONSTRUCTOR, cur_type_display, Trim(sig), nn);
                    continue;
                }

                if (std::strcmp(ct, "field_declaration") == 0 || std::strcmp(ct, "constant_declaration") == 0) {
                    ModInfo mods = CollectJavaModifiers(ch, utf8_content);
                    bool is_const = in_interface || (mods.is_static && mods.is_final);
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    std::string tstr = Trim(NodeText(tn, utf8_content));
                    uint32_t fcnt = ts_node_child_count(ch);
                    for (uint32_t j = 0; j < fcnt; ++j) {
                        TSNode vd = ts_node_child(ch, j);
                        if (!IsNodeType(vd, "variable_declarator")) continue;
                        TSNode vn = ts_node_child_by_field_name(vd, "name", 4);
                        TSNode dim_n = ts_node_child_by_field_name(vd, "dimensions", 10);
                        std::string fname = NodeText(vn, utf8_content);
                        std::string full_t = ts_node_is_null(dim_n) ? tstr : (tstr + Trim(NodeText(dim_n, utf8_content)));
                        std::string musr = BuildFieldUsr(cur_type_usr, fname);
                        std::string sig = (mods.text.empty() ? "" : (mods.text + " ")) + full_t + " " + fname;
                        add_sym(musr, fname, is_const ? SymbolKind::CONSTANT : SymbolKind::FIELD,
                                cur_type_display, Trim(sig), vn);
                        if (!full_t.empty()) {
                            out_batch.meta_entries.emplace_back("java_type::" + musr, full_t);
                        }
                    }
                    continue;
                }
            }
        };

    extract_container(root, "", "", false);

    return !cancel_token.load(std::memory_order_relaxed);
}

bool JavaSemanticAdapter::ResolveFileReferences(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    ISymbolLookupView& project_view,
    std::vector<ReferenceRecord>& out_refs,
    std::vector<TypeRelationRecord>& out_stage_b_relations,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_java())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    JavaHeaderInfo header = ExtractHeaderInfo(root, rel_path, utf8_content);
    JavaFileContext ctx{rel_path, utf8_content, std::move(lit), project_view, std::move(header)};

    // 1. Resolve Stage B type_relations: canonicalize java_pending:: EXTENDS/IMPLEMENTS edges
    auto my_syms = project_view.FindSymbolsInFile(file_id);
    std::unordered_set<std::string> seen_types;
    for (const auto& s : my_syms) {
        if (s.kind == SymbolKind::CLASS || s.kind == SymbolKind::STRUCT ||
            s.kind == SymbolKind::INTERFACE || s.kind == SymbolKind::ENUM) {
            if (!seen_types.insert(s.usr_key).second) continue;
            auto raw_rels = project_view.FindRelationsBySub(s.usr_key);
            for (const auto& rr : raw_rels) {
                if (rr.file_id != file_id) continue;
                std::string sup_name = rr.super_usr_key;
                if (sup_name.rfind("java_pending::", 0) == 0) {
                    sup_name = sup_name.substr(14);
                } else if (sup_name.rfind("java::type::", 0) == 0) {
                    out_stage_b_relations.push_back(rr);
                    continue;
                }
                JavaType resolved = ResolveJavaTypeName(
                    sup_name, ctx.header.package_name, s.usr_key, ctx);
                if (resolved.kind == JavaType::Kind::PROJECT_TYPE) {
                    RelationKind rk = rr.relation_kind;
                    auto sup_syms = project_view.FindSymbolsByUsr(resolved.usr_or_name);
                    if (!sup_syms.empty() && sup_syms.front().kind == SymbolKind::INTERFACE &&
                        s.kind != SymbolKind::INTERFACE) {
                        rk = RelationKind::IMPLEMENTS;
                    }
                    out_stage_b_relations.push_back(
                        TypeRelationRecord{0, s.usr_key, resolved.usr_or_name, rk, file_id});
                }
            }
        }
    }

    // 2. Emit OVERRIDES_METHOD edges (sub_method_usr -> super_method_usr) transitively across EXTENDS/IMPLEMENTS
    for (const auto& s : my_syms) {
        if (s.kind != SymbolKind::METHOD) continue;
        std::string owner_usr, method_name, norm_params_csv;
        uint32_t arity = 0;
        if (!ParseMethodUsr(s.usr_key, owner_usr, method_name, arity, norm_params_csv)) continue;

        auto ancs = CollectJavaTypeAncestors(owner_usr, project_view, &out_stage_b_relations);
        if (ancs.size() <= 1) continue;

        bool has_override = (project_view.GetMetaValue("java_override::" + s.usr_key) == "1");
        std::unordered_set<std::string> emitted_supers;

        for (size_t i = 1; i < ancs.size(); ++i) {
            const std::string& anc = ancs[i];
            std::string exact_super_usr = BuildMethodUsr(anc, method_name, arity, norm_params_csv);
            auto exact_syms = project_view.FindSymbolsByUsr(exact_super_usr);
            if (!exact_syms.empty()) {
                if (emitted_supers.insert(exact_super_usr).second) {
                    out_stage_b_relations.push_back(TypeRelationRecord{
                        0, s.usr_key, exact_super_usr, RelationKind::OVERRIDES_METHOD, file_id});
                }
                continue;
            }

            // Generic / erased fallback when @Override or single matching-arity method exists on ancestor
            if (has_override || norm_params_csv.empty()) {
                std::string pfx = "java::method::" + TypeUsrToQualified(anc) + "::" +
                                  method_name + "#" + std::to_string(arity) + "(";
                auto cands = project_view.FindSymbolsByUsrPrefix(pfx);
                if (cands.size() == 1 && emitted_supers.insert(cands.front().usr_key).second) {
                    out_stage_b_relations.push_back(TypeRelationRecord{
                        0, s.usr_key, cands.front().usr_key, RelationKind::OVERRIDES_METHOD, file_id});
                }
            }
        }
    }

    // 3. Walk CST and emit semantic references
    JavaBodyAnalyzer analyzer(file_id, ctx, true);
    analyzer.Analyze(root);
    out_refs = std::move(analyzer.refs);
    return !cancel_token.load(std::memory_order_relaxed);
}

SemanticNavResponse JavaSemanticAdapter::QueryDefinition(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    JavaCursorResult cur = AnalyzeCursorInJava(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    switch (cur.outcome) {
        case JavaResolutionOutcome::NOT_A_SYMBOL:
        case JavaResolutionOutcome::NONE:
            resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
            resp.user_hint_message = "当前位置非可导航代码符号";
            return resp;
        case JavaResolutionOutcome::EXTERNAL_DEP:
            resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
            resp.user_hint_message = kExternalDepMsg;
            return resp;
        case JavaResolutionOutcome::DECL_SELF:
            resp.status = SemanticStatus::ALREADY_AT_DEFINITION;
            resp.user_hint_message = "当前位置即为该符号的定义处";
            return resp;
        case JavaResolutionOutcome::RESOLVED_LOCAL_VAR: {
            SemanticLocation loc;
            loc.rel_path = rel_path;
            loc.line = cur.local_target.decl_line;
            loc.start_col = cur.local_target.decl_start_col;
            loc.end_col = cur.local_target.decl_end_col;
            loc.kind = SymbolKind::VARIABLE;
            loc.container_name = FileStem(rel_path);
            loc.display_label = (cur.local_target.is_param ? "param " : "local ") + cur.local_target.name;
            resp.status = SemanticStatus::OK_SINGLE_TARGET;
            resp.locations.push_back(std::move(loc));
            return resp;
        }
        case JavaResolutionOutcome::RESOLVED_SYMBOL: {
            auto syms = view.FindSymbolsByUsr(cur.target_usr);
            if (syms.empty()) {
                resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
                resp.user_hint_message = kExternalDepMsg;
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

SemanticNavResponse JavaSemanticAdapter::QueryImplementation(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    JavaCursorResult cur = AnalyzeCursorInJava(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == JavaResolutionOutcome::NOT_A_SYMBOL || cur.outcome == JavaResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "当前位置非可导航代码符号";
        return resp;
    }
    if (cur.outcome == JavaResolutionOutcome::EXTERNAL_DEP) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = kExternalDepMsg;
        return resp;
    }
    if (cur.target_usr.empty()) {
        resp.status = SemanticStatus::NO_IMPLEMENTATION_FOUND;
        resp.user_hint_message = "当前项目内未找到该符号的子类覆写或实现";
        return resp;
    }

    const bool is_method_target = (cur.target_usr.rfind("java::method::", 0) == 0);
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
        if (view.GetMetaValue("java_abstract::" + u) == "1") continue;
        auto syms = view.FindSymbolsByUsr(u);
        for (const auto& s : syms) {
            if (s.kind == SymbolKind::INTERFACE) continue;
            std::string loc_key = s.rel_path + ":" + std::to_string(s.start_line) + ":" + std::to_string(s.start_col);
            if (seen_locs.insert(loc_key).second) {
                resp.locations.push_back(SymToLoc(s));
            }
        }
    }

    if (resp.locations.empty()) {
        resp.status = SemanticStatus::NO_IMPLEMENTATION_FOUND;
        resp.user_hint_message = "当前项目内未找到该符号的子类覆写或实现";
    } else if (resp.locations.size() == 1) {
        resp.status = SemanticStatus::OK_SINGLE_TARGET;
    } else {
        resp.status = SemanticStatus::OK_MULTIPLE_CANDIDATES;
    }
    return resp;
}

SemanticNavResponse JavaSemanticAdapter::QueryReferences(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    JavaCursorResult cur = AnalyzeCursorInJava(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == JavaResolutionOutcome::NOT_A_SYMBOL || cur.outcome == JavaResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "当前位置非可导航代码符号";
        return resp;
    }
    if (cur.outcome == JavaResolutionOutcome::EXTERNAL_DEP) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = kExternalDepMsg;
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
