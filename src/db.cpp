#include "log.h"
#include "db.h"
#include "zip.h"
#include <cstring>
#include <windows.h>
#include <algorithm>
#include <sstream>
#include <cctype>
#include <fstream>
#include <iterator>

namespace os1e {

Database::~Database() {
    Close();
}

bool Database::Open(const std::string& db_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) return open_ok_; // a failed setup stays failed
    if (sqlite3_open(db_path.c_str(), &db_) != SQLITE_OK) {
        error_ = db_ ? sqlite3_errmsg(db_) : "out of memory";
        sqlite3_close(db_); // a handle is allocated even when opening fails
        db_ = nullptr;
        return false;
    }
    sqlite3_busy_timeout(db_, 3000);
    bool ok = true;
    if (sqlite3_exec(db_, "PRAGMA journal_mode = WAL; PRAGMA foreign_keys = ON; PRAGMA secure_delete = ON;",
            nullptr, nullptr, nullptr) != SQLITE_OK) {
        Failed("setup");
        ok = false;
    }

    path_ = db_path;
    settings_cache_.clear();
    settings_loaded_ = false;
    open_ok_ = ApplySchema() && ok;
    return open_ok_;
}

bool Database::ApplySchema() {
    const std::string& db_path = path_;
    bool ok = true;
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
    if (!schema.empty() && sqlite3_exec(db_, schema.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK) {
        Failed("schema");
        ok = false;
    }
    // Index rows written before the FTS tables existed; skipped once they match.
    static const char* indexes[][2] = { { "episodes_fts", "episodes" }, { "facts_fts", "facts" },
        { "tasks_reminders_fts", "tasks_reminders" }, { "vision_fts", "episodes" } };
    for (const auto& index : indexes) {
        const std::string fts = index[0], table = index[1];
        std::vector<std::vector<std::string>> rows;
        if (Step("SELECT (SELECT count(*) FROM " + table + ") <> (SELECT count(*) FROM " + fts + "_docsize);",
                {}, &rows) && !rows.empty() && rows[0][0] == "1") {
            ok = Step("INSERT INTO " + fts + "(" + fts + ") VALUES ('rebuild');", {}, nullptr) && ok;
        }
    }
    // Without a schema only an existing or an in-memory scratch database is usable.
    std::vector<std::vector<std::string>> tables;
    if (schema.empty() && db_path != ":memory:" &&
        (!Step("SELECT 1 FROM sqlite_master WHERE name = 'settings';", {}, &tables) || tables.empty())) {
        error_ = "schema.sql is missing, so the database could not be created";
        Debug("ERR", "database " + error_);
        return false;
    }
    if (!schema.empty()) { // a scratch database (":memory:" in tools and tests) may have no tables
        ok = Step("INSERT INTO sessions_fts(session_id, summary) SELECT session_id, summary FROM sessions "
                  "WHERE summary <> '' AND session_id NOT IN (SELECT session_id FROM sessions_fts);", {}, nullptr) && ok;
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
    Debug("ERR", "database " + error_);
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
                             "INSERT INTO tasks_reminders_fts(tasks_reminders_fts) VALUES('optimize');"
                             "INSERT INTO vision_fts(vision_fts) VALUES('optimize');"
                             "INSERT INTO sessions_fts(sessions_fts) VALUES('optimize');"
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
    if (filter_table == "sessions") {
        std::lock_guard<std::mutex> lock(mutex_);
        KeepSession();
    }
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
    if (!settings_loaded_) {
        settings_cache_.clear();
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "SELECT setting_key, setting_value FROM settings;", -1, &stmt, nullptr) == SQLITE_OK) {
            int rc;
            while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
                const unsigned char* k = sqlite3_column_text(stmt, 0);
                const unsigned char* v = sqlite3_column_text(stmt, 1);
                if (k) settings_cache_[reinterpret_cast<const char*>(k)] = v ? reinterpret_cast<const char*>(v) : "";
            }
            sqlite3_finalize(stmt);
            settings_loaded_ = rc == SQLITE_DONE; // a locked or failed read is tried again
        }
    }
    auto it = settings_cache_.find(key);
    return it != settings_cache_.end() ? it->second : default_val;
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
    if (ok && settings_loaded_) settings_cache_[key] = value;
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

