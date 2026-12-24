#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "common/fs_util.h"
#include "render/typography_lru_cache.h"
#include "search_nav/in_file_search.h"
#include "text/document_buffer.h"
#include "text/line_column_mapper.h"

namespace {

using codereader::render::LruCache256;
using codereader::search_nav::InFileSearchManager;
using codereader::text::BuildExpandedLineMapping;
using codereader::text::ByteOffsetToCharCol;
using codereader::text::CharColToByteOffset;
using codereader::text::CharColToUtf16Offset;
using codereader::text::DocumentBuffer;
using codereader::text::DocumentBufferRegistry;
using codereader::text::ExtractIdentifierAtCharCol;
using codereader::text::PreviewEncoding;
using codereader::text::PreviewTier;
using codereader::text::Utf16OffsetToCharCol;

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

double ReadProcessRssMb() {
    FILE* fp = std::fopen("/proc/self/statm", "r");
    if (!fp) return 0.0;
    unsigned long total_pages = 0;
    unsigned long rss_pages = 0;
    if (std::fscanf(fp, "%lu %lu", &total_pages, &rss_pages) != 2) {
        rss_pages = 0;
    }
    std::fclose(fp);
    long page_size = ::sysconf(_SC_PAGESIZE);
    if (page_size <= 0) page_size = 4096;
    return (static_cast<double>(rss_pages) * static_cast<double>(page_size)) / (1024.0 * 1024.0);
}

void RunLineColumnMapperTests(TestRunner& t) {
    std::cout << "\n=== 1. LineColumnMapper Tests ===\n";

    // Line with leading \t (4-stop), CJK Chinese, mid-line \t, 4-byte Emoji (U+1F680), and identifier.
    // Raw chars:
    //  0: '\t'      (1 byte, visual_col 0 -> 4, expanded 4 spaces, u16: 0..3)
    //  1: '中'      (3 bytes, u16: 4)
    //  2: '文'      (3 bytes, u16: 5)
    //  3: '\t'      (1 byte, visual_col 6 -> 8, expanded 2 spaces, u16: 6..7)
    //  4: U+1F680   (4 bytes \xF0\x9F\x9A\x80, u16 surrogate pair: 8..9)
    //  5: ' '       (1 byte, u16: 10)
    //  6..15: "current_hp" (10 bytes, u16: 11..20)
    const std::string line = "\t中文\t\xF0\x9F\x9A\x80 current_hp = my_current_hp_ext;";
    auto m = BuildExpandedLineMapping(line.data(), line.size(), 4);

    t.Check(m.total_raw_chars == 37, "Total raw char count matches Unicode codepoints",
            "got=" + std::to_string(m.total_raw_chars));
    t.Check(m.expanded_utf8.rfind("    中文  \xF0\x9F\x9A\x80 current_hp", 0) == 0,
            "Tab stop expansion aligns first tab to 4 spaces and mid-line tab to 2 spaces");
    t.Check(m.total_u16_units == m.total_raw_chars + (4 - 1) + (2 - 1) + (2 - 1),
            "Total UTF-16 units accounts for tab spaces + supplementary surrogate pair");

    // Bidirectional zero-drift verification for every single raw char column
    bool all_bijective = true;
    for (uint32_t col = 0; col <= m.total_raw_chars; ++col) {
        uint32_t u16 = CharColToUtf16Offset(m, col);
        uint32_t round_col = Utf16OffsetToCharCol(m, u16);
        uint32_t byte_off = CharColToByteOffset(m, col);
        uint32_t byte_col = ByteOffsetToCharCol(m, byte_off);
        if (round_col != col || byte_col != col) {
            all_bijective = false;
            break;
        }
    }
    t.Check(all_bijective, "0-drift round-trip charCol <-> u16 <-> byteOffset across all columns");

    // Verify both halves of surrogate pair for U+1F680 (u16 offsets 8 and 9) map to char_col 4
    t.Check(Utf16OffsetToCharCol(m, 8) == 4 && Utf16OffsetToCharCol(m, 9) == 4,
            "Both UTF-16 surrogate units of U+1F680 map back to raw char_col 4");
    t.Check(Utf16OffsetToCharCol(m, 10) == 5 && Utf16OffsetToCharCol(m, 11) == 6,
            "Columns immediately after 4-byte Emoji do not drift");

    // Identifier extraction boundaries: current_hp vs my_current_hp_ext
    uint32_t s_col = 0, e_col = 0;
    std::string tok1 = ExtractIdentifierAtCharCol(line.data(), line.size(), m, 6, &s_col, &e_col);
    t.Check(tok1 == "current_hp" && s_col == 6 && e_col == 16,
            "ExtractIdentifierAtCharCol isolates current_hp with exact char cols");

    std::string tok2 = ExtractIdentifierAtCharCol(line.data(), line.size(), m, 22, &s_col, &e_col);
    t.Check(tok2 == "my_current_hp_ext" && s_col == 19 && e_col == 36,
            "ExtractIdentifierAtCharCol isolates my_current_hp_ext cleanly");

    std::string tok_ws = ExtractIdentifierAtCharCol(line.data(), line.size(), m, 5);
    t.Check(tok_ws.empty(), "ExtractIdentifierAtCharCol returns empty on whitespace");

    std::string tok_cjk = ExtractIdentifierAtCharCol(line.data(), line.size(), m, 1, &s_col, &e_col);
    t.Check(tok_cjk == "中文" && s_col == 1 && e_col == 3,
            "ExtractIdentifierAtCharCol extracts CJK identifier cleanly");
}

void RunDocumentBufferTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 2. DocumentBuffer & Registry Tests ===\n";
    const std::string dir = scratch + "/docs";
    codereader::fs::MkdirRecursive(dir);

