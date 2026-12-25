#include "render/code_display_canvas.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <native_buffer/buffer_common.h>
#include <native_buffer/native_buffer.h>
#include <native_drawing/drawing_bitmap.h>
#include <native_drawing/drawing_brush.h>
#include <native_drawing/drawing_canvas.h>
#include <native_drawing/drawing_color.h>
#include <native_drawing/drawing_font_collection.h>
#include <native_drawing/drawing_pen.h>
#include <native_drawing/drawing_rect.h>
#include <native_drawing/drawing_text_typography.h>
#include <native_window/external_window.h>
#include <poll.h>
#include <sstream>
#include <sys/mman.h>
#include <unistd.h>

#include "common/json_util.h"
#include "search_nav/in_file_search.h"

namespace codereader::render {

namespace {

using Clock = std::chrono::steady_clock;

struct ThemeColors {
    uint32_t canvas;
    uint32_t gutter;
    uint32_t border;
    uint32_t active_line;
    uint32_t active_gutter_text;
    uint32_t gutter_text;
    uint32_t code_text;
    uint32_t keyword;
    uint32_t type;
    uint32_t function;
    uint32_t property_or_key;
    uint32_t string_lit;
    uint32_t number;
    uint32_t bool_or_null;
    uint32_t comment;
    uint32_t annotation;
    uint32_t punct;
    uint32_t same_token;
    uint32_t search_all;
    uint32_t search_current_fill;
    uint32_t search_current_border;
    uint32_t selection;
    uint32_t bracket_match_fill;
    uint32_t bracket_match_border;
    uint32_t bracket_err_fill;
    uint32_t bracket_err_border;
    uint32_t fold_badge_fill;
    uint32_t fold_badge_border;
    uint32_t fold_badge_text;
    uint32_t git_add;
    uint32_t git_mod;
    uint32_t git_del;
};

constexpr ThemeColors kDarkPalette = {
    0xFF100F14U, // canvas (93.5% obsidian-violet black)
    0xFF100F14U, // gutter
    0xFF2B273AU, // border
    0xFF1B1826U, // activeLine
    0xFFECEAF5U, // activeGutterText
    0xFF655F7BU, // gutterText
    0xFFE4E1F0U, // codeText
    0xFFC084FCU, // keyword (vibrant royal amethyst)
    0xFFA5B4FCU, // type (soft periwinkle lavender)
    0xFF93C5FDU, // function (luminous sky highlight)
    0xFFD8B4FEU, // propertyOrKey (pale orchid)
    0xFFA7E3A0U, // string (soft mint green)
    0xFFFCA567U, // number (warm peach amber)
    0xFFF472B6U, // boolOrNull (rose pink)
    0xFF6E6885U, // comment (muted twilight slate)
    0xFFFCD34DU, // annotation (warm gold)
    0xFFA8A2C0U, // punct (soft lilac grey)
    0x44A78BFAU, // sameToken (lavender glow)
    0x55EAB308U, // searchAll
    0x88F97316U, // searchCurrentFill
    0xFFF97316U, // searchCurrentBorder
    0x667243E6U, // selection (deep brand violet)
    0x389B72FFU, // bracketMatchFill
    0xFFB89BFFU, // bracketMatchBorder
    0x33EF4444U, // bracketErrFill
    0xFFEF4444U, // bracketErrBorder
    0xFF1D182DU, // foldBadgeFill
    0xFF4C3390U, // foldBadgeBorder
    0xFFC4B5FDU, // foldBadgeText
    0xFF34D399U, // gitAdd
    0xFF9B72FFU, // gitMod
    0xFFF87171U, // gitDel
};

constexpr ThemeColors kLightPalette = {
    0xFFFFFFFFU, // canvas
    0xFFF8F9FBU, // gutter
    0xFFDCDFE6U, // border
    0xFFF0F4FAU, // activeLine
    0xFF0F172AU, // activeGutterText
    0xFF94A3B8U, // gutterText
    0xFF1E293BU, // codeText
    0xFF7C3AEDU, // keyword
    0xFF0284C7U, // type
    0xFF1D4ED8U, // function
    0xFF0369A1U, // propertyOrKey
    0xFF15803DU, // string
    0xFFC2410CU, // number
    0xFFBE185DU, // boolOrNull
    0xFF64748BU, // comment
    0xFFB45309U, // annotation
    0xFF334155U, // punct
    0x330284C7U, // sameToken
    0x66FACC15U, // searchAll
    0x88FB923CU, // searchCurrentFill
    0xFFEA580CU, // searchCurrentBorder
    0x4D3B82F6U, // selection
    0x280284C7U, // bracketMatchFill
    0xFF0284C7U, // bracketMatchBorder
    0x28EF4444U, // bracketErrFill
    0xFFEF4444U, // bracketErrBorder
    0xFFF1F5F9U, // foldBadgeFill
    0xFFCBD5E1U, // foldBadgeBorder
    0xFF475569U, // foldBadgeText
    0xFF16A34AU, // gitAdd
    0xFF2563EBU, // gitMod
    0xFFDC2626U, // gitDel
};

const ThemeColors& GetPalette(bool is_dark) {
    return is_dark ? kDarkPalette : kLightPalette;
}

uint32_t ColorForSyntaxKind(parser::SyntaxTokenKind kind, const ThemeColors& pal) {
    switch (kind) {
        case parser::SyntaxTokenKind::PLAIN: return pal.code_text;
        case parser::SyntaxTokenKind::KEYWORD: return pal.keyword;
        case parser::SyntaxTokenKind::TYPE: return pal.type;
        case parser::SyntaxTokenKind::FUNCTION: return pal.function;
        case parser::SyntaxTokenKind::PROPERTY_OR_KEY: return pal.property_or_key;
        case parser::SyntaxTokenKind::STRING: return pal.string_lit;
        case parser::SyntaxTokenKind::NUMBER: return pal.number;
        case parser::SyntaxTokenKind::BOOL_OR_NULL: return pal.bool_or_null;
        case parser::SyntaxTokenKind::COMMENT: return pal.comment;
        case parser::SyntaxTokenKind::ANNOTATION: return pal.annotation;
        case parser::SyntaxTokenKind::PUNCTUATION: return pal.punct;
    }
    return pal.code_text;
}

bool IsKeywordToken(const std::string& tok) {
    static const char* kWords[] = {
        "class_name", "extends", "signal", "func", "var", "const", "return", "if", "else", "elif",
        "for", "while", "break", "continue", "switch", "case", "default", "namespace", "using",
        "public", "private", "protected", "internal", "partial", "class", "interface", "struct",
        "enum", "void", "int", "float", "double", "bool", "string", "char", "auto", "override",
        "virtual", "async", "await", "true", "false", "null", "nullptr", "import", "export",
        "function", "let", "const", "type", "extends", "implements", "template", "typename"
    };
    for (const char* w : kWords) {
        if (tok == w) return true;
    }
    return false;
}

OH_Drawing_Typography* BuildCodeLineTypography(
    OH_Drawing_FontCollection* font_col,
    const std::string& raw_line,
    size_t slice_start_byte,
    size_t slice_end_byte,
    uint32_t initial_visual_col,
    const std::string& expanded_utf8,
    const std::vector<parser::LineTokenSpan>* line_spans,
    double font_size_px,
    double layout_max_width_px,
    bool lite_plain_color,
    const ThemeColors& pal) {
    OH_Drawing_TypographyStyle* typo_style = OH_Drawing_CreateTypographyStyle();
    OH_Drawing_SetTypographyTextDirection(typo_style, TEXT_DIRECTION_LTR);
    OH_Drawing_SetTypographyTextAlign(typo_style, TEXT_ALIGN_LEFT);

    OH_Drawing_TypographyCreate* handler = OH_Drawing_CreateTypographyHandler(typo_style, font_col);
    const char* families[] = {"monospace", "HarmonyOS Sans"};

    auto push_span = [&](const char* slice_cstr, uint32_t color_argb) {
        OH_Drawing_TextStyle* ts = OH_Drawing_CreateTextStyle();
        OH_Drawing_SetTextStyleColor(ts, color_argb);
        OH_Drawing_SetTextStyleFontSize(ts, font_size_px);
        OH_Drawing_SetTextStyleFontHeight(ts, 1.35);
        OH_Drawing_SetTextStyleFontFamilies(ts, 2, families);
        OH_Drawing_TypographyHandlerPushTextStyle(handler, ts);
        OH_Drawing_TypographyHandlerAddText(handler, slice_cstr);
        OH_Drawing_TypographyHandlerPopTextStyle(handler);
        OH_Drawing_DestroyTextStyle(ts);
    };

    if (expanded_utf8.empty()) {
        push_span(" ", pal.code_text);
    } else if (lite_plain_color || raw_line.size() > 10000) {
        push_span(expanded_utf8.c_str(), pal.code_text);
    } else if (line_spans != nullptr) {
        // Tree-sitter L1 multi-color span rendering preserving exact tab expansion.
        size_t si = 0;
        const size_t n_spans = line_spans->size();
        while (si < n_spans && (*line_spans)[si].end_byte <= slice_start_byte) {
            si++;
        }
        std::string cur_chunk;
        parser::SyntaxTokenKind cur_kind = parser::SyntaxTokenKind::PLAIN;
        bool has_cur = false;
        uint32_t vcol = initial_visual_col;

        size_t bi = slice_start_byte;
        while (bi < slice_end_byte) {
            while (si < n_spans && (*line_spans)[si].end_byte <= bi) {
                si++;
            }
            parser::SyntaxTokenKind k = parser::SyntaxTokenKind::PLAIN;
            if (si < n_spans && (*line_spans)[si].start_byte <= bi && bi < (*line_spans)[si].end_byte) {
                k = (*line_spans)[si].kind;
            }
            if (!has_cur) {
                cur_kind = k;
                has_cur = true;
            } else if (k != cur_kind) {
                push_span(cur_chunk.c_str(), ColorForSyntaxKind(cur_kind, pal));
                cur_chunk.clear();
                cur_kind = k;
            }

            uint8_t b0 = static_cast<uint8_t>(raw_line[bi]);
            if (b0 == '\t') {
                uint32_t spaces = 4U - (vcol % 4U);
                cur_chunk.append(spaces, ' ');
                vcol += spaces;
                bi += 1;
            } else {
                size_t seq_len = 1;
                if ((b0 & 0x80) == 0) seq_len = 1;
                else if ((b0 & 0xE0) == 0xC0 && bi + 1 < slice_end_byte) seq_len = 2;
                else if ((b0 & 0xF0) == 0xE0 && bi + 2 < slice_end_byte) seq_len = 3;
                else if ((b0 & 0xF8) == 0xF0 && bi + 3 < slice_end_byte) seq_len = 4;
                cur_chunk.append(raw_line.data() + bi, seq_len);
                vcol += 1;
                bi += seq_len;
            }
        }
        if (!cur_chunk.empty()) {
            push_span(cur_chunk.c_str(), ColorForSyntaxKind(cur_kind, pal));
        }
    } else if (expanded_utf8.size() > 512) {
        push_span(expanded_utf8.c_str(), pal.code_text);
    } else {
        size_t i = 0;
        const size_t n = expanded_utf8.size();
        while (i < n) {
            uint8_t c = static_cast<uint8_t>(expanded_utf8[i]);
            if (c == '#' || (c == '/' && i + 1 < n && expanded_utf8[i + 1] == '/')) {
                std::string comment = expanded_utf8.substr(i);
                push_span(comment.c_str(), pal.comment);
                break;
            }
            if (c == '"' || c == '\'') {
                char q = static_cast<char>(c);
                size_t j = i + 1;
                while (j < n) {
                    if (expanded_utf8[j] == '\\' && j + 1 < n) {
                        j += 2;
                    } else if (expanded_utf8[j] == q) {
                        j++;
                        break;
                    } else {
                        j++;
                    }
                }
                std::string lit = expanded_utf8.substr(i, j - i);
                push_span(lit.c_str(), pal.string_lit);
                i = j;
                continue;
            }
            if (c == '@') {
                size_t j = i + 1;
                while (j < n && text::IsIdentifierByte(static_cast<uint8_t>(expanded_utf8[j]))) j++;
                std::string ann = expanded_utf8.substr(i, j - i);
                push_span(ann.c_str(), pal.annotation);
                i = j;
                continue;
            }
            if (c >= '0' && c <= '9') {
                size_t j = i + 1;
                while (j < n && (text::IsIdentifierByte(static_cast<uint8_t>(expanded_utf8[j])) ||
                                 expanded_utf8[j] == '.')) {
                    j++;
                }
                std::string num = expanded_utf8.substr(i, j - i);
                push_span(num.c_str(), pal.number);
                i = j;
                continue;
            }
            if (text::IsIdentifierByte(c)) {
                size_t j = i + 1;
                while (j < n && text::IsIdentifierByte(static_cast<uint8_t>(expanded_utf8[j]))) j++;
                std::string word = expanded_utf8.substr(i, j - i);
                uint32_t col = IsKeywordToken(word)
                                   ? pal.keyword
                                   : ((word[0] >= 'A' && word[0] <= 'Z') ? pal.type : pal.code_text);
                push_span(word.c_str(), col);
                i = j;
                continue;
            }
            size_t j = i + 1;
            while (j < n) {
                uint8_t nc = static_cast<uint8_t>(expanded_utf8[j]);
                if (nc == '#' || nc == '/' || nc == '"' || nc == '\'' || nc == '@' ||
                    (nc >= '0' && nc <= '9') || text::IsIdentifierByte(nc)) {
                    break;
                }
                j++;
            }
            std::string punct = expanded_utf8.substr(i, j - i);
            push_span(punct.c_str(), pal.punct);
            i = j;
        }
    }

    OH_Drawing_Typography* typo = OH_Drawing_CreateTypography(handler);
    OH_Drawing_TypographyLayout(typo, std::max(64.0, layout_max_width_px));
    OH_Drawing_DestroyTypographyHandler(handler);
    OH_Drawing_DestroyTypographyStyle(typo_style);
    return typo;
}

OH_Drawing_Typography* BuildGutterLineTypography(
    OH_Drawing_FontCollection* font_col,
    uint32_t line_1based,
    double font_size_px,
    double number_area_width_px,
    uint32_t color_argb) {
    OH_Drawing_TypographyStyle* gs = OH_Drawing_CreateTypographyStyle();
    OH_Drawing_SetTypographyTextAlign(gs, TEXT_ALIGN_RIGHT);
    OH_Drawing_TypographyCreate* gh = OH_Drawing_CreateTypographyHandler(gs, font_col);
    OH_Drawing_TextStyle* gts = OH_Drawing_CreateTextStyle();
    const char* families[] = {"monospace", "HarmonyOS Sans"};
    OH_Drawing_SetTextStyleColor(gts, color_argb);
    OH_Drawing_SetTextStyleFontSize(gts, font_size_px * 0.88);
    OH_Drawing_SetTextStyleFontHeight(gts, 1.35);
    OH_Drawing_SetTextStyleFontFamilies(gts, 2, families);
    OH_Drawing_TypographyHandlerPushTextStyle(gh, gts);
    std::string num_str = std::to_string(line_1based);
    OH_Drawing_TypographyHandlerAddText(gh, num_str.c_str());
    OH_Drawing_TypographyHandlerPopTextStyle(gh);
    OH_Drawing_Typography* gtypo = OH_Drawing_CreateTypography(gh);
    OH_Drawing_TypographyLayout(gtypo, std::max(24.0, number_area_width_px));
    OH_Drawing_DestroyTextStyle(gts);
    OH_Drawing_DestroyTypographyHandler(gh);
    OH_Drawing_DestroyTypographyStyle(gs);
    return gtypo;
}

OH_Drawing_Typography* BuildSimpleTextTypography(
    OH_Drawing_FontCollection* font_col,
    const char* text,
    double font_size_px,
    uint32_t color_argb) {
    OH_Drawing_TypographyStyle* ts = OH_Drawing_CreateTypographyStyle();
    OH_Drawing_SetTypographyTextDirection(ts, TEXT_DIRECTION_LTR);
    OH_Drawing_TypographyCreate* h = OH_Drawing_CreateTypographyHandler(ts, font_col);
    OH_Drawing_TextStyle* style = OH_Drawing_CreateTextStyle();
    const char* families[] = {"monospace", "HarmonyOS Sans"};
    OH_Drawing_SetTextStyleColor(style, color_argb);
    OH_Drawing_SetTextStyleFontSize(style, font_size_px);
    OH_Drawing_SetTextStyleFontHeight(style, 1.35);
    OH_Drawing_SetTextStyleFontFamilies(style, 2, families);
    OH_Drawing_TypographyHandlerPushTextStyle(h, style);
    OH_Drawing_TypographyHandlerAddText(h, text);
    OH_Drawing_TypographyHandlerPopTextStyle(h);
    OH_Drawing_Typography* typo = OH_Drawing_CreateTypography(h);
    OH_Drawing_TypographyLayout(typo, 512.0);
    OH_Drawing_DestroyTextStyle(style);
    OH_Drawing_DestroyTypographyHandler(h);
    OH_Drawing_DestroyTypographyStyle(ts);
    return typo;
}

double MeasureExpandedPrefixWidth(
    OH_Drawing_FontCollection* font_col,
    const std::string& expanded_prefix_utf8,
    double font_size_px) {
    if (expanded_prefix_utf8.empty()) return 0.0;
    OH_Drawing_TypographyStyle* ts = OH_Drawing_CreateTypographyStyle();
    OH_Drawing_SetTypographyTextDirection(ts, TEXT_DIRECTION_LTR);
    OH_Drawing_TypographyCreate* h = OH_Drawing_CreateTypographyHandler(ts, font_col);
    OH_Drawing_TextStyle* style = OH_Drawing_CreateTextStyle();
    const char* families[] = {"monospace", "HarmonyOS Sans"};
    OH_Drawing_SetTextStyleFontSize(style, font_size_px);
    OH_Drawing_SetTextStyleFontHeight(style, 1.35);
    OH_Drawing_SetTextStyleFontFamilies(style, 2, families);
    OH_Drawing_TypographyHandlerPushTextStyle(h, style);
    OH_Drawing_TypographyHandlerAddText(h, expanded_prefix_utf8.c_str());
    OH_Drawing_TypographyHandlerPopTextStyle(h);
    OH_Drawing_Typography* typo = OH_Drawing_CreateTypography(h);
    OH_Drawing_TypographyLayout(typo, 1.0e7);
    double w = OH_Drawing_TypographyGetMaxIntrinsicWidth(typo);
    OH_Drawing_DestroyTypography(typo);
    OH_Drawing_DestroyTextStyle(style);
    OH_Drawing_DestroyTypographyHandler(h);
    OH_Drawing_DestroyTypographyStyle(ts);
    return w;
}

struct LineSliceWindow {
    size_t start_byte = 0;
    size_t end_byte = 0;
    uint32_t start_char_col = 0;
    uint32_t end_char_col = 0;
    uint32_t start_visual_col = 0;
};

LineSliceWindow ComputeHorizontalSliceWindow(
    const std::string& raw_line,
    uint32_t target_bucket_idx,
    size_t max_window_bytes) {
    LineSliceWindow w;
    const size_t n = raw_line.size();
    const uint32_t target_start_col = target_bucket_idx * 256U;

    size_t i = 0;
    uint32_t char_col = 0;
    uint32_t visual_col = 0;
    while (i < n && char_col < target_start_col) {
        uint8_t b0 = static_cast<uint8_t>(raw_line[i]);
        if (b0 == '\t') {
            visual_col += 4U - (visual_col % 4U);
            i += 1;
        } else {
            size_t seq_len = 1;
            if ((b0 & 0x80) == 0) seq_len = 1;
            else if ((b0 & 0xE0) == 0xC0 && i + 1 < n) seq_len = 2;
            else if ((b0 & 0xF0) == 0xE0 && i + 2 < n) seq_len = 3;
            else if ((b0 & 0xF8) == 0xF0 && i + 3 < n) seq_len = 4;
            visual_col += 1;
            i += seq_len;
        }
        char_col++;
    }

    // If scroll offset went past the end of the line, re-anchor near the tail.
    if (i >= n && target_bucket_idx > 0) {
        return ComputeHorizontalSliceWindow(raw_line, target_bucket_idx - 1, max_window_bytes);
    }

    w.start_byte = i;
    w.start_char_col = char_col;
    w.start_visual_col = visual_col;

    size_t limit = std::min(n, i + max_window_bytes);
    while (i < limit) {
        uint8_t b0 = static_cast<uint8_t>(raw_line[i]);
        size_t seq_len = 1;
        if ((b0 & 0x80) == 0) seq_len = 1;
        else if ((b0 & 0xE0) == 0xC0 && i + 1 < n) seq_len = 2;
        else if ((b0 & 0xF0) == 0xE0 && i + 2 < n) seq_len = 3;
        else if ((b0 & 0xF8) == 0xF0 && i + 3 < n) seq_len = 4;
        if (i + seq_len > limit && i > w.start_byte) {
            break;
        }
        i += std::min(seq_len, n - i);
        char_col++;
    }
    w.end_byte = i;
    w.end_char_col = char_col;
    return w;
}

CodeDisplayCanvas& ResolveCanvasForXComponent(OH_NativeXComponent* c) {
    CodeDisplayCanvas* target = CodeDisplayCanvasManager::Instance().FindByXComponent(c);
    return target ? *target : CodeDisplayCanvasManager::Instance().Primary();
}

void OnSurfaceCreatedThunk(OH_NativeXComponent* c, void* w) { ResolveCanvasForXComponent(c).OnSurfaceCreated(c, w); }
void OnSurfaceChangedThunk(OH_NativeXComponent* c, void* w) { ResolveCanvasForXComponent(c).OnSurfaceChanged(c, w); }
void OnSurfaceDestroyedThunk(OH_NativeXComponent* c, void* w) { ResolveCanvasForXComponent(c).OnSurfaceDestroyed(c, w); }
void OnTouchEventThunk(OH_NativeXComponent* c, void* w) { ResolveCanvasForXComponent(c).OnTouchEvent(c, w); }
void OnMouseEventThunk(OH_NativeXComponent* c, void* w) { ResolveCanvasForXComponent(c).OnMouseEvent(c, w); }
void OnHoverEventThunk(OH_NativeXComponent*, bool) {}

void OnVSyncFrameThunk(long long timestamp, void* data) {
    auto* self = static_cast<CodeDisplayCanvas*>(data);
    if (self) {
        self->OnVSyncFrame(timestamp);
    }
}

OH_NativeXComponent_Callback g_surface_cb = {
    .OnSurfaceCreated = OnSurfaceCreatedThunk,
    .OnSurfaceChanged = OnSurfaceChangedThunk,
    .OnSurfaceDestroyed = OnSurfaceDestroyedThunk,
    .DispatchTouchEvent = OnTouchEventThunk,
};

OH_NativeXComponent_MouseEvent_Callback g_mouse_cb = {
    .DispatchMouseEvent = OnMouseEventThunk,
    .DispatchHoverEvent = OnHoverEventThunk,
};

bool CheckMouseCtrlModifierPressed(OH_NativeXComponent* component) {
    using GetExtraFn = int32_t (*)(OH_NativeXComponent*, OH_NativeXComponent_ExtraMouseEventInfo**);
    using GetModFn = int32_t (*)(OH_NativeXComponent_ExtraMouseEventInfo*, uint64_t*);
    static GetExtraFn fn_extra =
        reinterpret_cast<GetExtraFn>(::dlsym(RTLD_DEFAULT, "OH_NativeXComponent_GetExtraMouseEventInfo"));
    static GetModFn fn_mod =
        reinterpret_cast<GetModFn>(::dlsym(RTLD_DEFAULT, "OH_NativeXComponent_GetMouseEventModifierKeyStates"));
    if (!fn_extra || !fn_mod || !component) return false;
    OH_NativeXComponent_ExtraMouseEventInfo* info = nullptr;
    if (fn_extra(component, &info) != 0 || !info) return false;
    uint64_t keys = 0;
    if (fn_mod(info, &keys) != 0) return false;
    return (keys & 0x1ULL) != 0;
}

} // namespace

std::string ViewportEvent::ToJson() const {
    if (type == "FOLD_CHANGED" || has_collapsed_ranges) {
        std::ostringstream oss;
        oss << "{\"type\":" << json::QuoteJsonString(type)
            << ",\"paneId\":" << pane_id
            << ",\"docKey\":" << json::QuoteJsonString(doc_key)
            << ",\"collapsedRanges\":[";
        for (size_t i = 0; i < collapsed_ranges.size(); ++i) {
            if (i > 0) oss << ',';
            oss << "{\"startLine\":" << collapsed_ranges[i].start_line
                << ",\"endLine\":" << collapsed_ranges[i].end_line << "}";
        }
        oss << "]}";
        return oss.str();
    }
    std::ostringstream oss;
    oss << "{\"type\":" << json::QuoteJsonString(type)
        << ",\"paneId\":" << pane_id
        << ",\"docKey\":" << json::QuoteJsonString(doc_key)
        << ",\"line\":" << line
        << ",\"col\":" << col
        << ",\"byteOffset\":" << byte_offset
        << ",\"xPx\":" << x_px
        << ",\"yPx\":" << y_px
        << ",\"xVp\":" << x_vp
        << ",\"yVp\":" << y_vp
        << ",\"token\":" << json::QuoteJsonString(token)
        << ",\"hitChar\":" << json::QuoteJsonString(hit_char)
        << ",\"selectedText\":" << json::QuoteJsonString(selected_text)
        << ",\"fontSizeFp\":" << font_size_fp
        << ",\"topPhysicalLine\":" << top_physical_line
        << ",\"topLineSubPx\":" << top_line_sub_px
        << ",\"scrollXPx\":" << scroll_x_px
        << ",\"activeLine\":" << active_line
        << ",\"metrics\":" << json::QuoteJsonString(metrics)
        << "}";
    return oss.str();
}

CachedLineTypography::CachedLineTypography(CachedLineTypography&& other) noexcept
    : code_typo(other.code_typo),
      gutter_typo(other.gutter_typo),
      row_height_px(other.row_height_px),
      line_max_width_px(other.line_max_width_px),
      window_start_char_col(other.window_start_char_col),
      window_end_char_col(other.window_end_char_col),
      window_prefix_px(other.window_prefix_px),
      mapping(std::move(other.mapping)) {
    other.code_typo = nullptr;
    other.gutter_typo = nullptr;
}

CachedLineTypography& CachedLineTypography::operator=(CachedLineTypography&& other) noexcept {
    if (this != &other) {
        Release();
        code_typo = other.code_typo;
        gutter_typo = other.gutter_typo;
        row_height_px = other.row_height_px;
        line_max_width_px = other.line_max_width_px;
        window_start_char_col = other.window_start_char_col;
        window_end_char_col = other.window_end_char_col;
        window_prefix_px = other.window_prefix_px;
        mapping = std::move(other.mapping);
        other.code_typo = nullptr;
        other.gutter_typo = nullptr;
    }
    return *this;
}

CachedLineTypography::~CachedLineTypography() {
    Release();
}

void CachedLineTypography::Release() {
    if (code_typo) {
        OH_Drawing_DestroyTypography(code_typo);
        code_typo = nullptr;
    }
    if (gutter_typo) {
        OH_Drawing_DestroyTypography(gutter_typo);
        gutter_typo = nullptr;
    }
}

CodeDisplayCanvas& CodeDisplayCanvas::Instance() {
    return CodeDisplayCanvasManager::Instance().Primary();
}

CodeDisplayCanvas::CodeDisplayCanvas(int32_t pane_id, std::string surface_id)
    : pane_id_(pane_id), surface_id_(std::move(surface_id)) {
    std::string vsync_name = "CodeReaderVSync" + std::to_string(pane_id_);
    vsync_ = OH_NativeVSync_Create(vsync_name.c_str(), static_cast<unsigned int>(vsync_name.size()));
    ApplyHighRefreshRateLocked();
    UpdateFontMetricsLocked();
    lp_thread_ = std::thread(&CodeDisplayCanvas::LongPressWorkerLoop, this);
}

CodeDisplayCanvas::~CodeDisplayCanvas() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_worker_ = true;
    }
    lp_cv_.notify_all();
    if (lp_thread_.joinable()) {
        lp_thread_.join();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        UnmapAllBuffersLocked();
        DestroyShadowBufferLocked();
        DestroyCachedChevronsLocked();
        DestroyReusableDrawingPrimitivesLocked();
        typo_cache_.Clear();
        if (vsync_) {
            OH_NativeVSync_Destroy(vsync_);
            vsync_ = nullptr;
        }
    }
}

