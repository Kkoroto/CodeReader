#include "text/document_buffer.h"

#include <algorithm>
#include <cstring>
#include <errno.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

#include "common/fs_util.h"
#include "common/json_util.h"
#include "text/line_column_mapper.h"
#include "vfs/readonly_vfs.h"

namespace codereader::text {

namespace {

std::atomic<uint64_t> g_next_doc_epoch{1};

const char* DocTierToString(PreviewTier tier) {
    switch (tier) {
        case PreviewTier::TIER1_FULL: return "TIER1_FULL";
        case PreviewTier::TIER2_LARGE_LITE: return "TIER2_LARGE_LITE";
        case PreviewTier::TIER3_OVERSIZE: return "TIER3_OVERSIZE";
        case PreviewTier::BINARY_REJECTED: return "BINARY_REJECTED";
        case PreviewTier::NOT_FOUND: return "NOT_FOUND";
    }
    return "NOT_FOUND";
}

const char* DocEncodingToString(PreviewEncoding enc) {
    switch (enc) {
        case PreviewEncoding::UTF8: return "UTF-8";
        case PreviewEncoding::UTF8_BOM: return "UTF-8 BOM";
        case PreviewEncoding::UTF16_LE: return "UTF-16 LE";
        case PreviewEncoding::UTF16_BE: return "UTF-16 BE";
        case PreviewEncoding::BINARY: return "BINARY";
    }
    return "BINARY";
}

void AppendUtf8Cp(std::string& out, uint32_t cp) {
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

bool IsPrintableAsciiByte(uint8_t b) {
    return (b >= 0x20 && b <= 0x7E) || b == '\t' || b == '\n' || b == '\r';
}

bool DetectBomlessUtf16(const uint8_t* data, size_t sample_len, bool& out_little_endian) {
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
            if (IsPrintableAsciiByte(b1)) valid_be_ascii++;
        }
        if (b1 == 0) {
            odd_zeros++;
            if (IsPrintableAsciiByte(b0)) valid_le_ascii++;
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

bool HasBinarySignature(const uint8_t* data, size_t len, bool check_control_ratio) {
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

void DecodeUtf16Range(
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
                    AppendUtf8Cp(out_utf8, cp);
                    continue;
                }
            }
            out_has_warning = true;
            AppendUtf8Cp(out_utf8, 0xFFFD);
        } else if (u1 >= 0xDC00 && u1 <= 0xDFFF) {
            out_has_warning = true;
            AppendUtf8Cp(out_utf8, 0xFFFD);
        } else {
            AppendUtf8Cp(out_utf8, u1);
        }
    }
    if (i < len) {
        out_has_warning = true;
        AppendUtf8Cp(out_utf8, 0xFFFD);
    }
}

void DecodeUtf8Range(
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
            AppendUtf8Cp(out_utf8, 0xFFFD);
            i++;
        }
    }
}

bool ReadUpToBytes(int fd, std::vector<uint8_t>& buf, size_t target_total) {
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

bool PreadExactOrEof(int fd, uint64_t offset, size_t len, std::vector<uint8_t>& out) {
    out.resize(len);
    size_t done = 0;
    while (done < len) {
        ssize_t nr = ::pread(fd, out.data() + done, len - done, static_cast<off_t>(offset + done));
        if (nr < 0) {
            if (errno == EINTR) continue;
            out.resize(done);
            return false;
        }
        if (nr == 0) {
            break;
        }
        done += static_cast<size_t>(nr);
    }
    out.resize(done);
    return true;
}

// Streaming UTF-8 validator preserving exact multi-byte sequence state across chunk boundaries.
struct Utf8StreamValidator {
    int expected_cont = 0;
    uint8_t lead_byte = 0;
    int seen_cont = 0;
    bool has_warning = false;

    void Feed(uint8_t b) {
        if (expected_cont == 0) {
            if (b <= 0x7F) {
                return;
            } else if (b >= 0xC2 && b <= 0xDF) {
                expected_cont = 1;
                lead_byte = b;
                seen_cont = 0;
            } else if (b >= 0xE0 && b <= 0xEF) {
                expected_cont = 2;
                lead_byte = b;
                seen_cont = 0;
            } else if (b >= 0xF0 && b <= 0xF4) {
                expected_cont = 3;
                lead_byte = b;
                seen_cont = 0;
            } else {
                has_warning = true;
            }
            return;
        }

        if ((b & 0xC0) != 0x80) {
            has_warning = true;
            expected_cont = 0;
            seen_cont = 0;
            Feed(b);
            return;
        }
        if (seen_cont == 0) {
            if ((lead_byte == 0xE0 && b < 0xA0) ||
                (lead_byte == 0xED && b >= 0xA0) ||
                (lead_byte == 0xF0 && b < 0x90) ||
                (lead_byte == 0xF4 && b >= 0x90)) {
                has_warning = true;
                expected_cont = 0;
                seen_cont = 0;
                return;
            }
        }
        seen_cont++;
        if (seen_cont == expected_cont) {
            expected_cont = 0;
            seen_cont = 0;
        }
    }

    void Finish() {
        if (expected_cont > 0) {
            has_warning = true;
            expected_cont = 0;
            seen_cont = 0;
        }
    }
};

} // namespace

