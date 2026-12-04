#pragma once

#include "db.h"
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace os1e {

struct ToolResult {
    bool ok = false;
    std::string output;
    std::string provider; // service that answered, when there is a choice
    bool cancelled = false; // abandoned because the user moved on
};

class BuiltinTools {
public:
    explicit BuiltinTools(Database& db, std::string quotes_path = "memory/quotes.md")
        : db_(db), quotes_path_(std::move(quotes_path)) {}

    // Set by the app to the music player: (action, query, message) -> success.
    std::function<bool(const std::string&, const std::string&, std::string&)> music;

    // HTTPS GET; tests replace it to simulate failing services.
    std::function<std::string(const wchar_t* host, const std::string& path, int timeout_ms)> fetch;

    ToolResult CheckOnline();
    std::string FormatWttr(const std::string& json, const std::string& place, int days);

    // Set by the brain: stay quiet for this many minutes.
    std::function<void(int minutes)> quiet;
    // Set by the app: mute or restore OS1E's output, dim the screen until the next interaction.
    std::function<void(bool)> mute;
    std::function<void()> mic_off; // closes capture once the confirmation has been spoken
    std::function<void()> dim;
    std::function<void(const std::string&)> overlay; // help_on | help_off | debug_on | debug_off

    // Vision hooks, set by the app and the brain. source: "camera" or "screen".
    std::function<bool(const std::string& source)> can_look;
    std::function<bool(const std::string& source, std::wstring& bmp_path, std::string& error)> capture;
    std::function<std::string(const std::wstring& path, const std::string& question)> describe;
    ToolResult Look(const std::string& source, const std::string& question);
    bool CameraOff(); // the privacy toggle (C and the icon bar)
    std::string OfferedSchema(); // Schema() plus the vision tools that can work right now

    void SeedQuotes(); // writes a starter file when none exists
    // Weather is a live query, never a lasting fact.
    static bool IsTransientWeather(const std::string& key, const std::string& value);
    ToolResult GetQuote(const std::string& filter);
    ToolResult AddQuote(const std::string& quote, const std::string& author, const std::string& tag);

    // Set by the brain around a call: true once the answer is no longer wanted.
    std::function<bool()> cancel;
    // True when cancelled or past the running tool's time limit.
    bool Stopped() const;
    static int TimeoutMs(const std::string& name); // 0: local and immediate, no limit

    // Runs a tool by name with JSON arguments and records it in tool_logs.
    // allow_writes = false blocks the memory tools (used after untrusted web content).
    ToolResult Execute(const std::string& name, const std::string& arguments_json, bool allow_writes = true,
                       long long source_episode = 0);

    // OpenAI-style "tools" array offered to the model.
    static const char* Schema();

    // The self-description from the first readable file, as plain sentences; built-in text otherwise.
    static std::string About(const std::vector<std::string>& paths = { "memory/about.md", "about.md" });

    ToolResult GetCurrentDatetime(const std::string& part = "both"); // time | date | both
    ToolResult GetWeather(const std::string& location, int days);
    // WMO weather code and temperature at the default location, for the screen.
    bool CurrentWeather(int& code, float& celsius);
    ToolResult WebSearch(const std::string& query);
    ToolResult MemoryUpsertFact(const std::string& key, const std::string& value, long long source_episode = 0);
    // action: add | update | list
    ToolResult MemoryManageTask(const std::string& action, const std::string& content, const std::string& due_at,
                                const std::string& status, int id);

    // Parsers, separate from the network so they can be tested.
    static std::string ParseSearchResults(const std::string& html, int limit = 5);
    std::string FormatForecast(const std::string& json, const std::string& place);

private:
    unsigned long long deadline_ = 0; // of the running slow tool, in GetTickCount64 milliseconds
    std::string SearchWikipedia(const std::string& query);
    std::string Get(const wchar_t* host, const std::string& path, int timeout_ms = 6000);
    std::string Arg(const std::string& json, const char* name);
    Database& db_;
    int current_code_ = 0;
    float current_celsius_ = 0.0f;
    bool has_current_ = false;
    std::string quotes_path_, quotes_session_;
    std::set<std::string> read_quotes_;
};

} // namespace os1e