void CodeDisplayCanvas::ApplyHighRefreshRateLocked() {
    if (xcomp_) {
        OH_NativeXComponent_ExpectedRateRange xcomp_range {60, 120, 120};
        OH_NativeXComponent_SetExpectedFrameRateRange(xcomp_, &xcomp_range);
    }
    if (vsync_) {
        using SetVSyncRangeFn = int (*)(OH_NativeVSync*, OH_NativeVSync_ExpectedRateRange*);
        static SetVSyncRangeFn fn_set_vsync_range = reinterpret_cast<SetVSyncRangeFn>(
            ::dlsym(RTLD_DEFAULT, "OH_NativeVSync_SetExpectedFrameRateRange"));
        if (fn_set_vsync_range) {
            OH_NativeVSync_ExpectedRateRange vsync_range {60, 120, 120};
            fn_set_vsync_range(vsync_, &vsync_range);
        }
    }
}

bool CodeDisplayCanvas::EnsureShadowBufferLocked(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0 || w > 16384U || h > 16384U) {
        DestroyShadowBufferLocked();
        return false;
    }
    const uint32_t stride = ((w * 4U) + 63U) & ~63U;
    const size_t total_bytes = static_cast<size_t>(stride) * static_cast<size_t>(h);
    if (shadow_canvas_ && shadow_bitmap_ &&
        shadow_width_ == w && shadow_height_ == h && shadow_stride_ == stride &&
        shadow_pixels_.size() == total_bytes) {
        return true;
    }
    DestroyShadowBufferLocked();
    shadow_pixels_.assign(total_bytes, 0U);
    OH_Drawing_Image_Info img_info {
        .width = static_cast<int32_t>(w),
        .height = static_cast<int32_t>(h),
        .colorType = COLOR_FORMAT_RGBA_8888,
        .alphaType = ALPHA_FORMAT_PREMUL
    };
    shadow_bitmap_ = OH_Drawing_BitmapCreateFromPixels(&img_info, shadow_pixels_.data(), stride);
    shadow_canvas_ = OH_Drawing_CanvasCreate();
    if (!shadow_bitmap_ || !shadow_canvas_) {
        DestroyShadowBufferLocked();
        return false;
    }
    OH_Drawing_CanvasBind(shadow_canvas_, shadow_bitmap_);
    shadow_width_ = w;
    shadow_height_ = h;
    shadow_stride_ = stride;
    last_shadow_state_.valid = false;
    last_shadow_state_.line_y_entries.clear();
    return true;
}

void CodeDisplayCanvas::DestroyShadowBufferLocked() {
    if (shadow_canvas_) {
        OH_Drawing_CanvasDestroy(shadow_canvas_);
        shadow_canvas_ = nullptr;
    }
    if (shadow_bitmap_) {
        OH_Drawing_BitmapDestroy(shadow_bitmap_);
        shadow_bitmap_ = nullptr;
    }
    shadow_pixels_.clear();
    shadow_pixels_.shrink_to_fit();
    shadow_width_ = 0;
    shadow_height_ = 0;
    shadow_stride_ = 0;
    last_shadow_state_.valid = false;
    last_shadow_state_.line_y_entries.clear();
}

void CodeDisplayCanvas::UnmapAllBuffersLocked() {
    for (auto& kv : mapped_buffers_) {
        if (kv.second.ptr && kv.second.ptr != MAP_FAILED && kv.second.size > 0) {
            ::munmap(kv.second.ptr, kv.second.size);
        }
    }
    mapped_buffers_.clear();
}

void CodeDisplayCanvas::EnsureReusableDrawingPrimitivesLocked() {
    if (!reusable_brush_) {
        reusable_brush_ = OH_Drawing_BrushCreate();
    }
    if (!reusable_pen_) {
        reusable_pen_ = OH_Drawing_PenCreate();
    }
    if (!reusable_rect_) {
        reusable_rect_ = OH_Drawing_RectCreate(0.0f, 0.0f, 0.0f, 0.0f);
    }
}

void CodeDisplayCanvas::DestroyReusableDrawingPrimitivesLocked() {
    if (reusable_brush_) {
        OH_Drawing_BrushDestroy(reusable_brush_);
        reusable_brush_ = nullptr;
    }
    if (reusable_pen_) {
        OH_Drawing_PenDestroy(reusable_pen_);
        reusable_pen_ = nullptr;
    }
    if (reusable_rect_) {
        OH_Drawing_RectDestroy(reusable_rect_);
        reusable_rect_ = nullptr;
    }
}

void CodeDisplayCanvas::SetReusableRectLocked(float l, float t, float r, float b) {
    EnsureReusableDrawingPrimitivesLocked();
    OH_Drawing_RectSetLeft(reusable_rect_, l);
    OH_Drawing_RectSetTop(reusable_rect_, t);
    OH_Drawing_RectSetRight(reusable_rect_, r);
    OH_Drawing_RectSetBottom(reusable_rect_, b);
}

void CodeDisplayCanvas::DrawSolidRectLocked(
    OH_Drawing_Canvas* canvas, float l, float t, float r, float b, uint32_t argb) {
    if (!canvas || r <= l || b <= t) return;
    EnsureReusableDrawingPrimitivesLocked();
    OH_Drawing_BrushSetColor(reusable_brush_, argb);
    OH_Drawing_CanvasAttachBrush(canvas, reusable_brush_);
    OH_Drawing_RectSetLeft(reusable_rect_, l);
    OH_Drawing_RectSetTop(reusable_rect_, t);
    OH_Drawing_RectSetRight(reusable_rect_, r);
    OH_Drawing_RectSetBottom(reusable_rect_, b);
    OH_Drawing_CanvasDrawRect(canvas, reusable_rect_);
    OH_Drawing_CanvasDetachBrush(canvas);
}

void CodeDisplayCanvas::DrawBorderRectLocked(
    OH_Drawing_Canvas* canvas,
    float l,
    float t,
    float r,
    float b,
    uint32_t argb,
    float width_px) {
    if (!canvas || r <= l || b <= t) return;
    EnsureReusableDrawingPrimitivesLocked();
    OH_Drawing_PenSetColor(reusable_pen_, argb);
    OH_Drawing_PenSetWidth(reusable_pen_, width_px);
    OH_Drawing_CanvasAttachPen(canvas, reusable_pen_);
    OH_Drawing_RectSetLeft(reusable_rect_, l);
    OH_Drawing_RectSetTop(reusable_rect_, t);
    OH_Drawing_RectSetRight(reusable_rect_, r);
    OH_Drawing_RectSetBottom(reusable_rect_, b);
    OH_Drawing_CanvasDrawRect(canvas, reusable_rect_);
    OH_Drawing_CanvasDetachPen(canvas);
}

void CodeDisplayCanvas::PaintTextBoxesForCharRangeLocked(
    OH_Drawing_Canvas* canvas,
    OH_Drawing_Typography* typo,
    const text::ExpandedLineMapping& mapping,
    uint32_t window_start_col,
    uint32_t global_start_col,
    uint32_t global_end_col,
    double draw_x,
    double cur_y,
    uint32_t fill_argb,
    uint32_t border_argb,
    float border_width) {
    if (global_end_col <= window_start_col) return;
    uint32_t local_start = global_start_col > window_start_col ? (global_start_col - window_start_col) : 0;
    uint32_t local_end = global_end_col - window_start_col;
    local_start = std::min(local_start, mapping.total_raw_chars);
    local_end = std::min(local_end, mapping.total_raw_chars);
    if (local_end <= local_start) return;

    uint32_t u16_s = text::CharColToUtf16Offset(mapping, local_start);
    uint32_t u16_e = text::CharColToUtf16Offset(mapping, local_end);
    if (u16_e <= u16_s) return;

    OH_Drawing_TextBox* tb = OH_Drawing_TypographyGetRectsForRange(
        typo, u16_s, u16_e, RECT_HEIGHT_STYLE_MAX, RECT_WIDTH_STYLE_TIGHT);
    if (!tb) return;
    size_t n_box = OH_Drawing_GetSizeOfTextBox(tb);
    for (size_t bi = 0; bi < n_box; ++bi) {
        float l = static_cast<float>(draw_x + OH_Drawing_GetLeftFromTextBox(tb, static_cast<int>(bi)));
        float t = static_cast<float>(cur_y + OH_Drawing_GetTopFromTextBox(tb, static_cast<int>(bi)));
        float r = static_cast<float>(draw_x + OH_Drawing_GetRightFromTextBox(tb, static_cast<int>(bi)));
        float b = static_cast<float>(cur_y + OH_Drawing_GetBottomFromTextBox(tb, static_cast<int>(bi)));
        DrawSolidRectLocked(canvas, l, t, r, b, fill_argb);
        if (border_argb != 0 && border_width > 0.0f) {
            DrawBorderRectLocked(canvas, l, t, r, b, border_argb, border_width);
        }
    }
    OH_Drawing_TypographyDestroyTextBox(tb);
}

void CodeDisplayCanvas::EnsureCachedChevronsLocked(OH_Drawing_FontCollection* font_col) {
    if (chevron_expanded_typo_ && chevron_collapsed_typo_ &&
        chevron_expanded_active_typo_ && chevron_collapsed_active_typo_ &&
        fold_badge_typo_ &&
        std::abs(cached_chevron_font_px_ - font_size_px_) < 1e-6 &&
        cached_chevron_dark_ == is_dark_theme_) {
        return;
    }
    DestroyCachedChevronsLocked();
    const ThemeColors& pal = GetPalette(is_dark_theme_);
    const double chev_size = font_size_px_ * 0.88;
    chevron_expanded_typo_ = BuildSimpleTextTypography(font_col, "\xE2\x96\xBE", chev_size, pal.gutter_text);
    chevron_collapsed_typo_ = BuildSimpleTextTypography(font_col, "\xE2\x96\xB8", chev_size, pal.active_gutter_text);
    chevron_expanded_active_typo_ = BuildSimpleTextTypography(font_col, "\xE2\x96\xBE", chev_size, pal.active_gutter_text);
    chevron_collapsed_active_typo_ = BuildSimpleTextTypography(font_col, "\xE2\x96\xB8", chev_size, pal.active_gutter_text);
    fold_badge_typo_ = BuildSimpleTextTypography(font_col, "{...}", font_size_px_ * 0.82, pal.fold_badge_text);
    cached_chevron_font_px_ = font_size_px_;
    cached_chevron_dark_ = is_dark_theme_;
}

void CodeDisplayCanvas::DestroyCachedChevronsLocked() {
    if (chevron_expanded_typo_) {
        OH_Drawing_DestroyTypography(chevron_expanded_typo_);
        chevron_expanded_typo_ = nullptr;
    }
    if (chevron_collapsed_typo_) {
        OH_Drawing_DestroyTypography(chevron_collapsed_typo_);
        chevron_collapsed_typo_ = nullptr;
    }
    if (chevron_expanded_active_typo_) {
        OH_Drawing_DestroyTypography(chevron_expanded_active_typo_);
        chevron_expanded_active_typo_ = nullptr;
    }
    if (chevron_collapsed_active_typo_) {
        OH_Drawing_DestroyTypography(chevron_collapsed_active_typo_);
        chevron_collapsed_active_typo_ = nullptr;
    }
    if (fold_badge_typo_) {
        OH_Drawing_DestroyTypography(fold_badge_typo_);
        fold_badge_typo_ = nullptr;
    }
    cached_chevron_font_px_ = -1.0;
}

