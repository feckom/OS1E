#pragma once

#include "db.h"
#include "gpu_info.h"
#include "audio_wasapi.h"
#include <windows.h>

namespace os1e {

class SettingsWindow {
public:
    SettingsWindow(Database& db, WasapiAudioEngine& audio, const GpuTelemetry& gpu);
    ~SettingsWindow();

    void Show(HWND parent, int initial_tab = -1);
    void Hide();
    bool IsVisible() const;
    static bool AreRequiredModelsPresent();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateControls(HWND hwnd);
    void SwitchTab(int tab_index);
    void LoadSettingsToUI();
    void SaveAudioSettings();
    void SaveVisionSettings();
    void SaveAdvancedSettings();
    void RefreshMemoryList();
    void UpdateMicMeter();

    Database& db_;
    WasapiAudioEngine& audio_;
    GpuTelemetry gpu_;

    HWND hwnd_ = nullptr;
    HWND parent_ = nullptr;
    HFONT font_regular_ = nullptr;
    HFONT font_bold_ = nullptr;
    HBRUSH brush_bg_ = nullptr;
    HBRUSH brush_card_ = nullptr;
    HBRUSH brush_accent_ = nullptr;

    int active_tab_ = 0;

    // Tab buttons
    HWND btn_tab_[4]{};

    // Tab 0: Audio & Voice
    HWND lbl_in_dev_ = nullptr, cmb_in_dev_ = nullptr;
    HWND lbl_mic_lvl_ = nullptr, prg_mic_lvl_ = nullptr;
    HWND lbl_vad_ = nullptr, edt_vad_ = nullptr;
    HWND lbl_out_dev_ = nullptr, cmb_out_dev_ = nullptr;
    HWND lbl_voice_ = nullptr, cmb_voice_ = nullptr;
    HWND lbl_name_ = nullptr, edt_name_ = nullptr;
    HWND chk_aec_ = nullptr, btn_save_audio_ = nullptr;

    // Tab 1: Camera & Vision
    HWND chk_vision_ = nullptr;
    HWND lbl_cam_ = nullptr, cmb_cam_ = nullptr;
    HWND lbl_vmode_ = nullptr, cmb_vmode_ = nullptr;
    HWND btn_save_vision_ = nullptr;
    HWND lbl_cam_status_ = nullptr;

    // Tab 2: Memory Explorer
    HWND edt_search_ = nullptr, cmb_mem_tbl_ = nullptr, btn_search_ = nullptr;
    HWND lst_memory_ = nullptr;
    HWND btn_del_sel_ = nullptr, btn_clear_all_ = nullptr;

    // Tab 3: Advanced & Hardware
    HWND lbl_gpu_info_ = nullptr;
    HWND lbl_model_status_ = nullptr;
    HWND btn_download_models_ = nullptr;
    HWND chk_think_ = nullptr;
    HWND lbl_weather_ = nullptr, edt_weather_ = nullptr;
    HWND chk_autocommit_ = nullptr;
    HWND btn_save_adv_ = nullptr;

    std::vector<AudioDeviceInfo> in_devices_;
    std::vector<AudioDeviceInfo> out_devices_;
    std::vector<MemoryRow> mem_rows_;
};

} // namespace os1e
