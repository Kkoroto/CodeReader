#ifndef CODEREADER_SEMANTIC_SEMANTIC_TYPES_H
#define CODEREADER_SEMANTIC_SEMANTIC_TYPES_H

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace codereader::semantic {

enum class LanguageId : uint8_t {
    UNKNOWN = 0,
    GDSCRIPT,
    CSHARP,
    CPP,
    JSON,
    JSON5,
    PYTHON,
    JAVA,
    C_LANG,
    RUST,
    JAVASCRIPT,
    TYPESCRIPT
};

enum class SymbolKind : uint8_t {
    CLASS = 1,
    STRUCT = 2,
    INTERFACE = 3,
    ENUM = 4,
    ENUM_MEMBER = 5,
    FUNCTION = 6,
    METHOD = 7,
    CONSTRUCTOR = 8,
    VARIABLE = 9,
    FIELD = 10,
    PROPERTY = 11,
    CONSTANT = 12,
    SIGNAL = 13,
    MODULE_OR_NAMESPACE = 14,
    TRAIT = 15,
    TYPE_ALIAS = 16,
    MACRO = 17,
    JSON_KEY = 18
};

enum class RelationKind : int {
    EXTENDS = 1,
    IMPLEMENTS = 2,
    OVERRIDES_METHOD = 3,
    PARTIAL_MERGE = 4
};

enum class RefKind : int {
    READ_OR_TYPE_REF = 1,
    CALL_INVOCATION = 2,
    INHERIT_REF = 3
};

enum class SemanticStatus : uint8_t {
    OK_SINGLE_TARGET = 0,
    OK_MULTIPLE_CANDIDATES,
    OK_REFERENCES_LIST,
    ALREADY_AT_DEFINITION,
    NO_IMPLEMENTATION_FOUND,
    UNRESOLVED_DYNAMIC_TYPE,
    EXTERNAL_DEPENDENCY_NO_SOURCE,
    NOT_APPLICABLE_DATA_FORMAT,
    NOT_A_SYMBOL_TOKEN,
    FILE_IN_LITE_OR_ERROR_MODE,
    INDEX_BUILDING_TRY_AGAIN,
    LANGUAGE_PENDING_MILESTONE,
    MISSING_COMPILE_CONTEXT
};

struct SemanticLocation {
    std::string rel_path;
    uint32_t line = 1;       // 1-based physical line
    uint32_t start_col = 0;  // 0-based Unicode char column
    uint32_t end_col = 0;    // 0-based Unicode char column
    SymbolKind kind = SymbolKind::FUNCTION;
    std::string container_name;
    std::string display_label;
};

struct SemanticNavResponse {
    bool ok = true;
    SemanticStatus status = SemanticStatus::NOT_A_SYMBOL_TOKEN;
    std::string symbol_name;
    std::string user_hint_message;
    std::vector<SemanticLocation> locations;

    std::string ToJson() const;
};

struct FileRecord {
    int64_t file_id = 0;
    std::string rel_path;
    uint64_t size_bytes = 0;
    int64_t mtime_ns = 0;
    LanguageId lang_id = LanguageId::UNKNOWN;
    int index_stage = 0; // 0: pending, 1: stage A done, 2: stage B done, 3: skipped (lite/error)
    int has_parse_err = 0;
};

struct SymbolRecord {
    int64_t sym_id = 0;
    std::string usr_key;
    std::string name;
    std::string name_lower;
    SymbolKind kind = SymbolKind::CLASS;
    std::string container_name;
    std::string signature_hint;
    int64_t file_id = 0;
    std::string rel_path; // populated on joins
    uint32_t start_line = 1;
    uint32_t start_col = 0;
    uint32_t end_line = 1;
    uint32_t end_col = 0;
    int is_definition = 1;
};

struct TypeRelationRecord {
    int64_t rel_id = 0;
    std::string sub_usr_key;
    std::string super_usr_key;
    RelationKind relation_kind = RelationKind::EXTENDS;
    int64_t file_id = 0;
};

struct ReferenceRecord {
    int64_t ref_id = 0;
    std::string target_usr_key;
    int64_t file_id = 0;
    std::string rel_path; // populated on joins
    uint32_t line = 1;
    uint32_t start_col = 0;
    uint32_t end_col = 0;
    RefKind ref_kind = RefKind::READ_OR_TYPE_REF;
    std::string line_snippet;
};

struct FileIndexBatch {
    std::vector<SymbolRecord> symbols;
    std::vector<TypeRelationRecord> type_relations;
    std::vector<std::string> file_deps; // normalized project-relative paths
    std::vector<std::pair<std::string, std::string>> meta_entries; // key -> value in index_meta
    bool has_parse_error = false;
};

class ISymbolLookupView {
public:
    virtual ~ISymbolLookupView() = default;

    virtual bool GetFileByRelPath(const std::string& rel_path, FileRecord& out) = 0;
    virtual bool GetFileById(int64_t file_id, FileRecord& out) = 0;
    virtual std::vector<SymbolRecord> FindSymbolsByUsr(const std::string& usr_key) = 0;
    virtual std::vector<SymbolRecord> FindSymbolsByName(const std::string& name) = 0;
    virtual std::vector<SymbolRecord> FindSymbolsByUsrPrefix(const std::string& usr_prefix) = 0;
    virtual std::vector<SymbolRecord> FindSymbolsInFile(int64_t file_id) = 0;
    virtual std::vector<TypeRelationRecord> FindRelationsBySub(const std::string& sub_usr_key) = 0;
    virtual std::vector<TypeRelationRecord> FindRelationsBySuper(
        const std::string& super_usr_key,
        int relation_kind_filter = 0) = 0;
    virtual std::vector<ReferenceRecord> FindReferencesByTarget(const std::string& target_usr_key) = 0;
    virtual std::string GetMetaValue(const std::string& key) = 0;
    virtual std::vector<std::pair<std::string, std::string>> FindMetaByPrefix(const std::string& prefix) = 0;
};

class ILanguageSemanticAdapter {
public:
    virtual ~ILanguageSemanticAdapter() = default;
    virtual LanguageId SupportedLanguage() const = 0;
    virtual void SetProjectContext(const std::string& /*root_path*/, const std::string& /*files_dir*/) {}

    virtual bool ExtractFileDeclarations(
        int64_t file_id,
        const std::string& rel_path,
        const std::string& utf8_content,
        FileIndexBatch& out_batch,
        const std::atomic<bool>& cancel_token) = 0;

    virtual bool ResolveFileReferences(
        int64_t file_id,
        const std::string& rel_path,
        const std::string& utf8_content,
        ISymbolLookupView& project_view,
        std::vector<ReferenceRecord>& out_refs,
        std::vector<TypeRelationRecord>& out_stage_b_relations,
        const std::atomic<bool>& cancel_token) = 0;

    virtual SemanticNavResponse QueryDefinition(
        const std::string& rel_path,
        const std::string& utf8_content,
        uint32_t line_1based,
        uint32_t char_col_0based,
        ISymbolLookupView& view) = 0;

    virtual SemanticNavResponse QueryImplementation(
        const std::string& rel_path,
        const std::string& utf8_content,
        uint32_t line_1based,
        uint32_t char_col_0based,
        ISymbolLookupView& view) = 0;

    virtual SemanticNavResponse QueryReferences(
        const std::string& rel_path,
        const std::string& utf8_content,
        uint32_t line_1based,
        uint32_t char_col_0based,
        ISymbolLookupView& view) = 0;
};

LanguageId DetectLanguageId(const std::string& file_name_or_rel_path);
const char* SymbolKindToString(SymbolKind kind);
const char* SemanticStatusToString(SemanticStatus status);

// Text coordinate utilities shared by P0 semantic adapters
struct LineIndexTable {
    std::vector<uint32_t> line_starts;
    std::vector<uint32_t> line_lengths;

    static LineIndexTable Build(const std::string& utf8);
    uint32_t CharColToByteOffset(const std::string& utf8, uint32_t line_1based, uint32_t char_col_0based) const;
    uint32_t ByteOffsetToCharCol(const std::string& utf8, uint32_t line_0based, uint32_t abs_byte) const;
    std::string GetLineSnippet(const std::string& utf8, uint32_t line_1based, size_t max_chars = 180) const;
};

} // namespace codereader::semantic

#endif // CODEREADER_SEMANTIC_SEMANTIC_TYPES_H
