#pragma once

// The silent launch effect: a dot, a line or a square that unfolds into the output wave.

#include <algorithm>
#include <cmath>

namespace os1e {

enum class Morph { Dot, Line, Square, Count };
constexpr float kMorphSeconds = 2.2f;

// A different one than last time. `random` is any number; `last` may be out of range.
inline int PickMorph(int last, unsigned random) {
    constexpr int count = static_cast<int>(Morph::Count);
    if (last < 0 || last >= count) return static_cast<int>(random % count);
    return (last + 1 + static_cast<int>(random % (count - 1))) % count;
}

struct MorphPoint {
    float x, y;
};

// Point at wave parameter t (0..2 pi), relative to the wave's centre. `wave` is where it belongs
// once settled, `half` the wave's half width, `age` the seconds since launch.
inline MorphPoint MorphAt(Morph kind, float t, float age, MorphPoint wave, float half) {
    // The first third shows the starting shape, the rest unfolds it.
    const float u = (std::max)(0.0f, (std::min)(1.0f, (age / kMorphSeconds - 0.3f) / 0.7f));
    const float eased = u * u * (3.0f - 2.0f * u);
    MorphPoint from{ std::sin(t) * half, 0.0f }; // Line
    if (kind == Morph::Dot) {
        const float tremble = 1.0f + 0.35f * std::sin(age * 43.0f + t * 5.0f);
        from = { std::sin(t) * 4.0f * tremble + std::sin(age * 57.0f) * 1.2f,
                 -std::cos(t) * 4.0f * tremble + std::cos(age * 49.0f) * 1.2f };
    } else if (kind == Morph::Square) {
        const float side = half * 0.32f, sx = std::sin(t), sy = -std::cos(t);
        const float reach = (std::max)(std::fabs(sx), std::fabs(sy));
        from = { sx / reach * side, sy / reach * side };
    } else {
        // The line wakes with a growing ripple before it becomes the wave.
        const float wake = (std::min)(1.0f, age / (kMorphSeconds * 0.5f));
        from.y = 3.0f * wake * std::sin(t * 9.0f + age * 14.0f);
    }
    return { from.x + (wave.x - from.x) * eased, from.y + (wave.y - from.y) * eased };
}

} // namespace os1e
