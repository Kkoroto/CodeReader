#include <algorithm>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <iostream>
#include <map>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "common/fs_util.h"
#include "parser/tree_sitter_engine.h"
#include "search_nav/nav_history.h"
#include "semantic/jsts_semantic_adapter.h"
#include "semantic/semantic_service.h"
#include "text/document_buffer.h"

namespace {

using codereader::parser::OutlineNode;
using codereader::parser::ParsedSyntaxData;
using codereader::parser::SyntaxTokenKind;
using codereader::parser::TreeSitterEngine;
using codereader::search_nav::NavHistoryEntry;
using codereader::search_nav::NavHistoryManager;
using codereader::semantic::JsTsSemanticAdapter;
using codereader::semantic::SemanticLocation;
using codereader::semantic::SemanticService;
using codereader::semantic::SemanticStatus;
using codereader::text::DocumentBufferRegistry;

struct TestRunner {
    int passed = 0;
    int failed = 0;

    void Check(bool cond, const std::string& name, const std::string& detail = "") {
        if (cond) {
            passed++;
            std::cout << "[PASS] " << name << "\n";
        } else {
            failed++;
            std::cerr << "[FAIL] " << name;
            if (!detail.empty()) std::cerr << " -> " << detail;
            std::cerr << "\n";
        }
    }
};

bool WriteBytes(const std::string& path, const void* data, size_t len) {
    size_t slash = path.find_last_of('/');
    if (slash != std::string::npos) {
        codereader::fs::MkdirRecursive(path.substr(0, slash));
    }
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    size_t off = 0;
    while (off < len) {
        ssize_t nw = ::write(fd, static_cast<const uint8_t*>(data) + off, len - off);
        if (nw <= 0) {
            ::close(fd);
            return false;
        }
        off += static_cast<size_t>(nw);
    }
    ::close(fd);
    return true;
}

bool WriteText(const std::string& path, const std::string& s) {
    return WriteBytes(path, s.data(), s.size());
}

bool FindLineCol(
    const std::string& content,
    const std::string& needle,
    uint32_t& out_line,
    uint32_t& out_col,
    size_t start_from = 0) {
    size_t pos = content.find(needle, start_from);
    if (pos == std::string::npos) return false;
    uint32_t line = 1;
    size_t line_start = 0;
    for (size_t i = 0; i < pos; ++i) {
        if (content[i] == '\n') {
            line++;
            line_start = i + 1;
        }
    }
    uint32_t col = 0;
    for (size_t i = line_start; i < pos; ++i) {
        if ((static_cast<uint8_t>(content[i]) & 0xC0) != 0x80) col++;
    }
    out_line = line;
    out_col = col;
    return true;
}

bool FindTokenInSnippet(
    const std::string& content,
    const std::string& snippet,
    const std::string& token,
    uint32_t& out_line,
    uint32_t& out_col,
    size_t start_from = 0) {
    size_t spos = content.find(snippet, start_from);
    if (spos == std::string::npos) return false;
    size_t tpos = snippet.find(token);
    if (tpos == std::string::npos) return false;
    size_t abs_pos = spos + tpos;
    uint32_t line = 1;
    size_t line_start = 0;
    for (size_t i = 0; i < abs_pos; ++i) {
        if (content[i] == '\n') {
            line++;
            line_start = i + 1;
        }
    }
    uint32_t col = 0;
    for (size_t i = line_start; i < abs_pos; ++i) {
        if ((static_cast<uint8_t>(content[i]) & 0xC0) != 0x80) col++;
    }
    out_line = line;
    out_col = col;
    return true;
}

const OutlineNode* FindOutlineByName(const std::vector<OutlineNode>& nodes, const std::string& name) {
    for (const auto& n : nodes) {
        if (n.name == name) return &n;
        if (const OutlineNode* sub = FindOutlineByName(n.children, name)) return sub;
    }
    return nullptr;
}

bool LineHasTokenKindAtText(
    const ParsedSyntaxData& syn,
    const std::string& line_text,
    uint32_t line_0based,
    const std::string& snippet,
    SyntaxTokenKind expected_kind) {
    if (line_0based >= syn.line_tokens.size()) return false;
    size_t pos = line_text.find(snippet);
    if (pos == std::string::npos) return false;
    uint32_t target_byte = static_cast<uint32_t>(pos);
    for (const auto& sp : syn.line_tokens[line_0based]) {
        if (sp.start_byte <= target_byte && target_byte < sp.end_byte) {
            return sp.kind == expected_kind;
        }
    }
    return false;
}

bool HasLocationAt(const std::vector<SemanticLocation>& locs, const std::string& rel_path, uint32_t line) {
    for (const auto& loc : locs) {
        if (loc.rel_path == rel_path && loc.line == line) return true;
    }
    return false;
}

struct FileSnap {
    uint64_t size = 0;
    int64_t mtime_ns = 0;
    bool operator==(const FileSnap& o) const {
        return size == o.size && mtime_ns == o.mtime_ns;
    }
};

void CollectTreeSnapshot(
    const std::string& dir,
    const std::string& rel_prefix,
    std::map<std::string, FileSnap>& out) {
    DIR* d = ::opendir(dir.c_str());
    if (!d) return;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(d)) != nullptr) {
        std::string name(ent->d_name);
        if (name == "." || name == "..") continue;
        std::string full = dir + "/" + name;
        std::string rel = rel_prefix.empty() ? name : (rel_prefix + "/" + name);
        struct stat st {};
        if (::lstat(full.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            out[rel + "/"] = FileSnap{0, 0};
            CollectTreeSnapshot(full, rel, out);
        } else {
            int64_t mtime_ns = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000LL +
                               static_cast<int64_t>(st.st_mtim.tv_nsec);
            out[rel] = FileSnap{static_cast<uint64_t>(st.st_size), mtime_ns};
        }
    }
    ::closedir(d);
}

