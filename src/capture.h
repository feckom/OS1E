#pragma once

#include <string>
#include <vector>

namespace os1e {

std::vector<std::wstring> ListCameras();

// One frame to a BMP. The camera is opened, allowed to settle, read and released again.
// device: friendly name, or empty for the first camera.
bool CaptureCamera(const std::wstring& device, const std::wstring& bmp_path, std::string& error);

// Primary display, scaled to at most 1280 pixels wide.
bool CaptureScreen(const std::wstring& bmp_path, std::string& error);

bool CameraBusy(); // true while a camera is open

} // namespace os1e
