#ifndef CODEREADER_SEMANTIC_RUST_SEMANTIC_ADAPTER_H
#define CODEREADER_SEMANTIC_RUST_SEMANTIC_ADAPTER_H

#include <string>

#include "semantic/semantic_types.h"

namespace codereader::semantic {

// P3 Rust L3 Semantic Adapter (AT-LANG-09):
// - Detects Cargo.toml crate roots (src/lib.rs, src/main.rs) and resolves mod trees
// - Resolves use crate::/super::/self::/as paths and pub use re-exports
// - Supports struct/enum/trait/fn/const/type-alias/impl blocks and trait -> impl Trait for Type navigation
// - Honest boundaries: external crates (std/serde/etc.) and proc-macro/derive generated items
class RustSemanticAdapter : public ILanguageSemanticAdapter {
public:
    LanguageId SupportedLanguage() const override { return LanguageId::RUST; }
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

private:
    std::string root_path_;
    std::string files_dir_;
};

} // namespace codereader::semantic

#endif // CODEREADER_SEMANTIC_RUST_SEMANTIC_ADAPTER_H
