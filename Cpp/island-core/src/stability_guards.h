#pragma once

#include "wic_decode_guard.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace island::stability_guards {

// -----------------------------------------------------------------------------
// 1. 安全钳位（杜绝 std::clamp 上下界反转或 NaN 引发的未定义行为）
// -----------------------------------------------------------------------------

template <class T>
inline T safeClamp(T value, T lo, T hi) noexcept {
    if constexpr (std::is_floating_point_v<T>) {
        if (!std::isfinite(lo) && !std::isfinite(hi)) {
            return std::isfinite(value) ? value : T{0};
        }
        if (!std::isfinite(lo)) lo = hi;
        if (!std::isfinite(hi)) hi = lo;
        if (lo > hi) std::swap(lo, hi);
        if (!std::isfinite(value)) return lo;
        return std::clamp(value, lo, hi);
    } else {
        if (lo > hi) std::swap(lo, hi);
        return std::clamp(value, lo, hi);
    }
}

// 任务栏卡片左边界钳位（taskbar.cpp）：保证 minCardLeft <= maxCardLeft，避免窄任务栏下 std::clamp UB
inline double clampTaskbarCardLeft(
    double desiredCardLeft,
    double tbLeft,
    double tbRight,
    double cardPx,
    double scale) noexcept {
    const double safeScale = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
    const double minCardLeft = tbLeft + 8.0 * safeScale;
    const double maxCardLeft = std::max(minCardLeft, tbRight - cardPx - 8.0 * safeScale);
    return safeClamp(desiredCardLeft, minCardLeft, maxCardLeft);
}

// 温度渐变条区间钳位（desktop_widget_showcase_cards.h）：保证 s + 0.08f 不超过 1.0f 引发上下界反转 UB
struct TempGradientRange {
    float start = 0.0f;
    float end = 0.08f;
};

inline TempGradientRange clampTempGradientRange(float startFrac, float endFrac) noexcept {
    const float s = safeClamp(startFrac, 0.0f, 0.94f);
    const float minEnd = std::min(1.0f, s + 0.08f);
    const float e = safeClamp(endFrac, minEnd, 1.0f);
    return {s, e};
}

// 网易云 UIA 进度条滑块坐标钳位（netease_window.cpp）：保证窄窗或越界滑块坐标绝不触发 std::clamp UB
struct ClampedSliderCoords {
    double left = 0.0;
    double right = 0.0;
    int x = 1;
    int y = 1;
    bool valid = false;
};

inline ClampedSliderCoords clampNeteaseSliderCoords(
    double trackLeft,
    double trackRight,
    double trackY,
    double fraction,
    int rectRight,
    int rectBottom) noexcept {
    ClampedSliderCoords out{};
    if (rectRight < 3 || rectBottom < 3) {
        return out;
    }
    const double safeFrac = safeClamp(fraction, 0.0, 1.0);
    const double leftHi = std::max(0.0, static_cast<double>(rectRight - 2));
    const double rightHi = std::max(0.0, static_cast<double>(rectRight - 1));
    out.left = safeClamp(trackLeft, 0.0, leftHi);
    const double rightLo = std::min(out.left + 2.0, rightHi);
    out.right = safeClamp(trackRight, rightLo, rightHi);

    const int maxY = std::max(1, rectBottom - 2);
    const int maxX = std::max(1, rectRight - 2);
    const double rawY = std::isfinite(trackY) ? trackY : 1.0;
    const double rawX = out.left + safeFrac * (out.right - out.left);
    out.y = safeClamp<int>(static_cast<int>(std::lround(rawY)), 1, maxY);
    out.x = safeClamp<int>(static_cast<int>(std::lround(rawX)), 1, maxX);
    out.valid = true;
    return out;
}

// -----------------------------------------------------------------------------
// 2. PE 头偏移无回绕安全校验（杜绝 32 位 uint32_t 加法回绕越界读）
// -----------------------------------------------------------------------------

constexpr bool isValidPeRange(
    std::size_t bufSize,
    std::uint32_t peOffset,
    std::size_t relativeOffset,
    std::size_t fieldSize) noexcept {
    const std::size_t pe = static_cast<std::size_t>(peOffset);
    if (pe > bufSize) return false;
    const std::size_t remAfterPe = bufSize - pe;
    if (relativeOffset > remAfterPe) return false;
    const std::size_t remAfterRel = remAfterPe - relativeOffset;
    return fieldSize <= remAfterRel;
}

