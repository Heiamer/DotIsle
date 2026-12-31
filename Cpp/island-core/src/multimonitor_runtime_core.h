#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace island::mm_runtime {

struct PointPx {
    std::int32_t x = 0;
    std::int32_t y = 0;
    constexpr bool operator==(const PointPx&) const = default;
};

struct RectPx {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;

    constexpr std::int64_t width() const noexcept {
        return static_cast<std::int64_t>(right) - static_cast<std::int64_t>(left);
    }
    constexpr std::int64_t height() const noexcept {
        return static_cast<std::int64_t>(bottom) - static_cast<std::int64_t>(top);
    }
    constexpr bool valid() const noexcept {
        return right > left && bottom > top;
    }
    constexpr std::int64_t area() const noexcept {
        return valid() ? width() * height() : 0;
    }
    constexpr bool contains(PointPx pt) const noexcept {
        return valid() && pt.x >= left && pt.x < right && pt.y >= top && pt.y < bottom;
    }
    constexpr bool containsInclusive(PointPx pt) const noexcept {
        return valid() && pt.x >= left && pt.x <= right && pt.y >= top && pt.y <= bottom;
    }
    constexpr RectPx intersection(const RectPx& other) const noexcept {
        if (!valid() || !other.valid()) return {};
        const std::int32_t l = std::max(left, other.left);
        const std::int32_t t = std::max(top, other.top);
        const std::int32_t r = std::min(right, other.right);
        const std::int32_t b = std::min(bottom, other.bottom);
        if (r <= l || b <= t) return {};
        return {l, t, r, b};
    }
    constexpr std::int64_t intersectionArea(const RectPx& other) const noexcept {
        return intersection(other).area();
    }
    constexpr bool operator==(const RectPx&) const = default;
};

struct MonitorGeometry {
    std::uint64_t id = 0;
    RectPx workArea{};
    RectPx monitorBounds{};
    unsigned dpi = 96;
    bool primary = false;
};

constexpr unsigned sanitizeDpi(unsigned dpi) noexcept {
    if (dpi == 0) return 96u;
    return std::clamp(dpi, 96u, 480u);
}

constexpr double dpiScale(unsigned dpi) noexcept {
    return static_cast<double>(sanitizeDpi(dpi)) / 96.0;
}

// ============================================================================
// 1. 多屏定位防溢出约束（防止向上侵入上方副屏、向侧溢出到左右副屏）
// ============================================================================

constexpr bool hasAdjacentMonitorAbove(
    const RectPx& targetMonitorBounds,
    std::int32_t spanLeft,
    std::int32_t spanRight,
    std::span<const RectPx> allMonitorBounds) noexcept {
    if (!targetMonitorBounds.valid()) return false;
    for (const auto& other : allMonitorBounds) {
        if (!other.valid() || other == targetMonitorBounds) continue;
        // 另一块显示器位于目标显示器上方（bottom <= target.top + 2），且水平投影与窗口区间重叠
        if (other.bottom <= targetMonitorBounds.top + 2 &&
            other.right > spanLeft && other.left < spanRight) {
            return true;
        }
    }
    return false;
}

struct IslandPlacementRequest {
    RectPx workArea{};
    RectPx monitorBounds{};
    unsigned dpi = 96;
    bool floating = false;
    bool useCustomX = false;
    double center = 0.5;
    double topFraction = 0.0;
    double gap = 3.0;
    double canvasWidth = 840.0;
    double canvasHeight = 260.0;
    double topOffset = 14.0;
};

inline RectPx computeConstrainedIslandPlacement(
    const IslandPlacementRequest& req,
    std::span<const RectPx> allMonitorBounds = {}) noexcept {
    if (!req.workArea.valid()) return {};
    const RectPx monBounds = req.monitorBounds.valid() ? req.monitorBounds : req.workArea;
    const double scale = dpiScale(req.dpi);
    const std::int64_t workW = req.workArea.width();
    const std::int64_t workH = req.workArea.height();

    const std::int64_t rawW = std::max<std::int64_t>(1, std::llround(req.canvasWidth * scale));
    const std::int64_t rawH = std::max<std::int64_t>(1, std::llround(req.canvasHeight * scale));
    // 严格防止窄屏或高 DPI（150%/200%）下画布超出单屏工作区而向侧溢出到相邻显示器
    const std::int64_t width = std::min(workW, rawW);
    const std::int64_t height = std::min(workH, rawH);

    const double centerRatio = req.floating
        ? std::clamp(req.center, 0.0, 1.0)
        : (req.useCustomX ? std::clamp(req.center, 0.05, 0.95) : 0.5);
    const std::int64_t rawLeft = static_cast<std::int64_t>(req.workArea.left) +
        std::llround(static_cast<double>(workW) * centerRatio - static_cast<double>(width) * 0.5);
    const std::int64_t maxLeft = std::max<std::int64_t>(req.workArea.left, static_cast<std::int64_t>(req.workArea.right) - width);
    const std::int64_t left = std::clamp<std::int64_t>(rawLeft, req.workArea.left, maxLeft);
    const std::int64_t right = left + width;

    std::int64_t upper = 0;
    if (req.floating) {
        const double frac = std::clamp(req.topFraction, 0.0, 1.0);
        const std::int64_t rawTop = static_cast<std::int64_t>(req.workArea.top) +
            std::llround((static_cast<double>(workH) - 40.0 * scale) * frac - 24.0 * scale);
        const std::int64_t maxTop = std::max<std::int64_t>(req.workArea.top, static_cast<std::int64_t>(req.workArea.bottom) - height);
        upper = std::clamp<std::int64_t>(rawTop, req.workArea.top, maxTop);
    } else {
        const std::int64_t rawTop = static_cast<std::int64_t>(req.workArea.top) +
            std::llround((req.gap - req.topOffset) * scale);
        const bool neighborAbove = hasAdjacentMonitorAbove(
            monBounds,
            static_cast<std::int32_t>(left),
            static_cast<std::int32_t>(right),
            allMonitorBounds);
        // 若存在正上方相邻显示器，禁止窗口顶边越过本屏上界侵入上方显示器；
        // 无上方相邻显示器时保持原有透明边距偏移（不改变单屏视觉位置）。
        const std::int64_t minTop = neighborAbove
            ? static_cast<std::int64_t>(monBounds.top)
            : (static_cast<std::int64_t>(req.workArea.top) - std::llround(req.topOffset * scale));
        const std::int64_t maxTop = std::max<std::int64_t>(minTop, static_cast<std::int64_t>(req.workArea.bottom) - height);
        upper = std::clamp<std::int64_t>(rawTop, minTop, maxTop);
    }

    return RectPx{
        static_cast<std::int32_t>(left),
        static_cast<std::int32_t>(upper),
        static_cast<std::int32_t>(right),
        static_cast<std::int32_t>(upper + height),
    };
}

