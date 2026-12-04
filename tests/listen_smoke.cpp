// Feeds the WAV from tts_smoke through VAD + Whisper, and checks the barge-in gate.
#include "listener.h"
#include <cstdint>
#include <cstdio>

int main() {
    FILE* f = nullptr;
    if (fopen_s(&f, ".cache/tts_smoke.wav", "rb") || !f) { printf("FAIL no wav\n"); return 1; }
    fseek(f, 44, SEEK_SET);
    std::vector<float> audio(8000, 0.0f);
    int16_t s = 0;
    while (fread(&s, 2, 1, f) == 1) audio.push_back(s / 32768.0f);
    fclose(f);
    audio.resize(audio.size() + 32000, 0.0f);

    auto run = [&](bool speaking, float output_rms, float mic_scale, bool transcribe) {
        os1e::Listener listener;
        int interrupts = 0;
        listener.Start({ [&] { return speaking && !interrupts; }, [&] { return output_rms; }, [&] { ++interrupts; } },
            0.5f, 500);
        for (int i = 0; transcribe && i < 400 && listener.GetStatus().state != "listening"; ++i) Sleep(250);
        std::vector<float> scaled(audio);
        for (float& v : scaled) v *= mic_scale;
        for (size_t i = 0; i < scaled.size(); i += 160)
            listener.Feed(&scaled[i], (scaled.size() - i < 160) ? scaled.size() - i : 160);
        for (int i = 0; transcribe && i < 200 && listener.GetStatus().transcript.empty(); ++i) Sleep(100);
        auto status = listener.GetStatus();
        printf("speaking=%d mic=%.2f: segments %d, barge-ins %d, %lld ms, \"%s\"\n", speaking, mic_scale,
            status.segments, status.barge_ins, status.stt_ms, status.transcript.c_str());
        return status;
    };

    const auto quiet = run(false, 0.0f, 1.0f, true);
    if (quiet.segments != 1 || quiet.transcript.find("fox") == std::string::npos) { printf("FAIL transcript\n"); return 1; }
    if (run(true, 0.0f, 1.0f, false).barge_ins != 1) { printf("FAIL barge-in\n"); return 1; }
    // Faint leakage of our own playback must not interrupt.
    if (run(true, 0.2f, 0.03f, false).barge_ins != 0) { printf("FAIL echo gate\n"); return 1; }
    printf("PASS\n");
    return 0;
}
