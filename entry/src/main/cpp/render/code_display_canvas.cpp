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
};

constexpr ThemeColors kDarkPalette = {
    0xFF181A1FU, // canvas
    0xFF181A1FU, // gutter
    0xFF2C313CU, // border
    0xFF222733U, // activeLine
    0xFFE2E8F0U, // activeGutterText
    0xFF6B7688U, // gutterText
    0xFFD8DEE9U, // codeText
    0xFFC792EAU, // keyword
    0xFF82AAFFU, // type
    0xFF60A5FAU, // function
    0xFF7DD3FCU, // propertyOrKey
    0xFFC3E88DU, // string
    0xFFF78C6CU, // number
    0xFFF472B6U, // boolOrNull
    0xFF6E7D96U, // comment
    0xFFFFCB6BU, // annotation
    0xFF89DDFFU, // punct
    0x4438BDF8U, // sameToken
    0x55EAB308U, // searchAll
    0x88F97316U, // searchCurrentFill
    0xFFF97316U, // searchCurrentBorder
    0x662563EBU, // selection
    0x3338BDF8U, // bracketMatchFill
    0xFF38BDF8U, // bracketMatchBorder
    0x33EF4444U, // bracketErrFill
    0xFFEF4444U, // bracketErrBorder
    0xFF282C34U, // foldBadgeFill
    0xFF4B5563U, // foldBadgeBorder
    0xFF9CA3AFU, // foldBadgeText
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

void DrawSolidRect(OH_Drawing_Canvas* canvas, float l, float t, float r, float b, uint32_t argb) {
    if (r <= l || b <= t) return;
    OH_Drawing_Brush* brush = OH_Drawing_BrushCreate();
    OH_Drawing_BrushSetColor(brush, argb);
    OH_Drawing_CanvasAttachBrush(canvas, brush);
    OH_Drawing_Rect* rect = OH_Drawing_RectCreate(l, t, r, b);
    OH_Drawing_CanvasDrawRect(canvas, rect);
    OH_Drawing_RectDestroy(rect);
    OH_Drawing_CanvasDetachBrush(canvas);
    OH_Drawing_BrushDestroy(brush);
}

void DrawBorderRect(
    OH_Drawing_Canvas* canvas,
    float l,
    float t,
    float r,
    float b,
    uint32_t argb,
    float width_px) {
    if (r <= l || b <= t) return;
    OH_Drawing_Pen* pen = OH_Drawing_PenCreate();
    OH_Drawing_PenSetColor(pen, argb);
    OH_Drawing_PenSetWidth(pen, width_px);
    OH_Drawing_CanvasAttachPen(canvas, pen);
    OH_Drawing_Rect* rect = OH_Drawing_RectCreate(l, t, r, b);
    OH_Drawing_CanvasDrawRect(canvas, rect);
    OH_Drawing_RectDestroy(rect);
    OH_Drawing_CanvasDetachPen(canvas);
    OH_Drawing_PenDestroy(pen);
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

void DrawSimpleText(
    OH_Drawing_Canvas* canvas,
    OH_Drawing_FontCollection* font_col,
    const char* text,
    double x,
    double y,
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
    OH_Drawing_TypographyPaint(typo, canvas, x, y);
    OH_Drawing_DestroyTypography(typo);
    OH_Drawing_DestroyTextStyle(style);
    OH_Drawing_DestroyTypographyHandler(h);
    OH_Drawing_DestroyTypographyStyle(ts);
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

void PaintTextBoxesForCharRange(
    OH_Drawing_Canvas* canvas,
    OH_Drawing_Typography* typo,
    const text::ExpandedLineMapping& mapping,
    uint32_t window_start_col,
    uint32_t global_start_col,
    uint32_t global_end_col,
    double draw_x,
    double cur_y,
    uint32_t fill_argb,
    uint32_t border_argb = 0,
    float border_width = 0.0f) {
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
        DrawSolidRect(canvas, l, t, r, b, fill_argb);
        if (border_argb != 0 && border_width > 0.0f) {
            DrawBorderRect(canvas, l, t, r, b, border_argb, border_width);
        }
    }
    OH_Drawing_TypographyDestroyTextBox(tb);
}

void OnSurfaceCreatedThunk(OH_NativeXComponent* c, void* w) { CodeDisplayCanvas::Instance().OnSurfaceCreated(c, w); }
void OnSurfaceChangedThunk(OH_NativeXComponent* c, void* w) { CodeDisplayCanvas::Instance().OnSurfaceChanged(c, w); }
void OnSurfaceDestroyedThunk(OH_NativeXComponent* c, void* w) { CodeDisplayCanvas::Instance().OnSurfaceDestroyed(c, w); }
void OnTouchEventThunk(OH_NativeXComponent* c, void* w) { CodeDisplayCanvas::Instance().OnTouchEvent(c, w); }
void OnMouseEventThunk(OH_NativeXComponent* c, void* w) { CodeDisplayCanvas::Instance().OnMouseEvent(c, w); }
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
    static CodeDisplayCanvas inst;
    return inst;
}

CodeDisplayCanvas::CodeDisplayCanvas() {
    vsync_ = OH_NativeVSync_Create("CodeReaderVSync", 15);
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
        typo_cache_.Clear();
        if (vsync_) {
            OH_NativeVSync_Destroy(vsync_);
            vsync_ = nullptr;
        }
    }
}

