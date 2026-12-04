#include "db.h"
#include <windows.h>
#include <algorithm>
#include <fstream>
#include <iterator>

namespace os1e {

Database::~Database() {
    Close();
}

bool Database::Open(const std::string& db_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) return true;
    if (sqlite3_open(db_path.c_str(), &db_) != SQLITE_OK) {
        error_ = db_ ? sqlite3_errmsg(db_) : "out of memory";
        sqlite3_close(db_); // a handle is allocated even when opening fails
        db_ = nullptr;
        return false;
    }
    sqlite3_busy_timeout(db_, 3000);
    sqlite3_exec(db_, "PRAGMA journal_mode = WAL; PRAGMA foreign_keys = ON; PRAGMA secure_delete = ON;", nullptr, nullptr, nullptr);

    // The database is not tracked by git, so create it from the schema (idempotent).
    const size_t slash = db_path.find_last_of("/\\");
    std::ifstream file((slash == std::string::npos ? "" : db_path.substr(0, slash + 1)) + "schema.sql",
                       std::ios::binary);
    std::string schema((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (schema.empty()) { // missing file: use the copy built into the app
        const HRSRC found = FindResourceW(nullptr, L"SCHEMA_SQL", MAKEINTRESOURCEW(10) /* RCDATA */);
        const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
        if (loaded) schema.assign(static_cast<const char*>(LockResource(loaded)), SizeofResource(nullptr, found));
    }
    if (schema.compare(0, 3, "\xEF\xBB\xBF") == 0) schema.erase(0, 3);
    bool ok = true;
    if (!schema.empty() && sqlite3_exec(db_, schema.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK) {
        Failed("schema");
        ok = false;
    }
    // Index rows written before the FTS tables existed; skipped once they match.
    for (const std::string table : { "episodes", "facts" }) {
        std::vector<std::vector<std::string>> rows;
        if (Step("SELECT (SELECT count(*) FROM " + table + ") <> (SELECT count(*) FROM " + table + "_fts_docsize);",
                {}, &rows) && !rows.empty() && rows[0][0] == "1") {
            ok = Step("INSERT INTO " + table + "_fts(" + table + "_fts) VALUES ('rebuild');", {}, nullptr) && ok;
        }
    }
    return ok;
}

void Database::StartSession() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || !session_id_.empty()) return;
    // Remove stale zero-turn sessions from previous runs and close any unclosed sessions that have turns.
    Step("DELETE FROM sessions WHERE summary IS NULL AND NOT EXISTS "
         "(SELECT 1 FROM episodes e WHERE e.session_id = sessions.session_id);", {}, nullptr);
    Step("UPDATE sessions SET ended_at = COALESCE((SELECT max(created_at) FROM episodes e "
         "WHERE e.session_id = sessions.session_id), started_at) WHERE ended_at IS NULL;", {}, nullptr);
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT INTO sessions (session_id) VALUES (lower(hex(randomblob(16)))) "
                                "RETURNING session_id;", -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            session_id_ = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
            sqlite3_step(stmt);
        }
        sqlite3_finalize(stmt);
    }
}

void Database::EndSession() {
    const std::string id = SessionId();
    if (id.empty()) return;
    // Drop empty zero-turn sessions; otherwise stamp the end time.
    Run("DELETE FROM sessions WHERE session_id = ? AND summary IS NULL AND NOT EXISTS "
        "(SELECT 1 FROM episodes e WHERE e.session_id = sessions.session_id);", { id });
    Run("UPDATE sessions SET ended_at = strftime('%Y-%m-%dT%H:%M:%fZ', 'now') WHERE session_id = ?;", { id });
    std::lock_guard<std::mutex> lock(mutex_);
    session_id_.clear();
}

std::string Database::SessionId() {
    std::lock_guard<std::mutex> lock(mutex_);
    return session_id_;
}

