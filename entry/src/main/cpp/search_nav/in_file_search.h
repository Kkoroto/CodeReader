#ifndef CODEREADER_SEARCH_NAV_IN_FILE_SEARCH_H
#define CODEREADER_SEARCH_NAV_IN_FILE_SEARCH_H

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "text/document_buffer.h"

namespace codereader::search_nav {

struct SearchMatch {
    uint32_t line_idx = 0;       // 0-based physical line index
    uint32_t start_char_col = 0; // 0-based Unicode char column (inclusive)
    uint32_t end_char_col = 0;   // 0-based Unicode char column (exclusive)
};

struct SearchIndexData {
    std::string query;
    bool case_sensitive = true;
    bool truncated = false;
    std::vector<SearchMatch> matches;
    // Maps line_idx -> (first_index_in_matches, count_on_line) for O(1) viewport lookup.
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> line_match_span_index;
};

struct SearchViewportSnapshot {
    std::shared_ptr<const SearchIndexData> index;
    int32_t active_index = -1;
};

struct InFileSearchResult {
    bool ok = true;
    std::string doc_key;
    std::string query;
    bool case_sensitive = true;
    uint32_t total_matches = 0;
    int32_t active_index = -1; // 0-based; -1 when 0 matches
    bool has_active_match = false;
    SearchMatch active_match;
    bool truncated = false;

    std::string ToJson() const;
};

// M11 pure continuous substring in-file search manager (caseSensitive default true; no regex/whole-word/replace).
class InFileSearchManager {
public:
    static constexpr size_t kMaxMatches = 100000;

    static InFileSearchManager& Instance();

    InFileSearchResult Search(
        const std::shared_ptr<const text::DocumentBuffer>& doc,
        const std::string& doc_key,
        const std::string& query,
        bool case_sensitive = true);

    InFileSearchResult StepMatch(const std::string& doc_key, bool forward);
    void ClearSearch(const std::string& doc_key);
    void ClearByPrefix(const std::string& prefix);

    SearchViewportSnapshot GetViewportSnapshot(const std::string& doc_key) const;

private:
    InFileSearchManager() = default;

    struct SessionState {
        std::shared_ptr<const SearchIndexData> index;
        int32_t active_index = -1;
    };

    static InFileSearchResult BuildResult(const std::string& doc_key, const SessionState& state);

    mutable std::mutex mu_;
    std::unordered_map<std::string, SessionState> sessions_;
};

} // namespace codereader::search_nav

#endif // CODEREADER_SEARCH_NAV_IN_FILE_SEARCH_H
