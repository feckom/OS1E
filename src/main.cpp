#include "screen_info.h"
#include "diagnostics.h"
#include "countdown.h"
#include <future>
#include "log.h"
#include "ring_buffer.h"
#include "gpu_info.h"
#include "db.h"
#include "audio_wasapi.h"
#include "settings_window.h"
#include "speech.h"
#include "listener.h"
#include "brain.h"
#include "music.h"
#include "capture.h"
#include "echo.h"
#include "ambient.h"
#include "cue_player.h"
#include "island.h"
#include "startup_morph.h"
#include "lyrics.h"
#include "vision.h"
#include "text_pill.h"
#include <mmdeviceapi.h>
#include <shellapi.h>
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

constexpr UINT kMsgDevicesChanged = WM_APP + 10;

// Posts a message whenever audio endpoints appear, disappear or change. Reference
// counted: the audio service may still hold it while the app is closing.
class DeviceWatcher : public IMMNotificationClient {
public:
    void Watch(HWND hwnd) {
        hwnd_.store(hwnd);
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator_)))) {
            enumerator_->RegisterEndpointNotificationCallback(this);
        }
    }
    // After Unregister returns no further callbacks start.
    void Stop() {
        hwnd_.store(nullptr);
        if (enumerator_) enumerator_->UnregisterEndpointNotificationCallback(this);
        enumerator_.Reset();
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id != __uuidof(IUnknown) && id != __uuidof(IMMNotificationClient)) {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        *out = static_cast<IMMNotificationClient*>(this);
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override { return Notify(); }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    virtual ~DeviceWatcher() = default;
    HRESULT Notify() {
        if (const HWND hwnd = hwnd_.load()) PostMessageW(hwnd, kMsgDevicesChanged, 0, 0);
        return S_OK;
    }
    std::atomic<ULONG> references_{ 1 };
    std::atomic<HWND> hwnd_{ nullptr };
    ComPtr<IMMDeviceEnumerator> enumerator_;
};

// Declared first in MainApp, so COM is released only after every COM object.
struct ComApartment {
    const bool ok = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    ~ComApartment() { if (ok) CoUninitialize(); }
};

// Temporary images that must not outlive their use.
inline void DeleteTemporaryImages() {
    for (const wchar_t* path : { L".cache\\paste.bmp", L".cache\\look.bmp", L".cache\\camera-test.bmp" }) {
        DeleteFileW(path);
    }
}

class MainApp {
public:
    bool Init(HINSTANCE hInst, bool start_fullscreen) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        CreateDirectoryW(L".cache", nullptr);
        DeleteTemporaryImages(); // left behind by a crash
        const ULONGLONG began = GetTickCount64();
        auto step = [began](const char* what) {
            Trace("INIT", std::string(what) + " at +" + std::to_string(GetTickCount64() - began) + " ms");
        };
        if (!db_.Open("memory/assistant.db")) {
            const std::string why = "Memory database problem: " + db_.LastError();
            MessageBoxA(nullptr, why.c_str(), "OS1E", MB_ICONWARNING);
        }
        db_.StartSession();
        step("SQLite memory and settings (memory/assistant.db) open");
        LogStartupSnapshot(db_);
        step("startup snapshot written");

        int w_dips = db_.GetSettingInt("window.width", 760);
        int h_dips = db_.GetSettingInt("window.height", 440);
        always_on_top_ = (db_.GetSettingInt("window.always_on_top", 1) != 0);

        Debug("SYS", "OS1E started");
        uint64_t min_vram = static_cast<uint64_t>(db_.GetSettingInt("gpu.min_vram_mb", 8192));
        gpu_ = QueryGpuTelemetry(min_vram);

