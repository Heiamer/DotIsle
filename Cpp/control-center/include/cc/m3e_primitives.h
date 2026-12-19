#pragma once

#include "cc/layout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace dotisle::cc {

inline constexpr float kM3EPi = 3.14159265358979323846f;

// Per-corner radii for asymmetric M3E shapes (segmented list tiles, connected button groups, split buttons).
struct CornerRadii {
    float tl = 0.0f;
    float tr = 0.0f;
    float br = 0.0f;
    float bl = 0.0f;

    [[nodiscard]] static constexpr CornerRadii uniform(float r) noexcept { return CornerRadii{r, r, r, r}; }

    [[nodiscard]] constexpr CornerRadii clamped(float w, float h) const noexcept {
        const float maxR = std::max(0.0f, std::min(w, h) * 0.5f);
        return CornerRadii{
            std::clamp(tl, 0.0f, maxR),
            std::clamp(tr, 0.0f, maxR),
            std::clamp(br, 0.0f, maxR),
            std::clamp(bl, 0.0f, maxR),
        };
    }

    [[nodiscard]] constexpr bool isUniform() const noexcept { return tl == tr && tr == br && br == bl; }
};

// Computes vertical segmented list tile corner radii (outer 16px, inner adjacent 6px).
[[nodiscard]] constexpr CornerRadii segmentedTileCorners(SegmentPosition pos, float outerR = 16.0f,
                                                         float innerR = 6.0f) noexcept {
    switch (pos) {
    case SegmentPosition::First:
        return CornerRadii{outerR, outerR, innerR, innerR};
    case SegmentPosition::Middle:
        return CornerRadii{innerR, innerR, innerR, innerR};
    case SegmentPosition::Last:
        return CornerRadii{innerR, innerR, outerR, outerR};
    case SegmentPosition::Standalone:
    default:
        return CornerRadii{outerR, outerR, outerR, outerR};
    }
}

// Computes horizontal connected button group corner radii (outer full-pill, inner adjacent 6px).
[[nodiscard]] constexpr CornerRadii connectedSegmentCorners(std::size_t index, std::size_t count, float outerR,
                                                            float innerR = 6.0f) noexcept {
    if (count <= 1) {
        return CornerRadii{outerR, outerR, outerR, outerR};
    }
    if (index == 0) {
        return CornerRadii{outerR, innerR, innerR, outerR};
    }
    if (index + 1 >= count) {
        return CornerRadii{innerR, outerR, outerR, innerR};
    }
    return CornerRadii{innerR, innerR, innerR, innerR};
}

// Checkmark Switch (M3E 52x32 pill toggle with white circular thumb and checkmark when ON).
struct CheckmarkSwitchGeometry {
    Rect track{};
    float trackRadius = 16.0f;
    float thumbCenterX = 0.0f;
    float thumbCenterY = 0.0f;
    float thumbRadius = 8.0f;
    Rect checkmarkRect{};
    bool drawCheckmark = false;
};

[[nodiscard]] inline CheckmarkSwitchGeometry computeCheckmarkSwitchGeometry(const Rect& rowRect, bool checked,
                                                                            bool hovered = false,
                                                                            float rightMargin = 14.0f) noexcept {
    CheckmarkSwitchGeometry g{};
    const float swH = std::clamp(rowRect.h - 14.0f, 24.0f, 32.0f);
    const float swW = std::round(swH * (52.0f / 32.0f));
    g.track = Rect{rowRect.right() - rightMargin - swW, rowRect.y + (rowRect.h - swH) * 0.5f, swW, swH};
    g.trackRadius = swH * 0.5f;
    g.thumbCenterY = g.track.y + swH * 0.5f;
    if (checked) {
        g.thumbRadius = swH * (12.0f / 32.0f);
        g.thumbCenterX = g.track.right() - swH * 0.5f;
        const float iconSize = g.thumbRadius * 1.25f;
        g.checkmarkRect = Rect{g.thumbCenterX - iconSize * 0.5f, g.thumbCenterY - iconSize * 0.5f, iconSize, iconSize};
        g.drawCheckmark = true;
    } else {
        g.thumbRadius = swH * (hovered ? (9.5f / 32.0f) : (8.0f / 32.0f));
        g.thumbCenterX = g.track.x + swH * 0.5f;
        g.drawCheckmark = false;
    }
    return g;
}

