#include "parser/tree_sitter_engine.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>
#include <tree_sitter/api.h>
#include <unordered_set>

#include "common/json_util.h"
#include "text/line_column_mapper.h"

extern "C" {
const TSLanguage* tree_sitter_gdscript(void);
const TSLanguage* tree_sitter_c_sharp(void);
const TSLanguage* tree_sitter_json(void);
const TSLanguage* tree_sitter_json5(void);
const TSLanguage* tree_sitter_c(void);
const TSLanguage* tree_sitter_cpp(void);
const TSLanguage* tree_sitter_java(void);
const TSLanguage* tree_sitter_python(void);
const TSLanguage* tree_sitter_rust(void);
const TSLanguage* tree_sitter_javascript(void);
const TSLanguage* tree_sitter_typescript(void);
const TSLanguage* tree_sitter_tsx(void);
}

namespace codereader::parser {

namespace {

struct ParserGuard {
    TSParser* p = nullptr;
    explicit ParserGuard() : p(ts_parser_new()) {}
    ~ParserGuard() {
        if (p) ts_parser_delete(p);
    }
    ParserGuard(const ParserGuard&) = delete;
    ParserGuard& operator=(const ParserGuard&) = delete;
};

struct TreeGuard {
    TSTree* t = nullptr;
    explicit TreeGuard(TSTree* tree) : t(tree) {}
    ~TreeGuard() {
        if (t) ts_tree_delete(t);
    }
    TreeGuard(const TreeGuard&) = delete;
    TreeGuard& operator=(const TreeGuard&) = delete;
};

std::string AsciiLower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string TrimWhitespace(const std::string& s) {
    size_t l = 0;
    while (l < s.size() && (s[l] == ' ' || s[l] == '\t' || s[l] == '\r' || s[l] == '\n')) {
        ++l;
    }
    size_t r = s.size();
    while (r > l && (s[r - 1] == ' ' || s[r - 1] == '\t' || s[r - 1] == '\r' || s[r - 1] == '\n')) {
        --r;
    }
    return s.substr(l, r - l);
}

std::string TruncateUtf8Preview(const std::string& s, size_t max_chars = 32) {
    std::string cleaned;
    cleaned.reserve(std::min<size_t>(s.size(), max_chars * 4));
    for (char c : s) {
        if (c == '\r' || c == '\n' || c == '\t') {
            cleaned.push_back(' ');
        } else {
            cleaned.push_back(c);
        }
    }
    cleaned = TrimWhitespace(cleaned);

    size_t byte_pos = 0;
    size_t char_cnt = 0;
    while (byte_pos < cleaned.size() && char_cnt < max_chars) {
        uint8_t b = static_cast<uint8_t>(cleaned[byte_pos]);
        size_t adv = 1;
        if ((b & 0x80) == 0) adv = 1;
        else if ((b & 0xE0) == 0xC0) adv = 2;
        else if ((b & 0xF0) == 0xE0) adv = 3;
        else if ((b & 0xF8) == 0xF0) adv = 4;
        if (byte_pos + adv > cleaned.size()) break;
        byte_pos += adv;
        char_cnt++;
    }
    if (byte_pos >= cleaned.size()) {
        return cleaned;
    }

    // Rewind 3 chars for "..."
    size_t target = (max_chars > 3) ? (max_chars - 3) : max_chars;
    byte_pos = 0;
    char_cnt = 0;
    while (byte_pos < cleaned.size() && char_cnt < target) {
        uint8_t b = static_cast<uint8_t>(cleaned[byte_pos]);
        size_t adv = 1;
        if ((b & 0x80) == 0) adv = 1;
        else if ((b & 0xE0) == 0xC0) adv = 2;
        else if ((b & 0xF0) == 0xE0) adv = 3;
        else if ((b & 0xF8) == 0xF0) adv = 4;
        if (byte_pos + adv > cleaned.size()) break;
        byte_pos += adv;
        char_cnt++;
    }
    return cleaned.substr(0, byte_pos) + "...";
}

std::string NodeText(TSNode node, const std::string& src) {
    if (ts_node_is_null(node)) return "";
    uint32_t s = ts_node_start_byte(node);
    uint32_t e = ts_node_end_byte(node);
    if (s >= e || e > src.size()) return "";
    return src.substr(s, e - s);
}

std::string UnquoteJsonKey(const std::string& raw) {
    std::string t = TrimWhitespace(raw);
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') ||
                          (t.front() == '\'' && t.back() == '\''))) {
        std::string inner = t.substr(1, t.size() - 2);
        std::string out;
        out.reserve(inner.size());
        for (size_t i = 0; i < inner.size(); ++i) {
            if (inner[i] == '\\' && i + 1 < inner.size()) {
                char nxt = inner[++i];
                switch (nxt) {
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case '\\': out.push_back('\\'); break;
                    case '"': out.push_back('"'); break;
                    case '\'': out.push_back('\''); break;
                    default: out.push_back(nxt); break;
                }
            } else {
                out.push_back(inner[i]);
            }
        }
        return out;
    }
    return t;
}

uint32_t ByteColToUnicodeCharCol(const std::string& src, uint32_t line_start_byte, uint32_t target_byte) {
    if (target_byte <= line_start_byte || line_start_byte >= src.size()) {
        return 0;
    }
    uint32_t limit = std::min<uint32_t>(target_byte, static_cast<uint32_t>(src.size()));
    uint32_t col = 0;
    for (uint32_t i = line_start_byte; i < limit; ++i) {
        if ((static_cast<uint8_t>(src[i]) & 0xC0) != 0x80) {
            col++;
        }
    }
    return col;
}

uint32_t EffectiveNodeEndLine1Based(TSNode node) {
    TSPoint sp = ts_node_start_point(node);
    TSPoint ep = ts_node_end_point(node);
    uint32_t start_1 = sp.row + 1;
    uint32_t end_1 = (ep.column == 0 && ep.row > sp.row) ? ep.row : (ep.row + 1);
    return std::max(start_1, end_1);
}

void AddMultiLineByteSpan(
    uint32_t abs_start_byte,
    uint32_t abs_end_byte,
    SyntaxTokenKind kind,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens) {
    if (abs_start_byte >= abs_end_byte || line_starts.empty() || kind == SyntaxTokenKind::PLAIN) {
        return;
    }
    auto it = std::upper_bound(line_starts.begin(), line_starts.end(), abs_start_byte);
    size_t line_idx = (it == line_starts.begin()) ? 0 : static_cast<size_t>((it - line_starts.begin()) - 1);

    while (line_idx < line_starts.size()) {
        uint32_t ls = line_starts[line_idx];
        uint32_t ll = line_lengths[line_idx];
        uint32_t le = ls + ll;
        if (ls >= abs_end_byte) {
            break;
        }
        uint32_t seg_s = std::max(abs_start_byte, ls);
        uint32_t seg_e = std::min(abs_end_byte, le);
        if (seg_e > seg_s) {
            line_tokens[line_idx].push_back(LineTokenSpan{seg_s - ls, seg_e - ls, kind});
        }
        line_idx++;
    }
}

void NormalizeLineTokenSpans(std::vector<std::vector<LineTokenSpan>>& line_tokens) {
    for (auto& spans : line_tokens) {
        if (spans.size() <= 1) continue;
        std::sort(spans.begin(), spans.end(), [](const LineTokenSpan& a, const LineTokenSpan& b) {
            if (a.start_byte != b.start_byte) return a.start_byte < b.start_byte;
            return a.end_byte < b.end_byte;
        });
        std::vector<LineTokenSpan> merged;
        merged.reserve(spans.size());
        for (const auto& sp : spans) {
            if (sp.end_byte <= sp.start_byte) continue;
            if (merged.empty()) {
                merged.push_back(sp);
            } else {
                auto& prev = merged.back();
                if (sp.start_byte < prev.end_byte) {
                    if (sp.end_byte > prev.end_byte) {
                        LineTokenSpan tail = sp;
                        tail.start_byte = prev.end_byte;
                        if (tail.end_byte > tail.start_byte) {
                            merged.push_back(tail);
                        }
                    }
                } else if (sp.start_byte == prev.end_byte && sp.kind == prev.kind) {
                    prev.end_byte = sp.end_byte;
                } else {
                    merged.push_back(sp);
                }
            }
        }
        spans = std::move(merged);
    }
}

void NormalizeFoldRanges(std::vector<render::FoldRange>& ranges, uint32_t total_lines) {
    std::vector<render::FoldRange> valid;
    valid.reserve(ranges.size());
    for (const auto& r : ranges) {
        if (r.start_line >= 1 && r.end_line <= total_lines && r.end_line > r.start_line) {
            valid.push_back(r);
        }
    }
    std::sort(valid.begin(), valid.end(), [](const render::FoldRange& a, const render::FoldRange& b) {
        if (a.start_line != b.start_line) return a.start_line < b.start_line;
        return a.end_line > b.end_line;
    });
    ranges.clear();
    for (const auto& r : valid) {
        if (!ranges.empty() && ranges.back().start_line == r.start_line) {
            continue;
        }
        ranges.push_back(r);
    }
}

bool IsAlphaWord(const char* s) {
    if (!s || !s[0]) return false;
    for (size_t i = 0; s[i] != '\0'; ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

bool IsPascalCase(const std::string& s) {
    return !s.empty() && s[0] >= 'A' && s[0] <= 'Z';
}

// ----------------------------------------------------------------------------
// JSON & JSON5 L1 Tokens + L2 Outline + Fold Ranges
// ----------------------------------------------------------------------------
bool IsJsonLikeNodeComment(TSNode n) {
    const char* t = ts_node_type(n);
    return t && std::strcmp(t, "comment") == 0;
}

void CollectJsonL1Tokens(
    TSNode node,
    bool is_json5,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::vector<render::FoldRange>& fold_ranges) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    if (!ts_node_is_named(node)) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::PUNCTUATION, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) fold_ranges.push_back(render::FoldRange{sl, el});
        return;
    }
    if (std::strcmp(type, "string") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "number") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::NUMBER, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "true") == 0 || std::strcmp(type, "false") == 0 || std::strcmp(type, "null") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::BOOL_OR_NULL, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "object") == 0 || std::strcmp(type, "array") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
    }

    if (std::strcmp(type, "pair") == 0 || std::strcmp(type, "member") == 0) {
        const char* key_field = is_json5 ? "name" : "key";
        TSNode key_node = ts_node_child_by_field_name(node, key_field, static_cast<uint32_t>(std::strlen(key_field)));
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (!ts_node_is_null(key_node) && ts_node_eq(ch, key_node)) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::PROPERTY_OR_KEY, line_starts, line_lengths, line_tokens);
            } else {
                CollectJsonL1Tokens(ch, is_json5, src, line_starts, line_lengths, line_tokens, fold_ranges);
            }
        }
        return;
    }

    if (std::strcmp(type, "ERROR") == 0) {
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            bool is_key_candidate = cht && (std::strcmp(cht, "string") == 0 ||
                                            (is_json5 && std::strcmp(cht, "identifier") == 0));
            if (is_key_candidate) {
                bool next_is_colon = false;
                for (uint32_t j = i + 1; j < cnt; ++j) {
                    TSNode nxt = ts_node_child(node, j);
                    if (IsJsonLikeNodeComment(nxt)) continue;
                    const char* nt = ts_node_type(nxt);
                    next_is_colon = (nt && std::strcmp(nt, ":") == 0);
                    break;
                }
                if (next_is_colon) {
                    AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                         SyntaxTokenKind::PROPERTY_OR_KEY, line_starts, line_lengths, line_tokens);
                    continue;
                }
            }
            CollectJsonL1Tokens(ch, is_json5, src, line_starts, line_lengths, line_tokens, fold_ranges);
        }
        return;
    }

    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        CollectJsonL1Tokens(ts_node_child(node, i), is_json5, src, line_starts, line_lengths, line_tokens, fold_ranges);
    }
}

void BuildJsonOutlineFromObject(
    TSNode obj_node,
    bool is_json5,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_children);

void BuildJsonOutlineFromArray(
    TSNode arr_node,
    bool is_json5,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_children);

void BuildJsonOutlineEntry(
    const std::string& key_name,
    TSNode val_node,
    TSNode anchor_node,
    bool is_json5,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_list) {
    OutlineNode item;
    item.id = "n_" + std::to_string(++id_counter);
    item.name = key_name;

    TSPoint sp = ts_node_start_point(anchor_node);
    item.start_line = sp.row + 1;
    item.end_line = EffectiveNodeEndLine1Based(anchor_node);
    uint32_t line_start_b = (sp.row < line_starts.size()) ? line_starts[sp.row] : 0;
    item.start_col = ByteColToUnicodeCharCol(src, line_start_b, ts_node_start_byte(anchor_node));

    const char* vt = ts_node_is_null(val_node) ? "" : ts_node_type(val_node);
    if (vt && std::strcmp(vt, "object") == 0) {
        item.kind = "JSON_OBJECT";
        item.detail = "{Object}";
        BuildJsonOutlineFromObject(val_node, is_json5, src, line_starts, id_counter, item.children);
    } else if (vt && std::strcmp(vt, "array") == 0) {
        item.kind = "JSON_ARRAY";
        item.detail = "[Array]";
        BuildJsonOutlineFromArray(val_node, is_json5, src, line_starts, id_counter, item.children);
    } else if (vt && std::strcmp(vt, "ERROR") == 0) {
        // Inspect ERROR node children for nested object/array or value preview
        std::vector<OutlineNode> nested;
        BuildJsonOutlineFromObject(val_node, is_json5, src, line_starts, id_counter, nested);
        if (!nested.empty()) {
            item.kind = "JSON_OBJECT";
            item.detail = "{Object}";
            item.children = std::move(nested);
        } else {
            item.kind = "JSON_KEY";
            std::string raw_v = NodeText(val_node, src);
            item.detail = raw_v.empty() ? "<incomplete>" : TruncateUtf8Preview(raw_v, 32);
        }
    } else {
        item.kind = "JSON_KEY";
        std::string raw_v = ts_node_is_null(val_node) ? "" : NodeText(val_node, src);
        item.detail = raw_v.empty() ? "<incomplete>" : TruncateUtf8Preview(raw_v, 32);
    }
    out_list.push_back(std::move(item));
}

