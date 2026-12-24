#ifndef CODEREADER_SEMANTIC_SEMANTIC_SERVICE_H
#define CODEREADER_SEMANTIC_SEMANTIC_SERVICE_H

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

#include "bridge/task_scheduler.h"
#include "index/sqlite_index_store.h"
#include "semantic/semantic_types.h"

namespace codereader::semantic {

struct SemanticIndexResult {
    bool ok = false;
    bool cancelled = false;
    bool reused_cached_index = false;
    uint64_t indexed_files = 0;
    uint64_t total_files = 0;
    uint64_t total_symbols = 0;
    double elapsed_ms = 0.0;
    std::string error_message;

    std::string ToJson() const;
};

struct ProjectIndexStatus {
    bool ok = true;
    std::string project_id;
    std::string state = "IDLE"; // IDLE | INDEXING | READY
    uint32_t percent = 0;
    uint64_t indexed_files = 0;
    uint64_t total_files = 0;
    uint64_t total_symbols = 0;
    bool stage_a_complete = false;

    std::string ToJson() const;
};

class SemanticService {
public:
    static SemanticService& Instance();

    SemanticIndexResult StartProjectSemanticIndex(
        const std::string& task_id,
        const std::string& project_id,
        const std::string& root_path,
        const std::string& files_dir,
        bool force_rebuild,
        const bridge::CancelToken& cancel_token = nullptr,
        const bridge::ProgressCallback& progress_cb = nullptr);

    SemanticIndexResult ReindexSingleModifiedFile(
        const std::string& project_id,
        const std::string& root_path,
        const std::string& rel_file_path,
        const std::string& files_dir);

    ProjectIndexStatus GetProjectIndexStatus(
        const std::string& project_id,
        const std::string& files_dir) const;

    index::SymbolSearchResult SearchProjectSymbols(
        const std::string& project_id,
        const std::string& files_dir,
        const std::string& query,
        bool case_sensitive,
        uint32_t max_results) const;

    SemanticNavResponse QuerySemanticDefinition(
        const std::string& project_id,
        const std::string& root_path,
        const std::string& files_dir,
        const std::string& rel_file_path,
        uint32_t line_1based,
        uint32_t char_col_0based) const;

    SemanticNavResponse QuerySemanticImplementation(
        const std::string& project_id,
        const std::string& root_path,
        const std::string& files_dir,
        const std::string& rel_file_path,
        uint32_t line_1based,
        uint32_t char_col_0based) const;

    SemanticNavResponse QuerySemanticReferences(
        const std::string& project_id,
        const std::string& root_path,
        const std::string& files_dir,
        const std::string& rel_file_path,
        uint32_t line_1based,
        uint32_t char_col_0based) const;

private:
    SemanticService() = default;

    enum class QueryMode {
        DEFINITION,
        IMPLEMENTATION,
        REFERENCES
    };

    SemanticNavResponse DispatchSemanticQuery(
        QueryMode mode,
        const std::string& project_id,
        const std::string& root_path,
        const std::string& files_dir,
        const std::string& rel_file_path,
        uint32_t line_1based,
        uint32_t char_col_0based) const;

    void UpdateLiveStatus(const std::string& project_id, const ProjectIndexStatus& st);

    mutable std::mutex status_mu_;
    std::unordered_map<std::string, ProjectIndexStatus> live_statuses_;
};

} // namespace codereader::semantic

#endif // CODEREADER_SEMANTIC_SEMANTIC_SERVICE_H
