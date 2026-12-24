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
#include "semantic/compile_commands_db.h"
#include "semantic/semantic_service.h"
#include "text/document_buffer.h"

namespace {

using codereader::parser::OutlineNode;
using codereader::parser::ParsedSyntaxData;
using codereader::parser::SyntaxTokenKind;
using codereader::parser::TreeSitterEngine;
using codereader::semantic::CompileCommandsDb;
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
// 1. Tree-sitter C & C++ L1 Highlighting / L2 Outline / Folds / Fault Tolerance
// ----------------------------------------------------------------------------
void RunCCppL1L2Tests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 1. Tree-sitter C & C++ L1/L2 Syntax Tests ===\n";
    auto& reg = DocumentBufferRegistry::Instance();

    // C++ header + source
    const std::string cpp_path = scratch + "/l12_engine.cpp";
    const std::string cpp_src =
        "// Engine renderer source\n"
        "#define ENGINE_VER 2\n"
        "namespace engine {\n"
        "class Renderer {\n"
        "public:\n"
        "    int width;\n"
        "    virtual void drawFrame(const char* label) {\n"
        "        const char* msg = \"render\";\n"
        "    }\n"
        "};\n"
        "}\n";
    WriteText(cpp_path, cpp_src);
    reg.OpenDocument("m5:cpp_ok", cpp_path);
    auto doc = reg.GetDocument("m5:cpp_ok");
    auto res = TreeSitterEngine::ParseDocument(doc, "m5:cpp_ok", "l12_engine.cpp");
    auto syn = doc ? doc->GetParsedSyntax() : nullptr;

    t.Check(res.ok && res.language == "CPP" && !res.has_syntax_error && syn != nullptr,
            "C++ file parses cleanly with Tree-sitter CPP");
    t.Check(syn &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(0), 0, "Engine", SyntaxTokenKind::COMMENT) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(1), 1, "ENGINE_VER", SyntaxTokenKind::ANNOTATION) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(2), 2, "namespace", SyntaxTokenKind::KEYWORD) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(3), 3, "Renderer", SyntaxTokenKind::TYPE) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(5), 5, "width", SyntaxTokenKind::PROPERTY_OR_KEY) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(6), 6, "drawFrame", SyntaxTokenKind::FUNCTION) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(7), 7, "\"render\"", SyntaxTokenKind::STRING),
            "C++ L1 classifies comment, macro, keyword, type, field, function, and string");

    const OutlineNode* ns = FindOutlineByName(res.outline, "engine");
    const OutlineNode* cls = ns ? FindOutlineByName(ns->children, "Renderer") : nullptr;
    const OutlineNode* fld = cls ? FindOutlineByName(cls->children, "width") : nullptr;
    const OutlineNode* mth = cls ? FindOutlineByName(cls->children, "drawFrame") : nullptr;
    const OutlineNode* mac = FindOutlineByName(res.outline, "ENGINE_VER");
    t.Check(ns && ns->kind == "NAMESPACE" &&
                cls && cls->kind == "CLASS" &&
                fld && fld->kind == "FIELD" &&
                mth && mth->kind == "METHOD" &&
                mac && mac->kind == "MACRO",
            "C++ L2 outline builds namespace -> class -> field/method and macro hierarchy");
    t.Check(res.fold_ranges.size() >= 3, "C++ L2 produces fold ranges for namespace/class/function");

    // C header & C source
    const std::string h_path = scratch + "/l12_packet.h";
    const std::string h_src =
        "#ifndef PACKET_H\n"
        "#define PACKET_H\n"
        "#define MAX_LEN 64\n"
        "struct Packet {\n"
        "    int len;\n"
        "};\n"
        "int send_pkt(struct Packet* p);\n"
        "#endif\n";
    WriteText(h_path, h_src);
    reg.OpenDocument("m5:c_hdr", h_path);
    auto hdoc = reg.GetDocument("m5:c_hdr");
    auto hres = TreeSitterEngine::ParseDocument(hdoc, "m5:c_hdr", "l12_packet.h");
    t.Check(hres.ok && hres.language == "C" && !hres.has_syntax_error &&
                FindOutlineByName(hres.outline, "Packet") != nullptr &&
                FindOutlineByName(hres.outline, "send_pkt") != nullptr &&
                FindOutlineByName(hres.outline, "MAX_LEN") != nullptr,
            "Pure C .h header parses as C and extracts struct, function prototype, and macro");

    // C++ .hpp header
    const std::string hpp_path = scratch + "/l12_box.hpp";
    const std::string hpp_src =
        "#pragma once\n"
        "template<typename T>\n"
        "class Box {\n"
        "public:\n"
        "    T val;\n"
        "    T get() const { return val; }\n"
        "};\n";
    WriteText(hpp_path, hpp_src);
    reg.OpenDocument("m5:cpp_hpp", hpp_path);
    auto hppdoc = reg.GetDocument("m5:cpp_hpp");
    auto hppres = TreeSitterEngine::ParseDocument(hppdoc, "m5:cpp_hpp", "l12_box.hpp");
    t.Check(hppres.ok && hppres.language == "CPP" &&
                FindOutlineByName(hppres.outline, "Box") != nullptr,
            ".hpp file parses as CPP and extracts template class Box");

    // Syntax error tolerance
    const std::string broken_c_path = scratch + "/broken.c";
    const std::string broken_c_src =
        "/* unclosed or broken syntax inside */\n"
        "int valid_before(int a) {\n"
        "    return a + 1;\n"
        "}\n"
        "int broken_fn( {\n"
        "    int x = ;\n";
    WriteText(broken_c_path, broken_c_src);
    reg.OpenDocument("m5:c_broken", broken_c_path);
    auto bdoc = reg.GetDocument("m5:c_broken");
    auto bres = TreeSitterEngine::ParseDocument(bdoc, "m5:c_broken", "broken.c");
    t.Check(bres.ok && bres.has_syntax_error &&
                FindOutlineByName(bres.outline, "valid_before") != nullptr,
            "Broken C file sets hasSyntaxError=true while preserving valid_before outline");
}

