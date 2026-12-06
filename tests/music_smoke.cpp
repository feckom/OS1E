// Plays a generated tone (very quietly) and checks control, ducking ramps and the empty folder.
#include "music.h"
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <fstream>

using os1e::MusicPlayer;

static int failures = 0;
static void Check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

static void WriteTone(const char* path) {
    const unsigned rate = 48000, samples = rate * 6, bytes = samples * 2;
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](unsigned v) { f.write(reinterpret_cast<char*>(&v), 4); };
    auto u16 = [&](unsigned short v) { f.write(reinterpret_cast<char*>(&v), 2); };
    f << "RIFF"; u32(36 + bytes); f << "WAVEfmt "; u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    f << "data"; u32(bytes);
    for (unsigned i = 0; i < samples; ++i) u16(static_cast<unsigned short>(static_cast<short>(16000 * std::sin(i * 0.0576))));
}

#include "../src/ambient.h"
#include "../src/cue_player.h"

int main() {
    {
        os1e::BeatAnalyzer analyzer; // a 60 Hz kick twice a second is 120 BPM
        for (int i = 0; i < 48000 * 8; ++i) {
            const int at = i % 24000;
            analyzer.Add(at < 4800 ? 0.8f * std::sin(at * 0.007854f) * (1.0f - at / 4800.0f) : 0.0f);
        }
        const float bpm = analyzer.Levels().bpm;
        Check(bpm > 114.0f && bpm < 126.0f, "beat tempo");
    }
    CreateDirectoryA(".cache\\music_test", nullptr);
    DeleteFileA(".cache\\music_test\\calm_test_tone.wav");
    DeleteFileA(".cache\\music_test\\grimes_test_tone.wav");
    std::atomic<bool> duck{ false };
    MusicPlayer player;
    player.Start([&] { return duck.load(); }, [] { return 0.02f; }, L".cache\\music_test");
    std::string out;
    Check(!player.Control("play", "", out) && out.rfind("empty", 0) == 0, "empty folder reports empty");
    WriteTone(".cache\\music_test\\calm_test_tone.wav");
    Check(!player.Control("play", "polka", out), "unmatched query");
    Check(player.Control("play", "calm", out) && out == "Now playing: calm test tone.", "play by name");
    Check(player.Control("play", "", out) && out == "Now playing: calm test tone.", "play without a query names the track");
    WriteTone(".cache\\music_test\\grimes_test_tone.wav");
    Check(player.Control("play", "Grimes", out) && out == "Now playing: grimes test tone.", "play Grimes names the track");
    player.Control("shuffle_off", "", out); // the second file by name is then not first in the list
    Check(player.Control("play", "Grimes", out) && out == "Now playing: grimes test tone.", "unshuffled play names the track");
    DeleteFileA(".cache\\music_test\\grimes_test_tone.wav"); // may still be open; removed again at the next start
    Check(player.Control("play", "calm", out), "back to the test tone");
    Sleep(900);
    const float full = player.OutputRms();
    duck = true;
    Sleep(600);
    const float low = player.OutputRms();
    duck = false;
    Sleep(1700);
    const float back = player.OutputRms();
    printf("  rms full %.5f ducked %.5f restored %.5f\n", full, low, back);
    Check(full > 0.001f && std::fabs(low / full - MusicPlayer::kDuckGain) < 0.04f, "ducks to 15 percent");
    Check(back > full * 0.9f, "restores full volume");
    double at = -1.0, length = 0.0;
    Check(player.Seek(100.0, at, length) && length > 1.0 && at <= length && at > length - 1.0, "seek clamps to the end");
    Check(player.Seek(-100.0, at, length) && at == 0.0, "seek clamps to the start");
    Check(player.Control("pause", "", out) && player.StatusText().rfind("paused", 0) == 0, "pause");
    Check(player.Control("resume", "", out) && player.Control("next", "", out), "resume and next");
    Check(player.Control("previous", "", out) && player.Control("restart", "", out) && out.rfind("Now playing: ", 0) == 0,
        "previous and restart");
    {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        os1e::CuePlayer cue;
        cue.Play(os1e::ListeningCueWav(true, 0.05f), L"default");
        Check(cue.Wait(), "cue plays on the output device");
        cue.Play(os1e::ListeningCueWav(false, 0.05f), L"no-such-device");
        Check(cue.Wait(), "unknown device falls back to default");
        CoUninitialize();
    }
    Check(player.Control("stop", "", out) && player.StatusText().rfind("stopped", 0) == 0, "stop");
    Check(player.Control("shuffle_off", "", out) && !player.ShuffleOn() && player.Control("repeat_on", "", out) &&
          player.RepeatOn(), "shuffle and repeat toggles");
    Check(player.Control("play", "calm", out), "play with repeat on");
    Sleep(4500); // longer than the test tone
    Check(player.StatusText().find("calm_test_tone.wav") != std::string::npos, "status names the file");
    player.Shutdown();
    printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
