#include "semantic/cpp_semantic_adapter.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <queue>
#include <tree_sitter/api.h>
#include <unordered_map>
#include <unordered_set>

#include "common/fs_util.h"
#include "common/project_scope.h"
#include "vfs/readonly_vfs.h"

#if defined(CODEREADER_HAS_LIBCLANG)
#include <clang-c/Index.h>
#endif

extern "C" {
const TSLanguage* tree_sitter_c(void);
const TSLanguage* tree_sitter_cpp(void);
}

namespace codereader::semantic {

namespace {

// ----------------------------------------------------------------------------
// Tree-sitter RAII & AST Utilities
// ----------------------------------------------------------------------------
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

std::string CollapseSpaces(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool prev_space = false;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!out.empty() && !prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
        } else {
            out.push_back(c);
            prev_space = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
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

std::string LowerExt(const std::string& rel_path) {
    size_t slash = rel_path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? rel_path : rel_path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot == std::string::npos) return "";
    return common::FoldAsciiLower(base.substr(dot));
}

bool IsHeaderExt(const std::string& rel_path) {
    std::string ext = LowerExt(rel_path);
    return ext == ".h" || ext == ".hpp" || ext == ".hh" || ext == ".hxx" ||
           ext == ".ipp" || ext == ".tpp" || ext == ".inl";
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

bool ContainsWordToken(const std::string& text, const char* word) {
    size_t wlen = std::strlen(word);
    size_t pos = 0;
    while ((pos = text.find(word, pos)) != std::string::npos) {
        bool left_ok = (pos == 0) || (!std::isalnum(static_cast<unsigned char>(text[pos - 1])) && text[pos - 1] != '_');
        size_t end = pos + wlen;
        bool right_ok = (end >= text.size()) || (!std::isalnum(static_cast<unsigned char>(text[end])) && text[end] != '_');
        if (left_ok && right_ok) return true;
        pos = end;
    }
    return false;
}

const std::unordered_set<std::string>& CppKeywords() {
    static const std::unordered_set<std::string> kSet = {
        "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor",
        "bool", "break", "case", "catch", "char", "char8_t", "char16_t", "char32_t",
        "class", "compl", "concept", "const", "consteval", "constexpr", "constinit",
        "const_cast", "continue", "co_await", "co_return", "co_yield", "decltype",
        "default", "delete", "do", "double", "dynamic_cast", "else", "enum",
        "explicit", "export", "extern", "false", "final", "float", "for", "friend",
        "goto", "if", "inline", "int", "long", "mutable", "namespace", "new",
        "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "override",
        "private", "protected", "public", "register", "reinterpret_cast", "requires",
        "restrict", "return", "short", "signed", "sizeof", "static", "static_assert",
        "static_cast", "struct", "switch", "template", "this", "thread_local",
        "throw", "true", "try", "typedef", "typeid", "typename", "union", "unsigned",
        "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq"
    };
    return kSet;
}

const std::unordered_set<std::string>& CppStdLibSymbols() {
    static const std::unordered_set<std::string> kSet = {
        // C standard library functions & types
        "printf", "fprintf", "sprintf", "snprintf", "vsnprintf", "scanf", "sscanf",
        "puts", "putchar", "getchar", "fopen", "fclose", "fread", "fwrite", "fseek",
        "ftell", "fflush", "malloc", "calloc", "realloc", "free", "memcpy", "memmove",
        "memset", "memcmp", "strlen", "strcpy", "strncpy", "strcat", "strncat",
        "strcmp", "strncmp", "strchr", "strstr", "strtol", "strtoul", "atoi", "atof",
        "exit", "abort", "assert", "qsort", "bsearch", "abs", "labs", "sin", "cos",
        "sqrt", "pow", "floor", "ceil", "fabs", "time", "clock", "strerror", "perror",
        "open", "close", "read", "write", "lseek", "stat", "lstat", "fstat",
        "FILE", "size_t", "ssize_t", "ptrdiff_t", "intptr_t", "uintptr_t",
        "int8_t", "int16_t", "int32_t", "int64_t",
        "uint8_t", "uint16_t", "uint32_t", "uint64_t",
        "NULL", "EOF", "errno", "stdin", "stdout", "stderr",
        // C++ std namespace & common STL symbols
        "std", "string", "wstring", "string_view", "vector", "map", "unordered_map",
        "set", "unordered_set", "list", "deque", "array", "pair", "tuple", "optional",
        "variant", "any", "span", "unique_ptr", "shared_ptr", "weak_ptr",
        "make_unique", "make_shared", "move", "forward", "swap", "sort", "find",
        "cout", "cerr", "cin", "endl", "ostream", "istream", "ostringstream",
        "istringstream", "stringstream", "ifstream", "ofstream", "fstream",
        "function", "thread", "mutex", "lock_guard", "unique_lock", "atomic",
        "condition_variable", "exception", "runtime_error", "logic_error",
        "invalid_argument", "out_of_range", "to_string", "stoi", "stod",
        "begin", "end", "size", "empty", "push_back", "emplace_back", "clear"
    };
    return kSet;
}

bool IsNonSymbolCppLeaf(TSNode leaf, const std::string& src) {
    if (ts_node_is_null(leaf)) return true;
    const char* t = ts_node_type(leaf);
    if (!t) return true;
    if (std::strcmp(t, "comment") == 0 ||
        std::strcmp(t, "string_literal") == 0 ||
        std::strcmp(t, "raw_string_literal") == 0 ||
        std::strcmp(t, "char_literal") == 0 ||
        std::strcmp(t, "string_content") == 0 ||
        std::strcmp(t, "escape_sequence") == 0 ||
        std::strcmp(t, "system_lib_string") == 0 ||
        std::strcmp(t, "number_literal") == 0 ||
        std::strcmp(t, "true") == 0 ||
        std::strcmp(t, "false") == 0 ||
        std::strcmp(t, "null") == 0 ||
        std::strcmp(t, "nullptr") == 0 ||
        std::strcmp(t, "primitive_type") == 0 ||
        std::strcmp(t, "placeholder_type_specifier") == 0 ||
        std::strcmp(t, "auto") == 0 ||
        std::strcmp(t, "this") == 0) {
        return true;
    }
    if (!ts_node_is_named(leaf)) return true;
    std::string txt = NodeText(leaf, src);
    if (CppKeywords().count(txt) > 0) return true;
    return !(std::strcmp(t, "identifier") == 0 ||
             std::strcmp(t, "field_identifier") == 0 ||
             std::strcmp(t, "type_identifier") == 0 ||
             std::strcmp(t, "namespace_identifier") == 0 ||
             std::strcmp(t, "destructor_name") == 0);
}

// ----------------------------------------------------------------------------
// Type & Parameter Normalization Helpers
// ----------------------------------------------------------------------------
std::string StripTemplateArgs(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    int depth = 0;
    for (char c : s) {
        if (c == '<') {
            depth++;
        } else if (c == '>') {
            if (depth > 0) depth--;
        } else if (depth == 0) {
            out.push_back(c);
        }
    }
    return Trim(out);
}

std::string NormalizeBaseTypeText(std::string raw) {
    raw = StripTemplateArgs(raw);
    raw = CollapseSpaces(raw);
    // Strip leading struct/class/enum/union/typename
    const char* prefixes[] = {"struct ", "class ", "enum ", "union ", "typename "};
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const char* p : prefixes) {
            size_t plen = std::strlen(p);
            if (raw.rfind(p, 0) == 0) {
                raw = Trim(raw.substr(plen));
                stripped = true;
            }
        }
    }
    if (raw == "long int") raw = "long";
    else if (raw == "short int") raw = "short";
    else if (raw == "unsigned int") raw = "unsigned";
    else if (raw == "signed int") raw = "int";
    return raw;
}

// Normalizes a single type string (possibly with const, *, &) for parameter USR keys
std::string NormalizeSingleParamType(std::string type_text, int ptr_depth, int ref_kind /*0=none,1=&,2=&&*/) {
    std::string t = CollapseSpaces(type_text);
    // Strip leading struct/class/enum/typename
    const char* prefixes[] = {"struct ", "class ", "enum ", "union ", "typename "};
    for (const char* p : prefixes) {
        size_t plen = std::strlen(p);
        size_t pos = 0;
        while ((pos = t.find(p, pos)) != std::string::npos) {
            if (pos == 0 || t[pos - 1] == ' ') {
                t.erase(pos, plen);
            } else {
                pos += plen;
            }
        }
    }
    // Check if type_text already includes trailing * or &
    t = Trim(t);
    while (!t.empty() && (t.back() == '*' || t.back() == '&')) {
        if (t.back() == '*') ptr_depth++;
        else if (t.back() == '&') {
            if (t.size() >= 2 && t[t.size() - 2] == '&') {
                ref_kind = 2;
                t.pop_back();
            } else if (ref_kind == 0) {
                ref_kind = 1;
            }
        }
        t.pop_back();
        t = Trim(t);
    }

    // Strip top-level const on pass-by-value non-pointer/non-ref primitives
    if (ptr_depth == 0 && ref_kind == 0) {
        if (t.rfind("const ", 0) == 0) t = Trim(t.substr(6));
        if (t.size() > 6 && t.compare(t.size() - 6, 6, " const") == 0) {
            t = Trim(t.substr(0, t.size() - 6));
        }
    }
    if (t.rfind("volatile ", 0) == 0) t = Trim(t.substr(9));
    t = StripTemplateArgs(t);

    if (t == "long int") t = "long";
    else if (t == "short int") t = "short";
    else if (t == "unsigned int") t = "unsigned";
    else if (t == "signed int") t = "int";

    for (int i = 0; i < ptr_depth; ++i) t.push_back('*');
    if (ref_kind == 1) t.push_back('&');
    else if (ref_kind == 2) t += "&&";
    return t;
}

// Extracts pointer/ref depth and inner identifier/qualified_identifier from a declarator node
void UnwrapDeclarator(
    TSNode decl,
    int& ptr_depth,
    int& ref_kind,
    TSNode& out_name_node) {
    TSNode cur = decl;
    while (!ts_node_is_null(cur)) {
        const char* t = ts_node_type(cur);
        if (!t) break;
        if (std::strcmp(t, "pointer_declarator") == 0 ||
            std::strcmp(t, "abstract_pointer_declarator") == 0) {
            ptr_depth++;
            cur = ts_node_child_by_field_name(cur, "declarator", 10);
            if (ts_node_is_null(cur) && ts_node_named_child_count(decl) > 0) break;
        } else if (std::strcmp(t, "reference_declarator") == 0 ||
                   std::strcmp(t, "abstract_reference_declarator") == 0) {
            ref_kind = (std::strcmp(t, "reference_declarator") == 0 && ts_node_child_count(cur) > 0)
                           ? 1
                           : 1;
            // Check for '&&' child
            for (uint32_t i = 0; i < ts_node_child_count(cur); ++i) {
                TSNode ch = ts_node_child(cur, i);
                if (!ts_node_is_named(ch)) {
                    const char* nt = ts_node_type(ch);
                    if (nt && std::strcmp(nt, "&&") == 0) ref_kind = 2;
                }
            }
            TSNode next = ts_node_child_by_field_name(cur, "declarator", 10);
            if (ts_node_is_null(next) && ts_node_named_child_count(cur) > 0) {
                next = ts_node_named_child(cur, ts_node_named_child_count(cur) - 1);
            }
            cur = next;
        } else if (std::strcmp(t, "array_declarator") == 0 ||
                   std::strcmp(t, "abstract_array_declarator") == 0) {
            ptr_depth++;
            cur = ts_node_child_by_field_name(cur, "declarator", 10);
        } else if (std::strcmp(t, "parenthesized_declarator") == 0 ||
                   std::strcmp(t, "attributed_declarator") == 0) {
            if (ts_node_named_child_count(cur) > 0) {
                cur = ts_node_named_child(cur, 0);
            } else {
                break;
            }
        } else if (std::strcmp(t, "init_declarator") == 0) {
            cur = ts_node_child_by_field_name(cur, "declarator", 10);
        } else {
            break;
        }
    }
    out_name_node = cur;
}

// Finds function_declarator inside a declarator chain (returns null TSNode if not a function)
TSNode FindFunctionDeclarator(TSNode decl, int* out_ret_ptr = nullptr, int* out_ret_ref = nullptr) {
    TSNode cur = decl;
    while (!ts_node_is_null(cur)) {
        const char* t = ts_node_type(cur);
        if (!t) break;
        if (std::strcmp(t, "function_declarator") == 0) {
            return cur;
        }
        if (std::strcmp(t, "pointer_declarator") == 0) {
            if (out_ret_ptr) (*out_ret_ptr)++;
            cur = ts_node_child_by_field_name(cur, "declarator", 10);
        } else if (std::strcmp(t, "reference_declarator") == 0) {
            if (out_ret_ref) *out_ret_ref = 1;
            cur = ts_node_child_by_field_name(cur, "declarator", 10);
            if (ts_node_is_null(cur) && ts_node_named_child_count(decl) > 0) {
                cur = ts_node_named_child(decl, ts_node_named_child_count(decl) - 1);
            }
        } else if (std::strcmp(t, "parenthesized_declarator") == 0 ||
                   std::strcmp(t, "attributed_declarator") == 0) {
            if (ts_node_named_child_count(cur) > 0) {
                cur = ts_node_named_child(cur, 0);
            } else {
                break;
            }
        } else {
            break;
        }
    }
    return TSNode{};
}

// Builds normalized "(t1,t2,...)" parameter signature from a parameter_list node
std::string NormalizeParamListSignature(TSNode param_list, const std::string& src) {
    if (ts_node_is_null(param_list)) return "()";
    std::vector<std::string> parts;
    uint32_t cnt = ts_node_named_child_count(param_list);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_named_child(param_list, i);
        const char* ct = ts_node_type(ch);
        if (!ct) continue;
        if (std::strcmp(ct, "variadic_parameter") == 0 ||
            std::strcmp(ct, "variadic_parameter_declaration") == 0) {
            parts.push_back("...");
            continue;
        }
        if (std::strcmp(ct, "parameter_declaration") != 0 &&
            std::strcmp(ct, "optional_parameter_declaration") != 0) {
            continue;
        }
        TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
        TSNode dn = ts_node_child_by_field_name(ch, "declarator", 10);
        // Check for leading 'const' type_qualifier sibling before type
        bool has_leading_const = false;
        uint32_t ccnt = ts_node_child_count(ch);
        for (uint32_t j = 0; j < ccnt; ++j) {
            TSNode sub = ts_node_child(ch, j);
            if (IsNodeType(sub, "type_qualifier") && Trim(NodeText(sub, src)) == "const") {
                has_leading_const = true;
                break;
            }
        }
        std::string raw_t = NodeText(tn, src);
        if (has_leading_const && raw_t.find("const") == std::string::npos) {
            raw_t = "const " + raw_t;
        }
        int ptr_d = 0;
        int ref_k = 0;
        TSNode name_n{};
        if (!ts_node_is_null(dn)) {
            UnwrapDeclarator(dn, ptr_d, ref_k, name_n);
        }
        std::string norm = NormalizeSingleParamType(raw_t, ptr_d, ref_k);
        // C idiom: fn(void) means 0 parameters
        if (cnt == 1 && norm == "void" && ts_node_is_null(dn)) {
            return "()";
        }
        if (!norm.empty()) {
            parts.push_back(std::move(norm));
        }
    }
    std::string out = "(";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += parts[i];
    }
    out.push_back(')');
    return out;
}

// Unpacks qualified_identifier / scoped_identifier / template_type into scope segments + leaf token
void UnpackQualifiedName(
    TSNode node,
    const std::string& src,
    std::vector<std::string>& out_scope_parts,
    std::string& out_leaf_name,
    TSNode& out_leaf_node) {
    out_scope_parts.clear();
    out_leaf_name.clear();
    out_leaf_node = node;

    std::function<void(TSNode, bool)> collect = [&](TSNode cur, bool is_final) {
        if (ts_node_is_null(cur)) return;
        const char* t = ts_node_type(cur);
        if (!t) return;
        if (std::strcmp(t, "qualified_identifier") == 0 ||
            std::strcmp(t, "scoped_identifier") == 0 ||
            std::strcmp(t, "scoped_type_identifier") == 0 ||
            std::strcmp(t, "nested_namespace_specifier") == 0) {
            TSNode scope = ts_node_child_by_field_name(cur, "scope", 5);
            TSNode name = ts_node_child_by_field_name(cur, "name", 4);
            if (ts_node_is_null(scope) && ts_node_is_null(name)) {
                // nested_namespace_specifier has positional children
                uint32_t nc = ts_node_named_child_count(cur);
                for (uint32_t i = 0; i < nc; ++i) {
                    collect(ts_node_named_child(cur, i), is_final && (i + 1 == nc));
                }
                return;
            }
            if (!ts_node_is_null(scope)) collect(scope, false);
            if (!ts_node_is_null(name)) collect(name, is_final);
            return;
        }
        if (std::strcmp(t, "template_type") == 0 || std::strcmp(t, "template_function") == 0 ||
            std::strcmp(t, "template_method") == 0) {
            TSNode name = ts_node_child_by_field_name(cur, "name", 4);
            if (!ts_node_is_null(name)) {
                collect(name, is_final);
            } else if (ts_node_named_child_count(cur) > 0) {
                collect(ts_node_named_child(cur, 0), is_final);
            }
            return;
        }
        std::string txt = StripTemplateArgs(NodeText(cur, src));
        if (is_final) {
            out_leaf_name = txt;
            out_leaf_node = cur;
        } else if (!txt.empty()) {
            out_scope_parts.push_back(txt);
        }
    };

    collect(node, true);
}

std::string JoinScope(const std::vector<std::string>& parts, const std::string& sep = "::") {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].empty()) continue;
        if (!out.empty()) out += sep;
        out += parts[i];
    }
    return out;
}

std::vector<std::string> SplitScope(const std::string& s) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t sep = s.find("::", pos);
        if (sep == std::string::npos) {
            std::string seg = Trim(s.substr(pos));
            if (!seg.empty()) out.push_back(seg);
            break;
        }
        std::string seg = Trim(s.substr(pos, sep - pos));
        if (!seg.empty()) out.push_back(seg);
        pos = sep + 2;
    }
    return out;
}

