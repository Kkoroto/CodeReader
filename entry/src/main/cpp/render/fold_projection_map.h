#ifndef CODEREADER_RENDER_FOLD_PROJECTION_MAP_H
#define CODEREADER_RENDER_FOLD_PROJECTION_MAP_H

#include <cstdint>
#include <vector>

namespace codereader::render {

struct FoldRange {
    uint32_t start_line = 0; // 1-based physical line (remains visible with {...} badge)
    uint32_t end_line = 0;   // 1-based physical line (inclusive, end_line > start_line)

    bool operator==(const FoldRange& o) const {
        return start_line == o.start_line && end_line == o.end_line;
    }
};

// O(log K) bidirectional projection between visible rows and physical lines
// with normalized disjoint hidden-span interval prefix sums.
class FoldProjectionMap {
public:
    void Reset(uint32_t total_physical_lines, const std::vector<FoldRange>& collapsed_ranges);

    uint32_t TotalPhysicalLines() const { return total_physical_lines_; }
    uint32_t VisibleRowCount() const { return visible_row_count_; }

    uint32_t VisibleRowToPhysicalLine0(uint32_t visible_row_0based) const;
    uint32_t PhysicalLine0ToVisibleRow(uint32_t phys_line_0based) const;
    bool IsPhysicalLineHidden0(uint32_t phys_line_0based) const;
    bool IsFoldCollapsed1Based(uint32_t start_line_1based) const;

    // Removes any collapsed range that hides target_line_1based (start_line < target <= end_line).
    // Returns true if at least one collapsed range was removed and the map was rebuilt.
    bool UnfoldContainingLine1Based(uint32_t target_line_1based);

    const std::vector<FoldRange>& CollapsedRanges() const { return collapsed_ranges_; }

private:
    struct HiddenSpan {
        uint32_t h_start_0 = 0;          // 0-based first hidden physical line
        uint32_t h_end_0 = 0;            // 0-based last hidden physical line
        uint32_t prefix_hidden_before = 0;
        uint32_t prefix_hidden_after = 0;
        uint32_t vis_start_row = 0;      // visible row index at which this span collapses
    };

    void RebuildHiddenSpans();

    uint32_t total_physical_lines_ = 0;
    uint32_t visible_row_count_ = 0;
    uint32_t total_hidden_ = 0;
    std::vector<FoldRange> collapsed_ranges_;
    std::vector<HiddenSpan> hidden_spans_;
};

} // namespace codereader::render

#endif // CODEREADER_RENDER_FOLD_PROJECTION_MAP_H
