#include "index/sqlite_index_store.h"

#include <algorithm>
#include <cstring>
#include <sqlite3.h>
#include <sstream>
#include <unordered_map>

#include "common/fs_util.h"
#include "common/json_util.h"
#include "common/project_scope.h"

namespace codereader::index {

namespace {

constexpr const char* kSchemaVersion = "1";

std::mutex g_writer_mutex_map_mu;
std::unordered_map<std::string, std::shared_ptr<std::mutex>> g_writer_mutex_map;

std::shared_ptr<std::mutex> GetMutexForDbPath(const std::string& db_path) {
    std::lock_guard<std::mutex> lk(g_writer_mutex_map_mu);
    auto& ptr = g_writer_mutex_map[db_path];
    if (!ptr) {
        ptr = std::make_shared<std::mutex>();
    }
    return ptr;
}

std::string ColumnText(sqlite3_stmt* stmt, int col) {
    const unsigned char* txt = sqlite3_column_text(stmt, col);
    int bytes = sqlite3_column_bytes(stmt, col);
    if (!txt || bytes <= 0) return "";
    return std::string(reinterpret_cast<const char*>(txt), static_cast<size_t>(bytes));
}

semantic::SymbolRecord ReadSymbolRow(sqlite3_stmt* stmt, bool with_rel_path) {
    semantic::SymbolRecord r;
    r.sym_id = sqlite3_column_int64(stmt, 0);
    r.usr_key = ColumnText(stmt, 1);
    r.name = ColumnText(stmt, 2);
    r.name_lower = ColumnText(stmt, 3);
    r.kind = static_cast<semantic::SymbolKind>(sqlite3_column_int(stmt, 4));
    r.container_name = ColumnText(stmt, 5);
    r.signature_hint = ColumnText(stmt, 6);
    r.file_id = sqlite3_column_int64(stmt, 7);
    r.start_line = static_cast<uint32_t>(std::max(1, sqlite3_column_int(stmt, 8)));
    r.start_col = static_cast<uint32_t>(std::max(0, sqlite3_column_int(stmt, 9)));
    r.end_line = static_cast<uint32_t>(std::max(1, sqlite3_column_int(stmt, 10)));
    r.end_col = static_cast<uint32_t>(std::max(0, sqlite3_column_int(stmt, 11)));
    r.is_definition = sqlite3_column_int(stmt, 12);
    if (with_rel_path) {
        r.rel_path = ColumnText(stmt, 13);
    }
    return r;
}

struct StmtGuard {
    sqlite3_stmt* stmt = nullptr;
    ~StmtGuard() {
        if (stmt) sqlite3_finalize(stmt);
    }
};

} // namespace

std::string SymbolSearchResult::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"indexReady\":" << (index_ready ? "true" : "false")
        << ",\"indexPercent\":" << index_percent
        << ",\"totalMatches\":" << total_matches
        << ",\"items\":[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) oss << ',';
        const auto& it = items[i];
        oss << "{\"name\":" << json::QuoteJsonString(it.name)
            << ",\"kind\":" << json::QuoteJsonString(semantic::SymbolKindToString(it.kind))
            << ",\"containerName\":" << json::QuoteJsonString(it.container_name)
            << ",\"signatureHint\":" << json::QuoteJsonString(it.signature_hint)
            << ",\"relPath\":" << json::QuoteJsonString(it.rel_path)
            << ",\"line\":" << it.line
            << ",\"startCol\":" << it.start_col
            << ",\"endCol\":" << it.end_col
            << "}";
    }
    oss << "]";
    if (!error_message.empty()) {
        oss << ",\"errorMessage\":" << json::QuoteJsonString(error_message);
    }
    oss << "}";
    return oss.str();
}

// ----------------------------------------------------------------------------
// SqliteSymbolLookupView (strictly SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX)
// ----------------------------------------------------------------------------
SqliteSymbolLookupView::SqliteSymbolLookupView(const std::string& db_path) {
    if (db_path.empty() || !fs::PathExists(db_path)) return;
    if (sqlite3_open_v2(db_path.c_str(), &db_, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return;
    }
    sqlite3_exec(db_, "PRAGMA busy_timeout = 5000; PRAGMA query_only = ON;", nullptr, nullptr, nullptr);
}

SqliteSymbolLookupView::~SqliteSymbolLookupView() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool SqliteSymbolLookupView::GetFileByRelPath(const std::string& rel_path, semantic::FileRecord& out) {
    if (!db_) return false;
    StmtGuard g;
    const char* sql = "SELECT file_id, rel_path, size_bytes, mtime_ns, lang_id, index_stage, has_parse_err "
                      "FROM files WHERE rel_path = ? LIMIT 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, rel_path.data(), static_cast<int>(rel_path.size()), SQLITE_TRANSIENT);
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        out.file_id = sqlite3_column_int64(g.stmt, 0);
        out.rel_path = ColumnText(g.stmt, 1);
        out.size_bytes = static_cast<uint64_t>(std::max<int64_t>(0, sqlite3_column_int64(g.stmt, 2)));
        out.mtime_ns = sqlite3_column_int64(g.stmt, 3);
        out.lang_id = static_cast<semantic::LanguageId>(sqlite3_column_int(g.stmt, 4));
        out.index_stage = sqlite3_column_int(g.stmt, 5);
        out.has_parse_err = sqlite3_column_int(g.stmt, 6);
        return true;
    }
    return false;
}

