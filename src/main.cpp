#include "ring_buffer.h"
#include "gpu_info.h"
#include "db.h"
#include "audio_wasapi.h"
#include "settings_window.h"
#include "speech.h"
#include "listener.h"
#include "version.h"

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <wrl/client.h>
#include <cmath>
#include <vector>
#include <string>
#include <deque>
#include <memory>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

using Microsoft::WRL::ComPtr;

namespace os1e {

enum MenuIds {
    IDM_SETTINGS = 3001,
    IDM_MUTE_MIC = 3002,
    IDM_STOP_SPEAKING = 3003,
    IDM_ALWAYS_ON_TOP = 3004,
    IDM_EXIT = 3005,
    IDM_FULLSCREEN = 3006,
    IDM_DEBUG = 3007
};

class MainApp {
public:
    bool Init(HINSTANCE hInst) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

        // Resolve portable paths relative to executable or CWD
        db_.Open("memory/assistant.db");
        db_.StartSession();

        int w_dips = db_.GetSettingInt("window.width", 760);
        int h_dips = db_.GetSettingInt("window.height", 440);
        always_on_top_ = (db_.GetSettingInt("window.always_on_top", 1) != 0);

        uint64_t min_vram = static_cast<uint64_t>(db_.GetSettingInt("gpu.min_vram_mb", 8192));
        gpu_ = QueryGpuTelemetry(min_vram);