void CodeDisplayCanvas::BindXComponent(OH_NativeXComponent* xcomp) {
    if (!xcomp) return;
    std::lock_guard<std::mutex> lock(mutex_);
    xcomp_ = xcomp;
    OH_NativeXComponent_RegisterCallback(xcomp, &g_surface_cb);
    OH_NativeXComponent_RegisterMouseEventCallback(xcomp, &g_mouse_cb);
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
    uint32_t total_lines = doc_ ? std::max<uint32_t>(1, doc_->TotalLines()) : 1;
    uint32_t digits = std::max<uint32_t>(3, static_cast<uint32_t>(std::to_string(total_lines).size()));
    chevron_reserve_px_ = std::max(22.0, 14.0 * density_px_per_vp_);
    gutter_width_px_ = std::max(44.0 * density_px_per_vp_,
                                digits * (font_size_px_ * 0.62) + 12.0 * density_px_per_vp_ + chevron_reserve_px_);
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
    const double approx_h = std::max(16.0, font_size_px_ * 1.35);
    const double bottom_pad = std::min(vp_h * 0.15, std::max(24.0 * density_px_per_vp_, approx_h * 1.5));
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
    const double approx_h = std::max(16.0, font_size_px_ * 1.35);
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
            if (!keep_animating || top_line_idx_ != last_emitted_top_line_) {
                last_emitted_top_line_ = top_line_idx_;
                scroll_ev = BuildScrollStateEventLocked();
                emit_scroll = true;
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
    last_emitted_top_line_ = top_line_idx_;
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
    RequestVSyncLocked();
    return BuildStateSummaryJsonLocked(doc_ != nullptr);
}

double CodeDisplayCanvas::GetLineRowHeightLocked(uint32_t line_idx, double code_viewport_w) {
    CachedLineTypography* cached = GetOrBuildCachedLineLocked(line_idx, code_viewport_w);
    if (cached) {
        return cached->row_height_px;
    }
    return std::max(16.0, font_size_px_ * 1.35);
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
    const double approx_h = std::max(16.0, font_size_px_ * 1.35);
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
        StopFlingLocked();
        ResetOverscrollLocked();
        if (doc_key != doc_key_ || !doc_) return;
        CenterTargetLocked(line_idx_0based, start_char_col, end_char_col);
        last_emitted_top_line_ = top_line_idx_;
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
        RequestVSyncLocked();
    }
}

