#include "search_nav/nav_history.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

#include "common/json_util.h"

namespace codereader::search_nav {

namespace {

bool SamePosition(const NavHistoryEntry& a, const NavHistoryEntry& b) {
    return a.rel_path == b.rel_path && a.line == b.line && a.col == b.col;
}

NavHistoryEntry SanitizeEntry(NavHistoryEntry e) {
    if (e.line == 0) e.line = 1;
    if (e.top_line == 0) e.top_line = 1;
    if (e.top_line_sub_px < 0.0) e.top_line_sub_px = 0.0;
    return e;
}

void AppendEntryJson(std::ostringstream& oss, const NavHistoryEntry& e) {
    oss << "{\"relPath\":" << json::QuoteJsonString(e.rel_path)
        << ",\"line\":" << e.line
        << ",\"col\":" << e.col
        << ",\"topLine\":" << e.top_line
        << ",\"topLineSubPx\":" << e.top_line_sub_px
        << "}";
}

// Lightweight tolerant parser for persisted NavHistory JSON:
// Accepts {"cursor":N,"entries":[...]} or [...]
void SkipWs(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) {
        ++i;
    }
}

bool SkipJsonValue(const std::string& s, size_t& i);

bool ParseJsonNumber(const std::string& s, size_t& i, double& out_val) {
    SkipWs(s, i);
    if (i >= s.size()) return false;
    size_t start = i;
    if (s[i] == '-') i++;
    bool any_digit = false;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
        any_digit = true;
        i++;
    }
    if (i < s.size() && s[i] == '.') {
        i++;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
            any_digit = true;
            i++;
        }
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
        i++;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) i++;
    }
    if (!any_digit) return false;
    out_val = std::strtod(s.substr(start, i - start).c_str(), nullptr);
    return true;
}

bool SkipJsonValue(const std::string& s, size_t& i) {
    SkipWs(s, i);
    if (i >= s.size()) return false;
    if (s[i] == '"') {
        std::string tmp;
        return json::detail::ParseQuotedString(s, i, tmp);
    }
    if (s[i] == '{' || s[i] == '[') {
        char open_c = s[i];
        char close_c = (open_c == '{') ? '}' : ']';
        int depth = 1;
        i++;
        while (i < s.size() && depth > 0) {
            if (s[i] == '"') {
                std::string tmp;
                if (!json::detail::ParseQuotedString(s, i, tmp)) return false;
            } else if (s[i] == open_c) {
                depth++;
                i++;
            } else if (s[i] == close_c) {
                depth--;
                i++;
            } else {
                i++;
            }
        }
        return depth == 0;
    }
    if (s.compare(i, 4, "true") == 0) { i += 4; return true; }
    if (s.compare(i, 5, "false") == 0) { i += 5; return true; }
    if (s.compare(i, 4, "null") == 0) { i += 4; return true; }
    double num = 0.0;
    return ParseJsonNumber(s, i, num);
}

bool ParseEntryObject(const std::string& s, size_t& i, NavHistoryEntry& out_entry) {
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    i++;
    SkipWs(s, i);
    if (i < s.size() && s[i] == '}') {
        i++;
        return !out_entry.rel_path.empty();
    }
    while (i < s.size()) {
        std::string key;
        if (!json::detail::ParseQuotedString(s, i, key)) return false;
        SkipWs(s, i);
        if (i >= s.size() || s[i] != ':') return false;
        i++;
        SkipWs(s, i);
        if (key == "relPath") {
            if (!json::detail::ParseQuotedString(s, i, out_entry.rel_path)) return false;
        } else if (key == "line") {
            double v = 1.0;
            if (!ParseJsonNumber(s, i, v)) return false;
            out_entry.line = v >= 1.0 ? static_cast<uint32_t>(v) : 1U;
        } else if (key == "col") {
            double v = 0.0;
            if (!ParseJsonNumber(s, i, v)) return false;
            out_entry.col = v >= 0.0 ? static_cast<uint32_t>(v) : 0U;
        } else if (key == "topLine") {
            double v = 1.0;
            if (!ParseJsonNumber(s, i, v)) return false;
            out_entry.top_line = v >= 1.0 ? static_cast<uint32_t>(v) : 1U;
        } else if (key == "topLineSubPx") {
            double v = 0.0;
            if (!ParseJsonNumber(s, i, v)) return false;
            out_entry.top_line_sub_px = v >= 0.0 ? v : 0.0;
        } else {
            if (!SkipJsonValue(s, i)) return false;
        }
        SkipWs(s, i);
        if (i >= s.size()) return false;
        if (s[i] == '}') {
            i++;
            break;
        }
        if (s[i] != ',') return false;
        i++;
        SkipWs(s, i);
    }
    out_entry = SanitizeEntry(out_entry);
    return !out_entry.rel_path.empty();
}