void CodeDisplayCanvas::BindXComponent(OH_NativeXComponent* xcomp) {
    if (!xcomp) return;
    std::lock_guard<std::mutex> lock(mutex_);
    xcomp_ = xcomp;
    OH_NativeXComponent_RegisterCallback(xcomp, &g_surface_cb);
    OH_NativeXComponent_RegisterMouseEventCallback(xcomp, &g_mouse_cb);
    ApplyHighRefreshRateLocked();
}

void CodeDisplayCanvas::SetEventCallback(std::function<void(const ViewportEvent&)> cb) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    event_cb_ = std::move(cb);
}

void CodeDisplayCanvas::EmitEvent(const ViewportEvent& ev) {
    std::function<void(const ViewportEvent&)> cb_copy;
    {
        std::lock_guard<std::mutex> lock(cb_mutex_);
        cb_copy = event_cb_;
    }
    if (cb_copy) {
        cb_copy(ev);
    }
}

void CodeDisplayCanvas::UpdateFontMetricsLocked() {
    font_size_fp_ = std::clamp(font_size_fp_, 10.0, 28.0);
    density_px_per_vp_ = std::clamp(density_px_per_vp_, 1.0, 6.0);
    font_size_px_ = font_size_fp_ * density_px_per_vp_;
}

void CodeDisplayCanvas::UpdateGutterWidthLocked() {
    const double old_chevron = chevron_reserve_px_;
    const double old_gutter = gutter_width_px_;
    uint32_t total_lines = doc_ ? std::max<uint32_t>(1, doc_->TotalLines()) : 1;
    uint32_t digits = std::max<uint32_t>(3, static_cast<uint32_t>(std::to_string(total_lines).size()));
    chevron_reserve_px_ = std::max(22.0, 14.0 * density_px_per_vp_);
    gutter_width_px_ = std::max(44.0 * density_px_per_vp_,
                                digits * (font_size_px_ * 0.62) + 12.0 * density_px_per_vp_ + chevron_reserve_px_);
    if (std::abs(gutter_width_px_ - old_gutter) > 1e-6 ||
        std::abs(chevron_reserve_px_ - old_chevron) > 1e-6) {
        state_mutation_seq_++;
    }
}

void CodeDisplayCanvas::ClampScrollLocked() {
    if (!doc_ || doc_->TotalLines() == 0) {
        top_line_idx_ = 0;
        top_line_sub_px_ = 0.0;
        scroll_x_px_ = 0.0;
        return;
    }
    uint32_t max_line = doc_->TotalLines() - 1;
    if (top_line_idx_ > max_line) {
        top_line_idx_ = max_line;
        top_line_sub_px_ = 0.0;
    }
    if (fold_map_.TotalPhysicalLines() == doc_->TotalLines() &&
        fold_map_.IsPhysicalLineHidden0(top_line_idx_)) {
        uint32_t vis = fold_map_.PhysicalLine0ToVisibleRow(top_line_idx_);
        top_line_idx_ = fold_map_.VisibleRowToPhysicalLine0(vis);
        top_line_sub_px_ = 0.0;
    }
    if (top_line_sub_px_ < 0.0) {
        top_line_sub_px_ = 0.0;
    }
    if (soft_wrap_ || scroll_x_px_ < 0.0) {
        scroll_x_px_ = 0.0;
    }
}

void CodeDisplayCanvas::RequestVSyncLocked() {
    if (stop_worker_ || !native_window_ || width_px_ == 0 || height_px_ == 0) {
        return;
    }
    if (vsync_) {
        if (!vsync_requested_.exchange(true)) {
            int rc = OH_NativeVSync_RequestFrame(vsync_, OnVSyncFrameThunk, this);
            if (rc != 0) {
                vsync_requested_.store(false);
                RenderFrameLocked();
            }
        }
    } else {
        RenderFrameLocked();
    }
}

void CodeDisplayCanvas::StopFlingLocked() {
    fling_active_ = false;
    fling_vx_px_per_sec_ = 0.0;
    fling_vy_px_per_sec_ = 0.0;
    touch_velocity_samples_.clear();
}

void CodeDisplayCanvas::ResetOverscrollLocked() {
    overscroll_x_px_ = 0.0;
    overscroll_y_px_ = 0.0;
    spring_vx_px_per_sec_ = 0.0;
    spring_vy_px_per_sec_ = 0.0;
    spring_active_ = false;
}

bool CodeDisplayCanvas::HasOverscrollLocked() const {
    return std::abs(overscroll_x_px_) > 0.35 || std::abs(overscroll_y_px_) > 0.35;
}

double CodeDisplayCanvas::ComputeMaxScrollXLocked() const {
    if (soft_wrap_ || !doc_ || doc_->TotalLines() == 0) {
        return 0.0;
    }
    const double code_x_base = gutter_width_px_ + 8.0;
    const double code_viewport_w = std::max(80.0, static_cast<double>(width_px_) - code_x_base - 8.0);
    const double right_pad = 40.0 * density_px_per_vp_;
    return std::max(0.0, max_measured_line_width_px_ + right_pad - code_viewport_w);
}

double CodeDisplayCanvas::ComputeAvailableDownScrollPxLocked(double code_viewport_w, double max_needed_px) {
    if (!doc_ || doc_->TotalLines() == 0 || height_px_ == 0) {
        return 0.0;
    }
    const bool has_folds = (fold_map_.TotalPhysicalLines() == doc_->TotalLines() &&
                            !fold_map_.CollapsedRanges().empty());
    const uint32_t vis_count = has_folds ? std::max<uint32_t>(1, fold_map_.VisibleRowCount())
                                         : doc_->TotalLines();
    const uint32_t cur_vis = has_folds ? fold_map_.PhysicalLine0ToVisibleRow(top_line_idx_) : top_line_idx_;
    const double vp_h = static_cast<double>(height_px_);
    const double approx_h = std::ceil(std::max(16.0, font_size_px_ * 1.35));
    const double bottom_pad = std::min(vp_h * 0.20, std::max(44.0 * density_px_per_vp_, approx_h * 2.0));
    const double stop_threshold = vp_h + std::max(0.0, max_needed_px) + approx_h * 2.0;

    if (!soft_wrap_ && vis_count > cur_vis) {
        const uint32_t remaining_lines = vis_count - cur_vis;
        if (static_cast<double>(remaining_lines) * approx_h > stop_threshold + top_line_sub_px_ + approx_h * 4.0) {
            return max_needed_px + 1.0;
        }
    }

    double accum = -top_line_sub_px_;
    for (uint32_t vis = cur_vis; vis < vis_count; ++vis) {
        uint32_t phys = has_folds ? fold_map_.VisibleRowToPhysicalLine0(vis) : vis;
        accum += GetLineRowHeightLocked(phys, code_viewport_w);
        if (accum >= stop_threshold) {
            return max_needed_px + 1.0;
        }
    }
    const double avail = (accum + bottom_pad) - vp_h;
    return std::max(0.0, avail);
}

double CodeDisplayCanvas::ScrollVerticalWithOverflowLocked(double delta_y_px) {
    if (!doc_ || doc_->TotalLines() == 0 || std::abs(delta_y_px) < 1e-6) {
        return 0.0;
    }
    const bool has_folds = (fold_map_.TotalPhysicalLines() == doc_->TotalLines() &&
                            !fold_map_.CollapsedRanges().empty());
    const double approx_h = std::ceil(std::max(16.0, font_size_px_ * 1.35));
    const double code_viewport_w = std::max(80.0, static_cast<double>(width_px_) - gutter_width_px_ - 16.0);
    uint32_t cur_vis = has_folds ? fold_map_.PhysicalLine0ToVisibleRow(top_line_idx_) : top_line_idx_;

    if (delta_y_px < 0.0) {
        if (cur_vis == 0 && top_line_sub_px_ <= 1e-4) {
            return delta_y_px;
        }
        if (!soft_wrap_ && std::abs(delta_y_px) > approx_h * 32.0 && cur_vis > 0) {
            int64_t want_rows = static_cast<int64_t>(-delta_y_px / approx_h);
            int64_t take_rows = std::min<int64_t>(want_rows, static_cast<int64_t>(cur_vis));
            cur_vis -= static_cast<uint32_t>(take_rows);
            top_line_idx_ = has_folds ? fold_map_.VisibleRowToPhysicalLine0(cur_vis) : cur_vis;
            delta_y_px += static_cast<double>(take_rows) * approx_h;
        }
        top_line_sub_px_ += delta_y_px;
        uint32_t guard = 0;
        while (top_line_sub_px_ < 0.0 && guard++ < 512) {
            if (cur_vis == 0) {
                double overflow = top_line_sub_px_;
                top_line_sub_px_ = 0.0;
                ClampScrollLocked();
                return overflow;
            }
            cur_vis--;
            top_line_idx_ = has_folds ? fold_map_.VisibleRowToPhysicalLine0(cur_vis) : cur_vis;
            top_line_sub_px_ += GetLineRowHeightLocked(top_line_idx_, code_viewport_w);
        }
        ClampScrollLocked();
        return 0.0;
    }

    const double avail_down = ComputeAvailableDownScrollPxLocked(code_viewport_w, delta_y_px);
    if (avail_down <= 1e-4) {
        return delta_y_px;
    }
    const double consume = std::min(delta_y_px, avail_down);
    const double overflow = delta_y_px - consume;
    ScrollVerticalLocked(consume);
    return overflow;
}

double CodeDisplayCanvas::ScrollHorizontalWithOverflowLocked(double delta_x_px) {
    if (!doc_ || doc_->TotalLines() == 0 || std::abs(delta_x_px) < 1e-6) {
        return 0.0;
    }
    if (soft_wrap_) {
        scroll_x_px_ = 0.0;
        return delta_x_px;
    }
    const double max_x = ComputeMaxScrollXLocked();
    if (delta_x_px < 0.0) {
        const double target = scroll_x_px_ + delta_x_px;
        if (target < 0.0) {
            scroll_x_px_ = 0.0;
            return target;
        }
        scroll_x_px_ = target;
        return 0.0;
    }
    const double target = scroll_x_px_ + delta_x_px;
    if (target > max_x) {
        if (scroll_x_px_ < max_x) {
            scroll_x_px_ = max_x;
            return target - max_x;
        }
        return delta_x_px;
    }
    scroll_x_px_ = target;
    return 0.0;
}

void CodeDisplayCanvas::ApplyTouchPanDeltaLocked(double finger_dx_px, double finger_dy_px) {
    if (!doc_ || doc_->TotalLines() == 0) {
        return;
    }
    const double vp_h = std::max(160.0, static_cast<double>(height_px_));
    const double vp_w = std::max(160.0, static_cast<double>(width_px_) - gutter_width_px_);
    const double max_pull_y = std::min(vp_h * 0.26, 150.0 * density_px_per_vp_);
    const double max_pull_x = std::min(vp_w * 0.28, 120.0 * density_px_per_vp_);

    auto apply_axis = [](double& overscroll, double finger_delta, double max_pull, bool allow_new_overscroll, auto scroll_fn) {
        if (std::abs(finger_delta) < 1e-6) {
            return;
        }
        // Moving back toward 0 while overscrolled tracks finger 1:1 (no resistance when returning)
        if (overscroll != 0.0 && ((overscroll > 0.0 && finger_delta < 0.0) || (overscroll < 0.0 && finger_delta > 0.0))) {
            if (std::abs(finger_delta) <= std::abs(overscroll)) {
                overscroll += finger_delta;
                return;
            }
            finger_delta += overscroll;
            overscroll = 0.0;
        }
        // Pulling further past boundary while already overscrolled: progressive quadratic rubber-band resistance
        if (overscroll != 0.0) {
            const double progress = std::min(1.0, std::abs(overscroll) / max_pull);
            const double damping = 0.55 * (1.0 - progress) * (1.0 - progress);
            overscroll = std::clamp(overscroll + finger_delta * damping, -max_pull, max_pull);
            return;
        }
        // Normal scroll inside bounds, spilling any unconsumed boundary excess smoothly into overscroll
        const double unconsumed_scroll = scroll_fn(-finger_delta);
        if (allow_new_overscroll && std::abs(unconsumed_scroll) > 1e-4) {
            const double unconsumed_finger = -unconsumed_scroll;
            const double pulled = max_pull * (1.0 - std::exp(-std::abs(unconsumed_finger) * 0.55 / max_pull));
            overscroll = (unconsumed_finger > 0.0) ? pulled : -pulled;
        }
    };

    const bool vertical_dominant = std::abs(finger_dy_px) > std::abs(finger_dx_px) * 1.6;
    const bool horizontal_dominant = std::abs(finger_dx_px) > std::abs(finger_dy_px) * 1.6;
    const bool allow_y_overscroll = (overscroll_y_px_ != 0.0) || !horizontal_dominant;
    const bool allow_x_overscroll = (overscroll_x_px_ != 0.0) || (!soft_wrap_ ? !vertical_dominant : horizontal_dominant);

    apply_axis(overscroll_y_px_, finger_dy_px, max_pull_y, allow_y_overscroll,
               [this](double s) { return ScrollVerticalWithOverflowLocked(s); });
    apply_axis(overscroll_x_px_, finger_dx_px, max_pull_x, allow_x_overscroll,
               [this](double s) { return ScrollHorizontalWithOverflowLocked(s); });
}

bool CodeDisplayCanvas::StepSpringLocked(double dt_sec) {
    if (!spring_active_) {
        return false;
    }
    const double dt = std::clamp(dt_sec, 0.001, 0.05);
    const double vp_h = std::max(160.0, static_cast<double>(height_px_));
    const double vp_w = std::max(160.0, static_cast<double>(width_px_) - gutter_width_px_);
    const double max_pull_y = std::min(vp_h * 0.26, 150.0 * density_px_per_vp_);
    const double max_pull_x = std::min(vp_w * 0.28, 120.0 * density_px_per_vp_);
    constexpr double kOmega = 15.0; // rad/s critically-damped harmonic spring (~0.30s smooth return)
    const double stop_x = 0.35;
    const double stop_v = 8.0 * std::max(1.0, density_px_per_vp_);

    auto step_axis = [dt, stop_x, stop_v](double& x, double& v, double max_pull) -> bool {
        if (std::abs(x) < stop_x && std::abs(v) < stop_v) {
            x = 0.0;
            v = 0.0;
            return false;
        }
        const double exp_wt = std::exp(-kOmega * dt);
        const double c = v + kOmega * x;
        x = std::clamp((x + c * dt) * exp_wt, -max_pull, max_pull);
        v = (v - kOmega * c * dt) * exp_wt;
        if (std::abs(x) < stop_x && std::abs(v) < stop_v) {
            x = 0.0;
            v = 0.0;
            return false;
        }
        return true;
    };

    const bool keep_y = step_axis(overscroll_y_px_, spring_vy_px_per_sec_, max_pull_y);
    const bool keep_x = step_axis(overscroll_x_px_, spring_vx_px_per_sec_, max_pull_x);
    spring_active_ = (keep_y || keep_x);
    return spring_active_;
}

bool CodeDisplayCanvas::StepFlingLocked(double dt_sec) {
    if (!fling_active_ || !doc_ || doc_->TotalLines() == 0) {
        StopFlingLocked();
        return false;
    }
    const double clamped_dt = std::clamp(dt_sec, 0.001, 0.05);
    constexpr double kFrictionY = 3.2; // 1/s viscous deceleration (~0.6-1.4s smooth coast)
    constexpr double kFrictionX = 4.6;
    const double min_stop_v = 18.0 * std::max(1.0, density_px_per_vp_);

    const double decay_y = std::exp(-kFrictionY * clamped_dt);
    const double decay_x = std::exp(-kFrictionX * clamped_dt);

    const double step_y = fling_vy_px_per_sec_ * (1.0 - decay_y) / kFrictionY;
    const double step_x = (!soft_wrap_) ? (fling_vx_px_per_sec_ * (1.0 - decay_x) / kFrictionX) : 0.0;

    if (std::abs(step_y) > 1e-4) {
        const double overflow_y = ScrollVerticalWithOverflowLocked(step_y);
        if (std::abs(overflow_y) > 0.25) {
            const double max_bounce_v = 1050.0 * std::max(1.0, density_px_per_vp_);
            spring_vy_px_per_sec_ = std::clamp(-fling_vy_px_per_sec_ * 0.28, -max_bounce_v, max_bounce_v);
            spring_active_ = true;
            fling_vy_px_per_sec_ = 0.0;
        } else {
            fling_vy_px_per_sec_ *= decay_y;
        }
    } else {
        fling_vy_px_per_sec_ *= decay_y;
    }

    if (!soft_wrap_ && std::abs(step_x) > 1e-4) {
        const double overflow_x = ScrollHorizontalWithOverflowLocked(step_x);
        if (std::abs(overflow_x) > 0.25) {
            const double max_bounce_v = 850.0 * std::max(1.0, density_px_per_vp_);
            spring_vx_px_per_sec_ = std::clamp(-fling_vx_px_per_sec_ * 0.28, -max_bounce_v, max_bounce_v);
            spring_active_ = true;
            fling_vx_px_per_sec_ = 0.0;
        } else {
            fling_vx_px_per_sec_ *= decay_x;
        }
    } else {
        fling_vx_px_per_sec_ = soft_wrap_ ? 0.0 : (fling_vx_px_per_sec_ * decay_x);
    }

    if (std::abs(fling_vy_px_per_sec_) < min_stop_v) {
        fling_vy_px_per_sec_ = 0.0;
    }
    if (std::abs(fling_vx_px_per_sec_) < min_stop_v) {
        fling_vx_px_per_sec_ = 0.0;
    }

    if (fling_vy_px_per_sec_ == 0.0 && fling_vx_px_per_sec_ == 0.0) {
        fling_active_ = false;
        return false;
    }
    return true;
}

void CodeDisplayCanvas::OnVSyncFrame(long long /*timestamp*/) {
    vsync_requested_.store(false);
    ViewportEvent scroll_ev;
    bool emit_scroll = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stop_worker_ || !native_window_ || width_px_ == 0 || height_px_ == 0) {
            return;
        }
        bool keep_animating = false;
        if (fling_active_ || spring_active_) {
            auto now = Clock::now();
            double dt_sec = std::chrono::duration<double>(now - last_fling_tick_).count();
            last_fling_tick_ = now;
            bool keep_flinging = false;
            if (fling_active_) {
                keep_flinging = StepFlingLocked(dt_sec);
            }
            bool keep_springing = false;
            if (spring_active_) {
                keep_springing = StepSpringLocked(dt_sec);
            }
            keep_animating = keep_flinging || keep_springing;
            if (!keep_animating) {
                last_emitted_top_line_ = top_line_idx_;
                last_scroll_event_emit_ = now;
                scroll_ev = BuildScrollStateEventLocked();
                emit_scroll = true;
            } else if (top_line_idx_ != last_emitted_top_line_) {
                const double since_ms =
                    std::chrono::duration<double, std::milli>(now - last_scroll_event_emit_).count();
                if (since_ms >= 100.0) {
                    last_emitted_top_line_ = top_line_idx_;
                    last_scroll_event_emit_ = now;
                    scroll_ev = BuildScrollStateEventLocked();
                    emit_scroll = true;
                }
            }
        }
        RenderFrameLocked();
        if (keep_animating) {
            RequestVSyncLocked();
        }
    }
    if (emit_scroll) {
        EmitEvent(scroll_ev);
    }
}