void Database::Close() {
    EndSession();
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

void Database::Failed(const char* what) {
    error_ = std::string(what) + ": " + (db_ ? sqlite3_errmsg(db_) : "database is not open");
    OutputDebugStringA(("OS1E database error, " + error_ + "\n").c_str());
}

std::string Database::LastError() {
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

bool Database::Step(const std::string& sql, const std::vector<std::string>& params,
                    std::vector<std::vector<std::string>>* rows) {
    sqlite3_stmt* stmt = nullptr;
    if (!db_ || sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        Failed("prepare");
        return false;
    }
    for (size_t i = 0; i < params.size(); ++i) {
        sqlite3_bind_text(stmt, static_cast<int>(i) + 1, params[i].c_str(), -1, SQLITE_TRANSIENT);
    }
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (!rows) continue;
        std::vector<std::string> row;
        for (int c = 0; c < sqlite3_column_count(stmt); ++c) {
            const unsigned char* t = sqlite3_column_text(stmt, c);
            row.emplace_back(t ? reinterpret_cast<const char*>(t) : "");
        }
        rows->push_back(std::move(row));
    }
    if (rc != SQLITE_DONE) Failed("step");
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::vector<std::vector<std::string>> Database::Query(const std::string& sql, const std::vector<std::string>& params) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::vector<std::string>> rows;
    // A failed statement yields nothing: partial rows must not look like success.
    if (!Step(sql, params, &rows)) rows.clear();
    return rows;
}

bool Database::Run(const std::string& sql, const std::vector<std::string>& params) {
    std::lock_guard<std::mutex> lock(mutex_);
    return Step(sql, params, nullptr);
}

std::string Database::Json(const std::string& sql, const std::vector<std::string>& params) {
    const auto rows = Query(sql, params);
    return rows.empty() || rows[0].empty() ? "" : rows[0][0];
}

bool Database::Compact() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    return sqlite3_exec(db_, "INSERT INTO episodes_fts(episodes_fts) VALUES('optimize');"
                             "INSERT INTO facts_fts(facts_fts) VALUES('optimize');"
                             "PRAGMA wal_checkpoint(TRUNCATE); VACUUM; PRAGMA wal_checkpoint(TRUNCATE);",
        nullptr, nullptr, nullptr) == SQLITE_OK;
}

int Database::DeleteOlderThan(const std::string& filter_table, int days) {
    if (days < 0) return 0;
    const std::string age = "datetime('now', '-" + std::to_string(days) + " days')";
    int removed = 0;
    auto purge = [&](const char* table, const char* column) {
        removed += static_cast<int>(Query(std::string("DELETE FROM ") + table + " WHERE datetime(" + column + ") < " +
            age + " RETURNING 1;").size());
    };
    const bool all = filter_table == "all";
    if (all || filter_table == "episodes") purge("episodes", "created_at");
    if (all || filter_table == "tool_logs") purge("tool_logs", "created_at");
    if (filter_table == "facts") purge("facts", "updated_at");
    if (filter_table == "tasks_reminders") purge("tasks_reminders", "created_at");
    if (filter_table == "sessions") purge("sessions", "started_at");
    if (removed) {
        ++purges_;
        Compact();
    }
    return removed;
}

// "all" covers only raw episodes and tool logs: summaries and facts are preserved.
void Database::Prune(int days) {
    if (days > 0) DeleteOlderThan("all", days);
}

std::string Database::GetSetting(const std::string& key, const std::string& default_val) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return default_val;
    const char* sql = "SELECT setting_value FROM settings WHERE setting_key = ?;";
    sqlite3_stmt* stmt = nullptr;
    std::string result = default_val;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* txt = sqlite3_column_text(stmt, 0);
            if (txt) result = reinterpret_cast<const char*>(txt);
        }
        sqlite3_finalize(stmt);
    }
    return result;
}

bool Database::SetSetting(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    const char* sql = "INSERT INTO settings (setting_key, setting_value, updated_at) "
                      "VALUES (?, ?, strftime('%Y-%m-%dT%H:%M:%fZ', 'now')) "
                      "ON CONFLICT(setting_key) DO UPDATE SET "
                      "setting_value = excluded.setting_value, updated_at = excluded.updated_at;";
    sqlite3_stmt* stmt = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    }
    return ok;
}

