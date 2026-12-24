#ifndef CODEREADER_SEMANTIC_CPP_SEMANTIC_ADAPTER_H
#define CODEREADER_SEMANTIC_CPP_SEMANTIC_ADAPTER_H

#include <memory>
#include <string>

#include "semantic/compile_commands_db.h"
#include "semantic/semantic_types.h"

namespace codereader::semantic {

// Unified P1 C++ & P2 C semantic adapter:
// - Uses CompileCommandsDb (cross-machine compile_commands.json remapping + project-local -I fallback)
// - On OHOS (CODEREADER_HAS_LIBCLANG): invokes in-process libclang.so with immediate
//   clang_disposeTranslationUnit and TMPDIR/crash-recovery sandbox isolation, backed by Tree-sitter C/C++
// - On Host & header/fallback paths: uses Tree-sitter C/C++ scoped semantic analyzer with strict
//   struct-field isolation, static file-scope isolation, overload matching, and honest
//   MISSING_COMPILE_CONTEXT boundary reporting.
class CppSemanticAdapter : public ILanguageSemanticAdapter {
public:
    explicit CppSemanticAdapter(LanguageId lang = LanguageId::CPP);
    ~CppSemanticAdapter() override = default;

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

    static bool ShouldTreatHeaderAsCpp(const std::string& rel_path, const std::string& utf8_content);

private:
    void EnsureCompileDbLoaded();

    LanguageId lang_ = LanguageId::CPP;
    std::string root_path_;
    std::string files_dir_;
    bool db_loaded_ = false;
    CompileCommandsDb compile_db_;
};

} // namespace codereader::semantic

#endif // CODEREADER_SEMANTIC_CPP_SEMANTIC_ADAPTER_H