bool ParseEntriesArray(const std::string& s, size_t& i, std::vector<NavHistoryEntry>& out_entries) {
    out_entries.clear();
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '[') return false;
    i++;
    SkipWs(s, i);
    if (i < s.size() && s[i] == ']') {
        i++;
        return true;
    }
    while (i < s.size()) {
        NavHistoryEntry e;
        if (!ParseEntryObject(s, i, e)) return false;
        out_entries.push_back(std::move(e));
        SkipWs(s, i);
        if (i >= s.size()) return false;
        if (s[i] == ']') {
            i++;
            return true;
        }
        if (s[i] != ',') return false;
        i++;
        SkipWs(s, i);
    }
    return false;
}

void ParseHistoryJson(
    const std::string& json_str,
    std::vector<NavHistoryEntry>& out_entries,
    int32_t& out_cursor,
    bool& has_cursor) {
    out_entries.clear();
    out_cursor = -1;
    has_cursor = false;

    size_t i = 0;
    SkipWs(json_str, i);
    if (i >= json_str.size()) return;

    if (json_str[i] == '[') {
        if (!ParseEntriesArray(json_str, i, out_entries)) {
            out_entries.clear();
        }
        return;
    }
    if (json_str[i] != '{') return;
    i++;
    SkipWs(json_str, i);
    if (i < json_str.size() && json_str[i] == '}') return;

    while (i < json_str.size()) {
        std::string key;
        if (!json::detail::ParseQuotedString(json_str, i, key)) {
            out_entries.clear();
            return;
        }
        SkipWs(json_str, i);
        if (i >= json_str.size() || json_str[i] != ':') {
            out_entries.clear();
            return;
        }
        i++;
        SkipWs(json_str, i);
        if (key == "entries") {
            if (!ParseEntriesArray(json_str, i, out_entries)) {
                out_entries.clear();
                return;
            }
        } else if (key == "cursor") {
            double c = -1.0;
            if (!ParseJsonNumber(json_str, i, c)) {
                out_entries.clear();
                return;
            }
            out_cursor = static_cast<int32_t>(c);
            has_cursor = true;
        } else {
            if (!SkipJsonValue(json_str, i)) {
                out_entries.clear();
                return;
            }
        }
        SkipWs(json_str, i);
        if (i >= json_str.size()) break;
        if (json_str[i] == '}') break;
        if (json_str[i] != ',') break;
        i++;
        SkipWs(json_str, i);
    }
}

} // namespace

NavHistoryManager& NavHistoryManager::Instance() {
    static NavHistoryManager inst;
    return inst;
}

std::string NavHistoryManager::BuildSnapshotJsonLocked(bool ok, bool has_target) const {
    bool can_back = cursor_ > 0;
    bool can_fwd = cursor_ >= 0 && static_cast<size_t>(cursor_) + 1 < entries_.size();
    bool valid_cursor = cursor_ >= 0 && static_cast<size_t>(cursor_) < entries_.size();

    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"canGoBack\":" << (can_back ? "true" : "false")
        << ",\"canGoForward\":" << (can_fwd ? "true" : "false")
        << ",\"cursor\":" << cursor_
        << ",\"hasTarget\":" << ((has_target && valid_cursor) ? "true" : "false")
        << ",\"target\":";
    if (has_target && valid_cursor) {
        AppendEntryJson(oss, entries_[static_cast<size_t>(cursor_)]);
    } else {
        oss << "null";
    }
    oss << ",\"entries\":[";
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (i > 0) oss << ',';
        AppendEntryJson(oss, entries_[i]);
    }
    oss << "]}";
    return oss.str();
}

