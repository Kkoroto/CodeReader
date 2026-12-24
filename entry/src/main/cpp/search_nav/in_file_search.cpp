#include "search_nav/in_file_search.h"

#include <sstream>

#include "common/json_util.h"
#include "text/line_column_mapper.h"

namespace codereader::search_nav {

namespace {

std::string FoldAsciiLower(const std::string& s) {
    std::string out = s;
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

} // namespace

std::string InFileSearchResult::ToJson() const {
    uint32_t active_line_1based = has_active_match ? (active_match.line_idx + 1) : 0;
    uint32_t start_col = has_active_match ? active_match.start_char_col : 0;
    uint32_t end_col = has_active_match ? active_match.end_char_col : 0;

    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"docKey\":" << json::QuoteJsonString(doc_key)
        << ",\"query\":" << json::QuoteJsonString(query)
        << ",\"caseSensitive\":" << (case_sensitive ? "true" : "false")
        << ",\"totalMatches\":" << total_matches
        << ",\"activeIndex\":" << active_index
        << ",\"activeLine\":" << active_line_1based
        << ",\"activeStartCol\":" << start_col
        << ",\"activeEndCol\":" << end_col
        << ",\"truncated\":" << (truncated ? "true" : "false")
        << "}";
    return oss.str();
}

InFileSearchManager& InFileSearchManager::Instance() {
    static InFileSearchManager inst;
    return inst;
}

InFileSearchResult InFileSearchManager::BuildResult(
    const std::string& doc_key,
    const SessionState& state) {
    InFileSearchResult res;
    res.ok = true;
    res.doc_key = doc_key;
    if (!state.index) {
        return res;
    }
    res.query = state.index->query;
    res.case_sensitive = state.index->case_sensitive;
    res.truncated = state.index->truncated;
    res.total_matches = static_cast<uint32_t>(state.index->matches.size());
    res.active_index = state.active_index;
    if (state.active_index >= 0 &&
        static_cast<size_t>(state.active_index) < state.index->matches.size()) {
        res.has_active_match = true;
        res.active_match = state.index->matches[static_cast<size_t>(state.active_index)];
    }
    return res;
}

InFileSearchResult InFileSearchManager::Search(
    const std::shared_ptr<const text::DocumentBuffer>& doc,
    const std::string& doc_key,
    const std::string& query,
    bool case_sensitive) {
    auto index = std::make_shared<SearchIndexData>();
    index->query = query;
    index->case_sensitive = case_sensitive;

    if (!doc || query.empty()) {
        SessionState st;
        st.index = index;
        st.active_index = -1;
        {
            std::lock_guard<std::mutex> lk(mu_);
            sessions_[doc_key] = st;
        }
        InFileSearchResult res = BuildResult(doc_key, st);
        res.ok = (doc != nullptr);
        return res;
    }

    const std::string needle = case_sensitive ? query : FoldAsciiLower(query);
    const size_t needle_len = needle.size();
    const uint32_t total_lines = doc->TotalLines();

    for (uint32_t l = 0; l < total_lines; ++l) {
        std::string raw_line = doc->GetLineUtf8(l);
        if (raw_line.size() < needle_len) {
            continue;
        }

        const std::string folded_storage = case_sensitive ? std::string() : FoldAsciiLower(raw_line);
        const std::string& haystack = case_sensitive ? raw_line : folded_storage;

        size_t pos = haystack.find(needle, 0);
        if (pos == std::string::npos) {
            continue;
        }

        // Only build byte <-> char column mapping on lines that actually match.
        text::ExpandedLineMapping mapping = text::BuildExpandedLineMapping(raw_line.data(), raw_line.size(), 4);
        uint32_t first_idx = static_cast<uint32_t>(index->matches.size());
        uint32_t count = 0;

        while (pos != std::string::npos) {
            if (index->matches.size() >= kMaxMatches) {
                index->truncated = true;
                break;
            }
            uint32_t sc = text::ByteOffsetToCharCol(mapping, static_cast<uint32_t>(pos));
            uint32_t ec = text::ByteOffsetToCharCol(mapping, static_cast<uint32_t>(pos + needle_len));
            index->matches.push_back(SearchMatch{l, sc, ec});
            count++;
            pos = haystack.find(needle, pos + needle_len);
        }
        if (count > 0) {
            index->line_match_span_index[l] = std::make_pair(first_idx, count);
        }
        if (index->truncated) {
            break;
        }
    }

    SessionState st;
    st.index = index;
    st.active_index = index->matches.empty() ? -1 : 0;

    {
        std::lock_guard<std::mutex> lk(mu_);
        sessions_[doc_key] = st;
    }
    return BuildResult(doc_key, st);
}

InFileSearchResult InFileSearchManager::StepMatch(const std::string& doc_key, bool forward) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = sessions_.find(doc_key);
    if (it == sessions_.end() || !it->second.index || it->second.index->matches.empty()) {
        InFileSearchResult empty_res;
        empty_res.ok = true;
        empty_res.doc_key = doc_key;
        if (it != sessions_.end() && it->second.index) {
            empty_res.query = it->second.index->query;
            empty_res.case_sensitive = it->second.index->case_sensitive;
        }
        return empty_res;
    }

    SessionState& st = it->second;
    int32_t total = static_cast<int32_t>(st.index->matches.size());
    if (st.active_index < 0 || st.active_index >= total) {
        st.active_index = 0;
    } else if (forward) {
        st.active_index = (st.active_index + 1) % total;
    } else {
        st.active_index = (st.active_index - 1 + total) % total;
    }
    return BuildResult(doc_key, st);
}

void InFileSearchManager::ClearSearch(const std::string& doc_key) {
    std::lock_guard<std::mutex> lk(mu_);
    sessions_.erase(doc_key);
}

void InFileSearchManager::ClearByPrefix(const std::string& prefix) {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        if (prefix.empty() || it->first.rfind(prefix, 0) == 0) {
            it = sessions_.erase(it);
        } else {
            ++it;
        }
    }
}

SearchViewportSnapshot InFileSearchManager::GetViewportSnapshot(const std::string& doc_key) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = sessions_.find(doc_key);
    if (it == sessions_.end()) {
        return SearchViewportSnapshot{};
    }
    return SearchViewportSnapshot{it->second.index, it->second.active_index};
}

} // namespace codereader::search_nav