// ============================================================================
// 2. 桌面小组件 Per-Monitor DPI 缩放与显示器热插拔防屏外夹紧
// ============================================================================

inline float computeWidgetEffectiveScale(double userScale, unsigned monitorDpi) noexcept {
    const double clampedUser = std::clamp(userScale, 0.75, 2.0);
    return static_cast<float>(clampedUser * dpiScale(monitorDpi));
}

inline RectPx clampWindowRectToMonitors(
    const RectPx& desired,
    std::span<const MonitorGeometry> monitors,
    bool centerIfOffscreen = false) noexcept {
    if (!desired.valid() || monitors.empty()) return desired;

    const std::int64_t w = desired.width();
    const std::int64_t h = desired.height();

    // 1. 优先寻找最大可见相交面积的显示器；若窗口已有显著部分（或标题栏中心）落在某屏工作区内，则夹紧到该屏。
    const MonitorGeometry* bestOverlap = nullptr;
    std::int64_t bestOverlapArea = 0;
    const MonitorGeometry* primaryMon = nullptr;
    for (const auto& m : monitors) {
        if (!m.workArea.valid()) continue;
        if (m.primary && !primaryMon) primaryMon = &m;
        const std::int64_t inter = desired.intersectionArea(m.workArea);
        if (inter > bestOverlapArea) {
            bestOverlapArea = inter;
            bestOverlap = &m;
        }
    }
    if (!primaryMon) {
        for (const auto& m : monitors) {
            if (m.workArea.valid()) {
                primaryMon = &m;
                break;
            }
        }
    }
    if (!primaryMon) return desired;

    const bool completelyOffscreen = (bestOverlap == nullptr || bestOverlapArea == 0);
    const MonitorGeometry& target = completelyOffscreen ? *primaryMon : *bestOverlap;
    const RectPx& wa = target.workArea;
    const std::int64_t waW = wa.width();
    const std::int64_t waH = wa.height();
    const std::int64_t clampedW = std::min(w, waW);
    const std::int64_t clampedH = std::min(h, waH);

    if (completelyOffscreen && centerIfOffscreen) {
        const std::int64_t cx = static_cast<std::int64_t>(wa.left) + (waW - clampedW) / 2;
        const std::int64_t cy = static_cast<std::int64_t>(wa.top) + (waH - clampedH) / 2;
        return {
            static_cast<std::int32_t>(cx),
            static_cast<std::int32_t>(cy),
            static_cast<std::int32_t>(cx + clampedW),
            static_cast<std::int32_t>(cy + clampedH),
        };
    }

    const std::int64_t maxX = std::max<std::int64_t>(wa.left, static_cast<std::int64_t>(wa.right) - clampedW);
    const std::int64_t maxY = std::max<std::int64_t>(wa.top, static_cast<std::int64_t>(wa.bottom) - clampedH);
    const std::int64_t x = std::clamp<std::int64_t>(desired.left, wa.left, maxX);
    const std::int64_t y = std::clamp<std::int64_t>(desired.top, wa.top, maxY);
    return {
        static_cast<std::int32_t>(x),
        static_cast<std::int32_t>(y),
        static_cast<std::int32_t>(x + clampedW),
        static_cast<std::int32_t>(y + clampedH),
    };
}

// ============================================================================
// 3. 多屏任务栏归属、方向（水平/垂直）与自动隐藏精确分类
// ============================================================================

enum class TaskbarEdge : std::uint8_t {
    None = 0,
    Bottom,
    Top,
    Left,
    Right,
};

constexpr bool isVerticalTaskbar(TaskbarEdge edge) noexcept {
    return edge == TaskbarEdge::Left || edge == TaskbarEdge::Right;
}

constexpr bool isHorizontalTaskbar(TaskbarEdge edge) noexcept {
    return edge == TaskbarEdge::Bottom || edge == TaskbarEdge::Top;
}

struct TaskbarOwnership {
    bool belongsToTarget = false;
    TaskbarEdge edge = TaskbarEdge::None;
    bool isRevealStrip = false;
    bool hostEligible = false; ///< 仅当归属目标屏、水平方向且未自动隐藏收起时为 true
};

/// 强类型任务栏岛放置结果，区分空间不足避让与宿主形态不支持/创建失败，杜绝双岛黑洞。
enum class TaskbarPlacementStatus : std::uint8_t {
    Mounted = 0,       ///< 任务栏岛已正常挂载并就绪
    SpaceHidden,       ///< 可用空白区不足（TaskbarSpaceTier::Hidden）主动暂隐避让图标
    UnsupportedHost,   ///< 无任务栏副屏、左/右垂直任务栏或自动隐藏收起条
    CreateFailed,      ///< 窗口或渲染资源创建失败
};

/// 判断给定任务栏探测结果是否具备水平可见任务栏宿主条件。
constexpr bool isTaskbarHostSupported(bool hasProbe, TaskbarEdge edge, bool isRevealStrip) noexcept {
    return hasProbe && isHorizontalTaskbar(edge) && !isRevealStrip;
}

/// 主岛在任务栏模式下的回退显示判定输入。
struct MainIslandTaskbarFallbackInput {
    bool shelfForceShow = false;
    bool snapPreviewTop = false;
    bool taskbarModeEnabled = false;
    bool isNoticeCard = false;
    TaskbarPlacementStatus placementStatus = TaskbarPlacementStatus::UnsupportedHost;
    bool taskbarFullscreenSuppressed = false;
    bool taskbarIdleHidden = false;
};

/// 判断顶部主岛是否应因任务栏模式而隐藏：
/// 仅当任务栏岛已挂载、空间不足主动避让或处于合法全屏抑制/空闲隐藏时压制主岛；
/// 当任务栏宿主不受支持（无任务栏/垂直任务栏/自动隐藏收起态）或创建失败时，允许顶部主岛接管显示。
constexpr bool shouldHideMainIslandForTaskbar(const MainIslandTaskbarFallbackInput& in) noexcept {
    if (in.shelfForceShow || in.snapPreviewTop || !in.taskbarModeEnabled || in.isNoticeCard) {
        return false;
    }
    if (in.taskbarFullscreenSuppressed || in.taskbarIdleHidden) {
        return true;
    }
    return in.placementStatus == TaskbarPlacementStatus::Mounted ||
           in.placementStatus == TaskbarPlacementStatus::SpaceHidden;
}

/// 判定 WM_SETTINGCHANGE 的 lParam 字符串是否为 Windows 11 任务栏布局变更广播。
constexpr bool isTaskbarLayoutSettingChange(std::wstring_view settingName) noexcept {
    return settingName == L"TraySettings";
}

