#pragma once

#include <string>

namespace os1e {

// Describes an image file with VisionPsy2 on a temporary llama-server, which is
// stopped again afterwards to free VRAM. Returns empty on failure.
std::string DescribeImage(const std::wstring& image_path, const std::string& question);

} // namespace os1e