// M3E Expressive Slider: 16px thick rounded track, vertical narrow pill handle with 2px gap,
// right-end stop indicator dot, and top-right capsule value badge.
struct ExpressiveSliderGeometry {
    Rect headerRow{};
    Rect valueBadge{};
    Rect trackRect{};
    Rect activeFillRect{};
    Rect inactiveTrackRect{};
    Rect handleRect{};
    float stopIndicatorX = 0.0f;
    float stopIndicatorY = 0.0f;
    float stopIndicatorRadius = 2.0f;
    bool hasActiveFill = false;
    bool hasInactiveTrack = false;
    bool showStopIndicator = false;
    float norm = 0.0f;
};

[[nodiscard]] inline ExpressiveSliderGeometry computeExpressiveSliderGeometry(const Rect& itemRect, float value,
                                                                              float minValue, float maxValue,
                                                                              float valueBadgeWidth = 58.0f) noexcept {
    ExpressiveSliderGeometry g{};
    const float span = std::max(1.0f, maxValue - minValue);
    g.norm = std::clamp((value - minValue) / span, 0.0f, 1.0f);

    const float headerH = std::max(18.0f, itemRect.h * 0.40f);
    g.headerRow = Rect{itemRect.x, itemRect.y, itemRect.w, headerH};
    const float badgeH = std::clamp(headerH, 18.0f, 22.0f);
    const float badgeW = std::min(valueBadgeWidth, std::max(40.0f, itemRect.w * 0.34f));
    g.valueBadge = Rect{itemRect.right() - badgeW, itemRect.y + (headerH - badgeH) * 0.5f, badgeW, badgeH};

    const float trackH = 16.0f;
    const float lowerAreaTop = itemRect.y + headerH + 2.0f;
    const float lowerAreaH = std::max(trackH, itemRect.bottom() - lowerAreaTop);
    const float trackY = lowerAreaTop + (lowerAreaH - trackH) * 0.5f;
    g.trackRect = Rect{itemRect.x, trackY, itemRect.w, trackH};

    const float handleW = 4.0f;
    const float handleH = std::min(24.0f, lowerAreaH);
    const float handleGap = 3.0f;
    const float usableW = std::max(1.0f, itemRect.w - handleW);
    const float handleX = itemRect.x + usableW * g.norm;
    g.handleRect = Rect{handleX, trackY + (trackH - handleH) * 0.5f, handleW, handleH};

    const float activeEnd = handleX - handleGap;
    if (activeEnd > itemRect.x + 2.0f) {
        g.hasActiveFill = true;
        g.activeFillRect = Rect{itemRect.x, trackY, activeEnd - itemRect.x, trackH};
    }

    const float inactiveStart = handleX + handleW + handleGap;
    if (inactiveStart < itemRect.right() - 2.0f) {
        g.hasInactiveTrack = true;
        g.inactiveTrackRect = Rect{inactiveStart, trackY, itemRect.right() - inactiveStart, trackH};
    }

    g.stopIndicatorRadius = 2.0f;
    g.stopIndicatorX = itemRect.right() - 6.0f;
    g.stopIndicatorY = trackY + trackH * 0.5f;
    g.showStopIndicator = g.hasInactiveTrack && (g.inactiveTrackRect.w >= 12.0f);
    return g;
}

// Connected Button Group geometry & hit testing (outer full-pill, inner 6px corners, 3px gap).
struct ConnectedSegmentMetrics {
    Rect rect{};
    CornerRadii corners{};
};

[[nodiscard]] inline ConnectedSegmentMetrics computeConnectedSegmentMetrics(const Rect& groupRect, std::size_t index,
                                                                            std::size_t count, float gap = 3.0f,
                                                                            float innerCorner = 6.0f) noexcept {
    const std::size_t n = std::max<std::size_t>(1, count);
    const std::size_t idx = std::min(index, n - 1);
    const float totalGap = gap * static_cast<float>(n - 1);
    const float segW = std::max(4.0f, (groupRect.w - totalGap) / static_cast<float>(n));
    const float x = groupRect.x + static_cast<float>(idx) * (segW + gap);
    const float outerR = groupRect.h * 0.5f;
    return ConnectedSegmentMetrics{
        .rect = Rect{x, groupRect.y, segW, groupRect.h},
        .corners = connectedSegmentCorners(idx, n, outerR, innerCorner),
    };
}

