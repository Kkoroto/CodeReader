#include "semantic/gdscript_semantic_adapter.h"

#include <algorithm>
#include <cstring>
#include <queue>
#include <tree_sitter/api.h>
#include <unordered_map>
#include <unordered_set>

#include "common/project_scope.h"

extern "C" {
const TSLanguage* tree_sitter_gdscript(void);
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

std::string UnquoteStringLiteral(const std::string& raw) {
    std::string t = Trim(raw);
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') ||
                          (t.front() == '\'' && t.back() == '\''))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

std::string StripResPrefix(const std::string& path_str) {
    std::string p = UnquoteStringLiteral(path_str);
    if (p.rfind("res://", 0) == 0) {
        p = p.substr(6);
    }
    while (!p.empty() && p.front() == '/') {
        p.erase(0, 1);
    }
    return p;
}

std::string FileStem(const std::string& rel_path) {
    size_t slash = rel_path.find_last_of('/');
    std::string base = (slash == std::string::npos) ? rel_path : rel_path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

bool IsNodeType(TSNode n, const char* type_name) {
    if (ts_node_is_null(n)) return false;
    const char* t = ts_node_type(n);
    return t && std::strcmp(t, type_name) == 0;
}

const std::unordered_set<std::string>& GdBuiltinTypes() {
    static const std::unordered_set<std::string> kSet = {
        "void", "bool", "int", "float", "String", "StringName", "NodePath",
        "Vector2", "Vector2i", "Vector3", "Vector3i", "Vector4", "Vector4i",
        "Rect2", "Rect2i", "Transform2D", "Transform3D", "Basis", "Quaternion",
        "Color", "Plane", "AABB", "RID", "Callable", "Signal", "Array",
        "PackedByteArray", "PackedInt32Array", "PackedInt64Array",
        "PackedFloat32Array", "PackedFloat64Array", "PackedStringArray",
        "PackedVector2Array", "PackedVector3Array", "PackedColorArray",
        "Dictionary", "Variant"
    };
    return kSet;
}

const std::unordered_set<std::string>& GdEngineClasses() {
    static const std::unordered_set<std::string> kSet = {
        "Object", "RefCounted", "Resource", "PackedScene", "Script", "GDScript",
        "Node", "Node2D", "Node3D", "CanvasItem", "Control", "Container",
        "Panel", "Label", "Button", "LineEdit", "TextEdit", "RichTextLabel", "Tree",
        "CharacterBody2D", "CharacterBody3D", "RigidBody2D", "RigidBody3D",
        "StaticBody2D", "StaticBody3D", "Area2D", "Area3D", "CollisionShape2D",
        "CollisionShape3D", "Sprite2D", "Sprite3D", "AnimatedSprite2D",
        "Camera2D", "Camera3D", "Timer", "AudioStreamPlayer", "AudioStreamPlayer2D",
        "AnimationPlayer", "AnimationTree", "TileMap", "TileMapLayer", "SceneTree",
        "Tween", "Window", "Viewport", "SubViewport", "Input", "InputEvent",
        "Time", "OS", "Engine", "ProjectSettings", "ResourceLoader", "ResourceSaver",
        "FileAccess", "DirAccess", "JSON", "HTTPRequest", "MultiplayerAPI", "DisplayServer"
    };
    return kSet;
}

const std::unordered_set<std::string>& GdBuiltinFunctions() {
    static const std::unordered_set<std::string> kSet = {
        "print", "printerr", "printraw", "prints", "printt", "push_error", "push_warning",
        "str", "len", "range", "abs", "absf", "absi", "min", "max", "clamp", "clampf",
        "clampi", "lerp", "lerpf", "sin", "cos", "tan", "sqrt", "pow", "floor", "ceil",
        "round", "randi", "randf", "randf_range", "randi_range", "randomize",
        "is_instance_valid", "is_instance_of", "weakref", "typeof", "type_string",
        "str_to_var", "var_to_str", "preload", "load", "assert", "breakpoint",
        "move_local_x", "move_local_y", "get_node", "get_node_or_null", "has_node",
        "get_parent", "get_children", "get_child", "get_child_count", "get_tree",
        "queue_free", "free", "add_child", "remove_child", "emit_signal", "connect",
        "disconnect", "is_connected", "set_process", "set_physics_process",
        "translate", "rotate", "look_at", "move_and_slide", "move_and_collide",
        "is_on_floor", "is_on_wall", "is_on_ceiling", "call_deferred", "set_deferred",
        "get_global_mouse_position", "get_local_mouse_position", "instantiate", "duplicate"
    };
    return kSet;
}

const std::unordered_set<std::string>& GdKeywords() {
    static const std::unordered_set<std::string> kSet = {
        "if", "elif", "else", "for", "while", "match", "break", "continue", "pass",
        "return", "class", "class_name", "extends", "is", "in", "as", "and", "or",
        "not", "func", "static", "const", "var", "enum", "signal", "await", "yield",
        "true", "false", "null", "PI", "TAU", "INF", "NAN", "preload", "load"
    };
    return kSet;
}

bool IsBuiltinOrEngineTypeName(const std::string& t) {
    return GdBuiltinTypes().count(t) > 0 || GdEngineClasses().count(t) > 0;
}

// Helper to get line/col bounds of a node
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

// Extracts preload("res://...") target rel_path if node is a preload call, else empty
std::string TryExtractPreloadRelPath(TSNode val_node, const std::string& src) {
    if (ts_node_is_null(val_node) || !IsNodeType(val_node, "call")) return "";
    uint32_t cnt = ts_node_child_count(val_node);
    if (cnt == 0) return "";
    TSNode fn_node = ts_node_child(val_node, 0);
    if (NodeText(fn_node, src) != "preload") return "";
    TSNode args = ts_node_child_by_field_name(val_node, "arguments", 9);
    if (ts_node_is_null(args)) return "";
    uint32_t acnt = ts_node_named_child_count(args);
    for (uint32_t i = 0; i < acnt; ++i) {
        TSNode a = ts_node_named_child(args, i);
        if (IsNodeType(a, "string")) {
            std::string rel = StripResPrefix(NodeText(a, src));
            if (rel.size() >= 3 && rel.compare(rel.size() - 3, 3, ".gd") == 0) {
                return rel;
            }
        }
    }
    return "";
}

// Extracts simple type text from a GDScript type node
std::string ExtractTypeText(TSNode type_node, const std::string& src) {
    if (ts_node_is_null(type_node)) return "";
    if (IsNodeType(type_node, "inferred_type")) return ":=";
    return Trim(NodeText(type_node, src));
}

// Extracts parameter summary for signature_hint
std::string BuildFuncSignatureHint(TSNode fn_node, const std::string& name, const std::string& src) {
    std::string sig = "func " + name + "(";
    TSNode params = ts_node_child_by_field_name(fn_node, "parameters", 10);
    if (!ts_node_is_null(params)) {
        std::string ptxt = Trim(NodeText(params, src));
        if (ptxt.size() >= 2 && ptxt.front() == '(' && ptxt.back() == ')') {
            ptxt = ptxt.substr(1, ptxt.size() - 2);
        }
        sig += Trim(ptxt);
    }
    sig += ")";
    TSNode ret = ts_node_child_by_field_name(fn_node, "return_type", 11);
    if (!ts_node_is_null(ret)) {
        sig += " -> " + ExtractTypeText(ret, src);
    }
    return sig;
}

// Resolved static type representation for GDScript expressions/variables
struct GdType {
    enum class Kind {
        UNKNOWN_OR_UNRESOLVED = 0,
        DYNAMIC_VARIANT,
        PROJECT_CLASS,      // usr_key like "gd::res://src/player.gd" (or inner "::Sub")
        ENGINE_OR_BUILTIN   // engine_name like "Node2D" or "int"
    };
    Kind kind = Kind::UNKNOWN_OR_UNRESOLVED;
    std::string usr_or_name;
    bool is_class_ref = false; // true for Player / Helper / GlobalBus, false for instance var p
};

struct LocalVarInfo {
    std::string name;
    GdType type;
    uint32_t decl_start_byte = 0;
    uint32_t decl_line = 1;
    uint32_t decl_start_col = 0;
    uint32_t decl_end_col = 0;
    bool is_param = false;
};

struct GdFileContext {
    std::string rel_path;
    std::string src;
    LineIndexTable lit;
    ISymbolLookupView& view;
    std::string root_class_usr;
    std::unordered_map<std::string, std::string> local_preloads; // const Helper -> gd::res://...
    std::unordered_map<std::string, std::string> inner_classes;  // InnerName -> gd::res://...::InnerName
};

// Resolves a type name string (e.g. "Player", "Helper", "SubState", "Node2D") in context of current script
GdType ResolveGdTypeName(const std::string& raw_name, const std::string& cur_class_usr, const GdFileContext& ctx) {
    std::string t = Trim(raw_name);
    if (t.empty() || t == "Variant") {
        return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
    }
    if (t == "self") {
        return {GdType::Kind::PROJECT_CLASS, cur_class_usr, false};
    }
    // Check subscript like Array[Player] -> treat outer Array as builtin
    size_t br = t.find('[');
    if (br != std::string::npos) {
        std::string outer = Trim(t.substr(0, br));
        if (IsBuiltinOrEngineTypeName(outer)) {
            return {GdType::Kind::ENGINE_OR_BUILTIN, outer, false};
        }
    }
    // Check inner class in current class or current file
    auto inner_it = ctx.inner_classes.find(t);
    if (inner_it != ctx.inner_classes.end()) {
        return {GdType::Kind::PROJECT_CLASS, inner_it->second, false};
    }
    std::string inner_candidate = ctx.view.GetMetaValue("gd_inner::" + cur_class_usr + "::" + t);
    if (!inner_candidate.empty()) {
        return {GdType::Kind::PROJECT_CLASS, inner_candidate, false};
    }
    // Check local preload constant alias
    auto pre_it = ctx.local_preloads.find(t);
    if (pre_it != ctx.local_preloads.end()) {
        return {GdType::Kind::PROJECT_CLASS, pre_it->second, false};
    }
    // Check global class_name in SQLite
    std::string global_usr = ctx.view.GetMetaValue("gd_class::" + t);
    if (!global_usr.empty()) {
        return {GdType::Kind::PROJECT_CLASS, global_usr, false};
    }
    // Check Godot built-in / engine type
    if (IsBuiltinOrEngineTypeName(t)) {
        return {GdType::Kind::ENGINE_OR_BUILTIN, t, false};
    }
    return {GdType::Kind::UNKNOWN_OR_UNRESOLVED, t, false};
}

// Walks EXTENDS chain of a project class in SQLite. Returns ordered list of ancestor project class USRs
// (starting with start_class_usr) and sets out_reaches_engine_class if base ends in an engine class.
std::vector<std::string> CollectGdClassAncestors(
    const std::string& start_class_usr,
    const GdFileContext& ctx,
    bool& out_reaches_engine_class) {
    std::vector<std::string> chain;
    std::unordered_set<std::string> visited;
    out_reaches_engine_class = false;

    std::queue<std::string> q;
    q.push(start_class_usr);
    visited.insert(start_class_usr);

    while (!q.empty()) {
        std::string cur = q.front();
        q.pop();
        chain.push_back(cur);

        auto rels = ctx.view.FindRelationsBySub(cur);
        for (const auto& r : rels) {
            if (r.relation_kind != RelationKind::EXTENDS) continue;
            std::string sup = r.super_usr_key;
            if (sup.rfind("gd_name::", 0) == 0) {
                std::string nm = sup.substr(9);
                std::string resolved = ctx.view.GetMetaValue("gd_class::" + nm);
                if (!resolved.empty()) {
                    sup = resolved;
                } else {
                    if (GdEngineClasses().count(nm) > 0) {
                        out_reaches_engine_class = true;
                    }
                    continue;
                }
            } else if (sup.rfind("gd_engine::", 0) == 0) {
                out_reaches_engine_class = true;
                continue;
            }
            if (sup.rfind("gd::", 0) == 0 && visited.find(sup) == visited.end()) {
                visited.insert(sup);
                q.push(sup);
            }
        }
    }
    return chain;
}

bool FindMemberInClassHierarchy(
    const std::string& class_usr,
    const std::string& member_name,
    const GdFileContext& ctx,
    SymbolRecord& out_sym,
    bool& out_reaches_engine) {
    auto ancestors = CollectGdClassAncestors(class_usr, ctx, out_reaches_engine);
    for (const auto& anc : ancestors) {
        std::string target_usr = anc + "#" + member_name;
        auto syms = ctx.view.FindSymbolsByUsr(target_usr);
        if (!syms.empty()) {
            out_sym = syms.front();
            return true;
        }
        // Check inner class as member
        std::string inner_usr = ctx.view.GetMetaValue("gd_inner::" + anc + "::" + member_name);
        if (!inner_usr.empty()) {
            auto isyms = ctx.view.FindSymbolsByUsr(inner_usr);
            if (!isyms.empty()) {
                out_sym = isyms.front();
                return true;
            }
        }
    }
    return false;
}

// Forward declaration
GdType EvaluateGdExpressionType(
    TSNode expr,
    const std::string& cur_class_usr,
    const std::vector<LocalVarInfo>& locals,
    const GdFileContext& ctx);

GdType ResolveStoredMemberType(const SymbolRecord& sym, const std::string& owner_class_usr, const GdFileContext& ctx) {
    std::string raw_t = ctx.view.GetMetaValue("type::" + sym.usr_key);
    if (raw_t.empty() || raw_t == "DYNAMIC_VARIANT") {
        return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
    }
    if (raw_t.rfind("gd_preload::", 0) == 0) {
        return {GdType::Kind::PROJECT_CLASS, raw_t.substr(12), true};
    }
    return ResolveGdTypeName(raw_t, owner_class_usr, ctx);
}

GdType ResolveStoredReturnType(const SymbolRecord& sym, const std::string& owner_class_usr, const GdFileContext& ctx) {
    std::string ret_t = ctx.view.GetMetaValue("ret::" + sym.usr_key);
    if (ret_t.empty()) {
        return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
    }
    return ResolveGdTypeName(ret_t, owner_class_usr, ctx);
}

GdType ResolveUnqualifiedIdentifierType(
    const std::string& name,
    const std::string& cur_class_usr,
    const std::vector<LocalVarInfo>& locals,
    const GdFileContext& ctx) {
    if (name == "self") {
        return {GdType::Kind::PROJECT_CLASS, cur_class_usr, false};
    }
    if (name == "super") {
        bool eng = false;
        auto ancs = CollectGdClassAncestors(cur_class_usr, ctx, eng);
        if (ancs.size() > 1) {
            return {GdType::Kind::PROJECT_CLASS, ancs[1], false};
        }
        if (eng) return {GdType::Kind::ENGINE_OR_BUILTIN, "Node", false};
        return {GdType::Kind::UNKNOWN_OR_UNRESOLVED, "super", false};
    }
    // 1. Local vars / parameters (innermost/latest declaration wins)
    for (auto it = locals.rbegin(); it != locals.rend(); ++it) {
        if (it->name == name) {
            return it->type;
        }
    }
    // 2. Local preload constant
    auto pre_it = ctx.local_preloads.find(name);
    if (pre_it != ctx.local_preloads.end()) {
        return {GdType::Kind::PROJECT_CLASS, pre_it->second, true};
    }
    // 3. Current class + ancestor members
    SymbolRecord mem;
    bool eng = false;
    if (FindMemberInClassHierarchy(cur_class_usr, name, ctx, mem, eng)) {
        if (mem.kind == SymbolKind::CLASS) {
            return {GdType::Kind::PROJECT_CLASS, mem.usr_key, true};
        }
        return ResolveStoredMemberType(mem, cur_class_usr, ctx);
    }
    // 4. Global [autoload] singleton
    std::string autoload_usr = ctx.view.GetMetaValue("gd_autoload::" + name);
    if (!autoload_usr.empty()) {
        return {GdType::Kind::PROJECT_CLASS, autoload_usr, false};
    }
    // 5. Global class_name
    std::string global_usr = ctx.view.GetMetaValue("gd_class::" + name);
    if (!global_usr.empty()) {
        return {GdType::Kind::PROJECT_CLASS, global_usr, true};
    }
    // 6. Godot built-in / engine class or global
    if (IsBuiltinOrEngineTypeName(name)) {
        return {GdType::Kind::ENGINE_OR_BUILTIN, name, true};
    }
    return {GdType::Kind::UNKNOWN_OR_UNRESOLVED, name, false};
}

GdType EvaluateGdExpressionType(
    TSNode expr,
    const std::string& cur_class_usr,
    const std::vector<LocalVarInfo>& locals,
    const GdFileContext& ctx) {
    if (ts_node_is_null(expr)) return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
    const char* t = ts_node_type(expr);
    if (!t) return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};

    if (std::strcmp(t, "parenthesized_expression") == 0) {
        if (ts_node_named_child_count(expr) > 0) {
            return EvaluateGdExpressionType(ts_node_named_child(expr, 0), cur_class_usr, locals, ctx);
        }
    }
    if (std::strcmp(t, "integer") == 0) return {GdType::Kind::ENGINE_OR_BUILTIN, "int", false};
    if (std::strcmp(t, "float") == 0) return {GdType::Kind::ENGINE_OR_BUILTIN, "float", false};
    if (std::strcmp(t, "string") == 0 || std::strcmp(t, "string_name") == 0) {
        return {GdType::Kind::ENGINE_OR_BUILTIN, "String", false};
    }
    if (std::strcmp(t, "true") == 0 || std::strcmp(t, "false") == 0) {
        return {GdType::Kind::ENGINE_OR_BUILTIN, "bool", false};
    }
    if (std::strcmp(t, "array") == 0) return {GdType::Kind::ENGINE_OR_BUILTIN, "Array", false};
    if (std::strcmp(t, "dictionary") == 0) return {GdType::Kind::ENGINE_OR_BUILTIN, "Dictionary", false};

    if (std::strcmp(t, "identifier") == 0) {
        return ResolveUnqualifiedIdentifierType(NodeText(expr, ctx.src), cur_class_usr, locals, ctx);
    }

    if (std::strcmp(t, "call") == 0) {
        std::string preload_rel = TryExtractPreloadRelPath(expr, ctx.src);
        if (!preload_rel.empty()) {
            return {GdType::Kind::PROJECT_CLASS, "gd::res://" + preload_rel, true};
        }
        if (ts_node_child_count(expr) > 0) {
            TSNode fn = ts_node_child(expr, 0);
            if (IsNodeType(fn, "identifier")) {
                std::string fn_name = NodeText(fn, ctx.src);
                SymbolRecord sym;
                bool eng = false;
                if (FindMemberInClassHierarchy(cur_class_usr, fn_name, ctx, sym, eng)) {
                    return ResolveStoredReturnType(sym, cur_class_usr, ctx);
                }
                if (GdBuiltinFunctions().count(fn_name) > 0) {
                    return {GdType::Kind::ENGINE_OR_BUILTIN, fn_name, false};
                }
            }
        }
        return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
    }

    if (std::strcmp(t, "attribute") == 0) {
        uint32_t ncnt = ts_node_named_child_count(expr);
        if (ncnt == 0) return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
        GdType cur_type = EvaluateGdExpressionType(ts_node_named_child(expr, 0), cur_class_usr, locals, ctx);
        for (uint32_t i = 1; i < ncnt; ++i) {
            TSNode seg = ts_node_named_child(expr, i);
            if (cur_type.kind == GdType::Kind::DYNAMIC_VARIANT) {
                return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
            }
            if (cur_type.kind == GdType::Kind::ENGINE_OR_BUILTIN) {
                return {GdType::Kind::ENGINE_OR_BUILTIN, cur_type.usr_or_name, false};
            }
            if (cur_type.kind != GdType::Kind::PROJECT_CLASS) {
                return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
            }
            if (IsNodeType(seg, "attribute_call")) {
                TSNode mname_node = ts_node_named_child(seg, 0);
                std::string mname = NodeText(mname_node, ctx.src);
                if (mname == "new") {
                    cur_type.is_class_ref = false;
                    continue;
                }
                SymbolRecord mem;
                bool eng = false;
                if (FindMemberInClassHierarchy(cur_type.usr_or_name, mname, ctx, mem, eng)) {
                    cur_type = ResolveStoredReturnType(mem, cur_type.usr_or_name, ctx);
                } else if (eng) {
                    return {GdType::Kind::ENGINE_OR_BUILTIN, mname, false};
                } else {
                    return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
                }
            } else if (IsNodeType(seg, "identifier")) {
                std::string mname = NodeText(seg, ctx.src);
                SymbolRecord mem;
                bool eng = false;
                if (FindMemberInClassHierarchy(cur_type.usr_or_name, mname, ctx, mem, eng)) {
                    if (mem.kind == SymbolKind::CLASS) {
                        cur_type = {GdType::Kind::PROJECT_CLASS, mem.usr_key, true};
                    } else {
                        cur_type = ResolveStoredMemberType(mem, cur_type.usr_or_name, ctx);
                    }
                } else if (eng) {
                    return {GdType::Kind::ENGINE_OR_BUILTIN, mname, false};
                } else {
                    return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
                }
            } else {
                return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
            }
        }
        return cur_type;
    }

    return {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
}

// Helper to build SemanticLocation from a SymbolRecord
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

SemanticLocation ScriptRootLocation(const std::string& class_usr, ISymbolLookupView& view) {
    auto syms = view.FindSymbolsByUsr(class_usr);
    if (!syms.empty()) {
        return SymToLoc(syms.front());
    }
    SemanticLocation loc;
    if (class_usr.rfind("gd::res://", 0) == 0) {
        std::string rp = class_usr.substr(10);
        size_t sep = rp.find("::");
        if (sep != std::string::npos) rp = rp.substr(0, sep);
        loc.rel_path = rp;
        loc.line = 1;
        loc.start_col = 0;
        loc.end_col = 0;
        loc.kind = SymbolKind::CLASS;
        loc.container_name = FileStem(rp);
        loc.display_label = rp;
    }
    return loc;
}

// Interactive resolution result for a single cursor position (or Phase B ref entry)
enum class GdResolutionOutcome {
    NONE = 0,
    DECL_SELF,          // cursor is on a declaration's own name (target_usr set, or local var)
    RESOLVED_SYMBOL,    // cursor resolved to project target_usr
    RESOLVED_SCRIPT,    // cursor resolved to script class_usr (even if script has no class_name)
    RESOLVED_LOCAL_VAR, // cursor resolved to local var/param in current function
    DYNAMIC_VARIANT,
    EXTERNAL_ENGINE,
    NOT_A_SYMBOL
};

struct GdCursorResult {
    GdResolutionOutcome outcome = GdResolutionOutcome::NONE;
    std::string symbol_name;
    std::string target_usr;
    SymbolKind target_kind = SymbolKind::FUNCTION;
    LocalVarInfo local_target;
};

// Finds the deepest AST node containing byte_pos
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
        std::strcmp(t, "string_name") == 0 ||
        std::strcmp(t, "node_path") == 0 ||
        std::strcmp(t, "escape_sequence") == 0 ||
        std::strcmp(t, "integer") == 0 ||
        std::strcmp(t, "float") == 0 ||
        std::strcmp(t, "true") == 0 ||
        std::strcmp(t, "false") == 0 ||
        std::strcmp(t, "null") == 0) {
        return true;
    }
    if (!ts_node_is_named(node)) return true;
    std::string txt = NodeText(node, src);
    if (GdKeywords().count(txt) > 0) return true;
    return !(std::strcmp(t, "identifier") == 0 || std::strcmp(t, "name") == 0);
}