int Database::GetSettingInt(const std::string& key, int default_val) {
    std::string v = GetSetting(key, "");
    if (v.empty()) return default_val;
    try { return std::stoi(v); } catch (...) { return default_val; }
}

float Database::GetSettingFloat(const std::string& key, float default_val) {
    std::string v = GetSetting(key, "");
    if (v.empty()) return default_val;
    try { return std::stof(v); } catch (...) { return default_val; }
}

std::string Database::MapVoiceToName(const std::string& voice_id) {
    if (voice_id == "af_heart") return "Heart";
    if (voice_id == "af_sky") return "Sky";
    if (voice_id == "bf_emma") return "Emma";
    if (voice_id == "am_michael") return "Michael";
    if (voice_id == "bm_george") return "George";
    return "Sky";
}

std::string Database::GetActiveAssistantName() {
    std::string custom = GetSetting("identity.custom_name", "");
    if (!custom.empty()) return custom;
    const std::string fact = Json("SELECT fact_value FROM facts WHERE fact_key = ?;", { "assistant_name" });
    if (!fact.empty()) return fact;
    std::string voice = GetSetting("tts.voice_id", "af_sky");
    return MapVoiceToName(voice);
}

std::vector<MemoryRow> Database::SearchMemory(const std::string& filter_table, const std::string& query, int limit) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<MemoryRow> rows;
    if (!db_) return rows;

    const std::string like_q = LikeContains(query); // % and _ match literally
    auto run_query = [&](const char* sql, const std::string& tbl) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
            if (!query.empty()) {
                sqlite3_bind_text(stmt, 1, like_q.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(stmt, 2, like_q.c_str(), -1, SQLITE_TRANSIENT);
            }
            while (sqlite3_step(stmt) == SQLITE_ROW && static_cast<int>(rows.size()) < limit) {
                MemoryRow r;
                r.table_name = tbl;
                auto col = [&](int idx) -> std::string {
                    const unsigned char* t = sqlite3_column_text(stmt, idx);
                    return t ? reinterpret_cast<const char*>(t) : "";
                };
                r.id = col(0);
                r.timestamp = col(1);
                r.key_or_role = col(2);
                r.content = col(3);
                r.extra = col(4);
                rows.push_back(std::move(r));
            }
            sqlite3_finalize(stmt);
        }
    };

    if (filter_table == "all" || filter_table == "sessions") {
        const std::string base = "SELECT session_id, started_at, 'session', "
            "COALESCE(summary, CASE WHEN ended_at IS NULL THEN 'Active session' "
            "ELSE 'Ended ' || substr(ended_at, 1, 10) || ' ' || substr(ended_at, 12, 5) END), '' FROM sessions ";
        const std::string sql = base + (query.empty() ? "" : "WHERE started_at LIKE ? ESCAPE '\\' OR COALESCE(summary,'') LIKE ? ESCAPE '\\' ")
            + "ORDER BY started_at DESC LIMIT 100;";
        run_query(sql.c_str(), "sessions");
    }
    if (filter_table == "all" || filter_table == "episodes") {
        const char* sql = query.empty()
            ? "SELECT CAST(id AS TEXT), created_at, role, transcript, COALESCE(vision_summary, '') FROM episodes ORDER BY id DESC LIMIT 100;"
            : "SELECT CAST(id AS TEXT), created_at, role, transcript, COALESCE(vision_summary, '') FROM episodes WHERE transcript LIKE ? ESCAPE '\\' OR COALESCE(vision_summary,'') LIKE ? ESCAPE '\\' ORDER BY id DESC LIMIT 100;";
        run_query(sql, "episodes");
    }
    if (filter_table == "all" || filter_table == "facts") {
        const char* sql = query.empty()
            ? "SELECT CAST(id AS TEXT), updated_at, fact_key, fact_value, '' FROM facts ORDER BY id DESC LIMIT 100;"
            : "SELECT CAST(id AS TEXT), updated_at, fact_key, fact_value, '' FROM facts WHERE fact_key LIKE ? ESCAPE '\\' OR fact_value LIKE ? ESCAPE '\\' ORDER BY id DESC LIMIT 100;";
        run_query(sql, "facts");
    }
    if (filter_table == "all" || filter_table == "tasks_reminders") {
        const char* sql = query.empty()
            ? "SELECT CAST(id AS TEXT), created_at, status, content, COALESCE(due_at, '') FROM tasks_reminders ORDER BY id DESC LIMIT 100;"
            : "SELECT CAST(id AS TEXT), created_at, status, content, COALESCE(due_at, '') FROM tasks_reminders WHERE content LIKE ? ESCAPE '\\' OR status LIKE ? ESCAPE '\\' ORDER BY id DESC LIMIT 100;";
        run_query(sql, "tasks_reminders");
    }
    if (filter_table == "all" || filter_table == "tool_logs") {
        const char* sql = query.empty()
            ? "SELECT CAST(id AS TEXT), created_at, tool_name, COALESCE(input_json, ''), status FROM tool_logs ORDER BY id DESC LIMIT 100;"
            : "SELECT CAST(id AS TEXT), created_at, tool_name, COALESCE(input_json, ''), status FROM tool_logs WHERE tool_name LIKE ? ESCAPE '\\' OR COALESCE(input_json,'') LIKE ? ESCAPE '\\' ORDER BY id DESC LIMIT 100;";
        run_query(sql, "tool_logs");
    }
    return rows;
}