void BuildJsonOutlineFromObject(
    TSNode obj_node,
    bool is_json5,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_children) {
    uint32_t cnt = ts_node_child_count(obj_node);
    const char* key_field = is_json5 ? "name" : "key";
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(obj_node, i);
        const char* ct = ts_node_type(ch);
        if (!ct) continue;
        if (std::strcmp(ct, "pair") == 0 || std::strcmp(ct, "member") == 0) {
            TSNode key_n = ts_node_child_by_field_name(ch, key_field, static_cast<uint32_t>(std::strlen(key_field)));
            TSNode val_n = ts_node_child_by_field_name(ch, "value", 5);
            std::string key_name = UnquoteJsonKey(NodeText(key_n, src));
            if (key_name.empty()) key_name = "<key>";
            BuildJsonOutlineEntry(key_name, val_n, ch, is_json5, src, line_starts, id_counter, out_children);
        } else if (std::strcmp(ct, "ERROR") == 0) {
            // Fault-tolerant recovery inside ERROR nodes
            uint32_t ecnt = ts_node_child_count(ch);
            for (uint32_t j = 0; j < ecnt; ++j) {
                TSNode ech = ts_node_child(ch, j);
                const char* ect = ts_node_type(ech);
                if (!ect) continue;
                if (std::strcmp(ect, "pair") == 0 || std::strcmp(ect, "member") == 0) {
                    TSNode key_n = ts_node_child_by_field_name(ech, key_field, static_cast<uint32_t>(std::strlen(key_field)));
                    TSNode val_n = ts_node_child_by_field_name(ech, "value", 5);
                    std::string key_name = UnquoteJsonKey(NodeText(key_n, src));
                    if (!key_name.empty()) {
                        BuildJsonOutlineEntry(key_name, val_n, ech, is_json5, src, line_starts, id_counter, out_children);
                    }
                } else if (std::strcmp(ect, "object") == 0) {
                    BuildJsonOutlineFromObject(ech, is_json5, src, line_starts, id_counter, out_children);
                } else if (std::strcmp(ect, "string") == 0 || (is_json5 && std::strcmp(ect, "identifier") == 0)) {
                    uint32_t colon_idx = j + 1;
                    while (colon_idx < ecnt && IsJsonLikeNodeComment(ts_node_child(ch, colon_idx))) {
                        colon_idx++;
                    }
                    if (colon_idx < ecnt && std::strcmp(ts_node_type(ts_node_child(ch, colon_idx)), ":") == 0) {
                        uint32_t val_idx = colon_idx + 1;
                        while (val_idx < ecnt && IsJsonLikeNodeComment(ts_node_child(ch, val_idx))) {
                            val_idx++;
                        }
                        TSNode val_n = (val_idx < ecnt) ? ts_node_child(ch, val_idx) : TSNode{};
                        std::string key_name = UnquoteJsonKey(NodeText(ech, src));
                        if (!key_name.empty()) {
                            BuildJsonOutlineEntry(key_name, val_n, ech, is_json5, src, line_starts, id_counter, out_children);
                        }
                        if (val_idx < ecnt) j = val_idx;
                    }
                }
            }
        }
    }
}

void BuildJsonOutlineFromArray(
    TSNode arr_node,
    bool is_json5,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_children) {
    uint32_t cnt = ts_node_child_count(arr_node);
    uint32_t elem_idx = 0;
    constexpr uint32_t kMaxArrayOutlineItems = 200;
    for (uint32_t i = 0; i < cnt && elem_idx < kMaxArrayOutlineItems; ++i) {
        TSNode ch = ts_node_child(arr_node, i);
        if (!ts_node_is_named(ch) || IsJsonLikeNodeComment(ch)) continue;
        const char* ct = ts_node_type(ch);
        if (!ct || std::strcmp(ct, "ERROR") == 0) continue;
        std::string idx_name = "[" + std::to_string(elem_idx++) + "]";
        BuildJsonOutlineEntry(idx_name, ch, ch, is_json5, src, line_starts, id_counter, out_children);
    }
}

// Lightweight fallback scanner for severely broken JSON/JSON5 when AST yielded 0 top-level outline nodes
void FallbackScanBrokenJsonOutline(
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_root) {
    struct StackFrame {
        std::vector<OutlineNode>* target = nullptr;
        uint32_t array_idx = 0;
    };
    std::vector<OutlineNode> dummy_root;
    std::vector<StackFrame> stack;
    bool in_root_obj = false;

    const size_t n = src.size();
    size_t i = 0;
    uint32_t cur_line_idx = 0;
    auto update_line = [&](size_t pos) {
        while (cur_line_idx + 1 < line_starts.size() && line_starts[cur_line_idx + 1] <= pos) {
            cur_line_idx++;
        }
    };

    while (i < n) {
        char c = src[i];
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            while (i < n && src[i] != '\n') i++;
            continue;
        }
        if (c == '/' && i + 1 < n && src[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) i++;
            if (i + 1 < n) i += 2;
            continue;
        }
        if (c == '{') {
            if (!in_root_obj) {
                in_root_obj = true;
                stack.push_back(StackFrame{&out_root, 0});
            }
            i++;
            continue;
        }
        if (c == '}') {
            if (stack.size() > 1) stack.pop_back();
            i++;
            continue;
        }
        if (c == '"' || c == '\'') {
            char q = c;
            size_t key_s = i;
            i++;
            while (i < n) {
                if (src[i] == '\\' && i + 1 < n) {
                    i += 2;
                } else if (src[i] == q) {
                    i++;
                    break;
                } else {
                    i++;
                }
            }
            size_t key_e = i;
            size_t p = i;
            while (p < n && (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n')) p++;
            if (p < n && src[p] == ':') {
                p++;
                while (p < n && (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n')) p++;
                update_line(key_s);
                OutlineNode node;
                node.id = "n_" + std::to_string(++id_counter);
                node.name = UnquoteJsonKey(src.substr(key_s, key_e - key_s));
                node.start_line = cur_line_idx + 1;
                node.end_line = node.start_line;
                node.start_col = ByteColToUnicodeCharCol(src, line_starts[cur_line_idx], static_cast<uint32_t>(key_s));

                if (p < n && src[p] == '{') {
                    node.kind = "JSON_OBJECT";
                    node.detail = "{Object}";
                    std::vector<OutlineNode>* target = stack.empty() ? &out_root : stack.back().target;
                    target->push_back(std::move(node));
                    if (stack.size() < 16) {
                        stack.push_back(StackFrame{&target->back().children, 0});
                    }
                    i = p + 1;
                    continue;
                } else if (p < n && src[p] == '[') {
                    node.kind = "JSON_ARRAY";
                    node.detail = "[Array]";
                    std::vector<OutlineNode>* target = stack.empty() ? &out_root : stack.back().target;
                    target->push_back(std::move(node));
                    i = p + 1;
                    continue;
                } else {
                    size_t vs = p;
                    while (p < n && src[p] != ',' && src[p] != '}' && src[p] != ']' && src[p] != '\n') p++;
                    node.kind = "JSON_KEY";
                    node.detail = p > vs ? TruncateUtf8Preview(src.substr(vs, p - vs), 32) : "<incomplete>";
                    std::vector<OutlineNode>* target = stack.empty() ? &out_root : stack.back().target;
                    target->push_back(std::move(node));
                    i = p;
                    continue;
                }
            }
            continue;
        }
        i++;
    }
}

void BuildJsonRootOutline(
    TSNode root,
    bool is_json5,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    std::vector<OutlineNode>& out_outline) {
    uint32_t id_counter = 0;
    uint32_t cnt = ts_node_child_count(root);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(root, i);
        const char* ct = ts_node_type(ch);
        if (!ct) continue;
        if (std::strcmp(ct, "object") == 0) {
            BuildJsonOutlineFromObject(ch, is_json5, src, line_starts, id_counter, out_outline);
        } else if (std::strcmp(ct, "array") == 0) {
            BuildJsonOutlineFromArray(ch, is_json5, src, line_starts, id_counter, out_outline);
        } else if (std::strcmp(ct, "ERROR") == 0) {
            BuildJsonOutlineFromObject(ch, is_json5, src, line_starts, id_counter, out_outline);
        }
    }
    if (out_outline.empty() && !TrimWhitespace(src).empty()) {
        FallbackScanBrokenJsonOutline(src, line_starts, id_counter, out_outline);
    }
}

// ----------------------------------------------------------------------------
// GDScript L1 Tokens + L2 Outline + Fold Ranges
// ----------------------------------------------------------------------------
void CollectGdscriptL1AndFolds(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::vector<render::FoldRange>& fold_ranges,
    std::vector<uint32_t>& region_stack,
    bool in_annotation = false) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    if (!ts_node_is_named(node)) {
        SyntaxTokenKind k = SyntaxTokenKind::PUNCTUATION;
        if (in_annotation && std::strcmp(type, "@") == 0) {
            k = SyntaxTokenKind::ANNOTATION;
        } else if (IsAlphaWord(type)) {
            k = SyntaxTokenKind::KEYWORD;
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "region_start") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
        region_stack.push_back(ts_node_start_point(node).row + 1);
        return;
    }
    if (std::strcmp(type, "region_end") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
        if (!region_stack.empty()) {
            uint32_t sl = region_stack.back();
            region_stack.pop_back();
            uint32_t el = ts_node_start_point(node).row + 1;
            if (el > sl) fold_ranges.push_back(render::FoldRange{sl, el});
        }
        return;
    }
    if (std::strcmp(type, "comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "string") == 0 || std::strcmp(type, "string_name") == 0 ||
        std::strcmp(type, "node_path") == 0 || std::strcmp(type, "escape_sequence") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "integer") == 0 || std::strcmp(type, "float") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::NUMBER, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "true") == 0 || std::strcmp(type, "false") == 0 || std::strcmp(type, "null") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::BOOL_OR_NULL, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "static_keyword") == 0 || std::strcmp(type, "remote_keyword") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::KEYWORD, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "class_definition") == 0 ||
        std::strcmp(type, "function_definition") == 0 ||
        std::strcmp(type, "constructor_definition") == 0 ||
        std::strcmp(type, "enum_definition") == 0 ||
        std::strcmp(type, "if_statement") == 0 ||
        std::strcmp(type, "elif_clause") == 0 ||
        std::strcmp(type, "else_clause") == 0 ||
        std::strcmp(type, "for_statement") == 0 ||
        std::strcmp(type, "while_statement") == 0 ||
        std::strcmp(type, "match_statement") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
    }

    if (std::strcmp(type, "annotation") == 0) {
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            if (cht && std::strcmp(cht, "identifier") == 0) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
            } else {
                CollectGdscriptL1AndFolds(ch, src, line_starts, line_lengths, line_tokens, fold_ranges, region_stack, true);
            }
        }
        return;
    }

    if (std::strcmp(type, "identifier") == 0 || std::strcmp(type, "name") == 0) {
        TSNode parent = ts_node_parent(node);
        const char* ptype = ts_node_is_null(parent) ? "" : ts_node_type(parent);
        SyntaxTokenKind k = SyntaxTokenKind::PLAIN;
        if (in_annotation) {
            k = SyntaxTokenKind::ANNOTATION;
        } else if (ptype) {
            TSNode pname = ts_node_child_by_field_name(parent, "name", 4);
            bool is_name_field = (!ts_node_is_null(pname) && ts_node_eq(pname, node));
            if ((std::strcmp(ptype, "function_definition") == 0 && is_name_field) ||
                std::strcmp(ptype, "call") == 0 ||
                std::strcmp(ptype, "base_call") == 0 ||
                std::strcmp(ptype, "attribute_call") == 0) {
                k = SyntaxTokenKind::FUNCTION;
            } else if ((std::strcmp(ptype, "class_name_statement") == 0 ||
                        std::strcmp(ptype, "class_definition") == 0 ||
                        std::strcmp(ptype, "enum_definition") == 0) &&
                       is_name_field) {
                k = SyntaxTokenKind::TYPE;
            } else if (std::strcmp(ptype, "type") == 0 || std::strcmp(ptype, "extends_statement") == 0) {
                k = SyntaxTokenKind::TYPE;
            } else if ((std::strcmp(ptype, "variable_statement") == 0 ||
                        std::strcmp(ptype, "export_variable_statement") == 0 ||
                        std::strcmp(ptype, "onready_variable_statement") == 0 ||
                        std::strcmp(ptype, "const_statement") == 0 ||
                        std::strcmp(ptype, "signal_statement") == 0) &&
                       is_name_field) {
                k = SyntaxTokenKind::PROPERTY_OR_KEY;
            } else if (IsPascalCase(NodeText(node, src))) {
                k = SyntaxTokenKind::TYPE;
            }
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        CollectGdscriptL1AndFolds(
            ts_node_child(node, i), src, line_starts, line_lengths, line_tokens, fold_ranges, region_stack, false);
    }
}

OutlineNode MakeOutlineNode(
    uint32_t& id_counter,
    const std::string& name,
    const std::string& detail,
    const std::string& kind,
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts) {
    OutlineNode item;
    item.id = "n_" + std::to_string(++id_counter);
    item.name = name.empty() ? "<anonymous>" : name;
    item.detail = detail;
    item.kind = kind;
    TSPoint sp = ts_node_start_point(node);
    item.start_line = sp.row + 1;
    item.end_line = EffectiveNodeEndLine1Based(node);
    uint32_t ls = (sp.row < line_starts.size()) ? line_starts[sp.row] : 0;
    item.start_col = ByteColToUnicodeCharCol(src, ls, ts_node_start_byte(node));
    return item;
}

void BuildGdscriptOutline(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_list,
    bool inside_class) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    if (std::strcmp(type, "class_name_statement") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "class_name", "CLASS", node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "class_definition") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode cls = MakeOutlineNode(id_counter, NodeText(n, src), "class", "CLASS", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            uint32_t cnt = ts_node_child_count(body);
            for (uint32_t i = 0; i < cnt; ++i) {
                BuildGdscriptOutline(ts_node_child(body, i), src, line_starts, id_counter, cls.children, true);
            }
        }
        out_list.push_back(std::move(cls));
        return;
    }
    if (std::strcmp(type, "function_definition") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        std::string name = NodeText(n, src);
        std::string kind = (name == "_init") ? "CONSTRUCTOR" : (inside_class ? "METHOD" : "FUNCTION");
        out_list.push_back(MakeOutlineNode(id_counter, name, "func", kind, node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "constructor_definition") == 0) {
        out_list.push_back(MakeOutlineNode(id_counter, "_init", "func", "CONSTRUCTOR", node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "signal_statement") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "signal", "SIGNAL", node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "enum_definition") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        std::string name = NodeText(n, src);
        out_list.push_back(MakeOutlineNode(id_counter, name.empty() ? "<enum>" : name, "enum", "ENUM", node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "const_statement") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "const", "CONSTANT", node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "variable_statement") == 0 ||
        std::strcmp(type, "export_variable_statement") == 0 ||
        std::strcmp(type, "onready_variable_statement") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "var", "FIELD", node, src, line_starts));
        return;
    }

    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        BuildGdscriptOutline(ts_node_child(node, i), src, line_starts, id_counter, out_list, inside_class);
    }
}

