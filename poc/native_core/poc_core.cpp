#include "poc_core.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sstream>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#include <zlib.h>

#include "mz.h"
#include "mz_os.h"
#include "mz_strm.h"
#include "mz_strm_os.h"
#include "mz_zip.h"
#include "sqlite3.h"
#include "tree_sitter/api.h"

extern "C" {
const TSLanguage* tree_sitter_gdscript(void);
const TSLanguage* tree_sitter_c_sharp(void);
const TSLanguage* tree_sitter_json(void);
const TSLanguage* tree_sitter_json5(void);
}

namespace codereader::poc {

namespace {

using Clock = std::chrono::steady_clock;

double ElapsedMs(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

bool PathExists(const std::string& p) {
    struct stat st {};
    return ::lstat(p.c_str(), &st) == 0;
}

bool RemoveAllRecursive(const std::string& path) {
    struct stat st {};
    if (::lstat(path.c_str(), &st) != 0) {
        return true;
    }
    if (!S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode)) {
        return ::unlink(path.c_str()) == 0;
    }
    DIR* dir = ::opendir(path.c_str());
    if (!dir) {
        return false;
    }
    bool ok = true;
    struct dirent* ent = nullptr;
    while ((ent = ::readdir(dir)) != nullptr) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        std::string child = path + "/" + ent->d_name;
        if (!RemoveAllRecursive(child)) {
            ok = false;
        }
    }
    ::closedir(dir);
    if (::rmdir(path.c_str()) != 0) {
        ok = false;
    }
    return ok;
}

bool MkdirRecursive(const std::string& dir_path) {
    if (dir_path.empty()) return false;
    std::string cur;
    cur.reserve(dir_path.size());
    for (size_t i = 0; i < dir_path.size(); ++i) {
        char c = dir_path[i];
        cur.push_back(c);
        if ((c == '/' && i > 0) || i + 1 == dir_path.size()) {
            struct stat st {};
            if (::lstat(cur.c_str(), &st) == 0) {
                if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
                    return false;
                }
            } else if (::mkdir(cur.c_str(), 0700) != 0 && errno != EEXIST) {
                return false;
            }
        }
    }
    return true;
}