// Walks GDScript CST to collect Phase B references and/or resolve a cursor node.
class GdBodyAnalyzer {
public:
    GdBodyAnalyzer(
        int64_t file_id,
        const GdFileContext& ctx,
        bool collect_refs,
        uint32_t query_byte = UINT32_MAX)
        : file_id_(file_id), ctx_(ctx), collect_refs_(collect_refs), query_byte_(query_byte) {}

    std::vector<ReferenceRecord> refs;
    GdCursorResult cursor_res;

    void Analyze(TSNode root) {
        WalkNode(root, ctx_.root_class_usr, "", false);
    }

private:
    int64_t file_id_;
    const GdFileContext& ctx_;
    bool collect_refs_;
    uint32_t query_byte_;
    std::vector<LocalVarInfo> locals_;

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

    void ResolveTypeNodeRef(TSNode type_node, const std::string& cur_class_usr, RefKind rk) {
        if (ts_node_is_null(type_node) || IsNodeType(type_node, "inferred_type")) return;
        std::string tname = Trim(NodeText(type_node, ctx_.src));
        GdType gt = ResolveGdTypeName(tname, cur_class_usr, ctx_);
        if (gt.kind == GdType::Kind::PROJECT_CLASS) {
            EmitRef(type_node, gt.usr_or_name, rk);
            if (HitsCursor(type_node)) {
                cursor_res.outcome = GdResolutionOutcome::RESOLVED_SCRIPT;
                cursor_res.symbol_name = tname;
                cursor_res.target_usr = gt.usr_or_name;
                cursor_res.target_kind = SymbolKind::CLASS;
            }
        } else if (gt.kind == GdType::Kind::ENGINE_OR_BUILTIN) {
            if (HitsCursor(type_node)) {
                cursor_res.outcome = GdResolutionOutcome::EXTERNAL_ENGINE;
                cursor_res.symbol_name = tname;
            }
        }
    }