namespace detail {

struct SingleMonitorMatch {
    bool matched = false;
    bool interior = false;
    bool revealStrip = false;
    TaskbarEdge edge = TaskbarEdge::None;
    std::int64_t spanOverlap = 0;
    std::int64_t edgeDistance = std::numeric_limits<std::int64_t>::max();
};

constexpr SingleMonitorMatch matchTaskbarAgainstMonitor(
    const RectPx& tb,
    const RectPx& mon,
    bool autoHideEnabled) noexcept {
    SingleMonitorMatch out{};
    if (!tb.valid() || !mon.valid()) return out;

    const std::int64_t tbW = tb.width();
    const std::int64_t tbH = tb.height();
    const bool horizontal = (tbW >= tbH);
    constexpr std::int64_t kEdgeTol = 2;
    constexpr std::int64_t kRevealMaxPx = 4;

    if (horizontal) {
        const std::int64_t overlapX = std::min<std::int64_t>(tb.right, mon.right) - std::max<std::int64_t>(tb.left, mon.left);
        if (overlapX * 2 < tbW) return out; // 水平跨度须至少覆盖任务栏一半以上
        out.spanOverlap = overlapX;

        const std::int64_t interH = std::min<std::int64_t>(tb.bottom, mon.bottom) - std::max<std::int64_t>(tb.top, mon.top);

        // 1) 可见主体完全位于本屏内部（容差 2px）
        if (tb.top >= mon.top - kEdgeTol && tb.bottom <= mon.bottom + kEdgeTol && interH > kRevealMaxPx) {
            const std::int64_t distTop = std::abs(static_cast<std::int64_t>(tb.top) - static_cast<std::int64_t>(mon.top));
            const std::int64_t distBot = std::abs(static_cast<std::int64_t>(tb.bottom) - static_cast<std::int64_t>(mon.bottom));
            out.matched = true;
            out.interior = true;
            out.revealStrip = false;
            out.edge = (distTop < distBot) ? TaskbarEdge::Top : TaskbarEdge::Bottom;
            out.edgeDistance = std::min(distTop, distBot);
            return out;
        }

        // 2) 自动隐藏收起态：主体向屏外滑出（甚至伸入相邻显示器），在本屏边界仅留 <= 4px 露出条（或紧贴屏边）
        if (autoHideEnabled) {
            // 底部自动隐藏：tb.top 贴近 mon.bottom（mon.bottom - 4 .. mon.bottom + 2），tb.bottom 伸出到 mon.bottom 下方
            if (tb.top >= mon.bottom - kRevealMaxPx && tb.top <= mon.bottom + kEdgeTol && tb.bottom > mon.bottom + kEdgeTol) {
                out.matched = true;
                out.interior = false;
                out.revealStrip = true;
                out.edge = TaskbarEdge::Bottom;
                out.edgeDistance = std::abs(static_cast<std::int64_t>(tb.top) - static_cast<std::int64_t>(mon.bottom));
                return out;
            }
            // 顶部自动隐藏：tb.bottom 贴近 mon.top（mon.top - 2 .. mon.top + 4），tb.top 伸出到 mon.top 上方
            if (tb.bottom <= mon.top + kRevealMaxPx && tb.bottom >= mon.top - kEdgeTol && tb.top < mon.top - kEdgeTol) {
                out.matched = true;
                out.interior = false;
                out.revealStrip = true;
                out.edge = TaskbarEdge::Top;
                out.edgeDistance = std::abs(static_cast<std::int64_t>(tb.bottom) - static_cast<std::int64_t>(mon.top));
                return out;
            }
            // 某些版本 Windows 自动隐藏时直接把任务栏压缩为 <= 4px 细条留在屏内
            if (interH > 0 && interH <= kRevealMaxPx && tb.top >= mon.top - kEdgeTol && tb.bottom <= mon.bottom + kEdgeTol) {
                const std::int64_t distTop = std::abs(static_cast<std::int64_t>(tb.top) - static_cast<std::int64_t>(mon.top));
                const std::int64_t distBot = std::abs(static_cast<std::int64_t>(tb.bottom) - static_cast<std::int64_t>(mon.bottom));
                out.matched = true;
                out.interior = true;
                out.revealStrip = true;
                out.edge = (distTop < distBot) ? TaskbarEdge::Top : TaskbarEdge::Bottom;
                out.edgeDistance = std::min(distTop, distBot);
                return out;
            }
        }
        return out;
    }

    // 垂直任务栏（height > width）
    const std::int64_t overlapY = std::min<std::int64_t>(tb.bottom, mon.bottom) - std::max<std::int64_t>(tb.top, mon.top);
    if (overlapY * 2 < tbH) return out;
    out.spanOverlap = overlapY;

    const std::int64_t interW = std::min<std::int64_t>(tb.right, mon.right) - std::max<std::int64_t>(tb.left, mon.left);
    if (tb.left >= mon.left - kEdgeTol && tb.right <= mon.right + kEdgeTol && interW > kRevealMaxPx) {
        const std::int64_t distLeft = std::abs(static_cast<std::int64_t>(tb.left) - static_cast<std::int64_t>(mon.left));
        const std::int64_t distRight = std::abs(static_cast<std::int64_t>(tb.right) - static_cast<std::int64_t>(mon.right));
        out.matched = true;
        out.interior = true;
        out.revealStrip = false;
        out.edge = (distLeft < distRight) ? TaskbarEdge::Left : TaskbarEdge::Right;
        out.edgeDistance = std::min(distLeft, distRight);
        return out;
    }

    if (autoHideEnabled) {
        if (tb.right <= mon.left + kRevealMaxPx && tb.right >= mon.left - kEdgeTol && tb.left < mon.left - kEdgeTol) {
            out.matched = true;
            out.interior = false;
            out.revealStrip = true;
            out.edge = TaskbarEdge::Left;
            out.edgeDistance = std::abs(static_cast<std::int64_t>(tb.right) - static_cast<std::int64_t>(mon.left));
            return out;
        }
        if (tb.left >= mon.right - kRevealMaxPx && tb.left <= mon.right + kEdgeTol && tb.right > mon.right + kEdgeTol) {
            out.matched = true;
            out.interior = false;
            out.revealStrip = true;
            out.edge = TaskbarEdge::Right;
            out.edgeDistance = std::abs(static_cast<std::int64_t>(tb.left) - static_cast<std::int64_t>(mon.right));
            return out;
        }
        if (interW > 0 && interW <= kRevealMaxPx && tb.left >= mon.left - kEdgeTol && tb.right <= mon.right + kEdgeTol) {
            const std::int64_t distLeft = std::abs(static_cast<std::int64_t>(tb.left) - static_cast<std::int64_t>(mon.left));
            const std::int64_t distRight = std::abs(static_cast<std::int64_t>(tb.right) - static_cast<std::int64_t>(mon.right));
            out.matched = true;
            out.interior = true;
            out.revealStrip = true;
            out.edge = (distLeft < distRight) ? TaskbarEdge::Left : TaskbarEdge::Right;
            out.edgeDistance = std::min(distLeft, distRight);
            return out;
        }
    }
    return out;
}

} // namespace detail