[[nodiscard]] inline int connectedSegmentIndexAtX(const Rect& groupRect, std::size_t count, float x) noexcept {
    if (count == 0 || groupRect.w <= 1.0f) return 0;
    const float rel = std::clamp((x - groupRect.x) / groupRect.w, 0.0f, 0.9999f);
    return std::clamp(static_cast<int>(rel * static_cast<float>(count)), 0, static_cast<int>(count) - 1);
}

// Split Button geometry & hit testing: primary action pill + 3px gap + secondary trigger pill.
enum class SplitButtonPart {
    None,
    Primary,
    Secondary,
};

struct SplitButtonGeometry {
    Rect primaryRect{};
    CornerRadii primaryCorners{};
    Rect secondaryRect{};
    CornerRadii secondaryCorners{};
    float gap = 3.0f;
};

[[nodiscard]] inline SplitButtonGeometry computeSplitButtonGeometry(const Rect& bounds, float gap = 3.0f,
                                                                    float innerCorner = 6.0f) noexcept {
    SplitButtonGeometry g{};
    g.gap = gap;
    const float outerR = bounds.h * 0.5f;
    const float secW = std::clamp(bounds.h * 1.05f, 32.0f, std::max(32.0f, bounds.w * 0.36f));
    const float priW = std::max(24.0f, bounds.w - secW - gap);
    g.primaryRect = Rect{bounds.x, bounds.y, priW, bounds.h};
    g.primaryCorners = CornerRadii{outerR, innerCorner, innerCorner, outerR};
    g.secondaryRect =
        Rect{bounds.x + priW + gap, bounds.y, std::max(16.0f, bounds.right() - (bounds.x + priW + gap)), bounds.h};
    g.secondaryCorners = CornerRadii{innerCorner, outerR, outerR, innerCorner};
    return g;
}

[[nodiscard]] inline SplitButtonPart hitTestSplitButton(const Rect& bounds, float x, float y,
                                                        float gap = 3.0f) noexcept {
    if (!bounds.contains(x, y)) return SplitButtonPart::None;
    const SplitButtonGeometry g = computeSplitButtonGeometry(bounds, gap);
    if (x >= g.secondaryRect.x) return SplitButtonPart::Secondary;
    return SplitButtonPart::Primary;
}

// Expressive Circular Progress Ring (12px thick round-cap arc starting at 12 o'clock).
struct CircularProgressRingGeometry {
    float cx = 0.0f;
    float cy = 0.0f;
    float radius = 0.0f;
    float strokeWidth = 12.0f;
    float progress = 0.0f;
    float startX = 0.0f;
    float startY = 0.0f;
    float endX = 0.0f;
    float endY = 0.0f;
    bool largeArc = false;
    bool isFullCircle = false;
    bool hasProgressArc = false;
};

[[nodiscard]] inline CircularProgressRingGeometry
computeCircularProgressRingGeometry(const Rect& bounds, float progress, float strokeWidth = 12.0f) noexcept {
    CircularProgressRingGeometry g{};
    g.cx = bounds.x + bounds.w * 0.5f;
    g.cy = bounds.y + bounds.h * 0.5f;
    const float minSide = std::min(bounds.w, bounds.h);
    g.strokeWidth = std::clamp(strokeWidth, 2.0f, std::max(2.0f, minSide * 0.35f));
    g.radius = std::max(4.0f, (minSide - g.strokeWidth) * 0.5f);
    g.progress = std::clamp(progress, 0.0f, 1.0f);

    const float startAngle = -kM3EPi * 0.5f;
    g.startX = g.cx + g.radius * std::cos(startAngle);
    g.startY = g.cy + g.radius * std::sin(startAngle);

    if (g.progress >= 0.999f) {
        g.isFullCircle = true;
        g.hasProgressArc = true;
        g.largeArc = true;
        g.endX = g.startX;
        g.endY = g.startY;
    } else if (g.progress > 0.001f) {
        const float sweep = g.progress * 2.0f * kM3EPi;
        const float endAngle = startAngle + sweep;
        g.hasProgressArc = true;
        g.largeArc = (g.progress > 0.5f);
        g.endX = g.cx + g.radius * std::cos(endAngle);
        g.endY = g.cy + g.radius * std::sin(endAngle);
    }
    return g;
}

} // namespace dotisle::cc
