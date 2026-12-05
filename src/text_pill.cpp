#include "text_pill.h"
#include <commdlg.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <cstring>

#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")

namespace os1e {

namespace {
constexpr size_t kMaxText = 1000;
const wchar_t* const kPasteFile = L".cache\\paste.bmp";

// A surrogate pair goes in whole or not at all.
bool Fits(const std::wstring& text, wchar_t c) {
    if (IS_LOW_SURROGATE(c)) return !text.empty() && IS_HIGH_SURROGATE(text.back());
    return text.size() + (IS_HIGH_SURROGATE(c) ? 2 : 1) <= kMaxText;
}

// Saves a clipboard device-independent bitmap as a .bmp file.
bool SaveDib(HANDLE dib) {
    const auto* header = static_cast<const BITMAPINFOHEADER*>(GlobalLock(dib));
    if (!header) return false;
    const DWORD size = static_cast<DWORD>(GlobalSize(dib));
    if (size < sizeof(BITMAPINFOHEADER) || header->biSize < sizeof(BITMAPINFOHEADER) || header->biSize > size) {
        GlobalUnlock(dib);
        return false;
    }
    DWORD offset = header->biSize + header->biClrUsed * 4;
    if (!header->biClrUsed && header->biBitCount <= 8) offset += (1u << header->biBitCount) * 4;
    if (header->biCompression == BI_BITFIELDS && header->biSize == sizeof(BITMAPINFOHEADER)) offset += 12;
    BITMAPFILEHEADER file{};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + offset;
    file.bfSize = sizeof(file) + size;
    CreateDirectoryW(L".cache", nullptr);
    HANDLE out = CreateFileW(kPasteFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD written = 0;
    const bool ok = out != INVALID_HANDLE_VALUE && WriteFile(out, &file, sizeof(file), &written, nullptr) &&
                    WriteFile(out, header, size, &written, nullptr);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    GlobalUnlock(dib);
    return ok;
}
} // namespace

bool TextPill::Char(HWND, wchar_t c) {
    if (c == L'\r') return !Empty();
    if (c == L'\b') {
        if (!text_.empty()) {
            const bool pair = text_.size() > 1 && IS_LOW_SURROGATE(text_.back());
            text_.erase(text_.size() - (pair ? 2 : 1));
        } else {
            if (image_ == kPasteFile) DeleteFileW(kPasteFile);
            image_.clear();
        }
    } else if (c >= 32 && c != 127 && Fits(text_, c)) {
        text_ += c;
    }
    return false;
}

void TextPill::Escape() {
    if (image_ == kPasteFile) DeleteFileW(kPasteFile); // discarded without being sent
    text_.clear();
    image_.clear();
}

void TextPill::Attach(const std::wstring& path) {
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return;
    const wchar_t* ext = path.c_str() + dot;
    for (const wchar_t* ok : { L".png", L".jpg", L".jpeg", L".bmp" }) {
        if (_wcsicmp(ext, ok) != 0) continue;
        if (image_ == kPasteFile && path != kPasteFile) DeleteFileW(kPasteFile); // replaced before it was sent
        image_ = path;
    }
}

void TextPill::Browse(HWND hwnd) {
    wchar_t path[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = L"Images\0*.png;*.jpg;*.jpeg;*.bmp\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH;
    // NOCHANGEDIR: models and the database are found relative to the working directory.
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) Attach(path);
}

void TextPill::Paste(HWND hwnd) {
    if (!OpenClipboard(hwnd)) return;
    if (HANDLE drop = GetClipboardData(CF_HDROP)) {
        wchar_t path[MAX_PATH]{};
        if (DragQueryFileW(static_cast<HDROP>(drop), 0, path, MAX_PATH)) Attach(path);
    } else if (HANDLE text = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* s = static_cast<const wchar_t*>(GlobalLock(text))) {
            for (; *s && text_.size() < kMaxText; ++s) {
                if (*s == L'\n' || *s == L'\t') text_ += L' ';
                else if (*s >= 32 && *s != 127 && Fits(text_, *s)) text_ += *s;
            }
            GlobalUnlock(text);
        }
    } else if (HANDLE dib = GetClipboardData(CF_DIB)) {
        if (SaveDib(dib)) image_ = kPasteFile;
    }
    CloseClipboard();
}

void TextPill::Take(std::string& text, std::wstring& image) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, text_.c_str(), static_cast<int>(text_.size()), nullptr, 0, nullptr, nullptr);
    text.assign(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, text_.c_str(), static_cast<int>(text_.size()), &text[0], n, nullptr, nullptr);
    image = image_;
    image_.clear(); // the receiver deletes a pasted file after reading it
    Escape();
}