std::string DocumentOpenResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"docKey\":" << json::QuoteJsonString(doc_key)
        << ",\"tier\":" << json::QuoteJsonString(DocTierToString(tier))
        << ",\"encoding\":" << json::QuoteJsonString(DocEncodingToString(encoding))
        << ",\"hasEncodingWarning\":" << (has_encoding_warning ? "true" : "false")
        << ",\"fileSizeBytes\":" << file_size_bytes
        << ",\"mtimeNs\":" << json::QuoteJsonString(mtime_ns)
        << ",\"totalLines\":" << total_lines
        << ",\"maxLineBytes\":" << max_line_bytes
        << ",\"errorMessage\":" << json::QuoteJsonString(error_message)
        << "}";
    return oss.str();
}

DocumentBuffer::~DocumentBuffer() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

DocumentOpenResult DocumentBuffer::OpenFromFileReadOnly(
    const std::string& doc_key,
    const std::string& full_file_path,
    std::shared_ptr<DocumentBuffer>* out_buffer) {
    if (out_buffer) {
        out_buffer->reset();
    }

    DocumentOpenResult res;
    res.doc_key = doc_key;

    int fd = vfs::ReadOnlyVfs::OpenReadOnlyFd(full_file_path);
    if (fd < 0) {
        res.ok = false;
        res.tier = PreviewTier::NOT_FOUND;
        res.encoding = PreviewEncoding::BINARY;
        res.error_message = "Unable to open file read-only";
        return res;
    }

    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        res.ok = false;
        res.tier = PreviewTier::NOT_FOUND;
        res.encoding = PreviewEncoding::BINARY;
        res.error_message = "Target is not a regular file";
        return res;
    }

    res.file_size_bytes = st.st_size >= 0 ? static_cast<uint64_t>(st.st_size) : 0ULL;
    res.mtime_ns = fs::FormatMtimeNs(st);

    // Tier 3 (> 50 MB): immediate rejection with 0 payload bytes read.
    if (res.file_size_bytes > kTier2MaxBytes) {
        ::close(fd);
        res.ok = true;
        res.tier = PreviewTier::TIER3_OVERSIZE;
        res.encoding = PreviewEncoding::UTF8;
        res.total_lines = 0;
        res.max_line_bytes = 0;
        res.error_message = "File exceeds 50 MB limit";
        return res;
    }

    auto buf_obj = std::shared_ptr<DocumentBuffer>(new DocumentBuffer());
    buf_obj->doc_epoch_ = g_next_doc_epoch.fetch_add(1, std::memory_order_relaxed);
    buf_obj->doc_key_ = doc_key;
    buf_obj->file_path_ = full_file_path;
    buf_obj->file_size_bytes_ = res.file_size_bytes;
    buf_obj->mtime_ns_ = res.mtime_ns;

    // 0-byte empty file: 1 empty physical line.
    if (res.file_size_bytes == 0) {
        ::close(fd);
        buf_obj->tier_ = PreviewTier::TIER1_FULL;
        buf_obj->encoding_ = PreviewEncoding::UTF8;
        buf_obj->total_lines_ = 1;
        buf_obj->max_line_bytes_ = 0;
        buf_obj->line_byte_starts_.push_back(0);
        buf_obj->line_byte_lengths_.push_back(0);

        res.ok = true;
        res.tier = PreviewTier::TIER1_FULL;
        res.encoding = PreviewEncoding::UTF8;
        res.total_lines = 1;
        res.max_line_bytes = 0;
        if (out_buffer) {
            *out_buffer = std::move(buf_obj);
        }
        return res;
    }

    // Read initial 8 KB sample for encoding & binary signature detection.
    std::vector<uint8_t> sample_buf;
    size_t sample_cap = static_cast<size_t>(std::min<uint64_t>(res.file_size_bytes, 8192));
    if (!ReadUpToBytes(fd, sample_buf, sample_cap)) {
        ::close(fd);
        res.ok = false;
        res.tier = PreviewTier::NOT_FOUND;
        res.error_message = "Failed reading file header";
        return res;
    }

    size_t bom_offset = 0;
    bool is_utf16 = false;
    bool utf16_le = true;
    PreviewEncoding detected_enc = PreviewEncoding::UTF8;

    if (sample_buf.size() >= 3 && sample_buf[0] == 0xEF && sample_buf[1] == 0xBB && sample_buf[2] == 0xBF) {
        detected_enc = PreviewEncoding::UTF8_BOM;
        bom_offset = 3;
    } else if (sample_buf.size() >= 2 && sample_buf[0] == 0xFF && sample_buf[1] == 0xFE) {
        detected_enc = PreviewEncoding::UTF16_LE;
        bom_offset = 2;
        is_utf16 = true;
        utf16_le = true;
    } else if (sample_buf.size() >= 2 && sample_buf[0] == 0xFE && sample_buf[1] == 0xFF) {
        detected_enc = PreviewEncoding::UTF16_BE;
        bom_offset = 2;
        is_utf16 = true;
        utf16_le = false;
    } else if (DetectBomlessUtf16(sample_buf.data(), sample_buf.size() & ~static_cast<size_t>(1), utf16_le)) {
        detected_enc = utf16_le ? PreviewEncoding::UTF16_LE : PreviewEncoding::UTF16_BE;
        is_utf16 = true;
    } else {
        if (HasBinarySignature(sample_buf.data(), sample_buf.size(), true)) {
            ::close(fd);
            res.ok = true;
            res.tier = PreviewTier::BINARY_REJECTED;
            res.encoding = PreviewEncoding::BINARY;
            res.error_message = "Binary file rejected";
            return res;
        }
        detected_enc = PreviewEncoding::UTF8;
    }

    buf_obj->encoding_ = detected_enc;
    buf_obj->is_utf16_ = is_utf16;
    buf_obj->utf16_le_ = utf16_le;

    // Tier 1 (<= 5 MB): full decode & physical line table in RAM.
    if (res.file_size_bytes <= kTier1MaxBytes) {
        size_t prev_len = sample_buf.size();
        if (!ReadUpToBytes(fd, sample_buf, static_cast<size_t>(res.file_size_bytes))) {
            ::close(fd);
            res.ok = false;
            res.tier = PreviewTier::NOT_FOUND;
            res.error_message = "Failed reading file payload";
            return res;
        }
        ::close(fd);

        if (!is_utf16 && sample_buf.size() > prev_len &&
            HasBinarySignature(sample_buf.data() + prev_len, sample_buf.size() - prev_len, false)) {
            res.ok = true;
            res.tier = PreviewTier::BINARY_REJECTED;
            res.encoding = PreviewEncoding::BINARY;
            res.error_message = "Binary file rejected";
            return res;
        }

        if (is_utf16) {
            DecodeUtf16Range(sample_buf.data() + bom_offset, sample_buf.size() - bom_offset, utf16_le,
                             buf_obj->normalized_utf8_, buf_obj->has_encoding_warning_);
        } else {
            DecodeUtf8Range(sample_buf.data() + bom_offset, sample_buf.size() - bom_offset,
                            buf_obj->normalized_utf8_, buf_obj->has_encoding_warning_);
        }

        const std::string& s = buf_obj->normalized_utf8_;
        uint32_t line_start = 0;
        uint32_t max_lb = 0;
        for (uint32_t i = 0; i < static_cast<uint32_t>(s.size()); ++i) {
            if (s[i] == '\n') {
                uint32_t end = i;
                if (end > line_start && s[end - 1] == '\r') {
                    end--;
                }
                uint32_t llen = end - line_start;
                if (llen > max_lb) max_lb = llen;
                buf_obj->line_byte_starts_.push_back(line_start);
                buf_obj->line_byte_lengths_.push_back(llen);
                line_start = i + 1;
            }
        }
        uint32_t end = static_cast<uint32_t>(s.size());
        if (end > line_start && s[end - 1] == '\r') {
            end--;
        }
        uint32_t tail_len = end - line_start;
        if (tail_len > max_lb) max_lb = tail_len;
        buf_obj->line_byte_starts_.push_back(line_start);
        buf_obj->line_byte_lengths_.push_back(tail_len);

        buf_obj->max_line_bytes_ = max_lb;
        buf_obj->total_lines_ = static_cast<uint32_t>(buf_obj->line_byte_starts_.size());
        buf_obj->tier_ = (max_lb > kLongLineThresholdBytes)
                             ? PreviewTier::TIER2_LARGE_LITE
                             : PreviewTier::TIER1_FULL;

        res.ok = true;
        res.tier = buf_obj->tier_;
        res.encoding = buf_obj->encoding_;
        res.has_encoding_warning = buf_obj->has_encoding_warning_;
        res.total_lines = buf_obj->total_lines_;
        res.max_line_bytes = buf_obj->max_line_bytes_;
        if (out_buffer) {
            *out_buffer = std::move(buf_obj);
        }
        return res;
    }

    // Tier 2 (5 MB < size <= 50 MB): stream-index line offsets with 64 KB chunks + keep read-only fd for pread LRU.
    buf_obj->tier_ = PreviewTier::TIER2_LARGE_LITE;
    buf_obj->fd_ = fd;
    buf_obj->line_file_offsets_.push_back(static_cast<uint32_t>(bom_offset));

    uint32_t line_start_off = static_cast<uint32_t>(bom_offset);
    uint32_t max_lb = 0;

    if (!is_utf16) {
        Utf8StreamValidator utf8_val;
        bool prev_was_cr = false;

        auto process_utf8_chunk = [&](const uint8_t* ptr, size_t len, uint64_t chunk_file_off) -> bool {
            for (size_t i = 0; i < len; ++i) {
                uint8_t b = ptr[i];
                if (b == 0x00) {
                    return false; // binary rejected
                }
                utf8_val.Feed(b);
                uint32_t abs_pos = static_cast<uint32_t>(chunk_file_off + i);
                if (b == '\n') {
                    uint32_t raw_len = abs_pos - line_start_off;
                    if (prev_was_cr && raw_len > 0) {
                        raw_len--;
                    }
                    if (raw_len > max_lb) max_lb = raw_len;
                    line_start_off = abs_pos + 1;
                    buf_obj->line_file_offsets_.push_back(line_start_off);
                    prev_was_cr = false;
                } else {
                    prev_was_cr = (b == '\r');
                }
            }
            return true;
        };

        if (sample_buf.size() > bom_offset) {
            if (!process_utf8_chunk(sample_buf.data() + bom_offset,
                                    sample_buf.size() - bom_offset,
                                    bom_offset)) {
                res.ok = true;
                res.tier = PreviewTier::BINARY_REJECTED;
                res.encoding = PreviewEncoding::BINARY;
                res.error_message = "Binary file rejected";
                return res;
            }
        }

        std::vector<uint8_t> chunk(kPageSizeBytes);
        uint64_t cursor = sample_buf.size();
        while (cursor < res.file_size_bytes) {
            ssize_t nr = ::pread(fd, chunk.data(), chunk.size(), static_cast<off_t>(cursor));
            if (nr < 0) {
                if (errno == EINTR) continue;
                res.ok = false;
                res.tier = PreviewTier::NOT_FOUND;
                res.error_message = "I/O error scanning file";
                return res;
            }
            if (nr == 0) break;
            if (!process_utf8_chunk(chunk.data(), static_cast<size_t>(nr), cursor)) {
                res.ok = true;
                res.tier = PreviewTier::BINARY_REJECTED;
                res.encoding = PreviewEncoding::BINARY;
                res.error_message = "Binary file rejected";
                return res;
            }
            cursor += static_cast<uint64_t>(nr);
        }
        utf8_val.Finish();
        buf_obj->has_encoding_warning_ = utf8_val.has_warning;

        uint32_t tail_len = static_cast<uint32_t>(res.file_size_bytes) - line_start_off;
        if (prev_was_cr && tail_len > 0) tail_len--;
        if (tail_len > max_lb) max_lb = tail_len;
    } else {
        bool have_pending_byte = false;
        uint8_t pending_byte = 0;
        bool pending_high_surrogate = false;
        bool prev_was_cr = false;

        auto process_utf16_unit = [&](uint16_t u, uint32_t pair_end_off) {
            if (pending_high_surrogate) {
                if (u >= 0xDC00 && u <= 0xDFFF) {
                    pending_high_surrogate = false;
                } else {
                    buf_obj->has_encoding_warning_ = true;
                    pending_high_surrogate = (u >= 0xD800 && u <= 0xDBFF);
                }
            } else if (u >= 0xD800 && u <= 0xDBFF) {
                pending_high_surrogate = true;
            } else if (u >= 0xDC00 && u <= 0xDFFF) {
                buf_obj->has_encoding_warning_ = true;
            }

            if (u == 0x000A) {
                uint32_t raw_len = (pair_end_off - 2) - line_start_off;
                if (prev_was_cr && raw_len >= 2) raw_len -= 2;
                if (raw_len > max_lb) max_lb = raw_len;
                line_start_off = pair_end_off;
                buf_obj->line_file_offsets_.push_back(line_start_off);
                prev_was_cr = false;
            } else {
                prev_was_cr = (u == 0x000D);
            }
        };

        auto process_utf16_chunk = [&](const uint8_t* ptr, size_t len, uint64_t chunk_file_off) {
            size_t i = 0;
            if (have_pending_byte && len > 0) {
                uint16_t u = utf16_le
                                 ? static_cast<uint16_t>(pending_byte | (ptr[0] << 8))
                                 : static_cast<uint16_t>((pending_byte << 8) | ptr[0]);
                have_pending_byte = false;
                process_utf16_unit(u, static_cast<uint32_t>(chunk_file_off + 1));
                i = 1;
            }
            while (i + 1 < len) {
                uint16_t u = utf16_le
                                 ? static_cast<uint16_t>(ptr[i] | (ptr[i + 1] << 8))
                                 : static_cast<uint16_t>((ptr[i] << 8) | ptr[i + 1]);
                process_utf16_unit(u, static_cast<uint32_t>(chunk_file_off + i + 2));
                i += 2;
            }
            if (i < len) {
                have_pending_byte = true;
                pending_byte = ptr[i];
            }
        };

        if (sample_buf.size() > bom_offset) {
            process_utf16_chunk(sample_buf.data() + bom_offset,
                                sample_buf.size() - bom_offset,
                                bom_offset);
        }

        std::vector<uint8_t> chunk(kPageSizeBytes);
        uint64_t cursor = sample_buf.size();
        while (cursor < res.file_size_bytes) {
            ssize_t nr = ::pread(fd, chunk.data(), chunk.size(), static_cast<off_t>(cursor));
            if (nr < 0) {
                if (errno == EINTR) continue;
                res.ok = false;
                res.tier = PreviewTier::NOT_FOUND;
                res.error_message = "I/O error scanning file";
                return res;
            }
            if (nr == 0) break;
            process_utf16_chunk(chunk.data(), static_cast<size_t>(nr), cursor);
            cursor += static_cast<uint64_t>(nr);
        }
        if (have_pending_byte || pending_high_surrogate) {
            buf_obj->has_encoding_warning_ = true;
        }
        uint32_t tail_len = static_cast<uint32_t>(res.file_size_bytes) - line_start_off;
        if (prev_was_cr && tail_len >= 2) tail_len -= 2;
        if (tail_len > max_lb) max_lb = tail_len;
    }

    buf_obj->max_line_bytes_ = max_lb;
    buf_obj->total_lines_ = static_cast<uint32_t>(buf_obj->line_file_offsets_.size());

    res.ok = true;
    res.tier = buf_obj->tier_;
    res.encoding = buf_obj->encoding_;
    res.has_encoding_warning = buf_obj->has_encoding_warning_;
    res.total_lines = buf_obj->total_lines_;
    res.max_line_bytes = buf_obj->max_line_bytes_;
    if (out_buffer) {
        *out_buffer = std::move(buf_obj);
    }
    return res;
}

