#ifndef CODEREADER_SEMANTIC_PYTHON_SEMANTIC_ADAPTER_H
#define CODEREADER_SEMANTIC_PYTHON_SEMANTIC_ADAPTER_H

#include "semantic/semantic_types.h"

namespace codereader::semantic {

// P2 Python L3 Static PEP 484 Semantic Adapter (AT-LANG-06):
// - Resolves absolute & relative imports (import a.b, from ..pkg import Service, aliases)
// - Resolves PEP 484 type annotations (param: Service, -> User, var: Type, self.attr: Type)
//   and direct constructor call bindings (svc = Service())
// - Supports class inheritance & subclass method override navigation (QueryImplementation)
// - Honest boundaries: untyped dynamic params (def run(obj): obj.exec()) strictly return
//   UNRESOLVED_DYNAMIC_TYPE; external pip/stdlib modules return EXTERNAL_DEPENDENCY_NO_SOURCE
class PythonSemanticAdapter : public ILanguageSemanticAdapter {
public:
    LanguageId SupportedLanguage() const override { return LanguageId::PYTHON; }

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

#endif // CODEREADER_SEMANTIC_PYTHON_SEMANTIC_ADAPTER_H