bool SqliteSymbolLookupView::GetFileById(int64_t file_id, semantic::FileRecord& out) {
    if (!db_) return false;
    StmtGuard g;
    const char* sql = "SELECT file_id, rel_path, size_bytes, mtime_ns, lang_id, index_stage, has_parse_err "
                      "FROM files WHERE file_id = ? LIMIT 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(g.stmt, 1, file_id);
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        out.file_id = sqlite3_column_int64(g.stmt, 0);
        out.rel_path = ColumnText(g.stmt, 1);
        out.size_bytes = static_cast<uint64_t>(std::max<int64_t>(0, sqlite3_column_int64(g.stmt, 2)));
        out.mtime_ns = sqlite3_column_int64(g.stmt, 3);
        out.lang_id = static_cast<semantic::LanguageId>(sqlite3_column_int(g.stmt, 4));
        out.index_stage = sqlite3_column_int(g.stmt, 5);
        out.has_parse_err = sqlite3_column_int(g.stmt, 6);
        return true;
    }
    return false;
}

std::vector<semantic::SymbolRecord> SqliteSymbolLookupView::FindSymbolsByUsr(const std::string& usr_key) {
    std::vector<semantic::SymbolRecord> res;
    if (!db_) return res;
    StmtGuard g;
    const char* sql =
        "SELECT s.sym_id, s.usr_key, s.name, s.name_lower, s.kind, s.container_name, s.signature_hint, "
        "       s.file_id, s.start_line, s.start_col, s.end_line, s.end_col, s.is_definition, f.rel_path "
        "FROM symbols s JOIN files f ON s.file_id = f.file_id "
        "WHERE s.usr_key = ? "
        "ORDER BY f.rel_path ASC, s.start_line ASC, s.start_col ASC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return res;
    sqlite3_bind_text(g.stmt, 1, usr_key.data(), static_cast<int>(usr_key.size()), SQLITE_TRANSIENT);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        res.push_back(ReadSymbolRow(g.stmt, true));
    }
    return res;
}

std::vector<semantic::SymbolRecord> SqliteSymbolLookupView::FindSymbolsByName(const std::string& name) {
    std::vector<semantic::SymbolRecord> res;
    if (!db_) return res;
    StmtGuard g;
    const char* sql =
        "SELECT s.sym_id, s.usr_key, s.name, s.name_lower, s.kind, s.container_name, s.signature_hint, "
        "       s.file_id, s.start_line, s.start_col, s.end_line, s.end_col, s.is_definition, f.rel_path "
        "FROM symbols s JOIN files f ON s.file_id = f.file_id "
        "WHERE s.name = ? "
        "ORDER BY f.rel_path ASC, s.start_line ASC, s.start_col ASC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return res;
    sqlite3_bind_text(g.stmt, 1, name.data(), static_cast<int>(name.size()), SQLITE_TRANSIENT);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        res.push_back(ReadSymbolRow(g.stmt, true));
    }
    return res;
}

std::vector<semantic::SymbolRecord> SqliteSymbolLookupView::FindSymbolsByUsrPrefix(const std::string& usr_prefix) {
    std::vector<semantic::SymbolRecord> res;
    if (!db_) return res;
    StmtGuard g;
    std::string hi = usr_prefix + "\xF4\x8F\xBF\xBF";
    const char* sql =
        "SELECT s.sym_id, s.usr_key, s.name, s.name_lower, s.kind, s.container_name, s.signature_hint, "
        "       s.file_id, s.start_line, s.start_col, s.end_line, s.end_col, s.is_definition, f.rel_path "
        "FROM symbols s JOIN files f ON s.file_id = f.file_id "
        "WHERE s.usr_key >= ? AND s.usr_key < ? "
        "ORDER BY f.rel_path ASC, s.start_line ASC, s.start_col ASC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return res;
    sqlite3_bind_text(g.stmt, 1, usr_prefix.data(), static_cast<int>(usr_prefix.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, hi.data(), static_cast<int>(hi.size()), SQLITE_TRANSIENT);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        res.push_back(ReadSymbolRow(g.stmt, true));
    }
    return res;
}

std::vector<semantic::SymbolRecord> SqliteSymbolLookupView::FindSymbolsInFile(int64_t file_id) {
    std::vector<semantic::SymbolRecord> res;
    if (!db_) return res;
    StmtGuard g;
    const char* sql =
        "SELECT s.sym_id, s.usr_key, s.name, s.name_lower, s.kind, s.container_name, s.signature_hint, "
        "       s.file_id, s.start_line, s.start_col, s.end_line, s.end_col, s.is_definition, f.rel_path "
        "FROM symbols s JOIN files f ON s.file_id = f.file_id "
        "WHERE s.file_id = ? "
        "ORDER BY s.start_line ASC, s.start_col ASC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return res;
    sqlite3_bind_int64(g.stmt, 1, file_id);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        res.push_back(ReadSymbolRow(g.stmt, true));
    }
    return res;
}

std::vector<semantic::TypeRelationRecord> SqliteSymbolLookupView::FindRelationsBySub(
    const std::string& sub_usr_key) {
    std::vector<semantic::TypeRelationRecord> res;
    if (!db_) return res;
    StmtGuard g;
    const char* sql =
        "SELECT rel_id, sub_usr_key, super_usr_key, relation_kind, file_id "
        "FROM type_relations WHERE sub_usr_key = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return res;
    sqlite3_bind_text(g.stmt, 1, sub_usr_key.data(), static_cast<int>(sub_usr_key.size()), SQLITE_TRANSIENT);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        semantic::TypeRelationRecord r;
        r.rel_id = sqlite3_column_int64(g.stmt, 0);
        r.sub_usr_key = ColumnText(g.stmt, 1);
        r.super_usr_key = ColumnText(g.stmt, 2);
        r.relation_kind = static_cast<semantic::RelationKind>(sqlite3_column_int(g.stmt, 3));
        r.file_id = sqlite3_column_int64(g.stmt, 4);
        res.push_back(std::move(r));
    }
    return res;
}

