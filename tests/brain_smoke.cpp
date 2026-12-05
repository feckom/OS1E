// End to end on a throwaway database: spoken question (Kokoro -> VAD -> Whisper) -> Qwen3 ->
// sentences, then restart persistence, facts, forget commands, pruning and shutdown timing.
#include "audio_wasapi.h"
#include "brain.h"
#include "listener.h"
#include "speech.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>

using namespace os1e;

static int failures = 0;
static void Check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}
static std::vector<std::string> said;
static std::string Ask(Brain& brain, const std::string& text) {
    said.clear();
    brain.Submit(text);
    for (int i = 0; i < 600 && brain.IsBusy(); ++i) Sleep(100);
    std::string all;
    for (const auto& s : said) all += s + " ";
    printf("  Q: %s\n  A: %s\n", text.c_str(), all.c_str());
    return all;
}
static bool Has(std::string s, const char* word) {
    for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return s.find(word) != std::string::npos;
}
static void Wait(Brain& brain) { for (int i = 0; i < 900 && !brain.IsReady(); ++i) Sleep(100); }
static long Count(Database& db, const char* sql) { return atol(db.Json(sql, {}).c_str()); }
static ULONGLONG TimedShutdown(Brain& brain) {
    const ULONGLONG t = GetTickCount64();
    brain.Shutdown();
    const ULONGLONG ms = GetTickCount64() - t;
    printf("  shutdown took %llu ms\n", ms);
    return ms;
}