// ----------------------------------------------------------------------------
// 2. CompileCommandsDb Cross-Machine Path Remapping
// ----------------------------------------------------------------------------
void RunCompileCommandsDbTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 2. CompileCommandsDb Cross-Machine Path Remapping ===\n";
    const std::string root = scratch + "/proj_ccdb";
    const std::string files_dir = scratch + "/sandbox_ccdb";

    WriteText(root + "/include/engine.hpp", "namespace engine { void run(); }\n");
    WriteText(root + "/src/engine.cpp", "#include \"engine.hpp\"\nnamespace engine { void run() {} }\n");
    WriteText(root + "/compile_commands.json",
              "[\n"
              "  {\n"
              "    \"directory\": \"/home/ci/build/myproj/build\",\n"
              "    \"command\": \"/usr/bin/clang++ -std=c++17 -DENABLE_LOG=1 -I/home/ci/build/myproj/include "
              "-o engine.o -MF engine.d -c /home/ci/build/myproj/src/engine.cpp\",\n"
              "    \"file\": \"/home/ci/build/myproj/src/engine.cpp\"\n"
              "  }\n"
              "]\n");

    CompileCommandsDb db;
    db.LoadReadOnly(root, files_dir);

    t.Check(db.HasCompileCommands(), "CompileCommandsDb loads compile_commands.json");
    t.Check(db.DetectedForeignPrefix() == "/home/ci/build/myproj",
            "CompileCommandsDb detects foreign CI prefix",
            "got=" + db.DetectedForeignPrefix());

    bool used_db = false;
    auto args = db.BuildClangArgsForFile("src/engine.cpp", true, &used_db);
    t.Check(used_db, "BuildClangArgsForFile matches remapped src/engine.cpp");

    bool has_remapped_inc = false;
    bool has_forbidden_flag = false;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i].find(root + "/include") != std::string::npos) {
            has_remapped_inc = true;
        }
        if (args[i] == "-o" || args[i] == "-MF" || args[i] == "-c" ||
            args[i] == "engine.o" || args[i] == "engine.d") {
            has_forbidden_flag = true;
        }
    }
    t.Check(has_remapped_inc, "Remapped -I points to real <temp_root>/include");
    t.Check(!has_forbidden_flag, "Output/depfile flags (-o/-MF/-c) are stripped");

    std::string resolved_hdr;
    bool inc_ok = db.ResolveProjectInclude("src/engine.cpp", "engine.hpp", false, resolved_hdr);
    t.Check(inc_ok && resolved_hdr == "include/engine.hpp",
            "ResolveProjectInclude resolves engine.hpp -> include/engine.hpp",
            "got=" + resolved_hdr);
}