        const std::string in_id = db_.GetSetting("audio.input_device_id", "default");
        std::wstring in_wide(in_id.begin(), in_id.end()); // endpoint IDs are ASCII
        audio_.SetInputGain(db_.GetSettingFloat("audio.input_gain", 1.0f));
        audio_.SetOutputVolume(db_.GetSettingFloat("audio.output_volume", 0.85f));
        listener_.Start({
            [this] { return speech_.IsSpeaking(); },
            [this] {
                float s[128]{};
                audio_.OutputRingBuffer().peek_latest(s, 128);
                float sum = 0.0f;
                for (float v : s) sum += v * v;
                return std::sqrt(sum / 128.0f);
            },
            [this] { speech_.Stop(); } },
            db_.GetSettingFloat("vad.threshold", 0.5f), db_.GetSettingInt("vad.trailing_silence_ms", 500));
        audio_.SetCaptureSink([this](const float* s, size_t n) { listener_.Feed(s, n); });
        audio_.Start(in_wide);
        settings_win_ = std::make_unique<SettingsWindow>(db_, audio_, speech_, gpu_);

        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()))) {
            return false;
        }

        if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
            dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"en-us", version_font_.GetAddressOf());
        }

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = MainApp::WndProc;
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"OS1EMainWindow";
        RegisterClassExW(&wc);

        UINT dpi = GetDpiForSystem();
        int px_w = MulDiv(w_dips, dpi, 96);
        int px_h = MulDiv(h_dips, dpi, 96);
        int sx = (GetSystemMetrics(SM_CXSCREEN) - px_w) / 2;
        int sy = (GetSystemMetrics(SM_CYSCREEN) - px_h) / 2;

        DWORD ex_style = WS_EX_APPWINDOW | (always_on_top_ ? WS_EX_TOPMOST : 0);
        hwnd_ = CreateWindowExW(
            ex_style, L"OS1EMainWindow", L"OS1E",
            WS_POPUP | WS_VISIBLE,
            sx, sy, px_w, px_h,
            nullptr, nullptr, hInst, this);

        if (!hwnd_) return false;

        MARGINS margins{ 1, 1, 1, 1 };
        DwmExtendFrameIntoClientArea(hwnd_, &margins);

        CreateDeviceResources();
        if (!SettingsWindow::AreRequiredModelsPresent()) {
            settings_win_->Show(hwnd_, 3); // Models page
        }
        return true;
    }

    ~MainApp() { Shutdown(); }

    // Capture feeds the listener, so it stops first; then the child server is killed.
    void Shutdown() {
        audio_.Stop();
        speech_.Stop();
        listener_.Stop();
    }

    int Run() {
        MSG msg{};
        LARGE_INTEGER freq, last, now;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&last);

        while (true) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) return static_cast<int>(msg.wParam);
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            QueryPerformanceCounter(&now);
            float dt = static_cast<float>(now.QuadPart - last.QuadPart) / static_cast<float>(freq.QuadPart);
            last = now;
            if (dt > 0.0f) fps_ += (1.0f / dt - fps_) * 0.05f;
            debug_age_ += dt;
            config_age_ += dt;
            if (config_age_ >= 1.0f) {
                config_age_ = 0.0f;
                listener_.Configure(db_.GetSettingFloat("vad.threshold", 0.5f),
                    db_.GetSettingInt("vad.trailing_silence_ms", 500));
            }
            if (dt > 0.05f) dt = 0.05f;

            UpdateAnimation(dt);
            Render();
            Sleep(1);
        }
    }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        MainApp* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = reinterpret_cast<MainApp*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<MainApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (self) return self->HandleMessage(hwnd, msg, wParam, lParam);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
        case WM_NCHITTEST: {
            LRESULT hit = DefWindowProcW(hwnd, msg, wParam, lParam);
            if (fullscreen_) return hit; // nothing to drag
            return (hit == HTCLIENT) ? HTCAPTION : hit;
        }
        case WM_NCRBUTTONUP:
        case WM_RBUTTONUP: {
            POINT pt;
            GetCursorPos(&pt);
            ShowContextMenu(pt);
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE || wParam == VK_SPACE) {
                speech_.Stop();
            } else if (wParam == 'F' && !(lParam & (1 << 30))) { // ignore key auto-repeat
                ToggleFullscreen();
            } else if (wParam == 'D' && !(lParam & (1 << 30))) {
                show_debug_ = !show_debug_;
                debug_age_ = 1.0f; // refresh immediately
            } else if (wParam == 'M') {
                audio_.SetMicMuted(!audio_.IsMicMuted());
            }
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
            case IDM_SETTINGS:
                settings_win_->Show(hwnd_);
                break;
            case IDM_MUTE_MIC:
                audio_.SetMicMuted(!audio_.IsMicMuted());
                break;
            case IDM_STOP_SPEAKING:
                speech_.Stop();
                break;
            case IDM_ALWAYS_ON_TOP:
                always_on_top_ = !always_on_top_;
                SetWindowPos(hwnd_, always_on_top_ ? HWND_TOPMOST : HWND_NOTOPMOST,
                    0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
                db_.SetSetting("window.always_on_top", always_on_top_ ? "1" : "0");
                break;
            case IDM_FULLSCREEN:
                ToggleFullscreen();
                break;
            case IDM_DEBUG:
                show_debug_ = !show_debug_;
                debug_age_ = 1.0f;
                break;
            case IDM_EXIT:
                PostQuitMessage(0);
                break;
            }
            return 0;
        case WM_SIZE:
            if (rt_) {
                RECT rc;
                GetClientRect(hwnd_, &rc);
                rt_->Resize(D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top));
            }
            return 0;
        case WM_DESTROY:
            Shutdown();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void ToggleFullscreen() {
        if (!fullscreen_) {
            MONITORINFO mi{ sizeof(mi) };
            if (!GetWindowRect(hwnd_, &windowed_rect_) ||
                !GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi)) return;
            fullscreen_ = true;
            const RECT& r = mi.rcMonitor;
            SetWindowPos(hwnd_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                SWP_NOZORDER | SWP_FRAMECHANGED);
        } else {
            fullscreen_ = false;
            const RECT& r = windowed_rect_;
            SetWindowPos(hwnd_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                SWP_NOZORDER | SWP_FRAMECHANGED);
        }
    }

    void DrawDebugOverlay() {
        // Slow-changing values are refreshed twice a second.
        if (debug_age_ >= 0.5f) {
            debug_age_ = 0.0f;
            const GpuTelemetry now = QueryGpuTelemetry(
                static_cast<uint64_t>(db_.GetSettingInt("gpu.min_vram_mb", 8192)));
            const std::string name = db_.GetActiveAssistantName();
            RECT rc;
            GetClientRect(hwnd_, &rc);
            wchar_t buf[512];
            swprintf_s(buf, L"%.0f FPS  (%.1f ms)\nWindow %ldx%ld px, %u DPI%ls\nGPU %ls\n"
                L"VRAM available %llu / %llu MB\nRequired models %ls\nAssistant %hs",
                fps_, fps_ > 0.0f ? 1000.0f / fps_ : 0.0f, rc.right, rc.bottom, GetDpiForWindow(hwnd_),
                fullscreen_ ? L", fullscreen" : L"", now.adapter_name.c_str(),
                static_cast<unsigned long long>(now.free_vram_mb),
                static_cast<unsigned long long>(now.total_vram_mb),
                SettingsWindow::AreRequiredModelsPresent() ? L"present" : L"MISSING", name.c_str());
            debug_static_ = buf;
        }
        wchar_t live[160];
        swprintf_s(live, L"\nMic RMS %.4f%ls\nOutput level %.3f",
            audio_.GetMicRmsLevel(), audio_.IsMicMuted() ? L" (muted)" : L"", out_amp_);
        const Listener::Status heard = listener_.GetStatus();
        auto widen = [](const std::string& s) {
            const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
            std::wstring w(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
            return w;
        };
        std::wstring text = debug_static_ + live + L"\nListener " + widen(heard.state) +
            L"\nVAD " + std::to_wstring(static_cast<int>(heard.probability * 100)) + L"%, segments " +
            std::to_wstring(heard.segments) + L", barge-ins " + std::to_wstring(heard.barge_ins) +
            L", STT " + std::to_wstring(heard.stt_ms) + L" ms";

        const std::deque<std::string> spoken = speech_.RecentSpoken();
        auto section = [&](const wchar_t* title, const std::deque<std::string>& lines) {
            text += L"\n\n";
            text += title;
            if (lines.empty()) text += L"\n  (none yet)";
            for (const std::string& line : lines) {
                std::wstring w = widen(line);
                if (w.size() > 90) w = w.substr(0, 89) + L"…";
                text += L"\n  " + w;
            }
        };
        section(L"Last heard", heard.recent);
        // No language model yet, so these are only texts sent to speech (e.g. Test Voice).
        section(L"Last spoken (no LLM answers yet)", spoken);
        std::wstring used;
        auto add = [&](bool on, const wchar_t* name) {
            if (on) used += (used.empty() ? L"" : L", ") + std::wstring(name);
        };
        add(heard.segments > 0, L"Silero VAD");
        add(!heard.recent.empty(), L"Whisper STT");
        add(!spoken.empty(), L"Kokoro TTS");
        text += L"\n\nModules used: " + (used.empty() ? std::wstring(L"none") : used);
        text += L"\nTools (weather, search, ...): not connected yet";
        version_font_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

        ComPtr<ID2D1SolidColorBrush> panel, ink;
        rt_->CreateSolidColorBrush(D2D1::ColorF(0.07f, 0.075f, 0.086f, 0.80f), panel.GetAddressOf());
        rt_->CreateSolidColorBrush(D2D1::ColorF(0.953f, 0.875f, 0.824f, 1.0f), ink.GetAddressOf());
        if (!version_font_ || !panel || !ink) return;
        rt_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(10, 10, 430, rt_->GetSize().height - 30.0f), 8, 8), panel.Get());
        rt_->DrawText(text.c_str(), static_cast<UINT32>(text.size()), version_font_.Get(),
            D2D1::RectF(20, 18, 422, rt_->GetSize().height - 36.0f), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void ShowContextMenu(POINT pt) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, IDM_SETTINGS, L"Settings & Memory Explorer...");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (audio_.IsMicMuted() ? MF_CHECKED : 0), IDM_MUTE_MIC, L"Mute Microphone (M)");
        AppendMenuW(menu, MF_STRING, IDM_STOP_SPEAKING, L"Stop Speaking / Barge-In (Esc)");
        AppendMenuW(menu, MF_STRING | (always_on_top_ ? MF_CHECKED : 0), IDM_ALWAYS_ON_TOP, L"Always on Top");
        AppendMenuW(menu, MF_STRING | (fullscreen_ ? MF_CHECKED : 0), IDM_FULLSCREEN, L"Fullscreen (F)");
        AppendMenuW(menu, MF_STRING | (show_debug_ ? MF_CHECKED : 0), IDM_DEBUG, L"Debug Info (D)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit OS1E");

        SetForegroundWindow(hwnd_);
        TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
        DestroyMenu(menu);
    }

    HRESULT CreateDeviceResources() {
        if (rt_) return S_OK;
        RECT rc;
        GetClientRect(hwnd_, &rc);
        D2D1_SIZE_U size = D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top);
        return factory_->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(hwnd_, size),
            rt_.GetAddressOf());
    }

    void UpdateAnimation(float dt) {
        time_sec_ += dt;
        float target_mic = (std::min)(1.0f, audio_.GetMicRmsLevel() * 6.5f);
        mic_amp_ += (target_mic - mic_amp_) * (std::min)(1.0f, dt * 16.0f);

        float out_samples[128]{};
        audio_.OutputRingBuffer().peek_latest(out_samples, 128);
        float out_rms = 0.0f;
        for (float s : out_samples) out_rms += s * s;
        out_rms = std::sqrt(out_rms / 128.0f);
        float target_out = (std::min)(1.0f, out_rms * 5.0f);
        out_amp_ += (target_out - out_amp_) * (std::min)(1.0f, dt * 14.0f);
    }

    void Render() {
        if (FAILED(CreateDeviceResources())) return;

        rt_->BeginDraw();
        D2D1_SIZE_F sz = rt_->GetSize();
        const float w = sz.width;
        const float h = sz.height;

        // 1. Terracotta radial vignette background (#C94E30 center -> #A8391E edges)
        ComPtr<ID2D1GradientStopCollection> stops;
        D2D1_GRADIENT_STOP gstops[2] = {
            { 0.0f, D2D1::ColorF(0.788f, 0.306f, 0.188f, 1.0f) }, // #C94E30
            { 1.0f, D2D1::ColorF(0.659f, 0.224f, 0.118f, 1.0f) }  // #A8391E
        };
        if (SUCCEEDED(rt_->CreateGradientStopCollection(gstops, 2, stops.GetAddressOf()))) {
            ComPtr<ID2D1RadialGradientBrush> bg_brush;
            D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props = D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(w * 0.5f, h * 0.45f), D2D1::Point2F(0, 0), w * 0.65f, h * 0.65f);
            if (SUCCEEDED(rt_->CreateRadialGradientBrush(props, stops.Get(), bg_brush.GetAddressOf()))) {
                rt_->FillRectangle(D2D1::RectF(0, 0, w, h), bg_brush.Get());
            }
        }

        // 2. Subtle 1px hairline inner stroke rgba(243, 223, 210, 0.14)
        ComPtr<ID2D1SolidColorBrush> border_brush;
        rt_->CreateSolidColorBrush(D2D1::ColorF(0.953f, 0.875f, 0.824f, 0.14f), border_brush.GetAddressOf());
        rt_->DrawRectangle(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), border_brush.Get(), 1.0f);

        // 3. Top Analyzer (Output / Assistant Voice) — multi-loop sinusoidal infinity signature
        const float out_cx = w * 0.5f;
        const float out_cy = h * 0.40f;
        const float breath = 0.18f + 0.05f * std::sin(time_sec_ * 1.6f) + out_amp_ * 0.85f;

        for (int layer = 0; layer < 3; ++layer) {
            float alpha = (layer == 0) ? 0.92f : (layer == 1 ? 0.38f : 0.16f);
            float stroke_w = (layer == 0) ? 2.2f : (layer == 1 ? 4.5f : 8.0f);
            float phase = time_sec_ * (1.8f + layer * 0.35f) + layer * 0.6f;

            ComPtr<ID2D1SolidColorBrush> wave_brush;
            rt_->CreateSolidColorBrush(D2D1::ColorF(0.953f, 0.875f, 0.824f, alpha), wave_brush.GetAddressOf());

            ComPtr<ID2D1PathGeometry> path;
            factory_->CreatePathGeometry(path.GetAddressOf());
            ComPtr<ID2D1GeometrySink> sink;
            if (path && SUCCEEDED(path->Open(sink.GetAddressOf()))) {
                const int steps = 160;
                for (int i = 0; i <= steps; ++i) {
                    float t = (static_cast<float>(i) / steps) * 6.2831853f;
                    float x = out_cx + std::sin(t) * (w * 0.14f);
                    float y = out_cy + std::sin(2.0f * t + phase) * (h * 0.11f * breath)
                        + std::cos(3.0f * t - phase * 0.7f) * (h * 0.03f * breath);
                    if (i == 0) sink->BeginFigure(D2D1::Point2F(x, y), D2D1_FIGURE_BEGIN_HOLLOW);
                    else sink->AddLine(D2D1::Point2F(x, y));
                }
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                rt_->DrawGeometry(path.Get(), wave_brush.Get(), stroke_w);
            }
        }

        // 4. Bottom Analyzer (Mic / User Input) — crisp horizontal precision micro-waveform
        float mic_samples[128]{};
        audio_.MicRingBuffer().peek_latest(mic_samples, 128);
        const float mic_y = h * 0.76f;
        const float mic_left = w * 0.18f;
        const float mic_width = w * 0.64f;

        ComPtr<ID2D1SolidColorBrush> mic_brush;
        float mic_alpha = audio_.IsMicMuted() ? 0.22f : (0.55f + 0.40f * mic_amp_);
        rt_->CreateSolidColorBrush(D2D1::ColorF(0.953f, 0.875f, 0.824f, mic_alpha), mic_brush.GetAddressOf());

        ComPtr<ID2D1PathGeometry> mic_path;
        factory_->CreatePathGeometry(mic_path.GetAddressOf());
        ComPtr<ID2D1GeometrySink> mic_sink;
        if (mic_path && SUCCEEDED(mic_path->Open(mic_sink.GetAddressOf()))) {
            for (int i = 0; i < 128; ++i) {
                float u = static_cast<float>(i) / 127.0f;
                float env = std::sin(u * 3.1415926f); // Tapered edges
                float x = mic_left + u * mic_width;
                float y = mic_y + mic_samples[i] * (h * 0.14f) * env;
                if (i == 0) mic_sink->BeginFigure(D2D1::Point2F(x, y), D2D1_FIGURE_BEGIN_HOLLOW);
                else mic_sink->AddLine(D2D1::Point2F(x, y));
            }
            mic_sink->EndFigure(D2D1_FIGURE_END_OPEN);
            mic_sink->Close();
            rt_->DrawGeometry(mic_path.Get(), mic_brush.Get(), 1.8f);
        }

        // 5. App name and version, bottom-left corner
        ComPtr<ID2D1SolidColorBrush> text_brush;
        rt_->CreateSolidColorBrush(D2D1::ColorF(0.953f, 0.875f, 0.824f, 0.65f), text_brush.GetAddressOf());
        if (version_font_ && text_brush) {
            const wchar_t* label = OS1E_NAME L" v" OS1E_VERSION;
            rt_->DrawText(label, static_cast<UINT32>(wcslen(label)), version_font_.Get(),
                D2D1::RectF(12.0f, h - 24.0f, 220.0f, h - 6.0f), text_brush.Get());
        }

        if (show_debug_) DrawDebugOverlay();

        HRESULT hr = rt_->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            rt_.Reset();
        }
    }

    HWND hwnd_ = nullptr;
    ComPtr<ID2D1Factory> factory_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IDWriteTextFormat> version_font_;
    ComPtr<ID2D1HwndRenderTarget> rt_;

    Database db_;
    GpuTelemetry gpu_;
    WasapiAudioEngine audio_;
    SpeechEngine speech_{ audio_ };
    Listener listener_;
    std::unique_ptr<SettingsWindow> settings_win_;

    bool always_on_top_ = true;
    bool fullscreen_ = false;
    RECT windowed_rect_{};
    bool show_debug_ = false;
    float fps_ = 0.0f;
    float debug_age_ = 0.0f;
    float config_age_ = 0.0f;
    std::wstring debug_static_;

    float time_sec_ = 0.0f;
    float mic_amp_ = 0.0f;
    float out_amp_ = 0.0f;
};

} // namespace os1e

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    os1e::MainApp app;
    if (!app.Init(hInst)) return 1;
    return app.Run();
}
