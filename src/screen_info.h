#pragma once

// The persistent time, date and weather above the output wave, drawn in the wave's colour.

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <windows.h>

namespace os1e {

struct ScreenInfo {
    bool time = false, date = false, weather = false;
    bool has_weather = false;
    int code = 0; // WMO
    float celsius = 0.0f;
};

namespace screen_detail {

inline void Cloud(ID2D1RenderTarget* rt, ID2D1Brush* ink, float x, float y, float s) {
    // Overlapping solid shapes make one silhouette.
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x - 0.22f * s, y + 0.04f * s), 0.18f * s, 0.18f * s), ink);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 0.03f * s, y - 0.08f * s), 0.26f * s, 0.26f * s), ink);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 0.26f * s, y + 0.06f * s), 0.16f * s, 0.16f * s), ink);
    rt->FillRectangle(D2D1::RectF(x - 0.22f * s, y + 0.04f * s, x + 0.26f * s, y + 0.22f * s), ink);
}

inline void Sun(ID2D1RenderTarget* rt, ID2D1Brush* ink, float x, float y, float s) {
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), 0.21f * s, 0.21f * s), ink);
    for (int i = 0; i < 8; ++i) {
        const float a = i * 0.7853982f, c = std::cos(a), n = std::sin(a);
        rt->DrawLine(D2D1::Point2F(x + c * 0.30f * s, y + n * 0.30f * s),
            D2D1::Point2F(x + c * 0.45f * s, y + n * 0.45f * s), ink, 0.07f * s);
    }
}

// An icon in a square of side s centred on (x, y).
inline void WeatherIcon(ID2D1RenderTarget* rt, ID2D1Brush* ink, int code, float x, float y, float s) {
    const bool snow = (code >= 71 && code <= 77) || code == 85 || code == 86;
    const bool rain = (code >= 51 && code <= 67) || (code >= 80 && code <= 82);
    const bool storm = code >= 95;
    if (code <= 1) {
        Sun(rt, ink, x, y, s);
    } else if (code == 2) { // partly cloudy
        Sun(rt, ink, x + 0.14f * s, y - 0.16f * s, 0.7f * s);
        Cloud(rt, ink, x - 0.05f * s, y + 0.13f * s, 0.9f * s);
    } else if (code == 45 || code == 48) { // fog
        for (int i = 0; i < 4; ++i) {
            const float at = y + (i - 1.5f) * 0.18f * s, shift = (i % 2 ? 0.07f : -0.07f) * s;
            rt->DrawLine(D2D1::Point2F(x - 0.36f * s + shift, at), D2D1::Point2F(x + 0.36f * s + shift, at), ink,
                0.07f * s);
        }
    } else if (!rain && !snow && !storm) {
        Cloud(rt, ink, x, y, 1.15f * s);
    } else {
        Cloud(rt, ink, x, y - 0.14f * s, s);
        if (storm) {
            const D2D1_POINT_2F bolt[4] = { { x + 0.06f * s, y + 0.10f * s }, { x - 0.09f * s, y + 0.29f * s },
                { x + 0.06f * s, y + 0.27f * s }, { x - 0.07f * s, y + 0.47f * s } };
            for (int i = 0; i < 3; ++i) rt->DrawLine(bolt[i], bolt[i + 1], ink, 0.07f * s);
        } else {
            for (int i = -1; i <= 1; ++i) {
                const float at = x + i * 0.2f * s;
                if (snow) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(at, y + (i ? 0.22f : 0.36f) * s), 0.055f * s,
                        0.055f * s), ink);
                } else {
                    rt->DrawLine(D2D1::Point2F(at + 0.04f * s, y + 0.18f * s),
                        D2D1::Point2F(at - 0.05f * s, y + 0.40f * s), ink, 0.06f * s);
                }
            }
        }
    }
}

} // namespace screen_detail

// `ink` already carries the colour. Everything stays above the output wave (top 30 percent).
inline void DrawScreenInfo(ID2D1RenderTarget* rt, IDWriteFactory* dwrite, ID2D1Brush* ink, float w, float h,
                           const ScreenInfo& info) {
    const bool weather = info.weather && info.has_weather;
    if (!dwrite || (!info.time && !info.date && !weather)) return;
    using Microsoft::WRL::ComPtr;
    struct Block {
        ComPtr<IDWriteTextLayout> layout;
        float width = 0.0f, height = 0.0f;
    };
    auto make = [&](const std::wstring& text, float size, DWRITE_FONT_WEIGHT weight) {
        Block block;
        ComPtr<IDWriteTextFormat> format;
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &format))) return block;
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (FAILED(dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), 2000.0f,
                1000.0f, &block.layout)) || FAILED(block.layout->GetMetrics(&metrics))) return Block{};
        block.layout->SetMaxWidth(metrics.width + 1.0f);
        block.width = metrics.width;
        block.height = metrics.height;
        return block;
    };

    SYSTEMTIME now{};
    GetLocalTime(&now);
    const float size = (std::max)(11.0f, h * 0.036f), icon = size * 1.2f; // weather matches the date
    Block clock, date, degrees;
    if (info.time) {
        wchar_t text[8]{};
        swprintf_s(text, L"%02u:%02u", now.wHour, now.wMinute);
        clock = make(text, (std::max)(22.4f, h * 0.112f), DWRITE_FONT_WEIGHT_SEMI_BOLD);
    }
    if (info.date) {
        wchar_t text[100]{};
        GetDateFormatEx(L"en-GB", 0, &now, L"dddd, d MMMM yyyy", text, 100, nullptr);
        date = make(text, size, DWRITE_FONT_WEIGHT_NORMAL);
    }
    if (weather) {
        wchar_t text[24]{};
        swprintf_s(text, L"%d\x00B0" L"C", static_cast<int>(std::lround(info.celsius)));
        degrees = make(text, size, DWRITE_FONT_WEIGHT_NORMAL);
    }

    // The time on top; below it one row: date, a gap, then icon and temperature.
    const float top = h * 0.055f;
    if (clock.layout) {
        rt->DrawTextLayout(D2D1::Point2F((w - clock.width) / 2.0f, top), clock.layout.Get(), ink);
    }
    const float space = icon * 0.25f;
    const float right = weather && degrees.layout ? icon + space + degrees.width : 0.0f;
    const float gap = date.layout && right > 0.0f ? size * 1.5f : 0.0f;
    const float x = (w - date.width - gap - right) / 2.0f, row = top + clock.height;
    if (date.layout) rt->DrawTextLayout(D2D1::Point2F(x, row), date.layout.Get(), ink);
    if (right > 0.0f) {
        const float at = x + date.width + gap;
        screen_detail::WeatherIcon(rt, ink, info.code, at + icon / 2.0f, row + degrees.height / 2.0f, icon);
        rt->DrawTextLayout(D2D1::Point2F(at + icon + space, row), degrees.layout.Get(), ink);
    }
}

} // namespace os1e
