#include "semantic/csharp_semantic_adapter.h"

#include <algorithm>
#include <cstring>
#include <queue>
#include <tree_sitter/api.h>
#include <unordered_map>
#include <unordered_set>

#include "common/project_scope.h"

extern "C" {
const TSLanguage* tree_sitter_c_sharp(void);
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
    size_t slash = rel_path.find_last_of('/');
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

std::string StripGenericAndSuffixes(const std::string& raw) {
    std::string t = Trim(raw);
    // Strip nullable '?' and array '[]'
    while (!t.empty() && (t.back() == '?' || t.back() == ' ')) {
        t.pop_back();
    }
    size_t arr = t.find('[');
    if (arr != std::string::npos) {
        t = Trim(t.substr(0, arr));
    }
    size_t gen = t.find('<');
    if (gen != std::string::npos) {
        t = Trim(t.substr(0, gen));
    }
    return t;
}

std::string ExtractShortTypeName(const std::string& qualified) {
    std::string base = StripGenericAndSuffixes(qualified);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(dot + 1);
}

const std::unordered_set<std::string>& CsPredefinedAndBclTypes() {
    static const std::unordered_set<std::string> kSet = {
        "void", "bool", "byte", "sbyte", "char", "decimal", "double", "float",
        "int", "uint", "nint", "nuint", "long", "ulong", "short", "ushort",
        "object", "string",
        "Object", "String", "Boolean", "Int32", "Int64", "Single", "Double", "Decimal",
        "Console", "Math", "Convert", "Environment", "DateTime", "TimeSpan", "Guid",
        "Exception", "ArgumentException", "ArgumentNullException", "InvalidOperationException",
        "NotImplementedException", "Task", "ValueTask", "CancellationToken",
        "List", "Dictionary", "HashSet", "Queue", "Stack", "IEnumerable", "IList",
        "ICollection", "IReadOnlyList", "IReadOnlyDictionary", "IDisposable",
        "Action", "Func", "Predicate", "EventHandler", "StringBuilder", "Encoding",
        "Path", "File", "Directory", "Stream", "MemoryStream", "Regex", "JsonSerializer",
        "Debug", "Trace", "Interlocked", "Monitor", "Array", "Enum", "Type"
    };
    return kSet;
}

const std::unordered_set<std::string>& CsKeywords() {
    static const std::unordered_set<std::string> kSet = {
        "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char",
        "checked", "class", "const", "continue", "decimal", "default", "delegate",
        "do", "double", "else", "enum", "event", "explicit", "extern", "false",
        "finally", "fixed", "float", "for", "foreach", "goto", "if", "implicit",
        "in", "int", "interface", "internal", "is", "lock", "long", "namespace",
        "new", "null", "object", "operator", "out", "override", "params", "private",
        "protected", "public", "readonly", "ref", "return", "sbyte", "sealed",
        "short", "sizeof", "stackalloc", "static", "string", "struct", "switch",
        "throw", "true", "try", "typeof", "uint", "ulong", "unchecked", "unsafe",
        "ushort", "using", "virtual", "void", "volatile", "while", "var", "dynamic",
        "async", "await", "record", "partial", "global", "get", "set", "init"
    };
    return kSet;
}

std::string CollectModifiers(TSNode decl_node, const std::string& src) {
    std::string mods;
    uint32_t cnt = ts_node_child_count(decl_node);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(decl_node, i);
        if (IsNodeType(ch, "modifier")) {
            std::string m = Trim(NodeText(ch, src));
            if (!m.empty()) {
                if (!mods.empty()) mods.push_back(' ');
                mods += m;
            }
        }
    }
    return mods;
}

bool HasModifier(const std::string& mods, const std::string& target) {
    size_t pos = 0;
    while (pos < mods.size()) {
        size_t sp = mods.find(' ', pos);
        if (sp == std::string::npos) sp = mods.size();
        if (mods.compare(pos, sp - pos, target) == 0) return true;
        pos = sp + 1;
    }
    return false;
}

uint32_t CountParameterListArity(TSNode param_list) {
    if (ts_node_is_null(param_list)) return 0;
    uint32_t cnt = 0;
    uint32_t n = ts_node_named_child_count(param_list);
    for (uint32_t i = 0; i < n; ++i) {
        TSNode ch = ts_node_named_child(param_list, i);
        if (IsNodeType(ch, "parameter")) cnt++;
    }
    return cnt;
}

uint32_t CountArgumentListArity(TSNode arg_list) {
    if (ts_node_is_null(arg_list)) return 0;
    uint32_t cnt = 0;
    uint32_t n = ts_node_named_child_count(arg_list);
    for (uint32_t i = 0; i < n; ++i) {
        TSNode ch = ts_node_named_child(arg_list, i);
        if (IsNodeType(ch, "argument")) cnt++;
    }
    return cnt;
}

struct CsType {
    enum class Kind {
        UNKNOWN = 0,
        DYNAMIC,
        PROJECT_TYPE, // usr_key e.g. "cs::Game.Battle.Hero"
        EXTERNAL_BCL
    };
    Kind kind = Kind::UNKNOWN;
    std::string usr_or_name;
};

struct CsLocalVar {
    std::string name;
    CsType type;
    uint32_t decl_line = 1;
    uint32_t decl_start_col = 0;
    uint32_t decl_end_col = 0;
    bool is_param = false;
};

struct CsFileContext {
    std::string rel_path;
    std::string src;
    LineIndexTable lit;
    ISymbolLookupView& view;
    std::vector<std::string> usings; // file usings + global usings
};

bool IsExternalNamespacePrefix(const std::string& qname) {
    return qname.rfind("System.", 0) == 0 || qname == "System" ||
           qname.rfind("Microsoft.", 0) == 0 || qname == "Microsoft" ||
           qname.rfind("UnityEngine.", 0) == 0 || qname == "UnityEngine" ||
           qname.rfind("Godot.", 0) == 0 || qname == "Godot";
}

// Resolves a C# type name string to a project type USR, DYNAMIC, or EXTERNAL_BCL.
CsType ResolveCSharpTypeName(
    const std::string& raw_type,
    const std::string& enclosing_ns,
    const std::string& enclosing_type_usr,
    const CsFileContext& ctx) {
    std::string clean = StripGenericAndSuffixes(raw_type);
    if (clean.empty()) return {CsType::Kind::UNKNOWN, ""};
    if (clean == "dynamic") return {CsType::Kind::DYNAMIC, "dynamic"};
    if (clean == "var") return {CsType::Kind::UNKNOWN, "var"};

    std::string short_name = ExtractShortTypeName(clean);
    auto candidates = ctx.view.FindSymbolsByName(short_name);

    // Filter to type declarations
    std::vector<SymbolRecord> type_cands;
    for (const auto& c : candidates) {
        if (c.kind == SymbolKind::CLASS || c.kind == SymbolKind::STRUCT ||
            c.kind == SymbolKind::INTERFACE || c.kind == SymbolKind::ENUM) {
            type_cands.push_back(c);
        }
    }

    if (!type_cands.empty()) {
        // If qualified (e.g., Game.Battle.Hero or Battle.Hero)
        if (clean.find('.') != std::string::npos) {
            std::string exact_usr = "cs::" + clean;
            for (const auto& c : type_cands) {
                if (c.usr_key == exact_usr) {
                    return {CsType::Kind::PROJECT_TYPE, c.usr_key};
                }
            }
            if (!enclosing_ns.empty()) {
                std::string ns_usr = "cs::" + enclosing_ns + "." + clean;
                for (const auto& c : type_cands) {
                    if (c.usr_key == ns_usr) {
                        return {CsType::Kind::PROJECT_TYPE, c.usr_key};
                    }
                }
            }
            for (const auto& u : ctx.usings) {
                std::string u_usr = "cs::" + u + "." + clean;
                for (const auto& c : type_cands) {
                    if (c.usr_key == u_usr) {
                        return {CsType::Kind::PROJECT_TYPE, c.usr_key};
                    }
                }
            }
        } else {
            // 1. Nested type inside enclosing_type_usr
            if (!enclosing_type_usr.empty()) {
                std::string nested_usr = enclosing_type_usr + "." + short_name;
                for (const auto& c : type_cands) {
                    if (c.usr_key == nested_usr) {
                        return {CsType::Kind::PROJECT_TYPE, c.usr_key};
                    }
                }
            }
            // 2. Same namespace or enclosing namespace prefixes
            std::string ns = enclosing_ns;
            while (!ns.empty()) {
                std::string try_usr = "cs::" + ns + "." + short_name;
                for (const auto& c : type_cands) {
                    if (c.usr_key == try_usr) {
                        return {CsType::Kind::PROJECT_TYPE, c.usr_key};
                    }
                }
                size_t dot = ns.find_last_of('.');
                if (dot == std::string::npos) break;
                ns = ns.substr(0, dot);
            }
            // 3. Imported using namespaces
            for (const auto& u : ctx.usings) {
                std::string try_usr = "cs::" + u + "." + short_name;
                for (const auto& c : type_cands) {
                    if (c.usr_key == try_usr) {
                        return {CsType::Kind::PROJECT_TYPE, c.usr_key};
                    }
                }
            }
            // 4. Global namespace
            std::string glob_usr = "cs::" + short_name;
            for (const auto& c : type_cands) {
                if (c.usr_key == glob_usr) {
                    return {CsType::Kind::PROJECT_TYPE, c.usr_key};
                }
            }
        }
    }

    if (CsPredefinedAndBclTypes().count(short_name) > 0 || IsExternalNamespacePrefix(clean)) {
        return {CsType::Kind::EXTERNAL_BCL, clean};
    }
    // Check if any using is external (like using System;) and symbol wasn't found in project
    return {CsType::Kind::EXTERNAL_BCL, clean};
}

