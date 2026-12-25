#include <chrono>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "common/fs_util.h"
#include "git/git_service.h"
#include "index/sqlite_index_store.h"
#include "search_nav/project_text_search.h"
#include "semantic/semantic_service.h"
#include "vfs/sandbox_importer.h"

namespace {

using codereader::semantic::SemanticService;
using codereader::semantic::SemanticStatus;
using codereader::semantic::SymbolKind;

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

// Finds 1-based line and 0-based char column of `needle` inside `content` (starting from optional occurrence).
bool FindLineCol(const std::string& content, const std::string& needle, uint32_t& out_line, uint32_t& out_col, size_t start_from = 0) {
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

void RunSearchAndScopeTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 1. AT-SEARCH-05 & AT-SCOPE-01: AST Symbol Search & Scope Exclusion ===\n";
    const std::string root = scratch + "/proj_scope";
    const std::string files_dir = scratch + "/sandbox_scope";
    const std::string pid = "proj_scope_1";

    WriteText(root + "/.gitignore", "secret_dir/\n");
    WriteText(root + "/src/BattleCore.cs",
              "namespace Game.Combat {\n"
              "    public class BattleCore {\n"
              "        // FakeSymbolInComment\n"
              "        private const string Label = \"FakeSymbolInString\";\n"
              "        public void ExecuteTurn(int round) {}\n"
              "    }\n"
              "}\n");
    WriteText(root + "/build/ExcludedDummy.cs", "public class ExcludedDummy {}\n");
    WriteText(root + "/secret_dir/IgnoredClass.cs", "public class IgnoredClass {}\n");

    auto& svc = SemanticService::Instance();
    auto idx_res = svc.StartProjectSemanticIndex("t_scope", pid, root, files_dir, true);
    t.Check(idx_res.ok, "Scope project semantic index succeeded");
    t.Check(idx_res.total_files == 1, "Only 1 non-excluded .cs file indexed",
            "got=" + std::to_string(idx_res.total_files));

    auto st = svc.GetProjectIndexStatus(pid, files_dir);
    t.Check(st.state == "READY" && st.percent == 100, "Index status is READY 100%");

    auto s1 = svc.SearchProjectSymbols(pid, files_dir, "BattleCore", true, 50);
    t.Check(s1.ok && s1.total_matches >= 1 && s1.items[0].name == "BattleCore" &&
                s1.items[0].kind == SymbolKind::CLASS,
            "searchProjectSymbols('BattleCore') finds [CLASS] BattleCore");

    auto s_fake = svc.SearchProjectSymbols(pid, files_dir, "FakeSymbol", false, 50);
    t.Check(s_fake.ok && s_fake.total_matches == 0 && s_fake.items.empty(),
            "searchProjectSymbols('FakeSymbol') returns 0 matches (no comments/strings)");

    auto s_excl = svc.SearchProjectSymbols(pid, files_dir, "ExcludedDummy", false, 50);
    t.Check(s_excl.ok && s_excl.total_matches == 0,
            "Excluded build/ dir symbol ExcludedDummy has 0 matches");

    auto s_ign = svc.SearchProjectSymbols(pid, files_dir, "IgnoredClass", false, 50);
    t.Check(s_ign.ok && s_ign.total_matches == 0,
            ".gitignore secret_dir/ symbol IgnoredClass has 0 matches");
}

void RunGdscriptGoldenTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 2. AT-LANG-01: GDScript Golden Project L3 Semantic Tests ===\n";
    const std::string root = scratch + "/proj_gd";
    const std::string files_dir = scratch + "/sandbox_gd";
    const std::string pid = "proj_gd_1";

    const std::string godot_cfg =
        "; Engine configuration file.\n"
        "[autoload]\n"
        "GlobalBus=\"*res://src/bus.gd\"\n";

    const std::string bus_gd =
        "extends Node\n"
        "func notify() -> void:\n"
        "\tpass\n";

    const std::string actor_base_gd =
        "class_name ActorBase\n"
        "extends Node2D\n"
        "func hit(dmg: int) -> void:\n"
        "\tpass\n";

    const std::string player_gd =
        "class_name Player\n"
        "extends ActorBase\n"
        "@export var hp: int = 100\n"
        "func hit(dmg: int) -> void:\n"
        "\thp -= dmg\n";

    const std::string crate_gd =
        "class_name Crate\n"
        "extends Node2D\n"
        "func hit(dmg: int) -> void:\n"
        "\tpass\n";