// ----------------------------------------------------------------------------
// C# L1 Tokens + L2 Outline + Fold Ranges
// ----------------------------------------------------------------------------
void CollectCSharpL1AndFolds(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::vector<render::FoldRange>& fold_ranges,
    std::vector<uint32_t>& region_stack,
    bool in_attribute = false) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    if (!ts_node_is_named(node)) {
        SyntaxTokenKind k = IsAlphaWord(type) ? SyntaxTokenKind::KEYWORD : SyntaxTokenKind::PUNCTUATION;
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "preproc_region") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
        region_stack.push_back(ts_node_start_point(node).row + 1);
        return;
    }
    if (std::strcmp(type, "preproc_endregion") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
        if (!region_stack.empty()) {
            uint32_t sl = region_stack.back();
            region_stack.pop_back();
            uint32_t el = ts_node_start_point(node).row + 1;
            if (el > sl) fold_ranges.push_back(render::FoldRange{sl, el});
        }
        return;
    }
    if (std::strcmp(type, "preproc_define") == 0 || std::strcmp(type, "preproc_undef") == 0 ||
        std::strcmp(type, "preproc_pragma") == 0 || std::strcmp(type, "preproc_nullable") == 0 ||
        std::strcmp(type, "preproc_error") == 0 || std::strcmp(type, "preproc_warning") == 0 ||
        std::strcmp(type, "preproc_line") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) fold_ranges.push_back(render::FoldRange{sl, el});
        return;
    }
    if (std::strcmp(type, "string_literal") == 0 ||
        std::strcmp(type, "verbatim_string_literal") == 0 ||
        std::strcmp(type, "raw_string_literal") == 0 ||
        std::strcmp(type, "character_literal") == 0 ||
        std::strcmp(type, "string_literal_content") == 0 ||
        std::strcmp(type, "string_content") == 0 ||
        std::strcmp(type, "escape_sequence") == 0 ||
        std::strcmp(type, "interpolation_quote") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "integer_literal") == 0 || std::strcmp(type, "real_literal") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::NUMBER, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "boolean_literal") == 0 || std::strcmp(type, "null_literal") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::BOOL_OR_NULL, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "predefined_type") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::TYPE, line_starts, line_lengths, line_tokens);
        return;
    }
    if (std::strcmp(type, "implicit_type") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::KEYWORD, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "namespace_declaration") == 0 ||
        std::strcmp(type, "class_declaration") == 0 ||
        std::strcmp(type, "interface_declaration") == 0 ||
        std::strcmp(type, "struct_declaration") == 0 ||
        std::strcmp(type, "record_declaration") == 0 ||
        std::strcmp(type, "enum_declaration") == 0 ||
        std::strcmp(type, "method_declaration") == 0 ||
        std::strcmp(type, "constructor_declaration") == 0 ||
        std::strcmp(type, "destructor_declaration") == 0 ||
        std::strcmp(type, "property_declaration") == 0 ||
        std::strcmp(type, "if_statement") == 0 ||
        std::strcmp(type, "for_statement") == 0 ||
        std::strcmp(type, "foreach_statement") == 0 ||
        std::strcmp(type, "while_statement") == 0 ||
        std::strcmp(type, "do_statement") == 0 ||
        std::strcmp(type, "switch_statement") == 0 ||
        std::strcmp(type, "try_statement") == 0 ||
        std::strcmp(type, "catch_clause") == 0 ||
        std::strcmp(type, "finally_clause") == 0 ||
        std::strcmp(type, "block") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
    }

    if (std::strcmp(type, "attribute") == 0) {
        TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (!ts_node_is_null(name_n) && ts_node_eq(ch, name_n)) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
            } else {
                CollectCSharpL1AndFolds(ch, src, line_starts, line_lengths, line_tokens, fold_ranges, region_stack, true);
            }
        }
        return;
    }

    if (std::strcmp(type, "identifier") == 0) {
        TSNode parent = ts_node_parent(node);
        const char* ptype = ts_node_is_null(parent) ? "" : ts_node_type(parent);
        SyntaxTokenKind k = SyntaxTokenKind::PLAIN;
        if (in_attribute) {
            k = SyntaxTokenKind::ANNOTATION;
        } else if (ptype) {
            TSNode pname = ts_node_child_by_field_name(parent, "name", 4);
            TSNode ptype_f = ts_node_child_by_field_name(parent, "type", 4);
            bool is_name_field = (!ts_node_is_null(pname) && ts_node_eq(pname, node));
            bool is_type_field = (!ts_node_is_null(ptype_f) && ts_node_eq(ptype_f, node));

            if ((std::strcmp(ptype, "method_declaration") == 0 ||
                 std::strcmp(ptype, "local_function_statement") == 0 ||
                 std::strcmp(ptype, "constructor_declaration") == 0 ||
                 std::strcmp(ptype, "destructor_declaration") == 0) &&
                is_name_field) {
                k = SyntaxTokenKind::FUNCTION;
            } else if (std::strcmp(ptype, "invocation_expression") == 0) {
                k = SyntaxTokenKind::FUNCTION;
            } else if (std::strcmp(ptype, "member_access_expression") == 0 && is_name_field) {
                TSNode gp = ts_node_parent(parent);
                const char* gpt = ts_node_is_null(gp) ? "" : ts_node_type(gp);
                if (gpt && std::strcmp(gpt, "invocation_expression") == 0) {
                    k = SyntaxTokenKind::FUNCTION;
                } else {
                    k = SyntaxTokenKind::PROPERTY_OR_KEY;
                }
            } else if (std::strcmp(ptype, "class_declaration") == 0 ||
                       std::strcmp(ptype, "interface_declaration") == 0 ||
                       std::strcmp(ptype, "struct_declaration") == 0 ||
                       std::strcmp(ptype, "record_declaration") == 0 ||
                       std::strcmp(ptype, "enum_declaration") == 0 ||
                       std::strcmp(ptype, "delegate_declaration") == 0 ||
                       std::strcmp(ptype, "namespace_declaration") == 0 ||
                       std::strcmp(ptype, "file_scoped_namespace_declaration") == 0 ||
                       std::strcmp(ptype, "generic_name") == 0 ||
                       std::strcmp(ptype, "base_list") == 0 ||
                       std::strcmp(ptype, "type_argument_list") == 0 ||
                       is_type_field) {
                k = SyntaxTokenKind::TYPE;
            } else if (std::strcmp(ptype, "property_declaration") == 0 ||
                       std::strcmp(ptype, "variable_declarator") == 0 ||
                       std::strcmp(ptype, "enum_member_declaration") == 0 ||
                       std::strcmp(ptype, "event_declaration") == 0) {
                k = SyntaxTokenKind::PROPERTY_OR_KEY;
            } else if (IsPascalCase(NodeText(node, src))) {
                k = SyntaxTokenKind::TYPE;
            }
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        CollectCSharpL1AndFolds(
            ts_node_child(node, i), src, line_starts, line_lengths, line_tokens, fold_ranges, region_stack, false);
    }
}

void BuildCSharpOutline(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_list) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    auto recurse_children = [&](TSNode container, std::vector<OutlineNode>& target) {
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            BuildCSharpOutline(ts_node_child(container, i), src, line_starts, id_counter, target);
        }
    };

    if (std::strcmp(type, "namespace_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode ns = MakeOutlineNode(id_counter, NodeText(n, src), "namespace", "NAMESPACE", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) recurse_children(body, ns.children);
        out_list.push_back(std::move(ns));
        return;
    }
    if (std::strcmp(type, "file_scoped_namespace_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode ns = MakeOutlineNode(id_counter, NodeText(n, src), "namespace", "NAMESPACE", node, src, line_starts);
        out_list.push_back(std::move(ns));
        return;
    }
    if (std::strcmp(type, "class_declaration") == 0 ||
        std::strcmp(type, "interface_declaration") == 0 ||
        std::strcmp(type, "struct_declaration") == 0 ||
        std::strcmp(type, "record_declaration") == 0 ||
        std::strcmp(type, "enum_declaration") == 0) {
        const char* kind = "CLASS";
        const char* detail = "class";
        if (std::strcmp(type, "interface_declaration") == 0) { kind = "INTERFACE"; detail = "interface"; }
        else if (std::strcmp(type, "struct_declaration") == 0) { kind = "STRUCT"; detail = "struct"; }
        else if (std::strcmp(type, "record_declaration") == 0) { kind = "STRUCT"; detail = "record"; }
        else if (std::strcmp(type, "enum_declaration") == 0) { kind = "ENUM"; detail = "enum"; }

        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode item = MakeOutlineNode(id_counter, NodeText(n, src), detail, kind, node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) recurse_children(body, item.children);
        out_list.push_back(std::move(item));
        return;
    }
    if (std::strcmp(type, "method_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "method", "METHOD", node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "constructor_declaration") == 0 ||
        std::strcmp(type, "destructor_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "constructor", "CONSTRUCTOR", node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "property_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "property", "PROPERTY", node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "event_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "event", "FIELD", node, src, line_starts));
        return;
    }
    if (std::strcmp(type, "field_declaration") == 0 || std::strcmp(type, "event_field_declaration") == 0) {
        const char* detail = (std::strcmp(type, "event_field_declaration") == 0) ? "event" : "field";
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (std::strcmp(ts_node_type(ch), "variable_declaration") == 0) {
                uint32_t vcnt = ts_node_child_count(ch);
                for (uint32_t j = 0; j < vcnt; ++j) {
                    TSNode vch = ts_node_child(ch, j);
                    if (std::strcmp(ts_node_type(vch), "variable_declarator") == 0) {
                        TSNode vn = ts_node_child_by_field_name(vch, "name", 4);
                        if (!ts_node_is_null(vn)) {
                            out_list.push_back(MakeOutlineNode(id_counter, NodeText(vn, src), detail, "FIELD", node, src, line_starts));
                        }
                    }
                }
            }
        }
        return;
    }
    if (std::strcmp(type, "enum_member_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "enum", "CONSTANT", node, src, line_starts));
        return;
    }

    recurse_children(node, out_list);
}

// ----------------------------------------------------------------------------
// C / C++ L1 Tokens + L2 Outline + Fold Ranges
// ----------------------------------------------------------------------------
bool ContainsWordToken(const std::string& src, const char* word) {
    size_t wlen = std::strlen(word);
    if (wlen == 0 || src.size() < wlen) return false;
    size_t pos = 0;
    while ((pos = src.find(word, pos)) != std::string::npos) {
        bool left_ok = (pos == 0) || !text::IsIdentifierByte(static_cast<uint8_t>(src[pos - 1]));
        bool right_ok = (pos + wlen >= src.size()) || !text::IsIdentifierByte(static_cast<uint8_t>(src[pos + wlen]));
        if (left_ok && right_ok) {
            return true;
        }
        pos += wlen;
    }
    return false;
}

bool HasCppHeaderTokens(const std::string& src) {
    if (src.find("::") != std::string::npos) return true;
    static const char* const kCppWords[] = {
        "class", "namespace", "template", "virtual",
        "public", "private", "protected", "nullptr",
        "constexpr", "typename", "override"
    };
    for (const char* w : kCppWords) {
        if (ContainsWordToken(src, w)) return true;
    }
    return false;
}

bool IsCCppFunctionDeclaratorName(TSNode node) {
    TSNode cur = node;
    for (int depth = 0; depth < 16; ++depth) {
        TSNode p = ts_node_parent(cur);
        if (ts_node_is_null(p)) return false;
        const char* ptype = ts_node_type(p);
        if (!ptype) return false;

        if (std::strcmp(ptype, "function_declarator") == 0) {
            TSNode d = ts_node_child_by_field_name(p, "declarator", 10);
            return !ts_node_is_null(d) && ts_node_eq(d, cur);
        }
        if (std::strcmp(ptype, "qualified_identifier") == 0 ||
            std::strcmp(ptype, "template_function") == 0 ||
            std::strcmp(ptype, "template_method") == 0) {
            TSNode n = ts_node_child_by_field_name(p, "name", 4);
            if (!ts_node_is_null(n) && ts_node_eq(n, cur)) {
                cur = p;
                continue;
            }
            return false;
        }
        if (std::strcmp(ptype, "pointer_declarator") == 0) {
            TSNode d = ts_node_child_by_field_name(p, "declarator", 10);
            if (!ts_node_is_null(d) && ts_node_eq(d, cur)) {
                cur = p;
                continue;
            }
            return false;
        }
        if (std::strcmp(ptype, "reference_declarator") == 0 ||
            std::strcmp(ptype, "parenthesized_declarator") == 0 ||
            std::strcmp(ptype, "attributed_declarator") == 0) {
            cur = p;
            continue;
        }
        return false;
    }
    return false;
}

bool IsCCppCallFunctionNode(TSNode node) {
    TSNode cur = node;
    for (int depth = 0; depth < 12; ++depth) {
        TSNode p = ts_node_parent(cur);
        if (ts_node_is_null(p)) return false;
        const char* ptype = ts_node_type(p);
        if (!ptype) return false;

        if (std::strcmp(ptype, "call_expression") == 0) {
            TSNode fn = ts_node_child_by_field_name(p, "function", 8);
            return !ts_node_is_null(fn) && ts_node_eq(fn, cur);
        }
        if (std::strcmp(ptype, "field_expression") == 0) {
            TSNode fld = ts_node_child_by_field_name(p, "field", 5);
            if (!ts_node_is_null(fld) && ts_node_eq(fld, cur)) {
                cur = p;
                continue;
            }
            return false;
        }
        if (std::strcmp(ptype, "qualified_identifier") == 0) {
            TSNode n = ts_node_child_by_field_name(p, "name", 4);
            if (!ts_node_is_null(n) && ts_node_eq(n, cur)) {
                cur = p;
                continue;
            }
            return false;
        }
        if (std::strcmp(ptype, "template_function") == 0 ||
            std::strcmp(ptype, "template_method") == 0) {
            TSNode n = ts_node_child_by_field_name(p, "name", 4);
            if (!ts_node_is_null(n) && ts_node_eq(n, cur)) {
                return true;
            }
            return false;
        }
        return false;
    }
    return false;
}

bool IsCCppFieldDeclarationMemberName(TSNode node) {
    TSNode cur = node;
    for (int depth = 0; depth < 12; ++depth) {
        TSNode p = ts_node_parent(cur);
        if (ts_node_is_null(p)) return false;
        const char* ptype = ts_node_type(p);
        if (!ptype) return false;

        if (std::strcmp(ptype, "field_declaration") == 0) {
            uint32_t cnt = ts_node_child_count(p);
            for (uint32_t i = 0; i < cnt; ++i) {
                if (ts_node_eq(ts_node_child(p, i), cur)) {
                    const char* fn = ts_node_field_name_for_child(p, i);
                    return fn && std::strcmp(fn, "declarator") == 0;
                }
            }
            return false;
        }
        if (std::strcmp(ptype, "pointer_declarator") == 0 ||
            std::strcmp(ptype, "array_declarator") == 0 ||
            std::strcmp(ptype, "init_declarator") == 0) {
            TSNode d = ts_node_child_by_field_name(p, "declarator", 10);
            if (!ts_node_is_null(d) && ts_node_eq(d, cur)) {
                cur = p;
                continue;
            }
            return false;
        }
        if (std::strcmp(ptype, "reference_declarator") == 0 ||
            std::strcmp(ptype, "parenthesized_declarator") == 0 ||
            std::strcmp(ptype, "attributed_declarator") == 0) {
            cur = p;
            continue;
        }
        return false;
    }
    return false;
}

void CollectCCppL1AndFolds(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::vector<render::FoldRange>& fold_ranges) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    if (!ts_node_is_named(node)) {
        SyntaxTokenKind k = SyntaxTokenKind::PUNCTUATION;
        if (type[0] == '#') {
            k = SyntaxTokenKind::ANNOTATION;
        } else if (std::strcmp(type, "nullptr") == 0 ||
                   std::strcmp(type, "true") == 0 ||
                   std::strcmp(type, "false") == 0) {
            k = SyntaxTokenKind::BOOL_OR_NULL;
        } else if (IsAlphaWord(type)) {
            k = SyntaxTokenKind::KEYWORD;
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) fold_ranges.push_back(render::FoldRange{sl, el});
        return;
    }

    if (std::strcmp(type, "string_literal") == 0 ||
        std::strcmp(type, "char_literal") == 0 ||
        std::strcmp(type, "raw_string_literal") == 0 ||
        std::strcmp(type, "system_lib_string") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "number_literal") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::NUMBER, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "true") == 0 ||
        std::strcmp(type, "false") == 0 ||
        std::strcmp(type, "null") == 0 ||
        std::strcmp(type, "nullptr") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::BOOL_OR_NULL, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "preproc_directive") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "preproc_def") == 0 ||
        std::strcmp(type, "preproc_function_def") == 0) {
        TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
        TSNode val_n = ts_node_child_by_field_name(node, "value", 5);
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (!ts_node_is_null(name_n) && ts_node_eq(ch, name_n)) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
            } else if (!ts_node_is_null(val_n) && ts_node_eq(ch, val_n)) {
                // Leave macro expansion body unforced (PLAIN) instead of coloring all preproc_arg as ANNOTATION.
            } else {
                CollectCCppL1AndFolds(ch, src, line_starts, line_lengths, line_tokens, fold_ranges);
            }
        }
        return;
    }

    if (std::strcmp(type, "preproc_call") == 0) {
        TSNode dir_n = ts_node_child_by_field_name(node, "directive", 9);
        if (!ts_node_is_null(dir_n)) {
            AddMultiLineByteSpan(ts_node_start_byte(dir_n), ts_node_end_byte(dir_n),
                                 SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
        }
        return;
    }

    if (std::strcmp(type, "preproc_ifdef") == 0 ||
        std::strcmp(type, "preproc_if") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
        TSNode name_n = (std::strcmp(type, "preproc_ifdef") == 0)
                            ? ts_node_child_by_field_name(node, "name", 4)
                            : TSNode{};
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (!ts_node_is_null(name_n) && ts_node_eq(ch, name_n)) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
            } else {
                CollectCCppL1AndFolds(ch, src, line_starts, line_lengths, line_tokens, fold_ranges);
            }
        }
        return;
    }

    if (std::strcmp(type, "primitive_type") == 0 ||
        std::strcmp(type, "type_identifier") == 0 ||
        std::strcmp(type, "sized_type_specifier") == 0 ||
        std::strcmp(type, "auto") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::TYPE, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "destructor_name") == 0 ||
        std::strcmp(type, "operator_name") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::FUNCTION, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "function_definition") == 0 ||
        std::strcmp(type, "class_specifier") == 0 ||
        std::strcmp(type, "struct_specifier") == 0 ||
        std::strcmp(type, "union_specifier") == 0 ||
        std::strcmp(type, "enum_specifier") == 0 ||
        std::strcmp(type, "namespace_definition") == 0 ||
        std::strcmp(type, "compound_statement") == 0 ||
        std::strcmp(type, "template_declaration") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
    }

    if (std::strcmp(type, "field_identifier") == 0) {
        SyntaxTokenKind k = SyntaxTokenKind::PROPERTY_OR_KEY;
        if (IsCCppFunctionDeclaratorName(node) || IsCCppCallFunctionNode(node)) {
            k = SyntaxTokenKind::FUNCTION;
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "identifier") == 0) {
        SyntaxTokenKind k = SyntaxTokenKind::PLAIN;
        if (IsCCppFunctionDeclaratorName(node) || IsCCppCallFunctionNode(node)) {
            k = SyntaxTokenKind::FUNCTION;
        } else if (IsCCppFieldDeclarationMemberName(node)) {
            k = SyntaxTokenKind::PROPERTY_OR_KEY;
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "namespace_identifier") == 0) {
        TSNode parent = ts_node_parent(node);
        const char* ptype = ts_node_is_null(parent) ? "" : ts_node_type(parent);
        if ((ptype && std::strcmp(ptype, "namespace_definition") == 0) ||
            IsPascalCase(NodeText(node, src))) {
            AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                                 SyntaxTokenKind::TYPE, line_starts, line_lengths, line_tokens);
        }
        return;
    }

    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        CollectCCppL1AndFolds(
            ts_node_child(node, i), src, line_starts, line_lengths, line_tokens, fold_ranges);
    }
}

