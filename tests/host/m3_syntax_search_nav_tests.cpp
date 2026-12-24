#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "common/fs_util.h"
#include "parser/tree_sitter_engine.h"
#include "render/fold_projection_map.h"
#include "search_nav/nav_history.h"
#include "search_nav/project_text_search.h"
#include "text/document_buffer.h"

namespace {

using codereader::bridge::CancelToken;
using codereader::parser::OutlineNode;
using codereader::parser::PackBracketPosKey;
using codereader::parser::SyntaxTokenKind;
using codereader::parser::TreeSitterEngine;
using codereader::render::FoldProjectionMap;
using codereader::render::FoldRange;
using codereader::search_nav::NavHistoryEntry;
using codereader::search_nav::NavHistoryManager;
using codereader::search_nav::ProjectTextSearch;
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
            if (!detail.empty()) {
                std::cerr << " -> " << detail;
            }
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

const OutlineNode* FindOutlineByName(const std::vector<OutlineNode>& nodes, const std::string& name) {
    for (const auto& n : nodes) {
        if (n.name == name) return &n;
        if (const OutlineNode* sub = FindOutlineByName(n.children, name)) return sub;
    }
    return nullptr;
}

bool LineHasTokenKindAtText(
    const codereader::parser::ParsedSyntaxData& syn,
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

void RunJsonTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 1. AT-LANG-04: JSON Valid & Fault-Tolerant Tests ===\n";
    auto& reg = DocumentBufferRegistry::Instance();

    const std::string json_path = scratch + "/config.json";
    const std::string json_src =
        "{\n"
        "  \"appName\": \"CodeReader\",\n"
        "  \"server\": {\n"
        "    \"port\": 8080,\n"
        "    \"tls\": true\n"
        "  },\n"
        "  \"items\": [\n"
        "    {\"id\": 1, \"label\": \"alpha\"},\n"
        "    {\"id\": 2, \"label\": \"beta\"}\n"
        "  ]\n"
        "}\n";
    WriteText(json_path, json_src);
    reg.OpenDocument("m3:json_ok", json_path);
    auto doc = reg.GetDocument("m3:json_ok");
    auto res = TreeSitterEngine::ParseDocument(doc, "m3:json_ok", "config.json");
    auto syn = doc ? doc->GetParsedSyntax() : nullptr;

    t.Check(res.ok && res.language == "JSON" && res.is_data_format && !res.has_syntax_error && syn,
            "JSON file parses cleanly as data format without syntax errors");

    const OutlineNode* app_name = FindOutlineByName(res.outline, "appName");
    const OutlineNode* server = FindOutlineByName(res.outline, "server");
    const OutlineNode* port = FindOutlineByName(res.outline, "port");
    const OutlineNode* items = FindOutlineByName(res.outline, "items");
    const OutlineNode* elem0 = items ? FindOutlineByName(items->children, "[0]") : nullptr;
    const OutlineNode* alpha_label = elem0 ? FindOutlineByName(elem0->children, "label") : nullptr;

    t.Check(app_name && app_name->kind == "JSON_KEY" && app_name->detail == "\"CodeReader\"",
            "JSON primitive key outline has kind=JSON_KEY and value preview");
    t.Check(server && server->kind == "JSON_OBJECT" && server->detail == "{Object}" && port && port->start_line == 4,
            "JSON object outline builds {Object} hierarchy with exact line numbers");
    t.Check(items && items->kind == "JSON_ARRAY" && items->detail == "[Array]" &&
                elem0 && elem0->kind == "JSON_OBJECT" && alpha_label && alpha_label->start_line == 8,
            "JSON array outline builds [Array] -> [0] -> nested keys accurately");

    // Key vs String color distinction
    std::string line1 = doc->GetLineUtf8(1);
    t.Check(syn &&
                LineHasTokenKindAtText(*syn, line1, 1, "\"appName\"", SyntaxTokenKind::PROPERTY_OR_KEY) &&
                LineHasTokenKindAtText(*syn, line1, 1, "\"CodeReader\"", SyntaxTokenKind::STRING),
            "JSON key gets PROPERTY_OR_KEY while string value gets STRING");
    t.Check(syn && LineHasTokenKindAtText(*syn, doc->GetLineUtf8(3), 3, "8080", SyntaxTokenKind::NUMBER) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(4), 4, "true", SyntaxTokenKind::BOOL_OR_NULL),
            "JSON number and boolean tokens classified accurately");
    t.Check(res.fold_ranges.size() >= 3, "JSON multi-line objects and arrays produce foldRanges");

