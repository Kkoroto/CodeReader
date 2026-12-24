#ifndef CODEREADER_TEXT_LINE_COLUMN_MAPPER_H
#define CODEREADER_TEXT_LINE_COLUMN_MAPPER_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace codereader::text {

struct ExpandedLineMapping {
    std::string expanded_utf8;
    uint32_t total_u16_units = 0;
    uint32_t total_raw_chars = 0;
    std::vector<uint32_t> u16_to_raw_char_col;     // size: total_u16_units + 1
    std::vector<uint32_t> raw_char_col_to_u16;     // size: total_raw_chars + 1
    std::vector<uint32_t> raw_char_col_to_raw_byte; // size: total_raw_chars + 1
};

inline bool IsIdentifierByte(uint8_t c) {
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') ||
           c == '_' ||
           c >= 0x80;
}

// Expands tabs to tab_width (default 4) stops and builds bidirectional UTF-16 <-> Unicode char <-> raw byte maps.
// Optionally takes an initial visual_col offset when mapping a horizontal slice of a longer line.
ExpandedLineMapping BuildExpandedLineMapping(
    const char* line_utf8,
    size_t line_bytes,
    uint32_t tab_width = 4,
    uint32_t initial_visual_col = 0);

uint32_t Utf16OffsetToCharCol(const ExpandedLineMapping& mapping, size_t u16_pos);
uint32_t CharColToUtf16Offset(const ExpandedLineMapping& mapping, uint32_t char_col);
uint32_t CharColToByteOffset(const ExpandedLineMapping& mapping, uint32_t char_col);
uint32_t ByteOffsetToCharCol(const ExpandedLineMapping& mapping, uint32_t byte_off);

// Extracts the full identifier token surrounding char_col using IsIdentifierByte boundaries.
// Returns empty string if char_col is out of range or not on an identifier byte.
std::string ExtractIdentifierAtCharCol(
    const char* line_utf8,
    size_t line_bytes,
    const ExpandedLineMapping& mapping,
    uint32_t char_col,
    uint32_t* out_start_col = nullptr,
    uint32_t* out_end_col = nullptr);

} // namespace codereader::text

#endif // CODEREADER_TEXT_LINE_COLUMN_MAPPER_H