// ----------------------------------------------------------------------------
// 3. AT-LANG-03 Scenario A: C++ With compile_commands.json
// ----------------------------------------------------------------------------
void RunCppScenarioATests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 3. AT-LANG-03 Scenario A: C++ With compile_commands.json ===\n";
    const std::string root = scratch + "/proj_cpp_a";
    const std::string files_dir = scratch + "/sandbox_cpp_a";
    const std::string pid = "proj_cpp_a";

    const std::string renderer_hpp =
        "#pragma once\n"
        "namespace engine {\n"
        "template<typename T>\n"
        "class Box {\n"
        "public:\n"
        "    T val;\n"
        "    Box(T v) : val(v) {}\n"
        "    T get() const { return val; }\n"
        "};\n"
        "class Base {\n"
        "public:\n"
        "    virtual void draw();\n"
        "};\n"
        "class Derived : public Base {\n"
        "public:\n"
        "    void draw() override;\n"
        "};\n"
        "int compute(int x);\n"
        "double compute(double x);\n"
        "}\n";

    const std::string renderer_cpp =
        "#include \"renderer.hpp\"\n"
        "namespace engine {\n"
        "void Base::draw() {}\n"
        "void Derived::draw() {\n"
        "    Box<int> b(42);\n"
        "    int x = b.get();\n"
        "    int a = compute(x);\n"
        "    double d = compute(1.5);\n"
        "}\n"
        "int compute(int value) { return value + 1; }\n"
        "double compute(double value) { return value + 0.5; }\n"
        "void dispatch(Base* ptr) {\n"
        "    ptr->draw();\n"
        "}\n"
        "}\n";

    WriteText(root + "/include/renderer.hpp", renderer_hpp);
    WriteText(root + "/src/renderer.cpp", renderer_cpp);
    WriteText(root + "/compile_commands.json",
              "[\n"
              "  {\n"
              "    \"directory\": \"/ci/ws/app/out\",\n"
              "    \"command\": \"clang++ -std=c++17 -I/ci/ws/app/include -c /ci/ws/app/src/renderer.cpp -o renderer.o\",\n"
              "    \"file\": \"/ci/ws/app/src/renderer.cpp\"\n"
              "  }\n"
              "]\n");

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_cpp_a", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 2, "C++ Scenario A indexed 2 files (.hpp + .cpp)");

    uint32_t l = 0, c = 0;

    // 1. .hpp declaration -> .cpp definition jump for Derived::draw
    FindLineCol(renderer_hpp, "void draw() override;", l, c);
    auto d_hdr_to_def = svc.QuerySemanticDefinition(pid, root, files_dir, "include/renderer.hpp", l, c + 5);
    t.Check(d_hdr_to_def.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_hdr_to_def.locations.size() == 1 &&
                d_hdr_to_def.locations[0].rel_path == "src/renderer.cpp" &&
                d_hdr_to_def.locations[0].line == 4,
            ".hpp Derived::draw declaration jumps to .cpp definition at line 4");

    // 2. Virtual method Base::draw QueryImplementation -> Derived::draw
    FindLineCol(renderer_hpp, "virtual void draw();", l, c);
    auto impl_draw = svc.QuerySemanticImplementation(pid, root, files_dir, "include/renderer.hpp", l, c + 13);
    t.Check(impl_draw.status == SemanticStatus::OK_SINGLE_TARGET &&
                impl_draw.locations.size() == 1 &&
                impl_draw.locations[0].rel_path == "src/renderer.cpp" &&
                impl_draw.locations[0].line == 4,
            "Base::draw QueryImplementation returns Derived::draw in src/renderer.cpp:4");

    // 3. Template Box<int> b(42); b.get() -> Box::get
    FindLineCol(renderer_cpp, "b.get()", l, c);
    auto d_box_get = svc.QuerySemanticDefinition(pid, root, files_dir, "src/renderer.cpp", l, c + 2);
    t.Check(d_box_get.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_box_get.locations.size() == 1 &&
                d_box_get.locations[0].rel_path == "include/renderer.hpp" &&
                d_box_get.locations[0].line == 8,
            "Template Box<int>::get() jumps to Box::get in include/renderer.hpp:8");

    // 4. Overload disambiguation: compute(x) (int) vs compute(1.5) (double)
    FindLineCol(renderer_cpp, "compute(x)", l, c);
    auto d_comp_i = svc.QuerySemanticDefinition(pid, root, files_dir, "src/renderer.cpp", l, c);
    t.Check(d_comp_i.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_comp_i.locations.size() == 1 &&
                d_comp_i.locations[0].line == 10,
            "Overload compute(x) (int) jumps to int compute(int value) at line 10");

    FindLineCol(renderer_cpp, "compute(1.5)", l, c);
    auto d_comp_d = svc.QuerySemanticDefinition(pid, root, files_dir, "src/renderer.cpp", l, c);
    t.Check(d_comp_d.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_comp_d.locations.size() == 1 &&
                d_comp_d.locations[0].line == 11,
            "Overload compute(1.5) (double) jumps to double compute(double value) at line 11");

    // 5. USR-exact QueryReferences on compute(int) -> ONLY compute(x), NOT compute(1.5)
    FindLineCol(renderer_cpp, "int compute(int value)", l, c);
    auto refs_int = svc.QuerySemanticReferences(pid, root, files_dir, "src/renderer.cpp", l, c + 4);
    t.Check(refs_int.status == SemanticStatus::OK_REFERENCES_LIST &&
                refs_int.locations.size() == 1 &&
                refs_int.locations[0].line == 7,
            "QueryReferences on int compute(int) returns ONLY compute(x) at line 7 (0 double overload hits)",
            "got=" + std::to_string(refs_int.locations.size()));
}

