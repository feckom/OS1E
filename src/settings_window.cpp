#include "settings_window.h"
#include <commctrl.h>
#include <mfapi.h>
#include <mfidl.h>
#include <string>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")

namespace os1e {

static std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

static std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &s[0], n, nullptr, nullptr);
    return s;
}

enum ControlIds {
    ID_TAB_AUDIO = 1001,
    ID_TAB_VISION = 1002,
    ID_TAB_MEMORY = 1003,
    ID_TAB_ADV = 1004,
    ID_SAVE_AUDIO = 1010,
    ID_SAVE_VISION = 1020,
    ID_MEM_SEARCH = 1030,
    ID_MEM_DEL_SEL = 1031,
    ID_MEM_CLEAR_ALL = 1032,
    ID_SAVE_ADV = 1040,
    ID_DOWNLOAD_MODELS = 1041,
    ID_TIMER_MIC_METER = 2001
};

SettingsWindow::SettingsWindow(Database& db, WasapiAudioEngine& audio, const GpuTelemetry& gpu)
    : db_(db), audio_(audio), gpu_(gpu) {
    brush_bg_ = CreateSolidBrush(RGB(18, 19, 22));       // #121316
    brush_card_ = CreateSolidBrush(RGB(26, 28, 32));     // #1A1C20
    brush_accent_ = CreateSolidBrush(RGB(196, 73, 43));  // #C4492B
    font_regular_ = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    font_bold_ = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

SettingsWindow::~SettingsWindow() {
    if (hwnd_) DestroyWindow(hwnd_);
    if (brush_bg_) DeleteObject(brush_bg_);
    if (brush_card_) DeleteObject(brush_card_);
    if (brush_accent_) DeleteObject(brush_accent_);
    if (font_regular_) DeleteObject(font_regular_);
    if (font_bold_) DeleteObject(font_bold_);
}

static bool HasFileMatching(const wchar_t* pattern) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    FindClose(h);
    return true;
}

bool SettingsWindow::AreRequiredModelsPresent() {
    return HasFileMatching(L"models\\llm\\*.gguf") &&
           HasFileMatching(L"models\\vad\\*.onnx") &&
           HasFileMatching(L"models\\whisper\\*.bin") &&
           HasFileMatching(L"models\\tts\\*.onnx");
}

void SettingsWindow::Show(HWND parent, int initial_tab) {
    parent_ = parent;
    if (!hwnd_) {
        INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS };
        InitCommonControlsEx(&icc);

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SettingsWindow::WndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = brush_bg_;
        wc.lpszClassName = L"OS1ESettingsWindow";
        RegisterClassExW(&wc);

        hwnd_ = CreateWindowExW(
            WS_EX_APPWINDOW,
            L"OS1ESettingsWindow",
            L"OS1E — Settings & Memory Explorer",
            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
            CW_USEDEFAULT, CW_USEDEFAULT, 720, 520,
            parent, nullptr, GetModuleHandleW(nullptr), this);
    }
    LoadSettingsToUI();
    RefreshMemoryList();
    if (initial_tab >= 0 && initial_tab < 4) SwitchTab(initial_tab);
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    SetTimer(hwnd_, ID_TIMER_MIC_METER, 50, nullptr);
}

void SettingsWindow::Hide() {
    if (hwnd_) {
        KillTimer(hwnd_, ID_TIMER_MIC_METER);
        ShowWindow(hwnd_, SW_HIDE);
    }
}