std::string ExtractCCppDeclaratorName(TSNode decl, const std::string& src) {
    for (int depth = 0; depth < 24 && !ts_node_is_null(decl); ++depth) {
        const char* type = ts_node_type(decl);
        if (!type) break;

        if (std::strcmp(type, "identifier") == 0 ||
            std::strcmp(type, "field_identifier") == 0 ||
            std::strcmp(type, "type_identifier") == 0 ||
            std::strcmp(type, "namespace_identifier") == 0 ||
            std::strcmp(type, "destructor_name") == 0 ||
            std::strcmp(type, "operator_name") == 0 ||
            std::strcmp(type, "qualified_identifier") == 0) {
            return NodeText(decl, src);
        }
        if (std::strcmp(type, "template_function") == 0 ||
            std::strcmp(type, "template_method") == 0) {
            TSNode n = ts_node_child_by_field_name(decl, "name", 4);
            return NodeText(n, src);
        }
        if (std::strcmp(type, "function_declarator") == 0 ||
            std::strcmp(type, "pointer_declarator") == 0 ||
            std::strcmp(type, "array_declarator") == 0 ||
            std::strcmp(type, "init_declarator") == 0) {
            decl = ts_node_child_by_field_name(decl, "declarator", 10);
            continue;
        }
        if (std::strcmp(type, "reference_declarator") == 0 ||
            std::strcmp(type, "parenthesized_declarator") == 0 ||
            std::strcmp(type, "attributed_declarator") == 0) {
            TSNode next{};
            uint32_t cnt = ts_node_child_count(decl);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_child(decl, i);
                if (!ts_node_is_named(ch)) continue;
                const char* cht = ts_node_type(ch);
                if (!cht) continue;
                if (std::strcmp(cht, "type_qualifier") == 0 ||
                    std::strcmp(cht, "attribute_declaration") == 0 ||
                    std::strcmp(cht, "attribute_specifier") == 0 ||
                    std::strcmp(cht, "ms_declspec_modifier") == 0) {
                    continue;
                }
                next = ch;
                break;
            }
            decl = next;
            continue;
        }
        break;
    }
    return "";
}

bool ContainsFunctionDeclarator(TSNode decl) {
    for (int depth = 0; depth < 24 && !ts_node_is_null(decl); ++depth) {
        const char* type = ts_node_type(decl);
        if (!type) return false;
        if (std::strcmp(type, "function_declarator") == 0) {
            return true;
        }
        if (std::strcmp(type, "pointer_declarator") == 0 ||
            std::strcmp(type, "array_declarator") == 0 ||
            std::strcmp(type, "init_declarator") == 0) {
            decl = ts_node_child_by_field_name(decl, "declarator", 10);
            continue;
        }
        if (std::strcmp(type, "reference_declarator") == 0 ||
            std::strcmp(type, "parenthesized_declarator") == 0 ||
            std::strcmp(type, "attributed_declarator") == 0) {
            TSNode next{};
            uint32_t cnt = ts_node_child_count(decl);
            for (uint32_t i = 0; i < cnt; ++i) {
                TSNode ch = ts_node_child(decl, i);
                if (!ts_node_is_named(ch)) continue;
                const char* cht = ts_node_type(ch);
                if (!cht) continue;
                if (std::strcmp(cht, "type_qualifier") == 0 ||
                    std::strcmp(cht, "attribute_declaration") == 0 ||
                    std::strcmp(cht, "attribute_specifier") == 0 ||
                    std::strcmp(cht, "ms_declspec_modifier") == 0) {
                    continue;
                }
                next = ch;
                break;
            }
            decl = next;
            continue;
        }
        return false;
    }
    return false;
}

void BuildCCppOutline(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_list,
    bool inside_class) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    auto recurse_children = [&](TSNode container, std::vector<OutlineNode>& target, bool cls_ctx) {
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            BuildCCppOutline(ts_node_child(container, i), src, line_starts, id_counter, target, cls_ctx);
        }
    };

    if (std::strcmp(type, "compound_statement") == 0) {
        return;
    }

    if (std::strcmp(type, "namespace_definition") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode ns = MakeOutlineNode(id_counter, NodeText(n, src), "namespace", "NAMESPACE", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            recurse_children(body, ns.children, false);
        }
        out_list.push_back(std::move(ns));
        return;
    }

    if (std::strcmp(type, "class_specifier") == 0 ||
        std::strcmp(type, "struct_specifier") == 0 ||
        std::strcmp(type, "union_specifier") == 0) {
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (ts_node_is_null(body)) {
            return; // Forward declaration (e.g., `class Foo;`)
        }
        const char* kind = "STRUCT";
        const char* detail = "struct";
        if (std::strcmp(type, "class_specifier") == 0) {
            kind = "CLASS";
            detail = "class";
        } else if (std::strcmp(type, "union_specifier") == 0) {
            kind = "STRUCT";
            detail = "union";
        }
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode item = MakeOutlineNode(id_counter, NodeText(n, src), detail, kind, node, src, line_starts);
        recurse_children(body, item.children, true);
        out_list.push_back(std::move(item));
        return;
    }

    if (std::strcmp(type, "enum_specifier") == 0) {
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (ts_node_is_null(body)) {
            return;
        }
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "enum", "ENUM", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "function_definition") == 0) {
        TSNode decl = ts_node_child_by_field_name(node, "declarator", 10);
        std::string name = ExtractCCppDeclaratorName(decl, src);
        const char* kind = inside_class ? "METHOD" : "FUNCTION";
        const char* detail = inside_class ? "method" : "function";
        out_list.push_back(MakeOutlineNode(id_counter, name, detail, kind, node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "declaration") == 0 || std::strcmp(type, "field_declaration") == 0) {
        bool is_field_decl = (std::strcmp(type, "field_declaration") == 0);
        TSNode type_n = ts_node_child_by_field_name(node, "type", 4);
        if (!ts_node_is_null(type_n)) {
            const char* tt = ts_node_type(type_n);
            if (tt && (std::strcmp(tt, "class_specifier") == 0 ||
                       std::strcmp(tt, "struct_specifier") == 0 ||
                       std::strcmp(tt, "union_specifier") == 0 ||
                       std::strcmp(tt, "enum_specifier") == 0)) {
                BuildCCppOutline(type_n, src, line_starts, id_counter, out_list, inside_class);
            }
        }
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            const char* fn = ts_node_field_name_for_child(node, i);
            if (!fn || std::strcmp(fn, "declarator") != 0) continue;
            TSNode decl = ts_node_child(node, i);
            if (ContainsFunctionDeclarator(decl)) {
                std::string name = ExtractCCppDeclaratorName(decl, src);
                if (!name.empty()) {
                    const char* kind = inside_class ? "METHOD" : "FUNCTION";
                    const char* detail = inside_class ? "method" : "function";
                    out_list.push_back(MakeOutlineNode(id_counter, name, detail, kind, node, src, line_starts));
                }
            } else if (is_field_decl && inside_class) {
                std::string name = ExtractCCppDeclaratorName(decl, src);
                if (!name.empty()) {
                    out_list.push_back(MakeOutlineNode(id_counter, name, "field", "FIELD", node, src, line_starts));
                }
            }
        }
        return;
    }

    if (std::strcmp(type, "type_definition") == 0) {
        TSNode type_n = ts_node_child_by_field_name(node, "type", 4);
        if (!ts_node_is_null(type_n)) {
            const char* tt = ts_node_type(type_n);
            if (tt && (std::strcmp(tt, "struct_specifier") == 0 ||
                       std::strcmp(tt, "union_specifier") == 0 ||
                       std::strcmp(tt, "enum_specifier") == 0)) {
                TSNode body = ts_node_child_by_field_name(type_n, "body", 4);
                if (!ts_node_is_null(body)) {
                    TSNode tag_n = ts_node_child_by_field_name(type_n, "name", 4);
                    std::string name = NodeText(tag_n, src);
                    if (name.empty()) {
                        TSNode td_decl = ts_node_child_by_field_name(node, "declarator", 10);
                        name = ExtractCCppDeclaratorName(td_decl, src);
                    }
                    if (std::strcmp(tt, "enum_specifier") == 0) {
                        out_list.push_back(MakeOutlineNode(id_counter, name, "enum", "ENUM", node, src, line_starts));
                    } else {
                        const char* detail = (std::strcmp(tt, "union_specifier") == 0) ? "union" : "struct";
                        OutlineNode item = MakeOutlineNode(id_counter, name, detail, "STRUCT", node, src, line_starts);
                        recurse_children(body, item.children, true);
                        out_list.push_back(std::move(item));
                    }
                }
            }
        }
        return;
    }

    if (std::strcmp(type, "preproc_def") == 0 ||
        std::strcmp(type, "preproc_function_def") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        std::string name = NodeText(n, src);
        if (!name.empty()) {
            out_list.push_back(MakeOutlineNode(id_counter, name, "#define", "MACRO", node, src, line_starts));
        }
        return;
    }

    if (std::strcmp(type, "template_declaration") == 0) {
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (!ts_node_is_named(ch)) continue;
            const char* cht = ts_node_type(ch);
            if (cht && std::strcmp(cht, "template_parameter_list") == 0) continue;
            BuildCCppOutline(ch, src, line_starts, id_counter, out_list, inside_class);
        }
        return;
    }

    if (std::strcmp(type, "linkage_specification") == 0) {
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            BuildCCppOutline(body, src, line_starts, id_counter, out_list, inside_class);
            return;
        }
    }

    recurse_children(node, out_list, inside_class);
}

