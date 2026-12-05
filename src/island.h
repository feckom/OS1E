#pragma once

// The "Dynamic Island": a top-centre capsule of icons that replaces a context menu.
// All coordinates are DIPs. Behaviour (Update, hit tests) is separate from drawing.

#include <array>
#include <map>
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>

namespace os1e {

class DynamicIsland {
public:
    enum Item { Mic, Sound, Play, Modes, Camera, TextInput, Captions, Pin, Fullscreen, Memory, Settings, Exit, ItemCount };
    static constexpr float kTop = 11.0f, kHeight = 38.0f, kCell = 40.0f, kPad = 8.0f, kDivider = 9.0f;
    static constexpr float kWidth = kCell * ItemCount + kDivider + 2 * kPad;
    static constexpr float kTrigger = 24.0f;                  // top strip that opens it
    static constexpr float kOpenSeconds = 0.2f, kGrace = 0.35f, kUnvisited = 4.0f;

    struct State { // what the icons reflect
        bool mic_muted = false, sound_muted = false, camera_off = false, text_input = false, text_input_available = true, captions = false, lyrics = false, music_playing = false, shuffle = false, repeat = false, on_top = false, fullscreen = false;
    };

    // Right-click: stays until the pointer has been on it once (or a few seconds pass).
    void Open() {
        open_ = true;
        pinned_ = true;
        away_ = 0.0f;
    }
    void Close() {
        open_ = pinned_ = false;
        suppressed_ = true; // not reopened by the same hover
    }
    bool IsOpen() const { return open_; }
    bool Visible() const { return progress_ > 0.001f; }

    // x, y: pointer; inside: it is over this window; button: a mouse button is held.
    void Update(float dt, float width, float x, float y, bool inside, bool button) {
        const bool over = inside && Visible() && Contains(width, x, y);
        const bool trigger = inside && y >= 0.0f && y < kTrigger;
        if (!trigger && !over) suppressed_ = false;
        // A held button may be dragging the window: never open under it.
        if (trigger && !button && !suppressed_) {
            open_ = true;
            pinned_ = false;
        }
        if (open_) {
            if (over || trigger) {
                away_ = 0.0f;
                if (over) pinned_ = false;
            } else {
                away_ += dt;
                if (away_ >= (pinned_ ? kUnvisited : kGrace)) open_ = pinned_ = false;
            }
        }
        const float step = dt / kOpenSeconds;
        progress_ = open_ ? (std::min)(1.0f, progress_ + step) : (std::max)(0.0f, progress_ - step);

        const int hover = open_ && over ? ItemAt(width, x, y) : -1;
        if (hover >= 0) {
            const float target = CellLeft(width, hover) - Left(width); // from the capsule: survives a resize
            if (highlight_ <= 0.01f) highlight_x_ = target; // appear in place, then glide
            else highlight_x_ += (target - highlight_x_) * (std::min)(1.0f, dt * 18.0f);
            hovered_ = hover;
        }
        highlight_ += ((hover >= 0 ? 1.0f : 0.0f) - highlight_) * (std::min)(1.0f, dt * 14.0f);
    }

    float Eased() const { // cubic ease-out
        const float u = 1.0f - progress_;
        return 1.0f - u * u * u;
    }
    D2D1_RECT_F Bounds(float width) const {
        const float e = Eased(), w = kHeight + (kWidth - kHeight) * e, top = kTop - 7.0f * (1.0f - e);
        return D2D1::RectF((width - w) / 2.0f, top, (width + w) / 2.0f, top + kHeight);
    }
    bool Contains(float width, float x, float y) const {
        const D2D1_RECT_F r = Bounds(width);
        return Visible() && x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
    }
    static float Left(float width) { return (width - kWidth) / 2.0f; } // of the fully open capsule
    static float CellLeft(float width, int item) {
        return (width - kWidth) / 2.0f + kPad + kCell * item + (item >= Exit ? kDivider : 0.0f);
    }
    // The icon under the pointer, or -1.
    int ItemAt(float width, float x, float y) const {
        if (!open_ || progress_ < 0.6f || !Contains(width, x, y)) return -1;
        for (int i = 0; i < ItemCount; ++i) {
            if (x >= CellLeft(width, i) && x < CellLeft(width, i) + kCell) return i;
        }
        return -1;
    }