bool HasStorageClass(TSNode decl_node, const std::string& src, const char* target) {
    uint32_t cnt = ts_node_child_count(decl_node);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(decl_node, i);
        if (IsNodeType(ch, "storage_class_specifier") && Trim(NodeText(ch, src)) == target) {
            return true;
        }
    }
    return false;
}

bool HasVirtualSpecifier(TSNode decl_node, TSNode fn_decl, const std::string& src) {
    uint32_t cnt = ts_node_child_count(decl_node);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(decl_node, i);
        const char* t = ts_node_type(ch);
        if (t && (std::strcmp(t, "virtual") == 0 ||
                  (std::strcmp(t, "virtual_specifier") == 0 && Trim(NodeText(ch, src)) == "virtual"))) {
            return true;
        }
    }
    if (!ts_node_is_null(fn_decl)) {
        uint32_t fcnt = ts_node_child_count(fn_decl);
        for (uint32_t i = 0; i < fcnt; ++i) {
            TSNode ch = ts_node_child(fn_decl, i);
            if (IsNodeType(ch, "virtual_specifier") && Trim(NodeText(ch, src)) == "override") {
                return true;
            }
        }
    }
    return false;
}

bool IsPureVirtualDeclaration(TSNode field_decl, const std::string& src) {
    TSNode dv = ts_node_child_by_field_name(field_decl, "default_value", 13);
    if (!ts_node_is_null(dv) && Trim(NodeText(dv, src)) == "0") {
        return true;
    }
    std::string txt = CollapseSpaces(NodeText(field_decl, src));
    return txt.find("= 0;") != std::string::npos || txt.find("=0;") != std::string::npos;
}

// ----------------------------------------------------------------------------
// USR Construction & Callable Helpers
// ----------------------------------------------------------------------------
struct ScopeState {
    std::vector<std::string> ns_parts;
    std::vector<std::string> type_parts;
    bool in_anon_ns = false;
    std::string rel_path;

    std::string QualifiedNs() const { return JoinScope(ns_parts); }
    std::string QualifiedType() const {
        std::vector<std::string> all = ns_parts;
        all.insert(all.end(), type_parts.begin(), type_parts.end());
        return JoinScope(all);
    }
    std::string DisplayContainer() const {
        if (!type_parts.empty()) return type_parts.back();
        return QualifiedNs();
    }
    std::string ScopePrefix() const {
        return in_anon_ns ? ("cpp::anon::" + rel_path + "::") : "cpp::";
    }
};

std::string MakeTypeUsr(const ScopeState& st, const std::string& name) {
    std::string q = st.QualifiedType();
    std::string full = q.empty() ? name : (q + "::" + name);
    return st.ScopePrefix() + "type::" + full;
}

std::string MakeFieldUsr(const ScopeState& st, const std::string& name) {
    std::string q = st.QualifiedType();
    std::string full = q.empty() ? name : (q + "::" + name);
    return st.ScopePrefix() + "field::" + full;
}

std::string MakeMethodUsr(const std::string& prefix, const std::string& qual_type,
                          const std::string& name, const std::string& norm_params) {
    return prefix + "method::" + qual_type + "::" + name + norm_params;
}

std::string MakeFuncUsr(const ScopeState& st, bool is_static, const std::string& name, const std::string& norm_params) {
    if (is_static && st.type_parts.empty()) {
        std::string qns = st.QualifiedNs();
        std::string full = qns.empty() ? name : (qns + "::" + name);
        return "cpp::static::" + st.rel_path + "::" + full + norm_params;
    }
    std::string qns = st.QualifiedNs();
    std::string full = qns.empty() ? name : (qns + "::" + name);
    return st.ScopePrefix() + "fn::" + full + norm_params;
}

std::string MakeVarUsr(const ScopeState& st, bool is_static, const std::string& name) {
    if (is_static && st.type_parts.empty()) {
        std::string qns = st.QualifiedNs();
        std::string full = qns.empty() ? name : (qns + "::" + name);
        return "cpp::static_var::" + st.rel_path + "::" + full;
    }
    std::string q = st.QualifiedType();
    std::string full = q.empty() ? name : (q + "::" + name);
    return st.ScopePrefix() + "var::" + full;
}

std::vector<std::string> ExtractUsrParamList(const std::string& usr) {
    std::vector<std::string> out;
    if (usr.empty() || usr.back() != ')') return out;
    size_t open = usr.rfind('(');
    if (open == std::string::npos || open + 1 >= usr.size() - 1) return out;
    std::string inner = usr.substr(open + 1, usr.size() - 1 - (open + 1));
    size_t pos = 0;
    while (pos < inner.size()) {
        size_t comma = inner.find(',', pos);
        if (comma == std::string::npos) comma = inner.size();
        std::string p = Trim(inner.substr(pos, comma - pos));
        if (!p.empty()) out.push_back(p);
        pos = comma + 1;
    }
    return out;
}

// Extracts base name prefix before '(' e.g. "cpp::fn::compute("
std::string UsrWithoutParams(const std::string& usr) {
    if (usr.empty() || usr.back() != ')') return usr;
    size_t open = usr.rfind('(');
    return (open == std::string::npos) ? usr : usr.substr(0, open);
}

// Looks up symbols matching a USR, also bridging cpp::fn:: <-> cpp::method:: if out-of-line qualified def differs
std::vector<SymbolRecord> FindSymbolsWithBridge(const std::string& usr, ISymbolLookupView& view) {
    auto syms = view.FindSymbolsByUsr(usr);
    if (usr.rfind("cpp::fn::", 0) == 0) {
        std::string alt = "cpp::method::" + usr.substr(9);
        auto extra = view.FindSymbolsByUsr(alt);
        syms.insert(syms.end(), extra.begin(), extra.end());
    } else if (usr.rfind("cpp::method::", 0) == 0) {
        std::string alt = "cpp::fn::" + usr.substr(13);
        auto extra = view.FindSymbolsByUsr(alt);
        syms.insert(syms.end(), extra.begin(), extra.end());
    }
    return syms;
}

// ----------------------------------------------------------------------------
// Scoped Type & Reference Analyzer (Phase B + Live Queries)
// ----------------------------------------------------------------------------
struct CppType {
    enum class Kind {
        UNKNOWN = 0,
        PROJECT_TYPE,      // usr_key e.g. "cpp::type::PacketA"
        BUILTIN_OR_STDLIB, // primitive or stdlib type
        UNRESOLVED_EXT     // unknown external type (e.g. from missing header)
    };
    Kind kind = Kind::UNKNOWN;
    std::string usr_or_name;
};

struct CppLocalVar {
    std::string name;
    CppType type;
    uint32_t decl_line = 1;
    uint32_t decl_start_col = 0;
    uint32_t decl_end_col = 0;
    bool is_param = false;
};

struct CppFileContext {
    std::string rel_path;
    std::string src;
    LineIndexTable lit;
    ISymbolLookupView& view;
    bool is_cpp = true;
    std::vector<std::string> using_namespaces;
    std::unordered_map<std::string, std::string> using_decls; // short -> qualified
    std::unordered_set<std::string> include_closure;
    bool has_missing_headers = false;
};

void CollectFileIncludesAndUsings(
    TSNode root,
    const std::string& rel_path,
    const std::string& src,
    ISymbolLookupView& view,
    std::vector<std::string>& out_using_ns,
    std::unordered_map<std::string, std::string>& out_using_decls,
    std::unordered_set<std::string>& out_include_closure,
    bool& out_has_missing_hdr) {
    out_has_missing_hdr = false;
    std::queue<std::string> q;
    q.push(rel_path);
    out_include_closure.insert(rel_path);

    while (!q.empty() && out_include_closure.size() < 256) {
        std::string cur = q.front();
        q.pop();
        if (!view.GetMetaValue("cpp_missing_hdr::" + cur).empty()) {
            out_has_missing_hdr = true;
        }
        std::string incs = view.GetMetaValue("cpp_inc::" + cur);
        size_t pos = 0;
        while (pos < incs.size()) {
            size_t nl = incs.find('\n', pos);
            if (nl == std::string::npos) nl = incs.size();
            std::string dep = Trim(incs.substr(pos, nl - pos));
            if (!dep.empty() && out_include_closure.insert(dep).second) {
                q.push(dep);
            }
            pos = nl + 1;
        }
    }

    std::unordered_set<std::string> seen_ns;
    std::function<void(TSNode)> scan = [&](TSNode node) {
        if (ts_node_is_null(node)) return;
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* ct = ts_node_type(ch);
            if (!ct) continue;
            if (std::strcmp(ct, "using_declaration") == 0) {
                bool is_ns = false;
                std::string target;
                for (uint32_t j = 0; j < ts_node_child_count(ch); ++j) {
                    TSNode sub = ts_node_child(ch, j);
                    if (!ts_node_is_named(sub) && NodeText(sub, src) == "namespace") {
                        is_ns = true;
                    } else if (ts_node_is_named(sub)) {
                        std::vector<std::string> sp;
                        std::string leaf;
                        TSNode ln{};
                        UnpackQualifiedName(sub, src, sp, leaf, ln);
                        target = sp.empty() ? leaf : (JoinScope(sp) + "::" + leaf);
                    }
                }
                if (!target.empty()) {
                    if (is_ns) {
                        if (seen_ns.insert(target).second) out_using_ns.push_back(target);
                    } else {
                        auto parts = SplitScope(target);
                        if (!parts.empty()) out_using_decls[parts.back()] = target;
                    }
                }
            } else if (std::strcmp(ct, "preproc_ifdef") == 0 ||
                       std::strcmp(ct, "preproc_if") == 0 ||
                       std::strcmp(ct, "preproc_else") == 0 ||
                       std::strcmp(ct, "preproc_elif") == 0) {
                scan(ch);
            }
        }
    };
    scan(root);
}

std::string UnwrapTypeAliasUsr(const std::string& type_usr, ISymbolLookupView& view) {
    std::string cur = type_usr;
    std::unordered_set<std::string> seen;
    while (seen.insert(cur).second) {
        std::string alias_target = view.GetMetaValue("cpp_alias::" + cur);
        if (alias_target.empty()) break;
        auto syms = view.FindSymbolsByUsr(alias_target);
        if (syms.empty()) break;
        cur = alias_target;
    }
    return cur;
}

std::vector<std::string> CollectCppTypeAncestors(const std::string& start_type_usr, ISymbolLookupView& view) {
    std::vector<std::string> chain;
    std::unordered_set<std::string> visited;
    std::queue<std::string> q;
    std::string base_usr = UnwrapTypeAliasUsr(start_type_usr, view);
    q.push(base_usr);
    visited.insert(base_usr);

    while (!q.empty()) {
        std::string cur = q.front();
        q.pop();
        chain.push_back(cur);
        auto rels = view.FindRelationsBySub(cur);
        for (const auto& r : rels) {
            if (r.relation_kind != RelationKind::EXTENDS) continue;
            if (visited.insert(r.super_usr_key).second) {
                q.push(r.super_usr_key);
            }
        }
    }
    return chain;
}

CppType ResolveCppTypeName(
    const std::string& raw_type,
    const ScopeState& scope,
    const std::unordered_set<std::string>& template_params,
    const CppFileContext& ctx) {
    std::string clean = NormalizeBaseTypeText(raw_type);
    if (clean.empty()) return {CppType::Kind::UNKNOWN, ""};

    // Strip pointer/reference suffixes if present
    while (!clean.empty() && (clean.back() == '*' || clean.back() == '&' || clean.back() == ' ')) {
        clean.pop_back();
    }
    if (clean.rfind("const ", 0) == 0) clean = Trim(clean.substr(6));
    if (clean.size() > 6 && clean.compare(clean.size() - 6, 6, " const") == 0) {
        clean = Trim(clean.substr(0, clean.size() - 6));
    }
    if (clean.empty()) return {CppType::Kind::UNKNOWN, ""};

    if (template_params.count(clean) > 0) {
        return {CppType::Kind::BUILTIN_OR_STDLIB, clean};
    }

    static const std::unordered_set<std::string> kPrimitives = {
        "void", "bool", "char", "wchar_t", "char8_t", "char16_t", "char32_t",
        "short", "int", "long", "float", "double", "signed", "unsigned",
        "long long", "long double", "unsigned long", "unsigned short",
        "unsigned char", "unsigned long long", "signed char", "auto"
    };
    if (kPrimitives.count(clean) > 0) {
        return {CppType::Kind::BUILTIN_OR_STDLIB, clean};
    }

    if (clean.rfind("std::", 0) == 0 || clean == "std") {
        return {CppType::Kind::BUILTIN_OR_STDLIB, clean};
    }

    auto try_type_usr = [&](const std::string& candidate_usr) -> bool {
        auto syms = ctx.view.FindSymbolsByUsr(candidate_usr);
        for (const auto& s : syms) {
            if (s.kind == SymbolKind::CLASS || s.kind == SymbolKind::STRUCT ||
                s.kind == SymbolKind::ENUM || s.kind == SymbolKind::TYPE_ALIAS) {
                return true;
            }
        }
        return false;
    };

    // Handle leading "::" global qualification
    if (clean.rfind("::", 0) == 0) {
        std::string g = clean.substr(2);
        std::string u = "cpp::type::" + g;
        if (try_type_usr(u)) return {CppType::Kind::PROJECT_TYPE, u};
        return {CppType::Kind::UNRESOLVED_EXT, clean};
    }

    // 1. Anonymous namespace in current file
    if (scope.in_anon_ns) {
        std::string qt = scope.QualifiedType();
        std::string full = qt.empty() ? clean : (qt + "::" + clean);
        std::string u = "cpp::anon::" + ctx.rel_path + "::type::" + full;
        if (try_type_usr(u)) return {CppType::Kind::PROJECT_TYPE, u};
    }

    // 2. Nested type in enclosing class(es)
    if (!scope.type_parts.empty()) {
        for (size_t k = scope.type_parts.size(); k > 0; --k) {
            std::vector<std::string> sub_t(scope.type_parts.begin(), scope.type_parts.begin() + k);
            std::string qns = scope.QualifiedNs();
            std::string prefix = qns.empty() ? JoinScope(sub_t) : (qns + "::" + JoinScope(sub_t));
            std::string u = "cpp::type::" + prefix + "::" + clean;
            if (try_type_usr(u)) return {CppType::Kind::PROJECT_TYPE, u};
        }
    }

    // 3. Enclosing namespaces innermost -> outermost
    for (size_t k = scope.ns_parts.size(); k > 0; --k) {
        std::vector<std::string> sub_ns(scope.ns_parts.begin(), scope.ns_parts.begin() + k);
        std::string u = "cpp::type::" + JoinScope(sub_ns) + "::" + clean;
        if (try_type_usr(u)) return {CppType::Kind::PROJECT_TYPE, u};
    }

    // 4. using declarations & using namespace directives
    auto uit = ctx.using_decls.find(clean);
    if (uit != ctx.using_decls.end()) {
        std::string u = "cpp::type::" + uit->second;
        if (try_type_usr(u)) return {CppType::Kind::PROJECT_TYPE, u};
    }
    for (const auto& uns : ctx.using_namespaces) {
        std::string u = "cpp::type::" + uns + "::" + clean;
        if (try_type_usr(u)) return {CppType::Kind::PROJECT_TYPE, u};
    }

    // 5. Global scope
    std::string glob_u = "cpp::type::" + clean;
    if (try_type_usr(glob_u)) return {CppType::Kind::PROJECT_TYPE, glob_u};

    if (CppStdLibSymbols().count(clean) > 0) {
        return {CppType::Kind::BUILTIN_OR_STDLIB, clean};
    }
    return {CppType::Kind::UNRESOLVED_EXT, clean};
}

// Overload scoring: compares inferred arg types against parameter signature of a candidate USR
int ScoreOverloadMatch(const std::string& candidate_usr, const std::vector<std::string>& arg_types) {
    auto params = ExtractUsrParamList(candidate_usr);
    bool has_varargs = !params.empty() && params.back() == "...";
    if (!has_varargs) {
        if (params.size() != arg_types.size()) return -1;
    } else {
        if (arg_types.size() + 1 < params.size()) return -1;
    }

    int score = 100;
    size_t check_n = std::min(params.size(), arg_types.size());
    for (size_t i = 0; i < check_n; ++i) {
        if (params[i] == "...") break;
        const std::string& pt = params[i];
        const std::string& at = arg_types[i];
        if (at.empty()) continue; // unknown arg type, keep neutral
        if (pt == at) {
            score += 20;
        } else if (pt.rfind("const ", 0) == 0 && pt.substr(6) == at) {
            score += 18;
        } else if (at.rfind("const ", 0) == 0 && at.substr(6) == pt) {
            score += 16;
        } else if (pt.find('&') != std::string::npos &&
                   NormalizeBaseTypeText(pt) == NormalizeBaseTypeText(at)) {
            score += 14;
        } else if ((pt == "double" && (at == "float" || at == "int")) ||
                   (pt == "long" && at == "int") ||
                   (pt == "float" && at == "double")) {
            score += 5;
        } else if ((pt == "int" && (at == "double" || at == "float" || at == "const char*")) ||
                   (pt == "double" && at == "const char*") ||
                   (pt.find('*') != std::string::npos && (at == "int" || at == "double"))) {
            score -= 20;
        }
    }
    return score;
}

bool PickBestOverload(
    const std::vector<SymbolRecord>& candidates,
    const std::vector<std::string>& arg_types,
    SymbolRecord& out_best,
    bool& out_ambiguous) {
    out_ambiguous = false;
    if (candidates.empty()) return false;

    // Deduplicate by usr_key (preferring is_definition == 1)
    std::unordered_map<std::string, SymbolRecord> by_usr;
    for (const auto& s : candidates) {
        auto it = by_usr.find(s.usr_key);
        if (it == by_usr.end() || (s.is_definition == 1 && it->second.is_definition == 0)) {
            by_usr[s.usr_key] = s;
        }
    }

    int best_score = -1;
    std::vector<SymbolRecord> best_list;
    for (const auto& kv : by_usr) {
        int sc = ScoreOverloadMatch(kv.first, arg_types);
        if (sc < 0) continue;
        if (sc > best_score) {
            best_score = sc;
            best_list.clear();
            best_list.push_back(kv.second);
        } else if (sc == best_score) {
            best_list.push_back(kv.second);
        }
    }

    if (best_list.empty()) {
        if (by_usr.size() == 1) {
            out_best = by_usr.begin()->second;
            return true;
        }
        return false;
    }
    out_best = best_list.front();
    out_ambiguous = (best_list.size() > 1);
    return true;
}

