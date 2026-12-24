#ifndef CODEREADER_TEXT_PREVIEW_DECODER_H
#define CODEREADER_TEXT_PREVIEW_DECODER_H

#include <cstdint>
#include <string>
#include <vector>

namespace codereader::text {

enum class PreviewTier {
    TIER1_FULL = 0,
    TIER2_LARGE_LITE,
    TIER3_OVERSIZE,
    BINARY_REJECTED,
    NOT_FOUND
};

enum class PreviewEncoding {
    UTF8 = 0,
    UTF8_BOM,
    UTF16_LE,
    UTF16_BE,
    BINARY
};

struct PreviewResult {
    bool ok = false;
    PreviewTier tier = PreviewTier::NOT_FOUND;
    PreviewEncoding encoding = PreviewEncoding::BINARY;
    bool has_encoding_warning = false;
    uint64_t file_size_bytes = 0;
    std::string mtime_ns = "0";
    uint64_t total_lines = 0;
    std::vector<std::string> lines;

    std::string ToJson() const;
};

constexpr uint64_t kTier1MaxBytes = 5ULL * 1024ULL * 1024ULL;
constexpr uint64_t kTier2MaxBytes = 50ULL * 1024ULL * 1024ULL;
constexpr size_t kLongLineThresholdBytes = 10000;
constexpr uint64_t kDefaultMaxPreviewBytes = 256ULL * 1024ULL;

class PreviewDecoder {
public:
    // Opens full_file_path strictly via ReadOnlyVfs (O_RDONLY | O_CLOEXEC), enforces 5MB/50MB tiering,
    // detects UTF-8 / UTF-8 BOM / UTF-16 LE / UTF-16 BE / BINARY, replaces invalid bytes with U+FFFD,
    // and strips CRLF / LF line endings.
    static PreviewResult ReadPreviewTextReadOnly(
        const std::string& full_file_path,
        uint64_t max_preview_bytes = kDefaultMaxPreviewBytes);
};

} // namespace codereader::text

#endif // CODEREADER_TEXT_PREVIEW_DECODER_H
