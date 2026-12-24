#ifndef CODEREADER_PARSER_TREE_SITTER_ENGINE_H
#define CODEREADER_PARSER_TREE_SITTER_ENGINE_H

#include <memory>
#include <string>
#include <vector>

#include "parser/syntax_types.h"
#include "text/document_buffer.h"

namespace codereader::parser {

enum class SyntaxLanguage {
    GDSCRIPT = 0,
    CSHARP,
    JSON,
    JSON5,
    CPP,
    C_LANG,
    JAVA,
    PYTHON,
    RUST,
    JAVASCRIPT,
    TYPESCRIPT,
    TSX,
    GENERIC_LEXICAL
};

struct ParseStructureResult {
    bool ok = false;
    std::string doc_key;
    std::string language = "GENERIC_LEXICAL";
    bool is_data_format = false;
    bool has_syntax_error = false;
    bool skipped_lite_mode = false;
    std::vector<OutlineNode> outline;
    std::vector<render::FoldRange> fold_ranges;
    std::string error_message;

    std::string ToJson() const;
};

class TreeSitterEngine {
public:
    static SyntaxLanguage DetectLanguage(const std::string& file_name_or_rel_path);
    static const char* LanguageToString(SyntaxLanguage lang);
    static bool IsDataFormatLanguage(SyntaxLanguage lang);

    // Parses TIER1_FULL DocumentBuffer using Tree-sitter v0.27.3 (for .gd, .cs, .json, .json5)
    // or generic lexical analyzer (for other extensions), attaches ParsedSyntaxData onto doc,
    // and returns the L2 outline + foldRanges result.
    static ParseStructureResult ParseDocument(
        const std::shared_ptr<const text::DocumentBuffer>& doc,
        const std::string& doc_key,
        const std::string& file_name_or_rel_path);
};

} // namespace codereader::parser

#endif // CODEREADER_PARSER_TREE_SITTER_ENGINE_H