bool FindMemberInCppTypeHierarchy(
    const std::string& start_type_usr,
    const std::string& member_name,
    bool is_call,
    const std::vector<std::string>& arg_types,
    ISymbolLookupView& view,
    SymbolRecord& out_sym,
    bool& out_ambiguous) {
    out_ambiguous = false;
    auto ancs = CollectCppTypeAncestors(start_type_usr, view);
    for (const auto& anc : ancs) {
        // anc is e.g. "cpp::type::engine::Derived" or "cpp::anon::file.cpp::type::Foo"
        std::string prefix = "cpp::";
        std::string qual_type;
        size_t type_pos = anc.find("type::");
        if (type_pos != std::string::npos) {
            prefix = anc.substr(0, type_pos);
            qual_type = anc.substr(type_pos + 6);
        } else {
            continue;
        }

        if (is_call) {
            std::string mprefix = prefix + "method::" + qual_type + "::" + member_name + "(";
            auto methods = view.FindSymbolsByUsrPrefix(mprefix);
            if (!methods.empty()) {
                if (PickBestOverload(methods, arg_types, out_sym, out_ambiguous)) {
                    return true;
                }
            }
        }
        // Field / enum member
        std::string fusr = prefix + "field::" + qual_type + "::" + member_name;
        auto fsyms = view.FindSymbolsByUsr(fusr);
        if (!fsyms.empty()) {
            out_sym = fsyms.front();
            return true;
        }
        // Method pointer / non-call reference to method
        if (!is_call) {
            std::string mprefix = prefix + "method::" + qual_type + "::" + member_name + "(";
            auto methods = view.FindSymbolsByUsrPrefix(mprefix);
            if (!methods.empty()) {
                out_sym = methods.front();
                return true;
            }
        }
        // Nested type
        auto nested = view.FindSymbolsByUsr(prefix + "type::" + qual_type + "::" + member_name);
        if (!nested.empty()) {
            out_sym = nested.front();
            return true;
        }
    }
    return false;
}

enum class CppResolutionOutcome {
    NONE = 0,
    DECL_SELF,
    RESOLVED_SYMBOL,
    RESOLVED_LOCAL_VAR,
    EXTERNAL_STDLIB,
    MISSING_CONTEXT,
    NOT_A_SYMBOL
};

struct CppCursorResult {
    CppResolutionOutcome outcome = CppResolutionOutcome::NONE;
    std::string symbol_name;
    std::string target_usr;
    SymbolKind target_kind = SymbolKind::FUNCTION;
    uint32_t decl_line = 1;
    int is_definition = 1;
    CppLocalVar local_target;
};

class CppBodyAnalyzer {
public:
    CppBodyAnalyzer(
        int64_t file_id,
        const CppFileContext& ctx,
        bool collect_refs,
        uint32_t query_byte = UINT32_MAX)
        : file_id_(file_id), ctx_(ctx), collect_refs_(collect_refs), query_byte_(query_byte) {}

    std::vector<ReferenceRecord> refs;
    CppCursorResult cursor_res;

    void Analyze(TSNode root) {
        ScopeState st;
        st.rel_path = ctx_.rel_path;
        WalkContainer(root, st);
    }

private:
    int64_t file_id_;
    const CppFileContext& ctx_;
    bool collect_refs_;
    uint32_t query_byte_;
    std::vector<CppLocalVar> locals_;
    std::unordered_set<std::string> template_params_;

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

    void SetCursorDeclSelf(TSNode tok, const std::string& name, const std::string& usr,
                           SymbolKind kind, int is_def) {
        if (!HitsCursor(tok)) return;
        cursor_res.outcome = CppResolutionOutcome::DECL_SELF;
        cursor_res.symbol_name = name;
        cursor_res.target_usr = usr;
        cursor_res.target_kind = kind;
        cursor_res.decl_line = ts_node_start_point(tok).row + 1;
        cursor_res.is_definition = is_def;
    }

    void SetCursorResolved(TSNode tok, const std::string& name, const std::string& usr, SymbolKind kind) {
        if (!HitsCursor(tok)) return;
        cursor_res.outcome = CppResolutionOutcome::RESOLVED_SYMBOL;
        cursor_res.symbol_name = name;
        cursor_res.target_usr = usr;
        cursor_res.target_kind = kind;
    }

    void SetCursorUnresolved(TSNode tok, const std::string& name) {
        if (!HitsCursor(tok)) return;
        cursor_res.symbol_name = name;
        if (CppStdLibSymbols().count(name) > 0) {
            cursor_res.outcome = CppResolutionOutcome::EXTERNAL_STDLIB;
        } else {
            cursor_res.outcome = CppResolutionOutcome::MISSING_CONTEXT;
        }
    }

    CppType ResolveStoredType(const SymbolRecord& sym, const ScopeState& st) {
        std::string raw = ctx_.view.GetMetaValue("cpp_type::" + sym.usr_key);
        if (raw.empty()) return {CppType::Kind::UNKNOWN, ""};
        return ResolveCppTypeName(raw, st, template_params_, ctx_);
    }

    std::string TypeToArgTypeString(const CppType& t) const {
        if (t.kind == CppType::Kind::BUILTIN_OR_STDLIB) return t.usr_or_name;
        if (t.kind == CppType::Kind::PROJECT_TYPE) {
            size_t tp = t.usr_or_name.find("type::");
            if (tp != std::string::npos) return t.usr_or_name.substr(tp + 6);
        }
        return "";
    }

    std::string InferArgExprType(TSNode expr, const ScopeState& st) {
        if (ts_node_is_null(expr)) return "";
        const char* t = ts_node_type(expr);
        if (!t) return "";
        if (std::strcmp(t, "number_literal") == 0) {
            std::string txt = NodeText(expr, ctx_.src);
            if (txt.find('.') != std::string::npos || txt.find('e') != std::string::npos ||
                txt.find('E') != std::string::npos) {
                if (!txt.empty() && (txt.back() == 'f' || txt.back() == 'F')) return "float";
                return "double";
            }
            return "int";
        }
        if (std::strcmp(t, "string_literal") == 0 || std::strcmp(t, "raw_string_literal") == 0) {
            return "const char*";
        }
        if (std::strcmp(t, "char_literal") == 0) return "char";
        if (std::strcmp(t, "true") == 0 || std::strcmp(t, "false") == 0) return "bool";
        if (std::strcmp(t, "unary_expression") == 0) {
            TSNode arg = ts_node_child_by_field_name(expr, "argument", 8);
            return InferArgExprType(arg, st);
        }
        CppType ct = EvaluateExprType(expr, st);
        return TypeToArgTypeString(ct);
    }

