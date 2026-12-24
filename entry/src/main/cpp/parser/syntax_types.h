#ifndef CODEREADER_PARSER_SYNTAX_TYPES_H
#define CODEREADER_PARSER_SYNTAX_TYPES_H

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "render/fold_projection_map.h"

namespace codereader::parser {

enum class SyntaxTokenKind : uint8_t {
    PLAIN = 0,
    KEYWORD,
    TYPE,
    FUNCTION,
    PROPERTY_OR_KEY,
    STRING,
    NUMBER,
    BOOL_OR_NULL,
    COMMENT,
    ANNOTATION,
    PUNCTUATION
};

struct LineTokenSpan {
    uint32_t start_byte = 0; // byte offset relative to raw line start
    uint32_t end_byte = 0;   // exclusive byte offset relative to raw line start
    SyntaxTokenKind kind = SyntaxTokenKind::PLAIN;
};

struct BracketMatchEntry {
    uint32_t partner_line = 0; // 0-based physical line
    uint32_t partner_col = 0;  // 0-based Unicode char column
    bool is_matched = false;
};

struct OutlineNode {
    std::string id;
    std::string name;
    std::string detail;
    std::string kind;
    uint32_t start_line = 1; // 1-based
    uint32_t end_line = 1;   // 1-based
    uint32_t start_col = 0;  // 0-based Unicode char column
    std::vector<OutlineNode> children;
};

inline uint64_t PackBracketPosKey(uint32_t line_0based, uint32_t char_col_0based) {
    return (static_cast<uint64_t>(line_0based) << 32) | static_cast<uint64_t>(char_col_0based);
}

struct ParsedSyntaxData {
    std::string language = "GENERIC_LEXICAL";
    bool is_data_format = false;
    bool has_syntax_error = false;
    std::vector<std::vector<LineTokenSpan>> line_tokens;
    std::vector<render::FoldRange> fold_ranges;
    std::vector<OutlineNode> outline;
    std::unordered_map<uint64_t, BracketMatchEntry> bracket_matches;
};

} // namespace codereader::parser

#endif // CODEREADER_PARSER_SYNTAX_TYPES_H