std::string CodeDisplayCanvas::BuildStateSummaryJsonLocked(bool ok) const {
    uint32_t total_lines = doc_ ? doc_->TotalLines() : 0;
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"docKey\":" << json::QuoteJsonString(doc_key_)
        << ",\"totalLines\":" << total_lines
        << ",\"topPhysicalLine\":" << (top_line_idx_ + 1)
        << ",\"topLineSubPx\":" << top_line_sub_px_
        << ",\"scrollXPx\":" << scroll_x_px_
        << ",\"activeLine\":" << (active_line_idx_ + 1)
        << ",\"softWrap\":" << (soft_wrap_ ? "true" : "false")
        << ",\"fontSizeFp\":" << font_size_fp_
        << ",\"isDarkTheme\":" << (is_dark_theme_ ? "true" : "false")
        << ",\"densityPxPerVp\":" << density_px_per_vp_
        << "}";
    return oss.str();
}

ViewportEvent CodeDisplayCanvas::BuildScrollStateEventLocked() const {
    ViewportEvent ev;
    ev.type = "SCROLL_STATE";
    ev.pane_id = pane_id_;
    ev.doc_key = doc_key_;
    ev.font_size_fp = font_size_fp_;
    ev.top_physical_line = top_line_idx_ + 1;
    ev.top_line_sub_px = top_line_sub_px_;
    ev.scroll_x_px = scroll_x_px_;
    ev.active_line = static_cast<uint32_t>(std::max(0, active_line_idx_)) + 1;
    return ev;
}

std::string CodeDisplayCanvas::BindDocument(
    const std::string& doc_key,
    uint32_t top_physical_line_1based,
    double top_line_sub_px,
    double scroll_x_px,
    uint32_t active_line_1based,
    bool soft_wrap,
    double font_size_fp,
    bool is_dark_theme,
    double density_px_per_vp) {
    auto doc = text::DocumentBufferRegistry::Instance().GetDocument(doc_key);
    std::lock_guard<std::mutex> lock(mutex_);
    StopFlingLocked();
    ResetOverscrollLocked();
    max_measured_line_width_px_ = 0.0;
    doc_ = doc;
    doc_key_ = doc_key;
    soft_wrap_ = soft_wrap;
    is_dark_theme_ = is_dark_theme;
    font_size_fp_ = font_size_fp;
    density_px_per_vp_ = density_px_per_vp;
    UpdateFontMetricsLocked();
    UpdateGutterWidthLocked();

    top_line_idx_ = (top_physical_line_1based > 0) ? (top_physical_line_1based - 1) : 0;
    top_line_sub_px_ = std::max(0.0, top_line_sub_px);
    scroll_x_px_ = std::max(0.0, scroll_x_px);
    active_line_idx_ = static_cast<int32_t>((active_line_1based > 0) ? (active_line_1based - 1) : 0);
    if (doc_ && doc_->TotalLines() > 0) {
        active_line_idx_ = std::min(active_line_idx_, static_cast<int32_t>(doc_->TotalLines() - 1));
    } else {
        active_line_idx_ = 0;
    }

    highlighted_token_.clear();
    has_selection_ = false;
    has_bracket_highlight_ = false;
    visible_lines_.clear();
    SyncSyntaxAndFoldMapLocked();
    ClampScrollLocked();
    state_mutation_seq_++;
    last_emitted_top_line_ = top_line_idx_;
    last_scroll_event_emit_ = Clock::now();
    RequestVSyncLocked();
    return BuildStateSummaryJsonLocked(doc_ != nullptr);
}

std::string CodeDisplayCanvas::SetConfig(
    bool soft_wrap,
    double font_size_fp,
    bool is_dark_theme,
    double density_px_per_vp) {
    std::lock_guard<std::mutex> lock(mutex_);
    double old_font_fp = font_size_fp_;
    bool old_wrap = soft_wrap_;
    soft_wrap_ = soft_wrap;
    is_dark_theme_ = is_dark_theme;
    font_size_fp_ = font_size_fp;
    density_px_per_vp_ = density_px_per_vp;
    UpdateFontMetricsLocked();
    UpdateGutterWidthLocked();

    // Preserve top physical line anchor cleanly across font size / wrap toggles.
    if (std::abs(font_size_fp_ - old_font_fp) > 0.01 || soft_wrap_ != old_wrap) {
        StopFlingLocked();
        ResetOverscrollLocked();
        max_measured_line_width_px_ = 0.0;
        top_line_sub_px_ = 0.0;
    }
    ClampScrollLocked();
    state_mutation_seq_++;
    RequestVSyncLocked();
    return BuildStateSummaryJsonLocked(doc_ != nullptr);
}

double CodeDisplayCanvas::GetLineRowHeightLocked(uint32_t line_idx, double code_viewport_w) {
    CachedLineTypography* cached = GetOrBuildCachedLineLocked(line_idx, code_viewport_w);
    if (cached) {
        return std::ceil(cached->row_height_px);
    }
    return std::ceil(std::max(16.0, font_size_px_ * 1.35));
}

void CodeDisplayCanvas::ScrollVerticalLocked(double delta_y_px) {
    if (!doc_ || doc_->TotalLines() == 0 || std::abs(delta_y_px) < 1e-6) {
        return;
    }
    const uint32_t vis_count = fold_map_.TotalPhysicalLines() == doc_->TotalLines()
                                   ? std::max<uint32_t>(1, fold_map_.VisibleRowCount())
                                   : doc_->TotalLines();
    const bool has_folds = (fold_map_.TotalPhysicalLines() == doc_->TotalLines() &&
                            !fold_map_.CollapsedRanges().empty());
    const double approx_h = std::ceil(std::max(16.0, font_size_px_ * 1.35));
    double code_viewport_w = std::max(80.0, static_cast<double>(width_px_) - gutter_width_px_ - 16.0);

    uint32_t cur_vis = has_folds ? fold_map_.PhysicalLine0ToVisibleRow(top_line_idx_) : top_line_idx_;

    // O(1)/O(log K) fast path for large jumps in non-wrapped mode or huge flings.
    if (!soft_wrap_ && std::abs(delta_y_px) > approx_h * 32.0) {
        int64_t row_delta = static_cast<int64_t>(delta_y_px / approx_h);
        int64_t next_vis = std::clamp<int64_t>(
            static_cast<int64_t>(cur_vis) + row_delta, 0, static_cast<int64_t>(vis_count - 1));
        cur_vis = static_cast<uint32_t>(next_vis);
        top_line_idx_ = has_folds ? fold_map_.VisibleRowToPhysicalLine0(cur_vis) : cur_vis;
        delta_y_px -= static_cast<double>(row_delta) * approx_h;
    }

    top_line_sub_px_ += delta_y_px;
    uint32_t guard = 0;
    while (top_line_sub_px_ > 0.0 && guard++ < 512) {
        double row_h = GetLineRowHeightLocked(top_line_idx_, code_viewport_w);
        if (top_line_sub_px_ < row_h) {
            break;
        }
        if (cur_vis + 1 >= vis_count) {
            top_line_sub_px_ = 0.0;
            break;
        }
        top_line_sub_px_ -= row_h;
        cur_vis++;
        top_line_idx_ = has_folds ? fold_map_.VisibleRowToPhysicalLine0(cur_vis) : cur_vis;
    }
    guard = 0;
    while (top_line_sub_px_ < 0.0 && guard++ < 512) {
        if (cur_vis == 0) {
            top_line_sub_px_ = 0.0;
            break;
        }
        cur_vis--;
        top_line_idx_ = has_folds ? fold_map_.VisibleRowToPhysicalLine0(cur_vis) : cur_vis;
        double prev_h = GetLineRowHeightLocked(top_line_idx_, code_viewport_w);
        top_line_sub_px_ += prev_h;
    }
    ClampScrollLocked();
}

std::string CodeDisplayCanvas::ScrollByDelta(double delta_x_px, double delta_y_px) {
    ViewportEvent scroll_ev;
    bool emit_scroll = false;
    std::string summary;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Wheel / keyboard scroll must stop immediately with zero inertia
        StopFlingLocked();
        ResetOverscrollLocked();
        if (!soft_wrap_) {
            ScrollHorizontalWithOverflowLocked(delta_x_px);
        }
        ScrollVerticalWithOverflowLocked(delta_y_px);
        RequestVSyncLocked();
        if (top_line_idx_ != last_emitted_top_line_ || std::abs(delta_x_px) > 0.1 || std::abs(delta_y_px) > 0.1) {
            last_emitted_top_line_ = top_line_idx_;
            last_scroll_event_emit_ = Clock::now();
            scroll_ev = BuildScrollStateEventLocked();
            emit_scroll = true;
        }
        summary = BuildStateSummaryJsonLocked(doc_ != nullptr);
    }
    if (emit_scroll) {
        EmitEvent(scroll_ev);
    }
    return summary;
}

void CodeDisplayCanvas::CenterTargetLocked(uint32_t line_idx_0, uint32_t start_col, uint32_t /*end_col*/) {
    if (!doc_ || doc_->TotalLines() == 0) return;
    uint32_t clamped = std::min(line_idx_0, doc_->TotalLines() - 1);
    if (fold_map_.TotalPhysicalLines() == doc_->TotalLines() &&
        fold_map_.UnfoldContainingLine1Based(clamped + 1)) {
        collapsed_by_doc_[doc_key_] = fold_map_.CollapsedRanges();
    }
    active_line_idx_ = static_cast<int32_t>(clamped);

    double approx_h = std::max(16.0, font_size_px_ * 1.35);
    double vp_h = (height_px_ > 0) ? static_cast<double>(height_px_) : 800.0;
    uint32_t half_lines = static_cast<uint32_t>(std::max(1.0, (vp_h * 0.35) / approx_h));
    if (fold_map_.TotalPhysicalLines() == doc_->TotalLines() && !fold_map_.CollapsedRanges().empty()) {
        uint32_t target_vis = fold_map_.PhysicalLine0ToVisibleRow(clamped);
        uint32_t top_vis = (target_vis > half_lines) ? (target_vis - half_lines) : 0;
        top_line_idx_ = fold_map_.VisibleRowToPhysicalLine0(top_vis);
    } else {
        top_line_idx_ = (clamped > half_lines) ? (clamped - half_lines) : 0;
    }
    top_line_sub_px_ = 0.0;

    if (!soft_wrap_) {
        double code_viewport_w = std::max(80.0, static_cast<double>(width_px_) - gutter_width_px_ - 16.0);
        double approx_char_w = std::max(4.0, font_size_px_ * 0.6);
        double est_x = static_cast<double>(start_col) * approx_char_w;
        if (est_x < scroll_x_px_ || est_x > scroll_x_px_ + code_viewport_w - 64.0) {
            scroll_x_px_ = std::max(0.0, est_x - code_viewport_w * 0.3);
        }
    }
    ClampScrollLocked();
    state_mutation_seq_++;
}

std::string CodeDisplayCanvas::GotoLine(uint32_t line_1based) {
    return GotoLineAndCol(line_1based, 0);
}

std::string CodeDisplayCanvas::GotoLineAndCol(uint32_t line_1based, uint32_t col_0based) {
    ViewportEvent scroll_ev;
    bool emit_scroll = false;
    std::string summary;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        StopFlingLocked();
        ResetOverscrollLocked();
        if (!doc_ || doc_->TotalLines() == 0) {
            return BuildStateSummaryJsonLocked(false);
        }
        uint32_t line_0 = (line_1based > 0) ? (line_1based - 1) : 0;
        CenterTargetLocked(line_0, col_0based, col_0based);
        last_emitted_top_line_ = top_line_idx_;
        last_scroll_event_emit_ = Clock::now();
        scroll_ev = BuildScrollStateEventLocked();
        emit_scroll = true;
        RequestVSyncLocked();
        summary = BuildStateSummaryJsonLocked(true);
    }
    if (emit_scroll) {
        EmitEvent(scroll_ev);
    }
    return summary;
}

std::string CodeDisplayCanvas::GetSelectionText() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return ExtractSelectedTextLocked();
}

void CodeDisplayCanvas::ClearSelection() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (has_selection_) {
        has_selection_ = false;
        state_mutation_seq_++;
        RequestVSyncLocked();
    }
}

std::string CodeDisplayCanvas::CurrentDocKey() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return doc_key_;
}

void CodeDisplayCanvas::CenterMatchIfCurrent(
    const std::string& doc_key,
    uint32_t line_idx_0based,
    uint32_t start_char_col,
    uint32_t end_char_col) {
    ViewportEvent scroll_ev;
    bool emit_scroll = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (doc_key != doc_key_ || !doc_) return;
        StopFlingLocked();
        ResetOverscrollLocked();
        CenterTargetLocked(line_idx_0based, start_char_col, end_char_col);
        last_emitted_top_line_ = top_line_idx_;
        last_scroll_event_emit_ = Clock::now();
        scroll_ev = BuildScrollStateEventLocked();
        emit_scroll = true;
        RequestVSyncLocked();
    }
    if (emit_scroll) {
        EmitEvent(scroll_ev);
    }
}

void CodeDisplayCanvas::RefreshIfCurrent(const std::string& doc_key) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (doc_key == doc_key_ && doc_) {
        state_mutation_seq_++;
        RequestVSyncLocked();
    }
}

void CodeDisplayCanvas::InvalidateDocumentEpoch(uint64_t doc_epoch) {
    std::lock_guard<std::mutex> lock(mutex_);
    typo_cache_.EraseIf([doc_epoch](const LineTypoCacheKey& k) {
        return k.doc_epoch == doc_epoch;
    });
    state_mutation_seq_++;
}

void CodeDisplayCanvas::SyncSyntaxAndFoldMapLocked() {
    foldable_ranges_.clear();
    if (!doc_) {
        fold_map_.Reset(0, {});
        return;
    }
    auto syntax = doc_->GetParsedSyntax();
    if (syntax) {
        foldable_ranges_ = syntax->fold_ranges;
    }
    std::vector<FoldRange> saved;
    auto it = collapsed_by_doc_.find(doc_key_);
    if (it != collapsed_by_doc_.end()) {
        saved = it->second;
    }
    fold_map_.Reset(doc_->TotalLines(), saved);
    if (it != collapsed_by_doc_.end()) {
        it->second = fold_map_.CollapsedRanges();
    }
}

const FoldRange* CodeDisplayCanvas::FindFoldableRangeLocked(uint32_t start_line_1based) const {
    auto it = std::lower_bound(
        foldable_ranges_.begin(),
        foldable_ranges_.end(),
        start_line_1based,
        [](const FoldRange& r, uint32_t s) {
            return r.start_line < s;
        });
    if (it != foldable_ranges_.end() && it->start_line == start_line_1based) {
        return &(*it);
    }
    return nullptr;
}

bool CodeDisplayCanvas::ToggleFoldLocked(uint32_t start_line_1based, std::vector<FoldRange>& out_collapsed) {
    out_collapsed.clear();
    if (!doc_ || doc_->TotalLines() == 0) return false;
    const FoldRange* foldable = FindFoldableRangeLocked(start_line_1based);
    std::vector<FoldRange> cur = fold_map_.CollapsedRanges();
    bool erased = false;
    for (auto it = cur.begin(); it != cur.end();) {
        if (it->start_line == start_line_1based) {
            it = cur.erase(it);
            erased = true;
        } else {
            ++it;
        }
    }
    if (!erased) {
        if (!foldable) {
            out_collapsed = fold_map_.CollapsedRanges();
            return false;
        }
        cur.push_back(*foldable);
    }
    fold_map_.Reset(doc_->TotalLines(), cur);
    collapsed_by_doc_[doc_key_] = fold_map_.CollapsedRanges();
    out_collapsed = fold_map_.CollapsedRanges();
    ClampScrollLocked();
    state_mutation_seq_++;
    return true;
}

std::string CodeDisplayCanvas::BuildFoldResultJsonLocked(bool ok, const std::vector<FoldRange>& collapsed) const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false") << ",\"collapsedRanges\":[";
    for (size_t i = 0; i < collapsed.size(); ++i) {
        if (i > 0) oss << ',';
        oss << "{\"startLine\":" << collapsed[i].start_line
            << ",\"endLine\":" << collapsed[i].end_line << "}";
    }
    oss << "]}";
    return oss.str();
}

void CodeDisplayCanvas::UpdateBracketHighlightLocked(uint32_t line_idx_0, uint32_t char_col_0) {
    const bool prev_has = has_bracket_highlight_;
    const TextPos prev_primary = bracket_primary_;
    const TextPos prev_partner = bracket_partner_;
    const bool prev_matched = bracket_is_matched_;

    has_bracket_highlight_ = false;
    if (doc_) {
        auto syntax = doc_->GetParsedSyntax();
        if (syntax && !syntax->bracket_matches.empty()) {
            auto find_at = [&](uint32_t l, uint32_t c, uint32_t& out_c, parser::BracketMatchEntry& out_entry) -> bool {
                auto it = syntax->bracket_matches.find(parser::PackBracketPosKey(l, c));
                if (it != syntax->bracket_matches.end()) {
                    out_c = c;
                    out_entry = it->second;
                    return true;
                }
                return false;
            };

            uint32_t matched_col = 0;
            parser::BracketMatchEntry entry;
            bool found = find_at(line_idx_0, char_col_0, matched_col, entry);
            if (!found && char_col_0 > 0) {
                found = find_at(line_idx_0, char_col_0 - 1, matched_col, entry);
            }
            if (found) {
                has_bracket_highlight_ = true;
                bracket_primary_ = {line_idx_0, matched_col};
                bracket_is_matched_ = entry.is_matched;
                bracket_partner_ = {entry.partner_line, entry.partner_col};
            }
        }
    }

    if (prev_has != has_bracket_highlight_ ||
        (has_bracket_highlight_ &&
         (!(prev_primary == bracket_primary_) ||
          !(prev_partner == bracket_partner_) ||
          prev_matched != bracket_is_matched_))) {
        state_mutation_seq_++;
    }
}

bool CodeDisplayCanvas::TryHandleFoldChevronTapLocked(double x_px, double y_px, ViewportEvent& out_ev) {
    double min_x = std::min(gutter_width_px_ - 32.0, gutter_width_px_ - chevron_reserve_px_);
    if (x_px < min_x || x_px > gutter_width_px_ + 8.0) {
        return false;
    }
    if (visible_lines_.empty() || !doc_ || doc_->TotalLines() == 0) {
        return false;
    }
    const VisibleLineEntry* target = nullptr;
    for (const auto& entry : visible_lines_) {
        if (y_px >= entry.top_y && y_px < entry.top_y + entry.height) {
            target = &entry;
            break;
        }
    }
    if (!target) return false;

    uint32_t line_1based = target->line_idx + 1;
    std::vector<FoldRange> collapsed;
    if (!ToggleFoldLocked(line_1based, collapsed)) {
        return false;
    }
    RequestVSyncLocked();
    out_ev = ViewportEvent{};
    out_ev.type = "FOLD_CHANGED";
    out_ev.pane_id = pane_id_;
    out_ev.doc_key = doc_key_;
    out_ev.has_collapsed_ranges = true;
    out_ev.collapsed_ranges = std::move(collapsed);
    return true;
}

void CodeDisplayCanvas::NotifySyntaxUpdated(const std::string& doc_key) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (doc_key != doc_key_ || !doc_) return;
    SyncSyntaxAndFoldMapLocked();
    ClampScrollLocked();
    state_mutation_seq_++;
    RequestVSyncLocked();
}