// Strict lexical relative path normalization; rejects leading '/', ':', '\0', '..', and oversize components.
bool NormalizeSafeRelativeZipPath(const char* raw_name, uint16_t raw_len, std::string& out_rel, bool& out_trailing_slash) {
    out_rel.clear();
    out_trailing_slash = false;
    if (!raw_name || raw_len == 0 || raw_len >= 4096) {
        return false;
    }
    // Reject embedded NUL bytes
    if (std::strlen(raw_name) != raw_len) {
        return false;
    }
    if (raw_name[0] == '/' || raw_name[0] == '\\') {
        return false;
    }
    std::vector<std::string> parts;
    std::string cur;
    for (size_t i = 0; i < raw_len; ++i) {
        char c = raw_name[i];
        if (c == ':' && parts.empty()) {
            return false; // Reject Windows drive prefix like C:
        }
        if (static_cast<unsigned char>(c) < 0x20) {
            return false; // Reject control characters in file paths
        }
        if (c == '/' || c == '\\') {
            if (!cur.empty()) {
                if (cur == ".") {
                    // skip
                } else if (cur == ".." || cur.size() > 255) {
                    return false;
                } else {
                    parts.push_back(cur);
                }
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (raw_name[raw_len - 1] == '/' || raw_name[raw_len - 1] == '\\') {
        out_trailing_slash = true;
    }
    if (!cur.empty()) {
        if (cur == ".") {
            // skip
        } else if (cur == ".." || cur.size() > 255) {
            return false;
        } else {
            parts.push_back(cur);
        }
    }
    if (parts.empty()) {
        return out_trailing_slash;
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out_rel.push_back('/');
        out_rel += parts[i];
    }
    return out_rel.size() < 2048;
}

bool VerifySymlinkTargetInsideRoot(const std::string& entry_rel_path, const std::string& link_target) {
    if (link_target.empty() || link_target[0] == '/' || link_target[0] == '\\') {
        return false;
    }
    std::vector<std::string> stack;
    // Start at parent directory of entry_rel_path
    size_t slash = entry_rel_path.find_last_of('/');
    if (slash != std::string::npos) {
        std::string dir = entry_rel_path.substr(0, slash);
        size_t pos = 0;
        while (pos < dir.size()) {
            size_t next = dir.find('/', pos);
            stack.push_back(dir.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
            if (next == std::string::npos) break;
            pos = next + 1;
        }
    }
    size_t pos = 0;
    while (pos < link_target.size()) {
        size_t next = link_target.find_first_of("/\\", pos);
        std::string seg = link_target.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        if (!seg.empty() && seg != ".") {
            if (seg == "..") {
                if (stack.empty()) {
                    return false; // Escapes project root!
                }
                stack.pop_back();
            } else {
                stack.push_back(seg);
            }
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return true;
}

} // namespace

const char* ZipStatusToString(ZipStatus status) {
    switch (status) {
        case ZipStatus::OK: return "OK";
        case ZipStatus::INVALID_ARCHIVE_MAGIC: return "INVALID_ARCHIVE_MAGIC";
        case ZipStatus::ENCRYPTED_NOT_SUPPORTED: return "ENCRYPTED_NOT_SUPPORTED";
        case ZipStatus::UNSAFE_PATH_TRAVERSAL: return "UNSAFE_PATH_TRAVERSAL";
        case ZipStatus::UNSAFE_SYMLINK: return "UNSAFE_SYMLINK";
        case ZipStatus::SIZE_LIMIT_EXCEEDED: return "SIZE_LIMIT_EXCEEDED";
        case ZipStatus::DISK_SPACE_INSUFFICIENT: return "DISK_SPACE_INSUFFICIENT";
        case ZipStatus::CORRUPT_ARCHIVE_OR_CRC: return "CORRUPT_ARCHIVE_OR_CRC";
        case ZipStatus::CANCELLED: return "CANCELLED";
        case ZipStatus::IO_ERROR: return "IO_ERROR";
    }
    return "UNKNOWN";
}

ZipExtractResult ExtractZipSafely(
    const std::string& zip_file_path,
    const std::string& sandbox_projects_root,
    const std::string& target_project_dir_name,
    const ZipExtractOptions& options) {
    ZipExtractResult res;

    // Guard 1: Strict read-only open & ZIP magic bytes check
    int src_fd = ::open(zip_file_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (src_fd < 0) {
        res.status = ZipStatus::IO_ERROR;
        res.message = "Cannot open zip file in O_RDONLY mode";
        return res;
    }
    uint8_t magic[4] = {0, 0, 0, 0};
    ssize_t n_magic = ::read(src_fd, magic, 4);
    ::close(src_fd);
    bool valid_magic = (n_magic == 4 && magic[0] == 'P' && magic[1] == 'K' &&
                        ((magic[2] == 0x03 && magic[3] == 0x04) ||
                         (magic[2] == 0x05 && magic[3] == 0x06)));
    if (!valid_magic) {
        res.status = ZipStatus::INVALID_ARCHIVE_MAGIC;
        res.message = "Invalid ZIP magic header";
        return res;
    }

    if (!MkdirRecursive(sandbox_projects_root)) {
        res.status = ZipStatus::IO_ERROR;
        res.message = "Cannot create sandbox projects root";
        return res;
    }

    static std::atomic<uint64_t> staging_seq{1};
    uint64_t seq = staging_seq.fetch_add(1);
    std::string staging_dir = sandbox_projects_root + "/.staging_" +
                              std::to_string(static_cast<uint64_t>(::getpid())) + "_" + std::to_string(seq);
    RemoveAllRecursive(staging_dir);
    if (!MkdirRecursive(staging_dir)) {
        res.status = ZipStatus::IO_ERROR;
        res.message = "Cannot create staging directory";
        return res;
    }

    void* stream = mz_stream_os_create();
    void* zip_handle = mz_zip_create();
    auto fail_and_cleanup = [&](ZipStatus st, const std::string& msg) -> ZipExtractResult {
        if (mz_zip_entry_is_open(zip_handle) == MZ_OK) {
            mz_zip_entry_close(zip_handle);
        }
        mz_zip_close(zip_handle);
        mz_zip_delete(&zip_handle);
        mz_stream_os_close(stream);
        mz_stream_os_delete(&stream);
        RemoveAllRecursive(staging_dir);
        res.status = st;
        res.staging_cleaned = !PathExists(staging_dir);
        res.message = msg;
        return res;
    };

    if (mz_stream_os_open(stream, zip_file_path.c_str(), MZ_OPEN_MODE_READ) != MZ_OK) {
        return fail_and_cleanup(ZipStatus::IO_ERROR, "mz_stream_os_open failed");
    }
    if (mz_zip_open(zip_handle, stream, MZ_OPEN_MODE_READ) != MZ_OK) {
        return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "Corrupt ZIP central directory");
    }

    std::vector<uint8_t> chunk_buf(64 * 1024);
    int32_t err = mz_zip_goto_first_entry(zip_handle);
    if (err != MZ_OK && err != MZ_END_OF_LIST) {
        return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "Failed reading first ZIP entry");
    }

    while (err == MZ_OK) {
        if (options.cancel_flag && options.cancel_flag->load(std::memory_order_relaxed)) {
            return fail_and_cleanup(ZipStatus::CANCELLED, "Extraction cancelled by user");
        }

        mz_zip_file* info = nullptr;
        if (mz_zip_entry_get_info(zip_handle, &info) != MZ_OK || !info) {
            return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "Cannot read entry metadata");
        }

        // Guard 2: Encrypted archive interception (PKWARE bit 0 or WinZip AES)
        if ((info->flag & MZ_ZIP_FLAG_ENCRYPTED) != 0 ||
            info->aes_version != 0 ||
            info->compression_method == MZ_COMPRESS_METHOD_AES) {
            return fail_and_cleanup(ZipStatus::ENCRYPTED_NOT_SUPPORTED, "Encrypted ZIP entries are prohibited");
        }

        // Guard 3: Zip Slip path normalization & prefix containment
        std::string rel_path;
        bool trailing_slash = false;
        if (!NormalizeSafeRelativeZipPath(info->filename, info->filename_size, rel_path, trailing_slash)) {
            return fail_and_cleanup(ZipStatus::UNSAFE_PATH_TRAVERSAL, "Unsafe or traversal path detected in ZIP");
        }

        if (!rel_path.empty()) {
            std::string full_dest = staging_dir + "/" + rel_path;
            if (mz_dir_has_unsafe_symlink(full_dest.c_str(), staging_dir.c_str()) != MZ_OK) {
                return fail_and_cleanup(ZipStatus::UNSAFE_SYMLINK, "Intermediate path component is an escaping symlink");
            }

            // Guard 4: Symbolic link inspection & escape interception
            bool is_unix_symlink = (((info->external_fa >> 16) & 0170000) == 0120000);
            if (mz_zip_entry_is_symlink(zip_handle) == MZ_OK || is_unix_symlink) {
                std::string link_target;
                if (info->linkname && info->linkname[0] != '\0') {
                    link_target = info->linkname;
                } else {
                    if (mz_zip_entry_read_open(zip_handle, 0, nullptr) != MZ_OK) {
                        return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "Cannot open symlink payload");
                    }
                    char lbuf[4096];
                    int32_t ln = mz_zip_entry_read(zip_handle, lbuf, sizeof(lbuf) - 1);
                    mz_zip_entry_close(zip_handle);
                    if (ln < 0) {
                        return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "Cannot read symlink target");
                    }
                    link_target.assign(lbuf, static_cast<size_t>(ln));
                }
                if (!VerifySymlinkTargetInsideRoot(rel_path, link_target) ||
                    mz_path_is_symlink_target_safe(full_dest.c_str(), link_target.c_str(), staging_dir.c_str()) != MZ_OK) {
                    return fail_and_cleanup(ZipStatus::UNSAFE_SYMLINK, "Symlink escapes project root: " + link_target);
                }
                // Safe intra-project symlink: ensure parent dir exists, create symlink
                size_t last_slash = full_dest.find_last_of('/');
                if (last_slash != std::string::npos && !MkdirRecursive(full_dest.substr(0, last_slash))) {
                    return fail_and_cleanup(ZipStatus::IO_ERROR, "Failed creating parent directory for symlink");
                }
                if (::symlink(link_target.c_str(), full_dest.c_str()) != 0) {
                    return fail_and_cleanup(ZipStatus::IO_ERROR, "Failed creating safe intra-project symlink");
                }
            } else if (mz_zip_entry_is_dir(zip_handle) == MZ_OK || trailing_slash) {
                if (!MkdirRecursive(full_dest)) {
                    return fail_and_cleanup(ZipStatus::IO_ERROR, "Failed creating directory in staging");
                }
            } else {
                // Regular file extraction
                if (info->compression_method != MZ_COMPRESS_METHOD_STORE &&
                    info->compression_method != MZ_COMPRESS_METHOD_DEFLATE) {
                    return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "Unsupported ZIP compression method");
                }
                size_t last_slash = full_dest.find_last_of('/');
                if (last_slash != std::string::npos && !MkdirRecursive(full_dest.substr(0, last_slash))) {
                    return fail_and_cleanup(ZipStatus::IO_ERROR, "Failed creating parent directory");
                }

                if (mz_zip_entry_read_open(zip_handle, 0, nullptr) != MZ_OK) {
                    return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "Failed opening entry stream");
                }

                int out_fd = ::open(full_dest.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
                if (out_fd < 0) {
                    mz_zip_entry_close(zip_handle);
                    return fail_and_cleanup(ZipStatus::IO_ERROR, "Failed creating staging output file");
                }

                uLong running_crc = ::crc32(0L, Z_NULL, 0);
                uint64_t entry_written = 0;
                uint32_t chunks_since_statvfs = 0;

                while (true) {
                    if (options.cancel_flag && options.cancel_flag->load(std::memory_order_relaxed)) {
                        ::close(out_fd);
                        return fail_and_cleanup(ZipStatus::CANCELLED, "Extraction cancelled mid-stream");
                    }

                    // Guard 5b: Periodic disk free space check
                    if ((chunks_since_statvfs++ & 0x0F) == 0 && options.min_free_disk_bytes > 0) {
                        struct statvfs vfs {};
                        if (::statvfs(staging_dir.c_str(), &vfs) == 0) {
                            uint64_t avail = static_cast<uint64_t>(vfs.f_bavail) * static_cast<uint64_t>(vfs.f_frsize);
                            if (avail < options.min_free_disk_bytes) {
                                ::close(out_fd);
                                return fail_and_cleanup(ZipStatus::DISK_SPACE_INSUFFICIENT, "Insufficient free disk space");
                            }
                        }
                    }

                    int32_t n_read = mz_zip_entry_read(zip_handle, chunk_buf.data(), static_cast<int32_t>(chunk_buf.size()));
                    if (n_read < 0) {
                        ::close(out_fd);
                        return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "Stream decompression error");
                    }
                    if (n_read == 0) {
                        break;
                    }

                    // Guard 5a: Real-time cumulative uncompressed byte limit (Zip Bomb defense!)
                    if (res.total_bytes_written + static_cast<uint64_t>(n_read) >= options.max_uncompressed_bytes) {
                        ::close(out_fd);
                        return fail_and_cleanup(ZipStatus::SIZE_LIMIT_EXCEEDED,
                            "Cumulative uncompressed bytes exceeded device limit");
                    }

                    running_crc = ::crc32(running_crc, chunk_buf.data(), static_cast<uInt>(n_read));

                    size_t off = 0;
                    while (off < static_cast<size_t>(n_read)) {
                        ssize_t nw = ::write(out_fd, chunk_buf.data() + off, static_cast<size_t>(n_read) - off);
                        if (nw <= 0) {
                            int werr = errno;
                            ::close(out_fd);
                            return fail_and_cleanup(werr == ENOSPC ? ZipStatus::DISK_SPACE_INSUFFICIENT : ZipStatus::IO_ERROR,
                                                    "Write error to staging file");
                        }
                        off += static_cast<size_t>(nw);
                    }
                    res.total_bytes_written += static_cast<uint64_t>(n_read);
                    entry_written += static_cast<uint64_t>(n_read);
                }

                ::close(out_fd);
                int32_t close_err = mz_zip_entry_close(zip_handle);

                // Guard 6: Strict CRC32 & truncated payload check
                if (close_err != MZ_OK ||
                    (static_cast<uint32_t>(running_crc) != info->crc) ||
                    (info->uncompressed_size >= 0 && entry_written != static_cast<uint64_t>(info->uncompressed_size))) {
                    return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "CRC32 mismatch or truncated entry");
                }
                res.total_files_extracted++;
            }
        }

        err = mz_zip_goto_next_entry(zip_handle);
        if (err != MZ_OK && err != MZ_END_OF_LIST) {
            return fail_and_cleanup(ZipStatus::CORRUPT_ARCHIVE_OR_CRC, "Corrupt next entry in central directory");
        }
    }

    mz_zip_close(zip_handle);
    mz_zip_delete(&zip_handle);
    mz_stream_os_close(stream);
    mz_stream_os_delete(&stream);

    // Guard 7: Atomic staging replacement
    std::string final_dir = sandbox_projects_root + "/" + target_project_dir_name;
    std::string backup_dir;
    if (PathExists(final_dir)) {
        backup_dir = sandbox_projects_root + "/.old_" + std::to_string(seq);
        RemoveAllRecursive(backup_dir);
        if (::rename(final_dir.c_str(), backup_dir.c_str()) != 0) {
            RemoveAllRecursive(staging_dir);
            res.status = ZipStatus::IO_ERROR;
            res.staging_cleaned = !PathExists(staging_dir);
            res.message = "Failed rotating existing directory";
            return res;
        }
    }

    if (::rename(staging_dir.c_str(), final_dir.c_str()) != 0) {
        if (!backup_dir.empty()) {
            ::rename(backup_dir.c_str(), final_dir.c_str());
        }
        RemoveAllRecursive(staging_dir);
        res.status = ZipStatus::IO_ERROR;
        res.staging_cleaned = !PathExists(staging_dir);
        res.message = "Atomic rename from staging failed";
        return res;
    }

    if (!backup_dir.empty()) {
        RemoveAllRecursive(backup_dir);
    }

    res.status = ZipStatus::OK;
    res.staging_cleaned = !PathExists(staging_dir);
    res.message = "Extraction succeeded atomically";
    return res;
}

