#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace island::drag_hotzone {

inline constexpr float kCatchZoneWidthDip = 440.f;
inline constexpr float kCatchZoneHeightDip = 120.f;
inline constexpr float kCatchZoneCornerDip = 24.f;
inline constexpr float kTopHotzoneHalfWidthDip = 220.f;
inline constexpr float kTopHotzoneHeightDip = 88.f;
inline constexpr float kExpandedShelfWidthDip = 404.f;
inline constexpr float kExpandedShelfHeightDip = 168.f;
inline constexpr float kExpandedShelfTopDip = 14.f;
inline constexpr float kDefaultCanvasWidthDip = 840.f;

struct PixelPoint {
    int x = 0;
    int y = 0;
};

struct PixelRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    constexpr int width() const noexcept { return right - left; }
    constexpr int height() const noexcept { return bottom - top; }
    constexpr bool valid() const noexcept { return right > left && bottom > top; }
    constexpr bool contains(PixelPoint pt) const noexcept {
        return valid() && pt.x >= left && pt.x < right && pt.y >= top && pt.y < bottom;
    }
    constexpr bool containsInclusive(PixelPoint pt) const noexcept {
        return valid() && pt.x >= left && pt.x <= right && pt.y >= top && pt.y <= bottom;
    }
};

struct RoundedRectPx {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    int diameter = 0;

    bool operator==(const RoundedRectPx&) const = default;

    bool contains(PixelPoint pt) const noexcept {
        if (right < left || bottom < top) return false;
        if (pt.x < left || pt.x > right || pt.y < top || pt.y > bottom) return false;
        const int maxR = std::min((right - left) / 2, (bottom - top) / 2);
        const int r = std::clamp(diameter / 2, 0, std::max(0, maxR));
        if (r <= 0) return true;
        int dx = 0;
        if (pt.x < left + r) dx = (left + r) - pt.x;
        else if (pt.x > right - r) dx = pt.x - (right - r);
        int dy = 0;
        if (pt.y < top + r) dy = (top + r) - pt.y;
        else if (pt.y > bottom - r) dy = pt.y - (bottom - r);
        if (dx == 0 || dy == 0) return true;
        return static_cast<int64_t>(dx) * dx + static_cast<int64_t>(dy) * dy <= static_cast<int64_t>(r) * r;
    }
};

struct UnionRegionPx {
    RoundedRectPx primary{};
    bool hasSecond = false;
    RoundedRectPx secondary{};
    float boundW = 0.f;
    float boundH = 0.f;
    float boundY = 0.f;

    bool operator==(const UnionRegionPx&) const = default;

    bool contains(PixelPoint pt) const noexcept {
        return primary.contains(pt) || (hasSecond && secondary.contains(pt));
    }
};

inline float dpiScale(unsigned dpi) noexcept {
    if (dpi == 0) return 1.f;
    return std::max(1.f, static_cast<float>(dpi) / 96.f);
}

inline int computeIslandCenterX(const PixelRect& workArea,
                                const PixelRect& windowRect,
                                bool hasWindowRect,
                                double cardCenter,
                                bool useCustomCenter,
                                unsigned dpi,
                                bool clampToWorkArea,
                                float canvasWidthDip = kDefaultCanvasWidthDip) noexcept {
    if (hasWindowRect && windowRect.valid()) {
        return windowRect.left + windowRect.width() / 2;
    }
    if (!workArea.valid()) return 0;
    if (!useCustomCenter) {
        return workArea.left + workArea.width() / 2;
    }
    const double scale = static_cast<double>(dpiScale(dpi));
    const int winW = static_cast<int>(std::llround(static_cast<double>(canvasWidthDip) * scale));
    const int workW = workArea.width();
    const double clampedCenter = std::clamp(cardCenter, 0.05, 0.95);
    int targetLeft = static_cast<int>(std::llround(
        static_cast<double>(workArea.left) + static_cast<double>(workW) * clampedCenter - static_cast<double>(winW) * 0.5));
    // 与 Host::position() 对齐：自由浮动卡不钳制，仅侧边吸附/顶边预览钳制到工作区。
    if (clampToWorkArea) {
        const int minLeft = workArea.left - winW / 3;
        const int maxLeft = workArea.right - (winW * 2) / 3;
        if (minLeft <= maxLeft) {
            targetLeft = std::clamp(targetLeft, minLeft, maxLeft);
        }
    }
    return targetLeft + winW / 2;
}