// ----------------------------------------------------------------------------
// 1. Tree-sitter Rust / JS / TS / TSX L1/L2 Syntax & Fault-Tolerance Tests
// ----------------------------------------------------------------------------
void RunRustJsTsL1L2Tests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 1. Tree-sitter Rust / JS / TS / TSX L1/L2 Syntax Tests ===\n";
    auto& reg = DocumentBufferRegistry::Instance();

    // 1a. Rust valid source
    const std::string rs_path = scratch + "/demo.rs";
    const std::string rs_src =
        "// Rust demo module\n"
        "pub trait Drawable {\n"
        "    fn draw(&self);\n"
        "}\n"
        "pub struct Circle {\n"
        "    pub radius: i32,\n"
        "}\n"
        "impl Drawable for Circle {\n"
        "    fn draw(&self) {\n"
        "        let msg = \"ok\";\n"
        "        let active = true;\n"
        "        let n = 42;\n"
        "    }\n"
        "}\n";
    WriteText(rs_path, rs_src);
    reg.OpenDocument("m7:rs_ok", rs_path);
    auto rs_doc = reg.GetDocument("m7:rs_ok");
    auto rs_res = TreeSitterEngine::ParseDocument(rs_doc, "m7:rs_ok", "demo.rs");
    auto rs_syn = rs_doc ? rs_doc->GetParsedSyntax() : nullptr;

    t.Check(rs_res.ok && rs_res.language == "RUST" && !rs_res.has_syntax_error && rs_syn != nullptr,
            "Rust file parses cleanly with Tree-sitter RUST");
    t.Check(rs_syn &&
                LineHasTokenKindAtText(*rs_syn, rs_doc->GetLineUtf8(0), 0, "Rust", SyntaxTokenKind::COMMENT) &&
                LineHasTokenKindAtText(*rs_syn, rs_doc->GetLineUtf8(1), 1, "trait", SyntaxTokenKind::KEYWORD) &&
                LineHasTokenKindAtText(*rs_syn, rs_doc->GetLineUtf8(1), 1, "Drawable", SyntaxTokenKind::TYPE) &&
                LineHasTokenKindAtText(*rs_syn, rs_doc->GetLineUtf8(2), 2, "draw", SyntaxTokenKind::FUNCTION) &&
                LineHasTokenKindAtText(*rs_syn, rs_doc->GetLineUtf8(4), 4, "Circle", SyntaxTokenKind::TYPE) &&
                LineHasTokenKindAtText(*rs_syn, rs_doc->GetLineUtf8(9), 9, "\"ok\"", SyntaxTokenKind::STRING) &&
                LineHasTokenKindAtText(*rs_syn, rs_doc->GetLineUtf8(10), 10, "true", SyntaxTokenKind::BOOL_OR_NULL) &&
                LineHasTokenKindAtText(*rs_syn, rs_doc->GetLineUtf8(11), 11, "42", SyntaxTokenKind::NUMBER),
            "Rust L1 classifies comment, keyword, type, function, string, bool, and number");
    const OutlineNode* rs_trait = FindOutlineByName(rs_res.outline, "Drawable");
    const OutlineNode* rs_struct = FindOutlineByName(rs_res.outline, "Circle");
    t.Check(rs_trait != nullptr && rs_struct != nullptr && rs_res.fold_ranges.size() >= 3,
            "Rust L2 builds trait/struct outline and fold ranges");

    // 1b. Rust broken-syntax tolerance
    const std::string broken_rs_path = scratch + "/broken.rs";
    const std::string broken_rs_src =
        "pub fn valid_before(x: i32) -> i32 {\n"
        "    x + 1\n"
        "}\n"
        "pub fn broken_fn( {\n"
        "    let y = ;\n";
    WriteText(broken_rs_path, broken_rs_src);
    reg.OpenDocument("m7:rs_broken", broken_rs_path);
    auto brs_doc = reg.GetDocument("m7:rs_broken");
    auto brs_res = TreeSitterEngine::ParseDocument(brs_doc, "m7:rs_broken", "broken.rs");
    t.Check(brs_res.ok && brs_res.has_syntax_error &&
                FindOutlineByName(brs_res.outline, "valid_before") != nullptr,
            "Broken Rust file sets hasSyntaxError=true while preserving valid_before outline");

    // 1c. JavaScript valid & broken
    const std::string js_path = scratch + "/demo.js";
    const std::string js_src =
        "// JS service\n"
        "class Greeter {\n"
        "    greet(name) {\n"
        "        const msg = \"hi\";\n"
        "        const ok = true;\n"
        "        const n = 7;\n"
        "        return msg;\n"
        "    }\n"
        "}\n"
        "function compute(x) {\n"
        "    return x * 2;\n"
        "}\n";
    WriteText(js_path, js_src);
    reg.OpenDocument("m7:js_ok", js_path);
    auto js_doc = reg.GetDocument("m7:js_ok");
    auto js_res = TreeSitterEngine::ParseDocument(js_doc, "m7:js_ok", "demo.js");
    auto js_syn = js_doc ? js_doc->GetParsedSyntax() : nullptr;

    t.Check(js_res.ok && js_res.language == "JAVASCRIPT" && !js_res.has_syntax_error && js_syn != nullptr,
            "JavaScript file parses cleanly with Tree-sitter JAVASCRIPT");
    t.Check(js_syn &&
                LineHasTokenKindAtText(*js_syn, js_doc->GetLineUtf8(0), 0, "service", SyntaxTokenKind::COMMENT) &&
                LineHasTokenKindAtText(*js_syn, js_doc->GetLineUtf8(1), 1, "class", SyntaxTokenKind::KEYWORD) &&
                LineHasTokenKindAtText(*js_syn, js_doc->GetLineUtf8(1), 1, "Greeter", SyntaxTokenKind::TYPE) &&
                LineHasTokenKindAtText(*js_syn, js_doc->GetLineUtf8(2), 2, "greet", SyntaxTokenKind::FUNCTION) &&
                LineHasTokenKindAtText(*js_syn, js_doc->GetLineUtf8(3), 3, "\"hi\"", SyntaxTokenKind::STRING) &&
                LineHasTokenKindAtText(*js_syn, js_doc->GetLineUtf8(4), 4, "true", SyntaxTokenKind::BOOL_OR_NULL) &&
                LineHasTokenKindAtText(*js_syn, js_doc->GetLineUtf8(5), 5, "7", SyntaxTokenKind::NUMBER),
            "JS L1 classifies comment, keyword, class type, method, string, bool, and number");
    const OutlineNode* js_cls = FindOutlineByName(js_res.outline, "Greeter");
    const OutlineNode* js_mth = js_cls ? FindOutlineByName(js_cls->children, "greet") : nullptr;
    const OutlineNode* js_fn = FindOutlineByName(js_res.outline, "compute");
    t.Check(js_cls != nullptr && js_mth != nullptr && js_fn != nullptr && js_res.fold_ranges.size() >= 3,
            "JS L2 builds class -> method and top-level function outline + fold ranges");

    const std::string broken_js_path = scratch + "/broken.js";
    WriteText(broken_js_path, "function valid_before() { return 1; }\nfunction bad( { const = ; }\n");
    reg.OpenDocument("m7:js_broken", broken_js_path);
    auto bjs_doc = reg.GetDocument("m7:js_broken");
    auto bjs_res = TreeSitterEngine::ParseDocument(bjs_doc, "m7:js_broken", "broken.js");
    t.Check(bjs_res.ok && bjs_res.has_syntax_error &&
                FindOutlineByName(bjs_res.outline, "valid_before") != nullptr,
            "Broken JS file sets hasSyntaxError=true while preserving valid_before outline");

    // 1d. TypeScript & TSX valid
    const std::string ts_path = scratch + "/demo.ts";
    const std::string ts_src =
        "// TS module\n"
        "export interface Task {\n"
        "    run(): void;\n"
        "}\n"
        "export class Runner implements Task {\n"
        "    count: number = 1;\n"
        "    run(): void {\n"
        "        const ok: boolean = true;\n"
        "    }\n"
        "}\n";
    WriteText(ts_path, ts_src);
    reg.OpenDocument("m7:ts_ok", ts_path);
    auto ts_doc = reg.GetDocument("m7:ts_ok");
    auto ts_res = TreeSitterEngine::ParseDocument(ts_doc, "m7:ts_ok", "demo.ts");
    auto ts_syn = ts_doc ? ts_doc->GetParsedSyntax() : nullptr;

    t.Check(ts_res.ok && ts_res.language == "TYPESCRIPT" && !ts_res.has_syntax_error && ts_syn != nullptr,
            "TypeScript file parses cleanly with Tree-sitter TYPESCRIPT");
    t.Check(ts_syn &&
                LineHasTokenKindAtText(*ts_syn, ts_doc->GetLineUtf8(0), 0, "TS", SyntaxTokenKind::COMMENT) &&
                LineHasTokenKindAtText(*ts_syn, ts_doc->GetLineUtf8(1), 1, "interface", SyntaxTokenKind::KEYWORD) &&
                LineHasTokenKindAtText(*ts_syn, ts_doc->GetLineUtf8(1), 1, "Task", SyntaxTokenKind::TYPE) &&
                LineHasTokenKindAtText(*ts_syn, ts_doc->GetLineUtf8(5), 5, "1", SyntaxTokenKind::NUMBER) &&
                LineHasTokenKindAtText(*ts_syn, ts_doc->GetLineUtf8(7), 7, "true", SyntaxTokenKind::BOOL_OR_NULL),
            "TS L1 classifies comment, keyword, interface type, number, and bool");
    t.Check(FindOutlineByName(ts_res.outline, "Task") != nullptr &&
                FindOutlineByName(ts_res.outline, "Runner") != nullptr &&
                ts_res.fold_ranges.size() >= 3,
            "TS L2 extracts interface/class outline and fold ranges");

    const std::string tsx_path = scratch + "/App.tsx";
    const std::string tsx_src =
        "// TSX component\n"
        "interface Props {\n"
        "    title: string;\n"
        "}\n"
        "export function Banner(p: Props) {\n"
        "    return <div className=\"box\">{p.title}</div>;\n"
        "}\n";
    WriteText(tsx_path, tsx_src);
    reg.OpenDocument("m7:tsx_ok", tsx_path);
    auto tsx_doc = reg.GetDocument("m7:tsx_ok");
    auto tsx_res = TreeSitterEngine::ParseDocument(tsx_doc, "m7:tsx_ok", "App.tsx");
    auto tsx_syn = tsx_doc ? tsx_doc->GetParsedSyntax() : nullptr;

    t.Check(tsx_res.ok && tsx_res.language == "TSX" && !tsx_res.has_syntax_error && tsx_syn != nullptr,
            "TSX file parses cleanly with Tree-sitter TSX");
    t.Check(tsx_syn &&
                LineHasTokenKindAtText(*tsx_syn, tsx_doc->GetLineUtf8(0), 0, "TSX", SyntaxTokenKind::COMMENT) &&
                LineHasTokenKindAtText(*tsx_syn, tsx_doc->GetLineUtf8(4), 4, "Banner", SyntaxTokenKind::FUNCTION) &&
                LineHasTokenKindAtText(*tsx_syn, tsx_doc->GetLineUtf8(5), 5, "\"box\"", SyntaxTokenKind::STRING),
            "TSX L1 classifies comment, component function, and JSX attribute string");
    t.Check(FindOutlineByName(tsx_res.outline, "Props") != nullptr &&
                FindOutlineByName(tsx_res.outline, "Banner") != nullptr &&
                tsx_res.fold_ranges.size() >= 2,
            "TSX L2 extracts Props/Banner outline and fold ranges");
}

