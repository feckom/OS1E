#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <string>
#include <wrl/client.h>

namespace os1e {

// Single-line input drawn where the microphone waveform sits, used when there is no mic.
class TextPill {
public:
    // Window messages in text mode. Returns true when the user pressed Enter.
    bool Char(HWND hwnd, wchar_t c);
    void Escape();
    void Attach(const std::wstring& path); // ignores anything that is not an image
    void Browse(HWND hwnd);
    void Paste(HWND hwnd);
    void DiscardDeviceResources() { brush_.Reset(); } // after the render target is lost

    bool Empty() const { return text_.empty() && image_.empty(); }
    // Hands over the message and clears the pill.
    void Take(std::string& text, std::wstring& image);

    void SetInk(unsigned rgb) { ink_ = rgb; }
    void Draw(ID2D1RenderTarget* target, IDWriteTextFormat* font, float width, float height, bool caret);
    bool Contains(float x, float y) const;
    bool OnAttachButton(float x, float y) const;

private:
    std::wstring text_, image_;
    D2D1_RECT_F rect_{};
    unsigned ink_ = 0xF3DFD2;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    ID2D1RenderTarget* brush_target_ = nullptr;
    std::wstring laid_out_;
};

} // namespace os1e