    void WalkExpression(TSNode node, const std::string& cur_class_usr) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "attribute") == 0) {
            uint32_t ncnt = ts_node_named_child_count(node);
            if (ncnt == 0) return;
            TSNode base = ts_node_named_child(node, 0);
            WalkExpression(base, cur_class_usr);

            GdType cur_type = EvaluateGdExpressionType(base, cur_class_usr, locals_, ctx_);
            for (uint32_t i = 1; i < ncnt; ++i) {
                TSNode seg = ts_node_named_child(node, i);
                TSNode id_node = seg;
                bool is_call = false;
                if (IsNodeType(seg, "attribute_call")) {
                    is_call = true;
                    id_node = ts_node_named_child(seg, 0);
                    TSNode args = ts_node_child_by_field_name(seg, "arguments", 9);
                    if (!ts_node_is_null(args)) {
                        WalkExpression(args, cur_class_usr);
                    }
                } else if (IsNodeType(seg, "attribute_subscript")) {
                    TSNode args = ts_node_child_by_field_name(seg, "arguments", 9);
                    if (!ts_node_is_null(args)) {
                        WalkExpression(args, cur_class_usr);
                    }
                    cur_type = {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
                    continue;
                }

                std::string mname = NodeText(id_node, ctx_.src);
                bool hit = HitsCursor(id_node);

                if (cur_type.kind == GdType::Kind::DYNAMIC_VARIANT) {
                    if (hit) {
                        cursor_res.outcome = GdResolutionOutcome::DYNAMIC_VARIANT;
                        cursor_res.symbol_name = mname;
                    }
                    cur_type = {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
                    continue;
                }
                if (cur_type.kind == GdType::Kind::ENGINE_OR_BUILTIN) {
                    if (hit) {
                        cursor_res.outcome = GdResolutionOutcome::EXTERNAL_ENGINE;
                        cursor_res.symbol_name = mname;
                    }
                    cur_type = {GdType::Kind::ENGINE_OR_BUILTIN, cur_type.usr_or_name, false};
                    continue;
                }
                if (cur_type.kind != GdType::Kind::PROJECT_CLASS) {
                    if (hit) {
                        cursor_res.outcome = GdResolutionOutcome::DYNAMIC_VARIANT;
                        cursor_res.symbol_name = mname;
                    }
                    cur_type = {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
                    continue;
                }

                if (is_call && mname == "new") {
                    SymbolRecord init_sym;
                    bool eng = false;
                    if (FindMemberInClassHierarchy(cur_type.usr_or_name, "_init", ctx_, init_sym, eng)) {
                        EmitRef(id_node, init_sym.usr_key, RefKind::CALL_INVOCATION);
                        if (hit) {
                            cursor_res.outcome = GdResolutionOutcome::RESOLVED_SYMBOL;
                            cursor_res.symbol_name = "new";
                            cursor_res.target_usr = init_sym.usr_key;
                            cursor_res.target_kind = init_sym.kind;
                        }
                    } else {
                        EmitRef(id_node, cur_type.usr_or_name, RefKind::CALL_INVOCATION);
                        if (hit) {
                            cursor_res.outcome = GdResolutionOutcome::RESOLVED_SCRIPT;
                            cursor_res.symbol_name = "new";
                            cursor_res.target_usr = cur_type.usr_or_name;
                            cursor_res.target_kind = SymbolKind::CLASS;
                        }
                    }
                    cur_type.is_class_ref = false;
                    continue;
                }

                SymbolRecord mem;
                bool eng = false;
                if (FindMemberInClassHierarchy(cur_type.usr_or_name, mname, ctx_, mem, eng)) {
                    EmitRef(id_node, mem.usr_key, is_call ? RefKind::CALL_INVOCATION : RefKind::READ_OR_TYPE_REF);
                    if (hit) {
                        cursor_res.outcome = GdResolutionOutcome::RESOLVED_SYMBOL;
                        cursor_res.symbol_name = mname;
                        cursor_res.target_usr = mem.usr_key;
                        cursor_res.target_kind = mem.kind;
                    }
                    if (is_call) {
                        cur_type = ResolveStoredReturnType(mem, cur_type.usr_or_name, ctx_);
                    } else if (mem.kind == SymbolKind::CLASS) {
                        cur_type = {GdType::Kind::PROJECT_CLASS, mem.usr_key, true};
                    } else {
                        cur_type = ResolveStoredMemberType(mem, cur_type.usr_or_name, ctx_);
                    }
                } else if (eng || GdBuiltinFunctions().count(mname) > 0) {
                    if (hit) {
                        cursor_res.outcome = GdResolutionOutcome::EXTERNAL_ENGINE;
                        cursor_res.symbol_name = mname;
                    }
                    cur_type = {GdType::Kind::ENGINE_OR_BUILTIN, mname, false};
                } else {
                    if (hit) {
                        cursor_res.outcome = GdResolutionOutcome::EXTERNAL_ENGINE;
                        cursor_res.symbol_name = mname;
                    }
                    cur_type = {GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
                }
            }
            return;
        }

        if (std::strcmp(t, "call") == 0) {
            uint32_t cnt = ts_node_child_count(node);
            if (cnt > 0) {
                TSNode fn = ts_node_child(node, 0);
                if (IsNodeType(fn, "identifier")) {
                    std::string fn_name = NodeText(fn, ctx_.src);
                    bool hit = HitsCursor(fn);
                    SymbolRecord sym;
                    bool eng = false;
                    if (FindMemberInClassHierarchy(cur_class_usr, fn_name, ctx_, sym, eng)) {
                        EmitRef(fn, sym.usr_key, RefKind::CALL_INVOCATION);
                        if (hit) {
                            cursor_res.outcome = GdResolutionOutcome::RESOLVED_SYMBOL;
                            cursor_res.symbol_name = fn_name;
                            cursor_res.target_usr = sym.usr_key;
                            cursor_res.target_kind = sym.kind;
                        }
                    } else if (GdBuiltinFunctions().count(fn_name) > 0 || eng) {
                        if (hit) {
                            cursor_res.outcome = GdResolutionOutcome::EXTERNAL_ENGINE;
                            cursor_res.symbol_name = fn_name;
                        }
                    } else {
                        // Could be calling a local Callable variable
                        for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
                            if (it->name == fn_name) {
                                if (hit) {
                                    cursor_res.outcome = GdResolutionOutcome::RESOLVED_LOCAL_VAR;
                                    cursor_res.symbol_name = fn_name;
                                    cursor_res.local_target = *it;
                                }
                                break;
                            }
                        }
                    }
                } else {
                    WalkExpression(fn, cur_class_usr);
                }
            }
            TSNode args = ts_node_child_by_field_name(node, "arguments", 9);
            if (!ts_node_is_null(args)) {
                WalkExpression(args, cur_class_usr);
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
                        cursor_res.outcome = GdResolutionOutcome::RESOLVED_LOCAL_VAR;
                        cursor_res.symbol_name = name;
                        cursor_res.local_target = *it;
                    }
                    return;
                }
            }
            // 2. Local preload alias (Helper)
            auto pre_it = ctx_.local_preloads.find(name);
            if (pre_it != ctx_.local_preloads.end()) {
                EmitRef(node, pre_it->second, RefKind::READ_OR_TYPE_REF);
                if (hit) {
                    cursor_res.outcome = GdResolutionOutcome::RESOLVED_SCRIPT;
                    cursor_res.symbol_name = name;
                    cursor_res.target_usr = pre_it->second;
                    cursor_res.target_kind = SymbolKind::CLASS;
                }
                return;
            }
            // 3. Member in current class hierarchy
            SymbolRecord mem;
            bool eng = false;
            if (FindMemberInClassHierarchy(cur_class_usr, name, ctx_, mem, eng)) {
                EmitRef(node, mem.usr_key, RefKind::READ_OR_TYPE_REF);
                if (hit) {
                    cursor_res.outcome = GdResolutionOutcome::RESOLVED_SYMBOL;
                    cursor_res.symbol_name = name;
                    cursor_res.target_usr = mem.usr_key;
                    cursor_res.target_kind = mem.kind;
                }
                return;
            }
            // 4. Global [autoload]
            std::string autoload_usr = ctx_.view.GetMetaValue("gd_autoload::" + name);
            if (!autoload_usr.empty()) {
                EmitRef(node, autoload_usr, RefKind::READ_OR_TYPE_REF);
                if (hit) {
                    cursor_res.outcome = GdResolutionOutcome::RESOLVED_SCRIPT;
                    cursor_res.symbol_name = name;
                    cursor_res.target_usr = autoload_usr;
                    cursor_res.target_kind = SymbolKind::CLASS;
                }
                return;
            }
            // 5. Global class_name
            std::string global_usr = ctx_.view.GetMetaValue("gd_class::" + name);
            if (!global_usr.empty()) {
                EmitRef(node, global_usr, RefKind::READ_OR_TYPE_REF);
                if (hit) {
                    cursor_res.outcome = GdResolutionOutcome::RESOLVED_SCRIPT;
                    cursor_res.symbol_name = name;
                    cursor_res.target_usr = global_usr;
                    cursor_res.target_kind = SymbolKind::CLASS;
                }
                return;
            }
            if (hit) {
                if (IsBuiltinOrEngineTypeName(name) || GdBuiltinFunctions().count(name) > 0 || eng) {
                    cursor_res.outcome = GdResolutionOutcome::EXTERNAL_ENGINE;
                    cursor_res.symbol_name = name;
                } else {
                    cursor_res.outcome = GdResolutionOutcome::EXTERNAL_ENGINE;
                    cursor_res.symbol_name = name;
                }
            }
            return;
        }

        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkExpression(ts_node_child(node, i), cur_class_usr);
        }
    }

    void WalkNode(TSNode node, const std::string& cur_class_usr, const std::string& cur_func, bool inside_func) {
        if (ts_node_is_null(node)) return;
        const char* t = ts_node_type(node);
        if (!t) return;

        if (std::strcmp(t, "class_name_statement") == 0) {
            TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
            if (HitsCursor(name_n)) {
                cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                cursor_res.symbol_name = NodeText(name_n, ctx_.src);
                cursor_res.target_usr = cur_class_usr;
                cursor_res.target_kind = SymbolKind::CLASS;
            }
            TSNode ext_n = ts_node_child_by_field_name(node, "extends", 7);
            if (!ts_node_is_null(ext_n)) {
                WalkNode(ext_n, cur_class_usr, cur_func, inside_func);
            }
            return;
        }

        if (std::strcmp(t, "extends_statement") == 0) {
            uint32_t cnt = ts_node_named_child_count(node);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_named_child(node, i);
                if (IsNodeType(ch, "type")) {
                    ResolveTypeNodeRef(ch, cur_class_usr, RefKind::INHERIT_REF);
                } else if (IsNodeType(ch, "string")) {
                    std::string rel = StripResPrefix(NodeText(ch, ctx_.src));
                    if (!rel.empty()) {
                        EmitRef(ch, "gd::res://" + rel, RefKind::INHERIT_REF);
                    }
                }
            }
            return;
        }

        if (std::strcmp(t, "class_definition") == 0) {
            TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
            std::string cname = NodeText(name_n, ctx_.src);
            std::string inner_usr = cur_class_usr + "::" + cname;
            if (HitsCursor(name_n)) {
                cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                cursor_res.symbol_name = cname;
                cursor_res.target_usr = inner_usr;
                cursor_res.target_kind = SymbolKind::CLASS;
            }
            TSNode ext_n = ts_node_child_by_field_name(node, "extends", 7);
            if (!ts_node_is_null(ext_n)) {
                WalkNode(ext_n, inner_usr, "", false);
            }
            TSNode body_n = ts_node_child_by_field_name(node, "body", 4);
            if (!ts_node_is_null(body_n)) {
                WalkNode(body_n, inner_usr, "", false);
            }
            return;
        }

        if (std::strcmp(t, "function_definition") == 0 || std::strcmp(t, "constructor_definition") == 0) {
            TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
            std::string fname = IsNodeType(node, "constructor_definition") ? "_init" : NodeText(name_n, ctx_.src);
            std::string fn_usr = cur_class_usr + "#" + fname;
            if (!ts_node_is_null(name_n) && HitsCursor(name_n)) {
                cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                cursor_res.symbol_name = fname;
                cursor_res.target_usr = fn_usr;
                cursor_res.target_kind = (fname == "_init") ? SymbolKind::CONSTRUCTOR : SymbolKind::METHOD;
            }

            size_t saved_locals = locals_.size();
            TSNode params = ts_node_child_by_field_name(node, "parameters", 10);
            if (!ts_node_is_null(params)) {
                uint32_t pcnt = ts_node_named_child_count(params);
                for (uint32_t i = 0; i < pcnt; ++i) {
                    TSNode p = ts_node_named_child(params, i);
                    TSNode pid{};
                    GdType ptype{GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
                    if (IsNodeType(p, "identifier")) {
                        pid = p;
                    } else if (IsNodeType(p, "default_parameter")) {
                        pid = ts_node_named_child(p, 0);
                        TSNode pval = ts_node_child_by_field_name(p, "value", 5);
                        if (!ts_node_is_null(pval)) WalkExpression(pval, cur_class_usr);
                    } else if (IsNodeType(p, "typed_parameter") || IsNodeType(p, "typed_default_parameter")) {
                        pid = ts_node_named_child(p, 0);
                        TSNode pt = ts_node_child_by_field_name(p, "type", 4);
                        if (!ts_node_is_null(pt)) {
                            ResolveTypeNodeRef(pt, cur_class_usr, RefKind::READ_OR_TYPE_REF);
                            std::string pt_str = ExtractTypeText(pt, ctx_.src);
                            if (pt_str != ":=") {
                                ptype = ResolveGdTypeName(pt_str, cur_class_usr, ctx_);
                            } else {
                                TSNode pval = ts_node_child_by_field_name(p, "value", 5);
                                ptype = EvaluateGdExpressionType(pval, cur_class_usr, locals_, ctx_);
                            }
                        }
                        TSNode pval = ts_node_child_by_field_name(p, "value", 5);
                        if (!ts_node_is_null(pval)) WalkExpression(pval, cur_class_usr);
                    }
                    if (!ts_node_is_null(pid)) {
                        LocalVarInfo lvi;
                        lvi.name = NodeText(pid, ctx_.src);
                        lvi.type = ptype;
                        lvi.decl_start_byte = ts_node_start_byte(pid);
                        uint32_t el = 1;
                        FillNodeCoords(pid, ctx_.src, ctx_.lit, lvi.decl_line, lvi.decl_start_col, el, lvi.decl_end_col);
                        lvi.is_param = true;
                        if (HitsCursor(pid)) {
                            cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                            cursor_res.symbol_name = lvi.name;
                            cursor_res.local_target = lvi;
                        }
                        locals_.push_back(std::move(lvi));
                    }
                }
            }

            TSNode ret_n = ts_node_child_by_field_name(node, "return_type", 11);
            if (!ts_node_is_null(ret_n)) {
                ResolveTypeNodeRef(ret_n, cur_class_usr, RefKind::READ_OR_TYPE_REF);
            }

            TSNode body_n = ts_node_child_by_field_name(node, "body", 4);
            if (!ts_node_is_null(body_n)) {
                WalkNode(body_n, cur_class_usr, fn_usr, true);
            }
            locals_.resize(saved_locals);
            return;
        }

        if (std::strcmp(t, "variable_statement") == 0 ||
            std::strcmp(t, "export_variable_statement") == 0 ||
            std::strcmp(t, "onready_variable_statement") == 0) {
            TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
            std::string vname = NodeText(name_n, ctx_.src);
            TSNode type_n = ts_node_child_by_field_name(node, "type", 4);
            TSNode val_n = ts_node_child_by_field_name(node, "value", 5);

            if (!ts_node_is_null(type_n)) {
                ResolveTypeNodeRef(type_n, cur_class_usr, RefKind::READ_OR_TYPE_REF);
            }
            if (!ts_node_is_null(val_n)) {
                WalkExpression(val_n, cur_class_usr);
            }

            if (inside_func) {
                GdType vtype{GdType::Kind::DYNAMIC_VARIANT, "Variant", false};
                if (!ts_node_is_null(type_n)) {
                    std::string tstr = ExtractTypeText(type_n, ctx_.src);
                    if (tstr == ":=") {
                        vtype = EvaluateGdExpressionType(val_n, cur_class_usr, locals_, ctx_);
                    } else {
                        vtype = ResolveGdTypeName(tstr, cur_class_usr, ctx_);
                    }
                }
                LocalVarInfo lvi;
                lvi.name = vname;
                lvi.type = vtype;
                lvi.decl_start_byte = ts_node_start_byte(name_n);
                uint32_t el = 1;
                FillNodeCoords(name_n, ctx_.src, ctx_.lit, lvi.decl_line, lvi.decl_start_col, el, lvi.decl_end_col);
                if (HitsCursor(name_n)) {
                    cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = vname;
                    cursor_res.local_target = lvi;
                }
                locals_.push_back(std::move(lvi));
            } else if (HitsCursor(name_n)) {
                cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                cursor_res.symbol_name = vname;
                cursor_res.target_usr = cur_class_usr + "#" + vname;
                cursor_res.target_kind = SymbolKind::FIELD;
            }
            return;
        }

        if (std::strcmp(t, "const_statement") == 0) {
            TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
            std::string cname = NodeText(name_n, ctx_.src);
            TSNode type_n = ts_node_child_by_field_name(node, "type", 4);
            TSNode val_n = ts_node_child_by_field_name(node, "value", 5);
            if (!ts_node_is_null(type_n)) {
                ResolveTypeNodeRef(type_n, cur_class_usr, RefKind::READ_OR_TYPE_REF);
            }
            if (!ts_node_is_null(val_n)) {
                WalkExpression(val_n, cur_class_usr);
            }
            if (HitsCursor(name_n)) {
                std::string preload_rel = TryExtractPreloadRelPath(val_n, ctx_.src);
                if (!preload_rel.empty()) {
                    cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = cname;
                    cursor_res.target_usr = cur_class_usr + "#" + cname;
                    cursor_res.target_kind = SymbolKind::CONSTANT;
                } else if (!inside_func) {
                    cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                    cursor_res.symbol_name = cname;
                    cursor_res.target_usr = cur_class_usr + "#" + cname;
                    cursor_res.target_kind = SymbolKind::CONSTANT;
                }
            }
            return;
        }

        if (std::strcmp(t, "signal_statement") == 0) {
            TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
            if (HitsCursor(name_n)) {
                cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                cursor_res.symbol_name = NodeText(name_n, ctx_.src);
                cursor_res.target_usr = cur_class_usr + "#" + cursor_res.symbol_name;
                cursor_res.target_kind = SymbolKind::SIGNAL;
            }
            return;
        }

        if (std::strcmp(t, "enum_definition") == 0) {
            TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
            std::string ename = NodeText(name_n, ctx_.src);
            if (!ts_node_is_null(name_n) && HitsCursor(name_n)) {
                cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                cursor_res.symbol_name = ename;
                cursor_res.target_usr = cur_class_usr + "#" + ename;
                cursor_res.target_kind = SymbolKind::ENUM;
            }
            TSNode body_n = ts_node_child_by_field_name(node, "body", 4);
            if (!ts_node_is_null(body_n)) {
                uint32_t cnt = ts_node_named_child_count(body_n);
                for (uint32_t i = 0; i < cnt; ++i) {
                    TSNode e = ts_node_named_child(body_n, i);
                    if (IsNodeType(e, "enumerator")) {
                        TSNode left = ts_node_child_by_field_name(e, "left", 4);
                        if (!ts_node_is_null(left) && HitsCursor(left)) {
                            std::string mname = NodeText(left, ctx_.src);
                            cursor_res.outcome = GdResolutionOutcome::DECL_SELF;
                            cursor_res.symbol_name = mname;
                            cursor_res.target_usr = ename.empty()
                                                        ? (cur_class_usr + "#" + mname)
                                                        : (cur_class_usr + "#" + ename + "." + mname);
                            cursor_res.target_kind = SymbolKind::ENUM_MEMBER;
                        }
                    }
                }
            }
            return;
        }

        if (std::strcmp(t, "attribute") == 0 ||
            std::strcmp(t, "call") == 0 ||
            std::strcmp(t, "identifier") == 0) {
            WalkExpression(node, cur_class_usr);
            return;
        }

        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            WalkNode(ts_node_child(node, i), cur_class_usr, cur_func, inside_func);
        }
    }
};

