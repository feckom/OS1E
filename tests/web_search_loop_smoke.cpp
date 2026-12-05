// Offline mock test for the web_search tool-call loop and empty lookup promise recovery.
#include <fstream>
#include <iterator>
#include "../src/log.h"
#include "brain.h"
#include "../src/ambient.h"
#include "../src/model_text.h"
#include <atomic>
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace os1e;

static int failures = 0;
static void Check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

static bool Has(std::string s, const char* needle) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s.find(needle) != std::string::npos;
}

static std::string Ask(Brain& brain, std::vector<std::string>& said, const std::string& text) {
    said.clear();
    brain.Submit(text);
    for (int i = 0; i < 200 && brain.IsBusy(); ++i) Sleep(25);
    std::string all;
    for (const auto& s : said) all += (all.empty() ? "" : " ") + s;
    printf("  Q: %s\n  A: %s\n", text.c_str(), all.c_str());
    return all;
}

static const char* kMockDdgHtml =
    "<a class=\"result__a\" href=\"https://en.wikipedia.org/wiki/Elon_Musk\">Elon Musk - Wikipedia</a>"
    "<a class=\"result__snippet\">Elon Reeve Musk (born June 28, 1971) is a businessman. Age 55.</a>";

// Waits for the turn to end.
static void Settle(Brain& brain) {
    for (int i = 0; i < 200 && brain.IsBusy(); ++i) Sleep(25);
}

static void TestContinue() {
    Database db;
    db.Open(".cache/web_search_test/t.db");
    db.SetSetting("audio.greet_on_startup", "0");
    db.StartSession();
    Brain brain(db);
    std::string last_body;
    std::atomic<bool> slow{ true };
    brain.mock_stream = [&](const std::string& body, const std::function<bool(const std::string&)>& on_line) -> int {
        last_body = body;
        for (int i = 0; slow && i < 20; ++i) {
            Sleep(25);
            if (!on_line("")) return 0;
        }
        on_line("data: {\"choices\":[{\"delta\":{\"content\":\"Sure thing.\"}}]}");
        return 200;
    };
    brain.Start([](const std::string&) {});
    bool merged = false;
    brain.Submit("zebra crossing and");
    Sleep(200);
    slow = false;
    brain.Continue("the giraffe", merged);
    Settle(brain);
    const auto rows = db.Query("SELECT transcript FROM episodes WHERE role = 'user' AND session_id = ?;", { db.SessionId() });
    Check(merged && last_body.find("zebra crossing and the giraffe") != std::string::npos && rows.size() == 1,
        "going on talking joins both parts into one request, stored once");
    brain.Submit("note: buy oat milk");
    Settle(brain);
    brain.Continue("thanks", merged);
    Settle(brain);
    Check(!merged, "a turn that already did something is not continued");
    brain.Submit("tell me a story");
    brain.Interrupt();
    brain.Continue("hello", merged);
    Settle(brain);
    Check(!merged, "a stopped request is not continued");
    db.ClearMemory(true, false, false, false);
    Check(db.Run("INSERT INTO episodes (session_id, role, transcript) VALUES (?1, 'user', 'x');", { db.SessionId() }),
        "episodes are still stored after all sessions are cleared");
    db.DeleteMemoryRow("sessions", db.SessionId());
    db.DeleteOlderThan("sessions", 0);
    Check(db.Run("INSERT INTO episodes (session_id, role, transcript) VALUES (?1, 'user', 'x');", { db.SessionId() }),
        "and after the running session is deleted");
}

