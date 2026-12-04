// Synthesizes one sentence and writes a 16 kHz WAV for checking with speech-to-text.
#include "speech.h"
#include <cstdio>
#include <cstdint>

int main() {
    os1e::KokoroTts tts;
    std::string error;
    if (!tts.Load(error)) { printf("FAIL load: %s\n", error.c_str()); return 1; }
    const char* voices[] = { "af_sky", "af_heart", "bf_emma", "am_michael", "bm_george" };
    std::vector<float> first;
    for (const char* v : voices) {
        const auto pcm = tts.Synthesize("The quick brown fox jumps over the lazy dog.", v, 1.0f);
        printf("%s: %.2f s\n", v, pcm.size() / 24000.0);
        if (pcm.size() < 24000) { printf("FAIL synthesis\n"); return 1; }
        if (first.empty()) first = pcm;
    }
    std::vector<int16_t> out;
    for (double p = 0; p < first.size() - 1; p += 1.5) { // 24 kHz -> 16 kHz
        const size_t i = static_cast<size_t>(p);
        const double s = first[i] + (first[i + 1] - first[i]) * (p - i);
        out.push_back(static_cast<int16_t>((s > 1 ? 1 : s < -1 ? -1 : s) * 32767));
    }
    FILE* f = nullptr;
    if (fopen_s(&f, ".cache/tts_smoke.wav", "wb") || !f) return 1;
    const uint32_t bytes = static_cast<uint32_t>(out.size() * 2), riff = bytes + 36, sixteen = 16, rate = 16000, br = 32000;
    const uint16_t one = 1, two = 2, bits = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&sixteen, 4, 1, f);
    fwrite(&one, 2, 1, f); fwrite(&one, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&br, 4, 1, f);
    fwrite(&two, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f);
    fwrite(out.data(), 2, out.size(), f);
    fclose(f);
    printf("PASS\n");
    return 0;
}