void PopulateLocalPreloadsAndInners(TSNode root, GdFileContext& ctx) {
    uint32_t cnt = ts_node_child_count(root);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(root, i);
        if (IsNodeType(ch, "const_statement")) {
            TSNode name_n = ts_node_child_by_field_name(ch, "name", 4);
            TSNode val_n = ts_node_child_by_field_name(ch, "value", 5);
            std::string pre = TryExtractPreloadRelPath(val_n, ctx.src);
            if (!pre.empty() && !ts_node_is_null(name_n)) {
                ctx.local_preloads[NodeText(name_n, ctx.src)] = "gd::res://" + pre;
            }
        } else if (IsNodeType(ch, "class_definition")) {
            TSNode name_n = ts_node_child_by_field_name(ch, "name", 4);
            std::string cname = NodeText(name_n, ctx.src);
            if (!cname.empty()) {
                ctx.inner_classes[cname] = ctx.root_class_usr + "::" + cname;
            }
        }
    }
}

GdCursorResult AnalyzeCursorInGdscript(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    GdCursorResult res;
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    uint32_t byte_pos = lit.CharColToByteOffset(utf8_content, line_1based, char_col_0based);
    if (byte_pos == UINT32_MAX || byte_pos >= utf8_content.size()) {
        res.outcome = GdResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_gdscript())) {
        res.outcome = GdResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) {
        res.outcome = GdResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    TSNode root = ts_tree_root_node(tree.t);
    TSNode leaf = FindNodeAtByte(root, byte_pos);
    if (IsNonSymbolTokenNode(leaf, utf8_content)) {
        res.outcome = GdResolutionOutcome::NOT_A_SYMBOL;
        return res;
    }

    GdFileContext ctx{rel_path, utf8_content, std::move(lit), view, "gd::res://" + rel_path, {}, {}};
    PopulateLocalPreloadsAndInners(root, ctx);

    GdBodyAnalyzer analyzer(0, ctx, false, byte_pos);
    analyzer.Analyze(root);
    if (analyzer.cursor_res.outcome == GdResolutionOutcome::NONE) {
        analyzer.cursor_res.outcome = GdResolutionOutcome::NOT_A_SYMBOL;
    }
    return analyzer.cursor_res;
}

} // namespace

