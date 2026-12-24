#include "search_nav/project_text_search.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>

#include "common/json_util.h"
#include "common/project_scope.h"
#include "vfs/readonly_vfs.h"

namespace codereader::search_nav {

namespace {

using Clock = std::chrono::steady_clock;

bool IsCancelled(const bridge::CancelToken& token) {
    return token && token->load(std::memory_order_relaxed);
}

// ----------------------------------------------------------------------------
// Substring Line Search
// ----------------------------------------------------------------------------
uint32_t ByteOffsetToCharColFast(const std::string& s, size_t byte_off) {
    size_t limit = std::min(byte_off, s.size());
    uint32_t col = 0;
    for (size_t i = 0; i < limit; ++i) {
        if ((static_cast<uint8_t>(s[i]) & 0xC0) != 0x80) {
            col++;
        }
    }
    return col;
}

void BuildLinePreview(
    const std::string& raw_line,
    uint32_t match_start_char,
    uint32_t match_end_char,
    std::string& out_preview,
    uint32_t& out_prev_start,
    uint32_t& out_prev_end) {
    // Trim leading spaces/tabs and build char-to-byte offset table for preview slicing.
    size_t trim_bytes = 0;
    uint32_t trim_chars = 0;
    while (trim_bytes < raw_line.size() && (raw_line[trim_bytes] == ' ' || raw_line[trim_bytes] == '\t')) {
        trim_bytes++;
        trim_chars++;
    }

    std::vector<size_t> char_to_byte;
    for (size_t i = trim_bytes; i < raw_line.size(); ++i) {
        if ((static_cast<uint8_t>(raw_line[i]) & 0xC0) != 0x80) {
            char_to_byte.push_back(i);
        }
    }
    char_to_byte.push_back(raw_line.size());
    uint32_t total_trimmed_chars = static_cast<uint32_t>(char_to_byte.size() - 1);

    uint32_t adj_s = (match_start_char > trim_chars) ? (match_start_char - trim_chars) : 0;
    uint32_t adj_e = (match_end_char > trim_chars) ? (match_end_char - trim_chars) : 0;
    adj_s = std::min(adj_s, total_trimmed_chars);
    adj_e = std::min(adj_e, total_trimmed_chars);

    constexpr uint32_t kMaxPreviewChars = 160;
    if (total_trimmed_chars <= kMaxPreviewChars) {
        out_preview = raw_line.substr(trim_bytes);
        out_prev_start = adj_s;
        out_prev_end = adj_e;
        return;
    }

    uint32_t win_start = 0;
    bool add_prefix_dots = false;
    if (adj_s > 100) {
        win_start = (adj_s > 40) ? (adj_s - 40) : 0;
        add_prefix_dots = (win_start > 0);
    }
    uint32_t win_end = std::min(total_trimmed_chars, win_start + kMaxPreviewChars);
    bool add_suffix_dots = (win_end < total_trimmed_chars);

    size_t b0 = char_to_byte[win_start];
    size_t b1 = char_to_byte[win_end];
    out_preview.clear();
    if (add_prefix_dots) out_preview += "...";
    out_preview += raw_line.substr(b0, b1 - b0);
    if (add_suffix_dots) out_preview += "...";

    uint32_t shift = add_prefix_dots ? 3U : 0U;
    out_prev_start = (adj_s >= win_start) ? std::min(kMaxPreviewChars + shift, (adj_s - win_start) + shift) : shift;
    out_prev_end = (adj_e >= win_start) ? std::min(win_end - win_start + shift, (adj_e - win_start) + shift) : shift;
}

bool SearchLineMatches(
    const std::string& raw_line,
    uint32_t line_1based,
    const std::string& rel_path,
    const std::string& needle,
    bool case_sensitive,
    uint32_t max_results,
    ProjectSearchResult& out_res,
    bool& file_had_match) {
    if (raw_line.size() < needle.size()) return true;

    const std::string folded = case_sensitive ? std::string() : common::FoldAsciiLower(raw_line);
    const std::string& hay = case_sensitive ? raw_line : folded;

    size_t pos = hay.find(needle, 0);
    while (pos != std::string::npos) {
        if (out_res.items.size() >= max_results) {
            out_res.truncated = true;
            return false;
        }
        uint32_t sc = ByteOffsetToCharColFast(raw_line, pos);
        uint32_t ec = ByteOffsetToCharColFast(raw_line, pos + needle.size());
        ProjectSearchMatchItem item;
        item.rel_path = rel_path;
        item.line = line_1based;
        item.start_col = sc;
        item.end_col = ec;
        BuildLinePreview(raw_line, sc, ec, item.line_preview, item.preview_match_start_col, item.preview_match_end_col);
        out_res.items.push_back(std::move(item));
        out_res.total_matches++;
        file_had_match = true;
        pos = hay.find(needle, pos + needle.size());
    }
    return true;
}

void SearchSingleFile(
    const std::string& full_path,
    const std::string& rel_path,
    const std::string& needle,
    bool case_sensitive,
    uint32_t max_results,
    const bridge::CancelToken& cancel_token,
    ProjectSearchResult& out_res) {
    int fd = vfs::ReadOnlyVfs::OpenReadOnlyFd(full_path);
    if (fd < 0) return;

    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return;
    }
    uint64_t fsize = st.st_size >= 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
    if (fsize == 0 || fsize > ProjectTextSearch::kMaxSearchFileBytes) {
        ::close(fd);
        return;
    }