bool TextPill::Contains(float x, float y) const {
    return x >= rect_.left && x <= rect_.right && y >= rect_.top && y <= rect_.bottom;
}

bool TextPill::OnAttachButton(float x, float y) const {
    return Contains(x, y) && x <= rect_.left + 44.0f;
}

void TextPill::Draw(ID2D1RenderTarget* target, IDWriteTextFormat* font, float width, float height, bool caret) {
    rect_ = D2D1::RectF(width * 0.18f, height * 0.76f - 20.0f, width * 0.82f, height * 0.76f + 20.0f);
    if (target != brush_target_ || !brush_) {
        brush_.Reset();
        target->CreateSolidColorBrush(D2D1::ColorF(0.953f, 0.875f, 0.824f), brush_.GetAddressOf());
        brush_target_ = target;
    }
    ID2D1SolidColorBrush* brush = brush_.Get();
    if (!brush || !font) return;
    const D2D1_COLOR_F cream = D2D1::ColorF(ink_);
    brush->SetColor(cream);
    auto alpha = [&](float a) { brush->SetOpacity(a); };
    const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(rect_, 20.0f, 20.0f);
    alpha(0.14f);
    target->FillRoundedRectangle(pill, brush);
    alpha(0.45f);
    target->DrawRoundedRectangle(pill, brush, 1.0f);

    const float cy = (rect_.top + rect_.bottom) * 0.5f, bx = rect_.left + 22.0f;
    alpha(0.9f);
    target->DrawLine(D2D1::Point2F(bx - 7, cy), D2D1::Point2F(bx + 7, cy), brush, 1.8f);
    target->DrawLine(D2D1::Point2F(bx, cy - 7), D2D1::Point2F(bx, cy + 7), brush, 1.8f);

    std::wstring shown = text_;
    if (!image_.empty()) {
        const size_t slash = image_.find_last_of(L"\\/");
        shown = L"[" + image_.substr(slash + 1) + L"]  " + text_;
    }
    const bool hint = shown.empty();
    if (hint) shown = L"Type a message, Enter to send";
    if (!dwrite_ && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
        return;
    }
    if (!layout_ || shown != laid_out_) {
        layout_.Reset();
        if (FAILED(dwrite_->CreateTextLayout(shown.c_str(), static_cast<UINT32>(shown.size()), font, 4000.0f, 20.0f,
                layout_.GetAddressOf()))) {
            return;
        }
        layout_->SetFontSize(14.0f, { 0, static_cast<UINT32>(shown.size()) });
        layout_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        laid_out_ = shown;
    }
    DWRITE_TEXT_METRICS metrics{};
    layout_->GetMetrics(&metrics);
    const D2D1_RECT_F view = D2D1::RectF(rect_.left + 44.0f, rect_.top, rect_.right - 18.0f, rect_.bottom);
    // Scroll so the end of a long message stays visible.
    const float overflow = metrics.widthIncludingTrailingWhitespace - (view.right - view.left - 4.0f);
    const float x = view.left - (!hint && overflow > 0 ? overflow : 0.0f);
    target->PushAxisAlignedClip(view, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    alpha(hint ? 0.55f : 1.0f);
    target->DrawTextLayout(D2D1::Point2F(x, cy - 10.0f), layout_.Get(), brush);
    if (caret) {
        const float cx = hint ? view.left : x + metrics.widthIncludingTrailingWhitespace + 1.0f;
        alpha(0.9f);
        target->DrawLine(D2D1::Point2F(cx, cy - 9), D2D1::Point2F(cx, cy + 9), brush, 1.2f);
    }
    target->PopAxisAlignedClip();
}

} // namespace os1e