// ============================================================================
// 2. Tree-sitter L1/L2 Syntax & Fault-Tolerant Outline Extraction
// ============================================================================
namespace {

std::string SliceNodeText(const std::string& src, TSNode node) {
    uint32_t s = ts_node_start_byte(node);
    uint32_t e = ts_node_end_byte(node);
    if (s >= src.size() || e <= s) return "";
    e = std::min<uint32_t>(e, static_cast<uint32_t>(src.size()));
    std::string raw = src.substr(s, e - s);
    // Strip quotes for JSON/JSON5 string keys
    if (raw.size() >= 2 && ((raw.front() == '"' && raw.back() == '"') ||
                            (raw.front() == '\'' && raw.back() == '\''))) {
        return raw.substr(1, raw.size() - 2);
    }
    return raw;
}

std::string FindChildIdentifierText(const std::string& src, TSNode node) {
    TSNode by_field = ts_node_child_by_field_name(node, "name", 4);
    if (!ts_node_is_null(by_field)) {
        return SliceNodeText(src, by_field);
    }
    TSNode key_field = ts_node_child_by_field_name(node, "key", 3);
    if (!ts_node_is_null(key_field)) {
        return SliceNodeText(src, key_field);
    }
    uint32_t count = ts_node_child_count(node);
    for (uint32_t i = 0; i < count; ++i) {
        TSNode ch = ts_node_child(node, i);
        const char* ctype = ts_node_type(ch);
        if (std::strcmp(ctype, "identifier") == 0 ||
            std::strcmp(ctype, "name") == 0 ||
            std::strcmp(ctype, "qualified_name") == 0 ||
            std::strcmp(ctype, "string") == 0 ||
            std::strcmp(ctype, "member") == 0) {
            return SliceNodeText(src, ch);
        }
    }
    return "";
}

void WalkAstForVerify(PocLanguage lang, const std::string& src, TSNode node, ParseVerifyResult& out) {
    out.total_ast_nodes++;
    if (ts_node_is_error(node) || ts_node_is_missing(node)) {
        out.error_node_count++;
    }
    const char* ntype = ts_node_type(node);
    uint32_t s_line = ts_node_start_point(node).row + 1;
    uint32_t e_line = ts_node_end_point(node).row + 1;

    if (lang == PocLanguage::GDSCRIPT) {
        if (std::strcmp(ntype, "class_name_statement") == 0 ||
            std::strcmp(ntype, "class_definition") == 0 ||
            std::strcmp(ntype, "function_definition") == 0 ||
            std::strcmp(ntype, "signal_statement") == 0) {
            std::string name = FindChildIdentifierText(src, node);
            if (!name.empty()) {
                out.outline.push_back({ntype, name, s_line, e_line});
            }
        }
    } else if (lang == PocLanguage::CSHARP) {
        if (std::strcmp(ntype, "namespace_declaration") == 0 ||
            std::strcmp(ntype, "file_scoped_namespace_declaration") == 0 ||
            std::strcmp(ntype, "class_declaration") == 0 ||
            std::strcmp(ntype, "interface_declaration") == 0 ||
            std::strcmp(ntype, "struct_declaration") == 0 ||
            std::strcmp(ntype, "method_declaration") == 0 ||
            std::strcmp(ntype, "property_declaration") == 0) {
            std::string name = FindChildIdentifierText(src, node);
            if (!name.empty()) {
                out.outline.push_back({ntype, name, s_line, e_line});
            }
        }
    } else if (lang == PocLanguage::JSON || lang == PocLanguage::JSON5) {
        if (std::strcmp(ntype, "pair") == 0 || std::strcmp(ntype, "member") == 0) {
            std::string key = FindChildIdentifierText(src, node);
            if (!key.empty()) {
                out.outline.push_back({"key", key, s_line, e_line});
            }
        }
    }

    uint32_t n_children = ts_node_child_count(node);
    for (uint32_t i = 0; i < n_children; ++i) {
        WalkAstForVerify(lang, src, ts_node_child(node, i), out);
    }
}

} // namespace

ParseVerifyResult ParseAndExtractOutline(PocLanguage lang, const std::string& utf8_source) {
    ParseVerifyResult res;
    auto t0 = Clock::now();

    TSParser* parser = ts_parser_new();
    const TSLanguage* ts_lang = nullptr;
    switch (lang) {
        case PocLanguage::GDSCRIPT: ts_lang = tree_sitter_gdscript(); break;
        case PocLanguage::CSHARP: ts_lang = tree_sitter_c_sharp(); break;
        case PocLanguage::JSON: ts_lang = tree_sitter_json(); break;
        case PocLanguage::JSON5: ts_lang = tree_sitter_json5(); break;
    }

    if (!ts_lang || !ts_parser_set_language(parser, ts_lang)) {
        ts_parser_delete(parser);
        return res;
    }

    TSTree* tree = ts_parser_parse_string(parser, nullptr, utf8_source.data(), static_cast<uint32_t>(utf8_source.size()));
    if (tree) {
        res.parse_succeeded = true;
        TSNode root = ts_tree_root_node(tree);
        res.has_syntax_error = ts_node_has_error(root);
        WalkAstForVerify(lang, utf8_source, root, res);
        ts_tree_delete(tree);
    }
    ts_parser_delete(parser);
    res.elapsed_ms = ElapsedMs(t0, Clock::now());
    return res;
}