// ----------------------------------------------------------------------------
// Java L1 Tokens + L2 Outline + Fold Ranges
// ----------------------------------------------------------------------------
bool HasNamedChildOfType(TSNode node, const char* target_type) {
    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        TSNode ch = ts_node_child(node, i);
        const char* cht = ts_node_type(ch);
        if (cht && std::strcmp(cht, target_type) == 0) {
            return true;
        }
    }
    return false;
}

void CollectJavaL1AndFolds(
    TSNode node,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::vector<render::FoldRange>& fold_ranges) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    if (!ts_node_is_named(node)) {
        SyntaxTokenKind k = SyntaxTokenKind::PUNCTUATION;
        if (std::strcmp(type, "true") == 0 || std::strcmp(type, "false") == 0) {
            k = SyntaxTokenKind::BOOL_OR_NULL;
        } else if (IsAlphaWord(type)) {
            k = SyntaxTokenKind::KEYWORD;
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "line_comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "block_comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
        return;
    }

    if (std::strcmp(type, "character_literal") == 0 || std::strcmp(type, "text_block") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "string_literal") == 0) {
        if (!HasNamedChildOfType(node, "string_interpolation")) {
            AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                                 SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
            return;
        }
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            if (cht && (std::strcmp(cht, "string_fragment") == 0 ||
                        std::strcmp(cht, "multiline_string_fragment") == 0 ||
                        std::strcmp(cht, "escape_sequence") == 0 ||
                        !ts_node_is_named(ch))) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
            } else {
                CollectJavaL1AndFolds(ch, line_starts, line_lengths, line_tokens, fold_ranges);
            }
        }
        return;
    }

    if (std::strcmp(type, "decimal_integer_literal") == 0 ||
        std::strcmp(type, "hex_integer_literal") == 0 ||
        std::strcmp(type, "octal_integer_literal") == 0 ||
        std::strcmp(type, "binary_integer_literal") == 0 ||
        std::strcmp(type, "decimal_floating_point_literal") == 0 ||
        std::strcmp(type, "hex_floating_point_literal") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::NUMBER, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "true") == 0 ||
        std::strcmp(type, "false") == 0 ||
        std::strcmp(type, "null_literal") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::BOOL_OR_NULL, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "type_identifier") == 0 ||
        std::strcmp(type, "integral_type") == 0 ||
        std::strcmp(type, "floating_point_type") == 0 ||
        std::strcmp(type, "boolean_type") == 0 ||
        std::strcmp(type, "void_type") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::TYPE, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "marker_annotation") == 0 ||
        std::strcmp(type, "annotation") == 0) {
        TSNode name_n = ts_node_child_by_field_name(node, "name", 4);
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            if ((!ts_node_is_null(name_n) && ts_node_eq(ch, name_n)) ||
                (cht && std::strcmp(cht, "@") == 0)) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
            } else {
                CollectJavaL1AndFolds(ch, line_starts, line_lengths, line_tokens, fold_ranges);
            }
        }
        return;
    }

    if (std::strcmp(type, "class_declaration") == 0 ||
        std::strcmp(type, "interface_declaration") == 0 ||
        std::strcmp(type, "enum_declaration") == 0 ||
        std::strcmp(type, "record_declaration") == 0 ||
        std::strcmp(type, "annotation_type_declaration") == 0 ||
        std::strcmp(type, "method_declaration") == 0 ||
        std::strcmp(type, "constructor_declaration") == 0 ||
        std::strcmp(type, "compact_constructor_declaration") == 0 ||
        std::strcmp(type, "block") == 0 ||
        std::strcmp(type, "switch_expression") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
    }

    if (std::strcmp(type, "identifier") == 0) {
        TSNode parent = ts_node_parent(node);
        const char* ptype = ts_node_is_null(parent) ? "" : ts_node_type(parent);
        SyntaxTokenKind k = SyntaxTokenKind::PLAIN;
        if (ptype) {
            TSNode pname = ts_node_child_by_field_name(parent, "name", 4);
            bool is_name_field = (!ts_node_is_null(pname) && ts_node_eq(pname, node));
            if ((std::strcmp(ptype, "method_declaration") == 0 ||
                 std::strcmp(ptype, "constructor_declaration") == 0 ||
                 std::strcmp(ptype, "compact_constructor_declaration") == 0 ||
                 std::strcmp(ptype, "method_invocation") == 0) &&
                is_name_field) {
                k = SyntaxTokenKind::FUNCTION;
            } else if (std::strcmp(ptype, "method_reference") == 0) {
                uint32_t pcnt = ts_node_child_count(parent);
                if (pcnt > 0 && ts_node_eq(ts_node_child(parent, pcnt - 1), node)) {
                    k = SyntaxTokenKind::FUNCTION;
                }
            } else if ((std::strcmp(ptype, "class_declaration") == 0 ||
                        std::strcmp(ptype, "interface_declaration") == 0 ||
                        std::strcmp(ptype, "enum_declaration") == 0 ||
                        std::strcmp(ptype, "record_declaration") == 0 ||
                        std::strcmp(ptype, "annotation_type_declaration") == 0) &&
                       is_name_field) {
                k = SyntaxTokenKind::TYPE;
            } else if (std::strcmp(ptype, "field_access") == 0) {
                TSNode pfld = ts_node_child_by_field_name(parent, "field", 5);
                if (!ts_node_is_null(pfld) && ts_node_eq(pfld, node)) {
                    k = SyntaxTokenKind::PROPERTY_OR_KEY;
                }
            } else if (std::strcmp(ptype, "enum_constant") == 0 && is_name_field) {
                k = SyntaxTokenKind::PROPERTY_OR_KEY;
            } else if (std::strcmp(ptype, "variable_declarator") == 0 && is_name_field) {
                TSNode gp = ts_node_parent(parent);
                const char* gpt = ts_node_is_null(gp) ? "" : ts_node_type(gp);
                if (gpt && (std::strcmp(gpt, "field_declaration") == 0 ||
                            std::strcmp(gpt, "constant_declaration") == 0)) {
                    k = SyntaxTokenKind::PROPERTY_OR_KEY;
                }
            }
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        CollectJavaL1AndFolds(ts_node_child(node, i), line_starts, line_lengths, line_tokens, fold_ranges);
    }
}

void BuildJavaOutline(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_list) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    auto recurse_children = [&](TSNode container, std::vector<OutlineNode>& target) {
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            BuildJavaOutline(ts_node_child(container, i), src, line_starts, id_counter, target);
        }
    };

    if (std::strcmp(type, "block") == 0) {
        return;
    }

    if (std::strcmp(type, "class_declaration") == 0 ||
        std::strcmp(type, "interface_declaration") == 0 ||
        std::strcmp(type, "enum_declaration") == 0 ||
        std::strcmp(type, "record_declaration") == 0 ||
        std::strcmp(type, "annotation_type_declaration") == 0) {
        const char* kind = "CLASS";
        const char* detail = "class";
        if (std::strcmp(type, "interface_declaration") == 0) {
            kind = "INTERFACE";
            detail = "interface";
        } else if (std::strcmp(type, "annotation_type_declaration") == 0) {
            kind = "INTERFACE";
            detail = "@interface";
        } else if (std::strcmp(type, "enum_declaration") == 0) {
            kind = "ENUM";
            detail = "enum";
        } else if (std::strcmp(type, "record_declaration") == 0) {
            kind = "STRUCT";
            detail = "record";
        }
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode item = MakeOutlineNode(id_counter, NodeText(n, src), detail, kind, node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            recurse_children(body, item.children);
        }
        out_list.push_back(std::move(item));
        return;
    }

    if (std::strcmp(type, "method_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "method", "METHOD", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "constructor_declaration") == 0 ||
        std::strcmp(type, "compact_constructor_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "constructor", "METHOD", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "field_declaration") == 0 ||
        std::strcmp(type, "constant_declaration") == 0) {
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            if (cht && std::strcmp(cht, "variable_declarator") == 0) {
                TSNode vn = ts_node_child_by_field_name(ch, "name", 4);
                if (!ts_node_is_null(vn)) {
                    out_list.push_back(MakeOutlineNode(id_counter, NodeText(vn, src), "field", "FIELD", node, src, line_starts));
                }
            }
        }
        return;
    }

    if (std::strcmp(type, "enum_constant") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode item = MakeOutlineNode(id_counter, NodeText(n, src), "enum", "FIELD", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            recurse_children(body, item.children);
        }
        out_list.push_back(std::move(item));
        return;
    }

    recurse_children(node, out_list);
}

// ----------------------------------------------------------------------------
// Python L1 Tokens + L2 Outline + Fold Ranges
// ----------------------------------------------------------------------------
bool IsUpperConstantName(const std::string& s) {
    if (s.empty()) return false;
    bool has_upper = false;
    for (unsigned char c : s) {
        if (c >= 'A' && c <= 'Z') {
            has_upper = true;
        } else if ((c >= '0' && c <= '9') || c == '_') {
            continue;
        } else {
            return false;
        }
    }
    return has_upper;
}

void CollectPythonL1AndFolds(
    TSNode node,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::vector<render::FoldRange>& fold_ranges,
    bool in_annotation = false,
    bool in_type = false) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    if (!ts_node_is_named(node)) {
        SyntaxTokenKind k = SyntaxTokenKind::PUNCTUATION;
        if (in_annotation && std::strcmp(type, "@") == 0) {
            k = SyntaxTokenKind::ANNOTATION;
        } else if (IsAlphaWord(type)) {
            k = SyntaxTokenKind::KEYWORD;
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "string") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
        if (!HasNamedChildOfType(node, "interpolation")) {
            AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                                 SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
            return;
        }
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            CollectPythonL1AndFolds(ts_node_child(node, i), line_starts, line_lengths, line_tokens, fold_ranges,
                                    false, false);
        }
        return;
    }

    if (std::strcmp(type, "string_start") == 0 ||
        std::strcmp(type, "string_content") == 0 ||
        std::strcmp(type, "string_end") == 0 ||
        std::strcmp(type, "escape_sequence") == 0 ||
        std::strcmp(type, "escape_interpolation") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "integer") == 0 || std::strcmp(type, "float") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::NUMBER, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "true") == 0 ||
        std::strcmp(type, "false") == 0 ||
        std::strcmp(type, "none") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::BOOL_OR_NULL, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "decorator") == 0) {
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            if (cht && std::strcmp(cht, "call") == 0) {
                TSNode fn = ts_node_child_by_field_name(ch, "function", 8);
                uint32_t ccnt = ts_node_child_count(ch);
                for (uint32_t j = 0; j < ccnt; ++j) {
                    TSNode cch = ts_node_child(ch, j);
                    if (!ts_node_is_null(fn) && ts_node_eq(cch, fn)) {
                        AddMultiLineByteSpan(ts_node_start_byte(cch), ts_node_end_byte(cch),
                                             SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
                    } else {
                        CollectPythonL1AndFolds(cch, line_starts, line_lengths, line_tokens, fold_ranges,
                                                false, false);
                    }
                }
            } else {
                CollectPythonL1AndFolds(ch, line_starts, line_lengths, line_tokens, fold_ranges,
                                        true, false);
            }
        }
        return;
    }

    if (std::strcmp(type, "class_definition") == 0 ||
        std::strcmp(type, "function_definition") == 0 ||
        std::strcmp(type, "decorated_definition") == 0 ||
        std::strcmp(type, "if_statement") == 0 ||
        std::strcmp(type, "elif_clause") == 0 ||
        std::strcmp(type, "else_clause") == 0 ||
        std::strcmp(type, "for_statement") == 0 ||
        std::strcmp(type, "while_statement") == 0 ||
        std::strcmp(type, "try_statement") == 0 ||
        std::strcmp(type, "with_statement") == 0 ||
        std::strcmp(type, "match_statement") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
    }

    bool child_in_type = in_type ||
                         std::strcmp(type, "type") == 0 ||
                         std::strcmp(type, "type_parameter") == 0 ||
                         std::strcmp(type, "constrained_type") == 0;

    if (std::strcmp(type, "identifier") == 0) {
        SyntaxTokenKind k = SyntaxTokenKind::PLAIN;
        if (in_annotation) {
            k = SyntaxTokenKind::ANNOTATION;
        } else {
            TSNode parent = ts_node_parent(node);
            const char* ptype = ts_node_is_null(parent) ? "" : ts_node_type(parent);
            if (ptype) {
                if (std::strcmp(ptype, "function_definition") == 0) {
                    TSNode fn = ts_node_child_by_field_name(parent, "name", 4);
                    if (!ts_node_is_null(fn) && ts_node_eq(fn, node)) {
                        k = SyntaxTokenKind::FUNCTION;
                    }
                } else if (std::strcmp(ptype, "class_definition") == 0) {
                    TSNode cn = ts_node_child_by_field_name(parent, "name", 4);
                    if (!ts_node_is_null(cn) && ts_node_eq(cn, node)) {
                        k = SyntaxTokenKind::TYPE;
                    }
                } else if (std::strcmp(ptype, "call") == 0) {
                    TSNode fn = ts_node_child_by_field_name(parent, "function", 8);
                    if (!ts_node_is_null(fn) && ts_node_eq(fn, node)) {
                        k = SyntaxTokenKind::FUNCTION;
                    }
                } else if (std::strcmp(ptype, "attribute") == 0) {
                    TSNode attr = ts_node_child_by_field_name(parent, "attribute", 9);
                    if (!ts_node_is_null(attr) && ts_node_eq(attr, node)) {
                        TSNode gp = ts_node_parent(parent);
                        const char* gpt = ts_node_is_null(gp) ? "" : ts_node_type(gp);
                        if (gpt && std::strcmp(gpt, "call") == 0) {
                            TSNode fn = ts_node_child_by_field_name(gp, "function", 8);
                            if (!ts_node_is_null(fn) && ts_node_eq(fn, parent)) {
                                k = SyntaxTokenKind::FUNCTION;
                            } else {
                                k = in_type ? SyntaxTokenKind::TYPE : SyntaxTokenKind::PROPERTY_OR_KEY;
                            }
                        } else {
                            k = in_type ? SyntaxTokenKind::TYPE : SyntaxTokenKind::PROPERTY_OR_KEY;
                        }
                    }
                }
            }
            if (k == SyntaxTokenKind::PLAIN && in_type) {
                k = SyntaxTokenKind::TYPE;
            }
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        CollectPythonL1AndFolds(ts_node_child(node, i), line_starts, line_lengths, line_tokens, fold_ranges,
                                in_annotation, child_in_type);
    }
}

