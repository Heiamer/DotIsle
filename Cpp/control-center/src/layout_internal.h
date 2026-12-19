#pragma once

#include "cc/layout.h"
#include "cc/i18n.h"
#include "cc/text_input.h"

#include <yoga/Yoga.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dotisle::cc::layout_detail {

inline std::string tr(std::string_view locale, std::string_view key, std::string_view zhFallback) {
    return i18n::trFor(locale, key, zhFallback);
}

inline std::string dockModeLabel(std::string_view mode, std::string_view locale = "zh-CN") {
    if (mode == "Side") return tr(locale, "cc.dock.side", "侧边停靠");
    if (mode == "Taskbar") return tr(locale, "cc.dock.taskbar", "任务栏");
    return tr(locale, "cc.dock.top", "顶部居中");
}

inline int dockModeIndex(std::string_view mode) {
    if (mode == "Side") return 1;
    if (mode == "Taskbar") return 2;
    return 0;
}

inline std::string materialLabel(std::string_view mat, std::string_view locale = "zh-CN") {
    if (mat == "LightField") return tr(locale, "cc.material.light_field", "光场玻璃");
    if (mat == "AcrylicClassic") return tr(locale, "cc.material.acrylic_classic", "经典亚克力");
    return tr(locale, "cc.material.smoked_crystal", "烟熏水晶");
}

inline int settingsThemeIndex(std::string_view theme) {
    if (theme == "Dark") return 1;
    if (theme == "System") return 2;
    return 0;
}

inline LayoutItem makeTextInputItem(std::string id, const TextInputState& input, std::string placeholder, IconId icon,
                                    bool password = false, bool scrollable = true) {
    LayoutItem item{};
    item.id = std::move(id);
    item.kind = LayoutItemKind::TextInput;
    item.scrollable = scrollable;
    item.interactive = true;
    item.title = input.value;
    item.placeholder = std::move(placeholder);
    item.icon = icon;
    item.password = password;
    item.cursorByte = input.cursorByte;
    item.textSelected = input.selectAll;
    item.radius = 16.0f;
    return item;
}

struct NodeBinding {
    YGNodeRef node = nullptr;
    LayoutItem item{};
};

class YogaBuilder {
public:
    YogaBuilder() : config_(YGConfigNew()) { YGConfigSetPointScaleFactor(config_, 1.0f); }

    ~YogaBuilder() {
        if (root_) YGNodeFreeRecursive(root_);
        if (config_) YGConfigFree(config_);
    }

    YogaBuilder(const YogaBuilder&) = delete;
    YogaBuilder& operator=(const YogaBuilder&) = delete;

    YGNodeRef createRoot(float width, float height, bool compactNav = false) {
        root_ = YGNodeNewWithConfig(config_);
        YGNodeStyleSetWidth(root_, width);
        YGNodeStyleSetHeight(root_, height);
        YGNodeStyleSetFlexDirection(root_, compactNav ? YGFlexDirectionColumn : YGFlexDirectionRow);
        return root_;
    }

    YGNodeRef addChild(YGNodeRef parent) {
        YGNodeRef child = YGNodeNewWithConfig(config_);
        YGNodeInsertChild(parent, child, YGNodeGetChildCount(parent));
        return child;
    }

    YGNodeRef addBoundChild(YGNodeRef parent, LayoutItem item) {
        YGNodeRef child = addChild(parent);
        bindings_.push_back({child, std::move(item)});
        return child;
    }

    void bindExisting(YGNodeRef node, LayoutItem item) { bindings_.push_back({node, std::move(item)}); }

    void calculate(float width, float height) { YGNodeCalculateLayout(root_, width, height, YGDirectionLTR); }

    static Rect absoluteRect(YGNodeRef node) {
        float x = YGNodeLayoutGetLeft(node);
        float y = YGNodeLayoutGetTop(node);
        const float w = YGNodeLayoutGetWidth(node);
        const float h = YGNodeLayoutGetHeight(node);
        for (YGNodeRef p = YGNodeGetParent(node); p != nullptr; p = YGNodeGetParent(p)) {
            x += YGNodeLayoutGetLeft(p);
            y += YGNodeLayoutGetTop(p);
        }
        return Rect{x, y, w, h};
    }

    std::vector<LayoutItem> extractItems(float scrollOffsetY) {
        std::vector<LayoutItem> out;
        out.reserve(bindings_.size());
        for (auto& b : bindings_) {
            Rect r = absoluteRect(b.node);
            if (b.item.scrollable) {
                r.y -= scrollOffsetY;
            }
            b.item.rect = r;
            out.push_back(std::move(b.item));
        }
        return out;
    }

private:
    YGConfigRef config_ = nullptr;
    YGNodeRef root_ = nullptr;
    std::vector<NodeBinding> bindings_;
};

inline void setPadding(YGNodeRef node, float left, float top, float right, float bottom) {
    YGNodeStyleSetPadding(node, YGEdgeLeft, left);
    YGNodeStyleSetPadding(node, YGEdgeTop, top);
    YGNodeStyleSetPadding(node, YGEdgeRight, right);
    YGNodeStyleSetPadding(node, YGEdgeBottom, bottom);
}

inline void setPaddingAll(YGNodeRef node, float value) {
    YGNodeStyleSetPadding(node, YGEdgeAll, value);
}

// Shared cross-page card builders
void appendThemeMonetCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme,
                          bool twoCol);
void appendMaterialFrostCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol);
void appendPluginCardsCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                           const ThemeTokens& theme);

// Core pages (layout_pages_core.cpp)
void buildIslandPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                     bool twoCol, std::string_view locale);
void buildWidgetsPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                      bool twoCol);
void buildMusicLyricsPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                          const ThemeTokens& theme, bool twoCol, std::string_view locale);

// Integration pages (layout_pages_integrations.cpp)
void buildNotificationsDevicesPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                                   const ThemeTokens& theme, bool twoCol, std::string_view locale);
void buildAiQuotaPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                      bool twoCol, std::string_view locale);
void buildMailVerifyPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                         const ThemeTokens& theme, bool twoCol, std::string_view locale);

// Productivity, health & system pages (layout_pages_system.cpp)
void buildFocusClipboardPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol, std::string_view locale);
void buildHealthRemindersPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                              const ThemeTokens& theme, bool twoCol, std::string_view locale);
void buildSystemPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                     bool twoCol, std::string_view locale);

} // namespace dotisle::cc::layout_detail