std::string CodeDisplayCanvas::ToggleFoldAtLine(const std::string& doc_key, uint32_t start_line_1based) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (doc_key != doc_key_ || !doc_) {
        auto it = collapsed_by_doc_.find(doc_key);
        return BuildFoldResultJsonLocked(false, it != collapsed_by_doc_.end() ? it->second : std::vector<FoldRange>{});
    }
    std::vector<FoldRange> collapsed;
    ToggleFoldLocked(start_line_1based, collapsed);
    state_mutation_seq_++;
    RequestVSyncLocked();
    return BuildFoldResultJsonLocked(true, collapsed);
}

std::string CodeDisplayCanvas::SetCollapsedRanges(const std::string& doc_key, const std::string& ranges_json) {
    std::vector<FoldRange> parsed;
    // Parse [{"startLine":N,"endLine":M}, ...] cleanly
    size_t i = 0;
    while (i < ranges_json.size()) {
        size_t obj_s = ranges_json.find('{', i);
        if (obj_s == std::string::npos) break;
        size_t obj_e = ranges_json.find('}', obj_s);
        if (obj_e == std::string::npos) break;
        std::string obj = ranges_json.substr(obj_s, obj_e - obj_s + 1);
        auto extract_num = [&](const char* key) -> uint32_t {
            std::string pat = std::string("\"") + key + "\"";
            size_t kpos = obj.find(pat);
            if (kpos == std::string::npos) return 0;
            size_t cpos = obj.find(':', kpos + pat.size());
            if (cpos == std::string::npos) return 0;
            size_t p = cpos + 1;
            while (p < obj.size() && (obj[p] == ' ' || obj[p] == '\t')) p++;
            uint32_t val = 0;
            while (p < obj.size() && obj[p] >= '0' && obj[p] <= '9') {
                val = val * 10U + static_cast<uint32_t>(obj[p] - '0');
                p++;
            }
            return val;
        };
        uint32_t sl = extract_num("startLine");
        uint32_t el = extract_num("endLine");
        if (sl >= 1 && el > sl) {
            parsed.push_back(FoldRange{sl, el});
        }
        i = obj_e + 1;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (doc_key == doc_key_ && doc_) {
        fold_map_.Reset(doc_->TotalLines(), parsed);
        collapsed_by_doc_[doc_key] = fold_map_.CollapsedRanges();
        ClampScrollLocked();
        state_mutation_seq_++;
        RequestVSyncLocked();
        return BuildFoldResultJsonLocked(true, fold_map_.CollapsedRanges());
    }
    auto doc_ptr = text::DocumentBufferRegistry::Instance().GetDocument(doc_key);
    if (doc_ptr) {
        FoldProjectionMap tmp;
        tmp.Reset(doc_ptr->TotalLines(), parsed);
        collapsed_by_doc_[doc_key] = tmp.CollapsedRanges();
        return BuildFoldResultJsonLocked(true, tmp.CollapsedRanges());
    }
    collapsed_by_doc_[doc_key] = parsed;
    return BuildFoldResultJsonLocked(true, parsed);
}

std::string CodeDisplayCanvas::ExpandOrCollapseAll(const std::string& doc_key, bool collapse_all) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (doc_key != doc_key_ || !doc_) {
        if (!collapse_all) {
            collapsed_by_doc_.erase(doc_key);
        }
        auto it = collapsed_by_doc_.find(doc_key);
        return BuildFoldResultJsonLocked(doc_key == doc_key_, it != collapsed_by_doc_.end() ? it->second : std::vector<FoldRange>{});
    }
    if (collapse_all) {
        fold_map_.Reset(doc_->TotalLines(), foldable_ranges_);
    } else {
        fold_map_.Reset(doc_->TotalLines(), {});
    }
    collapsed_by_doc_[doc_key_] = fold_map_.CollapsedRanges();
    ClampScrollLocked();
    state_mutation_seq_++;
    RequestVSyncLocked();
    return BuildFoldResultJsonLocked(true, fold_map_.CollapsedRanges());
}

void CodeDisplayCanvas::ClearFoldStateForDoc(const std::string& doc_key) {
    std::lock_guard<std::mutex> lock(mutex_);
    collapsed_by_doc_.erase(doc_key);
    if (doc_key == doc_key_) {
        foldable_ranges_.clear();
        fold_map_.Reset(0, {});
        has_bracket_highlight_ = false;
        state_mutation_seq_++;
    }
}

void CodeDisplayCanvas::ClearFoldStateByPrefix(const std::string& prefix) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = collapsed_by_doc_.begin(); it != collapsed_by_doc_.end();) {
        if (prefix.empty() || it->first.rfind(prefix, 0) == 0) {
            it = collapsed_by_doc_.erase(it);
        } else {
            ++it;
        }
    }
    if (prefix.empty() || doc_key_.rfind(prefix, 0) == 0) {
        foldable_ranges_.clear();
        fold_map_.Reset(0, {});
        has_bracket_highlight_ = false;
        state_mutation_seq_++;
    }
}

void CodeDisplayCanvas::SetGitGutterMarkers(const std::string& doc_key, const std::string& markers_json) {
    std::vector<GitGutterMarker> parsed;
    size_t i = 0;
    while (i < markers_json.size()) {
        size_t obj_s = markers_json.find('{', i);
        if (obj_s == std::string::npos) break;
        size_t obj_e = markers_json.find('}', obj_s);
        if (obj_e == std::string::npos) break;
        std::string obj = markers_json.substr(obj_s, obj_e - obj_s + 1);

        auto extract_str = [&](const char* key, std::string& out_val) -> bool {
            std::string pat = std::string("\"") + key + "\"";
            size_t kpos = obj.find(pat);
            if (kpos == std::string::npos) return false;
            size_t cpos = obj.find(':', kpos + pat.size());
            if (cpos == std::string::npos) return false;
            size_t p = cpos + 1;
            while (p < obj.size() && (obj[p] == ' ' || obj[p] == '\t' || obj[p] == '\r' || obj[p] == '\n')) p++;
            if (p >= obj.size() || obj[p] != '"') return false;
            p++;
            size_t end_q = obj.find('"', p);
            if (end_q == std::string::npos) return false;
            out_val = obj.substr(p, end_q - p);
            return true;
        };

        auto extract_u32 = [&](const char* key, uint32_t& out_val) -> bool {
            std::string pat = std::string("\"") + key + "\"";
            size_t kpos = obj.find(pat);
            if (kpos == std::string::npos) return false;
            size_t cpos = obj.find(':', kpos + pat.size());
            if (cpos == std::string::npos) return false;
            size_t p = cpos + 1;
            while (p < obj.size() && (obj[p] == ' ' || obj[p] == '\t' || obj[p] == '\r' || obj[p] == '\n')) p++;
            if (p >= obj.size() || obj[p] < '0' || obj[p] > '9') return false;
            uint64_t val = 0;
            while (p < obj.size() && obj[p] >= '0' && obj[p] <= '9') {
                val = val * 10ULL + static_cast<uint64_t>(obj[p] - '0');
                if (val > 0xFFFFFFFFULL) val = 0xFFFFFFFFULL;
                p++;
            }
            out_val = static_cast<uint32_t>(val);
            return true;
        };

        std::string kind_str;
        uint32_t sl = 0;
        uint32_t el = 0;
        if (extract_str("kind", kind_str) && extract_u32("startLine", sl)) {
            bool has_el = extract_u32("endLine", el);
            if (kind_str == "ADD") {
                if (sl >= 1) {
                    if (!has_el || el < sl) el = sl;
                    parsed.push_back(GitGutterMarker{GitMarkerKind::ADD, sl, el});
                }
            } else if (kind_str == "MOD") {
                if (sl >= 1) {
                    if (!has_el || el < sl) el = sl;
                    parsed.push_back(GitGutterMarker{GitMarkerKind::MOD, sl, el});
                }
            } else if (kind_str == "DEL") {
                if (!has_el) el = sl;
                parsed.push_back(GitGutterMarker{GitMarkerKind::DEL, sl, el});
            }
        }
        i = obj_e + 1;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (parsed.empty()) {
        git_markers_by_doc_.erase(doc_key);
    } else {
        git_markers_by_doc_[doc_key] = std::move(parsed);
    }
    if (doc_key == doc_key_) {
        state_mutation_seq_++;
        RequestVSyncLocked();
    }
}

void CodeDisplayCanvas::ClearGitGutterMarkersForDoc(const std::string& doc_key) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool erased = (git_markers_by_doc_.erase(doc_key) > 0);
    if (erased && doc_key == doc_key_) {
        state_mutation_seq_++;
        RequestVSyncLocked();
    }
}

void CodeDisplayCanvas::ClearGitGutterMarkersByPrefix(const std::string& prefix) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool changed_cur = false;
    for (auto it = git_markers_by_doc_.begin(); it != git_markers_by_doc_.end();) {
        if (prefix.empty() || it->first.rfind(prefix, 0) == 0) {
            if (it->first == doc_key_) {
                changed_cur = true;
            }
            it = git_markers_by_doc_.erase(it);
        } else {
            ++it;
        }
    }
    if (changed_cur) {
        state_mutation_seq_++;
        RequestVSyncLocked();
    }
}

void CodeDisplayCanvas::OnSurfaceCreated(OH_NativeXComponent* component, void* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    xcomp_ = component;
    native_window_ = window;
    UnmapAllBuffersLocked();
    last_shadow_state_.valid = false;
    last_shadow_state_.line_y_entries.clear();
    ApplyHighRefreshRateLocked();
    OH_NativeXComponent_GetXComponentSize(component, window, &width_px_, &height_px_);
    if (native_window_ && width_px_ > 0 && height_px_ > 0) {
        auto* nw = static_cast<OHNativeWindow*>(native_window_);
        OH_NativeWindow_NativeWindowHandleOpt(nw, SET_USAGE,
            NATIVEBUFFER_USAGE_CPU_READ | NATIVEBUFFER_USAGE_CPU_WRITE | NATIVEBUFFER_USAGE_MEM_DMA);
        OH_NativeWindow_NativeWindowHandleOpt(nw, SET_FORMAT, NATIVEBUFFER_PIXEL_FMT_RGBA_8888);
        OH_NativeWindow_NativeWindowHandleOpt(nw, SET_BUFFER_GEOMETRY,
            static_cast<int32_t>(width_px_), static_cast<int32_t>(height_px_));
    }
    RenderFrameLocked();
}

void CodeDisplayCanvas::OnSurfaceChanged(OH_NativeXComponent* component, void* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    xcomp_ = component;
    native_window_ = window;
    UnmapAllBuffersLocked();
    last_shadow_state_.valid = false;
    last_shadow_state_.line_y_entries.clear();
    OH_NativeXComponent_GetXComponentSize(component, window, &width_px_, &height_px_);
    if (native_window_ && width_px_ > 0 && height_px_ > 0) {
        auto* nw = static_cast<OHNativeWindow*>(native_window_);
        OH_NativeWindow_NativeWindowHandleOpt(nw, SET_BUFFER_GEOMETRY,
            static_cast<int32_t>(width_px_), static_cast<int32_t>(height_px_));
    }
    RenderFrameLocked();
}

void CodeDisplayCanvas::OnSurfaceDestroyed(OH_NativeXComponent* component, void* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (window == native_window_) {
        StopFlingLocked();
        ResetOverscrollLocked();
        UnmapAllBuffersLocked();
        DestroyShadowBufferLocked();
        native_window_ = nullptr;
        width_px_ = 0;
        height_px_ = 0;
        if (component && component == xcomp_) {
            xcomp_ = nullptr;
        }
    }
}

CachedLineTypography* CodeDisplayCanvas::GetOrBuildCachedLineLocked(
    uint32_t line_idx,
    double code_viewport_w) {
    if (!doc_ || line_idx >= doc_->TotalLines()) {
        return nullptr;
    }

    const bool lite_plain = doc_->IsLargeLiteMode();
    const uint64_t syn_epoch = doc_->SyntaxEpoch();
    const uint32_t font_half_step = static_cast<uint32_t>(std::llround(font_size_px_ * 2.0));
    const uint32_t wrap_bucket = soft_wrap_ ? static_cast<uint32_t>(std::llround(code_viewport_w)) : 0U;

    // Peek raw line only when computing bucket or building on cache miss.
    // For lines <= 4096 bytes or soft_wrap_ == true, h_window_bucket is always 0.
    // Check bucket 0 first if scroll_x_px_ == 0 to avoid extra GetLineUtf8 on cache hit!
    uint32_t approx_col = (!soft_wrap_ && scroll_x_px_ > 0.0)
                              ? static_cast<uint32_t>(scroll_x_px_ / std::max(4.0, font_size_px_ * 0.6))
                              : 0U;
    uint32_t desired_bucket = (approx_col > 192U) ? ((approx_col - 128U) / 256U) : 0U;

    // Fast cache lookup for normal lines (h_window_bucket == 0)
    LineTypoCacheKey key0{
        doc_->DocEpoch(), syn_epoch, line_idx, font_half_step, wrap_bucket,
        is_dark_theme_, lite_plain, 0U
    };
    if (desired_bucket == 0) {
        if (auto* hit = typo_cache_.Get(key0)) {
            if (hit->line_max_width_px > max_measured_line_width_px_) {
                max_measured_line_width_px_ = hit->line_max_width_px;
            }
            return hit;
        }
    }

    std::string raw_line = doc_->GetLineUtf8(line_idx);
    uint32_t actual_bucket = (!soft_wrap_ && raw_line.size() > 4096) ? desired_bucket : 0U;
    LineTypoCacheKey key = key0;
    key.h_window_bucket = actual_bucket;
    if (auto* hit = typo_cache_.Get(key)) {
        if (hit->line_max_width_px > max_measured_line_width_px_) {
            max_measured_line_width_px_ = hit->line_max_width_px;
        }
        return hit;
    }

    static OH_Drawing_FontCollection* shared_fc = OH_Drawing_CreateSharedFontCollection();
    const ThemeColors& pal = GetPalette(is_dark_theme_);

    CachedLineTypography entry;
    double layout_w = soft_wrap_ ? std::max(80.0, code_viewport_w) : 200000.0;
    size_t slice_s_byte = 0;
    size_t slice_e_byte = raw_line.size();
    uint32_t slice_s_vcol = 0;

    if (!soft_wrap_ && raw_line.size() > 4096) {
        LineSliceWindow win = ComputeHorizontalSliceWindow(raw_line, actual_bucket, 4096);
        slice_s_byte = win.start_byte;
        slice_e_byte = win.end_byte;
        slice_s_vcol = win.start_visual_col;
        entry.window_start_char_col = win.start_char_col;
        entry.window_end_char_col = win.end_char_col;
        if (win.start_byte > 0) {
            text::ExpandedLineMapping prefix_map =
                text::BuildExpandedLineMapping(raw_line.data(), win.start_byte, 4, 0);
            entry.window_prefix_px = MeasureExpandedPrefixWidth(shared_fc, prefix_map.expanded_utf8, font_size_px_);
        }
        entry.mapping = text::BuildExpandedLineMapping(
            raw_line.data() + win.start_byte,
            win.end_byte - win.start_byte,
            4,
            win.start_visual_col);
    } else {
        entry.window_start_char_col = 0;
        entry.mapping = text::BuildExpandedLineMapping(raw_line.data(), raw_line.size(), 4, 0);
        entry.window_end_char_col = entry.mapping.total_raw_chars;
    }

    const std::vector<parser::LineTokenSpan>* line_spans = nullptr;
    auto syntax = (!lite_plain && raw_line.size() <= 10000) ? doc_->GetParsedSyntax() : nullptr;
    if (syntax && line_idx < syntax->line_tokens.size()) {
        line_spans = &syntax->line_tokens[line_idx];
    }

    entry.code_typo = BuildCodeLineTypography(
        shared_fc, raw_line, slice_s_byte, slice_e_byte, slice_s_vcol,
        entry.mapping.expanded_utf8, line_spans, font_size_px_, layout_w, lite_plain, pal);
    entry.gutter_typo = BuildGutterLineTypography(
        shared_fc, line_idx + 1, font_size_px_, gutter_width_px_ - chevron_reserve_px_ - 6.0, pal.gutter_text);
    entry.row_height_px = std::ceil(std::max(font_size_px_ * 1.35, OH_Drawing_TypographyGetHeight(entry.code_typo)));
    double intrinsic_w = OH_Drawing_TypographyGetMaxIntrinsicWidth(entry.code_typo);
    double tail_est_w = (!soft_wrap_ && slice_e_byte < raw_line.size())
                            ? static_cast<double>(raw_line.size() - slice_e_byte) * font_size_px_ * 0.6
                            : 0.0;
    entry.line_max_width_px = entry.window_prefix_px + intrinsic_w + tail_est_w;
    if (entry.line_max_width_px > max_measured_line_width_px_) {
        max_measured_line_width_px_ = entry.line_max_width_px;
    }

    return typo_cache_.Put(key, std::move(entry));
}

