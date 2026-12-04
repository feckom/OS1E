#pragma once

// Text-area style selection over a list of lines, and plain-text clipboard writing.

#include <windows.h>
#include <string>
#include <vector>

namespace os1e {

struct TextPos {
    unsigned long long line = 0; // a key that grows down the list; it need not be contiguous
    size_t ch = 0;
};
inline bool operator<(const TextPos& a, const TextPos& b) { return a.line != b.line ? a.line < b.line : a.ch < b.ch; }
inline bool operator==(const TextPos& a, const TextPos& b) { return a.line == b.line && a.ch == b.ch; }

struct TextLine {
    unsigned long long key;
    std::wstring text;
};

// The selected part [from, to) of one line of `length` characters; false when none of it is.
inline bool SelectedSpan(unsigned long long key, size_t length, TextPos a, TextPos b, size_t& from, size_t& to) {
    if (b < a) {
        const TextPos swap = a;
        a = b;
        b = swap;
    }
    if (a == b || key < a.line || key > b.line) return false;
    from = key == a.line ? (a.ch < length ? a.ch : length) : 0;
    to = key == b.line ? (b.ch < length ? b.ch : length) : length;
    return true;
}

// Exactly the selected text, a line break between lines. `lines` is in display order.
inline std::wstring SelectedText(const std::vector<TextLine>& lines, TextPos a, TextPos b) {
    std::wstring out;
    bool first = true;
    for (const TextLine& line : lines) {
        size_t from = 0, to = 0;
        if (!SelectedSpan(line.key, line.text.size(), a, b, from, to)) continue;
        if (!first) out += L"\r\n";
        out += line.text.substr(from, to - from);
        first = false;
    }
    return out;
}

// {start, end} of the word (or run of other characters) at `at`, for a double click.
inline void WordAt(const std::wstring& text, size_t at, size_t& from, size_t& to) {
    from = to = 0;
    if (text.empty()) return;
    if (at >= text.size()) at = text.size() - 1;
    auto kind = [](wchar_t c) { return c == L' ' ? 0 : IsCharAlphaNumericW(c) || c == L'_' ? 1 : 2; };
    from = at;
    to = at + 1;
    while (from > 0 && kind(text[from - 1]) == kind(text[at])) --from;
    while (to < text.size() && kind(text[to]) == kind(text[at])) ++to;
}

inline bool CopyToClipboard(HWND owner, const std::wstring& text) {
    if (text.empty() || !OpenClipboard(owner)) return false;
    bool copied = false;
    EmptyClipboard();
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t))) {
        if (void* to = GlobalLock(memory)) {
            memcpy(to, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(memory);
            copied = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
        }
        if (!copied) GlobalFree(memory);
    }
    CloseClipboard();
    return copied;
}

} // namespace os1e