std::vector<semantic::TypeRelationRecord> SqliteSymbolLookupView::FindRelationsBySuper(
    const std::string& super_usr_key,
    int relation_kind_filter) {
    std::vector<semantic::TypeRelationRecord> res;
    if (!db_) return res;
    StmtGuard g;
    const char* sql = (relation_kind_filter > 0)
                          ? "SELECT rel_id, sub_usr_key, super_usr_key, relation_kind, file_id "
                            "FROM type_relations WHERE super_usr_key = ? AND relation_kind = ?;"
                          : "SELECT rel_id, sub_usr_key, super_usr_key, relation_kind, file_id "
                            "FROM type_relations WHERE super_usr_key = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return res;
    sqlite3_bind_text(g.stmt, 1, super_usr_key.data(), static_cast<int>(super_usr_key.size()), SQLITE_TRANSIENT);
    if (relation_kind_filter > 0) {
        sqlite3_bind_int(g.stmt, 2, relation_kind_filter);
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        semantic::TypeRelationRecord r;
        r.rel_id = sqlite3_column_int64(g.stmt, 0);
        r.sub_usr_key = ColumnText(g.stmt, 1);
        r.super_usr_key = ColumnText(g.stmt, 2);
        r.relation_kind = static_cast<semantic::RelationKind>(sqlite3_column_int(g.stmt, 3));
        r.file_id = sqlite3_column_int64(g.stmt, 4);
        res.push_back(std::move(r));
    }
    return res;
}

std::vector<semantic::ReferenceRecord> SqliteSymbolLookupView::FindReferencesByTarget(
    const std::string& target_usr_key) {
    std::vector<semantic::ReferenceRecord> res;
    if (!db_) return res;
    StmtGuard g;
    const char* sql =
        "SELECT r.ref_id, r.target_usr_key, r.file_id, f.rel_path, r.line, r.start_col, r.end_col, "
        "       r.ref_kind, r.line_snippet "
        "FROM symbol_references r JOIN files f ON r.file_id = f.file_id "
        "WHERE r.target_usr_key = ? "
        "ORDER BY f.rel_path ASC, r.line ASC, r.start_col ASC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return res;
    sqlite3_bind_text(g.stmt, 1, target_usr_key.data(), static_cast<int>(target_usr_key.size()), SQLITE_TRANSIENT);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        semantic::ReferenceRecord r;
        r.ref_id = sqlite3_column_int64(g.stmt, 0);
        r.target_usr_key = ColumnText(g.stmt, 1);
        r.file_id = sqlite3_column_int64(g.stmt, 2);
        r.rel_path = ColumnText(g.stmt, 3);
        r.line = static_cast<uint32_t>(std::max(1, sqlite3_column_int(g.stmt, 4)));
        r.start_col = static_cast<uint32_t>(std::max(0, sqlite3_column_int(g.stmt, 5)));
        r.end_col = static_cast<uint32_t>(std::max(0, sqlite3_column_int(g.stmt, 6)));
        r.ref_kind = static_cast<semantic::RefKind>(sqlite3_column_int(g.stmt, 7));
        r.line_snippet = ColumnText(g.stmt, 8);
        res.push_back(std::move(r));
    }
    return res;
}

