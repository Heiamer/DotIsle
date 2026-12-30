#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>

namespace island::expanded_dock {

constexpr float kSideCanvasMaxWidth = 596.f;
constexpr float kSideCanvasMaxHeight = 460.f;
constexpr float kSideCardEdgeGap = 10.f;
constexpr float kSideSafeMarginDp = 12.f;

constexpr float kTaskbarCanvasMaxWidth = 720.f;
constexpr float kTaskbarCanvasMaxHeight = 360.f;
constexpr float kTaskbarStripHeight = 38.f;
constexpr float kTaskbarCardGap = 10.f;

struct RectPx {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;

    [[nodiscard]] constexpr std::int32_t width() const noexcept { return right - left; }
    [[nodiscard]] constexpr std::int32_t height() const noexcept { return bottom - top; }
    [[nodiscard]] constexpr bool valid() const noexcept { return right > left && bottom > top; }
};

struct BoxDip {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;

    [[nodiscard]] constexpr float right() const noexcept { return left + width; }
    [[nodiscard]] constexpr float bottom() const noexcept { return top + height; }
    [[nodiscard]] constexpr bool empty() const noexcept { return width <= 0.f || height <= 0.f; }
    [[nodiscard]] constexpr bool contains(float x, float y) const noexcept {
        return width > 0.f && height > 0.f &&
               x >= left && x <= left + width &&
               y >= top && y <= top + height;
    }
    [[nodiscard]] constexpr bool operator==(const BoxDip& other) const noexcept = default;
};

enum class DockModeKind {
    Top,
    Side,
    Taskbar,
};

enum class ExpandTriggerKind {
    Click,
    Hover,
};

enum class TaskbarSpaceTierKind {
    Full,
    Compact,
    Hidden,
};

template <typename T>
[[nodiscard]] constexpr T clampRange(T value, T lo, T hi) noexcept {
    if (hi < lo) return lo;
    return std::clamp(value, lo, hi);
}

[[nodiscard]] constexpr TaskbarSpaceTierKind classifyTaskbarSpaceKind(double availableWidthDp) noexcept {
    if (availableWidthDp < 150.0) return TaskbarSpaceTierKind::Hidden;
    if (availableWidthDp < 260.0) return TaskbarSpaceTierKind::Compact;
    return TaskbarSpaceTierKind::Full;
}

[[nodiscard]] constexpr DockModeKind parseDockModeKind(std::wstring_view dockMode) noexcept {
    if (dockMode == L"Side") return DockModeKind::Side;
    if (dockMode == L"Taskbar") return DockModeKind::Taskbar;
    return DockModeKind::Top;
}

[[nodiscard]] constexpr ExpandTriggerKind parseExpandTriggerKind(std::wstring_view trigger) noexcept {
    return trigger == L"Hover" ? ExpandTriggerKind::Hover : ExpandTriggerKind::Click;
}

struct SideDockPlacementInput {
    RectPx workArea{};
    bool rightEdge = false;
    double yRatio = 0.45;
    float capsuleHeightDp = 168.f;
    float cardWidthDp = 404.f;
    float cardHeightDp = 168.f;
    double scale = 1.0;
    float capsuleWidthDp = 36.f;
};

struct SideDockPlacementResult {
    int winX = 0;
    int winY = 0;
    int winW = 596;
    int winH = 460;
    float surfaceW = kSideCanvasMaxWidth;
    float surfaceH = kSideCanvasMaxHeight;
    double clampedYRatio = 0.45;
    bool rightEdge = false;
    bool stackUp = false;
    BoxDip capsule{};
    BoxDip card{};
};

[[nodiscard]] inline SideDockPlacementResult computeSideDockPlacementCore(
    const SideDockPlacementInput& in) noexcept {
    const double scale = std::max(1.0, in.scale);
    const double workLeft = static_cast<double>(in.workArea.left);
    const double workTop = static_cast<double>(in.workArea.top);
    const double workRight = static_cast<double>(in.workArea.right);
    const double workBottom = static_cast<double>(in.workArea.bottom);
    const double workWidth = std::max(64.0, workRight - workLeft);
    const double workHeight = std::max(64.0, workBottom - workTop);

    const int desiredWinW = static_cast<int>(std::ceil(static_cast<double>(kSideCanvasMaxWidth) * scale));
    const int desiredWinH = static_cast<int>(std::ceil(static_cast<double>(kSideCanvasMaxHeight) * scale));
    const int maxWinW = std::max(64, static_cast<int>(std::floor(workWidth)));
    const int maxWinH = std::max(64, static_cast<int>(std::floor(workHeight)));
    const int winW = std::min(desiredWinW, maxWinW);
    const int winH = std::min(desiredWinH, maxWinH);

    const float surfaceW = static_cast<float>(static_cast<double>(winW) / scale);
    const float surfaceH = static_cast<float>(static_cast<double>(winH) / scale);

    const float maxCapW = std::min(64.f, std::max(6.f, surfaceW - 8.f));
    const float capW = clampRange(in.capsuleWidthDp, 6.f, maxCapW);
    const float maxCapH = std::max(24.f, surfaceH - 8.f);
    const float capH = clampRange(in.capsuleHeightDp, 24.f, maxCapH);

    const double safePx = static_cast<double>(kSideSafeMarginDp) * scale;
    const double capHPx = static_cast<double>(capH) * scale;
    const double minTopPx = workTop + safePx;
    const double maxTopPx = std::max(minTopPx, workBottom - capHPx - safePx);

    const double clampedRatio = clampRange(in.yRatio, 0.0, 1.0);
    const double capTopScreenPx = clampRange(minTopPx + (maxTopPx - minTopPx) * clampedRatio, minTopPx, maxTopPx);
    const double capMidScreenPx = capTopScreenPx + capHPx * 0.5;
    const double workMidPx = workTop + workHeight * 0.5;
    const bool stackUp = (capMidScreenPx > workMidPx);

    const int rawWinX = in.rightEdge ? (in.workArea.right - winW) : in.workArea.left;
    const int winX = clampRange(rawWinX, in.workArea.left, std::max(in.workArea.left, in.workArea.right - winW));

    const double desiredWinTopPx = stackUp
        ? (capTopScreenPx + capHPx - static_cast<double>(std::max(16.f, surfaceH - 16.f)) * scale)
        : (capTopScreenPx - 16.0 * scale);
    const double minWinTop = workTop;
    const double maxWinTop = std::max(minWinTop, workBottom - static_cast<double>(winH));
    const int winY = static_cast<int>(std::llround(clampRange(desiredWinTopPx, minWinTop, maxWinTop)));

    const float capYRaw = static_cast<float>((capTopScreenPx - static_cast<double>(winY)) / scale);
    const float capY = clampRange(capYRaw, 4.f, std::max(4.f, surfaceH - capH - 4.f));
    const float capX = in.rightEdge ? std::max(0.f, surfaceW - capW) : 0.f;

    const float maxCardW = std::max(80.f, surfaceW - kSideCardEdgeGap - 4.f);
    const float maxCardH = std::max(60.f, surfaceH - 16.f);
    const float effCardW = clampRange(in.cardWidthDp, 80.f, maxCardW);
    const float effCardH = clampRange(in.cardHeightDp, 60.f, maxCardH);

    const float cardXRaw = in.rightEdge
        ? (surfaceW - kSideCardEdgeGap - effCardW)
        : kSideCardEdgeGap;
    const float cardX = clampRange(cardXRaw, 4.f, std::max(4.f, surfaceW - effCardW - 4.f));
    const float cardYRaw = stackUp
        ? (capY + capH - effCardH)
        : capY;
    const float cardY = clampRange(cardYRaw, 8.f, std::max(8.f, surfaceH - effCardH - 8.f));

    SideDockPlacementResult out{};
    out.winX = winX;
    out.winY = winY;
    out.winW = winW;
    out.winH = winH;
    out.surfaceW = surfaceW;
    out.surfaceH = surfaceH;
    out.clampedYRatio = (maxTopPx > minTopPx)
        ? clampRange((capTopScreenPx - minTopPx) / (maxTopPx - minTopPx), 0.0, 1.0)
        : 0.0;
    out.rightEdge = in.rightEdge;
    out.stackUp = stackUp;
    out.capsule = {capX, capY, capW, capH};
    out.card = {cardX, cardY, effCardW, effCardH};
    return out;
}

struct TaskbarDockInput {
    RectPx taskbar{};
    std::optional<RectPx> monitor;
    std::optional<RectPx> tray;
    std::optional<RectPx> appIcons;
    bool centered = true;
    std::wstring_view alignMode = L"Auto";
    double positionPct = 50.0;
    double hostWidthDp = static_cast<double>(kTaskbarCanvasMaxWidth);
    double hostHeightDp = static_cast<double>(kTaskbarCanvasMaxHeight);
    double capsuleWidthDp = 340.0;
    double cardWidthDp = 404.0;
    double scale = 1.0;
    bool autoAvoidIcons = true;
    bool isTopDock = false;
};

struct TaskbarDockResult {
    int winX = 0;
    int winY = 0;
    int winW = 720;
    int winH = 360;
    int winBottom = 0;
    double surfaceWidthDp = static_cast<double>(kTaskbarCanvasMaxWidth);
    double surfaceHeightDp = static_cast<double>(kTaskbarCanvasMaxHeight);
    bool widthClampedByMonitor = false;
    double taskbarHeightDp = 48.0;
    double capsuleCenterDp = 360.0;
    double cardCenterDp = 360.0;
    double availableWidthDp = 480.0;
    TaskbarSpaceTierKind spaceTier = TaskbarSpaceTierKind::Full;
    double effectiveCapsuleWidthDp = 340.0;
};

[[nodiscard]] inline double clampTaskbarFullCapsuleWidth(double requestedWidthDp, double availableWidthDp) noexcept {
    if (availableWidthDp <= 0.0) return requestedWidthDp;
    const double usable = std::max(140.0, availableWidthDp - 8.0);
    return std::min(requestedWidthDp, usable);
}

[[nodiscard]] inline double clampTaskbarCardLeft(
    double desiredCardLeftPx,
    double tbLeftPx,
    double tbRightPx,
    double cardWidthPx,
    double scale) noexcept {
    const double margin = 8.0 * std::max(1.0, scale);
    const double minLeft = tbLeftPx + margin;
    const double maxLeft = std::max(minLeft, tbRightPx - margin - cardWidthPx);
    return clampRange(desiredCardLeftPx, minLeft, maxLeft);
}

[[nodiscard]] inline TaskbarDockResult computeTaskbarDockPlacementCore(const TaskbarDockInput& in) noexcept {
    const double scale = std::max(1.0, in.scale);
    const RectPx tb = in.taskbar;
    const double tbW = static_cast<double>(std::max<std::int32_t>(320, tb.right - tb.left));
    const double tbHDp = clampRange(static_cast<double>(tb.bottom - tb.top) / scale, 32.0, 76.0);

    const bool hasMon = in.monitor.has_value() && in.monitor->valid();
    const double boundLeft = hasMon ? static_cast<double>(in.monitor->left) : static_cast<double>(tb.left);
    const double boundRight = hasMon ? static_cast<double>(in.monitor->right) : (static_cast<double>(tb.left) + tbW);
    const double boundW = std::max(160.0, boundRight - boundLeft);

    const double desiredHostW = std::max(160.0, in.hostWidthDp);
    const double desiredHostH = std::max(120.0, in.hostHeightDp);
    const int desiredWinW = static_cast<int>(std::ceil(desiredHostW * scale));
    const int desiredWinH = static_cast<int>(std::ceil(desiredHostH * scale));
    const int maxWinW = std::max(160, static_cast<int>(std::floor(boundW)));
    const int winW = std::min(desiredWinW, maxWinW);
    int winH = desiredWinH;
    if (hasMon) {
        const int maxWinH = std::max(120, in.monitor->height());
        winH = std::min(desiredWinH, maxWinH);
    }

    const double surfaceW = static_cast<double>(winW) / scale;
    const double surfaceH = static_cast<double>(winH) / scale;
    const double hostPx = static_cast<double>(winW);
    const double effCardWDp = clampRange(in.cardWidthDp, 120.0, std::max(120.0, surfaceW - 8.0));
    const double cardPx = effCardWDp * scale;
    const double padPx = 12.0 * scale;

    double trayLeft = std::max(static_cast<double>(tb.left), static_cast<double>(tb.right) - 180.0 * scale);
    if (in.tray) {
        const double candidate = static_cast<double>(in.tray->left);
        if (candidate > static_cast<double>(tb.left) + 80.0 * scale && candidate <= static_cast<double>(tb.right)) {
            trayLeft = candidate;
        }
    }

    double slotLeft = static_cast<double>(tb.left) + padPx;
    double slotRight = std::max(slotLeft, trayLeft - padPx);
    bool useRightSlot = !in.centered;

    if (in.autoAvoidIcons) {
        if (in.appIcons && in.appIcons->right > in.appIcons->left) {
            const double iconsLeft = clampRange(static_cast<double>(in.appIcons->left),
                static_cast<double>(tb.left), trayLeft);
            const double iconsRight = clampRange(static_cast<double>(in.appIcons->right),
                iconsLeft, trayLeft);
            const double leftGap = std::max(0.0, iconsLeft - (static_cast<double>(tb.left) + padPx));
            const double rightGap = std::max(0.0, (trayLeft - padPx) - iconsRight);
            if (in.alignMode == L"Left") {
                slotLeft = static_cast<double>(tb.left) + padPx;
                slotRight = std::max(slotLeft, iconsLeft - 8.0 * scale);
                useRightSlot = false;
            } else if (in.alignMode == L"Right") {
                slotLeft = iconsRight + 8.0 * scale;
                slotRight = std::max(slotLeft, trayLeft - padPx);
                useRightSlot = true;
            } else if (in.alignMode != L"Free") {
                if (in.centered && leftGap >= 150.0 * scale) {
                    slotLeft = static_cast<double>(tb.left) + padPx;
                    slotRight = iconsLeft - 8.0 * scale;
                    useRightSlot = false;
                } else if (rightGap >= leftGap) {
                    slotLeft = iconsRight + 8.0 * scale;
                    slotRight = trayLeft - padPx;
                    useRightSlot = true;
                } else {
                    slotLeft = static_cast<double>(tb.left) + padPx;
                    slotRight = iconsLeft - 8.0 * scale;
                    useRightSlot = false;
                }
            }
        } else if (in.centered && in.alignMode != L"Free") {
            const double centerHalf = std::min(tbW * 0.22, 240.0 * scale);
            const double tbMid = (static_cast<double>(tb.left) + static_cast<double>(tb.right)) * 0.5;
            if (in.alignMode == L"Right") {
                slotLeft = tbMid + centerHalf;
                slotRight = std::max(slotLeft, trayLeft - padPx);
                useRightSlot = true;
            } else {
                slotLeft = static_cast<double>(tb.left) + padPx;
                slotRight = std::max(slotLeft, tbMid - centerHalf);
                useRightSlot = false;
            }
        }
    }

    const double availableWidthDp = std::max(0.0, (slotRight - slotLeft) / scale);
    const TaskbarSpaceTierKind spaceTier = in.autoAvoidIcons
        ? classifyTaskbarSpaceKind(availableWidthDp)
        : TaskbarSpaceTierKind::Full;

    double effCapWidthDp = in.capsuleWidthDp;
    if (spaceTier == TaskbarSpaceTierKind::Compact) {
        effCapWidthDp = clampRange(availableWidthDp - 8.0, 140.0, 248.0);
    } else if (spaceTier == TaskbarSpaceTierKind::Full && in.autoAvoidIcons && availableWidthDp > 0.0) {
        effCapWidthDp = clampTaskbarFullCapsuleWidth(in.capsuleWidthDp, availableWidthDp);
    }
    effCapWidthDp = std::min(effCapWidthDp, std::max(120.0, surfaceW - 8.0));

    const double capPx = effCapWidthDp * scale;
    const double minCenter = std::min(
        slotLeft + capPx * 0.5,
        static_cast<double>(tb.right) - capPx * 0.5 - 8.0 * scale);
    const double maxCenter = std::max(minCenter, slotRight - capPx * 0.5);

    double targetCapsuleCenterPx = minCenter;
    if (in.alignMode == L"Left") {
        targetCapsuleCenterPx = minCenter;
    } else if (in.alignMode == L"Right") {
        targetCapsuleCenterPx = maxCenter;
    } else if (in.alignMode == L"Free") {
        const double freeMin = static_cast<double>(tb.left) + padPx + capPx * 0.5;
        const double freeMax = std::max(freeMin, trayLeft - padPx - capPx * 0.5);
        const double t = clampRange(in.positionPct / 100.0, 0.0, 1.0);
        targetCapsuleCenterPx = freeMin + (freeMax - freeMin) * t;
    } else {
        targetCapsuleCenterPx = useRightSlot ? maxCenter : minCenter;
    }

    const double desiredCardLeft = (in.alignMode == L"Right" || useRightSlot)
        ? (trayLeft - padPx - cardPx)
        : (targetCapsuleCenterPx - cardPx * 0.5);
    const double clampedCardLeft = clampTaskbarCardLeft(
        desiredCardLeft,
        static_cast<double>(tb.left),
        static_cast<double>(tb.right),
        cardPx,
        scale);
    const double cardCenterPx = clampedCardLeft + cardPx * 0.5;

    const double minHostLeft = boundLeft;
    const double maxHostLeft = std::max(minHostLeft, boundRight - hostPx);
    const double desiredHostLeft = (in.alignMode == L"Right" || useRightSlot)
        ? (trayLeft - hostPx)
        : ((targetCapsuleCenterPx + cardCenterPx) * 0.5 - hostPx * 0.5);
    const double winLeftPx = clampRange(desiredHostLeft, minHostLeft, maxHostLeft);

    const int rawWinY = in.isTopDock ? tb.top : (tb.bottom - winH);
    int winY = rawWinY;
    if (hasMon) {
        winY = clampRange(rawWinY, in.monitor->top, std::max(in.monitor->top, in.monitor->bottom - winH));
    }

    TaskbarDockResult out{};
    out.winX = static_cast<int>(std::llround(winLeftPx));
    out.winY = winY;
    out.winW = winW;
    out.winH = winH;
    out.winBottom = tb.bottom;
    out.surfaceWidthDp = surfaceW;
    out.surfaceHeightDp = surfaceH;
    out.widthClampedByMonitor = (winW < desiredWinW);
    out.taskbarHeightDp = tbHDp;
    out.capsuleCenterDp = (targetCapsuleCenterPx - winLeftPx) / scale;
    out.cardCenterDp = (cardCenterPx - winLeftPx) / scale;
    out.availableWidthDp = availableWidthDp;
    out.spaceTier = spaceTier;
    out.effectiveCapsuleWidthDp = effCapWidthDp;
    return out;
}

struct TaskbarGeometryInput {
    double taskbarHeightDp = 48.0;
    double capsuleCenterDp = 360.0;
    double cardCenterDp = 360.0;
    double effectiveCapsuleWidthDp = 340.0;
    TaskbarSpaceTierKind spaceTier = TaskbarSpaceTierKind::Full;
    float surfaceWidthDp = kTaskbarCanvasMaxWidth;
    float surfaceHeightDp = kTaskbarCanvasMaxHeight;
    bool isTopDock = false;
    float requestedCapsuleWidthDp = 340.f;
    float cardWidthDp = 404.f;
    float cardHeightDp = 168.f;
};

struct TaskbarGeometryResult {
    BoxDip capsule{};
    BoxDip capsuleHit{};
    BoxDip card{};
    bool topDock = false;
    bool showControls = true;
    float taskbarHeightDp = 48.f;
    float surfaceWidthDp = kTaskbarCanvasMaxWidth;
    float surfaceHeightDp = kTaskbarCanvasMaxHeight;
    TaskbarSpaceTierKind spaceTier = TaskbarSpaceTierKind::Full;
};

[[nodiscard]] inline TaskbarGeometryResult computeTaskbarGeometryCore(const TaskbarGeometryInput& in) noexcept {
    TaskbarGeometryResult geom{};
    const float surfaceW = in.surfaceWidthDp > 0.f ? in.surfaceWidthDp : kTaskbarCanvasMaxWidth;
    const float surfaceH = in.surfaceHeightDp > 0.f ? in.surfaceHeightDp : kTaskbarCanvasMaxHeight;
    geom.topDock = in.isTopDock;
    geom.spaceTier = in.spaceTier;
    geom.showControls = (in.spaceTier == TaskbarSpaceTierKind::Full);
    geom.taskbarHeightDp = static_cast<float>(clampRange(in.taskbarHeightDp, 32.0, 76.0));
    geom.surfaceWidthDp = surfaceW;
    geom.surfaceHeightDp = surfaceH;

    const float maxCapW = std::max(120.f, surfaceW - 8.f);
    const float rawCapW = (in.spaceTier == TaskbarSpaceTierKind::Compact && in.effectiveCapsuleWidthDp > 0.0)
        ? clampRange(static_cast<float>(in.effectiveCapsuleWidthDp), 140.f, 640.f)
        : clampRange(in.requestedCapsuleWidthDp, 140.f, 640.f);
    const float capW = std::min(rawCapW, maxCapW);
    const float capH = std::min(kTaskbarStripHeight, std::max(28.f, geom.taskbarHeightDp - 4.f));

    const float maxCardW = std::max(120.f, surfaceW - 8.f);
    const float effCardW = clampRange(in.cardWidthDp, 120.f, maxCardW);
    const float maxCardH = std::max(60.f, surfaceH - geom.taskbarHeightDp - kTaskbarCardGap - 4.f);
    const float effCardH = clampRange(in.cardHeightDp, 60.f, maxCardH);

    const float capX = clampRange(
        static_cast<float>(in.capsuleCenterDp) - capW * 0.5f,
        4.f,
        std::max(4.f, surfaceW - capW - 4.f));
    const float cardX = clampRange(
        static_cast<float>(in.cardCenterDp) - effCardW * 0.5f,
        4.f,
        std::max(4.f, surfaceW - effCardW - 4.f));

    if (in.isTopDock) {
        const float capY = (geom.taskbarHeightDp - capH) * 0.5f;
        const float minCardY = geom.taskbarHeightDp + 2.f;
        const float maxCardY = std::max(minCardY, surfaceH - effCardH - 4.f);
        const float cardY = clampRange(geom.taskbarHeightDp + kTaskbarCardGap, minCardY, maxCardY);
        geom.capsule = {capX, capY, capW, capH};
        geom.capsuleHit = {capX, 0.f, capW, capY + capH};
        geom.card = {cardX, cardY, effCardW, effCardH};
    } else {
        const float capY = surfaceH - geom.taskbarHeightDp + (geom.taskbarHeightDp - capH) * 0.5f;
        const float maxCardY = std::max(4.f, capY - effCardH - 2.f);
        const float rawCardY = surfaceH - geom.taskbarHeightDp - kTaskbarCardGap - effCardH;
        const float cardY = clampRange(rawCardY, 4.f, maxCardY);
        geom.capsule = {capX, capY, capW, capH};
        geom.capsuleHit = {capX, capY, capW, std::max(capH, surfaceH - capY)};
        geom.card = {cardX, cardY, effCardW, effCardH};
    }
    return geom;
}

[[nodiscard]] constexpr bool shouldRefreshTaskbarInputRegion(
    const BoxDip& lastCapsule,
    const BoxDip& curCapsule,
    const BoxDip& lastCard,
    const BoxDip& curCard,
    bool lastExpanded,
    bool curExpanded,
    bool regionValid) noexcept {
    if (!regionValid) return true;
    if (lastExpanded != curExpanded) return true;
    if (lastCapsule != curCapsule) return true;
    if (curExpanded && lastCard != curCard) return true;
    return false;
}

[[nodiscard]] constexpr bool isPointInsideDockVisibleSurface(
    float cursorLocalX,
    float cursorLocalY,
    const BoxDip& capsuleHit,
    const BoxDip& cardBox,
    bool expanded,
    float marginDp = 6.f) noexcept {
    auto containsWithMargin = [&](const BoxDip& b) noexcept -> bool {
        if (b.empty()) return false;
        return cursorLocalX >= (b.left - marginDp) &&
               cursorLocalX <= (b.right() + marginDp) &&
               cursorLocalY >= (b.top - marginDp) &&
               cursorLocalY <= (b.bottom() + marginDp);
    };
    if (containsWithMargin(capsuleHit)) return true;
    if (expanded && containsWithMargin(cardBox)) return true;
    return false;
}

[[nodiscard]] constexpr BoxDip resolveSideDockMorphContentBox(
    const BoxDip& morphBox,
    const BoxDip& cardBox) noexcept {
    if (!morphBox.empty()) return morphBox;
    return cardBox;
}

[[nodiscard]] constexpr bool shouldPaintLegacySessionPill(
    bool isMusicCard,
    bool hasCustomPanel) noexcept {
    // 现代音乐三模式（Split / LyricsOnly / PlayerOnly）全部由 paintMusic 完整渲染，
    // 严禁按 width < 480 误判并叠加绘制旧版 session pill 遮挡歌词或播放控制。
    (void)isMusicCard;
    (void)hasCustomPanel;
    return false;
}

struct DockModeTransitionDecision {
    bool modeChanged = false;
    bool shouldCollapseTier = false;
    bool shouldResetSecondaryState = false;
};

[[nodiscard]] constexpr DockModeTransitionDecision evaluateDockModeTransition(
    DockModeKind prevMode,
    DockModeKind nextMode,
    int currentTier) noexcept {
    if (prevMode == nextMode) {
        return {false, false, false};
    }
    return {true, currentTier != 0, true};
}

[[nodiscard]] constexpr bool shouldAutoCollapseOnMouseLeave(
    bool expanded,
    ExpandTriggerKind trigger) noexcept {
    return expanded && trigger == ExpandTriggerKind::Hover;
}

[[nodiscard]] constexpr bool shouldRebuildSecondarySurface(
    float builtW,
    float builtH,
    float targetW,
    float targetH) noexcept {
    const float dw = builtW >= targetW ? (builtW - targetW) : (targetW - builtW);
    const float dh = builtH >= targetH ? (builtH - targetH) : (targetH - builtH);
    return dw > 0.5f || dh > 0.5f;
}

} // namespace island::expanded_dock