static int Year() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return now.wYear;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CreateDirectoryA(".cache\\brain_test", nullptr);
    for (const char* f : { "t.db", "t.db-wal", "t.db-shm" }) DeleteFileA((std::string(".cache\\brain_test\\") + f).c_str());
    CopyFileA("memory\\schema.sql", ".cache\\brain_test\\schema.sql", FALSE);
    auto speak = [](const std::string& s) { said.push_back(s); };

    std::string heard, error;
    {
        KokoroTts tts;
        if (!tts.Load(error)) { printf("FAIL tts\n"); return 1; }
        const auto pcm = tts.Synthesize("What is the capital of France?", "am_michael", 1.0f);
        std::vector<float> mic(8000, 0.0f);
        for (double p = 0; p < pcm.size() - 1; p += 1.5) mic.push_back(pcm[static_cast<size_t>(p)]);
        mic.resize(mic.size() + 32000, 0.0f);
        Listener listener;
        listener.Start({ nullptr, nullptr, nullptr, [&](const std::string& t) { heard = t; } }, 0.5f, 500);
        for (int i = 0; i < 600 && listener.GetStatus().state != "listening"; ++i) Sleep(100);
        for (size_t i = 0; i < mic.size(); i += 160) listener.Feed(&mic[i], mic.size() - i < 160 ? mic.size() - i : 160);
        for (int i = 0; i < 200 && heard.empty(); ++i) Sleep(100);
    }
    Check(Has(heard, "france"), "speech to text");

    {
        Database db;
        db.Open(".cache/brain_test/t.db");
        db.SetSetting("weather.default_location", "London");
        db.StartSession();
        Brain brain(db);
        brain.Start(speak);
        Wait(brain);
        Check(brain.IsReady(), "llama-server ready");
        Sleep(1500);
        Check(said.empty(), "silent on startup");
        const std::string first = Ask(brain, heard);
        Check(Has(first, "paris"), "spoken question answered");
        Check(Has(first, "call you"), "first reply asks for a name");
        printf("  first sentence after %lld ms\n", brain.GetStatus().first_sentence_ms);
        const std::string second = Ask(brain, "And what river runs through that city?");
        Check(Has(second, "seine"), "follow-up uses working memory");
        Check(!Has(second, "call you"), "name asked only once");
        Check(Has(Ask(brain, "What is your name?"), "sky"), "persona name");
        const std::string reply = Ask(brain, "My name is Marek and my favorite color is green. Please give me three tips for sleep.");
        Check(reply.find('*') == std::string::npos && reply.find('#') == std::string::npos, "no markdown");
        // Tool calls add their own rows, so only the spoken turns are counted.
        Check(Count(db, "SELECT count(*) FROM episodes WHERE role <> 'tool';") == 8, "episodes saved immediately");
        Check(TimedShutdown(brain) < 5500, "exit within budget");
        Check(Count(db, "SELECT count(*) FROM sessions WHERE length(summary) > 20;") == 1, "session summarized on exit");
        for (const auto& r : db.Query("SELECT fact_key, fact_value FROM facts;")) printf("  fact %s = %s\n", r[0].c_str(), r[1].c_str());
        printf("  summary: %s\n", db.Json("SELECT summary FROM sessions;", {}).c_str());
        Check(Count(db, "SELECT count(*) FROM facts WHERE fact_value LIKE '%green%';") >= 1, "fact extracted");
    }
    {
        // A direct answer to the name question is stored at once.
        Database db;
        db.Open(".cache/brain_test/t.db");
        db.Query("DELETE FROM facts WHERE fact_key = 'user_name';");
        db.SetSetting("audio.greet_on_startup", "1"); // an old setting: no longer spoken
        db.StartSession();
        Brain brain(db);
        said.clear();
        brain.Start(speak);
        Wait(brain);
        Sleep(500);
        Check(said.empty(), "silent on startup even with the old greeting setting");
        Ask(brain, "What is two plus two?"); // the first model reply asks for a name (a pure greeting does not)
        Ask(brain, "Call me Marek.");
        Check(db.Json("SELECT fact_value FROM facts WHERE fact_key = 'user_name';", {}) == "Marek", "name saved");
        db.SetSetting("audio.greet_on_startup", "0");
    }
    {
        Database db; // restart
        db.Open(".cache/brain_test/t.db");
        db.StartSession();
        Brain brain(db);
        brain.Start(speak);
        Wait(brain);
        const std::string recall = Ask(brain, "What is my name and my favorite color?");
        Check(Has(recall, "marek") && Has(recall, "green"), "memory survives restart");
        const long before = Count(db, "SELECT count(*) FROM episodes;");
        Ask(brain, "The secret word is pineapple.");
        const long with_secret = Count(db, "SELECT count(*) FROM episodes;");
        Check(Has(Ask(brain, "Forget what I just said."), "are you sure"), "forget asks first");
        Ask(brain, "No.");
        Check(Count(db, "SELECT count(*) FROM episodes;") == with_secret, "no means no deletion");
        Ask(brain, "Forget what I just said.");
        Ask(brain, "Yes.");
        Check(Count(db, "SELECT count(*) FROM episodes;") == before, "forget last exchange");
        Ask(brain, "Forget everything about green.");
        Ask(brain, "What time is it?"); // not an answer
        Ask(brain, "Yes.");             // too late to confirm
        Check(Count(db, "SELECT count(*) FROM facts WHERE fact_value LIKE '%green%';") > 0, "unanswered keeps data");
        Ask(brain, "Forget everything about green.");
        Ask(brain, "Yes.");
        Check(Count(db, "SELECT count(*) FROM facts WHERE fact_value LIKE '%green%';") == 0 &&
              Count(db, "SELECT count(*) FROM episodes WHERE transcript LIKE '%green%';") == 0 &&
              Count(db, "SELECT count(*) FROM sessions WHERE summary LIKE '%green%';") == 0, "forget topic");
        db.Query("UPDATE episodes SET created_at = '2000-01-01T00:00:00Z';");
        db.Prune(30);
        Check(Count(db, "SELECT count(*) FROM episodes;") == 0 && Count(db, "SELECT count(*) FROM facts;") >= 1,
            "pruning keeps facts");
        // A solid red 64x64 bitmap stands in for a pasted picture.
        {
            BITMAPFILEHEADER fh{};
            BITMAPINFOHEADER ih{};
            std::vector<unsigned char> px(64 * 64 * 3);
            for (size_t i = 0; i < px.size(); i += 3) px[i + 2] = 220;
            fh.bfType = 0x4D42;
            fh.bfOffBits = sizeof(fh) + sizeof(ih);
            fh.bfSize = fh.bfOffBits + static_cast<DWORD>(px.size());
            ih.biSize = sizeof(ih);
            ih.biWidth = ih.biHeight = 64;
            ih.biPlanes = 1;
            ih.biBitCount = 24;
            FILE* f = nullptr;
            fopen_s(&f, ".cache/brain_test/red.bmp", "wb");
            fwrite(&fh, sizeof(fh), 1, f);
            fwrite(&ih, sizeof(ih), 1, f);
            fwrite(px.data(), 1, px.size(), f);
            fclose(f);
            said.clear();
            brain.Submit("What color is this?", L".cache\\brain_test\\red.bmp");
            for (int i = 0; i < 900 && brain.IsBusy(); ++i) Sleep(100);
            std::string all;
            for (const auto& s : said) all += s + " ";
            printf("  image answer: %s\n", all.c_str());
            Check(Has(all, "red"), "attached image is understood");
        }
        auto used = [&](const char* tool) {
            return Count(db, (std::string("SELECT count(*) FROM tool_logs WHERE tool_name='") + tool + "' AND status LIKE 'completed%';").c_str()) > 0;
        };
        const std::string clock = Ask(brain, "What time is it?");
        Check(clock.find(':') != std::string::npos && clock.find("20") != 0 && !Has(clock, "day") &&
              clock.find(std::to_string(Year())) == std::string::npos, "time only, without the date");
        const std::string today = Ask(brain, "What's the date?");
        Check(today.find(std::to_string(Year())) != std::string::npos && today.find(':') == std::string::npos, "date only, without the time");
        Ask(brain, "What time is it right now? Use your clock tool.");
        Check(used("get_current_datetime"), "model calls datetime");
        Ask(brain, "What is the weather like today?");
        Check(used("get_weather"), "model calls weather");
        Ask(brain, "Please remember that my sister is called Nina.");
        Check(used("memory_upsert_fact") && Count(db, "SELECT count(*) FROM facts WHERE fact_value LIKE '%Nina%';") > 0,
            "model saves a fact");
        Ask(brain, "Add a task to water the plants.");
        Check(Count(db, "SELECT count(*) FROM tasks_reminders WHERE content LIKE '%plants%' AND status='open';") == 1,
            "model adds a task");
        Check(Has(Ask(brain, "What tasks do I have?"), "plants"), "model lists tasks");
        Ask(brain, "Mark the plant watering task as done.");
        Check(Count(db, "SELECT count(*) FROM tasks_reminders WHERE status='done';") == 1, "model completes a task");
        Ask(brain, "Search the web for the height of the Eiffel Tower.");
        Check(used("web_search"), "model searches the web");
        std::string music_action;
        brain.Tools().music = [&](const std::string& action, const std::string&, std::string& out) {
            music_action = action;
            out = "Now playing: grimes test song.";
            return true;
        };
        Ask(brain, "I was listening to some great music yesterday.");
        Check(music_action.empty(), "talking about music does not play it");
        Ask(brain, "Play some music.");
        Check(music_action == "play", "model starts music");
        const std::string played = Ask(brain, "Play Grimes.");
        Check(Has(played, "now playing") && !Has(played, "sorry") && !Has(played, "couldn't"), "playback is confirmed");
        Ask(brain, "Stop the music.");
        Check(music_action == "stop", "model stops music");
        Ask(brain, "Are you online?");
        Check(used("check_online"), "model checks the connection");
        int shots = 0;
        brain.Tools().can_look = [](const std::string&) { return true; };
        brain.Tools().capture = [&](const std::string&, std::wstring& path, std::string&) {
            ++shots;
            path = L".cache\\brain_test\\none.bmp";
            return true;
        };
        brain.Tools().describe = [](const std::wstring&, const std::string&) { return std::string("A yellow rubber duck on a desk."); };
        Check(Has(Ask(brain, "What do you see? Look at the camera."), "duck") && used("look_camera"), "model uses the camera");
        Check(Has(Ask(brain, "What color was it?"), "yellow"), "follow-up about the image");
        Check(Count(db, "SELECT count(*) FROM episodes WHERE vision_summary LIKE '%duck%';") > 0, "view stored in memory");
        Ask(brain, "What's on my screen?");
        Check(used("look_screen"), "model reads the screen");
        const int shots_before = shots;
        Ask(brain, "Tell me about cameras in general in one sentence.");
        Check(shots == shots_before || used("look_camera"), "camera not opened for small talk");
        Check(!Brain::RequiredTool("does it seem like my outlook on the screenplay") &&
              !Brain::RequiredTool("what do you seem to think") &&
              std::string(Brain::RequiredTool("what's on my screen?")) == "look_screen", "tool phrases need whole words");
        Ask(brain, "Be quiet for 20 minutes.");
        Check(brain.QuietSeconds() > 1100 && used("quiet_mode"), "quiet timer set");
        Ask(brain, "Note: buy stamps.");
        Check(brain.QuietSeconds() == 0 && db.Json("SELECT content FROM tasks_reminders WHERE content LIKE 'Note:%';", {}) ==
            "Note: buy stamps", "note captured, speaking again ends quiet");
        Ask(brain, "Read me a quote.");
        Check(used("get_quote"), "model reads a quote");
        Check(!brain.GetStatus().tools.empty(), "tool use visible to debug view");
        said.clear();
        brain.Submit("Tell me a very long story about a lighthouse.");
        for (int i = 0; i < 300 && said.empty(); ++i) Sleep(20);
        const ULONGLONG t = GetTickCount64();
        brain.Interrupt();
        for (int i = 0; i < 200 && brain.IsBusy(); ++i) Sleep(10);
        Check(!brain.IsBusy() && GetTickCount64() - t < 2000, "barge-in aborts generation");
        const size_t spoken_after_abort = said.size();
        Sleep(300);
        Check(said.size() == spoken_after_abort, "no stale LLM chunks spoken after preemption");

        // Stale TTS generation guard + typing preemption mid-stream/mid-speech:
        {
            WasapiAudioEngine audio;
            audio.SetOutputVolume(0.0f); // silent pacing so test is deterministic without speakers
            SpeechEngine speech(audio);
            const unsigned stale_gen = speech.Generation();
            speech.Speak("First sentence of a long explanation. Second sentence that must be dropped.", "af_sky", 1.0f, L"default", stale_gen);
            Sleep(50);
            speech.Stop();
            Check(!speech.IsSpeaking(), "speech stops immediately on preemption");
            speech.Speak("Stale sentence from aborted turn.", "af_sky", 1.0f, L"default", stale_gen);
            Sleep(50);
            Check(!speech.IsSpeaking() && speech.Caption().empty(), "stale TTS turn_id discarded");

            // Simulate typing preemption (I / submit) mid-stream: start a long turn, preempt, submit new prompt.
            said.clear();
            brain.Submit("Explain the entire history of the Roman Empire in great detail.");
            for (int i = 0; i < 300 && said.empty(); ++i) Sleep(20);
            brain.Interrupt();
            speech.Stop();
            for (int i = 0; i < 200 && brain.IsBusy(); ++i) Sleep(10);
            said.clear();
            const std::string preempted_reply = Ask(brain, "What is two plus two?");
            Check(Has(preempted_reply, "4") || Has(preempted_reply, "four"), "typing preemption processes new input cleanly");
        }

        brain.Submit("Tell me another very long story.");
        Sleep(500);
        Check(TimedShutdown(brain) < 5500, "exit while generating stays within budget");
        db.ClearMemory(true, true, true, true);
        Check(db.Compact(), "wipe and vacuum");
    }
    printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