std::vector<GdscriptAutoloadEntry> GdscriptSemanticAdapter::ParseProjectGodotAutoloads(
    const std::string& content) {
    std::vector<GdscriptAutoloadEntry> out;
    bool in_autoload = false;
    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        if (nl == std::string::npos) nl = content.size();
        std::string line = Trim(content.substr(pos, nl - pos));
        pos = (nl < content.size()) ? (nl + 1) : content.size();

        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            in_autoload = (line == "[autoload]");
            continue;
        }
        if (!in_autoload) continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string name = Trim(line.substr(0, eq));
        std::string val = UnquoteStringLiteral(Trim(line.substr(eq + 1)));
        if (!val.empty() && val.front() == '*') {
            val.erase(0, 1);
        }
        std::string rel = StripResPrefix(val);
        if (!name.empty() && rel.size() >= 3 && rel.compare(rel.size() - 3, 3, ".gd") == 0) {
            out.push_back(GdscriptAutoloadEntry{name, rel});
        }
    }
    return out;
}

bool GdscriptSemanticAdapter::ExtractFileDeclarations(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    FileIndexBatch& out_batch,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_gdscript())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    out_batch.has_parse_error = ts_node_has_error(root);

    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    const std::string root_usr = "gd::res://" + rel_path;
    std::string root_container = FileStem(rel_path);

    // Pre-scan class_name and local preload constants
    std::unordered_map<std::string, std::string> local_preloads;
    {
        uint32_t cnt = ts_node_child_count(root);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(root, i);
            if (IsNodeType(ch, "class_name_statement")) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                std::string cname = NodeText(nn, utf8_content);
                if (!cname.empty()) root_container = cname;
            } else if (IsNodeType(ch, "const_statement")) {
                TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                TSNode vn = ts_node_child_by_field_name(ch, "value", 5);
                std::string pre = TryExtractPreloadRelPath(vn, utf8_content);
                if (!pre.empty() && !ts_node_is_null(nn)) {
                    local_preloads[NodeText(nn, utf8_content)] = "gd::res://" + pre;
                    out_batch.file_deps.push_back(pre);
                }
            }
        }
    }

    auto add_symbol = [&](const std::string& usr, const std::string& name, SymbolKind kind,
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

    auto add_extends = [&](const std::string& sub_usr, TSNode ext_node) {
        if (ts_node_is_null(ext_node)) return;
        uint32_t cnt = ts_node_named_child_count(ext_node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_named_child(ext_node, i);
            if (IsNodeType(ch, "string")) {
                std::string dep = StripResPrefix(NodeText(ch, utf8_content));
                if (!dep.empty()) {
                    out_batch.type_relations.push_back(
                        TypeRelationRecord{0, sub_usr, "gd::res://" + dep, RelationKind::EXTENDS, file_id});
                    out_batch.file_deps.push_back(dep);
                }
            } else if (IsNodeType(ch, "type")) {
                std::string bname = Trim(NodeText(ch, utf8_content));
                if (!bname.empty()) {
                    auto pre_it = local_preloads.find(bname);
                    if (pre_it != local_preloads.end()) {
                        out_batch.type_relations.push_back(
                            TypeRelationRecord{0, sub_usr, pre_it->second, RelationKind::EXTENDS, file_id});
                    } else if (GdEngineClasses().count(bname) > 0) {
                        out_batch.type_relations.push_back(
                            TypeRelationRecord{0, sub_usr, "gd_engine::" + bname, RelationKind::EXTENDS, file_id});
                    } else {
                        out_batch.type_relations.push_back(
                            TypeRelationRecord{0, sub_usr, "gd_name::" + bname, RelationKind::EXTENDS, file_id});
                    }
                }
            }
        }
    };

    auto infer_var_type_meta = [&](TSNode type_n, TSNode val_n) -> std::string {
        if (ts_node_is_null(type_n)) {
            return "DYNAMIC_VARIANT";
        }
        std::string tstr = ExtractTypeText(type_n, utf8_content);
        if (tstr != ":=") {
            return tstr;
        }
        if (ts_node_is_null(val_n)) return "DYNAMIC_VARIANT";
        const char* vt = ts_node_type(val_n);
        if (!vt) return "DYNAMIC_VARIANT";
        if (std::strcmp(vt, "integer") == 0) return "int";
        if (std::strcmp(vt, "float") == 0) return "float";
        if (std::strcmp(vt, "string") == 0 || std::strcmp(vt, "string_name") == 0) return "String";
        if (std::strcmp(vt, "true") == 0 || std::strcmp(vt, "false") == 0) return "bool";
        if (std::strcmp(vt, "array") == 0) return "Array";
        if (std::strcmp(vt, "dictionary") == 0) return "Dictionary";
        if (std::strcmp(vt, "call") == 0) {
            std::string pre = TryExtractPreloadRelPath(val_n, utf8_content);
            if (!pre.empty()) return "gd_preload::gd::res://" + pre;
        }
        if (std::strcmp(vt, "attribute") == 0 && ts_node_named_child_count(val_n) == 2) {
            TSNode base = ts_node_named_child(val_n, 0);
            TSNode seg = ts_node_named_child(val_n, 1);
            if (IsNodeType(base, "identifier") && IsNodeType(seg, "attribute_call")) {
                TSNode m = ts_node_named_child(seg, 0);
                if (NodeText(m, utf8_content) == "new") {
                    std::string cls = NodeText(base, utf8_content);
                    auto pit = local_preloads.find(cls);
                    if (pit != local_preloads.end()) {
                        return "gd_preload::" + pit->second;
                    }
                    return cls;
                }
            }
        }
        return "DYNAMIC_VARIANT";
    };

    std::function<void(TSNode, const std::string&, const std::string&)> extract_class_body =
        [&](TSNode body_parent, const std::string& class_usr, const std::string& container) {
            uint32_t cnt = ts_node_child_count(body_parent);
            for (uint32_t i = 0; i < cnt; ++i) {
                if (cancel_token.load(std::memory_order_relaxed)) return;
                TSNode ch = ts_node_child(body_parent, i);
                const char* ct = ts_node_type(ch);
                if (!ct) continue;

                if (std::strcmp(ct, "class_name_statement") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string cname = NodeText(nn, utf8_content);
                    if (!cname.empty()) {
                        add_symbol(class_usr, cname, SymbolKind::CLASS, "", "class_name " + cname, nn);
                        out_batch.meta_entries.emplace_back("gd_class::" + cname, class_usr);
                    }
                    TSNode ext_n = ts_node_child_by_field_name(ch, "extends", 7);
                    add_extends(class_usr, ext_n);
                } else if (std::strcmp(ct, "extends_statement") == 0) {
                    add_extends(class_usr, ch);
                } else if (std::strcmp(ct, "class_definition") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string cname = NodeText(nn, utf8_content);
                    std::string inner_usr = class_usr + "::" + cname;
                    add_symbol(inner_usr, cname, SymbolKind::CLASS, container, "class " + cname, nn);
                    out_batch.meta_entries.emplace_back("gd_inner::" + class_usr + "::" + cname, inner_usr);
                    TSNode ext_n = ts_node_child_by_field_name(ch, "extends", 7);
                    add_extends(inner_usr, ext_n);
                    TSNode sub_body = ts_node_child_by_field_name(ch, "body", 4);
                    if (!ts_node_is_null(sub_body)) {
                        extract_class_body(sub_body, inner_usr, cname);
                    }
                } else if (std::strcmp(ct, "function_definition") == 0 ||
                           std::strcmp(ct, "constructor_definition") == 0) {
                    bool is_ctor = (std::strcmp(ct, "constructor_definition") == 0);
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string fname = is_ctor ? "_init" : NodeText(nn, utf8_content);
                    TSNode sig_node = (!ts_node_is_null(nn)) ? nn : ch;
                    std::string usr = class_usr + "#" + fname;
                    std::string sig = BuildFuncSignatureHint(ch, fname, utf8_content);
                    SymbolKind sk = (is_ctor || fname == "_init") ? SymbolKind::CONSTRUCTOR : SymbolKind::METHOD;
                    add_symbol(usr, fname, sk, container, sig, sig_node);

                    TSNode ret_n = ts_node_child_by_field_name(ch, "return_type", 11);
                    if (!ts_node_is_null(ret_n)) {
                        out_batch.meta_entries.emplace_back("ret::" + usr, ExtractTypeText(ret_n, utf8_content));
                    }
                } else if (std::strcmp(ct, "variable_statement") == 0 ||
                           std::strcmp(ct, "export_variable_statement") == 0 ||
                           std::strcmp(ct, "onready_variable_statement") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string vname = NodeText(nn, utf8_content);
                    std::string usr = class_usr + "#" + vname;
                    TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                    TSNode vn = ts_node_child_by_field_name(ch, "value", 5);
                    std::string tmeta = infer_var_type_meta(tn, vn);
                    std::string sig = "var " + vname;
                    if (!ts_node_is_null(tn)) {
                        std::string tt = ExtractTypeText(tn, utf8_content);
                        if (tt != ":=") sig += ": " + tt;
                    }
                    add_symbol(usr, vname, SymbolKind::FIELD, container, sig, nn);
                    out_batch.meta_entries.emplace_back("type::" + usr, tmeta);
                } else if (std::strcmp(ct, "const_statement") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string cname = NodeText(nn, utf8_content);
                    std::string usr = class_usr + "#" + cname;
                    TSNode vn = ts_node_child_by_field_name(ch, "value", 5);
                    std::string pre = TryExtractPreloadRelPath(vn, utf8_content);
                    add_symbol(usr, cname, SymbolKind::CONSTANT, container, "const " + cname, nn);
                    if (!pre.empty()) {
                        out_batch.meta_entries.emplace_back("type::" + usr, "gd_preload::gd::res://" + pre);
                    } else {
                        TSNode tn = ts_node_child_by_field_name(ch, "type", 4);
                        if (!ts_node_is_null(tn)) {
                            out_batch.meta_entries.emplace_back("type::" + usr, ExtractTypeText(tn, utf8_content));
                        }
                    }
                } else if (std::strcmp(ct, "signal_statement") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string sname = NodeText(nn, utf8_content);
                    add_symbol(class_usr + "#" + sname, sname, SymbolKind::SIGNAL, container, "signal " + sname, nn);
                } else if (std::strcmp(ct, "enum_definition") == 0) {
                    TSNode nn = ts_node_child_by_field_name(ch, "name", 4);
                    std::string ename = NodeText(nn, utf8_content);
                    if (!ename.empty()) {
                        add_symbol(class_usr + "#" + ename, ename, SymbolKind::ENUM, container, "enum " + ename, nn);
                    }
                    TSNode ebody = ts_node_child_by_field_name(ch, "body", 4);
                    if (!ts_node_is_null(ebody)) {
                        uint32_t ecnt = ts_node_named_child_count(ebody);
                        for (uint32_t j = 0; j < ecnt; ++j) {
                            TSNode e = ts_node_named_child(ebody, j);
                            if (IsNodeType(e, "enumerator")) {
                                TSNode left = ts_node_child_by_field_name(e, "left", 4);
                                std::string mname = NodeText(left, utf8_content);
                                std::string musr = ename.empty()
                                                       ? (class_usr + "#" + mname)
                                                       : (class_usr + "#" + ename + "." + mname);
                                add_symbol(musr, mname, SymbolKind::ENUM_MEMBER,
                                           ename.empty() ? container : ename, mname, left);
                            }
                        }
                    }
                }
            }
        };

    extract_class_body(root, root_usr, root_container);
    return !cancel_token.load(std::memory_order_relaxed);
}

