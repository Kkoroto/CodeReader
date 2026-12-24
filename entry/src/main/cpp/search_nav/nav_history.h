#ifndef CODEREADER_SEARCH_NAV_NAV_HISTORY_H
#define CODEREADER_SEARCH_NAV_NAV_HISTORY_H

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace codereader::search_nav {

struct NavHistoryEntry {
    std::string rel_path;
    uint32_t line = 1;           // 1-based physical line
    uint32_t col = 0;            // 0-based Unicode char col
    uint32_t top_line = 1;       // 1-based physical top line
    double top_line_sub_px = 0.0;
};

class NavHistoryManager {
public:
    static constexpr size_t kMaxHistoryEntries = 100;

    static NavHistoryManager& Instance();

    std::string Reset(const std::string& project_id, const std::string& history_json);

    std::string RecordJump(const NavHistoryEntry& from, const NavHistoryEntry& to);

    std::string GoBack();
    std::string GoForward();
    std::string JumpToIndex(int32_t index);
    std::string GetSnapshot() const;

private:
    NavHistoryManager() = default;

    std::string BuildSnapshotJsonLocked(bool ok, bool has_target) const;

    mutable std::mutex mu_;
    std::string project_id_;
    std::vector<NavHistoryEntry> entries_;
    int32_t cursor_ = -1;
};

} // namespace codereader::search_nav

#endif // CODEREADER_SEARCH_NAV_NAV_HISTORY_H
