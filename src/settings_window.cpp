#include "settings_window.h"
#include "ambient.h"
#include "capture.h"
#include "vision.h"
#include "version.h"
#include <fstream>
#include <iterator>
#include <sstream>
#include <windowsx.h>
#include <intrin.h>
#include <dwmapi.h>
#include <commdlg.h>
#pragma comment(lib, "comdlg32.lib")
#include <mfapi.h>
#include <mfidl.h>
#include <algorithm>
#pragma comment(lib, "advapi32.lib")
#include <cstdio>
#include <thread>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")

namespace os1e {

namespace {

constexpr UINT32 kBg = 0x121316, kSidebar = 0x0D0E10, kCard = 0x1A1C20, kField = 0x24272D,
                 kHover = 0x2E323A, kLine = 0x2A2D33, kText = 0xF3EDE9, kMuted = 0x969BA5,
                 kAccent = 0xC4492B, kAccentHot = 0xD8573A, kGood = 0x4CC38A, kBad = 0xE5A04C;

constexpr float kSide = 212.0f;           // sidebar width
constexpr float kLeft = kSide + 28.0f;    // content left edge
constexpr float kLabelW = 250.0f;         // label column inside a card

constexpr UINT kTimer = 1;
constexpr int kLogFilter = 6; // after the database tables: this run's log, never part of "Everything"
constexpr float kLogRow = 22.0f;
constexpr UINT kMsgDownloadDone = WM_APP + 1;
constexpr UINT kMsgCameraDone = WM_APP + 21;

const char* const kScreenKeys[] = { "screen.time", "screen.date", "screen.weather" };
// The whole window is drawn this much smaller than its layout units.
constexpr float kUiScale = 0.82f;

float UiScale(UINT dpi) { return dpi / 96.0f * kUiScale; }

const wchar_t* const kTabs[] = { L"Audio", L"Vision", L"Memory", L"Models", L"Advanced", L"Screen", L"About" };
const char* const kVoiceIds[] = { "af_sky", "af_heart", "bf_emma", "am_michael", "bm_george" };
const wchar_t* const kVoiceNames[] = { L"Sky  (af_sky)", L"Heart  (af_heart)", L"Emma  (bf_emma)",
                                       L"Michael  (am_michael)", L"George  (bm_george)" };
const char* const kTables[] = { "all", "sessions", "episodes", "facts", "tasks_reminders", "tool_logs" };

// `also`: a second file the model cannot work without.
struct ModelInfo { const wchar_t* name; const wchar_t* path; bool required; const wchar_t* also = nullptr; };
const ModelInfo kModels[] = {
    { L"Qwen3-4B Instruct (language)", L"models\\llm\\*.gguf", true },
    { L"Whisper small.en (speech to text)", L"models\\whisper\\*.bin", true },
    { L"Silero VAD (voice activity)", L"models\\vad\\*.onnx", true },
    { L"Kokoro (text to speech)", L"models\\tts\\*.onnx", true, L"models\\tts\\config.json" },
    { L"Kokoro voice embeddings", L"models\\tts\\voices*.bin", true },
    { L"VisionPsy2-850M (vision)", L"models\\visual\\VisionPsy2*.gguf", false },
    { L"VisionPsy2 projector (mmproj)", L"models\\visual\\mmproj*.gguf", false },
};

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring GetText(HWND h) {
    WCHAR buf[256]{};
    GetWindowTextW(h, buf, 256);
    return buf;
}

// Size in bytes of the first file matching the pattern, or -1 when absent.
long long FileSizeMatching(const wchar_t* pattern) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    FindClose(h);
    return (static_cast<long long>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
}

std::wstring Format(const wchar_t* fmt, double v) {
    wchar_t buf[64];
    swprintf_s(buf, fmt, v);
    return buf;
}

// As FileSizeMatching, but absent while the companion file is missing.
long long ModelSize(const ModelInfo& m) {
    return m.also && FileSizeMatching(m.also) < 0 ? -1 : FileSizeMatching(m.path);
}

D2D1_RECT_F Rect(float x, float y, float w, float h) { return D2D1::RectF(x, y, x + w, y + h); }

} // namespace

SettingsWindow::SettingsWindow(Database& db, WasapiAudioEngine& audio, SpeechEngine& speech,
                               const GpuTelemetry& gpu)
    : db_(db), audio_(audio), speech_(speech), gpu_(gpu) {}

SettingsWindow::~SettingsWindow() {
    if (camera_thread_.joinable()) camera_thread_.join();
    if (hwnd_ && IsWindow(hwnd_)) DestroyWindow(hwnd_);
    if (edit_font_) DeleteObject(edit_font_);
    if (edit_brush_) DeleteObject(edit_brush_);
}

bool SettingsWindow::AreRequiredModelsPresent() {
    for (const auto& m : kModels) {
        if (m.required && ModelSize(m) < 0) return false;
    }
    return true;
}

void SettingsWindow::CreateWindowOnce(HWND parent) {
    if (hwnd_) return;

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));

    auto make_font = [&](float size, DWRITE_FONT_WEIGHT weight, Microsoft::WRL::ComPtr<IDWriteTextFormat>& out) {
        dwrite_->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", out.GetAddressOf());
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        dwrite_->CreateEllipsisTrimmingSign(out.Get(), ellipsis.GetAddressOf());
        out->SetTrimming(&trim, ellipsis.Get());
    };
    make_font(22.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, f_title_);
    make_font(21.0f, DWRITE_FONT_WEIGHT_NORMAL, f_side_);
    make_font(21.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, f_side_on_);
    make_font(16.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, f_head_);
    make_font(15.5f, DWRITE_FONT_WEIGHT_NORMAL, f_body_);
    make_font(14.0f, DWRITE_FONT_WEIGHT_NORMAL, f_small_);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SettingsWindow::WndProc;
    wc.style = CS_DBLCLKS;
        wc.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"OS1ESettingsWindow";
    RegisterClassExW(&wc);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    const UINT dpi = parent ? GetDpiForWindow(parent) : GetDpiForSystem();
    RECT rc{ 0, 0, static_cast<LONG>(920 * UiScale(dpi)), static_cast<LONG>(778 * UiScale(dpi)) };
    AdjustWindowRectExForDpi(&rc, style, FALSE, 0, dpi);
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;

    CreateWindowExW(0, L"OS1ESettingsWindow", L"OS1E Settings", style,
        (std::max)(0, (GetSystemMetrics(SM_CXSCREEN) - w) / 2),
        (std::max)(0, (GetSystemMetrics(SM_CYSCREEN) - h) / 2),
        w, h, parent, nullptr, GetModuleHandleW(nullptr), this);
}

void SettingsWindow::Show(HWND parent, int initial_tab) {
    CreateWindowOnce(parent);
    if (!hwnd_) return;
    if (!IsWindowVisible(hwnd_)) LoadState();
    SwitchTab(initial_tab >= 0 && initial_tab < 7 ? initial_tab : active_tab_);
    // The main window may be always-on-top; stay above it.
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd_);
    SetTimer(hwnd_, kTimer, 50, nullptr);
}

void SettingsWindow::Hide() {
    if (!hwnd_) return;
    SaveEdits();
    drop_.id = 0;
    KillTimer(hwnd_, kTimer);
    preview_.Stop();
    preview_pixels_.clear();
    ShowWindow(hwnd_, SW_HIDE);
}

bool SettingsWindow::IsVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_);
}

void SettingsWindow::LoadState() {
    in_devices_ = WasapiAudioEngine::EnumerateInputDevices();
    out_devices_ = WasapiAudioEngine::EnumerateOutputDevices();
    cameras_ = ListCameras();

    auto device_index = [](const std::vector<AudioDeviceInfo>& list, const std::wstring& id) {
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].id == id) return static_cast<int>(i) + 1;
        }
        return 0;
    };
    const std::string input = db_.GetSetting("audio.input_device_id", "default");
    in_sel_ = input == "none" ? static_cast<int>(in_devices_.size()) + 1 : device_index(in_devices_, Utf8ToWide(input));
    out_sel_ = device_index(out_devices_, Utf8ToWide(db_.GetSetting("audio.output_device_id", "default")));

    const std::string voice = db_.GetSetting("tts.voice_id", "af_sky");
    voice_sel_ = 0;
    for (int i = 0; i < 5; ++i) if (voice == kVoiceIds[i]) voice_sel_ = i;

    const std::wstring cam = Utf8ToWide(db_.GetSetting("vision.device_id", "auto"));
    cam_sel_ = cameras_.empty() ? 0 : 1;
    if (cam == L"none") cam_sel_ = 0;
    for (size_t i = 0; i < cameras_.size(); ++i) {
        if (cameras_[i] == cam) cam_sel_ = static_cast<int>(i) + 1;
    }

    vad_ = db_.GetSettingFloat("vad.threshold", 0.5f);
    pause_ = static_cast<float>(db_.GetSettingInt("vad.trailing_silence_ms", 600));
    gain_ = db_.GetSettingFloat("audio.input_gain", 1.0f);
    volume_ = db_.GetSettingFloat("audio.output_volume", 0.85f);
    speed_ = db_.GetSettingFloat("tts.speed", 1.0f);
    turns_ = static_cast<float>(db_.GetSettingInt("llm.history_turns", 8));
    retention_ = static_cast<float>(db_.GetSettingInt("memory.retention_days", 0));
    auto_facts_ = db_.GetSettingInt("memory.auto_facts", 1) != 0;
    expressive_ = db_.GetSettingInt("tts.expressive", 0) != 0;
    cues_ = db_.GetSettingInt("audio.cues", 0) != 0;
    ambient_dim_ = db_.GetSettingInt("ambient.dim", 1) != 0;
    night_dim_ = db_.GetSettingInt("ambient.night_dim", 1) != 0;
    ambient_quotes_ = db_.GetSettingInt("ambient.quotes", 0) != 0;
    LoadLabels();
    aec_ = db_.GetSettingInt("audio.aec_enabled", 1) != 0;
    barge_in_ = db_.GetSettingInt("audio.barge_in", 1) != 0;
    vision_ = db_.GetSettingInt("vision.enabled", 1) != 0;
    think_ = db_.GetSettingInt("llm.think_mode", 0) != 0;

    SetWindowTextW(edt_name_, Utf8ToWide(db_.GetSetting("identity.custom_name", "")).c_str());
    SetWindowTextW(edt_weather_, Utf8ToWide(db_.GetSetting("weather.default_location", "")).c_str());
}