std::string SqliteSymbolLookupView::GetMetaValue(const std::string& key) {
    if (!db_) return "";
    StmtGuard g;
    const char* sql = "SELECT value FROM index_meta WHERE key = ? LIMIT 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return "";
    sqlite3_bind_text(g.stmt, 1, key.data(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        return ColumnText(g.stmt, 0);
    }
    return "";
}

std::vector<std::pair<std::string, std::string>> SqliteSymbolLookupView::FindMetaByPrefix(
    const std::string& prefix) {
    std::vector<std::pair<std::string, std::string>> res;
    if (!db_) return res;
    StmtGuard g;
    std::string hi = prefix + "\xF4\x8F\xBF\xBF";
    const char* sql = "SELECT key, value FROM index_meta WHERE key >= ? AND key < ? ORDER BY key ASC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return res;
    sqlite3_bind_text(g.stmt, 1, prefix.data(), static_cast<int>(prefix.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, hi.data(), static_cast<int>(hi.size()), SQLITE_TRANSIENT);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        res.emplace_back(ColumnText(g.stmt, 0), ColumnText(g.stmt, 1));
    }
    return res;
}

// ----------------------------------------------------------------------------
// SqliteIndexWriter
// ----------------------------------------------------------------------------
SqliteIndexWriter::SqliteIndexWriter(const std::string& db_path, std::shared_ptr<std::mutex> db_mutex)
    : db_path_(db_path), mutex_(std::move(db_mutex)) {
    if (mutex_) {
        lock_ = std::unique_lock<std::mutex>(*mutex_);
    }
}

SqliteIndexWriter::~SqliteIndexWriter() {
    Close();
}

void SqliteIndexWriter::Close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool SqliteIndexWriter::ExecSql(const char* sql) {
    if (!db_) return false;
    char* err = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

bool SqliteIndexWriter::DropAllTables() {
    return ExecSql(
        "PRAGMA foreign_keys = OFF;"
        "DROP TABLE IF EXISTS file_deps;"
        "DROP TABLE IF EXISTS symbol_references;"
        "DROP TABLE IF EXISTS type_relations;"
        "DROP TABLE IF EXISTS symbols;"
        "DROP TABLE IF EXISTS files;"
        "DROP TABLE IF EXISTS index_meta;"
        "PRAGMA foreign_keys = ON;");
}

bool SqliteIndexWriter::CreateSchemaTables() {
    const char* ddl =
        "CREATE TABLE IF NOT EXISTS index_meta ("
        "    key   TEXT PRIMARY KEY,"
        "    value TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS files ("
        "    file_id       INTEGER PRIMARY KEY AUTOINCREMENT,"
        "    rel_path      TEXT NOT NULL UNIQUE,"
        "    size_bytes    INTEGER NOT NULL,"
        "    mtime_ns      INTEGER NOT NULL,"
        "    lang_id       INTEGER NOT NULL,"
        "    index_stage   INTEGER NOT NULL DEFAULT 0,"
        "    has_parse_err INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS symbols ("
        "    sym_id         INTEGER PRIMARY KEY AUTOINCREMENT,"
        "    usr_key        TEXT NOT NULL,"
        "    name           TEXT NOT NULL,"
        "    name_lower     TEXT NOT NULL,"
        "    kind           INTEGER NOT NULL,"
        "    container_name TEXT NOT NULL DEFAULT '',"
        "    signature_hint TEXT NOT NULL DEFAULT '',"
        "    file_id        INTEGER NOT NULL REFERENCES files(file_id) ON DELETE CASCADE,"
        "    start_line     INTEGER NOT NULL,"
        "    start_col      INTEGER NOT NULL,"
        "    end_line       INTEGER NOT NULL,"
        "    end_col        INTEGER NOT NULL,"
        "    is_definition  INTEGER NOT NULL DEFAULT 1"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_symbols_usr       ON symbols(usr_key);"
        "CREATE INDEX IF NOT EXISTS idx_symbols_name      ON symbols(name);"
        "CREATE INDEX IF NOT EXISTS idx_symbols_namelower ON symbols(name_lower);"
        "CREATE INDEX IF NOT EXISTS idx_symbols_file      ON symbols(file_id);"
        "CREATE TABLE IF NOT EXISTS type_relations ("
        "    rel_id        INTEGER PRIMARY KEY AUTOINCREMENT,"
        "    sub_usr_key   TEXT NOT NULL,"
        "    super_usr_key TEXT NOT NULL,"
        "    relation_kind INTEGER NOT NULL,"
        "    file_id       INTEGER NOT NULL REFERENCES files(file_id) ON DELETE CASCADE"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_typerel_super ON type_relations(super_usr_key, relation_kind);"
        "CREATE INDEX IF NOT EXISTS idx_typerel_sub   ON type_relations(sub_usr_key);"
        "CREATE TABLE IF NOT EXISTS symbol_references ("
        "    ref_id         INTEGER PRIMARY KEY AUTOINCREMENT,"
        "    target_usr_key TEXT NOT NULL,"
        "    file_id        INTEGER NOT NULL REFERENCES files(file_id) ON DELETE CASCADE,"
        "    line           INTEGER NOT NULL,"
        "    start_col      INTEGER NOT NULL,"
        "    end_col        INTEGER NOT NULL,"
        "    ref_kind       INTEGER NOT NULL,"
        "    line_snippet   TEXT NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_refs_target ON symbol_references(target_usr_key);"
        "CREATE INDEX IF NOT EXISTS idx_refs_file   ON symbol_references(file_id);"
        "CREATE TABLE IF NOT EXISTS file_deps ("
        "    src_file_id       INTEGER NOT NULL REFERENCES files(file_id) ON DELETE CASCADE,"
        "    dep_rel_path_norm TEXT NOT NULL,"
        "    PRIMARY KEY (src_file_id, dep_rel_path_norm)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_filedeps_target ON file_deps(dep_rel_path_norm);";
    return ExecSql(ddl);
}

bool SqliteIndexWriter::OpenAndEnsureSchema(bool force_rebuild) {
    if (db_path_.empty()) return false;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(db_path_.c_str(), &db_, flags, nullptr) != SQLITE_OK) {
        Close();
        return false;
    }

    if (!ExecSql("PRAGMA journal_mode = WAL;"
                 "PRAGMA synchronous = NORMAL;"
                 "PRAGMA temp_store = MEMORY;"
                 "PRAGMA foreign_keys = ON;"
                 "PRAGMA busy_timeout = 5000;")) {
        Close();
        return false;
    }

    if (force_rebuild) {
        if (!DropAllTables() || !CreateSchemaTables() || !SetMeta("schema_version", kSchemaVersion)) {
            Close();
            return false;
        }
        return true;
    }

    // Check if schema exists and schema_version matches
    std::string ver;
    {
        StmtGuard g;
        if (sqlite3_prepare_v2(db_, "SELECT value FROM index_meta WHERE key = 'schema_version' LIMIT 1;",
                               -1, &g.stmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(g.stmt) == SQLITE_ROW) {
                ver = ColumnText(g.stmt, 0);
            }
        }
    }

    if (ver != kSchemaVersion) {
        if (!DropAllTables() || !CreateSchemaTables() || !SetMeta("schema_version", kSchemaVersion)) {
            Close();
            return false;
        }
    } else {
        if (!CreateSchemaTables()) {
            Close();
            return false;
        }
    }
    return true;
}

bool SqliteIndexWriter::BeginTransaction() {
    return ExecSql("BEGIN IMMEDIATE;");
}

bool SqliteIndexWriter::CommitTransaction() {
    return ExecSql("COMMIT;");
}

void SqliteIndexWriter::RollbackTransaction() {
    ExecSql("ROLLBACK;");
}

std::vector<semantic::FileRecord> SqliteIndexWriter::LoadAllFiles() {
    std::vector<semantic::FileRecord> out;
    if (!db_) return out;
    StmtGuard g;
    const char* sql = "SELECT file_id, rel_path, size_bytes, mtime_ns, lang_id, index_stage, has_parse_err FROM files;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        semantic::FileRecord fr;
        fr.file_id = sqlite3_column_int64(g.stmt, 0);
        fr.rel_path = ColumnText(g.stmt, 1);
        fr.size_bytes = static_cast<uint64_t>(std::max<int64_t>(0, sqlite3_column_int64(g.stmt, 2)));
        fr.mtime_ns = sqlite3_column_int64(g.stmt, 3);
        fr.lang_id = static_cast<semantic::LanguageId>(sqlite3_column_int(g.stmt, 4));
        fr.index_stage = sqlite3_column_int(g.stmt, 5);
        fr.has_parse_err = sqlite3_column_int(g.stmt, 6);
        out.push_back(std::move(fr));
    }
    return out;
}

