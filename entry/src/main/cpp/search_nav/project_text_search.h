#ifndef CODEREADER_SEARCH_NAV_PROJECT_TEXT_SEARCH_H
#define CODEREADER_SEARCH_NAV_PROJECT_TEXT_SEARCH_H

#include <cstdint>
#include <string>
#include <vector>

#include "bridge/task_scheduler.h"

namespace codereader::search_nav {

struct ProjectSearchMatchItem {
    std::string rel_path;
    uint32_t line = 1;                  // 1-based physical line
    uint32_t start_col = 0;             // 0-based Unicode char col
    uint32_t end_col = 0;               // 0-based Unicode char col
    std::string line_preview;
    uint32_t preview_match_start_col = 0;
    uint32_t preview_match_end_col = 0;
};

struct ProjectSearchResult {
    bool ok = false;
    bool cancelled = false;
    uint32_t total_matches = 0;
    uint32_t matched_files = 0;
    bool truncated = false;
    uint32_t files_scanned = 0;
    std::vector<ProjectSearchMatchItem> items;
    std::string error_message;

    std::string ToJson() const;
};

class ProjectTextSearch {
public:
    static constexpr uint32_t kDefaultMaxResults = 2000;
    static constexpr uint32_t kHardMaxResults = 50000;
    static constexpr uint64_t kMaxSearchFileBytes = 50ULL * 1024ULL * 1024ULL;

    static ProjectSearchResult SearchProject(
        const std::string& task_id,
        const std::string& root_path,
        const std::string& query,
        bool case_sensitive,
        const std::string& sub_dir_override,
        uint32_t max_results,
        const bridge::CancelToken& cancel_token = nullptr,
        const bridge::ProgressCallback& progress_cb = nullptr);
};

} // namespace codereader::search_nav

#endif // CODEREADER_SEARCH_NAV_PROJECT_TEXT_SEARCH_H