bool DocumentBuffer::ReadFileRangeCached(
    uint32_t offset,
    uint32_t length,
    std::vector<uint8_t>& out_bytes) const {
    out_bytes.clear();
    if (fd_ < 0 || length == 0) {
        return true;
    }
    out_bytes.reserve(length);
    uint64_t cur = offset;
    uint64_t end = static_cast<uint64_t>(offset) + length;
    while (cur < end) {
        uint32_t page_idx = static_cast<uint32_t>(cur / kPageSizeBytes);
        uint32_t page_off = static_cast<uint32_t>(cur % kPageSizeBytes);
        uint32_t take = static_cast<uint32_t>(std::min<uint64_t>(end - cur, kPageSizeBytes - page_off));

        std::vector<uint8_t> local_page;
        const std::vector<uint8_t>* page_ptr = nullptr;
        {
            std::lock_guard<std::mutex> lk(cache_mutex_);
            page_ptr = page_cache_.Get(page_idx);
            if (page_ptr && page_ptr->size() >= page_off + take) {
                out_bytes.insert(out_bytes.end(),
                                 page_ptr->begin() + page_off,
                                 page_ptr->begin() + page_off + take);
                cur += take;
                continue;
            }
        }

        // Cache miss: pread outside lock so concurrent readers don't stall on disk I/O.
        if (!PreadExactOrEof(fd_, static_cast<uint64_t>(page_idx) * kPageSizeBytes, kPageSizeBytes, local_page)) {
            return false;
        }
        if (local_page.size() <= page_off) {
            break;
        }
        uint32_t avail = static_cast<uint32_t>(std::min<size_t>(take, local_page.size() - page_off));
        out_bytes.insert(out_bytes.end(),
                         local_page.begin() + page_off,
                         local_page.begin() + page_off + avail);

        {
            std::lock_guard<std::mutex> lk(cache_mutex_);
            page_cache_.Put(page_idx, std::move(local_page));
        }
        cur += avail;
        if (avail < take) {
            break;
        }
    }
    return true;
}

