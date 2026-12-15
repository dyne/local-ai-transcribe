#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace transcribe::desktop {
struct MarkRect { float left, top, right, bottom, radius; };
inline constexpr MarkRect mark_background{0, 0, 54, 54, 13};
inline constexpr std::array<std::uint8_t, 3> mark_dark{18, 50, 59};
inline constexpr std::array<std::uint8_t, 3> mark_mint{87, 235, 196};
inline constexpr std::array<float, 5> mark_heights{10, 23, 34, 19, 8};

inline constexpr MarkRect mark_bar(std::size_t index) {
    const float x = 12 + static_cast<float>(index) * 7;
    const float half = mark_heights[index] * .5f;
    return {x, 27 - half, x + 3, 27 + half, 1.5f};
}

inline bool inside_mark(MarkRect rect, float x, float y) {
    const float dx = x - std::clamp(x, rect.left + rect.radius, rect.right - rect.radius);
    const float dy = y - std::clamp(y, rect.top + rect.radius, rect.bottom - rect.radius);
    return dx * dx + dy * dy <= rect.radius * rect.radius;
}

inline std::array<std::uint8_t, 4> mark_pixel(int x, int y, int size) {
    unsigned foreground = 0, background = 0;
    for (int sy = 0; sy < 4; ++sy) for (int sx = 0; sx < 4; ++sx) {
        const float px = (x + (sx + .5f) * .25f) * mark_background.right / size;
        const float py = (y + (sy + .5f) * .25f) * mark_background.bottom / size;
        if (!inside_mark(mark_background, px, py)) continue;
        ++background;
        for (std::size_t i = 0; i < mark_heights.size(); ++i)
            if (inside_mark(mark_bar(i), px, py)) { ++foreground; break; }
    }
    std::array<std::uint8_t, 4> pixel{};
    if (background) {
        for (std::size_t c = 0; c < 3; ++c)
            pixel[c] = static_cast<std::uint8_t>((mark_dark[c] * (background - foreground) +
                                                mark_mint[c] * foreground) / background);
        pixel[3] = static_cast<std::uint8_t>(255 * background / 16);
    }
    return pixel;
}
}
