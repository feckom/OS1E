#pragma once

#include <string>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <atomic>
#include <initializer_list>
#include <sqlite3.h>

namespace os1e {

// First max_bytes of a UTF-8 string, never splitting a character.
inline std::string Utf8Prefix(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t end = max_bytes;
    while (end > 0 && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) --end;
    return s.substr(0, end);
}

// For "LIKE ? ESCAPE '\\'": the text matches literally.
inline std::string LikeContains(const std::string& s) {
    std::string out = "%";
    for (char c : s) {
        if (c == '%' || c == '_' || c == '\\') out += '\\';
        out += c;
    }
    return out + "%";
}

struct MemoryRow {
    std::string table_name;
    std::string id;
    std::string timestamp;
    std::string key_or_role;
    std::string content;
    std::string extra; // vision_summary, due_at, status, etc.
};

// The category a new fact starts with, from its wording.
inline std::string ClassifyFact(const std::string& key, const std::string& value) {
    std::string k = key, all = key + " " + value;
    for (std::string* s : { &k, &all }) {
        for (char& c : *s) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c == '_' ? ' ' : c;
    }
    auto has = [](const std::string& s, std::initializer_list<const char*> words) {
        for (const char* w : words) {
            if (s.find(w) != std::string::npos) return true;
        }
        return false;
    };
    if (has(k, { "favorite", "favourite", "like", "love", "prefer", "hate" })) return "preference";
    if (has(all, { "today", "tonight", "tomorrow", "this week", "right now", "for now", "currently" })) return "temporary";
    if (has(k, { "birthday", "anniversary", "meeting", "appointment", "event", "trip", "wedding" })) return "event";
    return "fact";
}

// Facts worth giving to the model (`f` = facts, `m` = fact_meta, left joined).
constexpr const char* kUsableFact =
    "COALESCE(m.state,'active') NOT IN ('archived','superseded') AND COALESCE(m.category,'fact') <> 'outdated' "
    "AND NOT (COALESCE(m.category,'fact') = 'temporary' AND julianday('now') - julianday(f.updated_at) > 7)";

class Database {
public:
    Database() = default;
    ~Database();

    bool Open(const std::string& db_path);
    void Close();

    std::string GetSetting(const std::string& key, const std::string& default_val = "");
    bool SetSetting(const std::string& key, const std::string& value);
    int GetSettingInt(const std::string& key, int default_val = 0);
    float GetSettingFloat(const std::string& key, float default_val = 0.0f);

    // One row in `sessions` per app run; Close() stamps its end time.
    void StartSession();
    void EndSession();
    std::string SessionId();

    // Parameterized statement; every column is returned as text.
    std::vector<std::vector<std::string>> Query(const std::string& sql, const std::vector<std::string>& params = {});
    // First column of the first row, or empty.
    std::string Json(const std::string& sql, const std::vector<std::string>& params);
    // For writes: true only if the whole statement succeeded.
    bool Run(const std::string& sql, const std::vector<std::string>& params = {});
    std::string LastError();

    // Removes deleted text from the search index, WAL and database file.
    bool Compact();
    void Prune(int days); // raw episodes and tool logs only; 0 keeps everything
    int DeleteOlderThan(const std::string& filter_table, int days);
    // Changes whenever memory is deleted from outside the conversation.
    unsigned PurgeGeneration() const { return purges_.load(); }

    // Saves or updates a fact. `learned`: guessed from a transcript rather than asked for; a guess
    // never overwrites what the user stated, it is only noted in the history.
    bool SaveFact(const std::string& key, const std::string& value, double confidence, long long source_episode,
                  bool learned);
    bool SetFactMeta(const std::string& id, const std::string& category, const std::string& state); // empty: keep

    // Dynamic voice-linked identity
    std::string GetActiveAssistantName();
    static std::string MapVoiceToName(const std::string& voice_id);

    // Memory Explorer queries
    // User words as a safe FTS5 prefix query; empty when only a substring search makes sense.
    static std::string FtsQuery(const std::string& query);
    std::vector<MemoryRow> SearchMemory(const std::string& filter_table, const std::string& query, int limit = 200);
    bool DeleteMemoryRow(const std::string& table_name, const std::string& id);
    bool ClearMemory(bool episodes_sessions, bool facts, bool tasks, bool tool_logs);
    bool Vacuum();
    // Consistent copy of the database (and quotes file) in a new timestamped .zip under `root`,
    // built in memory. Returns its path, or empty on failure.
    std::string Snapshot(const std::string& root = "memory/snapshots",
                         const std::string& quotes = "memory/quotes.md", const std::string& label = "");
    // Replaces the memory with a snapshot, after saving the present one next to the others.
    // Nothing changes when the archive is not a sound snapshot.
    bool Restore(const std::wstring& zip, std::string& error, const std::string& root = "memory/snapshots",
                 const std::string& quotes = "memory/quotes.md");

private:
    bool Step(const std::string& sql, const std::vector<std::string>& params,
              std::vector<std::vector<std::string>>* rows); // mutex_ held
    void Failed(const char* what);                              // mutex_ held
    void KeepSession(); // episodes need the running session's row, also after a delete; mutex_ held
    bool ApplySchema();                                         // create what is missing; mutex_ held or unshared
    std::string path_;
    bool open_ok_ = false;
    sqlite3* db_ = nullptr;
    std::string error_;
    std::mutex mutex_;
    std::mutex fact_mutex_; // SaveFact; taken before mutex_
    std::string session_id_;
    std::atomic<unsigned> purges_{ 0 };
    std::unordered_map<std::string, std::string> settings_cache_;
    bool settings_loaded_ = false;
};

} // namespace os1e