std::string DocumentBuffer::GetLineUtf8(uint32_t line_idx_0based) const {
    if (line_idx_0based >= total_lines_) {
        return "";
    }

    if (fd_ < 0) {
        if (line_idx_0based >= line_byte_starts_.size()) {
            return "";
        }
        uint32_t start = line_byte_starts_[line_idx_0based];
        uint32_t len = line_byte_lengths_[line_idx_0based];
        if (start + len > normalized_utf8_.size()) {
            return "";
        }
        return normalized_utf8_.substr(start, len);
    }

    if (line_idx_0based >= line_file_offsets_.size()) {
        return "";
    }
    uint32_t start_off = line_file_offsets_[line_idx_0based];
    uint32_t eol_bytes = is_utf16_ ? 2U : 1U;
    uint32_t end_off = (line_idx_0based + 1 < line_file_offsets_.size())
                           ? (line_file_offsets_[line_idx_0based + 1] - eol_bytes)
                           : static_cast<uint32_t>(file_size_bytes_);
    if (end_off <= start_off) {
        return "";
    }

    std::vector<uint8_t> raw;
    if (!ReadFileRangeCached(start_off, end_off - start_off, raw) || raw.empty()) {
        return "";
    }

    if (!is_utf16_) {
        if (raw.back() == '\r') {
            raw.pop_back();
        }
        if (raw.empty()) return "";
        if (!has_encoding_warning_) {
            return std::string(reinterpret_cast<const char*>(raw.data()), raw.size());
        }
        std::string out;
        bool unused_warn = false;
        DecodeUtf8Range(raw.data(), raw.size(), out, unused_warn);
        return out;
    }

    if (raw.size() >= 2) {
        uint16_t tail_u = utf16_le_
                              ? static_cast<uint16_t>(raw[raw.size() - 2] | (raw[raw.size() - 1] << 8))
                              : static_cast<uint16_t>((raw[raw.size() - 2] << 8) | raw[raw.size() - 1]);
        if (tail_u == 0x000D) {
            raw.resize(raw.size() - 2);
        }
    }
    if (raw.empty()) return "";
    std::string out;
    bool unused_warn = false;
    DecodeUtf16Range(raw.data(), raw.size(), utf16_le_, out, unused_warn);
    return out;
}