void BuildPythonOutline(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_list,
    bool inside_class,
    bool allow_assignments = true) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    auto recurse_children = [&](TSNode container, std::vector<OutlineNode>& target, bool cls_ctx, bool allow_assign) {
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            BuildPythonOutline(ts_node_child(container, i), src, line_starts, id_counter, target, cls_ctx, allow_assign);
        }
    };

    if (std::strcmp(type, "decorated_definition") == 0) {
        TSNode def_n = ts_node_child_by_field_name(node, "definition", 10);
        if (!ts_node_is_null(def_n)) {
            BuildPythonOutline(def_n, src, line_starts, id_counter, out_list, inside_class, false);
        }
        return;
    }

    if (std::strcmp(type, "class_definition") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode cls = MakeOutlineNode(id_counter, NodeText(n, src), "class", "CLASS", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            recurse_children(body, cls.children, true, true);
        }
        out_list.push_back(std::move(cls));
        return;
    }

    if (std::strcmp(type, "function_definition") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        const char* kind = inside_class ? "METHOD" : "FUNCTION";
        const char* detail = "def";
        if (ts_node_child_count(node) > 0) {
            const char* first_t = ts_node_type(ts_node_child(node, 0));
            if (first_t && std::strcmp(first_t, "async") == 0) {
                detail = "async def";
            }
        }
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), detail, kind, node, src, line_starts));
        return;
    }

    if (allow_assignments && std::strcmp(type, "expression_statement") == 0) {
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            if (cht && std::strcmp(cht, "assignment") == 0) {
                TSNode left = ts_node_child_by_field_name(ch, "left", 4);
                const char* lt = ts_node_is_null(left) ? "" : ts_node_type(left);
                if (lt && std::strcmp(lt, "identifier") == 0) {
                    std::string name = NodeText(left, src);
                    bool is_typed = !ts_node_is_null(ts_node_child_by_field_name(ch, "type", 4));
                    bool is_const = IsUpperConstantName(name);
                    if (is_typed || is_const) {
                        out_list.push_back(MakeOutlineNode(
                            id_counter, name, is_typed ? "var" : "const", "PROPERTY", ch, src, line_starts));
                    }
                }
            }
        }
        return;
    }

    bool child_allow_assign = allow_assignments &&
                              (std::strcmp(type, "module") == 0 || std::strcmp(type, "block") == 0);
    recurse_children(node, out_list, inside_class, child_allow_assign);
}

// ----------------------------------------------------------------------------
// Rust L1 Tokens + L2 Outline + Fold Ranges
// ----------------------------------------------------------------------------
bool IsRustCallFunctionNode(TSNode node) {
    TSNode cur = node;
    for (int depth = 0; depth < 12; ++depth) {
        TSNode p = ts_node_parent(cur);
        if (ts_node_is_null(p)) return false;
        const char* ptype = ts_node_type(p);
        if (!ptype) return false;

        if (std::strcmp(ptype, "call_expression") == 0) {
            TSNode fn = ts_node_child_by_field_name(p, "function", 8);
            return !ts_node_is_null(fn) && ts_node_eq(fn, cur);
        }
        if (std::strcmp(ptype, "field_expression") == 0) {
            TSNode fld = ts_node_child_by_field_name(p, "field", 5);
            if (!ts_node_is_null(fld) && ts_node_eq(fld, cur)) {
                cur = p;
                continue;
            }
            return false;
        }
        if (std::strcmp(ptype, "scoped_identifier") == 0) {
            TSNode n = ts_node_child_by_field_name(p, "name", 4);
            if (!ts_node_is_null(n) && ts_node_eq(n, cur)) {
                cur = p;
                continue;
            }
            return false;
        }
        if (std::strcmp(ptype, "generic_function") == 0) {
            TSNode fn = ts_node_child_by_field_name(p, "function", 8);
            if (!ts_node_is_null(fn) && ts_node_eq(fn, cur)) {
                cur = p;
                continue;
            }
            return false;
        }
        return false;
    }
    return false;
}

void CollectRustL1AndFolds(
    TSNode node,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::vector<render::FoldRange>& fold_ranges) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    if (!ts_node_is_named(node)) {
        SyntaxTokenKind k = SyntaxTokenKind::PUNCTUATION;
        if (std::strcmp(type, "true") == 0 || std::strcmp(type, "false") == 0) {
            k = SyntaxTokenKind::BOOL_OR_NULL;
        } else if (IsAlphaWord(type)) {
            k = SyntaxTokenKind::KEYWORD;
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "line_comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "block_comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
        return;
    }

    if (std::strcmp(type, "string_literal") == 0 ||
        std::strcmp(type, "raw_string_literal") == 0 ||
        std::strcmp(type, "char_literal") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "integer_literal") == 0 ||
        std::strcmp(type, "float_literal") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::NUMBER, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "boolean_literal") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::BOOL_OR_NULL, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "self") == 0 ||
        std::strcmp(type, "super") == 0 ||
        std::strcmp(type, "crate") == 0 ||
        std::strcmp(type, "mutable_specifier") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::KEYWORD, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "attribute_item") == 0 ||
        std::strcmp(type, "inner_attribute_item") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "macro_invocation") == 0) {
        TSNode macro_n = ts_node_child_by_field_name(node, "macro", 5);
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (!ts_node_is_null(macro_n) && ts_node_eq(ch, macro_n)) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
            } else {
                CollectRustL1AndFolds(ch, line_starts, line_lengths, line_tokens, fold_ranges);
            }
        }
        return;
    }

    if (std::strcmp(type, "type_identifier") == 0 ||
        std::strcmp(type, "primitive_type") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::TYPE, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "mod_item") == 0 ||
        std::strcmp(type, "struct_item") == 0 ||
        std::strcmp(type, "enum_item") == 0 ||
        std::strcmp(type, "trait_item") == 0 ||
        std::strcmp(type, "impl_item") == 0 ||
        std::strcmp(type, "function_item") == 0 ||
        std::strcmp(type, "match_expression") == 0 ||
        std::strcmp(type, "block") == 0 ||
        std::strcmp(type, "macro_definition") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
    }

    if (std::strcmp(type, "field_identifier") == 0) {
        SyntaxTokenKind k = IsRustCallFunctionNode(node)
                                ? SyntaxTokenKind::FUNCTION
                                : SyntaxTokenKind::PROPERTY_OR_KEY;
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "identifier") == 0) {
        SyntaxTokenKind k = SyntaxTokenKind::PLAIN;
        if (IsRustCallFunctionNode(node)) {
            k = SyntaxTokenKind::FUNCTION;
        } else {
            TSNode parent = ts_node_parent(node);
            const char* ptype = ts_node_is_null(parent) ? "" : ts_node_type(parent);
            if (ptype) {
                TSNode pname = ts_node_child_by_field_name(parent, "name", 4);
                bool is_name_field = (!ts_node_is_null(pname) && ts_node_eq(pname, node));
                if ((std::strcmp(ptype, "function_item") == 0 ||
                     std::strcmp(ptype, "function_signature_item") == 0) &&
                    is_name_field) {
                    k = SyntaxTokenKind::FUNCTION;
                } else if (std::strcmp(ptype, "field_declaration") == 0 && is_name_field) {
                    k = SyntaxTokenKind::PROPERTY_OR_KEY;
                }
            }
        }
        if (k != SyntaxTokenKind::PLAIN) {
            AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                                 k, line_starts, line_lengths, line_tokens);
        }
        return;
    }

    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        CollectRustL1AndFolds(ts_node_child(node, i), line_starts, line_lengths, line_tokens, fold_ranges);
    }
}

void BuildRustOutline(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_list,
    bool inside_impl_or_trait) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    auto recurse_children = [&](TSNode container, std::vector<OutlineNode>& target, bool impl_ctx) {
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            BuildRustOutline(ts_node_child(container, i), src, line_starts, id_counter, target, impl_ctx);
        }
    };

    if (std::strcmp(type, "block") == 0 || std::strcmp(type, "token_tree") == 0) {
        return;
    }

    if (std::strcmp(type, "mod_item") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode item = MakeOutlineNode(id_counter, NodeText(n, src), "mod", "MODULE", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            recurse_children(body, item.children, false);
        }
        out_list.push_back(std::move(item));
        return;
    }

    if (std::strcmp(type, "struct_item") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "struct", "STRUCT", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "enum_item") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "enum", "ENUM", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "trait_item") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode item = MakeOutlineNode(id_counter, NodeText(n, src), "trait", "INTERFACE", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            recurse_children(body, item.children, true);
        }
        out_list.push_back(std::move(item));
        return;
    }

    if (std::strcmp(type, "impl_item") == 0) {
        TSNode trait_n = ts_node_child_by_field_name(node, "trait", 5);
        TSNode type_n = ts_node_child_by_field_name(node, "type", 4);
        std::string trait_text = TrimWhitespace(NodeText(trait_n, src));
        std::string type_text = TrimWhitespace(NodeText(type_n, src));
        std::string impl_name;
        if (!trait_text.empty() && !type_text.empty()) {
            impl_name = "impl " + trait_text + " for " + type_text;
        } else if (!type_text.empty()) {
            impl_name = "impl " + type_text;
        } else {
            impl_name = "impl";
        }
        OutlineNode item = MakeOutlineNode(id_counter, impl_name, "impl", "CLASS", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            recurse_children(body, item.children, true);
        }
        out_list.push_back(std::move(item));
        return;
    }

    if (std::strcmp(type, "function_item") == 0 ||
        std::strcmp(type, "function_signature_item") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        const char* kind = inside_impl_or_trait ? "METHOD" : "FUNCTION";
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "fn", kind, node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "const_item") == 0 ||
        std::strcmp(type, "static_item") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        const char* detail = (std::strcmp(type, "static_item") == 0) ? "static" : "const";
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), detail, "PROPERTY", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "macro_definition") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "macro_rules!", "MACRO", node, src, line_starts));
        return;
    }

    recurse_children(node, out_list, inside_impl_or_trait);
}

// ----------------------------------------------------------------------------
// JS / TS / TSX L1 Tokens + L2 Outline + Fold Ranges
// ----------------------------------------------------------------------------
void CollectJsTsL1AndFolds(
    TSNode node,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::vector<render::FoldRange>& fold_ranges) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    if (!ts_node_is_named(node)) {
        SyntaxTokenKind k = SyntaxTokenKind::PUNCTUATION;
        if (std::strcmp(type, "true") == 0 ||
            std::strcmp(type, "false") == 0 ||
            std::strcmp(type, "null") == 0 ||
            std::strcmp(type, "undefined") == 0) {
            k = SyntaxTokenKind::BOOL_OR_NULL;
        } else if (IsAlphaWord(type)) {
            k = SyntaxTokenKind::KEYWORD;
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "comment") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::COMMENT, line_starts, line_lengths, line_tokens);
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
        return;
    }

    if (std::strcmp(type, "string") == 0 ||
        std::strcmp(type, "regex") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "template_string") == 0) {
        if (!HasNamedChildOfType(node, "template_substitution")) {
            AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                                 SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
            return;
        }
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            if (cht && (std::strcmp(cht, "string_fragment") == 0 ||
                        std::strcmp(cht, "escape_sequence") == 0 ||
                        !ts_node_is_named(ch))) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::STRING, line_starts, line_lengths, line_tokens);
            } else {
                CollectJsTsL1AndFolds(ch, line_starts, line_lengths, line_tokens, fold_ranges);
            }
        }
        return;
    }

    if (std::strcmp(type, "number") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::NUMBER, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "true") == 0 ||
        std::strcmp(type, "false") == 0 ||
        std::strcmp(type, "null") == 0 ||
        std::strcmp(type, "undefined") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::BOOL_OR_NULL, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "this") == 0 || std::strcmp(type, "super") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::KEYWORD, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "type_identifier") == 0 ||
        std::strcmp(type, "predefined_type") == 0) {
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             SyntaxTokenKind::TYPE, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "decorator") == 0) {
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            if (cht && std::strcmp(cht, "call_expression") == 0) {
                TSNode fn = ts_node_child_by_field_name(ch, "function", 8);
                uint32_t ccnt = ts_node_child_count(ch);
                for (uint32_t j = 0; j < ccnt; ++j) {
                    TSNode cch = ts_node_child(ch, j);
                    if (!ts_node_is_null(fn) && ts_node_eq(cch, fn)) {
                        AddMultiLineByteSpan(ts_node_start_byte(cch), ts_node_end_byte(cch),
                                             SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
                    } else {
                        CollectJsTsL1AndFolds(cch, line_starts, line_lengths, line_tokens, fold_ranges);
                    }
                }
            } else if (cht && (std::strcmp(cht, "@") == 0 ||
                               std::strcmp(cht, "identifier") == 0 ||
                               std::strcmp(cht, "member_expression") == 0)) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::ANNOTATION, line_starts, line_lengths, line_tokens);
            } else {
                CollectJsTsL1AndFolds(ch, line_starts, line_lengths, line_tokens, fold_ranges);
            }
        }
        return;
    }

    if (std::strcmp(type, "jsx_opening_element") == 0 ||
        std::strcmp(type, "jsx_self_closing_element") == 0 ||
        std::strcmp(type, "jsx_closing_element") == 0) {
        TSNode tag_n = ts_node_child_by_field_name(node, "name", 4);
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (!ts_node_is_null(tag_n) && ts_node_eq(ch, tag_n)) {
                AddMultiLineByteSpan(ts_node_start_byte(ch), ts_node_end_byte(ch),
                                     SyntaxTokenKind::TYPE, line_starts, line_lengths, line_tokens);
            } else {
                CollectJsTsL1AndFolds(ch, line_starts, line_lengths, line_tokens, fold_ranges);
            }
        }
        return;
    }

    if (std::strcmp(type, "class_declaration") == 0 ||
        std::strcmp(type, "abstract_class_declaration") == 0 ||
        std::strcmp(type, "interface_declaration") == 0 ||
        std::strcmp(type, "enum_declaration") == 0 ||
        std::strcmp(type, "function_declaration") == 0 ||
        std::strcmp(type, "method_definition") == 0 ||
        std::strcmp(type, "arrow_function") == 0 ||
        std::strcmp(type, "statement_block") == 0 ||
        std::strcmp(type, "object") == 0 ||
        std::strcmp(type, "jsx_element") == 0) {
        uint32_t sl = ts_node_start_point(node).row + 1;
        uint32_t el = EffectiveNodeEndLine1Based(node);
        if (el > sl) {
            fold_ranges.push_back(render::FoldRange{sl, el});
        }
    }

    if (std::strcmp(type, "property_identifier") == 0 ||
        std::strcmp(type, "shorthand_property_identifier") == 0 ||
        std::strcmp(type, "shorthand_property_identifier_pattern") == 0 ||
        std::strcmp(type, "private_property_identifier") == 0) {
        SyntaxTokenKind k = SyntaxTokenKind::PROPERTY_OR_KEY;
        TSNode parent = ts_node_parent(node);
        const char* ptype = ts_node_is_null(parent) ? "" : ts_node_type(parent);
        if (ptype) {
            if (std::strcmp(ptype, "method_definition") == 0 ||
                std::strcmp(ptype, "method_signature") == 0) {
                TSNode pname = ts_node_child_by_field_name(parent, "name", 4);
                if (!ts_node_is_null(pname) && ts_node_eq(pname, node)) {
                    k = SyntaxTokenKind::FUNCTION;
                }
            } else if (std::strcmp(ptype, "member_expression") == 0) {
                TSNode pprop = ts_node_child_by_field_name(parent, "property", 8);
                if (!ts_node_is_null(pprop) && ts_node_eq(pprop, node)) {
                    TSNode gp = ts_node_parent(parent);
                    const char* gpt = ts_node_is_null(gp) ? "" : ts_node_type(gp);
                    if (gpt && std::strcmp(gpt, "call_expression") == 0) {
                        TSNode fn = ts_node_child_by_field_name(gp, "function", 8);
                        if (!ts_node_is_null(fn) && ts_node_eq(fn, parent)) {
                            k = SyntaxTokenKind::FUNCTION;
                        }
                    }
                }
            }
        }
        AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                             k, line_starts, line_lengths, line_tokens);
        return;
    }

    if (std::strcmp(type, "identifier") == 0) {
        SyntaxTokenKind k = SyntaxTokenKind::PLAIN;
        TSNode parent = ts_node_parent(node);
        const char* ptype = ts_node_is_null(parent) ? "" : ts_node_type(parent);
        if (ptype) {
            TSNode pname = ts_node_child_by_field_name(parent, "name", 4);
            bool is_name_field = (!ts_node_is_null(pname) && ts_node_eq(pname, node));
            if ((std::strcmp(ptype, "function_declaration") == 0 ||
                 std::strcmp(ptype, "function_expression") == 0 ||
                 std::strcmp(ptype, "generator_function_declaration") == 0 ||
                 std::strcmp(ptype, "generator_function") == 0 ||
                 std::strcmp(ptype, "method_definition") == 0 ||
                 std::strcmp(ptype, "method_signature") == 0) &&
                is_name_field) {
                k = SyntaxTokenKind::FUNCTION;
            } else if (std::strcmp(ptype, "call_expression") == 0) {
                TSNode fn = ts_node_child_by_field_name(parent, "function", 8);
                if (!ts_node_is_null(fn) && ts_node_eq(fn, node)) {
                    k = SyntaxTokenKind::FUNCTION;
                }
            } else if ((std::strcmp(ptype, "class_declaration") == 0 ||
                        std::strcmp(ptype, "abstract_class_declaration") == 0 ||
                        std::strcmp(ptype, "interface_declaration") == 0 ||
                        std::strcmp(ptype, "enum_declaration") == 0 ||
                        std::strcmp(ptype, "type_alias_declaration") == 0) &&
                       is_name_field) {
                k = SyntaxTokenKind::TYPE;
            }
        }
        if (k != SyntaxTokenKind::PLAIN) {
            AddMultiLineByteSpan(ts_node_start_byte(node), ts_node_end_byte(node),
                                 k, line_starts, line_lengths, line_tokens);
        }
        return;
    }

    uint32_t cnt = ts_node_child_count(node);
    for (uint32_t i = 0; i < cnt; ++i) {
        CollectJsTsL1AndFolds(ts_node_child(node, i), line_starts, line_lengths, line_tokens, fold_ranges);
    }
}