void SettingsWindow::SaveSliders() {
    db_.SetSetting("vad.threshold", WideToUtf8(Format(L"%.2f", vad_)));
    db_.SetSetting("vad.trailing_silence_ms", std::to_string(static_cast<int>(pause_ + 0.5f)));
    db_.SetSetting("audio.input_gain", WideToUtf8(Format(L"%.2f", gain_)));
    db_.SetSetting("audio.output_volume", WideToUtf8(Format(L"%.2f", volume_)));
    db_.SetSetting("audio.cue_volume", WideToUtf8(Format(L"%.2f", cue_volume_)));
    db_.SetSetting("tts.speed", WideToUtf8(Format(L"%.2f", speed_)));
    db_.SetSetting("llm.history_turns", std::to_string(static_cast<int>(turns_ + 0.5f)));
    db_.SetSetting("memory.retention_days", std::to_string(static_cast<int>(retention_ + 0.5f)));
}

void SettingsWindow::LoadLabels() {
    volume_ = audio_.GetOutputVolume(); // "mute" changes it from outside
    camera_off_ = db_.GetSettingInt("vision.camera_off", 0) != 0;
    if (!dragging_) {
        music_volume_ = db_.GetSettingFloat("music.volume", 1.0f);
        cue_volume_ = db_.GetSettingFloat("audio.cue_volume", 0.7f);
        cues_ = db_.GetSettingInt("audio.cues", 0) != 0;
    }
    assistant_name_ = Utf8ToWide(db_.GetActiveAssistantName());
    author_ = Utf8ToWide(db_.GetSetting("app.author", ""));
    LoadChangelog();
    captions_ = db_.GetSettingInt("ui.captions", 0) != 0; // T changes it from the main window
    lyrics_shown_ = db_.GetSettingInt("ui.lyrics", 0) != 0;
    lyrics_generate_ = db_.GetSettingInt("lyrics.generate", 1) != 0;
    for (int i = 0; i < 3; ++i) screen_[i] = db_.GetSettingInt(kScreenKeys[i], 0) != 0; // voice changes them
}

void SettingsWindow::SaveEdits() {
    db_.SetSetting("identity.custom_name", WideToUtf8(GetText(edt_name_)));
    db_.SetSetting("weather.default_location", WideToUtf8(GetText(edt_weather_)));
}

void SettingsWindow::ProbeModels() {
    model_sizes_.clear();
    for (const auto& m : kModels) model_sizes_.push_back(ModelSize(m));
}

void SettingsWindow::SwitchTab(int tab) {
    if (tab == 3) usage_ = SampleModelUsage();
    if (tab == 4) gpu_ = QueryGpuTelemetry();
    active_tab_ = tab;
    drop_.id = 0;
    selecting_ = false;
    ClearSelection();
    if (tab == 2) RefreshMemoryList();
    if (tab == 3) ProbeModels();
    SetFocus(hwnd_);
    Redraw();
}

void SettingsWindow::RefreshMemoryList() {
    ClearSelection();
    if (ShowingLog()) {
        log_scroll_ = 1 << 30; // newest at the bottom
        RefreshLog();
        return;
    }
    const int filter_idx = (std::max)(0, (std::min)(filter_sel_, 5));
    mem_rows_ = db_.SearchMemory(kTables[filter_idx], WideToUtf8(GetText(edt_search_)));
    mem_sel_ = -1;
    mem_scroll_ = 0;
    FormatMemoryLines();
    Redraw();
}

bool SettingsWindow::ShowingLog() const { return filter_sel_ == kLogFilter; }

void SettingsWindow::RefreshLog() {
    const bool follow = log_scroll_ >= static_cast<int>(log_rows_.size()) - log_visible_;
    log_query_ = GetText(edt_search_);
    log_version_ = SessionLog::Instance().Version();
    log_rows_ = SessionLog::Instance().Filter(log_query_);
    if (follow) log_scroll_ = 1 << 30;
    Redraw();
}

// A memory entry is two lines (content, then table, role and time); a log entry is one.
std::vector<TextLine> SettingsWindow::AllLines() const {
    if (!ShowingLog()) return mem_lines_;
    std::vector<TextLine> lines;
    for (const LogEntry& entry : log_rows_) lines.push_back({ entry.id, entry.line });
    return lines;
}

// Formatted once per refresh, not on every paint.
void SettingsWindow::FormatMemoryLines() {
    mem_lines_.clear();
    for (size_t i = 0; i < mem_rows_.size(); ++i) {
        const MemoryRow& row = mem_rows_[i];
        std::wstring content = Utf8ToWide(row.content);
        std::replace(content.begin(), content.end(), L'\n', L' ');
        content.erase(std::remove(content.begin(), content.end(), L'\r'), content.end());
        std::string ts = row.timestamp;
        if (ts.size() >= 16 && ts[10] == 'T') ts = ts.substr(0, 10) + " " + ts.substr(11, 5);
        mem_lines_.push_back({ i * 2, content });
        mem_lines_.push_back({ i * 2 + 1, Utf8ToWide(row.table_name + "  \xC2\xB7  " + row.key_or_role + "  \xC2\xB7  " + ts) });
    }
}

void SettingsWindow::DrawLine(unsigned long long key, const std::wstring& text, const D2D1_RECT_F& r,
                              IDWriteTextFormat* format, UINT32 rgb, const std::wstring& query) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, r.right - r.left,
            r.bottom - r.top, &layout))) return;
    auto boxes = [&](size_t from, size_t length, UINT32 colour, float alpha) {
        DWRITE_HIT_TEST_METRICS box[8]{};
        UINT32 count = 0;
        if (!length || FAILED(layout->HitTestTextRange(static_cast<UINT32>(from), static_cast<UINT32>(length), r.left,
                r.top, box, 8, &count))) return;
        for (UINT32 i = 0; i < count; ++i) {
            Fill(Rect(box[i].left, box[i].top, box[i].width, box[i].height), colour, 2.0f, alpha);
        }
    };
    rt_->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (const auto& mark : SessionLog::Highlights(text, query)) {
        // Matched letters in the screen's ink over its background colour.
        boxes(mark.first, mark.second, kScreenCenter, 1.0f);
        if (!ink_brush_) rt_->CreateSolidColorBrush(D2D1::ColorF(kScreenInk), &ink_brush_);
        if (ink_brush_) ink_brush_->SetColor(D2D1::ColorF(kScreenInk));
        if (ink_brush_) layout->SetDrawingEffect(ink_brush_.Get(), { static_cast<UINT32>(mark.first), static_cast<UINT32>(mark.second) });
    }
    size_t from = 0, to = 0;
    if (SelectedSpan(key, text.size(), sel_anchor_, sel_caret_, from, to)) boxes(from, to - from, kScreenCenter, 0.65f);
    brush_->SetColor(D2D1::ColorF(rgb));
    rt_->DrawTextLayout(D2D1::Point2F(r.left, r.top), layout.Get(), brush_.Get());
    rt_->PopAxisAlignedClip();
    shown_lines_.push_back({ key, text.size(), r, layout });
}

// The character boundary nearest to a point; above or below the list means its start or end.
bool SettingsWindow::PositionAt(D2D1_POINT_2F p, TextPos& out) const {
    const ShownLine* best = nullptr;
    float distance = 1.0e9f;
    for (const ShownLine& line : shown_lines_) {
        const float d = p.y < line.rect.top ? line.rect.top - p.y : p.y > line.rect.bottom ? p.y - line.rect.bottom : 0.0f;
        if (d < distance) {
            distance = d;
            best = &line;
        }
    }
    if (!best) return false;
    out.line = best->key;
    if (best == &shown_lines_.front() && p.y < best->rect.top) out.ch = 0;
    else if (p.y > shown_lines_.back().rect.bottom || p.x >= best->rect.right) out.ch = best->length;
    else if (p.x <= best->rect.left) out.ch = 0;
    else {
        BOOL trailing = FALSE, inside = FALSE;
        DWRITE_HIT_TEST_METRICS hit{};
        if (FAILED(best->layout->HitTestPoint(p.x - best->rect.left, (best->rect.bottom - best->rect.top) / 2.0f,
                &trailing, &inside, &hit))) return false;
        out.ch = (std::min)(best->length, static_cast<size_t>(hit.textPosition) + (trailing ? hit.length : 0));
    }
    return true;
}