std::string Database::FtsQuery(const std::string& query) {
    // Symbols the index drops: "C++" or "50%" would otherwise match every "c" or "50".
    if (query.find_first_of("+#%") != std::string::npos) return "";
    std::istringstream in(query);
    std::string match;
    for (std::string term; in >> term;) {
        bool word = false; // a letter, digit or non-ASCII byte
        for (unsigned char ch : term) word = word || ch >= 0x80 || std::isalnum(ch);
        if (!word) continue;
        match += match.empty() ? "\"" : " \"";
        for (char ch : term) {
            if (ch == '"') match += '"';
            match += ch;
        }
        match += "\"*";
    }
    return match;
}

std::vector<MemoryRow> Database::SearchMemory(const std::string& filter_table, const std::string& query, int limit) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<MemoryRow> rows;
    if (!db_) return rows;

    const std::string match = FtsQuery(query), like = LikeContains(query); // % and _ match literally
    // Runs `sql` with ?1 = value (when it has a parameter); returns the number of rows it produced.
    auto run = [&](const std::string& sql, const std::string& value, const char* table) {
        sqlite3_stmt* stmt = nullptr;
        int found = 0;
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return found;
        if (sqlite3_bind_parameter_count(stmt)) sqlite3_bind_text(stmt, 1, value.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            ++found;
            if (static_cast<int>(rows.size()) >= limit) break;
            auto col = [&](int idx) -> std::string {
                const unsigned char* t = sqlite3_column_text(stmt, idx);
                return t ? reinterpret_cast<const char*>(t) : "";
            };
            rows.push_back({});
            MemoryRow& r = rows.back();
            r.table_name = table;
            r.id = col(0);
            r.timestamp = col(1);
            r.key_or_role = col(2);
            r.content = col(3);
            r.extra = col(4);
        }
        sqlite3_finalize(stmt);
        return found;
    };

    // `ranked` yields (id, rank) for the words; `where` is the substring search used when the
    // index finds nothing (mid-word fragments, punctuation).
    struct Source { const char *table, *select, *key, *ranked, *where, *recent; };
    static const Source sources[] = {
        { "sessions",
          "SELECT t.session_id, t.started_at, 'session', COALESCE(t.summary, CASE WHEN t.ended_at IS NULL THEN "
          "'Active session' ELSE 'Ended ' || substr(t.ended_at, 1, 10) || ' ' || substr(t.ended_at, 12, 5) END), '' "
          "FROM sessions t", "t.session_id",
          "SELECT session_id AS id, rank AS score FROM sessions_fts WHERE sessions_fts MATCH ?1",
          "t.started_at LIKE ?1 ESCAPE '\\' OR COALESCE(t.summary,'') LIKE ?1 ESCAPE '\\'", "t.started_at DESC" },
        { "episodes",
          "SELECT CAST(t.id AS TEXT), t.created_at, t.role, t.transcript, COALESCE(t.vision_summary, '') FROM episodes t",
          "t.id",
          "SELECT rowid AS id, rank AS score FROM episodes_fts WHERE episodes_fts MATCH ?1 "
          "UNION ALL SELECT rowid, rank FROM vision_fts WHERE vision_fts MATCH ?1",
          "t.transcript LIKE ?1 ESCAPE '\\' OR COALESCE(t.vision_summary,'') LIKE ?1 ESCAPE '\\'", "t.id DESC" },
        { "facts", "SELECT CAST(t.id AS TEXT), t.updated_at, t.fact_key || ' [' || COALESCE((SELECT category || ', ' || "
          "state FROM fact_meta WHERE fact_id = t.id), 'fact, active') || ']', t.fact_value, '' FROM facts t", "t.id",
          "SELECT rowid AS id, rank AS score FROM facts_fts WHERE facts_fts MATCH ?1",
          "t.fact_key LIKE ?1 ESCAPE '\\' OR t.fact_value LIKE ?1 ESCAPE '\\'", "t.id DESC" },
        { "tasks_reminders",
          "SELECT CAST(t.id AS TEXT), t.created_at, t.status, t.content, COALESCE(t.due_at, '') FROM tasks_reminders t",
          "t.id", "SELECT rowid AS id, rank AS score FROM tasks_reminders_fts WHERE tasks_reminders_fts MATCH ?1",
          "t.content LIKE ?1 ESCAPE '\\' OR t.status LIKE ?1 ESCAPE '\\'", "t.id DESC" },
        { "fact_history", // replaced values, shown with the facts
          "SELECT CAST(t.id AS TEXT), t.saved_at, t.fact_key || ' [' || t.category || ', ' || t.state || ']', t.fact_value, "
          "'' FROM fact_history t", "t.id", nullptr,
          "t.fact_key LIKE ?1 ESCAPE '\\' OR t.fact_value LIKE ?1 ESCAPE '\\'", "t.id DESC" },
        { "tool_logs",
          "SELECT CAST(t.id AS TEXT), t.created_at, t.tool_name, COALESCE(t.input_json, ''), t.status FROM tool_logs t",
          "t.id", nullptr, // diagnostics, not memory: substring search only
          "t.tool_name LIKE ?1 ESCAPE '\\' OR COALESCE(t.input_json,'') LIKE ?1 ESCAPE '\\'", "t.id DESC" },
    };
    for (const Source& source : sources) {
        if (filter_table != "all" && filter_table != source.table &&
            !(filter_table == "facts" && std::string(source.table) == "fact_history")) continue;
        const std::string select = source.select, recent = source.recent;
        if (query.empty()) {
            run(select + " ORDER BY " + recent + " LIMIT 100;", "", source.table);
            continue;
        }
        // Best match first (bm25: lower is better), newest first among equals.
        if (source.ranked && !match.empty() &&
            run(select + " JOIN (SELECT id, min(score) AS score FROM (" + source.ranked + ") GROUP BY id) m ON m.id = " +
                    source.key + " ORDER BY m.score, " + recent + " LIMIT 100;", match, source.table)) continue;
        run(select + " WHERE " + source.where + " ORDER BY " + recent + " LIMIT 100;", like, source.table);
    }
    return rows;
}