void BuildJsTsOutline(
    TSNode node,
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    uint32_t& id_counter,
    std::vector<OutlineNode>& out_list,
    bool allow_var_functions) {
    if (ts_node_is_null(node)) return;
    const char* type = ts_node_type(node);
    if (!type) return;

    auto recurse_children = [&](TSNode container, std::vector<OutlineNode>& target, bool allow_vars) {
        uint32_t cnt = ts_node_child_count(container);
        for (uint32_t i = 0; i < cnt; ++i) {
            BuildJsTsOutline(ts_node_child(container, i), src, line_starts, id_counter, target, allow_vars);
        }
    };

    if (std::strcmp(type, "statement_block") == 0 ||
        std::strcmp(type, "class_static_block") == 0) {
        return;
    }

    if (std::strcmp(type, "export_statement") == 0) {
        TSNode decl = ts_node_child_by_field_name(node, "declaration", 11);
        if (!ts_node_is_null(decl)) {
            BuildJsTsOutline(decl, src, line_starts, id_counter, out_list, allow_var_functions);
            return;
        }
        TSNode val = ts_node_child_by_field_name(node, "value", 5);
        if (!ts_node_is_null(val)) {
            BuildJsTsOutline(val, src, line_starts, id_counter, out_list, allow_var_functions);
            return;
        }
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            if (!ts_node_is_named(ch)) continue;
            const char* cht = ts_node_type(ch);
            if (cht && (std::strcmp(cht, "decorator") == 0 ||
                        std::strcmp(cht, "export_clause") == 0 ||
                        std::strcmp(cht, "namespace_export") == 0 ||
                        std::strcmp(cht, "string") == 0)) {
                continue;
            }
            BuildJsTsOutline(ch, src, line_starts, id_counter, out_list, allow_var_functions);
        }
        return;
    }

    if (std::strcmp(type, "class_declaration") == 0 ||
        std::strcmp(type, "abstract_class_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        const char* detail = (std::strcmp(type, "abstract_class_declaration") == 0) ? "abstract class" : "class";
        OutlineNode cls = MakeOutlineNode(id_counter, NodeText(n, src), detail, "CLASS", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            recurse_children(body, cls.children, false);
        }
        out_list.push_back(std::move(cls));
        return;
    }

    if (std::strcmp(type, "interface_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        OutlineNode iface = MakeOutlineNode(id_counter, NodeText(n, src), "interface", "INTERFACE", node, src, line_starts);
        TSNode body = ts_node_child_by_field_name(node, "body", 4);
        if (!ts_node_is_null(body)) {
            recurse_children(body, iface.children, false);
        }
        out_list.push_back(std::move(iface));
        return;
    }

    if (std::strcmp(type, "enum_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "enum", "ENUM", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "type_alias_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "type", "STRUCT", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "function_declaration") == 0 ||
        std::strcmp(type, "generator_function_declaration") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "function", "FUNCTION", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "method_definition") == 0 ||
        std::strcmp(type, "method_signature") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        out_list.push_back(MakeOutlineNode(id_counter, NodeText(n, src), "method", "METHOD", node, src, line_starts));
        return;
    }

    if (std::strcmp(type, "public_field_definition") == 0 ||
        std::strcmp(type, "property_signature") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "name", 4);
        std::string name = NodeText(n, src);
        if (!name.empty()) {
            out_list.push_back(MakeOutlineNode(id_counter, name, "field", "FIELD", node, src, line_starts));
        }
        return;
    }

    if (std::strcmp(type, "field_definition") == 0) {
        TSNode n = ts_node_child_by_field_name(node, "property", 8);
        std::string name = NodeText(n, src);
        if (!name.empty()) {
            out_list.push_back(MakeOutlineNode(id_counter, name, "field", "FIELD", node, src, line_starts));
        }
        return;
    }

    if (allow_var_functions &&
        (std::strcmp(type, "lexical_declaration") == 0 ||
         std::strcmp(type, "variable_declaration") == 0)) {
        uint32_t cnt = ts_node_child_count(node);
        for (uint32_t i = 0; i < cnt; ++i) {
            TSNode ch = ts_node_child(node, i);
            const char* cht = ts_node_type(ch);
            if (!cht || std::strcmp(cht, "variable_declarator") != 0) continue;
            TSNode val_n = ts_node_child_by_field_name(ch, "value", 5);
            if (ts_node_is_null(val_n)) continue;
            const char* vt = ts_node_type(val_n);
            if (vt && (std::strcmp(vt, "arrow_function") == 0 ||
                       std::strcmp(vt, "function_expression") == 0 ||
                       std::strcmp(vt, "generator_function") == 0)) {
                TSNode name_n = ts_node_child_by_field_name(ch, "name", 4);
                std::string name = NodeText(name_n, src);
                if (!name.empty()) {
                    out_list.push_back(MakeOutlineNode(
                        id_counter, name, "function", "FUNCTION", ch, src, line_starts));
                }
            }
        }
        return;
    }

    bool child_allow_vars = allow_var_functions && (std::strcmp(type, "program") == 0);
    recurse_children(node, out_list, child_allow_vars);
}

// ----------------------------------------------------------------------------
// Generic Lexical Analyzer (for .py, .js, .ts, .rs, .java, etc.)
// ----------------------------------------------------------------------------
bool IsGenericKeyword(const std::string& w) {
    static const std::unordered_set<std::string> kWords = {
        "if", "else", "elif", "for", "while", "do", "switch", "case", "default", "break",
        "continue", "return", "class", "struct", "enum", "interface", "namespace", "using",
        "public", "private", "protected", "static", "const", "constexpr", "virtual", "override",
        "void", "int", "float", "double", "bool", "char", "auto", "let", "var", "function",
        "def", "fn", "async", "await", "import", "export", "from", "try", "catch", "finally",
        "throw", "new", "delete", "template", "typename", "impl", "trait", "pub", "match",
        "extends", "implements", "include", "define", "ifdef", "ifndef", "endif", "nullptr"
    };
    return kWords.find(w) != kWords.end();
}

void RunGenericLexicalAnalysis(
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::vector<render::FoldRange>& fold_ranges) {
    const uint32_t total_lines = static_cast<uint32_t>(line_starts.size());
    std::vector<uint32_t> brace_line_stack;
    bool in_block_comment = false;
    uint32_t block_comment_start_line = 0;

    for (uint32_t l = 0; l < total_lines; ++l) {
        uint32_t ls = line_starts[l];
        uint32_t ll = line_lengths[l];
        uint32_t i = 0;
        auto& spans = line_tokens[l];

        while (i < ll) {
            if (in_block_comment) {
                uint32_t s = i;
                while (i < ll) {
                    if (src[ls + i] == '*' && i + 1 < ll && src[ls + i + 1] == '/') {
                        i += 2;
                        in_block_comment = false;
                        if (l + 1 > block_comment_start_line) {
                            fold_ranges.push_back(render::FoldRange{block_comment_start_line, l + 1});
                        }
                        break;
                    }
                    i++;
                }
                spans.push_back(LineTokenSpan{s, i, SyntaxTokenKind::COMMENT});
                continue;
            }

            uint8_t c = static_cast<uint8_t>(src[ls + i]);
            if (c == ' ' || c == '\t') {
                i++;
                continue;
            }
            if (c == '/' && i + 1 < ll && src[ls + i + 1] == '/') {
                spans.push_back(LineTokenSpan{i, ll, SyntaxTokenKind::COMMENT});
                break;
            }
            if (c == '#') {
                // C/C++ preprocessor vs Python/Shell comment
                spans.push_back(LineTokenSpan{i, ll, SyntaxTokenKind::COMMENT});
                break;
            }
            if (c == '/' && i + 1 < ll && src[ls + i + 1] == '*') {
                uint32_t s = i;
                i += 2;
                in_block_comment = true;
                block_comment_start_line = l + 1;
                while (i < ll) {
                    if (src[ls + i] == '*' && i + 1 < ll && src[ls + i + 1] == '/') {
                        i += 2;
                        in_block_comment = false;
                        break;
                    }
                    i++;
                }
                spans.push_back(LineTokenSpan{s, i, SyntaxTokenKind::COMMENT});
                continue;
            }
            if (c == '"' || c == '\'') {
                char q = static_cast<char>(c);
                uint32_t s = i++;
                while (i < ll) {
                    if (src[ls + i] == '\\' && i + 1 < ll) {
                        i += 2;
                    } else if (src[ls + i] == q) {
                        i++;
                        break;
                    } else {
                        i++;
                    }
                }
                spans.push_back(LineTokenSpan{s, i, SyntaxTokenKind::STRING});
                continue;
            }
            if (c == '@') {
                uint32_t s = i++;
                while (i < ll && text::IsIdentifierByte(static_cast<uint8_t>(src[ls + i]))) i++;
                spans.push_back(LineTokenSpan{s, i, SyntaxTokenKind::ANNOTATION});
                continue;
            }
            if (c >= '0' && c <= '9') {
                uint32_t s = i++;
                while (i < ll && (text::IsIdentifierByte(static_cast<uint8_t>(src[ls + i])) ||
                                  src[ls + i] == '.')) {
                    i++;
                }
                spans.push_back(LineTokenSpan{s, i, SyntaxTokenKind::NUMBER});
                continue;
            }
            if (text::IsIdentifierByte(c)) {
                uint32_t s = i++;
                while (i < ll && text::IsIdentifierByte(static_cast<uint8_t>(src[ls + i]))) i++;
                std::string w = src.substr(ls + s, i - s);
                SyntaxTokenKind k = SyntaxTokenKind::PLAIN;
                if (w == "true" || w == "false" || w == "null" || w == "None" || w == "True" || w == "False") {
                    k = SyntaxTokenKind::BOOL_OR_NULL;
                } else if (IsGenericKeyword(w)) {
                    k = SyntaxTokenKind::KEYWORD;
                } else if (IsPascalCase(w)) {
                    k = SyntaxTokenKind::TYPE;
                }
                if (k != SyntaxTokenKind::PLAIN) {
                    spans.push_back(LineTokenSpan{s, i, k});
                }
                continue;
            }
            if (c == '{') {
                brace_line_stack.push_back(l + 1);
            } else if (c == '}' && !brace_line_stack.empty()) {
                uint32_t sl = brace_line_stack.back();
                brace_line_stack.pop_back();
                if (l + 1 > sl) {
                    fold_ranges.push_back(render::FoldRange{sl, l + 1});
                }
            }
            spans.push_back(LineTokenSpan{i, i + 1, SyntaxTokenKind::PUNCTUATION});
            i++;
        }
    }
}