inline bool validatePeHeaderOffset(
    std::span<const std::uint8_t> head,
    std::uint32_t& outPeOffset) noexcept {
    outPeOffset = 0;
    if (head.size() < 0x40u || head[0] != 'M' || head[1] != 'Z') {
        return false;
    }
    std::uint32_t pe = 0;
    std::memcpy(&pe, head.data() + 0x3Cu, sizeof(pe));
    if (!isValidPeRange(head.size(), pe, 0u, 26u)) {
        return false;
    }
    if (std::memcmp(head.data() + static_cast<std::size_t>(pe), "PE\0\0", 4u) != 0) {
        return false;
    }
    outPeOffset = pe;
    return true;
}

inline bool readPeU32(
    std::span<const std::uint8_t> buf,
    std::uint32_t peOffset,
    std::size_t relativeOffset,
    std::uint32_t& out) noexcept {
    if (!isValidPeRange(buf.size(), peOffset, relativeOffset, sizeof(out))) {
        return false;
    }
    const std::size_t pos = static_cast<std::size_t>(peOffset) + relativeOffset;
    std::memcpy(&out, buf.data() + pos, sizeof(out));
    return true;
}

// -----------------------------------------------------------------------------
// 3. 有符号 64 位整数溢出安全运算（供 netease_native Image::analyze 消除 UB）
// -----------------------------------------------------------------------------

constexpr std::optional<std::int64_t> checkedAddI64(std::int64_t a, std::int64_t b) noexcept {
    if (b > 0 && a > std::numeric_limits<std::int64_t>::max() - b) return std::nullopt;
    if (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b) return std::nullopt;
    return a + b;
}

constexpr std::optional<std::int64_t> checkedSubI64(std::int64_t a, std::int64_t b) noexcept {
    if (b < 0 && a > std::numeric_limits<std::int64_t>::max() + b) return std::nullopt;
    if (b > 0 && a < std::numeric_limits<std::int64_t>::min() + b) return std::nullopt;
    return a - b;
}

constexpr std::optional<std::int64_t> checkedNegI64(std::int64_t a) noexcept {
    if (a == std::numeric_limits<std::int64_t>::min()) return std::nullopt;
    return -a;
}

constexpr std::optional<std::int64_t> safeRvaToI64(std::size_t rva) noexcept {
    if (rva > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(rva);
}

// -----------------------------------------------------------------------------
// 4. Yoga 非空子节点紧凑索引遍历（修复跳过空节点后用原始 i 插入越界）
// -----------------------------------------------------------------------------

template <class ChildrenRange, class VisitorFn>
inline std::size_t forEachNonNullChild(const ChildrenRange& children, VisitorFn&& visitor) {
    std::size_t insertedIdx = 0;
    for (const auto& child : children) {
        if (!child) continue;
        visitor(*child, insertedIdx);
        ++insertedIdx;
    }
    return insertedIdx;
}

// -----------------------------------------------------------------------------
// 5. 桌面壁纸 WIC 解码尺寸与缓冲区上限联合守卫
// -----------------------------------------------------------------------------

constexpr bool validateWallpaperDecodeParams(
    std::uint64_t fileBytes,
    std::uint32_t srcW,
    std::uint32_t srcH,
    std::uint32_t dstW,
    std::uint32_t dstH) noexcept {
    if (!island::wic_guard::isValidImageByteSize(fileBytes, island::wic_guard::kMaxWallpaperBytes)) {
        return false;
    }
    if (!island::wic_guard::isValidImageDimensions(
            srcW, srcH, island::wic_guard::kMaxWallpaperPixels, island::wic_guard::kMaxWallpaperDimension)) {
        return false;
    }
    if (!island::wic_guard::isValidImageDimensions(
            dstW, dstH, island::wic_guard::kMaxWallpaperPixels, island::wic_guard::kMaxWallpaperDimension)) {
        return false;
    }
    // 校验 CopyPixels 所需的 32bpp stride 与总字节数均不溢出 uint32_t
    const std::uint64_t stride64 = static_cast<std::uint64_t>(dstW) * 4ULL;
    if (stride64 > std::numeric_limits<std::uint32_t>::max()) return false;
    const std::uint64_t totalBytes64 = stride64 * static_cast<std::uint64_t>(dstH);
    return totalBytes64 > 0ULL && totalBytes64 <= std::numeric_limits<std::uint32_t>::max();
}

} // namespace island::stability_guards