struct ExternalTopDragInput {
    bool locked = false;
    bool hostDragging = false;
    bool hasHostCapture = false;
    bool fileShelfEnabled = false;
    bool sysDragRejected = false;
    bool lbuttonDown = false;
    bool hasCursor = false;
    PixelPoint cursor{};
    uint64_t hostMonitorId = 0;
    uint64_t cursorMonitorId = 0;
    bool hasHostMonitorRect = false;
    PixelRect hostMonitorRect{};
    PixelRect hostWorkArea{};
    bool hasWindowRect = false;
    PixelRect windowRect{};
    double cardCenter = 0.5;
    bool useCustomCenter = false;
    bool clampToWorkArea = true;
    unsigned hostMonitorDpi = 96;
    bool sysDragActive = false;
    bool sysDragImageWindowPresent = false;
    bool floating = false;
};

struct ExternalTopDragResult {
    bool externalTopDrag = false;
    bool nextSysDragActive = false;
    bool nextSysDragRejected = false;
    int hotzoneCenterX = 0;
    PixelRect hotzoneRect{};
};

// 廉价几何预判：只做监视器/光标/几何计算，绝不触碰 FindWindowW 等窗口枚举开销。
// valid=false 表示前置条件不满足，调用方连热区命中检查都不必做。
struct TopHotzoneGeometry {
    bool valid = false;
    int centerX = 0;
    PixelRect rect{};
};

inline TopHotzoneGeometry computeTopHotzone(const ExternalTopDragInput& in) noexcept {
    TopHotzoneGeometry out{};
    if (in.locked || in.hostDragging || in.hasHostCapture || !in.fileShelfEnabled ||
        in.sysDragRejected || !in.hasCursor || !in.hasHostMonitorRect || !in.hostMonitorRect.valid()) {
        return out;
    }

    // 严格限定到主宿主所在显示器，拒绝副屏光标触发主屏顶部热区
    if (in.hostMonitorId == 0 || in.cursorMonitorId == 0 || in.cursorMonitorId != in.hostMonitorId) {
        return out;
    }
    if (!in.hostMonitorRect.contains(in.cursor)) {
        return out;
    }

    const float sc = dpiScale(in.hostMonitorDpi);
    const PixelRect layoutArea = in.hostWorkArea.valid() ? in.hostWorkArea : in.hostMonitorRect;
    const int centerX = computeIslandCenterX(
        layoutArea, in.windowRect, in.hasWindowRect, in.cardCenter, in.useCustomCenter,
        in.hostMonitorDpi, in.clampToWorkArea);
    const int halfW = static_cast<int>(std::lround(kTopHotzoneHalfWidthDip * sc));
    const int zoneH = static_cast<int>(std::lround(kTopHotzoneHeightDip * sc));

    // 热区 Y 带锚定规则（须与主窗口展开 HRGN 及 OLE WindowFromPoint 命中区域重叠）：
    // - 非浮动（Top / 顶部任务栏 / Side 主窗口）：Side 主窗口本身由 Host::position() 放在工作区顶部附近，
    //   取 min(workAreaTop, windowRect.top) 兼顾顶部任务栏窗口顶边与工作区顶边；
    // - 自由浮动（card.floating）：窗口可停在屏幕中部，热区锚定窗口自身顶边，
    //   使热区落在窗口展开后顶部捕获 HRGN（客户区 y 0..120 DIP）内部，而不是甩到屏幕顶部与工作区顶边。
    int bandTop = layoutArea.top;
    if (in.floating) {
        if (in.hasWindowRect && in.windowRect.valid()) {
            bandTop = in.windowRect.top;
        }
    } else if (in.hasWindowRect && in.windowRect.valid()) {
        bandTop = std::min(bandTop, in.windowRect.top);
    }
    // 统一钳制到显示器可视范围，防止窗口被拖到屏幕外导致热区完全不可达。
    bandTop = std::clamp(bandTop, in.hostMonitorRect.top,
                         std::max(in.hostMonitorRect.top, in.hostMonitorRect.bottom - zoneH));
    out.valid = true;
    out.centerX = centerX;
    out.rect = PixelRect{
        centerX - halfW,
        bandTop,
        centerX + halfW,
        bandTop + zoneH
    };
    return out;
}

