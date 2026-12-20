#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <string_view>
#include "activity.h"

namespace island::sidedock {

/// 安全边界裁剪：保证 hi = max(lo, hi)，杜绝极窄/退化工作区下 lo > hi 触发 std::clamp UB 或 MSVC 调试断言。
template <typename T> [[nodiscard]] constexpr T clampBound(T val, T lo, T hi) noexcept {
    return std::clamp(val, lo, (hi < lo) ? lo : hi);
}

constexpr float kCanvasWidth = 440.f;
constexpr float kCanvasHeight = 460.f;
constexpr float kCapsuleWidth = 36.f;
constexpr float kCapsuleWidthIdle = 48.f;
constexpr float kCapsuleHeightMedia = 168.f;
constexpr float kCapsuleHeightInstrumental = 88.f;
constexpr float kCapsuleHeightIdle = 120.f;

/// 返回侧边常驻竖胶囊内各微件的标准槽高（DIP），与顶部常驻微件体系 100% 同源。
inline float sideTileHeight(std::wstring_view id) noexcept {
    if (id == L"clock") return 30.f;
    if (id == L"weather") return 34.f;
    if (id == L"todo") return 34.f;
    if (id == L"system_load") return 34.f;
    if (id == L"network" || id == L"disk") return 32.f;
    if (id == L"overflow") return 22.f;
    return 38.f; // battery / devices / ai_quota / cpu / gpu / memory
}
constexpr float kInnerCornerRadius = 18.f;
constexpr float kCardEdgeGap = 10.f;
constexpr float kSnapTriggerDp = 24.f;
constexpr float kDetachDragDp = 40.f;
constexpr float kSafeMarginDp = 12.f;

struct Placement {
    int winX = 0;
    int winY = 0;
    int winW = 440;
    int winH = 360;
    double clampedYRatio = 0.45;
    bool rightEdge = false;
    bool stackUp = false;
    Box capsule{};
    Box card{};
};

/// 判断文本是否以纯英文/拉丁字符为主（占比 > 65%），用于切换 90° 顺时针旋转竖排。
inline bool isLatinDominant(std::wstring_view text) noexcept {
    size_t cjk = 0;
    size_t latin = 0;
    for (wchar_t ch : text) {
        if ((ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0x3040 && ch <= 0x30FF) || (ch >= 0xAC00 && ch <= 0xD7AF) ||
            (ch >= 0x3400 && ch <= 0x4DBF)) {
            ++cjk;
        } else if ((ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9')) {
            ++latin;
        }
    }
    if (cjk == 0 && latin == 0) return false;
    if (cjk == 0) return true;
    return static_cast<double>(latin) / static_cast<double>(cjk + latin) > 0.65;
}

/// 计算侧边吸附窗口位置、安全钳位 Y 比例、36dp 贴边竖胶囊矩形与向内展开的横向 Tier M/L 卡片矩形。
inline Placement computePlacement(RECT workArea, bool rightEdge, double yRatio, float capsuleHeightDp,
                                  float cardWidthDp, float cardHeightDp, double scale,
                                  float capsuleWidthDp = kCapsuleWidth) noexcept {
    scale = std::max(1.0, scale);
    const double workTop = static_cast<double>(workArea.top);
    const double workBottom = static_cast<double>(workArea.bottom);
    const double workHeight = std::max(240.0, workBottom - workTop);
    const double safePx = kSafeMarginDp * scale;
    const double capHPx = capsuleHeightDp * scale;
    const double minTopPx = workTop + safePx;
    const double maxTopPx = std::max(minTopPx, workBottom - capHPx - safePx);

    const double clampedRatio = clampBound(yRatio, 0.0, 1.0);
    const double capTopScreenPx = clampBound(minTopPx + (maxTopPx - minTopPx) * clampedRatio, minTopPx, maxTopPx);
    const double capMidScreenPx = capTopScreenPx + capHPx * 0.5;
    const double workMidPx = workTop + workHeight * 0.5;
    const bool stackUp = (capMidScreenPx > workMidPx);

    const int winW = static_cast<int>(std::ceil(kCanvasWidth * scale));
    const int winH = static_cast<int>(std::ceil(kCanvasHeight * scale));
    const int winX = rightEdge ? (workArea.right - winW) : workArea.left;

    // 窗口 Y 轴定位确保竖胶囊与展开卡片均完整落在 workArea 内，绝不越过任务栏或顶边
    const double cardHPx = cardHeightDp * scale;
    double desiredWinTopPx =
        stackUp ? (capTopScreenPx + capHPx - (kCanvasHeight - 16.f) * scale) : (capTopScreenPx - 16.f * scale);
    double minWinTop = workTop;
    double maxWinTop = std::max(minWinTop, workBottom - static_cast<double>(winH));
    int winY = static_cast<int>(std::llround(clampBound(desiredWinTopPx, minWinTop, maxWinTop)));

    float capY = static_cast<float>((capTopScreenPx - static_cast<double>(winY)) / scale);
    capY = clampBound(capY, 4.f, kCanvasHeight - capsuleHeightDp - 4.f);
    const float capW = clampBound(capsuleWidthDp, 6.f, 64.f);
    const float capX = rightEdge ? (kCanvasWidth - capW) : 0.f;

    const float cardX = rightEdge ? (kCanvasWidth - kCardEdgeGap - cardWidthDp) : kCardEdgeGap;
    float cardY = stackUp ? (capY + capsuleHeightDp - cardHeightDp) : capY;
    cardY = clampBound(cardY, 8.f, kCanvasHeight - cardHeightDp - 8.f);

    Placement out{};
    out.winX = winX;
    out.winY = winY;
    out.winW = winW;
    out.winH = winH;
    out.clampedYRatio =
        (maxTopPx > minTopPx) ? clampBound((capTopScreenPx - minTopPx) / (maxTopPx - minTopPx), 0.0, 1.0) : 0.0;
    out.rightEdge = rightEdge;
    out.stackUp = stackUp;
    out.capsule = {capX, capY, capW, capsuleHeightDp};
    out.card = {cardX, cardY, cardWidthDp, cardHeightDp};
    (void)cardHPx;
    return out;
}

} // namespace island::sidedock