// ----------------------------------------------------------------------------
// 2. AT-LANG-09: Rust Golden Project Semantic Tests
// ----------------------------------------------------------------------------
void RunRustGoldenTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 2. AT-LANG-09: Rust Golden Project Semantic Tests ===\n";
    const std::string root = scratch + "/proj_rust";
    const std::string files_dir = scratch + "/sandbox_rust";
    const std::string pid = "proj_rust";

    const std::string cargo_toml =
        "[package]\n"
        "name = \"demo_shapes\"\n"
        "version = \"0.1.0\"\n"
        "edition = \"2021\"\n";

    const std::string lib_rs =
        "pub mod render;\n"
        "pub mod shapes;\n"
        "pub mod app;\n";

    const std::string render_rs =
        "pub trait Drawable {\n"
        "    fn draw(&self);\n"
        "}\n";

    const std::string shapes_rs =
        "use crate::render::Drawable;\n"
        "use serde::Serialize;\n"
        "\n"
        "#[derive(Serialize)]\n"
        "pub struct Circle {\n"
        "    pub radius: f32,\n"
        "}\n"
        "\n"
        "impl Drawable for Circle {\n"
        "    fn draw(&self) {}\n"
        "}\n"
        "\n"
        "pub struct Square;\n"
        "\n"
        "impl Drawable for Square {\n"
        "    fn draw(&self) {}\n"
        "}\n";

    const std::string app_rs =
        "use crate::shapes::{Circle, Square};\n"
        "use crate::render::Drawable;\n"
        "use serde::Serialize;\n"
        "\n"
        "pub fn render_all(c: &Circle, s: &Square) {\n"
        "    c.draw();\n"
        "    let _r = c.radius;\n"
        "    let _j = c.serialize();\n"
        "    s.draw();\n"
        "}\n";

    WriteText(root + "/Cargo.toml", cargo_toml);
    WriteText(root + "/src/lib.rs", lib_rs);
    WriteText(root + "/src/render.rs", render_rs);
    WriteText(root + "/src/shapes.rs", shapes_rs);
    WriteText(root + "/src/app.rs", app_rs);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_rust", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 4,
            "Rust golden project indexed 4 .rs files",
            "total_files=" + std::to_string(idx.total_files));

    uint32_t l = 0, c = 0;

    // 1. Drawable QueryImplementation -> exact 2 implementations (Circle, Square)
    FindTokenInSnippet(render_rs, "pub trait Drawable", "Drawable", l, c);
    auto impl_drawable = svc.QuerySemanticImplementation(pid, root, files_dir, "src/render.rs", l, c);
    t.Check(impl_drawable.status == SemanticStatus::OK_MULTIPLE_CANDIDATES &&
                impl_drawable.locations.size() == 2 &&
                HasLocationAt(impl_drawable.locations, "src/shapes.rs", 5) &&
                HasLocationAt(impl_drawable.locations, "src/shapes.rs", 13),
            "AT-LANG-09: Drawable QueryImplementation returns exact 2 impls (Circle, Square)",
            "count=" + std::to_string(impl_drawable.locations.size()));

    // 2. Drawable::draw QueryImplementation -> exact 2 impl Drawable methods
    FindTokenInSnippet(render_rs, "fn draw(&self);", "draw", l, c);
    auto impl_draw = svc.QuerySemanticImplementation(pid, root, files_dir, "src/render.rs", l, c);
    t.Check(impl_draw.status == SemanticStatus::OK_MULTIPLE_CANDIDATES &&
                impl_draw.locations.size() == 2 &&
                HasLocationAt(impl_draw.locations, "src/shapes.rs", 10) &&
                HasLocationAt(impl_draw.locations, "src/shapes.rs", 16),
            "AT-LANG-09: Drawable::draw QueryImplementation returns exact 2 impl methods",
            "count=" + std::to_string(impl_draw.locations.size()));

    // 3. c.radius -> Circle::radius in src/shapes.rs:6
    FindTokenInSnippet(app_rs, "c.radius", "radius", l, c);
    auto def_radius = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.rs", l, c);
    t.Check(def_radius.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_radius.locations.size() == 1 &&
                def_radius.locations[0].rel_path == "src/shapes.rs" &&
                def_radius.locations[0].line == 6,
            "AT-LANG-09: c.radius jumps to Circle::radius in src/shapes.rs:6");

    // 4. c.draw() -> Circle::draw (src/shapes.rs:10) or Drawable::draw (src/render.rs:2)
    FindTokenInSnippet(app_rs, "c.draw()", "draw", l, c);
    auto def_cdraw = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.rs", l, c);
    t.Check(def_cdraw.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_cdraw.locations.size() == 1 &&
                ((def_cdraw.locations[0].rel_path == "src/shapes.rs" && def_cdraw.locations[0].line == 10) ||
                 (def_cdraw.locations[0].rel_path == "src/render.rs" && def_cdraw.locations[0].line == 2)),
            "AT-LANG-09: c.draw() jumps to Circle::draw or Drawable::draw");

    // 5. use crate::shapes::Circle -> src/shapes.rs:5
    FindTokenInSnippet(app_rs, "use crate::shapes::{Circle, Square};", "Circle", l, c);
    auto def_use_circle = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.rs", l, c);
    t.Check(def_use_circle.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_use_circle.locations.size() == 1 &&
                def_use_circle.locations[0].rel_path == "src/shapes.rs" &&
                def_use_circle.locations[0].line == 5,
            "AT-LANG-09: use crate::shapes::Circle jumps to src/shapes.rs:5");

    // 6. serde::Serialize & c.serialize() -> EXTERNAL_DEPENDENCY_NO_SOURCE (0 fake matches)
    FindTokenInSnippet(app_rs, "use serde::Serialize;", "Serialize", l, c);
    auto ext_serde = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.rs", l, c);
    t.Check(ext_serde.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE &&
                ext_serde.locations.empty(),
            "AT-LANG-09: serde::Serialize returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    FindTokenInSnippet(app_rs, "c.serialize()", "serialize", l, c);
    auto ext_serialize = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.rs", l, c);
    t.Check(ext_serialize.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE &&
                ext_serialize.locations.empty(),
            "AT-LANG-09: #[derive(Serialize)] c.serialize() returns EXTERNAL_DEPENDENCY_NO_SOURCE");
}