    std::vector<std::string> InferCallArgTypes(TSNode arg_list, const ScopeState& st) {
        std::vector<std::string> types;
        if (ts_node_is_null(arg_list)) return types;
        uint32_t cnt = ts_node_named_child_count(arg_list);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_named_child(arg_list, i);
            if (IsNodeType(ch, "comment")) continue;
            types.push_back(InferArgExprType(ch, st));
        }
        return types;
    }

    CppType EvaluateExprType(TSNode expr, const ScopeState& st) {
        if (ts_node_is_null(expr)) return {CppType::Kind::UNKNOWN, ""};
        const char* t = ts_node_type(expr);
        if (!t) return {CppType::Kind::UNKNOWN, ""};

        if (std::strcmp(t, "parenthesized_expression") == 0) {
            if (ts_node_named_child_count(expr) > 0) {
                return EvaluateExprType(ts_node_named_child(expr, 0), st);
            }
        }
        if (std::strcmp(t, "this") == 0) {
            if (!st.type_parts.empty()) {
                return {CppType::Kind::PROJECT_TYPE, st.ScopePrefix() + "type::" + st.QualifiedType()};
            }
        }
        if (std::strcmp(t, "pointer_expression") == 0 || std::strcmp(t, "unary_expression") == 0) {
            TSNode arg = ts_node_child_by_field_name(expr, "argument", 8);
            return EvaluateExprType(arg, st);
        }
        if (std::strcmp(t, "subscript_expression") == 0) {
            TSNode arg = ts_node_child_by_field_name(expr, "argument", 8);
            return EvaluateExprType(arg, st);
        }
        if (std::strcmp(t, "new_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(expr, "type", 4);
            return ResolveCppTypeName(NodeText(tn, ctx_.src), st, template_params_, ctx_);
        }
        if (std::strcmp(t, "cast_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(expr, "type", 4);
            return ResolveCppTypeName(NodeText(tn, ctx_.src), st, template_params_, ctx_);
        }
        if (std::strcmp(t, "number_literal") == 0) {
            std::string txt = NodeText(expr, ctx_.src);
            if (txt.find('.') != std::string::npos) return {CppType::Kind::BUILTIN_OR_STDLIB, "double"};
            return {CppType::Kind::BUILTIN_OR_STDLIB, "int"};
        }
        if (std::strcmp(t, "string_literal") == 0) {
            return {CppType::Kind::BUILTIN_OR_STDLIB, "const char*"};
        }
        if (std::strcmp(t, "true") == 0 || std::strcmp(t, "false") == 0) {
            return {CppType::Kind::BUILTIN_OR_STDLIB, "bool"};
        }
        if (std::strcmp(t, "identifier") == 0) {
            std::string name = NodeText(expr, ctx_.src);
            for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
                if (it->name == name) return it->type;
            }
            if (!st.type_parts.empty()) {
                SymbolRecord mem;
                bool amb = false;
                if (FindMemberInCppTypeHierarchy(
                        st.ScopePrefix() + "type::" + st.QualifiedType(), name, false, {}, ctx_.view, mem, amb)) {
                    if (mem.kind == SymbolKind::CLASS || mem.kind == SymbolKind::STRUCT ||
                        mem.kind == SymbolKind::ENUM) {
                        return {CppType::Kind::PROJECT_TYPE, mem.usr_key};
                    }
                    return ResolveStoredType(mem, st);
                }
            }
            // Global / static var
            auto svs = ctx_.view.FindSymbolsByUsr("cpp::static_var::" + ctx_.rel_path + "::" + name);
            if (!svs.empty()) return ResolveStoredType(svs.front(), st);
            auto gvs = ctx_.view.FindSymbolsByUsr("cpp::var::" + name);
            if (!gvs.empty()) return ResolveStoredType(gvs.front(), st);
            return ResolveCppTypeName(name, st, template_params_, ctx_);
        }
        if (std::strcmp(t, "field_expression") == 0) {
            TSNode recv = ts_node_child_by_field_name(expr, "argument", 8);
            TSNode fld = ts_node_child_by_field_name(expr, "field", 5);
            std::string fname = StripTemplateArgs(NodeText(fld, ctx_.src));
            CppType rt = EvaluateExprType(recv, st);
            if (rt.kind == CppType::Kind::PROJECT_TYPE) {
                SymbolRecord mem;
                bool amb = false;
                if (FindMemberInCppTypeHierarchy(rt.usr_or_name, fname, false, {}, ctx_.view, mem, amb)) {
                    return ResolveStoredType(mem, st);
                }
                return {CppType::Kind::UNRESOLVED_EXT, fname};
            }
            if (rt.kind == CppType::Kind::UNRESOLVED_EXT) {
                return {CppType::Kind::UNRESOLVED_EXT, fname};
            }
            return {CppType::Kind::BUILTIN_OR_STDLIB, fname};
        }
        if (std::strcmp(t, "call_expression") == 0) {
            TSNode fn = ts_node_child_by_field_name(expr, "function", 8);
            TSNode args = ts_node_child_by_field_name(expr, "arguments", 9);
            auto arg_types = InferCallArgTypes(args, st);
            SymbolRecord target;
            bool amb = false;
            if (IsNodeType(fn, "field_expression")) {
                TSNode recv = ts_node_child_by_field_name(fn, "argument", 8);
                TSNode fld = ts_node_child_by_field_name(fn, "field", 5);
                std::string mname = StripTemplateArgs(NodeText(fld, ctx_.src));
                CppType rt = EvaluateExprType(recv, st);
                if (rt.kind == CppType::Kind::PROJECT_TYPE &&
                    FindMemberInCppTypeHierarchy(rt.usr_or_name, mname, true, arg_types, ctx_.view, target, amb)) {
                    return ResolveStoredType(target, st);
                }
                return (rt.kind == CppType::Kind::UNRESOLVED_EXT)
                           ? CppType{CppType::Kind::UNRESOLVED_EXT, mname}
                           : CppType{CppType::Kind::BUILTIN_OR_STDLIB, mname};
            }
            if (ResolveCallableTarget(fn, arg_types, st, target, amb)) {
                return ResolveStoredType(target, st);
            }
        }
        return {CppType::Kind::UNKNOWN, ""};
    }

    bool FindMacroVisible(const std::string& name, SymbolRecord& out_sym) const {
        auto syms = ctx_.view.FindSymbolsByUsr("cpp::macro::" + name);
        if (syms.empty()) return false;
        // Prefer same file, then include closure, then any header
        for (const auto& s : syms) {
            if (s.rel_path == ctx_.rel_path) {
                out_sym = s;
                return true;
            }
        }
        for (const auto& s : syms) {
            if (ctx_.include_closure.count(s.rel_path) > 0) {
                out_sym = s;
                return true;
            }
        }
        for (const auto& s : syms) {
            if (IsHeaderExt(s.rel_path)) {
                out_sym = s;
                return true;
            }
        }
        return false;
    }

    bool ResolveCallableTarget(
        TSNode fn_node,
        const std::vector<std::string>& arg_types,
        const ScopeState& st,
        SymbolRecord& out_sym,
        bool& out_ambiguous) {
        out_ambiguous = false;
        if (ts_node_is_null(fn_node)) return false;

        if (IsNodeType(fn_node, "identifier") || IsNodeType(fn_node, "template_function")) {
            std::string name;
            if (IsNodeType(fn_node, "template_function")) {
                TSNode nn = ts_node_child_by_field_name(fn_node, "name", 4);
                name = NodeText(nn, ctx_.src);
            } else {
                name = NodeText(fn_node, ctx_.src);
            }
            if (name.empty()) return false;

            // 1. File-local static functions (STRICT file isolation!)
            {
                std::string sprefix = "cpp::static::" + ctx_.rel_path + "::" + name + "(";
                auto statics = ctx_.view.FindSymbolsByUsrPrefix(sprefix);
                if (!statics.empty() && PickBestOverload(statics, arg_types, out_sym, out_ambiguous)) {
                    return true;
                }
                if (!st.ns_parts.empty()) {
                    for (size_t k = st.ns_parts.size(); k > 0; --k) {
                        std::vector<std::string> sub(st.ns_parts.begin(), st.ns_parts.begin() + k);
                        std::string ns_sp = "cpp::static::" + ctx_.rel_path + "::" + JoinScope(sub) + "::" + name + "(";
                        auto ns_statics = ctx_.view.FindSymbolsByUsrPrefix(ns_sp);
                        if (!ns_statics.empty() && PickBestOverload(ns_statics, arg_types, out_sym, out_ambiguous)) {
                            return true;
                        }
                    }
                }
            }

            // 2. Enclosing class hierarchy methods
            if (!st.type_parts.empty()) {
                std::string tusr = st.ScopePrefix() + "type::" + st.QualifiedType();
                if (FindMemberInCppTypeHierarchy(tusr, name, true, arg_types, ctx_.view, out_sym, out_ambiguous)) {
                    return true;
                }
            }

            // 3. Anonymous namespace free functions in current file
            if (st.in_anon_ns) {
                std::string apref = "cpp::anon::" + ctx_.rel_path + "::fn::" + name + "(";
                auto afns = ctx_.view.FindSymbolsByUsrPrefix(apref);
                if (!afns.empty() && PickBestOverload(afns, arg_types, out_sym, out_ambiguous)) {
                    return true;
                }
            }

            // 4. Enclosing namespaces innermost -> outermost
            for (size_t k = st.ns_parts.size(); k > 0; --k) {
                std::vector<std::string> sub(st.ns_parts.begin(), st.ns_parts.begin() + k);
                std::string fpref = "cpp::fn::" + JoinScope(sub) + "::" + name + "(";
                auto fns = ctx_.view.FindSymbolsByUsrPrefix(fpref);
                if (!fns.empty() && PickBestOverload(fns, arg_types, out_sym, out_ambiguous)) {
                    return true;
                }
            }

            // 5. Using declarations & using namespaces
            auto uit = ctx_.using_decls.find(name);
            if (uit != ctx_.using_decls.end()) {
                auto fns = ctx_.view.FindSymbolsByUsrPrefix("cpp::fn::" + uit->second + "(");
                if (!fns.empty() && PickBestOverload(fns, arg_types, out_sym, out_ambiguous)) {
                    return true;
                }
            }
            for (const auto& uns : ctx_.using_namespaces) {
                auto fns = ctx_.view.FindSymbolsByUsrPrefix("cpp::fn::" + uns + "::" + name + "(");
                if (!fns.empty() && PickBestOverload(fns, arg_types, out_sym, out_ambiguous)) {
                    return true;
                }
            }

            // 6. Global free functions
            {
                auto fns = ctx_.view.FindSymbolsByUsrPrefix("cpp::fn::" + name + "(");
                if (!fns.empty() && PickBestOverload(fns, arg_types, out_sym, out_ambiguous)) {
                    return true;
                }
            }

            // 7. Function-like macro (#define MAX(a, b) ...)
            if (FindMacroVisible(name, out_sym)) {
                return true;
            }
            return false;
        }

        if (IsNodeType(fn_node, "qualified_identifier") || IsNodeType(fn_node, "scoped_identifier")) {
            std::vector<std::string> sp;
            std::string leaf;
            TSNode ln{};
            UnpackQualifiedName(fn_node, ctx_.src, sp, leaf, ln);
            if (sp.empty() && !leaf.empty()) {
                auto fns = ctx_.view.FindSymbolsByUsrPrefix("cpp::fn::" + leaf + "(");
                return !fns.empty() && PickBestOverload(fns, arg_types, out_sym, out_ambiguous);
            }
            std::string scope_str = JoinScope(sp);
            if (scope_str == "std" || scope_str.rfind("std::", 0) == 0) {
                return false;
            }
            // Check if scope_str is a project class/struct (static method call like Foo::create())
            CppType scope_type = ResolveCppTypeName(scope_str, st, template_params_, ctx_);
            if (scope_type.kind == CppType::Kind::PROJECT_TYPE) {
                if (FindMemberInCppTypeHierarchy(scope_type.usr_or_name, leaf, true, arg_types, ctx_.view, out_sym, out_ambiguous)) {
                    return true;
                }
            }
            // Try as namespace free function
            std::vector<std::string> prefixes_to_try;
            for (size_t k = st.ns_parts.size(); k > 0; --k) {
                std::vector<std::string> sub(st.ns_parts.begin(), st.ns_parts.begin() + k);
                prefixes_to_try.push_back(JoinScope(sub) + "::" + scope_str);
            }
            for (const auto& uns : ctx_.using_namespaces) {
                prefixes_to_try.push_back(uns + "::" + scope_str);
            }
            prefixes_to_try.push_back(scope_str);
            for (const auto& p : prefixes_to_try) {
                auto fns = ctx_.view.FindSymbolsByUsrPrefix("cpp::fn::" + p + "::" + leaf + "(");
                if (!fns.empty() && PickBestOverload(fns, arg_types, out_sym, out_ambiguous)) {
                    return true;
                }
                auto mns = ctx_.view.FindSymbolsByUsrPrefix("cpp::method::" + p + "::" + leaf + "(");
                if (!mns.empty() && PickBestOverload(mns, arg_types, out_sym, out_ambiguous)) {
                    return true;
                }
            }
        }
        return false;
    }

    CppType ResolveTypeNode(TSNode type_node, const ScopeState& st, RefKind rk) {
        if (ts_node_is_null(type_node)) return {CppType::Kind::UNKNOWN, ""};
        const char* nt = ts_node_type(type_node);
        if (!nt) return {CppType::Kind::UNKNOWN, ""};

        if (std::strcmp(nt, "primitive_type") == 0 ||
            std::strcmp(nt, "sized_type_specifier") == 0 ||
            std::strcmp(nt, "placeholder_type_specifier") == 0 ||
            std::strcmp(nt, "auto") == 0) {
            return {CppType::Kind::BUILTIN_OR_STDLIB, NodeText(type_node, ctx_.src)};
        }

        if (std::strcmp(nt, "template_type") == 0) {
            TSNode name_n = ts_node_child_by_field_name(type_node, "name", 4);
            TSNode args_n = ts_node_child_by_field_name(type_node, "arguments", 9);
            if (!ts_node_is_null(args_n)) {
                uint32_t ac = ts_node_named_child_count(args_n);
                for (uint32_t i = 0; i < ac; ++i) {
                    WalkExpression(ts_node_named_child(args_n, i), st);
                }
            }
            return ResolveTypeNode(name_n, st, rk);
        }

        if (std::strcmp(nt, "struct_specifier") == 0 ||
            std::strcmp(nt, "class_specifier") == 0 ||
            std::strcmp(nt, "union_specifier") == 0 ||
            std::strcmp(nt, "enum_specifier") == 0) {
            TSNode nn = ts_node_child_by_field_name(type_node, "name", 4);
            if (ts_node_is_null(nn)) return {CppType::Kind::UNKNOWN, ""};
            return ResolveTypeNode(nn, st, rk);
        }

        if (std::strcmp(nt, "qualified_identifier") == 0 ||
            std::strcmp(nt, "scoped_type_identifier") == 0) {
            std::vector<std::string> sp;
            std::string leaf;
            TSNode ln{};
            UnpackQualifiedName(type_node, ctx_.src, sp, leaf, ln);
            // Walk nested template_type arguments if any
            TSNode name_ch = ts_node_child_by_field_name(type_node, "name", 4);
            if (IsNodeType(name_ch, "template_type")) {
                TSNode targs = ts_node_child_by_field_name(name_ch, "arguments", 9);
                if (!ts_node_is_null(targs)) {
                    for (uint32_t i = 0; i < ts_node_named_child_count(targs); ++i) {
                        WalkExpression(ts_node_named_child(targs, i), st);
                    }
                }
            }
            std::string full = sp.empty() ? leaf : (JoinScope(sp) + "::" + leaf);
            CppType ct = ResolveCppTypeName(full, st, template_params_, ctx_);
            if (ct.kind == CppType::Kind::PROJECT_TYPE) {
                EmitRef(ln, ct.usr_or_name, rk);
                SetCursorResolved(ln, leaf, ct.usr_or_name, SymbolKind::CLASS);
            } else if (HitsCursor(ln)) {
                if (ct.kind == CppType::Kind::BUILTIN_OR_STDLIB || (!sp.empty() && sp[0] == "std")) {
                    cursor_res.outcome = CppResolutionOutcome::EXTERNAL_STDLIB;
                    cursor_res.symbol_name = leaf;
                } else {
                    SetCursorUnresolved(ln, leaf);
                }
            }
            return ct;
        }

        if (std::strcmp(nt, "type_identifier") == 0 || std::strcmp(nt, "identifier") == 0) {
            std::string raw = NodeText(type_node, ctx_.src);
            CppType ct = ResolveCppTypeName(raw, st, template_params_, ctx_);
            if (ct.kind == CppType::Kind::PROJECT_TYPE) {
                EmitRef(type_node, ct.usr_or_name, rk);
                SetCursorResolved(type_node, raw, ct.usr_or_name, SymbolKind::CLASS);
            } else if (HitsCursor(type_node)) {
                if (ct.kind == CppType::Kind::BUILTIN_OR_STDLIB) {
                    cursor_res.outcome = CppResolutionOutcome::EXTERNAL_STDLIB;
                    cursor_res.symbol_name = raw;
                } else {
                    SetCursorUnresolved(type_node, raw);
                }
            }
            return ct;
        }

        if (std::strcmp(nt, "type_descriptor") == 0) {
            TSNode tn = ts_node_child_by_field_name(type_node, "type", 4);
            if (!ts_node_is_null(tn)) return ResolveTypeNode(tn, st, rk);
        }

        return {CppType::Kind::UNKNOWN, ""};
    }

    void WalkExpression(TSNode node, const ScopeState& st) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "comment") == 0 ||
            std::strcmp(t, "string_literal") == 0 ||
            std::strcmp(t, "raw_string_literal") == 0 ||
            std::strcmp(t, "char_literal") == 0 ||
            std::strcmp(t, "number_literal") == 0) {
            return;
        }

        if (std::strcmp(t, "type_descriptor") == 0 || std::strcmp(t, "template_type") == 0 ||
            std::strcmp(t, "type_identifier") == 0 || std::strcmp(t, "scoped_type_identifier") == 0) {
            ResolveTypeNode(node, st, RefKind::READ_OR_TYPE_REF);
            return;
        }

        if (std::strcmp(t, "new_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(node, "type", 4);
            if (!ts_node_is_null(tn)) ResolveTypeNode(tn, st, RefKind::READ_OR_TYPE_REF);
            TSNode args = ts_node_child_by_field_name(node, "arguments", 9);
            if (!ts_node_is_null(args)) WalkExpression(args, st);
            return;
        }

        if (std::strcmp(t, "cast_expression") == 0) {
            TSNode tn = ts_node_child_by_field_name(node, "type", 4);
            TSNode val = ts_node_child_by_field_name(node, "value", 5);
            if (!ts_node_is_null(tn)) ResolveTypeNode(tn, st, RefKind::READ_OR_TYPE_REF);
            if (!ts_node_is_null(val)) WalkExpression(val, st);
            return;
        }

        if (std::strcmp(t, "call_expression") == 0) {
            TSNode fn = ts_node_child_by_field_name(node, "function", 8);
            TSNode args = ts_node_child_by_field_name(node, "arguments", 9);
            auto arg_types = InferCallArgTypes(args, st);

            if (IsNodeType(fn, "field_expression")) {
                TSNode recv = ts_node_child_by_field_name(fn, "argument", 8);
                TSNode fld = ts_node_child_by_field_name(fn, "field", 5);
                TSNode mtok = fld;
                if (IsNodeType(fld, "template_method")) {
                    TSNode mn = ts_node_child_by_field_name(fld, "name", 4);
                    if (!ts_node_is_null(mn)) mtok = mn;
                }
                std::string mname = StripTemplateArgs(NodeText(mtok, ctx_.src));
                WalkExpression(recv, st);
                CppType rt = EvaluateExprType(recv, st);
                bool hit = HitsCursor(mtok);

                if (rt.kind == CppType::Kind::PROJECT_TYPE) {
                    SymbolRecord mem;
                    bool amb = false;
                    if (FindMemberInCppTypeHierarchy(rt.usr_or_name, mname, true, arg_types, ctx_.view, mem, amb)) {
                        EmitRef(mtok, mem.usr_key, RefKind::CALL_INVOCATION);
                        if (hit) SetCursorResolved(mtok, mname, mem.usr_key, mem.kind);
                    } else if (hit) {
                        SetCursorUnresolved(mtok, mname);
                    }
                } else if (hit) {
                    if (rt.kind == CppType::Kind::BUILTIN_OR_STDLIB) {
                        cursor_res.outcome = CppResolutionOutcome::EXTERNAL_STDLIB;
                        cursor_res.symbol_name = mname;
                    } else if (rt.kind == CppType::Kind::UNRESOLVED_EXT) {
                        cursor_res.outcome = CppResolutionOutcome::MISSING_CONTEXT;
                        cursor_res.symbol_name = mname;
                    } else {
                        SetCursorUnresolved(mtok, mname);
                    }
                }
            } else {
                TSNode tok = fn;
                if (IsNodeType(fn, "qualified_identifier") || IsNodeType(fn, "scoped_identifier")) {
                    std::vector<std::string> sp;
                    std::string leaf;
                    UnpackQualifiedName(fn, ctx_.src, sp, leaf, tok);
                } else if (IsNodeType(fn, "template_function")) {
                    TSNode nn = ts_node_child_by_field_name(fn, "name", 4);
                    if (!ts_node_is_null(nn)) tok = nn;
                }
                std::string fname = NodeText(tok, ctx_.src);
                SymbolRecord target;
                bool amb = false;
                if (ResolveCallableTarget(fn, arg_types, st, target, amb)) {
                    EmitRef(tok, target.usr_key, RefKind::CALL_INVOCATION);
                    if (HitsCursor(tok)) {
                        SetCursorResolved(tok, fname, target.usr_key, target.kind);
                    }
                } else if (HitsCursor(tok)) {
                    SetCursorUnresolved(tok, fname);
                }
            }

            if (!ts_node_is_null(args)) {
                WalkExpression(args, st);
            }
            return;
        }

        if (std::strcmp(t, "field_expression") == 0) {
            TSNode recv = ts_node_child_by_field_name(node, "argument", 8);
            TSNode fld = ts_node_child_by_field_name(node, "field", 5);
            std::string fname = StripTemplateArgs(NodeText(fld, ctx_.src));
            WalkExpression(recv, st);
            CppType rt = EvaluateExprType(recv, st);
            bool hit = HitsCursor(fld);

            if (rt.kind == CppType::Kind::PROJECT_TYPE) {
                SymbolRecord mem;
                bool amb = false;
                if (FindMemberInCppTypeHierarchy(rt.usr_or_name, fname, false, {}, ctx_.view, mem, amb)) {
                    EmitRef(fld, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolved(fld, fname, mem.usr_key, mem.kind);
                } else if (hit) {
                    SetCursorUnresolved(fld, fname);
                }
            } else if (hit) {
                if (rt.kind == CppType::Kind::BUILTIN_OR_STDLIB) {
                    cursor_res.outcome = CppResolutionOutcome::EXTERNAL_STDLIB;
                    cursor_res.symbol_name = fname;
                } else if (rt.kind == CppType::Kind::UNRESOLVED_EXT) {
                    cursor_res.outcome = CppResolutionOutcome::MISSING_CONTEXT;
                    cursor_res.symbol_name = fname;
                } else {
                    SetCursorUnresolved(fld, fname);
                }
            }
            return;
        }

        if (std::strcmp(t, "qualified_identifier") == 0 || std::strcmp(t, "scoped_identifier") == 0) {
            std::vector<std::string> sp;
            std::string leaf;
            TSNode ln{};
            UnpackQualifiedName(node, ctx_.src, sp, leaf, ln);
            std::string scope_str = JoinScope(sp);
            bool hit = HitsCursor(ln);

            if (scope_str == "std" || scope_str.rfind("std::", 0) == 0) {
                if (hit) {
                    cursor_res.outcome = CppResolutionOutcome::EXTERNAL_STDLIB;
                    cursor_res.symbol_name = leaf;
                }
                return;
            }
            // Check if qualified enum member or static member or type or function
            CppType scope_type = ResolveCppTypeName(scope_str, st, template_params_, ctx_);
            if (scope_type.kind == CppType::Kind::PROJECT_TYPE) {
                SymbolRecord mem;
                bool amb = false;
                if (FindMemberInCppTypeHierarchy(scope_type.usr_or_name, leaf, false, {}, ctx_.view, mem, amb)) {
                    EmitRef(ln, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolved(ln, leaf, mem.usr_key, mem.kind);
                    return;
                }
            }
            CppType as_t = ResolveCppTypeName(scope_str.empty() ? leaf : (scope_str + "::" + leaf), st, template_params_, ctx_);
            if (as_t.kind == CppType::Kind::PROJECT_TYPE) {
                EmitRef(ln, as_t.usr_or_name, RefKind::READ_OR_TYPE_REF);
                if (hit) SetCursorResolved(ln, leaf, as_t.usr_or_name, SymbolKind::CLASS);
                return;
            }
            SymbolRecord fn_sym;
            bool amb = false;
            if (ResolveCallableTarget(node, {}, st, fn_sym, amb)) {
                EmitRef(ln, fn_sym.usr_key, RefKind::READ_OR_TYPE_REF);
                if (hit) SetCursorResolved(ln, leaf, fn_sym.usr_key, fn_sym.kind);
                return;
            }
            if (hit) SetCursorUnresolved(ln, leaf);
            return;
        }

        if (std::strcmp(t, "identifier") == 0) {
            std::string name = NodeText(node, ctx_.src);
            bool hit = HitsCursor(node);
            // 1. Local variables / parameters
            for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
                if (it->name == name) {
                    if (hit) {
                        cursor_res.outcome = CppResolutionOutcome::RESOLVED_LOCAL_VAR;
                        cursor_res.symbol_name = name;
                        cursor_res.local_target = *it;
                    }
                    return;
                }
            }
            // 2. File-local static variable
            {
                auto svs = ctx_.view.FindSymbolsByUsr("cpp::static_var::" + ctx_.rel_path + "::" + name);
                if (!svs.empty()) {
                    EmitRef(node, svs.front().usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolved(node, name, svs.front().usr_key, svs.front().kind);
                    return;
                }
            }
            // 3. Enclosing class hierarchy member
            if (!st.type_parts.empty()) {
                SymbolRecord mem;
                bool amb = false;
                if (FindMemberInCppTypeHierarchy(
                        st.ScopePrefix() + "type::" + st.QualifiedType(), name, false, {}, ctx_.view, mem, amb)) {
                    EmitRef(node, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolved(node, name, mem.usr_key, mem.kind);
                    return;
                }
            }
            // 4. Macro
            {
                SymbolRecord msym;
                if (FindMacroVisible(name, msym)) {
                    EmitRef(node, msym.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolved(node, name, msym.usr_key, SymbolKind::MACRO);
                    return;
                }
            }
            // 5. Global variable or project type or enum member
            {
                auto gvs = ctx_.view.FindSymbolsByUsr("cpp::var::" + name);
                if (!gvs.empty()) {
                    EmitRef(node, gvs.front().usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolved(node, name, gvs.front().usr_key, gvs.front().kind);
                    return;
                }
                CppType pt = ResolveCppTypeName(name, st, template_params_, ctx_);
                if (pt.kind == CppType::Kind::PROJECT_TYPE) {
                    EmitRef(node, pt.usr_or_name, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolved(node, name, pt.usr_or_name, SymbolKind::CLASS);
                    return;
                }
                // Check enum member by name
                auto by_name = ctx_.view.FindSymbolsByName(name);
                for (const auto& s : by_name) {
                    if (s.kind == SymbolKind::ENUM_MEMBER) {
                        EmitRef(node, s.usr_key, RefKind::READ_OR_TYPE_REF);
                        if (hit) SetCursorResolved(node, name, s.usr_key, s.kind);
                        return;
                    }
                }
            }
            // 6. Function pointer / name without call
            {
                SymbolRecord fn_sym;
                bool amb = false;
                if (ResolveCallableTarget(node, {}, st, fn_sym, amb)) {
                    EmitRef(node, fn_sym.usr_key, RefKind::READ_OR_TYPE_REF);
                    if (hit) SetCursorResolved(node, name, fn_sym.usr_key, fn_sym.kind);
                    return;
                }
            }
            if (hit) SetCursorUnresolved(node, name);
            return;
        }

        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkExpression(ts_node_child(node, i), st);
        }
    }

    void WalkDeclaratorSizes(TSNode decl, const ScopeState& st) {
        if (ts_node_is_null(decl)) return;
        const char* t = ts_node_type(decl);
        if (!t) return;
        if (std::strcmp(t, "array_declarator") == 0) {
            TSNode sz = ts_node_child_by_field_name(decl, "size", 4);
            if (!ts_node_is_null(sz)) WalkExpression(sz, st);
            TSNode inner = ts_node_child_by_field_name(decl, "declarator", 10);
            WalkDeclaratorSizes(inner, st);
            return;
        }
        if (std::strcmp(t, "pointer_declarator") == 0 || std::strcmp(t, "reference_declarator") == 0) {
            TSNode inner = ts_node_child_by_field_name(decl, "declarator", 10);
            if (!ts_node_is_null(inner)) WalkDeclaratorSizes(inner, st);
        }
    }

    void WalkLocalDeclaration(TSNode decl_node, const ScopeState& st) {
        TSNode tn = ts_node_child_by_field_name(decl_node, "type", 4);
        std::string tstr = Trim(NodeText(tn, ctx_.src));
        bool is_auto = (tstr == "auto" || IsNodeType(tn, "placeholder_type_specifier"));
        CppType explicit_t = is_auto ? CppType{} : ResolveTypeNode(tn, st, RefKind::READ_OR_TYPE_REF);

        uint32_t cnt = ts_node_child_count(decl_node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(decl_node, i);
            const char* ct = ts_node_type(ch);
            if (!ct) continue;
            if (ts_node_eq(ch, tn)) continue;

            if (std::strcmp(ct, "init_declarator") == 0) {
                TSNode inner_d = ts_node_child_by_field_name(ch, "declarator", 10);
                TSNode val = ts_node_child_by_field_name(ch, "value", 5);
                WalkDeclaratorSizes(inner_d, st);
                if (!ts_node_is_null(val)) WalkExpression(val, st);

                int ptr_d = 0, ref_k = 0;
                TSNode name_n{};
                UnwrapDeclarator(inner_d, ptr_d, ref_k, name_n);
                std::string vname = NodeText(name_n, ctx_.src);
                CppType inferred = explicit_t;
                if (is_auto && !ts_node_is_null(val)) {
                    inferred = EvaluateExprType(val, st);
                }
                if (!vname.empty() && IsNodeType(name_n, "identifier")) {
                    CppLocalVar lv;
                    lv.name = vname;
                    lv.type = inferred;
                    uint32_t el = 1;
                    FillNodeCoords(name_n, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, lv.decl_end_col);
                    if (HitsCursor(name_n)) {
                        cursor_res.outcome = CppResolutionOutcome::DECL_SELF;
                        cursor_res.symbol_name = vname;
                        cursor_res.is_definition = 1;
                        cursor_res.local_target = lv;
                    }
                    locals_.push_back(std::move(lv));
                }
            } else if (std::strcmp(ct, "identifier") == 0 ||
                       std::strcmp(ct, "pointer_declarator") == 0 ||
                       std::strcmp(ct, "reference_declarator") == 0 ||
                       std::strcmp(ct, "array_declarator") == 0) {
                WalkDeclaratorSizes(ch, st);
                int ptr_d = 0, ref_k = 0;
                TSNode name_n{};
                UnwrapDeclarator(ch, ptr_d, ref_k, name_n);
                std::string vname = NodeText(name_n, ctx_.src);
                if (!vname.empty() && IsNodeType(name_n, "identifier")) {
                    CppLocalVar lv;
                    lv.name = vname;
                    lv.type = explicit_t;
                    uint32_t el = 1;
                    FillNodeCoords(name_n, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, lv.decl_end_col);
                    if (HitsCursor(name_n)) {
                        cursor_res.outcome = CppResolutionOutcome::DECL_SELF;
                        cursor_res.symbol_name = vname;
                        cursor_res.is_definition = 1;
                        cursor_res.local_target = lv;
                    }
                    locals_.push_back(std::move(lv));
                }
            }
        }
    }

    void WalkStatement(TSNode node, const ScopeState& st) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "compound_statement") == 0) {
            size_t saved = locals_.size();
            uint32_t cnt = ts_node_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                WalkStatement(ts_node_child(node, i), st);
            }
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "declaration") == 0) {
            WalkLocalDeclaration(node, st);
            return;
        }

        if (std::strcmp(t, "for_statement") == 0 || std::strcmp(t, "for_range_loop") == 0) {
            size_t saved = locals_.size();
            if (std::strcmp(t, "for_range_loop") == 0) {
                TSNode tn = ts_node_child_by_field_name(node, "type", 4);
                TSNode dn = ts_node_child_by_field_name(node, "declarator", 10);
                TSNode rn = ts_node_child_by_field_name(node, "right", 5);
                if (!ts_node_is_null(rn)) WalkExpression(rn, st);
                CppType vt = ResolveTypeNode(tn, st, RefKind::READ_OR_TYPE_REF);
                int pd = 0, rk = 0;
                TSNode nn{};
                UnwrapDeclarator(dn, pd, rk, nn);
                if (IsNodeType(nn, "identifier")) {
                    CppLocalVar lv;
                    lv.name = NodeText(nn, ctx_.src);
                    lv.type = vt;
                    uint32_t el = 1;
                    FillNodeCoords(nn, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, lv.decl_end_col);
                    if (HitsCursor(nn)) {
                        cursor_res.outcome = CppResolutionOutcome::DECL_SELF;
                        cursor_res.symbol_name = lv.name;
                        cursor_res.is_definition = 1;
                        cursor_res.local_target = lv;
                    }
                    locals_.push_back(std::move(lv));
                }
                TSNode body = ts_node_child_by_field_name(node, "body", 4);
                WalkStatement(body, st);
            } else {
                uint32_t cnt = ts_node_child_count(node);
                for (uint32_t i = 0; i < cnt; ++i) {
                    WalkStatement(ts_node_child(node, i), st);
                }
            }
            locals_.resize(saved);
            return;
        }

        if (std::strcmp(t, "call_expression") == 0 ||
            std::strcmp(t, "field_expression") == 0 ||
            std::strcmp(t, "qualified_identifier") == 0 ||
            std::strcmp(t, "scoped_identifier") == 0 ||
            std::strcmp(t, "new_expression") == 0 ||
            std::strcmp(t, "cast_expression") == 0 ||
            std::strcmp(t, "identifier") == 0) {
            WalkExpression(node, st);
            return;
        }

        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkStatement(ts_node_child(node, i), st);
        }
    }

    void WalkParametersAndBody(TSNode params_n, TSNode body_n, const ScopeState& st) {
        size_t saved = locals_.size();
        if (!ts_node_is_null(params_n)) {
            uint32_t cnt = ts_node_named_child_count(params_n);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode p = ts_node_named_child(params_n, i);
                if (!IsNodeType(p, "parameter_declaration") &&
                    !IsNodeType(p, "optional_parameter_declaration")) {
                    continue;
                }
                TSNode tn = ts_node_child_by_field_name(p, "type", 4);
                TSNode dn = ts_node_child_by_field_name(p, "declarator", 10);
                CppType pt = ResolveTypeNode(tn, st, RefKind::READ_OR_TYPE_REF);
                if (!ts_node_is_null(dn)) {
                    WalkDeclaratorSizes(dn, st);
                    int pd = 0, rk = 0;
                    TSNode nn{};
                    UnwrapDeclarator(dn, pd, rk, nn);
                    std::string pname = NodeText(nn, ctx_.src);
                    if (!pname.empty() && IsNodeType(nn, "identifier")) {
                        CppLocalVar lv;
                        lv.name = pname;
                        lv.type = pt;
                        lv.is_param = true;
                        uint32_t el = 1;
                        FillNodeCoords(nn, ctx_.src, ctx_.lit, lv.decl_line, lv.decl_start_col, el, lv.decl_end_col);
                        if (HitsCursor(nn)) {
                            cursor_res.outcome = CppResolutionOutcome::DECL_SELF;
                            cursor_res.symbol_name = pname;
                            cursor_res.is_definition = 1;
                            cursor_res.local_target = lv;
                        }
                        locals_.push_back(std::move(lv));
                    }
                }
            }
        }
        if (!ts_node_is_null(body_n)) {
            WalkStatement(body_n, st);
        }
        locals_.resize(saved);
    }

    void WalkTemplateParameters(TSNode tmpl_params, std::vector<std::string>& added) {
        if (ts_node_is_null(tmpl_params)) return;
        uint32_t cnt = ts_node_named_child_count(tmpl_params);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode p = ts_node_named_child(tmpl_params, i);
            if (IsNodeType(p, "type_parameter_declaration") ||
                IsNodeType(p, "variadic_type_parameter_declaration")) {
                for (uint32_t j = 0; j < ts_node_named_child_count(p); ++j) {
                    TSNode ch = ts_node_named_child(p, j);
                    if (IsNodeType(ch, "type_identifier")) {
                        std::string tn = NodeText(ch, ctx_.src);
                        if (!tn.empty() && template_params_.insert(tn).second) {
                            added.push_back(tn);
                        }
                    }
                }
            }
        }
    }

    void WalkTypeSpecifier(TSNode spec_node, const ScopeState& st) {
        TSNode nn = ts_node_child_by_field_name(spec_node, "name", 4);
        TSNode body = ts_node_child_by_field_name(spec_node, "body", 4);
        std::string tname = StripTemplateArgs(NodeText(nn, ctx_.src));
        SymbolKind sk = SymbolKind::CLASS;
        if (IsNodeType(spec_node, "struct_specifier") || IsNodeType(spec_node, "union_specifier")) {
            sk = SymbolKind::STRUCT;
        } else if (IsNodeType(spec_node, "enum_specifier")) {
            sk = SymbolKind::ENUM;
        }

        if (ts_node_is_null(body)) {
            if (!tname.empty()) {
                std::string tusr = MakeTypeUsr(st, tname);
                SetCursorDeclSelf(nn, tname, tusr, sk, 0);
            }
            return;
        }

        if (!tname.empty()) {
            std::string tusr = MakeTypeUsr(st, tname);
            SetCursorDeclSelf(nn, tname, tusr, sk, 1);
        }

        // Walk base_class_clause
        uint32_t cnt = ts_node_child_count(spec_node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(spec_node, i);
            if (IsNodeType(ch, "base_class_clause")) {
                uint32_t bcnt = ts_node_named_child_count(ch);
                for (uint32_t j = 0; j < bcnt; ++j) {
                    TSNode bch = ts_node_named_child(ch, j);
                    if (IsNodeType(bch, "access_specifier") || IsNodeType(bch, "attribute_declaration")) continue;
                    ResolveTypeNode(bch, st, RefKind::INHERIT_REF);
                }
            }
        }

        ScopeState inner = st;
        if (!tname.empty()) {
            inner.type_parts.push_back(tname);
        }
        WalkContainer(body, inner);
    }

    void WalkContainer(TSNode container, const ScopeState& st) {
        if (ts_node_is_null(container)) return;
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(container, i);
            const char* ct = ts_node_type(ch);
            if (!ct) continue;

            if (std::strcmp(ct, "preproc_ifdef") == 0 ||
                std::strcmp(ct, "preproc_if") == 0 ||
                std::strcmp(ct, "preproc_else") == 0 ||
                std::strcmp(ct, "preproc_elif") == 0 ||
                std::strcmp(ct, "linkage_specification") == 0) {
                TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                WalkContainer(ts_node_is_null(body) ? ch : body, st);
                TSNode alt = ts_node_child_by_field_name(ch, "alternative", 11);
                if (!ts_node_is_null(alt)) WalkContainer(alt, st);
                continue;
            }

            if (std::strcmp(ct, "preproc_def") == 0 || std::strcmp(ct, "preproc_function_def") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string mname = NodeText(nn, ctx_.src);
                SetCursorDeclSelf(nn, mname, "cpp::macro::" + mname, SymbolKind::MACRO, 1);
                continue;
            }

            if (std::strcmp(ct, "template_declaration") == 0) {
                TSNode tp = ts_node_child_by_field_name(ch, "parameters", 10);
                std::vector<std::string> added;
                WalkTemplateParameters(tp, added);
                WalkContainer(ch, st);
                for (const auto& a : added) template_params_.erase(a);
                continue;
            }

            if (std::strcmp(ct, "namespace_definition") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                ScopeState inner = st;
                if (ts_node_is_null(nn)) {
                    inner.in_anon_ns = true;
                } else {
                    std::vector<std::string> sp;
                    std::string leaf;
                    TSNode ln{};
                    UnpackQualifiedName(nn, ctx_.src, sp, leaf, ln);
                    for (const auto& p : sp) inner.ns_parts.push_back(p);
                    if (!leaf.empty()) inner.ns_parts.push_back(leaf);
                    SetCursorDeclSelf(ln, leaf, "cpp::ns::" + inner.QualifiedNs(),
                                      SymbolKind::MODULE_OR_NAMESPACE, 1);
                }
                if (!ts_node_is_null(body)) WalkContainer(body, inner);
                continue;
            }

            if (std::strcmp(ct, "class_specifier") == 0 ||
                std::strcmp(ct, "struct_specifier") == 0 ||
                std::strcmp(ct, "union_specifier") == 0 ||
                std::strcmp(ct, "enum_specifier") == 0) {
                WalkTypeSpecifier(ch, st);
                continue;
            }

            if (std::strcmp(ct, "enumerator") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string ename = NodeText(nn, ctx_.src);
                SetCursorDeclSelf(nn, ename, MakeFieldUsr(st, ename), SymbolKind::ENUM_MEMBER, 1);
                continue;
            }

            if (std::strcmp(ct, "type_definition") == 0) {
                TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                TSNode dn = ts_node_child_by_field_name(ch, "declarator", 10);
                int pd = 0, rk = 0;
                TSNode nn{};
                UnwrapDeclarator(dn, pd, rk, nn);
                std::string alias_name = NodeText(nn, ctx_.src);
                if (IsNodeType(tn, "struct_specifier") || IsNodeType(tn, "union_specifier") ||
                    IsNodeType(tn, "enum_specifier")) {
                    TSNode sname_n = ts_node_child_by_field_name(tn, "name", 4);
                    TSNode body = ts_node_child_by_field_name(tn, "body", 4);
                    if (ts_node_is_null(sname_n) && !ts_node_is_null(body) && !alias_name.empty()) {
                        ScopeState inner = st;
                        inner.type_parts.push_back(alias_name);
                        WalkContainer(body, inner);
                    } else {
                        WalkTypeSpecifier(tn, st);
                    }
                } else {
                    ResolveTypeNode(tn, st, RefKind::READ_OR_TYPE_REF);
                }
                if (!alias_name.empty()) {
                    SetCursorDeclSelf(nn, alias_name, MakeTypeUsr(st, alias_name), SymbolKind::TYPE_ALIAS, 1);
                }
                continue;
            }

            if (std::strcmp(ct, "alias_declaration") == 0) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                std::string aname = NodeText(nn, ctx_.src);
                ResolveTypeNode(tn, st, RefKind::READ_OR_TYPE_REF);
                SetCursorDeclSelf(nn, aname, MakeTypeUsr(st, aname), SymbolKind::TYPE_ALIAS, 1);
                continue;
            }

            if (std::strcmp(ct, "function_definition") == 0) {
                TSNode ret_n = ts_node_child_by_field_name(ch, "type", 4);
                TSNode decl_n = ts_node_child_by_field_name(ch, "declarator", 10);
                TSNode body_n = ts_node_child_by_field_name(ch, "body", 4);
                bool is_static = HasStorageClass(ch, ctx_.src, "static");
                ResolveTypeNode(ret_n, st, RefKind::READ_OR_TYPE_REF);

                TSNode fn_decl = FindFunctionDeclarator(decl_n);
                if (!ts_node_is_null(fn_decl)) {
                    TSNode fn_name_n = ts_node_child_by_field_name(fn_decl, "declarator", 10);
                    TSNode params_n = ts_node_child_by_field_name(fn_decl, "parameters", 10);
                    std::string norm_params = NormalizeParamListSignature(params_n, ctx_.src);

                    std::vector<std::string> qscope;
                    std::string fname;
                    TSNode tok{};
                    UnpackQualifiedName(fn_name_n, ctx_.src, qscope, fname, tok);

                    ScopeState body_st = st;
                    std::string usr;
                    SymbolKind sk = SymbolKind::FUNCTION;
                    if (!st.type_parts.empty()) {
                        usr = MakeMethodUsr(st.ScopePrefix(), st.QualifiedType(), fname, norm_params);
                        sk = SymbolKind::METHOD;
                    } else if (!qscope.empty()) {
                        std::string qns = st.QualifiedNs();
                        std::string full_scope = qns.empty() ? JoinScope(qscope) : (qns + "::" + JoinScope(qscope));
                        usr = MakeMethodUsr(st.ScopePrefix(), full_scope, fname, norm_params);
                        sk = SymbolKind::METHOD;
                        for (const auto& qs : qscope) body_st.type_parts.push_back(qs);
                    } else {
                        usr = MakeFuncUsr(st, is_static, fname, norm_params);
                    }
                    SetCursorDeclSelf(tok, fname, usr, sk, 1);
                    WalkParametersAndBody(params_n, body_n, body_st);
                }
                continue;
            }

            if (std::strcmp(ct, "declaration") == 0 || std::strcmp(ct, "field_declaration") == 0) {
                TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                TSNode dn = ts_node_child_by_field_name(ch, "declarator", 10);
                bool is_static = HasStorageClass(ch, ctx_.src, "static");

                // Type definition wrapped inside declaration (e.g. struct Foo { ... };)
                if ((IsNodeType(tn, "struct_specifier") || IsNodeType(tn, "class_specifier") ||
                     IsNodeType(tn, "union_specifier") || IsNodeType(tn, "enum_specifier")) &&
                    !ts_node_is_null(ts_node_child_by_field_name(tn, "body", 4))) {
                    WalkTypeSpecifier(tn, st);
                    if (ts_node_is_null(dn)) continue;
                } else if (IsNodeType(tn, "struct_specifier") && ts_node_is_null(dn)) {
                    WalkTypeSpecifier(tn, st);
                    continue;
                } else {
                    ResolveTypeNode(tn, st, RefKind::READ_OR_TYPE_REF);
                }

                // Check all declarators (might have multiple declarator children)
                uint32_t dcnt = ts_node_child_count(ch);
                for (uint32_t j = 0; j < dcnt; ++j) {
                    TSNode dch = ts_node_child(ch, j);
                    if (ts_node_eq(dch, tn) || !ts_node_is_named(dch)) continue;
                    const char* dct = ts_node_type(dch);
                    if (!dct) continue;
                    if (std::strcmp(dct, "storage_class_specifier") == 0 ||
                        std::strcmp(dct, "type_qualifier") == 0 ||
                        std::strcmp(dct, "virtual_specifier") == 0 ||
                        std::strcmp(dct, "attribute_declaration") == 0 ||
                        std::strcmp(dct, "comment") == 0) {
                        continue;
                    }

                    TSNode fn_decl = FindFunctionDeclarator(dch);
                    if (!ts_node_is_null(fn_decl)) {
                        TSNode fn_name_n = ts_node_child_by_field_name(fn_decl, "declarator", 10);
                        TSNode params_n = ts_node_child_by_field_name(fn_decl, "parameters", 10);
                        std::string norm_params = NormalizeParamListSignature(params_n, ctx_.src);
                        std::vector<std::string> qscope;
                        std::string fname;
                        TSNode tok{};
                        UnpackQualifiedName(fn_name_n, ctx_.src, qscope, fname, tok);

                        std::string usr = !st.type_parts.empty()
                                              ? MakeMethodUsr(st.ScopePrefix(), st.QualifiedType(), fname, norm_params)
                                              : MakeFuncUsr(st, is_static, fname, norm_params);
                        SetCursorDeclSelf(tok, fname, usr,
                                          !st.type_parts.empty() ? SymbolKind::METHOD : SymbolKind::FUNCTION, 0);
                        WalkParametersAndBody(params_n, TSNode{}, st);
                    } else if (std::strcmp(ct, "field_declaration") == 0) {
                        WalkDeclaratorSizes(dch, st);
                        int pd = 0, rk = 0;
                        TSNode nn{};
                        UnwrapDeclarator(dch, pd, rk, nn);
                        std::string fname = NodeText(nn, ctx_.src);
                        if (!fname.empty()) {
                            SetCursorDeclSelf(nn, fname, MakeFieldUsr(st, fname), SymbolKind::FIELD, 1);
                        }
                    } else {
                        WalkDeclaratorSizes(dch, st);
                        TSNode val_n{};
                        if (IsNodeType(dch, "init_declarator")) {
                            val_n = ts_node_child_by_field_name(dch, "value", 5);
                        }
                        if (!ts_node_is_null(val_n)) WalkExpression(val_n, st);
                        int pd = 0, rk = 0;
                        TSNode nn{};
                        UnwrapDeclarator(dch, pd, rk, nn);
                        std::string vname = NodeText(nn, ctx_.src);
                        if (!vname.empty()) {
                            SetCursorDeclSelf(nn, vname, MakeVarUsr(st, is_static, vname), SymbolKind::VARIABLE, 1);
                        }
                    }
                }
                continue;
            }
        }
    }
};

