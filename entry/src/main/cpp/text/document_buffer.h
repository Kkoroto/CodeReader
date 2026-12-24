#ifndef CODEREADER_TEXT_DOCUMENT_BUFFER_H
#define CODEREADER_TEXT_DOCUMENT_BUFFER_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "parser/syntax_types.h"
#include "render/typography_lru_cache.h"
#include "text/preview_decoder.h"

namespace codereader::text {

struct DocumentOpenResult {
    bool ok = false;
    std::string doc_key;
    PreviewTier tier = PreviewTier::NOT_FOUND;
    PreviewEncoding encoding = PreviewEncoding::BINARY;
    bool has_encoding_warning = false;
    uint64_t file_size_bytes = 0;
    std::string mtime_ns = "0";
    uint32_t total_lines = 0;
    uint32_t max_line_bytes = 0;
    std::string error_message;

    std::string ToJson() const;
};

class DocumentBuffer {
public:
    ~DocumentBuffer();

    DocumentBuffer(const DocumentBuffer&) = delete;
    DocumentBuffer& operator=(const DocumentBuffer&) = delete;

    // Opens full_file_path strictly via ReadOnlyVfs::OpenReadOnlyFd (O_RDONLY | O_CLOEXEC).
    // Returns nullptr for out_buffer when NOT_FOUND, TIER3_OVERSIZE, or BINARY_REJECTED.
    static DocumentOpenResult OpenFromFileReadOnly(
        const std::string& doc_key,
        const std::string& full_file_path,
        std::shared_ptr<DocumentBuffer>* out_buffer);

    uint64_t DocEpoch() const { return doc_epoch_; }
    const std::string& DocKey() const { return doc_key_; }
    const std::string& FilePath() const { return file_path_; }
    PreviewTier Tier() const { return tier_; }
    PreviewEncoding Encoding() const { return encoding_; }
    bool HasEncodingWarning() const { return has_encoding_warning_; }
    uint64_t FileSizeBytes() const { return file_size_bytes_; }
    const std::string& MtimeNs() const { return mtime_ns_; }
    uint32_t TotalLines() const { return total_lines_; }
    uint32_t MaxLineBytes() const { return max_line_bytes_; }
    bool IsLargeLiteMode() const { return tier_ == PreviewTier::TIER2_LARGE_LITE; }

    // Returns normalized UTF-8 content of 0-based physical line (trailing \r\n / \n stripped).
    std::string GetLineUtf8(uint32_t line_idx_0based) const;

    // Extracts character-accurate UTF-8 text across [start_line_0:start_char_col, end_line_0:end_char_col).
    // Uses full raw lines (no 4096-byte truncation) and joins lines with '\n', capped at 512 KB.
    std::string ExtractTextRange(
        uint32_t start_line_0,
        uint32_t start_char_col,
        uint32_t end_line_0,
        uint32_t end_char_col) const;

    // M3 Syntax attachment (only used when Tier() == TIER1_FULL)
    const std::string& FullNormalizedUtf8() const { return normalized_utf8_; }
    const std::vector<uint32_t>& LineByteStarts() const { return line_byte_starts_; }
    const std::vector<uint32_t>& LineByteLengths() const { return line_byte_lengths_; }

    void SetParsedSyntax(std::shared_ptr<const parser::ParsedSyntaxData> syntax) const;
    std::shared_ptr<const parser::ParsedSyntaxData> GetParsedSyntax() const;
    uint64_t SyntaxEpoch() const { return syntax_epoch_.load(std::memory_order_acquire); }

private:
    DocumentBuffer() = default;

    bool ReadFileRangeCached(uint32_t offset, uint32_t length, std::vector<uint8_t>& out_bytes) const;

    static constexpr size_t kPageSizeBytes = 64 * 1024;
    static constexpr size_t kMaxCachedPages = 64; // 4 MB max pread LRU cache

    uint64_t doc_epoch_ = 0;
    std::string doc_key_;
    std::string file_path_;
    PreviewTier tier_ = PreviewTier::NOT_FOUND;
    PreviewEncoding encoding_ = PreviewEncoding::UTF8;
    bool has_encoding_warning_ = false;
    uint64_t file_size_bytes_ = 0;
    std::string mtime_ns_ = "0";
    uint32_t total_lines_ = 0;
    uint32_t max_line_bytes_ = 0;

    // Tier 1 (and <= 5 MB long-line Tier 2): normalized UTF-8 in RAM
    std::string normalized_utf8_;
    std::vector<uint32_t> line_byte_starts_;
    std::vector<uint32_t> line_byte_lengths_;

    // Tier 2 (5 MB < size <= 50 MB): read-only fd + physical line file offsets + 4 MB pread LRU cache
    int fd_ = -1;
    bool is_utf16_ = false;
    bool utf16_le_ = true;
    std::vector<uint32_t> line_file_offsets_;
    mutable std::mutex cache_mutex_;
    mutable render::LruCache256<uint32_t, std::vector<uint8_t>> page_cache_{kMaxCachedPages};

    mutable std::mutex syntax_mutex_;
    mutable std::shared_ptr<const parser::ParsedSyntaxData> parsed_syntax_;
    mutable std::atomic<uint64_t> syntax_epoch_{0};
};

class DocumentBufferRegistry {
public:
    static DocumentBufferRegistry& Instance();

    DocumentOpenResult OpenDocument(const std::string& doc_key, const std::string& full_file_path);
    std::shared_ptr<const DocumentBuffer> GetDocument(const std::string& doc_key) const;
    bool CloseDocument(const std::string& doc_key);
    uint32_t ClearByPrefix(const std::string& prefix);
    std::vector<std::string> KeysWithPrefix(const std::string& prefix) const;

private:
    DocumentBufferRegistry() = default;

    mutable std::mutex mu_;
    std::unordered_map<std::string, std::shared_ptr<DocumentBuffer>> docs_;
};

} // namespace codereader::text

#endif // CODEREADER_TEXT_DOCUMENT_BUFFER_H
