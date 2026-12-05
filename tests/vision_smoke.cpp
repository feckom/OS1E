// Echo cancellation on a synthetic echo path, and camera/screen capture. Captured images are
// only measured (size) and deleted at once; they are never kept or shown.
#include "capture.h"
#include "echo.h"
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

using namespace os1e;

static int failures = 0;
static void Check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

static long long Size(const wchar_t* path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    return f ? static_cast<long long>(f.tellg()) : 0;
}

int main() {
    // 8 s of noise-like far end, echoed with 60 ms delay; near-end tone in the last 2 s.
    const int rate = 16000, total = rate * 8, delay = 960;
    std::vector<float> far_end(total), mic(total), near_end(total, 0.0f), out(total);
    float low = 0.0f;
    srand(1);
    for (int i = 0; i < total; ++i) {
        low = 0.7f * low + 0.3f * (rand() / float(RAND_MAX) - 0.5f);
        far_end[i] = low * (0.6f + 0.4f * std::sin(i * 0.002f));
        if (i > rate * 6) near_end[i] = 0.15f * std::sin(i * 0.17f);
        mic[i] = near_end[i];
        if (i >= delay + 40) mic[i] += 0.5f * far_end[i - delay] + 0.2f * far_end[i - delay - 40];
    }
    EchoCore core;
    for (int i = 0; i + EchoCore::kFrame <= total; i += EchoCore::kFrame) core.Process(&mic[i], &far_end[i], &out[i]);
    auto energy = [&](const std::vector<float>& v, int from, int to) {
        double e = 1e-12;
        for (int i = from; i < to; ++i) e += double(v[i]) * v[i];
        return e;
    };
    const double reduction = 10 * std::log10(energy(mic, rate * 4, rate * 6) / energy(out, rate * 4, rate * 6));
    const double kept = 10 * std::log10(energy(out, rate * 6 + 800, total - 800) / energy(near_end, rate * 6 + 800, total - 800));
    printf("  echo reduced by %.1f dB, near-end level change %.1f dB\n", reduction, kept);
    Check(reduction > 15.0, "echo is cancelled");
    {   // The setting toggled while running: bypass, cancel, bypass again.
        EchoCanceller canceller;
        const int count = static_cast<int>(far_end.size());
        auto run = [&](bool on) { // returns echo energy out / in over the last second of far-end only
            static long long clock = 16000;
            canceller.SetEnabled(on);
            double in = 0.0, out_energy = 0.0;
            bool untouched = true;
            for (int i = 0; i + 160 <= count - 32000; i += 160, clock += 160) {
                canceller.FeedReference(&far_end[i], 160, clock);
                std::vector<float> block(mic.begin() + i, mic.begin() + i + 160);
                canceller.Process(block, static_cast<unsigned long long>(clock) * 625);
                untouched = untouched && block.size() == 160 && std::equal(block.begin(), block.end(), mic.begin() + i);
                if (i >= count - 48000) {
                    for (int k = 0; k < 160; ++k) in += mic[i + k] * mic[i + k];
                    for (float v : block) out_energy += v * v;
                }
            }
            if (!on) return untouched ? 1.0 : -1.0;
            return out_energy / in;
        };
        Check(run(false) == 1.0, "echo canceller off passes the microphone through untouched");
        Check(run(true) < 0.1, "switched on while running, the echo drops by over 10 dB");
        Check(run(false) == 1.0, "switched off again, bypass");
    }
    Check(kept > -6.0, "near-end speech survives");

    std::string error;
    const wchar_t* path = L".cache\\capture_test.bmp";
    Check(CaptureScreen(path, error) && Size(path) > 100000, "screen capture");
    DeleteFileW(path);
    if (ListCameras().empty()) {
        printf("  no camera: capture skipped\n");
    } else {
        const bool shot = CaptureCamera(L"", path, error);
        if (!shot) printf("  %s\n", error.c_str());
        Check(shot && Size(path) > 100000 && !CameraBusy(), "camera frame captured and device released");
        DeleteFileW(path);
    }
    printf(failures ? "FAILED\n" : "PASS\n");
    return failures ? 1 : 0;
}
