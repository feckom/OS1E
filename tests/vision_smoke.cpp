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