/// 判定候选任务栏矩形是否真正归属于 targetMonitorRect，防止自动隐藏任务栏主体滑入邻屏时造成归属错乱或幽灵遮挡。
inline TaskbarOwnership classifyTaskbarOnMonitor(
    const RectPx& taskbarRect,
    const RectPx& targetMonitorRect,
    std::span<const RectPx> allMonitorRects,
    bool autoHideEnabled) noexcept {
    TaskbarOwnership result{};
    if (!taskbarRect.valid() || !targetMonitorRect.valid()) return result;

    // 先检查是否有其他显示器以“自动隐藏露出条”方式声明该任务栏（例如上屏底部自动隐藏任务栏向下伸出 46px 进入下屏顶部）：
    // 若任务栏在某屏 A 呈 revealStrip（主体跨过 A 与 B 的公共边界），它真正属于 A，绝不能误归属给 B！
    const auto targetMatch = detail::matchTaskbarAgainstMonitor(taskbarRect, targetMonitorRect, autoHideEnabled);
    if (!targetMatch.matched) {
        return result;
    }

    if (autoHideEnabled && targetMatch.interior && !targetMatch.revealStrip) {
        for (const auto& other : allMonitorRects) {
            if (!other.valid() || other == targetMonitorRect) continue;
            const auto otherMatch = detail::matchTaskbarAgainstMonitor(taskbarRect, other, true);
            if (otherMatch.matched && otherMatch.revealStrip && !otherMatch.interior &&
                taskbarRect.intersectionArea(other) > 0) {
                // 该任务栏其实是相邻显示器 other 的自动隐藏伸出主体（在 other 内留有露出条），不属于 targetMonitorRect
                return result;
            }
        }
    }

    // 若同时与多屏匹配（例如极窄边界容差），选取边界距离更小、重叠更长者
    for (const auto& other : allMonitorRects) {
        if (!other.valid() || other == targetMonitorRect) continue;
        const auto otherMatch = detail::matchTaskbarAgainstMonitor(taskbarRect, other, autoHideEnabled);
        if (!otherMatch.matched) continue;
        if (targetMatch.revealStrip && !targetMatch.interior &&
            taskbarRect.intersectionArea(targetMonitorRect) == 0 &&
            otherMatch.interior && !otherMatch.revealStrip) {
            return result;
        }
        if (otherMatch.edgeDistance < targetMatch.edgeDistance ||
            (otherMatch.edgeDistance == targetMatch.edgeDistance && otherMatch.spanOverlap > targetMatch.spanOverlap)) {
            return result;
        }
    }

    result.belongsToTarget = true;
    result.edge = targetMatch.edge;
    result.isRevealStrip = targetMatch.revealStrip;
    result.hostEligible = isHorizontalTaskbar(result.edge) && !result.isRevealStrip;
    return result;
}

// ============================================================================
// 4. 负坐标安全的跨屏拖拽吸附检测（主岛 / 侧边 / 任务栏统一复用）
// ============================================================================

struct DragSnapInput {
    PointPx cursor{};
    RectPx monitorBounds{};
    RectPx workArea{};
    unsigned monitorDpi = 96;
    bool hasTaskbar = false;
    RectPx taskbarRect{};
    TaskbarEdge taskbarEdge = TaskbarEdge::None;
    bool taskbarRevealStrip = false;
    double edgeZoneDip = 64.0;
    double taskbarSnapBufferDip = 56.0;
    bool draggingFromTopTaskbar = false;     ///< 当前正在顶部水平任务栏胶囊内部拖动
    double topTaskbarDetachBufferDip = 56.0; ///< 顶部任务栏垂直向下拉离脱离阈值（默认与任务栏热区对齐）
};

struct DragSnapResult {
    bool valid = false;
    bool nearLeft = false;
    bool nearRight = false;
    bool nearTop = false;
    bool nearTaskbar = false;
    double taskbarPosPct = 50.0;
    double topXRatio = 0.5;
    double sideYRatio = 0.45;
};

inline DragSnapResult evaluateDragSnap(const DragSnapInput& in) noexcept {
    DragSnapResult out{};
    if (!in.monitorBounds.valid() || !in.workArea.valid()) return out;
    // 光标必须落入当前目标显示器范围内，彻底杜绝负坐标跨屏时的有符号差值误判
    if (!in.monitorBounds.containsInclusive(in.cursor)) return out;

    const double scale = dpiScale(in.monitorDpi);
    const std::int64_t edgePx = std::max<std::int64_t>(1, std::llround(in.edgeZoneDip * scale));
    const std::int64_t tbBufPx = std::max<std::int64_t>(1, std::llround(in.taskbarSnapBufferDip * scale));

    const std::int64_t workW = std::max<std::int64_t>(1, in.workArea.width());
    const std::int64_t workH = std::max<std::int64_t>(1, in.workArea.height());

    out.valid = true;
    out.topXRatio = std::clamp(
        static_cast<double>(static_cast<std::int64_t>(in.cursor.x) - static_cast<std::int64_t>(in.workArea.left)) /
            static_cast<double>(workW),
        0.12, 0.88);
    out.sideYRatio = std::clamp(
        (static_cast<double>(static_cast<std::int64_t>(in.cursor.y) - static_cast<std::int64_t>(in.workArea.top)) - 84.0 * scale) /
            static_cast<double>(workH),
        0.0, 1.0);

    // 边界距离检测：严格验证光标在目标显示器内，且在 [work.edge, work.edge + edgePx) 或显示器贴边区
    const std::int64_t distLeft = static_cast<std::int64_t>(in.cursor.x) - static_cast<std::int64_t>(in.workArea.left);
    const std::int64_t distRight = static_cast<std::int64_t>(in.workArea.right) - static_cast<std::int64_t>(in.cursor.x);
    const std::int64_t distTop = static_cast<std::int64_t>(in.cursor.y) - static_cast<std::int64_t>(in.workArea.top);

    out.nearLeft = (in.cursor.x >= in.monitorBounds.left) && (distLeft < edgePx);
    out.nearRight = (in.cursor.x <= in.monitorBounds.right) && (distRight < edgePx);
    out.nearTop = (in.cursor.y >= in.monitorBounds.top) && (distTop < edgePx);

    // 水平任务栏吸附：同时放行底部与顶部水平任务栏（仍严格拒绝垂直任务栏、自动隐藏收起条与无任务栏屏）。
    if (in.hasTaskbar &&
        in.taskbarRect.valid() &&
        isHorizontalTaskbar(in.taskbarEdge) &&
        !in.taskbarRevealStrip) {
        std::int64_t snapTop = 0;
        std::int64_t snapBottom = 0;
        if (in.taskbarEdge == TaskbarEdge::Bottom) {
            snapTop = static_cast<std::int64_t>(in.taskbarRect.top) - tbBufPx;
            snapBottom = static_cast<std::int64_t>(in.monitorBounds.bottom) + 8;
        } else {
            snapTop = static_cast<std::int64_t>(in.monitorBounds.top) - 8;
            snapBottom = static_cast<std::int64_t>(in.taskbarRect.bottom) + tbBufPx;
        }
        if (static_cast<std::int64_t>(in.cursor.y) >= snapTop &&
            static_cast<std::int64_t>(in.cursor.y) <= snapBottom &&
            in.cursor.x >= in.taskbarRect.left &&
            in.cursor.x <= in.taskbarRect.right) {
            const double tbW = std::max(1.0, static_cast<double>(in.taskbarRect.width()));
            out.nearTaskbar = true;
            if (in.taskbarEdge == TaskbarEdge::Top) {
                out.nearTop = false;
            }
            out.taskbarPosPct = std::clamp(
                static_cast<double>(static_cast<std::int64_t>(in.cursor.x) - static_cast<std::int64_t>(in.taskbarRect.left)) / tbW * 100.0,
                0.0, 100.0);
        }

        // 顶部水平任务栏内水平拖动微调防误脱离仲裁：
        // 在脱离阈值内抑制 nearTop，仅当光标明确垂直向下拉离顶部任务栏超过脱离阈值后才允许切回顶部主岛。
        if (in.draggingFromTopTaskbar && in.taskbarEdge == TaskbarEdge::Top) {
            const std::int64_t detachPx = std::max<std::int64_t>(
                tbBufPx, std::llround(std::max(0.0, in.topTaskbarDetachBufferDip) * scale));
            const std::int64_t detachThresholdY = static_cast<std::int64_t>(in.taskbarRect.bottom) + detachPx;
            if (static_cast<std::int64_t>(in.cursor.y) <= detachThresholdY) {
                out.nearTop = false;
            } else {
                out.nearTaskbar = false;
                out.nearTop = static_cast<std::int64_t>(in.cursor.y) <= (detachThresholdY + edgePx);
            }
        }
    }

    return out;
}

