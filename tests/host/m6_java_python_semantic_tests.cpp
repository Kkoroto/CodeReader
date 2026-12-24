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
#include "semantic/semantic_service.h"
#include "text/document_buffer.h"

namespace {

using codereader::parser::OutlineNode;
using codereader::parser::ParsedSyntaxData;
using codereader::parser::SyntaxTokenKind;
using codereader::parser::TreeSitterEngine;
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
    uint32_t& out_col) {
    size_t spos = content.find(snippet);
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

bool HasLocationRelPath(const std::vector<SemanticLocation>& locs, const std::string& rel_path) {
    for (const auto& loc : locs) {
        if (loc.rel_path == rel_path) return true;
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
// 1. Tree-sitter Java & Python L1 Highlighting / L2 Outline / Folds / Fault Tolerance
// ----------------------------------------------------------------------------
void RunJavaPythonL1L2Tests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 1. Tree-sitter Java & Python L1/L2 Syntax Tests ===\n";
    auto& reg = DocumentBufferRegistry::Instance();

    // 1a. Java valid source
    const std::string java_path = scratch + "/DemoService.java";
    const std::string java_src =
        "// Service contract\n"
        "package com.demo;\n"
        "public interface RunnableTask {\n"
        "    void execute();\n"
        "}\n"
        "public class DemoService implements RunnableTask {\n"
        "    private int count = 10;\n"
        "    @Override\n"
        "    public void execute() {\n"
        "        String msg = \"ok\";\n"
        "        boolean active = true;\n"
        "    }\n"
        "}\n";
    WriteText(java_path, java_src);
    reg.OpenDocument("m6:java_ok", java_path);
    auto jdoc = reg.GetDocument("m6:java_ok");
    auto jres = TreeSitterEngine::ParseDocument(jdoc, "m6:java_ok", "DemoService.java");
    auto jsyn = jdoc ? jdoc->GetParsedSyntax() : nullptr;

    t.Check(jres.ok && jres.language == "JAVA" && !jres.has_syntax_error && jsyn != nullptr,
            "Java file parses cleanly with Tree-sitter JAVA");
    t.Check(jsyn &&
                LineHasTokenKindAtText(*jsyn, jdoc->GetLineUtf8(0), 0, "Service", SyntaxTokenKind::COMMENT) &&
                LineHasTokenKindAtText(*jsyn, jdoc->GetLineUtf8(2), 2, "interface", SyntaxTokenKind::KEYWORD) &&
                LineHasTokenKindAtText(*jsyn, jdoc->GetLineUtf8(2), 2, "RunnableTask", SyntaxTokenKind::TYPE) &&
                LineHasTokenKindAtText(*jsyn, jdoc->GetLineUtf8(3), 3, "execute", SyntaxTokenKind::FUNCTION) &&
                LineHasTokenKindAtText(*jsyn, jdoc->GetLineUtf8(6), 6, "count", SyntaxTokenKind::PROPERTY_OR_KEY) &&
                LineHasTokenKindAtText(*jsyn, jdoc->GetLineUtf8(7), 7, "@Override", SyntaxTokenKind::ANNOTATION) &&
                LineHasTokenKindAtText(*jsyn, jdoc->GetLineUtf8(9), 9, "\"ok\"", SyntaxTokenKind::STRING) &&
                LineHasTokenKindAtText(*jsyn, jdoc->GetLineUtf8(10), 10, "true", SyntaxTokenKind::BOOL_OR_NULL),
            "Java L1 classifies comment, keyword, interface/class type, method, field, annotation, string, and bool");

    const OutlineNode* j_iface = FindOutlineByName(jres.outline, "RunnableTask");
    const OutlineNode* j_iface_m = j_iface ? FindOutlineByName(j_iface->children, "execute") : nullptr;
    const OutlineNode* j_cls = FindOutlineByName(jres.outline, "DemoService");
    const OutlineNode* j_fld = j_cls ? FindOutlineByName(j_cls->children, "count") : nullptr;
    const OutlineNode* j_mth = j_cls ? FindOutlineByName(j_cls->children, "execute") : nullptr;
    t.Check(j_iface && j_iface->kind == "INTERFACE" && j_iface_m && j_iface_m->kind == "METHOD" &&
                j_cls && j_cls->kind == "CLASS" && j_fld && j_fld->kind == "FIELD" &&
                j_mth && j_mth->kind == "METHOD",
            "Java L2 outline builds interface -> method and class -> field/method hierarchy");
    t.Check(jres.fold_ranges.size() >= 3, "Java L2 produces fold ranges for interface/class/method");

    // 1b. Java broken-syntax tolerance
    const std::string broken_java_path = scratch + "/Broken.java";
    const std::string broken_java_src =
        "public class ValidBefore {\n"
        "    public void ok() {}\n"
        "}\n"
        "public class Broken {\n"
        "    public void bad( {\n"
        "        int x = ;\n";
    WriteText(broken_java_path, broken_java_src);
    reg.OpenDocument("m6:java_broken", broken_java_path);
    auto bjdoc = reg.GetDocument("m6:java_broken");
    auto bjres = TreeSitterEngine::ParseDocument(bjdoc, "m6:java_broken", "Broken.java");
    t.Check(bjres.ok && bjres.has_syntax_error &&
                FindOutlineByName(bjres.outline, "ValidBefore") != nullptr,
            "Broken Java file sets hasSyntaxError=true while preserving ValidBefore outline");

    // 1c. Python valid source
    const std::string py_path = scratch + "/demo_service.py";
    const std::string py_src =
        "# Service implementation\n"
        "def helper(limit: int) -> bool:\n"
        "    return limit > 0\n"
        "\n"
        "class Worker:\n"
        "    @staticmethod\n"
        "    def run(flag: bool) -> str:\n"
        "        count = 42\n"
        "        ok = True\n"
        "        return \"done\"\n";
    WriteText(py_path, py_src);
    reg.OpenDocument("m6:py_ok", py_path);
    auto pdoc = reg.GetDocument("m6:py_ok");
    auto pres = TreeSitterEngine::ParseDocument(pdoc, "m6:py_ok", "demo_service.py");
    auto psyn = pdoc ? pdoc->GetParsedSyntax() : nullptr;

    t.Check(pres.ok && pres.language == "PYTHON" && !pres.has_syntax_error && psyn != nullptr,
            "Python file parses cleanly with Tree-sitter PYTHON");
    t.Check(psyn &&
                LineHasTokenKindAtText(*psyn, pdoc->GetLineUtf8(0), 0, "Service", SyntaxTokenKind::COMMENT) &&
                LineHasTokenKindAtText(*psyn, pdoc->GetLineUtf8(1), 1, "def", SyntaxTokenKind::KEYWORD) &&
                LineHasTokenKindAtText(*psyn, pdoc->GetLineUtf8(1), 1, "helper", SyntaxTokenKind::FUNCTION) &&
                LineHasTokenKindAtText(*psyn, pdoc->GetLineUtf8(4), 4, "Worker", SyntaxTokenKind::TYPE) &&
                LineHasTokenKindAtText(*psyn, pdoc->GetLineUtf8(5), 5, "@staticmethod", SyntaxTokenKind::ANNOTATION) &&
                LineHasTokenKindAtText(*psyn, pdoc->GetLineUtf8(6), 6, "run", SyntaxTokenKind::FUNCTION) &&
                LineHasTokenKindAtText(*psyn, pdoc->GetLineUtf8(7), 7, "42", SyntaxTokenKind::NUMBER) &&
                LineHasTokenKindAtText(*psyn, pdoc->GetLineUtf8(8), 8, "True", SyntaxTokenKind::BOOL_OR_NULL) &&
                LineHasTokenKindAtText(*psyn, pdoc->GetLineUtf8(9), 9, "\"done\"", SyntaxTokenKind::STRING),
            "Python L1 classifies comment, keyword, function/method, class type, decorator, number, bool, and string");

    const OutlineNode* py_fn = FindOutlineByName(pres.outline, "helper");
    const OutlineNode* py_cls = FindOutlineByName(pres.outline, "Worker");
    const OutlineNode* py_mth = py_cls ? FindOutlineByName(py_cls->children, "run") : nullptr;
    t.Check(py_fn && py_fn->kind == "FUNCTION" &&
                py_cls && py_cls->kind == "CLASS" &&
                py_mth && py_mth->kind == "METHOD",
            "Python L2 outline builds top-level function and class -> method hierarchy");
    t.Check(pres.fold_ranges.size() >= 3, "Python L2 produces fold ranges for function/class/method");

    // 1d. Python broken-syntax tolerance
    const std::string broken_py_path = scratch + "/broken.py";
    const std::string broken_py_src =
        "def valid_before(x: int) -> int:\n"
        "    return x + 1\n"
        "\n"
        "def broken_fn(:\n"
        "    y = \n";
    WriteText(broken_py_path, broken_py_src);
    reg.OpenDocument("m6:py_broken", broken_py_path);
    auto bpdoc = reg.GetDocument("m6:py_broken");
    auto bpres = TreeSitterEngine::ParseDocument(bpdoc, "m6:py_broken", "broken.py");
    t.Check(bpres.ok && bpres.has_syntax_error &&
                FindOutlineByName(bpres.outline, "valid_before") != nullptr,
            "Broken Python file sets hasSyntaxError=true while preserving valid_before outline");
}

// ----------------------------------------------------------------------------
// 2. AT-LANG-07: Java Golden Project Semantic Tests
// ----------------------------------------------------------------------------
void RunJavaGoldenTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 2. AT-LANG-07: Java Golden Project Semantic Tests ===\n";
    const std::string root = scratch + "/proj_java";
    const std::string files_dir = scratch + "/sandbox_java";
    const std::string pid = "proj_java";

    const std::string runner_java =
        "package com.game.core;\n"
        "public interface Runner {\n"
        "    void execute();\n"
        "}\n";

    const std::string fast_runner_java =
        "package com.game.impl;\n"
        "import com.game.core.Runner;\n"
        "public class FastRunner implements Runner {\n"
        "    @Override\n"
        "    public void execute() {\n"
        "        int speed = 100;\n"
        "    }\n"
        "}\n";

    const std::string safe_runner_java =
        "package com.game.impl;\n"
        "import com.game.core.Runner;\n"
        "public class SafeRunner implements Runner {\n"
        "    @Override\n"
        "    public void execute() {\n"
        "        int guard = 1;\n"
        "    }\n"
        "}\n";

    const std::string math_util_java =
        "package com.game.util;\n"
        "public class MathUtil {\n"
        "    public static int compute(int x) {\n"
        "        return x + 1;\n"
        "    }\n"
        "    public static double compute(double x) {\n"
        "        return x + 0.5;\n"
        "    }\n"
        "}\n";

    const std::string other_java =
        "package com.game.other;\n"
        "public class Other {\n"
        "    public void execute() {}\n"
        "}\n";

    const std::string main_app_java =
        "package com.game.app;\n"
        "import com.game.core.Runner;\n"
        "import com.game.impl.*;\n"
        "import static com.game.util.MathUtil.compute;\n"
        "import com.game.other.Other;\n"
        "import java.util.List;\n"
        "// CommentToken\n"
        "public class MainApp {\n"
        "    public void runAll() {\n"
        "        Runner r = new FastRunner();\n"
        "        r.execute();\n"
        "        SafeRunner sr = new SafeRunner();\n"
        "        sr.execute();\n"
        "        int iv = compute(1);\n"
        "        double dv = compute(1.5);\n"
        "        List<String> items = null;\n"
        "        Other o = new Other();\n"
        "        o.execute();\n"
        "        String label = \"StringToken\";\n"
        "    }\n"
        "}\n";

    WriteText(root + "/src/main/java/com/game/core/Runner.java", runner_java);
    WriteText(root + "/src/main/java/com/game/impl/FastRunner.java", fast_runner_java);
    WriteText(root + "/src/main/java/com/game/impl/SafeRunner.java", safe_runner_java);
    WriteText(root + "/src/main/java/com/game/util/MathUtil.java", math_util_java);
    WriteText(root + "/src/main/java/com/game/other/Other.java", other_java);
    WriteText(root + "/src/main/java/com/game/app/MainApp.java", main_app_java);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_java", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 6,
            "Java golden project indexed 6 .java files",
            "total_files=" + std::to_string(idx.total_files));

    uint32_t l = 0, c = 0;

    // 1. Runner QueryImplementation -> exact 2 implementations (FastRunner, SafeRunner)
    FindTokenInSnippet(runner_java, "public interface Runner", "Runner", l, c);
    auto impl_runner = svc.QuerySemanticImplementation(
        pid, root, files_dir, "src/main/java/com/game/core/Runner.java", l, c);
    t.Check(impl_runner.status == SemanticStatus::OK_MULTIPLE_CANDIDATES &&
                impl_runner.locations.size() == 2 &&
                HasLocationRelPath(impl_runner.locations, "src/main/java/com/game/impl/FastRunner.java") &&
                HasLocationRelPath(impl_runner.locations, "src/main/java/com/game/impl/SafeRunner.java"),
            "Runner QueryImplementation returns exact 2 implementations (FastRunner & SafeRunner)",
            "count=" + std::to_string(impl_runner.locations.size()));

    // 2. Runner.execute() QueryImplementation -> exact 2 overriding methods
    FindTokenInSnippet(runner_java, "void execute();", "execute", l, c);
    auto impl_exec = svc.QuerySemanticImplementation(
        pid, root, files_dir, "src/main/java/com/game/core/Runner.java", l, c);
    t.Check(impl_exec.status == SemanticStatus::OK_MULTIPLE_CANDIDATES &&
                impl_exec.locations.size() == 2 &&
                HasLocationAt(impl_exec.locations, "src/main/java/com/game/impl/FastRunner.java", 5) &&
                HasLocationAt(impl_exec.locations, "src/main/java/com/game/impl/SafeRunner.java", 5),
            "Runner.execute() QueryImplementation returns exact 2 overriding methods",
            "count=" + std::to_string(impl_exec.locations.size()));

    // 3. Explicit import jump (Runner)
    FindTokenInSnippet(main_app_java, "Runner r =", "Runner", l, c);
    auto def_runner = svc.QuerySemanticDefinition(
        pid, root, files_dir, "src/main/java/com/game/app/MainApp.java", l, c);
    t.Check(def_runner.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_runner.locations.size() == 1 &&
                def_runner.locations[0].rel_path == "src/main/java/com/game/core/Runner.java" &&
                def_runner.locations[0].line == 2,
            "Explicit import Runner jumps to Runner.java:2");

    // 4. Wildcard import jump (FastRunner & SafeRunner via com.game.impl.*)
    FindTokenInSnippet(main_app_java, "new FastRunner()", "FastRunner", l, c);
    auto def_fast = svc.QuerySemanticDefinition(
        pid, root, files_dir, "src/main/java/com/game/app/MainApp.java", l, c);
    t.Check(def_fast.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_fast.locations.size() == 1 &&
                def_fast.locations[0].rel_path == "src/main/java/com/game/impl/FastRunner.java" &&
                def_fast.locations[0].line == 3,
            "Wildcard import FastRunner jumps to FastRunner.java:3");

    FindTokenInSnippet(main_app_java, "SafeRunner sr =", "SafeRunner", l, c);
    auto def_safe = svc.QuerySemanticDefinition(
        pid, root, files_dir, "src/main/java/com/game/app/MainApp.java", l, c);
    t.Check(def_safe.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_safe.locations.size() == 1 &&
                def_safe.locations[0].rel_path == "src/main/java/com/game/impl/SafeRunner.java" &&
                def_safe.locations[0].line == 3,
            "Wildcard import SafeRunner jumps to SafeRunner.java:3");

    // 5. Static import & overload disambiguation: compute(1) vs compute(1.5)
    FindTokenInSnippet(main_app_java, "compute(1)", "compute", l, c);
    auto def_comp_int = svc.QuerySemanticDefinition(
        pid, root, files_dir, "src/main/java/com/game/app/MainApp.java", l, c);
    t.Check(def_comp_int.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_comp_int.locations.size() == 1 &&
                def_comp_int.locations[0].rel_path == "src/main/java/com/game/util/MathUtil.java" &&
                def_comp_int.locations[0].line == 3,
            "Static import compute(1) jumps to int compute(int x) at MathUtil.java:3");

    FindTokenInSnippet(main_app_java, "compute(1.5)", "compute", l, c);
    auto def_comp_dbl = svc.QuerySemanticDefinition(
        pid, root, files_dir, "src/main/java/com/game/app/MainApp.java", l, c);
    t.Check(def_comp_dbl.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_comp_dbl.locations.size() == 1 &&
                def_comp_dbl.locations[0].rel_path == "src/main/java/com/game/util/MathUtil.java" &&
                def_comp_dbl.locations[0].line == 6,
            "Static import compute(1.5) jumps to double compute(double x) at MathUtil.java:6");

    // 6. Cross-package QueryReferences on Runner.execute -> ONLY r.execute() (0 Other.execute contamination)
    FindTokenInSnippet(runner_java, "void execute();", "execute", l, c);
    auto refs_runner_exec = svc.QuerySemanticReferences(
        pid, root, files_dir, "src/main/java/com/game/core/Runner.java", l, c);
    bool has_other_contamination = false;
    bool has_r_exec = false;
    for (const auto& loc : refs_runner_exec.locations) {
        if (loc.rel_path == "src/main/java/com/game/app/MainApp.java") {
            if (loc.line == 11) has_r_exec = true;
            if (loc.line == 18) has_other_contamination = true;
        }
    }
    t.Check(refs_runner_exec.status == SemanticStatus::OK_REFERENCES_LIST &&
                has_r_exec && !has_other_contamination,
            "Runner.execute QueryReferences returns r.execute() with 0 Other.execute contamination",
            "count=" + std::to_string(refs_runner_exec.locations.size()));

    // 7. External JDK type (java.util.List / List) -> EXTERNAL_DEPENDENCY_NO_SOURCE
    FindTokenInSnippet(main_app_java, "List<String>", "List", l, c);
    auto def_list = svc.QuerySemanticDefinition(
        pid, root, files_dir, "src/main/java/com/game/app/MainApp.java", l, c);
    t.Check(def_list.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE && def_list.locations.empty(),
            "java.util.List returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    FindTokenInSnippet(main_app_java, "import java.util.List;", "List", l, c);
    auto def_import_list = svc.QuerySemanticDefinition(
        pid, root, files_dir, "src/main/java/com/game/app/MainApp.java", l, c);
    t.Check(def_import_list.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE &&
                def_import_list.locations.empty(),
            "import java.util.List returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    // 8. Comment & string literal -> NOT_A_SYMBOL_TOKEN
    FindLineCol(main_app_java, "CommentToken", l, c);
    auto def_cmt = svc.QuerySemanticDefinition(
        pid, root, files_dir, "src/main/java/com/game/app/MainApp.java", l, c);
    t.Check(def_cmt.status == SemanticStatus::NOT_A_SYMBOL_TOKEN, "Java comment returns NOT_A_SYMBOL_TOKEN");

    FindLineCol(main_app_java, "StringToken", l, c);
    auto def_str = svc.QuerySemanticDefinition(
        pid, root, files_dir, "src/main/java/com/game/app/MainApp.java", l, c);
    t.Check(def_str.status == SemanticStatus::NOT_A_SYMBOL_TOKEN, "Java string literal returns NOT_A_SYMBOL_TOKEN");
}

// ----------------------------------------------------------------------------
// 3. AT-LANG-06: Python Golden Project Semantic Tests
// ----------------------------------------------------------------------------
void RunPythonGoldenTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 3. AT-LANG-06: Python Golden Project Semantic Tests ===\n";
    const std::string root = scratch + "/proj_python";
    const std::string files_dir = scratch + "/sandbox_python";
    const std::string pid = "proj_python";

    const std::string init_py = "\"\"\"Root package.\"\"\"\n";
    const std::string models_py =
        "class User:\n"
        "    def __init__(self, name: str) -> None:\n"
        "        self.name: str = name\n";

    const std::string base_py =
        "from .models import User\n"
        "\n"
        "class BaseService:\n"
        "    def exec(self) -> User:\n"
        "        return User(\"base\")\n";

    const std::string service_py =
        "from .base import BaseService\n"
        "from .models import User\n"
        "\n"
        "class AuthService(BaseService):\n"
        "    def __init__(self, token: str) -> None:\n"
        "        self.token: str = token\n"
        "\n"
        "    def exec(self) -> User:\n"
        "        return User(self.token)\n";

    const std::string other_py =
        "class Unrelated:\n"
        "    def exec(self):\n"
        "        pass\n"
        "\n"
        "def trigger_other():\n"
        "    u = Unrelated()\n"
        "    u.exec()\n";

    const std::string sub_init_py = "";
    const std::string consumer_py =
        "from ..service import AuthService\n"
        "from ..base import BaseService\n"
        "from ..models import User\n"
        "import numpy as np\n"
        "\n"
        "# CommentToken\n"
        "\n"
        "def handle(svc: AuthService) -> User:\n"
        "    u = svc.exec()\n"
        "    uname = u.name\n"
        "    tok = svc.token\n"
        "    return u\n"
        "\n"
        "def invoke_base(base: BaseService) -> User:\n"
        "    return base.exec()\n"
        "\n"
        "def run(obj):\n"
        "    obj.exec()\n"
        "\n"
        "def ext_demo():\n"
        "    arr = np.array([1, 2])\n"
        "    msg = \"StringToken\"\n"
        "    return arr\n";

    WriteText(root + "/pkg/__init__.py", init_py);
    WriteText(root + "/pkg/models.py", models_py);
    WriteText(root + "/pkg/base.py", base_py);
    WriteText(root + "/pkg/service.py", service_py);
    WriteText(root + "/pkg/other.py", other_py);
    WriteText(root + "/pkg/sub/__init__.py", sub_init_py);
    WriteText(root + "/pkg/sub/consumer.py", consumer_py);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_python", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 7,
            "Python golden project indexed 7 .py files",
            "total_files=" + std::to_string(idx.total_files));

    uint32_t l = 0, c = 0;

    // 1. Relative import `from ..service import AuthService` -> jumps to pkg/service.py:4
    FindTokenInSnippet(consumer_py, "from ..service import AuthService", "AuthService", l, c);
    auto def_rel_imp = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(def_rel_imp.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_rel_imp.locations.size() == 1 &&
                def_rel_imp.locations[0].rel_path == "pkg/service.py" &&
                def_rel_imp.locations[0].line == 4,
            "Relative import from ..service import AuthService jumps to pkg/service.py:4");

    // 2. Typed `svc.exec()` -> jumps to AuthService.exec in pkg/service.py:8
    FindTokenInSnippet(consumer_py, "svc.exec()", "exec", l, c);
    auto def_svc_exec = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(def_svc_exec.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_svc_exec.locations.size() == 1 &&
                def_svc_exec.locations[0].rel_path == "pkg/service.py" &&
                def_svc_exec.locations[0].line == 8,
            "Typed svc.exec() jumps to AuthService.exec in pkg/service.py:8");

    // 3. Return annotation `-> User` -> jumps to pkg/models.py:1
    FindTokenInSnippet(consumer_py, "def handle(svc: AuthService) -> User:", "User", l, c);
    auto def_ret_user = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(def_ret_user.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_ret_user.locations.size() == 1 &&
                def_ret_user.locations[0].rel_path == "pkg/models.py" &&
                def_ret_user.locations[0].line == 1,
            "Return annotation -> User jumps to pkg/models.py:1");

    // 4. Return-type inference `u = svc.exec(); uname = u.name` -> jumps to User.name in pkg/models.py:3
    FindTokenInSnippet(consumer_py, "u.name", "name", l, c);
    auto def_u_name = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(def_u_name.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_u_name.locations.size() == 1 &&
                def_u_name.locations[0].rel_path == "pkg/models.py" &&
                def_u_name.locations[0].line == 3,
            "Inferred u = svc.exec() resolves u.name to pkg/models.py:3");

    // 5. `svc.token` -> jumps to AuthService.token in pkg/service.py:6
    FindTokenInSnippet(consumer_py, "svc.token", "token", l, c);
    auto def_svc_tok = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(def_svc_tok.status == SemanticStatus::OK_SINGLE_TARGET &&
                def_svc_tok.locations.size() == 1 &&
                def_svc_tok.locations[0].rel_path == "pkg/service.py" &&
                def_svc_tok.locations[0].line == 6,
            "Typed svc.token jumps to self.token in pkg/service.py:6");

    // 6. `BaseService.exec` QueryImplementation -> jumps to AuthService.exec in pkg/service.py:8
    FindTokenInSnippet(base_py, "def exec(self)", "exec", l, c);
    auto impl_base_exec = svc.QuerySemanticImplementation(
        pid, root, files_dir, "pkg/base.py", l, c);
    t.Check(impl_base_exec.status == SemanticStatus::OK_SINGLE_TARGET &&
                impl_base_exec.locations.size() == 1 &&
                impl_base_exec.locations[0].rel_path == "pkg/service.py" &&
                impl_base_exec.locations[0].line == 8,
            "BaseService.exec QueryImplementation jumps to AuthService.exec in pkg/service.py:8");

    FindTokenInSnippet(base_py, "class BaseService:", "BaseService", l, c);
    auto impl_base_cls = svc.QuerySemanticImplementation(
        pid, root, files_dir, "pkg/base.py", l, c);
    t.Check(impl_base_cls.status == SemanticStatus::OK_SINGLE_TARGET &&
                impl_base_cls.locations.size() == 1 &&
                impl_base_cls.locations[0].rel_path == "pkg/service.py" &&
                impl_base_cls.locations[0].line == 4,
            "BaseService QueryImplementation jumps to AuthService in pkg/service.py:4");

    // 7. `AuthService.exec` QueryReferences -> ONLY statically typed `svc.exec()` (0 Unrelated.exec & 0 obj.exec)
    FindTokenInSnippet(service_py, "def exec(self)", "exec", l, c);
    auto refs_auth_exec = svc.QuerySemanticReferences(
        pid, root, files_dir, "pkg/service.py", l, c);
    bool has_other_py = false;
    bool has_obj_exec = false;
    for (const auto& loc : refs_auth_exec.locations) {
        if (loc.rel_path == "pkg/other.py") has_other_py = true;
        if (loc.rel_path == "pkg/sub/consumer.py" && loc.line == 18) has_obj_exec = true;
    }
    t.Check(refs_auth_exec.status == SemanticStatus::OK_REFERENCES_LIST &&
                refs_auth_exec.locations.size() == 1 &&
                refs_auth_exec.locations[0].rel_path == "pkg/sub/consumer.py" &&
                refs_auth_exec.locations[0].line == 9 &&
                !has_other_py && !has_obj_exec,
            "AuthService.exec QueryReferences returns ONLY typed svc.exec() (0 Unrelated & 0 untyped obj contamination)",
            "count=" + std::to_string(refs_auth_exec.locations.size()));

    // 8. CRITICAL VETO TEST: `def run(obj): obj.exec()` -> UNRESOLVED_DYNAMIC_TYPE on Definition, Impl & References!
    FindTokenInSnippet(consumer_py, "obj.exec()", "exec", l, c);
    auto veto_def = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    auto veto_impl = svc.QuerySemanticImplementation(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    auto veto_refs = svc.QuerySemanticReferences(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(veto_def.status == SemanticStatus::UNRESOLVED_DYNAMIC_TYPE &&
                veto_def.locations.empty(),
            "CRITICAL VETO: untyped obj.exec() QueryDefinition returns UNRESOLVED_DYNAMIC_TYPE");
    t.Check(veto_impl.status == SemanticStatus::UNRESOLVED_DYNAMIC_TYPE &&
                veto_impl.locations.empty(),
            "CRITICAL VETO: untyped obj.exec() QueryImplementation returns UNRESOLVED_DYNAMIC_TYPE");
    t.Check(veto_refs.status == SemanticStatus::UNRESOLVED_DYNAMIC_TYPE &&
                veto_refs.locations.empty(),
            "CRITICAL VETO: untyped obj.exec() QueryReferences returns UNRESOLVED_DYNAMIC_TYPE");

    // 9. External dependency `np.array(...)` -> EXTERNAL_DEPENDENCY_NO_SOURCE
    FindTokenInSnippet(consumer_py, "np.array(", "array", l, c);
    auto ext_array = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(ext_array.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE &&
                ext_array.locations.empty(),
            "External np.array(...) returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    FindTokenInSnippet(consumer_py, "np.array(", "np", l, c);
    auto ext_np = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(ext_np.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE &&
                ext_np.locations.empty(),
            "External np identifier returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    // 10. Comment & string literal -> NOT_A_SYMBOL_TOKEN
    FindLineCol(consumer_py, "CommentToken", l, c);
    auto py_cmt = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(py_cmt.status == SemanticStatus::NOT_A_SYMBOL_TOKEN, "Python comment returns NOT_A_SYMBOL_TOKEN");

    FindLineCol(consumer_py, "StringToken", l, c);
    auto py_str = svc.QuerySemanticDefinition(
        pid, root, files_dir, "pkg/sub/consumer.py", l, c);
    t.Check(py_str.status == SemanticStatus::NOT_A_SYMBOL_TOKEN, "Python string literal returns NOT_A_SYMBOL_TOKEN");
}

// ----------------------------------------------------------------------------
// 4. AT-NFR-01 Zero-Write Audit on Java & Python Project Roots
// ----------------------------------------------------------------------------
void RunZeroWriteAuditTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 4. AT-NFR-01 Zero-Write Audit on Java & Python Project Roots ===\n";
    auto& svc = SemanticService::Instance();

    // 4a. Java project root audit
    {
        const std::string root = scratch + "/audit_java";
        const std::string files_dir = scratch + "/sandbox_audit_java";
        const std::string pid = "audit_java_1";
        WriteText(root + "/src/main/java/com/audit/Api.java",
                  "package com.audit;\npublic class Api {\n    public int ping() { return 1; }\n}\n");
        WriteText(root + "/src/main/java/com/audit/App.java",
                  "package com.audit;\npublic class App {\n    public int run() { return new Api().ping(); }\n}\n");

        std::map<std::string, FileSnap> before;
        CollectTreeSnapshot(root, "", before);

        auto idx = svc.StartProjectSemanticIndex("t_nfr_j", pid, root, files_dir, true);
        auto def = svc.QuerySemanticDefinition(pid, root, files_dir, "src/main/java/com/audit/App.java", 3, 40);
        auto refs = svc.QuerySemanticReferences(pid, root, files_dir, "src/main/java/com/audit/Api.java", 3, 15);
        auto srch = svc.SearchProjectSymbols(pid, files_dir, "ping", true, 20);

        std::map<std::string, FileSnap> after;
        CollectTreeSnapshot(root, "", after);

        t.Check(idx.ok && def.status == SemanticStatus::OK_SINGLE_TARGET &&
                    refs.status == SemanticStatus::OK_REFERENCES_LIST && srch.ok,
                "Audit Java project index & queries succeeded");
        t.Check(before == after && !before.empty(),
                "AT-NFR-01 (Java): Project root has 0 created, modified, or deleted files",
                "before=" + std::to_string(before.size()) + " after=" + std::to_string(after.size()));
        t.Check(codereader::fs::PathExists(files_dir + "/indexes/" + pid + ".db"),
                "Java index database written strictly inside <filesDir>/indexes/");
    }

    // 4b. Python project root audit
    {
        const std::string root = scratch + "/audit_python";
        const std::string files_dir = scratch + "/sandbox_audit_python";
        const std::string pid = "audit_python_1";
        WriteText(root + "/mod.py",
                  "class Calc:\n    def add(self, a: int, b: int) -> int:\n        return a + b\n");
        WriteText(root + "/app.py",
                  "from mod import Calc\n\ndef main(c: Calc) -> int:\n    return c.add(1, 2)\n");

        std::map<std::string, FileSnap> before;
        CollectTreeSnapshot(root, "", before);

        auto idx = svc.StartProjectSemanticIndex("t_nfr_p", pid, root, files_dir, true);
        auto def = svc.QuerySemanticDefinition(pid, root, files_dir, "app.py", 4, 13);
        auto refs = svc.QuerySemanticReferences(pid, root, files_dir, "mod.py", 2, 8);
        auto srch = svc.SearchProjectSymbols(pid, files_dir, "add", true, 20);

        std::map<std::string, FileSnap> after;
        CollectTreeSnapshot(root, "", after);

        t.Check(idx.ok && def.status == SemanticStatus::OK_SINGLE_TARGET &&
                    refs.status == SemanticStatus::OK_REFERENCES_LIST && srch.ok,
                "Audit Python project index & queries succeeded");
        t.Check(before == after && !before.empty(),
                "AT-NFR-01 (Python): Project root has 0 created, modified, or deleted files",
                "before=" + std::to_string(before.size()) + " after=" + std::to_string(after.size()));
        t.Check(codereader::fs::PathExists(files_dir + "/indexes/" + pid + ".db"),
                "Python index database written strictly inside <filesDir>/indexes/");
    }
}

} // namespace

int main() {
    std::string scratch = "/tmp/codereader_m6_tests_" + std::to_string(::getpid());
    codereader::fs::RemoveAllRecursive(scratch);
    codereader::fs::MkdirRecursive(scratch);

    TestRunner t;
    RunJavaPythonL1L2Tests(t, scratch);
    RunJavaGoldenTests(t, scratch);
    RunPythonGoldenTests(t, scratch);
    RunZeroWriteAuditTests(t, scratch);

    codereader::fs::RemoveAllRecursive(scratch);

    std::cout << "\nSummary: " << t.passed << " passed, " << t.failed << " failed\n";
    return (t.failed == 0) ? 0 : 1;
}
