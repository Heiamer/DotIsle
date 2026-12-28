#pragma once
#include "surface_layout.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace island::widget_grid {
using surface_layout::gap;
using surface_layout::pitch;
using surface_layout::extent;

// Round absolute grid lines, not individual steps, at fractional zoom levels.
inline RECT place(RECT work, POINT desired, SIZE size, float scale,
                  std::span<const RECT> occupied, bool pack, bool locked = false) {
    const long lastX = std::max(work.left, work.right - size.cx);
    const long lastY = std::max(work.top, work.bottom - size.cy);
    auto bounds = [size](long x, long y) { return RECT{x,y,x+size.cx,y+size.cy}; };
    RECT best = bounds(std::clamp(desired.x, work.left, lastX), std::clamp(desired.y, work.top, lastY));
    if (locked) return best;
    const long inset = std::lround(gap * scale);
    const long startX = std::min(work.left + inset, lastX);
    const long startY = std::min(work.top + inset, lastY);
    double distance = std::numeric_limits<double>::max();
    for (int row = 0; ; ++row) {
        const long y = startY + std::lround(row * pitch * scale);
        if (y > lastY) break;
        for (int col = 0; ; ++col) {
            const long x = startX + std::lround(col * pitch * scale);
            if (x > lastX) break;
            const double dx = double(x) - desired.x, dy = double(y) - desired.y;
            const double score = dx * dx + dy * dy;
            if (score >= distance) continue;
            const RECT candidate = bounds(x,y);
            // 相邻网格槽之间已天然隔开完整 gap（12dp）空隙；仅拦截真实重叠（保留 2px 安全边界），
            // 彻底杜绝同行/同列紧贴并排小组件被误判碰撞弹开贴不上的问题。
            constexpr long margin = 2L;
            if (std::ranges::any_of(occupied, [&](RECT other) {
                return x < other.right + margin && candidate.right + margin > other.left &&
                       y < other.bottom + margin && candidate.bottom + margin > other.top;
            })) continue;
            if (pack || score == 0) return candidate;
            distance = score;
            best = candidate;
        }
    }
    return best;
}
} // namespace island::widget_grid
