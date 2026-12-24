#ifndef CODEREADER_INDEX_SQLITE_INDEX_STORE_H
#define CODEREADER_INDEX_SQLITE_INDEX_STORE_H

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "semantic/semantic_types.h"

struct sqlite3;

namespace codereader::index {

struct SymbolSearchItem {
    std::string name;
    semantic::SymbolKind kind = semantic::SymbolKind::CLASS;
    std::string container_name;
    std::string signature_hint;
    std::string rel_path;
    uint32_t line = 1;
    uint32_t start_col = 0;
    uint32_t end_col = 0;
};

struct SymbolSearchResult {
    bool ok = false;
    bool index_ready = false;
    uint32_t index_percent = 0;
    uint32_t total_matches = 0;
    std::vector<SymbolSearchItem> items;
    std::string error_message;

    std::string ToJson() const;
};

struct PersistedIndexStats {
    bool exists = false;
    bool schema_valid = false;
    bool index_complete = false;
    uint64_t total_files = 0;
    uint64_t indexed_files = 0;
    uint64_t total_symbols = 0;
};

class SqliteSymbolLookupView : public semantic::ISymbolLookupView {
public:
    explicit SqliteSymbolLookupView(const std::string& db_path);
    ~SqliteSymbolLookupView() override;

    SqliteSymbolLookupView(const SqliteSymbolLookupView&) = delete;
    SqliteSymbolLookupView& operator=(const SqliteSymbolLookupView&) = delete;

    bool IsOpen() const { return db_ != nullptr; }

    bool GetFileByRelPath(const std::string& rel_path, semantic::FileRecord& out) override;
    bool GetFileById(int64_t file_id, semantic::FileRecord& out) override;
    std::vector<semantic::SymbolRecord> FindSymbolsByUsr(const std::string& usr_key) override;
    std::vector<semantic::SymbolRecord> FindSymbolsByName(const std::string& name) override;
    std::vector<semantic::SymbolRecord> FindSymbolsByUsrPrefix(const std::string& usr_prefix) override;
    std::vector<semantic::SymbolRecord> FindSymbolsInFile(int64_t file_id) override;
    std::vector<semantic::TypeRelationRecord> FindRelationsBySub(const std::string& sub_usr_key) override;
    std::vector<semantic::TypeRelationRecord> FindRelationsBySuper(
        const std::string& super_usr_key,
        int relation_kind_filter = 0) override;
    std::vector<semantic::ReferenceRecord> FindReferencesByTarget(const std::string& target_usr_key) override;
    std::string GetMetaValue(const std::string& key) override;
    std::vector<std::pair<std::string, std::string>> FindMetaByPrefix(const std::string& prefix) override;

private:
    sqlite3* db_ = nullptr;
};

class SqliteIndexWriter {
public:
    SqliteIndexWriter(const std::string& db_path, std::shared_ptr<std::mutex> db_mutex);
    ~SqliteIndexWriter();

    SqliteIndexWriter(const SqliteIndexWriter&) = delete;
    SqliteIndexWriter& operator=(const SqliteIndexWriter&) = delete;

    bool OpenAndEnsureSchema(bool force_rebuild);
    void Close();

    bool BeginTransaction();
    bool CommitTransaction();
    void RollbackTransaction();

    std::vector<semantic::FileRecord> LoadAllFiles();
    bool UpsertFile(
        const std::string& rel_path,
        uint64_t size_bytes,
        int64_t mtime_ns,
        semantic::LanguageId lang_id,
        int index_stage,
        int has_parse_err,
        int64_t& out_file_id);
    bool DeleteFileById(int64_t file_id);
    bool UpdateFileStage(int64_t file_id, int index_stage, int has_parse_err);

    bool ReplaceFileStageAData(int64_t file_id, const semantic::FileIndexBatch& batch);
    bool ReplaceFileStageBData(
        int64_t file_id,
        const std::vector<semantic::ReferenceRecord>& refs,
        const std::vector<semantic::TypeRelationRecord>& stage_b_relations);

    std::vector<std::string> FindReverseDependents(const std::string& dep_rel_path_norm);

    bool SetMeta(const std::string& key, const std::string& value);
    bool DeleteMetaByPrefix(const std::string& prefix);
    std::string GetMeta(const std::string& key);

    uint64_t CountDeclarationSymbols();
    uint64_t CountFiles();

private:
    bool ExecSql(const char* sql);
    bool CreateSchemaTables();
    bool DropAllTables();
    void CleanupFileMetaKeys(int64_t file_id);

    std::string db_path_;
    std::shared_ptr<std::mutex> mutex_;
    std::unique_lock<std::mutex> lock_;
    sqlite3* db_ = nullptr;
};

class SqliteIndexStore {
public:
    static bool BuildSafeDbPath(
        const std::string& files_dir,
        const std::string& project_id,
        std::string& out_db_path);

    static std::unique_ptr<SqliteIndexWriter> OpenWriter(
        const std::string& files_dir,
        const std::string& project_id,
        bool force_rebuild);

    static std::unique_ptr<SqliteSymbolLookupView> OpenReadOnlyView(
        const std::string& files_dir,
        const std::string& project_id);

    static PersistedIndexStats ReadPersistedStats(
        const std::string& files_dir,
        const std::string& project_id);

    static SymbolSearchResult SearchSymbols(
        const std::string& files_dir,
        const std::string& project_id,
        const std::string& query,
        bool case_sensitive,
        uint32_t max_results,
        bool index_ready,
        uint32_t index_percent);
};

} // namespace codereader::index

#endif // CODEREADER_INDEX_SQLITE_INDEX_STORE_H