// ----------------------------------------------------------------------------
// 4. AT-LANG-03 Scenario B: C++ Without compile_commands.json (Heuristic -I)
// ----------------------------------------------------------------------------
void RunCppScenarioBTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 4. AT-LANG-03 Scenario B: C++ Without compile_commands.json ===\n";
    const std::string root = scratch + "/proj_cpp_b";
    const std::string files_dir = scratch + "/sandbox_cpp_b";
    const std::string pid = "proj_cpp_b";

    const std::string math_hpp =
        "#pragma once\n"
        "struct Vec2 {\n"
        "    float x;\n"
        "    float y;\n"
        "    float lengthSq() const;\n"
        "};\n";
    const std::string math_cpp =
        "#include \"math_vec.hpp\"\n"
        "float Vec2::lengthSq() const {\n"
        "    return x * x + y * y;\n"
        "}\n"
        "float eval(const Vec2& v) {\n"
        "    return v.lengthSq() + v.x;\n"
        "}\n";

    WriteText(root + "/include/math_vec.hpp", math_hpp);
    WriteText(root + "/src/math_vec.cpp", math_cpp);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_cpp_b", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 2, "C++ Scenario B (no compile_commands.json) indexed 2 files");

    uint32_t l = 0, c = 0;
    FindLineCol(math_hpp, "float lengthSq() const;", l, c);
    auto d_hdr = svc.QuerySemanticDefinition(pid, root, files_dir, "include/math_vec.hpp", l, c + 6);
    t.Check(d_hdr.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_hdr.locations.size() == 1 &&
                d_hdr.locations[0].rel_path == "src/math_vec.cpp" &&
                d_hdr.locations[0].line == 2,
            "Heuristic -I project resolves Vec2::lengthSq decl -> def");

    FindLineCol(math_cpp, "v.lengthSq()", l, c);
    auto d_call = svc.QuerySemanticDefinition(pid, root, files_dir, "src/math_vec.cpp", l, c + 2);
    t.Check(d_call.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_call.locations.size() == 1 &&
                d_call.locations[0].rel_path == "src/math_vec.cpp" &&
                d_call.locations[0].line == 2,
            "v.lengthSq() resolves to Vec2::lengthSq definition");

    FindLineCol(math_hpp, "float x;", l, c);
    auto refs_x = svc.QuerySemanticReferences(pid, root, files_dir, "include/math_vec.hpp", l, c + 6);
    t.Check(refs_x.status == SemanticStatus::OK_REFERENCES_LIST &&
                refs_x.locations.size() == 3, // x * x (2) + v.x (1)
            "Vec2::x Find References resolves inside method and v.x across files (3 refs)",
            "got=" + std::to_string(refs_x.locations.size()));
}