bool GdscriptSemanticAdapter::ResolveFileReferences(
    int64_t file_id,
    const std::string& rel_path,
    const std::string& utf8_content,
    ISymbolLookupView& project_view,
    std::vector<ReferenceRecord>& out_refs,
    std::vector<TypeRelationRecord>& out_stage_b_relations,
    const std::atomic<bool>& cancel_token) {
    if (cancel_token.load(std::memory_order_relaxed)) return false;

    TsParserGuard parser;
    if (!parser.p || !ts_parser_set_language(parser.p, tree_sitter_gdscript())) {
        return false;
    }
    TsTreeGuard tree(ts_parser_parse_string(
        parser.p, nullptr, utf8_content.data(), static_cast<uint32_t>(utf8_content.size())));
    if (!tree.t) return false;

    TSNode root = ts_tree_root_node(tree.t);
    LineIndexTable lit = LineIndexTable::Build(utf8_content);
    GdFileContext ctx{rel_path, utf8_content, std::move(lit), project_view, "gd::res://" + rel_path, {}, {}};
    PopulateLocalPreloadsAndInners(root, ctx);

    // 1. Resolve Stage B type_relations: canonicalize EXTENDS & emit OVERRIDES_METHOD edges
    auto my_syms = project_view.FindSymbolsInFile(file_id);
    std::unordered_set<std::string> seen_classes;
    for (const auto& s : my_syms) {
        size_t hash_pos = s.usr_key.find('#');
        std::string cls_usr = (hash_pos == std::string::npos) ? s.usr_key : s.usr_key.substr(0, hash_pos);
        if (seen_classes.insert(cls_usr).second) {
            auto raw_rels = project_view.FindRelationsBySub(cls_usr);
            for (const auto& rr : raw_rels) {
                if (rr.file_id != file_id || rr.relation_kind != RelationKind::EXTENDS) continue;
                std::string sup = rr.super_usr_key;
                if (sup.rfind("gd_name::", 0) == 0) {
                    std::string nm = sup.substr(9);
                    std::string resolved = project_view.GetMetaValue("gd_class::" + nm);
                    if (!resolved.empty()) {
                        sup = resolved;
                    } else if (GdEngineClasses().count(nm) > 0) {
                        sup = "gd_engine::" + nm;
                    }
                }
                out_stage_b_relations.push_back(
                    TypeRelationRecord{0, cls_usr, sup, RelationKind::EXTENDS, file_id});
            }
        }
        if (s.kind == SymbolKind::METHOD || s.kind == SymbolKind::FUNCTION) {
            std::string cls_usr2 = (hash_pos == std::string::npos) ? ctx.root_class_usr : s.usr_key.substr(0, hash_pos);
            bool eng = false;
            auto ancs = CollectGdClassAncestors(cls_usr2, ctx, eng);
            for (size_t ai = 1; ai < ancs.size(); ++ai) {
                std::string base_method_usr = ancs[ai] + "#" + s.name;
                auto base_syms = project_view.FindSymbolsByUsr(base_method_usr);
                if (!base_syms.empty()) {
                    out_stage_b_relations.push_back(
                        TypeRelationRecord{0, s.usr_key, base_method_usr, RelationKind::OVERRIDES_METHOD, file_id});
                }
            }
        }
    }

    // 2. Collect semantic references across CST
    GdBodyAnalyzer analyzer(file_id, ctx, true);
    analyzer.Analyze(root);
    out_refs = std::move(analyzer.refs);
    return !cancel_token.load(std::memory_order_relaxed);
}