    // Read initial 8 KB sample for encoding / binary check
    std::vector<uint8_t> sample;
    size_t want_sample = static_cast<size_t>(std::min<uint64_t>(fsize, 8192));
    sample.resize(want_sample);
    size_t got = 0;
    while (got < want_sample) {
        ssize_t nr = ::read(fd, sample.data() + got, want_sample - got);
        if (nr < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return;
        }
        if (nr == 0) break;
        got += static_cast<size_t>(nr);
    }
    sample.resize(got);
    if (sample.empty()) {
        ::close(fd);
        return;
    }

    size_t bom_off = 0;
    bool is_utf16 = false;
    bool utf16_le = true;
    if (sample.size() >= 3 && sample[0] == 0xEF && sample[1] == 0xBB && sample[2] == 0xBF) {
        bom_off = 3;
    } else if (sample.size() >= 2 && sample[0] == 0xFF && sample[1] == 0xFE) {
        bom_off = 2;
        is_utf16 = true;
        utf16_le = true;
    } else if (sample.size() >= 2 && sample[0] == 0xFE && sample[1] == 0xFF) {
        bom_off = 2;
        is_utf16 = true;
        utf16_le = false;
    } else if (common::DetectBomlessUtf16(sample.data(), sample.size() & ~static_cast<size_t>(1), utf16_le)) {
        is_utf16 = true;
    } else if (common::HasBinarySignature(sample.data(), sample.size(), true)) {
        ::close(fd);
        return;
    }

    out_res.files_scanned++;
    bool file_had_match = false;