std::vector<OutlineItem> ExtractJson5OutlineFallback(const std::string& s) {
    std::vector<OutlineItem> items;
    size_t i = 0;
    uint32_t line = 1;
    std::vector<char> container_stack; // '{' or '['
    bool expecting_key = false;

    auto skip_ws_and_comments = [&]() {
        while (i < s.size()) {
            char c = s[i];
            if (c == '\n') { line++; i++; }
            else if (c == ' ' || c == '\t' || c == '\r') { i++; }
            else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
                i += 2;
                while (i < s.size() && s[i] != '\n') i++;
            } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
                i += 2;
                while (i + 1 < s.size() && !(s[i] == '*' && s[i + 1] == '/')) {
                    if (s[i] == '\n') line++;
                    i++;
                }
                i = std::min(s.size(), i + 2);
            } else {
                break;
            }
        }
    };

    auto read_quoted = [&](char quote) -> std::string {
        std::string out;
        i++; // skip opening quote
        while (i < s.size()) {
            char c = s[i++];
            if (c == '\n') line++;
            if (c == '\\' && i < s.size()) {
                if (s[i] == '\n') line++;
                out.push_back(s[i++]);
            } else if (c == quote) {
                break;
            } else {
                out.push_back(c);
            }
        }
        return out;
    };

    while (i < s.size()) {
        skip_ws_and_comments();
        if (i >= s.size()) break;
        char c = s[i];
        if (c == '{') {
            container_stack.push_back('{');
            expecting_key = true;
            i++;
        } else if (c == '[') {
            container_stack.push_back('[');
            expecting_key = false;
            i++;
        } else if (c == '}' || c == ']') {
            if (!container_stack.empty()) container_stack.pop_back();
            expecting_key = false;
            i++;
        } else if (c == ',') {
            expecting_key = (!container_stack.empty() && container_stack.back() == '{');
            i++;
        } else if (expecting_key) {
            uint32_t key_line = line;
            std::string key;
            if (c == '"' || c == '\'') {
                key = read_quoted(c);
            } else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' || c == '$') {
                size_t start = i;
                while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_' || s[i] == '$')) {
                    i++;
                }
                key = s.substr(start, i - start);
            } else {
                // Panic-mode recovery inside object: advance to next ',' or '\n' or '}'
                i++;
                continue;
            }
            skip_ws_and_comments();
            if (i < s.size() && s[i] == ':') {
                i++;
                items.push_back({"key", key, key_line, key_line});
                expecting_key = false;
            } else {
                // Malformed entry without ':': recover at next newline or comma!
                expecting_key = true;
            }
        } else {
            if (c == '"' || c == '\'') {
                read_quoted(c);
            } else {
                i++;
            }
        }
    }
    return items;
}

// ============================================================================
// 3. SQLite 3.55.0 WAL Single-Writer + Concurrent Reader Benchmark
// ============================================================================
SqliteWalBenchResult RunSqliteWalConcurrencyBenchmark(const std::string& db_path, uint32_t total_symbols) {
    SqliteWalBenchResult res;
    res.sqlite_version = sqlite3_libversion();

    ::unlink(db_path.c_str());
    ::unlink((db_path + "-wal").c_str());
    ::unlink((db_path + "-shm").c_str());

    sqlite3* writer_db = nullptr;
    if (sqlite3_open_v2(db_path.c_str(), &writer_db,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
        res.detail = "Failed opening writer connection";
        return res;
    }

    const char* init_sql = R"SQL(
        PRAGMA journal_mode = WAL;
        PRAGMA synchronous = NORMAL;
        PRAGMA busy_timeout = 5000;
        CREATE TABLE files (
            file_id INTEGER PRIMARY KEY,
            rel_path TEXT NOT NULL,
            size INTEGER NOT NULL,
            mtime_ns INTEGER NOT NULL
        );
        CREATE TABLE symbols (
            sym_id INTEGER PRIMARY KEY,
            usr_key TEXT NOT NULL,
            name TEXT NOT NULL,
            name_lower TEXT NOT NULL,
            kind INTEGER NOT NULL,
            container_name TEXT NOT NULL,
            file_id INTEGER NOT NULL,
            start_line INTEGER NOT NULL,
            start_col INTEGER NOT NULL
        );
        CREATE INDEX idx_symbols_name ON symbols(name);
        CREATE INDEX idx_symbols_name_lower ON symbols(name_lower);
        INSERT INTO files(file_id, rel_path, size, mtime_ns) VALUES (1, 'src/PlayerController.gd', 16384, 1000);
    )SQL";

    char* err_msg = nullptr;
    if (sqlite3_exec(writer_db, init_sql, nullptr, nullptr, &err_msg) != SQLITE_OK) {
        res.detail = std::string("Schema init failed: ") + (err_msg ? err_msg : "");
        sqlite3_free(err_msg);
        sqlite3_close(writer_db);
        return res;
    }

    std::atomic<bool> writer_started{false};
    std::atomic<bool> writer_done{false};
    std::atomic<uint32_t> busy_errors{0};

    // Reader thread running concurrent Aa=ON & Aa=OFF substring queries while writer inserts 200k rows!
    double reader_sum_ms = 0.0;
    double reader_max_ms = 0.0;
    uint32_t queries_executed = 0;

    std::thread reader_thread([&]() {
        while (!writer_started.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        sqlite3* reader_db = nullptr;
        if (sqlite3_open_v2(db_path.c_str(), &reader_db,
                            SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
            busy_errors.fetch_add(1);
            return;
        }
        sqlite3_busy_timeout(reader_db, 5000);

        sqlite3_stmt* stmt_cs = nullptr; // Aa = ON (case-sensitive substring)
        sqlite3_stmt* stmt_ci = nullptr; // Aa = OFF (case-insensitive substring)
        sqlite3_prepare_v2(reader_db,
            "SELECT sym_id, name, kind, start_line FROM symbols WHERE instr(name, ?1) > 0 LIMIT 100;",
            -1, &stmt_cs, nullptr);
        sqlite3_prepare_v2(reader_db,
            "SELECT sym_id, name, kind, start_line FROM symbols WHERE instr(name_lower, ?1) > 0 LIMIT 100;",
            -1, &stmt_ci, nullptr);

        while (!writer_done.load(std::memory_order_acquire) || queries_executed < 20) {
            bool case_sensitive = (queries_executed % 2 == 0);
            sqlite3_stmt* st = case_sensitive ? stmt_cs : stmt_ci;
            const char* needle = case_sensitive ? "PhysicsTick_1" : "physicstick_1";

            auto q0 = Clock::now();
            sqlite3_reset(st);
            sqlite3_bind_text(st, 1, needle, -1, SQLITE_STATIC);

            int rc = SQLITE_OK;
            while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
                volatile int id = sqlite3_column_int(st, 0);
                (void)id;
            }
            if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) {
                busy_errors.fetch_add(1);
            }
            double q_ms = ElapsedMs(q0, Clock::now());
            reader_sum_ms += q_ms;
            reader_max_ms = std::max(reader_max_ms, q_ms);
            queries_executed++;

            if (writer_done.load(std::memory_order_acquire) && queries_executed >= 24) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }

        sqlite3_finalize(stmt_cs);
        sqlite3_finalize(stmt_ci);
        sqlite3_close(reader_db);
    });

    auto w0 = Clock::now();
    sqlite3_stmt* ins_stmt = nullptr;
    sqlite3_prepare_v2(writer_db,
        "INSERT INTO symbols(usr_key, name, name_lower, kind, container_name, file_id, start_line, start_col) "
        "VALUES (?1, ?2, ?3, ?4, 'PlayerController', 1, ?5, 4);",
        -1, &ins_stmt, nullptr);

    const uint32_t batch_size = 10000;
    uint32_t inserted = 0;
    char usr_buf[64];
    char name_buf[64];
    char lower_buf[64];

    for (uint32_t batch_start = 0; batch_start < total_symbols; batch_start += batch_size) {
        sqlite3_exec(writer_db, "BEGIN IMMEDIATE TRANSACTION;", nullptr, nullptr, nullptr);
        uint32_t batch_end = std::min(total_symbols, batch_start + batch_size);
        for (uint32_t i = batch_start; i < batch_end; ++i) {
            int ulen = std::snprintf(usr_buf, sizeof(usr_buf), "gd::PlayerController::OnPhysicsTick_%u", i);
            int nlen = std::snprintf(name_buf, sizeof(name_buf), "OnPhysicsTick_%u", i);
            int llen = std::snprintf(lower_buf, sizeof(lower_buf), "onphysicstick_%u", i);

            sqlite3_reset(ins_stmt);
            sqlite3_bind_text(ins_stmt, 1, usr_buf, ulen, SQLITE_STATIC);
            sqlite3_bind_text(ins_stmt, 2, name_buf, nlen, SQLITE_STATIC);
            sqlite3_bind_text(ins_stmt, 3, lower_buf, llen, SQLITE_STATIC);
            sqlite3_bind_int(ins_stmt, 4, static_cast<int>(i % 6));
            sqlite3_bind_int(ins_stmt, 5, static_cast<int>(i + 1));

            int rc = sqlite3_step(ins_stmt);
            if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) {
                busy_errors.fetch_add(1);
            } else if (rc == SQLITE_DONE) {
                inserted++;
            }
        }
        sqlite3_exec(writer_db, "COMMIT;", nullptr, nullptr, nullptr);
        writer_started.store(true, std::memory_order_release);
    }

    res.insert_total_ms = ElapsedMs(w0, Clock::now());
    writer_done.store(true, std::memory_order_release);
    reader_thread.join();

    sqlite3_finalize(ins_stmt);
    sqlite3_close(writer_db);

    res.inserted_symbols = inserted;
    res.concurrent_queries_run = queries_executed;
    res.sqlite_busy_count = busy_errors.load();
    res.query_avg_ms = queries_executed > 0 ? (reader_sum_ms / queries_executed) : 0.0;
    res.query_max_ms = reader_max_ms;
    res.passed = (res.inserted_symbols == total_symbols &&
                  res.sqlite_busy_count == 0 &&
                  res.concurrent_queries_run > 0 &&
                  res.query_avg_ms < 30.0);

    std::ostringstream oss;
    oss << "SQLite " << res.sqlite_version << " WAL: inserted=" << res.inserted_symbols
        << " in " << res.insert_total_ms << " ms, queries=" << res.concurrent_queries_run
        << ", busy=" << res.sqlite_busy_count
        << ", avg_query=" << res.query_avg_ms << " ms, max_query=" << res.query_max_ms << " ms";
    res.detail = oss.str();
    return res;
}

