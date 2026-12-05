// Silent captions: at volume 0 each sentence stays for its reading time, one at a time.
#include "audio_wasapi.h"
#include "speech.h"
#include <windows.h>
#include <cstdio>

using namespace os1e;

static int failures = 0;
static void Check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

int main() {
    Check(SpeechEngine::ReadingMs(10) == 2500 && SpeechEngine::ReadingMs(100) == 6000, "reading time");
    WasapiAudioEngine audio;
    audio.SetOutputVolume(0.0f);
    SpeechEngine speech(audio);
    speech.SetCaptions(true);
    speech.Speak("First one.", "af_sky", 1.0f, L"default");
    speech.Speak("Second one.", "af_sky", 1.0f, L"default");
    for (int i = 0; i < 1000 && speech.Caption().empty(); ++i) Sleep(10);
    const ULONGLONG start = GetTickCount64();
    Check(speech.Caption() == "First one." && speech.IsSilentPacing(), "first sentence shown silently");
    while (speech.Caption() == "First one." && GetTickCount64() - start < 15000) Sleep(10);
    Check(GetTickCount64() - start >= 2400, "held for the reading time");
    for (int i = 0; i < 1000 && speech.Caption() != "Second one."; ++i) Sleep(10);
    Check(speech.Caption() == "Second one.", "then the next sentence");
    speech.Stop();
    Check(speech.Caption().empty(), "stop clears the caption");
    // Playback, all but inaudible: one stream for consecutive sentences, and Stop() cuts in at once.
    audio.SetOutputVolume(0.002f);
    auto wait = [&] {
        for (int i = 0; i < 2000 && speech.IsSpeaking(); ++i) Sleep(10);
    };
    speech.Speak("One. Two. Three.", "af_sky", 1.0f, L"default");
    wait();
    if (speech.LastError().empty()) {
        speech.Speak("Four.", "af_sky", 1.0f, L"default");
        wait();
        Check(speech.StreamOpens() == 1, "output stream is opened once");
        speech.Speak("This is a rather long sentence that keeps playing until somebody interrupts it, which happens soon.",
            "af_sky", 1.0f, L"default");
        for (int i = 0; i < 1000 && speech.Caption().empty(); ++i) Sleep(10);
        Sleep(400);
        speech.Stop();
        const ULONGLONG stopped = GetTickCount64();
        speech.Speak("Again.", "af_sky", 1.0f, L"default");
        wait();
        Check(GetTickCount64() - stopped < 4000 && speech.StreamOpens() == 1 && speech.LastError().empty(),
            "stop cuts playback and the same stream plays on");
    } else {
        printf("skip playback: %s\n", speech.LastError().c_str());
    }
    {
        SpeechEngine mute(audio, [] { return false; }); // full volume, but no output device
        for (int i = 0; i < 300 && !mute.Captions(); ++i) Sleep(10);
        Check(mute.Captions() && mute.Silent(), "no output device turns captions on");
        mute.Speak("Read me.", "af_sky", 1.0f, L"default");
        for (int i = 0; i < 1000 && mute.Caption().empty(); ++i) Sleep(10);
        Check(mute.Caption() == "Read me." && mute.IsSilentPacing() && mute.StreamOpens() == 0,
            "the reply is shown and not played");
        mute.Stop();
    }
    printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