// BFS over EXTENDS and IMPLEMENTS from start_type_usr
std::vector<std::string> CollectCsTypeAncestors(const std::string& start_type_usr, ISymbolLookupView& view) {
    std::vector<std::string> chain;
    std::unordered_set<std::string> visited;
    std::queue<std::string> q;
    q.push(start_type_usr);
    visited.insert(start_type_usr);

    while (!q.empty()) {
        std::string cur = q.front();
        q.pop();
        chain.push_back(cur);
        auto rels = view.FindRelationsBySub(cur);
        for (const auto& r : rels) {
            if (r.relation_kind != RelationKind::EXTENDS && r.relation_kind != RelationKind::IMPLEMENTS) {
                continue;
            }
            if (r.super_usr_key.rfind("cs::", 0) == 0 && visited.insert(r.super_usr_key).second) {
                q.push(r.super_usr_key);
            }
        }
    }
    return chain;
}

bool FindMemberInCsTypeHierarchy(
    const std::string& start_type_usr,
    const std::string& member_name,
    bool is_call,
    uint32_t arity,
    ISymbolLookupView& view,
    SymbolRecord& out_sym) {
    auto ancs = CollectCsTypeAncestors(start_type_usr, view);
    for (const auto& anc : ancs) {
        if (is_call) {
            std::string exact_usr = anc + "#" + member_name + "(" + std::to_string(arity) + ")";
            auto syms = view.FindSymbolsByUsr(exact_usr);
            if (!syms.empty()) {
                out_sym = syms.front();
                return true;
            }
            // Fallback: check property/field of delegate or method overload if single
            std::string prefix = anc + "#" + member_name + "(";
            auto overloads = view.FindSymbolsByUsrPrefix(prefix);
            if (overloads.size() == 1) {
                out_sym = overloads.front();
                return true;
            }
        } else {
            std::string mem_usr = anc + "#" + member_name;
            auto syms = view.FindSymbolsByUsr(mem_usr);
            if (!syms.empty()) {
                out_sym = syms.front();
                return true;
            }
            // Method group reference (e.g. Action cb = MyMethod;)
            auto overloads = view.FindSymbolsByUsrPrefix(anc + "#" + member_name + "(");
            if (!overloads.empty()) {
                out_sym = overloads.front();
                return true;
            }
            // Nested type
            auto nested = view.FindSymbolsByUsr(anc + "." + member_name);
            if (!nested.empty()) {
                out_sym = nested.front();
                return true;
            }
        }
    }
    return false;
}

std::string NamespaceOfTypeUsr(const std::string& type_usr) {
    if (type_usr.rfind("cs::", 0) != 0) return "";
    std::string rest = type_usr.substr(4);
    size_t dot = rest.find_last_of('.');
    return (dot == std::string::npos) ? "" : rest.substr(0, dot);
}

CsType ResolveStoredCsMemberType(
    const SymbolRecord& sym,
    const std::string& owner_type_usr,
    const CsFileContext& ctx) {
    std::string meta_key = (sym.kind == SymbolKind::METHOD || sym.kind == SymbolKind::FUNCTION)
                               ? ("ret::" + sym.usr_key)
                               : ("type::" + sym.usr_key);
    std::string raw_t = ctx.view.GetMetaValue(meta_key);
    if (raw_t.empty()) return {CsType::Kind::UNKNOWN, ""};
    if (raw_t == "dynamic") return {CsType::Kind::DYNAMIC, "dynamic"};
    std::string ns = NamespaceOfTypeUsr(owner_type_usr);
    return ResolveCSharpTypeName(raw_t, ns, owner_type_usr, ctx);
}

CsType EvaluateCsExprType(
    TSNode expr,
    const std::string& enclosing_ns,
    const std::string& enclosing_type_usr,
    const std::vector<CsLocalVar>& locals,
    const CsFileContext& ctx) {
    if (ts_node_is_null(expr)) return {CsType::Kind::UNKNOWN, ""};
    const char* t = ts_node_type(expr);
    if (!t) return {CsType::Kind::UNKNOWN, ""};

    if (std::strcmp(t, "parenthesized_expression") == 0) {
        if (ts_node_named_child_count(expr) > 0) {
            return EvaluateCsExprType(ts_node_named_child(expr, 0), enclosing_ns, enclosing_type_usr, locals, ctx);
        }
    }
    if (std::strcmp(t, "this_expression") == 0) {
        return {CsType::Kind::PROJECT_TYPE, enclosing_type_usr};
    }
    if (std::strcmp(t, "base_expression") == 0) {
        auto rels = ctx.view.FindRelationsBySub(enclosing_type_usr);
        for (const auto& r : rels) {
            if (r.relation_kind == RelationKind::EXTENDS && r.super_usr_key.rfind("cs::", 0) == 0) {
                return {CsType::Kind::PROJECT_TYPE, r.super_usr_key};
            }
        }
        return {CsType::Kind::EXTERNAL_BCL, "Object"};
    }
    if (std::strcmp(t, "predefined_type") == 0 ||
        std::strcmp(t, "integer_literal") == 0 ||
        std::strcmp(t, "real_literal") == 0 ||
        std::strcmp(t, "string_literal") == 0 ||
        std::strcmp(t, "verbatim_string_literal") == 0 ||
        std::strcmp(t, "boolean_literal") == 0) {
        return {CsType::Kind::EXTERNAL_BCL, NodeText(expr, ctx.src)};
    }
    if (std::strcmp(t, "object_creation_expression") == 0) {
        TSNode tn = ts_node_child_by_field_name(expr, "type", 4);
        return ResolveCSharpTypeName(NodeText(tn, ctx.src), enclosing_ns, enclosing_type_usr, ctx);
    }
    if (std::strcmp(t, "cast_expression") == 0) {
        TSNode tn = ts_node_child_by_field_name(expr, "type", 4);
        return ResolveCSharpTypeName(NodeText(tn, ctx.src), enclosing_ns, enclosing_type_usr, ctx);
    }
    if (std::strcmp(t, "identifier") == 0 || std::strcmp(t, "generic_name") == 0) {
        std::string name = StripGenericAndSuffixes(NodeText(expr, ctx.src));
        for (auto it = locals.rbegin(); it != locals.rend(); ++it) {
            if (it->name == name) return it->type;
        }
        if (!enclosing_type_usr.empty()) {
            SymbolRecord mem;
            if (FindMemberInCsTypeHierarchy(enclosing_type_usr, name, false, 0, ctx.view, mem)) {
                if (mem.kind == SymbolKind::CLASS || mem.kind == SymbolKind::STRUCT ||
                    mem.kind == SymbolKind::INTERFACE || mem.kind == SymbolKind::ENUM) {
                    return {CsType::Kind::PROJECT_TYPE, mem.usr_key};
                }
                return ResolveStoredCsMemberType(mem, enclosing_type_usr, ctx);
            }
        }
        return ResolveCSharpTypeName(name, enclosing_ns, enclosing_type_usr, ctx);
    }
    if (std::strcmp(t, "member_access_expression") == 0) {
        TSNode recv = ts_node_child_by_field_name(expr, "expression", 10);
        TSNode mnode = ts_node_child_by_field_name(expr, "name", 4);
        std::string mname = StripGenericAndSuffixes(NodeText(mnode, ctx.src));
        CsType rt = EvaluateCsExprType(recv, enclosing_ns, enclosing_type_usr, locals, ctx);
        if (rt.kind == CsType::Kind::DYNAMIC) return rt;
        if (rt.kind == CsType::Kind::PROJECT_TYPE) {
            SymbolRecord mem;
            if (FindMemberInCsTypeHierarchy(rt.usr_or_name, mname, false, 0, ctx.view, mem)) {
                if (mem.kind == SymbolKind::CLASS || mem.kind == SymbolKind::STRUCT ||
                    mem.kind == SymbolKind::INTERFACE || mem.kind == SymbolKind::ENUM) {
                    return {CsType::Kind::PROJECT_TYPE, mem.usr_key};
                }
                return ResolveStoredCsMemberType(mem, rt.usr_or_name, ctx);
            }
            return {CsType::Kind::EXTERNAL_BCL, mname};
        }
        if (rt.kind == CsType::Kind::EXTERNAL_BCL) {
            // Could be a namespace prefix like Game.Battle.Hero!
            std::string combined = NodeText(expr, ctx.src);
            CsType as_type = ResolveCSharpTypeName(combined, enclosing_ns, enclosing_type_usr, ctx);
            if (as_type.kind == CsType::Kind::PROJECT_TYPE) return as_type;
            return {CsType::Kind::EXTERNAL_BCL, mname};
        }
        return {CsType::Kind::UNKNOWN, ""};
    }
    if (std::strcmp(t, "invocation_expression") == 0) {
        TSNode fn = ts_node_child_by_field_name(expr, "function", 8);
        TSNode args = ts_node_child_by_field_name(expr, "arguments", 9);
        uint32_t arity = CountArgumentListArity(args);
        if (IsNodeType(fn, "identifier") || IsNodeType(fn, "generic_name")) {
            std::string fn_name = StripGenericAndSuffixes(NodeText(fn, ctx.src));
            if (!enclosing_type_usr.empty()) {
                SymbolRecord mem;
                if (FindMemberInCsTypeHierarchy(enclosing_type_usr, fn_name, true, arity, ctx.view, mem)) {
                    return ResolveStoredCsMemberType(mem, enclosing_type_usr, ctx);
                }
            }
            return {CsType::Kind::EXTERNAL_BCL, fn_name};
        }
        if (IsNodeType(fn, "member_access_expression")) {
            TSNode recv = ts_node_child_by_field_name(fn, "expression", 10);
            TSNode mnode = ts_node_child_by_field_name(fn, "name", 4);
            std::string mname = StripGenericAndSuffixes(NodeText(mnode, ctx.src));
            CsType rt = EvaluateCsExprType(recv, enclosing_ns, enclosing_type_usr, locals, ctx);
            if (rt.kind == CsType::Kind::DYNAMIC) return rt;
            if (rt.kind == CsType::Kind::PROJECT_TYPE) {
                SymbolRecord mem;
                if (FindMemberInCsTypeHierarchy(rt.usr_or_name, mname, true, arity, ctx.view, mem)) {
                    return ResolveStoredCsMemberType(mem, rt.usr_or_name, ctx);
                }
                return {CsType::Kind::EXTERNAL_BCL, mname};
            }
            return {CsType::Kind::EXTERNAL_BCL, mname};
        }
    }
    return {CsType::Kind::UNKNOWN, ""};
}