    const std::string helper_gd =
        "class_name HelperUtil\n"
        "static func ping() -> int:\n"
        "\treturn 42\n";

    const std::string controller_gd =
        "extends Node2D\n"
        "const Helper = preload(\"res://src/helper.gd\")\n"
        "var p: Player\n"
        "func run() -> void:\n"
        "\tvar p2 := Player.new()\n"
        "\tp.hit(10)\n"
        "\tp2.hit(10)\n"
        "\tGlobalBus.notify()\n"
        "\tvar h := Helper.new()\n"
        "\tmove_local_x(1.0)\n"
        "func on_mystery(x):\n"
        "\tx.hit(5)\n"
        "func use_crate(c: Crate) -> void:\n"
        "\tc.hit(1)\n";

    WriteText(root + "/project.godot", godot_cfg);
    WriteText(root + "/src/bus.gd", bus_gd);
    WriteText(root + "/src/actor_base.gd", actor_base_gd);
    WriteText(root + "/src/player.gd", player_gd);
    WriteText(root + "/src/unrelated_prop.gd", crate_gd);
    WriteText(root + "/src/helper.gd", helper_gd);
    WriteText(root + "/src/controller.gd", controller_gd);

    auto& svc = SemanticService::Instance();
    auto idx = svc.StartProjectSemanticIndex("t_gd", pid, root, files_dir, true);
    t.Check(idx.ok && idx.total_files == 6, "GDScript golden project indexed 6 .gd files",
            "totalFiles=" + std::to_string(idx.total_files));

    uint32_t l = 0, c = 0;

    // 1. p.hit(10) -> src/player.gd Player.hit
    FindLineCol(controller_gd, "p.hit(10)", l, c);
    auto d1 = svc.QuerySemanticDefinition(pid, root, files_dir, "src/controller.gd", l, c + 2);
    t.Check(d1.status == SemanticStatus::OK_SINGLE_TARGET && d1.locations.size() == 1 &&
                d1.locations[0].rel_path == "src/player.gd" && d1.locations[0].line == 4,
            "p.hit(10) jumps to src/player.gd:4");

    // 2. p2.hit(10) -> src/player.gd Player.hit
    FindLineCol(controller_gd, "p2.hit(10)", l, c);
    auto d2 = svc.QuerySemanticDefinition(pid, root, files_dir, "src/controller.gd", l, c + 3);
    t.Check(d2.status == SemanticStatus::OK_SINGLE_TARGET && d2.locations.size() == 1 &&
                d2.locations[0].rel_path == "src/player.gd" && d2.locations[0].line == 4,
            "p2.hit(10) (:= Player.new()) jumps to src/player.gd:4");

    // 3. ActorBase.hit Jump to Implementation -> ONLY Player.hit (NOT Crate.hit!)
    FindLineCol(actor_base_gd, "func hit", l, c);
    auto impl = svc.QuerySemanticImplementation(pid, root, files_dir, "src/actor_base.gd", l, c + 5);
    t.Check(impl.status == SemanticStatus::OK_SINGLE_TARGET && impl.locations.size() == 1 &&
                impl.locations[0].rel_path == "src/player.gd" && impl.locations[0].line == 4,
            "ActorBase.hit Jump to Implementation returns ONLY Player.hit (not Crate.hit)");

    // 4. Find References on Player.hit -> finds p.hit(10) and p2.hit(10), 0 Crate.hit / x.hit
    FindLineCol(player_gd, "func hit", l, c);
    auto refs = svc.QuerySemanticReferences(pid, root, files_dir, "src/player.gd", l, c + 5);
    t.Check(refs.status == SemanticStatus::OK_REFERENCES_LIST && refs.locations.size() == 2,
            "Player.hit Find References returns exact 2 call sites (0 contamination)",
            "got=" + std::to_string(refs.locations.size()));

    // 5. GlobalBus.notify() -> src/bus.gd
    FindLineCol(controller_gd, "GlobalBus.notify()", l, c);
    auto d_bus = svc.QuerySemanticDefinition(pid, root, files_dir, "src/controller.gd", l, c + 10);
    t.Check(d_bus.status == SemanticStatus::OK_SINGLE_TARGET && d_bus.locations.size() == 1 &&
                d_bus.locations[0].rel_path == "src/bus.gd" && d_bus.locations[0].line == 2,
            "GlobalBus.notify() jumps to autoload src/bus.gd:2");