    if (is_utf16) {
        std::vector<uint8_t> raw(sample.begin() + bom_off, sample.end());
        uint8_t buf[65536];
        while (!IsCancelled(cancel_token)) {
            ssize_t nr = ::read(fd, buf, sizeof(buf));
            if (nr < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (nr == 0) break;
            raw.insert(raw.end(), buf, buf + nr);
        }
        ::close(fd);
        if (IsCancelled(cancel_token)) {
            out_res.cancelled = true;
            return;
        }
        std::string utf8;
        common::DecodeUtf16ToUtf8(raw.data(), raw.size(), utf16_le, utf8);
        size_t ls = 0;
        uint32_t line_no = 1;
        while (ls <= utf8.size()) {
            if ((line_no & 1023U) == 0 && IsCancelled(cancel_token)) {
                out_res.cancelled = true;
                return;
            }
            size_t nl = utf8.find('\n', ls);
            if (nl == std::string::npos) nl = utf8.size();
            size_t le = nl;
            if (le > ls && utf8[le - 1] == '\r') le--;
            std::string line = utf8.substr(ls, le - ls);
            if (!SearchLineMatches(line, line_no, rel_path, needle, case_sensitive, max_results, out_res, file_had_match)) {
                break;
            }
            if (nl == utf8.size()) break;
            ls = nl + 1;
            line_no++;
        }
        if (file_had_match) out_res.matched_files++;
        return;
    }

    // Streaming 64 KB UTF-8 search with instant cancel checks
    std::string pending;
    uint32_t line_no = 1;
    auto process_chunk = [&](const uint8_t* ptr, size_t len) -> bool {
        for (size_t i = 0; i < len; ++i) {
            if (ptr[i] == 0x00) {
                return false; // binary NUL discovered later in file
            }
        }
        pending.append(reinterpret_cast<const char*>(ptr), len);
        size_t ls = 0;
        while (ls < pending.size()) {
            size_t nl = pending.find('\n', ls);
            if (nl == std::string::npos) break;
            size_t le = nl;
            if (le > ls && pending[le - 1] == '\r') le--;
            std::string line = pending.substr(ls, le - ls);
            if (!SearchLineMatches(line, line_no, rel_path, needle, case_sensitive, max_results, out_res, file_had_match)) {
                pending.clear();
                return false;
            }
            ls = nl + 1;
            line_no++;
            if ((line_no & 1023U) == 0 && IsCancelled(cancel_token)) {
                out_res.cancelled = true;
                return false;
            }
        }
        if (ls > 0) {
            pending.erase(0, ls);
        }
        return true;
    };

    bool ok_stream = true;
    if (sample.size() > bom_off) {
        ok_stream = process_chunk(sample.data() + bom_off, sample.size() - bom_off);
    }

    uint8_t chunk[65536];
    while (ok_stream && !out_res.truncated && !out_res.cancelled) {
        if (IsCancelled(cancel_token)) {
            out_res.cancelled = true;
            break;
        }
        ssize_t nr = ::read(fd, chunk, sizeof(chunk));
        if (nr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (nr == 0) break;
        ok_stream = process_chunk(chunk, static_cast<size_t>(nr));
    }
    ::close(fd);

    if (!out_res.cancelled && !out_res.truncated && ok_stream && !pending.empty()) {
        if (pending.back() == '\r') pending.pop_back();
        SearchLineMatches(pending, line_no, rel_path, needle, case_sensitive, max_results, out_res, file_had_match);
    }
    if (file_had_match) {
        out_res.matched_files++;
    }
}

std::string NormalizeSubDirOverride(const std::string& raw, bool& out_is_empty, bool& out_valid) {
    out_is_empty = false;
    out_valid = true;
    if (raw.empty()) {
        out_is_empty = true;
        return "";
    }
    size_t l = 0;
    while (l < raw.size() && raw[l] == '/') l++;
    size_t r = raw.size();
    while (r > l && raw[r - 1] == '/') r--;
    if (l >= r) {
        // Caller passed "/" or "///" -> invalid non-empty override
        out_valid = false;
        return "";
    }
    std::string trimmed = raw.substr(l, r - l);
    if (trimmed == ".") {
        out_valid = false;
        return "";
    }
    return trimmed;
}

bool OverrideExplicitlyTargetsDotGit(const std::string& clean_override) {
    if (clean_override == ".git") return true;
    if (clean_override.rfind(".git/", 0) == 0) return true;
    if (clean_override.find("/.git/") != std::string::npos) return true;
    if (clean_override.size() >= 5 &&
        clean_override.compare(clean_override.size() - 5, 5, "/.git") == 0) {
        return true;
    }
    return false;
}

struct WalkContext {
    std::string task_id;
    std::string needle;
    bool case_sensitive = true;
    bool use_exclusions = true;
    bool allow_dot_git = false;
    uint32_t max_results = ProjectTextSearch::kDefaultMaxResults;
    bridge::CancelToken cancel_token;
    bridge::ProgressCallback progress_cb;
    Clock::time_point last_progress_ts = Clock::now();
    ProjectSearchResult result;
};

void EmitProgressIfDue(WalkContext& ctx, const std::string& cur_rel, bool force = false) {
    if (!ctx.progress_cb) return;
    auto now = Clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - ctx.last_progress_ts).count();
    if (!force && ms < 80) return;
    ctx.last_progress_ts = now;
    bridge::ProgressEvent ev;
    ev.task_id = ctx.task_id;
    ev.phase = "PROJECT_SEARCH";
    ev.files_done = ctx.result.files_scanned;
    ev.files_total = ctx.result.files_scanned;
    ev.current_file = cur_rel;
    ctx.progress_cb(ev);
}

} // namespace

std::string ProjectSearchResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"cancelled\":" << (cancelled ? "true" : "false")
        << ",\"totalMatches\":" << total_matches
        << ",\"matchedFiles\":" << matched_files
        << ",\"truncated\":" << (truncated ? "true" : "false")
        << ",\"filesScanned\":" << files_scanned
        << ",\"items\":[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) oss << ',';
        const auto& it = items[i];
        oss << "{\"relPath\":" << json::QuoteJsonString(it.rel_path)
            << ",\"line\":" << it.line
            << ",\"startCol\":" << it.start_col
            << ",\"endCol\":" << it.end_col
            << ",\"linePreview\":" << json::QuoteJsonString(it.line_preview)
            << ",\"previewMatchStartCol\":" << it.preview_match_start_col
            << ",\"previewMatchEndCol\":" << it.preview_match_end_col
            << "}";
    }
    oss << "]";
    if (!error_message.empty()) {
        oss << ",\"errorMessage\":" << json::QuoteJsonString(error_message);
    }
    oss << "}";
    return oss.str();
}