enum class CsResolutionOutcome {
    NONE = 0,
    DECL_SELF,
    RESOLVED_SYMBOL,
    RESOLVED_LOCAL_VAR,
    DYNAMIC_TYPE,
    EXTERNAL_BCL,
    NOT_A_SYMBOL
};

struct CsCursorResult {
    CsResolutionOutcome outcome = CsResolutionOutcome::NONE;
    std::string symbol_name;
    std::string target_usr;
    SymbolKind target_kind = SymbolKind::METHOD;
    uint32_t decl_line = 1;
    CsLocalVar local_target;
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

bool IsNonSymbolCsLeaf(TSNode leaf, const std::string& src) {
    if (ts_node_is_null(leaf)) return true;
    const char* t = ts_node_type(leaf);
    if (!t) return true;
    if (std::strcmp(t, "comment") == 0 ||
        std::strcmp(t, "string_literal") == 0 ||
        std::strcmp(t, "verbatim_string_literal") == 0 ||
        std::strcmp(t, "raw_string_literal") == 0 ||
        std::strcmp(t, "character_literal") == 0 ||
        std::strcmp(t, "string_literal_content") == 0 ||
        std::strcmp(t, "string_content") == 0 ||
        std::strcmp(t, "integer_literal") == 0 ||
        std::strcmp(t, "real_literal") == 0 ||
        std::strcmp(t, "boolean_literal") == 0 ||
        std::strcmp(t, "null_literal") == 0) {
        return true;
    }
    if (!ts_node_is_named(leaf)) return true;
    std::string txt = NodeText(leaf, src);
    if (CsKeywords().count(txt) > 0) return true;
    return !(std::strcmp(t, "identifier") == 0 || std::strcmp(t, "predefined_type") == 0);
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

// Collects usings (file-local + global) for a C# file
std::vector<std::string> CollectAllUsings(TSNode root, const std::string& src, ISymbolLookupView& view) {
    std::vector<std::string> usings;
    std::unordered_set<std::string> seen;
    auto add_u = [&](const std::string& ns) {
        std::string clean = Trim(ns);
        if (!clean.empty() && seen.insert(clean).second) {
            usings.push_back(clean);
        }
    };

    uint32_t cnt = ts_node_child_count(root);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(root, i);
        if (IsNodeType(ch, "using_directive")) {
            // Skip alias usings (name field set) for namespace list
            TSNode alias = ts_node_child_by_field_name(ch, "name", 4);
            if (!ts_node_is_null(alias)) continue;
            uint32_t ucnt = ts_node_named_child_count(ch);
            for (uint32_t j = 0; j < ucnt; ++j) {
                TSNode uch = ts_node_named_child(ch, j);
                if (IsNodeType(uch, "identifier") || IsNodeType(uch, "qualified_name")) {
                    add_u(NodeText(uch, src));
                }
            }
        }
    }

    auto globals = view.FindMetaByPrefix("cs_global_using::");
    for (const auto& kv : globals) {
        size_t pos = 0;
        while (pos < kv.second.size()) {
            size_t nl = kv.second.find('\n', pos);
            if (nl == std::string::npos) nl = kv.second.size();
            add_u(kv.second.substr(pos, nl - pos));
            pos = nl + 1;
        }
    }
    return usings;
}

class CsBodyAnalyzer {
public:
    CsBodyAnalyzer(
        int64_t file_id,
        const CsFileContext& ctx,
        bool collect_refs,
        uint32_t query_byte = UINT32_MAX)
        : file_id_(file_id), ctx_(ctx), collect_refs_(collect_refs), query_byte_(query_byte) {}

    std::vector<ReferenceRecord> refs;
    CsCursorResult cursor_res;

    void Analyze(TSNode root) {
        WalkContainer(root, "", "");
    }

private:
    int64_t file_id_;
    const CsFileContext& ctx_;
    bool collect_refs_;
    uint32_t query_byte_;
    std::vector<CsLocalVar> locals_;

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

    // Resolves a type node (identifier / qualified_name / generic_name / predefined_type)
    CsType ResolveTypeRefNode(
        TSNode type_node,
        const std::string& ns,
        const std::string& type_usr,
        RefKind rk) {
        if (ts_node_is_null(type_node)) return {CsType::Kind::UNKNOWN, ""};
        const char* nt = ts_node_type(type_node);
        if (!nt) return {CsType::Kind::UNKNOWN, ""};

        if (std::strcmp(nt, "nullable_type") == 0 || std::strcmp(nt, "array_type") == 0 ||
            std::strcmp(nt, "ref_type") == 0 || std::strcmp(nt, "scoped_type") == 0) {
            TSNode inner = ts_node_child_by_field_name(type_node, "type", 4);
            return ResolveTypeRefNode(inner, ns, type_usr, rk);
        }
        if (std::strcmp(nt, "generic_name") == 0) {
            // Walk type arguments too
            TSNode id_n = ts_node_named_child(type_node, 0);
            TSNode targs = ts_node_named_child(type_node, 1);
            if (!ts_node_is_null(targs)) {
                uint32_t ac = ts_node_named_child_count(targs);
                for (uint32_t i = 0; i < ac; ++i) {
                    ResolveTypeRefNode(ts_node_named_child(targs, i), ns, type_usr, RefKind::READ_OR_TYPE_REF);
                }
            }
            std::string raw = NodeText(id_n, ctx_.src);
            CsType ct = ResolveCSharpTypeName(raw, ns, type_usr, ctx_);
            if (ct.kind == CsType::Kind::PROJECT_TYPE) {
                EmitRef(id_n, ct.usr_or_name, rk);
                if (HitsCursor(id_n)) {
                    cursor_res.outcome = CsResolutionOutcome::RESOLVED_SYMBOL;
                    cursor_res.symbol_name = raw;
                    cursor_res.target_usr = ct.usr_or_name;
                    cursor_res.target_kind = SymbolKind::CLASS;
                }
            } else if (HitsCursor(id_n)) {
                cursor_res.outcome = (ct.kind == CsType::Kind::DYNAMIC)
                                         ? CsResolutionOutcome::DYNAMIC_TYPE
                                         : CsResolutionOutcome::EXTERNAL_BCL;
                cursor_res.symbol_name = raw;
            }
            return ct;
        }

        std::string raw = NodeText(type_node, ctx_.src);
        CsType ct = ResolveCSharpTypeName(raw, ns, type_usr, ctx_);
        TSNode ref_tok = type_node;
        if (std::strcmp(nt, "qualified_name") == 0) {
            TSNode rname = ts_node_child_by_field_name(type_node, "name", 4);
            if (!ts_node_is_null(rname)) ref_tok = rname;
        }
        if (ct.kind == CsType::Kind::PROJECT_TYPE) {
            EmitRef(ref_tok, ct.usr_or_name, rk);
            if (HitsCursor(type_node)) {
                cursor_res.outcome = CsResolutionOutcome::RESOLVED_SYMBOL;
                cursor_res.symbol_name = ExtractShortTypeName(raw);
                cursor_res.target_usr = ct.usr_or_name;
                cursor_res.target_kind = SymbolKind::CLASS;
            }
        } else if (HitsCursor(type_node)) {
            cursor_res.outcome = (ct.kind == CsType::Kind::DYNAMIC)
                                     ? CsResolutionOutcome::DYNAMIC_TYPE
                                     : CsResolutionOutcome::EXTERNAL_BCL;
            cursor_res.symbol_name = ExtractShortTypeName(raw);
        }
        return ct;
    }

