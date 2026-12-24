#include "text/preview_decoder.h"

#include <algorithm>
#include <errno.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

#include "common/fs_util.h"
#include "common/json_util.h"
#include "vfs/readonly_vfs.h"

namespace codereader::text {

namespace {

const char* TierToString(PreviewTier tier) {
    switch (tier) {
        case PreviewTier::TIER1_FULL: return "TIER1_FULL";
        case PreviewTier::TIER2_LARGE_LITE: return "TIER2_LARGE_LITE";
        case PreviewTier::TIER3_OVERSIZE: return "TIER3_OVERSIZE";
        case PreviewTier::BINARY_REJECTED: return "BINARY_REJECTED";
        case PreviewTier::NOT_FOUND: return "NOT_FOUND";
    }
    return "NOT_FOUND";
}

const char* EncodingToString(PreviewEncoding enc) {
    switch (enc) {
        case PreviewEncoding::UTF8: return "UTF-8";
        case PreviewEncoding::UTF8_BOM: return "UTF-8 BOM";
        case PreviewEncoding::UTF16_LE: return "UTF-16 LE";
        case PreviewEncoding::UTF16_BE: return "UTF-16 BE";
        case PreviewEncoding::BINARY: return "BINARY";
    }
    return "BINARY";
}

void AppendUtf8Codepoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool IsPrintableAsciiTextByte(uint8_t b) {
    return (b >= 0x20 && b <= 0x7E) || b == '\t' || b == '\n' || b == '\r';
}

bool LooksLikeBomlessUtf16(const uint8_t* data, size_t sample_len, bool& out_little_endian) {
    if (sample_len < 8 || (sample_len % 2) != 0) return false;
    if ((data[0] == 0x7F && data[1] == 'E' && data[2] == 'L' && data[3] == 'F') ||
        (data[0] == 'P' && data[1] == 'K' && data[2] == 0x03 && data[3] == 0x04)) {
        return false;
    }
    size_t even_zeros = 0;
    size_t odd_zeros = 0;
    size_t valid_le_ascii = 0;
    size_t valid_be_ascii = 0;
    size_t pairs = sample_len / 2;
    for (size_t i = 0; i < pairs; ++i) {
        uint8_t b0 = data[2 * i];
        uint8_t b1 = data[2 * i + 1];
        if (b0 == 0 && b1 == 0) {
            return false;
        }
        if (b0 == 0) {
            even_zeros++;
            if (IsPrintableAsciiTextByte(b1)) valid_be_ascii++;
        }
        if (b1 == 0) {
            odd_zeros++;
            if (IsPrintableAsciiTextByte(b0)) valid_le_ascii++;
        }
    }
    if (odd_zeros >= (pairs * 3) / 5 && even_zeros == 0 && valid_le_ascii == odd_zeros) {
        out_little_endian = true;
        return true;
    }
    if (even_zeros >= (pairs * 3) / 5 && odd_zeros == 0 && valid_be_ascii == even_zeros) {
        out_little_endian = false;
        return true;
    }
    return false;
}

bool ContainsBinaryBytes(const uint8_t* data, size_t len, bool check_control_ratio) {
    size_t ctrl_count = 0;
    for (size_t i = 0; i < len; ++i) {
        uint8_t b = data[i];
        if (b == 0x00) {
            return true;
        }
        if (check_control_ratio && (b < 0x09 || (b > 0x0D && b < 0x20 && b != 0x1B))) {
            ctrl_count++;
        }
    }
    if (check_control_ratio && len >= 32 && ctrl_count * 10 > len * 3) {
        return true;
    }
    return false;
}

void DecodeUtf16ToUtf8(
    const uint8_t* data,
    size_t len,
    bool little_endian,
    std::string& out_utf8,
    bool& out_has_warning) {
    out_utf8.reserve(len);
    size_t i = 0;
    while (i + 1 < len) {
        uint16_t u1 = little_endian
                          ? static_cast<uint16_t>(data[i] | (data[i + 1] << 8))
                          : static_cast<uint16_t>((data[i] << 8) | data[i + 1]);
        i += 2;
        if (u1 >= 0xD800 && u1 <= 0xDBFF) {
            if (i + 1 < len) {
                uint16_t u2 = little_endian
                                  ? static_cast<uint16_t>(data[i] | (data[i + 1] << 8))
                                  : static_cast<uint16_t>((data[i] << 8) | data[i + 1]);
                if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                    i += 2;
                    uint32_t cp = 0x10000U + (((u1 - 0xD800U) << 10) | (u2 - 0xDC00U));
                    AppendUtf8Codepoint(out_utf8, cp);
                    continue;
                }
            }
            out_has_warning = true;
            AppendUtf8Codepoint(out_utf8, 0xFFFD);
        } else if (u1 >= 0xDC00 && u1 <= 0xDFFF) {
            out_has_warning = true;
            AppendUtf8Codepoint(out_utf8, 0xFFFD);
        } else {
            AppendUtf8Codepoint(out_utf8, u1);
        }
    }
    if (i < len) {
        out_has_warning = true;
        AppendUtf8Codepoint(out_utf8, 0xFFFD);
    }
}

void DecodeUtf8Strict(
    const uint8_t* data,
    size_t len,
    std::string& out_utf8,
    bool& out_has_warning) {
    out_utf8.reserve(len);
    size_t i = 0;
    while (i < len) {
        uint8_t b0 = data[i];
        if (b0 <= 0x7F) {
            out_utf8.push_back(static_cast<char>(b0));
            i++;
        } else if (b0 >= 0xC2 && b0 <= 0xDF && i + 1 < len && (data[i + 1] & 0xC0) == 0x80) {
            out_utf8.append(reinterpret_cast<const char*>(data + i), 2);
            i += 2;
        } else if (b0 >= 0xE0 && b0 <= 0xEF && i + 2 < len &&
                   (data[i + 1] & 0xC0) == 0x80 && (data[i + 2] & 0xC0) == 0x80 &&
                   !(b0 == 0xE0 && data[i + 1] < 0xA0) &&
                   !(b0 == 0xED && data[i + 1] >= 0xA0)) {
            out_utf8.append(reinterpret_cast<const char*>(data + i), 3);
            i += 3;
        } else if (b0 >= 0xF0 && b0 <= 0xF4 && i + 3 < len &&
                   (data[i + 1] & 0xC0) == 0x80 && (data[i + 2] & 0xC0) == 0x80 &&
                   (data[i + 3] & 0xC0) == 0x80 &&
                   !(b0 == 0xF0 && data[i + 1] < 0x90) &&
                   !(b0 == 0xF4 && data[i + 1] >= 0x90)) {
            out_utf8.append(reinterpret_cast<const char*>(data + i), 4);
            i += 4;
        } else {
            out_has_warning = true;
            AppendUtf8Codepoint(out_utf8, 0xFFFD);
            i++;
        }
    }
}

std::string TruncateUtf8Safe(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<uint8_t>(s[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return s.substr(0, cut);
}

void SplitNormalizedLines(
    const std::string& normalized_utf8,
    std::vector<std::string>& out_lines,
    bool& out_has_long_line) {
    out_lines.clear();
    out_has_long_line = false;
    size_t line_start = 0;
    for (size_t i = 0; i < normalized_utf8.size(); ++i) {
        if (normalized_utf8[i] == '\n') {
            size_t end = i;
            if (end > line_start && normalized_utf8[end - 1] == '\r') {
                end--;
            }
            size_t line_len = end - line_start;
            if (line_len > kLongLineThresholdBytes) {
                out_has_long_line = true;
            }
            out_lines.push_back(normalized_utf8.substr(line_start, line_len));
            line_start = i + 1;
        }
    }
    size_t end = normalized_utf8.size();
    if (end > line_start && normalized_utf8[end - 1] == '\r') {
        end--;
    }
    size_t tail_len = end - line_start;
    if (tail_len > kLongLineThresholdBytes) {
        out_has_long_line = true;
    }
    out_lines.push_back(normalized_utf8.substr(line_start, tail_len));
}

void CapPreviewLines(
    std::vector<std::string>& lines,
    uint64_t max_preview_bytes) {
    std::vector<std::string> capped;
    uint64_t acc = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i == 0 && lines[i].size() > max_preview_bytes) {
            capped.push_back(TruncateUtf8Safe(lines[i], static_cast<size_t>(max_preview_bytes)));
            break;
        }
        if (acc + lines[i].size() > max_preview_bytes && !capped.empty()) {
            break;
        }
        acc += lines[i].size() + 1;
        capped.push_back(std::move(lines[i]));
    }
    lines = std::move(capped);
}

bool ReadExactUpTo(int fd, std::vector<uint8_t>& buf, size_t target_total) {
    while (buf.size() < target_total) {
        size_t cur = buf.size();
        size_t want = std::min<size_t>(target_total - cur, 64 * 1024);
        buf.resize(cur + want);
        ssize_t nr = ::read(fd, buf.data() + cur, want);
        if (nr < 0) {
            if (errno == EINTR) {
                buf.resize(cur);
                continue;
            }
            buf.resize(cur);
            return false;
        }
        buf.resize(cur + static_cast<size_t>(nr));
        if (nr == 0) {
            break;
        }
    }
    return true;
}

uint64_t CountLineFeedsInBuffer(
    const uint8_t* data,
    size_t len,
    bool is_utf16,
    bool utf16_le,
    bool& have_pending_byte,
    uint8_t& pending_byte) {
    uint64_t count = 0;
    if (!is_utf16) {
        for (size_t i = 0; i < len; ++i) {
            if (data[i] == '\n') {
                count++;
            }
        }
        return count;
    }

    size_t i = 0;
    if (have_pending_byte && len > 0) {
        uint8_t b0 = pending_byte;
        uint8_t b1 = data[0];
        uint16_t u = utf16_le ? static_cast<uint16_t>(b0 | (b1 << 8))
                              : static_cast<uint16_t>((b0 << 8) | b1);
        if (u == 0x000A) {
            count++;
        }
        have_pending_byte = false;
        i = 1;
    }
    while (i + 1 < len) {
        uint8_t b0 = data[i];
        uint8_t b1 = data[i + 1];
        uint16_t u = utf16_le ? static_cast<uint16_t>(b0 | (b1 << 8))
                              : static_cast<uint16_t>((b0 << 8) | b1);
        if (u == 0x000A) {
            count++;
        }
        i += 2;
    }
    if (i < len) {
        have_pending_byte = true;
        pending_byte = data[i];
    }
    return count;
}

} // namespace

