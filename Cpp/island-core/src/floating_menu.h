#pragma once

#include "a11y_policy.h"
#include "i18n.h"
#include "morph.h"
#include "single_pointer.h"
#include "tokens60.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace island::floating_menu {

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

struct FloatingMenuItem {
    unsigned id = 0;
    std::wstring label;
    bool enabled = true;
    bool checked = false;
    bool separator = false;
    bool destructive = false;

    static FloatingMenuItem makeSeparator() {
        FloatingMenuItem item{};
        item.separator = true;
        item.enabled = false;
        return item;
    }
};

struct FloatingMenuRowBox {
    RectF rect{};
    int itemIndex = -1;
    unsigned commandId = 0;
    bool separator = false;
    bool enabled = true;
    bool checked = false;
    bool destructive = false;
    float separatorY = 0.f;
};

inline constexpr float kMenuPadDip = 6.f;
inline constexpr float kMenuMinWidthDip = 184.f;
inline constexpr float kMenuMaxWidthDip = 320.f;
inline constexpr float kMenuRowHeightDip = 30.f;
inline constexpr float kMenuRowGapDip = 2.f;
inline constexpr float kMenuSeparatorHeightDip = 9.f;
inline constexpr float kMenuFontSizeDip = 12.5f;

inline float estimateLabelWidthDip(std::wstring_view text, float fontSizeDip = kMenuFontSizeDip) noexcept {
    float width = 0.f;
    for (wchar_t ch : text) {
        const uint32_t cp = static_cast<uint32_t>(ch);
        if (cp >= 0x2E80u) {
            width += fontSizeDip * 1.02f;
        } else if (ch == L' ' || ch == L'.' || ch == L',' || ch == L':' || ch == L';' || ch == L'!' || ch == L'|' ||
                   ch == L'/' || ch == L'i' || ch == L'l' || ch == L'I' || ch == L'1') {
            width += fontSizeDip * 0.36f;
        } else if (ch >= L'A' && ch <= L'Z') {
            width += fontSizeDip * 0.68f;
        } else {
            width += fontSizeDip * 0.56f;
        }
    }
    return width;
}

inline PointI clampToWorkArea(PointI anchor, long widthPx, long heightPx, WorkAreaI work, long marginPx = 6) noexcept {
    const long w = std::max<long>(1, widthPx);
    const long h = std::max<long>(1, heightPx);
    const long workW = std::max<long>(1, work.right - work.left);
    const long workH = std::max<long>(1, work.bottom - work.top);
    const long effMarginX = (workW > w + marginPx * 2) ? marginPx : 0;
    const long effMarginY = (workH > h + marginPx * 2) ? marginPx : 0;

    long x = anchor.x;
    long y = anchor.y;
    if (x + w > work.right - effMarginX && anchor.x - w >= work.left + effMarginX) {
        x = anchor.x - w;
    }
    if (y + h > work.bottom - effMarginY && anchor.y - h >= work.top + effMarginY) {
        y = anchor.y - h;
    }

    const long minX = work.left + effMarginX;
    const long maxX = std::max(minX, work.right - w - effMarginX);
    const long minY = work.top + effMarginY;
    const long maxY = std::max(minY, work.bottom - h - effMarginY);
    return {std::clamp(x, minX, maxX), std::clamp(y, minY, maxY)};
}

struct FloatingMenuLayout {
    float widthDip = kMenuMinWidthDip;
    float heightDip = 48.f;
    std::vector<FloatingMenuRowBox> rows;

