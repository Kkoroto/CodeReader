#ifndef CODEREADER_SEMANTIC_JAVA_SEMANTIC_ADAPTER_H
#define CODEREADER_SEMANTIC_JAVA_SEMANTIC_ADAPTER_H

#include "semantic/semantic_types.h"

namespace codereader::semantic {

// P2 Java L3 Semantic Adapter (AT-LANG-07):
// - Auto-detects package roots (e.g. src/main/java) from package declarations & file paths
// - Supports explicit, wildcard (pkg.*), and static imports
// - Resolves class/interface/enum/record declarations, extends/implements multi-implementations,
//   @Override method overrides, overload disambiguation, and cross-package exact references
// - Honest boundary: java.*/javax.*/external .jar types return EXTERNAL_DEPENDENCY_NO_SOURCE
class JavaSemanticAdapter : public ILanguageSemanticAdapter {
public:
    LanguageId SupportedLanguage() const override { return LanguageId::JAVA; }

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

#endif // CODEREADER_SEMANTIC_JAVA_SEMANTIC_ADAPTER_H
