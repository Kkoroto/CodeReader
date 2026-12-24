#ifndef CODEREADER_SEMANTIC_JSTS_SEMANTIC_ADAPTER_H
#define CODEREADER_SEMANTIC_JSTS_SEMANTIC_ADAPTER_H

#include <string>
#include <utility>
#include <vector>

#include "semantic/semantic_types.h"

namespace codereader::semantic {

struct TsConfigPathRule {
    std::string alias_prefix;  // e.g. "@core/"
    std::string alias_suffix;  // e.g. ""
    bool has_wildcard = false;
    std::vector<std::string> target_templates; // e.g. "src/core/*"
};

// P3 JavaScript & TypeScript L3 Semantic Adapter (AT-LANG-10 & AT-LANG-11):
// - On OHOS (CODEREADER_HAS_OXC_FFI): links libcodereader_rust_ffi.a (oxc + oxc_resolver)
//   for module resolution & lexical scope verification alongside Tree-sitter JS/TS/TSX AST
// - Supports nested lexical/closure scope shadowing (inner const shadows outer const with 0 bleed)
// - Supports ESM import/export, CommonJS require/module.exports, tsconfig.json paths aliases,
//   ES6 class extends, TypeScript interface -> class implements, and typed member access
// - Honest boundaries: untyped dynamic object properties return UNRESOLVED_DYNAMIC_TYPE;
//   node_modules / runtime built-ins return EXTERNAL_DEPENDENCY_NO_SOURCE
class JsTsSemanticAdapter : public ILanguageSemanticAdapter {
public:
    explicit JsTsSemanticAdapter(LanguageId lang = LanguageId::TYPESCRIPT);
    ~JsTsSemanticAdapter() override = default;

    LanguageId SupportedLanguage() const override { return lang_; }
    void SetProjectContext(const std::string& root_path, const std::string& files_dir) override;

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

    // Expose oxc FFI runtime probe (returns ABI version on OHOS, 0 on host)
    static uint32_t OxcFfiAbiVersion();

private:
    void EnsureTsConfigLoaded();

    LanguageId lang_ = LanguageId::TYPESCRIPT;
    std::string root_path_;
    std::string files_dir_;
    bool tsconfig_loaded_ = false;
    std::string tsconfig_base_url_;
    std::vector<TsConfigPathRule> tsconfig_paths_;
};

} // namespace codereader::semantic

#endif // CODEREADER_SEMANTIC_JSTS_SEMANTIC_ADAPTER_H