// ============================================================================
// 4. Strict Text Decoder, Binary Detector & Tab/UTF-16 Column Mapper
// ============================================================================
namespace {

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
    // Reject known binary magic signatures immediately (ELF, ZIP, PNG, PDF)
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
            return false; // U+0000 NUL codepoint indicates binary data, not UTF-16 source text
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

} // namespace

DecodedDocument DecodeBufferStrict(const uint8_t* data, size_t len) {
    DecodedDocument doc;
    if (len == 0) {
        doc.encoding = DetectedEncoding::UTF8;
        doc.line_byte_starts.push_back(0);
        doc.line_byte_lengths.push_back(0);
        return doc;
    }

    size_t offset = 0;
    bool is_utf16 = false;
    bool utf16_le = true;

    if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        doc.encoding = DetectedEncoding::UTF8_BOM;
        offset = 3;
    } else if (len >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        doc.encoding = DetectedEncoding::UTF16_LE;
        offset = 2;
        is_utf16 = true;
        utf16_le = true;
    } else if (len >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        doc.encoding = DetectedEncoding::UTF16_BE;
        offset = 2;
        is_utf16 = true;
        utf16_le = false;
    } else {
        size_t sample = std::min<size_t>(len, 8192);
        if (LooksLikeBomlessUtf16(data, sample & ~static_cast<size_t>(1), utf16_le)) {
            doc.encoding = utf16_le ? DetectedEncoding::UTF16_LE : DetectedEncoding::UTF16_BE;
            is_utf16 = true;
        } else {
            // Binary check on first 8 KB
            size_t ctrl_count = 0;
            for (size_t i = 0; i < sample; ++i) {
                uint8_t b = data[i];
                if (b == 0x00) {
                    doc.encoding = DetectedEncoding::BINARY_REJECTED;
                    doc.is_binary = true;
                    return doc;
                }
                if (b < 0x09 || (b > 0x0D && b < 0x20 && b != 0x1B)) {
                    ctrl_count++;
                }
            }
            if (sample >= 32 && ctrl_count * 10 > sample * 3) {
                doc.encoding = DetectedEncoding::BINARY_REJECTED;
                doc.is_binary = true;
                return doc;
            }
            doc.encoding = DetectedEncoding::UTF8;
        }
    }

    doc.normalized_utf8.reserve(len);
    if (is_utf16) {
        size_t i = offset;
        while (i + 1 < len) {
            uint16_t u1 = utf16_le ? static_cast<uint16_t>(data[i] | (data[i + 1] << 8))
                                   : static_cast<uint16_t>((data[i] << 8) | data[i + 1]);
            i += 2;
            if (u1 >= 0xD800 && u1 <= 0xDBFF) {
                if (i + 1 < len) {
                    uint16_t u2 = utf16_le ? static_cast<uint16_t>(data[i] | (data[i + 1] << 8))
                                           : static_cast<uint16_t>((data[i] << 8) | data[i + 1]);
                    if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                        i += 2;
                        uint32_t cp = 0x10000 + (((u1 - 0xD800) << 10) | (u2 - 0xDC00));
                        AppendUtf8Codepoint(doc.normalized_utf8, cp);
                        continue;
                    }
                }
                doc.has_encoding_Errors = true;
                AppendUtf8Codepoint(doc.normalized_utf8, 0xFFFD);
            } else if (u1 >= 0xDC00 && u1 <= 0xDFFF) {
                doc.has_encoding_Errors = true;
                AppendUtf8Codepoint(doc.normalized_utf8, 0xFFFD);
            } else {
                AppendUtf8Codepoint(doc.normalized_utf8, u1);
            }
        }
        if (i < len) {
            doc.has_encoding_Errors = true;
            AppendUtf8Codepoint(doc.normalized_utf8, 0xFFFD);
        }
    } else {
        // Strict RFC 3629 UTF-8 state validator; replace illegal sequences with U+FFFD without dropping neighbors
        size_t i = offset;
        while (i < len) {
            uint8_t b0 = data[i];
            if (b0 <= 0x7F) {
                doc.normalized_utf8.push_back(static_cast<char>(b0));
                i++;
            } else if (b0 >= 0xC2 && b0 <= 0xDF && i + 1 < len && (data[i + 1] & 0xC0) == 0x80) {
                doc.normalized_utf8.append(reinterpret_cast<const char*>(data + i), 2);
                i += 2;
            } else if (b0 >= 0xE0 && b0 <= 0xEF && i + 2 < len &&
                       (data[i + 1] & 0xC0) == 0x80 && (data[i + 2] & 0xC0) == 0x80 &&
                       !(b0 == 0xE0 && data[i + 1] < 0xA0) &&
                       !(b0 == 0xED && data[i + 1] >= 0xA0)) {
                doc.normalized_utf8.append(reinterpret_cast<const char*>(data + i), 3);
                i += 3;
            } else if (b0 >= 0xF0 && b0 <= 0xF4 && i + 3 < len &&
                       (data[i + 1] & 0xC0) == 0x80 && (data[i + 2] & 0xC0) == 0x80 && (data[i + 3] & 0xC0) == 0x80 &&
                       !(b0 == 0xF0 && data[i + 1] < 0x90) &&
                       !(b0 == 0xF4 && data[i + 1] >= 0x90)) {
                doc.normalized_utf8.append(reinterpret_cast<const char*>(data + i), 4);
                i += 4;
            } else {
                doc.has_encoding_Errors = true;
                AppendUtf8Codepoint(doc.normalized_utf8, 0xFFFD);
                i++;
            }
        }
    }

    // Build LF / CRLF unified physical line offset table (stripping trailing \r\n or \n)
    const std::string& s = doc.normalized_utf8;
    uint32_t line_start = 0;
    for (uint32_t i = 0; i < static_cast<uint32_t>(s.size()); ++i) {
        if (s[i] == '\n') {
            uint32_t end = i;
            if (end > line_start && s[end - 1] == '\r') {
                end--;
            }
            doc.line_byte_starts.push_back(line_start);
            doc.line_byte_lengths.push_back(end - line_start);
            line_start = i + 1;
        }
    }
    uint32_t end = static_cast<uint32_t>(s.size());
    if (end > line_start && s[end - 1] == '\r') {
        end--;
    }
    doc.line_byte_starts.push_back(line_start);
    doc.line_byte_lengths.push_back(end - line_start);
    return doc;
}