std::string DocumentBuffer::ExtractTextRange(
    uint32_t start_line_0,
    uint32_t start_char_col,
    uint32_t end_line_0,
    uint32_t end_char_col) const {
    if (total_lines_ == 0) {
        return "";
    }
    if (start_line_0 > end_line_0 ||
        (start_line_0 == end_line_0 && start_char_col > end_char_col)) {
        std::swap(start_line_0, end_line_0);
        std::swap(start_char_col, end_char_col);
    }
    if (start_line_0 == end_line_0 && start_char_col == end_char_col) {
        return "";
    }
    if (start_line_0 >= total_lines_) {
        return "";
    }

    constexpr size_t kMaxCopyBytes = 512ULL * 1024ULL;
    uint32_t last_line = std::min<uint32_t>(end_line_0, total_lines_ - 1);
    std::string out;

    for (uint32_t l = start_line_0; l <= last_line; ++l) {
        std::string line = GetLineUtf8(l);
        ExpandedLineMapping mapping = BuildExpandedLineMapping(line.data(), line.size(), 4);
        uint32_t c_start = (l == start_line_0) ? std::min(start_char_col, mapping.total_raw_chars) : 0;
        uint32_t c_end = (l == last_line) ? std::min(end_char_col, mapping.total_raw_chars) : mapping.total_raw_chars;
        if (c_end > c_start) {
            uint32_t b_start = CharColToByteOffset(mapping, c_start);
            uint32_t b_end = CharColToByteOffset(mapping, c_end);
            if (b_end > b_start && b_end <= line.size()) {
                size_t avail = kMaxCopyBytes > out.size() ? (kMaxCopyBytes - out.size()) : 0;
                size_t take = std::min<size_t>(b_end - b_start, avail);
                out.append(line.data() + b_start, take);
            }
        }
        if (out.size() >= kMaxCopyBytes) {
            break;
        }
        if (l < last_line) {
            out.push_back('\n');
        }
    }
    return out;
}