// ----------------------------------------------------------------------------
// 5. AT-LANG-03 Honest Missing External Header & Stdlib Boundaries
// ----------------------------------------------------------------------------
void RunCppHonestBoundaryTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 5. AT-LANG-03 Honest Missing Compile Context & Stdlib Boundary ===\n";
    const std::string root = scratch + "/proj_cpp_bound";
    const std::string files_dir = scratch + "/sandbox_cpp_bound";
    const std::string pid = "proj_cpp_bound";

    const std::string unrelated_hpp =
        "#pragma once\n"
        "struct Unrelated {\n"
        "    void doMagic() {}\n"
        "};\n";
    const std::string widget_cpp =
        "#include <vector>\n"
        "#include <third_party_missing.h>\n"
        "// CommentToken\n"
        "void test_missing() {\n"
        "    std::vector<int> nums;\n"
        "    MissingExternalWidget w;\n"
        "    w.doMagic();\n"
        "    const char* s = \"StringToken\";\n"
        "}\n";

    WriteText(root + "/src/unrelated.hpp", unrelated_hpp);
    WriteText(root + "/src/widget.cpp", widget_cpp);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_cpp_bound", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 2, "Boundary project indexed 2 files");

    uint32_t l = 0, c = 0;

    // 1. MissingExternalWidget -> MISSING_COMPILE_CONTEXT
    FindLineCol(widget_cpp, "MissingExternalWidget w;", l, c);
    auto d_type = svc.QuerySemanticDefinition(pid, root, files_dir, "src/widget.cpp", l, c);
    t.Check(d_type.status == SemanticStatus::MISSING_COMPILE_CONTEXT &&
                d_type.user_hint_message == "缺少编译配置或外部头文件，无法确定该符号语义目标" &&
                d_type.locations.empty(),
            "MissingExternalWidget returns MISSING_COMPILE_CONTEXT with exact message");

    // 2. w.doMagic() -> MISSING_COMPILE_CONTEXT (NEVER jumps to Unrelated::doMagic!)
    FindLineCol(widget_cpp, "w.doMagic()", l, c);
    auto d_magic = svc.QuerySemanticDefinition(pid, root, files_dir, "src/widget.cpp", l, c + 2);
    t.Check(d_magic.status == SemanticStatus::MISSING_COMPILE_CONTEXT &&
                d_magic.user_hint_message == "缺少编译配置或外部头文件，无法确定该符号语义目标" &&
                d_magic.locations.empty(),
            "w.doMagic() returns MISSING_COMPILE_CONTEXT (zero fallback to Unrelated::doMagic)");

    auto r_magic = svc.QuerySemanticReferences(pid, root, files_dir, "src/widget.cpp", l, c + 2);
    t.Check(r_magic.status == SemanticStatus::MISSING_COMPILE_CONTEXT && r_magic.locations.empty(),
            "QueryReferences on w.doMagic() returns MISSING_COMPILE_CONTEXT");

    // 3. std::vector -> EXTERNAL_DEPENDENCY_NO_SOURCE
    FindLineCol(widget_cpp, "std::vector", l, c);
    auto d_std = svc.QuerySemanticDefinition(pid, root, files_dir, "src/widget.cpp", l, c + 5);
    t.Check(d_std.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE && d_std.locations.empty(),
            "std::vector returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    // 4. Comment & string literal -> NOT_A_SYMBOL_TOKEN
    FindLineCol(widget_cpp, "CommentToken", l, c);
    auto d_cmt = svc.QuerySemanticDefinition(pid, root, files_dir, "src/widget.cpp", l, c);
    t.Check(d_cmt.status == SemanticStatus::NOT_A_SYMBOL_TOKEN, "Comment returns NOT_A_SYMBOL_TOKEN");

    FindLineCol(widget_cpp, "StringToken", l, c);
    auto d_str = svc.QuerySemanticDefinition(pid, root, files_dir, "src/widget.cpp", l, c);
    t.Check(d_str.status == SemanticStatus::NOT_A_SYMBOL_TOKEN, "String literal returns NOT_A_SYMBOL_TOKEN");
}