    auto& reg = DocumentBufferRegistry::Instance();

    // 2a. 0-byte empty file
    WriteText(dir + "/empty.txt", "");
    auto r_empty = reg.OpenDocument("proj1:empty.txt", dir + "/empty.txt");
    auto d_empty = reg.GetDocument("proj1:empty.txt");
    t.Check(r_empty.ok && r_empty.tier == PreviewTier::TIER1_FULL &&
                r_empty.encoding == PreviewEncoding::UTF8 && r_empty.total_lines == 1 &&
                d_empty && d_empty->TotalLines() == 1 && d_empty->GetLineUtf8(0).empty(),
            "0-byte file opens as TIER1_FULL UTF-8 with 1 empty line");

    // 2b. UTF-8 with CRLF + reload increments doc_epoch
    WriteText(dir + "/crlf.gd", "line1\r\nline2\r\nline3");
    auto r_utf8 = reg.OpenDocument("proj1:crlf.gd", dir + "/crlf.gd");
    auto d_utf8_1 = reg.GetDocument("proj1:crlf.gd");
    uint64_t epoch1 = d_utf8_1 ? d_utf8_1->DocEpoch() : 0;
    t.Check(r_utf8.ok && r_utf8.tier == PreviewTier::TIER1_FULL && r_utf8.total_lines == 3 &&
                d_utf8_1 && d_utf8_1->GetLineUtf8(0) == "line1" && d_utf8_1->GetLineUtf8(2) == "line3",
            "UTF-8 CRLF strips \\r\\n cleanly on all lines");

    reg.OpenDocument("proj1:crlf.gd", dir + "/crlf.gd");
    auto d_utf8_2 = reg.GetDocument("proj1:crlf.gd");
    t.Check(d_utf8_2 && d_utf8_2->DocEpoch() > epoch1,
            "Reloading same docKey produces strictly higher doc_epoch");