void SettingsWindow::SelectAll() {
    const std::vector<TextLine> lines = AllLines();
    if (lines.empty()) return;
    sel_anchor_ = { lines.front().key, 0 };
    sel_caret_ = { lines.back().key, lines.back().text.size() };
}

void SettingsWindow::SelectWord() {
    TextPos at;
    if (!PositionAt(mouse_, at)) return;
    for (const TextLine& line : AllLines()) {
        if (line.key != at.line) continue;
        size_t from = 0, to = 0;
        WordAt(line.text, at.ch, from, to);
        sel_anchor_ = { at.line, from };
        sel_caret_ = { at.line, to };
    }
}

void SettingsWindow::CopySelection() { CopyToClipboard(hwnd_, SelectedText(AllLines(), sel_anchor_, sel_caret_)); }

// Follows the pointer; past the top or bottom edge the list scrolls along.
void SettingsWindow::DragSelection() {
    int& scroll = ShowingLog() ? log_scroll_ : mem_scroll_;
    if (mouse_.y < list_rect_.top) --scroll;
    else if (mouse_.y > list_rect_.bottom) ++scroll;
    TextPos at;
    if (PositionAt(mouse_, at)) sel_caret_ = at;
    Redraw();
}

void SettingsWindow::DrawLogList(const D2D1_RECT_F& list) {
    log_visible_ = (std::max)(1, static_cast<int>((list.bottom - list.top - 8) / kLogRow));
    const int count = static_cast<int>(log_rows_.size());
    log_scroll_ = (std::max)(0, (std::min)(log_scroll_, count - log_visible_));
    if (count == 0) Text(L"No matching log entries", list, f_body_.Get(), kMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    for (int i = log_scroll_; i < count && i < log_scroll_ + log_visible_; ++i) {
        const D2D1_RECT_F r = Rect(list.left + 6, list.top + 4 + (i - log_scroll_) * kLogRow, list.right - list.left - 16,
            kLogRow);
        DrawLine(log_rows_[i].id, log_rows_[i].line, D2D1::RectF(r.left + 8, r.top, r.right - 8, r.bottom), f_small_.Get(),
            kText, log_query_);
    }
    if (count > log_visible_) {
        const float track = list.bottom - list.top - 12;
        Fill(Rect(list.right - 7, list.top + 6 + track * log_scroll_ / count, 3, (std::max)(8.0f, track * log_visible_ / count)),
            kHover, 1.5f);
    }
}

void SettingsWindow::StartDownload() {
    downloading_ = true;
    download_note_ = L"Downloading missing models. This can take several minutes.";
    HWND hwnd = hwnd_;
    // The vision models too, camera or not: ready for when one is plugged in, and for the screen.
    std::thread([hwnd]() {
        std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File scripts\\download_models.ps1";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        DWORD code = 1;
        if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, INFINITE);
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
        PostMessageW(hwnd, kMsgDownloadDone, code, 0);
    }).detach();
}

void SettingsWindow::Redraw() {
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    const float scale = UiScale(GetDpiForWindow(hwnd));
    auto point = [&]() {
        return D2D1::Point2F(GET_X_LPARAM(lParam) / scale, GET_Y_LPARAM(lParam) / scale);
    };

    switch (msg) {
    case WM_CREATE: {
        // Dark title bar blended into the window (ignored on older builds).
        const BOOL dark = TRUE;
        const COLORREF caption = RGB(13, 14, 16);
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));

        edit_brush_ = CreateSolidBrush(RGB(36, 39, 45));
        edit_font_ = CreateFontW(-static_cast<int>(16 * UiScale(GetDpiForWindow(hwnd)) + 0.5f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        for (HWND* edit : { &edt_name_, &edt_weather_, &edt_search_ }) {
            *edit = CreateWindowW(L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10,
                hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(*edit, WM_SETFONT, reinterpret_cast<WPARAM>(edit_font_), TRUE);
            SendMessageW(*edit, EM_SETLIMITTEXT, 200, 0);
        }
        return 0;
    }
    case WM_CLOSE:
        Hide();
        return 0;
    case WM_DESTROY:
        rt_.Reset();
        brush_.Reset();
        ink_brush_.Reset();
        hwnd_ = nullptr;
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, RGB(243, 237, 233));
        SetBkColor(hdc, RGB(36, 39, 45));
        return reinterpret_cast<LRESULT>(edit_brush_);
    }
    case WM_COMMAND:
        if (HIWORD(wParam) == EN_KILLFOCUS) SaveEdits();
        if (HIWORD(wParam) == EN_CHANGE && reinterpret_cast<HWND>(lParam) == edt_search_ && active_tab_ == 2) {
            RefreshMemoryList();
        }
        return 0;
    case WM_TIMER: {
        const float target = (std::min)(1.0f, audio_.GetMicRmsLevel() * 4.0f);
        const float next = mic_level_ + (target - mic_level_) * (target > mic_level_ ? 0.6f : 0.18f); // fast up, slow down
        mic_level_ = next;
        if (++ticks_ % 20 == 0) {
            LoadLabels();
            if (active_tab_ == 3) {
                ProbeModels(); // once a second
                usage_ = SampleModelUsage();
                Redraw();
            }
            SampleCpu();
            if (active_tab_ == 4) gpu_ = QueryGpuTelemetry();
            if (active_tab_ == 4 || active_tab_ == 1) Redraw(); // load, RAM use, camera state
        }
        UpdatePreview();
        if (active_tab_ == 1 && preview_.Latest(preview_pixels_, preview_width_, preview_height_, preview_seen_)) Redraw();
        if (selecting_) DragSelection(); // keeps scrolling while held past an edge
        if (active_tab_ == 2 && ShowingLog() && log_version_ != SessionLog::Instance().Version()) RefreshLog();
        // The audio page repaints every tick for the meter and the Test Voice/Stop label.
        if (active_tab_ == 0 || (active_tab_ == 3 && downloading_)) Redraw();
        return 0;
    }
    case kMsgCameraDone:
        camera_testing_ = false;
        Redraw();
        return 0;
    case kMsgDownloadDone:
        downloading_ = false;
        ProbeModels();
        download_note_ = wParam == 0 ? L"Download finished. Restart OS1E to load new models."
                                     : L"Download failed. Run scripts\\download_models.ps1 to see the error.";
        Redraw();
        return 0;
    case WM_MOUSEMOVE: {
        mouse_ = point();
        if (dragging_) dragging_(mouse_.x);
        if (selecting_) DragSelection();
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        Redraw();
        return 0;
    }
    case WM_MOUSELEAVE:
        if (selecting_) return 0; // captured: moves keep arriving with the true position
        mouse_ = D2D1::Point2F(-1.0f, -1.0f);
        Redraw();
        return 0;
    case WM_LBUTTONDBLCLK:
        mouse_ = point();
        if (active_tab_ == 2 && !drop_.id && Hovered(list_rect_)) {
            SelectWord();
            Redraw();
            return 0;
        }
        [[fallthrough]]; // elsewhere a double click is just another click
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd); // commits any text field being edited
        mouse_ = point();
        // In the list a press starts a text selection (Shift extends it); a row still gets its click.
        if (active_tab_ == 2 && !drop_.id && Hovered(list_rect_)) {
            TextPos at;
            if (PositionAt(mouse_, at)) {
                if (!(GetKeyState(VK_SHIFT) & 0x8000)) sel_anchor_ = at; // Shift keeps the anchor
                sel_caret_ = at;
                selecting_ = true;
                SetCapture(hwnd);
            }
        }
        // Last registered region is drawn on top, so test in reverse.
        for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
            if (!Hovered(it->rect)) continue;
            const Hit hit = *it; // the callback may trigger a relayout
            if (hit.drag) {
                dragging_ = hit.drag;
                SetCapture(hwnd);
                dragging_(mouse_.x);
            } else if (hit.click) {
                hit.click();
            }
            break;
        }
        Redraw();
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED: // also when the drag is taken away (Alt+Tab, a dialog)
        if (selecting_) {
            selecting_ = false; // before releasing, which sends WM_CAPTURECHANGED
            if (msg == WM_LBUTTONUP) ReleaseCapture();
            Redraw();
        }
        if (dragging_) {
            dragging_ = nullptr; // before releasing, which sends WM_CAPTURECHANGED again
            if (msg == WM_LBUTTONUP) ReleaseCapture();
            SaveSliders();
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (active_tab_ == 2 && !drop_.id) {
            (ShowingLog() ? log_scroll_ : mem_scroll_) -= GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA * 3;
            Redraw();
        }
        return 0;
    case WM_KEYDOWN:
        if (active_tab_ == 2 && (GetKeyState(VK_CONTROL) & 0x8000)) {
            if (wParam == 'A') {
                SelectAll();
                Redraw();
            }
            if (wParam == 'C') CopySelection();
        }
        if (wParam == VK_ESCAPE) {
            if (drop_.id) { drop_.id = 0; Redraw(); }
            else Hide();
        }
        return 0;
    case WM_DPICHANGED: {
        const RECT* r = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        rt_.Reset();
        brush_.Reset();
        ink_brush_.Reset();
        const HFONT old = edit_font_;
        edit_font_ = CreateFontW(-static_cast<int>(16 * UiScale(HIWORD(wParam)) + 0.5f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        for (HWND edit : { edt_name_, edt_weather_, edt_search_ }) {
            SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(edit_font_), TRUE);
        }
        if (old) DeleteObject(old);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---------------------------------------------------------------- primitives

void SettingsWindow::Fill(const D2D1_RECT_F& r, UINT32 rgb, float radius, float alpha) {
    brush_->SetColor(D2D1::ColorF(rgb, alpha));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush_.Get());
}

void SettingsWindow::Stroke(const D2D1_RECT_F& r, UINT32 rgb, float radius) {
    brush_->SetColor(D2D1::ColorF(rgb));
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush_.Get(), 1.0f);
}

void SettingsWindow::Text(const std::wstring& s, const D2D1_RECT_F& r, IDWriteTextFormat* fmt, UINT32 rgb,
                          DWRITE_TEXT_ALIGNMENT align) {
    brush_->SetColor(D2D1::ColorF(rgb));
    fmt->SetTextAlignment(align);
    rt_->DrawText(s.c_str(), static_cast<UINT32>(s.size()), fmt, r, brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

bool SettingsWindow::Hovered(const D2D1_RECT_F& r) const {
    return mouse_.x >= r.left && mouse_.x < r.right && mouse_.y >= r.top && mouse_.y < r.bottom;
}

// ------------------------------------------------------------------- widgets

void SettingsWindow::Card(float y, float height, const wchar_t* title) {
    const D2D1_RECT_F r = D2D1::RectF(kLeft, y, width_ - 28.0f, y + height);
    Fill(r, kCard, 10.0f);
    Stroke(r, kLine, 10.0f);
    Text(title, Rect(kLeft + 18, y + 8, 400, 28), f_head_.Get(), kText);
}

void SettingsWindow::Label(float y, const wchar_t* title, const wchar_t* hint) {
    if (hint) {
        Text(title, Rect(kLeft + 18, y - 2, kLabelW, 20), f_body_.Get(), kText);
        Text(hint, Rect(kLeft + 18, y + 17, kLabelW, 18), f_small_.Get(), kMuted);
    } else {
        Text(title, Rect(kLeft + 18, y, kLabelW, 32), f_body_.Get(), kText);
    }
}

void SettingsWindow::Button(const D2D1_RECT_F& r, const std::wstring& text, bool primary, bool enabled,
                            std::function<void()> click) {
    const bool hot = enabled && !drop_.id && Hovered(r);
    Fill(r, primary ? (hot ? kAccentHot : kAccent) : (hot ? kHover : kField), 7.0f, enabled ? 1.0f : 0.45f);
    Text(text, r, f_head_.Get(), enabled ? kText : kMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (enabled) hits_.push_back({ r, std::move(click), nullptr });
}

void SettingsWindow::Toggle(float y, bool value, std::function<void()> click) {
    const D2D1_RECT_F r = Rect(width_ - 90, y + 5, 44, 22);
    Fill(r, value ? kAccent : kHover, 11.0f);
    brush_->SetColor(D2D1::ColorF(kText));
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(value ? r.right - 11 : r.left + 11, r.top + 11), 7.5f, 7.5f),
        brush_.Get());
    hits_.push_back({ r, std::move(click), nullptr });
}

void SettingsWindow::Select(int id, float y, const std::vector<std::wstring>& items, int selected,
                            std::function<void(int)> pick, float right_inset) {
    const D2D1_RECT_F r = D2D1::RectF(kLeft + 18 + kLabelW, y, width_ - 46.0f - right_inset, y + 32);
    Fill(r, !drop_.id && Hovered(r) ? kHover : kField, 7.0f);
    if (drop_.id == id) Stroke(r, kAccent, 7.0f);
    if (selected >= 0 && selected < static_cast<int>(items.size())) {
        Text(items[selected], D2D1::RectF(r.left + 12, r.top, r.right - 34, r.bottom), f_body_.Get(), kText);
    }
    Text(L"▾", D2D1::RectF(r.right - 30, r.top, r.right - 8, r.bottom), f_body_.Get(), kMuted,
        DWRITE_TEXT_ALIGNMENT_CENTER);
    Dropdown next{ id, r, items, selected, std::move(pick) };
    hits_.push_back({ r, [this, next]() { drop_ = next; }, nullptr });
}

void SettingsWindow::Slider(float y, float value, float lo, float hi, const std::wstring& readout,
                            std::function<void(float)> set, float right_inset) {
    const float x0 = kLeft + 18 + kLabelW + 8, x1 = width_ - 116.0f - right_inset, cy = y + 16;
    const float t = (std::max)(0.0f, (std::min)(1.0f, (value - lo) / (hi - lo)));
    Fill(D2D1::RectF(x0, cy - 2, x1, cy + 2), kHover, 2.0f);
    Fill(D2D1::RectF(x0, cy - 2, x0 + (x1 - x0) * t, cy + 2), kAccent, 2.0f);
    brush_->SetColor(D2D1::ColorF(kText));
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x0 + (x1 - x0) * t, cy), 7.0f, 7.0f), brush_.Get());
    Text(readout, D2D1::RectF(x1 + 10, y, width_ - 46.0f - right_inset, y + 32), f_body_.Get(), kMuted,
        DWRITE_TEXT_ALIGNMENT_TRAILING);
    hits_.push_back({ D2D1::RectF(x0 - 8, y, x1 + 8, y + 32), nullptr, [x0, x1, lo, hi, set](float mx) {
        const float u = (std::max)(0.0f, (std::min)(1.0f, (mx - x0) / (x1 - x0)));
        set(lo + u * (hi - lo));
    } });
}