void CodeDisplayCanvas::RenderFrameLocked() {
    if (!native_window_ || width_px_ == 0 || height_px_ == 0) {
        return;
    }

    auto t0 = Clock::now();
    const uint32_t target_w = static_cast<uint32_t>(width_px_);
    const uint32_t target_h = static_cast<uint32_t>(height_px_);
    if (!EnsureShadowBufferLocked(target_w, target_h)) {
        return;
    }

    const ThemeColors& pal = GetPalette(is_dark_theme_);
    UpdateGutterWidthLocked();

    static OH_Drawing_FontCollection* shared_fc = OH_Drawing_CreateSharedFontCollection();
    EnsureCachedChevronsLocked(shared_fc);

    struct PlannedLine {
        uint32_t line_idx = 0;
        int32_t top_y_px = 0;
        int32_t row_h_px = 0;
        uint32_t window_start_char_col = 0;
        double window_prefix_px = 0.0;
    };

    const bool has_doc = (doc_ && doc_->TotalLines() > 0);
    const uint64_t cur_doc_epoch = has_doc ? doc_->DocEpoch() : 0ULL;
    const uint64_t cur_syn_epoch = has_doc ? doc_->SyntaxEpoch() : 0ULL;
    const double code_x_base = gutter_width_px_ + 8.0;
    const double code_viewport_w = std::max(80.0, static_cast<double>(shadow_width_) - code_x_base - 8.0);
    const TextPos sel_min = std::min(sel_anchor_, sel_focus_);
    const TextPos sel_max = std::max(sel_anchor_, sel_focus_);

    search_nav::SearchViewportSnapshot search_snap;
    const std::vector<GitGutterMarker>* git_markers = nullptr;
    std::vector<PlannedLine> planned_lines;

    if (has_doc) {
        const uint32_t total_lines = doc_->TotalLines();
        ClampScrollLocked();

        search_snap = search_nav::InFileSearchManager::Instance().GetViewportSnapshot(doc_key_);
        auto git_it = git_markers_by_doc_.find(doc_key_);
        if (git_it != git_markers_by_doc_.end() && !git_it->second.empty()) {
            git_markers = &git_it->second;
        }

        const int32_t vp_h_px = static_cast<int32_t>(shadow_height_);
        const int32_t base_y_px = static_cast<int32_t>(std::llround(-top_line_sub_px_ + overscroll_y_px_));
        const bool use_fold_map = (fold_map_.TotalPhysicalLines() == total_lines &&
                                   !fold_map_.CollapsedRanges().empty());
        const uint32_t vis_total = use_fold_map ? fold_map_.VisibleRowCount() : total_lines;
        const uint32_t start_vis = use_fold_map ? fold_map_.PhysicalLine0ToVisibleRow(top_line_idx_) : top_line_idx_;

        planned_lines.reserve(64);
        int32_t cur_y = base_y_px;
        for (uint32_t vis = start_vis; vis < vis_total && cur_y < vp_h_px; ++vis) {
            uint32_t l = use_fold_map ? fold_map_.VisibleRowToPhysicalLine0(vis) : vis;
            CachedLineTypography* cached = GetOrBuildCachedLineLocked(l, code_viewport_w);
            if (!cached || !cached->code_typo) {
                break;
            }
            const int32_t row_h_px = std::max<int32_t>(1, static_cast<int32_t>(std::ceil(cached->row_height_px)));
            if (cur_y + row_h_px <= 0) {
                cur_y += row_h_px;
                continue;
            }
            planned_lines.push_back(PlannedLine{
                l, cur_y, row_h_px, cached->window_start_char_col, cached->window_prefix_px
            });
            cur_y += row_h_px;
        }
    }

    auto paint_planned_line = [&](const PlannedLine& pl) {
        CachedLineTypography* cached = GetOrBuildCachedLineLocked(pl.line_idx, code_viewport_w);
        if (!cached || !cached->code_typo) {
            return;
        }
        const uint32_t l = pl.line_idx;
        const double cur_y_d = static_cast<double>(pl.top_y_px);
        const float top_f = static_cast<float>(pl.top_y_px);
        const float bot_f = static_cast<float>(pl.top_y_px + pl.row_h_px);
        const bool is_active = (static_cast<int32_t>(l) == active_line_idx_);
        const bool is_foldable = (FindFoldableRangeLocked(l + 1) != nullptr);
        const bool is_collapsed = is_foldable && fold_map_.IsFoldCollapsed1Based(l + 1);

        // Layer 1: Active physical line background bar (across gutter + code area)
        if (is_active) {
            DrawSolidRectLocked(shadow_canvas_, 0.0f, top_f,
                                static_cast<float>(shadow_width_), bot_f, pal.active_line);
            DrawSolidRectLocked(shadow_canvas_, static_cast<float>(gutter_width_px_ - 1.0), top_f,
                                static_cast<float>(gutter_width_px_), bot_f, pal.border);
        }

        // Gutter physical line number printed ONCE at top (soft-wrap continuation rows stay blank!)
        if (is_active) {
            OH_Drawing_Typography* active_g = BuildGutterLineTypography(
                shared_fc, l + 1, font_size_px_, gutter_width_px_ - chevron_reserve_px_ - 6.0, pal.active_gutter_text);
            OH_Drawing_TypographyPaint(active_g, shadow_canvas_, 4.0, cur_y_d);
            OH_Drawing_DestroyTypography(active_g);
        } else if (cached->gutter_typo) {
            OH_Drawing_TypographyPaint(cached->gutter_typo, shadow_canvas_, 4.0, cur_y_d);
        }

        // Cached fold chevron (▾ expanded / ▸ collapsed) on the right side of the gutter
        if (is_foldable) {
            const double chev_x = gutter_width_px_ - chevron_reserve_px_ + 2.0;
            OH_Drawing_Typography* chev_typo = is_collapsed
                ? (is_active ? chevron_collapsed_active_typo_ : chevron_collapsed_typo_)
                : (is_active ? chevron_expanded_active_typo_ : chevron_expanded_typo_);
            if (chev_typo) {
                OH_Drawing_TypographyPaint(chev_typo, shadow_canvas_, chev_x, cur_y_d);
            }
        }

        // Git gutter change markers along right edge of gutter
        if (git_markers) {
            const uint32_t line1 = l + 1;
            const float bar_w = std::max(3.0f, static_cast<float>(density_px_per_vp_));
            const float bar_r = static_cast<float>(gutter_width_px_ - 1.0);
            const float bar_l = std::max(0.0f, bar_r - bar_w);
            const float del_h = std::max(3.0f, static_cast<float>(density_px_per_vp_ * 1.2));
            const float del_l = std::max(0.0f, bar_l - bar_w);

            bool has_add = false;
            bool has_mod = false;
            bool has_del_top = false;
            bool has_del_bottom = false;
            for (const auto& gm : *git_markers) {
                if (gm.kind == GitMarkerKind::ADD) {
                    if (gm.start_line <= line1 && line1 <= gm.end_line) {
                        has_add = true;
                    }
                } else if (gm.kind == GitMarkerKind::MOD) {
                    if (gm.start_line <= line1 && line1 <= gm.end_line) {
                        has_mod = true;
                    }
                } else if (gm.kind == GitMarkerKind::DEL) {
                    if (gm.start_line == 0 && line1 == 1) {
                        has_del_top = true;
                    } else if (gm.start_line == line1) {
                        has_del_bottom = true;
                    }
                }
            }
            if (has_mod) {
                DrawSolidRectLocked(shadow_canvas_, bar_l, top_f, bar_r, bot_f, pal.git_mod);
            } else if (has_add) {
                DrawSolidRectLocked(shadow_canvas_, bar_l, top_f, bar_r, bot_f, pal.git_add);
            }
            if (has_del_top) {
                DrawSolidRectLocked(shadow_canvas_, del_l, top_f, bar_r, top_f + del_h, pal.git_del);
            }
            if (has_del_bottom) {
                const float y_del = bot_f - del_h;
                DrawSolidRectLocked(shadow_canvas_, del_l, y_del, bar_r, bot_f, pal.git_del);
            }
        }

        // Clip code region to the right of fixed gutter
        OH_Drawing_CanvasSave(shadow_canvas_);
        SetReusableRectLocked(
            static_cast<float>(gutter_width_px_),
            std::max(0.0f, top_f),
            static_cast<float>(shadow_width_),
            bot_f);
        OH_Drawing_CanvasClipRect(shadow_canvas_, reusable_rect_, INTERSECT, false);

        const double draw_x =
            code_x_base - (soft_wrap_ ? 0.0 : scroll_x_px_) + overscroll_x_px_ + cached->window_prefix_px;

        // Layer 2: Same-token occurrences on visible line (whole-identifier boundary check)
        if (!highlighted_token_.empty()) {
            const std::string& exp_str = cached->mapping.expanded_utf8;
            if (exp_str.size() >= highlighted_token_.size()) {
                size_t sp = 0;
                while ((sp = exp_str.find(highlighted_token_, sp)) != std::string::npos) {
                    size_t ep = sp + highlighted_token_.size();
                    bool left_ok = (sp == 0 || !text::IsIdentifierByte(static_cast<uint8_t>(exp_str[sp - 1])));
                    bool right_ok = (ep == exp_str.size() || !text::IsIdentifierByte(static_cast<uint8_t>(exp_str[ep])));
                    if (left_ok && right_ok) {
                        size_t u16_s = 0;
                        for (size_t k = 0; k < sp;) {
                            uint8_t b = static_cast<uint8_t>(exp_str[k]);
                            if ((b & 0x80) == 0) { k += 1; u16_s += 1; }
                            else if ((b & 0xE0) == 0xC0) { k += 2; u16_s += 1; }
                            else if ((b & 0xF0) == 0xE0) { k += 3; u16_s += 1; }
                            else if ((b & 0xF8) == 0xF0) { k += 4; u16_s += 2; }
                            else { k += 1; u16_s += 1; }
                        }
                        size_t u16_e = u16_s;
                        for (size_t k = sp; k < ep;) {
                            uint8_t b = static_cast<uint8_t>(exp_str[k]);
                            if ((b & 0x80) == 0) { k += 1; u16_e += 1; }
                            else if ((b & 0xE0) == 0xC0) { k += 2; u16_e += 1; }
                            else if ((b & 0xF0) == 0xE0) { k += 3; u16_e += 1; }
                            else if ((b & 0xF8) == 0xF0) { k += 4; u16_e += 2; }
                            else { k += 1; u16_e += 1; }
                        }
                        OH_Drawing_TextBox* tb = OH_Drawing_TypographyGetRectsForRange(
                            cached->code_typo, u16_s, u16_e, RECT_HEIGHT_STYLE_MAX, RECT_WIDTH_STYLE_TIGHT);
                        if (tb) {
                            size_t n_box = OH_Drawing_GetSizeOfTextBox(tb);
                            for (size_t bi = 0; bi < n_box; ++bi) {
                                DrawSolidRectLocked(shadow_canvas_,
                                    static_cast<float>(draw_x + OH_Drawing_GetLeftFromTextBox(tb, static_cast<int>(bi))),
                                    static_cast<float>(cur_y_d + OH_Drawing_GetTopFromTextBox(tb, static_cast<int>(bi))),
                                    static_cast<float>(draw_x + OH_Drawing_GetRightFromTextBox(tb, static_cast<int>(bi))),
                                    static_cast<float>(cur_y_d + OH_Drawing_GetBottomFromTextBox(tb, static_cast<int>(bi))),
                                    pal.same_token);
                            }
                            OH_Drawing_TypographyDestroyTextBox(tb);
                        }
                    }
                    sp = ep;
                }
            }
        }

        // Layer 3 & 4: In-file search all matches + current focused match (O(1) lookup)
        if (search_snap.index) {
            auto span_it = search_snap.index->line_match_span_index.find(l);
            if (span_it != search_snap.index->line_match_span_index.end()) {
                uint32_t first_idx = span_it->second.first;
                uint32_t count = span_it->second.second;
                for (uint32_t mi = 0; mi < count; ++mi) {
                    uint32_t global_idx = first_idx + mi;
                    if (global_idx >= search_snap.index->matches.size()) break;
                    const auto& m = search_snap.index->matches[global_idx];
                    bool is_current = (static_cast<int32_t>(global_idx) == search_snap.active_index);
                    if (is_current) {
                        PaintTextBoxesForCharRangeLocked(
                            shadow_canvas_, cached->code_typo, cached->mapping,
                            cached->window_start_char_col,
                            m.start_char_col, m.end_char_col,
                            draw_x, cur_y_d,
                            pal.search_current_fill,
                            pal.search_current_border,
                            1.5f);
                    } else {
                        PaintTextBoxesForCharRangeLocked(
                            shadow_canvas_, cached->code_typo, cached->mapping,
                            cached->window_start_char_col,
                            m.start_char_col, m.end_char_col,
                            draw_x, cur_y_d,
                            pal.search_all);
                    }
                }
            }
        }

        // Layer 5: Cross-line character selection
        if (has_selection_ && l >= sel_min.line_idx && l <= sel_max.line_idx) {
            uint32_t cs = (l == sel_min.line_idx) ? sel_min.char_col : 0;
            uint32_t ce = (l == sel_max.line_idx) ? sel_max.char_col : UINT32_MAX;
            PaintTextBoxesForCharRangeLocked(
                shadow_canvas_, cached->code_typo, cached->mapping,
                cached->window_start_char_col,
                cs, ce,
                draw_x, cur_y_d,
                pal.selection);
        }

        // Layer 6: Paired or unclosed bracket match highlight box
        if (has_bracket_highlight_) {
            uint32_t fill_c = bracket_is_matched_ ? pal.bracket_match_fill : pal.bracket_err_fill;
            uint32_t border_c = bracket_is_matched_ ? pal.bracket_match_border : pal.bracket_err_border;
            float bw = bracket_is_matched_ ? 1.5f : 2.0f;
            if (l == bracket_primary_.line_idx) {
                PaintTextBoxesForCharRangeLocked(
                    shadow_canvas_, cached->code_typo, cached->mapping,
                    cached->window_start_char_col,
                    bracket_primary_.char_col, bracket_primary_.char_col + 1,
                    draw_x, cur_y_d, fill_c, border_c, bw);
            }
            if (bracket_is_matched_ && l == bracket_partner_.line_idx &&
                !(bracket_partner_ == bracket_primary_)) {
                PaintTextBoxesForCharRangeLocked(
                    shadow_canvas_, cached->code_typo, cached->mapping,
                    cached->window_start_char_col,
                    bracket_partner_.char_col, bracket_partner_.char_col + 1,
                    draw_x, cur_y_d, fill_c, border_c, bw);
            }
        }

        OH_Drawing_TypographyPaint(cached->code_typo, shadow_canvas_, draw_x, cur_y_d);

        // Collapsed {...} badge pill immediately after collapsed start_line text
        if (is_collapsed) {
            double text_w = OH_Drawing_TypographyGetMaxIntrinsicWidth(cached->code_typo);
            float pill_x = static_cast<float>(draw_x + text_w + 10.0);
            float pill_y = top_f + 2.0f;
            float pill_w = static_cast<float>(font_size_px_ * 3.2);
            float pill_h = static_cast<float>(std::max(14.0, font_size_px_ * 1.15));
            DrawSolidRectLocked(shadow_canvas_, pill_x, pill_y, pill_x + pill_w, pill_y + pill_h, pal.fold_badge_fill);
            DrawBorderRectLocked(shadow_canvas_, pill_x, pill_y, pill_x + pill_w, pill_y + pill_h, pal.fold_badge_border, 1.0f);
            if (fold_badge_typo_) {
                OH_Drawing_TypographyPaint(fold_badge_typo_, shadow_canvas_, pill_x + 4.0, cur_y_d + 1.0);
            }
        }

        OH_Drawing_CanvasRestore(shadow_canvas_);
    };

    const void* cur_search_ptr = search_snap.index ? static_cast<const void*>(search_snap.index.get()) : nullptr;
    const int32_t cur_search_active = search_snap.active_index;

    // Plan A Pillar 2: Try integer-snapped incremental vertical scroll pixel reuse
    bool did_incremental = false;
    if (last_shadow_state_.valid &&
        last_shadow_state_.doc_epoch == cur_doc_epoch &&
        last_shadow_state_.syntax_epoch == cur_syn_epoch &&
        last_shadow_state_.state_mutation_seq == state_mutation_seq_ &&
        last_shadow_state_.width == shadow_width_ &&
        last_shadow_state_.height == shadow_height_ &&
        last_shadow_state_.gutter_width_px == gutter_width_px_ &&
        last_shadow_state_.scroll_x_px == scroll_x_px_ &&
        last_shadow_state_.overscroll_x_px == overscroll_x_px_ &&
        last_shadow_state_.font_size_px == font_size_px_ &&
        last_shadow_state_.is_dark_theme == is_dark_theme_ &&
        last_shadow_state_.soft_wrap == soft_wrap_ &&
        last_shadow_state_.search_index_ptr == cur_search_ptr &&
        last_shadow_state_.search_active_index == cur_search_active &&
        !last_shadow_state_.line_y_entries.empty() &&
        !planned_lines.empty()) {
        bool found_shared = false;
        bool shift_consistent = true;
        int32_t shift_y = 0;
        size_t pi = 0;
        size_t ni = 0;
        const auto& prev_entries = last_shadow_state_.line_y_entries;
        while (pi < prev_entries.size() && ni < planned_lines.size()) {
            if (prev_entries[pi].first < planned_lines[ni].line_idx) {
                ++pi;
            } else if (prev_entries[pi].first > planned_lines[ni].line_idx) {
                ++ni;
            } else {
                const int32_t delta = planned_lines[ni].top_y_px - prev_entries[pi].second;
                if (!found_shared) {
                    shift_y = delta;
                    found_shared = true;
                } else if (delta != shift_y) {
                    shift_consistent = false;
                    break;
                }
                ++pi;
                ++ni;
            }
        }

        if (found_shared && shift_consistent && std::abs(shift_y) < static_cast<int32_t>(shadow_height_)) {
            did_incremental = true;
            if (shift_y != 0) {
                const uint32_t h_px = shadow_height_;
                const size_t stride = static_cast<size_t>(shadow_stride_);
                int32_t dirty_top = 0;
                int32_t dirty_bottom = 0;
                if (shift_y < 0) {
                    const uint32_t d = static_cast<uint32_t>(-shift_y);
                    const uint32_t keep_rows = h_px - d;
                    std::memmove(
                        shadow_pixels_.data(),
                        shadow_pixels_.data() + static_cast<size_t>(d) * stride,
                        static_cast<size_t>(keep_rows) * stride);
                    dirty_top = static_cast<int32_t>(keep_rows);
                    dirty_bottom = static_cast<int32_t>(h_px);
                } else {
                    const uint32_t d = static_cast<uint32_t>(shift_y);
                    const uint32_t keep_rows = h_px - d;
                    std::memmove(
                        shadow_pixels_.data() + static_cast<size_t>(d) * stride,
                        shadow_pixels_.data(),
                        static_cast<size_t>(keep_rows) * stride);
                    dirty_top = 0;
                    dirty_bottom = static_cast<int32_t>(d);
                }

                OH_Drawing_CanvasSave(shadow_canvas_);
                SetReusableRectLocked(
                    0.0f,
                    static_cast<float>(dirty_top),
                    static_cast<float>(shadow_width_),
                    static_cast<float>(dirty_bottom));
                OH_Drawing_CanvasClipRect(shadow_canvas_, reusable_rect_, INTERSECT, false);

                // Fill ONLY dirty strip background, gutter, and 1px divider
                DrawSolidRectLocked(shadow_canvas_,
                                    0.0f, static_cast<float>(dirty_top),
                                    static_cast<float>(shadow_width_), static_cast<float>(dirty_bottom),
                                    pal.canvas);
                DrawSolidRectLocked(shadow_canvas_,
                                    0.0f, static_cast<float>(dirty_top),
                                    static_cast<float>(gutter_width_px_), static_cast<float>(dirty_bottom),
                                    pal.gutter);
                DrawSolidRectLocked(shadow_canvas_,
                                    static_cast<float>(gutter_width_px_ - 1.0), static_cast<float>(dirty_top),
                                    static_cast<float>(gutter_width_px_), static_cast<float>(dirty_bottom),
                                    pal.border);

                // Paint ONLY lines intersecting [dirty_top, dirty_bottom]
                for (const auto& pl : planned_lines) {
                    if (pl.top_y_px + pl.row_h_px <= dirty_top || pl.top_y_px >= dirty_bottom) {
                        continue;
                    }
                    paint_planned_line(pl);
                }

                OH_Drawing_CanvasRestore(shadow_canvas_);
            }
            // If shift_y == 0: skip all shadow painting; shadow_pixels_ already holds the exact frame.
        }
    }

    if (!did_incremental) {
        // Full shadow canvas paint in cacheable CPU RAM
        OH_Drawing_CanvasClear(shadow_canvas_, pal.canvas);
        DrawSolidRectLocked(shadow_canvas_, 0.0f, 0.0f,
                            static_cast<float>(gutter_width_px_), static_cast<float>(shadow_height_), pal.gutter);
        DrawSolidRectLocked(shadow_canvas_, static_cast<float>(gutter_width_px_ - 1.0), 0.0f,
                            static_cast<float>(gutter_width_px_), static_cast<float>(shadow_height_), pal.border);
        for (const auto& pl : planned_lines) {
            paint_planned_line(pl);
        }
    }

    // Update visible_lines_ and last_shadow_state_ with exact integer-snapped coordinates
    visible_lines_.clear();
    visible_lines_.reserve(planned_lines.size());
    last_shadow_state_.line_y_entries.clear();
    last_shadow_state_.line_y_entries.reserve(planned_lines.size());
    for (const auto& pl : planned_lines) {
        visible_lines_.push_back(VisibleLineEntry{
            pl.line_idx,
            static_cast<double>(pl.top_y_px),
            static_cast<double>(pl.row_h_px),
            pl.window_start_char_col,
            pl.window_prefix_px
        });
        last_shadow_state_.line_y_entries.emplace_back(pl.line_idx, pl.top_y_px);
    }

    last_shadow_state_.valid = has_doc && !planned_lines.empty();
    last_shadow_state_.doc_epoch = cur_doc_epoch;
    last_shadow_state_.syntax_epoch = cur_syn_epoch;
    last_shadow_state_.state_mutation_seq = state_mutation_seq_;
    last_shadow_state_.width = shadow_width_;
    last_shadow_state_.height = shadow_height_;
    last_shadow_state_.gutter_width_px = gutter_width_px_;
    last_shadow_state_.scroll_x_px = scroll_x_px_;
    last_shadow_state_.overscroll_x_px = overscroll_x_px_;
    last_shadow_state_.font_size_px = font_size_px_;
    last_shadow_state_.is_dark_theme = is_dark_theme_;
    last_shadow_state_.soft_wrap = soft_wrap_;
    last_shadow_state_.search_index_ptr = cur_search_ptr;
    last_shadow_state_.search_active_index = cur_search_active;

    // Plan A Pillar 3: Persistent mmap cache + write-only sequential memcpy -> DMA framebuffer
    auto* nw = static_cast<OHNativeWindow*>(native_window_);
    OHNativeWindowBuffer* nw_buf = nullptr;
    int fence_fd = -1;
    if (OH_NativeWindow_NativeWindowRequestBuffer(nw, &nw_buf, &fence_fd) != 0 || !nw_buf) {
        return;
    }
    if (fence_fd >= 0) {
        struct pollfd pfd {fence_fd, POLLIN, 0};
        ::poll(&pfd, 1, 3000);
        ::close(fence_fd);
    }

    BufferHandle* bh = OH_NativeWindow_GetBufferHandleFromNative(nw_buf);
    if (!bh || bh->fd < 0 || bh->size <= 0 || bh->stride <= 0 || bh->width <= 0 || bh->height <= 0) {
        OH_NativeWindow_NativeWindowAbortBuffer(nw, nw_buf);
        return;
    }

    const size_t bh_size = static_cast<size_t>(bh->size);
    void* mapped_ptr = nullptr;
    auto map_it = mapped_buffers_.find(nw_buf);
    if (map_it != mapped_buffers_.end() &&
        map_it->second.ptr && map_it->second.ptr != MAP_FAILED &&
        map_it->second.fd == bh->fd &&
        map_it->second.size == bh_size &&
        map_it->second.stride == bh->stride) {
        mapped_ptr = map_it->second.ptr;
    } else {
        if (map_it != mapped_buffers_.end()) {
            if (map_it->second.ptr && map_it->second.ptr != MAP_FAILED && map_it->second.size > 0) {
                ::munmap(map_it->second.ptr, map_it->second.size);
            }
            mapped_buffers_.erase(map_it);
        } else if (mapped_buffers_.size() >= 16) {
            UnmapAllBuffersLocked();
        }
        void* ptr = ::mmap(nullptr, bh_size, PROT_WRITE, MAP_SHARED, bh->fd, 0);
        if (ptr == MAP_FAILED || !ptr) {
            ptr = ::mmap(nullptr, bh_size, PROT_READ | PROT_WRITE, MAP_SHARED, bh->fd, 0);
        }
        if (ptr == MAP_FAILED || !ptr) {
            OH_NativeWindow_NativeWindowAbortBuffer(nw, nw_buf);
            return;
        }
        mapped_buffers_[nw_buf] = MappedBufferEntry{ptr, bh_size, bh->fd, bh->stride};
        mapped_ptr = ptr;
    }

    const size_t full_shadow_bytes = static_cast<size_t>(shadow_height_) * static_cast<size_t>(shadow_stride_);
    if (static_cast<uint32_t>(bh->stride) == shadow_stride_ &&
        bh->height == static_cast<int32_t>(shadow_height_) &&
        full_shadow_bytes <= bh_size) {
        std::memcpy(mapped_ptr, shadow_pixels_.data(), full_shadow_bytes);
    } else {
        const uint32_t copy_rows = std::min<uint32_t>(shadow_height_, static_cast<uint32_t>(bh->height));
        const uint32_t row_bytes = std::min<uint32_t>(shadow_stride_, static_cast<uint32_t>(bh->stride));
        auto* dst_base = static_cast<uint8_t*>(mapped_ptr);
        const uint8_t* src_base = shadow_pixels_.data();
        for (uint32_t row = 0; row < copy_rows; ++row) {
            const size_t dst_off = static_cast<size_t>(row) * static_cast<size_t>(bh->stride);
            if (dst_off + row_bytes > bh_size) {
                break;
            }
            std::memcpy(dst_base + dst_off,
                        src_base + static_cast<size_t>(row) * static_cast<size_t>(shadow_stride_),
                        row_bytes);
        }
    }

    Region dirty {nullptr, 0};
    OH_NativeWindow_NativeWindowFlushBuffer(nw, nw_buf, -1, dirty);

    double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    last_frame_ms_ = elapsed;
    frame_sample_count_++;
    avg_frame_ms_ = (frame_sample_count_ == 1)
                        ? elapsed
                        : (avg_frame_ms_ * 0.85 + elapsed * 0.15);
}

