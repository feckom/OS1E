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
    printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