    // 6. Helper preload -> src/helper.gd
    FindLineCol(controller_gd, "Helper.new()", l, c);
    auto d_help = svc.QuerySemanticDefinition(pid, root, files_dir, "src/controller.gd", l, c);
    t.Check(d_help.status == SemanticStatus::OK_SINGLE_TARGET && d_help.locations.size() == 1 &&
                d_help.locations[0].rel_path == "src/helper.gd",
            "Helper preload Jump to Definition jumps to src/helper.gd");

    // 7. x.hit(5) on untyped x -> UNRESOLVED_DYNAMIC_TYPE
    FindLineCol(controller_gd, "x.hit(5)", l, c);
    auto d_dyn = svc.QuerySemanticDefinition(pid, root, files_dir, "src/controller.gd", l, c + 2);
    t.Check(d_dyn.status == SemanticStatus::UNRESOLVED_DYNAMIC_TYPE && d_dyn.locations.empty(),
            "x.hit(5) on untyped x returns UNRESOLVED_DYNAMIC_TYPE (zero fallback)");

    // 8. move_local_x(1.0) -> EXTERNAL_DEPENDENCY_NO_SOURCE
    FindLineCol(controller_gd, "move_local_x(1.0)", l, c);
    auto d_ext = svc.QuerySemanticDefinition(pid, root, files_dir, "src/controller.gd", l, c);
    t.Check(d_ext.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE && d_ext.locations.empty(),
            "move_local_x(1.0) returns EXTERNAL_DEPENDENCY_NO_SOURCE");
}

void RunCSharpGoldenAndIncrementalTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 3. AT-LANG-02 & AT-EXT-01: C# Golden Project, Incremental & Honest Status Tests ===\n";
    const std::string root = scratch + "/proj_cs";
    const std::string files_dir = scratch + "/sandbox_cs";
    const std::string pid = "proj_cs_1";

    const std::string iface_cs =
        "namespace Game.Battle {\n"
        "    public interface IBattleService {\n"
        "        void StartBattle(int mode);\n"
        "    }\n"
        "}\n";
    const std::string pve_cs =
        "namespace Game.Battle {\n"
        "    public class PveBattleService : IBattleService {\n"
        "        public void StartBattle(int mode) {}\n"
        "    }\n"
        "}\n";
    const std::string pvp_cs =
        "namespace Game.Battle {\n"
        "    public class PvpBattleService : IBattleService {\n"
        "        public void StartBattle(int mode) {}\n"
        "    }\n"
        "}\n";
    const std::string boss_cs =
        "namespace Game.Battle {\n"
        "    public class BossBattleService : IBattleService {\n"
        "        public void StartBattle(int mode) {}\n"
        "    }\n"
        "}\n";
    const std::string hero_p1_cs =
        "namespace Game.Battle {\n"
        "    public partial class Hero {\n"
        "        public void Act() {\n"
        "            TakeDamage(10);\n"
        "            Attack(1);\n"
        "            Attack(1, \"fire\");\n"
        "        }\n"
        "    }\n"
        "}\n";
    const std::string hero_p2_cs =
        "namespace Game.Battle {\n"
        "    public partial class Hero {\n"
        "        public void TakeDamage(int amount) {}\n"
        "        public void Attack(int dmg) {}\n"
        "        public void Attack(int dmg, string element) {}\n"
        "    }\n"
        "}\n";
    const std::string class_a_cs =
        "namespace Game.Battle {\n"
        "    public class ClassA {\n"
        "        public void Update() {}\n"
        "    }\n"
        "}\n";
    const std::string class_b_cs =
        "namespace Game.Battle {\n"
        "    public class ClassB {\n"
        "        public void Update() {}\n"
        "    }\n"
        "}\n";
    const std::string caller_cs =
        "using System;\n"
        "namespace Game.Battle {\n"
        "    public class Caller {\n"
        "        public void Run(ClassA a, ClassB b) {\n"
        "            a.Update();\n"
        "            b.Update();\n"
        "            Console.WriteLine(\"hi\");\n"
        "            dynamic dyn = a;\n"
        "            dyn.Update();\n"
        "        }\n"
        "    }\n"
        "}\n";
    const std::string data_json = "{\"key\": \"value\"}\n";
    const std::string unsupported_glsl = "void main() { return; }\n";

    WriteText(root + "/src/IBattleService.cs", iface_cs);
    WriteText(root + "/src/PveBattleService.cs", pve_cs);
    WriteText(root + "/src/PvpBattleService.cs", pvp_cs);
    WriteText(root + "/src/BossBattleService.cs", boss_cs);
    WriteText(root + "/src/Hero.Part1.cs", hero_p1_cs);
    WriteText(root + "/src/Hero.Part2.cs", hero_p2_cs);
    WriteText(root + "/src/ClassA.cs", class_a_cs);
    WriteText(root + "/src/ClassB.cs", class_b_cs);
    WriteText(root + "/src/Caller.cs", caller_cs);
    WriteText(root + "/config/data.json", data_json);
    WriteText(root + "/shaders/sample.glsl", unsupported_glsl);

    auto& svc = SemanticService::Instance();
    auto idx1 = svc.StartProjectSemanticIndex("t_cs_1", pid, root, files_dir, true);
    t.Check(idx1.ok && idx1.total_files == 9 && !idx1.reused_cached_index,
            "C# golden project indexed 9 .cs files");

    uint32_t l = 0, c = 0;

    // 1. Cross-file partial class member jump (Part1 -> Part2)
    FindLineCol(hero_p1_cs, "TakeDamage(10)", l, c);
    auto d_part = svc.QuerySemanticDefinition(pid, root, files_dir, "src/Hero.Part1.cs", l, c);
    t.Check(d_part.status == SemanticStatus::OK_SINGLE_TARGET && d_part.locations.size() == 1 &&
                d_part.locations[0].rel_path == "src/Hero.Part2.cs" && d_part.locations[0].line == 3,
            "Cross-file partial class Hero.TakeDamage jumps from Part1 to Part2:3");

    // 2. Clicking partial class Hero in Part1 jumps to Part2
    FindLineCol(hero_p1_cs, "class Hero", l, c);
    auto d_cls_part = svc.QuerySemanticDefinition(pid, root, files_dir, "src/Hero.Part1.cs", l, c + 6);
    t.Check(d_cls_part.status == SemanticStatus::OK_SINGLE_TARGET && d_cls_part.locations.size() == 1 &&
                d_cls_part.locations[0].rel_path == "src/Hero.Part2.cs",
            "Clicking partial class Hero in Part1 navigates to Part2");

    // 3. IBattleService & StartBattle Jump to Implementation -> 3 implementations
    FindLineCol(iface_cs, "interface IBattleService", l, c);
    auto impl_iface = svc.QuerySemanticImplementation(pid, root, files_dir, "src/IBattleService.cs", l, c + 10);
    t.Check(impl_iface.status == SemanticStatus::OK_MULTIPLE_CANDIDATES && impl_iface.locations.size() == 3,
            "IBattleService Jump to Implementation returns exact 3 implementations",
            "got=" + std::to_string(impl_iface.locations.size()));

    FindLineCol(iface_cs, "StartBattle(int", l, c);
    auto impl_method = svc.QuerySemanticImplementation(pid, root, files_dir, "src/IBattleService.cs", l, c);
    t.Check(impl_method.status == SemanticStatus::OK_MULTIPLE_CANDIDATES && impl_method.locations.size() == 3,
            "IBattleService.StartBattle Jump to Implementation returns exact 3 implementations");

    // 4. Overload disambiguation: Attack(1) vs Attack(1, "fire")
    FindLineCol(hero_p1_cs, "Attack(1);", l, c);
    auto d_ov1 = svc.QuerySemanticDefinition(pid, root, files_dir, "src/Hero.Part1.cs", l, c);
    t.Check(d_ov1.status == SemanticStatus::OK_SINGLE_TARGET && d_ov1.locations.size() == 1 &&
                d_ov1.locations[0].line == 4,
            "Overload Attack(1) jumps to 1-arg Hero.Part2.cs:4");

    FindLineCol(hero_p1_cs, "Attack(1, \"fire\")", l, c);
    auto d_ov2 = svc.QuerySemanticDefinition(pid, root, files_dir, "src/Hero.Part1.cs", l, c);
    t.Check(d_ov2.status == SemanticStatus::OK_SINGLE_TARGET && d_ov2.locations.size() == 1 &&
                d_ov2.locations[0].line == 5,
            "Overload Attack(1, \"fire\") jumps to 2-arg Hero.Part2.cs:5");

    // 5. ClassA.Update Find References -> ONLY a.Update() (0 ClassB.Update or dyn.Update)
    FindLineCol(class_a_cs, "void Update", l, c);
    auto refs_a = svc.QuerySemanticReferences(pid, root, files_dir, "src/ClassA.cs", l, c + 5);
    t.Check(refs_a.status == SemanticStatus::OK_REFERENCES_LIST && refs_a.locations.size() == 1 &&
                refs_a.locations[0].rel_path == "src/Caller.cs" && refs_a.locations[0].line == 5,
            "ClassA.Update Find References returns ONLY a.Update() (0 ClassB/dyn contamination)");

    // 6. Console.WriteLine -> EXTERNAL_DEPENDENCY_NO_SOURCE; dyn.Update -> UNRESOLVED_DYNAMIC_TYPE
    FindLineCol(caller_cs, "Console.WriteLine", l, c);
    auto d_bcl = svc.QuerySemanticDefinition(pid, root, files_dir, "src/Caller.cs", l, c + 8);
    t.Check(d_bcl.status == SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE,
            "Console.WriteLine returns EXTERNAL_DEPENDENCY_NO_SOURCE");

    FindLineCol(caller_cs, "dyn.Update()", l, c);
    auto d_cs_dyn = svc.QuerySemanticDefinition(pid, root, files_dir, "src/Caller.cs", l, c + 4);
    t.Check(d_cs_dyn.status == SemanticStatus::UNRESOLVED_DYNAMIC_TYPE,
            "dyn.Update() returns UNRESOLVED_DYNAMIC_TYPE");

    // 7. Honest status codes for JSON, pending language, comment/string, bad encoding
    auto d_json = svc.QuerySemanticDefinition(pid, root, files_dir, "config/data.json", 1, 2);
    t.Check(d_json.status == SemanticStatus::NOT_APPLICABLE_DATA_FORMAT,
            "JSON file returns NOT_APPLICABLE_DATA_FORMAT");

    auto d_glsl = svc.QuerySemanticDefinition(pid, root, files_dir, "shaders/sample.glsl", 1, 5);
    t.Check(d_glsl.status == SemanticStatus::NOT_A_SYMBOL_TOKEN,
            "Unsupported language extension returns NOT_A_SYMBOL_TOKEN");

    FindLineCol(caller_cs, "\"hi\"", l, c);
    auto d_str = svc.QuerySemanticDefinition(pid, root, files_dir, "src/Caller.cs", l, c + 1);
    t.Check(d_str.status == SemanticStatus::NOT_A_SYMBOL_TOKEN,
            "String literal returns NOT_A_SYMBOL_TOKEN");

    // 8. Incremental fingerprint reuse
    auto idx2 = svc.StartProjectSemanticIndex("t_cs_2", pid, root, files_dir, false);
    t.Check(idx2.ok && idx2.reused_cached_index && idx2.elapsed_ms < 200.0,
            "Unchanged project reuses cached SQLite index in < 200 ms",
            "reused=" + std::to_string(idx2.reused_cached_index) +
                " elapsedMs=" + std::to_string(idx2.elapsed_ms));

    // 9. AT-EXT-01: External modify + reindexSingleModifiedFile
    const std::string hero_p2_mod =
        "namespace Game.Battle {\n"
        "    public partial class Hero {\n"
        "        public void TakeDamage(int amount) {}\n"
        "        public void Attack(int dmg) {}\n"
        "        public void Attack(int dmg, string element) {}\n"
        "        public void ExtAddedFn() {}\n"
        "    }\n"
        "}\n";
    WriteText(root + "/src/Hero.Part2.cs", hero_p2_mod);
    auto reidx = svc.ReindexSingleModifiedFile(pid, root, "src/Hero.Part2.cs", files_dir);
    t.Check(reidx.ok, "reindexSingleModifiedFile succeeded");

    auto s_ext = svc.SearchProjectSymbols(pid, files_dir, "ExtAddedFn", true, 20);
    t.Check(s_ext.ok && s_ext.total_matches == 1 && s_ext.items[0].name == "ExtAddedFn" &&
                s_ext.items[0].rel_path == "src/Hero.Part2.cs",
            "ExtAddedFn immediately searchable after reindexSingleModifiedFile");

    // 10. Sandbox isolation & encoding error guard
    t.Check(!codereader::fs::PathExists(root + "/" + pid + ".db") &&
                codereader::fs::PathExists(files_dir + "/indexes/" + pid + ".db"),
            "SQLite DB exists ONLY inside <filesDir>/indexes/<projectId>.db (0 writes to rootPath)");

    const std::string bad_utf8 = "namespace Game.Battle { public class Bad { /* \xFF\xFE */ } }\n";
    WriteBytes(root + "/src/BadEnc.cs", bad_utf8.data(), bad_utf8.size());
    auto d_bad = svc.QuerySemanticDefinition(pid, root, files_dir, "src/BadEnc.cs", 1, 36);
    t.Check(d_bad.status == SemanticStatus::FILE_IN_LITE_OR_ERROR_MODE,
            "File with invalid UTF-8 bytes returns FILE_IN_LITE_OR_ERROR_MODE");

    // 11. Concurrent WAL read-only symbol search check
    std::string db_path = files_dir + "/indexes/" + pid + ".db";
    codereader::index::SqliteSymbolLookupView ro_view(db_path);
    t.Check(ro_view.IsOpen() && !ro_view.FindSymbolsByName("BattleCore").empty() == false &&
                !ro_view.FindSymbolsByName("Hero").empty(),
            "Concurrent read-only WAL lookup view reads Hero cleanly");
}

