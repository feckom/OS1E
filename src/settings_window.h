#pragma once

#include "db.h"
#include "log.h"
#include "text_select.h"
#include "gpu_info.h"
#include "audio_wasapi.h"
#include "speech.h"
#include "capture.h"
#include "model_usage.h"
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <functional>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

namespace os1e {

// Custom-drawn (Direct2D + DirectWrite) settings window. Immediate-mode:
// every paint lays out the active page and records its clickable regions.
// Changes are saved as soon as they are made.
class SettingsWindow {
public:
    SettingsWindow(Database& db, WasapiAudioEngine& audio, SpeechEngine& speech,
                   const GpuTelemetry& gpu);
    ~SettingsWindow();

    void Show(HWND parent, int initial_tab = -1);
    void Hide();
    bool IsVisible() const;
    static bool AreRequiredModelsPresent();

private:
    struct Hit {
        D2D1_RECT_F rect;
        std::function<void()> click;
        std::function<void(float)> drag; // receives mouse x in DIPs
    };
    struct Dropdown {
        int id = 0; // 0 = closed
        D2D1_RECT_F anchor{};
        std::vector<std::wstring> items;
        int selected = 0;
        std::function<void(int)> pick;
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateWindowOnce(HWND parent);
    void LoadState();
    void SaveEdits();
    void SaveSliders();
    void LoadLabels(); // text that paint must not query the database for
    void SwitchTab(int tab);
    void RefreshMemoryList();
    void StartDownload();
    void Redraw();

    // Drawing
    void Paint();
    void DrawAudioPage();
    void PlaySample();
    void DrawVisionPage();
    void TestCamera();
    void DrawMemoryPage();
    void DrawLogList(const D2D1_RECT_F& list);
    bool ShowingLog() const;
    void RefreshLog();
    // Text selection over the lines of the memory list or the debug log.
    void DrawLine(unsigned long long key, const std::wstring& text, const D2D1_RECT_F& r, IDWriteTextFormat* format,
                  UINT32 rgb, const std::wstring& query);
    std::vector<TextLine> AllLines() const;
    void FormatMemoryLines();
    void ProbeModels();
    std::vector<long long> model_sizes_;
    bool camera_off_ = false;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ink_brush_; // recreated with rt_
    void RestoreSnapshot(); // asks which one, and again before replacing
    std::vector<TextLine> mem_lines_;
    bool HasSelection() const { return !(sel_anchor_ == sel_caret_); }
    bool PositionAt(D2D1_POINT_2F point, TextPos& out) const;
    void ClearSelection() { sel_anchor_ = sel_caret_ = {}; }
    void SelectAll();
    void SelectWord();
    void CopySelection();
    void DragSelection();
    void DrawModelsPage();
    void DrawAdvancedPage();
    void DrawAboutPage();
    void LoadChangelog();
    void DrawScreenPage();
    void DrawDropdownOverlay();

    void Fill(const D2D1_RECT_F& r, UINT32 rgb, float radius = 0.0f, float alpha = 1.0f);
    void Stroke(const D2D1_RECT_F& r, UINT32 rgb, float radius = 0.0f);
    void Text(const std::wstring& s, const D2D1_RECT_F& r, IDWriteTextFormat* fmt, UINT32 rgb,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);
    bool Hovered(const D2D1_RECT_F& r) const;

    // Widgets
    void Card(float y, float height, const wchar_t* title);
    void Label(float y, const wchar_t* title, const wchar_t* hint = nullptr);
    void Button(const D2D1_RECT_F& r, const std::wstring& text, bool primary, bool enabled,
                std::function<void()> click);
    void Toggle(float y, bool value, std::function<void()> click);
    void Select(int id, float y, const std::vector<std::wstring>& items, int selected,
                std::function<void(int)> pick, float right_inset = 0.0f);
    void Slider(float y, float value, float lo, float hi, const std::wstring& readout,
                std::function<void(float)> set, float right_inset = 0.0f);
    void Field(HWND edit, const D2D1_RECT_F& r);

    Database& db_;
    WasapiAudioEngine& audio_;
    SpeechEngine& speech_;
    GpuTelemetry gpu_;

    HWND hwnd_ = nullptr;
    HWND edt_name_ = nullptr, edt_weather_ = nullptr, edt_search_ = nullptr;
    HFONT edit_font_ = nullptr;
    HBRUSH edit_brush_ = nullptr;

    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> rt_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> f_side_, f_side_on_; // side tabs
    Microsoft::WRL::ComPtr<IDWriteTextFormat> f_title_, f_head_, f_body_, f_small_;

    std::vector<Hit> hits_;
    std::vector<HWND> visible_edits_;
    Dropdown drop_;
    std::function<void(float)> dragging_;
    D2D1_POINT_2F mouse_{ -1.0f, -1.0f };
    float width_ = 0.0f, height_ = 0.0f;
    int active_tab_ = 0;

    // Settings state
    std::vector<AudioDeviceInfo> in_devices_, out_devices_;
    std::vector<std::wstring> cameras_;
    int in_sel_ = 0, out_sel_ = 0, voice_sel_ = 0, cam_sel_ = 0, filter_sel_ = 0;
    float cue_volume_ = 0.7f;
    float music_volume_ = 1.0f;
    float pause_ = 900.0f, vad_ = 0.5f, gain_ = 1.0f, volume_ = 0.85f, speed_ = 1.0f, turns_ = 14.0f, retention_ = 0.0f, mic_level_ = 0.0f;
    bool wake_word_ = false;
    bool barge_in_ = true, aec_ = true, vision_ = true, think_ = false, auto_facts_ = true, expressive_ = false;
    bool screen_[3] = {};
    bool cues_ = false, ambient_dim_ = true, night_dim_ = true, ambient_quotes_ = false;

    std::vector<MemoryRow> mem_rows_;
    int mem_sel_ = -1;
    int mem_scroll_ = 0;

    std::vector<LogEntry> log_rows_; // the filtered view of this run's debug log
    unsigned long long log_version_ = 0;
    std::wstring changes_version_;       // CHANGELOG.md section shown on the About page
    std::vector<std::wstring> changes_;  // its entries
    std::wstring log_query_;
    int log_scroll_ = 0, log_visible_ = 0;

    struct ShownLine { // what was painted, for hit-testing
        unsigned long long key;
        size_t length;
        D2D1_RECT_F rect;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    };
    std::vector<ShownLine> shown_lines_;
    TextPos sel_anchor_, sel_caret_;
    bool selecting_ = false;
    D2D1_RECT_F list_rect_{};

    bool downloading_ = false, camera_testing_ = false, captions_ = false;
    bool lyrics_shown_ = false, lyrics_generate_ = true;
    std::wstring assistant_name_, author_;
    unsigned ticks_ = 0;
    std::thread camera_thread_;
    void UpdatePreview();  // starts or stops the live feed to match what is shown
    CameraPreview preview_;
    ModelUsage usage_;   // sampled once a second on the Models tab
    std::vector<unsigned char> preview_pixels_;
    int preview_width_ = 0, preview_height_ = 0;
    unsigned preview_seen_ = 0;
    unsigned long long cpu_idle_ = 0, cpu_total_ = 0;
    float cpu_load_ = 0.0f;
    void SampleCpu();
    std::mutex camera_mutex_;
    std::wstring camera_note_;
    std::wstring download_note_;
};

} // namespace os1e
