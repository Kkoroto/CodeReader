#include "render/fold_projection_map.h"

#include <algorithm>

namespace codereader::render {

void FoldProjectionMap::Reset(
    uint32_t total_physical_lines,
    const std::vector<FoldRange>& collapsed_ranges) {
    total_physical_lines_ = total_physical_lines;
    collapsed_ranges_.clear();

    if (total_physical_lines_ == 0) {
        hidden_spans_.clear();
        total_hidden_ = 0;
        visible_row_count_ = 0;
        return;
    }

    std::vector<FoldRange> valid;
    valid.reserve(collapsed_ranges.size());
    for (const auto& r : collapsed_ranges) {
        if (r.start_line >= 1 && r.end_line <= total_physical_lines_ && r.end_line > r.start_line) {
            valid.push_back(r);
        }
    }

    // Sort by start_line ascending, then end_line descending so largest range wins on duplicate start_line.
    std::sort(valid.begin(), valid.end(), [](const FoldRange& a, const FoldRange& b) {
        if (a.start_line != b.start_line) return a.start_line < b.start_line;
        return a.end_line > b.end_line;
    });

    for (const auto& r : valid) {
        if (!collapsed_ranges_.empty() && collapsed_ranges_.back().start_line == r.start_line) {
            continue;
        }
        collapsed_ranges_.push_back(r);
    }

    RebuildHiddenSpans();
}

void FoldProjectionMap::RebuildHiddenSpans() {
    hidden_spans_.clear();
    total_hidden_ = 0;

    if (total_physical_lines_ == 0) {
        visible_row_count_ = 0;
        return;
    }

    // Each collapsed range [s..e] hides physical 0-based lines [s .. e-1] (since 1-based s+1..e).
    std::vector<std::pair<uint32_t, uint32_t>> raw_spans;
    raw_spans.reserve(collapsed_ranges_.size());
    for (const auto& r : collapsed_ranges_) {
        uint32_t hs = r.start_line;     // 0-based index of (start_line + 1)
        uint32_t he = r.end_line - 1;   // 0-based index of end_line
        if (hs <= he && he < total_physical_lines_) {
            raw_spans.emplace_back(hs, he);
        }
    }

    std::sort(raw_spans.begin(), raw_spans.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first < b.first;
        return a.second > b.second;
    });

    uint32_t prefix = 0;
    for (const auto& sp : raw_spans) {
        if (!hidden_spans_.empty() && sp.first <= hidden_spans_.back().h_end_0 + 1) {
            auto& back = hidden_spans_.back();
            if (sp.second > back.h_end_0) {
                uint32_t added = sp.second - back.h_end_0;
                back.h_end_0 = sp.second;
                back.prefix_hidden_after += added;
                prefix += added;
            }
            continue;
        }
        uint32_t len = sp.second - sp.first + 1;
        HiddenSpan hs;
        hs.h_start_0 = sp.first;
        hs.h_end_0 = sp.second;
        hs.prefix_hidden_before = prefix;
        prefix += len;
        hs.prefix_hidden_after = prefix;
        hs.vis_start_row = hs.h_start_0 - hs.prefix_hidden_before;
        hidden_spans_.push_back(hs);
    }

    total_hidden_ = prefix;
    visible_row_count_ = (total_physical_lines_ > total_hidden_) ? (total_physical_lines_ - total_hidden_) : 0;
}

uint32_t FoldProjectionMap::VisibleRowToPhysicalLine0(uint32_t visible_row_0based) const {
    if (visible_row_count_ == 0) return 0;
    if (visible_row_0based >= visible_row_count_) {
        visible_row_0based = visible_row_count_ - 1;
    }
    if (hidden_spans_.empty()) {
        return visible_row_0based;
    }

    auto it = std::upper_bound(
        hidden_spans_.begin(),
        hidden_spans_.end(),
        visible_row_0based,
        [](uint32_t vis_row, const HiddenSpan& sp) {
            return vis_row < sp.vis_start_row;
        });

    if (it == hidden_spans_.begin()) {
        return visible_row_0based;
    }
    --it;
    return visible_row_0based + it->prefix_hidden_after;
}

uint32_t FoldProjectionMap::PhysicalLine0ToVisibleRow(uint32_t phys_line_0based) const {
    if (total_physical_lines_ == 0) return 0;
    if (phys_line_0based >= total_physical_lines_) {
        phys_line_0based = total_physical_lines_ - 1;
    }
    if (hidden_spans_.empty()) {
        return phys_line_0based;
    }

    auto it = std::lower_bound(
        hidden_spans_.begin(),
        hidden_spans_.end(),
        phys_line_0based,
        [](const HiddenSpan& sp, uint32_t phys) {
            return sp.h_end_0 < phys;
        });

    if (it == hidden_spans_.end()) {
        return phys_line_0based - total_hidden_;
    }
    if (phys_line_0based < it->h_start_0) {
        return phys_line_0based - it->prefix_hidden_before;
    }
    // Hidden inside *it -> map to its collapsed header visible row.
    return it->vis_start_row > 0 ? (it->vis_start_row - 1) : 0;
}

bool FoldProjectionMap::IsPhysicalLineHidden0(uint32_t phys_line_0based) const {
    if (phys_line_0based >= total_physical_lines_ || hidden_spans_.empty()) {
        return false;
    }
    auto it = std::lower_bound(
        hidden_spans_.begin(),
        hidden_spans_.end(),
        phys_line_0based,
        [](const HiddenSpan& sp, uint32_t phys) {
            return sp.h_end_0 < phys;
        });
    return it != hidden_spans_.end() &&
           phys_line_0based >= it->h_start_0 &&
           phys_line_0based <= it->h_end_0;
}

bool FoldProjectionMap::IsFoldCollapsed1Based(uint32_t start_line_1based) const {
    auto it = std::lower_bound(
        collapsed_ranges_.begin(),
        collapsed_ranges_.end(),
        start_line_1based,
        [](const FoldRange& r, uint32_t s) {
            return r.start_line < s;
        });
    return it != collapsed_ranges_.end() && it->start_line == start_line_1based;
}

bool FoldProjectionMap::UnfoldContainingLine1Based(uint32_t target_line_1based) {
    if (target_line_1based == 0 || collapsed_ranges_.empty()) {
        return false;
    }
    bool removed = false;
    for (auto it = collapsed_ranges_.begin(); it != collapsed_ranges_.end();) {
        if (it->start_line < target_line_1based && target_line_1based <= it->end_line) {
            it = collapsed_ranges_.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (removed) {
        RebuildHiddenSpans();
    }
    return removed;
}

} // namespace codereader::render