void Database::KeepSession() {
    if (db_ && !session_id_.empty()) {
        Step("INSERT OR IGNORE INTO sessions (session_id) VALUES (?1);", { session_id_ }, nullptr);
    }
}

bool Database::DeleteMemoryRow(const std::string& table_name, const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    std::string sql;
    if (table_name == "episodes") sql = "DELETE FROM episodes WHERE id = ?;";
    else if (table_name == "facts") sql = "DELETE FROM facts WHERE id = ?;";
    else if (table_name == "fact_history") sql = "DELETE FROM fact_history WHERE id = ?;";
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
    if (table_name == "sessions") KeepSession();
    if (ok) ++purges_;
    return ok;
}

bool Database::SaveFact(const std::string& key, const std::string& value, double confidence, long long source_episode,
                        bool learned) {
    // Several statements that depend on each other: one save at a time.
    std::lock_guard<std::mutex> saving(fact_mutex_);
    const std::string sure = std::to_string(confidence), episode = std::to_string(source_episode);
    // "Favorite color" and favorite_color are the same fact.
    const auto old = Query("SELECT f.id, f.fact_key, lower(trim(f.fact_value)) = lower(trim(?2)), "
        "COALESCE(m.state,'active'), f.confidence >= 1.0 FROM facts f LEFT JOIN fact_meta m ON m.fact_id = f.id "
        "WHERE replace(lower(f.fact_key),' ','_') = replace(lower(?1),' ','_') LIMIT 1;", { key, value });
    const bool same = !old.empty() && old[0][2] == "1";
    if (same) { // a repeat confirms it
        const std::string state = !learned ? "active" : old[0][3] == "candidate" ? "validated" : old[0][3];
        return Run("UPDATE facts SET confidence = max(confidence, ?2), "
                   "updated_at = strftime('%Y-%m-%dT%H:%M:%fZ','now') WHERE id = ?1;", { old[0][0], sure }) &&
               SetFactMeta(old[0][0], "", state);
    }
    if (!old.empty() && learned && old[0][4] == "1") {
        return Run("INSERT INTO fact_history (fact_key, fact_value, state) SELECT ?1, ?2, 'candidate' WHERE NOT EXISTS "
                   "(SELECT 1 FROM fact_history WHERE fact_key = ?1 AND fact_value = ?2);", { old[0][1], value });
    }
    const std::string name = old.empty() ? key : old[0][1];
    if (!Run("INSERT INTO facts (fact_key, fact_value, confidence, source_episode_id) "
             "VALUES (?1, ?2, ?3, NULLIF(?4, '0')) ON CONFLICT(fact_key) DO UPDATE SET fact_value = excluded.fact_value, "
             "confidence = excluded.confidence, source_episode_id = excluded.source_episode_id, "
             "updated_at = strftime('%Y-%m-%dT%H:%M:%fZ','now');", { name, value, sure, episode })) {
        return false;
    }
    std::string category = ClassifyFact(name, value);
    if (!old.empty() && category == "fact") category = "correction";
    return SetFactMeta(Json("SELECT id FROM facts WHERE fact_key = ?;", { name }), category,
        learned ? "candidate" : "active");
}

