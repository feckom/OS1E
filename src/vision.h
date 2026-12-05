#pragma once

#include <functional>
#include <string>

namespace os1e {

// Describes an image file with VisionPsy2 on its own llama-server. The server stays loaded
// for a while if enough VRAM remains free, otherwise it is stopped. Returns empty on failure.
std::string DescribeImage(const std::wstring& image_path, const std::string& question,
                          const std::function<bool()>& stop = {});

// Stops a server left loaded once it has been unused long enough, or at once with `now`.
void TrimVision(bool now = false);

// Ends a running description and refuses new ones; call when the app is closing.
void AbortVision();

} // namespace os1e