bool CodeDisplayCanvas::HitTestLocked(
    double x_px,
    double y_px,
    uint32_t& out_line_idx,
    uint32_t& out_char_col,
    uint32_t& out_byte_off,
    std::string& out_hit_char,
    std::string& out_token) {
    if (visible_lines_.empty() || !doc_ || doc_->TotalLines() == 0) {
        return false;
    }

    const VisibleLineEntry* target = &visible_lines_.back();
    for (const auto& entry : visible_lines_) {
        if (y_px < entry.top_y + entry.height) {
            target = &entry;
            break;
        }
    }
    out_line_idx = target->line_idx;

    double code_x_base = gutter_width_px_ + 8.0;
    double code_viewport_w = std::max(80.0, static_cast<double>(width_px_) - code_x_base - 8.0);
    CachedLineTypography* cached = GetOrBuildCachedLineLocked(out_line_idx, code_viewport_w);
    if (!cached || !cached->code_typo) {
        return false;
    }

    double draw_x = code_x_base - (soft_wrap_ ? 0.0 : scroll_x_px_) + overscroll_x_px_ + cached->window_prefix_px;
    double local_x = std::max(0.0, x_px - draw_x);
    double local_y = std::max(0.0, y_px - target->top_y);

    OH_Drawing_PositionAndAffinity* pa =
        OH_Drawing_TypographyGetGlyphPositionAtCoordinateWithCluster(cached->code_typo, local_x, local_y);
    size_t u16_pos = pa ? OH_Drawing_GetPositionFromPositionAndAffinity(pa) : 0;
    if (pa) {
        OH_Drawing_DestroyPositionAndAffinity(pa);
    }

    uint32_t local_char_col = text::Utf16OffsetToCharCol(cached->mapping, u16_pos);
    out_char_col = cached->window_start_char_col + local_char_col;

    // Map against full raw line for exact byte offset, hit char, and full identifier token.
    std::string raw_line = doc_->GetLineUtf8(out_line_idx);
    text::ExpandedLineMapping full_map =
        (cached->window_start_char_col == 0 && raw_line.size() <= 4096)
            ? cached->mapping
            : text::BuildExpandedLineMapping(raw_line.data(), raw_line.size(), 4);

    if (out_char_col > full_map.total_raw_chars) {
        out_char_col = full_map.total_raw_chars;
    }
    out_byte_off = text::CharColToByteOffset(full_map, out_char_col);
    out_hit_char.clear();
    out_token.clear();

    if (out_char_col < full_map.total_raw_chars &&
        out_char_col + 1 < full_map.raw_char_col_to_raw_byte.size()) {
        uint32_t b0 = full_map.raw_char_col_to_raw_byte[out_char_col];
        uint32_t b1 = full_map.raw_char_col_to_raw_byte[out_char_col + 1];
        if (b1 > b0 && b1 <= raw_line.size()) {
            std::string ch = raw_line.substr(b0, b1 - b0);
            out_hit_char = (ch == "\t") ? "\\t" : ch;
        }
        out_token = text::ExtractIdentifierAtCharCol(
            raw_line.data(), raw_line.size(), full_map, out_char_col);
    } else {
        out_hit_char = "<EOL>";
    }
    return true;
}

std::string CodeDisplayCanvas::ExtractSelectedTextLocked() const {
    if (!has_selection_ || !doc_ || doc_->TotalLines() == 0) {
        return "";
    }
    TextPos p0 = std::min(sel_anchor_, sel_focus_);
    TextPos p1 = std::max(sel_anchor_, sel_focus_);
    return doc_->ExtractTextRange(p0.line_idx, p0.char_col, p1.line_idx, p1.char_col);
}

void CodeDisplayCanvas::LongPressWorkerLoop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_worker_) {
        if (!touch_down_ || touch_panning_ || touch_long_press_fired_ || pinch_active_) {
            lp_cv_.wait(lock, [&]() {
                return stop_worker_ || (touch_down_ && !touch_panning_ && !touch_long_press_fired_ && !pinch_active_);
            });
            if (stop_worker_) break;
        }
        uint64_t gen = press_generation_;
        bool interrupted = lp_cv_.wait_for(lock, std::chrono::milliseconds(350), [&]() {
            return stop_worker_ || !touch_down_ || touch_panning_ || pinch_active_ || press_generation_ != gen;
        });
        if (stop_worker_) break;
        if (!interrupted && touch_down_ && !touch_panning_ && !pinch_active_ && press_generation_ == gen) {
            touch_long_press_fired_ = true;
            uint32_t l_idx = 0, c_col = 0, b_off = 0;
            std::string h_char, tok;
            if (HitTestLocked(down_x_px_, down_y_px_, l_idx, c_col, b_off, h_char, tok)) {
                active_line_idx_ = static_cast<int32_t>(l_idx);
                if (!has_selection_) {
                    highlighted_token_ = tok;
                }
                sel_anchor_ = {l_idx, c_col};
                sel_focus_ = {l_idx, c_col};
                state_mutation_seq_++;
                RequestVSyncLocked();

                ViewportEvent ev;
                ev.type = "CONTEXT_MENU";
                ev.pane_id = pane_id_;
                ev.doc_key = doc_key_;
                ev.line = l_idx + 1;
                ev.col = c_col;
                ev.byte_offset = b_off;
                ev.x_px = down_x_px_;
                ev.y_px = down_y_px_;
                ev.x_vp = down_x_px_ / density_px_per_vp_;
                ev.y_vp = down_y_px_ / density_px_per_vp_;
                ev.hit_char = h_char;
                ev.token = tok;
                ev.selected_text = has_selection_ ? ExtractSelectedTextLocked() : tok;
                ev.font_size_fp = font_size_fp_;
                ev.top_physical_line = top_line_idx_ + 1;
                ev.top_line_sub_px = top_line_sub_px_;
                ev.scroll_x_px = scroll_x_px_;
                ev.active_line = static_cast<uint32_t>(active_line_idx_) + 1;
                lock.unlock();
                EmitEvent(ev);
                lock.lock();
            }
        }
    }
}

void CodeDisplayCanvas::OnTouchEvent(OH_NativeXComponent* component, void* window) {
    OH_NativeXComponent_TouchEvent tev {};
    if (OH_NativeXComponent_GetTouchEvent(component, window, &tev) != OH_NATIVEXCOMPONENT_RESULT_SUCCESS) {
        return;
    }

    std::vector<ViewportEvent> pending_events;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (tev.numPoints >= 2) {
            double dx = tev.touchPoints[0].x - tev.touchPoints[1].x;
            double dy = tev.touchPoints[0].y - tev.touchPoints[1].y;
            double dist = std::hypot(dx, dy);
            if (!pinch_active_ && dist > 20.0) {
                StopFlingLocked();
                ResetOverscrollLocked();
                pinch_active_ = true;
                touch_panning_ = false;
                touch_drag_selecting_ = false;
                touch_stopped_active_fling_ = false;
                pinch_start_dist_ = dist;
                pinch_start_font_fp_ = font_size_fp_;
                press_generation_++;
                lp_cv_.notify_all();
            } else if (pinch_active_ && tev.type == OH_NATIVEXCOMPONENT_MOVE && pinch_start_dist_ > 20.0) {
                double ratio = dist / pinch_start_dist_;
                double raw_fp = std::clamp(pinch_start_font_fp_ * ratio, 10.0, 28.0);
                double quantized_fp = std::round(raw_fp * 2.0) / 2.0;
                if (std::abs(quantized_fp - font_size_fp_) >= 0.49) {
                    font_size_fp_ = quantized_fp;
                    UpdateFontMetricsLocked();
                    UpdateGutterWidthLocked();
                    max_measured_line_width_px_ = 0.0;
                    top_line_sub_px_ = 0.0; // Preserve top physical line anchor
                    ClampScrollLocked();
                    state_mutation_seq_++;
                    RequestVSyncLocked();

                    ViewportEvent ev = BuildScrollStateEventLocked();
                    ev.type = "PINCH_ZOOM";
                    pending_events.push_back(std::move(ev));
                }
            }
            if (tev.type == OH_NATIVEXCOMPONENT_UP || tev.type == OH_NATIVEXCOMPONENT_CANCEL) {
                if (pinch_active_) {
                    ViewportEvent ev = BuildScrollStateEventLocked();
                    ev.type = "PINCH_ZOOM";
                    pending_events.push_back(std::move(ev));
                }
                pinch_active_ = false;
                touch_down_ = false;
            }
        } else if (tev.type == OH_NATIVEXCOMPONENT_DOWN) {
            const bool was_animating = fling_active_ || spring_active_;
            StopFlingLocked();
            spring_active_ = false;
            spring_vx_px_per_sec_ = 0.0;
            spring_vy_px_per_sec_ = 0.0;
            pinch_active_ = false;
            touch_down_ = true;
            touch_panning_ = false;
            touch_long_press_fired_ = false;
            touch_drag_selecting_ = false;
            touch_stopped_active_fling_ = was_animating;
            down_x_px_ = tev.x;
            down_y_px_ = tev.y;
            last_x_px_ = tev.x;
            last_y_px_ = tev.y;
            touch_velocity_samples_.push_back(TouchVelocitySample{Clock::now(), tev.x, tev.y});
            press_generation_++;
            lp_cv_.notify_all();

            ViewportEvent focus_ev;
            focus_ev.type = "PANE_FOCUS";
            focus_ev.pane_id = pane_id_;
            focus_ev.doc_key = doc_key_;
            focus_ev.font_size_fp = font_size_fp_;
            focus_ev.top_physical_line = top_line_idx_ + 1;
            focus_ev.top_line_sub_px = top_line_sub_px_;
            focus_ev.scroll_x_px = scroll_x_px_;
            focus_ev.active_line = static_cast<uint32_t>(std::max(0, active_line_idx_)) + 1;
            pending_events.push_back(std::move(focus_ev));
        } else if (tev.type == OH_NATIVEXCOMPONENT_MOVE && touch_down_ && !pinch_active_) {
            double move_dist = std::hypot(tev.x - down_x_px_, tev.y - down_y_px_);
            if (touch_long_press_fired_) {
                if (move_dist > 14.0 || touch_drag_selecting_) {
                    touch_drag_selecting_ = true;
                    uint32_t l_idx = 0, c_col = 0, b_off = 0;
                    std::string h_char, tok;
                    if (HitTestLocked(tev.x, tev.y, l_idx, c_col, b_off, h_char, tok)) {
                        sel_focus_ = {l_idx, c_col};
                        has_selection_ = !(sel_anchor_ == sel_focus_);
                        state_mutation_seq_++;
                        RequestVSyncLocked();

                        ViewportEvent ev;
                        ev.type = "DRAG_SELECTING";
                        ev.pane_id = pane_id_;
                        ev.doc_key = doc_key_;
                        ev.line = l_idx + 1;
                        ev.col = c_col;
                        ev.x_px = tev.x;
                        ev.y_px = tev.y;
                        ev.x_vp = tev.x / density_px_per_vp_;
                        ev.y_vp = tev.y / density_px_per_vp_;
                        ev.font_size_fp = font_size_fp_;
                        ev.top_physical_line = top_line_idx_ + 1;
                        ev.top_line_sub_px = top_line_sub_px_;
                        ev.scroll_x_px = scroll_x_px_;
                        ev.active_line = static_cast<uint32_t>(std::max(0, active_line_idx_)) + 1;
                        pending_events.push_back(std::move(ev));
                    }
                }
            } else {
                if (move_dist > 14.0 || touch_panning_) {
                    touch_panning_ = true;
                    touch_stopped_active_fling_ = false;
                    double dy = tev.y - last_y_px_;
                    double dx = tev.x - last_x_px_;
                    ApplyTouchPanDeltaLocked(dx, dy);
                    RequestVSyncLocked();
                    auto now = Clock::now();
                    touch_velocity_samples_.push_back(TouchVelocitySample{now, tev.x, tev.y});
                    while (touch_velocity_samples_.size() > 8 ||
                           (touch_velocity_samples_.size() > 2 &&
                            std::chrono::duration<double, std::milli>(now - touch_velocity_samples_.front().time).count() > 100.0)) {
                        touch_velocity_samples_.pop_front();
                    }
                    if (top_line_idx_ != last_emitted_top_line_) {
                        const double since_ms =
                            std::chrono::duration<double, std::milli>(now - last_scroll_event_emit_).count();
                        if (since_ms >= 100.0) {
                            last_emitted_top_line_ = top_line_idx_;
                            last_scroll_event_emit_ = now;
                            pending_events.push_back(BuildScrollStateEventLocked());
                        }
                    }
                }
            }
            last_x_px_ = tev.x;
            last_y_px_ = tev.y;
        } else if (tev.type == OH_NATIVEXCOMPONENT_UP || tev.type == OH_NATIVEXCOMPONENT_CANCEL) {
            bool was_tap = (touch_down_ && !touch_panning_ && !touch_long_press_fired_ &&
                            !pinch_active_ && !touch_stopped_active_fling_);
            bool was_pan = (touch_down_ && touch_panning_);
            bool was_drag_sel = (touch_down_ && touch_drag_selecting_ && has_selection_);
            touch_down_ = false;
            touch_panning_ = false;
            pinch_active_ = false;
            touch_stopped_active_fling_ = false;
            press_generation_++;
            lp_cv_.notify_all();

            if (was_tap && tev.type == OH_NATIVEXCOMPONENT_UP) {
                ViewportEvent fold_ev;
                if (TryHandleFoldChevronTapLocked(tev.x, tev.y, fold_ev)) {
                    pending_events.push_back(std::move(fold_ev));
                } else {
                    uint32_t l_idx = 0, c_col = 0, b_off = 0;
                    std::string h_char, tok;
                    if (HitTestLocked(tev.x, tev.y, l_idx, c_col, b_off, h_char, tok)) {
                        active_line_idx_ = static_cast<int32_t>(l_idx);
                        highlighted_token_ = tok;
                        has_selection_ = false;
                        UpdateBracketHighlightLocked(l_idx, c_col);
                        state_mutation_seq_++;
                        RequestVSyncLocked();

                        ViewportEvent ev;
                        ev.type = "TAP";
                        ev.pane_id = pane_id_;
                        ev.doc_key = doc_key_;
                        ev.line = l_idx + 1;
                        ev.col = c_col;
                        ev.byte_offset = b_off;
                        ev.x_px = tev.x;
                        ev.y_px = tev.y;
                        ev.x_vp = tev.x / density_px_per_vp_;
                        ev.y_vp = tev.y / density_px_per_vp_;
                        ev.hit_char = h_char;
                        ev.token = tok;
                        ev.font_size_fp = font_size_fp_;
                        ev.top_physical_line = top_line_idx_ + 1;
                        ev.top_line_sub_px = top_line_sub_px_;
                        ev.scroll_x_px = scroll_x_px_;
                        ev.active_line = static_cast<uint32_t>(active_line_idx_) + 1;
                        pending_events.push_back(std::move(ev));
                    }
                }
            } else if (was_drag_sel) {
                ViewportEvent ev;
                ev.type = "SELECTION_READY";
                ev.pane_id = pane_id_;
                ev.doc_key = doc_key_;
                ev.line = sel_focus_.line_idx + 1;
                ev.col = sel_focus_.char_col;
                ev.x_px = tev.x;
                ev.y_px = tev.y;
                ev.x_vp = tev.x / density_px_per_vp_;
                ev.y_vp = tev.y / density_px_per_vp_;
                ev.selected_text = ExtractSelectedTextLocked();
                if (sel_anchor_ == sel_focus_ && doc_ && sel_focus_.line_idx < doc_->TotalLines()) {
                    std::string raw_line = doc_->GetLineUtf8(sel_focus_.line_idx);
                    text::ExpandedLineMapping full_map =
                        text::BuildExpandedLineMapping(raw_line.data(), raw_line.size(), 4);
                    ev.token = text::ExtractIdentifierAtCharCol(
                        raw_line.data(), raw_line.size(), full_map, sel_focus_.char_col);
                } else {
                    ev.token.clear();
                }
                ev.font_size_fp = font_size_fp_;
                ev.top_physical_line = top_line_idx_ + 1;
                ev.top_line_sub_px = top_line_sub_px_;
                ev.scroll_x_px = scroll_x_px_;
                ev.active_line = static_cast<uint32_t>(std::max(0, active_line_idx_)) + 1;
                pending_events.push_back(std::move(ev));
            } else if (was_pan) {
                auto now = Clock::now();
                const bool overscrolled_y = std::abs(overscroll_y_px_) > 0.35;
                const bool overscrolled_x = std::abs(overscroll_x_px_) > 0.35;
                if (overscrolled_y || overscrolled_x) {
                    spring_vx_px_per_sec_ = 0.0;
                    spring_vy_px_per_sec_ = 0.0;
                    spring_active_ = true;
                    last_fling_tick_ = now;
                    RequestVSyncLocked();
                }
                if (tev.type == OH_NATIVEXCOMPONENT_UP && touch_velocity_samples_.size() >= 2) {
                    // Drop samples older than 100ms so pausing the finger before lifting produces zero fling
                    while (touch_velocity_samples_.size() > 1 &&
                           std::chrono::duration<double, std::milli>(now - touch_velocity_samples_.front().time).count() > 100.0) {
                        touch_velocity_samples_.pop_front();
                    }
                    const auto& newest = touch_velocity_samples_.back();
                    const double idle_ms = std::chrono::duration<double, std::milli>(now - newest.time).count();
                    if (idle_ms <= 75.0 && touch_velocity_samples_.size() >= 2) {
                        const auto& oldest = touch_velocity_samples_.front();
                        double dt_sec = std::chrono::duration<double>(newest.time - oldest.time).count();
                        if (dt_sec >= 0.008) {
                            const double max_v = 6500.0 * std::max(1.0, density_px_per_vp_);
                            const double min_launch_v = 110.0 * std::max(1.0, density_px_per_vp_);
                            double vy = overscrolled_y
                                            ? 0.0
                                            : std::clamp(-(newest.y_px - oldest.y_px) / dt_sec, -max_v, max_v);
                            double vx = (soft_wrap_ || overscrolled_x)
                                            ? 0.0
                                            : std::clamp(-(newest.x_px - oldest.x_px) / dt_sec, -max_v, max_v);
                            // Keep vertical scrolling crisp: suppress incidental horizontal drift
                            if (std::abs(vy) > std::abs(vx) * 2.0) {
                                vx = 0.0;
                            }
                            if (std::abs(vy) >= min_launch_v || std::abs(vx) >= min_launch_v) {
                                fling_vy_px_per_sec_ = (std::abs(vy) >= min_launch_v) ? vy : 0.0;
                                fling_vx_px_per_sec_ = (std::abs(vx) >= min_launch_v) ? vx : 0.0;
                                fling_active_ = true;
                                last_fling_tick_ = now;
                                RequestVSyncLocked();
                            }
                        }
                    }
                }
                touch_velocity_samples_.clear();
                last_emitted_top_line_ = top_line_idx_;
                last_scroll_event_emit_ = now;
                pending_events.push_back(BuildScrollStateEventLocked());
            } else {
                touch_velocity_samples_.clear();
                if (HasOverscrollLocked()) {
                    spring_vx_px_per_sec_ = 0.0;
                    spring_vy_px_per_sec_ = 0.0;
                    spring_active_ = true;
                    last_fling_tick_ = Clock::now();
                    RequestVSyncLocked();
                }
            }
            touch_long_press_fired_ = false;
            touch_drag_selecting_ = false;
        }
    }

    for (const auto& ev : pending_events) {
        EmitEvent(ev);
    }
}