// ----------------------------------------------------------------------------
// 6. AT-LANG-08: C Language Struct-Field Isolation, Static Isolation & Macros
// ----------------------------------------------------------------------------
void RunCLangIsolationTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 6. AT-LANG-08: C Struct-Field, Static & Macro Isolation ===\n";
    const std::string root = scratch + "/proj_c_iso";
    const std::string files_dir = scratch + "/sandbox_c_iso";
    const std::string pid = "proj_c_iso";

    const std::string net_h =
        "#ifndef NET_H\n"
        "#define NET_H\n"
        "#define MAX_BUF_SIZE 1024\n"
        "struct PacketA {\n"
        "    int len;\n"
        "};\n"
        "struct PacketB {\n"
        "    int len;\n"
        "};\n"
        "int net_send(int fd, const char* buf, int len);\n"
        "#endif\n";

    const std::string net_c =
        "#include \"net.h\"\n"
        "int net_send(int fd, const char* buf, int count) {\n"
        "    char tmp[MAX_BUF_SIZE];\n"
        "    (void)tmp;\n"
        "    (void)fd;\n"
        "    (void)buf;\n"
        "    return count;\n"
        "}\n"
        "int inspect_packets(struct PacketA* a, struct PacketB* b) {\n"
        "    int x = a->len;\n"
        "    int y = b->len;\n"
        "    return x + y + MAX_BUF_SIZE;\n"
        "}\n";

    const std::string file1_c =
        "#include \"net.h\"\n"
        "static void helper(void) {\n"
        "    net_send(1, \"ok\", 2);\n"
        "}\n"
        "void run1(void) {\n"
        "    helper();\n"
        "}\n";

    const std::string file2_c =
        "static void helper(void) {\n"
        "    int z = 1;\n"
        "    (void)z;\n"
        "}\n"
        "void run2(void) {\n"
        "    helper();\n"
        "}\n";

    WriteText(root + "/include/net.h", net_h);
    WriteText(root + "/src/net.c", net_c);
    WriteText(root + "/src/file1.c", file1_c);
    WriteText(root + "/src/file2.c", file2_c);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_c_iso", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 4, "C isolation project indexed 4 files (.h + 3 .c)");

    uint32_t l = 0, c = 0;

    // 1. .h prototype <-> .c function definition jump
    FindLineCol(net_h, "int net_send(", l, c);
    auto d_proto = svc.QuerySemanticDefinition(pid, root, files_dir, "include/net.h", l, c + 4);
    t.Check(d_proto.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_proto.locations.size() == 1 &&
                d_proto.locations[0].rel_path == "src/net.c" &&
                d_proto.locations[0].line == 2,
            "net.h net_send prototype jumps to src/net.c:2 definition");

    FindLineCol(file1_c, "net_send(1", l, c);
    auto d_call = svc.QuerySemanticDefinition(pid, root, files_dir, "src/file1.c", l, c);
    t.Check(d_call.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_call.locations.size() == 1 &&
                d_call.locations[0].rel_path == "src/net.c" &&
                d_call.locations[0].line == 2,
            "net_send call in file1.c jumps to src/net.c:2 definition");

    // 2. #define MAX_BUF_SIZE jump & references
    FindLineCol(net_c, "MAX_BUF_SIZE]", l, c);
    auto d_mac = svc.QuerySemanticDefinition(pid, root, files_dir, "src/net.c", l, c);
    t.Check(d_mac.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_mac.locations.size() == 1 &&
                d_mac.locations[0].rel_path == "include/net.h" &&
                d_mac.locations[0].line == 3,
            "MAX_BUF_SIZE jumps to #define in include/net.h:3");

    FindLineCol(net_h, "MAX_BUF_SIZE 1024", l, c);
    auto r_mac = svc.QuerySemanticReferences(pid, root, files_dir, "include/net.h", l, c);
    t.Check(r_mac.status == SemanticStatus::OK_REFERENCES_LIST && r_mac.locations.size() == 2,
            "MAX_BUF_SIZE Find References returns exact 2 usages in src/net.c",
            "got=" + std::to_string(r_mac.locations.size()));

    // 3. PacketA::len vs PacketB::len isolation
    FindLineCol(net_c, "a->len", l, c);
    auto d_alen = svc.QuerySemanticDefinition(pid, root, files_dir, "src/net.c", l, c + 3);
    t.Check(d_alen.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_alen.locations.size() == 1 &&
                d_alen.locations[0].rel_path == "include/net.h" &&
                d_alen.locations[0].line == 5,
            "a->len jumps strictly to PacketA::len (include/net.h:5)");

    auto r_alen = svc.QuerySemanticReferences(pid, root, files_dir, "src/net.c", l, c + 3);
    t.Check(r_alen.status == SemanticStatus::OK_REFERENCES_LIST &&
                r_alen.locations.size() == 1 &&
                r_alen.locations[0].line == 10,
            "QueryReferences on a->len returns ONLY PacketA::len (0 PacketB::len hits!)",
            "got=" + std::to_string(r_alen.locations.size()));

    FindLineCol(net_c, "b->len", l, c);
    auto d_blen = svc.QuerySemanticDefinition(pid, root, files_dir, "src/net.c", l, c + 3);
    t.Check(d_blen.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_blen.locations.size() == 1 &&
                d_blen.locations[0].rel_path == "include/net.h" &&
                d_blen.locations[0].line == 8,
            "b->len jumps strictly to PacketB::len (include/net.h:8)");

    // 4. static void helper(void) file-scope isolation
    FindLineCol(file1_c, "helper();", l, c);
    auto d_h1 = svc.QuerySemanticDefinition(pid, root, files_dir, "src/file1.c", l, c);
    t.Check(d_h1.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_h1.locations.size() == 1 &&
                d_h1.locations[0].rel_path == "src/file1.c" &&
                d_h1.locations[0].line == 2,
            "helper() in file1.c jumps strictly to file1.c:2 (never file2.c)");

    FindLineCol(file1_c, "static void helper", l, c);
    auto r_h1 = svc.QuerySemanticReferences(pid, root, files_dir, "src/file1.c", l, c + 12);
    bool any_file2 = false;
    for (const auto& loc : r_h1.locations) {
        if (loc.rel_path == "src/file2.c") any_file2 = true;
    }
    t.Check(r_h1.status == SemanticStatus::OK_REFERENCES_LIST &&
                r_h1.locations.size() == 1 &&
                r_h1.locations[0].rel_path == "src/file1.c" &&
                !any_file2,
            "file1.c static helper Find References contains 0 entries from file2.c");

    FindLineCol(file2_c, "helper();", l, c);
    auto d_h2 = svc.QuerySemanticDefinition(pid, root, files_dir, "src/file2.c", l, c);
    t.Check(d_h2.status == SemanticStatus::OK_SINGLE_TARGET &&
                d_h2.locations.size() == 1 &&
                d_h2.locations[0].rel_path == "src/file2.c" &&
                d_h2.locations[0].line == 1,
            "helper() in file2.c jumps strictly to file2.c:1");
}

