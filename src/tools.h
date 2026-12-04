#pragma once

#include "db.h"
#include <string>
#include <vector>

namespace os1e {

struct ToolResult {
    bool ok = false;
    std::string output;
};

class BuiltinTools {
public:
    explicit BuiltinTools(Database& db) : db_(db) {}

    ToolResult GetCurrentDatetime();
    ToolResult GetWeather(const std::string& location = "", int days = 1);
    ToolResult WebSearch(const std::string& query);
    ToolResult MemoryUpsertFact(const std::string& key, const std::string& value);
    ToolResult MemoryManageTask(const std::string& action, const std::string& content, const std::string& due_at = "");

    // Conditional vision tool (Milestone 5)
    static bool HasActiveCamera();
    ToolResult CaptureAndAnalyzeImage(const std::string& question);

private:
    static std::string HttpGet(const std::wstring& host, const std::wstring& path);
    Database& db_;
};

} // namespace os1e