// ----------------------------------------------------------------------------
// Tree-sitter Extraction (Phase A)
// ----------------------------------------------------------------------------
void ExtractWithTreeSitter(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    bool is_cpp,
    const CompileCommandsDb& compile_db,
    FileIndexBatch& out_batch,
    const std::atomic<bool>& cancel_token) {
    TsParserGuard parser;
    const TSLanguage* ts_lang = is_cpp ? tree_sitter_cpp() : tree_sitter_c();
    if (!parser.p || !ts_parser_set_language(parser.p, ts_lang)) return;

    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return;

    TSNode root = ts_tree_root_node(tree.t);
    if (ts_node_has_error(root)) out_batch.has_parse_error = true;

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    std::string resolved_includes;
    std::string missing_headers;
    std::unordered_set<std::string> seen_deps;

    auto add_sym = [&](const std::string& usr, const std::string& name, SymbolKind kind,
                       const std::string& container, const std::string& sig, TSNode n, int is_def) {
        if (name.empty() || ts_node_is_null(n)) return;
        SymbolRecord sr;
        sr.usr_key = usr;
        sr.name = name;
        sr.name_lower = common::FoldAsciiLower(name);
        sr.kind = kind;
        sr.container_name = container;
        sr.signature_hint = sig;
        sr.file_id = file_id;
        sr.is_definition = is_def;
        FillNodeCoords(n, utf8_content, lit, sr.start_line, sr.start_col, sr.end_line, sr.end_col);
        out_batch.symbols.push_back(std::move(sr));
    };

    std::function<void(TSNode, const ScopeState&)> extract_type_spec;

    std::function<void(TSNode, const ScopeState&)> walk_container =
        [&](TSNode container, const ScopeState& st) {
            if (ts_node_is_null(container) || cancel_token.load(std::memory_order_relaxed)) return;
            uint32_t cnt = ts_node_child_count(container);
            for (uint32_t i = 0; i < cnt; ++i) {
                if (cancel_token.load(std::memory_order_relaxed)) return;
                TSNode ch = ts_node_child(container, i);
                const char* ct = ts_node_type(ch);
                if (!ct) continue;

                if (std::strcmp(ct, "preproc_include") == 0) {
                    TSNode pn = ts_node_child_by_field_name(ch, "path", 4);
                    if (!ts_node_is_null(pn)) {
                        bool is_angled = IsNodeType(pn, "system_lib_string");
                        std::string raw = Trim(NodeText(pn, utf8_content));
                        if (raw.size() >= 2 &&
                            ((raw.front() == '"' && raw.back() == '"') ||
                             (raw.front() == '<' && raw.back() == '>'))) {
                            std::string spelling = raw.substr(1, raw.size() - 2);
                            std::string resolved_rel;
                            if (compile_db.ResolveProjectInclude(rel_path, spelling, is_angled, resolved_rel)) {
                                if (seen_deps.insert(resolved_rel).second) {
                                    out_batch.file_deps.push_back(resolved_rel);
                                    if (!resolved_includes.empty()) resolved_includes.push_back('\n');
                                    resolved_includes += resolved_rel;
                                }
                            } else if (!CompileCommandsDb::IsStandardSystemHeader(spelling)) {
                                if (!missing_headers.empty()) missing_headers.push_back('\n');
                                missing_headers += spelling;
                            }
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "preproc_ifdef") == 0 ||
                    std::strcmp(ct, "preproc_if") == 0 ||
                    std::strcmp(ct, "preproc_else") == 0 ||
                    std::strcmp(ct, "preproc_elif") == 0 ||
                    std::strcmp(ct, "linkage_specification") == 0) {
                    TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                    walk_container(ts_node_is_null(body) ? ch : body, st);
                    TSNode alt = ts_node_child_by_field_name(ch, "alternative", 11);
                    if (!ts_node_is_null(alt)) walk_container(alt, st);
                    continue;
                }

                if (std::strcmp(ct, "preproc_def") == 0 || std::strcmp(ct, "preproc_function_def") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string mname = NodeText(nn, utf8_content);
                    TSNode pn = ts_node_child_by_field_name(ch, "parameters", 10);
                    std::string sig = "#define " + mname + (ts_node_is_null(pn) ? "" : NodeText(pn, utf8_content));
                    add_sym("cpp::macro::" + mname, mname, SymbolKind::MACRO, FileStem(rel_path), sig, nn, 1);
                    continue;
                }

                if (std::strcmp(ct, "template_declaration") == 0) {
                    walk_container(ch, st);
                    continue;
                }

                if (std::strcmp(ct, "namespace_definition") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode body = ts_node_child_by_field_name(ch, "body", 4);
                    ScopeState inner = st;
                    if (ts_node_is_null(nn)) {
                        inner.in_anon_ns = true;
                    } else {
                        std::vector<std::string> sp;
                        std::string leaf;
                        TSNode ln{};
                        UnpackQualifiedName(nn, utf8_content, sp, leaf, ln);
                        for (const auto& p : sp) inner.ns_parts.push_back(p);
                        if (!leaf.empty()) inner.ns_parts.push_back(leaf);
                        std::string qns = inner.QualifiedNs();
                        add_sym("cpp::ns::" + qns, leaf, SymbolKind::MODULE_OR_NAMESPACE,
                                st.QualifiedNs(), "namespace " + qns, ln, 1);
                    }
                    if (!ts_node_is_null(body)) walk_container(body, inner);
                    continue;
                }

                if (std::strcmp(ct, "class_specifier") == 0 ||
                    std::strcmp(ct, "struct_specifier") == 0 ||
                    std::strcmp(ct, "union_specifier") == 0 ||
                    std::strcmp(ct, "enum_specifier") == 0) {
                    extract_type_spec(ch, st);
                    continue;
                }

                if (std::strcmp(ct, "enumerator") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string ename = NodeText(nn, utf8_content);
                    add_sym(MakeFieldUsr(st, ename), ename, SymbolKind::ENUM_MEMBER,
                            st.DisplayContainer(), ename, nn, 1);
                    continue;
                }

                if (std::strcmp(ct, "type_definition") == 0) {
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    TSNode dn = ts_node_child_by_field_name(ch, "declarator", 10);
                    int pd = 0, rk = 0;
                    TSNode nn{};
                    UnwrapDeclarator(dn, pd, rk, nn);
                    std::string alias_name = NodeText(nn, utf8_content);
                    std::string alias_usr = MakeTypeUsr(st, alias_name);

                    if (IsNodeType(tn, "struct_specifier") || IsNodeType(tn, "union_specifier") ||
                        IsNodeType(tn, "enum_specifier")) {
                        TSNode sname_n = ts_node_child_by_field_name(tn, "name", 4);
                        TSNode body = ts_node_child_by_field_name(tn, "body", 4);
                        std::string sname = StripTemplateArgs(NodeText(sname_n, utf8_content));
                        if (sname.empty() && !ts_node_is_null(body) && !alias_name.empty()) {
                            add_sym(alias_usr, alias_name,
                                    IsNodeType(tn, "enum_specifier") ? SymbolKind::ENUM : SymbolKind::STRUCT,
                                    st.DisplayContainer(), "typedef " + alias_name, nn, 1);
                            ScopeState inner = st;
                            inner.type_parts.push_back(alias_name);
                            walk_container(body, inner);
                            continue;
                        } else {
                            extract_type_spec(tn, st);
                            if (!alias_name.empty() && alias_name != sname) {
                                add_sym(alias_usr, alias_name, SymbolKind::TYPE_ALIAS,
                                        st.DisplayContainer(), "typedef " + sname + " " + alias_name, nn, 1);
                                out_batch.meta_entries.emplace_back("cpp_alias::" + alias_usr, MakeTypeUsr(st, sname));
                            }
                            continue;
                        }
                    } else if (!alias_name.empty()) {
                        std::string raw_t = NormalizeBaseTypeText(NodeText(tn, utf8_content));
                        add_sym(alias_usr, alias_name, SymbolKind::TYPE_ALIAS,
                                st.DisplayContainer(), "typedef " + raw_t + " " + alias_name, nn, 1);
                        if (!raw_t.empty()) {
                            out_batch.meta_entries.emplace_back("cpp_alias::" + alias_usr, MakeTypeUsr(st, raw_t));
                        }
                    }
                    continue;
                }

                if (std::strcmp(ct, "alias_declaration") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    std::string aname = NodeText(nn, utf8_content);
                    std::string raw_t = NormalizeBaseTypeText(NodeText(tn, utf8_content));
                    std::string ausr = MakeTypeUsr(st, aname);
                    add_sym(ausr, aname, SymbolKind::TYPE_ALIAS,
                            st.DisplayContainer(), "using " + aname + " = " + raw_t, nn, 1);
                    if (!raw_t.empty()) {
                        out_batch.meta_entries.emplace_back("cpp_alias::" + ausr, MakeTypeUsr(st, raw_t));
                    }
                    continue;
                }

                if (std::strcmp(ct, "function_definition") == 0) {
                    TSNode ret_n = ts_node_child_by_field_name(ch, "type", 4);
                    TSNode decl_n = ts_node_child_by_field_name(ch, "declarator", 10);
                    int ret_ptr = 0, ret_ref = 0;
                    TSNode fn_decl = FindFunctionDeclarator(decl_n, &ret_ptr, &ret_ref);
                    if (ts_node_is_null(fn_decl)) continue;

                    TSNode fn_name_n = ts_node_child_by_field_name(fn_decl, "declarator", 10);
                    TSNode params_n = ts_node_child_by_field_name(fn_decl, "parameters", 10);
                    std::string norm_params = NormalizeParamListSignature(params_n, utf8_content);
                    bool is_static = HasStorageClass(ch, utf8_content, "static");
                    std::string ret_str = Trim(NodeText(ret_n, utf8_content));
                    for (int p = 0; p < ret_ptr; ++p) ret_str.push_back('*');
                    if (ret_ref) ret_str.push_back('&');

                    std::vector<std::string> qscope;
                    std::string fname;
                    TSNode tok{};
                    UnpackQualifiedName(fn_name_n, utf8_content, qscope, fname, tok);

                    std::string usr;
                    SymbolKind sk = SymbolKind::FUNCTION;
                    std::string container_disp = st.DisplayContainer();
                    if (!st.type_parts.empty()) {
                        usr = MakeMethodUsr(st.ScopePrefix(), st.QualifiedType(), fname, norm_params);
                        sk = SymbolKind::METHOD;
                    } else if (!qscope.empty()) {
                        std::string qns = st.QualifiedNs();
                        std::string full_scope = qns.empty() ? JoinScope(qscope) : (qns + "::" + JoinScope(qscope));
                        usr = MakeMethodUsr(st.ScopePrefix(), full_scope, fname, norm_params);
                        sk = SymbolKind::METHOD;
                        container_disp = qscope.back();
                    } else {
                        usr = MakeFuncUsr(st, is_static, fname, norm_params);
                    }
                    std::string sig = (ret_str.empty() ? "" : (ret_str + " ")) + fname +
                                      Trim(NodeText(params_n, utf8_content));
                    add_sym(usr, fname, sk, container_disp, sig, tok, 1);
                    if (!ret_str.empty()) {
                        out_batch.meta_entries.emplace_back("cpp_type::" + usr, ret_str);
                    }
                    if (HasVirtualSpecifier(ch, fn_decl, utf8_content)) {
                        out_batch.meta_entries.emplace_back("cpp_virtual::" + usr, "1");
                    }
                    continue;
                }

                if (std::strcmp(ct, "declaration") == 0 || std::strcmp(ct, "field_declaration") == 0) {
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    TSNode dn = ts_node_child_by_field_name(ch, "declarator", 10);
                    bool is_static = HasStorageClass(ch, utf8_content, "static");

                    if ((IsNodeType(tn, "struct_specifier") || IsNodeType(tn, "class_specifier") ||
                         IsNodeType(tn, "union_specifier") || IsNodeType(tn, "enum_specifier")) &&
                        !ts_node_is_null(ts_node_child_by_field_name(tn, "body", 4))) {
                        extract_type_spec(tn, st);
                        if (ts_node_is_null(dn)) continue;
                    } else if ((IsNodeType(tn, "struct_specifier") || IsNodeType(tn, "class_specifier") ||
                                IsNodeType(tn, "union_specifier") || IsNodeType(tn, "enum_specifier")) &&
                               ts_node_is_null(dn)) {
                        extract_type_spec(tn, st);
                        continue;
                    }

                    std::string type_str = Trim(NodeText(tn, utf8_content));
                    uint32_t dcnt = ts_node_child_count(ch);
                    for (uint32_t j = 0; j < dcnt; ++j) {
                        TSNode dch = ts_node_child(ch, j);
                        if (ts_node_eq(dch, tn) || !ts_node_is_named(dch)) continue;
                        const char* dct = ts_node_type(dch);
                        if (!dct) continue;
                        if (std::strcmp(dct, "storage_class_specifier") == 0 ||
                            std::strcmp(dct, "type_qualifier") == 0 ||
                            std::strcmp(dct, "virtual_specifier") == 0 ||
                            std::strcmp(dct, "attribute_declaration") == 0 ||
                            std::strcmp(dct, "comment") == 0) {
                            continue;
                        }

                        int ret_ptr = 0, ret_ref = 0;
                        TSNode fn_decl = FindFunctionDeclarator(dch, &ret_ptr, &ret_ref);
                        if (!ts_node_is_null(fn_decl)) {
                            TSNode fn_name_n = ts_node_child_by_field_name(fn_decl, "declarator", 10);
                            TSNode params_n = ts_node_child_by_field_name(fn_decl, "parameters", 10);
                            std::string norm_params = NormalizeParamListSignature(params_n, utf8_content);
                            std::vector<std::string> qscope;
                            std::string fname;
                            TSNode tok{};
                            UnpackQualifiedName(fn_name_n, utf8_content, qscope, fname, tok);

                            std::string usr = !st.type_parts.empty()
                                                  ? MakeMethodUsr(st.ScopePrefix(), st.QualifiedType(), fname, norm_params)
                                                  : MakeFuncUsr(st, is_static, fname, norm_params);
                            SymbolKind sk = !st.type_parts.empty() ? SymbolKind::METHOD : SymbolKind::FUNCTION;
                            if (!st.type_parts.empty() && fname == st.type_parts.back()) {
                                sk = SymbolKind::CONSTRUCTOR;
                            }
                            std::string ret_str = type_str;
                            for (int p = 0; p < ret_ptr; ++p) ret_str.push_back('*');
                            if (ret_ref) ret_str.push_back('&');
                            std::string sig = (ret_str.empty() ? "" : (ret_str + " ")) + fname +
                                              Trim(NodeText(params_n, utf8_content));
                            int is_def = 0;
                            (void)IsPureVirtualDeclaration(ch, utf8_content);
                            add_sym(usr, fname, sk, st.DisplayContainer(), sig, tok, is_def);
                            if (!ret_str.empty()) {
                                out_batch.meta_entries.emplace_back("cpp_type::" + usr, ret_str);
                            }
                            if (HasVirtualSpecifier(ch, fn_decl, utf8_content)) {
                                out_batch.meta_entries.emplace_back("cpp_virtual::" + usr, "1");
                            }
                        } else if (std::strcmp(ct, "field_declaration") == 0) {
                            int pd = 0, rk = 0;
                            TSNode nn{};
                            UnwrapDeclarator(dch, pd, rk, nn);
                            std::string fname = NodeText(nn, utf8_content);
                            if (!fname.empty()) {
                                std::string usr = MakeFieldUsr(st, fname);
                                std::string ftype = type_str;
                                for (int p = 0; p < pd; ++p) ftype.push_back('*');
                                add_sym(usr, fname, SymbolKind::FIELD, st.DisplayContainer(),
                                        ftype + " " + fname, nn, 1);
                                if (!ftype.empty()) {
                                    out_batch.meta_entries.emplace_back("cpp_type::" + usr, ftype);
                                }
                            }
                        } else {
                            int pd = 0, rk = 0;
                            TSNode nn{};
                            UnwrapDeclarator(dch, pd, rk, nn);
                            std::string vname = NodeText(nn, utf8_content);
                            if (!vname.empty()) {
                                std::string usr = MakeVarUsr(st, is_static, vname);
                                std::string vtype = type_str;
                                for (int p = 0; p < pd; ++p) vtype.push_back('*');
                                int is_def = HasStorageClass(ch, utf8_content, "extern") ? 0 : 1;
                                add_sym(usr, vname, SymbolKind::VARIABLE, st.DisplayContainer(),
                                        vtype + " " + vname, nn, is_def);
                                if (!vtype.empty()) {
                                    out_batch.meta_entries.emplace_back("cpp_type::" + usr, vtype);
                                }
                            }
                        }
                    }
                    continue;
                }
            }
        };

    extract_type_spec = [&](TSNode spec_node, const ScopeState& st) {
        TSNode nn = ts_node_child_by_field_name(spec_node, "name", 4);
        TSNode body = ts_node_child_by_field_name(spec_node, "body", 4);
        std::string tname = StripTemplateArgs(NodeText(nn, utf8_content));
        if (tname.empty()) return;

        SymbolKind sk = SymbolKind::CLASS;
        const char* kw = "class";
        if (IsNodeType(spec_node, "struct_specifier")) { sk = SymbolKind::STRUCT; kw = "struct"; }
        else if (IsNodeType(spec_node, "union_specifier")) { sk = SymbolKind::STRUCT; kw = "union"; }
        else if (IsNodeType(spec_node, "enum_specifier")) { sk = SymbolKind::ENUM; kw = "enum"; }

        int is_def = ts_node_is_null(body) ? 0 : 1;
        std::string tusr = MakeTypeUsr(st, tname);
        add_sym(tusr, tname, sk, st.DisplayContainer(), std::string(kw) + " " + tname, nn, is_def);

        // Extract base classes -> EXTENDS
        uint32_t cnt = ts_node_child_count(spec_node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(spec_node, i);
            if (IsNodeType(ch, "base_class_clause")) {
                uint32_t bcnt = ts_node_named_child_count(ch);
                for (uint32_t j = 0; j < bcnt; ++j) {
                    TSNode bch = ts_node_named_child(ch, j);
                    if (IsNodeType(bch, "access_specifier") || IsNodeType(bch, "attribute_declaration")) continue;
                    std::vector<std::string> sp;
                    std::string bleaf;
                    TSNode ln{};
                    UnpackQualifiedName(bch, utf8_content, sp, bleaf, ln);
                    std::string bfull = sp.empty() ? bleaf : (JoinScope(sp) + "::" + bleaf);
                    if (!bfull.empty()) {
                        out_batch.type_relations.push_back(TypeRelationRecord{
                            0, tusr, "cpp_pending::" + bfull, RelationKind::EXTENDS, file_id});
                    }
                }
            }
        }

        if (!ts_node_is_null(body)) {
            ScopeState inner = st;
            inner.type_parts.push_back(tname);
            walk_container(body, inner);
        }
    };

    ScopeState root_st;
    root_st.rel_path = rel_path;
    walk_container(root, root_st);

    if (!resolved_includes.empty()) {
        out_batch.meta_entries.emplace_back("cpp_inc::" + rel_path, resolved_includes);
    }
    if (!missing_headers.empty()) {
        out_batch.meta_entries.emplace_back("cpp_missing_hdr::" + rel_path, missing_headers);
    }
}

// ----------------------------------------------------------------------------
// OHOS libclang.so Backend (strictly guarded by CODEREADER_HAS_LIBCLANG)
// ----------------------------------------------------------------------------
#if defined(CODEREADER_HAS_LIBCLANG)
struct CxIndexGuard {
    CXIndex idx = nullptr;
    explicit CxIndexGuard(CXIndex i) : idx(i) {}
    ~CxIndexGuard() {
        if (idx) clang_disposeIndex(idx);
    }
    CxIndexGuard(const CxIndexGuard&) = delete;
    CxIndexGuard& operator=(const CxIndexGuard&) = delete;
};

struct CxTuGuard {
    CXTranslationUnit tu = nullptr;
    explicit CxTuGuard(CXTranslationUnit t) : tu(t) {}
    ~CxTuGuard() {
        if (tu) clang_disposeTranslationUnit(tu);
    }
    CxTuGuard(const CxTuGuard&) = delete;
    CxTuGuard& operator=(const CxTuGuard&) = delete;
};

std::string TakeCxString(CXString cxs) {
    const char* c = clang_getCString(cxs);
    std::string out = c ? c : "";
    clang_disposeString(cxs);
    return out;
}

void EnsureLibClangSandboxEnv(const std::string& root_path, const std::string& files_dir) {
    ::setenv("LIBCLANG_DISABLE_CRASH_RECOVERY", "1", 1);
    const char* cur_tmp = ::getenv("TMPDIR");
    bool need_override = (!cur_tmp || !cur_tmp[0]);
    if (!need_override && !root_path.empty()) {
        std::string tmp_s(cur_tmp);
        if (tmp_s == root_path || tmp_s.rfind(root_path + "/", 0) == 0) {
            need_override = true;
        }
    }
    if (need_override && !files_dir.empty()) {
        std::string safe_tmp = files_dir + "/tmp";
        codereader::fs::MkdirRecursive(safe_tmp);
        ::setenv("TMPDIR", safe_tmp.c_str(), 1);
    }
}

SymbolKind MapClangCursorKind(CXCursorKind k) {
    switch (k) {
        case CXCursor_ClassDecl:
        case CXCursor_ClassTemplate: return SymbolKind::CLASS;
        case CXCursor_StructDecl:
        case CXCursor_UnionDecl: return SymbolKind::STRUCT;
        case CXCursor_EnumDecl: return SymbolKind::ENUM;
        case CXCursor_EnumConstantDecl: return SymbolKind::ENUM_MEMBER;
        case CXCursor_FunctionDecl:
        case CXCursor_FunctionTemplate: return SymbolKind::FUNCTION;
        case CXCursor_CXXMethod: return SymbolKind::METHOD;
        case CXCursor_Constructor:
        case CXCursor_Destructor: return SymbolKind::CONSTRUCTOR;
        case CXCursor_FieldDecl: return SymbolKind::FIELD;
        case CXCursor_VarDecl: return SymbolKind::VARIABLE;
        case CXCursor_Namespace: return SymbolKind::MODULE_OR_NAMESPACE;
        case CXCursor_TypedefDecl:
        case CXCursor_TypeAliasDecl: return SymbolKind::TYPE_ALIAS;
        case CXCursor_MacroDefinition: return SymbolKind::MACRO;
        default: return SymbolKind::VARIABLE;
    }
}

bool TryExtractWithLibClang(
    int64_t file_id,
    const std::string& root_path,
    const std::string& files_dir,
    const std::string& rel_path,
    const std::string& utf8_content,
    bool is_cpp,
    const CompileCommandsDb& compile_db,
    FileIndexBatch& out_batch) {
    if (root_path.empty()) return false;
    std::string full_path;
    std::string clean_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, rel_path, full_path, clean_rel)) {
        return false;
    }

    EnsureLibClangSandboxEnv(root_path, files_dir);
    CxIndexGuard idx_guard(clang_createIndex(0, 0));
    if (!idx_guard.idx) return false;

    std::vector<std::string> args = compile_db.BuildClangArgsForFile(rel_path, is_cpp);
    std::vector<const char*> c_args;
    c_args.reserve(args.size());
    for (const auto& a : args) c_args.push_back(a.c_str());

    CXUnsavedFile unsaved{full_path.c_str(), utf8_content.data(),
                          static_cast<unsigned long>(utf8_content.size())};
    CXTranslationUnit raw_tu = nullptr;
    unsigned opts = CXTranslationUnit_DetailedPreprocessingRecord | CXTranslationUnit_KeepGoing;
    CXErrorCode ec = clang_parseTranslationUnit2(
        idx_guard.idx, full_path.c_str(),
        c_args.empty() ? nullptr : c_args.data(), static_cast<int>(c_args.size()),
        &unsaved, 1, opts, &raw_tu);
    CxTuGuard tu_guard(raw_tu);
    if (ec != CXError_Success || !tu_guard.tu) {
        return false;
    }

    // Check diagnostics for missing headers
    std::string missing_hdrs;
    unsigned ndiag = clang_getNumDiagnostics(tu_guard.tu);
    for (unsigned i = 0; i < ndiag; ++i) {
        CXDiagnostic diag = clang_getDiagnostic(tu_guard.tu, i);
        CXDiagnosticSeverity sev = clang_getDiagnosticSeverity(diag);
        if (sev == CXDiagnostic_Error || sev == CXDiagnostic_Fatal) {
            std::string msg = TakeCxString(clang_getDiagnosticSpelling(diag));
            if (msg.find("file not found") != std::string::npos) {
                if (!missing_hdrs.empty()) missing_hdrs.push_back('\n');
                missing_hdrs += msg;
            }
        }
        clang_disposeDiagnostic(diag);
    }

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    struct VisitCtx {
        int64_t file_id;
        const std::string* utf8;
        const LineIndexTable* lit;
        FileIndexBatch* batch;
        std::string last_type_usr;
    } vctx{file_id, &utf8_content, &lit, &out_batch, ""};

    clang_visitChildren(
        clang_getTranslationUnitCursor(tu_guard.tu),
        [](CXCursor c, CXCursor parent, CXClientData client_data) -> CXChildVisitResult {
            auto* ctx = static_cast<VisitCtx*>(client_data);
            CXSourceLocation loc = clang_getCursorLocation(c);
            if (!clang_Location_isFromMainFile(loc)) {
                return CXChildVisit_Continue;
            }
            CXCursorKind ck = clang_getCursorKind(c);
            if (ck == CXCursor_CXXBaseSpecifier) {
                CXCursor ref = clang_getCursorReferenced(c);
                std::string p_usr = TakeCxString(clang_getCursorUSR(parent));
                std::string b_usr = TakeCxString(clang_getCursorUSR(ref));
                if (!p_usr.empty() && !b_usr.empty()) {
                    ctx->batch->type_relations.push_back(TypeRelationRecord{
                        0, "clang::" + p_usr, "clang::" + b_usr, RelationKind::EXTENDS, ctx->file_id});
                }
                return CXChildVisit_Continue;
            }

            bool is_decl = (ck == CXCursor_ClassDecl || ck == CXCursor_StructDecl ||
                            ck == CXCursor_UnionDecl || ck == CXCursor_EnumDecl ||
                            ck == CXCursor_EnumConstantDecl || ck == CXCursor_FunctionDecl ||
                            ck == CXCursor_CXXMethod || ck == CXCursor_Constructor ||
                            ck == CXCursor_Destructor || ck == CXCursor_FieldDecl ||
                            ck == CXCursor_VarDecl || ck == CXCursor_Namespace ||
                            ck == CXCursor_TypedefDecl || ck == CXCursor_TypeAliasDecl ||
                            ck == CXCursor_ClassTemplate || ck == CXCursor_FunctionTemplate ||
                            ck == CXCursor_MacroDefinition);
            if (!is_decl) {
                return CXChildVisit_Recurse;
            }

            std::string raw_usr = TakeCxString(clang_getCursorUSR(c));
            std::string name = TakeCxString(clang_getCursorSpelling(c));
            if (raw_usr.empty() || name.empty()) {
                return CXChildVisit_Recurse;
            }
            std::string usr = "clang::" + raw_usr;

            CXSourceRange rng = clang_getCursorExtent(c);
            CXSourceLocation sloc = clang_getRangeStart(rng);
            CXSourceLocation eloc = clang_getRangeEnd(rng);
            unsigned sl = 1, sc = 0, el = 1, ec_byte = 0;
            unsigned sl_off = 0, el_off = 0;
            clang_getSpellingLocation(sloc, nullptr, &sl, &sc, &sl_off);
            clang_getSpellingLocation(eloc, nullptr, &el, &ec_byte, &el_off);

            SymbolRecord sr;
            sr.usr_key = usr;
            sr.name = name;
            sr.name_lower = common::FoldAsciiLower(name);
            sr.kind = MapClangCursorKind(ck);
            sr.container_name = TakeCxString(clang_getCursorSpelling(parent));
            sr.signature_hint = name;
            sr.file_id = ctx->file_id;
            sr.start_line = std::max(1u, sl);
            sr.start_col = ctx->lit->ByteOffsetToCharCol(*ctx->utf8, sr.start_line - 1, sl_off);
            sr.end_line = std::max(sr.start_line, el);
            sr.end_col = ctx->lit->ByteOffsetToCharCol(*ctx->utf8, sr.end_line - 1, el_off);
            sr.is_definition = (ck == CXCursor_MacroDefinition || clang_isCursorDefinition(c)) ? 1 : 0;
            ctx->batch->symbols.push_back(std::move(sr));

            if (ck == CXCursor_CXXMethod) {
                CXCursor* ov = nullptr;
                unsigned num_ov = 0;
                clang_getOverriddenCursors(c, &ov, &num_ov);
                for (unsigned i = 0; i < num_ov; ++i) {
                    std::string ov_usr = TakeCxString(clang_getCursorUSR(ov[i]));
                    if (!ov_usr.empty()) {
                        ctx->batch->type_relations.push_back(TypeRelationRecord{
                            0, usr, "clang::" + ov_usr, RelationKind::OVERRIDES_METHOD, ctx->file_id});
                    }
                }
                clang_disposeOverriddenCursors(ov);
            }
            return CXChildVisit_Recurse;
        },
        &vctx);

    if (!missing_hdrs.empty()) {
        out_batch.meta_entries.emplace_back("cpp_missing_hdr::" + rel_path, missing_hdrs);
    }
    return !out_batch.symbols.empty();
}

