#pragma once
#include <algorithm>
#include <cmath>

namespace island::single_pointer {

struct WorkArea {
    long left = 0;
    long top = 0;
    long right = 0;
    long bottom = 0;
};

struct IntPoint {
    long x = 0;
    long y = 0;
};

struct HitBox {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;

    constexpr bool empty() const noexcept { return width <= 0.f || height <= 0.f; }

    constexpr bool contains(float x, float y) const noexcept {
        return !empty() && x >= left && x < left + width && y >= top && y < top + height;
    }
};

constexpr double kTopEdgeStepX = 0.08;
constexpr double kTopEdgeMinX = 0.05;
constexpr double kTopEdgeMaxX = 0.95;
constexpr double kSideDockStepY = 0.10;
constexpr float kFloatingNudgeDp = 32.f;
constexpr float kWidgetNudgeDp = 32.f;
constexpr long kWidgetCornerMarginPx = 12;

/// Top-center grip hit box on expanded island cards (non-overlapping with closeBox, todoNewBox, sessionBox, and buttons).
constexpr HitBox expandedIslandCenterActionBox(float cardWidth) noexcept {
    if (cardWidth < 120.f) return {};
    constexpr float boxW = 48.f;
    constexpr float boxH = 24.f;
    return {(cardWidth - boxW) * 0.5f, 0.f, boxW, boxH};
}

/// Top-right action menu hit box on expanded music cards (which do not render ActivityLayout::closeBox).
constexpr HitBox expandedMusicCornerActionBox(float cardWidth) noexcept {
    if (cardWidth < 120.f) return {};
    return {cardWidth - 40.f, 12.f, 24.f, 24.f};
}

/// Returns true when (x, y) inside an expanded non-notice island card hits the single-pointer action menu trigger.
constexpr bool hitExpandedIslandActionMenu(float cardWidth, bool isMusic, float x, float y) noexcept {
    if (expandedIslandCenterActionBox(cardWidth).contains(x, y)) return true;
    return isMusic && expandedMusicCornerActionBox(cardWidth).contains(x, y);
}

/// Single-pointer action menu hit box on the collapsed side-docked capsule.
/// Preserves the bottom 22dp satellite cycle badge when hasSatellite is true.
constexpr HitBox sideCapsuleActionBox(float capLeft, float capTop, float capWidth, float capHeight,
                                      bool hasSatellite) noexcept {
    if (capWidth <= 0.f || capHeight < 48.f) return {};
    constexpr float zoneH = 22.f;
    const float zoneTop = hasSatellite ? std::max(capTop, capTop + capHeight - zoneH * 2.f)
                                       : std::max(capTop, capTop + capHeight - zoneH);
    return {capLeft, zoneTop, capWidth, zoneH};
}

/// Single-pointer 24x24 DIP action menu button in the top-right corner of desktop widgets.
/// Positioned safely inside the 38-DIP squircle shell and disjoint from bottom plugin buttons.
constexpr HitBox widgetMenuButtonBox(float widgetWidth, float widgetHeight) noexcept {
    if (widgetWidth < 64.f || widgetHeight < 64.f) return {};
    return {widgetWidth - 36.f, 12.f, 24.f, 24.f};
}

struct IslandMenuCapabilities {
    bool canHide = false;
    bool canMoveFloating = false;
    bool canMoveTopEdge = false;
    bool canMoveSideDock = false;
    bool canDockToTop = false;
    bool canSnapLeft = false;
    bool canSnapRight = false;
};

/// Computes which island menu commands are enabled for the current island state.
/// Disables move, dock, and hide commands during Card::notice or taskbar mode.
constexpr IslandMenuCapabilities resolveIslandMenuCapabilities(bool isNotice, bool isTaskbarMode, bool isSideDockMode,
                                                               bool isSideRightEdge, bool floating,
                                                               bool dragToSideDock) noexcept {
    IslandMenuCapabilities caps{};
    if (isNotice || isTaskbarMode) return caps;
    caps.canHide = true;
    caps.canMoveSideDock = isSideDockMode;
    caps.canMoveFloating = !isSideDockMode && floating;
    caps.canMoveTopEdge = !isSideDockMode && !floating && dragToSideDock;
    caps.canDockToTop = isSideDockMode;
    const bool canSideSnap = !floating && dragToSideDock;
    caps.canSnapLeft = canSideSnap && !(isSideDockMode && !isSideRightEdge);
    caps.canSnapRight = canSideSnap && !(isSideDockMode && isSideRightEdge);
    return caps;
}

inline double stepTopEdgeCenterX(double currentCenter, double delta) noexcept {
    return std::clamp(currentCenter + delta, kTopEdgeMinX, kTopEdgeMaxX);
}

inline double stepSideDockYRatio(double currentYRatio, double delta) noexcept {
    return std::clamp(currentYRatio + delta, 0.0, 1.0);
}

inline IntPoint clampRectToWorkArea(WorkArea area, long x, long y, long width, long height) noexcept {
    const long clampedW = std::max<long>(0, width);
    const long clampedH = std::max<long>(0, height);
    const long maxX = std::max(area.left, area.right - clampedW);
    const long maxY = std::max(area.top, area.bottom - clampedH);
    return {
        std::clamp(x, area.left, maxX),
        std::clamp(y, area.top, maxY),
    };
}

inline IntPoint nudgeRectInWorkArea(WorkArea area, long x, long y, long width, long height, long dx, long dy) noexcept {
    return clampRectToWorkArea(area, x + dx, y + dy, width, height);
}

enum class WidgetMoveAction {
    nudgeUp,
    nudgeDown,
    nudgeLeft,
    nudgeRight,
    snapTopLeft,
    snapTopRight,
    snapBottomLeft,
    snapBottomRight,
};

inline IntPoint computeWidgetMove(WorkArea area, long currentX, long currentY, long width, long height,
                                  WidgetMoveAction action, long stepPx,
                                  long cornerMarginPx = kWidgetCornerMarginPx) noexcept {
    const long step = std::max<long>(1, stepPx);
    const long margin = std::max<long>(0, cornerMarginPx);
    switch (action) {
    case WidgetMoveAction::nudgeUp:
        return nudgeRectInWorkArea(area, currentX, currentY, width, height, 0, -step);
    case WidgetMoveAction::nudgeDown:
        return nudgeRectInWorkArea(area, currentX, currentY, width, height, 0, step);
    case WidgetMoveAction::nudgeLeft:
        return nudgeRectInWorkArea(area, currentX, currentY, width, height, -step, 0);
    case WidgetMoveAction::nudgeRight:
        return nudgeRectInWorkArea(area, currentX, currentY, width, height, step, 0);
    case WidgetMoveAction::snapTopLeft:
        return clampRectToWorkArea(area, area.left + margin, area.top + margin, width, height);
    case WidgetMoveAction::snapTopRight:
        return clampRectToWorkArea(area, area.right - width - margin, area.top + margin, width, height);
    case WidgetMoveAction::snapBottomLeft:
        return clampRectToWorkArea(area, area.left + margin, area.bottom - height - margin, width, height);
    case WidgetMoveAction::snapBottomRight:
        return clampRectToWorkArea(area, area.right - width - margin, area.bottom - height - margin, width, height);
    }
    return clampRectToWorkArea(area, currentX, currentY, width, height);
}

} // namespace island::single_pointer