// A tool-call tag split between pieces, and a gap in the tool-call indexes.
static void TestOddStreams() {
    Database db;
    db.Open(".cache/web_search_test/t.db");
    db.StartSession();
    Brain brain(db);
    int mode = 0, rounds = 0;
    std::string last_body;
    brain.mock_stream = [&](const std::string& body, const std::function<bool(const std::string&)>& on_line) -> int {
        last_body = body;
        auto say = [&](const char* text) {
            on_line(std::string("data: {\"choices\":[{\"delta\":{\"content\":\"") + text + "\"}}]}");
        };
        if (mode == 0) {
            say("<tool_");
            say("call> not json </tool_call>");
        } else if (++rounds == 1) {
            on_line("data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":2,\"id\":\"t\",\"function\":"
                "{\"name\":\"get_current_datetime\",\"arguments\":\"{}\"}}]}}]}");
        } else {
            say("Done.");
        }
        return 200;
    };
    std::vector<std::string> said;
    brain.Start([&](const std::string& s) { said.push_back(s); });
    for (int i = 0; i < 100 && !brain.IsReady(); ++i) Sleep(20);
    const std::string broken = Ask(brain, said, "Tell me about owls.");
    Check(broken.find("<tool") == std::string::npos && Has(broken, "could not generate"),
        "a split, unusable tool call is not spoken");
    mode = 1;
    Ask(brain, said, "Tell me about crows.");
    Check(last_body.find("\"name\":\"\"") == std::string::npos, "a skipped tool-call index runs nothing");
}

