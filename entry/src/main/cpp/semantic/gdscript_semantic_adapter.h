#ifndef CODEREADER_SEMANTIC_GDSCRIPT_SEMANTIC_ADAPTER_H
#define CODEREADER_SEMANTIC_GDSCRIPT_SEMANTIC_ADAPTER_H

#include <string>
#include <utility>
#include <vector>

#include "semantic/semantic_types.h"

namespace codereader::semantic {

struct GdscriptAutoloadEntry {
    std::string name;
    std::string rel_path;
};

class GdscriptSemanticAdapter : public ILanguageSemanticAdapter {
public:
    LanguageId SupportedLanguage() const override { return LanguageId::GDSCRIPT; }

    static std::vector<GdscriptAutoloadEntry> ParseProjectGodotAutoloads(const std::string& content);

    bool ExtractFileDeclarations(
        int64_t file_id,
        const std::string& rel_path,
        const std::string& utf8_content,
        FileIndexBatch& out_batch,
        const std::atomic<bool>& cancel_token) override;

    bool ResolveFileReferences(
        int64_t file_id,
        const std::string& rel_path,
        const std::string& utf8_content,
        ISymbolLookupView& project_view,
        std::vector<ReferenceRecord>& out_refs,
        std::vector<TypeRelationRecord>& out_stage_b_relations,
        const std::atomic<bool>& cancel_token) override;

    SemanticNavResponse QueryDefinition(
        const std::string& rel_path,
        const std::string& utf8_content,
        uint32_t line_1based,
        uint32_t char_col_0based,
        ISymbolLookupView& view) override;

    SemanticNavResponse QueryImplementation(
        const std::string& rel_path,
        const std::string& utf8_content,
        uint32_t line_1based,
        uint32_t char_col_0based,
        ISymbolLookupView& view) override;

    SemanticNavResponse QueryReferences(
        const std::string& rel_path,
        const std::string& utf8_content,
        uint32_t line_1based,
        uint32_t char_col_0based,
        ISymbolLookupView& view) override;
};

} // namespace codereader::semantic

#endif // CODEREADER_SEMANTIC_GDSCRIPT_SEMANTIC_ADAPTER_H