    static FloatingMenuLayout build(const std::vector<FloatingMenuItem>& items) {
        FloatingMenuLayout lo{};
        float maxLabelW = 0.f;
        bool hasAnyChecked = false;
        for (const auto& item : items) {
            if (item.separator) continue;
            maxLabelW = std::max(maxLabelW, estimateLabelWidthDip(item.label, kMenuFontSizeDip));
            if (item.checked) hasAnyChecked = true;
        }
        const float chromeW = kMenuPadDip * 2.f + 24.f + (hasAnyChecked ? 22.f : 12.f);
        lo.widthDip = std::clamp(std::ceil(maxLabelW + chromeW), kMenuMinWidthDip, kMenuMaxWidthDip);

        float y = kMenuPadDip;
        const float innerLeft = kMenuPadDip;
        const float innerRight = lo.widthDip - kMenuPadDip;
        for (size_t i = 0; i < items.size(); ++i) {
            const auto& item = items[i];
            if (item.separator) {
                const float sepY = y + kMenuSeparatorHeightDip * 0.5f;
                lo.rows.push_back({{innerLeft, y, innerRight, y + kMenuSeparatorHeightDip},
                                   static_cast<int>(i),
                                   0u,
                                   true,
                                   false,
                                   false,
                                   false,
                                   sepY});
                y += kMenuSeparatorHeightDip;
            } else {
                lo.rows.push_back({{innerLeft, y, innerRight, y + kMenuRowHeightDip},
                                   static_cast<int>(i),
                                   item.id,
                                   false,
                                   item.enabled,
                                   item.checked,
                                   item.destructive,
                                   0.f});
                y += kMenuRowHeightDip;
                if (i + 1 < items.size() && !items[i + 1].separator) {
                    y += kMenuRowGapDip;
                }
            }
        }
        lo.heightDip = std::max(36.f, y + kMenuPadDip);
        return lo;
    }

    int hitTest(float dipX, float dipY) const noexcept {
        for (const auto& row : rows) {
            if (!row.separator && row.enabled && row.rect.contains(dipX, dipY)) {
                return row.itemIndex;
            }
        }
        return -1;
    }
};

struct FloatingMenuNavState {
    int selectedIndex = -1;

    static bool isSelectable(const std::vector<FloatingMenuItem>& items, int idx) noexcept {
        if (idx < 0 || static_cast<size_t>(idx) >= items.size()) return false;
        const auto& item = items[static_cast<size_t>(idx)];
        return !item.separator && item.enabled && item.id != 0;
    }

    int selectFirst(const std::vector<FloatingMenuItem>& items) noexcept {
        for (size_t i = 0; i < items.size(); ++i) {
            if (isSelectable(items, static_cast<int>(i))) {
                selectedIndex = static_cast<int>(i);
                return selectedIndex;
            }
        }
        selectedIndex = -1;
        return -1;
    }

    int selectLast(const std::vector<FloatingMenuItem>& items) noexcept {
        for (int i = static_cast<int>(items.size()) - 1; i >= 0; --i) {
            if (isSelectable(items, i)) {
                selectedIndex = i;
                return selectedIndex;
            }
        }
        selectedIndex = -1;
        return -1;
    }

    int move(const std::vector<FloatingMenuItem>& items, int delta) noexcept {
        if (items.empty() || delta == 0) return selectedIndex;
        const int n = static_cast<int>(items.size());
        int cur = selectedIndex;
        if (cur < 0 || cur >= n) {
            return delta > 0 ? selectFirst(items) : selectLast(items);
        }
        for (int step = 0; step < n; ++step) {
            cur = (cur + (delta > 0 ? 1 : -1) + n) % n;
            if (isSelectable(items, cur)) {
                selectedIndex = cur;
                return selectedIndex;
            }
        }
        return selectedIndex;
    }

    unsigned activeCommandId(const std::vector<FloatingMenuItem>& items) const noexcept {
        if (!isSelectable(items, selectedIndex)) return 0u;
        return items[static_cast<size_t>(selectedIndex)].id;
    }
};

// App-level motion gated open animation for Direct2D floating menus.
// Strictly uses island::a11y::isAppMotionAllowed(...) and never SPI_GETCLIENTAREAANIMATION.
struct FloatingMenuAnim {
    static constexpr double kOmega = 38.0;
    static constexpr double kZeta = 0.90;

    AnalyticSpringAxis axis{1.0, 1.0, 0.0, 0.0, kOmega, kZeta};

    void startOpen(double nowSec, bool animationEnabled, bool reduceMotionEnabled,
                   bool persistentReducedMotion) noexcept {
        if (!island::a11y::isAppMotionAllowed(animationEnabled, reduceMotionEnabled, persistentReducedMotion)) {
            axis.snap(1.0, nowSec);
            return;
        }
        axis.snap(0.0, nowSec);
        axis.retarget(1.0, nowSec, kOmega, kZeta);
    }