inline ExternalTopDragResult evaluateExternalTopDrag(const ExternalTopDragInput& in) noexcept {
    ExternalTopDragResult out{};
    if (!in.lbuttonDown) {
        out.nextSysDragActive = false;
        out.nextSysDragRejected = false;
        return out;
    }
    out.nextSysDragActive = in.sysDragActive;
    out.nextSysDragRejected = in.sysDragRejected;

    const TopHotzoneGeometry zone = computeTopHotzone(in);
    if (!zone.valid) {
        return out;
    }
    out.hotzoneCenterX = zone.centerX;
    out.hotzoneRect = zone.rect;

    const int halfW = zone.rect.width() / 2;
    const int dx = in.cursor.x >= zone.centerX ? (in.cursor.x - zone.centerX) : (zone.centerX - in.cursor.x);
    if (in.cursor.y >= zone.rect.top && in.cursor.y <= zone.rect.bottom && dx <= halfW) {
        if (in.sysDragActive || in.sysDragImageWindowPresent) {
            out.nextSysDragActive = true;
            out.externalTopDrag = true;
        }
    }
    return out;
}

struct DragRegionInput {
    float canvasWidthDip = kDefaultCanvasWidthDip;
    float currentFrameWidthDip = 0.f;
    float currentFrameHeightDip = 0.f;
    float currentFramePosYDip = kExpandedShelfTopDip;
    float currentFrameRadiusDip = 20.f;
    float targetCardWidthDip = kExpandedShelfWidthDip;
    float targetCardHeightDip = kExpandedShelfHeightDip;
    float targetCardTopDip = kExpandedShelfTopDip;
    float targetCardRadiusDip = 36.f;
    unsigned dpi = 96;
    int guardPx = 2;
};

inline bool shouldKeepExpandedDragRegion(bool topDragReady, bool shelfDragHover) noexcept {
    return topDragReady || shelfDragHover;
}

inline UnionRegionPx computeDragActiveUnionRegion(const DragRegionInput& in) noexcept {
    const float scale = dpiScale(in.dpi);
    const int guard = std::max(0, in.guardPx);
    const float canvasW = std::max(1.f, in.canvasWidthDip);

    // 主区域：440x120 DIP 顶部捕获区（y=0..120）
    const float catchW = std::min(canvasW, kCatchZoneWidthDip);
    UnionRegionPx out{};
    out.primary.left = static_cast<int>(std::floor((canvasW - catchW) * 0.5f * scale));
    out.primary.right = static_cast<int>(std::ceil((canvasW + catchW) * 0.5f * scale));
    out.primary.top = 0;
    out.primary.bottom = static_cast<int>(std::ceil(kCatchZoneHeightDip * scale));
    out.primary.diameter = static_cast<int>(std::lround(kCatchZoneCornerDip * scale));

    // 次区域：目标展开文件中转站卡片边界（同时包络当前形变帧边界，确保形变与悬停全程绝不收缩）
    const float curW = std::max(0.f, in.currentFrameWidthDip);
    const float curH = std::max(0.f, in.currentFrameHeightDip);
    const float curY = std::max(0.f, in.currentFramePosYDip);
    const float tgtW = std::max(kExpandedShelfWidthDip, in.targetCardWidthDip);
    const float tgtH = std::max(kExpandedShelfHeightDip, in.targetCardHeightDip);
    const float tgtY = std::max(0.f, in.targetCardTopDip);

    const float cardW = std::min(canvasW, std::max(tgtW, curW));
    const float cardTop = std::min(tgtY, curY);
    const float cardBottom = std::max(tgtY + tgtH, curY + curH);
    const float cardHeight = std::max(1.f, cardBottom - cardTop);
    const float cardRadius = std::min(cardHeight * 0.5f, std::max(in.targetCardRadiusDip, in.currentFrameRadiusDip));

    out.hasSecond = true;
    out.secondary.left = static_cast<int>(std::floor((canvasW - cardW) * 0.5f * scale)) - guard;
    out.secondary.right = static_cast<int>(std::ceil((canvasW + cardW) * 0.5f * scale)) + guard;
    out.secondary.top = std::max(0, static_cast<int>(std::floor(cardTop * scale)) - guard);
    out.secondary.bottom = static_cast<int>(std::ceil(cardBottom * scale)) + guard;
    out.secondary.diameter = static_cast<int>(std::lround(cardRadius * 2.f * scale)) + 2 * guard;

    out.boundW = std::max(catchW, cardW);
    out.boundY = 0.f;
    out.boundH = std::max(kCatchZoneHeightDip, cardBottom);
    return out;
}