bool Database::DeleteMemoryRow(const std::string& table_name, const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    std::string sql;
    if (table_name == "episodes") sql = "DELETE FROM episodes WHERE id = ?;";
    else if (table_name == "facts") sql = "DELETE FROM facts WHERE id = ?;";
    else if (table_name == "tasks_reminders") sql = "DELETE FROM tasks_reminders WHERE id = ?;";
    else if (table_name == "tool_logs") sql = "DELETE FROM tool_logs WHERE id = ?;";
    else if (table_name == "sessions") sql = "DELETE FROM sessions WHERE session_id = ?;";
    else return false;

    sqlite3_stmt* stmt = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(stmt) == SQLITE_DONE);
        sqlite3_finalize(stmt);
    }
    if (ok) ++purges_;
    return ok;
}

bool Database::ClearMemory(bool episodes_sessions, bool facts, bool tasks, bool tool_logs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ++purges_;
    std::string sql = "BEGIN;";
    if (episodes_sessions) sql += "DELETE FROM episodes; DELETE FROM sessions;";
    if (facts) sql += "DELETE FROM facts;";
    if (tasks) sql += "DELETE FROM tasks_reminders;";
    if (tool_logs) sql += "DELETE FROM tool_logs;";
    sql += "COMMIT;";
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK) return true;
    Failed("clear");
    sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
    return false;
}

std::string Database::Snapshot(const std::string& root, const std::string& quotes) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char stamp[32]{};
    sprintf_s(stamp, "%04u%02u%02u_%02u%02u%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    CreateDirectoryA(root.c_str(), nullptr);
    std::string folder = root + "/" + stamp;
    for (int i = 2; !CreateDirectoryA(folder.c_str(), nullptr); ++i) {
        if (GetLastError() != ERROR_ALREADY_EXISTS || i > 50) return "";
        folder = root + "/" + stamp + "_" + std::to_string(i);
    }
    // VACUUM INTO includes what is still only in the WAL.
    if (!Run("VACUUM INTO ?1;", { folder + "/assistant.db" })) return "";
    if (GetFileAttributesA(quotes.c_str()) != INVALID_FILE_ATTRIBUTES &&
        !CopyFileA(quotes.c_str(), (folder + "/quotes.md").c_str(), TRUE)) {
        return "";
    }
    return folder;
}

bool Database::Vacuum() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    return sqlite3_exec(db_, "VACUUM;", nullptr, nullptr, nullptr) == SQLITE_OK;
}

} // namespace os1e