        audio_.SetInputGain(db_.GetSettingFloat("audio.input_gain", 1.0f));
        audio_.SetOutputVolume(db_.GetSettingFloat("audio.output_volume", 0.85f));
        LoadCaptions();
        LoadAmbience();
        morph_ = static_cast<Morph>(PickMorph(db_.GetSettingInt("ui.startup_morph", -1),
            static_cast<unsigned>(GetTickCount64() / 7 + GetCurrentProcessId() / 4)));
        db_.SetSetting("ui.startup_morph", std::to_string(static_cast<int>(morph_)));
        echo_.SetEnabled(db_.GetSettingInt("audio.aec_enabled", 1) != 0);
        ApplyOutputDevice(); // before the audio threads start
        echo_.Start(output_device_);
        audio_.SetProcessor([this](std::vector<float>& block, unsigned long long qpc) { echo_.Process(block, qpc); });
        brain_.Tools().can_look = [this](const std::string& source) {
            if (!db_.GetSettingInt("vision.enabled", 1)) return false;
            return source == "screen" ||
                (db_.GetSetting("vision.device_id", "auto") != "none" && HasCamera());
        };
        brain_.Tools().capture = [this](const std::string& source, std::wstring& path, std::string& error) {
            CreateDirectoryW(L".cache", nullptr);
            path = L".cache\\look.bmp";
            if (source == "screen") return CaptureScreen(path, error);
            if (brain_.Tools().CameraOff()) { // never open the device while it is switched off
                error = "The camera is currently turned off.";
                return false;
            }
            const std::string id = db_.GetSetting("vision.device_id", "auto");
            std::wstring name;
            if (id != "auto") {
                name.resize(MultiByteToWideChar(CP_UTF8, 0, id.c_str(), -1, nullptr, 0));
                MultiByteToWideChar(CP_UTF8, 0, id.c_str(), -1, &name[0], static_cast<int>(name.size()));
                name.resize(wcslen(name.c_str()));
            }
            return LookWithCountdown(name, path, error);
        };
        music_.SetModes(db_.GetSettingInt("music.shuffle", 1) != 0, db_.GetSettingInt("music.repeat", 1) != 0);
        // With the wake word on, speech without the name only lowers the music halfway.
        music_.SoftDuckWhen([this] { return listener_.UserActive(); });
        music_.Start(
            [this] { return typing_.load() || (listener_.UserActive() && (!wake_on_.load() || GetTickCount64() < named_until_.load())) || brain_.IsBusy() || (speech_.IsSpeaking() && !speech_.IsSilentPacing()); },
            [this] { return audio_.GetOutputVolume() > 0.001f ? music_volume_.load() : 0.0f; }); // silent while muted
        music_volume_.store((std::max)(0.0f, (std::min)(1.0f, db_.GetSettingFloat("music.volume", 1.0f))));
        lyrics_.Start([this] {
            return !typing_.load() && !listener_.UserActive() && !brain_.IsBusy() &&
                (!speech_.IsSpeaking() || speech_.IsSilentPacing());
        }, L"music");
        brain_.Tools().mute = [this](bool on) { SetMuted(on); };
        brain_.Tools().mic_off = [this] { mic_off_request_.store(true); };
        brain_.Tools().dim = [this] { dim_request_.store(true); };
        brain_.Tools().overlay = [this](const std::string& what) { PostNote(overlay_request_, what); };
        brain_.Tools().music = [this](const std::string& action, const std::string& query, std::string& out) {
            const bool ok = music_.Control(action, query, out);
            if (ok && action.rfind("shuffle_", 0) == 0) db_.SetSetting("music.shuffle", music_.ShuffleOn() ? "1" : "0");
            if (ok && action.rfind("repeat_", 0) == 0) db_.SetSetting("music.repeat", music_.RepeatOn() ? "1" : "0");
            if (ok && action == "status") PostNote(shown_title_, out); // also readable when muted
            return ok;
        };
        if (!db_.GetSettingInt("vad.pause_migrated", 0)) {
            if (db_.GetSettingInt("vad.trailing_silence_ms", 500) == 500) db_.SetSetting("vad.trailing_silence_ms", "600");
            db_.SetSetting("vad.pause_migrated", "1");
        }
        LoadVoice();
        brain_.Start([this](const std::string& sentence) {
            // Runs under the brain's lock, on cached settings: a busy database must not delay barge-in.
            std::lock_guard<std::mutex> lock(voice_mutex_);
            if (!held_.empty() || listener_.UserActive()) {
                held_.emplace_back(sentence, brain_.AnsweringTurn());
                return;
            }
            reply_audible_.store(true);
            reply_turn_.store(brain_.AnsweringTurn());
            speech_.Speak(sentence, voice_id_, voice_speed_, voice_device_);
        });
        audio_.SetCaptureSink([this](const float* s, size_t n) { listener_.Feed(s, n); });
        step("audio, tools and Qwen3 start requested");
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
        wc.style = CS_DBLCLKS;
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
            WS_POPUP, // shown once everything, including fullscreen bounds, is in place
            sx, sy, px_w, px_h,
            nullptr, nullptr, hInst, this);

        if (!hwnd_) return false;

        // The window may have landed on a monitor with a different scale.
        const UINT window_dpi = GetDpiForWindow(hwnd_);
        if (window_dpi != dpi) {
            SetWindowPos(hwnd_, nullptr, 0, 0, MulDiv(w_dips, window_dpi, 96), MulDiv(h_dips, window_dpi, 96),
                SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        SetFrameMargins(1);

        // -f: take the monitor bounds before the first ShowWindow, so nothing flashes.
        if (start_fullscreen) ToggleFullscreen();
        CreateDeviceResources();
        ShowWindow(hwnd_, SW_SHOW);
        DragAcceptFiles(hwnd_, TRUE);
        watcher_ = new DeviceWatcher();
        watcher_->Watch(hwnd_);
        UpdateInputMode();
        step("Direct2D window shown, input mode set");
        if (!SettingsWindow::AreRequiredModelsPresent()) {
            settings_win_->Show(hwnd_, 3); // Models page
        }
        return true;
    }

    ~MainApp() {
        Shutdown();
        if (watcher_) watcher_->Release();
    }

    void SetFrameMargins(int width) {
        const MARGINS margins{ width, width, width, width };
        DwmExtendFrameIntoClientArea(hwnd_, &margins);
    }

    // Audio threads get the setting pushed to them; they never read the database.
    void ApplyOutputDevice() {
        const std::string id = db_.GetSetting("audio.output_device_id", "default");
        output_device_.assign(id.begin(), id.end()); // endpoint IDs are ASCII
        echo_.SetOutputDevice(output_device_);
        music_.SetOutputDevice(output_device_);
    }

    D2D1_COLOR_F Ink(float alpha = 1.0f) const { return D2D1::ColorF(kScreenInk, alpha); }

    // Settings the window follows; also changed by voice commands and the Settings window.
    void LoadAmbience() {
        pill_.SetInk(kScreenInk);
        cues_ = db_.GetSettingInt("audio.cues", 0) != 0;
        cue_volume_ = db_.GetSettingFloat("audio.cue_volume", 0.7f);
        ambient_dim_ = db_.GetSettingInt("ambient.dim", 1) != 0;
        night_dim_ = db_.GetSettingInt("ambient.night_dim", 1) != 0;
        ambient_quotes_ = db_.GetSettingInt("ambient.quotes", 0) != 0;
        music_volume_.store((std::max)(0.0f, (std::min)(1.0f, db_.GetSettingFloat("music.volume", 1.0f))));
        lyrics_generate_ = db_.GetSettingInt("lyrics.generate", 1) != 0;
        lyrics_.SetGenerate(lyrics_generate_);
        idle_after_ = 60.0f * (std::max)(1, db_.GetSettingInt("ambient.idle_minutes", 5));
        info_.time = db_.GetSettingInt("screen.time", 0) != 0;
        info_.date = db_.GetSettingInt("screen.date", 0) != 0;
        info_.weather = db_.GetSettingInt("screen.weather", 0) != 0;
        weather_location_ = db_.GetSetting("weather.default_location", "");
        quote_every_ = 60.0f * (std::max)(5, db_.GetSettingInt("ambient.quote_minutes", 30));
    }

    // Fetched off the UI thread: every 15 minutes, a minute after a failure, at once for a new place.
    void UpdateScreenWeather(float dt) {
        weather_wait_ -= dt;
        if (weather_job_.valid()) {
            if (weather_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            const WeatherNow now = weather_job_.get();
            if (now.ok) {
                info_.has_weather = true;
                info_.code = now.code;
                info_.celsius = now.celsius;
                weather_age_ = 0.0f;
            }
            weather_wait_ = now.ok ? 900.0f : 60.0f;
        }
        weather_age_ += dt;
        if (weather_age_ > 3600.0f) info_.has_weather = false; // too old to pass off as current
        if (!info_.weather) return;
        const std::string& place = weather_location_; // read once a second, not every frame
        if (place != weather_place_) {
            weather_place_ = place;
            info_.has_weather = false;
            weather_wait_ = 0.0f;
        }
        if (place.empty() || weather_wait_ > 0.0f) return;
        weather_job_ = std::async(std::launch::async, [this] {
            WeatherNow now;
            now.ok = screen_weather_.CurrentWeather(now.code, now.celsius);
            return now;
        });
    }

    // Rising tone for "on", falling for "off". Silent when off, at 0 volume or while quiet.
    void Cue(bool on, bool listening = false) {
        // Its own volume; the output volume only matters as master mute.
        const float volume = cue_volume_;
        if (!cues_ || volume <= 0.001f || audio_.GetOutputVolume() <= 0.001f || brain_.QuietSeconds()) return;
        // On the chosen speaker, which is also the echo canceller's reference.
        cue_player_.Play(listening ? ListeningCueWav(on, volume)
            : CueWav(on ? 520.0f : 700.0f, on ? 700.0f : 520.0f, volume), output_device_);
    }

    // A short status line shown even with captions off; it also wakes the quiet screen.
    void ShowStatus(const std::string& text, float seconds = 2.5f) {
        status_text_ = text;
        status_left_ = seconds;
        quiet_for_ = 0.0f;
    }

    // Left/Right seek 5 s, Up/Down change the music volume by 5 percent.
    bool MusicKey(WPARAM key) {
        const Action action = KeyAction(static_cast<int>(key));
        if (action != Action::SeekBack && action != Action::SeekForward && action != Action::VolumeUp &&
            action != Action::VolumeDown) return false;
        if (manual_text_ || !pill_.Empty() || !music_.IsPlaying()) return false; // typing owns the arrows
        char text[64]{};
        if (action == Action::VolumeUp || action == Action::VolumeDown) {
            const int step = static_cast<int>(music_volume_.load() * 20.0f + 0.5f) + (action == Action::VolumeUp ? 1 : -1);
            const int steps = (std::max)(0, (std::min)(20, step));
            music_volume_.store(steps / 20.0f);
            sprintf_s(text, "%.2f", steps / 20.0f);
            db_.SetSetting("music.volume", text);
            sprintf_s(text, "Music volume: %d%%", steps * 5);
        } else {
            double at = 0.0, length = 0.0;
            if (!music_.Seek(action == Action::SeekForward ? 5.0 : -5.0, at, length)) return true;
            const int a = static_cast<int>(at), l = static_cast<int>(length);
            sprintf_s(text, "Music: %02d:%02d / %02d:%02d", a / 60, a % 60, l / 60, l % 60);
        }
        ShowStatus(text);
        return true;
    }

    // The wheel changes music volume only while a track is audibly playing.
    void MusicWheel(int delta) {
        if (!music_.IsPlaying() || TextMode() || show_help_ || show_debug_) {
            wheel_rest_ = 0;
            return;
        }
        const int step = WheelPercent(delta, wheel_rest_);
        if (!step) return;
        const int percent = (std::max)(0, (std::min)(100, static_cast<int>(music_volume_.load() * 100.0f + 0.5f) + step));
        music_volume_.store(percent / 100.0f);
        char text[32]{};
        sprintf_s(text, "%.2f", percent / 100.0f);
        db_.SetSetting("music.volume", text);
        sprintf_s(text, "Volume: %d%%", percent);
        ShowStatus(text, 1.2f);
    }

    // Handed from worker threads to the UI thread.
    void PostNote(std::string& slot, const std::string& text) {
        std::lock_guard<std::mutex> lock(note_mutex_);
        slot = text;
    }

    void TakeNotes(float dt) {
        std::string sound, title, overlay;
        {
            std::lock_guard<std::mutex> lock(note_mutex_);
            if (!heard_text_.empty()) {
                gate_.Heard(heard_turn_, "\xE2\x80\xBA " + Utf8Prefix(heard_text_, 160)); // "›"
                heard_text_.clear();
            }
            sound.swap(heard_sound_);
            title.swap(shown_title_);
            overlay.swap(overlay_request_);
        }
        // Same state and mutual exclusion as the H and D keys; asking twice changes nothing.
        if ((overlay == "help_on" && !show_help_) || (overlay == "help_off" && show_help_)) ToggleHelp();
        if ((overlay == "debug_on" && !show_debug_) || (overlay == "debug_off" && show_debug_)) ToggleDebug();
        laugh_left_ = (std::max)(0.0f, laugh_left_ - dt);
        soft_left_ = (std::max)(0.0f, soft_left_ - dt);
        cough_wait_ -= dt;
        // A spoken "mute mic" closes capture after its confirmation, or after 8 s at the latest.
        if (mic_off_request_.exchange(false)) mic_off_after_ = 0.001f;
        if (mic_off_after_ > 0.0f) {
            mic_off_after_ += dt;
            if (mic_off_after_ > 8.0f || (mic_off_after_ > 0.5f && !speech_.IsSpeaking() && !brain_.IsBusy())) SetMic(true);
        }
        // While muted or without an output device, replies are always captioned so none is lost.
        if (speech_.Captions() || speech_.Silent()) caption_ = gate_.Compose(dt, speech_.Caption(), reply_turn_.load());
        else {
            gate_.Clear();
            caption_.clear();
        }
        if (!title.empty()) ShowStatus(title);
        if (sound == "laughter") laugh_left_ = 1.6f;
        else if (sound == "sigh" || sound == "gasp") soft_left_ = 2.5f;
        else if (!sound.empty() && cough_wait_ <= 0.0f && !brain_.QuietSeconds() && !brain_.IsBusy() &&
                 !speech_.IsSpeaking() && audio_.GetOutputVolume() > 0.001f) {
            cough_wait_ = 12.0f * 60.0f; // only now and then
            const std::string id = db_.GetSetting("audio.output_device_id", "default");
            speech_.Speak(sound == "sneeze" ? "Bless you." : "You okay?", db_.GetSetting("tts.voice_id", "af_sky"),
                db_.GetSettingFloat("tts.speed", 1.0f), std::wstring(id.begin(), id.end()));
        }
    }

    // H and D are the same kind of layer; opening one closes the other.
    void ToggleHelp() {
        show_help_ = !show_help_;
        if (show_help_) show_debug_ = false;
        help_scroll_ = 0.0f;
    }
    void ToggleDebug() {
        show_debug_ = !show_debug_;
        if (show_debug_) show_help_ = false;
        debug_age_ = 1.0f; // refresh immediately
    }

    void Perform(Action action) {
        if (action == Action::Help) ToggleHelp();
        else if (action == Action::Debug) ToggleDebug();
        else if (action == Action::Captions) ToggleCaptions();
        else if (action == Action::Lyrics) ToggleLyrics();
        else if (action == Action::Fullscreen) ToggleFullscreen();
        else if (action == Action::SoundMute) {
            const bool mute = audio_.GetOutputVolume() > 0.001f;
            SetMuted(mute);
            if (mute) ShowStatus("Sound muted.");
            else speech_.Speak("Sound is back on.", db_.GetSetting("tts.voice_id", "af_sky"),
                db_.GetSettingFloat("tts.speed", 1.0f), OutputDevice());
        }
        else if (action == Action::Camera) {
            const bool off = !brain_.Tools().CameraOff();
            if (!db_.SetSetting("vision.camera_off", off ? "1" : "0")) ShowStatus("The camera setting could not be saved");
            else ShowStatus(off ? "Camera off" : "Camera on");
        }
        else if (action == Action::MuteMic) {
            SetMic(!audio_.IsMicMuted());
            ShowStatus(audio_.IsMicMuted() ? "Microphone muted" : "Microphone on", 1.2f);
            quiet_for_ = 0.0f; // show the line, dimmed when muted
        }
        else if (action == Action::Stop) StopReply();
    }

    void UserDidSomething() { idle_for_ = 0.0f; ambient_text_.clear(); }
    void Reveal() {
        if (!awaiting_user_) return;
        awaiting_user_ = false;
        quiet_for_ = 0.0f;
    }
    void Wake() {
        UserDidSomething();
        force_dim_ = false;
    }

    // OS1E's own output, not the Windows volume. Called on the brain thread.
    std::wstring OutputDevice() {
        const std::string id = db_.GetSetting("audio.output_device_id", "default");
        return std::wstring(id.begin(), id.end());
    }

    void SetMic(bool muted) {
        mic_off_after_ = 0.0f;
        audio_.SetMicMuted(muted);
        if (manual_text_) muted_before_ = muted; // kept when typing ends
        quiet_for_ = 0.0f;
    }

    void SetMuted(bool on) {
        const float now = audio_.GetOutputVolume();
        if (on && now > 0.001f) db_.SetSetting("audio.volume_before_mute", std::to_string(now));
        else if (on || now > 0.001f) return;
        const float volume = on ? 0.0f : db_.GetSettingFloat("audio.volume_before_mute", 0.85f);
        audio_.SetOutputVolume(volume);
        db_.SetSetting("audio.output_volume", std::to_string(volume));
    }

    void UpdateAmbience(float dt, bool input) {
        // One cue, when capture closes on a real utterance: never while the user is talking.
        // `segments` counts exactly those; coughs too short to transcribe do not count.
        const Listener::Status capture = listener_.GetStatus();
        if (capture.state.rfind("downloading", 0) == 0 || capture.state.rfind("speech model", 0) == 0) ShowStatus(capture.state, 1.0f);
        if (voice_mode_ && !wake_on_.load() && capture.segments > segments_cued_ && capture.state != "hearing speech") Cue(false, true);
        segments_cued_ = capture.segments;
        // The follow-up window runs from the end of the reply, and not out in mid-sentence.
        const ULONGLONG now = GetTickCount64();
        if (brain_.IsBusy() || (speech_.IsSpeaking() && !ambient_speaking_) ||
            (listener_.UserActive() && now < awake_until_.load())) awake_until_.store(now + 8000);
        if (listener_.UserActive() && now < named_until_.load()) named_until_.store(now + 8000);
        // Wake word tones: rising when it starts listening, falling once it has the request or gives up.
        if (wake_cue_.exchange(false)) { // just the name; heard even with audio cues off
            ShowStatus("Listening", 3.0f);
            listening_open_ = true;
            if (cue_volume_ > 0.001f && audio_.GetOutputVolume() > 0.001f) cue_player_.Play(ListeningCueWav(true, cue_volume_), output_device_);
        }
        if (heard_cue_.exchange(false)) {
            listening_open_ = false;
            Cue(false, true);
        } else if (listening_open_ && now >= named_until_.load() && (now >= awake_until_.load() || music_.IsPlaying()) &&
                   !listener_.UserActive() && !brain_.IsBusy() && !speech_.IsSpeaking()) {
            listening_open_ = false;
            Cue(false, true);
        }

        POINT at{};
        GetCursorPos(&at);
        if ((at.x != ambient_mouse_.x || at.y != ambient_mouse_.y) && WindowFromPoint(at) == hwnd_) Wake();
        // A forced dim ignores the exchange that asked for it; the next one ends it.
        if (dim_request_.exchange(false)) {
            force_dim_ = true;
            dim_settled_ = false;
        }
        const bool exchanging = (voice_mode_ && listener_.UserActive()) || brain_.IsBusy();
        if (!exchanging && !speech_.IsSpeaking()) dim_settled_ = true;
        else if (dim_settled_ && exchanging) force_dim_ = false;
        ambient_mouse_ = at;
        // A quote of our own must not count as activity.
        if (ambient_speaking_ && !speech_.IsSpeaking() && ambient_left_ <= 0.0f) ambient_speaking_ = false;
        if (input || (speech_.IsSpeaking() && !ambient_speaking_)) UserDidSomething();
        else idle_for_ += dt;

        const bool idle = idle_for_ >= idle_after_;
        SYSTEMTIME clock{};
        GetLocalTime(&clock);
        const bool night = night_dim_ && IsNight(clock.wHour) && idle_for_ >= kNightDimSeconds;
        const float target = force_dim_ || (idle && ambient_dim_) || night ? 1.0f : 0.0f;
        dim_ += (target - dim_) * (std::min)(1.0f, dt * (target > dim_ ? (force_dim_ ? 3.0f : 0.5f) : 12.0f));

        status_left_ -= dt;
        if (status_left_ <= 0.0f) status_text_.clear();
        ambient_left_ -= dt;
        if (ambient_left_ <= 0.0f) ambient_text_.clear();
        since_quote_ += dt;
        // Never at night, whatever the night dimming setting says.
        if (!idle || IsNight(clock.wHour) || !ambient_quotes_ || since_quote_ < quote_every_ || brain_.QuietSeconds() || music_.IsPlaying()) return;
        since_quote_ = 0.0f;
        const ToolResult quote = quotes_.GetQuote("");
        if (!quote.ok) return;
        ambient_text_ = quote.output;
        ambient_left_ = SpeechEngine::ReadingMs(quote.output.size()) / 1000.0f + 2.0f;
        if (audio_.GetOutputVolume() <= 0.001f) return; // shown only
        const std::string id = db_.GetSetting("audio.output_device_id", "default");
        ambient_speaking_ = true;
        speech_.Speak(quote.output, db_.GetSetting("tts.voice_id", "af_sky"), db_.GetSettingFloat("tts.speed", 1.0f),
            std::wstring(id.begin(), id.end()));
    }

    float DipScale() const { return 96.0f / GetDpiForWindow(hwnd_); }

    // Voice when a usable microphone exists, otherwise the text pill. Never an error.
    void UpdateInputMode() {
        const std::string id = db_.GetSetting("audio.input_device_id", "default");
        const bool voice = id != "none" && !WasapiAudioEngine::EnumerateInputDevices().empty();
        if (mode_known_ && voice == voice_mode_) return;
        mode_known_ = true;
        SetManualText(false); // the automatic fallback takes over independently
        voice_mode_ = voice;
        if (voice) {
            pill_.Escape();
            StartListener();
            audio_.Start(std::wstring(id.begin(), id.end())); // endpoint IDs are ASCII
        } else {
            audio_.Stop();
            listener_.Stop(); // also ends whisper-server
        }
    }

    void LoadCaptions() {
        speech_.SetCaptions(db_.GetSettingInt("ui.captions", 0) != 0);
        lyrics_shown_ = db_.GetSettingInt("ui.lyrics", 0) != 0;
    }
    void ToggleLyrics() {
        const bool on = db_.GetSettingInt("ui.lyrics", 0) == 0;
        db_.SetSetting("ui.lyrics", on ? "1" : "0");
        LoadCaptions();
        ShowStatus(on ? "Lyrics on" : "Lyrics off", 1.2f);
    }
    void ToggleCaptions() {
        // The stored choice, not what is shown: a missing output device forces captions on.
        const bool on = db_.GetSettingInt("ui.captions", 0) == 0;
        db_.SetSetting("ui.captions", on ? "1" : "0");
        LoadCaptions();
        ShowStatus(on ? "Captions on" : speech_.Silent() ? "Captions off (shown while there is no sound)" : "Captions off", 1.2f);
    }

    // The island's one button for both: off, captions, lyrics, both.
    void CycleTexts() {
        const int now = (db_.GetSettingInt("ui.captions", 0) != 0 ? 1 : 0) + (db_.GetSettingInt("ui.lyrics", 0) != 0 ? 2 : 0);
        const int next = (now + 1) % 4;
        db_.SetSetting("ui.captions", next & 1 ? "1" : "0");
        db_.SetSetting("ui.lyrics", next & 2 ? "1" : "0");
        LoadCaptions();
        static const char* const names[4] = { "Captions and lyrics off", "Captions on", "Lyrics on", "Captions and lyrics on" };
        ShowStatus(names[next], 1.2f);
    }
    // Off, repeat, shuffle, both; remembered like the spoken commands.
    void CycleModes() {
        const int next = ((music_.RepeatOn() ? 1 : 0) + (music_.ShuffleOn() ? 2 : 0) + 1) % 4;
        std::string out;
        music_.Control(next & 1 ? "repeat_on" : "repeat_off", "", out);
        if (((next & 2) != 0) != music_.ShuffleOn()) music_.Control(next & 2 ? "shuffle_on" : "shuffle_off", "", out);
        db_.SetSetting("music.repeat", next & 1 ? "1" : "0");
        db_.SetSetting("music.shuffle", next & 2 ? "1" : "0");
        static const char* const names[4] = { "Shuffle and repeat off", "Repeat on", "Shuffle on", "Shuffle and repeat on" };
        ShowStatus(names[next], 1.2f);
    }
    void TogglePlayback() {
        std::string out;
        const char* action = music_.IsPlaying() ? "pause" : "resume";
        // Nothing to resume: start the folder.
        if (!music_.Control(action, "", out) && !music_.Control("play", "", out)) ShowStatus(out.rfind("empty", 0) == 0 ? "No music in the music folder" : out);
        else ShowStatus(out, 1.5f);
    }

    // The pill shows without a mic (automatic) or after pressing I (manual).
    bool TextMode() const { return !voice_mode_ || manual_text_; }

    // The mic is muted while typing by choice, so room noise cannot start a reply.
    void SetManualText(bool on) {
        if (on == manual_text_ || (on && !voice_mode_)) return;
        if (on) CancelActiveTurn(); // instant preemption when switching to typing
        manual_text_ = on;
        ShowPointer();
        Cue(on);
        if (on) {
            muted_before_ = audio_.IsMicMuted();
            audio_.SetMicMuted(true);
        } else {
            audio_.SetMicMuted(muted_before_);
            pill_.Escape();
        }
    }

    // Voice interruption needs both switches; Esc and Space do not depend on it.
    bool VoiceBargeIn() {
        return db_.GetSettingInt("audio.aec_enabled", 1) != 0 && db_.GetSettingInt("audio.barge_in", 1) != 0;
    }

    void StartListener() {
        LoadWakeWord();
        listener_.SetBargeIn(VoiceBargeIn(), db_.GetSettingInt("audio.post_tts_cooldown_ms", 150));
        listener_.Start({
            // Only audible speech: while OS1E is still thinking, the user can simply go on.
            [this] { return speech_.IsSpeaking() && !speech_.IsSilentPacing(); },
            [this] {
                float s[128]{};
                audio_.OutputRingBuffer().peek_latest(s, 128);
                float sum = 0.0f;
                for (float v : s) sum += v * v;
                return std::sqrt(sum / 128.0f);
            },
            [this] { StopReply(); },
            [this](const std::string& said) {
                std::string text = said;
                if (!PassWakeWord(text)) return;
                // Under the lock, so the input is registered before any frame can show its reply.
                std::lock_guard<std::mutex> lock(note_mutex_);
                heard_text_ = text;
                end_cue_.store(true);
                if (reply_audible_.exchange(false)) {
                    heard_turn_ = brain_.Submit(text);
                    return;
                }
                bool merged = false;
                heard_turn_ = brain_.Continue(text, merged);
                if (merged) DropHeld(heard_turn_);
            },
            [this] { return music_.OutputRms(); },
            [this] { return echo_.Active(); },
            [this](const std::string& sound) {
                // With the wake word on, only during an exchange.
                if (!wake_on_.load() || (!music_.IsPlaying() && GetTickCount64() < awake_until_.load())) PostNote(heard_sound_, sound);
            } },
            db_.GetSettingFloat("vad.threshold", 0.5f), db_.GetSettingInt("vad.trailing_silence_ms", 600));
    }

    // Listener thread. With the wake word on, speech needs "Hey <name>"; for a few seconds after an
    // exchange the name may be left out, but never while music plays. False: not meant for OS1E.
    bool PassWakeWord(std::string& text) {
        if (!wake_on_.load()) return true;
        std::string name, rest;
        {
            std::lock_guard<std::mutex> lock(voice_mutex_);
            name = wake_name_;
        }
        const ULONGLONG now = GetTickCount64();
        if (StripWakeWord(text, name, rest)) {
            if (rest.empty()) { // just the name: the request follows
                named_until_.store(now + 8000);
                wake_cue_.store(true);
                return false;
            }
            text = rest;
        } else if (now >= named_until_.load() && (music_.IsPlaying() || now >= awake_until_.load())) {
            Trace("STT", "ignored, no wake word: " + text);
            return false;
        }
        named_until_.store(0);
        awake_until_.store(now + 8000);
        heard_cue_.store(true);
        return true;
    }

    void LoadWakeWord() {
        wake_on_.store(db_.GetSettingInt("voice.wake_word", 0) != 0);
        const std::string name = db_.GetActiveAssistantName();
        std::lock_guard<std::mutex> lock(voice_mutex_);
        wake_name_ = name;
    }

    void SendTyped() {
        std::string text;
        std::wstring image;
        pill_.Take(text, image);
        CancelActiveTurn();
        reply_audible_.store(false);
        end_cue_.store(false);
        brain_.Submit(text, image);
        gate_.Clear();
    }

    // Capture feeds the listener, so it stops first; then the child server is killed.
    void Shutdown() {
        if (shut_down_) return;
        shut_down_ = true;
        Trace("SYS", "shutting down");
        if (watcher_) watcher_->Stop();
        AbortVision(); // do not wait for a description that nobody will hear
        audio_.Stop();
        lyrics_.RequestStop(); // no new transcription while shutting down
        listener_.Stop();
        StopReply();
        // The session recap takes a moment (bounded); get the windows out of the way first.
        if (settings_win_) settings_win_->Hide();
        if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
        lyrics_.Shutdown();
        music_.Shutdown();
        echo_.Stop();
        brain_.Shutdown(); // recap first, then llama-server is killed
        DeleteTemporaryImages();
    }

    // Unified thread-safe preemption: immediately aborts active LLM stream/tools and silences TTS.
    void CancelActiveTurn() {
        std::lock_guard<std::mutex> lock(preempt_mutex_);
        end_cue_.store(false); // stopped replies end without a cue
        brain_.Interrupt();
        DropHeld(~0ULL);
        speech_.Stop();
    }

    // Replies wait while the user is talking.
    void DropHeld(unsigned long long before_turn) {
        std::lock_guard<std::mutex> lock(voice_mutex_);
        while (!held_.empty() && held_.front().second < before_turn) held_.pop_front();
    }
    void SpeakHeld() {
        std::lock_guard<std::mutex> lock(voice_mutex_);
        if (held_.empty() || listener_.UserActive()) return;
        reply_audible_.store(true);
        for (const auto& line : held_) {
            reply_turn_.store(line.second);
            speech_.Speak(line.first, voice_id_, voice_speed_, voice_device_);
        }
        held_.clear();
    }

    void StopReply() { CancelActiveTurn(); }

    // Brain thread. A three-second live preview, then the frame; the UI thread only draws it.
    bool LookWithCountdown(std::wstring name, const std::wstring& path, std::string& error) {
        if (name.empty()) {
            const std::vector<std::wstring> cameras = ListCameras();
            if (cameras.empty()) {
                error = "No camera is available.";
                return false;
            }
            name = cameras.front();
        }
        CountdownCamera camera;
        camera.open = [&] {
            CameraPreview::Reserve(true);
            look_preview_.Start(name);
        };
        camera.close = [this] {
            look_preview_.Stop();
            CameraPreview::Reserve(false);
        };
        camera.frames = [this] { return look_preview_.Frames(); };
        camera.failed = [this] { return look_preview_.Failed(); };
        camera.blocked = [this]() -> std::string {
            if (brain_.Tools().CameraOff()) return "The camera is currently turned off.";
            if (!db_.GetSettingInt("vision.enabled", 1)) return "Vision is disabled in Settings.";
            if (IsIconic(hwnd_)) return "Restore the OS1E window to see the camera preview first.";
            return "";
        };
        camera.cancelled = [this] { return brain_.Tools().Stopped(); };
        camera.capture = [&](std::string& why) { return CaptureCamera(name, path, why); };
        camera.show = [this](int seconds) { look_seconds_.store(seconds); };
        camera.now = [] { return static_cast<unsigned long long>(GetTickCount64()); };
        camera.wait = [] { Sleep(20); };
        const bool ok = RunCountdown(camera, error);
        if (!ok) {
            DeleteFileW(path.c_str());
            if (!brain_.Tools().Stopped()) PostNote(shown_title_, error);
        }
        return ok;
    }

    // Top-right card: the live picture and the seconds left.
    void DrawLookPreview(float w) {
        const int seconds = look_seconds_.load();
        if (!seconds) {
            look_pixels_.clear();
            return;
        }
        look_preview_.Latest(look_pixels_, look_width_, look_height_, look_seen_);
        // Under the island and its label while that is showing.
        const float top = island_.Visible() ? DynamicIsland::kTop + DynamicIsland::kHeight + 33.0f : 12.0f;
        const D2D1_RECT_F card = D2D1::RectF(w - 212.0f, top, w - 12.0f, top + 120.0f);
        brush_->SetColor(D2D1::ColorF(0.07f, 0.075f, 0.086f, 0.92f));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(card, 8.0f, 8.0f), brush_.Get());
        ComPtr<ID2D1Bitmap> picture;
        if (!look_pixels_.empty() && SUCCEEDED(rt_->CreateBitmap(D2D1::SizeU(look_width_, look_height_),
                look_pixels_.data(), look_width_ * 4, D2D1::BitmapProperties(D2D1::PixelFormat(
                    DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)), &picture))) {
            const float scale = (std::min)(192.0f / look_width_, 112.0f / look_height_);
            const float pw = look_width_ * scale, ph = look_height_ * scale;
            const float x = (card.left + card.right - pw) / 2.0f, y = (card.top + card.bottom - ph) / 2.0f;
            rt_->DrawBitmap(picture.Get(), D2D1::RectF(x, y, x + pw, y + ph));
        }
        ComPtr<IDWriteTextFormat> format;
        if (dwrite_ && SUCCEEDED(dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 48.0f, L"en-us", &format))) {
            format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            const wchar_t digit = static_cast<wchar_t>(L'0' + seconds);
            brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.6f)); // shadow, readable on any picture
            rt_->DrawText(&digit, 1, format.Get(), D2D1::RectF(card.left + 2, card.top + 2, card.right + 2,
                card.bottom + 2), brush_.Get());
            brush_->SetColor(Ink());
            rt_->DrawText(&digit, 1, format.Get(), card, brush_.Get());
        }
    }

    // Asked for every model round, and listing devices is not free: remembered for 10 s.
    bool HasCamera() {
        std::lock_guard<std::mutex> lock(camera_list_mutex_);
        const ULONGLONG now = GetTickCount64();
        if (!camera_checked_ || now - camera_checked_ > 10000) {
            has_camera_ = !ListCameras().empty();
            camera_checked_ = now;
        }
        return has_camera_;
    }

    void LoadVoice() {
        const std::string voice = db_.GetSetting("tts.voice_id", "af_sky");
        const float speed = db_.GetSettingFloat("tts.speed", 1.0f);
        const std::string device = db_.GetSetting("audio.output_device_id", "default");
        std::lock_guard<std::mutex> lock(voice_mutex_);
        voice_id_ = voice;
        voice_speed_ = speed;
        voice_device_.assign(device.begin(), device.end());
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
            debug_slow_age_ += dt;
            config_age_ += dt;
            if (config_age_ >= 1.0f) {
                config_age_ = 0.0f;
                UpdateInputMode(); // the input setting can change in Settings
                LoadCaptions();
                LoadAmbience();
                LoadVoice();
                LoadWakeWord();
                ApplyOutputDevice();
                echo_.SetEnabled(db_.GetSettingInt("audio.aec_enabled", 1) != 0);
                listener_.SetBargeIn(VoiceBargeIn(), db_.GetSettingInt("audio.post_tts_cooldown_ms", 150));
                listener_.Configure(db_.GetSettingFloat("vad.threshold", 0.5f),
                    db_.GetSettingInt("vad.trailing_silence_ms", 600));
            }
            UpdateScreenWeather(dt); // real time, before the animation clamp
            if (dt > 0.05f) dt = 0.05f;

            SpeakHeld();
            UpdateAnimation(dt);
            UpdateIsland(dt);
            UpdatePointer();
            Render();
            // Minimised, nothing is presented to pace the loop: wait for messages instead.
            // With nothing going on, about 30 frames a second are enough; input still wakes at once.
            if (IsIconic(hwnd_) || Calm()) MsgWaitForMultipleObjects(0, nullptr, FALSE, 30, QS_ALLINPUT);
            else Sleep(1);
        }
    }