    // Broken JSON (missing trailing '}')
    const std::string broken_path = scratch + "/broken.json";
    const std::string broken_src =
        "{\n"
        "  \"validKey\": \"hello\",\n"
        "  \"nested\": {\n"
        "    \"count\": 42\n"
        "  }\n"; // missing outer closing brace
    WriteText(broken_path, broken_src);
    reg.OpenDocument("m3:json_broken", broken_path);
    auto bdoc = reg.GetDocument("m3:json_broken");
    auto bres = TreeSitterEngine::ParseDocument(bdoc, "m3:json_broken", "broken.json");
    auto bsyn = bdoc ? bdoc->GetParsedSyntax() : nullptr;

    t.Check(bres.ok && bres.has_syntax_error && !bres.outline.empty(),
            "Broken JSON (missing closing }) sets hasSyntaxError=true and recovers outline");
    const OutlineNode* b_valid = FindOutlineByName(bres.outline, "validKey");
    const OutlineNode* b_nested = FindOutlineByName(bres.outline, "nested");
    t.Check(b_valid != nullptr && b_nested != nullptr,
            "Broken JSON fault-tolerant outline still extracts validKey and nested");
    t.Check(bsyn && LineHasTokenKindAtText(*bsyn, bdoc->GetLineUtf8(1), 1, "\"validKey\"", SyntaxTokenKind::PROPERTY_OR_KEY) &&
                LineHasTokenKindAtText(*bsyn, bdoc->GetLineUtf8(1), 1, "\"hello\"", SyntaxTokenKind::STRING),
            "Broken JSON still colors surrounding keys and string literals accurately");
    // Unclosed '{' at line 0, col 0
    auto br_it = bsyn->bracket_matches.find(PackBracketPosKey(0, 0));
    t.Check(br_it != bsyn->bracket_matches.end() && !br_it->second.is_matched,
            "Broken JSON records unclosed '{' at 0:0 as is_matched=false");
}

void RunJson5Tests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 2. AT-LANG-05: JSON5 Tests ===\n";
    auto& reg = DocumentBufferRegistry::Instance();

    const std::string j5_path = scratch + "/settings.json5";
    const std::string j5_src =
        "{\n"
        "  // single-line comment\n"
        "  /* multi-line\n"
        "     block comment */\n"
        "  unquotedKey: 'single quoted \\\n"
        "continued string',\n"
        "  posNum: +10,\n"
        "  hexNum: 0xCAFE,\n"
        "  dotNum: .5,\n"
        "  infVal: Infinity,\n"
        "  nanVal: NaN,\n"
        "  flag: false,\n"
        "  emptyVal: null,\n"
        "  nested: {\n"
        "    arr: [1, 2,],\n"
        "  },\n"
        "}\n";
    WriteText(j5_path, j5_src);
    reg.OpenDocument("m3:json5", j5_path);
    auto doc = reg.GetDocument("m3:json5");
    auto res = TreeSitterEngine::ParseDocument(doc, "m3:json5", "settings.json5");
    auto syn = doc ? doc->GetParsedSyntax() : nullptr;

    t.Check(res.ok && res.language == "JSON5" && res.is_data_format && !res.has_syntax_error && syn,
            "JSON5 with comments, unquoted keys, single-quoted multiline strings, +10, 0xCAFE, .5, Infinity, NaN parses with 0 syntax errors");

    t.Check(syn &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(1), 1, "// single-line", SyntaxTokenKind::COMMENT) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(2), 2, "/* multi-line", SyntaxTokenKind::COMMENT) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(4), 4, "unquotedKey", SyntaxTokenKind::PROPERTY_OR_KEY) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(4), 4, "'single quoted", SyntaxTokenKind::STRING) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(6), 6, "+10", SyntaxTokenKind::NUMBER) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(7), 7, "0xCAFE", SyntaxTokenKind::NUMBER) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(8), 8, ".5", SyntaxTokenKind::NUMBER) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(9), 9, "Infinity", SyntaxTokenKind::NUMBER) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(10), 10, "NaN", SyntaxTokenKind::NUMBER) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(11), 11, "false", SyntaxTokenKind::BOOL_OR_NULL) &&
                LineHasTokenKindAtText(*syn, doc->GetLineUtf8(12), 12, "null", SyntaxTokenKind::BOOL_OR_NULL),
            "JSON5 L1 tokens classify COMMENT, PROPERTY_OR_KEY, STRING, NUMBER, BOOL_OR_NULL accurately");

    const OutlineNode* unq = FindOutlineByName(res.outline, "unquotedKey");
    const OutlineNode* hexn = FindOutlineByName(res.outline, "hexNum");
    const OutlineNode* arr = FindOutlineByName(res.outline, "arr");
    t.Check(unq && hexn && hexn->detail == "0xCAFE" && arr && arr->kind == "JSON_ARRAY",
            "JSON5 L2 outline captures unquoted keys, hex numbers, and nested arrays");
}

void RunGdscriptCSharpGenericTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 3. GDScript, C#, Generic Lexical & Bracket Matching Tests ===\n";
    auto& reg = DocumentBufferRegistry::Instance();

    // 3a. GDScript
    const std::string gd_path = scratch + "/Player.gd";
    const std::string gd_src =
        "class_name HeroController\n"
        "extends CharacterBody2D\n"
        "\n"
        "signal damaged(amount: int)\n"
        "@export var max_hp: int = 100\n"
        "const GRAVITY: float = 9.8\n"
        "\n"
        "class InnerHelper:\n"
        "\tfunc compute(x: int) -> int:\n"
        "\t\treturn x * 2\n"
        "\n"
        "func take_damage(dmg: int) -> void:\n"
        "\tif dmg > 0:\n"
        "\t\tmax_hp -= dmg\n"
        "\t\tdamaged.emit(dmg)\n";
    WriteText(gd_path, gd_src);
    reg.OpenDocument("m3:gd", gd_path);
    auto gddoc = reg.GetDocument("m3:gd");
    auto gdres = TreeSitterEngine::ParseDocument(gddoc, "m3:gd", "src/Player.gd");
    auto gdsyn = gddoc ? gddoc->GetParsedSyntax() : nullptr;

    t.Check(gdres.ok && gdres.language == "GDSCRIPT" && !gdres.is_data_format && !gdres.has_syntax_error,
            "GDScript parses cleanly without errors");
    const OutlineNode* gd_cls = FindOutlineByName(gdres.outline, "HeroController");
    const OutlineNode* gd_sig = FindOutlineByName(gdres.outline, "damaged");
    const OutlineNode* gd_var = FindOutlineByName(gdres.outline, "max_hp");
    const OutlineNode* gd_inner = FindOutlineByName(gdres.outline, "InnerHelper");
    const OutlineNode* gd_compute = gd_inner ? FindOutlineByName(gd_inner->children, "compute") : nullptr;
    const OutlineNode* gd_take = FindOutlineByName(gdres.outline, "take_damage");
    t.Check(gd_cls && gd_cls->kind == "CLASS" &&
                gd_sig && gd_sig->kind == "SIGNAL" &&
                gd_var && gd_var->kind == "FIELD" &&
                gd_inner && gd_inner->kind == "CLASS" &&
                gd_compute && gd_compute->kind == "METHOD" &&
                gd_take && gd_take->kind == "FUNCTION",
            "GDScript hierarchical outline extracts class_name, signal, var, inner class + method, and function");
    t.Check(gdsyn &&
                LineHasTokenKindAtText(*gdsyn, gddoc->GetLineUtf8(4), 4, "@export", SyntaxTokenKind::ANNOTATION) &&
                LineHasTokenKindAtText(*gdsyn, gddoc->GetLineUtf8(4), 4, "100", SyntaxTokenKind::NUMBER) &&
                LineHasTokenKindAtText(*gdsyn, gddoc->GetLineUtf8(11), 11, "func", SyntaxTokenKind::KEYWORD) &&
                LineHasTokenKindAtText(*gdsyn, gddoc->GetLineUtf8(11), 11, "take_damage", SyntaxTokenKind::FUNCTION),
            "GDScript L1 tokens classify ANNOTATION, NUMBER, KEYWORD, FUNCTION accurately");
    t.Check(gdres.fold_ranges.size() >= 3, "GDScript produces multi-line foldRanges");

    // 3b. C# with #region, syntax error recovery, and bracket matching
    const std::string cs_path = scratch + "/Inventory.cs";
    const std::string cs_src =
        "namespace Game.Core {\n"
        "    #region Items\n"
        "    public class Inventory {\n"
        "        private int _count = 0;\n"
        "        public int Count { get; set; }\n"
        "        public void AddItem(string id) {\n"
        "            // ignore \"{\" inside comment and \"}\" inside string\n"
        "            var s = \"{\";\n"
        "            if (id != null) {\n"
        "                _count += 1;\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    #endregion\n"
        "}\n";
    WriteText(cs_path, cs_src);
    reg.OpenDocument("m3:cs", cs_path);
    auto csdoc = reg.GetDocument("m3:cs");
    auto csres = TreeSitterEngine::ParseDocument(csdoc, "m3:cs", "Inventory.cs");
    auto cssyn = csdoc ? csdoc->GetParsedSyntax() : nullptr;

    t.Check(csres.ok && csres.language == "CSHARP" && !csres.has_syntax_error && cssyn,
            "C# file parses cleanly");
    const OutlineNode* cs_ns = FindOutlineByName(csres.outline, "Game.Core");
    const OutlineNode* cs_cls = cs_ns ? FindOutlineByName(cs_ns->children, "Inventory") : nullptr;
    const OutlineNode* cs_prop = cs_cls ? FindOutlineByName(cs_cls->children, "Count") : nullptr;
    const OutlineNode* cs_meth = cs_cls ? FindOutlineByName(cs_cls->children, "AddItem") : nullptr;
    t.Check(cs_ns && cs_ns->kind == "NAMESPACE" &&
                cs_cls && cs_cls->kind == "CLASS" &&
                cs_prop && cs_prop->kind == "PROPERTY" &&
                cs_meth && cs_meth->kind == "METHOD",
            "C# hierarchical outline extracts namespace -> class -> property & method");

    bool has_region_fold = false;
    for (const auto& fr : csres.fold_ranges) {
        if (fr.start_line == 2 && fr.end_line == 14) {
            has_region_fold = true;
        }
    }
    t.Check(has_region_fold, "C# #region .. #endregion produces fold range 2..14");

    // Bracket match: line 0 col 20 '{' pairs with line 14 col 0 '}' (comment/string braces ignored!)
    auto b_open = cssyn->bracket_matches.find(PackBracketPosKey(0, 20));
    auto b_close = cssyn->bracket_matches.find(PackBracketPosKey(14, 0));
    t.Check(b_open != cssyn->bracket_matches.end() && b_open->second.is_matched &&
                b_open->second.partner_line == 14 && b_open->second.partner_col == 0 &&
                b_close != cssyn->bracket_matches.end() && b_close->second.is_matched &&
                b_close->second.partner_line == 0 && b_close->second.partner_col == 20,
            "BracketMatchTable matches outer braces across comment/string decoys");

    // C# broken syntax recovery + unclosed bracket warning
    const std::string cs_bad_path = scratch + "/Broken.cs";
    const std::string cs_bad_src =
        "public class Broken {\n"
        "    public void GoodMethod() {\n"
        "        int x = 10;\n"
        "    // missing closing braces!\n";
    WriteText(cs_bad_path, cs_bad_src);
    reg.OpenDocument("m3:cs_bad", cs_bad_path);
    auto csb_doc = reg.GetDocument("m3:cs_bad");
    auto csb_res = TreeSitterEngine::ParseDocument(csb_doc, "m3:cs_bad", "Broken.cs");
    auto csb_syn = csb_doc ? csb_doc->GetParsedSyntax() : nullptr;
    t.Check(csb_res.ok && csb_res.has_syntax_error && csb_syn &&
                LineHasTokenKindAtText(*csb_syn, csb_doc->GetLineUtf8(2), 2, "10", SyntaxTokenKind::NUMBER),
            "Broken C# recovers L1 tokens without crashing");
    auto unclosed_it = csb_syn->bracket_matches.find(PackBracketPosKey(0, 20));
    t.Check(unclosed_it != csb_syn->bracket_matches.end() && !unclosed_it->second.is_matched,
            "Broken C# marks unclosed '{' with is_matched=false");

    // 3c. Generic Lexical (.glsl — non-Tree-sitter fallback)
    const std::string glsl_path = scratch + "/sample.glsl";
    WriteText(glsl_path, "void main() {\n  // hello\n  return;\n}\n");
    reg.OpenDocument("m3:glsl", glsl_path);
    auto glsl_res = TreeSitterEngine::ParseDocument(reg.GetDocument("m3:glsl"), "m3:glsl", "sample.glsl");
    t.Check(glsl_res.ok && glsl_res.language == "GENERIC_LEXICAL" && !glsl_res.fold_ranges.empty(),
            "GENERIC_LEXICAL (.glsl) extracts brace folds and lexical tokens");
}