ProjectSearchResult ProjectTextSearch::SearchProject(
    const std::string& task_id,
    const std::string& root_path,
    const std::string& query,
    bool case_sensitive,
    const std::string& sub_dir_override,
    uint32_t max_results,
    const bridge::CancelToken& cancel_token,
    const bridge::ProgressCallback& progress_cb) {
    ProjectSearchResult err_res;
    if (query.empty()) {
        err_res.ok = true;
        return err_res;
    }

    if (root_path.empty()) {
        err_res.error_message = "Empty rootPath";
        return err_res;
    }

    bool override_is_empty = false;
    bool override_valid = true;
    std::string clean_override = NormalizeSubDirOverride(sub_dir_override, override_is_empty, override_valid);
    if (!override_valid) {
        err_res.error_message = "Invalid subDirOverride";
        return err_res;
    }

    std::string start_full;
    std::string clean_rel;
    if (!vfs::ReadOnlyVfs::ResolveSafeChildPath(root_path, clean_override, start_full, clean_rel)) {
        err_res.error_message = "Unsafe or invalid search path";
        return err_res;
    }

    struct stat st {};
    if (::stat(start_full.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
        err_res.error_message = "Search target is not an existing directory";
        return err_res;
    }

    uint32_t clamped_max = (max_results == 0) ? kDefaultMaxResults : std::min(max_results, kHardMaxResults);

    WalkContext ctx;
    ctx.task_id = task_id;
    ctx.needle = case_sensitive ? query : common::FoldAsciiLower(query);
    ctx.case_sensitive = case_sensitive;
    ctx.use_exclusions = override_is_empty;
    ctx.allow_dot_git = !override_is_empty && OverrideExplicitlyTargetsDotGit(clean_rel);
    ctx.max_results = clamped_max;
    ctx.cancel_token = cancel_token;
    ctx.progress_cb = progress_cb;

    bool completed = common::WalkScopedFiles(
        start_full, clean_rel, ctx.use_exclusions, ctx.allow_dot_git, ctx.cancel_token,
        [&](const common::ScopedFileEntry& fe) -> bool {
            SearchSingleFile(
                fe.full_path, fe.rel_path, ctx.needle, ctx.case_sensitive,
                ctx.max_results, ctx.cancel_token, ctx.result);
            EmitProgressIfDue(ctx, fe.rel_path, false);
            return !ctx.result.cancelled && !ctx.result.truncated;
        });
    if (!completed && IsCancelled(ctx.cancel_token)) {
        ctx.result.cancelled = true;
    }
    EmitProgressIfDue(ctx, clean_rel, true);

    ctx.result.ok = true;
    return std::move(ctx.result);
}

} // namespace codereader::search_nav