    bool active(double nowSec) const noexcept { return !axis.settled(nowSec, 1e-3, 1e-3); }

    float progress(double nowSec) const noexcept {
        const auto [pos, vel] = axis.sample(nowSec);
        (void)vel;
        return static_cast<float>(std::clamp(pos, 0.0, 1.0));
    }

    float scale(double nowSec) const noexcept { return 0.96f + 0.04f * progress(nowSec); }

    float alpha(double nowSec) const noexcept { return progress(nowSec); }

    void settleIfDone(double nowSec) noexcept {
        if (axis.settled(nowSec, 1e-3, 1e-3)) {
            axis.snap(axis.to, nowSec);
        }
    }
};

struct FloatingMenuOptions {
    bool dark = true;
    bool animationEnabled = true;
    bool reduceMotionEnabled = false;
    bool persistentReducedMotion = false;
    std::wstring accessibleName;
};

inline std::vector<FloatingMenuItem> buildShelfMenuItems(bool hasChip, bool chipMissing, bool isMoveMode,
                                                         bool shelfEmpty) {
    const bool en = i18n::isEnglish();
    std::vector<FloatingMenuItem> items;
    if (hasChip) {
        items.push_back({1u, i18n::tr("menu.shelf.openFile", en ? L"Open File" : L"打开文件"), !chipMissing});
        items.push_back({2u, i18n::tr("menu.shelf.revealInExplorer", en ? L"Show in Explorer" : L"在资源管理器中显示"),
                         !chipMissing});
        items.push_back(
            {3u, i18n::tr("menu.shelf.removeFromShelf", en ? L"Remove from Shelf" : L"从暂存台移除"), true});
        items.push_back(FloatingMenuItem::makeSeparator());
    }
    items.push_back({4u,
                     isMoveMode ? i18n::tr("menu.shelf.switchToCopy", en ? L"Switch to Copy Mode" : L"切换为复制模式")
                                : i18n::tr("menu.shelf.switchToMove", en ? L"Switch to Move Mode" : L"切换为移动模式"),
                     true});
    items.push_back(
        {5u, i18n::tr("menu.shelf.clearShelf", en ? L"Clear Shelf" : L"清空暂存台"), !shelfEmpty, false, false, true});
    return items;
}

inline std::vector<FloatingMenuItem> buildTrayMenuItems(bool breakerTripped, bool autoStart, bool notificationsEnabled,
                                                        bool pauseNotifications) {
    const bool en = i18n::isEnglish();
    std::vector<FloatingMenuItem> items;
    if (breakerTripped) {
        items.push_back(
            {0u,
             i18n::tr("menu.tray.renderPaused", en ? L"Rendering Paused (Repeated Errors)" : L"渲染已暂停（连续错误）"),
             false});
        items.push_back({8u, i18n::tr("menu.tray.retryRender", en ? L"Retry Rendering" : L"重试渲染"), true});
        items.push_back(FloatingMenuItem::makeSeparator());
    }
    items.push_back({1u, i18n::tr("tray.expand", en ? L"Expand Dynamic Island" : L"展开灵动岛"), true});
    items.push_back(
        {2u, i18n::tr("tray.toggle_visibility", en ? L"Show / Hide Dynamic Island" : L"显示 / 隐藏灵动岛"), true});
    items.push_back({3u, i18n::tr("tray.settings", en ? L"Settings" : L"设置"), true});
    items.push_back({7u, i18n::tr("tray.auto_start", en ? L"Launch at Startup" : L"开机启动"), true, autoStart});
    const bool notifActive = notificationsEnabled && !pauseNotifications;
    std::wstring notifLabel =
        !notificationsEnabled
            ? i18n::tr("tray.enable_notifications", en ? L"Enable Notifications" : L"开启通知")
            : (pauseNotifications ? i18n::tr("tray.resume_notifications",
                                             en ? L"Resume Notifications (Paused)" : L"恢复通知（已暂停）")
                                  : i18n::tr("tray.pause_notifications",
                                             en ? L"Pause Notifications (Active)" : L"暂停通知（已开启）"));
    items.push_back({6u, std::move(notifLabel), true, notifActive});
    items.push_back(FloatingMenuItem::makeSeparator());
    items.push_back({5u, i18n::tr("tray.restart", en ? L"Restart DotIsle" : L"重启点屿"), true});
    items.push_back({4u, i18n::tr("tray.exit", en ? L"Exit" : L"退出"), true, false, false, true});
    return items;
}

