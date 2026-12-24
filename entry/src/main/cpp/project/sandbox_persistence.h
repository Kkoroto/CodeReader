#ifndef CODEREADER_PROJECT_SANDBOX_PERSISTENCE_H
#define CODEREADER_PROJECT_SANDBOX_PERSISTENCE_H

#include <cstdint>
#include <string>
#include <vector>

namespace codereader::project {

struct InitSandboxResult {
    bool ok = false;
    uint64_t cleaned_staging_count = 0;
    uint64_t cleaned_single_files_count = 0;

    std::string ToJson() const;
};

struct SandboxProjectStatsItem {
    std::string name;
    std::string path;
    uint64_t bytes = 0;
};

struct IndexFileStatsItem {
    std::string project_id;
    std::string file_name;
    uint64_t bytes = 0;
};

struct SandboxStorageStats {
    uint64_t total_projects_bytes = 0;
    uint64_t total_indexes_bytes = 0;
    std::vector<SandboxProjectStatsItem> sandbox_projects;
    std::vector<IndexFileStatsItem> index_files;

    std::string ToJson() const;
};

struct ConflictCheckResult {
    bool exists = false;
    std::string suggested_rename;

    std::string ToJson() const;
};

class SandboxPersistence {
public:
    static InitSandboxResult InitSandboxAndCleanOrphans(
        const std::string& files_dir,
        const std::string& cache_dir,
        const std::string& temp_dir);

    static SandboxStorageStats GetSandboxStorageStats(const std::string& files_dir);

    static bool DeleteSandboxProjectCopy(
        const std::string& files_dir,
        const std::string& project_folder_name,
        const std::string& project_id);

    static bool ClearProjectIndexCache(
        const std::string& files_dir,
        const std::string& project_id);

    static int64_t ClearAllOrphanCaches(
        const std::string& files_dir,
        const std::string& active_project_ids_json);

    static ConflictCheckResult CheckSandboxProjectConflict(
        const std::string& files_dir,
        const std::string& base_project_name);

    static std::string LoadProjectsRegistry(const std::string& files_dir);
    static bool SaveProjectsRegistry(const std::string& files_dir, const std::string& registry_json);

    static std::string LoadProjectSession(const std::string& files_dir, const std::string& project_id);
    static bool SaveProjectSession(
        const std::string& files_dir,
        const std::string& project_id,
        const std::string& session_json);
};

} // namespace codereader::project

#endif // CODEREADER_PROJECT_SANDBOX_PERSISTENCE_H