void RunFoldProjectionMapTests(TestRunner& t) {
    std::cout << "\n=== 4. M06 FoldProjectionMap Tests ===\n";
    FoldProjectionMap fpm;
    // Total 100 physical lines, collapse [20..50] (hides 21..50 = 30 lines) and nested [25..30]
    fpm.Reset(100, {FoldRange{20, 50}, FoldRange{25, 30}, FoldRange{70, 80}});

    t.Check(fpm.VisibleRowCount() == 100 - 30 - 10,
            "FoldProjectionMap VisibleRowCount subtracts merged hidden spans (60)");
    // Physical line 20 (0-based 19) -> visible row 19; visible row 20 -> physical line 51 (0-based 50)
    t.Check(fpm.VisibleRowToPhysicalLine0(19) == 19 &&
                fpm.VisibleRowToPhysicalLine0(20) == 50,
            "Folding 20..50 causes visible row 19 (line 20) to jump directly to row 20 (line 51)");
    t.Check(fpm.VisibleRowToPhysicalLine0(39) == 69 &&
                fpm.VisibleRowToPhysicalLine0(40) == 80,
            "Second collapsed range 70..80 jumps line 70 (phys 69) -> line 81 (phys 80)");
    t.Check(fpm.IsPhysicalLineHidden0(20) && fpm.IsPhysicalLineHidden0(49) && !fpm.IsPhysicalLineHidden0(19) && !fpm.IsPhysicalLineHidden0(50),
            "IsPhysicalLineHidden0 accurately identifies hidden interior lines");
    t.Check(fpm.PhysicalLine0ToVisibleRow(34) == 19,
            "PhysicalLine0ToVisibleRow converges hidden line 35 onto collapsed header row 19");
    t.Check(fpm.IsFoldCollapsed1Based(20) && !fpm.IsFoldCollapsed1Based(21),
            "IsFoldCollapsed1Based reports collapsed headers in O(log K)");

    bool unfolded = fpm.UnfoldContainingLine1Based(35);
    t.Check(unfolded && !fpm.IsFoldCollapsed1Based(20) && fpm.IsFoldCollapsed1Based(25) &&
                !fpm.IsPhysicalLineHidden0(34) && fpm.VisibleRowCount() == 85 &&
                fpm.VisibleRowToPhysicalLine0(fpm.PhysicalLine0ToVisibleRow(34)) == 34,
            "UnfoldContainingLine1Based(35) unfolds 20..50 while preserving nested 25..30 and 70..80");
    bool unfolded_inner = fpm.UnfoldContainingLine1Based(28);
    t.Check(unfolded_inner && !fpm.IsFoldCollapsed1Based(25) && fpm.VisibleRowCount() == 90 &&
                fpm.VisibleRowToPhysicalLine0(34) == 34,
            "UnfoldContainingLine1Based(28) unfolds nested 25..30 while preserving 70..80");
}

void RunProjectTextSearchTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 5. M12 ProjectTextSearch (AT-SCOPE-01 & AT-SCOPE-02) Tests ===\n";
    const std::string root = scratch + "/proj_search";
    codereader::fs::MkdirRecursive(root);

    const std::string token = "MagicTokenXYZ";
    WriteText(root + "/.gitignore", "secret_dir/\n*.log\n!keep.log\n");
    WriteText(root + "/.git/config", "url = " + token + "\n");
    WriteText(root + "/node_modules/a.js", "const x = '" + token + "';\n");
    WriteText(root + "/build/gen.c", "const char* s = \"" + token + "\";\n");
    WriteText(root + "/secret_dir/key.cs", "string k = \"" + token + "\";\n");
    WriteText(root + "/debug.log", token + " in ignored log\n");
    WriteText(root + "/keep.log", token + " negated keep log\n");
    std::string bin_data = token;
    bin_data.push_back('\0');
    bin_data += "BINARY_PAYLOAD";
    WriteBytes(root + "/icon.bin", bin_data.data(), bin_data.size());
    WriteText(root + "/src/main.gd", "\tvar tag = \"" + token + "\"\n");

    // 5a. AT-SCOPE-01: Default search (18 dirs + .gitignore + binary skipped)
    auto r_def = ProjectTextSearch::SearchProject("t1", root, token, true, "", 1000);
    bool found_main = false;
    bool found_keep_log = false;
    bool leaked_excluded = false;
    for (const auto& it : r_def.items) {
        if (it.rel_path == "src/main.gd") found_main = true;
        else if (it.rel_path == "keep.log") found_keep_log = true;
        else leaked_excluded = true;
    }
    t.Check(r_def.ok && !r_def.cancelled && found_main && found_keep_log && !leaked_excluded,
            "AT-SCOPE-01: Default search skips .git/node_modules/build/secret_dir/*.log/binary and respects !keep.log");

    // Check linePreview trimming & match offsets on src/main.gd ("\tvar tag = \"MagicTokenXYZ\"")
    bool preview_ok = false;
    for (const auto& it : r_def.items) {
        if (it.rel_path == "src/main.gd") {
            std::string sub = it.line_preview.substr(
                it.preview_match_start_col,
                it.preview_match_end_col - it.preview_match_start_col);
            preview_ok = (it.line == 1 && it.start_col == 12 && sub == token);
        }
    }
    t.Check(preview_ok, "ProjectSearchMatchItem reports accurate 1-based line, char col, and preview match slice");

    // 5b. AT-SCOPE-02: Subdirectory override penetrates "build"
    auto r_build = ProjectTextSearch::SearchProject("t2", root, token, true, "build", 1000);
    t.Check(r_build.ok && r_build.total_matches == 1 && r_build.items.size() == 1 &&
                r_build.items[0].rel_path == "build/gen.c",
            "AT-SCOPE-02: subDirOverride='build' penetrates excluded build/ and reports relPath='build/gen.c'");

    // 5c. AT-SCOPE-02: Subdirectory override penetrates .gitignore "secret_dir"
    auto r_secret = ProjectTextSearch::SearchProject("t3", root, token, true, "/secret_dir/", 1000);
    t.Check(r_secret.ok && r_secret.total_matches == 1 && r_secret.items.size() == 1 &&
                r_secret.items[0].rel_path == "secret_dir/key.cs",
            "AT-SCOPE-02: subDirOverride='/secret_dir/' penetrates .gitignore and reports relPath='secret_dir/key.cs'");

    // 5d. Traversal / invalid override rejected
    auto r_bad = ProjectTextSearch::SearchProject("t4", root, token, true, "../outside", 1000);
    t.Check(!r_bad.ok, "subDirOverride with '..' traversal is rejected with ok=false");

    // 5e. Mid-search cancellation (< 20ms)
    CancelToken tok = std::make_shared<std::atomic<bool>>(true);
    auto t0 = std::chrono::steady_clock::now();
    auto r_cancel = ProjectTextSearch::SearchProject("t5", root, token, true, "", 1000, tok);
    double cancel_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    t.Check(r_cancel.ok && r_cancel.cancelled && r_cancel.items.empty() && cancel_ms < 20.0,
            "ProjectTextSearch cancels immediately (<20ms) when CancelToken is signaled");
}