inline std::vector<FloatingMenuItem> buildIslandActionMenuItems(bool expandedNow, bool isNotice, bool isSide,
                                                                bool isFloating,
                                                                const single_pointer::IslandMenuCapabilities& caps) {
    const bool en = i18n::isEnglish();
    std::vector<FloatingMenuItem> items;
    auto addItem = [&](unsigned id, const char* key, const wchar_t* enFallback, const wchar_t* zhFallback,
                       bool enabled = true) {
        items.push_back({id, i18n::tr(key, en ? enFallback : zhFallback), enabled});
    };
    auto addSep = [&] { items.push_back(FloatingMenuItem::makeSeparator()); };

    if (expandedNow) {
        addItem(1u, "menu.island.collapse", L"Collapse Dynamic Island", L"收起灵动岛", !isNotice);
    } else {
        addItem(1u, "menu.island.expand", L"Expand Dynamic Island", L"展开灵动岛", !isNotice);
    }
    addSep();
    addItem(2u, "menu.island.prevActivity", L"Previous Activity", L"切换上一个活动", !isNotice);
    addItem(3u, "menu.island.nextActivity", L"Next Activity", L"切换下一个活动", !isNotice);
    addSep();
    if (isSide) {
        addItem(10u, "menu.island.nudgeUp", L"Nudge Up", L"向上微调位置", caps.canMoveSideDock);
        addItem(11u, "menu.island.nudgeDown", L"Nudge Down", L"向下微调位置", caps.canMoveSideDock);
        addItem(12u, "menu.island.centerVertical", L"Center Vertically", L"垂直居中", caps.canMoveSideDock);
    } else if (isFloating) {
        addItem(20u, "menu.island.nudgeUp", L"Nudge Up", L"向上微调位置", caps.canMoveFloating);
        addItem(21u, "menu.island.nudgeDown", L"Nudge Down", L"向下微调位置", caps.canMoveFloating);
        addItem(22u, "menu.island.nudgeLeft", L"Nudge Left", L"向左微调位置", caps.canMoveFloating);
        addItem(23u, "menu.island.nudgeRight", L"Nudge Right", L"向右微调位置", caps.canMoveFloating);
    } else {
        addItem(30u, "menu.island.nudgeLeft", L"Nudge Left", L"向左微调位置", caps.canMoveTopEdge);
        addItem(31u, "menu.island.nudgeRight", L"Nudge Right", L"向右微调位置", caps.canMoveTopEdge);
        addItem(32u, "menu.island.centerTop", L"Center at Top", L"顶部居中", caps.canMoveTopEdge);
    }
    addSep();
    addItem(40u, "menu.island.dockTop", L"Dock to Top Edge", L"停靠到屏幕顶部", caps.canDockToTop);
    addItem(41u, "menu.island.snapLeft", L"Snap to Left Edge", L"贴靠左屏边", caps.canSnapLeft);
    addItem(42u, "menu.island.snapRight", L"Snap to Right Edge", L"贴靠右屏边", caps.canSnapRight);
    addSep();
    addItem(50u, "menu.island.hide", L"Hide Dynamic Island", L"隐藏灵动岛", caps.canHide);
    addItem(51u, "menu.island.settings", L"Settings", L"设置", true);
    return items;
}

#ifdef _WIN32
// Displays a modal Direct2D layered floating menu near `anchor`, clamped to the active monitor work area.
// Returns the chosen item's command ID, or 0 if dismissed.
UINT showFloatingMenu(HWND owner, POINT anchor, const std::vector<FloatingMenuItem>& items,
                      const FloatingMenuOptions& options = {});
#endif

} // namespace island::floating_menu