void CodeDisplayCanvas::InvalidateDocumentEpoch(uint64_t doc_epoch) {
    std::lock_guard<std::mutex> lock(mutex_);
    typo_cache_.EraseIf([doc_epoch](const LineTypoCacheKey& k) {
        return k.doc_epoch == doc_epoch;
    });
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
    has_bracket_highlight_ = false;
    if (!doc_) return;
    auto syntax = doc_->GetParsedSyntax();
    if (!syntax || syntax->bracket_matches.empty()) return;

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
    if (!found) return;

    has_bracket_highlight_ = true;
    bracket_primary_ = {line_idx_0, matched_col};
    bracket_is_matched_ = entry.is_matched;
    bracket_partner_ = {entry.partner_line, entry.partner_col};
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
    }
}

void CodeDisplayCanvas::OnSurfaceCreated(OH_NativeXComponent* component, void* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    xcomp_ = component;
    native_window_ = window;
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
    OH_NativeXComponent_GetXComponentSize(component, window, &width_px_, &height_px_);
    if (native_window_ && width_px_ > 0 && height_px_ > 0) {
        auto* nw = static_cast<OHNativeWindow*>(native_window_);
        OH_NativeWindow_NativeWindowHandleOpt(nw, SET_BUFFER_GEOMETRY,
            static_cast<int32_t>(width_px_), static_cast<int32_t>(height_px_));
    }
    RenderFrameLocked();
}

