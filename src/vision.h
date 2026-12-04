#pragma once

#include <functional>
#include <string>

namespace os1e {

// Describes an image file with VisionPsy2 on a temporary llama-server, which is
// stopped again afterwards to free VRAM. Returns empty on failure.
std::string DescribeImage(const std::wstring& image_path, const std::string& question,
                          const std::function<bool()>& stop = {});

// Ends a running description and refuses new ones; call when the app is closing.
void AbortVision();

} // namespace os1e
