#pragma once
#include "surface_layout.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace island::widget_grid {
using surface_layout::extent;
using surface_layout::gap;
using surface_layout::pitch;

/// Returns true if any edge of bounds extends outside a valid work area.
/// Supports negative coordinates on left-side monitors without falsely clamping valid positions.
[[nodiscard]] constexpr bool isOutsideWorkArea(RECT bounds, RECT work) noexcept {
    if (work.right <= work.left || work.bottom <= work.top) return false;
    return bounds.left < work.left || bounds.top < work.top || bounds.right > work.right || bounds.bottom > work.bottom;
}

// Round absolute grid lines, not individual steps, at fractional zoom levels.
inline RECT place(RECT work, POINT desired, SIZE size, float scale, std::span<const RECT> occupied, bool pack,
                  bool locked = false) {
    const long lastX = std::max(work.left, work.right - size.cx);
    const long lastY = std::max(work.top, work.bottom - size.cy);
    auto bounds = [size](long x, long y) { return RECT{x, y, x + size.cx, y + size.cy}; };
    RECT best = bounds(std::clamp(desired.x, work.left, lastX), std::clamp(desired.y, work.top, lastY));
    if (locked) return best;
    const long inset = std::lround(gap * scale);
    const long startX = std::min(work.left + inset, lastX);
    const long startY = std::min(work.top + inset, lastY);
    double distance = std::numeric_limits<double>::max();
    for (int row = 0;; ++row) {
        const long y = startY + std::lround(row * pitch * scale);
        if (y > lastY) break;
        for (int col = 0;; ++col) {
            const long x = startX + std::lround(col * pitch * scale);
            if (x > lastX) break;
            const double dx = double(x) - desired.x, dy = double(y) - desired.y;
            const double score = dx * dx + dy * dy;
            if (score >= distance) continue;
            const RECT candidate = bounds(x, y);
            // A single pixel of rounding tolerance keeps adjacent spans on the same grid.
            const long margin = inset - 1;
            if (std::ranges::any_of(occupied, [&](RECT other) {
                    return x < other.right + margin && candidate.right + margin > other.left &&
                           y < other.bottom + margin && candidate.bottom + margin > other.top;
                }))
                continue;
            if (pack || score == 0) return candidate;
            distance = score;
            best = candidate;
        }
    }
    return best;
}
} // namespace island::widget_grid