bool TryResolveRefsWithLibClang(
    int64_t file_id,
    const std::string& root_path,
    const std::string& files_dir,
    const std::string& rel_path,
    const std::string& utf8_content,
    bool is_cpp,
    const CompileCommandsDb& compile_db,
    std::vector<ReferenceRecord>& out_refs) {
    if (root_path.empty()) return false;
    std::string full_path, clean_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, rel_path, full_path, clean_rel)) {
        return false;
    }

    EnsureLibClangSandboxEnv(root_path, files_dir);
    CxIndexGuard idx_guard(clang_createIndex(0, 0));
    if (!idx_guard.idx) return false;

    std::vector<std::string> args = compile_db.BuildClangArgsForFile(rel_path, is_cpp);
    std::vector<const char*> c_args;
    for (const auto& a : args) c_args.push_back(a.c_str());

    CXUnsavedFile unsaved{full_path.c_str(), utf8_content.data(),
                          static_cast<unsigned long>(utf8_content.size())};
    CXTranslationUnit raw_tu = nullptr;
    unsigned opts = CXTranslationUnit_DetailedPreprocessingRecord | CXTranslationUnit_KeepGoing;
    if (clang_parseTranslationUnit2(
            idx_guard.idx, full_path.c_str(),
            c_args.empty() ? nullptr : c_args.data(), static_cast<int>(c_args.size()),
            &unsaved, 1, opts, &raw_tu) != CXError_Success || !raw_tu) {
        return false;
    }
    CxTuGuard tu_guard(raw_tu);

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    struct RefCtx {
        int64_t file_id;
        const std::string* utf8;
        const LineIndexTable* lit;
        std::vector<ReferenceRecord>* refs;
    } rctx{file_id, &utf8_content, &lit, &out_refs};

    clang_visitChildren(
        clang_getTranslationUnitCursor(tu_guard.tu),
        [](CXCursor c, CXCursor /*parent*/, CXClientData client_data) -> CXChildVisitResult {
            auto* ctx = static_cast<RefCtx*>(client_data);
            if (!clang_Location_isFromMainFile(clang_getCursorLocation(c))) {
                return CXChildVisit_Continue;
            }
            CXCursorKind ck = clang_getCursorKind(c);
            if (ck == CXCursor_DeclRefExpr || ck == CXCursor_MemberRefExpr ||
                ck == CXCursor_TypeRef || ck == CXCursor_CallExpr ||
                ck == CXCursor_MacroExpansion) {
                CXCursor ref = clang_getCursorReferenced(c);
                if (!clang_Cursor_isNull(ref)) {
                    std::string rusr = TakeCxString(clang_getCursorUSR(ref));
                    if (!rusr.empty()) {
                        CXSourceRange rng = clang_getCursorExtent(c);
                        unsigned sl = 1, el = 1, sl_off = 0, el_off = 0;
                        clang_getSpellingLocation(clang_getRangeStart(rng), nullptr, &sl, nullptr, &sl_off);
                        clang_getSpellingLocation(clang_getRangeEnd(rng), nullptr, &el, nullptr, &el_off);
                        ReferenceRecord rr;
                        rr.target_usr_key = "clang::" + rusr;
                        rr.file_id = ctx->file_id;
                        rr.line = std::max(1u, sl);
                        rr.start_col = ctx->lit->ByteOffsetToCharCol(*ctx->utf8, rr.line - 1, sl_off);
                        rr.end_col = ctx->lit->ByteOffsetToCharCol(*ctx->utf8, rr.line - 1, el_off);
                        rr.ref_kind = (ck == CXCursor_CallExpr) ? RefKind::CALL_INVOCATION : RefKind::READ_OR_TYPE_REF;
                        rr.line_snippet = ctx->lit->GetLineSnippet(*ctx->utf8, rr.line);
                        ctx->refs->push_back(std::move(rr));
                    }
                }
            }
            return CXChildVisit_Recurse;
        },
        &rctx);
    return true;
}
#endif // CODEREADER_HAS_LIBCLANG