bool Database::SetFactMeta(const std::string& id, const std::string& category, const std::string& state) {
    return Run("INSERT INTO fact_meta (fact_id, category, state) SELECT id, COALESCE(NULLIF(?2,''),'fact'), "
        "COALESCE(NULLIF(?3,''),'active') FROM facts WHERE id = ?1 ON CONFLICT(fact_id) DO UPDATE SET "
        "category = COALESCE(NULLIF(?2,''), category), state = COALESCE(NULLIF(?3,''), state);", { id, category, state });
}

bool Database::ClearMemory(bool episodes_sessions, bool facts, bool tasks, bool tool_logs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    ++purges_;
    std::string sql = "BEGIN;";
    if (episodes_sessions) sql += "DELETE FROM episodes; DELETE FROM sessions;";
    if (facts) sql += "DELETE FROM facts; DELETE FROM fact_history;";
    if (tasks) sql += "DELETE FROM tasks_reminders;";
    if (tool_logs) sql += "DELETE FROM tool_logs;";
    sql += "COMMIT;";
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK) {
        KeepSession();
        return true;
    }
    Failed("clear");
    sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
    return false;
}

std::string Database::Snapshot(const std::string& root, const std::string& quotes, const std::string& label) {
    std::map<std::string, std::string> files;
    {
        // The backup API includes what is still only in the WAL; the copy never touches the disk.
        std::lock_guard<std::mutex> lock(mutex_);
        sqlite3* copy = nullptr;
        if (db_ && sqlite3_open(":memory:", &copy) == SQLITE_OK) {
            if (sqlite3_backup* backup = sqlite3_backup_init(copy, "main", db_, "main")) {
                const bool done = sqlite3_backup_step(backup, -1) == SQLITE_DONE;
                sqlite3_backup_finish(backup);
                sqlite3_int64 size = 0;
                unsigned char* image = done ? sqlite3_serialize(copy, "main", &size, 0) : nullptr;
                if (image && size > 100 && size < 0xF0000000LL) {
                    std::string& out = files["assistant.db"];
                    out.assign(reinterpret_cast<const char*>(image), static_cast<size_t>(size));
                    out[18] = out[19] = 1; // a plain file, not one that expects a -wal beside it
                }
                sqlite3_free(image);
            }
        }
        sqlite3_close(copy);
        if (files.empty()) {
            Failed("snapshot");
            return "";
        }
    }
    if (GetFileAttributesA(quotes.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::ifstream in(quotes, std::ios::binary);
        if (!in) return "";
        files["quotes.md"].assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const std::string zip = ZipBytes(files);

    SYSTEMTIME now{};
    GetLocalTime(&now);
    char stamp[32]{};
    sprintf_s(stamp, "%04u%02u%02u_%02u%02u%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    CreateDirectoryA(root.c_str(), nullptr);
    std::string path = root + "/" + stamp + label + ".zip";
    HANDLE out = INVALID_HANDLE_VALUE;
    for (int i = 2; (out = CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                         nullptr)) == INVALID_HANDLE_VALUE; ++i) {
        if (GetLastError() != ERROR_FILE_EXISTS || i > 50) return "";
        path = root + "/" + stamp + label + "_" + std::to_string(i) + ".zip";
    }
    DWORD written = 0;
    const bool ok = WriteFile(out, zip.data(), static_cast<DWORD>(zip.size()), &written, nullptr) &&
        written == zip.size() && FlushFileBuffers(out);
    CloseHandle(out);
    if (!ok) { // no half snapshot is left looking like a whole one
        DeleteFileA(path.c_str());
        return "";
    }
    return path;
}

bool Database::Restore(const std::wstring& zip, std::string& error, const std::string& root, const std::string& quotes) {
    std::ifstream in(zip, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::map<std::string, std::string> files;
    if (!ZipParse(bytes, files) || files["assistant.db"].size() <= 100) {
        error = "That file is not a readable memory snapshot.";
        return false;
    }
    std::string& image = files["assistant.db"];
    sqlite3* source = nullptr;
    unsigned char* buffer = static_cast<unsigned char*>(sqlite3_malloc64(image.size()));
    bool sound = false;
    if (buffer && sqlite3_open(":memory:", &source) == SQLITE_OK) {
        memcpy(buffer, image.data(), image.size());
        // SQLite owns the buffer from here, also on failure.
        if (sqlite3_deserialize(source, "main", buffer, image.size(), image.size(),
                SQLITE_DESERIALIZE_FREEONCLOSE | SQLITE_DESERIALIZE_READONLY) == SQLITE_OK) {
            sqlite3_stmt* check = nullptr;
            if (sqlite3_prepare_v2(source, "SELECT (SELECT * FROM pragma_integrity_check LIMIT 1) = 'ok' AND "
                    "EXISTS(SELECT 1 FROM sqlite_master WHERE name = 'settings') AND "
                    "EXISTS(SELECT 1 FROM sqlite_master WHERE name = 'episodes');", -1, &check, nullptr) == SQLITE_OK) {
                sound = sqlite3_step(check) == SQLITE_ROW && sqlite3_column_int(check, 0) == 1;
            }
            sqlite3_finalize(check);
        }
    } else {
        sqlite3_free(buffer);
    }
    if (!sound) {
        sqlite3_close(source);
        error = "The database in that snapshot is damaged or not an OS1E memory.";
        return false;
    }
    if (Snapshot(root, quotes, "_before_restore").empty()) {
        sqlite3_close(source);
        error = "The present memory could not be backed up, so nothing was restored.";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        bool done = false;
        if (db_) {
            if (sqlite3_backup* backup = sqlite3_backup_init(db_, "main", source, "main")) {
                done = sqlite3_backup_step(backup, -1) == SQLITE_DONE;
                done = sqlite3_backup_finish(backup) == SQLITE_OK && done;
            }
        }
        sqlite3_close(source);
        if (!done) {
            Failed("restore");
            error = "The memory could not be replaced; it is unchanged.";
            return false;
        }
        sqlite3_exec(db_, "PRAGMA journal_mode = WAL;", nullptr, nullptr, nullptr);
        ApplySchema(); // an older snapshot may lack newer tables
        KeepSession();
        settings_cache_.clear();
        settings_loaded_ = false;
        ++purges_; // the conversation must forget what it was holding
    }
    if (files.count("quotes.md")) {
        std::ofstream out(quotes, std::ios::binary | std::ios::trunc);
        out << files["quotes.md"];
        if (!out) {
            error = "Memory restored, but the quotes file could not be written.";
            return false;
        }
    }
    Debug("SYS", "memory restored from a snapshot");
    return true;
}

bool Database::Vacuum() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    return sqlite3_exec(db_, "VACUUM;", nullptr, nullptr, nullptr) == SQLITE_OK;
}

} // namespace os1e