inline bool needsInputRegionUpdate(bool geomChanged,
                                   bool moving,
                                   bool morphing,
                                   bool dual,
                                   bool regionDual,
                                   bool hiddenStrip,
                                   bool regionStrip,
                                   bool needGlowPad,
                                   bool regionGlow,
                                   bool topDragReady,
                                   bool regionTopDrag,
                                   bool shelfDragHover,
                                   bool regionShelfDragHover,
                                   bool visible,
                                   bool effectiveAnim,
                                   bool dirty) noexcept {
    return geomChanged || moving || moving != morphing || dual != regionDual ||
           hiddenStrip != regionStrip || needGlowPad != regionGlow ||
           topDragReady != regionTopDrag || shelfDragHover != regionShelfDragHover ||
           !visible || (!effectiveAnim && dirty);
}

struct HoverTransitionResult {
    bool stateChanged = false;
    bool emitIpc = false;
    bool ipcHoverValue = false;
    bool shouldExpandTier2 = false;
    bool shouldCollapseTier0 = false;
};

struct DragHoverStateMachine {
    bool shelfDropTargetHover = false;
    bool shelfDragHover = false;
    bool sysDragActive = false;
    bool sysDragRejected = false;
    bool topDragReady = false;
    bool regionTopDrag = false;
    bool regionShelfDragHover = false;

    HoverTransitionResult onDropTargetHover(bool entering,
                                            bool fileShelfEnabled,
                                            bool shelfTilesEmpty) noexcept {
        HoverTransitionResult res{};
        if (entering && !fileShelfEnabled) {
            return res;
        }
        shelfDropTargetHover = entering;
        if (entering == shelfDragHover) {
            return res;
        }
        shelfDragHover = entering;
        res.stateChanged = true;
        res.emitIpc = true;
        res.ipcHoverValue = entering;
        res.shouldExpandTier2 = entering;
        res.shouldCollapseTier0 = !entering && shelfTilesEmpty;
        return res;
    }

    void onDropTargetRejectNonFile() noexcept {
        sysDragRejected = true;
        topDragReady = false;
    }

    HoverTransitionResult onDropCompleted() noexcept {
        HoverTransitionResult res{};
        shelfDropTargetHover = false;
        sysDragActive = false;
        topDragReady = false;
        if (shelfDragHover) {
            shelfDragHover = false;
            res.stateChanged = true;
            res.emitIpc = true;
            res.ipcHoverValue = false;
        }
        return res;
    }

    HoverTransitionResult onGlobalDragEnded(bool shelfTilesEmpty) noexcept {
        HoverTransitionResult res{};
        sysDragActive = false;
        sysDragRejected = false;
        topDragReady = false;
        if (!shelfDropTargetHover && shelfDragHover) {
            shelfDragHover = false;
            res.stateChanged = true;
            res.emitIpc = true;
            res.ipcHoverValue = false;
            res.shouldCollapseTier0 = shelfTilesEmpty;
        }
        return res;
    }
};

} // namespace island::drag_hotzone
