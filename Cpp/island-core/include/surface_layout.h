#pragma once
#include <algorithm>
#include <cmath>
#include <string_view>

namespace island::surface_layout {
constexpr int gap = 12;
constexpr int pitch = 88;
constexpr int extent(int cells) {
    return cells * pitch - gap;
}
constexpr float cardInset = 18.f;
constexpr float actionGap = 8.f;

// All lengths stay in logical units until the window host maps them to pixels.
struct Track {
    float start, length;
};

struct Axis {
    float length, before, after, spacing;

    Track span(unsigned count, unsigned index = 0, unsigned cells = 1) const {
        if (!count || index >= count || !cells) return {};
        const float origin = std::min(before, length);
        const float available = std::max(0.f, length - origin - after);
        const float gutter = count > 1 ? std::min(spacing, available / static_cast<float>(count - 1)) : 0.f;
        const float step = (available + gutter) / static_cast<float>(count);
        const float start = std::min(available, static_cast<float>(index) * step);
        const float end = index + std::min(cells, count - index) == count
                              ? available
                              : static_cast<float>(index + cells) * step - gutter;
        return {origin + start, std::max(0.f, end - start)};
    }
};

inline Track action(float width, unsigned count, unsigned index) {
    return Axis{width, cardInset, cardInset, actionGap}.span(count, index);
}

inline float fit(float w, float h, float designW, float designH) {
    return std::clamp(std::min(w / designW, h / designH), 0.f, 1.f);
}
template <class Draw>
void clockDigits(std::wstring_view value, std::wstring_view previous, float mix, float left, float advance,
                 float height, Draw draw) {
    const float t = mix * mix * (3.f - 2.f * mix);
    for (size_t i = 0; i < value.size(); ++i) {
        const float x = left + static_cast<float>(i) * advance;
        const bool rolling = mix < 1 && previous.size() == value.size() && previous[i] != value[i];
        if (rolling) draw(previous.substr(i, 1), x, t * height, 1.f - t);
        draw(value.substr(i, 1), x, rolling ? (t - 1.f) * height : 0.f, rolling ? t : 1.f);
    }
}
} // namespace island::surface_layout
