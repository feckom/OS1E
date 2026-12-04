#pragma once

#include <string>
#include <vector>
#include <mutex>
#include <sqlite3.h>

namespace os1e {

struct MemoryRow {
    std::string table_name;
    std::string id;
    std::string timestamp;
    std::string key_or_role;
    std::string content;
    std::string extra; // vision_summary, due_at, status, etc.
};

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

    // Dynamic voice-linked identity
    std::string GetActiveAssistantName();
    static std::string MapVoiceToName(const std::string& voice_id);

    // Memory Explorer queries
    std::vector<MemoryRow> SearchMemory(const std::string& filter_table, const std::string& query, int limit = 200);
    bool DeleteMemoryRow(const std::string& table_name, const std::string& id);
    bool ClearMemory(bool episodes_sessions, bool facts, bool tasks, bool tool_logs);
    bool Vacuum();

private:
    sqlite3* db_ = nullptr;
    std::mutex mutex_;
    std::string session_id_;
};

} // namespace os1e