bool SqliteIndexWriter::UpsertFile(
    const std::string& rel_path,
    uint64_t size_bytes,
    int64_t mtime_ns,
    semantic::LanguageId lang_id,
    int index_stage,
    int has_parse_err,
    int64_t& out_file_id) {
    if (!db_) return false;
    {
        StmtGuard g;
        const char* sql =
            "INSERT INTO files(rel_path, size_bytes, mtime_ns, lang_id, index_stage, has_parse_err) "
            "VALUES(?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(rel_path) DO UPDATE SET "
            "  size_bytes = excluded.size_bytes, "
            "  mtime_ns = excluded.mtime_ns, "
            "  lang_id = excluded.lang_id, "
            "  index_stage = excluded.index_stage, "
            "  has_parse_err = excluded.has_parse_err;";
        if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(g.stmt, 1, rel_path.data(), static_cast<int>(rel_path.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int64(g.stmt, 2, static_cast<int64_t>(size_bytes));
        sqlite3_bind_int64(g.stmt, 3, mtime_ns);
        sqlite3_bind_int(g.stmt, 4, static_cast<int>(lang_id));
        sqlite3_bind_int(g.stmt, 5, index_stage);
        sqlite3_bind_int(g.stmt, 6, has_parse_err);
        if (sqlite3_step(g.stmt) != SQLITE_DONE) return false;
    }
    {
        StmtGuard g;
        if (sqlite3_prepare_v2(db_, "SELECT file_id FROM files WHERE rel_path = ? LIMIT 1;", -1, &g.stmt, nullptr) !=
            SQLITE_OK) {
            return false;
        }
        sqlite3_bind_text(g.stmt, 1, rel_path.data(), static_cast<int>(rel_path.size()), SQLITE_TRANSIENT);
        if (sqlite3_step(g.stmt) != SQLITE_ROW) return false;
        out_file_id = sqlite3_column_int64(g.stmt, 0);
    }
    return true;
}

void SqliteIndexWriter::CleanupFileMetaKeys(int64_t file_id) {
    if (!db_) return;
    std::string tracker_key = "fmeta_keys::" + std::to_string(file_id);
    std::string tracked = GetMeta(tracker_key);
    if (!tracked.empty()) {
        StmtGuard del_stmt;
        if (sqlite3_prepare_v2(db_, "DELETE FROM index_meta WHERE key = ?;", -1, &del_stmt.stmt, nullptr) ==
            SQLITE_OK) {
            size_t pos = 0;
            while (pos < tracked.size()) {
                size_t nl = tracked.find('\n', pos);
                if (nl == std::string::npos) nl = tracked.size();
                if (nl > pos) {
                    std::string k = tracked.substr(pos, nl - pos);
                    sqlite3_reset(del_stmt.stmt);
                    sqlite3_bind_text(del_stmt.stmt, 1, k.data(), static_cast<int>(k.size()), SQLITE_TRANSIENT);
                    sqlite3_step(del_stmt.stmt);
                }
                pos = nl + 1;
            }
        }
        StmtGuard del_tracker;
        if (sqlite3_prepare_v2(db_, "DELETE FROM index_meta WHERE key = ?;", -1, &del_tracker.stmt, nullptr) ==
            SQLITE_OK) {
            sqlite3_bind_text(del_tracker.stmt, 1, tracker_key.data(),
                              static_cast<int>(tracker_key.size()), SQLITE_TRANSIENT);
            sqlite3_step(del_tracker.stmt);
        }
    }
}

bool SqliteIndexWriter::DeleteFileById(int64_t file_id) {
    if (!db_) return false;
    CleanupFileMetaKeys(file_id);
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "DELETE FROM files WHERE file_id = ?;", -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_int64(g.stmt, 1, file_id);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

bool SqliteIndexWriter::UpdateFileStage(int64_t file_id, int index_stage, int has_parse_err) {
    if (!db_) return false;
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "UPDATE files SET index_stage = ?, has_parse_err = ? WHERE file_id = ?;",
                           -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_int(g.stmt, 1, index_stage);
    sqlite3_bind_int(g.stmt, 2, has_parse_err);
    sqlite3_bind_int64(g.stmt, 3, file_id);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

bool SqliteIndexWriter::ReplaceFileStageAData(int64_t file_id, const semantic::FileIndexBatch& batch) {
    if (!db_) return false;

    CleanupFileMetaKeys(file_id);

    // Delete old Phase A + Phase B rows for this file
    const char* del_sqls[] = {
        "DELETE FROM symbols WHERE file_id = ?;",
        "DELETE FROM type_relations WHERE file_id = ?;",
        "DELETE FROM symbol_references WHERE file_id = ?;",
        "DELETE FROM file_deps WHERE src_file_id = ?;"
    };
    for (const char* dsql : del_sqls) {
        StmtGuard g;
        if (sqlite3_prepare_v2(db_, dsql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_int64(g.stmt, 1, file_id);
        if (sqlite3_step(g.stmt) != SQLITE_DONE) return false;
    }

    if (!batch.symbols.empty()) {
        StmtGuard g;
        const char* ins_sym =
            "INSERT INTO symbols(usr_key, name, name_lower, kind, container_name, signature_hint, "
            "                    file_id, start_line, start_col, end_line, end_col, is_definition) "
            "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, ins_sym, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
        for (const auto& s : batch.symbols) {
            sqlite3_reset(g.stmt);
            sqlite3_bind_text(g.stmt, 1, s.usr_key.data(), static_cast<int>(s.usr_key.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(g.stmt, 2, s.name.data(), static_cast<int>(s.name.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(g.stmt, 3, s.name_lower.data(), static_cast<int>(s.name_lower.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(g.stmt, 4, static_cast<int>(s.kind));
            sqlite3_bind_text(g.stmt, 5, s.container_name.data(), static_cast<int>(s.container_name.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(g.stmt, 6, s.signature_hint.data(), static_cast<int>(s.signature_hint.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int64(g.stmt, 7, file_id);
            sqlite3_bind_int(g.stmt, 8, static_cast<int>(s.start_line));
            sqlite3_bind_int(g.stmt, 9, static_cast<int>(s.start_col));
            sqlite3_bind_int(g.stmt, 10, static_cast<int>(s.end_line));
            sqlite3_bind_int(g.stmt, 11, static_cast<int>(s.end_col));
            sqlite3_bind_int(g.stmt, 12, s.is_definition);
            if (sqlite3_step(g.stmt) != SQLITE_DONE) return false;
        }
    }

    if (!batch.type_relations.empty()) {
        StmtGuard g;
        const char* ins_rel =
            "INSERT INTO type_relations(sub_usr_key, super_usr_key, relation_kind, file_id) VALUES(?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, ins_rel, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
        for (const auto& r : batch.type_relations) {
            sqlite3_reset(g.stmt);
            sqlite3_bind_text(g.stmt, 1, r.sub_usr_key.data(), static_cast<int>(r.sub_usr_key.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(g.stmt, 2, r.super_usr_key.data(), static_cast<int>(r.super_usr_key.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(g.stmt, 3, static_cast<int>(r.relation_kind));
            sqlite3_bind_int64(g.stmt, 4, file_id);
            if (sqlite3_step(g.stmt) != SQLITE_DONE) return false;
        }
    }

    if (!batch.file_deps.empty()) {
        StmtGuard g;
        const char* ins_dep =
            "INSERT OR IGNORE INTO file_deps(src_file_id, dep_rel_path_norm) VALUES(?, ?);";
        if (sqlite3_prepare_v2(db_, ins_dep, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
        for (const auto& dep : batch.file_deps) {
            if (dep.empty()) continue;
            sqlite3_reset(g.stmt);
            sqlite3_bind_int64(g.stmt, 1, file_id);
            sqlite3_bind_text(g.stmt, 2, dep.data(), static_cast<int>(dep.size()), SQLITE_TRANSIENT);
            if (sqlite3_step(g.stmt) != SQLITE_DONE) return false;
        }
    }

    if (!batch.meta_entries.empty()) {
        std::string tracked_keys;
        for (const auto& kv : batch.meta_entries) {
            if (!SetMeta(kv.first, kv.second)) return false;
            tracked_keys += kv.first;
            tracked_keys.push_back('\n');
        }
        if (!SetMeta("fmeta_keys::" + std::to_string(file_id), tracked_keys)) return false;
    }

    return UpdateFileStage(file_id, 1, batch.has_parse_error ? 1 : 0);
}

bool SqliteIndexWriter::ReplaceFileStageBData(
    int64_t file_id,
    const std::vector<semantic::ReferenceRecord>& refs,
    const std::vector<semantic::TypeRelationRecord>& stage_b_relations) {
    if (!db_) return false;
    {
        StmtGuard g;
        if (sqlite3_prepare_v2(db_, "DELETE FROM symbol_references WHERE file_id = ?;", -1, &g.stmt, nullptr) !=
            SQLITE_OK) {
            return false;
        }
        sqlite3_bind_int64(g.stmt, 1, file_id);
        if (sqlite3_step(g.stmt) != SQLITE_DONE) return false;
    }

    // Replace Phase B type relations (OVERRIDES_METHOD = 3 and resolved EXTENDS/IMPLEMENTS)
    if (!stage_b_relations.empty()) {
        {
            StmtGuard del_g;
            if (sqlite3_prepare_v2(
                    db_,
                    "DELETE FROM type_relations WHERE file_id = ? AND relation_kind IN (1, 2, 3);",
                    -1, &del_g.stmt, nullptr) != SQLITE_OK) {
                return false;
            }
            sqlite3_bind_int64(del_g.stmt, 1, file_id);
            if (sqlite3_step(del_g.stmt) != SQLITE_DONE) return false;
        }
        StmtGuard ins_g;
        const char* ins_rel =
            "INSERT INTO type_relations(sub_usr_key, super_usr_key, relation_kind, file_id) VALUES(?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, ins_rel, -1, &ins_g.stmt, nullptr) != SQLITE_OK) return false;
        for (const auto& r : stage_b_relations) {
            sqlite3_reset(ins_g.stmt);
            sqlite3_bind_text(ins_g.stmt, 1, r.sub_usr_key.data(), static_cast<int>(r.sub_usr_key.size()), SQLITE_TRANSIENT);
            sqlite3_bind_text(ins_g.stmt, 2, r.super_usr_key.data(), static_cast<int>(r.super_usr_key.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(ins_g.stmt, 3, static_cast<int>(r.relation_kind));
            sqlite3_bind_int64(ins_g.stmt, 4, file_id);
            if (sqlite3_step(ins_g.stmt) != SQLITE_DONE) return false;
        }
    }

    if (!refs.empty()) {
        StmtGuard g;
        const char* ins_ref =
            "INSERT INTO symbol_references(target_usr_key, file_id, line, start_col, end_col, ref_kind, line_snippet) "
            "VALUES(?, ?, ?, ?, ?, ?, ?);";
        if (sqlite3_prepare_v2(db_, ins_ref, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
        for (const auto& ref : refs) {
            sqlite3_reset(g.stmt);
            sqlite3_bind_text(g.stmt, 1, ref.target_usr_key.data(),
                              static_cast<int>(ref.target_usr_key.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int64(g.stmt, 2, file_id);
            sqlite3_bind_int(g.stmt, 3, static_cast<int>(ref.line));
            sqlite3_bind_int(g.stmt, 4, static_cast<int>(ref.start_col));
            sqlite3_bind_int(g.stmt, 5, static_cast<int>(ref.end_col));
            sqlite3_bind_int(g.stmt, 6, static_cast<int>(ref.ref_kind));
            sqlite3_bind_text(g.stmt, 7, ref.line_snippet.data(),
                              static_cast<int>(ref.line_snippet.size()), SQLITE_TRANSIENT);
            if (sqlite3_step(g.stmt) != SQLITE_DONE) return false;
        }
    }

    StmtGuard upd;
    if (sqlite3_prepare_v2(db_, "UPDATE files SET index_stage = 2 WHERE file_id = ?;", -1, &upd.stmt, nullptr) !=
        SQLITE_OK) {
        return false;
    }
    sqlite3_bind_int64(upd.stmt, 1, file_id);
    return sqlite3_step(upd.stmt) == SQLITE_DONE;
}

std::vector<std::string> SqliteIndexWriter::FindReverseDependents(const std::string& dep_rel_path_norm) {
    std::vector<std::string> res;
    if (!db_) return res;
    StmtGuard g;
    const char* sql =
        "SELECT DISTINCT f.rel_path "
        "FROM file_deps d JOIN files f ON d.src_file_id = f.file_id "
        "WHERE d.dep_rel_path_norm = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return res;
    sqlite3_bind_text(g.stmt, 1, dep_rel_path_norm.data(), static_cast<int>(dep_rel_path_norm.size()), SQLITE_TRANSIENT);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        res.push_back(ColumnText(g.stmt, 0));
    }
    return res;
}

bool SqliteIndexWriter::SetMeta(const std::string& key, const std::string& value) {
    if (!db_) return false;
    StmtGuard g;
    const char* sql = "INSERT INTO index_meta(key, value) VALUES(?, ?) "
                      "ON CONFLICT(key) DO UPDATE SET value = excluded.value;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, key.data(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

bool SqliteIndexWriter::DeleteMetaByPrefix(const std::string& prefix) {
    if (!db_) return false;
    StmtGuard g;
    std::string hi = prefix + "\xF4\x8F\xBF\xBF";
    const char* sql = "DELETE FROM index_meta WHERE key >= ? AND key < ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(g.stmt, 1, prefix.data(), static_cast<int>(prefix.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, hi.data(), static_cast<int>(hi.size()), SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

std::string SqliteIndexWriter::GetMeta(const std::string& key) {
    if (!db_) return "";
    StmtGuard g;
    const char* sql = "SELECT value FROM index_meta WHERE key = ? LIMIT 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return "";
    sqlite3_bind_text(g.stmt, 1, key.data(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        return ColumnText(g.stmt, 0);
    }
    return "";
}

uint64_t SqliteIndexWriter::CountDeclarationSymbols() {
    if (!db_) return 0;
    StmtGuard g;
    const char* sql = "SELECT COUNT(*) FROM symbols WHERE kind != 9 AND kind != 18;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return 0;
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        return static_cast<uint64_t>(std::max<int64_t>(0, sqlite3_column_int64(g.stmt, 0)));
    }
    return 0;
}

uint64_t SqliteIndexWriter::CountFiles() {
    if (!db_) return 0;
    StmtGuard g;
    const char* sql = "SELECT COUNT(*) FROM files;";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) return 0;
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        return static_cast<uint64_t>(std::max<int64_t>(0, sqlite3_column_int64(g.stmt, 0)));
    }
    return 0;
}

// ----------------------------------------------------------------------------
// SqliteIndexStore
// ----------------------------------------------------------------------------
bool SqliteIndexStore::BuildSafeDbPath(
    const std::string& files_dir,
    const std::string& project_id,
    std::string& out_db_path) {
    if (files_dir.empty() || !fs::IsSafeSingleSegment(project_id)) {
        return false;
    }
    out_db_path = files_dir + "/indexes/" + project_id + ".db";
    return true;
}

std::unique_ptr<SqliteIndexWriter> SqliteIndexStore::OpenWriter(
    const std::string& files_dir,
    const std::string& project_id,
    bool force_rebuild) {
    std::string db_path;
    if (!BuildSafeDbPath(files_dir, project_id, db_path)) {
        return nullptr;
    }
    if (!fs::MkdirRecursive(files_dir + "/indexes")) {
        return nullptr;
    }
    auto mu = GetMutexForDbPath(db_path);
    auto writer = std::make_unique<SqliteIndexWriter>(db_path, std::move(mu));
    if (!writer->OpenAndEnsureSchema(force_rebuild)) {
        return nullptr;
    }
    return writer;
}

std::unique_ptr<SqliteSymbolLookupView> SqliteIndexStore::OpenReadOnlyView(
    const std::string& files_dir,
    const std::string& project_id) {
    std::string db_path;
    if (!BuildSafeDbPath(files_dir, project_id, db_path)) {
        return nullptr;
    }
    auto view = std::make_unique<SqliteSymbolLookupView>(db_path);
    if (!view->IsOpen()) return nullptr;
    return view;
}

PersistedIndexStats SqliteIndexStore::ReadPersistedStats(
    const std::string& files_dir,
    const std::string& project_id) {
    PersistedIndexStats stats;
    std::string db_path;
    if (!BuildSafeDbPath(files_dir, project_id, db_path) || !fs::PathExists(db_path)) {
        return stats;
    }
    stats.exists = true;
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(db_path.c_str(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return stats;
    }
    sqlite3_exec(db, "PRAGMA busy_timeout = 5000; PRAGMA query_only = ON;", nullptr, nullptr, nullptr);

    {
        StmtGuard g;
        if (sqlite3_prepare_v2(db, "SELECT value FROM index_meta WHERE key = 'schema_version' LIMIT 1;",
                               -1, &g.stmt, nullptr) == SQLITE_OK) {
            if (sqlite3_step(g.stmt) == SQLITE_ROW && ColumnText(g.stmt, 0) == kSchemaVersion) {
                stats.schema_valid = true;
            }
        }
    }
    if (stats.schema_valid) {
        {
            StmtGuard g;
            if (sqlite3_prepare_v2(db, "SELECT value FROM index_meta WHERE key = 'index_complete' LIMIT 1;",
                                   -1, &g.stmt, nullptr) == SQLITE_OK) {
                if (sqlite3_step(g.stmt) == SQLITE_ROW && ColumnText(g.stmt, 0) == "1") {
                    stats.index_complete = true;
                }
            }
        }
        {
            StmtGuard g;
            if (sqlite3_prepare_v2(db, "SELECT COUNT(*), SUM(CASE WHEN index_stage >= 2 THEN 1 ELSE 0 END) FROM files;",
                                   -1, &g.stmt, nullptr) == SQLITE_OK) {
                if (sqlite3_step(g.stmt) == SQLITE_ROW) {
                    stats.total_files = static_cast<uint64_t>(std::max<int64_t>(0, sqlite3_column_int64(g.stmt, 0)));
                    stats.indexed_files = static_cast<uint64_t>(std::max<int64_t>(0, sqlite3_column_int64(g.stmt, 1)));
                }
            }
        }
        {
            StmtGuard g;
            if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM symbols WHERE kind != 9 AND kind != 18;",
                                   -1, &g.stmt, nullptr) == SQLITE_OK) {
                if (sqlite3_step(g.stmt) == SQLITE_ROW) {
                    stats.total_symbols = static_cast<uint64_t>(std::max<int64_t>(0, sqlite3_column_int64(g.stmt, 0)));
                }
            }
        }
    }

    sqlite3_close(db);
    return stats;
}

SymbolSearchResult SqliteIndexStore::SearchSymbols(
    const std::string& files_dir,
    const std::string& project_id,
    const std::string& query,
    bool case_sensitive,
    uint32_t max_results,
    bool index_ready,
    uint32_t index_percent) {
    SymbolSearchResult res;
    res.index_ready = index_ready;
    res.index_percent = index_percent;

    std::string db_path;
    if (!BuildSafeDbPath(files_dir, project_id, db_path)) {
        res.ok = false;
        res.error_message = "Invalid projectId or filesDir";
        return res;
    }
    if (query.empty()) {
        res.ok = true;
        return res;
    }
    if (!fs::PathExists(db_path)) {
        res.ok = true;
        return res;
    }

    sqlite3* db = nullptr;
    if (sqlite3_open_v2(db_path.c_str(), &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        res.ok = false;
        res.error_message = "Failed to open SQLite index for reading";
        return res;
    }
    sqlite3_exec(db, "PRAGMA busy_timeout = 5000; PRAGMA query_only = ON;", nullptr, nullptr, nullptr);

    const std::string query_lower = common::FoldAsciiLower(query);
    uint32_t limit = (max_results == 0) ? 200U : std::min<uint32_t>(max_results, 5000U);

    // 1. Count total matches
    {
        StmtGuard g;
        const char* cnt_sql = case_sensitive
            ? "SELECT COUNT(*) FROM symbols WHERE kind != 9 AND kind != 18 AND INSTR(name, ?) > 0;"
            : "SELECT COUNT(*) FROM symbols WHERE kind != 9 AND kind != 18 AND INSTR(name_lower, ?) > 0;";
        if (sqlite3_prepare_v2(db, cnt_sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
            const std::string& needle = case_sensitive ? query : query_lower;
            sqlite3_bind_text(g.stmt, 1, needle.data(), static_cast<int>(needle.size()), SQLITE_TRANSIENT);
            if (sqlite3_step(g.stmt) == SQLITE_ROW) {
                res.total_matches = static_cast<uint32_t>(std::max<int64_t>(0, sqlite3_column_int64(g.stmt, 0)));
            }
        }
    }

    // 2. Fetch ranked matches
    {
        StmtGuard g;
        const char* q_sql = case_sensitive
            ? "SELECT s.name, s.kind, s.container_name, s.signature_hint, f.rel_path, "
              "       s.start_line, s.start_col, s.end_col "
              "FROM symbols s JOIN files f ON s.file_id = f.file_id "
              "WHERE s.kind != 9 AND s.kind != 18 AND INSTR(s.name, ?1) > 0 "
              "ORDER BY CASE WHEN s.name = ?1 THEN 0 "
              "              WHEN INSTR(s.name, ?1) = 1 THEN 1 ELSE 2 END, "
              "         s.name_lower ASC, f.rel_path ASC, s.start_line ASC "
              "LIMIT ?2;"
            : "SELECT s.name, s.kind, s.container_name, s.signature_hint, f.rel_path, "
              "       s.start_line, s.start_col, s.end_col "
              "FROM symbols s JOIN files f ON s.file_id = f.file_id "
              "WHERE s.kind != 9 AND s.kind != 18 AND INSTR(s.name_lower, ?1) > 0 "
              "ORDER BY CASE WHEN s.name_lower = ?1 THEN 0 "
              "              WHEN INSTR(s.name_lower, ?1) = 1 THEN 1 ELSE 2 END, "
              "         s.name_lower ASC, f.rel_path ASC, s.start_line ASC "
              "LIMIT ?2;";
        if (sqlite3_prepare_v2(db, q_sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
            const std::string& needle = case_sensitive ? query : query_lower;
            sqlite3_bind_text(g.stmt, 1, needle.data(), static_cast<int>(needle.size()), SQLITE_TRANSIENT);
            sqlite3_bind_int(g.stmt, 2, static_cast<int>(limit));
            while (sqlite3_step(g.stmt) == SQLITE_ROW) {
                SymbolSearchItem item;
                item.name = ColumnText(g.stmt, 0);
                item.kind = static_cast<semantic::SymbolKind>(sqlite3_column_int(g.stmt, 1));
                item.container_name = ColumnText(g.stmt, 2);
                item.signature_hint = ColumnText(g.stmt, 3);
                item.rel_path = ColumnText(g.stmt, 4);
                item.line = static_cast<uint32_t>(std::max(1, sqlite3_column_int(g.stmt, 5)));
                item.start_col = static_cast<uint32_t>(std::max(0, sqlite3_column_int(g.stmt, 6)));
                item.end_col = static_cast<uint32_t>(std::max(0, sqlite3_column_int(g.stmt, 7)));
                res.items.push_back(std::move(item));
            }
        }
    }

    sqlite3_close(db);
    res.ok = true;
    return res;
}

} // namespace codereader::index
