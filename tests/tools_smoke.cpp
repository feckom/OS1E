#include "../src/countdown.h"
#include <winsock2.h>
#include "../src/island.h"
#pragma comment(lib, "ws2_32.lib")
#include "../src/server_process.h"
#include "../src/log.h"
#include "../src/expressive.h"
#include "../src/zip.h"
#include <fstream>
#include <map>
#include "../src/text_select.h"
#include <thread>
#include "../src/startup_morph.h"
#include "../src/server_process.h"
#include <vector>
#include <fstream>
#include <set>
#include "../src/calc.h"
#include "../src/lyrics.h"
#include "../src/ambient.h"
// Offline parser and database checks, then live weather and search (reported separately).
#include "tools.h"
#include <windows.h>
#include <cstdio>

using namespace os1e;

static int failures = 0;
static void Check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}
static bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

int main() {
    CreateDirectoryA(".cache\\tools_test", nullptr);
    for (const char* f : { "t.db", "t.db-wal", "t.db-shm" }) DeleteFileA((std::string(".cache\\tools_test\\") + f).c_str());
    CopyFileA("memory\\schema.sql", ".cache\\tools_test\\schema.sql", FALSE);
    Database db;
    db.Open(".cache/tools_test/t.db");
    db.StartSession();
    DeleteFileA(".cache\\tools_test\\quotes.md");
    BuiltinTools tools(db, ".cache/tools_test/quotes.md");

    const std::string html =
        "<a rel=\"nofollow\" class=\"result__a\" href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2Fa&amp;rut=1\">"
        "First &amp; best</a><a class=\"result__snippet\" href=\"x\">A <b>short</b> snippet.</a>";
    const std::string open_snippet = BuiltinTools::ParseSearchResults(
        "<a class=\"result__a\" href=\"https://a.example\">A</a><div class=\"result__snippet\">never closed "
        "<a class=\"result__a\" href=\"https://b.example\">B</a>");
    Check(open_snippet.find("never closed") == std::string::npos && open_snippet.find("b.example") != std::string::npos,
        "an unclosed snippet does not swallow the next result");
    const std::string parsed = BuiltinTools::ParseSearchResults(html);
    Check(Has(parsed, "First & best") && Has(parsed, "https://example.org/a") && Has(parsed, "A short snippet."),
        "search parsing");
    const std::string forecast = tools.FormatForecast(
        "{\"current\":{\"temperature_2m\":3.5,\"weather_code\":61},\"daily\":{\"time\":[\"2026-01-01\"],"
        "\"weather_code\":[0],\"temperature_2m_min\":[1],\"temperature_2m_max\":[9]}}", "Town");
    Check(Has(forecast, "rain, 3.5 C") && Has(forecast, "Today: clear, 1 to 9 C"), "forecast formatting");
    Check(tools.FormatForecast("not json", "x").empty(), "bad forecast rejected");

    Check(tools.Execute("memory_upsert_fact", "{\"key\":\"pet\",\"value\":\"a cat\"}").ok &&
          db.Json("SELECT fact_value FROM facts WHERE fact_key='pet';", {}) == "a cat", "fact goes to facts table");
    Check(tools.Execute("memory_manage_task", "{\"action\":\"add\",\"content\":\"buy milk\"}").ok, "task add");
    Check(Has(tools.Execute("memory_manage_task", "{\"action\":\"list\"}").output, "buy milk"), "task list");
    Check(tools.Execute("memory_manage_task", "{\"action\":\"update\",\"content\":\"milk\",\"status\":\"done\"}").ok &&
          db.Json("SELECT status FROM tasks_reminders;", {}) == "done", "task update");
    Check(!tools.Execute("memory_upsert_fact", "{\"key\":\"a\",\"value\":\"b\"}", false).ok, "writes blocked after web");
    Check(!tools.Execute("nonsense", "{").ok, "unknown tool rejected");
    Check(db.Json("SELECT count(*) FROM tool_logs WHERE latency_ms IS NOT NULL;", {}) == "6", "tool calls logged");

    Check(!tools.Execute("memory_upsert_fact", "{\"key\":\"weather_today\",\"value\":\"cold\"}").ok &&
          tools.Execute("memory_upsert_fact", "{\"key\":\"default_location\",\"value\":\"Presov\"}").ok,
        "weather is not stored, location preference is");
    std::set<std::string> seen;
    for (int i = 0; i < 4; ++i) seen.insert(tools.Execute("get_quote", "{}").output);
    Check(seen.size() == 4, "no repeats until the pool is used up");
    Check(tools.Execute("get_quote", "{}").ok, "pool starts over");
    Check(tools.Execute("add_quote", "{\"quote\":\"**Stay** curious\",\"author\":\"Me\",\"tag\":\"mine\"}").ok &&
          tools.Execute("get_quote", "{\"filter\":\"mine\"}").output == "Stay curious That was said by Me.",
        "add and filter a quote, plain text");

    db.SetSetting("weather.default_location", "London");
    {
        BuiltinTools broken(db, ".cache/tools_test/quotes.md");
        broken.fetch = [](const wchar_t* host, const std::string&, int) {
            return std::wstring(host) != L"wttr.in" ? std::string() : std::string(
                "{\"current_condition\":[{\"temp_C\":\"4\",\"weatherDesc\":[{\"value\":\"Mist\"}]}],"
                "\"weather\":[{\"date\":\"2026-01-01\",\"mintempC\":\"1\",\"maxtempC\":\"6\"}]}");
        };
        const ToolResult fallback = broken.Execute("get_weather", "{}");
        Check(fallback.ok && fallback.provider == "wttr.in" && Has(fallback.output, "Mist, 4 C"), "falls back to wttr.in");
        Check(db.Json("SELECT status FROM tool_logs ORDER BY id DESC LIMIT 1;", {}) == "completed:wttr.in", "provider logged");
        broken.fetch = [](const wchar_t*, const std::string&, int) { return std::string(); };
        const ToolResult none = broken.Execute("get_weather", "{}");
        Check(!none.ok && none.output.rfind("offline", 0) == 0, "offline status when nothing answers");
        Check(broken.Execute("check_online", "{}").output.rfind("offline", 0) == 0, "check_online offline");
    }
    db.SetSetting("weather.default_location", "");
    Check(!tools.Execute("get_weather", "{}").ok, "no default location asks for a city");
    db.SetSetting("weather.default_location", "London");
    {
        const Command note = ParseCommand("Note: Buy Oat milk."), remind = ParseCommand("Please remind me to call the bank");
        Check(note.kind == Command::Note && note.text == "Buy Oat milk" && remind.kind == Command::Reminder &&
              remind.text == "call the bank", "note and reminder phrases");
        Check(ParseCommand("Be quiet for 20 minutes.").minutes == 20 && ParseCommand("quiet for an hour").minutes == 60 &&
              ParseCommand("It was quiet for 20 minutes").kind == Command::None, "quiet phrases");
        Check(IsNight(20) && IsNight(23) && IsNight(0) && IsNight(5) && !IsNight(6) && !IsNight(19) &&
              ParseCommand("night mode").kind == Command::None, "night hours, no voice command");
        Check(ParseCommand("Turn shuffle off").text == "shuffle_off" && ParseCommand("repeat on").text == "repeat_on" &&
        os1e::ParseLrc("[00:01.00])\n")[0].text.empty() &&
        [] { std::string r; return os1e::Calculate("How much is 578 times 758?", r) && r == "That is 438124." &&
            os1e::Calculate("10 divided by 4", r) && r == "That is 2.5." && !os1e::Calculate("Play song 2", r) && !os1e::Calculate("What is 9/11?", r) && os1e::Calculate("9 - 11", r); }() &&
        ParseCommand("Okay, turn off the lyrics.").kind == os1e::Command::Lyrics &&
        ParseCommand("Turn the lyrics off").text == "off" && ParseCommand("Lyrics of.").text == "off" &&
        ParseCommand("Show me the lyrics").text == "on" && ParseCommand("Switch on subtitles").text == "on" &&
        ParseCommand("I love the lyrics of this song").kind == os1e::Command::None,
            "shuffle and repeat phrases");
        db.SetSetting("ui.theme", "focus");
        {
            const char* quotes = ".cache/restore_quotes.md";
            std::ofstream(quotes, std::ios::trunc) << "old quote";
            db.Run("INSERT INTO facts (fact_key, fact_value) VALUES ('restore_probe', 'zanzibar');");
            const std::string saved = db.Snapshot(".cache/snapshot_test", quotes);
            std::ifstream in(saved, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::map<std::string, std::string> files;
            Check(saved.size() > 4 && saved.substr(saved.size() - 4) == ".zip" && ZipParse(bytes, files) &&
                files.size() == 2 && files["quotes.md"] == "old quote" &&
                files["assistant.db"].compare(0, 15, "SQLite format 3") == 0, "snapshot is a zip of memory and quotes");
            db.SetSetting("ui.theme", "night");
            db.Run("DELETE FROM facts WHERE fact_key = 'restore_probe';");
            std::ofstream(quotes, std::ios::trunc) << "new quote";
            std::string damaged = bytes;
            damaged[damaged.size() / 2] ^= 1;
            std::ofstream(".cache/damaged.zip", std::ios::binary | std::ios::trunc) << damaged;
            std::string error;
            Check(!db.Restore(L".cache/damaged.zip", error, ".cache/snapshot_test", quotes) && !error.empty() &&
                db.GetSetting("ui.theme", "") == "night", "a damaged snapshot changes nothing");
            const unsigned purge = db.PurgeGeneration();
            const bool restored = db.Restore(std::wstring(saved.begin(), saved.end()), error, ".cache/snapshot_test", quotes);
            std::string quote;
            std::ifstream again(quotes);
            std::getline(again, quote);
            WIN32_FIND_DATAA found{};
            const HANDLE before = FindFirstFileA(".cache\\snapshot_test\\*_before_restore*.zip", &found);
            if (before != INVALID_HANDLE_VALUE) FindClose(before);
            Check(restored && db.GetSetting("ui.theme", "") == "focus" && quote == "old quote" &&
                db.SearchMemory("facts", "zanzibar").size() == 1 && db.PurgeGeneration() != purge &&
                before != INVALID_HANDLE_VALUE, "restore brings memory back and keeps what was replaced");
            db.Run("DELETE FROM facts WHERE fact_key = 'restore_probe';");
        }
        Check(ParseCommand("What time is it?").text == "time" && ParseCommand("What's the date today?").text == "date" &&
              ParseCommand("What day is it?").text == "date" && ParseCommand("What time is it in Tokyo?").kind == Command::None,
            "clock phrases");
        Check(tools.GetCurrentDatetime("time").output.size() == 5 &&
              tools.GetCurrentDatetime("date").output.find(':') == std::string::npos, "time and date separately");
        const auto timed = ParseLrc("[ar:x]\n[00:12.50]second\r\n[00:02.00][01:00.00]first\n");
        Check(timed.size() == 3 && LyricAt(timed, 1.0).empty() && LyricAt(timed, 3.0) == "first" &&
              LyricAt(timed, 13.0) == "second" && LyricAt(timed, 61.0) == "first", "lrc timing");
        const auto two = ParseSrt("1\n00:00:01,000 --> 00:00:03,000\nfirst half\nsecond half\n\n2\n", 0.0);
        Check(two.size() == 1 && two[0].text == "first half second half", "a two-line subtitle stays whole");
        Check(Lyrics::LrcPath(L"a.b\\track") == L"a.b\\track.lrc", "a dot in a folder name is not an extension");
        const auto sung = ParseSrt("1\n00:00:01,500 --> 00:00:03,000\n [Music]\n\n2\n00:00:04,000 --> 00:00:06,000\n hello there\n", 30.0);
        Check(sung.size() == 1 && sung[0].text == "hello there" && LrcStamp(sung[0].at) == "[00:34.00]", "srt lines");
        Check(BuildLrc(sung).find("instrumental") != std::string::npos && ParseLrc(BuildLrc(sung)).empty(),
            "few words mean instrumental");
        Check(ParseCommand("Turn on captions.").text == "on" && ParseCommand("Please hide captions").text == "off" &&
              ParseCommand("Why do films hide captions?").kind == Command::None, "caption phrases");
        Check(tools.Execute("set_captions", "{\"state\":\"on\"}").ok && db.GetSettingInt("ui.captions", 0) == 1 &&
              tools.Execute("set_captions", "{\"state\":\"off\"}").ok && db.GetSettingInt("ui.captions", 1) == 0,
            "captions command writes the T setting");
        const struct { const char* said; Command::Kind kind; const char* text; } phrases[] = {
            { "Turn off audio cues", Command::Cues, "off" }, { "What's playing?", Command::Music, "status" },
            { "Skip", Command::Music, "next" }, { "Previous track.", Command::Music, "previous" },
            { "Restart song", Command::Music, "restart" }, { "Louder!", Command::Volume, "up" },
            { "Music volume 40%", Command::Volume, "40" }, { "Repeat off", Command::Music, "repeat_off" },
            { "Read my reminders", Command::Tasks, "" }, { "Done with the laundry", Command::Done, "laundry" },
            { "Read my last note", Command::LastNote, "" }, { "Back up memory", Command::Backup, "" },
            { "Go dark", Command::Dim, "" }, { "Unmute", Command::Mute, "off" },
            { "Louder cues", Command::CueVolume, "up" }, { "Cue volume 55 percent", Command::CueVolume, "55" },
            { "Skip the intro story", Command::None, "" } };
        bool all = true;
        for (const auto& p : phrases) {
            const Command c = ParseCommand(p.said);
            if (c.kind != p.kind || c.text != p.text) { printf("  phrase: %s\n", p.said); all = false; }
        }
        Check(all, "natural command phrases");
        db.SetSetting("music.volume", "0.95");
        Check(tools.Execute("music_volume", "{\"level\":\"up\"}").output == "Music volume 100 percent." &&
              tools.Execute("music_volume", "{\"level\":\"30\"}").ok && db.GetSettingFloat("music.volume", 0) == 0.3f,
            "music volume steps and clamps");
        tools.Execute("memory_manage_task", "{\"action\":\"add\",\"content\":\"Note: green door\"}");
        Check(tools.Execute("read_note", "{}").output == "Your last note: green door." &&
              tools.Execute("read_tasks", "{}").output.find("green door") == std::string::npos, "notes read apart from tasks");
        Check(NonSpeech(" [cough]") == "cough" && NonSpeech("(Laughter)") == "laughter" && NonSpeech("*sighs*") == "sigh" &&
              NonSpeech("[sneezing]") == "sneeze" && NonSpeech("[BLANK_AUDIO]").empty() && NonSpeech("I have a cough").empty(),
            "non-speech tags");
        {
            CaptionGate gate;
            gate.Heard(1, "> hi");
            Check(gate.Compose(0.01f, "Noted.", 1) == "> hi" && gate.Compose(1.0f, "Noted.", 1) == "> hi" &&
                  gate.Compose(0.5f, "Noted.", 1) == "Noted.", "instant reply waits for the input hold");
            gate.Heard(1, "> hi");
            Check(gate.Compose(0.01f, "Noted.", 1) == "Noted.", "input never returns after its reply");
            gate.Heard(2, "> more");
            Check(gate.Compose(2.0f, "Noted.", 1) == "> more" && gate.Compose(0.01f, "Sure.", 2) == "Sure.",
                "old reply does not hide new input; slow reply replaces it at once");
            gate.Heard(3, "> quiet");
            Check(gate.Compose(5.0f, "", 2).empty(), "input fades without a reply");
        }
        {
            // Every registered phrase must be recognised as registered, and be listed by H.
            std::set<int> kinds;
            std::string help;
            for (const HelpLine& line : HelpLines()) help += line.keys + "\n";
            bool parsed = true, listed = true;
            for (const Phrase& p : Phrases()) {
                kinds.insert(p.kind);
                listed = listed && (!p.shown || help.find("\"" + Forms(p.forms)[0] + "\"") != std::string::npos);
                if (p.kind == Command::None) continue;
                for (std::string form : Forms(p.forms)) {
                    const size_t free_text = form.find("\xE2\x80\xA6"), number = form.find('#');
                    if (free_text != std::string::npos) form.replace(free_text, 3, "buy milk");
                    if (number != std::string::npos) form.replace(number, 1, "20");
                    const Command got = ParseCommand(form);
                    if (got.kind != p.kind || (*p.text && got.text != p.text)) {
                        printf("  phrase: %s\n", form.c_str());
                        parsed = false;
                    }
                }
            }
            for (int kind = Command::None + 1; kind < Command::KindCount; ++kind) listed = listed && kinds.count(kind);
            for (int action = 1; action < static_cast<int>(Action::Count); ++action) {
                bool found = false;
                for (const Shortcut& s : Shortcuts()) {
                    found = found || (s.action == static_cast<Action>(action) &&
                        help.find(std::string(s.label) + "\n") != std::string::npos);
                }
                listed = listed && found;
            }
            std::string asked;
            tools.overlay = [&](const std::string& what) { asked = what; };
            Check(ParseCommand("Show help.").text == "help_on" && ParseCommand("Close debug").text == "debug_off" &&
                  help.find("\"show debug\"") != std::string::npos &&
                  tools.Execute("show_overlay", "{\"what\":\"debug_on\"}").ok && asked == "debug_on", "overlay commands");
            Check(ParseCommand("Show time.").text == "time_on" && ParseCommand("hide the weather").text == "weather_off" &&
                  ParseCommand("show date").kind == Command::Screen && ParseCommand("the time").kind == Command::Clock &&
                  tools.Execute("set_screen", "{\"item\":\"date\",\"state\":\"on\"}").ok &&
                  !tools.Execute("set_screen", "{\"item\":\"x\",\"state\":\"on\"}").ok, "screen commands");
            Check(parsed, "every registered phrase is understood");
            Check(listed, "help lists every command kind and shortcut");
            Check(KeyAction('H') == Action::Help && KeyAction('M') == Action::SoundMute && KeyAction('C') == Action::Camera && KeyAction(0x20) == Action::Stop && KeyAction(0) == Action::None,
                "keys map to actions");
        }
        std::ofstream(".cache/about_test.md") << "# About\n\n- I am **OS1E**.\nI run `here`.\n";
        std::ofstream(".cache/about_two.md") << "First one.\n\n\\---\n\nSecond one.\n---\n\n---\n";
        const std::string either = BuiltinTools::About({ ".cache/about_two.md" });
        Check(BuiltinTools::About({ ".cache/about_test.md" }) == "I am OS1E. I run here." &&
              (either == "First one." || either == "Second one.") &&
              BuiltinTools::About({ ".cache/missing.md" }).find("OS1E") != std::string::npos &&
              ParseCommand("Who are you?").kind == Command::About, "about file, variants, fallback and question");
        bool alternates = true;
        std::string previous = BuiltinTools::About({ ".cache/about_two.md" });
        for (int i = 0; i < 12; ++i) {
            const std::string next = BuiltinTools::About({ ".cache/about_two.md" });
            alternates = alternates && next != previous && (next == "First one." || next == "Second one.");
            previous = next;
        }
        Check(alternates, "about entries never repeat back to back");
        // The shipped file splits into clean, single entries.
        std::set<std::string> shipped;
        for (int i = 0; i < 60; ++i) shipped.insert(BuiltinTools::About());
        bool clean = shipped.size() >= 2;
        for (const std::string& entry : shipped) clean = clean && entry.find("---") == std::string::npos;
        Check(clean, "memory/about.md entries are separate");
        {
            DynamicIsland island;
            const float w = 760.0f;
            auto run = [&](float seconds, float x, float y, bool button) {
                for (float t = 0; t < seconds; t += 0.01f) island.Update(0.01f, w, x, y, true, button);
            };
            run(0.1f, 380, 200, false);
            Check(!island.Visible(), "island hidden until asked");
            run(0.5f, 380, 10, true);
            Check(!island.IsOpen(), "island stays shut while a button is held (dragging)");
            run(0.25f, 380, 10, false);
            const float memory = DynamicIsland::CellLeft(w, DynamicIsland::Memory) + 20;
            Check(island.IsOpen() && island.Eased() > 0.999f && island.ItemAt(w, memory, 30) == DynamicIsland::Memory,
                "island opens from the top edge in 200 ms");
            run(0.3f, 380, 200, false);
            Check(island.IsOpen(), "island waits during the grace period");
            run(0.4f, 380, 200, false);
            Check(!island.Visible(), "island closes after the pointer leaves");
            island.Open();
            run(1.0f, 380, 200, false);
            Check(island.IsOpen(), "right-click keeps it open until visited");
            island.Close();
            run(0.3f, 380, 10, false);
            Check(!island.IsOpen(), "closing is not undone by the same hover");
        }
        {
            auto can = tools.can_look;
            tools.can_look = [](const std::string&) { return true; };
            db.SetSetting("vision.camera_off", "1");
            const std::string offered = tools.OfferedSchema();
            const ToolResult refused = tools.Look("camera", "");
            Check(offered.find("look_camera") == std::string::npos && offered.find("look_screen") != std::string::npos &&
                  !refused.ok && refused.output == "Camera is turned off.", "camera off: not offered, refused");
            db.SetSetting("vision.camera_off", "0");
            Check(tools.OfferedSchema().find("look_camera") != std::string::npos, "camera on again");
            tools.can_look = can;
        }
        {
            // A fake camera on a fake clock: 100 ms per step.
            struct Fake {
                unsigned long long t = 0;
                int opened = 0, closed = 0, captured = 0, shown = -1;
                unsigned long long cancel_at = ~0ULL, off_at = ~0ULL, stall_at = ~0ULL;
                std::string digits, error;
                bool Run() {
                    CountdownCamera c;
                    c.open = [this] { ++opened; };
                    c.close = [this] { ++closed; };
                    c.frames = [this] { return static_cast<unsigned>((std::min)(t, stall_at) / 100); };
                    c.failed = [] { return false; };
                    c.blocked = [this] { return std::string(t >= off_at ? "off" : ""); };
                    c.cancelled = [this] { return t >= cancel_at; };
                    c.capture = [this](std::string&) { ++captured; return true; };
                    c.show = [this](int s) {
                        if (s != shown) digits += std::to_string(s);
                        shown = s;
                    };
                    c.now = [this] { return t; };
                    c.wait = [this] { t += 100; };
                    return RunCountdown(c, error);
                }
            };
            Fake full, barge, off, never, stalled;
            Check(full.Run() && full.digits == "3210" && full.captured == 1 && full.closed == 1 && full.t >= 3000,
                "countdown shows 3 2 1, captures and releases");
            barge.cancel_at = 1500;
            Check(!barge.Run() && !barge.captured && barge.closed == 1 && barge.shown == 0, "countdown barge-in");
            off.off_at = 0;
            never.cancel_at = 0;
            Check(!off.Run() && !off.opened && off.error == "off" && !never.Run() && !never.opened,
                "camera off or turn already gone: never opened");
            stalled.stall_at = 1000;
            Check(!stalled.Run() && !stalled.captured && stalled.closed == 1, "stalled camera ends with an error");

            auto can = tools.can_look;
            auto capture = tools.capture;
            auto describe = tools.describe;
            auto cancel = tools.cancel;
            bool stale = false;
            int described = 0;
            tools.can_look = [](const std::string&) { return true; };
            tools.capture = [&](const std::string&, std::wstring& path, std::string&) {
                path = L".cache\\stale-look.bmp";
                stale = true; // the generation moved on during the capture
                return true;
            };
            tools.describe = [&](const std::wstring&, const std::string&) { ++described; return std::string("x"); };
            tools.cancel = [&] { return stale; };
            const ToolResult dropped = tools.Look("camera", "");
            Check(!dropped.ok && dropped.cancelled && !described, "stale look is never described");
            tools.can_look = can;
            tools.capture = capture;
            tools.describe = describe;
            tools.cancel = cancel;
        }
        {
            CreateDirectoryW(L".cache", nullptr);
            const wchar_t* path = L".cache\\debug_log_test.txt";
            DeleteFileW(path);
            wchar_t exe[] = L"os1e.exe", flag[] = L"--debug-log", other[] = L"-f";
            wchar_t* with[] = { exe, other, flag };
            wchar_t* without[] = { exe, other };
            Debug("SYS", "no flag");
            Check(DebugLogRequested(3, with) && !DebugLogRequested(2, without) && !Tracing() &&
                  GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES, "no debug log without the flag");
            auto read = [&] { // while still open: entries are already there
                HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                std::string text(8192, 0);
                DWORD n = 0;
                if (h != INVALID_HANDLE_VALUE) {
                    ReadFile(h, &text[0], 8192, &n, nullptr);
                    CloseHandle(h);
                }
                text.resize(n);
                return text;
            };
            TraceFile::Instance().Open(path);
            Trace("SYS", "first\nrun api_key=abc123");
            const std::string first = read();
            TraceFile::Instance().Open(path);
            Debug("SYS", "second run");
            const std::string second = read();
            TraceFile::Instance().Close();
            DeleteFileW(path);
            Check(first.find("first\\nrun") != std::string::npos && first.find("abc123") == std::string::npos &&
                  first.find("[redacted]") != std::string::npos, "debug log flushes at once and redacts secrets");
            Check(second.find("second run") != std::string::npos && second.find("first") == std::string::npos,
                  "debug log is overwritten on launch");
        }
        {
            int rest = 0, total = 0;
            const int notch = WheelPercent(120, rest), back = WheelPercent(-120, rest);
            for (int i = 0; i < 8; ++i) total += WheelPercent(15, rest); // one notch in fine steps
            Check(notch == 5 && back == -5 && total == 5 && rest == 0, "wheel volume steps");
        }
        {
            int closed = 0;
            tools.mic_off = [&] { ++closed; };
            Check(ParseCommand("Turn off the camera.").kind == Command::Camera && ParseCommand("enable camera").text == "on" &&
                  ParseCommand("Mute mic").kind == Command::Mic && ParseCommand("mute mic").text == "off" &&
                  ParseCommand("Go silent").kind == Command::Mute && ParseCommand("turn on sound").text == "off" &&
                  ParseCommand("Unmute microphone").kind == Command::Mic, "privacy phrases");
            Check(tools.Execute("set_camera", "{\"state\":\"off\"}").output == "Camera off." && tools.CameraOff() &&
                  tools.Execute("set_camera", "{\"state\":\"on\"}").output == "Camera on." && !tools.CameraOff(),
                "camera voice toggle");
            Check(!tools.Execute("set_mic", "{\"state\":\"on\"}").ok && closed == 0 &&
                  tools.Execute("set_mic", "{\"state\":\"off\"}").output == "Microphone muted." && closed == 1,
                "voice can mute the microphone but not unmute it");
            tools.mic_off = nullptr;
        }
        {
            std::vector<std::string> lines;
            auto keep = [&](const std::string& line) { lines.push_back(line); return true; };
            std::string buffer = "one\ntw";
            ServerProcess::DeliverLines(buffer, false, keep);
            const bool partial = lines.size() == 1 && buffer == "tw";
            buffer += "o\nlast";
            ServerProcess::DeliverLines(buffer, true, keep);
            Check(partial && lines == std::vector<std::string>{ "one", "two", "last" } && buffer.empty(),
                "stream delivers a final line without newline");

            db.Query("INSERT INTO facts (fact_key, fact_value) VALUES ('discount', '50% off'), ('file', 'a_b'), ('plain', 'axb');");
            auto found = [&](const char* q) { return db.SearchMemory("facts", q, 100); };
            Check(found("%").size() == 1 && found("%")[0].content == "50% off" && found("_").size() == 2 && // a_b and the seeded default_location, not every row
                 
                  found("a_b").size() == 1 && found("\\").empty(), "memory search takes % and _ literally");
            db.Query("DELETE FROM facts WHERE fact_key IN ('discount', 'file', 'plain');");

            const std::string broken = BuiltinTools::ParseSearchResults(
                "<a class=\"result__a\" href=\"https://broken.example>No quote</a>"
                "<a class=\"result__a\" href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.org%2Fz\">Last</a>");
            Check(!Has(broken, "No quote") && Has(broken, "https://example.org/z\n"), "malformed search links");
        }
        {
            bool never_repeats = true;
            std::set<int> seen;
            int last = -1;
            for (unsigned i = 0; i < 300; ++i) {
                const int next = PickMorph(last, i * 7919u + i / 3);
                never_repeats = never_repeats && next != last && next >= 0 && next < 3;
                seen.insert(next);
                last = next;
            }
            Check(never_repeats && seen.size() == 3, "startup morph never repeats and uses all three");
            bool shapes = true;
            for (Morph kind : { Morph::Dot, Morph::Line, Morph::Square }) {
                const MorphPoint start = MorphAt(kind, 1.0f, 0.0f, { 90.0f, 40.0f }, 100.0f);
                const MorphPoint end = MorphAt(kind, 1.0f, kMorphSeconds, { 90.0f, 40.0f }, 100.0f);
                shapes = shapes && std::fabs(start.y - 40.0f) > 5.0f && std::fabs(end.x - 90.0f) < 0.01f &&
                    std::fabs(end.y - 40.0f) < 0.01f;
            }
            Check(shapes, "each morph ends exactly on the wave");
        }
        {
            db.Query("INSERT INTO facts (fact_key, fact_value) VALUES ('home_town', 'Pre\xC5\xA1ov has a terracotta roof'),"
                     " ('game', '\xC5\xBEol\xC3\xADky on Fridays'), ('lang', 'writes C++ and foo-bar, 50% done');");
            db.Query("INSERT INTO tasks_reminders (content) VALUES ('Note: water the orange plant on Monday');");
            db.Query("INSERT INTO episodes (session_id, role, transcript) VALUES (?, 'user', 'the green bicycle needs a new chain');",
                { db.SessionId() });
            db.Query("UPDATE sessions SET summary = 'talked about lighthouse keepers' WHERE session_id = ?;", { db.SessionId() });
            auto count = [&](const char* table, const char* q) { return db.SearchMemory(table, q).size(); };
            Check(count("facts", "roof terracotta") == 1 && count("tasks_reminders", "monday orange water") == 1 &&
                  count("episodes", "chain bicycle") == 1 && count("sessions", "keepers lighthouse") == 1,
                "full-text: several words in any order");
            Check(count("facts", "terrac") == 1 && count("all", "lightho") == 1, "full-text: prefixes");
            Check(count("facts", "presov") == 2 /* plus the stored "Presov" */ && count("facts", "zoliky") == 1 &&
                  count("facts", "\xC5\xBEol\xC3\xADky") == 1, "full-text: accents ignored");
            bool safe = true;
            for (const char* q : { "C++", "50%", "default_location", "foo-bar", "OR", "AND NOT", "a:b", "(", "*", "\"quoted", "-" }) {
                const std::string match = Database::FtsQuery(q);
                safe = safe && (match.empty() || db.Run("SELECT rowid FROM facts_fts WHERE facts_fts MATCH ?;", { match }));
                db.SearchMemory("all", q);
            }
            Check(safe && count("facts", "C++") == 1 && count("facts", "50%") == 1 && count("facts", "foo-bar") == 1 &&
                  count("facts", "default_location") == 1, "full-text: special characters are harmless");
            Check(count("facts", "rracot") == 1 && count("tasks_reminders", "rang") == 1, "mid-word substring fallback");
            db.Query("UPDATE tasks_reminders SET content = 'replaced text' WHERE content LIKE 'Note: water%';");
            db.Query("UPDATE sessions SET summary = '' WHERE session_id = ?;", { db.SessionId() });
            db.Query("DELETE FROM facts WHERE fact_key IN ('home_town', 'game', 'lang');");
            Check(count("tasks_reminders", "orange") == 0 && count("tasks_reminders", "replaced") == 1 &&
                  count("sessions", "lighthouse") == 0 && count("facts", "terracotta") == 0 && db.Compact(),
                "search index follows updates and deletes");
        }
        {
            Database scratch; // no schema next to it and none built into a test program
            Check(scratch.Open(":memory:") && scratch.Json("SELECT 1;", {}) == "1", "scratch database opens");
        }
        {
            SessionLog log(100);
            for (int i = 0; i < 150; ++i) log.Add("SYS", "entry " + std::to_string(i));
            const auto kept = log.Filter(L"");
            Check(kept.size() == 100 && kept.front().line.find(L"entry 50") != std::wstring::npos &&
                  kept.back().id == 150, "log keeps the newest entries");
            std::vector<std::thread> writers;
            for (int t = 0; t < 4; ++t) {
                writers.emplace_back([&log] {
                    for (int i = 0; i < 500; ++i) log.Add("VAD", "speech start");
                });
            }
            for (int i = 0; i < 50; ++i) log.Filter(L"speech");
            for (std::thread& writer : writers) writer.join();
            Check(log.Size() == 100 && log.Filter(L"").back().id == 2150, "log is safe across threads");
            log.Clear();
            log.Add("TOOL", "get_weather ok\nPre\xC5\xA1ov");
            log.Add("MUSIC", "play: Now playing");
            const auto hit = log.Filter(L"WEATHER tool");
            Check(hit.size() == 1 && log.Filter(L"weather music").empty() && log.Filter(L"pRE\x0160OV").size() == 1 &&
                  log.Filter(L"   ").size() == 2, "log filter: every word, any case and order");
            const auto marks = SessionLog::Highlights(L"abcabc xyz", L"abc bca YZ");
            Check(marks == std::vector<std::pair<size_t, size_t>>{ { 0, 6 }, { 8, 2 } }, "log highlight offsets");
            const std::wstring copied = SessionLog::ClipboardText(log.Filter(L""));
            Check(copied.size() > 20 && copied[0] == L'[' && copied[3] == L':' && copied[9] == L'.' &&
                  copied.substr(13, 8) == L"] [TOOL]" && copied.find(L"\r\n[") != std::wstring::npos &&
                  copied.find(L"ok Pre") != std::wstring::npos, "log clipboard format");
            const size_t before = SessionLog::Instance().Size();
            tools.Execute("get_current_datetime", "{}");
            Check(SessionLog::Instance().Size() == before + 1 &&
                  !SessionLog::Instance().Filter(L"[tool] get_current_datetime").empty() &&
                  db.SearchMemory("all", "[TOOL]").empty(), "tool calls reach the log, which is not stored");
        }
        {
            const std::vector<TextLine> lines{ { 10, L"first line here" }, { 12, L"the whole middle" }, { 13, L"" },
                { 20, L"last one, partly" }, { 21, L"not selected" } };
            const std::wstring expected = L"line here\r\nthe whole middle\r\n\r\nlast";
            Check(SelectedText(lines, { 10, 6 }, { 20, 4 }) == expected &&
                  SelectedText(lines, { 20, 4 }, { 10, 6 }) == expected, "selection across lines, either direction");
            Check(SelectedText(lines, { 12, 4 }, { 12, 9 }) == L"whole" && SelectedText(lines, { 12, 4 }, { 12, 4 }).empty() &&
                  SelectedText(lines, { 11, 0 }, { 12, 999 }) == L"the whole middle",
                "selection inside a line, empty, and past the ends");
            size_t from = 0, to = 0;
            WordAt(L"get_weather ok, 12 ms", 5, from, to);
            const bool word = from == 0 && to == 11;
            WordAt(L"get_weather ok, 12 ms", 99, from, to);
            Check(word && from == 19 && to == 21, "double-click word");

            // The clipboard is used only when it holds nothing but text, which is put back.
            const int formats = CountClipboardFormats();
            if (formats == 0 || IsClipboardFormatAvailable(CF_UNICODETEXT)) {
                auto read = [] {
                    std::wstring text;
                    if (!OpenClipboard(nullptr)) return text;
                    if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
                        if (const void* p = GlobalLock(data)) {
                            text = static_cast<const wchar_t*>(p);
                            GlobalUnlock(data);
                        }
                    }
                    CloseClipboard();
                    return text;
                };
                const std::wstring before = read();
                Check(CopyToClipboard(nullptr, SelectedText(lines, { 10, 6 }, { 20, 4 })) && read() == expected,
                    "copy puts the exact block on the clipboard");
                if (!before.empty()) CopyToClipboard(nullptr, before);
            } else {
                printf("skip clipboard round trip: the clipboard holds something other than text\n");
            }
        }
        {
            WSADATA wsa{};
            WSAStartup(MAKEWORD(2, 2), &wsa);
            const SOCKET listener = socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            int length = sizeof(address);
            bind(listener, reinterpret_cast<sockaddr*>(&address), length);
            listen(listener, 1);
            getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length);
            std::atomic<bool> got{ false };
            std::thread server([&] { // one line, then silence
                const SOCKET client = accept(listener, nullptr, nullptr);
                char in[2048];
                recv(client, in, sizeof(in), 0);
                const char reply[] = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nfirst\n";
                send(client, reply, sizeof(reply) - 1, 0);
                while (recv(client, in, sizeof(in), 0) > 0) {}
                closesocket(client);
            });
            ServerProcess stalled;
            stalled.Attach(ntohs(address.sin_port));
            std::thread abort([&] {
                for (int i = 0; i < 500 && !got.load(); ++i) Sleep(10);
                Sleep(100);
                stalled.AbortActiveStream();
            });
            const ULONGLONG start = GetTickCount64();
            const int code = stalled.Stream(L"/", "{}", [&](const std::string& line) {
                if (line == "first") got.store(true);
                return true;
            });
            Check(code == 200 && got.load() && GetTickCount64() - start < 5000, "abort frees a stalled stream");
            abort.join();
            server.join();
            closesocket(listener);
            WSACleanup();
        }
        {
            Database scratch;
            scratch.Open(":memory:");
            BuiltinTools wiki(scratch);
            std::vector<std::string> asked;
            std::string search_page = "<html><div class=\"anomaly-modal\">bots use DuckDuckGo too</div></html>";
            wiki.fetch = [&](const wchar_t* host, const std::string& path, int) -> std::string {
                asked.push_back(path);
                if (std::wstring(host) == L"html.duckduckgo.com") return search_page;
                if (path.find("list=search") != std::string::npos) {
                    return "{\"query\":{\"search\":[{\"title\":\"Eiffel Tower\"},{\"title\":\"Broken page\"}]}}";
                }
                if (path != "/api/rest_v1/page/summary/Eiffel_Tower") return "";
                return "{\"title\":\"Eiffel Tower\",\"extract\":\"A tower in Paris, 330 m tall.\","
                       "\"content_urls\":{\"desktop\":{\"page\":\"https://en.wikipedia.org/wiki/Eiffel_Tower\"}}}";
            };
            const char* args = "{\"query\":\"Eiffel Tower height\"}";
            ToolResult r = wiki.Execute("web_search", args);
            Check(r.ok && Has(r.output, "From Wikipedia only") && Has(r.output,
                "1. Eiffel Tower\n   https://en.wikipedia.org/wiki/Eiffel_Tower\n   A tower in Paris, 330 m tall.") &&
                !Has(r.output, "2. "), "challenge page falls back to Wikipedia summaries");
            Check(asked.size() == 4 && Has(asked[1], "srsearch=Eiffel%20Tower%20height"), "Wikipedia search request");
            search_page.clear(); // what a 202 or a failed request looks like to the tool
            Check(wiki.Execute("web_search", args).ok, "failed request falls back to Wikipedia");
            wiki.fetch = [](const wchar_t*, const std::string&, int) { return std::string("not json"); };
            Check(!wiki.Execute("web_search", args).ok, "unreadable fallback is a failure");
        }
        {
            CreateDirectoryA(".cache\\no_schema", nullptr);
            DeleteFileA(".cache\\no_schema\\t.db");
            Database bare;
            Check(!bare.Open(".cache/no_schema/t.db") && Has(bare.LastError(), "schema.sql is missing"),
                "a database without any schema is reported");
        }
        {
            CreateDirectoryA(".cache\\facts_test", nullptr);
            DeleteFileA(".cache\\facts_test\\t.db");
            CopyFileA("memory\\schema.sql", ".cache\\facts_test\\schema.sql", FALSE);
            Database f;
            f.Open(".cache/facts_test/t.db");
            auto one = [&](const std::string& sql) { return f.Json(sql, {}); };
            const char* meta = "SELECT m.category || ',' || m.state FROM fact_meta m JOIN facts f ON f.id = m.fact_id "
                               "WHERE f.fact_key = 'favorite_color';";
            f.SaveFact("favorite_color", "green", 0.7, 0, true);
            const bool candidate = one(meta) == "preference,candidate";
            f.SaveFact("Favorite color", "Green", 0.7, 0, true);
            Check(candidate && one(meta) == "preference,validated" && one("SELECT count(*) FROM facts;") == "1",
                "a repeated guess is validated, not duplicated");
            f.SaveFact("favorite_color", "blue", 1.0, 0, false);
            f.SaveFact("favorite_color", "red", 0.7, 0, true);
            Check(one("SELECT fact_value FROM facts;") == "blue" && one(meta) == "preference,active" &&
                one("SELECT group_concat(fact_value || ':' || state) FROM (SELECT * FROM fact_history ORDER BY id);") ==
                    "green:superseded,red:candidate", "a contradiction keeps history; a guess cannot overwrite");
            Check(f.SearchMemory("facts", "").size() == 3 && ClassifyFact("plan", "tomorrow at noon") == "temporary" &&
                ClassifyFact("birthday", "May 3") == "event", "history is listed with facts; categories");
            const std::string usable = std::string("SELECT count(*) FROM facts f LEFT JOIN fact_meta m ON m.fact_id = f.id "
                "WHERE ") + kUsableFact + ";";
            const std::string id = one("SELECT id FROM facts;");
            const bool before = one(usable) == "1";
            f.SetFactMeta(id, "", "archived");
            Check(before && one(usable) == "0", "archived facts are not given to the model");
            f.DeleteMemoryRow("facts", id);
            Check(one("SELECT count(*) FROM fact_history;") == "0" && one("SELECT count(*) FROM fact_meta;") == "0",
                "deleting a fact deletes its history");
        }
        {
            ExpressiveSpeech voice;
            const std::string long_one = "The sky looks blue because air scatters short wavelengths of sunlight more than long ones.";
            int marked = 0;
            for (int i = 0; i < 12; ++i) marked += voice.Shape(long_one, true) != long_one;
            Check(marked == 2, "discourse markers are rare");
            Check(voice.Shape("However the rain stopped - and the sun is out.", false) ==
                "However, the rain stopped, and the sun is out.", "punctuation pauses");
            ExpressiveSpeech fresh;
            bool untouched = true;
            for (const char* text : { "The file is in C:\\Users and the command is dir.", "It is 15:42 and the date is set.",
                     "Press the button to open the settings of the app - then wait.", "Toto je veta po slovensky - bez zmien." }) {
                for (int i = 0; i < 7; ++i) untouched = untouched && fresh.Shape(text, true) == text;
            }
            Check(untouched, "technical and non-English text is left alone");
        }
        const auto wav = CueWav(600.0f, 800.0f, 1.0f);
        Check(wav.size() > 44 && std::memcmp(wav.data(), "RIFF", 4) == 0, "cue tone");
        const auto rise = ListeningCueWav(true, 1.0f), fall = ListeningCueWav(false, 1.0f);
        auto sample = [](const std::vector<uint8_t>& w, size_t i) {
            return static_cast<int16_t>(w[44 + 2 * i] | (w[45 + 2 * i] << 8));
        };
        int peak = 0;
        for (size_t i = 0; i < (fall.size() - 44) / 2; ++i) peak = (std::max)(peak, std::abs(static_cast<int>(sample(fall, i))));
        Check(rise.size() == 44 + 5512 * 2 && fall.size() == 44 + 11025 * 2 && peak > 4000 && peak < 24000 &&
              sample(fall, 0) == 0 && std::abs(static_cast<int>(sample(fall, 11024))) < 20, "listening cues: 250 and 500 ms, soft");
    }
    Check(Utf8Prefix("a\xC3\xA9z", 2) == "a", "utf-8 safe truncation");
    Check(tools.Execute("memory_manage_task", "{\"action\":\"add\",\"content\":\"feed cat\"}").ok &&
          !tools.Execute("memory_manage_task", "{\"action\":\"update\",\"content\":\"%\",\"status\":\"done\"}").ok,
        "percent is not a wildcard");
    Check(!db.Run("INSERT INTO no_such_table VALUES (1);") && !db.LastError().empty(), "write errors surface");
    Check(BuiltinTools::ParseSearchResults("<a class=\"result__a\" href=\"//x/?uddg=a%zz\">T</a>").find("a%zz") !=
        std::string::npos, "bad hex escape kept");
    Check(tools.Execute("check_online", "{}").output.rfind("online", 0) == 0, "check_online online");
    const ToolResult weather = tools.Execute("get_weather", "{}");
    printf("  %s\n", weather.output.substr(0, 220).c_str());
    Check(weather.ok && Has(weather.output, "London"), "live weather");
    const ToolResult search = tools.Execute("web_search", "{\"query\":\"Eiffel Tower height\"}");
    printf("  %s\n", search.output.substr(0, 400).c_str());
    Check(search.ok && Has(search.output, "http"), "live web search");

    printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