SemanticNavResponse GdscriptSemanticAdapter::QueryDefinition(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    GdCursorResult cur = AnalyzeCursorInGdscript(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    switch (cur.outcome) {
        case GdResolutionOutcome::NOT_A_SYMBOL:
        case GdResolutionOutcome::NONE:
            resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
            resp.user_hint_message = "当前位置非可导航代码符号";
            return resp;
        case GdResolutionOutcome::DYNAMIC_VARIANT:
            resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
            resp.user_hint_message = "动态类型未标注，无法静态确证跳转目标";
            return resp;
        case GdResolutionOutcome::EXTERNAL_ENGINE:
            resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
            resp.user_hint_message = "目标定义位于 Godot 引擎内置类或外部依赖，当前项目无对应源码";
            return resp;
        case GdResolutionOutcome::DECL_SELF:
            resp.status = SemanticStatus::ALREADY_AT_DEFINITION;
            resp.user_hint_message = "当前位置即为该符号的定义处";
            return resp;
        case GdResolutionOutcome::RESOLVED_LOCAL_VAR: {
            SemanticLocation loc;
            loc.rel_path = rel_path;
            loc.line = cur.local_target.decl_line;
            loc.start_col = cur.local_target.decl_start_col;
            loc.end_col = cur.local_target.decl_end_col;
            loc.kind = SymbolKind::VARIABLE;
            loc.container_name = FileStem(rel_path);
            loc.display_label = (cur.local_target.is_param ? "param " : "var ") + cur.local_target.name;
            resp.status = SemanticStatus::OK_SINGLE_TARGET;
            resp.locations.push_back(std::move(loc));
            return resp;
        }
        case GdResolutionOutcome::RESOLVED_SCRIPT: {
            resp.status = SemanticStatus::OK_SINGLE_TARGET;
            resp.locations.push_back(ScriptRootLocation(cur.target_usr, view));
            return resp;
        }
        case GdResolutionOutcome::RESOLVED_SYMBOL: {
            auto syms = view.FindSymbolsByUsr(cur.target_usr);
            if (syms.empty()) {
                resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
                resp.user_hint_message = "目标定义位于 Godot 引擎内置类或外部依赖，当前项目无对应源码";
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

SemanticNavResponse GdscriptSemanticAdapter::QueryImplementation(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    GdCursorResult cur = AnalyzeCursorInGdscript(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == GdResolutionOutcome::NOT_A_SYMBOL || cur.outcome == GdResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "当前位置非可导航代码符号";
        return resp;
    }
    if (cur.outcome == GdResolutionOutcome::DYNAMIC_VARIANT) {
        resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
        resp.user_hint_message = "动态类型未标注，无法静态确证跳转目标";
        return resp;
    }
    if (cur.outcome == GdResolutionOutcome::EXTERNAL_ENGINE) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = "目标定义位于 Godot 引擎内置类或外部依赖，当前项目无对应源码";
        return resp;
    }
    if (cur.target_usr.empty()) {
        resp.status = SemanticStatus::NO_IMPLEMENTATION_FOUND;
        resp.user_hint_message = "当前项目内未找到该符号的子类覆写或实现";
        return resp;
    }

    // BFS transitive EXTENDS (for classes) or OVERRIDES_METHOD (for methods)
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
        resp.user_hint_message = "当前项目内未找到该符号的子类覆写或实现";
    } else if (resp.locations.size() == 1) {
        resp.status = SemanticStatus::OK_SINGLE_TARGET;
    } else {
        resp.status = SemanticStatus::OK_MULTIPLE_CANDIDATES;
    }
    return resp;
}

SemanticNavResponse GdscriptSemanticAdapter::QueryReferences(
    const std::string& rel_path,
    const std::string& utf8_content,
    uint32_t line_1based,
    uint32_t char_col_0based,
    ISymbolLookupView& view) {
    SemanticNavResponse resp;
    GdCursorResult cur = AnalyzeCursorInGdscript(rel_path, utf8_content, line_1based, char_col_0based, view);
    resp.symbol_name = cur.symbol_name;

    if (cur.outcome == GdResolutionOutcome::NOT_A_SYMBOL || cur.outcome == GdResolutionOutcome::NONE) {
        resp.status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
        resp.user_hint_message = "当前位置非可导航代码符号";
        return resp;
    }
    if (cur.outcome == GdResolutionOutcome::DYNAMIC_VARIANT) {
        resp.status = SemanticStatus::UNRESOLVED_DYNAMIC_TYPE;
        resp.user_hint_message = "动态类型未标注，无法静态确证跳转目标";
        return resp;
    }
    if (cur.outcome == GdResolutionOutcome::EXTERNAL_ENGINE) {
        resp.status = SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE;
        resp.user_hint_message = "目标定义位于 Godot 引擎内置类或外部依赖，当前项目无对应源码";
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