void SettingsWindow::Field(HWND edit, const D2D1_RECT_F& r) {
    Fill(r, kField, 7.0f);
    if (GetFocus() == edit) Stroke(r, kAccent, 7.0f);
    // A native child window would paint over the dropdown list, so hide it meanwhile.
    if (drop_.id) {
        Text(GetText(edit), D2D1::RectF(r.left + 10, r.top, r.right - 10, r.bottom), f_body_.Get(), kText);
        return;
    }
    const float s = UiScale(GetDpiForWindow(hwnd_));
    const int x = static_cast<int>((r.left + 10) * s), y = static_cast<int>((r.top + 5) * s);
    const int w = static_cast<int>((r.right - r.left - 20) * s), h = static_cast<int>(22 * s);
    RECT now{};
    GetWindowRect(edit, &now);
    MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&now), 2);
    // This runs on every repaint; an edit control that has not moved is left alone.
    if (now.left != x || now.top != y || now.right - now.left != w || now.bottom - now.top != h) {
        SetWindowPos(edit, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    visible_edits_.push_back(edit);
    hits_.push_back({ r, [edit]() { SetFocus(edit); }, nullptr });
}

// --------------------------------------------------------------------- pages

// Short sample in the selected voice, replacing whatever is playing.
void SettingsWindow::PlaySample() {
    SaveEdits();
    speech_.Stop();
    const std::wstring device = out_sel_ > 0 ? out_devices_[out_sel_ - 1].id : L"default";
    // With a custom assistant name the name stays; otherwise it follows the voice.
    speech_.Speak("Hello, I am " + db_.GetActiveAssistantName() + ". This is how I sound.",
        kVoiceIds[voice_sel_], speed_, device);
}

void SettingsWindow::DrawAudioPage() {
    const float field_x = kLeft + 18 + kLabelW;

    auto names = [](const std::vector<AudioDeviceInfo>& list) {
        std::vector<std::wstring> v{ L"System default" };
        for (const auto& d : list) v.push_back(d.name);
        return v;
    };

    Card(72, 192, L"Devices");
    Label(106, L"Microphone");
    std::vector<std::wstring> inputs = names(in_devices_);
    inputs.push_back(L"None (type instead)");
    Select(1, 106, inputs, in_sel_, [this](int i) {
        in_sel_ = i;
        const std::wstring id = i > static_cast<int>(in_devices_.size()) ? L"none"
            : i > 0 ? in_devices_[i - 1].id : L"default";
        db_.SetSetting("audio.input_device_id", WideToUtf8(id));
        audio_.SetInputDevice(id);
    });
    Label(140, L"Speaker");
    Select(2, 140, names(out_devices_), out_sel_, [this](int i) {
        out_sel_ = i;
        const std::wstring id = i > 0 ? out_devices_[i - 1].id : L"default";
        db_.SetSetting("audio.output_device_id", WideToUtf8(id));
        audio_.SetOutputDevice(id);
    });
    Label(174, L"Microphone gain");
    Slider(174, gain_, 0.0f, 2.0f, Format(L"%.0f%%", gain_ * 100.0), [this](float v) {
        gain_ = v;
        audio_.SetInputGain(v);
    });
    Label(208, L"Input level");
    const D2D1_RECT_F meter = D2D1::RectF(field_x, 220, width_ - 46.0f, 228);
    Fill(meter, kHover, 4.0f);
    Fill(D2D1::RectF(meter.left, meter.top, meter.left + (meter.right - meter.left) * mic_level_, meter.bottom),
        kGood, 4.0f);

    Card(270, 264, L"Listening & playback");
    Label(306, L"Voice detection threshold", L"Higher ignores more background noise");
    Slider(306, vad_, 0.1f, 0.9f, Format(L"%.2f", vad_), [this](float v) { vad_ = v; });
    Label(344, L"Pause before reply", L"How long you may stop mid-sentence");
    Slider(344, pause_, 500.0f, 2000.0f, Format(L"%.1f s", pause_ / 1000.0), [this](float v) {
        pause_ = 100.0f * static_cast<int>(v / 100.0f + 0.5f);
    });
    Label(382, L"Assistant volume");
    Slider(382, volume_, 0.05f, 1.0f, Format(L"%.0f%%", volume_ * 100.0), [this](float v) {
        volume_ = v;
        audio_.SetOutputVolume(v);
    });
    Label(420, L"Music volume");
    Slider(420, music_volume_, 0.0f, 1.0f, Format(L"%.0f%%", music_volume_ * 100.0), [this](float v) {
        music_volume_ = v;
        db_.SetSetting("music.volume", WideToUtf8(Format(L"%.2f", v))); // the player follows the setting
    });
    Label(458, L"Echo cancellation", L"Removes OS1E's own sound from the mic");
    Toggle(458, aec_, [this]() {
        aec_ = !aec_;
        db_.SetSetting("audio.aec_enabled", aec_ ? "1" : "0");
    });
    Label(496, L"Voice interruption (barge-in)", aec_ ? L"Talk over OS1E to stop it" : L"Off while echo cancellation is off");
    Toggle(496, barge_in_ && aec_, [this]() {
        if (!aec_) return;
        barge_in_ = !barge_in_;
        db_.SetSetting("audio.barge_in", barge_in_ ? "1" : "0");
    });

    Card(540, 224, L"Voice & identity");
    Label(576, L"Kokoro voice");
    Select(3, 576, std::vector<std::wstring>(std::begin(kVoiceNames), std::end(kVoiceNames)), voice_sel_,
        [this](int i) {
            voice_sel_ = i;
            db_.SetSetting("tts.voice_id", kVoiceIds[i]);
        }, 130.0f);
    Button(Rect(width_ - 166, 576, 120, 32), speech_.IsSpeaking() ? L"Stop" : L"Test Voice", true, true, [this]() {
        if (speech_.IsSpeaking()) speech_.Stop();
        else PlaySample();
    });
    Label(613, L"Assistant name", L"Leave blank to follow the voice");
    Field(edt_name_, D2D1::RectF(field_x, 613, width_ - 46.0f, 645));
    Label(650, L"Speech speed");
    Slider(650, speed_, 0.5f, 1.5f, Format(L"%.2fx", speed_), [this](float v) { speed_ = v; });
    Label(686, L"Soft audio cues & volume");
    Slider(686, cue_volume_, 0.0f, 1.0f, Format(L"%.0f%%", cue_volume_ * 100.0),
        [this](float v) { cue_volume_ = v; }, 62.0f);
    Toggle(686, cues_, [this]() {
        cues_ = !cues_;
        db_.SetSetting("audio.cues", cues_ ? "1" : "0");
    });
    Label(724, L"Expressive speech", L"Gentle pauses, now and then a \"Well,\"");
    Toggle(724, expressive_, [this]() {
        expressive_ = !expressive_;
        db_.SetSetting("tts.expressive", expressive_ ? "1" : "0");
    });
}

void SettingsWindow::UpdatePreview() {
    if (!CameraPreview::Reserved() && active_tab_ == 1 && !IsIconic(hwnd_) && vision_ && !camera_off_ && cam_sel_ > 0 &&
        cam_sel_ <= static_cast<int>(cameras_.size())) {
        preview_.Start(cameras_[cam_sel_ - 1]); // a failed camera is retried on the next visit
    } else {
        preview_.Stop();
        preview_pixels_.clear();
    }
}

void SettingsWindow::DrawVisionPage() {
    Card(72, 130, L"Camera");
    Label(112, L"Enable vision", L"Optional. OS1E runs fine without it");
    Toggle(112, vision_, [this]() {
        vision_ = !vision_;
        db_.SetSetting("vision.enabled", vision_ ? "1" : "0");
    });

    std::vector<std::wstring> cams{ L"None / disabled" };
    cams.insert(cams.end(), cameras_.begin(), cameras_.end());
    Label(154, L"Camera device");
    Select(4, 154, cams, cam_sel_, [this](int i) {
        cam_sel_ = i;
        db_.SetSetting("vision.device_id", i > 0 ? WideToUtf8(cameras_[i - 1]) : "none");
    });

    Card(214, 190, L"Status");
    const std::wstring status = cameras_.empty()
        ? L"No camera detected. Running in camera-less mode."
        : std::to_wstring(cameras_.size()) + L" camera(s) detected.";
    Text(status, D2D1::RectF(kLeft + 18, 252, width_ - 46.0f, 278), f_body_.Get(),
        cameras_.empty() ? kBad : kGood);
    Button(Rect(kLeft + 18, 286, 140, 32), camera_testing_ ? L"Testing..." : L"Test Camera", true,
        !camera_testing_ && vision_ && !camera_off_ && cam_sel_ > 0 && !cameras_.empty(), [this]() { TestCamera(); });
    std::wstring note;
    {
        std::lock_guard<std::mutex> lock(camera_mutex_);
        note = camera_note_;
    }
    Text(note, D2D1::RectF(kLeft + 18, 328, width_ - 46.0f, 396), f_small_.Get(), kMuted);

    Card(416, 272, L"Live preview");
    const D2D1_RECT_F area = D2D1::RectF(kLeft + 18, 452, width_ - 46.0f, 676);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    if (!preview_pixels_.empty()) {
        rt_->CreateBitmap(D2D1::SizeU(preview_width_, preview_height_), preview_pixels_.data(), preview_width_ * 4,
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)), &bitmap);
    }
    if (bitmap) {
        const float scale = (std::min)((area.right - area.left) / preview_width_,
            (area.bottom - area.top) / preview_height_);
        const float w = preview_width_ * scale, h = preview_height_ * scale;
        const float x = (area.left + area.right - w) / 2.0f, y = (area.top + area.bottom - h) / 2.0f;
        rt_->DrawBitmap(bitmap.Get(), D2D1::RectF(x, y, x + w, y + h));
    } else {
        const wchar_t* why = cameras_.empty() ? L"No camera detected" : !vision_ ? L"Vision is disabled"
            : camera_off_ ? L"The camera is switched off (C)" : cam_sel_ <= 0 ? L"No camera selected"
            : preview_.Failed() ? L"The camera could not be read" : L"Starting the camera...";
        Text(why, area, f_body_.Get(), kMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

// One frame, described by VisionPsy2, then deleted.
void SettingsWindow::TestCamera() {
    if (camera_thread_.joinable()) camera_thread_.join();
    camera_testing_ = true;
    {
        std::lock_guard<std::mutex> lock(camera_mutex_);
        camera_note_ = L"Capturing one frame and loading VisionPsy2...";
    }
    const std::wstring device = cameras_[cam_sel_ - 1];
    const HWND hwnd = hwnd_;
    camera_thread_ = std::thread([this, device, hwnd]() {
        CreateDirectoryW(L".cache", nullptr);
        const wchar_t* path = L".cache\\camera-test.bmp";
        std::string error, seen;
        if (CaptureCamera(device, path, error)) {
            seen = DescribeImage(path, "");
            if (seen.empty()) error = "The frame was captured, but VisionPsy2 could not describe it.";
        }
        DeleteFileW(path);
        {
            std::lock_guard<std::mutex> lock(camera_mutex_);
            camera_note_ = Utf8ToWide(seen.empty() ? error : "Camera works. It sees: " + seen);
        }
        PostMessageW(hwnd, kMsgCameraDone, 0, 0);
    });
}

void SettingsWindow::RestoreSnapshot() {
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW open{ sizeof(open) };
    open.hwndOwner = hwnd_;
    open.lpstrFilter = L"Memory snapshots (*.zip)\0*.zip\0";
    open.lpstrFile = file;
    open.nMaxFile = MAX_PATH;
    open.lpstrInitialDir = L"memory\\snapshots";
    // The dialog must not move the working directory: all paths are relative to it.
    open.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&open)) return;
    if (MessageBoxW(hwnd_, L"Are you sure you want to replace the whole memory with this snapshot?\n"
            L"The present memory is saved to memory\\snapshots first.", L"Confirm Restore",
            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    std::string error;
    const bool ok = db_.Restore(file, error);
    // Show, and apply, what the database holds now: the old values must not be written back over it.
    // (Also when only the quotes file failed: the database has been replaced then.)
    audio_.SetInputGain(db_.GetSettingFloat("audio.input_gain", 1.0f));
    audio_.SetOutputVolume(db_.GetSettingFloat("audio.output_volume", 0.85f));
    LoadState();
    MessageBoxW(hwnd_, ok ? L"Memory restored." : Utf8ToWide(error).c_str(), L"Memory",
        ok ? MB_ICONINFORMATION : MB_ICONERROR);
    RefreshMemoryList();
}

void SettingsWindow::DrawMemoryPage() {
    const float right = width_ - 28.0f;
    Button(Rect(right - 180, 24, 180, 30), L"Restore snapshot…", false, true, [this]() { RestoreSnapshot(); });
    // A selected fact can be reclassified; its replaced values are listed under Facts.
    if (!ShowingLog() && mem_sel_ >= 0 && mem_sel_ < static_cast<int>(mem_rows_.size()) &&
        mem_rows_[mem_sel_].table_name == "facts") {
        const std::string id = mem_rows_[mem_sel_].id;
        auto pick = [&](int menu, float x, const wchar_t* label, std::vector<std::wstring> items, bool category) {
            const D2D1_RECT_F r = Rect(x, 24, 124, 30);
            Fill(r, !drop_.id && Hovered(r) ? kHover : kField, 7.0f);
            Text(std::wstring(label) + L"  ▾", D2D1::RectF(r.left + 10, r.top, r.right - 6, r.bottom), f_body_.Get(), kText);
            Dropdown next{ menu, r, items, -1, [this, id, items, category](int i) {
                const std::string value = WideToUtf8(items[i]);
                db_.SetFactMeta(id, category ? value : "", category ? "" : value);
                RefreshMemoryList();
            } };
            hits_.push_back({ r, [this, next]() { drop_ = next; }, nullptr });
        };
        pick(7, right - 440, L"Category",
            { L"fact", L"preference", L"temporary", L"event", L"correction", L"outdated" }, true);
        pick(8, right - 310, L"State", { L"candidate", L"validated", L"active", L"superseded", L"archived" }, false);
    }
    Card(72, 174, L"Memory");
    Label(112, L"Conversation turns in context");
    Slider(112, turns_, 4.0f, 30.0f, std::to_wstring(static_cast<int>(turns_ + 0.5f)),
        [this](float v) { turns_ = v; });
    const int days = static_cast<int>(retention_ + 0.5f);
    Label(154, L"Keep raw history", L"Summaries and facts are always kept");
    Slider(154, retention_, 0.0f, 365.0f, days == 0 ? L"forever" : std::to_wstring(days) + L" d",
        [this](float v) { retention_ = v; });
    Label(198, L"Learn facts automatically");
    Toggle(198, auto_facts_, [this]() {
        auto_facts_ = !auto_facts_;
        db_.SetSetting("memory.auto_facts", auto_facts_ ? "1" : "0");
    });

    // Search, filter and the list sit below the card.
    Field(edt_search_, D2D1::RectF(kLeft, 258, right - 220, 290));
    if (GetWindowTextLengthW(edt_search_) == 0 && GetFocus() != edt_search_) {
        // Placeholder sits where the hidden-until-focused text would be.
        if (!visible_edits_.empty() && visible_edits_.back() == edt_search_) {
            visible_edits_.pop_back();
        }
        Text(ShowingLog() ? L"Search this session's log…" : L"Search memory…", D2D1::RectF(kLeft + 10, 258, right - 230, 290), f_body_.Get(), kMuted);
    }

    // The filter reuses Select with a custom left edge.
    const D2D1_RECT_F filter = D2D1::RectF(right - 208, 258, right, 290);
    const std::vector<std::wstring> filters{ L"Everything", L"Sessions", L"Conversations", L"Facts", L"Tasks & reminders", L"Tool logs", L"Debug log" };
    filter_sel_ = (std::max)(0, (std::min)(filter_sel_, static_cast<int>(filters.size()) - 1));
    Fill(filter, !drop_.id && Hovered(filter) ? kHover : kField, 7.0f);
    Text(filters[filter_sel_], D2D1::RectF(filter.left + 12, 258, filter.right - 30, 290), f_body_.Get(), kText);
    Text(L"▾", D2D1::RectF(filter.right - 30, 258, filter.right - 8, 290), f_body_.Get(), kMuted,
        DWRITE_TEXT_ALIGNMENT_CENTER);
    Dropdown next{ 6, filter, filters, filter_sel_, [this](int i) { filter_sel_ = i; RefreshMemoryList(); } };
    hits_.push_back({ filter, [this, next]() { drop_ = next; }, nullptr });

    const D2D1_RECT_F list = D2D1::RectF(kLeft, 302, right, height_ - 72.0f);
    Fill(list, kCard, 10.0f);
    Stroke(list, kLine, 10.0f);
    list_rect_ = list;

    if (ShowingLog()) {
        DrawLogList(list);
        const float y = height_ - 58.0f;
        Text(std::to_wstring(log_rows_.size()) + L" of " + std::to_wstring(SessionLog::Instance().Size()) +
                L" lines  ·  this session only", Rect(kLeft + 2, y, 300, 34), f_small_.Get(), kMuted);
        Button(Rect(right - 366, y, 150, 34), HasSelection() ? L"Copy selection" : L"Copy all shown", false,
            !log_rows_.empty(), [this]() {
                if (HasSelection()) CopySelection();
                else CopyToClipboard(hwnd_, SessionLog::ClipboardText(log_rows_));
            });
        Button(Rect(right - 204, y, 204, 34), L"Clear log", true, true, [this]() {
            SessionLog::Instance().Clear();
            ClearSelection();
            RefreshLog();
        });
        return;
    }
    const float row_h = 46.0f;
    const int visible = (std::max)(1, static_cast<int>((list.bottom - list.top - 8) / row_h));
    const int count = static_cast<int>(mem_rows_.size());
    mem_scroll_ = (std::max)(0, (std::min)(mem_scroll_, count - visible));

    if (count == 0) {
        Text(L"Nothing stored yet", list, f_body_.Get(), kMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    const std::vector<TextLine>& lines = mem_lines_;
    for (int i = mem_scroll_; i < count && i < mem_scroll_ + visible; ++i) {
        const D2D1_RECT_F r = Rect(list.left + 6, list.top + 4 + (i - mem_scroll_) * row_h, list.right - list.left - 16, row_h - 2);
        if (i == mem_sel_) Fill(r, kAccent, 7.0f, 0.35f);
        else if (!drop_.id && Hovered(r)) Fill(r, kField, 7.0f);
        DrawLine(i * 2ull, lines[i * 2].text, D2D1::RectF(r.left + 12, r.top + 3, r.right - 12, r.top + 23), f_body_.Get(),
            kText, L"");
        DrawLine(i * 2ull + 1, lines[i * 2 + 1].text, D2D1::RectF(r.left + 12, r.top + 23, r.right - 12, r.bottom - 2),
            f_small_.Get(), kMuted, L"");
        hits_.push_back({ r, [this, i]() { mem_sel_ = i; }, nullptr });
    }
    if (count > visible) {
        const float track = list.bottom - list.top - 12;
        const float thumb = track * visible / count;
        Fill(Rect(list.right - 7, list.top + 6 + track * mem_scroll_ / count, 3, thumb), kHover, 1.5f);
    }

    const float by = height_ - 58.0f;
    if (HasSelection()) Button(Rect(kLeft, by, 84, 34), L"Copy", false, true, [this]() { CopySelection(); });
    else Text(std::to_wstring(count) + L" item(s)", Rect(kLeft + 2, by, 70, 34), f_small_.Get(), kMuted);
    Button(Rect(right - 560, by, 186, 34), L"Delete 30+ days old", false, true, [this]() {
        if (MessageBoxW(hwnd_, L"Delete entries of the selected type older than 30 days?\n"
                L"\"Everything\" removes only conversations and tool logs.",
                L"Confirm Delete", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
            db_.DeleteOlderThan(kTables[filter_sel_], 30);
            RefreshMemoryList();
        }
    });
    Button(Rect(right - 366, by, 150, 34), L"Delete selected", false, mem_sel_ >= 0, [this]() {
        if (MessageBoxW(hwnd_, L"Are you sure you want to delete the selected entry?", L"Confirm Delete",
                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES ||
                mem_sel_ < 0 || mem_sel_ >= static_cast<int>(mem_rows_.size())) {
            return;
        }
        if (!db_.DeleteMemoryRow(mem_rows_[mem_sel_].table_name, mem_rows_[mem_sel_].id)) {
            MessageBoxW(hwnd_, L"The entry could not be deleted.", L"Memory", MB_ICONERROR);
        }
        db_.Compact();
        RefreshMemoryList();
    });
    Button(Rect(right - 204, by, 204, 34), L"Clear all + VACUUM", true, true, [this]() {
        if (MessageBoxW(hwnd_, L"Clear ALL episodes, sessions, facts, tasks, and tool logs, then VACUUM?",
                L"Confirm Clear Memory", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
            if (!db_.ClearMemory(true, true, true, true)) {
                MessageBoxW(hwnd_, L"Memory could not be cleared; nothing was deleted.", L"Memory", MB_ICONERROR);
            }
            db_.Compact();
            SessionLog::Instance().Clear();
            RefreshMemoryList();
        }
    });
}

void SettingsWindow::DrawModelsPage() {
    Card(72, 224, L"Local models");
    float y = 104;
    bool complete = true; // from the sizes ProbeModels() read: no disk access while painting
    for (const auto& m : kModels) {
        const size_t index = static_cast<size_t>(&m - &*std::begin(kModels));
        const long long size = index < model_sizes_.size() ? model_sizes_[index] : -1;
        complete = complete && (!m.required || size >= 0);
        brush_->SetColor(D2D1::ColorF(size >= 0 ? kGood : (m.required ? kBad : kMuted)));
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kLeft + 24, y + 12), 4, 4), brush_.Get());
        Text(m.name, Rect(kLeft + 40, y, 240, 24), f_body_.Get(), kText);
        Text(m.path, Rect(kLeft + 286, y, 230, 24), f_small_.Get(), kMuted);
        std::wstring state = m.required ? L"Missing" : L"Not installed (optional)";
        if (size >= 0) {
            state = size >= (1LL << 30) ? Format(L"%.2f GB", size / 1073741824.0)
                                        : Format(L"%.1f MB", size / 1048576.0);
        }
        Text(state, D2D1::RectF(width_ - (size >= 0 ? 130.0f : 220.0f), y, width_ - 46.0f, y + 24), f_small_.Get(), kMuted,
            DWRITE_TEXT_ALIGNMENT_TRAILING);
        y += 26;
    }

    Button(Rect(kLeft, 308, 220, 32), downloading_ ? L"Downloading…" : L"Download missing models", true,
        !downloading_, [this]() { StartDownload(); });
    const std::wstring note = !download_note_.empty() ? download_note_
        : (complete ? L"All required models are installed." : L"Some required models are missing.");
    Text(note, D2D1::RectF(kLeft + 234, 312, width_ - 28.0f, 336), f_small_.Get(), kMuted);

    // Windows counts memory per process, so models sharing one share a row.
    Card(352, 188, L"Memory in use now");
    const float ram_x = width_ - 250.0f, vram_x = width_ - 140.0f;
    auto row = [&](float y, const wchar_t* name, const std::wstring& ram, const std::wstring& vram, bool head) {
        const auto color = head ? kMuted : kText;
        Text(name, D2D1::RectF(kLeft + 18, y, ram_x - 8.0f, y + 22), f_small_.Get(), color);
        Text(ram, D2D1::RectF(ram_x, y, ram_x + 94.0f, y + 22), f_small_.Get(), color, DWRITE_TEXT_ALIGNMENT_TRAILING);
        Text(vram, D2D1::RectF(vram_x, y, vram_x + 94.0f, y + 22), f_small_.Get(), color,
            DWRITE_TEXT_ALIGNMENT_TRAILING);
    };
    auto size_text = [](unsigned long long bytes) {
        return bytes >= (1ULL << 30) ? Format(L"%.2f GB", bytes / 1073741824.0) : Format(L"%.0f MB", bytes / 1048576.0);
    };
    row(382, L"Model", L"RAM", L"VRAM", true);
    const wchar_t* const names[kModelHosts] = { L"Qwen3-4B (language)", L"Whisper (speech to text)",
        L"VisionPsy2 + projector (only while looking)", L"Kokoro, voices, Silero VAD (whole OS1E app)" };
    HostUsage total;
    for (int i = 0; i < kModelHosts; ++i) {
        const HostUsage& host = usage_.host[i];
        total.ram += host.ram;
        total.vram += host.vram;
        row(406.0f + i * 22, names[i], host.loaded ? size_text(host.ram) : std::wstring(L"not loaded"),
            !host.loaded ? std::wstring(L"-") : usage_.vram_known ? size_text(host.vram) : std::wstring(L"n/a"), false);
    }
    Fill(D2D1::RectF(kLeft + 18, 498, width_ - 46.0f, 499), kLine, 0.0f);
    row(506, L"Total", size_text(total.ram), usage_.vram_known ? size_text(total.vram) : std::wstring(L"n/a"), false);
}

// The processor's own brand string and its logical processor count.
static std::wstring CpuName() {
    int regs[4]{};
    char brand[49]{};
    __cpuid(regs, 0x80000000);
    if (static_cast<unsigned>(regs[0]) >= 0x80000004u) {
        for (int i = 0; i < 3; ++i) {
            __cpuid(regs, 0x80000002 + i);
            memcpy(brand + 16 * i, regs, 16);
        }
    }
    std::wstring name;
    for (const char* c = brand; *c; ++c) name += static_cast<wchar_t>(*c);
    const size_t from = name.find_first_not_of(L' '), to = name.find_last_not_of(L' ');
    name = from == std::wstring::npos ? L"Unknown processor" : name.substr(from, to - from + 1);
    SYSTEM_INFO info{};
    GetNativeSystemInfo(&info);
    return name + L"  \x00B7  " + std::to_wstring(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)) + L" threads";
}

// Base clock as Windows records it, in MHz; 0 when unknown.
static DWORD CpuMhz() {
    DWORD mhz = 0, size = sizeof(mhz);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", RRF_RT_REG_DWORD,
        nullptr, &mhz, &size);
    return mhz;
}

// Share of all processors busy since the previous call.
void SettingsWindow::SampleCpu() {
    FILETIME idle{}, kernel{}, user{};
    if (!GetSystemTimes(&idle, &kernel, &user)) return;
    auto ticks = [](const FILETIME& t) {
        return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    };
    const unsigned long long rest = ticks(idle), total = ticks(kernel) + ticks(user); // kernel includes idle
    if (cpu_total_ && total > cpu_total_) {
        cpu_load_ = (std::max)(0.0f, 1.0f - static_cast<float>(rest - cpu_idle_) / (total - cpu_total_));
    }
    cpu_idle_ = rest;
    cpu_total_ = total;
}

void SettingsWindow::DrawAdvancedPage() {
    Card(72, 274, L"Hardware");
    auto bar = [this](float y, float share, const std::wstring& readout) {
        const D2D1_RECT_F track = D2D1::RectF(kLeft + 18, y, width_ - 230.0f, y + 8);
        Fill(track, kHover, 4.0f);
        Fill(D2D1::RectF(track.left, track.top, track.left + (track.right - track.left) * share, track.bottom),
            kAccent, 4.0f);
        Text(readout, D2D1::RectF(width_ - 220.0f, y - 8, width_ - 46.0f, y + 16), f_small_.Get(), kMuted,
            DWRITE_TEXT_ALIGNMENT_TRAILING);
    };
    static const std::wstring cpu = CpuName();
    static const DWORD mhz = CpuMhz();
    Text(cpu, D2D1::RectF(kLeft + 18, 108, width_ - 46.0f, 130), f_body_.Get(), kText);
    Text(mhz ? Format(L"Base frequency %.2f GHz", mhz / 1000.0) : std::wstring(L"Frequency unknown"),
        D2D1::RectF(kLeft + 18, 132, width_ - 46.0f, 154), f_small_.Get(), kMuted);
    bar(162, cpu_load_, Format(L"%.0f%% load", cpu_load_ * 100.0));

    Text(gpu_.adapter_name, D2D1::RectF(kLeft + 18, 184, width_ - 46.0f, 206), f_body_.Get(), kText);
    Text(gpu_.status_message, D2D1::RectF(kLeft + 18, 208, width_ - 46.0f, 230), f_small_.Get(),
        gpu_.meets_min_vram ? kGood : kBad);
    const float used = gpu_.total_vram_mb
        ? 1.0f - (std::min)(1.0f, static_cast<float>(gpu_.free_vram_mb) / gpu_.total_vram_mb) : 0.0f;
    bar(238, used, std::to_wstring(gpu_.total_vram_mb - (std::min)(gpu_.free_vram_mb, gpu_.total_vram_mb)) + L" / " +
        std::to_wstring(gpu_.total_vram_mb) + L" MB used");

    MEMORYSTATUSEX memory{ sizeof(memory) };
    GlobalMemoryStatusEx(&memory);
    const double total = memory.ullTotalPhys / 1073741824.0;
    const double taken = (memory.ullTotalPhys - memory.ullAvailPhys) / 1073741824.0;
    Text(Format(L"RAM %.1f GB usable by Windows", total), D2D1::RectF(kLeft + 18, 266, width_ - 46.0f, 288),
        f_body_.Get(), kText);
    bar(304, static_cast<float>(total > 0 ? taken / total : 0),
        Format(L"%.1f", taken) + Format(L" / %.1f GB used", total));

    Card(358, 134, L"Behaviour");
    Label(398, L"Qwen3 thinking mode", L"Off gives faster spoken replies");
    Toggle(398, think_, [this]() {
        think_ = !think_;
        db_.SetSetting("llm.think_mode", think_ ? "1" : "0");
    });
    Label(444, L"Weather location");
    Field(edt_weather_, D2D1::RectF(kLeft + 18 + kLabelW, 444, width_ - 46.0f, 476));
}

void SettingsWindow::DrawScreenPage() {
    Card(72, 174, L"Always on screen, above the wave");
    const wchar_t* const names[] = { L"Time", L"Date", L"Weather" };
    const wchar_t* const hints[] = { L"\"show time\" / \"hide time\"", L"\"show date\" / \"hide date\"",
        L"Uses the weather location in Advanced" };
    for (int i = 0; i < 3; ++i) {
        const float y = 112.0f + 42.0f * i;
        Label(y, names[i], hints[i]);
        Toggle(y, screen_[i], [this, i]() {
            screen_[i] = !screen_[i];
            db_.SetSetting(kScreenKeys[i], screen_[i] ? "1" : "0");
        });
    }

    Card(258, 214, L"Captions, lyrics & quotes");
    Label(298, L"Captions");
    Toggle(298, captions_, [this]() {
        captions_ = !captions_;
        db_.SetSetting("ui.captions", captions_ ? "1" : "0");
        speech_.SetCaptions(captions_);
    });
    Label(340, L"Show lyrics", L"\"show lyrics\" / \"hide lyrics\"");
    Toggle(340, lyrics_shown_, [this]() {
        lyrics_shown_ = !lyrics_shown_;
        db_.SetSetting("ui.lyrics", lyrics_shown_ ? "1" : "0");
    });
    Label(382, L"Generate missing lyrics", L"Transcribes songs while idle");
    Toggle(382, lyrics_generate_, [this]() {
        lyrics_generate_ = !lyrics_generate_;
        db_.SetSetting("lyrics.generate", lyrics_generate_ ? "1" : "0");
    });
    Label(424, L"Occasional quotes when idle", L"Never at night (20:00-06:00)");
    Toggle(424, ambient_quotes_, [this]() {
        ambient_quotes_ = !ambient_quotes_;
        db_.SetSetting("ambient.quotes", ambient_quotes_ ? "1" : "0");
    });

    Card(484, 124, L"Appearance & ambience");
    Label(524, L"Dim and breathe when idle");
    Toggle(524, ambient_dim_, [this]() {
        ambient_dim_ = !ambient_dim_;
        db_.SetSetting("ambient.dim", ambient_dim_ ? "1" : "0");
    });
    Label(562, L"Dim sooner at night", L"20:00-06:00, after 90 s");
    Toggle(562, night_dim_, [this]() {
        night_dim_ = !night_dim_;
        db_.SetSetting("ambient.night_dim", night_dim_ ? "1" : "0");
    });
}

// The section of the running version, or else the newest one (the first in the file).
void SettingsWindow::LoadChangelog() {
    changes_.clear();
    changes_version_.clear();
    std::ifstream file("CHANGELOG.md", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (text.empty()) { // missing file: use the copy built into the app
        const HRSRC found = FindResourceW(nullptr, L"CHANGELOG_MD", MAKEINTRESOURCEW(10) /* RCDATA */);
        const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
        if (loaded) text.assign(static_cast<const char*>(LockResource(loaded)), SizeofResource(nullptr, found));
    }
    std::istringstream in(text);
    const std::string wanted = "## [" + WideToUtf8(OS1E_VERSION) + "]";
    std::string version;
    std::vector<std::wstring> entries;
    bool inside = false, first = true;
    auto take = [&](bool current) {
        if (inside && (current || first)) {
            changes_version_ = Utf8ToWide(version);
            changes_ = entries;
            first = false;
        }
        return current;
    };
    bool current = false;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // The one-line commit log at the end of the file is not part of any section.
        const bool log_line = line.rfind("- [", 0) == 0;
        if (line.rfind("## ", 0) == 0 || log_line) {
            if (take(current)) return;
            inside = false;
            const size_t close = line.find(']');
            if (!log_line && line.rfind("## [", 0) == 0 && close != std::string::npos) {
                inside = true;
                current = line.rfind(wanted, 0) == 0;
                version = line.substr(4, close - 4);
                if (line.size() > close + 4) version += " (" + line.substr(close + 4) + ")";
                entries.clear();
            }
        } else if (inside && line.rfind("- ", 0) == 0) {
            entries.push_back(Utf8ToWide(line.substr(2)));
        } else if (inside && line.rfind("  ", 0) == 0 && !entries.empty()) {
            entries.back() += L" " + Utf8ToWide(line.substr(line.find_first_not_of(' ') == std::string::npos
                ? line.size() : line.find_first_not_of(' ')));
        }
    }
    take(current);
}

void SettingsWindow::DrawAboutPage() {
    Card(72, 200, L"About");
    Label(112, L"Name");
    Label(146, L"Version");
    Label(180, L"Author");
    Label(214, L"Settings", L"Changes save automatically");
    const float x = kLeft + 18 + kLabelW;
    auto value = [&](float y, const std::wstring& text) {
        Text(text, D2D1::RectF(x, y, width_ - 46.0f, y + 32), f_body_.Get(), kText);
    };
    value(112, OS1E_NAME L" (OS1 Emulator)");
    value(146, OS1E_VERSION);
    value(180, author_.empty() ? L"Not set" : author_);

    Card(284, 124, L"Privacy");
    Label(324, L"Local processing", L"Speech and language models run on this computer");
    Label(362, L"Online lookups", L"Weather and web search use the internet");

    const float bottom = height_ - 16.0f;
    Card(420, bottom - 420, changes_.empty() ? L"What's new" : (L"What's new in " + changes_version_).c_str());
    const float left = kLeft + 18, right = width_ - 46.0f;
    float y = 458;
    if (changes_.empty()) Text(L"CHANGELOG.md was not found", D2D1::RectF(left, y, right, y + 20), f_small_.Get(), kMuted);
    for (const std::wstring& entry : changes_) {
        const std::wstring text = L"\x2022  " + entry;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        if (FAILED(dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), f_small_.Get(),
                right - left, 1000.0f, layout.GetAddressOf()))) break;
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        DWRITE_TEXT_METRICS size{};
        layout->GetMetrics(&size);
        if (y + size.height > bottom - 28) { // the rest would run past the window
            Text(L"\x2026 more in CHANGELOG.md", D2D1::RectF(left, bottom - 28, right, bottom - 8), f_small_.Get(), kMuted);
            break;
        }
        brush_->SetColor(D2D1::ColorF(kText));
        rt_->DrawTextLayout(D2D1::Point2F(left, y), layout.Get(), brush_.Get());
        y += size.height + 6;
    }
}