void CodeDisplayCanvas::OnSurfaceDestroyed(OH_NativeXComponent*, void* window) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (window == native_window_) {
        StopFlingLocked();
        ResetOverscrollLocked();
        native_window_ = nullptr;
        width_px_ = 0;
        height_px_ = 0;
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
    entry.row_height_px = std::max(font_size_px_ * 1.35, OH_Drawing_TypographyGetHeight(entry.code_typo));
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
    if (!bh || bh->fd < 0 || bh->size <= 0 || bh->stride <= 0) {
        OH_NativeWindow_NativeWindowAbortBuffer(nw, nw_buf);
        return;
    }

    void* pixels = ::mmap(bh->virAddr, static_cast<size_t>(bh->size), PROT_READ | PROT_WRITE, MAP_SHARED, bh->fd, 0);
    if (pixels == MAP_FAILED || !pixels) {
        OH_NativeWindow_NativeWindowAbortBuffer(nw, nw_buf);
        return;
    }

    OH_Drawing_Image_Info img_info {
        .width = bh->width,
        .height = bh->height,
        .colorType = COLOR_FORMAT_RGBA_8888,
        .alphaType = ALPHA_FORMAT_PREMUL
    };
    OH_Drawing_Bitmap* bitmap = OH_Drawing_BitmapCreateFromPixels(&img_info, pixels, static_cast<uint32_t>(bh->stride));
    OH_Drawing_Canvas* canvas = OH_Drawing_CanvasCreate();
    OH_Drawing_CanvasBind(canvas, bitmap);

    const ThemeColors& pal = GetPalette(is_dark_theme_);
    UpdateGutterWidthLocked();

    // Clear background & draw fixed left gutter + 1px divider border
    OH_Drawing_CanvasClear(canvas, pal.canvas);
    DrawSolidRect(canvas, 0.0f, 0.0f, static_cast<float>(gutter_width_px_), static_cast<float>(bh->height), pal.gutter);
    DrawSolidRect(canvas, static_cast<float>(gutter_width_px_ - 1.0), 0.0f,
                  static_cast<float>(gutter_width_px_), static_cast<float>(bh->height), pal.border);

    visible_lines_.clear();
    if (doc_ && doc_->TotalLines() > 0) {
        const uint32_t total_lines = doc_->TotalLines();
        ClampScrollLocked();

        double code_x_base = gutter_width_px_ + 8.0;
        double code_viewport_w = std::max(80.0, static_cast<double>(bh->width) - code_x_base - 8.0);
        TextPos sel_min = std::min(sel_anchor_, sel_focus_);
        TextPos sel_max = std::max(sel_anchor_, sel_focus_);

        search_nav::SearchViewportSnapshot search_snap =
            search_nav::InFileSearchManager::Instance().GetViewportSnapshot(doc_key_);
        static OH_Drawing_FontCollection* shared_fc = OH_Drawing_CreateSharedFontCollection();

        double cur_y = -top_line_sub_px_ + overscroll_y_px_;
        const bool use_fold_map = (fold_map_.TotalPhysicalLines() == total_lines &&
                                   !fold_map_.CollapsedRanges().empty());
        const uint32_t vis_total = use_fold_map ? fold_map_.VisibleRowCount() : total_lines;
        const uint32_t start_vis = use_fold_map ? fold_map_.PhysicalLine0ToVisibleRow(top_line_idx_) : top_line_idx_;

        for (uint32_t vis = start_vis; vis < vis_total && cur_y < static_cast<double>(bh->height); ++vis) {
            uint32_t l = use_fold_map ? fold_map_.VisibleRowToPhysicalLine0(vis) : vis;
            CachedLineTypography* cached = GetOrBuildCachedLineLocked(l, code_viewport_w);
            if (!cached || !cached->code_typo) {
                break;
            }
            const double row_h = cached->row_height_px;
            if (cur_y + row_h <= 0.0) {
                cur_y += row_h;
                continue;
            }
            const bool is_active = (static_cast<int32_t>(l) == active_line_idx_);
            const bool is_foldable = (FindFoldableRangeLocked(l + 1) != nullptr);
            const bool is_collapsed = is_foldable && fold_map_.IsFoldCollapsed1Based(l + 1);

            // Layer 1: Active physical line background bar (across gutter + code area)
            if (is_active) {
                DrawSolidRect(canvas, 0.0f, static_cast<float>(cur_y),
                              static_cast<float>(bh->width), static_cast<float>(cur_y + row_h), pal.active_line);
                DrawSolidRect(canvas, 0.0f, static_cast<float>(cur_y),
                              static_cast<float>(gutter_width_px_), static_cast<float>(cur_y + row_h), pal.active_line);
                DrawSolidRect(canvas, static_cast<float>(gutter_width_px_ - 1.0), static_cast<float>(cur_y),
                              static_cast<float>(gutter_width_px_), static_cast<float>(cur_y + row_h), pal.border);
            }

            // Gutter physical line number printed ONCE at top (soft-wrap continuation rows stay blank!)
            if (is_active) {
                OH_Drawing_Typography* active_g = BuildGutterLineTypography(
                    shared_fc, l + 1, font_size_px_, gutter_width_px_ - chevron_reserve_px_ - 6.0, pal.active_gutter_text);
                OH_Drawing_TypographyPaint(active_g, canvas, 4.0, cur_y);
                OH_Drawing_DestroyTypography(active_g);
            } else if (cached->gutter_typo) {
                OH_Drawing_TypographyPaint(cached->gutter_typo, canvas, 4.0, cur_y);
            }

            // Fold chevron (▾ expanded / ▸ collapsed) on the right side of the gutter
            if (is_foldable) {
                double chev_x = gutter_width_px_ - chevron_reserve_px_ + 2.0;
                const char* chev_glyph = is_collapsed ? "\xE2\x96\xB8" : "\xE2\x96\xBE"; // ▸ or ▾
                uint32_t chev_color = is_collapsed ? pal.active_gutter_text : pal.gutter_text;
                DrawSimpleText(canvas, shared_fc, chev_glyph, chev_x, cur_y, font_size_px_ * 0.88, chev_color);
            }

            // Clip code region to the right of fixed gutter
            OH_Drawing_CanvasSave(canvas);
            OH_Drawing_Rect* clip = OH_Drawing_RectCreate(
                static_cast<float>(gutter_width_px_), static_cast<float>(std::max(0.0, cur_y)),
                static_cast<float>(bh->width), static_cast<float>(cur_y + row_h));
            OH_Drawing_CanvasClipRect(canvas, clip, INTERSECT, false);
            OH_Drawing_RectDestroy(clip);

            double draw_x = code_x_base - (soft_wrap_ ? 0.0 : scroll_x_px_) + overscroll_x_px_ + cached->window_prefix_px;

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
                            // Convert expanded UTF-8 byte offsets -> raw char cols via raw string or direct search
                            // Since highlighted_token_ has no tabs, map expanded bytes to UTF-16 directly:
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
                                    DrawSolidRect(canvas,
                                        static_cast<float>(draw_x + OH_Drawing_GetLeftFromTextBox(tb, static_cast<int>(bi))),
                                        static_cast<float>(cur_y + OH_Drawing_GetTopFromTextBox(tb, static_cast<int>(bi))),
                                        static_cast<float>(draw_x + OH_Drawing_GetRightFromTextBox(tb, static_cast<int>(bi))),
                                        static_cast<float>(cur_y + OH_Drawing_GetBottomFromTextBox(tb, static_cast<int>(bi))),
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
                            PaintTextBoxesForCharRange(
                                canvas, cached->code_typo, cached->mapping,
                                cached->window_start_char_col,
                                m.start_char_col, m.end_char_col,
                                draw_x, cur_y,
                                pal.search_current_fill,
                                pal.search_current_border,
                                1.5f);
                        } else {
                            PaintTextBoxesForCharRange(
                                canvas, cached->code_typo, cached->mapping,
                                cached->window_start_char_col,
                                m.start_char_col, m.end_char_col,
                                draw_x, cur_y,
                                pal.search_all);
                        }
                    }
                }
            }

            // Layer 5: Cross-line character selection
            if (has_selection_ && l >= sel_min.line_idx && l <= sel_max.line_idx) {
                uint32_t cs = (l == sel_min.line_idx) ? sel_min.char_col : 0;
                uint32_t ce = (l == sel_max.line_idx) ? sel_max.char_col : UINT32_MAX;
                PaintTextBoxesForCharRange(
                    canvas, cached->code_typo, cached->mapping,
                    cached->window_start_char_col,
                    cs, ce,
                    draw_x, cur_y,
                    pal.selection);
            }

            // Layer 6: Paired or unclosed bracket match highlight box
            if (has_bracket_highlight_) {
                uint32_t fill_c = bracket_is_matched_ ? pal.bracket_match_fill : pal.bracket_err_fill;
                uint32_t border_c = bracket_is_matched_ ? pal.bracket_match_border : pal.bracket_err_border;
                float bw = bracket_is_matched_ ? 1.5f : 2.0f;
                if (l == bracket_primary_.line_idx) {
                    PaintTextBoxesForCharRange(
                        canvas, cached->code_typo, cached->mapping,
                        cached->window_start_char_col,
                        bracket_primary_.char_col, bracket_primary_.char_col + 1,
                        draw_x, cur_y, fill_c, border_c, bw);
                }
                if (bracket_is_matched_ && l == bracket_partner_.line_idx &&
                    !(bracket_partner_ == bracket_primary_)) {
                    PaintTextBoxesForCharRange(
                        canvas, cached->code_typo, cached->mapping,
                        cached->window_start_char_col,
                        bracket_partner_.char_col, bracket_partner_.char_col + 1,
                        draw_x, cur_y, fill_c, border_c, bw);
                }
            }

            OH_Drawing_TypographyPaint(cached->code_typo, canvas, draw_x, cur_y);

            // Collapsed {...} badge pill immediately after collapsed start_line text
            if (is_collapsed) {
                double text_w = OH_Drawing_TypographyGetMaxIntrinsicWidth(cached->code_typo);
                float pill_x = static_cast<float>(draw_x + text_w + 10.0);
                float pill_y = static_cast<float>(cur_y + 2.0);
                float pill_w = static_cast<float>(font_size_px_ * 3.2);
                float pill_h = static_cast<float>(std::max(14.0, font_size_px_ * 1.15));
                DrawSolidRect(canvas, pill_x, pill_y, pill_x + pill_w, pill_y + pill_h, pal.fold_badge_fill);
                DrawBorderRect(canvas, pill_x, pill_y, pill_x + pill_w, pill_y + pill_h, pal.fold_badge_border, 1.0f);
                DrawSimpleText(canvas, shared_fc, "{...}", pill_x + 4.0, cur_y + 1.0,
                               font_size_px_ * 0.82, pal.fold_badge_text);
            }

            OH_Drawing_CanvasRestore(canvas);

            visible_lines_.push_back(VisibleLineEntry{
                l, cur_y, row_h, cached->window_start_char_col, cached->window_prefix_px
            });
            cur_y += row_h;
        }
    }

    OH_Drawing_CanvasDestroy(canvas);
    OH_Drawing_BitmapDestroy(bitmap);
    ::munmap(pixels, static_cast<size_t>(bh->size));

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
                RequestVSyncLocked();

                ViewportEvent ev;
                ev.type = "CONTEXT_MENU";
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
                        RequestVSyncLocked();

                        ViewportEvent ev;
                        ev.type = "DRAG_SELECTING";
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
                        last_emitted_top_line_ = top_line_idx_;
                        pending_events.push_back(BuildScrollStateEventLocked());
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
                        RequestVSyncLocked();

                        ViewportEvent ev;
                        ev.type = "TAP";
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
                ev.doc_key = doc_key_;
                ev.line = sel_focus_.line_idx + 1;
                ev.col = sel_focus_.char_col;
                ev.x_px = tev.x;
                ev.y_px = tev.y;
                ev.x_vp = tev.x / density_px_per_vp_;
                ev.y_vp = tev.y / density_px_per_vp_;
                ev.selected_text = ExtractSelectedTextLocked();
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

    ViewportEvent pending_event;
    bool has_event = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (mev.action == OH_NATIVEXCOMPONENT_MOUSE_PRESS) {
            StopFlingLocked();
            ResetOverscrollLocked();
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

                if (mev.button == OH_NATIVEXCOMPONENT_LEFT_BUTTON && CheckMouseCtrlModifierPressed(component)) {
                    highlighted_token_ = tok;
                    has_selection_ = false;
                    UpdateBracketHighlightLocked(l_idx, c_col);
                    RequestVSyncLocked();

                    pending_event.type = "CTRL_CLICK";
                    pending_event.doc_key = doc_key_;
                    pending_event.line = l_idx + 1;
                    pending_event.col = c_col;
                    pending_event.byte_offset = b_off;
                    pending_event.x_px = mev.x;
                    pending_event.y_px = mev.y;
                    pending_event.x_vp = mev.x / density_px_per_vp_;
                    pending_event.y_vp = mev.y / density_px_per_vp_;
                    pending_event.token = tok;
                    pending_event.hit_char = h_char;
                    pending_event.font_size_fp = font_size_fp_;
                    pending_event.top_physical_line = top_line_idx_ + 1;
                    pending_event.top_line_sub_px = top_line_sub_px_;
                    pending_event.scroll_x_px = scroll_x_px_;
                    pending_event.active_line = static_cast<uint32_t>(active_line_idx_) + 1;
                    has_event = true;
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
                    RequestVSyncLocked();
                }
            }
        } else if (mev.action == OH_NATIVEXCOMPONENT_MOUSE_RELEASE) {
            uint32_t l_idx = 0, c_col = 0, b_off = 0;
            std::string h_char, tok;
            bool hit = HitTestLocked(mev.x, mev.y, l_idx, c_col, b_off, h_char, tok);
            if (mouse_dragging_ && has_selection_) {
                pending_event.type = "SELECTION_READY";
                pending_event.doc_key = doc_key_;
                pending_event.line = sel_focus_.line_idx + 1;
                pending_event.col = sel_focus_.char_col;
                pending_event.x_px = mev.x;
                pending_event.y_px = mev.y;
                pending_event.x_vp = mev.x / density_px_per_vp_;
                pending_event.y_vp = mev.y / density_px_per_vp_;
                pending_event.selected_text = ExtractSelectedTextLocked();
                pending_event.font_size_fp = font_size_fp_;
                pending_event.top_physical_line = top_line_idx_ + 1;
                pending_event.top_line_sub_px = top_line_sub_px_;
                pending_event.scroll_x_px = scroll_x_px_;
                pending_event.active_line = static_cast<uint32_t>(std::max(0, active_line_idx_)) + 1;
                has_event = true;
            } else if (hit && mouse_drag_button_ == OH_NATIVEXCOMPONENT_RIGHT_BUTTON) {
                active_line_idx_ = static_cast<int32_t>(l_idx);
                if (!has_selection_) {
                    highlighted_token_ = tok;
                }
                RequestVSyncLocked();
                pending_event.type = "CONTEXT_MENU";
                pending_event.doc_key = doc_key_;
                pending_event.line = l_idx + 1;
                pending_event.col = c_col;
                pending_event.byte_offset = b_off;
                pending_event.x_px = mev.x;
                pending_event.y_px = mev.y;
                pending_event.x_vp = mev.x / density_px_per_vp_;
                pending_event.y_vp = mev.y / density_px_per_vp_;
                pending_event.token = tok;
                pending_event.hit_char = h_char;
                pending_event.selected_text = has_selection_ ? ExtractSelectedTextLocked() : tok;
                pending_event.font_size_fp = font_size_fp_;
                pending_event.top_physical_line = top_line_idx_ + 1;
                pending_event.top_line_sub_px = top_line_sub_px_;
                pending_event.scroll_x_px = scroll_x_px_;
                pending_event.active_line = static_cast<uint32_t>(active_line_idx_) + 1;
                has_event = true;
            } else if (hit && mouse_drag_button_ == OH_NATIVEXCOMPONENT_LEFT_BUTTON) {
                ViewportEvent fold_ev;
                if (TryHandleFoldChevronTapLocked(mev.x, mev.y, fold_ev)) {
                    pending_event = std::move(fold_ev);
                    has_event = true;
                } else {
                    active_line_idx_ = static_cast<int32_t>(l_idx);
                    highlighted_token_ = tok;
                    has_selection_ = false;
                    UpdateBracketHighlightLocked(l_idx, c_col);
                    RequestVSyncLocked();
                    pending_event.type = "TAP";
                    pending_event.doc_key = doc_key_;
                    pending_event.line = l_idx + 1;
                    pending_event.col = c_col;
                    pending_event.byte_offset = b_off;
                    pending_event.x_px = mev.x;
                    pending_event.y_px = mev.y;
                    pending_event.x_vp = mev.x / density_px_per_vp_;
                    pending_event.y_vp = mev.y / density_px_per_vp_;
                    pending_event.token = tok;
                    pending_event.hit_char = h_char;
                    pending_event.font_size_fp = font_size_fp_;
                    pending_event.top_physical_line = top_line_idx_ + 1;
                    pending_event.top_line_sub_px = top_line_sub_px_;
                    pending_event.scroll_x_px = scroll_x_px_;
                    pending_event.active_line = static_cast<uint32_t>(active_line_idx_) + 1;
                    has_event = true;
                }
            }
            mouse_dragging_ = false;
            mouse_drag_button_ = 0;
        }
    }

    if (has_event) {
        EmitEvent(pending_event);
    }
}

} // namespace codereader::render