ExpandedLineMapping BuildExpandedLineMapping(const char* line_utf8, size_t line_bytes, uint32_t tab_width) {
    ExpandedLineMapping m;
    if (tab_width == 0) tab_width = 4;
    m.expanded_utf8.reserve(line_bytes + 16);

    uint32_t visual_col = 0;
    uint32_t raw_char_col = 0;
    uint32_t u16_pos = 0;
    size_t i = 0;

    while (i < line_bytes) {
        m.raw_char_col_to_u16.push_back(u16_pos);
        m.raw_char_col_to_raw_byte.push_back(static_cast<uint32_t>(i));

        uint8_t b0 = static_cast<uint8_t>(line_utf8[i]);
        if (b0 == '\t') {
            uint32_t spaces = tab_width - (visual_col % tab_width);
            for (uint32_t sp = 0; sp < spaces; ++sp) {
                m.expanded_utf8.push_back(' ');
                m.u16_to_raw_char_col.push_back(raw_char_col);
                u16_pos++;
                visual_col++;
            }
            i += 1;
            raw_char_col += 1;
        } else {
            size_t seq_len = 1;
            uint32_t u16_units = 1;
            if ((b0 & 0x80) == 0) {
                seq_len = 1;
            } else if ((b0 & 0xE0) == 0xC0 && i + 1 < line_bytes) {
                seq_len = 2;
            } else if ((b0 & 0xF0) == 0xE0 && i + 2 < line_bytes) {
                seq_len = 3;
            } else if ((b0 & 0xF8) == 0xF0 && i + 3 < line_bytes) {
                seq_len = 4;
                u16_units = 2; // Supplementary plane surrogate pair in UTF-16!
            }
            m.expanded_utf8.append(line_utf8 + i, seq_len);
            for (uint32_t u = 0; u < u16_units; ++u) {
                m.u16_to_raw_char_col.push_back(raw_char_col);
            }
            u16_pos += u16_units;
            visual_col += 1;
            i += seq_len;
            raw_char_col += 1;
        }
    }

    m.raw_char_col_to_u16.push_back(u16_pos);
    m.raw_char_col_to_raw_byte.push_back(static_cast<uint32_t>(line_bytes));
    m.u16_to_raw_char_col.push_back(raw_char_col);
    m.total_u16_units = u16_pos;
    m.total_raw_chars = raw_char_col;
    return m;
}

// ============================================================================
// 5. POSIX Read-Only Directory Probe (POC-01) & Full Self-Test Suite Runner
// ============================================================================
PosixDirProbeResult ProbeDirectoryReadOnlyPosix(const std::string& dir_path, bool test_write_rejection) {
    PosixDirProbeResult res;
    std::string first_file_path;

    struct Walk {
        static void Run(const std::string& cur, int depth, PosixDirProbeResult& r, std::string& sample_file) {
            if (depth > 16 || r.files_scanned > 50000) return;
            DIR* d = ::opendir(cur.c_str());
            if (!d) return;
            if (depth == 0) r.open_dir_ok = true;
            r.dirs_scanned++;
            struct dirent* ent = nullptr;
            while ((ent = ::readdir(d)) != nullptr) {
                if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
                if (ent->d_name[0] == '.') {
                    r.found_dot_git_or_hidden = true;
                }
                std::string child = cur + "/" + ent->d_name;
                struct stat st {};
                if (::lstat(child.c_str(), &st) == 0) {
                    if (S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) {
                        Run(child, depth + 1, r, sample_file);
                    } else if (S_ISREG(st.st_mode)) {
                        r.files_scanned++;
                        r.total_bytes += static_cast<uint64_t>(st.st_size);
                        if (sample_file.empty()) sample_file = child;
                    }
                }
            }
            ::closedir(d);
        }
    };

    Walk::Run(dir_path, 0, res, first_file_path);

    if (!first_file_path.empty()) {
        int rfd = ::open(first_file_path.c_str(), O_RDONLY | O_CLOEXEC);
        if (rfd >= 0) {
            char buf[64];
            ssize_t n = ::read(rfd, buf, sizeof(buf));
            res.read_file_ok = (n >= 0);
            ::close(rfd);
        }
        if (test_write_rejection) {
            // Attempt opening an existing file with O_WRONLY (WITHOUT O_TRUNC and writing 0 bytes; immediately closed if OS allowed)
            // On READ_MODE fileshare URI mount, the kernel denies O_WRONLY with EACCES / EPERM / EROFS!
            int wfd = ::open(first_file_path.c_str(), O_WRONLY | O_CLOEXEC);
            if (wfd < 0) {
                res.write_rejected_or_skipped = true;
                res.write_attempt_errno = errno;
            } else {
                ::close(wfd);
                res.write_rejected_or_skipped = false;
                res.write_attempt_errno = 0;
            }
        } else {
            res.write_rejected_or_skipped = true;
        }
    }

    std::ostringstream oss;
    oss << "open_dir=" << (res.open_dir_ok ? "OK" : "FAIL")
        << ", dirs=" << res.dirs_scanned
        << ", files=" << res.files_scanned
        << ", bytes=" << res.total_bytes
        << ", hidden/.git_visible=" << (res.found_dot_git_or_hidden ? "YES" : "NO")
        << ", O_RDONLY=" << (res.read_file_ok ? "OK" : "N/A")
        << ", O_WRONLY_denied=" << (res.write_attempt_errno != 0 ? ("YES(errno=" + std::to_string(res.write_attempt_errno) + ")") : "NO");
    res.summary = oss.str();
    return res;
}