void SettingsWindow::DrawDropdownOverlay() {
    if (!drop_.id) return;
    const float item_h = 32.0f;
    const float h = item_h * drop_.items.size() + 8;
    float top = drop_.anchor.bottom + 4;
    if (top + h > height_ - 8) top = (std::max)(8.0f, drop_.anchor.top - 4 - h);
    const D2D1_RECT_F panel = D2D1::RectF(drop_.anchor.left, top, drop_.anchor.right, top + h);

    // Clicking anywhere else closes the list.
    hits_.push_back({ D2D1::RectF(0, 0, width_, height_), [this]() { drop_.id = 0; }, nullptr });
    Fill(panel, kField, 9.0f);
    Stroke(panel, kHover, 9.0f);

    float y = top + 4;
    for (int i = 0; i < static_cast<int>(drop_.items.size()); ++i, y += item_h) {
        const D2D1_RECT_F r = D2D1::RectF(panel.left + 4, y, panel.right - 4, y + item_h);
        if (Hovered(r)) Fill(r, kHover, 6.0f);
        if (i == drop_.selected) Fill(D2D1::RectF(r.left + 2, r.top + 8, r.left + 5, r.bottom - 8), kAccent, 1.5f);
        Text(drop_.items[i], D2D1::RectF(r.left + 12, r.top, r.right - 8, r.bottom), f_body_.Get(), kText);
        auto pick = drop_.pick;
        hits_.push_back({ r, [this, pick, i]() { drop_.id = 0; pick(i); }, nullptr });
    }
}

