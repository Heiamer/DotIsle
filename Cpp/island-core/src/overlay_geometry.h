#pragma once

#include <algorithm>
#include <cmath>

namespace island::overlay {

struct RectF {
    float left = 0.f;
    float top = 0.f;
    float right = 0.f;
    float bottom = 0.f;

    float width() const noexcept { return std::max(0.f, right - left); }
    float height() const noexcept { return std::max(0.f, bottom - top); }
    bool empty() const noexcept { return right <= left || bottom <= top; }
    bool contains(float x, float y) const noexcept {
        return !empty() && x >= left && x <= right && y >= top && y <= bottom;
    }
};

struct WorkAreaI {
    long left = 0;
    long top = 0;
    long right = 1920;
    long bottom = 1080;
};

struct PointI {
    long x = 0;
    long y = 0;
};

struct WorkAreaClampBounds {
    long widthPx = 1;
    long heightPx = 1;
    long workW = 1;
    long workH = 1;
    long effMarginX = 0;
    long effMarginY = 0;
    long minX = 0;
    long maxX = 0;
    long minY = 0;
    long maxY = 0;
};

inline WorkAreaClampBounds computeWorkAreaBounds(long widthPx, long heightPx, WorkAreaI work, long marginPx) noexcept {
    WorkAreaClampBounds b{};
    b.widthPx = std::max<long>(1, widthPx);
    b.heightPx = std::max<long>(1, heightPx);
    b.workW = std::max<long>(1, work.right - work.left);
    b.workH = std::max<long>(1, work.bottom - work.top);
    b.effMarginX = (b.workW > b.widthPx + marginPx * 2) ? marginPx : 0;
    b.effMarginY = (b.workH > b.heightPx + marginPx * 2) ? marginPx : 0;
    b.minX = work.left + b.effMarginX;
    b.maxX = std::max(b.minX, work.right - b.widthPx - b.effMarginX);
    b.minY = work.top + b.effMarginY;
    b.maxY = std::max(b.minY, work.bottom - b.heightPx - b.effMarginY);
    return b;
}

inline PointI clampOriginToWorkArea(PointI origin, long widthPx, long heightPx, WorkAreaI work,
                                    long marginPx = 8) noexcept {
    const auto b = computeWorkAreaBounds(widthPx, heightPx, work, marginPx);
    return {std::clamp(origin.x, b.minX, b.maxX), std::clamp(origin.y, b.minY, b.maxY)};
}

inline PointI clampAnchoredToWorkArea(PointI anchor, long widthPx, long heightPx, WorkAreaI work,
                                      long marginPx = 6) noexcept {
    const auto b = computeWorkAreaBounds(widthPx, heightPx, work, marginPx);
    long x = anchor.x;
    long y = anchor.y;
    if (x + b.widthPx > work.right - b.effMarginX && anchor.x - b.widthPx >= work.left + b.effMarginX) {
        x = anchor.x - b.widthPx;
    }
    if (y + b.heightPx > work.bottom - b.effMarginY && anchor.y - b.heightPx >= work.top + b.effMarginY) {
        y = anchor.y - b.heightPx;
    }
    return {std::clamp(x, b.minX, b.maxX), std::clamp(y, b.minY, b.maxY)};
}

inline PointI centerInWorkArea(long widthPx, long heightPx, WorkAreaI work, long marginPx = 12) noexcept {
    const auto b = computeWorkAreaBounds(widthPx, heightPx, work, marginPx);
    const long cx = work.left + (b.workW - b.widthPx) / 2;
    const long cy = work.top + (b.workH - b.heightPx) / 2;
    return {std::clamp(cx, b.minX, b.maxX), std::clamp(cy, b.minY, b.maxY)};
}

inline float dpiToScale(unsigned dpi) noexcept {
    return dpi > 0u ? static_cast<float>(dpi) / 96.f : 1.f;
}

inline long dipToPxCeil(float dip, float dpiScale) noexcept {
    return std::max<long>(1, static_cast<long>(std::ceil(dip * dpiScale)));
}

} // namespace island::overlay