// ----------------------------------------------------------------------------
// 3. AT-LANG-10: JavaScript Golden Project (Closure Shadowing, ESM/CJS, Veto)
// ----------------------------------------------------------------------------
void RunJsGoldenTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 3. AT-LANG-10: JavaScript Golden Project Semantic Tests ===\n";
    const std::string root = scratch + "/proj_js";
    const std::string files_dir = scratch + "/sandbox_js";
    const std::string pid = "proj_js";

    const std::string helper_js =
        "function calc(x) {\n"
        "  return x * 2;\n"
        "}\n"
        "\n"
        "class Helper {\n"
        "  help() {\n"
        "    return calc(10);\n"
        "  }\n"
        "}\n"
        "\n"
        "module.exports = { calc, Helper };\n";

    const std::string animals_js =
        "export class Base {\n"
        "  speak() {\n"
        "    return \"base\";\n"
        "  }\n"
        "}\n"
        "\n"
        "export class Derived extends Base {\n"
        "  speak() {\n"
        "    return \"derived\";\n"
        "  }\n"
        "}\n"
        "\n"
        "export class Unrelated {\n"
        "  onData() {\n"
        "    return 1;\n"
        "  }\n"
        "}\n";

    const std::string closures_js =
        "const count = 1;\n"
        "function outer() {\n"
        "  const r1 = count;\n"
        "  return function inner() {\n"
        "    const count = 2;\n"
        "    return count + 1;\n"
        "  };\n"
        "}\n";

    const std::string main_js =
        "// CommentToken: count\n"
        "import { Base, Derived } from './animals';\n"
        "const { calc } = require('./helper');\n"
        "const helperMod = require('./helper');\n"
        "\n"
        "function useAll() {\n"
        "  const s = \"StringToken\";\n"
        "  const val = calc(5);\n"
        "  const val2 = helperMod.calc(6);\n"
        "  const d = new Derived();\n"
        "  return d.speak() + val + val2;\n"
        "}\n"
        "\n"
        "function run(arg) {\n"
        "  arg.onData();\n"
        "}\n";

    WriteText(root + "/src/helper.js", helper_js);
    WriteText(root + "/src/animals.js", animals_js);
    WriteText(root + "/src/closures.js", closures_js);
    WriteText(root + "/src/main.js", main_js);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_js", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 4,
            "JS golden project indexed 4 .js files",
            "total_files=" + std::to_string(idx.total_files));

    uint32_t l = 0, c = 0;

    // 1. Closure shadowing: QueryDefinition on `count` inside inner() -> jumps to `const count = 2` (line 5)
    FindTokenInSnippet(closures_js, "return count + 1;", "count", l, c);
    auto def_inner_count = svc.QuerySemanticDefinition(pid, root, files_dir, "src/closures.js", l, c);
    t.Check(def_inner_count.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_inner_count.locations.size() == 1 &&
                def_inner_count.locations[0].rel_path == "src/closures.js" &&
                def_inner_count.locations[0].line == 5,
            "AT-LANG-10: inner count jumps to const count = 2 (line 5, NEVER line 1)");

    // 2. Closure shadowing: QueryReferences on inner `const count = 2` -> ONLY `return count + 1;` (line 6)
    FindTokenInSnippet(closures_js, "const count = 2;", "count", l, c);
    auto refs_inner_count = svc.QuerySemanticReferences(pid, root, files_dir, "src/closures.js", l, c);
    t.Check(refs_inner_count.status == SemanticStatus::OK_REFERENCES_LIST &&
                refs_inner_count.locations.size() == 1 &&
                refs_inner_count.locations[0].rel_path == "src/closures.js" &&
                refs_inner_count.locations[0].line == 6,
            "AT-LANG-10: QueryReferences on inner count returns ONLY line 6 (0 outer hits)",
            "count=" + std::to_string(refs_inner_count.locations.size()));

    // 3. Closure shadowing: QueryReferences on outer `const count = 1` -> ONLY `const r1 = count;` (line 3)
    FindTokenInSnippet(closures_js, "const count = 1;", "count", l, c);
    auto refs_outer_count = svc.QuerySemanticReferences(pid, root, files_dir, "src/closures.js", l, c);
    t.Check(refs_outer_count.status == SemanticStatus::OK_REFERENCES_LIST &&
                refs_outer_count.locations.size() == 1 &&
                refs_outer_count.locations[0].rel_path == "src/closures.js" &&
                refs_outer_count.locations[0].line == 3,
            "AT-LANG-10: QueryReferences on outer count returns ONLY line 3 (0 inner hits)",
            "count=" + std::to_string(refs_outer_count.locations.size()));

    // 4. CommonJS require & module.exports cross-file jump & references
    FindTokenInSnippet(main_js, "calc(5)", "calc", l, c);
    auto def_cjs_calc = svc.QuerySemanticDefinition(pid, root, files_dir, "src/main.js", l, c);
    t.Check(def_cjs_calc.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_cjs_calc.locations.size() == 1 &&
                def_cjs_calc.locations[0].rel_path == "src/helper.js" &&
                def_cjs_calc.locations[0].line == 1,
            "AT-LANG-10: CJS destructured calc(5) jumps to src/helper.js:1");

    FindTokenInSnippet(main_js, "helperMod.calc(6)", "calc", l, c);
    auto def_cjs_mod_calc = svc.QuerySemanticDefinition(pid, root, files_dir, "src/main.js", l, c);
    t.Check(def_cjs_mod_calc.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_cjs_mod_calc.locations.size() == 1 &&
                def_cjs_mod_calc.locations[0].rel_path == "src/helper.js" &&
                def_cjs_mod_calc.locations[0].line == 1,
            "AT-LANG-10: CJS helperMod.calc(6) jumps to src/helper.js:1");

    FindTokenInSnippet(helper_js, "function calc(x)", "calc", l, c);
    auto refs_calc = svc.QuerySemanticReferences(pid, root, files_dir, "src/helper.js", l, c);
    t.Check(refs_calc.status == SemanticStatus::OK_REFERENCES_LIST &&
                HasLocationAt(refs_calc.locations, "src/main.js", 8) &&
                HasLocationAt(refs_calc.locations, "src/main.js", 9),
            "AT-LANG-10: QueryReferences on calc finds cross-file CJS usages in src/main.js",
            "count=" + std::to_string(refs_calc.locations.size()));

    // 5. ESM import & ES6 class extends QueryImplementation
    FindTokenInSnippet(main_js, "import { Base, Derived } from './animals';", "Derived", l, c);
    auto def_esm_derived = svc.QuerySemanticDefinition(pid, root, files_dir, "src/main.js", l, c);
    t.Check(def_esm_derived.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_esm_derived.locations.size() == 1 &&
                def_esm_derived.locations[0].rel_path == "src/animals.js" &&
                def_esm_derived.locations[0].line == 7,
            "AT-LANG-10: ESM import Derived jumps to src/animals.js:7");

    FindTokenInSnippet(animals_js, "export class Base", "Base", l, c);
    auto impl_base = svc.QuerySemanticImplementation(pid, root, files_dir, "src/animals.js", l, c);
    t.Check(impl_base.status == SemanticStatus::OK_SINGLE_TARGET &&
                impl_base.locations.size() == 1 &&
                impl_base.locations[0].rel_path == "src/animals.js" &&
                impl_base.locations[0].line == 7,
            "AT-LANG-10: Base QueryImplementation jumps to Derived at src/animals.js:7");

    FindTokenInSnippet(animals_js, "  speak() {\n    return \"base\";", "speak", l, c);
    auto impl_speak = svc.QuerySemanticImplementation(pid, root, files_dir, "src/animals.js", l, c);
    t.Check(impl_speak.status == SemanticStatus::OK_SINGLE_TARGET &&
                impl_speak.locations.size() == 1 &&
                impl_speak.locations[0].rel_path == "src/animals.js" &&
                impl_speak.locations[0].line == 8,
            "AT-LANG-10: Base.speak QueryImplementation jumps to Derived.speak at src/animals.js:8");

    FindTokenInSnippet(main_js, "d.speak()", "speak", l, c);
    auto def_d_speak = svc.QuerySemanticDefinition(pid, root, files_dir, "src/main.js", l, c);
    t.Check(def_d_speak.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_d_speak.locations.size() == 1 &&
                def_d_speak.locations[0].rel_path == "src/animals.js" &&
                def_d_speak.locations[0].line == 8,
            "AT-LANG-10: d.speak() (from new Derived()) jumps to Derived.speak");

    // 6. CRITICAL VETO TEST: untyped `arg.onData()` -> UNRESOLVED_DYNAMIC_TYPE (0 contamination from Unrelated.onData)
    FindTokenInSnippet(main_js, "arg.onData()", "onData", l, c);
    auto veto_def = svc.QuerySemanticDefinition(pid, root, files_dir, "src/main.js", l, c);
    auto veto_impl = svc.QuerySemanticImplementation(pid, root, files_dir, "src/main.js", l, c);
    auto veto_refs = svc.QuerySemanticReferences(pid, root, files_dir, "src/main.js", l, c);
    t.Check(veto_def.status == SemanticStatus::UNRESOLVED_DYNAMIC_TYPE && veto_def.locations.empty(),
            "AT-LANG-10 VETO: untyped arg.onData() QueryDefinition returns UNRESOLVED_DYNAMIC_TYPE");
    t.Check(veto_impl.status == SemanticStatus::UNRESOLVED_DYNAMIC_TYPE && veto_impl.locations.empty(),
            "AT-LANG-10 VETO: untyped arg.onData() QueryImplementation returns UNRESOLVED_DYNAMIC_TYPE");
    t.Check(veto_refs.status == SemanticStatus::UNRESOLVED_DYNAMIC_TYPE && veto_refs.locations.empty(),
            "AT-LANG-10 VETO: untyped arg.onData() QueryReferences returns UNRESOLVED_DYNAMIC_TYPE");

    // 7. Comment & string literal -> NOT_A_SYMBOL_TOKEN
    FindLineCol(main_js, "CommentToken", l, c);
    auto js_cmt = svc.QuerySemanticDefinition(pid, root, files_dir, "src/main.js", l, c);
    t.Check(js_cmt.status == SemanticStatus::NOT_A_SYMBOL_TOKEN, "JS comment returns NOT_A_SYMBOL_TOKEN");

    FindLineCol(main_js, "StringToken", l, c);
    auto js_str = svc.QuerySemanticDefinition(pid, root, files_dir, "src/main.js", l, c);
    t.Check(js_str.status == SemanticStatus::NOT_A_SYMBOL_TOKEN, "JS string literal returns NOT_A_SYMBOL_TOKEN");
}