std::string NavHistoryManager::Reset(const std::string& project_id, const std::string& history_json) {
    std::lock_guard<std::mutex> lk(mu_);
    project_id_ = project_id;
    entries_.clear();
    cursor_ = -1;

    if (!history_json.empty()) {
        int32_t parsed_cursor = -1;
        bool has_cursor = false;
        ParseHistoryJson(history_json, entries_, parsed_cursor, has_cursor);
        if (entries_.size() > kMaxHistoryEntries) {
            size_t drop = entries_.size() - kMaxHistoryEntries;
            entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(drop));
            if (has_cursor) {
                parsed_cursor -= static_cast<int32_t>(drop);
            }
        }
        if (!entries_.empty()) {
            if (has_cursor) {
                cursor_ = std::clamp<int32_t>(parsed_cursor, 0, static_cast<int32_t>(entries_.size()) - 1);
            } else {
                cursor_ = static_cast<int32_t>(entries_.size()) - 1;
            }
        }
    }
    return BuildSnapshotJsonLocked(true, cursor_ >= 0);
}

std::string NavHistoryManager::RecordJump(const NavHistoryEntry& from_in, const NavHistoryEntry& to_in) {
    NavHistoryEntry from = SanitizeEntry(from_in);
    NavHistoryEntry to = SanitizeEntry(to_in);

    std::lock_guard<std::mutex> lk(mu_);
    if (SamePosition(from, to)) {
        return BuildSnapshotJsonLocked(true, cursor_ >= 0);
    }

    if (entries_.empty()) {
        entries_.push_back(std::move(from));
        entries_.push_back(std::move(to));
        cursor_ = 1;
    } else {
        if (cursor_ < 0) cursor_ = 0;
        if (static_cast<size_t>(cursor_) + 1 < entries_.size()) {
            entries_.resize(static_cast<size_t>(cursor_) + 1);
        }
        if (entries_[static_cast<size_t>(cursor_)].rel_path != from.rel_path &&
            !SamePosition(entries_.back(), from)) {
            entries_.push_back(std::move(from));
        }
        if (SamePosition(entries_.back(), to)) {
            entries_.back() = std::move(to);
        } else {
            entries_.push_back(std::move(to));
        }
        while (entries_.size() > kMaxHistoryEntries) {
            entries_.erase(entries_.begin());
        }
        cursor_ = static_cast<int32_t>(entries_.size()) - 1;
    }

    return BuildSnapshotJsonLocked(true, true);
}

std::string NavHistoryManager::GoBack() {
    std::lock_guard<std::mutex> lk(mu_);
    if (cursor_ > 0) {
        cursor_--;
        return BuildSnapshotJsonLocked(true, true);
    }
    return BuildSnapshotJsonLocked(true, false);
}

std::string NavHistoryManager::GoForward() {
    std::lock_guard<std::mutex> lk(mu_);
    if (cursor_ >= 0 && static_cast<size_t>(cursor_) + 1 < entries_.size()) {
        cursor_++;
        return BuildSnapshotJsonLocked(true, true);
    }
    return BuildSnapshotJsonLocked(true, false);
}

std::string NavHistoryManager::JumpToIndex(int32_t index) {
    std::lock_guard<std::mutex> lk(mu_);
    if (index >= 0 && static_cast<size_t>(index) < entries_.size()) {
        cursor_ = index;
        return BuildSnapshotJsonLocked(true, true);
    }
    return BuildSnapshotJsonLocked(false, false);
}

std::string NavHistoryManager::GetSnapshot() const {
    std::lock_guard<std::mutex> lk(mu_);
    return BuildSnapshotJsonLocked(true, cursor_ >= 0 && static_cast<size_t>(cursor_) < entries_.size());
}

} // namespace codereader::search_nav