bool SettingsWindow::IsVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_);
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->HandleMessage(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        CreateControls(hwnd);
        SwitchTab(0);
        return 0;
    case WM_CLOSE:
        Hide();
        return 0;
    case WM_TIMER:
        if (wParam == ID_TIMER_MIC_METER) UpdateMicMeter();
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdc, RGB(243, 223, 210));
        SetBkColor(hdc, RGB(18, 19, 22));
        return reinterpret_cast<LRESULT>(brush_bg_);
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id >= ID_TAB_AUDIO && id <= ID_TAB_ADV) {
            SwitchTab(id - ID_TAB_AUDIO);
        } else if (id == ID_SAVE_AUDIO) {
            SaveAudioSettings();
        } else if (id == ID_SAVE_VISION) {
            SaveVisionSettings();
        } else if (id == ID_MEM_SEARCH) {
            RefreshMemoryList();
        } else if (id == ID_MEM_DEL_SEL) {
            int sel = ListView_GetNextItem(lst_memory_, -1, LVNI_SELECTED);
            if (sel >= 0 && sel < static_cast<int>(mem_rows_.size())) {
                db_.DeleteMemoryRow(mem_rows_[sel].table_name, mem_rows_[sel].id);
                RefreshMemoryList();
            }
        } else if (id == ID_MEM_CLEAR_ALL) {
            if (MessageBoxW(hwnd, L"Clear ALL episodes, sessions, facts, tasks, and tool logs, then VACUUM?",
                L"Confirm Clear Memory", MB_YESNO | MB_ICONWARNING) == IDYES) {
                db_.ClearMemory(true, true, true, true);
                db_.Vacuum();
                RefreshMemoryList();
            }
        } else if (id == ID_SAVE_ADV) {
            SaveAdvancedSettings();
        } else if (id == ID_DOWNLOAD_MODELS) {
            SetWindowTextW(lbl_model_status_, L"Downloading missing models via scripts/download_models.ps1...");
            EnableWindow(btn_download_models_, FALSE);
            HWND hStatus = lbl_model_status_;
            HWND hBtn = btn_download_models_;
            std::thread([hStatus, hBtn]() {
                STARTUPINFOW si{ sizeof(si) };
                PROCESS_INFORMATION pi{};
                WCHAR cmd[] = L"powershell.exe -ExecutionPolicy Bypass -File scripts\\download_models.ps1";
                if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                    WaitForSingleObject(pi.hProcess, INFINITE);
                    DWORD code = 1;
                    GetExitCodeProcess(pi.hProcess, &code);
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                    SetWindowTextW(hStatus, code == 0
                        ? L"Models provisioned successfully! Ready for inference."
                        : L"Model download finished with errors. Check scripts/download_models.ps1.");
                } else {
                    SetWindowTextW(hStatus, L"Failed to launch PowerShell downloader.");
                }
                EnableWindow(hBtn, TRUE);
            }).detach();
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void SettingsWindow::CreateControls(HWND hwnd) {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    const wchar_t* tab_names[4] = { L"Audio & Voice", L"Camera & Vision", L"Memory Explorer", L"Advanced & GPU" };
    for (int i = 0; i < 4; ++i) {
        btn_tab_[i] = CreateWindowW(L"BUTTON", tab_names[i], WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            16 + i * 168, 14, 160, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_TAB_AUDIO + i)), hInst, nullptr);
        SendMessageW(btn_tab_[i], WM_SETFONT, reinterpret_cast<WPARAM>(font_bold_), TRUE);
    }

    // --- Tab 0: Audio & Voice ---
    lbl_in_dev_ = CreateWindowW(L"STATIC", L"Input Microphone (WASAPI):", WS_CHILD, 20, 68, 220, 20, hwnd, nullptr, hInst, nullptr);
    cmb_in_dev_ = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL, 250, 65, 420, 200, hwnd, nullptr, hInst, nullptr);
    lbl_mic_lvl_ = CreateWindowW(L"STATIC", L"Live Mic Level:", WS_CHILD, 20, 105, 220, 20, hwnd, nullptr, hInst, nullptr);
    prg_mic_lvl_ = CreateWindowW(PROGRESS_CLASSW, L"", WS_CHILD, 250, 105, 420, 18, hwnd, nullptr, hInst, nullptr);
    SendMessageW(prg_mic_lvl_, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

    lbl_vad_ = CreateWindowW(L"STATIC", L"Silero VAD Threshold (0.10 - 0.90):", WS_CHILD, 20, 142, 220, 20, hwnd, nullptr, hInst, nullptr);
    edt_vad_ = CreateWindowW(L"EDIT", L"0.50", WS_CHILD | WS_BORDER | ES_AUTOHSCROLL, 250, 139, 100, 24, hwnd, nullptr, hInst, nullptr);

    lbl_out_dev_ = CreateWindowW(L"STATIC", L"Output Speaker (WASAPI):", WS_CHILD, 20, 180, 220, 20, hwnd, nullptr, hInst, nullptr);
    cmb_out_dev_ = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL, 250, 177, 420, 200, hwnd, nullptr, hInst, nullptr);

    lbl_voice_ = CreateWindowW(L"STATIC", L"Kokoro Voice Persona:", WS_CHILD, 20, 218, 220, 20, hwnd, nullptr, hInst, nullptr);
    cmb_voice_ = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST, 250, 215, 240, 160, hwnd, nullptr, hInst, nullptr);
    const wchar_t* voices[] = { L"af_sky (Sky)", L"af_heart (Heart)", L"bf_emma (Emma)", L"am_michael (Michael)", L"bm_george (George)" };
    for (auto* v : voices) SendMessageW(cmb_voice_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(v));

    lbl_name_ = CreateWindowW(L"STATIC", L"Custom Assistant Name (blank=auto):", WS_CHILD, 20, 256, 220, 20, hwnd, nullptr, hInst, nullptr);
    edt_name_ = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_BORDER | ES_AUTOHSCROLL, 250, 253, 240, 24, hwnd, nullptr, hInst, nullptr);

    chk_aec_ = CreateWindowW(L"BUTTON", L"Enable Acoustic Echo Cancellation (AEC) & Barge-In", WS_CHILD | BS_AUTOCHECKBOX,
        250, 292, 420, 24, hwnd, nullptr, hInst, nullptr);
    btn_save_audio_ = CreateWindowW(L"BUTTON", L"Apply & Save Audio Settings", WS_CHILD | BS_PUSHBUTTON,
        250, 340, 220, 34, hwnd, reinterpret_cast<HMENU>(ID_SAVE_AUDIO), hInst, nullptr);

    // --- Tab 1: Camera & Vision ---
    chk_vision_ = CreateWindowW(L"BUTTON", L"Enable Optional Camera & VisionPsy2-850M", WS_CHILD | BS_AUTOCHECKBOX,
        20, 70, 400, 24, hwnd, nullptr, hInst, nullptr);
    lbl_cam_ = CreateWindowW(L"STATIC", L"Camera Device:", WS_CHILD, 20, 110, 180, 20, hwnd, nullptr, hInst, nullptr);
    cmb_cam_ = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST, 210, 107, 450, 160, hwnd, nullptr, hInst, nullptr);
    lbl_vmode_ = CreateWindowW(L"STATIC", L"Vision Trigger Mode:", WS_CHILD, 20, 150, 180, 20, hwnd, nullptr, hInst, nullptr);
    cmb_vmode_ = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST, 210, 147, 240, 120, hwnd, nullptr, hInst, nullptr);
    SendMessageW(cmb_vmode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"on_demand"));
    SendMessageW(cmb_vmode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"gesture_wake"));
    lbl_cam_status_ = CreateWindowW(L"STATIC", L"Camera status: Checking...", WS_CHILD, 20, 195, 640, 40, hwnd, nullptr, hInst, nullptr);
    btn_save_vision_ = CreateWindowW(L"BUTTON", L"Save Vision Settings", WS_CHILD | BS_PUSHBUTTON,
        210, 250, 200, 34, hwnd, reinterpret_cast<HMENU>(ID_SAVE_VISION), hInst, nullptr);

    // --- Tab 2: Memory Explorer ---
    edt_search_ = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_BORDER | ES_AUTOHSCROLL, 20, 65, 320, 24, hwnd, nullptr, hInst, nullptr);
    cmb_mem_tbl_ = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST, 350, 65, 160, 160, hwnd, nullptr, hInst, nullptr);
    const wchar_t* tbls[] = { L"all", L"episodes", L"facts", L"tasks_reminders", L"tool_logs" };
    for (auto* t : tbls) SendMessageW(cmb_mem_tbl_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(t));
    SendMessageW(cmb_mem_tbl_, CB_SETCURSEL, 0, 0);
    btn_search_ = CreateWindowW(L"BUTTON", L"Search", WS_CHILD | BS_PUSHBUTTON, 520, 64, 150, 26, hwnd, reinterpret_cast<HMENU>(ID_MEM_SEARCH), hInst, nullptr);

    lst_memory_ = CreateWindowW(WC_LISTVIEWW, L"", WS_CHILD | WS_BORDER | LVS_REPORT | LVS_SINGLESEL,
        20, 100, 650, 310, hwnd, nullptr, hInst, nullptr);
    ListView_SetExtendedListViewStyle(lst_memory_, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    auto add_col = [&](int idx, const wchar_t* title, int w) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.pszText = const_cast<LPWSTR>(title);
        col.cx = w;
        ListView_InsertColumn(lst_memory_, idx, &col);
    };
    add_col(0, L"Table", 95);
    add_col(1, L"Timestamp", 135);
    add_col(2, L"Role / Key", 110);
    add_col(3, L"Content", 300);

    btn_del_sel_ = CreateWindowW(L"BUTTON", L"Delete Selected", WS_CHILD | BS_PUSHBUTTON,
        20, 422, 160, 32, hwnd, reinterpret_cast<HMENU>(ID_MEM_DEL_SEL), hInst, nullptr);
    btn_clear_all_ = CreateWindowW(L"BUTTON", L"Clear All Memory + VACUUM", WS_CHILD | BS_PUSHBUTTON,
        195, 422, 220, 32, hwnd, reinterpret_cast<HMENU>(ID_MEM_CLEAR_ALL), hInst, nullptr);

    // --- Tab 3: Advanced & Hardware ---
    lbl_gpu_info_ = CreateWindowW(L"STATIC", L"GPU Telemetry...", WS_CHILD, 20, 70, 650, 50, hwnd, nullptr, hInst, nullptr);
    lbl_model_status_ = CreateWindowW(L"STATIC", L"Checking required models...", WS_CHILD, 20, 125, 430, 36, hwnd, nullptr, hInst, nullptr);
    btn_download_models_ = CreateWindowW(L"BUTTON", L"Download Missing Models", WS_CHILD | BS_PUSHBUTTON,
        460, 125, 210, 32, hwnd, reinterpret_cast<HMENU>(ID_DOWNLOAD_MODELS), hInst, nullptr);
    chk_think_ = CreateWindowW(L"BUTTON", L"Enable Qwen3 /think Mode (off = /no_think fast spoken)", WS_CHILD | BS_AUTOCHECKBOX,
        20, 175, 460, 24, hwnd, nullptr, hInst, nullptr);
    lbl_weather_ = CreateWindowW(L"STATIC", L"Default Weather Location:", WS_CHILD, 20, 215, 200, 20, hwnd, nullptr, hInst, nullptr);
    edt_weather_ = CreateWindowW(L"EDIT", L"Your City", WS_CHILD | WS_BORDER | ES_AUTOHSCROLL, 230, 212, 280, 24, hwnd, nullptr, hInst, nullptr);
    chk_autocommit_ = CreateWindowW(L"BUTTON", L"Enable Automated Git & CHANGELOG Milestone Commits", WS_CHILD | BS_AUTOCHECKBOX,
        20, 255, 460, 24, hwnd, nullptr, hInst, nullptr);
    btn_save_adv_ = CreateWindowW(L"BUTTON", L"Save Advanced Settings", WS_CHILD | BS_PUSHBUTTON,
        20, 305, 200, 34, hwnd, reinterpret_cast<HMENU>(ID_SAVE_ADV), hInst, nullptr);

    HWND all_ctrls[] = {
        lbl_in_dev_, cmb_in_dev_, lbl_mic_lvl_, prg_mic_lvl_, lbl_vad_, edt_vad_, lbl_out_dev_, cmb_out_dev_,
        lbl_voice_, cmb_voice_, lbl_name_, edt_name_, chk_aec_, btn_save_audio_,
        chk_vision_, lbl_cam_, cmb_cam_, lbl_vmode_, cmb_vmode_, lbl_cam_status_, btn_save_vision_,
        edt_search_, cmb_mem_tbl_, btn_search_, lst_memory_, btn_del_sel_, btn_clear_all_,
        lbl_gpu_info_, lbl_model_status_, btn_download_models_, chk_think_, lbl_weather_, edt_weather_, chk_autocommit_, btn_save_adv_
    };
    for (HWND c : all_ctrls) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font_regular_), TRUE);
}