    void WalkExpression(TSNode node, const std::string& ns, const std::string& type_usr) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "object_creation_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(node, "type", 4);
            if (!ts_node_is_null(tn)) {
                ResolveTypeRefNode(tn, ns, type_usr, RefKind::READ_OR_TYPE_REF);
            }
            TSNode args = ts_node_child_by_field_name(node, "arguments", 9);
            if (!ts_node_is_null(args)) WalkExpression(args, ns, type_usr);
            TSNode init = ts_node_child_by_field_name(node, "initializer", 11);
            if (!ts_node_is_null(init)) WalkExpression(init, ns, type_usr);
            return;
        }

        if (std::strcmp(t, "invocation_expression") == 0) {
            TSNode fn = ts_node_child_by_field_name(node, "function", 8);
            TSNode args = ts_node_child_by_field_name(node, "arguments", 9);
            uint32_t arity = CountArgumentListArity(args);

            if (IsNodeType(fn, "identifier") || IsNodeType(fn, "generic_name")) {
                TSNode tok = IsNodeType(fn, "generic_name") ? ts_node_named_child(fn, 0) : fn;
                std::string mname = StripGenericAndSuffixes(NodeText(tok, ctx_.src));
                bool hit = HitsCursor(tok);
                SymbolRecord mem;
                if (!type_usr.empty() && FindMemberInCsTypeHierarchy(type_usr, mname, true, arity, ctx_.view, mem)) {
                    EmitRef(tok, mem.usr_key, RefKind::CALL_INVOCATION);
                    if (hit) {
                        cursor_res.outcome = CsResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = mname;
                        cursor_res.target_usr = mem.usr_key;
                        cursor_res.target_kind = mem.kind;
                    }
                } else {
                    // Check if local delegate variable
                    bool found_local = false;
                    for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
                        if (it->name == mname) {
                            found_local = true;
                            if (hit) {
                                cursor_res.outcome = CsResolutionOutcome::RESOLVED_LOCAL_VAR;
                                cursor_res.symbol_name = mname;
                                cursor_res.local_target = *it;
                            }
                            break;
                        }
                    }
                    if (!found_local && hit) {
                        cursor_res.outcome = CsResolutionOutcome::EXTERNAL_BCL;
                        cursor_res.symbol_name = mname;
                    }
                }
            } else if (IsNodeType(fn, "member_access_expression")) {
                TSNode recv = ts_node_child_by_field_name(fn, "expression", 10);
                TSNode mnode = ts_node_child_by_field_name(fn, "name", 4);
                TSNode mtok = IsNodeType(mnode, "generic_name") ? ts_node_named_child(mnode, 0) : mnode;
                std::string mname = StripGenericAndSuffixes(NodeText(mtok, ctx_.src));

                WalkExpression(recv, ns, type_usr);
                CsType rt = EvaluateCsExprType(recv, ns, type_usr, locals_, ctx_);
                bool hit = HitsCursor(mtok);

                if (rt.kind == CsType::Kind::DYNAMIC) {
                    if (hit) {
                        cursor_res.outcome = CsResolutionOutcome::DYNAMIC_TYPE;
                        cursor_res.symbol_name = mname;
                    }
                } else if (rt.kind == CsType::Kind::PROJECT_TYPE) {
                    SymbolRecord mem;
                    if (FindMemberInCsTypeHierarchy(rt.usr_or_name, mname, true, arity, ctx_.view, mem)) {
                        EmitRef(mtok, mem.usr_key, RefKind::CALL_INVOCATION);
                        if (hit) {
                            cursor_res.outcome = CsResolutionOutcome::RESOLVED_SYMBOL;
                            cursor_res.symbol_name = mname;
                            cursor_res.target_usr = mem.usr_key;
                            cursor_res.target_kind = mem.kind;
                        }
                    } else if (hit) {
                        cursor_res.outcome = CsResolutionOutcome::EXTERNAL_BCL;
                        cursor_res.symbol_name = mname;
                    }
                } else if (hit) {
                    cursor_res.outcome = CsResolutionOutcome::EXTERNAL_BCL;
                    cursor_res.symbol_name = mname;
                }
            } else {
                WalkExpression(fn, ns, type_usr);
            }