    // 2c. UTF-8 BOM stripped cleanly
    std::string bom_data = "\xEF\xBB\xBF" "first_line\nsecond";
    WriteText(dir + "/utf8_bom.ts", bom_data);
    auto r_bom = reg.OpenDocument("proj1:utf8_bom.ts", dir + "/utf8_bom.ts");
    auto d_bom = reg.GetDocument("proj1:utf8_bom.ts");
    t.Check(r_bom.ok && r_bom.encoding == PreviewEncoding::UTF8_BOM &&
                d_bom && d_bom->GetLineUtf8(0) == "first_line",
            "UTF-8 BOM is stripped from L1:C0");

    // 2d. UTF-16 LE & UTF-16 BE with BOM + BOM-less UTF-16 LE
    std::vector<uint8_t> u16le = {0xFF, 0xFE, 'A', 0, 'B', 0, '\r', 0, '\n', 0, 0x2D, 0x4E}; // "AB\r\n中"
    WriteBytes(dir + "/u16le.txt", u16le.data(), u16le.size());
    auto r_u16le = reg.OpenDocument("proj1:u16le.txt", dir + "/u16le.txt");
    auto d_u16le = reg.GetDocument("proj1:u16le.txt");
    t.Check(r_u16le.ok && r_u16le.encoding == PreviewEncoding::UTF16_LE &&
                d_u16le && d_u16le->GetLineUtf8(0) == "AB" && d_u16le->GetLineUtf8(1) == "中",
            "UTF-16 LE BOM decodes ASCII + CJK + CRLF accurately");

    std::vector<uint8_t> u16be = {0xFE, 0xFF, 0, 'X', 0, 'Y', 0, '\n', 0x4E, 0x2D}; // "XY\n中"
    WriteBytes(dir + "/u16be.txt", u16be.data(), u16be.size());
    auto r_u16be = reg.OpenDocument("proj1:u16be.txt", dir + "/u16be.txt");
    auto d_u16be = reg.GetDocument("proj1:u16be.txt");
    t.Check(r_u16be.ok && r_u16be.encoding == PreviewEncoding::UTF16_BE &&
                d_u16be && d_u16be->GetLineUtf8(0) == "XY" && d_u16be->GetLineUtf8(1) == "中",
            "UTF-16 BE BOM decodes ASCII + CJK accurately");

    std::vector<uint8_t> bomless_le = {'h', 0, 'e', 0, 'l', 0, 'l', 0, 'o', 0, '!', 0};
    WriteBytes(dir + "/bomless_le.txt", bomless_le.data(), bomless_le.size());
    auto r_bl = reg.OpenDocument("proj1:bomless_le.txt", dir + "/bomless_le.txt");
    auto d_bl = reg.GetDocument("proj1:bomless_le.txt");
    t.Check(r_bl.ok && r_bl.encoding == PreviewEncoding::UTF16_LE &&
                d_bl && d_bl->GetLineUtf8(0) == "hello!",
            "BOM-less UTF-16 LE heuristic detects & decodes text");

    // 2e. Invalid GBK bytes -> U+FFFD + hasEncodingWarning = true without losing neighbors
    std::string bad_bytes = "head_";
    bad_bytes.push_back(static_cast<char>(0xB0));
    bad_bytes.push_back(static_cast<char>(0xA1));
    bad_bytes += "_tail";
    WriteBytes(dir + "/gbk.txt", bad_bytes.data(), bad_bytes.size());
    auto r_gbk = reg.OpenDocument("proj1:gbk.txt", dir + "/gbk.txt");
    auto d_gbk = reg.GetDocument("proj1:gbk.txt");
    t.Check(r_gbk.ok && r_gbk.has_encoding_warning &&
                d_gbk && d_gbk->GetLineUtf8(0) == "head_\xEF\xBF\xBD\xEF\xBF\xBD_tail",
            "Invalid GBK bytes replaced with U+FFFD and neighbors preserved");