void SettingsWindow::SwitchTab(int tab_index) {
    active_tab_ = tab_index;
    auto show = [&](HWND h, bool vis) { ShowWindow(h, vis ? SW_SHOW : SW_HIDE); };

    bool t0 = (tab_index == 0), t1 = (tab_index == 1), t2 = (tab_index == 2), t3 = (tab_index == 3);
    show(lbl_in_dev_, t0); show(cmb_in_dev_, t0); show(lbl_mic_lvl_, t0); show(prg_mic_lvl_, t0);
    show(lbl_vad_, t0); show(edt_vad_, t0); show(lbl_out_dev_, t0); show(cmb_out_dev_, t0);
    show(lbl_voice_, t0); show(cmb_voice_, t0); show(lbl_name_, t0); show(edt_name_, t0);
    show(chk_aec_, t0); show(btn_save_audio_, t0);

    show(chk_vision_, t1); show(lbl_cam_, t1); show(cmb_cam_, t1); show(lbl_vmode_, t1);
    show(cmb_vmode_, t1); show(lbl_cam_status_, t1); show(btn_save_vision_, t1);

    show(edt_search_, t2); show(cmb_mem_tbl_, t2); show(btn_search_, t2);
    show(lst_memory_, t2); show(btn_del_sel_, t2); show(btn_clear_all_, t2);

    show(lbl_gpu_info_, t3); show(lbl_model_status_, t3); show(btn_download_models_, t3);
    show(chk_think_, t3); show(lbl_weather_, t3);
    show(edt_weather_, t3); show(chk_autocommit_, t3); show(btn_save_adv_, t3);
}