/// 侧边停靠跨屏拖拽 Y 轴实时工作区与 DPI 钳位计算（纯 C++23，负坐标与混合 DPI 安全）。
struct SideDockDragClampInput {
    std::int32_t cursorY = 0;
    std::int32_t dragDownY = 0;
    std::int32_t dragStartWinY = 0;
    RectPx workArea{};
    unsigned monitorDpi = 96;
    double capsuleHeightDp = 168.0;
    double lockedCapYDp = 16.0;
    double safeMarginDp = 16.0;
};

struct SideDockDragClampResult {
    bool valid = false;
    std::int32_t clampedWinY = 0;
    double liveYRatio = 0.0;
};

inline SideDockDragClampResult computeSideDockDragClamp(const SideDockDragClampInput& in) noexcept {
    SideDockDragClampResult out{};
    if (!in.workArea.valid()) return out;
    const double scale = dpiScale(in.monitorDpi);
    const double safePx = std::max(0.0, in.safeMarginDp) * scale;
    const double capHPx = std::max(1.0, in.capsuleHeightDp) * scale;
    const double capOffPx = in.lockedCapYDp * scale;
    const double minCapTop = static_cast<double>(in.workArea.top) + safePx;
    const double maxCapTop = std::max(minCapTop, static_cast<double>(in.workArea.bottom) - capHPx - safePx);
    const std::int64_t minWinY = std::llround(minCapTop - capOffPx);
    const std::int64_t maxWinY = std::llround(maxCapTop - capOffPx);
    const std::int64_t desiredWinY = static_cast<std::int64_t>(in.dragStartWinY) +
        (static_cast<std::int64_t>(in.cursorY) - static_cast<std::int64_t>(in.dragDownY));
    const std::int64_t clampedWinY = std::clamp<std::int64_t>(desiredWinY, minWinY, maxWinY);
    const double curCapTop = static_cast<double>(clampedWinY) + capOffPx;
    out.valid = true;
    out.clampedWinY = static_cast<std::int32_t>(clampedWinY);
    out.liveYRatio = (maxCapTop > minCapTop)
        ? std::clamp((curCapTop - minCapTop) / (maxCapTop - minCapTop), 0.0, 1.0)
        : 0.0;
    return out;
}

/// 跨屏拖拽停靠命令负载编码与解析（向后兼容旧版无 display 负载，如 L"Left" / L"Right" / L""）。
struct DockCommandPayload {
    std::wstring primaryValue;
    std::wstring targetDisplayId;
};

inline constexpr std::wstring_view kDockDisplayDelimiter = L"|display=";

inline std::wstring encodeDockCommandPayload(std::wstring_view primaryValue, std::wstring_view targetDisplayId) {
    if (targetDisplayId.empty()) {
        return std::wstring(primaryValue);
    }
    std::wstring out;
    out.reserve(primaryValue.size() + kDockDisplayDelimiter.size() + targetDisplayId.size());
    out.append(primaryValue);
    out.append(kDockDisplayDelimiter);
    out.append(targetDisplayId);
    return out;
}

inline DockCommandPayload parseDockCommandPayload(std::wstring_view payload) {
    DockCommandPayload out{};
    const auto pos = payload.find(kDockDisplayDelimiter);
    if (pos == std::wstring_view::npos) {
        out.primaryValue = std::wstring(payload);
        return out;
    }
    out.primaryValue = std::wstring(payload.substr(0, pos));
    out.targetDisplayId = std::wstring(payload.substr(pos + kDockDisplayDelimiter.size()));
    return out;
}

/// 副屏窗口 DPI 变更重建判定（结合已构建 DPI 与 WM_DPICHANGED 脏标记）。
constexpr bool shouldRebuildSecondaryForDpi(unsigned builtDpi, unsigned targetDpi, bool dpiDirty) noexcept {
    return dpiDirty || sanitizeDpi(builtDpi) != sanitizeDpi(targetDpi);
}

/// 多触发窗 WinEvent 钩子池去重与增删差异规划（按 (pid, tid) 索引）。
struct HookTargetKey {
    std::uint32_t pid = 0;
    std::uint32_t tid = 0;
    constexpr bool operator==(const HookTargetKey&) const = default;
    constexpr auto operator<=>(const HookTargetKey&) const = default;
};

struct HookTargetDescriptor {
    std::uint64_t hwnd = 0;
    std::uint32_t pid = 0;
    std::uint32_t tid = 0;
};

struct HookPoolDiff {
    std::vector<HookTargetKey> toAdd;
    std::vector<HookTargetKey> toRemove;
    std::vector<std::uint64_t> watchedHwnds;
};