void RunNavHistoryTests(TestRunner& t) {
    std::cout << "\n=== 6. M15 NavHistory (AT-HIST-01) Tests ===\n";
    auto& nav = NavHistoryManager::Instance();
    nav.Reset("proj_hist", "");

    NavHistoryEntry a{"A.cs", 40, 0, 35, 0.0};
    NavHistoryEntry b{"B.cs", 15, 0, 12, 0.0};
    NavHistoryEntry c{"C.cs", 88, 0, 80, 0.0};
    NavHistoryEntry d{"D.cs", 10, 0, 7, 0.0};

    std::string s1 = nav.RecordJump(a, b);
    std::string s2 = nav.RecordJump(b, c);
    t.Check(s1.find("\"cursor\":1") != std::string::npos &&
                s2.find("\"cursor\":2") != std::string::npos &&
                s2.find("\"canGoBack\":true") != std::string::npos &&
                s2.find("\"canGoForward\":false") != std::string::npos,
            "AT-HIST-01: A.cs:40 -> B.cs:15 -> C.cs:88 builds 3-entry stack at cursor=2");

    std::string b1 = nav.GoBack();
    std::string b2 = nav.GoBack();
    std::string b3 = nav.GoBack(); // at 0 -> hasTarget=false
    t.Check(b1.find("\"cursor\":1") != std::string::npos && b1.find("\"relPath\":\"B.cs\"") != std::string::npos &&
                b2.find("\"cursor\":0") != std::string::npos && b2.find("\"relPath\":\"A.cs\"") != std::string::npos &&
                b2.find("\"canGoBack\":false") != std::string::npos &&
                b3.find("\"hasTarget\":false") != std::string::npos,
            "AT-HIST-01: 2x GoBack visits B.cs:15 then A.cs:40, 3rd returns hasTarget=false");

    std::string f1 = nav.GoForward();
    std::string f2 = nav.GoForward();
    t.Check(f1.find("\"cursor\":1") != std::string::npos && f1.find("\"relPath\":\"B.cs\"") != std::string::npos &&
                f2.find("\"cursor\":2") != std::string::npos && f2.find("\"relPath\":\"C.cs\"") != std::string::npos &&
                f2.find("\"canGoForward\":false") != std::string::npos,
            "AT-HIST-01: 2x GoForward visits B.cs:15 then C.cs:88");

    std::string b_back = nav.GoBack(); // now at B.cs:15 (cursor=1)
    std::string s_branch = nav.RecordJump(b, d);
    t.Check(b_back.find("\"cursor\":1") != std::string::npos &&
                s_branch.find("\"cursor\":2") != std::string::npos &&
                s_branch.find("\"canGoForward\":false") != std::string::npos &&
                s_branch.find("C.cs") == std::string::npos &&
                s_branch.find("D.cs") != std::string::npos,
            "AT-HIST-01: Jumping to D.cs:10 from B.cs:15 truncates forward branch C.cs:88");

    // Persistence Reset round-trip
    std::string snap = nav.GetSnapshot();
    std::string restored = nav.Reset("proj_hist", snap);
    t.Check(restored.find("\"cursor\":2") != std::string::npos &&
                restored.find("\"relPath\":\"D.cs\"") != std::string::npos &&
                restored.find("\"canGoBack\":true") != std::string::npos,
            "NavHistoryManager::Reset restores persisted snapshot accurately");
}

} // namespace

int main() {
    auto t0 = std::chrono::steady_clock::now();
    std::string scratch = "/vol2/1000/code/Antigravity/CodeReader/build_host_m1/test_scratch_m3_" +
                          std::to_string(static_cast<uint64_t>(::getpid()));
    codereader::fs::RemoveAllRecursive(scratch);
    codereader::fs::MkdirRecursive(scratch);

    TestRunner runner;
    RunJsonTests(runner, scratch);
    RunJson5Tests(runner, scratch);
    RunGdscriptCSharpGenericTests(runner, scratch);
    RunFoldProjectionMapTests(runner);
    RunProjectTextSearchTests(runner, scratch);
    RunNavHistoryTests(runner);

    codereader::fs::RemoveAllRecursive(scratch);
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    std::cout << "\n========================================\n"
              << "M3 Syntax, Folding, Search & NavHistory Tests Summary: "
              << runner.passed << " passed, " << runner.failed << " failed ("
              << ms << " ms)\n"
              << "========================================\n";

    return runner.failed == 0 ? 0 : 1;
}