// ----------------------------------------------------------------------------
// L2 Bracket Matching (skipping COMMENT, STRING, and quoted PROPERTY_OR_KEY)
// ----------------------------------------------------------------------------
void BuildBracketMatchTable(
    const std::string& src,
    const std::vector<uint32_t>& line_starts,
    const std::vector<uint32_t>& line_lengths,
    const std::vector<std::vector<LineTokenSpan>>& line_tokens,
    std::unordered_map<uint64_t, BracketMatchEntry>& out_table) {
    struct OpenBracket {
        char ch = '(';
        uint32_t line = 0;
        uint32_t char_col = 0;
    };

    auto matching_open = [](char close_ch) -> char {
        if (close_ch == ')') return '(';
        if (close_ch == ']') return '[';
        return '{';
    };

    std::vector<OpenBracket> stack;
    const uint32_t total_lines = static_cast<uint32_t>(line_starts.size());

    for (uint32_t l = 0; l < total_lines; ++l) {
        uint32_t ls = line_starts[l];
        uint32_t ll = line_lengths[l];
        const auto& spans = line_tokens[l];
        size_t si = 0;
        uint32_t char_col = 0;

        for (uint32_t bi = 0; bi < ll; ++bi) {
            uint8_t b = static_cast<uint8_t>(src[ls + bi]);
            bool is_lead = ((b & 0xC0) != 0x80);

            while (si < spans.size() && spans[si].end_byte <= bi) {
                si++;
            }

            bool skip = false;
            if (si < spans.size() && spans[si].start_byte <= bi && bi < spans[si].end_byte) {
                SyntaxTokenKind k = spans[si].kind;
                if (k == SyntaxTokenKind::COMMENT || k == SyntaxTokenKind::STRING) {
                    skip = true;
                } else if (k == SyntaxTokenKind::PROPERTY_OR_KEY) {
                    uint32_t sb = ls + spans[si].start_byte;
                    if (sb < src.size() && (src[sb] == '"' || src[sb] == '\'')) {
                        skip = true;
                    }
                }
            }

            if (!skip && (b == '(' || b == '[' || b == '{')) {
                stack.push_back(OpenBracket{static_cast<char>(b), l, char_col});
            } else if (!skip && (b == ')' || b == ']' || b == '}')) {
                char want = matching_open(static_cast<char>(b));
                int match_idx = -1;
                for (int k = static_cast<int>(stack.size()) - 1; k >= 0; --k) {
                    if (stack[static_cast<size_t>(k)].ch == want) {
                        match_idx = k;
                        break;
                    }
                }
                if (match_idx >= 0) {
                    // Unmatched inner openers above match_idx are recorded as unmatched.
                    for (size_t k = static_cast<size_t>(match_idx) + 1; k < stack.size(); ++k) {
                        out_table[PackBracketPosKey(stack[k].line, stack[k].char_col)] =
                            BracketMatchEntry{0, 0, false};
                    }
                    OpenBracket ob = stack[static_cast<size_t>(match_idx)];
                    stack.resize(static_cast<size_t>(match_idx));
                    out_table[PackBracketPosKey(ob.line, ob.char_col)] =
                        BracketMatchEntry{l, char_col, true};
                    out_table[PackBracketPosKey(l, char_col)] =
                        BracketMatchEntry{ob.line, ob.char_col, true};
                } else {
                    out_table[PackBracketPosKey(l, char_col)] = BracketMatchEntry{0, 0, false};
                }
            }

            if (is_lead) {
                char_col++;
            }
        }
    }

    for (const auto& ob : stack) {
        out_table[PackBracketPosKey(ob.line, ob.char_col)] = BracketMatchEntry{0, 0, false};
    }
}

void SerializeOutlineNode(std::ostringstream& oss, const OutlineNode& n) {
    oss << "{\"id\":" << json::QuoteJsonString(n.id)
        << ",\"name\":" << json::QuoteJsonString(n.name)
        << ",\"detail\":" << json::QuoteJsonString(n.detail)
        << ",\"kind\":" << json::QuoteJsonString(n.kind)
        << ",\"startLine\":" << n.start_line
        << ",\"endLine\":" << n.end_line
        << ",\"startCol\":" << n.start_col
        << ",\"children\":[";
    for (size_t i = 0; i < n.children.size(); ++i) {
        if (i > 0) oss << ',';
        SerializeOutlineNode(oss, n.children[i]);
    }
    oss << "]}";
}

} // namespace

std::string ParseStructureResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"docKey\":" << json::QuoteJsonString(doc_key)
        << ",\"language\":" << json::QuoteJsonString(language)
        << ",\"isDataFormat\":" << (is_data_format ? "true" : "false")
        << ",\"hasSyntaxError\":" << (has_syntax_error ? "true" : "false")
        << ",\"skippedLiteMode\":" << (skipped_lite_mode ? "true" : "false")
        << ",\"outline\":[";
    for (size_t i = 0; i < outline.size(); ++i) {
        if (i > 0) oss << ',';
        SerializeOutlineNode(oss, outline[i]);
    }
    oss << "],\"foldRanges\":[";
    for (size_t i = 0; i < fold_ranges.size(); ++i) {
        if (i > 0) oss << ',';
        oss << "{\"startLine\":" << fold_ranges[i].start_line
            << ",\"endLine\":" << fold_ranges[i].end_line << "}";
    }
    oss << "]";
    if (!error_message.empty()) {
        oss << ",\"errorMessage\":" << json::QuoteJsonString(error_message);
    }
    oss << "}";
    return oss.str();
}

SyntaxLanguage TreeSitterEngine::DetectLanguage(const std::string& file_name_or_rel_path) {
    size_t slash = file_name_or_rel_path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? file_name_or_rel_path : file_name_or_rel_path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot == std::string::npos) return SyntaxLanguage::GENERIC_LEXICAL;
    std::string ext = AsciiLower(base.substr(dot));
    if (ext == ".gd") return SyntaxLanguage::GDSCRIPT;
    if (ext == ".cs") return SyntaxLanguage::CSHARP;
    if (ext == ".json") return SyntaxLanguage::JSON;
    if (ext == ".json5") return SyntaxLanguage::JSON5;
    if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" ||
        ext == ".hpp" || ext == ".hh" || ext == ".hxx" ||
        ext == ".ipp" || ext == ".tpp" || ext == ".inl") {
        return SyntaxLanguage::CPP;
    }
    if (ext == ".c" || ext == ".h") {
        return SyntaxLanguage::C_LANG;
    }
    if (ext == ".java") return SyntaxLanguage::JAVA;
    if (ext == ".py" || ext == ".pyw" || ext == ".pyi") return SyntaxLanguage::PYTHON;
    if (ext == ".rs") return SyntaxLanguage::RUST;
    if (ext == ".js" || ext == ".jsx" || ext == ".mjs" || ext == ".cjs") {
        return SyntaxLanguage::JAVASCRIPT;
    }
    if (ext == ".ts" || ext == ".mts" || ext == ".cts") {
        return SyntaxLanguage::TYPESCRIPT;
    }
    if (ext == ".tsx") return SyntaxLanguage::TSX;
    return SyntaxLanguage::GENERIC_LEXICAL;
}

const char* TreeSitterEngine::LanguageToString(SyntaxLanguage lang) {
    switch (lang) {
        case SyntaxLanguage::GDSCRIPT: return "GDSCRIPT";
        case SyntaxLanguage::CSHARP: return "CSHARP";
        case SyntaxLanguage::JSON: return "JSON";
        case SyntaxLanguage::JSON5: return "JSON5";
        case SyntaxLanguage::CPP: return "CPP";
        case SyntaxLanguage::C_LANG: return "C";
        case SyntaxLanguage::JAVA: return "JAVA";
        case SyntaxLanguage::PYTHON: return "PYTHON";
        case SyntaxLanguage::RUST: return "RUST";
        case SyntaxLanguage::JAVASCRIPT: return "JAVASCRIPT";
        case SyntaxLanguage::TYPESCRIPT: return "TYPESCRIPT";
        case SyntaxLanguage::TSX: return "TSX";
        case SyntaxLanguage::GENERIC_LEXICAL: return "GENERIC_LEXICAL";
    }
    return "GENERIC_LEXICAL";
}

bool TreeSitterEngine::IsDataFormatLanguage(SyntaxLanguage lang) {
    return lang == SyntaxLanguage::JSON || lang == SyntaxLanguage::JSON5;
}

ParseStructureResult TreeSitterEngine::ParseDocument(
    const std::shared_ptr<const text::DocumentBuffer>& doc,
    const std::string& doc_key,
    const std::string& file_name_or_rel_path) {
    ParseStructureResult res;
    res.doc_key = doc_key;
    SyntaxLanguage lang = DetectLanguage(file_name_or_rel_path);
    res.language = LanguageToString(lang);
    res.is_data_format = IsDataFormatLanguage(lang);

    if (!doc) {
        res.ok = false;
        res.error_message = "Document is not open";
        return res;
    }

    if (doc->Tier() != text::PreviewTier::TIER1_FULL) {
        res.ok = true;
        res.skipped_lite_mode = true;
        return res;
    }

    const std::string& src = doc->FullNormalizedUtf8();
    const std::vector<uint32_t>& line_starts = doc->LineByteStarts();
    const std::vector<uint32_t>& line_lengths = doc->LineByteLengths();
    const uint32_t total_lines = static_cast<uint32_t>(line_starts.size());

    auto syntax = std::make_shared<ParsedSyntaxData>();
    syntax->language = res.language;
    syntax->is_data_format = res.is_data_format;
    syntax->line_tokens.resize(total_lines);

    const TSLanguage* ts_lang = nullptr;
    switch (lang) {
        case SyntaxLanguage::GDSCRIPT: ts_lang = tree_sitter_gdscript(); break;
        case SyntaxLanguage::CSHARP: ts_lang = tree_sitter_c_sharp(); break;
        case SyntaxLanguage::JSON: ts_lang = tree_sitter_json(); break;
        case SyntaxLanguage::JSON5: ts_lang = tree_sitter_json5(); break;
        case SyntaxLanguage::CPP: ts_lang = tree_sitter_cpp(); break;
        case SyntaxLanguage::C_LANG: {
            std::string lower_path = AsciiLower(file_name_or_rel_path);
            bool is_dot_h = lower_path.size() >= 2 &&
                            lower_path.compare(lower_path.size() - 2, 2, ".h") == 0;
            ts_lang = (is_dot_h && HasCppHeaderTokens(src)) ? tree_sitter_cpp() : tree_sitter_c();
            break;
        }
        case SyntaxLanguage::JAVA: ts_lang = tree_sitter_java(); break;
        case SyntaxLanguage::PYTHON: ts_lang = tree_sitter_python(); break;
        case SyntaxLanguage::RUST: ts_lang = tree_sitter_rust(); break;
        case SyntaxLanguage::JAVASCRIPT: ts_lang = tree_sitter_javascript(); break;
        case SyntaxLanguage::TYPESCRIPT: ts_lang = tree_sitter_typescript(); break;
        case SyntaxLanguage::TSX: ts_lang = tree_sitter_tsx(); break;
        case SyntaxLanguage::GENERIC_LEXICAL: ts_lang = nullptr; break;
    }

    if (ts_lang) {
        ParserGuard parser;
        if (parser.p && ts_parser_set_language(parser.p, ts_lang)) {
            TreeGuard tree(ts_parser_parse_string(
                parser.p, nullptr, src.data(), static_cast<uint32_t>(src.size())));
            if (tree.t) {
                TSNode root = ts_tree_root_node(tree.t);
                syntax->has_syntax_error = ts_node_has_error(root);

                std::vector<uint32_t> region_stack;
                uint32_t outline_id_counter = 0;

                if (lang == SyntaxLanguage::JSON || lang == SyntaxLanguage::JSON5) {
                    bool is_json5 = (lang == SyntaxLanguage::JSON5);
                    CollectJsonL1Tokens(root, is_json5, src, line_starts, line_lengths,
                                        syntax->line_tokens, syntax->fold_ranges);
                    BuildJsonRootOutline(root, is_json5, src, line_starts, syntax->outline);
                } else if (lang == SyntaxLanguage::GDSCRIPT) {
                    CollectGdscriptL1AndFolds(root, src, line_starts, line_lengths,
                                              syntax->line_tokens, syntax->fold_ranges, region_stack);
                    BuildGdscriptOutline(root, src, line_starts, outline_id_counter, syntax->outline, false);
                } else if (lang == SyntaxLanguage::CSHARP) {
                    CollectCSharpL1AndFolds(root, src, line_starts, line_lengths,
                                            syntax->line_tokens, syntax->fold_ranges, region_stack);
                    BuildCSharpOutline(root, src, line_starts, outline_id_counter, syntax->outline);
                } else if (lang == SyntaxLanguage::CPP || lang == SyntaxLanguage::C_LANG) {
                    CollectCCppL1AndFolds(root, src, line_starts, line_lengths,
                                          syntax->line_tokens, syntax->fold_ranges);
                    BuildCCppOutline(root, src, line_starts, outline_id_counter, syntax->outline, false);
                } else if (lang == SyntaxLanguage::JAVA) {
                    CollectJavaL1AndFolds(root, line_starts, line_lengths,
                                          syntax->line_tokens, syntax->fold_ranges);
                    BuildJavaOutline(root, src, line_starts, outline_id_counter, syntax->outline);
                } else if (lang == SyntaxLanguage::PYTHON) {
                    CollectPythonL1AndFolds(root, line_starts, line_lengths,
                                            syntax->line_tokens, syntax->fold_ranges);
                    BuildPythonOutline(root, src, line_starts, outline_id_counter, syntax->outline, false);
                } else if (lang == SyntaxLanguage::RUST) {
                    CollectRustL1AndFolds(root, line_starts, line_lengths,
                                          syntax->line_tokens, syntax->fold_ranges);
                    BuildRustOutline(root, src, line_starts, outline_id_counter, syntax->outline, false);
                } else if (lang == SyntaxLanguage::JAVASCRIPT ||
                           lang == SyntaxLanguage::TYPESCRIPT ||
                           lang == SyntaxLanguage::TSX) {
                    CollectJsTsL1AndFolds(root, line_starts, line_lengths,
                                          syntax->line_tokens, syntax->fold_ranges);
                    BuildJsTsOutline(root, src, line_starts, outline_id_counter, syntax->outline, true);
                }
            }
        }
    } else {
        RunGenericLexicalAnalysis(src, line_starts, line_lengths, syntax->line_tokens, syntax->fold_ranges);
    }

    NormalizeLineTokenSpans(syntax->line_tokens);
    NormalizeFoldRanges(syntax->fold_ranges, total_lines);
    BuildBracketMatchTable(src, line_starts, line_lengths, syntax->line_tokens, syntax->bracket_matches);

    doc->SetParsedSyntax(syntax);

    res.ok = true;
    res.has_syntax_error = syntax->has_syntax_error;
    res.outline = syntax->outline;
    res.fold_ranges = syntax->fold_ranges;
    return res;
}

} // namespace codereader::parser