inline HookPoolDiff planFullscreenHookPoolDiff(
    std::span<const HookTargetDescriptor> desiredTargets,
    std::span<const HookTargetKey> currentKeys,
    std::uint32_t selfPid) {
    HookPoolDiff diff{};
    std::vector<HookTargetKey> desiredKeys;
    desiredKeys.reserve(desiredTargets.size());
    diff.watchedHwnds.reserve(desiredTargets.size());

    for (const auto& t : desiredTargets) {
        if (t.hwnd == 0 || t.pid == 0 || t.tid == 0 || t.pid == selfPid) continue;
        if (std::find(diff.watchedHwnds.begin(), diff.watchedHwnds.end(), t.hwnd) == diff.watchedHwnds.end()) {
            diff.watchedHwnds.push_back(t.hwnd);
        }
        const HookTargetKey key{t.pid, t.tid};
        if (std::find(desiredKeys.begin(), desiredKeys.end(), key) == desiredKeys.end()) {
            desiredKeys.push_back(key);
        }
    }

    for (const auto& key : desiredKeys) {
        if (std::find(currentKeys.begin(), currentKeys.end(), key) == currentKeys.end()) {
            diff.toAdd.push_back(key);
        }
    }
    for (const auto& key : currentKeys) {
        if (std::find(desiredKeys.begin(), desiredKeys.end(), key) == desiredKeys.end()) {
            diff.toRemove.push_back(key);
        }
    }
    return diff;
}

// ============================================================================
// 5. 副屏全屏 Z-Order 纯判定器（DWM Cloak + 悬浮层穿透 + 2px 扩展帧容差）
// ============================================================================

struct ZOrderWindowInfo {
    std::uint64_t handle = 0;
    std::uint64_t monitorId = 0;
    bool visible = false;
    bool minimized = false;
    bool cloaked = false;
    bool isSelfProcess = false;
    bool isShellOrSystem = false;
    bool isTopmost = false;
    bool isToolWindow = false;
    bool isTransparent = false;
    bool isNoActivate = false;
    bool isOwned = false;
    bool captionedMaximized = false;
    bool zoomed = false;
    RectPx frameBounds{};
    RectPx clientBounds{};
};

constexpr bool rectCoversMonitor(const RectPx& rect, const RectPx& monitor, std::int32_t tolerancePx = 2) noexcept {
    if (!rect.valid() || !monitor.valid()) return false;
    const std::int32_t tol = tolerancePx < 0 ? 0 : tolerancePx;
    return rect.left <= monitor.left + tol &&
           rect.top <= monitor.top + tol &&
           rect.right >= monitor.right - tol &&
           rect.bottom >= monitor.bottom - tol;
}

constexpr bool isZOrderWindowFullscreen(
    const ZOrderWindowInfo& win,
    std::uint64_t targetMonitorId,
    const RectPx& monitorBounds,
    std::int32_t tolerancePx = 2) noexcept {
    if (win.handle == 0 || !win.visible || win.minimized || win.cloaked) return false;
    if (win.isSelfProcess || win.isShellOrSystem || win.captionedMaximized) return false;
    if (targetMonitorId != 0 && win.monitorId != targetMonitorId) return false;
    // 优先使用 DWM 扩展帧边界（带 2px 容差，消除 125%/150% 混合 DPI 取整误差）；
    // 同时兼容无边框应用 clientBounds 完整覆盖显示器的场景。
    if (rectCoversMonitor(win.frameBounds, monitorBounds, tolerancePx)) return true;
    if (rectCoversMonitor(win.clientBounds, monitorBounds, tolerancePx)) return true;
    return false;
}

constexpr bool isZOrderBlockingNormalWindow(
    const ZOrderWindowInfo& win,
    std::uint64_t targetMonitorId,
    const RectPx& monitorBounds) noexcept {
    if (win.handle == 0 || !win.visible || win.minimized || win.cloaked) return false;
    if (win.isSelfProcess || win.isShellOrSystem) return false;
    if (targetMonitorId != 0 && win.monitorId != targetMonitorId) return false;
    // 置顶悬浮层（PiP、Discord/Game Bar、输入法/歌词浮层、无焦点/透明/工具/子弹出窗）绝不阻断下层全屏检测
    if (win.isTopmost || win.isToolWindow || win.isTransparent || win.isNoActivate || win.isOwned) {
        return false;
    }
    if (win.zoomed || win.captionedMaximized) return true;
    const std::int64_t monArea = monitorBounds.area();
    if (monArea <= 0) return false;
    const std::int64_t visibleArea = win.frameBounds.intersectionArea(monitorBounds);
    // 仅当普通非置顶应用窗口真正覆盖目标显示器 >= 50% 面积时，才认定其遮挡了后方的全屏窗口并终止 Z 序扫描
    return visibleArea * 2 >= monArea;
}

