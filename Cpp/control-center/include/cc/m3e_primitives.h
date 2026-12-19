#pragma once

#include "cc/layout.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace dotisle::cc {

inline constexpr float kM3EPi = 3.14159265358979323846f;
inline constexpr bool kEnableMaterialRipple = false;
inline constexpr float kCouiSwitchWidth = 44.0f;
inline constexpr float kCouiSwitchHeight = 24.0f;
inline constexpr float kCouiSwitchThumbDiameter = 18.0f;
inline constexpr float kCouiSeekBarTrackHeight = 18.0f;
inline constexpr float kCouiSeekBarThumbDiameter = 13.6f;
inline constexpr float kCouiDividerInset = 16.0f;

// Clean COUI 17 press-state surface overlay opacity (strictly zero Material 3 ripple animation).
[[nodiscard]] constexpr float computeCouiPressOverlayAlpha(ThemeMode mode, bool pressed,
                                                           bool highContrast = false) noexcept {
    if (!pressed) return 0.0f;
    if (highContrast) {
        return (mode == ThemeMode::Light) ? 0.12f : 0.16f;
    }
    return (mode == ThemeMode::Light) ? 0.06f : 0.08f;
}

// 1px horizontal divider inside multi-row COUI 17 grouping cards, inset 16px on both sides.
// Never drawn above the first row or below the last / standalone row.
struct CouiRowDividerGeometry {
    bool visible = false;
    float x1 = 0.0f;
    float x2 = 0.0f;
    float y = 0.0f;
    float thickness = 1.0f;
};

[[nodiscard]] inline CouiRowDividerGeometry computeCouiRowDivider(const Rect& rowRect, SegmentPosition pos,
                                                                  float inset = kCouiDividerInset) noexcept {
    CouiRowDividerGeometry d{};
    d.thickness = 1.0f;
    if (pos == SegmentPosition::First || pos == SegmentPosition::Middle) {
        const float clampedInset = std::max(0.0f, std::min(inset, rowRect.w * 0.45f));
        d.visible = (rowRect.w > clampedInset * 2.0f + 1.0f);
        d.x1 = rowRect.x + clampedInset;
        d.x2 = rowRect.right() - clampedInset;
        d.y = rowRect.bottom() - 0.5f;
    }
    return d;
}

// Per-corner radii for asymmetric shapes (connected button groups, split buttons).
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

// Native ColorOS 17 CouiSwitch: 44x24px capsule track + 18px pure white circular thumb (stretches up to 1.3x mid-travel).
struct CouiSwitchGeometry {
    Rect track{};
    float trackRadius = 12.0f;
    float thumbCenterX = 0.0f;
    float thumbCenterY = 0.0f;
    float thumbRadius = 9.0f;
    float thumbWidthScale = 1.0f;
    Rect thumbRect{};
    float progress = 0.0f;
    Rect checkmarkRect{};
    bool drawCheckmark = false;
};

using CheckmarkSwitchGeometry = CouiSwitchGeometry;

[[nodiscard]] inline CouiSwitchGeometry computeCouiSwitchGeometry(const Rect& rowRect, bool checked,
                                                                  bool hovered = false, float rightMargin = 16.0f,
                                                                  float animatedProgress = -1.0f,
                                                                  float thumbWidthScale = 1.0f) noexcept {
    (void)hovered;
    CouiSwitchGeometry g{};
    constexpr float swW = kCouiSwitchWidth;
    constexpr float swH = kCouiSwitchHeight;
    g.track = Rect{rowRect.right() - rightMargin - swW, rowRect.y + (rowRect.h - swH) * 0.5f, swW, swH};
    g.trackRadius = swH * 0.5f;
    g.thumbRadius = kCouiSwitchThumbDiameter * 0.5f; // 9.0px radius = 18.0px diameter
    g.thumbCenterY = g.track.y + swH * 0.5f;
    g.progress = (animatedProgress >= 0.0f) ? std::clamp(animatedProgress, 0.0f, 1.0f) : (checked ? 1.0f : 0.0f);
    g.thumbWidthScale = std::clamp(thumbWidthScale, 1.0f, 1.35f);
    const float thumbW = kCouiSwitchThumbDiameter * g.thumbWidthScale;
    const float pad = (swH - kCouiSwitchThumbDiameter) * 0.5f; // 3.0px
    const float minCenterX = g.track.x + pad + thumbW * 0.5f;
    const float maxCenterX = g.track.right() - pad - thumbW * 0.5f;
    g.thumbCenterX = minCenterX + (maxCenterX - minCenterX) * g.progress;
    g.thumbRect =
        Rect{g.thumbCenterX - thumbW * 0.5f, g.thumbCenterY - g.thumbRadius, thumbW, kCouiSwitchThumbDiameter};
    g.drawCheckmark = false;
    return g;
}

