#pragma once

#include <atomic>
#include <string>
#include <thread>
#include <vector>

namespace os1e {

std::vector<std::wstring> ListCameras();

// One frame to a BMP. The camera is opened, allowed to settle, read and released again.
// device: friendly name, or empty for the first camera.
bool CaptureCamera(const std::wstring& device, const std::wstring& bmp_path, std::string& error);

// Primary display, scaled to at most 1280 pixels wide.
bool CaptureScreen(const std::wstring& bmp_path, std::string& error);

bool CameraBusy(); // true while a camera is open

// Continuous frames for the Settings preview, held in memory only. While it runs,
// CaptureCamera() of the same device takes the latest frame instead of opening it again.
class CameraPreview {
public:
    // While reserved, other previews must close so that this one can have the camera.
    static void Reserve(bool on);
    static bool Reserved();
    unsigned Frames() const; // frames since the running preview opened

    ~CameraPreview();
    void Start(const std::wstring& device); // no-op while already running for this device
    void Stop();                            // does not wait; the camera closes within a frame
    // BGRA, top row first. False until there is a frame newer than `seen`.
    bool Latest(std::vector<unsigned char>& pixels, int& width, int& height, unsigned& seen) const;
    bool Failed() const { return failed_.load(); }

private:
    void Run(std::wstring device);
    std::thread thread_;
    std::wstring device_;
    std::atomic<bool> stop_{ false }, failed_{ false };
};

} // namespace os1e