std::string PreviewResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"tier\":" << json::QuoteJsonString(TierToString(tier))
        << ",\"encoding\":" << json::QuoteJsonString(EncodingToString(encoding))
        << ",\"hasEncodingWarning\":" << (has_encoding_warning ? "true" : "false")
        << ",\"fileSizeBytes\":" << file_size_bytes
        << ",\"mtimeNs\":" << json::QuoteJsonString(mtime_ns)
        << ",\"totalLines\":" << total_lines
        << ",\"lines\":[";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) oss << ',';
        oss << json::QuoteJsonString(lines[i]);
    }
    oss << "]}";
    return oss.str();
}

PreviewResult PreviewDecoder::ReadPreviewTextReadOnly(
    const std::string& full_file_path,
    uint64_t max_preview_bytes) {
    PreviewResult res;
    int fd = vfs::ReadOnlyVfs::OpenReadOnlyFd(full_file_path);
    if (fd < 0) {
        res.ok = false;
        res.tier = PreviewTier::NOT_FOUND;
        res.encoding = PreviewEncoding::BINARY;
        return res;
    }

    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        res.ok = false;
        res.tier = PreviewTier::NOT_FOUND;
        res.encoding = PreviewEncoding::BINARY;
        return res;
    }

    res.file_size_bytes = st.st_size >= 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
    res.mtime_ns = fs::FormatMtimeNs(st);

    // Tier 3 (> 50 MB): reject before reading file payload into memory.
    if (res.file_size_bytes > kTier2MaxBytes) {
        ::close(fd);
        res.ok = true;
        res.tier = PreviewTier::TIER3_OVERSIZE;
        res.encoding = PreviewEncoding::UTF8;
        res.total_lines = 0;
        return res;
    }

    // Empty 0-byte file
    if (res.file_size_bytes == 0) {
        ::close(fd);
        res.ok = true;
        res.tier = PreviewTier::TIER1_FULL;
        res.encoding = PreviewEncoding::UTF8;
        res.total_lines = 1;
        res.lines.push_back("");
        return res;
    }

    uint64_t effective_preview = max_preview_bytes > 0 ? max_preview_bytes : kDefaultMaxPreviewBytes;

    // Read initial 8 KB sample for encoding & binary signature detection.
    std::vector<uint8_t> buf;
    size_t sample_cap = static_cast<size_t>(std::min<uint64_t>(res.file_size_bytes, 8192));
    if (!ReadExactUpTo(fd, buf, sample_cap)) {
        ::close(fd);
        res.ok = false;
        res.tier = PreviewTier::NOT_FOUND;
        return res;
    }

    size_t bom_offset = 0;
    bool is_utf16 = false;
    bool utf16_le = true;

    if (buf.size() >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF) {
        res.encoding = PreviewEncoding::UTF8_BOM;
        bom_offset = 3;
    } else if (buf.size() >= 2 && buf[0] == 0xFF && buf[1] == 0xFE) {
        res.encoding = PreviewEncoding::UTF16_LE;
        bom_offset = 2;
        is_utf16 = true;
        utf16_le = true;
    } else if (buf.size() >= 2 && buf[0] == 0xFE && buf[1] == 0xFF) {
        res.encoding = PreviewEncoding::UTF16_BE;
        bom_offset = 2;
        is_utf16 = true;
        utf16_le = false;
    } else if (LooksLikeBomlessUtf16(buf.data(), buf.size() & ~static_cast<size_t>(1), utf16_le)) {
        res.encoding = utf16_le ? PreviewEncoding::UTF16_LE : PreviewEncoding::UTF16_BE;
        is_utf16 = true;
    } else {
        if (ContainsBinaryBytes(buf.data(), buf.size(), true)) {
            ::close(fd);
            res.ok = true;
            res.tier = PreviewTier::BINARY_REJECTED;
            res.encoding = PreviewEncoding::BINARY;
            return res;
        }
        res.encoding = PreviewEncoding::UTF8;
    }

    if (res.file_size_bytes <= kTier1MaxBytes) {
        // Tier 1 candidate (<= 5 MB): read entire file (or verify no NUL bytes in full buffer).
        size_t prev_read = buf.size();
        if (!ReadExactUpTo(fd, buf, static_cast<size_t>(res.file_size_bytes))) {
            ::close(fd);
            res.ok = false;
            res.tier = PreviewTier::NOT_FOUND;
            return res;
        }
        ::close(fd);

        if (!is_utf16 && buf.size() > prev_read &&
            ContainsBinaryBytes(buf.data() + prev_read, buf.size() - prev_read, false)) {
            res.ok = true;
            res.tier = PreviewTier::BINARY_REJECTED;
            res.encoding = PreviewEncoding::BINARY;
            return res;
        }

        std::string normalized;
        if (is_utf16) {
            DecodeUtf16ToUtf8(buf.data() + bom_offset, buf.size() - bom_offset, utf16_le,
                              normalized, res.has_encoding_warning);
        } else {
            DecodeUtf8Strict(buf.data() + bom_offset, buf.size() - bom_offset,
                             normalized, res.has_encoding_warning);
        }

        bool has_long_line = false;
        SplitNormalizedLines(normalized, res.lines, has_long_line);
        res.total_lines = res.lines.size();
        if (has_long_line) {
            res.tier = PreviewTier::TIER2_LARGE_LITE;
            CapPreviewLines(res.lines, effective_preview);
        } else {
            res.tier = PreviewTier::TIER1_FULL;
        }
        res.ok = true;
        return res;
    }

    // Tier 2 (5 MB < size <= 50 MB): decode preview window, then stream remaining chunks to count exact totalLines.
    size_t preview_target = static_cast<size_t>(std::min<uint64_t>(
        res.file_size_bytes, static_cast<uint64_t>(bom_offset) + effective_preview));
    if (is_utf16 && ((preview_target - bom_offset) % 2 != 0) && preview_target < res.file_size_bytes) {
        preview_target++;
    }
    if (!ReadExactUpTo(fd, buf, preview_target)) {
        ::close(fd);
        res.ok = false;
        res.tier = PreviewTier::NOT_FOUND;
        return res;
    }

    if (!is_utf16 && ContainsBinaryBytes(buf.data() + bom_offset, buf.size() - bom_offset, false)) {
        ::close(fd);
        res.ok = true;
        res.tier = PreviewTier::BINARY_REJECTED;
        res.encoding = PreviewEncoding::BINARY;
        return res;
    }

    std::string preview_utf8;
    if (is_utf16) {
        DecodeUtf16ToUtf8(buf.data() + bom_offset, buf.size() - bom_offset, utf16_le,
                          preview_utf8, res.has_encoding_warning);
    } else {
        DecodeUtf8Strict(buf.data() + bom_offset, buf.size() - bom_offset,
                         preview_utf8, res.has_encoding_warning);
    }

    bool unused_long = false;
    SplitNormalizedLines(preview_utf8, res.lines, unused_long);
    CapPreviewLines(res.lines, effective_preview);

    // Count exact total line feeds across the whole file (starting from bom_offset).
    bool have_pending = false;
    uint8_t pending = 0;
    uint64_t lf_count = CountLineFeedsInBuffer(
        buf.data() + bom_offset, buf.size() - bom_offset, is_utf16, utf16_le, have_pending, pending);

    std::vector<uint8_t> stream_buf(64 * 1024);
    while (true) {
        ssize_t nr = ::read(fd, stream_buf.data(), stream_buf.size());
        if (nr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (nr == 0) {
            break;
        }
        lf_count += CountLineFeedsInBuffer(
            stream_buf.data(), static_cast<size_t>(nr), is_utf16, utf16_le, have_pending, pending);
    }
    ::close(fd);

    res.ok = true;
    res.tier = PreviewTier::TIER2_LARGE_LITE;
    res.total_lines = lf_count + 1;
    return res;
}

} // namespace codereader::text
