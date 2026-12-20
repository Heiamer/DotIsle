#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace island::classic_widget {

struct RectF {
    float left = 0.0f;
    float top = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float cornerRadius = 8.0f;

    constexpr float right() const noexcept { return left + width; }
    constexpr float bottom() const noexcept { return top + height; }
    constexpr float centerX() const noexcept { return left + width * 0.5f; }
    constexpr float centerY() const noexcept { return top + height * 0.5f; }
    constexpr bool valid() const noexcept { return width > 0.0f && height > 0.0f; }

    constexpr bool contains(float px, float py) const noexcept {
        return valid() && px >= left && px < right() && py >= top && py < bottom();
    }

    constexpr bool insideBounds(float w, float h) const noexcept {
        return valid() && left >= 0.0f && top >= 0.0f && right() <= w + 0.01f && bottom() <= h + 0.01f;
    }

    constexpr bool overlaps(const RectF& other) const noexcept {
        if (!valid() || !other.valid()) return false;
        return left < other.right() && right() > other.left && top < other.bottom() && bottom() > other.top;
    }
};

// Shared Surdeddd/agent-widgets & macOS WidgetKit structural metrics for classic (solidLight / solidDark) widgets.
struct ClassicWidgetMetrics {
    static constexpr float kOuterRadius = 24.0f;
    static constexpr float kPadSmall = 14.0f;
    static constexpr float kPadMedium = 16.0f;
    static constexpr float kPadLarge = 18.0f;
    static constexpr float kMinInnerRadius = 4.0f;
    static constexpr float kMinFontPt = 11.0f;

    // Single-line status / action pill contract (prevents 2-line wrapping on 2x2 Small cards).
    static constexpr float kPillHeightSmall = 22.0f;
    static constexpr float kPillHeightRegular = 26.0f;
    static constexpr float kPillPadX = 8.0f;
    static constexpr float kPillMinFontPt = 11.0f;
    static constexpr float kPillMaxFontPt = 12.0f;

    // UNDERFILLED maximum contiguous empty rectangle ratio ceilings per size family.
    static constexpr float kMaxVoidSmall = 0.40f;
    static constexpr float kMaxVoidMedium = 0.30f;
    static constexpr float kMaxVoidLarge = 0.25f;

    static constexpr float cardPadding(float w, float h) noexcept {
        if (h >= 260.0f) return kPadLarge;
        if (w >= 260.0f) return kPadMedium;
        return kPadSmall;
    }

    static constexpr float innerRadius(float outerRadius, float inset) noexcept {
        return std::max(kMinInnerRadius, outerRadius - inset);
    }

    static constexpr float clampFontPt(float requested) noexcept { return std::max(kMinFontPt, requested); }

    // Estimates whether a concise label fits strictly on a single line inside a pill without wrapping or ellipsis.
    // CJK characters are ~1.0 * fontPt wide; ASCII characters are ~0.58 * fontPt wide.
    static constexpr bool singleLinePillFits(std::size_t cjkChars, std::size_t asciiChars, float fontPt, float pillW,
                                             float padX = kPillPadX) noexcept {
        if (pillW <= padX * 2.0f || fontPt < kMinFontPt) return false;
        const float estimatedTextW =
            static_cast<float>(cjkChars) * fontPt * 1.02f + static_cast<float>(asciiChars) * fontPt * 0.58f;
        return estimatedTextW <= (pillW - padX * 2.0f);
    }
};

// -----------------------------------------------------------------------------
// Pixel-aligned classic hit-test rectangles shared by paintWidgetContent,
// WidgetWindow::actionAt, and dropzoneHitTest.
// -----------------------------------------------------------------------------