inline std::optional<ZOrderWindowInfo> findMonitorFullscreenZOrderTrigger(
    std::uint64_t targetMonitorId,
    const RectPx& monitorBounds,
    const std::optional<ZOrderWindowInfo>& foreground,
    std::span<const ZOrderWindowInfo> zOrderTopToBottom,
    std::int32_t tolerancePx = 2) noexcept {
    if (!monitorBounds.valid()) return std::nullopt;
    if (foreground.has_value() &&
        isZOrderWindowFullscreen(*foreground, targetMonitorId, monitorBounds, tolerancePx)) {
        return *foreground;
    }
    for (const auto& win : zOrderTopToBottom) {
        if (!win.visible || win.minimized || win.cloaked) continue;
        if (targetMonitorId != 0 && win.monitorId != targetMonitorId) continue;
        if (isZOrderWindowFullscreen(win, targetMonitorId, monitorBounds, tolerancePx)) {
            return win;
        }
        if (isZOrderBlockingNormalWindow(win, targetMonitorId, monitorBounds)) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

inline bool evaluateMonitorFullscreenZOrder(
    std::uint64_t targetMonitorId,
    const RectPx& monitorBounds,
    const std::optional<ZOrderWindowInfo>& foreground,
    std::span<const ZOrderWindowInfo> zOrderTopToBottom,
    std::int32_t tolerancePx = 2) noexcept {
    return findMonitorFullscreenZOrderTrigger(
               targetMonitorId, monitorBounds, foreground, zOrderTopToBottom, tolerancePx)
        .has_value();
}

// ============================================================================
// 6. 每屏可见性、媒体轮询与渲染节拍状态机（防主屏全屏导致可见副屏冻结）
// ============================================================================

struct RuntimePacingInput {
    bool manualHidden = false;
    bool sessionPaused = false;
    bool cardEnabled = true;
    bool stripMode = false;
    bool sideStripMode = false;
    bool primaryFullscreenSuppressed = false;
    bool prevPrimaryFullscreenSuppressed = false;
    bool multiMonitorEnabled = false;
    bool perMonitorFullscreenHide = true;
    std::size_t visibleSecondaryCount = 0;
    bool mainIslandVisible = false;
    bool sideDockShown = false;
    bool taskbarShown = false;
    // 副屏活跃动效特征（用于在主屏暂停期间为可见副屏维持准确节拍）
    bool secondaryPlayingAnim = false;
    bool secondaryFastAnim = false;
    bool secondaryGlowOrWaveAnim = false;
    bool secondaryNeeds1Hz = false;
    bool secondaryAgeUnder8s = false;
};

struct RuntimePacingDecision {
    bool suspendMedia = false;
    bool secondaryPacingActive = false;
    bool secondaryShouldAnimate = false;
    std::int64_t secondaryIntervalNs = 0;
    bool smoothResumeFromFullscreen = false;
};

constexpr RuntimePacingDecision evaluateRuntimePacingAndSuspension(const RuntimePacingInput& in) noexcept {
    RuntimePacingDecision out{};
    const bool hardSuspended = in.manualHidden || in.sessionPaused ||
        (!in.cardEnabled && !in.stripMode && !in.sideStripMode);
    const bool keepSecondaryAlive = !hardSuspended &&
        in.multiMonitorEnabled &&
        in.perMonitorFullscreenHide &&
        in.visibleSecondaryCount > 0;

    // 只要还有任一可见灵动岛（主屏、侧边、任务栏或任一可见副屏），绝不挂起媒体轮询！
    if (hardSuspended) {
        out.suspendMedia = true;
    } else if (in.primaryFullscreenSuppressed) {
        out.suspendMedia = !keepSecondaryAlive;
    } else {
        out.suspendMedia = false;
    }

    // 当主屏因全屏隐藏（!mainIslandVisible && !sideDockShown && !taskbarShown）但副屏仍可见时，
    // 为可见副屏持续维持渲染节拍，彻底杜绝副屏冻结。
    if (!hardSuspended && in.primaryFullscreenSuppressed && keepSecondaryAlive &&
        !in.mainIslandVisible && !in.sideDockShown && !in.taskbarShown) {
        out.secondaryPacingActive = true;
        out.secondaryShouldAnimate = in.secondaryFastAnim || in.secondaryPlayingAnim ||
            in.secondaryGlowOrWaveAnim || in.secondaryNeeds1Hz || in.secondaryAgeUnder8s;
        if (in.secondaryFastAnim || in.secondaryPlayingAnim) {
            out.secondaryIntervalNs = 16'666'667LL; // 60Hz 丝滑歌词与进度条
        } else if (in.secondaryGlowOrWaveAnim || in.secondaryAgeUnder8s) {
            out.secondaryIntervalNs = 33'333'333LL; // 30Hz 常规动效收尾
        } else if (in.secondaryNeeds1Hz) {
            out.secondaryIntervalNs = 1'000'000'000LL; // 1Hz 时钟/系统负载
        } else {
            out.secondaryIntervalNs = 0;
        }
    }

    out.smoothResumeFromFullscreen = in.prevPrimaryFullscreenSuppressed &&
        !in.primaryFullscreenSuppressed && !hardSuspended;
    return out;
}

// ============================================================================
// 7. 沿边跨屏拖拽定位计算（支持上下纵屏 cursor.y < down.y、负坐标与混合 DPI）
// ============================================================================

struct TopEdgeDragInput {
    PointPx cursor{};
    PointPx down{};
    PointPx grab{};
    std::int32_t winWidth = 0;
    RectPx workArea{};
    RectPx monitorBounds{};
    unsigned startDpi = 96;
    unsigned targetDpi = 96;
    std::uint64_t startMonitorId = 0;
    std::uint64_t targetMonitorId = 0;
    double gapDp = 3.0;
    double topOffsetDp = 14.0;
    bool hasNeighborAbove = false;
    std::int32_t currentWindowTop = 0;
};

struct TopEdgeDragResult {
    PointPx pos{};
    bool detachedVertical = false;
    constexpr bool operator==(const TopEdgeDragResult&) const = default;
};

inline TopEdgeDragResult computeTopEdgeDragPosition(const TopEdgeDragInput& in) noexcept {
    TopEdgeDragResult out{};
    const double targetScale = dpiScale(in.targetDpi);
    const double startScale = dpiScale(in.startDpi);
    const std::int32_t maxClampedX = std::max<std::int32_t>(in.workArea.left, in.workArea.right - in.winWidth);
    const std::int32_t clampedX = std::clamp<std::int32_t>(in.cursor.x - in.grab.x, in.workArea.left, maxClampedX);

    const double verticalDp = static_cast<double>(in.cursor.y - in.down.y) / startScale;
    const bool crossedMonitor = (in.startMonitorId != 0 && in.targetMonitorId != 0 &&
                                 in.startMonitorId != in.targetMonitorId);
    const bool pulledUpOrDown = (std::abs(verticalDp) > 44.0) || crossedMonitor;
    out.detachedVertical = pulledUpOrDown;

    const RectPx monBounds = in.monitorBounds.valid() ? in.monitorBounds : in.workArea;
    const std::int32_t minFollowY = in.workArea.top;
    const std::int32_t maxFollowY = std::max<std::int32_t>(
        minFollowY,
        monBounds.bottom - static_cast<std::int32_t>(std::llround(64.0 * targetScale)));

    if (pulledUpOrDown) {
        out.pos = {clampedX, std::clamp<std::int32_t>(in.cursor.y - in.grab.y, minFollowY, maxFollowY)};
        return out;
    }

    const std::int32_t rawDockedY = in.workArea.top +
        static_cast<std::int32_t>(std::llround((in.gapDp - in.topOffsetDp) * targetScale));
    const std::int32_t minDockedY = in.hasNeighborAbove
        ? monBounds.top
        : (in.workArea.top - static_cast<std::int32_t>(std::llround(in.topOffsetDp * targetScale)));
    const std::int32_t dockedY = std::clamp<std::int32_t>(rawDockedY, minDockedY, maxFollowY);
    out.pos = {clampedX, dockedY};
    return out;
}

// ============================================================================
// 8. 屏幕编号识别浮层 32 位预乘 Alpha BGRA 圆角背景光栅化（消除圆角外黑框）
// ============================================================================

struct IdentifyOverlayBgStyle {
    std::uint8_t bgR = 18;
    std::uint8_t bgG = 22;
    std::uint8_t bgB = 30;
    std::uint8_t bgA = 232;
    std::uint8_t borderR = 96;
    std::uint8_t borderG = 165;
    std::uint8_t borderB = 250;
    std::uint8_t borderA = 242;
    float radiusPx = 18.0f;
    float borderWidthPx = 1.5f;
};

// 将圆角矩形背景与描边逐像素抗锯齿光栅化为 32 位预乘 BGRA（0xAARRGGBB），
// 圆角外部四角 Alpha 严格为 0，配合 Win32 UpdateLayeredWindow (AC_SRC_ALPHA) 彻底消除黑角。
inline void rasterizeIdentifyOverlayBackground(
    int width,
    int height,
    const IdentifyOverlayBgStyle& style,
    std::span<std::uint32_t> premulBgra) noexcept {
    if (width <= 0 || height <= 0) return;
    const std::size_t expected = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (premulBgra.size() < expected) return;

    const float halfW = static_cast<float>(width) * 0.5f;
    const float halfH = static_cast<float>(height) * 0.5f;
    const float maxR = std::min(halfW, halfH);
    const float r = std::clamp(style.radiusPx, 0.0f, maxR);
    const float bw = std::clamp(style.borderWidthPx, 0.5f, std::max(0.5f, maxR));
    const float boxX = halfW - r;
    const float boxY = halfH - r;

    auto packPremul = [](float rCh, float gCh, float bCh, float aCh) noexcept -> std::uint32_t {
        const float a = std::clamp(aCh, 0.0f, 1.0f);
        const auto aByte = static_cast<std::uint32_t>(std::lround(a * 255.0f));
        const auto rByte = static_cast<std::uint32_t>(std::lround(std::clamp(rCh, 0.0f, 255.0f) * a));
        const auto gByte = static_cast<std::uint32_t>(std::lround(std::clamp(gCh, 0.0f, 255.0f) * a));
        const auto bByte = static_cast<std::uint32_t>(std::lround(std::clamp(bCh, 0.0f, 255.0f) * a));
        return (aByte << 24) | (rByte << 16) | (gByte << 8) | bByte;
    };

    const float bgAlpha = static_cast<float>(style.bgA) / 255.0f;
    const float borderAlpha = static_cast<float>(style.borderA) / 255.0f;

    for (int y = 0; y < height; ++y) {
        const float py = (static_cast<float>(y) + 0.5f) - halfH;
        const float qy = std::abs(py) - boxY;
        const std::size_t rowOff = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
        for (int x = 0; x < width; ++x) {
            const float px = (static_cast<float>(x) + 0.5f) - halfW;
            const float qx = std::abs(px) - boxX;
            const float ox = std::max(qx, 0.0f);
            const float oy = std::max(qy, 0.0f);
            const float outsideDist = std::hypot(ox, oy);
            const float insideDist = std::min(std::max(qx, qy), 0.0f);
            const float sdf = outsideDist + insideDist - r; // <= 0 inside, > 0 outside

            const float outerCov = std::clamp(0.5f - sdf, 0.0f, 1.0f);
            if (outerCov <= 0.0f) {
                premulBgra[rowOff + static_cast<std::size_t>(x)] = 0u;
                continue;
            }
            const float innerCov = std::clamp(0.5f - (sdf + bw), 0.0f, 1.0f);
            const float borderWeight = std::clamp(outerCov - innerCov, 0.0f, 1.0f);
            const float fillWeight = innerCov;
            const float totalWeight = fillWeight + borderWeight;
            if (totalWeight <= 0.0f) {
                premulBgra[rowOff + static_cast<std::size_t>(x)] = 0u;
                continue;
            }
            const float wFill = fillWeight / totalWeight;
            const float wBorder = borderWeight / totalWeight;
            const float outR = static_cast<float>(style.bgR) * wFill + static_cast<float>(style.borderR) * wBorder;
            const float outG = static_cast<float>(style.bgG) * wFill + static_cast<float>(style.borderG) * wBorder;
            const float outB = static_cast<float>(style.bgB) * wFill + static_cast<float>(style.borderB) * wBorder;
            const float outA = (bgAlpha * wFill + borderAlpha * wBorder) * outerCov;
            premulBgra[rowOff + static_cast<std::size_t>(x)] = packPremul(outR, outG, outB, outA);
        }
    }
}

// ============================================================================
// 9. 副屏拖放悬停聚合协调器与主循环拖放/WARP 门控（纯 C++23）
// ============================================================================

class SecondaryDragHoverCoordinator {
public:
    // 记录指定副屏的悬停状态变更；仅当聚合悬停态在 false<->true 之间跳变时返回应派发给主宿主的布尔值。
    std::optional<bool> setMonitorHover(std::wstring_view monitorId, bool entering) {
        const bool wasAny = !hoveredMonitors_.empty();
        auto it = std::find(hoveredMonitors_.begin(), hoveredMonitors_.end(), monitorId);
        if (entering) {
            if (it == hoveredMonitors_.end()) {
                hoveredMonitors_.emplace_back(monitorId);
            }
        } else {
            if (it != hoveredMonitors_.end()) {
                hoveredMonitors_.erase(it);
            }
        }
        const bool isAny = !hoveredMonitors_.empty();
        if (wasAny != isAny) {
            return isAny;
        }
        return std::nullopt;
    }

    // 副屏隐藏、注销拖放目标、销毁或拔出时调用；若聚合悬停态因此归零返回 true，提示宿主必须补发 onDragHover(false)。
    bool clearMonitor(std::wstring_view monitorId) {
        const auto change = setMonitorHover(monitorId, false);
        return change.has_value() && !*change;
    }

    // clearAll / invalidateTopology / 禁用文件架时调用；若之前存在悬停态返回 true，提示宿主必须补发 onDragHover(false)。
    bool clearAll() {
        const bool wasAny = !hoveredMonitors_.empty();
        hoveredMonitors_.clear();
        return wasAny;
    }

    bool anyHovered() const noexcept { return !hoveredMonitors_.empty(); }
    std::size_t hoveredCount() const noexcept { return hoveredMonitors_.size(); }

private:
    std::vector<std::wstring> hoveredMonitors_;
};

struct SecondaryLoopGateInput {
    bool dirty = false;
    bool nextFrameDue = false;
    bool visibleSecondaryEmpty = false;
    bool fullscreenDirty = false;
    bool sysDragActive = false;
    bool secondaryTopDragActive = false;
    bool secondaryHardwareRecoveryDue = false;
};

constexpr bool shouldSyncSecondaryInPausedLoop(const SecondaryLoopGateInput& in) noexcept {
    return in.dirty || in.nextFrameDue || in.visibleSecondaryEmpty ||
           in.fullscreenDirty || in.sysDragActive || in.secondaryTopDragActive ||
           in.secondaryHardwareRecoveryDue;
}

constexpr bool shouldKeepExternalDragActive(
    bool fileShelfEnabled,
    bool lbuttonDown,
    bool mainSysDragActive,
    bool secondaryTopDragActive) noexcept {
    return fileShelfEnabled && lbuttonDown && (mainSysDragActive || secondaryTopDragActive);
}

} // namespace island::mm_runtime