// ----------------------------------------------------------------------------
// 4. AT-LANG-11: TypeScript & TSX Golden Project (tsconfig paths, interfaces, external/any veto)
// ----------------------------------------------------------------------------
void RunTsTsxGoldenTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 4. AT-LANG-11: TypeScript & TSX Golden Project Semantic Tests ===\n";
    const std::string root = scratch + "/proj_ts";
    const std::string files_dir = scratch + "/sandbox_ts";
    const std::string pid = "proj_ts";

    const std::string tsconfig_json =
        "{\n"
        "  // Path aliases with trailing commas (JSONC)\n"
        "  \"compilerOptions\": {\n"
        "    \"baseUrl\": \".\",\n"
        "    \"paths\": {\n"
        "      \"@core/*\": [\"src/core/*\"],\n"
        "    },\n"
        "  },\n"
        "}\n";

    const std::string service_ts =
        "export interface IWorker {\n"
        "  run(): void;\n"
        "}\n"
        "\n"
        "export class FastWorker implements IWorker {\n"
        "  run(): void {}\n"
        "}\n"
        "\n"
        "export class SlowWorker implements IWorker {\n"
        "  run(): void {}\n"
        "}\n"
        "\n"
        "export class Other {\n"
        "  run(): void {}\n"
        "}\n";

    const std::string app_tsx =
        "import { IWorker, FastWorker, Other } from '@core/service';\n"
        "import React from 'react';\n"
        "\n"
        "export function executeWorker(w: IWorker): void {\n"
        "  w.run();\n"
        "  const [state] = React.useState(0);\n"
        "  console.log(state);\n"
        "}\n"
        "\n"
        "export function runOther(o: Other): void {\n"
        "  o.run();\n"
        "}\n"
        "\n"
        "export function runAny(x: any): void {\n"
        "  x.run();\n"
        "}\n";

    WriteText(root + "/tsconfig.json", tsconfig_json);
    WriteText(root + "/src/core/service.ts", service_ts);
    WriteText(root + "/src/app.tsx", app_tsx);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_ts", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 2,
            "TS/TSX golden project indexed 2 files (service.ts + app.tsx)",
            "total_files=" + std::to_string(idx.total_files));

    uint32_t l = 0, c = 0;

    // 1. `@core/service` alias import jumps cleanly to src/core/service.ts
    FindTokenInSnippet(app_tsx, "'@core/service'", "@core/service", l, c);
    auto def_alias_mod = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.tsx", l, c);
    t.Check(def_alias_mod.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_alias_mod.locations.size() == 1 &&
                def_alias_mod.locations[0].rel_path == "src/core/service.ts",
            "AT-LANG-11: '@core/service' tsconfig paths alias jumps to src/core/service.ts");

    FindTokenInSnippet(app_tsx, "import { IWorker, FastWorker, Other } from '@core/service';", "IWorker", l, c);
    auto def_alias_sym = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.tsx", l, c);
    t.Check(def_alias_sym.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_alias_sym.locations.size() == 1 &&
                def_alias_sym.locations[0].rel_path == "src/core/service.ts" &&
                def_alias_sym.locations[0].line == 1,
            "AT-LANG-11: imported IWorker from '@core/service' jumps to src/core/service.ts:1");

    // 2. IWorker & IWorker.run QueryImplementation -> exact 2 implementations (FastWorker, SlowWorker)
    FindTokenInSnippet(service_ts, "export interface IWorker", "IWorker", l, c);
    auto impl_iworker = svc.QuerySemanticImplementation(pid, root, files_dir, "src/core/service.ts", l, c);
    t.Check(impl_iworker.status == SemanticStatus::OK_MULTIPLE_CANDIDATES &&
                impl_iworker.locations.size() == 2 &&
                HasLocationAt(impl_iworker.locations, "src/core/service.ts", 5) &&
                HasLocationAt(impl_iworker.locations, "src/core/service.ts", 9),
            "AT-LANG-11: IWorker QueryImplementation returns exact 2 classes (FastWorker, SlowWorker)",
            "count=" + std::to_string(impl_iworker.locations.size()));

    FindTokenInSnippet(service_ts, "  run(): void;\n", "run", l, c);
    auto impl_iworker_run = svc.QuerySemanticImplementation(pid, root, files_dir, "src/core/service.ts", l, c);
    t.Check(impl_iworker_run.status == SemanticStatus::OK_MULTIPLE_CANDIDATES &&
                impl_iworker_run.locations.size() == 2 &&
                HasLocationAt(impl_iworker_run.locations, "src/core/service.ts", 6) &&
                HasLocationAt(impl_iworker_run.locations, "src/core/service.ts", 10),
            "AT-LANG-11: IWorker.run QueryImplementation returns exact 2 methods (FastWorker.run, SlowWorker.run)",
            "count=" + std::to_string(impl_iworker_run.locations.size()));

    // 3. Typed `w.run()` -> jumps to IWorker.run, and IWorker.run QueryReferences isolated from Other.run & any.run
    FindTokenInSnippet(app_tsx, "w.run()", "run", l, c);
    auto def_w_run = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.tsx", l, c);
    t.Check(def_w_run.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_w_run.locations.size() == 1 &&
                def_w_run.locations[0].rel_path == "src/core/service.ts" &&
                def_w_run.locations[0].line == 2,
            "AT-LANG-11: typed w.run() jumps to IWorker.run in src/core/service.ts:2");

    FindTokenInSnippet(service_ts, "  run(): void;\n", "run", l, c);
    auto refs_iworker_run = svc.QuerySemanticReferences(pid, root, files_dir, "src/core/service.ts", l, c);
    t.Check(refs_iworker_run.status == SemanticStatus::OK_REFERENCES_LIST &&
                refs_iworker_run.locations.size() == 1 &&
                refs_iworker_run.locations[0].rel_path == "src/app.tsx" &&
                refs_iworker_run.locations[0].line == 5,
            "AT-LANG-11: IWorker.run QueryReferences returns ONLY w.run() (0 Other.run or x.run)",
            "count=" + std::to_string(refs_iworker_run.locations.size()));

    // 4. `x: any` -> x.run() returns UNRESOLVED_DYNAMIC_TYPE
    FindTokenInSnippet(app_tsx, "x.run()", "run", l, c);
    auto veto_any_run = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.tsx", l, c);
    t.Check(veto_any_run.status == SemanticStatus::UNRESOLVED_DYNAMIC_TYPE &&
                veto_any_run.locations.empty(),
            "AT-LANG-11 VETO: x: any -> x.run() returns UNRESOLVED_DYNAMIC_TYPE");

    // 5. External React / React.useState / console.log -> EXTERNAL_DEPENDENCY_NO_SOURCE
    FindTokenInSnippet(app_tsx, "import React from 'react';", "React", l, c);
    auto ext_react = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.tsx", l, c);
    t.Check(ext_react.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE && ext_react.locations.empty(),
            "AT-LANG-11: React import returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    FindTokenInSnippet(app_tsx, "React.useState(0)", "useState", l, c);
    auto ext_use_state = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.tsx", l, c);
    t.Check(ext_use_state.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE && ext_use_state.locations.empty(),
            "AT-LANG-11: React.useState returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    FindTokenInSnippet(app_tsx, "console.log(state)", "log", l, c);
    auto ext_console_log = svc.QuerySemanticDefinition(pid, root, files_dir, "src/app.tsx", l, c);
    t.Check(ext_console_log.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE && ext_console_log.locations.empty(),
            "AT-LANG-11: console.log returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    // Also verify OxcFfiAbiVersion() probe is callable without crash (0 on host, >0 on OHOS)
    t.Check(JsTsSemanticAdapter::OxcFfiAbiVersion() == 0 || JsTsSemanticAdapter::OxcFfiAbiVersion() > 0,
            "JsTsSemanticAdapter::OxcFfiAbiVersion() probe succeeds");
}

// ----------------------------------------------------------------------------
// 5. AT-LANG-12 & AT-NFR-01: 11-Language Mixed Repo E2E & Zero-Write Audit
// ----------------------------------------------------------------------------
void Run11LangMixedE2ETests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 5. AT-LANG-12 & AT-NFR-01: 11-Language Mixed Repository E2E Tests ===\n";
    const std::string root = scratch + "/mixed_11_langs";
    const std::string files_dir = scratch + "/sandbox_mixed_11";
    const std::string pid = "mixed_11";

    // 1. GDScript (.gd + project.godot)
    WriteText(root + "/project.godot", "[application]\nconfig/name=\"MixedRepo\"\n");
    const std::string gd_src =
        "# COMMENT_LEAK_TOKEN\n"
        "class_name PlayerController\n"
        "extends Node\n"
        "var speed: int = 10\n"
        "func move_player() -> void:\n"
        "    var s = \"STRING_LEAK_TOKEN\"\n"
        "    speed += 1\n";
    WriteText(root + "/scripts/player.gd", gd_src);

    // 2. C# (.cs)
    const std::string cs_src =
        "// COMMENT_LEAK_TOKEN\n"
        "namespace GameCore {\n"
        "    public class CombatUnit {\n"
        "        public int Attack() { return 10; }\n"
        "    }\n"
        "}\n";
    WriteText(root + "/csharp/Combat.cs", cs_src);

    // 3 & 4. C++ (.cpp) & C (.c + .h) + compile_commands.json
    const std::string h_src =
        "#ifndef MATH_C_H\n"
        "#define MATH_C_H\n"
        "int c_add_pair(int a, int b);\n"
        "#endif\n";
    const std::string c_src =
        "#include \"math_c.h\"\n"
        "int c_add_pair(int a, int b) { return a + b; }\n";
    const std::string cpp_src =
        "// COMMENT_LEAK_TOKEN\n"
        "namespace engine {\n"
        "class CppEngine {\n"
        "public:\n"
        "    int Tick() { return 1; }\n"
        "};\n"
        "}\n";
    WriteText(root + "/native/math_c.h", h_src);
    WriteText(root + "/native/math_c.c", c_src);
    WriteText(root + "/native/engine.cpp", cpp_src);
    WriteText(root + "/compile_commands.json",
              "[\n"
              "  {\"directory\": \"" + root + "\", \"command\": \"clang++ -std=c++17 -Inative -c " + root + "/native/engine.cpp\", \"file\": \"" + root + "/native/engine.cpp\"},\n"
              "  {\"directory\": \"" + root + "\", \"command\": \"clang -std=c11 -Inative -c " + root + "/native/math_c.c\", \"file\": \"" + root + "/native/math_c.c\"}\n"
              "]\n");

    // 5. Python (.py)
    const std::string py_src =
        "# COMMENT_LEAK_TOKEN\n"
        "class PyWorker:\n"
        "    def run_task(self) -> int:\n"
        "        msg = \"STRING_LEAK_TOKEN\"\n"
        "        return 1\n";
    WriteText(root + "/py/worker.py", py_src);

    // 6. Java (.java)
    const std::string java_src =
        "package com.mixed;\n"
        "public class JavaAuthService {\n"
        "    public boolean verify() { return true; }\n"
        "}\n";
    WriteText(root + "/java/JavaAuthService.java", java_src);

    // 7. Rust (.rs + Cargo.toml)
    WriteText(root + "/rust/Cargo.toml", "[package]\nname = \"mixed_rust\"\nversion = \"0.1.0\"\n");
    const std::string rs_src =
        "// COMMENT_LEAK_TOKEN\n"
        "pub struct RustStore {\n"
        "    pub count: i32,\n"
        "}\n"
        "impl RustStore {\n"
        "    pub fn get_count(&self) -> i32 { self.count }\n"
        "}\n";
    WriteText(root + "/rust/src/lib.rs", rs_src);

    // 8. JavaScript (.js)
    const std::string js_src =
        "function jsHelper(v) {\n"
        "  return v + 1;\n"
        "}\n"
        "module.exports = { jsHelper };\n";
    WriteText(root + "/web/legacy.js", js_src);

    // 9. TypeScript (.ts)
    const std::string ts_src =
        "export interface ITsPort {\n"
        "  ping(): number;\n"
        "}\n"
        "export class TsGateway implements ITsPort {\n"
        "  ping(): number { return 200; }\n"
        "}\n"
        "export function callGateway(g: ITsPort): number {\n"
        "  return g.ping();\n"
        "}\n";
    WriteText(root + "/web/api.ts", ts_src);

    // 10 & 11. JSON & JSON5 (.json, .json5)
    WriteText(root + "/config/settings.json", "{\n  \"mode\": \"prod\"\n}\n");
    WriteText(root + "/config/app.json5", "{\n  // comment\n  debug: false,\n}\n");

    std::map<std::string, FileSnap> before;
    CollectTreeSnapshot(root, "", before);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_mixed_11", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 10,
            "AT-LANG-12: Mixed 11-lang repo indexed all 10 semantic source files (.gd/.cs/.cpp/.c/.h/.py/.java/.rs/.js/.ts)",
            "total_files=" + std::to_string(idx.total_files));

    // Verify SearchProjectSymbols finds real symbols across ALL 9 semantic languages with 0 comment/string leaks
    const char* expected_syms[] = {
        "PlayerController", "CombatUnit", "CppEngine", "c_add_pair",
        "PyWorker", "JavaAuthService", "RustStore", "jsHelper", "TsGateway"
    };
    for (const char* sym : expected_syms) {
        auto sr = svc.SearchProjectSymbols(pid, files_dir, sym, true, 10);
        bool found = false;
        for (const auto& item : sr.items) {
            if (item.name == sym) {
                found = true;
                break;
            }
        }
        t.Check(sr.ok && found, std::string("AT-LANG-12 SearchProjectSymbols finds ") + sym);
    }

    auto leak_cmt = svc.SearchProjectSymbols(pid, files_dir, "COMMENT_LEAK_TOKEN", false, 10);
    auto leak_str = svc.SearchProjectSymbols(pid, files_dir, "STRING_LEAK_TOKEN", false, 10);
    t.Check(leak_cmt.ok && leak_cmt.items.empty() && leak_str.ok && leak_str.items.empty(),
            "AT-LANG-12: SearchProjectSymbols has 0 comment/string leakage across all languages");

    // Cross-language semantic navigation + NavHistoryManager round-trip
    uint32_t l = 0, c = 0;
    FindTokenInSnippet(ts_src, "g.ping()", "ping", l, c);
    auto ts_def = svc.QuerySemanticDefinition(pid, root, files_dir, "web/api.ts", l, c);
    t.Check(ts_def.status == SemanticStatus::OK_SINGLE_TARGET &&
                ts_def.locations.size() == 1 &&
                ts_def.locations[0].rel_path == "web/api.ts" &&
                ts_def.locations[0].line == 2,
            "AT-LANG-12: TS g.ping() jumps to ITsPort.ping");

    FindTokenInSnippet(ts_src, "export interface ITsPort", "ITsPort", l, c);
    auto ts_impl = svc.QuerySemanticImplementation(pid, root, files_dir, "web/api.ts", l, c);
    t.Check(ts_impl.status == SemanticStatus::OK_SINGLE_TARGET &&
                ts_impl.locations.size() == 1 &&
                ts_impl.locations[0].rel_path == "web/api.ts" &&
                ts_impl.locations[0].line == 4,
            "AT-LANG-12: TS ITsPort QueryImplementation jumps to TsGateway");

    FindTokenInSnippet(rs_src, "self.count", "count", l, c);
    auto rs_def = svc.QuerySemanticDefinition(pid, root, files_dir, "rust/src/lib.rs", l, c);
    t.Check(rs_def.status == SemanticStatus::OK_SINGLE_TARGET &&
                rs_def.locations.size() == 1 &&
                rs_def.locations[0].rel_path == "rust/src/lib.rs" &&
                rs_def.locations[0].line == 3,
            "AT-LANG-12: Rust self.count jumps to RustStore::count");

    auto& nav = NavHistoryManager::Instance();
    nav.Reset(pid, "");
    NavHistoryEntry e1{"web/api.ts", 8, 11, 1, 0.0};
    NavHistoryEntry e2{ts_def.locations[0].rel_path, ts_def.locations[0].line, ts_def.locations[0].start_col, 1, 0.0};
    NavHistoryEntry e3{rs_def.locations[0].rel_path, rs_def.locations[0].line, rs_def.locations[0].start_col, 1, 0.0};
    nav.RecordJump(e1, e2);
    nav.RecordJump(e2, e3);
    std::string back1 = nav.GoBack();
    std::string fwd1 = nav.GoForward();
    t.Check(back1.find("\"relPath\":\"web/api.ts\"") != std::string::npos &&
                fwd1.find("\"relPath\":\"rust/src/lib.rs\"") != std::string::npos,
            "AT-LANG-12: Cross-language NavHistoryManager GoBack/GoForward round-trip succeeds");

    // .json & .json5 return NOT_APPLICABLE_DATA_FORMAT
    auto json_nav = svc.QuerySemanticDefinition(pid, root, files_dir, "config/settings.json", 2, 3);
    auto json5_nav = svc.QuerySemanticDefinition(pid, root, files_dir, "config/app.json5", 3, 3);
    t.Check(json_nav.status == SemanticStatus::NOT_APPLICABLE_DATA_FORMAT &&
                json5_nav.status == SemanticStatus::NOT_APPLICABLE_DATA_FORMAT,
            "AT-LANG-12: .json and .json5 return NOT_APPLICABLE_DATA_FORMAT");

    // AT-NFR-01 Zero-Write Audit
    std::map<std::string, FileSnap> after;
    CollectTreeSnapshot(root, "", after);
    t.Check(before == after && !before.empty(),
            "AT-NFR-01: 11-language project root has 0 created, modified, or deleted files",
            "before=" + std::to_string(before.size()) + " after=" + std::to_string(after.size()));
    t.Check(codereader::fs::PathExists(files_dir + "/indexes/" + pid + ".db"),
            "Mixed 11-language SQLite index stored strictly inside <filesDir>/indexes/");
}

} // namespace

int main() {
    std::string scratch = "/tmp/codereader_m7_tests_" + std::to_string(::getpid());
    codereader::fs::RemoveAllRecursive(scratch);
    codereader::fs::MkdirRecursive(scratch);

    TestRunner t;
    RunRustJsTsL1L2Tests(t, scratch);
    RunRustGoldenTests(t, scratch);
    RunJsGoldenTests(t, scratch);
    RunTsTsxGoldenTests(t, scratch);
    Run11LangMixedE2ETests(t, scratch);

    codereader::fs::RemoveAllRecursive(scratch);

    std::cout << "\nSummary: " << t.passed << " passed, " << t.failed << " failed\n";
    return (t.failed == 0) ? 0 : 1;
}