void SettingsWindow::Paint() {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    if (!rt_) {
        const float dpi = 96.0f * UiScale(GetDpiForWindow(hwnd_));
        auto props = D2D1::RenderTargetProperties();
        props.dpiX = props.dpiY = dpi;
        if (FAILED(factory_->CreateHwndRenderTarget(props,
                D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(rc.right, rc.bottom)), rt_.GetAddressOf()))) {
            return;
        }
        rt_->CreateSolidColorBrush(D2D1::ColorF(kText), brush_.ReleaseAndGetAddressOf());
    }
    if (rc.right <= 0 || rc.bottom <= 0) return; // minimised
    const D2D1_SIZE_U pixels = rt_->GetPixelSize();
    if (pixels.width != static_cast<UINT32>(rc.right) || pixels.height != static_cast<UINT32>(rc.bottom)) {
        rt_->Resize(D2D1::SizeU(rc.right, rc.bottom));
    }

    hits_.clear();
    visible_edits_.clear();
    shown_lines_.clear();
    rt_->BeginDraw();
    rt_->Clear(D2D1::ColorF(kBg));
    width_ = rt_->GetSize().width;
    height_ = rt_->GetSize().height;

    // Sidebar
    Fill(D2D1::RectF(0, 0, kSide, height_), kSidebar);
    Text(L"OS1E", Rect(24, 18, 160, 30), f_title_.Get(), kText);
    Text(assistant_name_, Rect(24, 48, 160, 26), f_side_.Get(), kMuted);
    for (int i = 0; i < 7; ++i) {
        const D2D1_RECT_F r = Rect(12, 82.0f + i * 44, kSide - 24, 40);
        const bool active = (i == active_tab_);
        if (active) {
            Fill(r, kField, 8.0f);
            Fill(Rect(r.left, r.top + 10, 3, 20), kAccent, 1.5f);
        } else if (!drop_.id && Hovered(r)) {
            Fill(r, kCard, 8.0f);
        }
        Text(kTabs[i], D2D1::RectF(r.left + 16, r.top, r.right, r.bottom),
            active ? f_side_on_.Get() : f_side_.Get(), active ? kText : kMuted);
        hits_.push_back({ r, [this, i]() { SwitchTab(i); }, nullptr });
    }
    Text(kTabs[active_tab_], Rect(kLeft, 18, 400, 36), f_title_.Get(), kText);
    switch (active_tab_) {
    case 0: DrawAudioPage(); break;
    case 1: DrawVisionPage(); break;
    case 2: DrawMemoryPage(); break;
    case 3: DrawModelsPage(); break;
    case 4: DrawAdvancedPage(); break;
    case 5: DrawScreenPage(); break;
    default: DrawAboutPage(); break;
    }
    DrawDropdownOverlay();

    if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) {
        rt_.Reset();
        brush_.Reset();
        ink_brush_.Reset();
        Redraw();
    }

    for (HWND edit : { edt_name_, edt_weather_, edt_search_ }) {
        const bool show = std::find(visible_edits_.begin(), visible_edits_.end(), edit) != visible_edits_.end();
        if (show != ((GetWindowLongW(edit, GWL_STYLE) & WS_VISIBLE) != 0)) {
            ShowWindow(edit, show ? SW_SHOWNA : SW_HIDE);
        }
    }
}

} // namespace os1e