static void TestToolsBlock() {
    const std::string raw = "<tools> {\"name\": \"lookcamera\"} </tools> The image is red.";
    bool whole = true;
    for (size_t step : { size_t(1), size_t(5), raw.size() }) {
        ThinkFilter filter;
        std::string out;
        bool drop = false;
        for (size_t i = 0; i < raw.size(); i += step) out += filter.Feed(raw.substr(i, step), drop);
        out += filter.Finish();
        whole = whole && out == " The image is red.";
    }
    Check(IsBareToolName("look_camera") && IsBareToolName(" web_search().") && !IsBareToolName("Look at the camera.") &&
        !IsBareToolName("red"), "a bare tool name is recognised");
    Check(whole && StripModelTags(raw) == " The image is red.", "an echoed <tools> block is never spoken");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CreateDirectoryA(".cache\\web_search_test", nullptr);
    for (const char* f : { "t.db", "t.db-wal", "t.db-shm" }) {
        DeleteFileA((std::string(".cache\\web_search_test\\") + f).c_str());
    }
    CopyFileA("memory\\schema.sql", ".cache\\web_search_test\\schema.sql", FALSE);

    TestToolsBlock();
    TestContinue();
    TestOddStreams();
    for (const char* f : { "t.db", "t.db-wal", "t.db-shm" }) {
        DeleteFileA((std::string(".cache\\web_search_test\\") + f).c_str());
    }

    // 1. RequiredTool checks.
    const char* req_elon = Brain::RequiredTool("how old is elon musk?");
    Check(req_elon && std::string(req_elon) == "web_search", "RequiredTool maps 'how old is elon musk?' to web_search");
    Check(Brain::RequiredTool("how old am i?") == nullptr, "RequiredTool does not force web_search for 'how old am i?'");
    Check(Brain::IsLookupPromise("I'll look up the current age of Elon Musk for you."), "IsLookupPromise detects empty lookup promise");
    Check(!Brain::IsLookupPromise("Elon Musk is 55 years old."), "IsLookupPromise ignores concrete answers");

    // 2. Empty "I'll look up..." promise recovery -> web_search -> follow-up LLM turn -> concrete answer.
    {
        Database db;
        db.Open(".cache/web_search_test/t.db");
        db.SetSetting("audio.greet_on_startup", "0");
        db.Query("INSERT INTO facts (fact_key, fact_value, confidence) VALUES ('user_name', 'Alex', 1.0);");
        db.StartSession();

        Brain brain(db);
        int fetch_calls = 0;
        brain.Tools().fetch = [&](const wchar_t*, const std::string&, int) -> std::string {
            ++fetch_calls;
            return kMockDdgHtml;
        };

        int llm_rounds = 0;
        bool saw_tool_result_in_followup = false;
        brain.mock_stream = [&](const std::string& body, const std::function<bool(const std::string&)>& on_line) -> int {
            ++llm_rounds;
            if (llm_rounds == 1) {
                // Simulate Qwen3 emitting an empty promise with NO tool_calls.
                on_line("data: {\"choices\":[{\"delta\":{\"content\":\"I'll look up the current age of Elon Musk for you.\"}}]}");
                on_line("data: [DONE]");
                return 200;
            }
            // Follow-up round must receive the web_search tool result.
            if (body.find("June 28, 1971") != std::string::npos && body.find("\"role\":\"tool\"") != std::string::npos) {
                saw_tool_result_in_followup = true;
            }
            on_line("data: {\"choices\":[{\"delta\":{\"content\":\"Elon Musk is 55 years old, born on June 28, 1971.\"}}]}");
            on_line("data: [DONE]");
            return 200;
        };

        std::vector<std::string> said;
        brain.Start([&](const std::string& s) { said.push_back(s); });
        for (int i = 0; i < 100 && !brain.IsReady(); ++i) Sleep(20);

        const std::string reply = Ask(brain, said, "How old is Elon Musk?");
        const auto status = brain.GetStatus();
        Check(fetch_calls == 1, "web_search fetch actually invoked");
        Check(llm_rounds == 2, "follow-up LLM turn executed after web_search");
        Check(saw_tool_result_in_followup, "web_search result fed back into Qwen3");
        Check(!status.tools.empty() && status.tools.back().find("web_search ok") != std::string::npos,
              "web_search logged in Last tool calls");
        Check(Has(reply, "55") && !Has(reply, "i'll look up"),
              "concrete answer spoken instead of empty lookup promise");
        brain.Shutdown();
    }

    // 3. Inline <tool_call>...</tool_call> fallback parsing.
    {
        Database db;
        db.Open(".cache/web_search_test/t.db");
        db.StartSession();

        Brain brain(db);
        int fetch_calls = 0;
        brain.Tools().fetch = [&](const wchar_t*, const std::string&, int) -> std::string {
            ++fetch_calls;
            return kMockDdgHtml;
        };

        int llm_rounds = 0;
        brain.mock_stream = [&](const std::string& body, const std::function<bool(const std::string&)>& on_line) -> int {
            ++llm_rounds;
            if (llm_rounds == 1) {
                on_line("data: {\"choices\":[{\"delta\":{\"content\":\"<tool_call>{\\\"name\\\":\\\"web_search\\\",\\\"arguments\\\":{\\\"query\\\":\\\"Elon Musk age\\\"}}</tool_call>\"}}]}");
                on_line("data: [DONE]");
                return 200;
            }
            (void)body;
            on_line("data: {\"choices\":[{\"delta\":{\"content\":\"Elon Musk is 55 years old.\"}}]}");
            on_line("data: [DONE]");
            return 200;
        };

        std::vector<std::string> said;
        brain.Start([&](const std::string& s) { said.push_back(s); });
        for (int i = 0; i < 100 && !brain.IsReady(); ++i) Sleep(20);

        const std::string reply = Ask(brain, said, "How old is Elon Musk?");
        const auto status = brain.GetStatus();
        Check(fetch_calls == 1, "inline <tool_call> invokes web_search");
        Check(!status.tools.empty() && status.tools.back().find("web_search ok") != std::string::npos,
              "inline <tool_call> logged in Last tool calls");
        Check(Has(reply, "55") && reply.find("tool_call") == std::string::npos,
              "inline <tool_call> speaks concrete answer without raw tags");
        brain.Shutdown();
    }

    // 4. Graceful handling when web_search fails / is offline.
    {
        Database db;
        db.Open(".cache/web_search_test/t.db");
        db.StartSession();

        Brain brain(db);
        brain.Tools().fetch = [](const wchar_t*, const std::string&, int) -> std::string {
            return ""; // simulate offline / timeout
        };

        int llm_rounds = 0;
        brain.mock_stream = [&](const std::string&, const std::function<bool(const std::string&)>& on_line) -> int {
            ++llm_rounds;
            if (llm_rounds == 1) {
                on_line("data: {\"choices\":[{\"delta\":{\"content\":\"I'll look up the current age of Elon Musk for you.\"}}]}");
                on_line("data: [DONE]");
                return 200;
            }
            on_line("data: {\"choices\":[{\"delta\":{\"content\":\"Sorry, I couldn't look that up because web search failed.\"}}]}");
            on_line("data: [DONE]");
            return 200;
        };

        std::vector<std::string> said;
        brain.Start([&](const std::string& s) { said.push_back(s); });
        for (int i = 0; i < 100 && !brain.IsReady(); ++i) Sleep(20);

        const std::string reply = Ask(brain, said, "How old is Elon Musk?");
        const auto status = brain.GetStatus();
        Check(!status.tools.empty() && status.tools.back().find("web_search FAILED") != std::string::npos,
              "failed web_search logged in Last tool calls");
        Check(!Has(reply, "i'll look up") && (Has(reply, "couldn't") || Has(reply, "failed") || Has(reply, "could not")),
              "failed lookup states failure directly instead of hanging on promise");
        brain.Shutdown();
    }

    // 5. A tool call without an id gets one; "forget that" after a failed save deletes nothing older.
    {
        Database db;
        db.Open(".cache/web_search_test/t.db");
        db.StartSession();
        Brain brain(db);
        brain.Tools().fetch = [](const wchar_t*, const std::string&, int) -> std::string { return kMockDdgHtml; };
        int llm_rounds = 0;
        bool named = false;
        brain.mock_stream = [&](const std::string& body, const std::function<bool(const std::string&)>& on_line) -> int {
            if (++llm_rounds == 1) {
                on_line("data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"name\":\"web_search\",\"arguments\":\"{\\\"query\\\":\\\"x\\\"}\"}}]}}]}");
                return 200;
            }
            named = named || (body.find("\"tool_call_id\":\"call_0\"") != std::string::npos &&
                body.find("\"tool_call_id\":\"\"") == std::string::npos);
            on_line("data: {\"choices\":[{\"delta\":{\"content\":\"Done.\"}}]}");
            return 200;
        };
        std::vector<std::string> said;
        brain.Start([&](const std::string& s) { said.push_back(s); });
        for (int i = 0; i < 100 && !brain.IsReady(); ++i) Sleep(20);
        Ask(brain, said, "How old is Elon Musk?");
        Check(named, "tool call without id gets a fallback id");

        const auto stored = db.Query("SELECT min(id) FROM episodes;");
        db.Query("INSERT INTO facts (fact_key, fact_value, source_episode_id) VALUES ('keep_me', 'yes', ?);", { stored[0][0] });
        db.Query("CREATE TRIGGER refuse_save BEFORE INSERT ON episodes BEGIN SELECT RAISE(ABORT, 'full'); END;");
        Ask(brain, said, "Tell me something.");
        db.Query("DROP TRIGGER refuse_save;");
        Ask(brain, said, "Forget that.");
        const std::string reply = Ask(brain, said, "Yes");
        Check(Has(reply, "forgotten") &&
              db.Query("SELECT count(*) FROM facts WHERE fact_key = 'keep_me';")[0][0] == "1" &&
              db.Query("SELECT count(*) FROM episodes WHERE id = ?;", { stored[0][0] })[0][0] == "1",
            "forget after a failed save keeps older memory");
        brain.Shutdown();
    }

    // 6. A started track is confirmed from the tool result; a failed one is left to the model.
    for (const bool works : { true, false }) {
        Database db;
        db.Open(".cache/web_search_test/t.db");
        db.StartSession();
        Brain brain(db);
        brain.Tools().music = [works](const std::string&, const std::string&, std::string& out) {
            out = works ? "Now playing: grimes test tone." : "No track matches polka.";
            return works;
        };
        int llm_rounds = 0;
        brain.mock_stream = [&](const std::string&, const std::function<bool(const std::string&)>& on_line) -> int {
            if (++llm_rounds == 1) {
                on_line("data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"m\",\"function\":{\"name\":\"music_control\",\"arguments\":\"{\\\"action\\\":\\\"play\\\"}\"}}]}}]}");
                return 200;
            }
            on_line("data: {\"choices\":[{\"delta\":{\"content\":\"I'm sorry, but I couldn't play it.\"}}]}");
            return 200;
        };
        std::vector<std::string> said;
        brain.Start([&](const std::string& s) { said.push_back(s); });
        for (int i = 0; i < 100 && !brain.IsReady(); ++i) Sleep(20);
        const std::string reply = Ask(brain, said, "Play grimes.");
        if (works) Check(Has(reply, "now playing: grimes test tone") && !Has(reply, "sorry"), "started track is confirmed");
        else Check(Has(reply, "couldn't") && llm_rounds == 2, "failed playback still reaches the model");
        brain.Shutdown();
    }

    // 7. Snapshot requests are carried out, not chatted about. Run from a scratch folder, so
    // memory/snapshots/ there is written and never the real one.
    {
        Database db;
        db.Open(".cache/web_search_test/t.db");
        db.StartSession();
        Brain brain(db);
        int llm_rounds = 0;
        brain.mock_stream = [&](const std::string&, const std::function<bool(const std::string&)>&) -> int {
            ++llm_rounds;
            return 200;
        };
        std::vector<std::string> said;
        brain.Start([&](const std::string& s) { said.push_back(s); });
        for (int i = 0; i < 100 && !brain.IsReady(); ++i) Sleep(20);
        char home[MAX_PATH]{};
        GetCurrentDirectoryA(MAX_PATH, home);
        CreateDirectoryA(".cache\\snapshot_cmd", nullptr);
        CreateDirectoryA(".cache\\snapshot_cmd\\memory", nullptr);
        SetCurrentDirectoryA(".cache\\snapshot_cmd");
        auto snapshots = [] {
            int count = 0;
            WIN32_FIND_DATAA found{};
            const HANDLE find = FindFirstFileA("memory\\snapshots\\*.zip", &found);
            if (find == INVALID_HANDLE_VALUE) return count;
            do {
                ++count;
            } while (FindNextFileA(find, &found));
            FindClose(find);
            return count;
        };
        bool all = true;
        for (const char* text : { "backup memory", "Make a memory snapshot.", "uh make memory backup.",
                 "Ahh... backup memory.", "Can you create a memory backup, please?", "save memory snapshot",
                 "snapshot memory" }) {
            const int before = snapshots();
            const std::string reply = Ask(brain, said, text);
            all = all && snapshots() == before + 1 && Has(reply, "memory snapshot saved at ");
        }
        SetCurrentDirectoryA(home);
        Check(all && llm_rounds == 0, "every snapshot phrasing creates one and confirms it");
        Check(ParseCommand("I made a memory backup yesterday").kind == Command::None &&
              ParseCommand("Don't back up memory").kind == Command::None, "talk about backups does nothing");
        brain.Shutdown();
    }

    // 8. Looking: spoken directly as "I see: ...", without echo, repetition or a second model round.
    {
        ThinkFilter filter;
        bool drop = false, dropped = false;
        std::string shown;
        for (const char* piece : { "Hi <th", "ink>secret</thi", "nk> there. ", "a < b" }) shown += filter.Feed(piece, drop);
        shown += filter.Finish();
        Check(shown == "Hi  there. a < b", "split think tags are removed");
        filter.Feed("more reasoning</think>", dropped);
        Check(dropped && Brain::CleanForSpeech("reasoning</think> Hello.") == "Hello." &&
              Brain::CleanForSpeech("<tool_call>{}</tool_call>Fine.") == "Fine.", "stray and left-over tags are removed");
        Check(IsGenericLook("What do you see? Look at the camera.") && IsGenericLook("what's on my screen") &&
              !IsGenericLook("What do you see on the mug?") && !IsGenericLook("what am I holding"), "generic look questions");

        Database db;
        db.Open(".cache/web_search_test/t.db");
        db.StartSession();
        Brain brain(db);
        brain.Tools().can_look = [](const std::string&) { return true; };
        brain.Tools().capture = [](const std::string&, std::wstring& path, std::string&) {
            path = L".cache\\web_search_test\\none.bmp";
            return true;
        };
        int rounds = 0;
        bool loop = false;
        brain.mock_stream = [&](const std::string&, const std::function<bool(const std::string&)>& on_line) -> int {
            ++rounds;
            if (!loop) {
                on_line("data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"v\",\"function\":{\"name\":\"look_camera\",\"arguments\":\"{}\"}}]}}]}");
                return 200;
            }
            for (int i = 0; i < 50; ++i) {
                if (!on_line("data: {\"choices\":[{\"delta\":{\"content\":\"The duck is yellow. \"}}]}")) return 200;
            }
            rounds = 1000; // never stopped
            return 200;
        };
        std::vector<std::string> said;
        TraceFile::Instance().Open(L".cache\\web_search_test\\trace.txt");
        brain.Start([&](const std::string& s) { said.push_back(s); });
        // After Start, which installs the real one.
        brain.Tools().describe = [](const std::wstring&, const std::string&) {
            return std::string("What do you see? A yellow duck on a desk. What do you see? A yellow duck on a desk. </think>"
                               "A yellow duck on a desk. A lamp.");
        };
        for (int i = 0; i < 100 && !brain.IsReady(); ++i) Sleep(20);
        const std::string seen = Ask(brain, said, "What do you see?");
        {
            TraceFile::Instance().Close();
            std::ifstream file(".cache\\web_search_test\\trace.txt");
            const std::string trace((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            bool all = true;
            for (const char* part : { "payload: {\"messages\"", "raw output:", "after <think>/<tools> filtering:",
                     "tool call look_camera", "look_camera full result:", "camera image", "reply: " }) {
                if (trace.find(part) == std::string::npos) { printf("  missing: %s\n", part); all = false; }
            }
            Check(all, "debug log records the model communication");
        }
        Check(Has(seen, "i see: ") && !Has(seen, "what do you see?") && !Has(seen, "think") && Has(seen, "a lamp.") &&
              seen.find("yellow duck") == seen.rfind("yellow duck") && rounds == 1, "look answer is spoken once as I see");
        loop = true;
        rounds = 0;
        const std::string again = Ask(brain, said, "Tell me about ducks.");
        Check(rounds == 1 && again.find("duck is yellow") == again.rfind("duck is yellow"), "a repeating reply is cut off");
        brain.mock_stream = [](const std::string&, const std::function<bool(const std::string&)>& on_line) -> int {
            for (int i = 0; i < 50 && on_line("data: {\"choices\":[{\"delta\":{\"content\":\"Yes. \"}}]}"); ++i) {}
            return 200;
        };
        const std::string yes = Ask(brain, said, "Are ducks birds?");
        Check(yes.find("yes") == yes.rfind("yes") && yes.find("Yes.") == yes.rfind("Yes."), "a short sentence repeated in a row is cut off");
        brain.Shutdown();
    }

    // 9. A slow tool says so once; an interrupted one is cancelled and nothing more is said.
    {
        Database db;
        db.Open(".cache/web_search_test/t.db");
        db.StartSession();
        Brain brain(db);
        brain.progress_after_ms = 100;
        static std::atomic<int> delay{ 600 }; // static: an abandoned request may outlive the block
        brain.Tools().fetch = [](const wchar_t*, const std::string&, int) -> std::string {
            Sleep(delay.load());
            return kMockDdgHtml;
        };
        int rounds = 0;
        brain.mock_stream = [&](const std::string&, const std::function<bool(const std::string&)>& on_line) -> int {
            if (++rounds % 2) {
                on_line("data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"s\",\"function\":{\"name\":\"web_search\",\"arguments\":\"{\\\"query\\\":\\\"x\\\"}\"}}]}}]}");
            } else {
                on_line("data: {\"choices\":[{\"delta\":{\"content\":\"Found it.\"}}]}");
            }
            return 200;
        };
        std::vector<std::string> said;
        brain.Start([&](const std::string& s) { said.push_back(s); });
        for (int i = 0; i < 100 && !brain.IsReady(); ++i) Sleep(20);
        const std::string slow = Ask(brain, said, "Search the web for ducks.");
        Check(Has(slow, "still searching.") && Has(slow, "found it"), "a slow tool gets a short status");
        delay = 8000;
        said.clear();
        brain.Submit("Search the web for geese.");
        Sleep(500);
        const ULONGLONG start = GetTickCount64();
        brain.Interrupt();
        for (int i = 0; i < 200 && brain.IsBusy(); ++i) Sleep(20);
        const size_t count = said.size();
        Sleep(300);
        Check(!brain.IsBusy() && GetTickCount64() - start < 2000 && said.size() == count &&
              db.Query("SELECT status FROM tool_logs ORDER BY id DESC LIMIT 1;")[0][0] == "cancelled",
            "an interrupted tool is abandoned and recorded as cancelled");
        brain.Shutdown();
    }

    printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