// ----------------------------------------------------------------------------
// 7. AT-NFR-01 Zero-Write Audit on C/C++ Project Root
// ----------------------------------------------------------------------------
void RunZeroWriteAuditTest(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 7. AT-NFR-01 Zero-Write Audit on Project Root ===\n";
    const std::string root = scratch + "/proj_nfr";
    const std::string files_dir = scratch + "/sandbox_nfr";
    const std::string pid = "proj_nfr_1";

    WriteText(root + "/include/api.h", "int api_add(int a, int b);\n");
    WriteText(root + "/src/api.c", "#include \"api.h\"\nint api_add(int a, int b) { return a + b; }\n");
    WriteText(root + "/compile_commands.json",
              "[{\"directory\":\"/ci/proj/build\",\"command\":\"clang -I/ci/proj/include -c /ci/proj/src/api.c\",\"file\":\"/ci/proj/src/api.c\"}]\n");

    std::map<std::string, FileSnap> before;
    CollectTreeSnapshot(root, "", before);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_nfr", pid, root, files_dir, true);
    auto d = svc.QuerySemanticDefinition(pid, root, files_dir, "include/api.h", 1, 4);
    auto r = svc.QuerySemanticReferences(pid, root, files_dir, "src/api.c", 2, 4);
    auto s = svc.SearchProjectSymbols(pid, files_dir, "api_add", true, 20);

    std::map<std::string, FileSnap> after;
    CollectTreeSnapshot(root, "", after);

    t.Check(idx.ok && d.status == SemanticStatus::OK_SINGLE_TARGET &&
                r.status == SemanticStatus::OK_REFERENCES_LIST && s.ok,
            "Audit project index & queries succeeded");
    t.Check(before == after && before.size() == 5,
            "AT-NFR-01: Project root has 0 created, modified, or deleted files",
            "before=" + std::to_string(before.size()) + " after=" + std::to_string(after.size()));
    t.Check(codereader::fs::PathExists(files_dir + "/indexes/" + pid + ".db"),
            "Index database written strictly inside <filesDir>/indexes/");
}

} // namespace

int main() {
    std::string scratch = "/tmp/codereader_m5_tests_" + std::to_string(::getpid());
    codereader::fs::RemoveAllRecursive(scratch);
    codereader::fs::MkdirRecursive(scratch);

    TestRunner t;
    RunCCppL1L2Tests(t, scratch);
    RunCompileCommandsDbTests(t, scratch);
    RunCppScenarioATests(t, scratch);
    RunCppScenarioBTests(t, scratch);
    RunCppHonestBoundaryTests(t, scratch);
    RunCLangIsolationTests(t, scratch);
    RunZeroWriteAuditTest(t, scratch);

    codereader::fs::RemoveAllRecursive(scratch);

    std::cout << "\nSummary: " << t.passed << " passed, " << t.failed << " failed\n";
    return (t.failed == 0) ? 0 : 1;
}
