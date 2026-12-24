#include "text/line_column_mapper.h"

#include <algorithm>

namespace codereader::text {

ExpandedLineMapping BuildExpandedLineMapping(
    const char* line_utf8,
    size_t line_bytes,
    uint32_t tab_width,
    uint32_t initial_visual_col) {
    ExpandedLineMapping m;
    if (tab_width == 0) {
        tab_width = 4;
    }
    if (!line_utf8 || line_bytes == 0) {
        m.raw_char_col_to_u16.push_back(0);
        m.raw_char_col_to_raw_byte.push_back(0);
        m.u16_to_raw_char_col.push_back(0);
        return m;
    }

    m.expanded_utf8.reserve(line_bytes + 16);

    uint32_t visual_col = initial_visual_col;
    uint32_t raw_char_col = 0;
    uint32_t u16_pos = 0;
    size_t i = 0;

    while (i < line_bytes) {
        m.raw_char_col_to_u16.push_back(u16_pos);
        m.raw_char_col_to_raw_byte.push_back(static_cast<uint32_t>(i));

        uint8_t b0 = static_cast<uint8_t>(line_utf8[i]);
        if (b0 == '\t') {
            uint32_t spaces = tab_width - (visual_col % tab_width);
            for (uint32_t sp = 0; sp < spaces; ++sp) {
                m.expanded_utf8.push_back(' ');
                m.u16_to_raw_char_col.push_back(raw_char_col);
                u16_pos++;
                visual_col++;
            }
            i += 1;
            raw_char_col += 1;
        } else {
            size_t seq_len = 1;
            uint32_t u16_units = 1;
            if ((b0 & 0x80) == 0) {
                seq_len = 1;
            } else if ((b0 & 0xE0) == 0xC0 && i + 1 < line_bytes) {
                seq_len = 2;
            } else if ((b0 & 0xF0) == 0xE0 && i + 2 < line_bytes) {
                seq_len = 3;
            } else if ((b0 & 0xF8) == 0xF0 && i + 3 < line_bytes) {
                seq_len = 4;
                u16_units = 2; // Supplementary plane codepoint (>= U+10000) -> UTF-16 surrogate pair
            }
            m.expanded_utf8.append(line_utf8 + i, seq_len);
            for (uint32_t u = 0; u < u16_units; ++u) {
                m.u16_to_raw_char_col.push_back(raw_char_col);
            }
            u16_pos += u16_units;
            visual_col += 1;
            i += seq_len;
            raw_char_col += 1;
        }
    }

    m.raw_char_col_to_u16.push_back(u16_pos);
    m.raw_char_col_to_raw_byte.push_back(static_cast<uint32_t>(line_bytes));
    m.u16_to_raw_char_col.push_back(raw_char_col);
    m.total_u16_units = u16_pos;
    m.total_raw_chars = raw_char_col;
    return m;
}

uint32_t Utf16OffsetToCharCol(const ExpandedLineMapping& mapping, size_t u16_pos) {
    if (mapping.u16_to_raw_char_col.empty()) {
        return 0;
    }
    if (u16_pos >= mapping.u16_to_raw_char_col.size()) {
        return mapping.u16_to_raw_char_col.back();
    }
    return mapping.u16_to_raw_char_col[u16_pos];
}

uint32_t CharColToUtf16Offset(const ExpandedLineMapping& mapping, uint32_t char_col) {
    if (mapping.raw_char_col_to_u16.empty()) {
        return 0;
    }
    if (char_col >= mapping.raw_char_col_to_u16.size()) {
        return mapping.raw_char_col_to_u16.back();
    }
    return mapping.raw_char_col_to_u16[char_col];
}

uint32_t CharColToByteOffset(const ExpandedLineMapping& mapping, uint32_t char_col) {
    if (mapping.raw_char_col_to_raw_byte.empty()) {
        return 0;
    }
    if (char_col >= mapping.raw_char_col_to_raw_byte.size()) {
        return mapping.raw_char_col_to_raw_byte.back();
    }
    return mapping.raw_char_col_to_raw_byte[char_col];
}

uint32_t ByteOffsetToCharCol(const ExpandedLineMapping& mapping, uint32_t byte_off) {
    const auto& offsets = mapping.raw_char_col_to_raw_byte;
    if (offsets.empty()) {
        return 0;
    }
    if (byte_off >= offsets.back()) {
        return mapping.total_raw_chars;
    }
    auto it = std::upper_bound(offsets.begin(), offsets.end(), byte_off);
    if (it == offsets.begin()) {
        return 0;
    }
    return static_cast<uint32_t>((it - offsets.begin()) - 1);
}

std::string ExtractIdentifierAtCharCol(
    const char* line_utf8,
    size_t line_bytes,
    const ExpandedLineMapping& mapping,
    uint32_t char_col,
    uint32_t* out_start_col,
    uint32_t* out_end_col) {
    if (out_start_col) *out_start_col = char_col;
    if (out_end_col) *out_end_col = char_col;
    if (!line_utf8 || line_bytes == 0 || char_col >= mapping.total_raw_chars ||
        char_col + 1 >= mapping.raw_char_col_to_raw_byte.size()) {
        return "";
    }

    uint32_t b0 = mapping.raw_char_col_to_raw_byte[char_col];
    uint32_t b1 = mapping.raw_char_col_to_raw_byte[char_col + 1];
    if (b0 >= line_bytes || b1 > line_bytes || !IsIdentifierByte(static_cast<uint8_t>(line_utf8[b0]))) {
        return "";
    }

    uint32_t ts = b0;
    while (ts > 0 && IsIdentifierByte(static_cast<uint8_t>(line_utf8[ts - 1]))) {
        ts--;
    }
    uint32_t te = b1;
    while (te < line_bytes && IsIdentifierByte(static_cast<uint8_t>(line_utf8[te]))) {
        te++;
    }

    if (out_start_col) *out_start_col = ByteOffsetToCharCol(mapping, ts);
    if (out_end_col) *out_end_col = ByteOffsetToCharCol(mapping, te);
    return std::string(line_utf8 + ts, te - ts);
}

} // namespace codereader::text