void SettingsWindow::LoadSettingsToUI() {
    in_devices_ = WasapiAudioEngine::EnumerateInputDevices();
    out_devices_ = WasapiAudioEngine::EnumerateOutputDevices();

    SendMessageW(cmb_in_dev_, CB_RESETCONTENT, 0, 0);
    SendMessageW(cmb_in_dev_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"System Default"));
    for (const auto& d : in_devices_) SendMessageW(cmb_in_dev_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(d.name.c_str()));
    SendMessageW(cmb_in_dev_, CB_SETCURSEL, 0, 0);

    SendMessageW(cmb_out_dev_, CB_RESETCONTENT, 0, 0);
    SendMessageW(cmb_out_dev_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"System Default"));
    for (const auto& d : out_devices_) SendMessageW(cmb_out_dev_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(d.name.c_str()));
    SendMessageW(cmb_out_dev_, CB_SETCURSEL, 0, 0);

    SetWindowTextW(edt_vad_, Utf8ToWide(db_.GetSetting("vad.threshold", "0.50")).c_str());
    SetWindowTextW(edt_name_, Utf8ToWide(db_.GetSetting("identity.custom_name", "")).c_str());
    SendMessageW(chk_aec_, BM_SETCHECK, db_.GetSettingInt("audio.aec_enabled", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(cmb_voice_, CB_SETCURSEL, 0, 0);

    // Camera enumeration (Media Foundation)
    SendMessageW(cmb_cam_, CB_RESETCONTENT, 0, 0);
    SendMessageW(cmb_cam_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"None / Disabled (Camera-Optional)"));
    IMFAttributes* attr = nullptr;
    IMFActivate** devices = nullptr;
    UINT32 cam_count = 0;
    if (SUCCEEDED(MFCreateAttributes(&attr, 1))) {
        attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        if (SUCCEEDED(MFEnumDeviceSources(attr, &devices, &cam_count))) {
            for (UINT32 i = 0; i < cam_count; ++i) {
                WCHAR* name = nullptr;
                UINT32 len = 0;
                if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &len))) {
                    SendMessageW(cmb_cam_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
                    CoTaskMemFree(name);
                }
                devices[i]->Release();
            }
            CoTaskMemFree(devices);
        }
        attr->Release();
    }
    SendMessageW(cmb_cam_, CB_SETCURSEL, cam_count > 0 ? 1 : 0, 0);
    std::wstring cam_msg = cam_count > 0
        ? L"Detected " + std::to_wstring(cam_count) + L" camera(s). VisionPsy2 loads on-demand only."
        : L"No camera detected. OS1E runs in camera-less mode (VisionPsy2 unloaded, ~1.2 GB VRAM saved).";
    SetWindowTextW(lbl_cam_status_, cam_msg.c_str());
    SendMessageW(chk_vision_, BM_SETCHECK, db_.GetSettingInt("vision.enabled", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(cmb_vmode_, CB_SETCURSEL, 0, 0);

    // Advanced & GPU
    std::wstring gpu_txt = L"GPU: " + gpu_.adapter_name + L"\n" + gpu_.status_message +
        L" (Free: " + std::to_wstring(gpu_.free_vram_mb) + L" MB / Total: " + std::to_wstring(gpu_.total_vram_mb) + L" MB)";
    SetWindowTextW(lbl_gpu_info_, gpu_txt.c_str());
    SetWindowTextW(lbl_model_status_, AreRequiredModelsPresent()
        ? L"Models: All required models (LLM, VAD, Whisper, TTS) are present."
        : L"Models: Some required models are missing. Click 'Download Missing Models'.");
    SendMessageW(chk_think_, BM_SETCHECK, db_.GetSettingInt("llm.think_mode", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(edt_weather_, Utf8ToWide(db_.GetSetting("weather.default_location", "Your City")).c_str());
    SendMessageW(chk_autocommit_, BM_SETCHECK, db_.GetSettingInt("git.auto_commit", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
}

void SettingsWindow::SaveAudioSettings() {
    int in_idx = static_cast<int>(SendMessageW(cmb_in_dev_, CB_GETCURSEL, 0, 0));
    std::wstring in_id = (in_idx > 0 && in_idx - 1 < static_cast<int>(in_devices_.size()))
        ? in_devices_[in_idx - 1].id : L"default";
    db_.SetSetting("audio.input_device_id", WideToUtf8(in_id));
    audio_.SetInputDevice(in_id);

    WCHAR buf[256]{};
    GetWindowTextW(edt_vad_, buf, 256);
    db_.SetSetting("vad.threshold", WideToUtf8(buf));

    GetWindowTextW(edt_name_, buf, 256);
    db_.SetSetting("identity.custom_name", WideToUtf8(buf));

    int aec = (SendMessageW(chk_aec_, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    db_.SetSetting("audio.aec_enabled", std::to_string(aec));
}

void SettingsWindow::SaveVisionSettings() {
    int vis = (SendMessageW(chk_vision_, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    db_.SetSetting("vision.enabled", std::to_string(vis));
}

void SettingsWindow::SaveAdvancedSettings() {
    int think = (SendMessageW(chk_think_, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    db_.SetSetting("llm.think_mode", std::to_string(think));

    WCHAR buf[256]{};
    GetWindowTextW(edt_weather_, buf, 256);
    db_.SetSetting("weather.default_location", WideToUtf8(buf));

    int ac = (SendMessageW(chk_autocommit_, BM_GETCHECK, 0, 0) == BST_CHECKED) ? 1 : 0;
    db_.SetSetting("git.auto_commit", std::to_string(ac));
}

void SettingsWindow::RefreshMemoryList() {
    WCHAR qbuf[256]{};
    GetWindowTextW(edt_search_, qbuf, 256);
    int tbl_idx = static_cast<int>(SendMessageW(cmb_mem_tbl_, CB_GETCURSEL, 0, 0));
    const char* tbls[] = { "all", "episodes", "facts", "tasks_reminders", "tool_logs" };
    std::string tbl = (tbl_idx >= 0 && tbl_idx < 5) ? tbls[tbl_idx] : "all";

    mem_rows_ = db_.SearchMemory(tbl, WideToUtf8(qbuf));
    ListView_DeleteAllItems(lst_memory_);
    for (int i = 0; i < static_cast<int>(mem_rows_.size()); ++i) {
        std::wstring wt = Utf8ToWide(mem_rows_[i].table_name);
        std::wstring wts = Utf8ToWide(mem_rows_[i].timestamp);
        std::wstring wk = Utf8ToWide(mem_rows_[i].key_or_role);
        std::wstring wc = Utf8ToWide(mem_rows_[i].content);

        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.pszText = const_cast<LPWSTR>(wt.c_str());
        ListView_InsertItem(lst_memory_, &item);
        ListView_SetItemText(lst_memory_, i, 1, const_cast<LPWSTR>(wts.c_str()));
        ListView_SetItemText(lst_memory_, i, 2, const_cast<LPWSTR>(wk.c_str()));
        ListView_SetItemText(lst_memory_, i, 3, const_cast<LPWSTR>(wc.c_str()));
    }
}

void SettingsWindow::UpdateMicMeter() {
    if (active_tab_ != 0) return;
    int pct = static_cast<int>((std::min)(100.0f, audio_.GetMicRmsLevel() * 400.0f));
    SendMessageW(prg_mic_lvl_, PBM_SETPOS, pct, 0);
}

} // namespace os1e