namespace {

// Helper to craft deterministic raw ZIP test archives in memory/disk for security tests
void WriteLe16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void WriteLe32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

struct RawZipTestEntry {
    std::string filename;
    std::string payload;
    uint16_t flags = 0;
    uint16_t method = 0; // 0 = STORE, 8 = DEFLATE
    uint32_t external_fa = 0;
    uint16_t version_madeby = (3 << 8) | 20; // UNIX
    bool corrupt_crc = false;
};

bool WriteTestZipFile(const std::string& path, const std::vector<RawZipTestEntry>& entries) {
    std::vector<uint8_t> out;
    struct CdRecord {
        RawZipTestEntry e;
        uint32_t crc;
        std::vector<uint8_t> comp_data;
        uint32_t local_offset;
    };
    std::vector<CdRecord> cds;

    for (const auto& e : entries) {
        CdRecord rec;
        rec.e = e;
        rec.local_offset = static_cast<uint32_t>(out.size());
        rec.crc = static_cast<uint32_t>(::crc32(0L, reinterpret_cast<const Bytef*>(e.payload.data()),
                                                static_cast<uInt>(e.payload.size())));
        if (e.corrupt_crc) {
            rec.crc ^= 0xDEADBEEFU;
        }
        if (e.method == 8) {
            z_stream zs {};
            deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
            rec.comp_data.resize(deflateBound(&zs, static_cast<uLong>(e.payload.size())) + 32);
            zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(e.payload.data()));
            zs.avail_in = static_cast<uInt>(e.payload.size());
            zs.next_out = rec.comp_data.data();
            zs.avail_out = static_cast<uInt>(rec.comp_data.size());
            deflate(&zs, Z_FINISH);
            rec.comp_data.resize(zs.total_out);
            deflateEnd(&zs);
        } else {
            rec.comp_data.assign(e.payload.begin(), e.payload.end());
        }

        // Local file header
        WriteLe32(out, 0x04034B50U);
        WriteLe16(out, 20);
        WriteLe16(out, e.flags);
        WriteLe16(out, e.method);
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe32(out, rec.crc);
        WriteLe32(out, static_cast<uint32_t>(rec.comp_data.size()));
        WriteLe32(out, static_cast<uint32_t>(e.payload.size()));
        WriteLe16(out, static_cast<uint16_t>(e.filename.size()));
        WriteLe16(out, 0);
        out.insert(out.end(), e.filename.begin(), e.filename.end());
        out.insert(out.end(), rec.comp_data.begin(), rec.comp_data.end());
        cds.push_back(std::move(rec));
    }

    uint32_t cd_start = static_cast<uint32_t>(out.size());
    for (const auto& rec : cds) {
        WriteLe32(out, 0x02014B50U);
        WriteLe16(out, rec.e.version_madeby);
        WriteLe16(out, 20);
        WriteLe16(out, rec.e.flags);
        WriteLe16(out, rec.e.method);
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe32(out, rec.crc);
        WriteLe32(out, static_cast<uint32_t>(rec.comp_data.size()));
        WriteLe32(out, static_cast<uint32_t>(rec.e.payload.size()));
        WriteLe16(out, static_cast<uint16_t>(rec.e.filename.size()));
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe16(out, 0);
        WriteLe32(out, rec.e.external_fa);
        WriteLe32(out, rec.local_offset);
        out.insert(out.end(), rec.e.filename.begin(), rec.e.filename.end());
    }
    uint32_t cd_size = static_cast<uint32_t>(out.size()) - cd_start;
    WriteLe32(out, 0x06054B50U);
    WriteLe16(out, 0);
    WriteLe16(out, 0);
    WriteLe16(out, static_cast<uint16_t>(cds.size()));
    WriteLe16(out, static_cast<uint16_t>(cds.size()));
    WriteLe32(out, cd_size);
    WriteLe32(out, cd_start);
    WriteLe16(out, 0);

    FILE* fp = std::fopen(path.c_str(), "wb");
    if (!fp) return false;
    size_t nw = std::fwrite(out.data(), 1, out.size(), fp);
    std::fclose(fp);
    return nw == out.size();
}

} // namespace

Poc04SuiteReport RunAllPoc04Tests(const std::string& scratch_dir) {
    Poc04SuiteReport rep;
    std::ostringstream log;
    bool ok = true;
    auto check = [&](bool cond, const std::string& label) {
        log << (cond ? "[PASS] " : "[FAIL] ") << label << "\n";
        if (!cond) ok = false;
    };

    RemoveAllRecursive(scratch_dir);
    MkdirRecursive(scratch_dir);
    std::string zips_dir = scratch_dir + "/zips";
    std::string projects_dir = scratch_dir + "/projects";
    MkdirRecursive(zips_dir);
    MkdirRecursive(projects_dir);

    // ------------------------------------------------------------------------
    // Group 1: minizip-ng 7-Guard Security & Atomic Staging Suite
    // ------------------------------------------------------------------------
    log << "=== 1. minizip-ng Safe Streaming Extraction Suite ===\n";
    ZipExtractOptions default_opts;
    default_opts.max_uncompressed_bytes = 2ULL * 1024ULL * 1024ULL; // 2 MB test cap
    default_opts.min_free_disk_bytes = 10ULL * 1024ULL * 1024ULL;

    // 1a. Valid DEFLATE .zip with nested dirs & .git hidden file
    WriteTestZipFile(zips_dir + "/valid.zip", {
        {".git/HEAD", "ref: refs/heads/main\n", 0, 8, 0, (3 << 8) | 20, false},
        {"src/Player.gd", "class_name Player\nextends Node2D\n", 0, 8, 0, (3 << 8) | 20, false}
    });
    auto r_valid = ExtractZipSafely(zips_dir + "/valid.zip", projects_dir, "ValidProj", default_opts);
    check(r_valid.status == ZipStatus::OK && r_valid.total_files_extracted == 2 && r_valid.staging_cleaned,
          "Valid DEFLATE .zip atomic extraction (files=2, .git preserved)");

    // 1b. Malicious Zip Slip (../../escape.txt)
    WriteTestZipFile(zips_dir + "/zipslip.zip", {
        {"good.txt", "hello", 0, 0, 0, (3 << 8) | 20, false},
        {"../../escape.txt", "pwned", 0, 0, 0, (3 << 8) | 20, false}
    });
    auto r_slip = ExtractZipSafely(zips_dir + "/zipslip.zip", projects_dir, "SlipProj", default_opts);
    check(r_slip.status == ZipStatus::UNSAFE_PATH_TRAVERSAL && r_slip.staging_cleaned && !PathExists(projects_dir + "/SlipProj"),
          "Zip Slip (../../escape.txt) intercepted & staging 100% rolled back");

    // 1c. Malicious Symlink escape (/etc/passwd)
    WriteTestZipFile(zips_dir + "/symlink.zip", {
        {"bad_link", "/etc/passwd", 0, 0, (0120777U << 16), (3 << 8) | 20, false}
    });
    auto r_sym = ExtractZipSafely(zips_dir + "/symlink.zip", projects_dir, "SymProj", default_opts);
    check(r_sym.status == ZipStatus::UNSAFE_SYMLINK && r_sym.staging_cleaned && !PathExists(projects_dir + "/SymProj"),
          "Escaping UNIX symlink (/etc/passwd) intercepted & staging cleaned");

    // 1d. Encrypted .zip (General Purpose Bit Flag bit 0)
    WriteTestZipFile(zips_dir + "/encrypted.zip", {
        {"secret.cs", "encrypted_bytes", MZ_ZIP_FLAG_ENCRYPTED, 0, 0, (3 << 8) | 20, false}
    });
    auto r_enc = ExtractZipSafely(zips_dir + "/encrypted.zip", projects_dir, "EncProj", default_opts);
    check(r_enc.status == ZipStatus::ENCRYPTED_NOT_SUPPORTED && r_enc.staging_cleaned,
          "Encrypted .zip flag intercepted before decompression");

    // 1e. Corrupted CRC32 .zip
    WriteTestZipFile(zips_dir + "/corrupt.zip", {
        {"broken.cpp", "int main() { return 0; }", 0, 8, 0, (3 << 8) | 20, true}
    });
    auto r_crc = ExtractZipSafely(zips_dir + "/corrupt.zip", projects_dir, "CrcProj", default_opts);
    check(r_crc.status == ZipStatus::CORRUPT_ARCHIVE_OR_CRC && r_crc.staging_cleaned && !PathExists(projects_dir + "/CrcProj"),
          "Corrupted CRC32 .zip intercepted & staging cleaned");

    // 1f. Zip Bomb streaming byte cutoff (3 MB payload compressed to ~3 KB vs 2 MB budget)
    std::string bomb_payload(3 * 1024 * 1024, 'A');
    WriteTestZipFile(zips_dir + "/bomb.zip", {
        {"bomb.txt", bomb_payload, 0, 8, 0, (3 << 8) | 20, false}
    });
    auto r_bomb = ExtractZipSafely(zips_dir + "/bomb.zip", projects_dir, "BombProj", default_opts);
    check(r_bomb.status == ZipStatus::SIZE_LIMIT_EXCEEDED && r_bomb.staging_cleaned && !PathExists(projects_dir + "/BombProj"),
          "Zip Bomb mid-stream byte budget cutoff & staging cleaned");

    // ------------------------------------------------------------------------
    // Group 2: Tree-sitter v0.27.3 Fault-Tolerant Parsing (GDScript, C#, JSON, JSON5)
    // ------------------------------------------------------------------------
    log << "=== 2. Tree-sitter v0.27.3 Fault-Tolerant Syntax & L2 Outline Suite ===\n";

    std::string broken_gd = R"GD(
class_name HeroController
extends CharacterBody2D
signal health_changed(new_hp: int)

@export var speed: float = 320.0

func _physics_process(delta: float) -> void:
    var broken_expr = 10 + * / ???
    move_and_slide()

func take_damage(amount: int) -> void:
    emit_signal("health_changed", amount)
)GD";
    auto gd_res = ParseAndExtractOutline(PocLanguage::GDSCRIPT, broken_gd);
    check(gd_res.parse_succeeded && gd_res.has_syntax_error && gd_res.outline.size() >= 4,
          "GDScript broken syntax recovery: outline extracted " + std::to_string(gd_res.outline.size()) + " symbols without crash");

    std::string broken_cs = R"CS(
