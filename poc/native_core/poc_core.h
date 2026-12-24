#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace codereader::poc {

// ============================================================================
// 1. Safe .zip Streaming Extraction (POC-04: 7 Security Guards)
// ============================================================================
enum class ZipStatus {
    OK = 0,
    INVALID_ARCHIVE_MAGIC,
    ENCRYPTED_NOT_SUPPORTED,
    UNSAFE_PATH_TRAVERSAL,
    UNSAFE_SYMLINK,
    SIZE_LIMIT_EXCEEDED,
    DISK_SPACE_INSUFFICIENT,
    CORRUPT_ARCHIVE_OR_CRC,
    CANCELLED,
    IO_ERROR
};

struct ZipExtractOptions {
    uint64_t max_uncompressed_bytes = 500ULL * 1024ULL * 1024ULL; // Default 500 MB (Phone limit)
    uint64_t min_free_disk_bytes = 200ULL * 1024ULL * 1024ULL;    // 200 MB disk safety margin
    std::atomic<bool>* cancel_flag = nullptr;
};

struct ZipExtractResult {
    ZipStatus status = ZipStatus::IO_ERROR;
    uint64_t total_files_extracted = 0;
    uint64_t total_bytes_written = 0;
    bool staging_cleaned = true;
    std::string message;
};

const char* ZipStatusToString(ZipStatus status);

ZipExtractResult ExtractZipSafely(
    const std::string& zip_file_path,
    const std::string& sandbox_projects_root,
    const std::string& target_project_dir_name,
    const ZipExtractOptions& options);

// ============================================================================
// 2. Tree-sitter L1/L2 Syntax & Fault-Tolerant Outline Extraction (POC-04)
// ============================================================================
enum class PocLanguage {
    GDSCRIPT,
    CSHARP,
    JSON,
    JSON5
};

struct OutlineItem {
    std::string kind;
    std::string name;
    uint32_t start_line; // 1-based physical line
    uint32_t end_line;   // 1-based physical line
};

struct ParseVerifyResult {
    bool parse_succeeded = false;
    bool has_syntax_error = false;
    uint32_t total_ast_nodes = 0;
    uint32_t error_node_count = 0;
    std::vector<OutlineItem> outline;
    double elapsed_ms = 0.0;
};

ParseVerifyResult ParseAndExtractOutline(PocLanguage lang, const std::string& utf8_source);

// Tolerant C++ JSON5 key-value outline fallback (for POC-04 benchmark comparison)
std::vector<OutlineItem> ExtractJson5OutlineFallback(const std::string& utf8_source);

// ============================================================================
// 3. SQLite 3.55.0 WAL Single-Writer + Concurrent Reader Benchmark (POC-04)
// ============================================================================
struct SqliteWalBenchResult {
    bool passed = false;
    uint32_t inserted_symbols = 0;
    uint32_t concurrent_queries_run = 0;
    uint32_t sqlite_busy_count = 0;
    double insert_total_ms = 0.0;
    double query_avg_ms = 0.0;
    double query_max_ms = 0.0;
    std::string sqlite_version;
    std::string detail;
};

SqliteWalBenchResult RunSqliteWalConcurrencyBenchmark(
    const std::string& db_path,
    uint32_t total_symbols = 200000);

// ============================================================================
// 4. Text Decoding, Binary Detection & Tab/UTF-16 Column Mapping (POC-03 & 04)
// ============================================================================
enum class DetectedEncoding {
    UTF8,
    UTF8_BOM,
    UTF16_LE,
    UTF16_BE,
    BINARY_REJECTED
};

struct DecodedDocument {
    DetectedEncoding encoding = DetectedEncoding::UTF8;
    bool is_binary = false;
    bool has_encoding_Errors = false;
    std::string normalized_utf8;
    std::vector<uint32_t> line_byte_starts; // 0-based index -> start offset in normalized_utf8
    std::vector<uint32_t> line_byte_lengths; // excludes stripped \r\n or \n
};

DecodedDocument DecodeBufferStrict(const uint8_t* data, size_t len);

// Maps between physical raw UTF-8 line, 0-based Unicode char column, and Tab-expanded UTF-16 code units
// (matching OH_Drawing_TypographyGetGlyphPositionAtCoordinateWithCluster & GetRectsForRange)
struct ExpandedLineMapping {
    std::string expanded_utf8;
    uint32_t total_u16_units = 0;
    uint32_t total_raw_chars = 0;
    std::vector<uint32_t> u16_to_raw_char_col;     // size = total_u16_units + 1
    std::vector<uint32_t> raw_char_col_to_u16;     // size = total_raw_chars + 1
    std::vector<uint32_t> raw_char_col_to_raw_byte;// size = total_raw_chars + 1
};

ExpandedLineMapping BuildExpandedLineMapping(const char* line_utf8, size_t line_bytes, uint32_t tab_width = 4);

// ============================================================================
// 5. POSIX Read-Only Directory Probe (POC-01) & Full Self-Test Suite Runner
// ============================================================================
struct PosixDirProbeResult {
    bool open_dir_ok = false;
    bool found_dot_git_or_hidden = false;
    bool read_file_ok = false;
    bool write_rejected_or_skipped = false;
    int write_attempt_errno = 0;
    uint32_t files_scanned = 0;
    uint32_t dirs_scanned = 0;
    uint64_t total_bytes = 0;
    std::string summary;
};

PosixDirProbeResult ProbeDirectoryReadOnlyPosix(const std::string& dir_path, bool test_write_rejection);

struct Poc04SuiteReport {
    bool all_passed = false;
    std::string report_text;
};

Poc04SuiteReport RunAllPoc04Tests(const std::string& scratch_dir);

} // namespace codereader::poc