    void Draw(ID2D1RenderTarget* target, ID2D1Factory* factory, IDWriteFactory* dwrite, ID2D1SolidColorBrush* brush,
              float width, unsigned ink, unsigned back, const State& state) {
        // Inverted: the capsule takes the caption colour, icons the background colour.
        if (!Visible()) return;
        if (!stroke_) {
            factory->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND), nullptr, 0, &stroke_);
        }
        const float e = Eased();
        const D2D1_RECT_F r = Bounds(width);
        auto pill = [](const D2D1_RECT_F& box) {
            const float radius = (box.bottom - box.top) / 2.0f;
            return D2D1::RoundedRect(box, radius, radius);
        };
        for (int i = 4; i >= 1; --i) { // soft shadow
            brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.055f * e));
            target->FillRoundedRectangle(pill(D2D1::RectF(r.left - i, r.top - i + 3, r.right + i, r.bottom + i + 3)), brush);
        }
        brush->SetColor(D2D1::ColorF(ink, 0.97f * e));
        target->FillRoundedRectangle(pill(r), brush);
        brush->SetColor(D2D1::ColorF(back, 0.22f * e));
        target->DrawRoundedRectangle(pill(D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f)),
            brush, 1.0f);

        const float cy = r.top + kHeight / 2.0f, icons = (std::max)(0.0f, (e - 0.5f) * 2.0f);
        target->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (highlight_ > 0.01f) {
            const float at = Left(width) + highlight_x_;
            brush->SetColor(D2D1::ColorF(back, 0.18f * highlight_ * icons));
            target->FillRoundedRectangle(pill(D2D1::RectF(at + 3, cy - 15, at + kCell - 3, cy + 15)), brush);
        }
        const float divider = CellLeft(width, Exit) - kDivider / 2.0f;
        brush->SetColor(D2D1::ColorF(back, 0.3f * icons));
        target->DrawLine(D2D1::Point2F(divider, cy - 9), D2D1::Point2F(divider, cy + 9), brush, 1.0f);
        for (int i = 0; i < ItemCount; ++i) {
            const bool dimmed = i == TextInput && !state.text_input_available;
            brush->SetColor(D2D1::ColorF(back, (dimmed ? 0.35f : 1.0f) * icons));
            const float cx = CellLeft(width, i) + kCell / 2.0f;
            Icon(target, factory, brush, static_cast<Item>(i), cx, cy, state);
            const bool on = (i == TextInput && state.text_input) || (i == Captions && (state.captions || state.lyrics)) ||
                (i == Fullscreen && state.fullscreen) || (i == Pin && state.on_top) ||
                (i == Modes && (state.shuffle || state.repeat));
            if (on) target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 13), 1.6f, 1.6f), brush);
        }
        target->PopAxisAlignedClip();
        DrawLabel(target, dwrite, brush, width, r.bottom + 6.0f, ink, back, state, e);
    }