void RunProjectSearchIsolationAndGitScaffoldTests(TestRunner& t, const std::string& scratch) {
    std::string files_dir = scratch + "/iso_files";
    std::string proj_a = scratch + "/proj_alpha";
    std::string proj_b = scratch + "/proj_beta";
    codereader::fs::MkdirRecursive(files_dir);
    codereader::fs::MkdirRecursive(proj_a);
    codereader::fs::MkdirRecursive(proj_b);

    WriteText(proj_a + "/alpha.cs",
              "namespace AlphaOnly {\n"
              "    public class AlphaUniqueSymbol {\n"
              "        public void SharedTokenMethod() { var tag = \"SHARED_SEARCH_NEEDLE_ALPHA\"; }\n"
              "    }\n"
              "}\n");
    WriteText(proj_b + "/beta.cs",
              "namespace BetaOnly {\n"
              "    public class BetaUniqueSymbol {\n"
              "        public void SharedTokenMethod() { var tag = \"SHARED_SEARCH_NEEDLE_BETA\"; }\n"
              "    }\n"
              "}\n");

    auto& svc = SemanticService::Instance();
    auto idx_a = svc.StartProjectSemanticIndex("iso_a", "proj_iso_a", proj_a, files_dir, true);
    auto idx_b = svc.StartProjectSemanticIndex("iso_b", "proj_iso_b", proj_b, files_dir, true);
    t.Check(idx_a.ok && idx_b.ok, "Both sibling projects indexed cleanly into isolated DBs");

    // 1. Symbol search strictly isolated to current project
    auto sym_a_beta = svc.SearchProjectSymbols("proj_iso_a", files_dir, "BetaUniqueSymbol", true, 20);
    auto sym_a_alpha = svc.SearchProjectSymbols("proj_iso_a", files_dir, "AlphaUniqueSymbol", true, 20);
    auto sym_b_alpha = svc.SearchProjectSymbols("proj_iso_b", files_dir, "AlphaUniqueSymbol", true, 20);
    t.Check(sym_a_beta.ok && sym_a_beta.total_matches == 0 &&
                sym_a_alpha.ok && sym_a_alpha.total_matches == 1 &&
                sym_b_alpha.ok && sym_b_alpha.total_matches == 0,
            "Symbol search returns zero cross-project matches across sibling indexed projects");

    // 2. Full-project text search strictly isolated to current project root
    auto txt_a = codereader::search_nav::ProjectTextSearch::SearchProject(
        "txt_a", proj_a, "SHARED_SEARCH_NEEDLE", true, "", 100);
    t.Check(txt_a.ok && txt_a.total_matches == 1 && txt_a.items.size() == 1 &&
                txt_a.items[0].rel_path == "alpha.cs",
            "Project text search scans strictly inside active project root only");

    // 3. Root-path mismatch guard purges stale symbols if same projectId ever points to a new directory
    auto reidx_swap = svc.StartProjectSemanticIndex("iso_swap", "proj_iso_a", proj_b, files_dir, false);
    auto sym_after_swap_old = svc.SearchProjectSymbols("proj_iso_a", files_dir, "AlphaUniqueSymbol", true, 20);
    auto sym_after_swap_new = svc.SearchProjectSymbols("proj_iso_a", files_dir, "BetaUniqueSymbol", true, 20);
    t.Check(reidx_swap.ok && !reidx_swap.reused_cached_index &&
                sym_after_swap_old.total_matches == 0 && sym_after_swap_new.total_matches == 1,
            "Changed rootPath on existing projectId forces clean index reset with 0 stale symbols");

    // 4. Phase 1 GitService scaffold: .git size scanner & graceful unavailable behavior
    codereader::fs::MkdirRecursive(proj_a + "/.git/objects");
    std::string fake_pack(4096, 'P');
    WriteBytes(proj_a + "/.git/objects/pack0.pack", fake_pack.data(), fake_pack.size());
    auto git_stats = codereader::git::GitService::MeasureDotGitDirectory(proj_a, 0);
    t.Check(git_stats.has_dot_git && !git_stats.is_git_file &&
                git_stats.dot_git_files == 1 && git_stats.dot_git_bytes == 4096,
            "GitService::MeasureDotGitDirectory measures .git size accurately without modification");

    auto no_git_stats = codereader::git::GitService::MeasureDotGitDirectory(proj_b, 0);
    t.Check(!no_git_stats.has_dot_git && no_git_stats.dot_git_bytes == 0,
            "GitService::MeasureDotGitDirectory reports hasDotGit=false for non-git folders");

    auto& git_svc = codereader::git::GitService::Instance();
    git_svc.SetLibraryPathOverride("/nonexistent/libcodereader_git_ffi.so");
    std::string unavail = git_svc.InspectRepo(proj_a);
    t.Check(!git_svc.IsRuntimeAvailable() && unavail.find("\"available\":false") != std::string::npos,
            "GitService degrades cleanly when libcodereader_git_ffi.so is not yet bundled");

    // 5. Phase 1 Two-phase .git SandboxImporter tests (skip_dot_git + CopyDotGitIntoSandboxProject)
    using codereader::vfs::ImportErrorCode;
    using codereader::vfs::SandboxImporter;

    std::string two_phase_files = scratch + "/two_phase_sandbox";
    codereader::fs::MkdirRecursive(two_phase_files);

    auto phase1_res = SandboxImporter::CopyDirectoryToSandbox(
        "tp_body_1", proj_a, two_phase_files, "alpha_phase1", 10ULL * 1024ULL * 1024ULL,
        nullptr, nullptr, 0, true /* skip_dot_git */);
    t.Check(phase1_res.ok &&
                codereader::fs::PathExists(phase1_res.project_path + "/alpha.cs") &&
                !codereader::fs::PathExists(phase1_res.project_path + "/.git"),
            "CopyDirectoryToSandbox(skip_dot_git=true) copies body files and strictly omits .git");

    // Helper to check for any .staging_git_* leftover inside a directory
    auto has_staging_git_leftover = [](const std::string& dir) -> bool {
        DIR* d = ::opendir(dir.c_str());
        if (!d) return false;
        bool found = false;
        struct dirent* ent = nullptr;
        while ((ent = ::readdir(d)) != nullptr) {
            if (std::string(ent->d_name).rfind(".staging_git_", 0) == 0) {
                found = true;
                break;
            }
        }
        ::closedir(d);
        return found;
    };

    // Over-limit case 1: existing_bytes already >= max_total_bytes -> SIZE_LIMIT_EXCEEDED with 0 writes
    auto over_existing = SandboxImporter::CopyDotGitIntoSandboxProject(
        "tp_git_over0", proj_a, phase1_res.project_path, 1024, 1024, nullptr, nullptr, 0);
    t.Check(!over_existing.ok &&
                over_existing.error_code == ImportErrorCode::SIZE_LIMIT_EXCEEDED &&
                codereader::fs::PathExists(phase1_res.project_path + "/alpha.cs") &&
                !codereader::fs::PathExists(phase1_res.project_path + "/.git") &&
                !has_staging_git_leftover(phase1_res.project_path),
            "CopyDotGitIntoSandboxProject fails immediately with SIZE_LIMIT_EXCEEDED when existing >= max");

    // Over-limit case 2: existing_bytes + .git (4096) >= max_total_bytes (4200) -> SIZE_LIMIT_EXCEEDED, clean target
    auto over_res = SandboxImporter::CopyDotGitIntoSandboxProject(
        "tp_git_over1", proj_a, phase1_res.project_path, 4200, phase1_res.total_bytes, nullptr, nullptr, 0);
    t.Check(!over_res.ok &&
                over_res.error_code == ImportErrorCode::SIZE_LIMIT_EXCEEDED &&
                codereader::fs::PathExists(phase1_res.project_path + "/alpha.cs") &&
                !codereader::fs::PathExists(phase1_res.project_path + "/.git") &&
                !has_staging_git_leftover(phase1_res.project_path),
            "CopyDotGitIntoSandboxProject enforces remaining byte quota and leaves body intact with 0 staging leftovers");

    // Success case: sufficient quota copies .git atomically into target project directory
    auto phase2_res = SandboxImporter::CopyDotGitIntoSandboxProject(
        "tp_git_ok", proj_a, phase1_res.project_path, 10ULL * 1024ULL * 1024ULL,
        phase1_res.total_bytes, nullptr, nullptr, 0);
    t.Check(phase2_res.ok &&
                phase2_res.project_path == phase1_res.project_path &&
                phase2_res.total_files == 1 &&
                phase2_res.total_bytes == 4096 &&
                codereader::fs::PathExists(phase1_res.project_path + "/alpha.cs") &&
                codereader::fs::PathExists(phase1_res.project_path + "/.git/objects/pack0.pack") &&
                !has_staging_git_leftover(phase1_res.project_path),
            "CopyDotGitIntoSandboxProject atomically copies .git into target project without disturbing body");

    // Also verify regular .git pointer file (worktree/submodule) copy
    std::string proj_wt = scratch + "/proj_worktree";
    codereader::fs::MkdirRecursive(proj_wt);
    WriteText(proj_wt + "/main.gd", "extends Node\n");
    WriteText(proj_wt + "/.git", "gitdir: ../.git/worktrees/wt1\n");
    auto wt_body = SandboxImporter::CopyDirectoryToSandbox(
        "tp_wt_body", proj_wt, two_phase_files, "wt_phase1", 10ULL * 1024ULL * 1024ULL,
        nullptr, nullptr, 0, true);
    bool wt_omitted_git = !codereader::fs::PathExists(wt_body.project_path + "/.git");
    auto wt_git = SandboxImporter::CopyDotGitIntoSandboxProject(
        "tp_wt_git", proj_wt, wt_body.project_path, 10ULL * 1024ULL * 1024ULL,
        wt_body.total_bytes, nullptr, nullptr, 0);
    std::string copied_git_ptr;
    t.Check(wt_body.ok && wt_omitted_git &&
                wt_git.ok && wt_git.total_files == 1 &&
                codereader::fs::ReadFileStringReadOnly(wt_body.project_path + "/.git", copied_git_ptr) &&
                copied_git_ptr == "gitdir: ../.git/worktrees/wt1\n" &&
                !has_staging_git_leftover(wt_body.project_path),
            "CopyDotGitIntoSandboxProject supports regular .git worktree/submodule pointer file");

    // Verify Phase 2 Tier 3 GitService methods degrade cleanly when FFI .so is absent on host
    std::string blob_json = codereader::git::GitService::Instance().ReadBlobAtCommit(
        proj_a, "HEAD", "alpha.cs", 1024 * 1024);
    std::string blame_json = codereader::git::GitService::Instance().BlameFile(
        proj_a, "HEAD", "alpha.cs", 2000);
    t.Check(blob_json.find("\"ok\":false") != std::string::npos &&
                blob_json.find("\"available\":false") != std::string::npos &&
                blame_json.find("\"ok\":false") != std::string::npos &&
                blame_json.find("\"available\":false") != std::string::npos,
            "GitService Tier 3 ReadBlobAtCommit & BlameFile degrade cleanly when runtime .so absent");
}

} // namespace

int main() {
    std::string scratch = "/tmp/codereader_m4_tests_" + std::to_string(::getpid());
    codereader::fs::RemoveAllRecursive(scratch);
    codereader::fs::MkdirRecursive(scratch);

    TestRunner t;
    RunSearchAndScopeTests(t, scratch);
    RunGdscriptGoldenTests(t, scratch);
    RunCSharpGoldenAndIncrementalTests(t, scratch);
    RunProjectSearchIsolationAndGitScaffoldTests(t, scratch);

    codereader::fs::RemoveAllRecursive(scratch);

    std::cout << "\nSummary: " << t.passed << " passed, " << t.failed << " failed\n";
    return (t.failed == 0) ? 0 : 1;
}