private:
    // Only the slow idle waves are moving.
    bool Calm() {
        return quiet_for_ > 5.0f && morph_age_ > 5.0f && std::wstring(visual_source_) == L"idle" &&
            !listener_.UserActive() && !island_.IsOpen() && !look_seconds_.load();
    }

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
        switch (msg) { // a key, click, wheel or drop counts as the user's first interaction
        case WM_KEYDOWN: case WM_CHAR: case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_NCLBUTTONDOWN:
        case WM_NCRBUTTONDOWN: case WM_MOUSEWHEEL: case WM_DROPFILES:
            Reveal();
            break;
        }
        switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) ShowPointer();
            break;
        case WM_KILLFOCUS:
            ShowPointer();
            break;
        case WM_NCHITTEST: {
            LRESULT hit = DefWindowProcW(hwnd, msg, wParam, lParam);
            if (hit == HTCLIENT && island_.Visible()) { // the capsule is clickable, not a drag handle
                POINT p{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                ScreenToClient(hwnd, &p);
                if (island_.Contains(ViewWidth(), p.x * DipScale(), p.y * DipScale())) return HTCLIENT;
            }
            if (TextMode() && hit == HTCLIENT) {
                POINT p{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                ScreenToClient(hwnd, &p);
                const float s = DipScale();
                if (pill_.Contains(p.x * s, p.y * s)) return HTCLIENT;
            }
            if (fullscreen_) return hit; // nothing to drag
            return (hit == HTCLIENT) ? HTCAPTION : hit;
        }
        case WM_LBUTTONDOWN:
            CloseIslandOnOutsideClick();
            break;
        case WM_NCLBUTTONDOWN:
            CloseIslandOnOutsideClick();
            break;
        case WM_NCLBUTTONDBLCLK: // the draggable canvas in windowed mode
            if (wParam != HTCAPTION) break;
            ToggleFullscreen();
            return 0;
        case WM_LBUTTONDBLCLK: {
            const float x = static_cast<short>(LOWORD(lParam)) * DipScale(), y = static_cast<short>(HIWORD(lParam)) * DipScale();
            if (!island_.Contains(ViewWidth(), x, y) && !(TextMode() && pill_.Contains(x, y))) ToggleFullscreen();
            return 0;
        }
        case WM_NCRBUTTONUP:
        case WM_RBUTTONUP:
            UserDidSomething();
            ShowPointer();
            island_.Open();
            return 0;
        case WM_LBUTTONUP: {
            const float s = DipScale();
            const float px = static_cast<short>(LOWORD(lParam)) * s, py = static_cast<short>(HIWORD(lParam)) * s;
            if (island_.Contains(ViewWidth(), px, py)) {
                IslandClick(island_.ItemAt(ViewWidth(), px, py));
                return 0;
            }
            if (TextMode() && pill_.OnAttachButton(static_cast<short>(LOWORD(lParam)) * s,
                    static_cast<short>(HIWORD(lParam)) * s)) {
                pill_.Browse(hwnd);
            }
            return 0;
        }
        case WM_DROPFILES: {
            wchar_t path[MAX_PATH]{};
            if (TextMode() && DragQueryFileW(reinterpret_cast<HDROP>(wParam), 0, path, MAX_PATH)) pill_.Attach(path);
            DragFinish(reinterpret_cast<HDROP>(wParam));
            return 0;
        }
        case WM_CHAR: {
            const wchar_t c = static_cast<wchar_t>(wParam);
            if (GetKeyState(VK_CONTROL) & 0x8000) return 0;
            if (!TextMode()) {
                if (c == L'i' || c == L'I') SetManualText(true); // Action::TextInput
            } else if (manual_text_ && c == L'i' && pill_.Empty()) {
                SetManualText(false); // Shift+I types a capital I instead
            } else {
                // Only a key that edits the text stops the reply: Esc, Tab and the like arrive here too.
                const bool edits = (c >= 32 && c != 127) || (c == L'\b' && !pill_.Empty());
                if (edits && (brain_.IsBusy() || speech_.IsSpeaking())) CancelActiveTurn();
                if (pill_.Char(hwnd, c)) SendTyped();
            }
            return 0;
        }
        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC) { // streams may be dead without reporting it
                audio_.Restart();
                echo_.Restart();
                music_.Restart();
                UpdateInputMode();
            }
            return TRUE;
        case kMsgDevicesChanged:
            audio_.Restart();
            echo_.Restart();
            music_.Restart(); // also when the setting stays "default"
            UpdateInputMode();
            return 0;
        case WM_KEYDOWN:
            Wake();
            // Any key during the countdown calls the look off, then does its usual job.
            if (look_seconds_.load() && wParam != VK_SHIFT && wParam != VK_CONTROL && wParam != VK_MENU) {
                CancelActiveTurn();
            }
            if (MusicKey(wParam)) return 0;
        {
            Action action = KeyAction(static_cast<int>(wParam));
            if (action == Action::SoundMute && (GetKeyState(VK_SHIFT) & 0x8000)) action = Action::MuteMic;
            const bool repeat = (lParam & (1 << 30)) != 0; // toggles must not flicker while held
            if (wParam == VK_ESCAPE && island_.IsOpen()) {
                island_.Close();
                return 0;
            }
            if (wParam == VK_ESCAPE && show_help_) {
                show_help_ = false;
                return 0;
            }
            const bool toggle = action == Action::Help || action == Action::Debug || action == Action::Captions || action == Action::Lyrics ||
                action == Action::Fullscreen || action == Action::SoundMute || action == Action::MuteMic || action == Action::Camera;
            // While typing, letters belong to the pill; shortcuts need Ctrl.
            if (TextMode()) {
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (ctrl && action == Action::Paste) {
                    if (brain_.IsBusy() || speech_.IsSpeaking()) CancelActiveTurn();
                    pill_.Paste(hwnd);
                }
                else if (ctrl && toggle && !repeat) Perform(action);
                else if (wParam == VK_ESCAPE) {
                    if (!pill_.Empty()) {
                        pill_.Escape();
                    } else {
                        StopReply();
                        SetManualText(false);
                    }
                }
                return 0;
            }
            if (!(toggle && repeat)) Perform(action);
            return 0;
        }
        case WM_MOUSEWHEEL:
            if (show_help_) help_scroll_ -= GET_WHEEL_DELTA_WPARAM(wParam) / 120.0f * 40.0f;
            else MusicWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        case WM_DPICHANGED: {
            const UINT dpi = HIWORD(wParam);
            if (rt_) rt_->SetDpi(static_cast<float>(dpi), static_cast<float>(dpi));
            const RECT* to = reinterpret_cast<const RECT*>(lParam);
            MONITORINFO mi{ sizeof(mi) };
            if (fullscreen_ && GetMonitorInfoW(MonitorFromRect(to, MONITOR_DEFAULTTONEAREST), &mi)) to = &mi.rcMonitor;
            SetWindowPos(hwnd, nullptr, to->left, to->top, to->right - to->left, to->bottom - to->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED && look_seconds_.load()) CancelActiveTurn();
            if (rt_ && wParam != SIZE_MINIMIZED) {
                RECT rc;
                GetClientRect(hwnd_, &rc);
                rt_->Resize(D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top));
            }
            return 0;
        case WM_ENDSESSION:
            if (wParam) Shutdown(); // Windows is logging off or shutting down
            return 0;
        case WM_DESTROY:
            SetPointerHidden(false);
            Shutdown();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void ToggleOnTop() {
        if (!SetWindowPos(hwnd_, always_on_top_ ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) return;
        always_on_top_ = !always_on_top_;
        if (!db_.SetSetting("window.always_on_top", always_on_top_ ? "1" : "0")) ShowStatus("The setting could not be saved");
        else ShowStatus(always_on_top_ ? "Always on top" : "Not on top");
    }

    void ToggleFullscreen() {
        if (!fullscreen_) {
            MONITORINFO mi{ sizeof(mi) };
            if (!GetWindowRect(hwnd_, &windowed_rect_) ||
                !GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi)) return;
            fullscreen_ = true;
            SetFrameMargins(0);
            const RECT& r = mi.rcMonitor;
            SetWindowPos(hwnd_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                SWP_NOZORDER | SWP_FRAMECHANGED);
        } else {
            fullscreen_ = false;
            SetFrameMargins(1);
            const RECT& r = windowed_rect_;
            SetWindowPos(hwnd_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                SWP_NOZORDER | SWP_FRAMECHANGED);
        }
        ShowPointer();
    }

    // The only place that touches Windows' cursor display counter: one hide, one show.
    void SetPointerHidden(bool hidden) {
        if (hidden == cursor_hidden_) return;
        cursor_hidden_ = hidden;
        ShowCursor(hidden ? FALSE : TRUE);
    }
    void ShowPointer() { // and restart the idle time
        mouse_used_at_ = GetTickCount64();
        SetPointerHidden(false);
    }

    // Fullscreen only: hidden after 2.5 s without mouse movement or buttons. The position is
    // polled every frame, which also covers moves over areas Windows reports as caption.
    void UpdatePointer() {
        POINT at{};
        GetCursorPos(&at);
        const bool used = at.x != mouse_at_.x || at.y != mouse_at_.y ||
            ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000);
        mouse_at_ = at;
        // Not while typing, nor while another window (Settings, a dialog) is in front or under the pointer.
        if (used || !fullscreen_ || manual_text_ || !pill_.Empty() || island_.IsOpen() || GetForegroundWindow() != hwnd_ ||
            WindowFromPoint(at) != hwnd_) {
            ShowPointer();
        } else if (GetTickCount64() - mouse_used_at_ >= 2500) {
            SetPointerHidden(true);
        }
    }

    // Where the overlay's content may end: above the input pill, version label and caption strip.
    float DebugLimit(float h) const { return TextMode() ? h * 0.76f - 28.0f : h - 28.0f; }

    // Text for the two halves of the overlay, rebuilt a few times a second.
    void RefreshDebugText() {
        auto widen = [](const std::string& s) {
            const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
            std::wstring w(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
            for (wchar_t& ch : w) {
                if (ch == L'\n' || ch == L'\r') ch = L' '; // one entry, one line
            }
            return w;
        };
        const Listener::Status heard = listener_.GetStatus();
        const Brain::Status thought = brain_.GetStatus();

        std::wstring activity;
        auto section = [&](const wchar_t* title, const std::deque<std::string>& lines) {
            activity += title;
            if (lines.empty()) activity += L"\n   (none yet)";
            for (const std::string& line : lines) activity += L"\n   " + widen(line);
            activity += L"\n";
        };
        section(L"Last heard", heard.recent);
        section(L"Last replies", thought.replies);
        section(L"Last tool calls", thought.tools);
        std::wstring used;
        auto add = [&](bool on, const wchar_t* name) {
            if (on) used += (used.empty() ? L"" : L", ") + std::wstring(name);
        };
        add(heard.segments > 0, L"Silero VAD");
        add(!heard.recent.empty(), L"Whisper STT");
        add(!speech_.RecentSpoken().empty(), L"Kokoro TTS");
        add(thought.turns > 0, L"Qwen3, SQLite memory");
        activity += L"Modules used: " + (used.empty() ? std::wstring(L"none") : used);

        // Database and GPU queries are slower-changing.
        if (debug_slow_age_ >= 1.0f || debug_gpu_.empty()) {
            debug_slow_age_ = 0.0f;
            const GpuTelemetry now = QueryGpuTelemetry(
                static_cast<uint64_t>(db_.GetSettingInt("gpu.min_vram_mb", 8192)));
            debug_gpu_ = L"GPU " + now.adapter_name + L"   VRAM free " + std::to_wstring(now.free_vram_mb) + L" / " +
                std::to_wstring(now.total_vram_mb) + L" MB   Models " +
                (SettingsWindow::AreRequiredModelsPresent() ? L"present" : L"MISSING") + L"   Assistant " +
                widen(db_.GetActiveAssistantName());
        }
        RECT rc;
        GetClientRect(hwnd_, &rc);
        wchar_t frame[200], levels[200];
        swprintf_s(frame, L"%.0f FPS (%.1f ms)   Window %ldx%ld px, %u DPI%ls", fps_,
            fps_ > 0.0f ? 1000.0f / fps_ : 0.0f, rc.right, rc.bottom, GetDpiForWindow(hwnd_),
            fullscreen_ ? L", fullscreen" : L"");
        swprintf_s(levels, L"Mic RMS %.4f%ls   Output level %.3f", audio_.GetMicRmsLevel(),
            audio_.IsMicMuted() ? L" (muted)" : L"", out_amp_);
        const std::wstring listener = !voice_mode_ ? std::wstring(L"off (no microphone)")
            : manual_text_ ? std::wstring(L"muted while typing") : widen(heard.state);
        const std::wstring telemetry = std::wstring(frame) + L"\n" + debug_gpu_ + L"\n" + levels + L"   Listener " +
            listener + L"\nVAD " + std::to_wstring(static_cast<int>(heard.probability * 100)) + L"%   segments " +
            std::to_wstring(heard.segments) + L"   barge-ins " + std::to_wstring(heard.barge_ins) + L"   STT " +
            std::to_wstring(heard.stt_ms) + L" ms   Qwen3 " + widen(thought.state) + L", first sentence " +
            std::to_wstring(thought.first_sentence_ms) + L" ms, facts " + std::to_wstring(thought.memory_facts) +
            L"\nCamera " + (CameraBusy() ? L"capturing" : L"idle") + L"   AEC " + (echo_.Active() ? L"on" : L"off") +
            L"   Visualizer " + visual_source_ + (chrome_ < 0.5f ? L" (quiet screen)" : L"") + L"   Last vision " +
            (thought.vision_source.empty() ? std::wstring(L"none") : widen(thought.vision_source)) +
            L"\nMusic " + widen(music_.StatusText()) + L"\nLyrics " + widen(lyrics_.Status()) + L"   Idle " +
            std::to_wstring(static_cast<int>(idle_for_)) + L" s" + (idle_for_ >= idle_after_ ? L" (ambient)" : L"") +
            (brain_.QuietSeconds() ? L"   Quiet " + std::to_wstring(brain_.QuietSeconds() / 60) + L" min " +
                std::to_wstring(brain_.QuietSeconds() % 60) + L" s left" : std::wstring());

        if (activity != debug_activity_text_) {
            debug_activity_text_ = activity;
            debug_activity_.Reset();
        }
        if (telemetry != debug_telemetry_text_) {
            debug_telemetry_text_ = telemetry;
            debug_telemetry_.Reset();
        }
    }

    // One line per entry, cut with an ellipsis at the window edge.
    ComPtr<IDWriteTextLayout> DebugLayout(const std::wstring& text, float width) {
        ComPtr<IDWriteTextLayout> layout;
        if (!debug_format_) {
            if (!dwrite_ || FAILED(dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"en-us", &debug_format_))) {
                return layout;
            }
            debug_format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ComPtr<IDWriteInlineObject> ellipsis;
            const DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(debug_format_.Get(), &ellipsis))) {
                debug_format_->SetTrimming(&trimming, ellipsis.Get());
            }
        }
        dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), debug_format_.Get(), width, 2000.0f,
            &layout);
        return layout;
    }

    // Commands and shortcuts from the registry, in as many columns as fit. The text shrinks
    // until it fits; below the smallest size the mouse wheel scrolls.
    void BuildHelp(float width, float room) {
        auto widen = [](const std::string& text) {
            std::wstring w(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &w[0], static_cast<int>(w.size()));
            return w;
        };
        const std::vector<HelpLine> lines = HelpLines();
        const int columns = width >= 960.0f ? 4 : width >= 600.0f ? 3 : width >= 380.0f ? 2 : 1;
        const float column = width / columns - 12.0f;
        size_t total = 0;
        for (const HelpLine& line : lines) total += line.keys.size() + line.what.size() + 12;
        const float largest = (std::max)(11.0f, (std::min)(15.0f, width / 80.0f));
        for (float points = largest; points >= 8.5f; points -= 0.5f) {
            ComPtr<IDWriteTextFormat> format;
            if (!dwrite_ || FAILED(dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, points, L"en-us", &format))) return;
            std::vector<std::wstring> text(columns);
            std::vector<std::vector<DWRITE_TEXT_RANGE>> bold(columns);
            size_t done = 0;
            int at = 0;
            for (const HelpLine& line : lines) {
                // Move on at a heading once this column has had its share.
                if (at + 1 < columns && done >= total * (at + 1) / columns - (line.heading ? total / (columns * 4) : 0)) ++at;
                done += line.keys.size() + line.what.size() + 12;
                std::wstring& t = text[at];
                if (!t.empty()) t += line.heading ? L"\n\n" : L"\n";
                const std::wstring keys = widen(line.keys);
                if (line.heading) bold[at].push_back({ static_cast<UINT32>(t.size()), static_cast<UINT32>(keys.size()) });
                t += keys;
                if (!line.heading) t += L"  \x2013  " + widen(line.what);
            }
            help_columns_.clear();
            help_height_ = 0.0f;
            for (int i = 0; i < columns; ++i) {
                ComPtr<IDWriteTextLayout> layout;
                if (FAILED(dwrite_->CreateTextLayout(text[i].c_str(), static_cast<UINT32>(text[i].size()), format.Get(),
                        column, 4000.0f, &layout))) return;
                for (const DWRITE_TEXT_RANGE& range : bold[i]) layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
                DWRITE_TEXT_METRICS size{};
                layout->GetMetrics(&size);
                help_height_ = (std::max)(help_height_, size.height);
                help_columns_.push_back(layout);
            }
            if (help_height_ <= room) break;
        }
    }

    void DrawHelpOverlay(float w, float h, float limit) {
        brush_->SetColor(D2D1::ColorF(0.07f, 0.075f, 0.086f, 0.88f));
        rt_->FillRectangle(D2D1::RectF(0, 0, w, h), brush_.Get());
        const float width = w - 32.0f, room = limit - 12.0f;
        if (width < 50.0f || room < 30.0f) return;
        if (width != help_width_ || room != help_room_ || help_columns_.empty()) {
            help_width_ = width;
            help_room_ = room;
            BuildHelp(width, room);
        }
        if (help_columns_.empty()) return;
        help_scroll_ = (std::max)(0.0f, (std::min)(help_scroll_, help_height_ - room));
        brush_->SetColor(Ink(1.0f));
        rt_->PushAxisAlignedClip(D2D1::RectF(0, 10.0f, w, limit), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        const float step = width / help_columns_.size();
        for (size_t i = 0; i < help_columns_.size(); ++i) {
            rt_->DrawTextLayout(D2D1::Point2F(16.0f + step * i, 12.0f - help_scroll_), help_columns_[i].Get(), brush_.Get());
        }
        rt_->PopAxisAlignedClip();
    }

    // Full-window backdrop: recent activity on top, live telemetry at the bottom.
    void DrawDebugOverlay(float w, float h, float limit) {
        if (debug_age_ >= 0.25f) {
            debug_age_ = 0.0f;
            RefreshDebugText();
        }
        brush_->SetColor(D2D1::ColorF(0.07f, 0.075f, 0.086f, 0.84f));
        rt_->FillRectangle(D2D1::RectF(0, 0, w, h), brush_.Get());

        const float width = w - 32.0f;
        if (width < 50.0f) return;
        if (width != debug_width_) {
            debug_width_ = width;
            debug_activity_.Reset();
            debug_telemetry_.Reset();
        }
        if (!debug_activity_) debug_activity_ = DebugLayout(debug_activity_text_, width);
        if (!debug_telemetry_) debug_telemetry_ = DebugLayout(debug_telemetry_text_, width);
        if (!debug_activity_ || !debug_telemetry_) return;

        DWRITE_TEXT_METRICS size{};
        debug_telemetry_->GetMetrics(&size);
        const float split = (std::max)(10.0f, limit - size.height);
        brush_->SetColor(Ink(1.0f));
        rt_->PushAxisAlignedClip(D2D1::RectF(0, 8.0f, w, split - 8.0f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt_->DrawTextLayout(D2D1::Point2F(16.0f, 10.0f), debug_activity_.Get(), brush_.Get());
        rt_->PopAxisAlignedClip();
        rt_->PushAxisAlignedClip(D2D1::RectF(0, split, w, limit), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt_->DrawTextLayout(D2D1::Point2F(16.0f, split), debug_telemetry_.Get(), brush_.Get());
        rt_->PopAxisAlignedClip();
        brush_->SetColor(Ink(0.3f));
        rt_->DrawLine(D2D1::Point2F(16.0f, split - 4.0f), D2D1::Point2F(w - 16.0f, split - 4.0f), brush_.Get(), 1.0f);
    }

    // Pointer in DIPs; false when it is over another window.
    bool PointerDips(float& x, float& y) const {
        POINT p{};
        GetCursorPos(&p);
        const bool inside = WindowFromPoint(p) == hwnd_;
        ScreenToClient(hwnd_, &p);
        x = p.x * DipScale();
        y = p.y * DipScale();
        return inside;
    }
    float ViewWidth() const {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        return rc.right * DipScale();
    }

    void UpdateIsland(float dt) {
        float x = 0.0f, y = 0.0f;
        const bool inside = PointerDips(x, y);
        const bool button = ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) != 0;
        island_.Update(dt, ViewWidth(), x, y, inside, button);
    }

    void IslandClick(int item) {
        UserDidSomething();
        switch (item) {
        case DynamicIsland::Mic: Perform(Action::MuteMic); break;
        case DynamicIsland::Sound: Perform(Action::SoundMute); break;
        case DynamicIsland::Camera: Perform(Action::Camera); break;
        case DynamicIsland::TextInput: SetManualText(!manual_text_); island_.Close(); break;
        case DynamicIsland::Captions: CycleTexts(); break;
        case DynamicIsland::Play: TogglePlayback(); break;
        case DynamicIsland::Modes: CycleModes(); break;
        case DynamicIsland::Pin: ToggleOnTop(); break;
        case DynamicIsland::Fullscreen: ToggleFullscreen(); break;
        case DynamicIsland::Memory: island_.Close(); settings_win_->Show(hwnd_, 2); break;
        case DynamicIsland::Settings: island_.Close(); settings_win_->Show(hwnd_, 0); break;
        case DynamicIsland::Exit: PostMessageW(hwnd_, WM_CLOSE, 0, 0); break;
        }
    }

    // A click elsewhere closes the island; the click itself (dragging included) goes on.
    void CloseIslandOnOutsideClick() {
        float x = 0.0f, y = 0.0f;
        PointerDips(x, y);
        if (island_.IsOpen() && !island_.Contains(ViewWidth(), x, y)) island_.Close();
    }

    HRESULT CreateDeviceResources() {
        if (rt_) return S_OK;
        RECT rc;
        GetClientRect(hwnd_, &rc);
        D2D1_SIZE_U size = D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top);
        const float dpi = static_cast<float>(GetDpiForWindow(hwnd_));
        return factory_->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi),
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

        // Typing means the I pill is open, or there is text in the permanent (no mic) pill.
        typing_.store(manual_text_ || (!voice_mode_ && !pill_.Empty()));
        const bool speaking = speech_.IsSpeaking() && !speech_.IsSilentPacing();
        const bool input = typing_.load() || listener_.UserActive() || brain_.IsBusy();
        if (speaking || input) {
            visual_source_ = L"assistant";
        } else if (music_.IsPlaying()) {
            // After ducking, wait until the volume is mostly back before following the music.
            if (visual_source_ != std::wstring(L"assistant") || music_.Gain() > 0.6f) visual_source_ = L"music";
            if (visual_source_ == std::wstring(L"music")) target_out = (std::min)(1.0f, music_.OutputRms() * 4.0f);
        } else {
            visual_source_ = L"idle";
        }
        out_amp_ += (target_out - out_amp_) * (std::min)(1.0f, dt * 14.0f);
        UpdateDance(dt);
        TakeNotes(dt);
        UpdateAmbience(dt, input);
        std::wstring track;
        double position = 0.0;
        if (!music_.Current(track, position)) track.clear();
        lyric_ = lyrics_.Line(track, position);
        // Idle: the same waves, moving more slowly with a deeper, calmer breath.
        wave_time_ += dt * (1.0f - 0.7f * dim_) * (soft_left_ > 0.0f ? 0.35f : 1.0f);
        breath_phase_ += dt * (1.6f - 0.8f * dim_);

        // While the mic is idle the mic line and version label fade away. Any exchange brings
        // them back at once, and they stay for a few seconds so short pauses do not flicker.
        if (input || speech_.IsSpeaking()) quiet_for_ = 0.0f;
        else quiet_for_ += dt;
        // The mic line leaves about a second into OS1E's own speech and is back the moment the
        // user is heard. Short gaps between sentences do not count as the end.
        const bool user = listener_.UserActive();
        speech_gap_ = speaking ? 0.0f : speech_gap_ + dt;
        if (user || speech_gap_ > 0.5f) spoken_for_ = 0.0f;
        else if (speaking) spoken_for_ += dt;
        if (user) mic_line_ = 1.0f;
        else mic_line_ = (std::max)(0.0f, (std::min)(1.0f, mic_line_ + (spoken_for_ > 1.0f ? -4.0f : 4.0f) * dt));
        // After a reply to something said aloud, the listening cue again: "your turn".
        if (end_cue_ && reply_audible_ && !user && !brain_.IsBusy() && !speech_.IsSpeaking() && speech_gap_ > 0.3f) {
            end_cue_ = false;
            if (!wake_on_.load()) Cue(false, true);
            else if (!music_.IsPlaying()) { // the follow-up window opens
                listening_open_ = true;
                Cue(true, true);
            }
        }
        // From launch they stay hidden until the first speech or interaction; debug and
        // Settings show them meanwhile.
        morph_age_ += dt;
        if (listener_.UserActive() || input) Reveal();
        const bool looking = show_debug_ || (settings_win_ && settings_win_->IsVisible());
        const float shown = (awaiting_user_ ? looking : quiet_for_ < 3.0f) ? 1.0f : 0.0f;
        chrome_ += (shown - chrome_) * (std::min)(1.0f, dt * (shown > chrome_ ? 14.0f : 4.0f));
    }

    // The top wave's music moves: fast attack, slower release, all fading out with the music.
    void UpdateDance(float dt) {
        const bool music = std::wstring(visual_source_) == L"music";
        const BeatLevels now = music ? music_.Beats() : BeatLevels{};
        auto follow = [dt](float& value, float target) {
            value += (target - value) * (std::min)(1.0f, dt * (target > value ? 30.0f : 9.0f));
        };
        follow(bass_, now.bass);
        follow(voice_, now.voice);
        follow(high_, now.high);
        follow(pulse_, now.pulse);
        dance_ += ((music ? 1.0f : 0.0f) - dance_) * (std::min)(1.0f, dt * 3.0f);
        if (now.bpm > 0.0f) tempo_ += (now.bpm - tempo_) * (std::min)(1.0f, dt * 1.5f);
        beats_turned_ = std::fmod(beats_turned_ + dt * tempo_ / 60.0f, 8.0f); // in beats
        jitter_ = std::fmod(jitter_ + dt * 38.0f, 6.2831853f);
    }

    // Visualizer-coloured text on the app background between the two bands, one sentence at a time.
    void DrawCaption(const std::string& text, float w, float top, float bottom, float h) {
        if (text.empty() || !dwrite_ || w < 120.0f || bottom - top < 16.0f) return;
        const float width = (std::min)(w - 80.0f, 900.0f), room = bottom - top;

        if (text != caption_text_ || width != caption_width_ || room != caption_room_) {
            caption_layout_.Reset();
            std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0), 0);
            MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), &wide[0],
                static_cast<int>(wide.size()));
            // Shrink long sentences until they fit.
            for (float points = (std::max)(18.0f, h * 0.04f); points >= 10.0f; points -= 1.0f) {
                ComPtr<IDWriteTextFormat> format;
                if (FAILED(dwrite_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, points, L"en-us", &format))) return;
                format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                caption_layout_.Reset();
                DWRITE_TEXT_METRICS size{};
                if (FAILED(dwrite_->CreateTextLayout(wide.c_str(), static_cast<UINT32>(wide.size()), format.Get(), width,
                        1000.0f, &caption_layout_)) || FAILED(caption_layout_->GetMetrics(&size))) return;
                caption_height_ = size.height;
                if (size.height <= room) break;
            }
            caption_text_ = text;
            caption_width_ = width;
            caption_room_ = room;
        }
        if (!caption_layout_) return;
        brush_->SetColor(Ink()); // visualizer cream
        rt_->PushAxisAlignedClip(D2D1::RectF(0, top, w, bottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        const float y = top + (std::max)(0.0f, (room - caption_height_) / 2.0f);
        rt_->DrawTextLayout(D2D1::Point2F((w - width) / 2.0f, y), caption_layout_.Get(), brush_.Get());
        rt_->PopAxisAlignedClip();
    }

    void Render() {
        if (IsIconic(hwnd_) || FAILED(CreateDeviceResources())) return;
        if (!brush_ && FAILED(rt_->CreateSolidColorBrush(Ink(), &brush_))) return;
        const D2D1_SIZE_F area = rt_->GetSize();
        if (area.width < 1.0f || area.height < 1.0f) return;

        rt_->BeginDraw();
        D2D1_SIZE_F sz = rt_->GetSize();
        const float w = sz.width;
        const float h = sz.height;

        // 1. Terracotta radial vignette background (#C94E30 center -> #A8391E edges)
        if (!bg_brush_ || bg_size_.width != w || bg_size_.height != h) {
            bg_brush_.Reset();
            ComPtr<ID2D1GradientStopCollection> stops;
            D2D1_GRADIENT_STOP gstops[2] = {
                { 0.0f, D2D1::ColorF(kScreenCenter) },
                { 1.0f, D2D1::ColorF(kScreenEdge) }
            };
            if (SUCCEEDED(rt_->CreateGradientStopCollection(gstops, 2, stops.GetAddressOf()))) {
                D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props = D2D1::RadialGradientBrushProperties(
                    D2D1::Point2F(w * 0.5f, h * 0.45f), D2D1::Point2F(0, 0), w * 0.65f, h * 0.65f);
                rt_->CreateRadialGradientBrush(props, stops.Get(), bg_brush_.GetAddressOf());
            }
            bg_size_ = D2D1::SizeF(w, h);
        }
        if (bg_brush_) rt_->FillRectangle(D2D1::RectF(0, 0, w, h), bg_brush_.Get());

        // 2. Subtle 1px hairline inner stroke rgba(243, 223, 210, 0.14)
        brush_->SetColor(Ink(0.14f));
        rt_->DrawRectangle(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), brush_.Get(), 1.0f);

        // 3. Top Analyzer (Output / Assistant Voice) — multi-loop sinusoidal infinity signature
        const float out_cx = w * 0.5f;
        const float out_cy = h * 0.40f;
        const float breath = 0.18f + (0.05f + 0.05f * dim_) * std::sin(breath_phase_) + out_amp_ * 0.85f +
            // A brief ripple for laughter.
            (laugh_left_ > 0.0f ? 0.16f * (laugh_left_ / 1.6f) * std::sin(laugh_left_ * 18.0f) : 0.0f) +
            dance_ * (0.35f * bass_ + 0.3f * pulse_ - 0.2f);
        // With music: the loops turn half a round per beat, the figure sways over four beats and
        // swells on each one.
        const float turn = beats_turned_ * 3.1415927f;
        const float sway = dance_ * 0.12f * std::sin(beats_turned_ * 1.5707963f);
        const float sway_cos = std::cos(sway), sway_sin = std::sin(sway);
        const float wide = w * 0.14f * (1.0f + dance_ * (0.14f * pulse_ + 0.05f * bass_));

        for (int layer = 0; layer < 3; ++layer) {
            float alpha = (layer == 0) ? 0.92f : (layer == 1 ? 0.38f : 0.16f);
            float stroke_w = (layer == 0) ? 2.2f : (layer == 1 ? 4.5f : 8.0f);
            stroke_w *= 1.0f + dance_ * (0.7f * pulse_ + 0.3f * bass_);
            float phase = wave_time_ * (1.8f + layer * 0.35f) + layer * 0.6f + dance_ * turn * (1.0f + layer * 0.25f);

            brush_->SetColor(Ink(alpha));

            ComPtr<ID2D1PathGeometry> path;
            factory_->CreatePathGeometry(path.GetAddressOf());
            ComPtr<ID2D1GeometrySink> sink;
            if (path && SUCCEEDED(path->Open(sink.GetAddressOf()))) {
                const int steps = 160;
                for (int i = 0; i <= steps; ++i) {
                    float t = (static_cast<float>(i) / steps) * 6.2831853f;
                    float x = out_cx + std::sin(t) * wide;
                    float y = out_cy + std::sin(2.0f * t + phase) * (h * 0.11f * breath)
                        + std::cos(3.0f * t - phase * 0.7f) * (h * 0.03f * breath);
                    if (dance_ > 0.01f) {
                        // Voice ripples the line, treble makes it vibrate.
                        y += dance_ * h * (0.022f * voice_ * std::sin(7.0f * t + phase * 2.0f)
                            + 0.011f * high_ * std::sin(31.0f * t + jitter_ + layer));
                        const float dx = x - out_cx, dy = y - out_cy;
                        x = out_cx + dx * sway_cos - dy * sway_sin;
                        y = out_cy + dx * sway_sin + dy * sway_cos;
                    }
                    if (morph_age_ < kMorphSeconds) {
                        const MorphPoint p = MorphAt(morph_, t, morph_age_, { x - out_cx, y - out_cy }, w * 0.14f);
                        x = out_cx + p.x;
                        y = out_cy + p.y;
                    }
                    if (i == 0) sink->BeginFigure(D2D1::Point2F(x, y), D2D1_FIGURE_BEGIN_HOLLOW);
                    else sink->AddLine(D2D1::Point2F(x, y));
                }
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                rt_->DrawGeometry(path.Get(), brush_.Get(), stroke_w);
            }
        }

        if (!TextMode()) {
        // 4. Bottom Analyzer (Mic / User Input) — crisp horizontal precision micro-waveform
        float mic_samples[128]{};
        audio_.MicRingBuffer().peek_latest(mic_samples, 128);
        const float mic_y = h * 0.76f;
        const float mic_left = w * 0.3848f; // centred
        const float mic_width = w * 0.2304f;

        float mic_alpha = chrome_ * mic_line_ * (audio_.IsMicMuted() ? 0.22f : (0.55f + 0.40f * mic_amp_));
        brush_->SetColor(Ink(mic_alpha));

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
            rt_->DrawGeometry(mic_path.Get(), brush_.Get(), 1.8f);
        }

        }

        if (!show_debug_ && !show_help_) {
            brush_->SetColor(Ink());
            DrawScreenInfo(rt_.Get(), dwrite_.Get(), brush_.Get(), w, h, info_);
        }

        // The overlay keeps clear of a caption strip and the pill, which are drawn above it.
        std::string words = caption_; // what was heard, then the reply
        if (words.empty() && lyrics_shown_) words = lyric_;
        if (words.empty()) words = ambient_text_;
        if (!status_text_.empty()) words = status_text_;
        const bool captioned = !words.empty();
        float caption_top = h * 0.53f, caption_bottom = TextMode() ? h * 0.76f - 26.0f : h * 0.72f;
        if (show_debug_ || show_help_) {
            float limit = DebugLimit(h);
            if (captioned) {
                caption_bottom = limit;
                caption_top = limit - 48.0f;
                limit = caption_top - 4.0f;
            }
            if (show_help_) DrawHelpOverlay(w, h, limit);
            else DrawDebugOverlay(w, h, limit);
        }
        if (TextMode()) pill_.Draw(rt_.Get(), version_font_.Get(), w, h, std::fmod(time_sec_, 1.0f) < 0.55f);
        if (captioned) DrawCaption(words, w, caption_top, caption_bottom, h);

        // 5. App name and version, bottom-left corner
        brush_->SetColor(Ink(0.65f * chrome_));
        if (version_font_) {
            const wchar_t* label = OS1E_NAME L" v" OS1E_VERSION;
            rt_->DrawText(label, static_cast<UINT32>(wcslen(label)), version_font_.Get(),
                D2D1::RectF(12.0f, h - 24.0f, 220.0f, h - 6.0f), brush_.Get());
        }

        DrawLookPreview(w); // under the dimming and the icon bar, like the rest

        if (dim_ > 0.001f) {
            brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.28f * dim_));
            rt_->FillRectangle(D2D1::RectF(0, 0, w, h), brush_.Get());
        }

        if (island_.Visible()) {
            DynamicIsland::State state;
            state.mic_muted = audio_.IsMicMuted();
            state.on_top = always_on_top_;
            state.camera_off = brain_.Tools().CameraOff();
            state.sound_muted = audio_.GetOutputVolume() <= 0.001f;
            state.text_input = TextMode();
            state.text_input_available = voice_mode_;
            state.captions = speech_.Captions();
            state.lyrics = lyrics_shown_;
            state.music_playing = music_.IsPlaying();
            state.shuffle = music_.ShuffleOn();
            state.repeat = music_.RepeatOn();
            state.fullscreen = fullscreen_;
            island_.Draw(rt_.Get(), factory_.Get(), dwrite_.Get(), brush_.Get(), w, kScreenInk, kScreenCenter, state);
        }

        HRESULT hr = rt_->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            rt_.Reset();
            brush_.Reset();
            bg_brush_.Reset();
            pill_.DiscardDeviceResources();
        }
    }

    ComApartment com_; // first member: destroyed last
    HWND hwnd_ = nullptr;
    ComPtr<ID2D1Factory> factory_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IDWriteTextFormat> version_font_;
    ComPtr<ID2D1HwndRenderTarget> rt_;
    ComPtr<ID2D1SolidColorBrush> brush_; // recoloured per use; recreated with rt_
    ComPtr<ID2D1RadialGradientBrush> bg_brush_; // for bg_size_
    D2D1_SIZE_F bg_size_{};
    ComPtr<IDWriteTextLayout> caption_layout_;
    std::string caption_text_;
    float caption_width_ = 0.0f, caption_room_ = 0.0f, caption_height_ = 0.0f;
    std::wstring output_device_;
    bool shut_down_ = false;

    Database db_;
    GpuTelemetry gpu_;
    EchoCanceller echo_; // declared first: the capture thread uses it
    WasapiAudioEngine audio_;
    SpeechEngine speech_{ audio_ };
    Listener listener_;
    Brain brain_{ db_ };
    MusicPlayer music_;
    Lyrics lyrics_;
    bool lyrics_generate_ = true;
    bool lyrics_shown_ = false;
    std::string lyric_;
    TextPill pill_;
    std::mutex preempt_mutex_;
    std::mutex voice_mutex_;
    std::mutex camera_list_mutex_;
    ULONGLONG camera_checked_ = 0;
    bool has_camera_ = false;
    std::string voice_id_ = "af_sky";
    float voice_speed_ = 1.0f;
    std::wstring voice_device_;
    DynamicIsland island_;
    DeviceWatcher* watcher_ = nullptr;
    bool voice_mode_ = true, mode_known_ = false;
    bool manual_text_ = false, muted_before_ = false;
    std::atomic<bool> mic_off_request_{ false };
    float mic_off_after_ = 0.0f;
    std::unique_ptr<SettingsWindow> settings_win_;

    bool always_on_top_ = true;
    bool fullscreen_ = false, cursor_hidden_ = false;
    POINT mouse_at_{};
    ULONGLONG mouse_used_at_ = 0;
    RECT windowed_rect_{};
    bool show_debug_ = false, show_help_ = false;
    int wheel_rest_ = 0;
    float help_scroll_ = 0.0f, help_width_ = 0.0f, help_room_ = 0.0f, help_height_ = 0.0f;
    std::vector<ComPtr<IDWriteTextLayout>> help_columns_;
    float fps_ = 0.0f;
    float debug_age_ = 0.0f;
    float config_age_ = 0.0f;
    float debug_slow_age_ = 0.0f, debug_width_ = 0.0f;
    std::wstring debug_gpu_, debug_activity_text_, debug_telemetry_text_;
    ComPtr<IDWriteTextFormat> debug_format_;
    ComPtr<IDWriteTextLayout> debug_activity_, debug_telemetry_;

    float time_sec_ = 0.0f;
    float wave_time_ = 0.0f, breath_phase_ = 0.0f;
    float bass_ = 0.0f, voice_ = 0.0f, high_ = 0.0f, pulse_ = 0.0f, dance_ = 0.0f;
    float tempo_ = 100.0f, beats_turned_ = 0.0f, jitter_ = 0.0f;
    bool night_dim_ = true;
    bool cues_ = false, ambient_dim_ = true, ambient_quotes_ = false;
    bool ambient_speaking_ = false;
    int segments_cued_ = 0;
    float idle_for_ = 0.0f, idle_after_ = 300.0f, dim_ = 0.0f;
    float since_quote_ = 0.0f, quote_every_ = 1800.0f, ambient_left_ = 0.0f;
    std::string ambient_text_, status_text_;
    float status_left_ = 0.0f;
    std::atomic<float> music_volume_{ 1.0f }; // independent of the assistant's volume
    CuePlayer cue_player_;
    float cue_volume_ = 0.7f;
    std::mutex note_mutex_;
    std::atomic<bool> wake_on_{ false }, wake_cue_{ false }, heard_cue_{ false };
    bool listening_open_ = false; // UI thread: a rising tone still awaits its falling one
    std::atomic<ULONGLONG> awake_until_{ 0 }, named_until_{ 0 };
    std::string wake_name_; // under voice_mutex_
    std::string heard_text_, heard_sound_, shown_title_, caption_, overlay_request_;
    unsigned long long heard_turn_ = 0; // under note_mutex_
    std::atomic<unsigned long long> reply_turn_{ 0 };
    std::atomic<bool> reply_audible_{ false }; // part of the current reply was sent to the voice
    std::deque<std::pair<std::string, unsigned long long>> held_; // sentence, turn; under voice_mutex_
    CaptionGate gate_;
    float laugh_left_ = 0.0f, soft_left_ = 0.0f, cough_wait_ = 0.0f;
    std::atomic<bool> dim_request_{ false };
    bool force_dim_ = false, dim_settled_ = false; // "go dark": until the next interaction
    POINT ambient_mouse_{};
    BuiltinTools quotes_{ db_ }; // own instance: the brain's runs on another thread
    float mic_amp_ = 0.0f;
    float out_amp_ = 0.0f;
    std::atomic<bool> end_cue_{ false };
    float mic_line_ = 1.0f, spoken_for_ = 0.0f, speech_gap_ = 0.0f;
    float chrome_ = 0.0f, quiet_for_ = 0.0f; // mic line and version label opacity
    bool awaiting_user_ = true;
    Morph morph_ = Morph::Line;
    float morph_age_ = 0.0f;
    const wchar_t* visual_source_ = L"idle";
    std::atomic<bool> typing_{ false }; // read by the music thread
    struct WeatherNow {
        bool ok = false;
        int code = 0;
        float celsius = 0.0f;
    };
    ScreenInfo info_;
    std::atomic<int> look_seconds_{ 0 }; // countdown on screen while above 0
    CameraPreview look_preview_;
    std::vector<unsigned char> look_pixels_; // UI thread only
    int look_width_ = 0, look_height_ = 0;
    unsigned look_seen_ = 0;
    BuiltinTools screen_weather_{ db_ }; // used only by weather_job_
    std::string weather_place_;
    std::string weather_location_; // the setting, as last read by LoadAmbience()
    float weather_wait_ = 0.0f, weather_age_ = 0.0f;
    std::future<WeatherNow> weather_job_; // last: its destructor waits for the job first
};

} // namespace os1e

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    bool fullscreen = false, debug_log = false;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            fullscreen |= !wcscmp(argv[i], L"-f") || !wcscmp(argv[i], L"--fullscreen");
        }
        debug_log = os1e::DebugLogRequested(argc, argv);
        LocalFree(argv);
    }
    // models\, memory\, music\, bin\ and .cache\ are found from the executable, not from
    // wherever it was started: the folder above bin\, or the executable's own folder.
    wchar_t exe[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, exe, 32768);
    if (length && length < 32768) {
        std::wstring folder(exe, length);
        folder.erase(folder.find_last_of(L"\\/"));
        const size_t slash = folder.find_last_of(L"\\/");
        if (slash != std::wstring::npos && !_wcsicmp(folder.c_str() + slash + 1, L"bin")) folder.erase(slash);
        SetCurrentDirectoryW(folder.c_str());
    }
    CreateDirectoryW(L"memory", nullptr); // first run
    if (debug_log) { // before any subsystem
        CreateDirectoryW(L".cache", nullptr);
        os1e::TraceFile::Instance().Open(L".cache\\debug_log.txt");
        os1e::Trace("SYS", "debug log opened");
    }
    os1e::MainApp app;
    if (!app.Init(hInst, fullscreen)) return 1;
    return app.Run();
}