private:
    std::map<std::array<float, 7>, Microsoft::WRL::ComPtr<ID2D1PathGeometry>> arcs_;

    void Icon(ID2D1RenderTarget* t, ID2D1Factory* factory, ID2D1Brush* b, Item item, float x, float y, const State& state) {
        const float w = 1.6f;
        auto line = [&](float x1, float y1, float x2, float y2) {
            t->DrawLine(D2D1::Point2F(x + x1, y + y1), D2D1::Point2F(x + x2, y + y2), b, w, stroke_.Get());
        };
        auto box = [&](float x1, float y1, float x2, float y2, float radius) {
            t->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + x1, y + y1, x + x2, y + y2), radius, radius), b, w,
                stroke_.Get());
        };
        auto circle = [&](float cx, float cy, float rx, float ry) {
            t->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x + cx, y + cy), rx, ry), b, w, stroke_.Get());
        };
        auto arc = [&](float x1, float y1, float x2, float y2, float rx, float ry, bool large) {
            auto& path = arcs_[{ x1, y1, x2, y2, rx, ry, large ? 1.0f : 0.0f }];
            if (!path) { // device independent, so it outlives the render target
                Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
                if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) {
                    path.Reset();
                    return;
                }
                sink->BeginFigure(D2D1::Point2F(x1, y1), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x2, y2), D2D1::SizeF(rx, ry), 0.0f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE, large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
            }
            D2D1_MATRIX_3X2_F before;
            t->GetTransform(&before);
            t->SetTransform(D2D1::Matrix3x2F::Translation(x, y) * *D2D1::Matrix3x2F::ReinterpretBaseType(&before));
            t->DrawGeometry(path.Get(), b, w, stroke_.Get());
            t->SetTransform(before);
        };
        switch (item) {
        case Mic:
            box(-3, -9, 3, 2, 3);
            arc(6, -1, -6, -1, 6, 6, false);
            line(0, 5, 0, 8);
            line(-3, 8, 3, 8);
            if (state.mic_muted) line(-8, -8, 8, 8);
            break;
        case Sound:
            line(-8, -3, -5, -3); line(-8, 3, -5, 3); line(-8, -3, -8, 3);
            line(-5, -3, -0.5f, -7); line(-5, 3, -0.5f, 7); line(-0.5f, -7, -0.5f, 7);
            if (state.sound_muted) {
                line(3, -3, 8, 3);
                line(8, -3, 3, 3);
            } else {
                arc(3, -3, 3, 3, 4, 4, false);
                arc(5, -6.5f, 5, 6.5f, 8, 8, false);
            }
            break;
        case Play: // what a click does: play, or pause
            if (state.music_playing) {
                line(-3.5f, -7, -3.5f, 7); line(3.5f, -7, 3.5f, 7);
            } else {
                line(-4, -7.5f, 7, 0); line(7, 0, -4, 7.5f); line(-4, 7.5f, -4, -7.5f);
            }
            break;
        case Modes: // a loop for repeat, crossing arrows for shuffle, both nested, or one straight arrow
            if (state.repeat) {
                line(-5, -7, 6, -7); line(6, -7, 9, -4); line(9, -4, 9, 3); line(9, 3, 6, 6);
                line(5, 7, -6, 7); line(-6, 7, -9, 4); line(-9, 4, -9, -3); line(-9, -3, -6, -6);
                line(3, -9.5f, 6, -7); line(3, -4.5f, 6, -7); line(-3, 4.5f, -6, 7); line(-3, 9.5f, -6, 7);
                if (state.shuffle) { line(-4, -2.5f, 4, 2.5f); line(-4, 2.5f, 4, -2.5f); }
            } else if (state.shuffle) {
                line(-8, -5, -4, -5); line(-4, -5, 4, 5); line(4, 5, 8, 5);
                line(-8, 5, -4, 5); line(-4, 5, 4, -5); line(4, -5, 8, -5);
                line(5, -8, 8, -5); line(5, -2, 8, -5); line(5, 2, 8, 5); line(5, 8, 8, 5);
            } else {
                line(-8, 0, 8, 0); line(4, -4, 8, 0); line(4, 4, 8, 0);
            }
            break;
        case Camera:
            box(-9, -4, 4, 6, 2.5f);
            line(4, -0.5f, 9, -4); line(9, -4, 9, 6); line(9, 6, 4, 2.5f);
            if (state.camera_off) line(-8, -8, 8, 9);
            break;
        case TextInput:
            // the text cursor
            line(0, -7, 0, 7);
            line(-4, -9, 0, -7); line(4, -9, 0, -7);
            line(-4, 9, 0, 7); line(4, 9, 0, 7);
            break;
        case Captions: // a note when only lyrics are on, a box with a note when both are
            if (state.captions || !state.lyrics) {
                box(-9, -7, 9, 7, 3);
                line(-5, 3.5f, 1, 3.5f); line(4, 3.5f, 5, 3.5f);
                if (!state.lyrics) { line(-5, 0, -1, 0); line(2, 0, 5, 0); }
                else { circle(-1.5f, 0, 1.8f, 1.5f); line(0.3f, 0, 0.3f, -5); line(0.3f, -5, 3.5f, -3.5f); }
            } else {
                circle(-3.5f, 5.5f, 3, 2.4f);
                line(-0.5f, 5.5f, -0.5f, -8); line(-0.5f, -8, 6, -5); line(6, -5, 6, -1);
            }
            break;
        case Pin: // a push pin
            line(-4, -8, 4, -8);
            line(-3, -8, -3, -2); line(3, -8, 3, -2);
            line(-3, -2, -6, 2); line(3, -2, 6, 2); line(-6, 2, 6, 2);
            line(0, 2, 0, 9);
            break;
        case Fullscreen: {
            const float far_ = state.fullscreen ? 3.5f : 7.0f, near_ = state.fullscreen ? 7.5f : 3.0f;
            for (float sx : { -1.0f, 1.0f }) {
                for (float sy : { -1.0f, 1.0f }) { // corners point out, or in while fullscreen
                    line(sx * far_, sy * far_, sx * near_, sy * far_);
                    line(sx * far_, sy * far_, sx * far_, sy * near_);
                }
            }
            break;
        }
        case Memory:
            circle(0, -5.5f, 7, 2.8f);
            line(-7, -5.5f, -7, 5.5f);
            line(7, -5.5f, 7, 5.5f);
            arc(7, 0, -7, 0, 7, 2.8f, false);
            arc(7, 5.5f, -7, 5.5f, 7, 2.8f, false);
            break;
        case Settings: {
            const float knob[3] = { 3.0f, -3.0f, 1.0f };
            for (int i = 0; i < 3; ++i) {
                const float ly = -6.0f + 6.0f * i;
                line(-8, ly, knob[i] - 3.2f, ly);
                line(knob[i] + 3.2f, ly, 8, ly);
                circle(knob[i], ly, 2.2f, 2.2f);
            }
            break;
        }
        case Exit:
            arc(3.5f, -5.5f, -3.5f, -5.5f, 7, 7, true);
            line(0, -8, 0, -1);
            break;
        default:
            break;
        }
    }

    // One line under the capsule, fading with the hover highlight.
    void DrawLabel(ID2D1RenderTarget* t, IDWriteFactory* dwrite, ID2D1SolidColorBrush* brush, float width, float top,
                   unsigned ink, unsigned back, const State& state, float e) {
        if (highlight_ <= 0.02f || hovered_ < 0 || !dwrite) return;
        static const wchar_t* names[ItemCount] = { L"Mute microphone (Shift+M)", L"Mute sound (M)", L"Play music", L"Shuffle and repeat: off", L"Disable camera (C)", L"Type or attach image (I)", L"Captions and lyrics: off",
            L"Always on top", L"Fullscreen (F)", L"Memory Explorer", L"Settings", L"Exit OS1E" };
        const wchar_t* text = hovered_ == Mic && state.mic_muted ? L"Unmute microphone (Shift+M)"
            : hovered_ == Sound && state.sound_muted ? L"Unmute sound (M)"
            : hovered_ == Camera && state.camera_off ? L"Enable camera (C)"
            : hovered_ == Pin && state.on_top ? L"Unpin from top"
            : hovered_ == Play && state.music_playing ? L"Pause music"
            : hovered_ == Modes && state.shuffle && state.repeat ? L"Shuffle and repeat: both on"
            : hovered_ == Modes && state.shuffle ? L"Shuffle on, repeat off"
            : hovered_ == Modes && state.repeat ? L"Repeat on, shuffle off"
            : hovered_ == Captions && state.captions && state.lyrics ? L"Captions and lyrics: both on"
            : hovered_ == Captions && state.captions ? L"Captions on (T), lyrics off (L)"
            : hovered_ == Captions && state.lyrics ? L"Lyrics on (L), captions off (T)" : names[hovered_];
        if (!format_) {
            if (FAILED(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                    DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"en-us", &format_))) return;
            format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (text != label_text_) {
            label_.Reset();
            if (FAILED(dwrite->CreateTextLayout(text, static_cast<UINT32>(wcslen(text)), format_.Get(), 220.0f, 20.0f,
                    &label_))) return;
            label_text_ = text;
        }
        DWRITE_TEXT_METRICS size{};
        label_->GetMetrics(&size);
        const float cx = Left(width) + highlight_x_ + kCell / 2.0f, half = size.width / 2.0f + 9.0f;
        const float x = (std::max)(half + 4.0f, (std::min)(cx, width - half - 4.0f));
        brush->SetColor(D2D1::ColorF(ink, 0.97f * highlight_ * e));
        t->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x - half, top, x + half, top + 20), 10, 10), brush);
        brush->SetColor(D2D1::ColorF(back, highlight_ * e));
        t->DrawTextLayout(D2D1::Point2F(x - 110.0f, top + 2.0f), label_.Get(), brush);
    }

    bool open_ = false, pinned_ = false, suppressed_ = false;
    float progress_ = 0.0f, away_ = 0.0f, highlight_ = 0.0f, highlight_x_ = 0.0f;
    int hovered_ = -1;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> stroke_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> format_;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> label_;
    const wchar_t* label_text_ = nullptr;
};

} // namespace os1e