void DocumentBuffer::SetParsedSyntax(std::shared_ptr<const parser::ParsedSyntaxData> syntax) const {
    {
        std::lock_guard<std::mutex> lk(syntax_mutex_);
        parsed_syntax_ = std::move(syntax);
    }
    syntax_epoch_.fetch_add(1, std::memory_order_release);
}

std::shared_ptr<const parser::ParsedSyntaxData> DocumentBuffer::GetParsedSyntax() const {
    std::lock_guard<std::mutex> lk(syntax_mutex_);
    return parsed_syntax_;
}

DocumentBufferRegistry& DocumentBufferRegistry::Instance() {
    static DocumentBufferRegistry inst;
    return inst;
}

DocumentOpenResult DocumentBufferRegistry::OpenDocument(
    const std::string& doc_key,
    const std::string& full_file_path) {
    std::shared_ptr<DocumentBuffer> buf;
    DocumentOpenResult res = DocumentBuffer::OpenFromFileReadOnly(doc_key, full_file_path, &buf);
    std::lock_guard<std::mutex> lk(mu_);
    if (buf) {
        docs_[doc_key] = std::move(buf);
    } else {
        docs_.erase(doc_key);
    }
    return res;
}

std::shared_ptr<const DocumentBuffer> DocumentBufferRegistry::GetDocument(const std::string& doc_key) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = docs_.find(doc_key);
    return (it != docs_.end()) ? it->second : nullptr;
}

bool DocumentBufferRegistry::CloseDocument(const std::string& doc_key) {
    std::lock_guard<std::mutex> lk(mu_);
    return docs_.erase(doc_key) > 0;
}

uint32_t DocumentBufferRegistry::ClearByPrefix(const std::string& prefix) {
    std::lock_guard<std::mutex> lk(mu_);
    uint32_t count = 0;
    for (auto it = docs_.begin(); it != docs_.end();) {
        if (prefix.empty() || it->first.rfind(prefix, 0) == 0) {
            it = docs_.erase(it);
            count++;
        } else {
            ++it;
        }
    }
    return count;
}

std::vector<std::string> DocumentBufferRegistry::KeysWithPrefix(const std::string& prefix) const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<std::string> keys;
    for (const auto& kv : docs_) {
        if (prefix.empty() || kv.first.rfind(prefix, 0) == 0) {
            keys.push_back(kv.first);
        }
    }
    return keys;
}

} // namespace codereader::text