// Focus / Pomodoro primary toggle pill and optional secondary reset pill.
inline constexpr RectF focusToggleRect(float w, float h, bool hasTimer) noexcept {
    const bool isSmall = (w < 260.0f && h < 260.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    if (isSmall) {
        const float pillH = 26.0f;
        const float top = h - pad - pillH;
        const float availW = w - pad * 2.0f;
        if (hasTimer) {
            const float resetW = 30.0f;
            const float gap = 6.0f;
            return {pad, top, std::max(60.0f, availW - resetW - gap), pillH, pillH * 0.5f};
        }
        return {pad, top, availW, pillH, pillH * 0.5f};
    }
    const float rx = 162.0f;
    const float pillH = 28.0f;
    const float top = h - pad - pillH;
    const float availW = w - pad - rx;
    if (hasTimer) {
        const float resetW = 54.0f;
        const float gap = 8.0f;
        return {rx, top, std::max(72.0f, availW - resetW - gap), pillH, pillH * 0.5f};
    }
    return {rx, top, std::min(120.0f, availW), pillH, pillH * 0.5f};
}

inline constexpr RectF focusResetRect(float w, float h, bool hasTimer) noexcept {
    if (!hasTimer) return {};
    const bool isSmall = (w < 260.0f && h < 260.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    const RectF toggle = focusToggleRect(w, h, true);
    if (isSmall) {
        const float gap = 6.0f;
        const float left = toggle.right() + gap;
        return {left, toggle.top, std::max(0.0f, (w - pad) - left), toggle.height, toggle.height * 0.5f};
    }
    const float gap = 8.0f;
    const float left = toggle.right() + gap;
    return {left, toggle.top, std::max(0.0f, (w - pad) - left), toggle.height, toggle.height * 0.5f};
}

// Music transport buttons: index 0 = prev (18), 1 = play/pause (19), 2 = next (20).
inline constexpr RectF musicControlRect(float w, float h, int index) noexcept {
    const bool isSmall = (w < 260.0f && h < 260.0f);
    const bool isTall = (h >= 260.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    if (isSmall) {
        if (index != 1) return {};
        const float d = 34.0f;
        return {w - pad - d, pad, d, d, d * 0.5f};
    }
    if (isTall) {
        const float cx = w * 0.5f + static_cast<float>(index - 1) * 68.0f;
        const float d = (index == 1) ? 46.0f : 40.0f;
        const float cy = 282.0f;
        return {cx - d * 0.5f, cy - d * 0.5f, d, d, d * 0.5f};
    }
    // 4x2 Medium: art on left (pad..pad+128), controls on right column
    const float rx = pad + 128.0f + 16.0f;
    const float rw = w - rx - pad;
    const float midX = rx + rw * 0.5f;
    const float midY = 92.0f;
    const float cx = midX + static_cast<float>(index - 1) * 48.0f;
    const float d = (index == 1) ? 38.0f : 32.0f;
    return {cx - d * 0.5f, midY - d * 0.5f, d, d, d * 0.5f};
}

// White noise toggle button (action 10).
inline constexpr RectF whiteNoiseToggleRect(float w, float h) noexcept {
    const bool isSmall = (w < 260.0f && h < 260.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    if (isSmall) {
        const float btnH = 26.0f;
        return {pad, h - pad - btnH, w - pad * 2.0f, btnH, btnH * 0.5f};
    }
    const float d = 48.0f;
    return {w - pad - d, h - pad - d - 6.0f, d, d, d * 0.5f};
}

// WaterGoal / Hydration "+1" / "+250 ml" action pill (action 3).
inline constexpr RectF waterActionRect(float w, float h) noexcept {
    const bool isSmall = (w < 260.0f && h < 260.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    if (isSmall) {
        const float btnH = 24.0f;
        return {pad, h - pad - btnH, w - pad * 2.0f, btnH, btnH * 0.5f};
    }
    const float btnH = 26.0f;
    return {pad, h - pad - btnH, 86.0f, btnH, btnH * 0.5f};
}

// WaterGoal 4x2 puts ring on left and action pill on right column bottom.
inline constexpr RectF waterGoalActionRect(float w, float h) noexcept {
    const bool isSmall = (w < 260.0f && h < 260.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    if (isSmall) {
        const float btnH = 24.0f;
        return {pad, h - pad - btnH, w - pad * 2.0f, btnH, btnH * 0.5f};
    }
    const float btnH = 24.0f;
    const float btnW = 68.0f;
    return {w - pad - btnW, pad, btnW, btnH, btnH * 0.5f};
}

// Habit tracker "+1" check-in pill (action 4).
inline constexpr RectF habitCheckInRect(float w, float h) noexcept {
    const bool isSmall = (w < 260.0f && h < 260.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    if (isSmall) {
        const float btnH = 24.0f;
        return {pad, h - pad - btnH, w - pad * 2.0f, btnH, btnH * 0.5f};
    }
    const float btnH = 24.0f;
    const float btnW = 74.0f;
    return {w - pad - btnW, pad, btnW, btnH, btnH * 0.5f};
}

// Launcher one-click launch pill (action 24).
inline constexpr RectF launcherActionRect(float w, float h) noexcept {
    const bool isSmall = (w < 260.0f && h < 260.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    if (isSmall) {
        const float btnH = 26.0f;
        return {pad, h - pad - btnH, w - pad * 2.0f, btnH, btnH * 0.5f};
    }
    const float btnH = 26.0f;
    return {pad, h - pad - btnH, 100.0f, btnH, btnH * 0.5f};
}

// QuickDock / Shortcuts 2x2 interactive tiles (index 0..3).
inline constexpr RectF quickTileRect(float w, float h, int index) noexcept {
    if (index < 0 || index > 3) return {};
    const bool isSmall = (w < 260.0f && h < 260.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    const float topY = isSmall ? pad : 42.0f;
    const float gap = isSmall ? 8.0f : 10.0f;
    const float tileW = (w - pad * 2.0f - gap) * 0.5f;
    const float tileH = (h - topY - pad - gap) * 0.5f;
    const float tx = pad + static_cast<float>(index % 2) * (tileW + gap);
    const float ty = topY + static_cast<float>(index / 2) * (tileH + gap);
    const float r = ClassicWidgetMetrics::innerRadius(ClassicWidgetMetrics::kOuterRadius, pad);
    return {tx, ty, tileW, tileH, r};
}

// Dropzone hit areas (mode pill = -3, drag-all stage area = -2, staged file row = 0..maxRows-1).
inline constexpr RectF dropzoneModePillRect(float w, float h) noexcept {
    const bool isSmall = (w < 240.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    if (isSmall) {
        const float pillW = 74.0f;
        const float pillH = 24.0f;
        return {(w - pillW) * 0.5f, h - pad - pillH - 6.0f, pillW, pillH, pillH * 0.5f};
    }
    const float pillH = 24.0f;
    return {162.0f, h - pad - pillH, 68.0f, pillH, pillH * 0.5f};
}

inline constexpr RectF dropzoneStageAreaRect(float w, float h) noexcept {
    const bool isSmall = (w < 240.0f);
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    const float r = ClassicWidgetMetrics::innerRadius(ClassicWidgetMetrics::kOuterRadius, pad);
    if (isSmall) {
        return {pad + 4.0f, pad + 4.0f, w - (pad + 4.0f) * 2.0f, h - pad * 2.0f - 36.0f, r};
    }
    return {pad, pad, 132.0f, h - pad * 2.0f, r};
}

inline constexpr RectF dropzoneRowRect(float w, float h, std::size_t idx) noexcept {
    const bool isSmall = (w < 240.0f);
    if (isSmall) return {};
    const float pad = ClassicWidgetMetrics::cardPadding(w, h);
    const float ry = 44.0f + static_cast<float>(idx) * 28.0f;
    return {162.0f, ry, w - pad - 162.0f, 24.0f, 8.0f};
}

} // namespace island::classic_widget