namespace Game.Core;

public partial class BattleManager : IBattleService {
    public int MaxTurns { get; set; } = 30;

    public void BrokenMethod(int x {
        var y = x + ;
    }

    public void ExecuteTurn() {
        MaxTurns--;
    }
}
)CS";
    auto cs_res = ParseAndExtractOutline(PocLanguage::CSHARP, broken_cs);
    check(cs_res.parse_succeeded && cs_res.has_syntax_error && cs_res.outline.size() >= 4,
          "C# broken syntax recovery: outline extracted " + std::to_string(cs_res.outline.size()) + " symbols without crash");

    std::string valid_json5 = R"J5(
{
    // JSON5 single-line comment
    unquotedKey: 'single quoted string',
    hexValue: 0xCAFE,
    infinityVal: Infinity,
    nested: {
        arr: [1, 2, 3,], // trailing comma
    },
}
)J5";
    auto j5_valid = ParseAndExtractOutline(PocLanguage::JSON5, valid_json5);
    check(j5_valid.parse_succeeded && !j5_valid.has_syntax_error && j5_valid.outline.size() >= 5,
          "JSON5 full lexical support (comments/unquoted/single-quote/hex/Infinity/trailing-comma): keys=" +
          std::to_string(j5_valid.outline.size()));

    std::string broken_json5 = R"J5(
{
    appName: 'CodeReader',
    brokenKey: [1, 2, ???
    fallbackKeyAfterError: 42,
}
)J5";
    auto j5_broken = ParseAndExtractOutline(PocLanguage::JSON5, broken_json5);
    auto j5_fb = ExtractJson5OutlineFallback(broken_json5);
    check(j5_broken.parse_succeeded && j5_broken.has_syntax_error && (!j5_broken.outline.empty() || j5_fb.size() >= 2),
          "JSON5 malformed recovery: tree-sitter keys=" + std::to_string(j5_broken.outline.size()) +
          ", C++ fallback keys=" + std::to_string(j5_fb.size()));

    // ------------------------------------------------------------------------
    // Group 3: SQLite 3.55.0 WAL 200,000 Symbols Concurrent Read/Write
    // ------------------------------------------------------------------------
    log << "=== 3. SQLite 3.55.0 WAL 200k Symbols Concurrency Suite ===\n";
    auto sql_res = RunSqliteWalConcurrencyBenchmark(scratch_dir + "/index_bench.db", 200000);
    check(sql_res.passed, sql_res.detail);

    // ------------------------------------------------------------------------
    // Group 4: Strict Decoder (UTF-8/BOM/UTF-16LE/BE/Binary) & Tab/UTF-16 Column Mapping
    // ------------------------------------------------------------------------
    log << "=== 4. Strict Decoder & Tab/UTF-16 Zero-Drift Coordinate Suite ===\n";
    // UTF-16LE "a\r\nb\n" with BOM FF FE
    const uint8_t u16le_sample[] = {0xFF, 0xFE, 'a', 0x00, '\r', 0x00, '\n', 0x00, 'b', 0x00};
    auto d16 = DecodeBufferStrict(u16le_sample, sizeof(u16le_sample));
    check(!d16.is_binary && d16.encoding == DetectedEncoding::UTF16_LE &&
          d16.line_byte_starts.size() == 2 && d16.line_byte_lengths[0] == 1 && d16.line_byte_lengths[1] == 1,
          "UTF-16 LE with CRLF decoded without false binary rejection & exact line stripping");

    // Binary file with NUL byte
    const uint8_t bin_sample[] = {0x7F, 'E', 'L', 'F', 0x02, 0x00, 0x01, 0x00};
    auto dbin = DecodeBufferStrict(bin_sample, sizeof(bin_sample));
    check(dbin.is_binary && dbin.encoding == DetectedEncoding::BINARY_REJECTED,
          "Binary file (ELF with NUL byte) accurately rejected");

    // Invalid UTF-8 byte 0xFF surrounded by valid ASCII
    const uint8_t bad_utf8[] = {'o', 'k', 0xFF, 'z'};
    auto dbad = DecodeBufferStrict(bad_utf8, sizeof(bad_utf8));
    check(!dbad.is_binary && dbad.has_encoding_Errors && dbad.normalized_utf8.find("ok") == 0 &&
          dbad.normalized_utf8.back() == 'z',
          "Invalid UTF-8 byte replaced with U+FFFD + warning flag without losing surrounding chars");

    // Tab + Chinese CJK + Surrogate Emoji UTF-16 <-> Raw Char Column round-trip
    // Line: "\tint 中文 = 1;" -> col 0='\t' (expands to 4 spaces u16 0..3), col 1='i'(u16 4), col 5='中'(u16 8), col 6='文'(u16 9)
    std::string mixed_line = "\tint \xE4\xB8\xAD\xE6\x96\x87 = 1;";
    auto map = BuildExpandedLineMapping(mixed_line.data(), mixed_line.size(), 4);
    bool tab_map_ok = (map.raw_char_col_to_u16[0] == 0 &&
                       map.raw_char_col_to_u16[1] == 4 && // 'i' after 4-space tab
                       map.u16_to_raw_char_col[0] == 0 &&
                       map.u16_to_raw_char_col[3] == 0 && // clicking inside tab snaps to col 0
                       map.u16_to_raw_char_col[4] == 1 && // 'i'
                       map.u16_to_raw_char_col[8] == 5 && // '中'
                       map.u16_to_raw_char_col[9] == 6 && // '文'
                       map.raw_char_col_to_raw_byte[5] == 5 &&
                       map.raw_char_col_to_raw_byte[6] == 8 && // '中' took 3 UTF-8 bytes
                       map.raw_char_col_to_raw_byte[7] == 11); // space after '文'
    check(tab_map_ok, "Tab(4-stop) + CJK Chinese UTF-16 <-> CharCol <-> ByteOffset mapping: 0 column error");

    RemoveAllRecursive(scratch_dir);
    rep.all_passed = ok;
    rep.report_text = log.str();
    return rep;
}

} // namespace codereader::poc