[[nodiscard]] inline CheckmarkSwitchGeometry computeCheckmarkSwitchGeometry(const Rect& rowRect, bool checked,
                                                                            bool hovered = false,
                                                                            float rightMargin = 16.0f) noexcept {
    return computeCouiSwitchGeometry(rowRect, checked, hovered, rightMargin, -1.0f);
}

// Native ColorOS 17 COUISeekBar: 18px thick capsule track + continuous active fill + embedded 13.6px pure white thumb.
struct CouiSeekBarGeometry {
    Rect headerRow{};
    Rect valueBadge{};
    Rect trackRect{};
    float trackRadius = 9.0f;
    Rect activeFillRect{};
    Rect inactiveTrackRect{};
    Rect handleRect{};
    float thumbCenterX = 0.0f;
    float thumbCenterY = 0.0f;
    float thumbRadius = 6.8f;
    float stopIndicatorX = 0.0f;
    float stopIndicatorY = 0.0f;
    float stopIndicatorRadius = 0.0f;
    bool hasActiveFill = true;
    bool hasInactiveTrack = true;
    bool showStopIndicator = false;
    bool hasSplitGap = false;
    float norm = 0.0f;
};

using ExpressiveSliderGeometry = CouiSeekBarGeometry;

[[nodiscard]] inline CouiSeekBarGeometry computeCouiSeekBarGeometry(const Rect& itemRect, float value, float minValue,
                                                                    float maxValue,
                                                                    float valueTextWidth = 64.0f) noexcept {
    CouiSeekBarGeometry g{};
    const float span = std::max(1.0f, maxValue - minValue);
    g.norm = std::clamp((value - minValue) / span, 0.0f, 1.0f);

    const float headerH = std::max(18.0f, itemRect.h * 0.40f);
    g.headerRow = Rect{itemRect.x, itemRect.y, itemRect.w, headerH};
    const float badgeH = std::clamp(headerH, 18.0f, 22.0f);
    const float badgeW = std::min(valueTextWidth, std::max(44.0f, itemRect.w * 0.34f));
    g.valueBadge = Rect{itemRect.right() - badgeW, itemRect.y + (headerH - badgeH) * 0.5f, badgeW, badgeH};

    constexpr float trackH = kCouiSeekBarTrackHeight;
    g.trackRadius = trackH * 0.5f;
    const float lowerAreaTop = itemRect.y + headerH + 2.0f;
    const float lowerAreaH = std::max(trackH, itemRect.bottom() - lowerAreaTop);
    const float trackY = lowerAreaTop + (lowerAreaH - trackH) * 0.5f;
    g.trackRect = Rect{itemRect.x, trackY, itemRect.w, trackH};

    g.thumbRadius = kCouiSeekBarThumbDiameter * 0.5f; // 6.8px radius = 13.6px diameter
    const float travel = std::max(0.0f, itemRect.w - trackH);
    g.thumbCenterX = itemRect.x + g.trackRadius + travel * g.norm;
    g.thumbCenterY = trackY + g.trackRadius;
    g.handleRect = Rect{g.thumbCenterX - g.thumbRadius, g.thumbCenterY - g.thumbRadius, kCouiSeekBarThumbDiameter,
                        kCouiSeekBarThumbDiameter};

    // Continuous capsule fill enclosing the embedded thumb (zero split gap, zero stop indicator dot)
    const float fillW = std::clamp(trackH + travel * g.norm, trackH, itemRect.w);
    g.hasActiveFill = true;
    g.activeFillRect = Rect{itemRect.x, trackY, fillW, trackH};
    g.hasInactiveTrack = (fillW < itemRect.w - 0.5f);
    g.inactiveTrackRect = g.trackRect;
    g.showStopIndicator = false;
    g.hasSplitGap = false;
    return g;
}

[[nodiscard]] inline ExpressiveSliderGeometry computeExpressiveSliderGeometry(const Rect& itemRect, float value,
                                                                              float minValue, float maxValue,
                                                                              float valueBadgeWidth = 64.0f) noexcept {
    return computeCouiSeekBarGeometry(itemRect, value, minValue, maxValue, valueBadgeWidth);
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