            if (!ts_node_is_null(args)) {
                WalkExpression(args, ns, type_usr);
            }
            return;
        }

        if (std::strcmp(t, "member_access_expression") == 0) {
            TSNode recv = ts_node_child_by_field_name(node, "expression", 10);
            TSNode mnode = ts_node_child_by_field_name(node, "name", 4);
            TSNode mtok = IsNodeType(mnode, "generic_name") ? ts_node_named_child(mnode, 0) : mnode;
            std::string mname = StripGenericAndSuffixes(NodeText(mtok, ctx_.src));

            WalkExpression(recv, ns, type_usr);
            CsType rt = EvaluateCsExprType(recv, ns, type_usr, locals_, ctx_);
            bool hit = HitsCursor(mtok);

            if (rt.kind == CsType::Kind::DYNAMIC) {
                if (hit) {
                    cursor_res.outcome = CsResolutionOutcome::DYNAMIC_TYPE;
                    cursor_res.symbol_name = mname;
                }
            } else if (rt.kind == CsType::Kind::PROJECT_TYPE) {
                SymbolRecord mem;
                if (FindMemberInCsTypeHierarchy(rt.usr_or_name, mname, false, 0, ctx_.view, mem)) {
                    EmitRef(mtok, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) {
                        cursor_res.outcome = CsResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = mname;
                        cursor_res.target_usr = mem.usr_key;
                        cursor_res.target_kind = mem.kind;
                    }
                } else if (hit) {
                    cursor_res.outcome = CsResolutionOutcome::EXTERNAL_BCL;
                    cursor_res.symbol_name = mname;
                }
            } else {
                // Check if qualified type name e.g. Game.Battle.Hero
                CsType qtype = ResolveCSharpTypeName(NodeText(node, ctx_.src), ns, type_usr, ctx_);
                if (qtype.kind == CsType::Kind::PROJECT_TYPE) {
                    EmitRef(mtok, qtype.usr_or_name, RefKind::READ_OR_TYPE_REF);
                    if (hit) {
                        cursor_res.outcome = CsResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = mname;
                        cursor_res.target_usr = qtype.usr_or_name;
                        cursor_res.target_kind = SymbolKind::CLASS;
                    }
                } else if (hit) {
                    cursor_res.outcome = CsResolutionOutcome::EXTERNAL_BCL;
                    cursor_res.symbol_name = mname;
                }
            }
            return;
        }

        if (std::strcmp(t, "identifier") == 0) {
            std::string name = NodeText(node, ctx_.src);
            bool hit = HitsCursor(node);
            // 1. Local vars / params
            for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
                if (it->name == name) {
                    if (hit) {
                        cursor_res.outcome = CsResolutionOutcome::RESOLVED_LOCAL_VAR;
                        cursor_res.symbol_name = name;
                        cursor_res.local_target = *it;
                    }
                    return;
                }
            }
            // 2. Member in enclosing type hierarchy
            if (!type_usr.empty()) {
                SymbolRecord mem;
                if (FindMemberInCsTypeHierarchy(type_usr, name, false, 0, ctx_.view, mem)) {
                    EmitRef(node, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) {
                        cursor_res.outcome = CsResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = name;
                        cursor_res.target_usr = mem.usr_key;
                        cursor_res.target_kind = mem.kind;
                    }
                    return;
                }
            }
            // 3. Project type name
            CsType pt = ResolveCSharpTypeName(name, ns, type_usr, ctx_);
            if (pt.kind == CsType::Kind::PROJECT_TYPE) {
                EmitRef(node, pt.usr_or_name, RefKind::READ_OR_TYPE_REF);
                if (hit) {
                    cursor_res.outcome = CsResolutionOutcome::RESOLVED_SYMBOL;
                    cursor_res.symbol_name = name;
                    cursor_res.target_usr = pt.usr_or_name;
                    cursor_res.target_kind = SymbolKind::CLASS;
                }
                return;
            }
            if (hit) {
                cursor_res.outcome = (pt.kind == CsType::Kind::DYNAMIC)
                                         ? CsResolutionOutcome::DYNAMIC_TYPE
                                         : CsResolutionOutcome::EXTERNAL_BCL;
                cursor_res.symbol_name = name;
            }
            return;
        }

        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkExpression(ts_node_child(node, i), ns, type_usr);
        }
    }

    void WalkStatement(TSNode node, const std::string& ns, const std::string& type_usr) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "block") == 0) {
            size_t saved = locals_.size();
            uint32_t cnt = ts_node_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                WalkStatement(ts_node_child(node, i), ns, type_usr);
            }
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "local_declaration_statement") == 0) {
            uint32_t cnt = ts_node_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_child(node, i);
                if (IsNodeType(ch, "variable_declaration")) {
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    std::string tstr = Trim(NodeText(tn, ctx_.src));
                    bool is_var = (tstr == "var" || IsNodeType(tn, "implicit_type"));
                    CsType explicit_t = is_var ? CsType{} : ResolveTypeRefNode(tn, ns, type_usr, RefKind::READ_OR_TYPE_REF);

                    uint32_t vcnt = ts_node_child_count(ch);
                    for (uint32_t j = 0; j < vcnt; ++j) {
                        TSNode vdec = ts_node_child(ch, j);
                        if (!IsNodeType(vdec, "variable_declarator")) continue;
                        TSNode vname_n = ts_node_child_by_field_name(vdec, "name", 4);
                        std::string vname = NodeText(vname_n, ctx_.src);

                        // Walk initializer expression (e.g. equals_value_clause)
                        CsType inferred_t = explicit_t;
                        uint32_t dcnt = ts_node_named_child_count(vdec);
                        for (uint32_t k = 0; k < dcnt; ++k) {
                            TSNode dch = ts_node_named_child(vdec, k);
                            if (ts_node_eq(dch, vname_n)) continue;
                            TSNode rhs = dch;
                            if (IsNodeType(dch, "equals_value_clause") && ts_node_named_child_count(dch) > 0) {
                                rhs = ts_node_named_child(dch, 0);
                            }
                            WalkExpression(rhs, ns, type_usr);
                            if (is_var) {
                                inferred_t = EvaluateCsExprType(rhs, ns, type_usr, locals_, ctx_);
                            }
                        }

                        if (!vname.empty()) {
                            CsLocalVar lv;
                            lv.name = vname;
                            lv.type = inferred_t;
                            uint32_t el = 1;
                            FillNodeCoords(vname_n, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, lv.decl_end_col);
                            if (HitsCursor(vname_n)) {
                                cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                                cursor_res.symbol_name = vname;
                                cursor_res.local_target = lv;
                            }
                            locals_.push_back(std::move(lv));
                        }
                    }
                }
            }
            return;
        }

        if (std::strcmp(t, "foreach_statement") == 0) {
            size_t saved = locals_.size();
            TSNode tn = ts_node_child_by_field_name(node, "type", 4);
            TSNode left = ts_node_child_by_field_name(node, "left", 4);
            TSNode right = ts_node_child_by_field_name(node, "right", 5);
            WalkExpression(right, ns, type_usr);

            CsType elem_t{CsType::Kind::EXTERNAL_BCL, "object"};
            if (!ts_node_is_null(tn)) {
                std::string tstr = Trim(NodeText(tn, ctx_.src));
                if (tstr != "var" && !IsNodeType(tn, "implicit_type")) {
                    elem_t = ResolveTypeRefNode(tn, ns, type_usr, RefKind::READ_OR_TYPE_REF);
                }
            }
            if (!ts_node_is_null(left) && IsNodeType(left, "identifier")) {
                CsLocalVar lv;
                lv.name = NodeText(left, ctx_.src);
                lv.type = elem_t;
                uint32_t el = 1;
                FillNodeCoords(left, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, lv.decl_end_col);
                if (HitsCursor(left)) {
                    cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = lv.name;
                    cursor_res.local_target = lv;
                }
                locals_.push_back(std::move(lv));
            }
            TSNode body = ts_node_child_by_field_name(node, "body", 4);
            WalkStatement(body, ns, type_usr);
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "for_statement") == 0) {
            size_t saved = locals_.size();
            uint32_t cnt = ts_node_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_child(node, i);
                if (IsNodeType(ch, "variable_declaration")) {
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    CsType vt = ResolveTypeRefNode(tn, ns, type_usr, RefKind::READ_OR_TYPE_REF);
                    uint32_t vcnt = ts_node_child_count(ch);
                    for (uint32_t j = 0; j < vcnt; ++j) {
                        TSNode vd = ts_node_child(ch, j);
                        if (IsNodeType(vd, "variable_declarator")) {
                            TSNode vn = ts_node_child_by_field_name(vd, "name", 4);
                            CsLocalVar lv;
                            lv.name = NodeText(vn, ctx_.src);
                            lv.type = vt;
                            uint32_t el = 1;
                            FillNodeCoords(vn, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, lv.decl_end_col);
                            locals_.push_back(std::move(lv));
                        }
                    }
                } else {
                    WalkStatement(ch, ns, type_usr);
                }
            }
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "invocation_expression") == 0 ||
            std::strcmp(t, "member_access_expression") == 0 ||
            std::strcmp(t, "object_creation_expression") == 0 ||
            std::strcmp(t, "identifier") == 0) {
            WalkExpression(node, ns, type_usr);
            return;
        }

        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkStatement(ts_node_child(node, i), ns, type_usr);
        }
    }

    void WalkParametersAndBody(
        TSNode params_n,
        TSNode body_n,
        const std::string& ns,
        const std::string& type_usr) {
        size_t saved = locals_.size();
        if (!ts_node_is_null(params_n)) {
            uint32_t pcnt = ts_node_named_child_count(params_n);
            for (uint32_t i = 0; i < pcnt; ++i) {
                TSNode p = ts_node_named_child(params_n, i);
                if (!IsNodeType(p, "parameter")) continue;
                TSNode ptype_n = ts_node_child_by_field_name(p, "type", 4);
                TSNode pname_n = ts_node_child_by_field_name(p, "name", 4);
                CsType pt = ResolveTypeRefNode(ptype_n, ns, type_usr, RefKind::READ_OR_TYPE_REF);
                if (!ts_node_is_null(pname_n)) {
                    CsLocalVar lv;
                    lv.name = NodeText(pname_n, ctx_.src);
                    lv.type = pt;
                    uint32_t el = 1;
                    FillNodeCoords(pname_n, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, lv.decl_end_col);
                    lv.is_param = true;
                    if (HitsCursor(pname_n)) {
                        cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                        cursor_res.symbol_name = lv.name;
                        cursor_res.local_target = lv;
                    }
                    locals_.push_back(std::move(lv));
                }
            }
        }
        if (!ts_node_is_null(body_n)) {
            WalkStatement(body_n, ns, type_usr);
        }
        locals_.resize(saved);
    }

    void WalkContainer(TSNode container, std::string cur_ns, const std::string& cur_type_usr) {
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(container, i);
            const char* ct = ts_node_type(ch);
            if (!ct) continue;

            if (std::strcmp(ct, "file_scoped_namespace_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string nname = Trim(NodeText(nn, ctx_.src));
                cur_ns = cur_ns.empty() ? nname : (cur_ns + "." + nname);
                if (HitsCursor(nn)) {
                    cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = nname;
                    cursor_res.target_usr = "cs_ns::" + cur_ns;
                    cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                }
                continue;
            }
            if (std::strcmp(ct, "namespace_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string nname = Trim(NodeText(nn, ctx_.src));
                std::string sub_ns = cur_ns.empty() ? nname : (cur_ns + "." + nname);
                if (HitsCursor(nn)) {
                    cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = nname;
                    cursor_res.target_usr = "cs_ns::" + sub_ns;
                    cursor_res.target_kind = SymbolKind::MODULE_OR_NAMESPACE;
                }
                TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                if (!ts_node_is_null(body)) WalkContainer(body, sub_ns, "");
                continue;
            }
            if (std::strcmp(ct, "class_declaration") == 0 ||
                std::strcmp(ct, "interface_declaration") == 0 ||
                std::strcmp(ct, "struct_declaration") == 0 ||
                std::strcmp(ct, "record_declaration") == 0 ||
                std::strcmp(ct, "enum_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string tname = NodeText(nn, ctx_.src);
                std::string next_type_usr = cur_type_usr.empty()
                                                ? (cur_ns.empty() ? ("cs::" + tname) : ("cs::" + cur_ns + "." + tname))
                                                : (cur_type_usr + "." + tname);
                SymbolKind sk = SymbolKind::CLASS;
                if (std::strcmp(ct, "interface_declaration") == 0) sk = SymbolKind::INTERFACE;
                else if (std::strcmp(ct, "struct_declaration") == 0 || std::strcmp(ct, "record_declaration") == 0) {
                    sk = SymbolKind::STRUCT;
                } else if (std::strcmp(ct, "enum_declaration") == 0) sk = SymbolKind::ENUM;

                if (HitsCursor(nn)) {
                    cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = tname;
                    cursor_res.target_usr = next_type_usr;
                    cursor_res.target_kind = sk;
                    cursor_res.decl_line = ts_node_start_point(nn).row + 1;
                }

                // Walk base_list
                uint32_t mcnt = ts_node_child_count(ch);
                for (uint32_t j = 0; j < mcnt; ++j) {
                    TSNode mch = ts_node_child(ch, j);
                    if (IsNodeType(mch, "base_list")) {
                        uint32_t bcnt = ts_node_named_child_count(mch);
                        for (uint32_t k = 0; k < bcnt; ++k) {
                            TSNode bt = ts_node_named_child(mch, k);
                            if (IsNodeType(bt, "primary_constructor_base_type")) {
                                bt = ts_node_child_by_field_name(bt, "type", 4);
                            }
                            ResolveTypeRefNode(bt, cur_ns, next_type_usr, RefKind::INHERIT_REF);
                        }
                    }
                }

                TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                if (!ts_node_is_null(body)) WalkContainer(body, cur_ns, next_type_usr);
                continue;
            }
            if (std::strcmp(ct, "method_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode ret_n = ts_node_child_by_field_name(ch, "returns", 7);
                TSNode params_n = ts_node_child_by_field_name(ch, "parameters", 10);
                TSNode body_n = ts_node_child_by_field_name(ch, "body", 4);
                if (ts_node_is_null(body_n)) {
                    // Expression-bodied method (arrow_expression_clause)
                    uint32_t mc = ts_node_named_child_count(ch);
                    for (uint32_t j = 0; j < mc; ++j) {
                        TSNode sub = ts_node_named_child(ch, j);
                        if (IsNodeType(sub, "arrow_expression_clause")) {
                            body_n = sub;
                            break;
                        }
                    }
                }
                std::string mname = NodeText(nn, ctx_.src);
                uint32_t arity = CountParameterListArity(params_n);
                std::string musr = cur_type_usr + "#" + mname + "(" + std::to_string(arity) + ")";

                ResolveTypeRefNode(ret_n, cur_ns, cur_type_usr, RefKind::READ_OR_TYPE_REF);
                if (HitsCursor(nn)) {
                    cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = mname;
                    cursor_res.target_usr = musr;
                    cursor_res.target_kind = SymbolKind::METHOD;
                }
                WalkParametersAndBody(params_n, body_n, cur_ns, cur_type_usr);
                continue;
            }
            if (std::strcmp(ct, "constructor_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode params_n = ts_node_child_by_field_name(ch, "parameters", 10);
                TSNode body_n = ts_node_child_by_field_name(ch, "body", 4);
                uint32_t arity = CountParameterListArity(params_n);
                std::string musr = cur_type_usr + "#.ctor(" + std::to_string(arity) + ")";
                if (HitsCursor(nn)) {
                    cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = NodeText(nn, ctx_.src);
                    cursor_res.target_usr = musr;
                    cursor_res.target_kind = SymbolKind::CONSTRUCTOR;
                }
                WalkParametersAndBody(params_n, body_n, cur_ns, cur_type_usr);
                continue;
            }
            if (std::strcmp(ct, "property_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                std::string pname = NodeText(nn, ctx_.src);
                ResolveTypeRefNode(tn, cur_ns, cur_type_usr, RefKind::READ_OR_TYPE_REF);
                if (HitsCursor(nn)) {
                    cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = pname;
                    cursor_res.target_usr = cur_type_usr + "#" + pname;
                    cursor_res.target_kind = SymbolKind::PROPERTY;
                }
                TSNode acc = ts_node_child_by_field_name(ch, "accessors", 9);
                if (!ts_node_is_null(acc)) WalkStatement(acc, cur_ns, cur_type_usr);
                TSNode val = ts_node_child_by_field_name(ch, "value", 5);
                if (!ts_node_is_null(val)) WalkExpression(val, cur_ns, cur_type_usr);
                continue;
            }
            if (std::strcmp(ct, "field_declaration") == 0 || std::strcmp(ct, "event_field_declaration") == 0) {
                uint32_t fcnt = ts_node_child_count(ch);
                for (uint32_t j = 0; j < fcnt; ++j) {
                    TSNode fch = ts_node_child(ch, j);
                    if (IsNodeType(fch, "variable_declaration")) {
                        TSNode tn = ts_node_child_by_field_name(fch, "type", 4);
                        ResolveTypeRefNode(tn, cur_ns, cur_type_usr, RefKind::READ_OR_TYPE_REF);
                        uint32_t vcnt = ts_node_child_count(fch);
                        for (uint32_t k = 0; k < vcnt; ++k) {
                            TSNode vd = ts_node_child(fch, k);
                            if (!IsNodeType(vd, "variable_declarator")) continue;
                            TSNode vn = ts_node_child_by_field_name(vd, "name", 4);
                            std::string fname = NodeText(vn, ctx_.src);
                            if (HitsCursor(vn)) {
                                cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                                cursor_res.symbol_name = fname;
                                cursor_res.target_usr = cur_type_usr + "#" + fname;
                                cursor_res.target_kind = SymbolKind::FIELD;
                            }
                            uint32_t dcnt = ts_node_named_child_count(vd);
                            for (uint32_t d = 0; d < dcnt; ++d) {
                                TSNode dch = ts_node_named_child(vd, d);
                                if (!ts_node_eq(dch, vn)) {
                                    WalkExpression(dch, cur_ns, cur_type_usr);
                                }
                            }
                        }
                    }
                }
                continue;
            }
            if (std::strcmp(ct, "enum_member_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string mname = NodeText(nn, ctx_.src);
                if (HitsCursor(nn)) {
                    cursor_res.outcome = CsResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = mname;
                    cursor_res.target_usr = cur_type_usr + "#" + mname;
                    cursor_res.target_kind = SymbolKind::ENUM_MEMBER;
                }
                continue;
            }
        }
    }
};

CsCursorResult AnalyzeCursorInCSharp(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    CsCursorResult res;
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    uint32_t byte_pos = lit.CharColToByteOffset(utf8_content, line_1based, char_col_0based);
    if (byte_pos == UINT32_MAX || byte_pos >= utf8_content.size()) {
        res.outcome = CsResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_c_sharp())) {
        res.outcome = CsResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) {
        res.outcome = CsResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TSNode root = ts_tree_root_node(tree.t);
    TSNode leaf = FindLeafAtByte(root, byte_pos);
    if (IsNonSymbolCsLeaf(leaf, utf8_content)) {
        res.outcome = CsResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    CsFileContext ctx{rel_path, utf8_content, std::move(lit), view, CollectAllUsings(root, utf8_content, view)};
    CsBodyAnalyzer analyzer(0, ctx, false, byte_pos);
    analyzer.Analyze(root);
    if (analyzer.cursor_res.outcome == CsResolutionOutcome::NONE) {
        analyzer.cursor_res.outcome = CsResolutionOutcome::NOT_A_SYMBOL;
    }
    return analyzer.cursor_res;
}

} // namespace

bool CSharpSemanticAdapter::ExtractFileDeclarations(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    FileIndexBatch& out_batch,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_c_sharp())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    out_batch.has_parse_error = ts_node_has_error(root);
    LineIndexTable lit = LineIndexTable::Build(utf8_content);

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

    std::string global_usings;

    std::function<void(TSNode, std::string, const std::string&, const std::string&)> extract_container =
        [&](TSNode container, std::string cur_ns, const std::string& cur_type_usr, const std::string& cur_type_display) {
            uint32_t cnt = ts_node_child_count(container);
            for (uint32_t i = 0; i < cnt; ++i) {
                if (cancel_token.load(std::memory_order_relaxed)) return;
                TSNode ch = ts_node_child(container, i);
                const char* ct = ts_node_type(ch);
                if (!ct) continue;

                if (std::strcmp(ct, "using_directive") == 0) {
                    bool is_global = false;
                    uint32_t ucnt = ts_node_child_count(ch);
                    std::string ns_val;
                    for (uint32_t j = 0; j < ucnt; ++j) {
                        TSNode uch = ts_node_child(ch, j);
                        if (!ts_node_is_named(uch) && NodeText(uch, utf8_content) == "global") {
                            is_global = true;
                        } else if (IsNodeType(uch, "identifier") || IsNodeType(uch, "qualified_name")) {
                            TSNode alias = ts_node_child_by_field_name(ch, "name", 4);
                            if (ts_node_is_null(alias) || !ts_node_eq(uch, alias)) {
                                ns_val = Trim(NodeText(uch, utf8_content));
                            }
                        }
                    }
                    if (is_global && !ns_val.empty()) {
                        if (!global_usings.empty()) global_usings.push_back('\n');
                        global_usings += ns_val;
                    }
                    continue;
                }

                if (std::strcmp(ct, "file_scoped_namespace_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string nname = Trim(NodeText(nn, utf8_content));
                    cur_ns = cur_ns.empty() ? nname : (cur_ns + "." + nname);
                    add_sym("cs_ns::" + cur_ns, nname, SymbolKind::MODULE_OR_NAMESPACE, "", "namespace " + cur_ns, nn);
                    continue;
                }

                if (std::strcmp(ct, "namespace_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string nname = Trim(NodeText(nn, utf8_content));
                    std::string sub_ns = cur_ns.empty() ? nname : (cur_ns + "." + nname);
                    add_sym("cs_ns::" + sub_ns, nname, SymbolKind::MODULE_OR_NAMESPACE, cur_ns,
                            "namespace " + sub_ns, nn);
                    TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                    if (!ts_node_is_null(body)) {
                        extract_container(body, sub_ns, "", "");
                    }
                    continue;
                }

                if (std::strcmp(ct, "class_declaration") == 0 ||
                    std::strcmp(ct, "interface_declaration") == 0 ||
                    std::strcmp(ct, "struct_declaration") == 0 ||
                    std::strcmp(ct, "record_declaration") == 0 ||
                    std::strcmp(ct, "enum_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string tname = NodeText(nn, utf8_content);
                    std::string mods = CollectModifiers(ch, utf8_content);
                    std::string type_usr = cur_type_usr.empty()
                                               ? (cur_ns.empty() ? ("cs::" + tname) : ("cs::" + cur_ns + "." + tname))
                                               : (cur_type_usr + "." + tname);

                    SymbolKind sk = SymbolKind::CLASS;
                    const char* kw = "class";
                    if (std::strcmp(ct, "interface_declaration") == 0) { sk = SymbolKind::INTERFACE; kw = "interface"; }
                    else if (std::strcmp(ct, "struct_declaration") == 0) { sk = SymbolKind::STRUCT; kw = "struct"; }
                    else if (std::strcmp(ct, "record_declaration") == 0) { sk = SymbolKind::STRUCT; kw = "record"; }
                    else if (std::strcmp(ct, "enum_declaration") == 0) { sk = SymbolKind::ENUM; kw = "enum"; }

                    std::string sig = mods.empty() ? (std::string(kw) + " " + tname)
                                                   : (mods + " " + kw + " " + tname);
                    std::string container_disp = cur_type_display.empty() ? cur_ns : cur_type_display;
                    add_sym(type_usr, tname, sk, container_disp, sig, nn);
                    if (!mods.empty()) {
                        out_batch.meta_entries.emplace_back("cs_mod::" + type_usr, mods);
                    }

                    // Extract preliminary base_list edges
                    uint32_t mcnt = ts_node_child_count(ch);
                    for (uint32_t j = 0; j < mcnt; ++j) {
                        TSNode mch = ts_node_child(ch, j);
                        if (IsNodeType(mch, "base_list")) {
                            uint32_t bcnt = ts_node_named_child_count(mch);
                            for (uint32_t k = 0; k < bcnt; ++k) {
                                TSNode bt = ts_node_named_child(mch, k);
                                if (IsNodeType(bt, "primary_constructor_base_type")) {
                                    bt = ts_node_child_by_field_name(bt, "type", 4);
                                }
                                std::string bname = StripGenericAndSuffixes(NodeText(bt, utf8_content));
                                if (!bname.empty()) {
                                    out_batch.type_relations.push_back(TypeRelationRecord{
                                        0, type_usr, "cs_pending::" + bname, RelationKind::EXTENDS, file_id});
                                }
                            }
                        }
                    }

                    TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                    if (!ts_node_is_null(body)) {
                        extract_container(body, cur_ns, type_usr, tname);
                    }
                    continue;
                }

                if (std::strcmp(ct, "method_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode ret_n = ts_node_child_by_field_name(ch, "returns", 7);
                    TSNode params_n = ts_node_child_by_field_name(ch, "parameters", 10);
                    std::string mname = NodeText(nn, utf8_content);
                    std::string ret_str = Trim(NodeText(ret_n, utf8_content));
                    std::string mods = CollectModifiers(ch, utf8_content);
                    uint32_t arity = CountParameterListArity(params_n);
                    std::string musr = cur_type_usr + "#" + mname + "(" + std::to_string(arity) + ")";

                    std::string ptxt = Trim(NodeText(params_n, utf8_content));
                    std::string sig = (mods.empty() ? "" : (mods + " ")) + ret_str + " " + mname + ptxt;
                    add_sym(musr, mname, SymbolKind::METHOD, cur_type_display, Trim(sig), nn);
                    if (!ret_str.empty()) {
                        out_batch.meta_entries.emplace_back("ret::" + musr, ret_str);
                    }
                    if (!mods.empty()) {
                        out_batch.meta_entries.emplace_back("cs_mod::" + musr, mods);
                    }
                    continue;
                }

                if (std::strcmp(ct, "constructor_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode params_n = ts_node_child_by_field_name(ch, "parameters", 10);
                    std::string cname = NodeText(nn, utf8_content);
                    std::string mods = CollectModifiers(ch, utf8_content);
                    uint32_t arity = CountParameterListArity(params_n);
                    std::string musr = cur_type_usr + "#.ctor(" + std::to_string(arity) + ")";
                    std::string sig = (mods.empty() ? "" : (mods + " ")) + cname + Trim(NodeText(params_n, utf8_content));
                    add_sym(musr, cname, SymbolKind::CONSTRUCTOR, cur_type_display, Trim(sig), nn);
                    continue;
                }

                if (std::strcmp(ct, "property_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    std::string pname = NodeText(nn, utf8_content);
                    std::string tstr = Trim(NodeText(tn, utf8_content));
                    std::string mods = CollectModifiers(ch, utf8_content);
                    std::string musr = cur_type_usr + "#" + pname;
                    std::string sig = (mods.empty() ? "" : (mods + " ")) + tstr + " " + pname;
                    add_sym(musr, pname, SymbolKind::PROPERTY, cur_type_display, Trim(sig), nn);
                    if (!tstr.empty()) out_batch.meta_entries.emplace_back("type::" + musr, tstr);
                    if (!mods.empty()) out_batch.meta_entries.emplace_back("cs_mod::" + musr, mods);
                    continue;
                }

                if (std::strcmp(ct, "field_declaration") == 0 || std::strcmp(ct, "event_field_declaration") == 0) {
                    std::string mods = CollectModifiers(ch, utf8_content);
                    bool is_const = HasModifier(mods, "const");
                    uint32_t fcnt = ts_node_child_count(ch);
                    for (uint32_t j = 0; j < fcnt; ++j) {
                        TSNode fch = ts_node_child(ch, j);
                        if (IsNodeType(fch, "variable_declaration")) {
                            TSNode tn = ts_node_child_by_field_name(fch, "type", 4);
                            std::string tstr = Trim(NodeText(tn, utf8_content));
                            uint32_t vcnt = ts_node_child_count(fch);
                            for (uint32_t k = 0; k < vcnt; ++k) {
                                TSNode vd = ts_node_child(fch, k);
                                if (!IsNodeType(vd, "variable_declarator")) continue;
                                TSNode vn = ts_node_child_by_field_name(vd, "name", 4);
                                std::string fname = NodeText(vn, utf8_content);
                                std::string musr = cur_type_usr + "#" + fname;
                                std::string sig = (mods.empty() ? "" : (mods + " ")) + tstr + " " + fname;
                                add_sym(musr, fname, is_const ? SymbolKind::CONSTANT : SymbolKind::FIELD,
                                        cur_type_display, Trim(sig), vn);
                                if (!tstr.empty()) out_batch.meta_entries.emplace_back("type::" + musr, tstr);
                            }
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "event_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    std::string ename = NodeText(nn, utf8_content);
                    std::string tstr = Trim(NodeText(tn, utf8_content));
                    std::string musr = cur_type_usr + "#" + ename;
                    add_sym(musr, ename, SymbolKind::FIELD, cur_type_display, "event " + tstr + " " + ename, nn);
                    if (!tstr.empty()) out_batch.meta_entries.emplace_back("type::" + musr, tstr);
                    continue;
                }

                if (std::strcmp(ct, "enum_member_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string mname = NodeText(nn, utf8_content);
                    add_sym(cur_type_usr + "#" + mname, mname, SymbolKind::ENUM_MEMBER, cur_type_display, mname, nn);
                    continue;
                }
            }
        };

    extract_container(root, "", "", "");

    if (!global_usings.empty()) {
        out_batch.meta_entries.emplace_back("cs_global_using::" + std::to_string(file_id), global_usings);
    }

    return !cancel_token.load(std::memory_order_relaxed);
}

bool CSharpSemanticAdapter::ResolveFileReferences(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    ISymbolLookupView& project_view,
    std::vector<ReferenceRecord>& out_refs,
    std::vector<TypeRelationRecord>& out_stage_b_relations,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_c_sharp())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    CsFileContext ctx{rel_path, utf8_content, std::move(lit), project_view,
                      CollectAllUsings(root, utf8_content, project_view)};

    // 1. Resolve Stage B type_relations: canonicalize cs_pending:: edges & emit IMPLEMENTS / OVERRIDES_METHOD
    auto my_syms = project_view.FindSymbolsInFile(file_id);
    std::unordered_set<std::string> seen_types;
    std::vector<std::string> my_type_usrs;

    for (const auto& s : my_syms) {
        if (s.kind == SymbolKind::CLASS || s.kind == SymbolKind::STRUCT || s.kind == SymbolKind::INTERFACE) {
            if (seen_types.insert(s.usr_key).second) {
                my_type_usrs.push_back(s.usr_key);
                std::string ns = NamespaceOfTypeUsr(s.usr_key);
                auto raw_rels = project_view.FindRelationsBySub(s.usr_key);
                for (const auto& rr : raw_rels) {
                    if (rr.file_id != file_id) continue;
                    std::string sup_name = rr.super_usr_key;
                    if (sup_name.rfind("cs_pending::", 0) == 0) {
                        sup_name = sup_name.substr(12);
                    } else if (sup_name.rfind("cs::", 0) == 0) {
                        out_stage_b_relations.push_back(rr);
                        continue;
                    }
                    CsType resolved = ResolveCSharpTypeName(sup_name, ns, s.usr_key, ctx);
                    if (resolved.kind == CsType::Kind::PROJECT_TYPE) {
                        auto sup_syms = project_view.FindSymbolsByUsr(resolved.usr_or_name);
                        RelationKind rk = RelationKind::EXTENDS;
                        if (!sup_syms.empty() && sup_syms.front().kind == SymbolKind::INTERFACE) {
                            rk = RelationKind::IMPLEMENTS;
                        }
                        out_stage_b_relations.push_back(
                            TypeRelationRecord{0, s.usr_key, resolved.usr_or_name, rk, file_id});
                    }
                }
            }
        }
    }

    // Emit member-level IMPLEMENTS / OVERRIDES_METHOD edges for methods & properties
    for (const auto& s : my_syms) {
        if (s.kind != SymbolKind::METHOD && s.kind != SymbolKind::PROPERTY) continue;
        size_t hash = s.usr_key.find('#');
        if (hash == std::string::npos) continue;
        std::string owner_usr = s.usr_key.substr(0, hash);
        std::string member_suffix = s.usr_key.substr(hash); // "#StartBattle(1)" or "#Hp"

        // Walk ancestors (using newly resolved stage_b_relations + existing DB relations)
        std::vector<std::string> direct_supers;
        for (const auto& r : out_stage_b_relations) {
            if (r.sub_usr_key == owner_usr &&
                (r.relation_kind == RelationKind::EXTENDS || r.relation_kind == RelationKind::IMPLEMENTS)) {
                direct_supers.push_back(r.super_usr_key);
            }
        }
        std::unordered_set<std::string> visited;
        std::queue<std::string> q;
        for (const auto& ds : direct_supers) {
            if (visited.insert(ds).second) q.push(ds);
        }
        auto existing_rels = project_view.FindRelationsBySub(owner_usr);
        for (const auto& er : existing_rels) {
            if ((er.relation_kind == RelationKind::EXTENDS || er.relation_kind == RelationKind::IMPLEMENTS) &&
                er.super_usr_key.rfind("cs::", 0) == 0 &&
                visited.insert(er.super_usr_key).second) {
                q.push(er.super_usr_key);
            }
        }

        while (!q.empty()) {
            std::string anc = q.front();
            q.pop();
            std::string target_member_usr = anc + member_suffix;
            auto base_mems = project_view.FindSymbolsByUsr(target_member_usr);
            if (!base_mems.empty()) {
                auto anc_syms = project_view.FindSymbolsByUsr(anc);
                RelationKind mrk = (!anc_syms.empty() && anc_syms.front().kind == SymbolKind::INTERFACE)
                                       ? RelationKind::IMPLEMENTS
                                       : RelationKind::OVERRIDES_METHOD;
                out_stage_b_relations.push_back(
                    TypeRelationRecord{0, s.usr_key, target_member_usr, mrk, file_id});
            }
            for (const auto& er : project_view.FindRelationsBySub(anc)) {
                if ((er.relation_kind == RelationKind::EXTENDS || er.relation_kind == RelationKind::IMPLEMENTS) &&
                    er.super_usr_key.rfind("cs::", 0) == 0 &&
                    visited.insert(er.super_usr_key).second) {
                    q.push(er.super_usr_key);
                }
            }
        }
    }

    // 2. Collect semantic references across CST
    CsBodyAnalyzer analyzer(file_id, ctx, true);
    analyzer.Analyze(root);
    out_refs = std::move(analyzer.refs);
    return !cancel_token.load(std::memory_order_relaxed);
}

SemanticNavResponse CSharpSemanticAdapter::QueryDefinition(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    CsCursorResult cur = AnalyzeCursorInCSharp(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    switch (cur.outcome) {
        case CsResolutionOutcome::NOT_A_SYMBOL:
        case CsResolutionOutcome::NONE:
            resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
            resp.user_hint_message = "当前位置非可导航代码符号";
            return resp;
        case CsResolutionOutcome::DYNAMIC_TYPE:
            resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
            resp.user_hint_message = "C# dynamic 动态类型符号，无法在静态分析阶段确证跳转目标";
            return resp;
        case CsResolutionOutcome::EXTERNAL_BCL:
            resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
            resp.user_hint_message = "目标定义位于外部程序集，当前项目无对应源码";
            return resp;
        case CsResolutionOutcome::DECL_SELF: {
            // If cursor is on a partial type declaration that has sibling parts in other files,
            // return the sibling partial declaration(s) for effortless cross-file partial navigation!
            if (cur.target_kind == SymbolKind::CLASS || cur.target_kind == SymbolKind::STRUCT ||
                cur.target_kind == SymbolKind::INTERFACE) {
                auto syms = view.FindSymbolsByUsr(cur.target_usr);
                if (syms.size() > 1) {
                    for (const auto& s : syms) {
                        if (!(s.rel_path == rel_path && s.start_line == cur.decl_line)) {
                            resp.locations.push_back(SymToLoc(s));
                        }
                    }
                    if (!resp.locations.empty()) {
                        resp.status = (resp.locations.size() == 1)
                                          ? SemanticStatus::OK_SINGLE_TARGET
                                          : SemanticStatus::OK_MULTIPLE_CANDIDATES;
                        return resp;
                    }
                }
            }
            resp.status = SemanticStatus::ALREADY_AT_DEFINITION;
            resp.user_hint_message = "当前位置即为该符号的定义处";
            return resp;
        }
        case CsResolutionOutcome::RESOLVED_LOCAL_VAR: {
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
        case CsResolutionOutcome::RESOLVED_SYMBOL: {
            auto syms = view.FindSymbolsByUsr(cur.target_usr);
            if (syms.empty()) {
                resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
                resp.user_hint_message = "目标定义位于外部程序集，当前项目无对应源码";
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

SemanticNavResponse CSharpSemanticAdapter::QueryImplementation(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    CsCursorResult cur = AnalyzeCursorInCSharp(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == CsResolutionOutcome::NOT_A_SYMBOL || cur.outcome == CsResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "当前位置非可导航代码符号";
        return resp;
    }
    if (cur.outcome == CsResolutionOutcome::DYNAMIC_TYPE) {
        resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
        resp.user_hint_message = "C# dynamic 动态类型符号，无法在静态分析阶段确证跳转目标";
        return resp;
    }
    if (cur.outcome == CsResolutionOutcome::EXTERNAL_BCL) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = "目标定义位于外部程序集，当前项目无对应源码";
        return resp;
    }
    if (cur.target_usr.empty()) {
        resp.status = SemanticStatus::NO_IMPLEMENTATION_FOUND;
        resp.user_hint_message = "当前项目内未找到该符号的子类覆写或实现";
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
                r.relation_kind != RelationKind::IMPLEMENTS &&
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
        std::string mods = view.GetMetaValue("cs_mod::" + u);
        if (HasModifier(mods, "abstract")) continue;
        auto syms = view.FindSymbolsByUsr(u);
        for (const auto& s : syms) {
            if (s.kind == SymbolKind::INTERFACE) continue;
            resp.locations.push_back(SymToLoc(s));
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

SemanticNavResponse CSharpSemanticAdapter::QueryReferences(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    CsCursorResult cur = AnalyzeCursorInCSharp(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == CsResolutionOutcome::NOT_A_SYMBOL || cur.outcome == CsResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "当前位置非可导航代码符号";
        return resp;
    }
    if (cur.outcome == CsResolutionOutcome::DYNAMIC_TYPE) {
        resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
        resp.user_hint_message = "C# dynamic 动态类型符号，无法在静态分析阶段确证跳转目标";
        return resp;
    }
    if (cur.outcome == CsResolutionOutcome::EXTERNAL_BCL) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = "目标定义位于外部程序集，当前项目无对应源码";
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