    // 2f. ELF binary rejected
    std::vector<uint8_t> elf = {0x7F, 'E', 'L', 'F', 0x02, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
    WriteBytes(dir + "/app.so", elf.data(), elf.size());
    auto r_elf = reg.OpenDocument("proj1:app.so", dir + "/app.so");
    t.Check(r_elf.ok && r_elf.tier == PreviewTier::BINARY_REJECTED &&
                !reg.GetDocument("proj1:app.so"),
            "ELF binary rejected as BINARY_REJECTED");

    // 2g. 15,000-char ultra-long single line -> TIER2_LARGE_LITE + full ExtractTextRange (no 4096 truncation)
    std::string long_line = "\tSTART_";
    while (long_line.size() < 15000) {
        long_line += "seg" + std::to_string(long_line.size()) + "_";
    }
    long_line += "TAIL_END";
    WriteText(dir + "/long_line.js", long_line + "\nnext_line");
    auto r_long = reg.OpenDocument("proj1:long_line.js", dir + "/long_line.js");
    auto d_long = reg.GetDocument("proj1:long_line.js");
    std::string extracted_tail = d_long ? d_long->ExtractTextRange(0, 14950, 1, 4) : "";
    t.Check(r_long.ok && r_long.tier == PreviewTier::TIER2_LARGE_LITE &&
                r_long.max_line_bytes > 15000 &&
                extracted_tail.find("TAIL_END\nnext") != std::string::npos,
            "15,000-char ultra-long line enters TIER2_LARGE_LITE and ExtractTextRange preserves full tail");

    // 2h. 6 MB multi-line file -> TIER2_LARGE_LITE pread LRU random access + RSS check
    {
        const std::string line_prefix = "public int ComputeMetric_";
        const size_t n_lines = 130000; // ~6.6 MB
        std::string big;
        big.reserve(n_lines * 56);
        for (size_t i = 0; i < n_lines; ++i) {
            big += line_prefix + std::to_string(i) + "(int x) { return x + 1; }\n";
        }
        big += "// FINAL_LINE_MARKER";
        WriteText(dir + "/big_6mb.cs", big);

        double rss0 = ReadProcessRssMb();
        auto r_6mb = reg.OpenDocument("proj2:big_6mb.cs", dir + "/big_6mb.cs");
        auto d_6mb = reg.GetDocument("proj2:big_6mb.cs");
        double rss_delta = ReadProcessRssMb() - rss0;

        t.Check(r_6mb.ok && r_6mb.tier == PreviewTier::TIER2_LARGE_LITE &&
                    r_6mb.total_lines == n_lines + 1 &&
                    d_6mb &&
                    d_6mb->GetLineUtf8(0).find("ComputeMetric_0(") != std::string::npos &&
                    d_6mb->GetLineUtf8(65000).find("ComputeMetric_65000(") != std::string::npos &&
                    d_6mb->GetLineUtf8(static_cast<uint32_t>(n_lines)) == "// FINAL_LINE_MARKER",
                "6 MB file TIER2_LARGE_LITE pread LRU serves first, middle, and last line accurately");
        t.Check(rss_delta < 20.0,
                "6 MB TIER2_LARGE_LITE RSS delta stays strictly < 20 MB",
                "rss_delta_mb=" + std::to_string(rss_delta));
    }

    // 2i. 55 MB sparse file -> TIER3_OVERSIZE
    {
        std::string sparse = dir + "/oversize_55mb.log";
        int sfd = ::open(sparse.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (sfd >= 0) {
            ::ftruncate(sfd, static_cast<off_t>(55ULL * 1024ULL * 1024ULL));
            ::close(sfd);
        }
        auto r_55 = reg.OpenDocument("proj2:oversize.log", sparse);
        t.Check(r_55.ok && r_55.tier == PreviewTier::TIER3_OVERSIZE && r_55.total_lines == 0,
                "55 MB file rejected immediately as TIER3_OVERSIZE");
    }

    // 2j. Missing file & prefix cleanup
    auto r_miss = reg.OpenDocument("proj2:missing.txt", dir + "/nope.txt");
    t.Check(!r_miss.ok && r_miss.tier == PreviewTier::NOT_FOUND, "Missing file returns NOT_FOUND");
    uint32_t cleared_p1 = reg.ClearByPrefix("proj1:");
    t.Check(cleared_p1 >= 6 && !reg.GetDocument("proj1:crlf.gd") && reg.GetDocument("proj2:big_6mb.cs"),
            "ClearByPrefix removes only matching project documents");
    t.Check(reg.CloseDocument("proj2:big_6mb.cs") && !reg.CloseDocument("proj2:big_6mb.cs"),
            "CloseDocument returns true once and false on repeat");
}

void RunInFileSearchTests(TestRunner& t, const std::string& scratch) {
    std::cout << "\n=== 3. M11 InFileSearch Tests ===\n";
    const std::string path = scratch + "/search_sample.gd";
    const std::string content =
        "class_name HeroController\n"
        "\t中文变量 = hero_hp + HeroMax\n"
        "var hero_speed = 10\n"
        "func hero_step(): return 0\n";
    WriteText(path, content);

    auto& reg = DocumentBufferRegistry::Instance();
    reg.OpenDocument("search:sample", path);
    auto doc = reg.GetDocument("search:sample");
    auto& search = InFileSearchManager::Instance();

    // Case-sensitive: "Hero" appears 2 times (HeroController, HeroMax)
    auto r_cs = search.Search(doc, "search:sample", "Hero", true);
    t.Check(r_cs.ok && r_cs.total_matches == 2 && r_cs.active_index == 0 &&
                r_cs.active_match.line_idx == 0 && r_cs.active_match.start_char_col == 11 &&
                r_cs.active_match.end_char_col == 15,
            "Case-sensitive search finds 2 'Hero' matches with exact char columns");

    // Case-insensitive: "hero" matches 5 times (2 Hero + 3 hero)
    auto r_ci = search.Search(doc, "search:sample", "hero", false);
    t.Check(r_ci.ok && r_ci.total_matches == 5 && r_ci.active_index == 0,
            "Case-insensitive search finds all 5 'Hero'/'hero' matches");

    // CJK + Tab column accuracy on line 1 ("\t中文变量 = hero_hp + HeroMax"):
    // col 0='\t', col 1='中', 2='文', 3='变', 4='量', 5=' ', 6='=', 7=' ', 8..11='hero'
    auto step1 = search.StepMatch("search:sample", true);
    t.Check(step1.active_index == 1 && step1.active_match.line_idx == 1 &&
                step1.active_match.start_char_col == 8 && step1.active_match.end_char_col == 12,
            "Step forward lands on line 1 'hero_hp' at exact Tab+CJK char_col 8..12");

    // Wrap-around backward from 0 -> 4, forward from 4 -> 0
    search.StepMatch("search:sample", false); // back to 0
    auto wrap_back = search.StepMatch("search:sample", false);
    t.Check(wrap_back.active_index == 4 && wrap_back.active_match.line_idx == 3,
            "Step backward from index 0 wraps around to last match (index 4)");
    auto wrap_fwd = search.StepMatch("search:sample", true);
    t.Check(wrap_fwd.active_index == 0 && wrap_fwd.active_match.line_idx == 0,
            "Step forward from last match wraps around to index 0");

    // O(1) line_match_span_index check on line 1 (2 matches: hero_hp and HeroMax)
    auto snap = search.GetViewportSnapshot("search:sample");
    bool has_line1_span = false;
    if (snap.index) {
        auto span_it = snap.index->line_match_span_index.find(1);
        has_line1_span = (span_it != snap.index->line_match_span_index.end() &&
                          span_it->second.first == 1 && span_it->second.second == 2);
    }
    t.Check(has_line1_span,
            "line_match_span_index provides O(1) match span lookup for visible line 1");

    // Non-existent query -> 0 matches
    auto r_none = search.Search(doc, "search:sample", "ZZZZZ", true);
    t.Check(r_none.ok && r_none.total_matches == 0 && r_none.active_index == -1 && !r_none.has_active_match,
            "Non-existent query returns 0 matches and activeIndex=-1");

    // Empty query -> 0 matches
    auto r_empty = search.Search(doc, "search:sample", "", true);
    t.Check(r_empty.total_matches == 0 && r_empty.active_index == -1,
            "Empty query returns 0 matches");

    search.ClearSearch("search:sample");
    reg.CloseDocument("search:sample");
}

struct TestTypoKey {
    uint64_t doc_epoch = 0;
    uint32_t line_idx = 0;
    bool operator==(const TestTypoKey& o) const {
        return doc_epoch == o.doc_epoch && line_idx == o.line_idx;
    }
};

struct TestTypoKeyHash {
    size_t operator()(const TestTypoKey& k) const {
        return std::hash<uint64_t>{}(k.doc_epoch) ^ (std::hash<uint32_t>{}(k.line_idx) * 2654435761U);
    }
};

void RunLruCache256Tests(TestRunner& t) {
    std::cout << "\n=== 4. LruCache256 Tests ===\n";

    int deleted_count = 0;
    struct CountingDeleter {
        int* counter;
        void operator()(int&) const { (*counter)++; }
    };

    LruCache256<TestTypoKey, int, TestTypoKeyHash, CountingDeleter> cache(
        256, CountingDeleter{&deleted_count});

    for (uint32_t i = 0; i < 256; ++i) {
        cache.Put(TestTypoKey{1, i}, static_cast<int>(i * 10));
    }
    t.Check(cache.Size() == 256 && cache.Capacity() == 256, "Cache holds exactly 256 entries");

    // Promote key {1, 0} to MRU before inserting 257th item; {1, 1} should become the LRU victim.
    int* hit0 = cache.Get(TestTypoKey{1, 0});
    t.Check(hit0 && *hit0 == 0 && cache.HitCount() == 1, "Get promotes {1, 0} and increments HitCount");

    cache.Put(TestTypoKey{1, 256}, 2560);
    t.Check(cache.Size() == 256 && deleted_count == 1,
            "257th insert keeps Size=256 and invokes deleter on evicted LRU entry");
    t.Check(cache.Get(TestTypoKey{1, 0}) != nullptr &&
                cache.Get(TestTypoKey{1, 1}) == nullptr &&
                cache.MissCount() == 1,
            "{1, 0} survived eviction while oldest untouched {1, 1} was evicted");

    // Add epoch 2 entries (256-entry cache evicts 2 oldest epoch 1 entries, leaving 254 epoch 1 entries)
    cache.Put(TestTypoKey{2, 0}, 99);
    cache.Put(TestTypoKey{2, 1}, 100);
    size_t erased = cache.EraseIf([](const TestTypoKey& k) { return k.doc_epoch == 1; });
    t.Check(erased == 254 && cache.Size() == 2 && cache.Get(TestTypoKey{2, 1}) != nullptr,
            "EraseIf(doc_epoch == 1) evicts only epoch 1 entries while preserving epoch 2");
}

} // namespace

int main() {
    auto t0 = std::chrono::steady_clock::now();
    std::string scratch = "/vol2/1000/code/Antigravity/CodeReader/build_host_m1/test_scratch_m2_" +
                          std::to_string(static_cast<uint64_t>(::getpid()));
    codereader::fs::RemoveAllRecursive(scratch);
    codereader::fs::MkdirRecursive(scratch);

    TestRunner runner;
    RunLineColumnMapperTests(runner);
    RunDocumentBufferTests(runner, scratch);
    RunInFileSearchTests(runner, scratch);
    RunLruCache256Tests(runner);

    codereader::fs::RemoveAllRecursive(scratch);
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    std::cout << "\n========================================\n"
              << "M2 Viewport & Decoder Tests Summary: "
              << runner.passed << " passed, " << runner.failed << " failed ("
              << ms << " ms)\n"
              << "========================================\n";

    return runner.failed == 0 ? 0 : 1;
}