void CodeDisplayCanvas::OnMouseEvent(OH_NativeXComponent* component, void* window) {
    OH_NativeXComponent_MouseEvent mev {};
    if (OH_NativeXComponent_GetMouseEvent(component, window, &mev) != OH_NATIVEXCOMPONENT_RESULT_SUCCESS) {
        return;
    }

    std::vector<ViewportEvent> pending_events;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (mev.action == OH_NATIVEXCOMPONENT_MOUSE_PRESS) {
            StopFlingLocked();
            ResetOverscrollLocked();

            ViewportEvent focus_ev;
            focus_ev.type = "PANE_FOCUS";
            focus_ev.pane_id = pane_id_;
            focus_ev.doc_key = doc_key_;
            focus_ev.font_size_fp = font_size_fp_;
            focus_ev.top_physical_line = top_line_idx_ + 1;
            focus_ev.top_line_sub_px = top_line_sub_px_;
            focus_ev.scroll_x_px = scroll_x_px_;
            focus_ev.active_line = static_cast<uint32_t>(std::max(0, active_line_idx_)) + 1;
            pending_events.push_back(std::move(focus_ev));

            uint32_t l_idx = 0, c_col = 0, b_off = 0;
            std::string h_char, tok;
            bool hit = HitTestLocked(mev.x, mev.y, l_idx, c_col, b_off, h_char, tok);
            down_x_px_ = mev.x;
            down_y_px_ = mev.y;
            mouse_dragging_ = false;
            mouse_drag_button_ = mev.button;

            if (hit) {
                active_line_idx_ = static_cast<int32_t>(l_idx);
                sel_anchor_ = {l_idx, c_col};
                sel_focus_ = {l_idx, c_col};
                state_mutation_seq_++;

                if (mev.button == OH_NATIVEXCOMPONENT_LEFT_BUTTON && CheckMouseCtrlModifierPressed(component)) {
                    highlighted_token_ = tok;
                    has_selection_ = false;
                    UpdateBracketHighlightLocked(l_idx, c_col);
                    RequestVSyncLocked();

                    ViewportEvent ev;
                    ev.type = "CTRL_CLICK";
                    ev.pane_id = pane_id_;
                    ev.doc_key = doc_key_;
                    ev.line = l_idx + 1;
                    ev.col = c_col;
                    ev.byte_offset = b_off;
                    ev.x_px = mev.x;
                    ev.y_px = mev.y;
                    ev.x_vp = mev.x / density_px_per_vp_;
                    ev.y_vp = mev.y / density_px_per_vp_;
                    ev.token = tok;
                    ev.hit_char = h_char;
                    ev.font_size_fp = font_size_fp_;
                    ev.top_physical_line = top_line_idx_ + 1;
                    ev.top_line_sub_px = top_line_sub_px_;
                    ev.scroll_x_px = scroll_x_px_;
                    ev.active_line = static_cast<uint32_t>(active_line_idx_) + 1;
                    pending_events.push_back(std::move(ev));
                    mouse_drag_button_ = 0;
                }
            }
        } else if (mev.action == OH_NATIVEXCOMPONENT_MOUSE_MOVE &&
                   (mouse_drag_button_ == OH_NATIVEXCOMPONENT_LEFT_BUTTON ||
                    mouse_drag_button_ == OH_NATIVEXCOMPONENT_RIGHT_BUTTON)) {
            if (std::hypot(mev.x - down_x_px_, mev.y - down_y_px_) > 8.0 || mouse_dragging_) {
                mouse_dragging_ = true;
                uint32_t l_idx = 0, c_col = 0, b_off = 0;
                std::string h_char, tok;
                if (HitTestLocked(mev.x, mev.y, l_idx, c_col, b_off, h_char, tok)) {
                    sel_focus_ = {l_idx, c_col};
                    has_selection_ = !(sel_anchor_ == sel_focus_);
                    state_mutation_seq_++;
                    RequestVSyncLocked();
                }
            }
        } else if (mev.action == OH_NATIVEXCOMPONENT_MOUSE_RELEASE) {
            uint32_t l_idx = 0, c_col = 0, b_off = 0;
            std::string h_char, tok;
            bool hit = HitTestLocked(mev.x, mev.y, l_idx, c_col, b_off, h_char, tok);
            if (mouse_dragging_ && has_selection_) {
                ViewportEvent ev;
                ev.type = "SELECTION_READY";
                ev.pane_id = pane_id_;
                ev.doc_key = doc_key_;
                ev.line = sel_focus_.line_idx + 1;
                ev.col = sel_focus_.char_col;
                ev.x_px = mev.x;
                ev.y_px = mev.y;
                ev.x_vp = mev.x / density_px_per_vp_;
                ev.y_vp = mev.y / density_px_per_vp_;
                ev.selected_text = ExtractSelectedTextLocked();
                if (sel_anchor_ == sel_focus_ && doc_ && sel_focus_.line_idx < doc_->TotalLines()) {
                    std::string raw_line = doc_->GetLineUtf8(sel_focus_.line_idx);
                    text::ExpandedLineMapping full_map =
                        text::BuildExpandedLineMapping(raw_line.data(), raw_line.size(), 4);
                    ev.token = text::ExtractIdentifierAtCharCol(
                        raw_line.data(), raw_line.size(), full_map, sel_focus_.char_col);
                } else {
                    ev.token.clear();
                }
                ev.font_size_fp = font_size_fp_;
                ev.top_physical_line = top_line_idx_ + 1;
                ev.top_line_sub_px = top_line_sub_px_;
                ev.scroll_x_px = scroll_x_px_;
                ev.active_line = static_cast<uint32_t>(std::max(0, active_line_idx_)) + 1;
                pending_events.push_back(std::move(ev));
            } else if (hit && mouse_drag_button_ == OH_NATIVEXCOMPONENT_RIGHT_BUTTON) {
                active_line_idx_ = static_cast<int32_t>(l_idx);
                if (!has_selection_) {
                    highlighted_token_ = tok;
                }
                state_mutation_seq_++;
                RequestVSyncLocked();
                ViewportEvent ev;
                ev.type = "CONTEXT_MENU";
                ev.pane_id = pane_id_;
                ev.doc_key = doc_key_;
                ev.line = l_idx + 1;
                ev.col = c_col;
                ev.byte_offset = b_off;
                ev.x_px = mev.x;
                ev.y_px = mev.y;
                ev.x_vp = mev.x / density_px_per_vp_;
                ev.y_vp = mev.y / density_px_per_vp_;
                ev.token = tok;
                ev.hit_char = h_char;
                ev.selected_text = has_selection_ ? ExtractSelectedTextLocked() : tok;
                ev.font_size_fp = font_size_fp_;
                ev.top_physical_line = top_line_idx_ + 1;
                ev.top_line_sub_px = top_line_sub_px_;
                ev.scroll_x_px = scroll_x_px_;
                ev.active_line = static_cast<uint32_t>(active_line_idx_) + 1;
                pending_events.push_back(std::move(ev));
            } else if (hit && mouse_drag_button_ == OH_NATIVEXCOMPONENT_LEFT_BUTTON) {
                ViewportEvent fold_ev;
                if (TryHandleFoldChevronTapLocked(mev.x, mev.y, fold_ev)) {
                    pending_events.push_back(std::move(fold_ev));
                } else {
                    active_line_idx_ = static_cast<int32_t>(l_idx);
                    highlighted_token_ = tok;
                    has_selection_ = false;
                    UpdateBracketHighlightLocked(l_idx, c_col);
                    state_mutation_seq_++;
                    RequestVSyncLocked();
                    ViewportEvent ev;
                    ev.type = "TAP";
                    ev.pane_id = pane_id_;
                    ev.doc_key = doc_key_;
                    ev.line = l_idx + 1;
                    ev.col = c_col;
                    ev.byte_offset = b_off;
                    ev.x_px = mev.x;
                    ev.y_px = mev.y;
                    ev.x_vp = mev.x / density_px_per_vp_;
                    ev.y_vp = mev.y / density_px_per_vp_;
                    ev.token = tok;
                    ev.hit_char = h_char;
                    ev.font_size_fp = font_size_fp_;
                    ev.top_physical_line = top_line_idx_ + 1;
                    ev.top_line_sub_px = top_line_sub_px_;
                    ev.scroll_x_px = scroll_x_px_;
                    ev.active_line = static_cast<uint32_t>(active_line_idx_) + 1;
                    pending_events.push_back(std::move(ev));
                }
            }
            mouse_dragging_ = false;
            mouse_drag_button_ = 0;
        }
    }

    for (const auto& ev : pending_events) {
        EmitEvent(ev);
    }
}

// ----------------------------------------------------------------------------
// CodeDisplayCanvasManager: Multi-Instance Surface Pool (pane 0 & pane 1)
// ----------------------------------------------------------------------------
CodeDisplayCanvasManager& CodeDisplayCanvasManager::Instance() {
    static CodeDisplayCanvasManager inst;
    return inst;
}

int32_t CodeDisplayCanvasManager::ResolvePaneIdForSurface(const std::string& surface_id) const {
    return (surface_id == "cr_code_surface_1") ? 1 : 0;
}

CodeDisplayCanvas* CodeDisplayCanvasManager::GetOrCreateLocked(int32_t pane_id) {
    const int32_t clamped = (pane_id == 1) ? 1 : 0;
    auto it = panes_.find(clamped);
    if (it != panes_.end() && it->second) {
        return it->second.get();
    }
    const std::string surface_id = (clamped == 1) ? "cr_code_surface_1" : "cr_code_surface";
    auto canvas = std::make_unique<CodeDisplayCanvas>(clamped, surface_id);
    if (shared_event_cb_) {
        canvas->SetEventCallback(shared_event_cb_);
    }
    CodeDisplayCanvas* raw = canvas.get();
    panes_[clamped] = std::move(canvas);
    return raw;
}

CodeDisplayCanvas& CodeDisplayCanvasManager::Primary() {
    return GetByPaneId(0);
}

CodeDisplayCanvas& CodeDisplayCanvasManager::GetByPaneId(int32_t pane_id) {
    std::lock_guard<std::mutex> lock(mgr_mu_);
    return *GetOrCreateLocked(pane_id);
}

CodeDisplayCanvas* CodeDisplayCanvasManager::FindByXComponent(OH_NativeXComponent* xcomp) {
    if (!xcomp) return nullptr;
    std::lock_guard<std::mutex> lock(mgr_mu_);
    auto it = xcomp_to_pane_.find(xcomp);
    if (it == xcomp_to_pane_.end()) {
        return nullptr;
    }
    auto pit = panes_.find(it->second);
    return (pit != panes_.end() && pit->second) ? pit->second.get() : nullptr;
}

void CodeDisplayCanvasManager::BindXComponent(const std::string& surface_id, OH_NativeXComponent* xcomp) {
    if (!xcomp) return;
    CodeDisplayCanvas* target = nullptr;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        const int32_t pane_id = ResolvePaneIdForSurface(surface_id);
        target = GetOrCreateLocked(pane_id);
        xcomp_to_pane_[xcomp] = pane_id;
    }
    target->BindXComponent(xcomp);
}

void CodeDisplayCanvasManager::SetEventCallback(std::function<void(const ViewportEvent&)> cb) {
    std::vector<CodeDisplayCanvas*> targets;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        shared_event_cb_ = cb;
        targets.reserve(panes_.size());
        for (auto& kv : panes_) {
            if (kv.second) {
                targets.push_back(kv.second.get());
            }
        }
    }
    for (auto* canvas : targets) {
        canvas->SetEventCallback(cb);
    }
}

void CodeDisplayCanvasManager::NotifySyntaxUpdated(const std::string& doc_key) {
    std::vector<CodeDisplayCanvas*> targets;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        targets.reserve(panes_.size());
        for (auto& kv : panes_) {
            if (kv.second) targets.push_back(kv.second.get());
        }
    }
    for (auto* canvas : targets) {
        canvas->NotifySyntaxUpdated(doc_key);
    }
}

void CodeDisplayCanvasManager::RefreshIfCurrent(const std::string& doc_key) {
    std::vector<CodeDisplayCanvas*> targets;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        targets.reserve(panes_.size());
        for (auto& kv : panes_) {
            if (kv.second) targets.push_back(kv.second.get());
        }
    }
    for (auto* canvas : targets) {
        canvas->RefreshIfCurrent(doc_key);
    }
}

void CodeDisplayCanvasManager::InvalidateDocumentEpoch(uint64_t doc_epoch) {
    std::vector<CodeDisplayCanvas*> targets;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        targets.reserve(panes_.size());
        for (auto& kv : panes_) {
            if (kv.second) targets.push_back(kv.second.get());
        }
    }
    for (auto* canvas : targets) {
        canvas->InvalidateDocumentEpoch(doc_epoch);
    }
}

void CodeDisplayCanvasManager::ClearFoldStateForDoc(const std::string& doc_key) {
    std::vector<CodeDisplayCanvas*> targets;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        targets.reserve(panes_.size());
        for (auto& kv : panes_) {
            if (kv.second) targets.push_back(kv.second.get());
        }
    }
    for (auto* canvas : targets) {
        canvas->ClearFoldStateForDoc(doc_key);
    }
}

void CodeDisplayCanvasManager::ClearFoldStateByPrefix(const std::string& prefix) {
    std::vector<CodeDisplayCanvas*> targets;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        targets.reserve(panes_.size());
        for (auto& kv : panes_) {
            if (kv.second) targets.push_back(kv.second.get());
        }
    }
    for (auto* canvas : targets) {
        canvas->ClearFoldStateByPrefix(prefix);
    }
}

void CodeDisplayCanvasManager::ClearGitGutterMarkersForDoc(const std::string& doc_key) {
    std::vector<CodeDisplayCanvas*> targets;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        targets.reserve(panes_.size());
        for (auto& kv : panes_) {
            if (kv.second) targets.push_back(kv.second.get());
        }
    }
    for (auto* canvas : targets) {
        canvas->ClearGitGutterMarkersForDoc(doc_key);
    }
}

void CodeDisplayCanvasManager::ClearGitGutterMarkersByPrefix(const std::string& prefix) {
    std::vector<CodeDisplayCanvas*> targets;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        targets.reserve(panes_.size());
        for (auto& kv : panes_) {
            if (kv.second) targets.push_back(kv.second.get());
        }
    }
    for (auto* canvas : targets) {
        canvas->ClearGitGutterMarkersByPrefix(prefix);
    }
}

void CodeDisplayCanvasManager::CenterMatchIfCurrent(
    const std::string& doc_key,
    uint32_t line_idx_0based,
    uint32_t start_char_col,
    uint32_t end_char_col,
    int32_t preferred_pane_id) {
    std::vector<CodeDisplayCanvas*> targets;
    CodeDisplayCanvas* preferred = nullptr;
    {
        std::lock_guard<std::mutex> lock(mgr_mu_);
        if (preferred_pane_id >= 0) {
            const int32_t clamped = (preferred_pane_id == 1) ? 1 : 0;
            auto it = panes_.find(clamped);
            if (it != panes_.end() && it->second) {
                preferred = it->second.get();
            }
        }
        targets.reserve(panes_.size());
        for (auto& kv : panes_) {
            if (kv.second) targets.push_back(kv.second.get());
        }
    }
    if (preferred_pane_id >= 0) {
        if (preferred) {
            preferred->CenterMatchIfCurrent(doc_key, line_idx_0based, start_char_col, end_char_col);
        }
        for (auto* canvas : targets) {
            if (canvas != preferred) {
                canvas->RefreshIfCurrent(doc_key);
            }
        }
        return;
    }
    for (auto* canvas : targets) {
        canvas->CenterMatchIfCurrent(doc_key, line_idx_0based, start_char_col, end_char_col);
    }
}

} // namespace codereader::render
