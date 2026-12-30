#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <string_view>
#include "activity.h"
#include "expanded_dock_geometry_core.h"

namespace island::sidedock {

constexpr float kCanvasWidth = expanded_dock::kSideCanvasMaxWidth;
constexpr float kCanvasHeight = expanded_dock::kSideCanvasMaxHeight;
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
constexpr float kCardEdgeGap = expanded_dock::kSideCardEdgeGap;
constexpr float kSnapTriggerDp = 24.f;
constexpr float kDetachDragDp = 40.f;
constexpr float kSafeMarginDp = expanded_dock::kSideSafeMarginDp;

struct Placement {
    int winX = 0;
    int winY = 0;
    int winW = 596;
    int winH = 460;
    float surfaceW = kCanvasWidth;
    float surfaceH = kCanvasHeight;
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
        if ((ch >= 0x4E00 && ch <= 0x9FFF) ||
            (ch >= 0x3040 && ch <= 0x30FF) ||
            (ch >= 0xAC00 && ch <= 0xD7AF) ||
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
inline Placement computePlacement(
    RECT workArea,
    bool rightEdge,
    double yRatio,
    float capsuleHeightDp,
    float cardWidthDp,
    float cardHeightDp,
    double scale,
    float capsuleWidthDp = kCapsuleWidth) noexcept {
    expanded_dock::SideDockPlacementInput in{};
    in.workArea = {
        static_cast<std::int32_t>(workArea.left),
        static_cast<std::int32_t>(workArea.top),
        static_cast<std::int32_t>(workArea.right),
        static_cast<std::int32_t>(workArea.bottom),
    };
    in.rightEdge = rightEdge;
    in.yRatio = yRatio;
    in.capsuleHeightDp = capsuleHeightDp;
    in.cardWidthDp = cardWidthDp;
    in.cardHeightDp = cardHeightDp;
    in.scale = scale;
    in.capsuleWidthDp = capsuleWidthDp;
    const auto core = expanded_dock::computeSideDockPlacementCore(in);

    Placement out{};
    out.winX = core.winX;
    out.winY = core.winY;
    out.winW = core.winW;
    out.winH = core.winH;
    out.surfaceW = core.surfaceW;
    out.surfaceH = core.surfaceH;
    out.clampedYRatio = core.clampedYRatio;
    out.rightEdge = core.rightEdge;
    out.stackUp = core.stackUp;
    out.capsule = {core.capsule.left, core.capsule.top, core.capsule.width, core.capsule.height};
    out.card = {core.card.left, core.card.top, core.card.width, core.card.height};
    return out;
}

} // namespace island::sidedock