// ----------------------------------------------------------------------------
// Cursor Query Runner & Location Helpers
// ----------------------------------------------------------------------------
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

CppCursorResult AnalyzeCursorInCpp(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    bool is_cpp,
    ISymbolLookupView& view) {
    CppCursorResult res;
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    uint32_t byte_pos = lit.CharColToByteOffset(utf8_content, line_1based, char_col_0based);
    if (byte_pos == UINT32_MAX || byte_pos >= utf8_content.size()) {
        res.outcome = CppResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TsParserGuard parser;
    const TSLanguage* ts_lang = is_cpp ? tree_sitter_cpp() : tree_sitter_c();
    if (!parser.p || !ts_parser_set_language(parser.p, ts_lang)) {
        res.outcome = CppResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) {
        res.outcome = CppResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TSNode root = ts_tree_root_node(tree.t);
    TSNode leaf = FindLeafAtByte(root, byte_pos);
    if (IsNonSymbolCppLeaf(leaf, utf8_content)) {
        res.outcome = CppResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    std::vector<std::string> using_ns;
    std::unordered_map<std::string, std::string> using_decls;
    std::unordered_set<std::string> inc_closure;
    bool has_missing = false;
    CollectFileIncludesAndUsings(root, rel_path, utf8_content, view,
                                 using_ns, using_decls, inc_closure, has_missing);

    CppFileContext ctx{rel_path, utf8_content, std::move(lit), view, is_cpp,
                       std::move(using_ns), std::move(using_decls),
                       std::move(inc_closure), has_missing};
    CppBodyAnalyzer analyzer(0, ctx, false, byte_pos);
    analyzer.Analyze(root);
    if (analyzer.cursor_res.outcome == CppResolutionOutcome::NONE) {
        analyzer.cursor_res.outcome = CppResolutionOutcome::NOT_A_SYMBOL;
    }
    return analyzer.cursor_res;
}

} // namespace

// ----------------------------------------------------------------------------
// CppSemanticAdapter Public Interface
// ----------------------------------------------------------------------------
CppSemanticAdapter::CppSemanticAdapter(LanguageId lang) : lang_(lang) {}

void CppSemanticAdapter::SetProjectContext(const std::string& root_path, const std::string& files_dir) {
    root_path_ = root_path;
    files_dir_ = files_dir;
    db_loaded_ = false;
}

void CppSemanticAdapter::EnsureCompileDbLoaded() {
    if (!db_loaded_ && !root_path_.empty()) {
        compile_db_.LoadReadOnly(root_path_, files_dir_);
        db_loaded_ = true;
    }
}

bool CppSemanticAdapter::ShouldTreatHeaderAsCpp(const std::string& rel_path, const std::string& utf8_content) {
    std::string ext = LowerExt(rel_path);
    if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" ||
        ext == ".hpp" || ext == ".hh" || ext == ".hxx" ||
        ext == ".ipp" || ext == ".tpp" || ext == ".inl") {
        return true;
    }
    if (ext == ".c") {
        return false;
    }
    static const char* kCppIndicators[] = {
        "namespace ", "template<", "template ", "virtual ", "override",
        "public:", "private:", "protected:", "::", "nullptr", "std::", "using namespace"
    };
    for (const char* ind : kCppIndicators) {
        if (utf8_content.find(ind) != std::string::npos) return true;
    }
    if (ContainsWordToken(utf8_content, "class")) return true;
    return false;
}

bool CppSemanticAdapter::ExtractFileDeclarations(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    FileIndexBatch& out_batch,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;
    EnsureCompileDbLoaded();

    bool is_cpp = ShouldTreatHeaderAsCpp(rel_path, utf8_content);

#if defined(CODEREADER_HAS_LIBCLANG)
    // Extract project include deps + Tree-sitter baseline, and invoke libclang on OHOS
    FileIndexBatch ts_batch;
    ExtractWithTreeSitter(file_id, rel_path, utf8_content, is_cpp, compile_db_, ts_batch, cancel_token);

    FileIndexBatch clang_batch;
    if (!IsHeaderExt(rel_path) &&
        TryExtractWithLibClang(file_id, root_path_, files_dir_, rel_path, utf8_content, is_cpp, compile_db_, clang_batch)) {
        out_batch = std::move(clang_batch);
        out_batch.file_deps = std::move(ts_batch.file_deps);
        for (const auto& m : ts_batch.meta_entries) {
            if (m.first.rfind("cpp_inc::", 0) == 0 || m.first.rfind("cpp_missing_hdr::", 0) == 0) {
                out_batch.meta_entries.push_back(m);
            }
        }
    } else {
        out_batch = std::move(ts_batch);
    }
#else
    ExtractWithTreeSitter(file_id, rel_path, utf8_content, is_cpp, compile_db_, out_batch, cancel_token);
#endif

    return !cancel_token.load(std::memory_order_relaxed);
}

bool CppSemanticAdapter::ResolveFileReferences(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    ISymbolLookupView& project_view,
    std::vector<ReferenceRecord>& out_refs,
    std::vector<TypeRelationRecord>& out_stage_b_relations,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;
    EnsureCompileDbLoaded();

    bool is_cpp = ShouldTreatHeaderAsCpp(rel_path, utf8_content);
    auto my_syms = project_view.FindSymbolsInFile(file_id);

#if defined(CODEREADER_HAS_LIBCLANG)
    bool has_clang_syms = false;
    for (const auto& s : my_syms) {
        if (s.usr_key.rfind("clang::", 0) == 0) {
            has_clang_syms = true;
            break;
        }
    }
    if (has_clang_syms && !IsHeaderExt(rel_path)) {
        std::vector<ReferenceRecord> clang_refs;
        if (TryResolveRefsWithLibClang(file_id, root_path_, files_dir_, rel_path, utf8_content,
                                       is_cpp, compile_db_, clang_refs)) {
            out_refs = std::move(clang_refs);
            return !cancel_token.load(std::memory_order_relaxed);
        }
    }
#endif

    TsParserGuard parser;
    const TSLanguage* ts_lang = is_cpp ? tree_sitter_cpp() : tree_sitter_c();
    if (!parser.p || !ts_parser_set_language(parser.p, ts_lang)) return false;

    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    LineIndexTable lit = LineIndexTable::Build(utf8_content);

    std::vector<std::string> using_ns;
    std::unordered_map<std::string, std::string> using_decls;
    std::unordered_set<std::string> inc_closure;
    bool has_missing = false;
    CollectFileIncludesAndUsings(root, rel_path, utf8_content, project_view,
                                 using_ns, using_decls, inc_closure, has_missing);

    CppFileContext ctx{rel_path, utf8_content, std::move(lit), project_view, is_cpp,
                       std::move(using_ns), std::move(using_decls),
                       std::move(inc_closure), has_missing};

    // 1. Canonicalize cpp_pending:: EXTENDS relations & emit OVERRIDES_METHOD
    std::unordered_set<std::string> seen_types;
    std::unordered_set<std::string> seen_edges;
    for (const auto& s : my_syms) {
        if (s.kind != SymbolKind::CLASS && s.kind != SymbolKind::STRUCT) continue;
        if (!seen_types.insert(s.usr_key).second) continue;

        ScopeState st;
        st.rel_path = rel_path;
        size_t tp = s.usr_key.find("type::");
        if (tp != std::string::npos) {
            auto parts = SplitScope(s.usr_key.substr(tp + 6));
            if (parts.size() > 1) {
                parts.pop_back();
                st.ns_parts = parts;
            }
        }
        auto raw_rels = project_view.FindRelationsBySub(s.usr_key);
        for (const auto& rr : raw_rels) {
            if (rr.file_id != file_id) continue;
            std::string bname = rr.super_usr_key;
            if (bname.rfind("cpp_pending::", 0) == 0) {
                bname = bname.substr(13);
            } else if (bname.rfind("cpp::", 0) == 0) {
                if (seen_edges.insert(s.usr_key + "->" + bname).second) {
                    out_stage_b_relations.push_back(rr);
                }
                continue;
            }
            CppType resolved = ResolveCppTypeName(bname, st, {}, ctx);
            if (resolved.kind == CppType::Kind::PROJECT_TYPE) {
                if (seen_edges.insert(s.usr_key + "->" + resolved.usr_or_name).second) {
                    out_stage_b_relations.push_back(TypeRelationRecord{
                        0, s.usr_key, resolved.usr_or_name, RelationKind::EXTENDS, file_id});
                }
            }
        }
    }

    // Emit OVERRIDES_METHOD for methods whose owner class extends a base class with matching method
    for (const auto& s : my_syms) {
        if (s.kind != SymbolKind::METHOD) continue;
        size_t mpos = s.usr_key.find("method::");
        if (mpos == std::string::npos) continue;
        std::string prefix = s.usr_key.substr(0, mpos);
        std::string rest = s.usr_key.substr(mpos + 8); // "Derived::draw()"
        size_t paren = rest.find('(');
        if (paren == std::string::npos) continue;
        size_t sep = rest.rfind("::", paren);
        if (sep == std::string::npos) continue;

        std::string owner_qual = rest.substr(0, sep);
        std::string method_sig = rest.substr(sep + 2); // "draw()"
        std::string owner_usr = prefix + "type::" + owner_qual;

        std::unordered_set<std::string> visited;
        std::queue<std::string> q;
        for (const auto& r : out_stage_b_relations) {
            if (r.sub_usr_key == owner_usr && r.relation_kind == RelationKind::EXTENDS) {
                if (visited.insert(r.super_usr_key).second) q.push(r.super_usr_key);
            }
        }
        for (const auto& r : project_view.FindRelationsBySub(owner_usr)) {
            if (r.relation_kind == RelationKind::EXTENDS &&
                r.super_usr_key.rfind("cpp::", 0) == 0 &&
                visited.insert(r.super_usr_key).second) {
                q.push(r.super_usr_key);
            }
        }

        while (!q.empty()) {
            std::string anc = q.front();
            q.pop();
            size_t atp = anc.find("type::");
            if (atp != std::string::npos) {
                std::string anc_prefix = anc.substr(0, atp);
                std::string anc_qual = anc.substr(atp + 6);
                std::string base_method_usr = anc_prefix + "method::" + anc_qual + "::" + method_sig;
                auto base_syms = project_view.FindSymbolsByUsr(base_method_usr);
                if (!base_syms.empty()) {
                    if (seen_edges.insert(s.usr_key + "~>" + base_method_usr).second) {
                        out_stage_b_relations.push_back(TypeRelationRecord{
                            0, s.usr_key, base_method_usr, RelationKind::OVERRIDES_METHOD, file_id});
                    }
                }
            }
            for (const auto& er : project_view.FindRelationsBySub(anc)) {
                if (er.relation_kind == RelationKind::EXTENDS &&
                    er.super_usr_key.rfind("cpp::", 0) == 0 &&
                    visited.insert(er.super_usr_key).second) {
                    q.push(er.super_usr_key);
                }
            }
        }
    }

    // 2. Collect references across AST
    CppBodyAnalyzer analyzer(file_id, ctx, true);
    analyzer.Analyze(root);
    out_refs = std::move(analyzer.refs);
    return !cancel_token.load(std::memory_order_relaxed);
}

SemanticNavResponse CppSemanticAdapter::QueryDefinition(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    EnsureCompileDbLoaded();
    bool is_cpp = ShouldTreatHeaderAsCpp(rel_path, utf8_content);
    CppCursorResult cur = AnalyzeCursorInCpp(rel_path, utf8_content, line_1based, char_col_0based, is_cpp, view);
    resp.symbol_name = cur.symbol_name;

    switch (cur.outcome) {
        case CppResolutionOutcome::NOT_A_SYMBOL:
        case CppResolutionOutcome::NONE:
            resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
            resp.user_hint_message = "当前位置非可导航代码符号";
            return resp;
        case CppResolutionOutcome::EXTERNAL_STDLIB:
            resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
            resp.user_hint_message = "目标定义位于外部标准库或系统头文件，当前项目无对应源码";
            return resp;
        case CppResolutionOutcome::MISSING_CONTEXT:
            resp.status = SemanticStatus::MISSING_COMPILE_CONTEXT;
            resp.user_hint_message = "缺少编译配置或外部头文件，无法确定该符号语义目标";
            return resp;
        case CppResolutionOutcome::RESOLVED_LOCAL_VAR: {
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
        case CppResolutionOutcome::DECL_SELF: {
            auto syms = FindSymbolsWithBridge(cur.target_usr, view);
            if (cur.is_definition == 0) {
                // On a declaration (.h/.hpp), jump to corresponding definition (.cpp/.c)
                std::vector<SymbolRecord> defs;
                for (const auto& s : syms) {
                    if (s.is_definition == 1) defs.push_back(s);
                }
                if (!defs.empty()) {
                    for (const auto& d : defs) resp.locations.push_back(SymToLoc(d));
                    resp.status = (resp.locations.size() == 1)
                                      ? SemanticStatus::OK_SINGLE_TARGET
                                      : SemanticStatus::OK_MULTIPLE_CANDIDATES;
                    return resp;
                }
            }
            resp.status = SemanticStatus::ALREADY_AT_DEFINITION;
            resp.user_hint_message = "当前位置即为该符号的定义处";
            return resp;
        }
        case CppResolutionOutcome::RESOLVED_SYMBOL: {
            auto syms = FindSymbolsWithBridge(cur.target_usr, view);
            if (syms.empty()) {
                if (CppStdLibSymbols().count(cur.symbol_name) > 0) {
                    resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
                    resp.user_hint_message = "目标定义位于外部标准库或系统头文件，当前项目无对应源码";
                } else {
                    resp.status = SemanticStatus::MISSING_COMPILE_CONTEXT;
                    resp.user_hint_message = "缺少编译配置或外部头文件，无法确定该符号语义目标";
                }
                return resp;
            }
            std::vector<SymbolRecord> defs;
            for (const auto& s : syms) {
                if (s.is_definition == 1) defs.push_back(s);
            }
            const auto& chosen = defs.empty() ? syms : defs;
            for (const auto& s : chosen) resp.locations.push_back(SymToLoc(s));
            resp.status = (resp.locations.size() == 1)
                              ? SemanticStatus::OK_SINGLE_TARGET
                              : SemanticStatus::OK_MULTIPLE_CANDIDATES;
            return resp;
        }
    }
    return resp;
}

SemanticNavResponse CppSemanticAdapter::QueryImplementation(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    EnsureCompileDbLoaded();
    bool is_cpp = ShouldTreatHeaderAsCpp(rel_path, utf8_content);
    CppCursorResult cur = AnalyzeCursorInCpp(rel_path, utf8_content, line_1based, char_col_0based, is_cpp, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == CppResolutionOutcome::NOT_A_SYMBOL || cur.outcome == CppResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "当前位置非可导航代码符号";
        return resp;
    }
    if (cur.outcome == CppResolutionOutcome::EXTERNAL_STDLIB) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = "目标定义位于外部标准库或系统头文件，当前项目无对应源码";
        return resp;
    }
    if (cur.outcome == CppResolutionOutcome::MISSING_CONTEXT) {
        resp.status = SemanticStatus::MISSING_COMPILE_CONTEXT;
        resp.user_hint_message = "缺少编译配置或外部头文件，无法确定该符号语义目标";
        return resp;
    }
    if (cur.target_usr.empty()) {
        resp.status = SemanticStatus::NO_IMPLEMENTATION_FOUND;
        resp.user_hint_message = "当前项目内未找到该符号的子类覆写或实现";
        return resp;
    }

    // 1. Collect EXTENDS / OVERRIDES_METHOD implementations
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
        auto syms = FindSymbolsWithBridge(u, view);
        std::vector<SymbolRecord> defs;
        for (const auto& s : syms) {
            if (s.is_definition == 1) defs.push_back(s);
        }
        const auto& chosen = defs.empty() ? syms : defs;
        for (const auto& s : chosen) {
            resp.locations.push_back(SymToLoc(s));
        }
    }

    // 2. If no subclass overrides, check if declaration (.h) has out-of-line definition (.cpp/.c)
    if (resp.locations.empty() && cur.outcome == CppResolutionOutcome::DECL_SELF && cur.is_definition == 0) {
        auto syms = FindSymbolsWithBridge(cur.target_usr, view);
        for (const auto& s : syms) {
            if (s.is_definition == 1) {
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

SemanticNavResponse CppSemanticAdapter::QueryReferences(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    EnsureCompileDbLoaded();
    bool is_cpp = ShouldTreatHeaderAsCpp(rel_path, utf8_content);
    CppCursorResult cur = AnalyzeCursorInCpp(rel_path, utf8_content, line_1based, char_col_0based, is_cpp, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == CppResolutionOutcome::NOT_A_SYMBOL || cur.outcome == CppResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "当前位置非可导航代码符号";
        return resp;
    }
    if (cur.outcome == CppResolutionOutcome::EXTERNAL_STDLIB) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = "目标定义位于外部标准库或系统头文件，当前项目无对应源码";
        return resp;
    }
    if (cur.outcome == CppResolutionOutcome::MISSING_CONTEXT) {
        resp.status = SemanticStatus::MISSING_COMPILE_CONTEXT;
        resp.user_hint_message = "缺少编译配置或外部头文件，无法确定该符号语义目标";
        return resp;
    }
    if (cur.target_usr.empty()) {
        resp.status = SemanticStatus::OK_REFERENCES_LIST;
        return resp;
    }

    auto refs = view.FindReferencesByTarget(cur.target_usr);
    if (cur.target_usr.rfind("cpp::fn::", 0) == 0) {
        auto extra = view.FindReferencesByTarget("cpp::method::" + cur.target_usr.substr(9));
        refs.insert(refs.end(), extra.begin(), extra.end());
    } else if (cur.target_usr.rfind("cpp::method::", 0) == 0) {
        auto extra = view.FindReferencesByTarget("cpp::fn::" + cur.target_usr.substr(13));
        refs.insert(refs.end(), extra.begin(), extra.end());
    }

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
