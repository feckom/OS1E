// Feeds the WAV from tts_smoke through VAD + Whisper, and checks the barge-in gate.
#include "commands.h"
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

    if (os1e::KeepSegment(384, 900) || !os1e::KeepSegment(448, 900) || !os1e::KeepSegment(224, 2000) ||
        os1e::HasWords(" . ... ") || os1e::HasWords("") || !os1e::HasWords("Yes.") ||
        os1e::HasWords("Uh... um.") || !os1e::HasWords("uh, next")) {
        puts("FAIL short segment or transcript filter");
        return 1;
    }

    std::string rest;
    if (!os1e::StripWakeWord("Hey, Sky. What time is it?", "Sky", rest) || rest != "What time is it?" ||
        !os1e::StripWakeWord("Sky, next", "Sky", rest) || rest != "next" ||
        !os1e::StripWakeWord("Hey Sky.", "Sky", rest) || !rest.empty() ||
        os1e::StripWakeWord("The sky is blue", "Sky", rest) || os1e::StripWakeWord("Skyfall", "Sky", rest) ||
        !os1e::StripWakeWord("Hey Ski, stop", "Sky", rest) || rest != "stop" ||
        !os1e::StripWakeWord("oh the night, hey Skye, next", "Sky", rest) || rest != "next" ||
        !os1e::StripWakeWord("What time is it, Sky?", "Sky", rest) || rest != "What time is it" ||
        os1e::StripWakeWord("Hey guys", "Sky", rest) || os1e::StripWakeWord("Sky is blue today", "Sky", rest) || os1e::StripWakeWord("I like the sky", "Sky", rest)) {
        puts("FAIL wake word");
        return 1;
    }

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
    if (quiet.segments != 1 || quiet.transcript.find("ox") == std::string::npos) { printf("FAIL transcript\n"); return 1; }
    if (run(true, 0.0f, 1.0f, false).barge_ins != 1) { printf("FAIL barge-in\n"); return 1; }
    // Faint leakage of our own playback must not interrupt.
    if (run(true, 0.2f, 0.03f, false).barge_ins != 0) { printf("FAIL echo gate\n"); return 1; }

    // Voice interruption off: speech over playback is dropped; afterwards it is heard again.
    {
        os1e::Listener listener;
        bool speaking = true;
        int interrupts = 0;
        listener.SetBargeIn(false);
        listener.Start({ [&] { return speaking; }, [] { return 0.0f; }, [&] { ++interrupts; } }, 0.5f, 500);
        auto feed = [&] {
            for (size_t i = 0; i < audio.size(); i += 160)
                listener.Feed(&audio[i], (audio.size() - i < 160) ? audio.size() - i : 160);
        };
        feed();
        if (interrupts || listener.GetStatus().segments || listener.GetStatus().barge_ins) {
            printf("FAIL barge-in off still listened during playback\n");
            return 1;
        }
        // Still deaf during the cooldown after playback.
        speaking = false;
        listener.SetBargeIn(false, 10000);
        speaking = true;
        feed();
        speaking = false;
        feed();
        if (listener.GetStatus().segments) { printf("FAIL heard during the cooldown"); return 1; }
        speaking = true;
        listener.SetBargeIn(false, 400);
        listener.Feed(audio.data(), 512);
        // Playback that starts mid-utterance drops what was being collected.
        speaking = false;
        listener.Feed(audio.data(), 8000 + 16000);
        speaking = true;
        listener.Feed(audio.data(), 512);
        if (listener.GetStatus().state == "hearing speech" || listener.GetStatus().segments) {
            printf("FAIL utterance survived the start of playback");
            return 1;
        }
        speaking = false;
        listener.Feed(std::vector<float>(16000, 0.0f).data(), 16000); // past the cooldown
        feed();
        if (interrupts || listener.GetStatus().segments != 1) { printf("FAIL barge-in off stayed deaf\n"); return 1; }
    }
    if (os1e::KeyAction(VK_ESCAPE) != os1e::Action::Stop || os1e::KeyAction(VK_SPACE) != os1e::Action::Stop) {
        printf("FAIL Esc / Space no longer stop\n");
        return 1;
    }

    // Sustained multi-sentence TTS playback with echo leakage + brief pauses, followed by
    // natural user speech: must NOT self-trigger during leakage, then MUST barge in immediately,
    // abort playback, discard remaining queued sentences, and transcribe the interrupting speech.
    for (bool aec : { false, true }) {
        os1e::Listener listener;
        int interrupts = 0;
        int queued_sentences = 3;
        float current_out_rms = 0.20f;
        std::string heard;
        listener.Start({
            [&] { return queued_sentences > 0; },
            [&] { return queued_sentences > 0 ? current_out_rms : 0.0f; },
            [&] { ++interrupts; queued_sentences = 0; current_out_rms = 0.0f; },
            [&](const std::string& t) { heard = t; },
            nullptr,
            [&] { return aec; }
        }, 0.5f, 500);
        for (int i = 0; i < 400 && listener.GetStatus().state != "listening"; ++i) Sleep(250);

        // Phase 1: 3 seconds of sustained playback with faint leakage and brief sentence pauses.
        std::vector<float> leakage(audio.begin(), audio.begin() + (std::min)(audio.size(), size_t(48000)));
        for (float& v : leakage) v *= 0.03f;
        for (size_t i = 0; i < leakage.size(); i += 512) {
            // Simulate a brief pause dip between sentences (which previously latched coupling_ high).
            current_out_rms = ((i / 512) % 30 == 29) ? 0.015f : 0.20f;
            listener.Feed(&leakage[i], (leakage.size() - i < 512) ? leakage.size() - i : 512);
        }
        if (interrupts != 0 || queued_sentences != 3) {
            printf("FAIL sustained leakage self-triggered (aec=%d, interrupts=%d)\n", aec, interrupts);
            return 1;
        }

        // Phase 2: User speaks over active playback -> must barge in immediately and transcribe.
        current_out_rms = 0.20f;
        for (size_t i = 0; i < audio.size(); i += 160) {
            listener.Feed(&audio[i], (audio.size() - i < 160) ? audio.size() - i : 160);
        }
        for (int i = 0; i < 200 && heard.empty(); ++i) Sleep(100);
        const auto st = listener.GetStatus();
        printf("sustained barge-in (aec=%d): barge_ins=%d queued=%d transcript=\"%s\"\n",
            aec, st.barge_ins, queued_sentences, heard.c_str());
        if (st.barge_ins != 1 || queued_sentences != 0 || heard.find("ox") == std::string::npos) {
            printf("FAIL sustained barge-in (aec=%d)\n", aec);
            return 1;
        }
    }

    printf("PASS\n");
    return 0;
}
