#include "cc/layout.h"
#include "cc/appearance_model.h"
#include "cc/i18n.h"
#include "cc/integrations_model.h"
#include "cc/system_model.h"
#include "cc/text_input.h"

#include <yoga/Yoga.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <utility>

namespace dotisle::cc {

namespace {

std::string tr(std::string_view locale, std::string_view key, std::string_view zhFallback) {
    return i18n::trFor(locale, key, zhFallback);
}

std::string dockModeLabel(std::string_view mode, std::string_view locale = "zh-CN") {
    if (mode == "Side") return tr(locale, "cc.dock.side", "侧边停靠");
    if (mode == "Taskbar") return tr(locale, "cc.dock.taskbar", "任务栏");
    return tr(locale, "cc.dock.top", "顶部居中");
}

int dockModeIndex(std::string_view mode) {
    if (mode == "Side") return 1;
    if (mode == "Taskbar") return 2;
    return 0;
}

std::string materialLabel(std::string_view mat, std::string_view locale = "zh-CN") {
    if (mat == "LightField") return tr(locale, "cc.material.light_field", "光场玻璃");
    if (mat == "AcrylicClassic") return tr(locale, "cc.material.acrylic_classic", "经典亚克力");
    return tr(locale, "cc.material.smoked_crystal", "烟熏水晶");
}

LayoutItem makeTextInputItem(std::string id, const TextInputState& input, std::string placeholder, IconId icon,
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

void setPadding(YGNodeRef node, float left, float top, float right, float bottom) {
    YGNodeStyleSetPadding(node, YGEdgeLeft, left);
    YGNodeStyleSetPadding(node, YGEdgeTop, top);
    YGNodeStyleSetPadding(node, YGEdgeRight, right);
    YGNodeStyleSetPadding(node, YGEdgeBottom, bottom);
}

void setPaddingAll(YGNodeRef node, float value) {
    YGNodeStyleSetPadding(node, YGEdgeAll, value);
}

void applyTextScaleToNode(YGNodeRef node, float textScale) {
    if (!node || textScale <= 1.001f) return;
    const YGValue h = YGNodeStyleGetHeight(node);
    const YGValue w = YGNodeStyleGetWidth(node);
    const bool isSquareIcon =
        (h.unit == YGUnitPoint && w.unit == YGUnitPoint && std::abs(h.value - w.value) < 0.5f && h.value <= 36.0f);
    if (h.unit == YGUnitPoint && h.value >= 16.0f && !isSquareIcon) {
        YGNodeStyleSetHeight(node, std::ceil(h.value * textScale));
    }
    const YGValue minH = YGNodeStyleGetMinHeight(node);
    if (minH.unit == YGUnitPoint && minH.value >= 16.0f) {
        YGNodeStyleSetMinHeight(node, std::ceil(minH.value * textScale));
    }
    const YGValue padTop = YGNodeStyleGetPadding(node, YGEdgeTop);
    if (padTop.unit == YGUnitPoint && padTop.value >= 40.0f) {
        YGNodeStyleSetPadding(node, YGEdgeTop, std::ceil(padTop.value * textScale));
    }
    const std::size_t childCount = YGNodeGetChildCount(node);
    for (std::size_t i = 0; i < childCount; ++i) {
        applyTextScaleToNode(YGNodeGetChild(node, i), textScale);
    }
}

void buildCompactTopNav(YogaBuilder& yb, YGNodeRef navBar, const ControlCenterState& state, const ThemeTokens& theme,
                        std::string_view locale) {
    YGNodeStyleSetWidthPercent(navBar, 100.0f);
    YGNodeStyleSetFlexShrink(navBar, 0.0f);
    YGNodeStyleSetFlexDirection(navBar, YGFlexDirectionColumn);
    setPadding(navBar, 10.0f, 10.0f, 10.0f, 10.0f);
    YGNodeStyleSetGap(navBar, YGGutterRow, 6.0f);

    // Compact top row: Brand + Theme Switcher
    YGNodeRef topRow = yb.addChild(navBar);
    YGNodeStyleSetFlexDirection(topRow, YGFlexDirectionRow);
    YGNodeStyleSetAlignItems(topRow, YGAlignCenter);
    YGNodeStyleSetJustifyContent(topRow, YGJustifySpaceBetween);
    YGNodeStyleSetGap(topRow, YGGutterColumn, 8.0f);
    {
        LayoutItem item{};
        item.id = "brand_header";
        item.kind = LayoutItemKind::BrandHeader;
        item.scrollable = false;
        item.title = tr(locale, "cc.brand.title", "点屿 DotIsle");
        item.subtitle = "v" + state.live.version;
        item.icon = IconId::BrandMark;
        item.radius = 16.0f;
        YGNodeRef n = yb.addBoundChild(topRow, std::move(item));
        YGNodeStyleSetFlexGrow(n, 1.0f);
        YGNodeStyleSetFlexBasis(n, 0.0f);
        YGNodeStyleSetHeight(n, 36.0f);
    }
    {
        LayoutItem item{};
        item.id = "theme_switcher";
        item.kind = LayoutItemKind::ThemeSegment;
        item.scrollable = false;
        item.interactive = true;
        item.selectedIndex = (state.themeMode == ThemeMode::Dark) ? 1 : 0;
        item.options = {tr(locale, "cc.theme.light", "浅色"), tr(locale, "cc.theme.dark", "深色")};
        item.radius = theme.radii.fullPill;
        YGNodeRef seg = yb.addBoundChild(topRow, std::move(item));
        YGNodeStyleSetWidth(seg, 104.0f);
        YGNodeStyleSetHeight(seg, 32.0f);
        YGNodeStyleSetFlexShrink(seg, 0.0f);
    }

    // Compact Ctrl+K COUI 17 full-pill search capsule (40px height)
    {
        LayoutItem search = makeTextInputItem("input_settings_search", state.searchInput,
                                              tr(locale, "cc.search.placeholder_shortcut", "搜索设置… (Ctrl+K)"),
                                              IconId::Search, false, false);
        search.radius = theme.radii.searchPill;
        YGNodeRef n = yb.addBoundChild(navBar, std::move(search));
        YGNodeStyleSetWidthPercent(n, 100.0f);
        YGNodeStyleSetHeight(n, 40.0f);
    }

    auto addNavToRow = [&](YGNodeRef row, std::string id, PageId page, std::string title, IconId icon) {
        LayoutItem item{};
        item.id = std::move(id);
        item.kind = LayoutItemKind::NavItem;
        item.scrollable = false;
        item.interactive = true;
        item.title = std::move(title);
        item.icon = icon;
        item.active = (state.activePage == page);
        item.radius = theme.radii.navPill;
        YGNodeRef n = yb.addBoundChild(row, std::move(item));
        YGNodeStyleSetFlexGrow(n, 1.0f);
        YGNodeStyleSetFlexBasis(n, 0.0f);
        YGNodeStyleSetHeight(n, 32.0f);
    };

    YGNodeRef navRow1 = yb.addChild(navBar);
    YGNodeStyleSetFlexDirection(navRow1, YGFlexDirectionRow);
    YGNodeStyleSetGap(navRow1, YGGutterColumn, 5.0f);
    addNavToRow(navRow1, "nav_island", PageId::Island, tr(locale, "cc.nav.island_short", "灵动岛"), IconId::Island);
    addNavToRow(navRow1, "nav_focus_clipboard", PageId::FocusClipboard,
                tr(locale, "cc.nav.focus_clipboard_short", "专注"), IconId::Clock);
    addNavToRow(navRow1, "nav_widgets", PageId::Widgets, tr(locale, "cc.nav.widgets_short", "组件"), IconId::Widgets);

    YGNodeRef navRow2 = yb.addChild(navBar);
    YGNodeStyleSetFlexDirection(navRow2, YGFlexDirectionRow);
    YGNodeStyleSetGap(navRow2, YGGutterColumn, 5.0f);
    addNavToRow(navRow2, "nav_music_lyrics", PageId::MusicLyrics, tr(locale, "cc.nav.music_lyrics_short", "音乐"),
                IconId::Music);
    addNavToRow(navRow2, "nav_notifications_devices", PageId::NotificationsDevices,
                tr(locale, "cc.nav.notifications_devices_short", "通知"), IconId::Bell);
    addNavToRow(navRow2, "nav_ai_quota", PageId::AiQuota, tr(locale, "cc.nav.ai_quota_short", "AI 额度"),
                IconId::SparkGauge);

    YGNodeRef navRow3 = yb.addChild(navBar);
    YGNodeStyleSetFlexDirection(navRow3, YGFlexDirectionRow);
    YGNodeStyleSetGap(navRow3, YGGutterColumn, 5.0f);
    addNavToRow(navRow3, "nav_mail_verify", PageId::MailVerify, tr(locale, "cc.nav.mail_verify_short", "邮箱"),
                IconId::Mail);
    addNavToRow(navRow3, "nav_health_reminders", PageId::HealthReminders,
                tr(locale, "cc.nav.health_reminders_short", "健康"), IconId::Heart);
    addNavToRow(navRow3, "nav_system", PageId::System, tr(locale, "cc.nav.system_short", "系统"), IconId::System);
}

void buildNavRail(YogaBuilder& yb, YGNodeRef navRail, const ControlCenterState& state, const ThemeTokens& theme,
                  std::string_view locale) {
    YGNodeStyleSetWidth(navRail, 224.0f);
    YGNodeStyleSetFlexShrink(navRail, 0.0f);
    YGNodeStyleSetFlexDirection(navRail, YGFlexDirectionColumn);
    setPadding(navRail, 12.0f, 14.0f, 12.0f, 14.0f);
    YGNodeStyleSetGap(navRail, YGGutterRow, 3.0f);

    // Top Brand Status Header Card (primaryFixed, 20px radius)
    {
        LayoutItem item{};
        item.id = "brand_header";
        item.kind = LayoutItemKind::BrandHeader;
        item.scrollable = false;
        item.title = tr(locale, "cc.brand.title", "点屿 DotIsle");
        const std::string statusTag = state.reconnecting
                                          ? tr(locale, "cc.status.reconnecting", "重连中…")
                                          : (state.live.connected ? tr(locale, "cc.status.running", "运行中")
                                                                  : tr(locale, "cc.status.offline_short", "未连接"));
        item.subtitle = "v" + state.live.version + " · " + statusTag;
        item.icon = IconId::BrandMark;
        item.radius = theme.radii.brandCard; // 20px
        YGNodeRef n = yb.addBoundChild(navRail, std::move(item));
        YGNodeStyleSetHeight(n, 56.0f);
        YGNodeStyleSetMargin(n, YGEdgeBottom, 6.0f);
    }

    // Ctrl+K Realtime Settings Search Capsule (40px height, full-pill radius)
    {
        LayoutItem search = makeTextInputItem("input_settings_search", state.searchInput,
                                              tr(locale, "cc.search.placeholder_shortcut", "搜索设置… (Ctrl+K)"),
                                              IconId::Search, false, false);
        search.radius = theme.radii.searchPill;
        YGNodeRef n = yb.addBoundChild(navRail, std::move(search));
        YGNodeStyleSetHeight(n, 40.0f);
        YGNodeStyleSetMargin(n, YGEdgeBottom, 6.0f);
    }

    auto addSection = [&](std::string id, std::string title, float topMargin) {
        LayoutItem item{};
        item.id = std::move(id);
        item.kind = LayoutItemKind::NavSectionLabel;
        item.scrollable = false;
        item.title = std::move(title);
        YGNodeRef n = yb.addBoundChild(navRail, std::move(item));
        YGNodeStyleSetHeight(n, 18.0f);
        if (topMargin > 0.0f) YGNodeStyleSetMargin(n, YGEdgeTop, topMargin);
    };

    auto addNav = [&](std::string id, PageId page, std::string title, IconId icon, std::string badge = {}) {
        LayoutItem item{};
        item.id = std::move(id);
        item.kind = LayoutItemKind::NavItem;
        item.scrollable = false;
        item.interactive = true;
        item.title = std::move(title);
        item.badge = std::move(badge);
        item.icon = icon;
        item.active = (state.activePage == page);
        item.radius = theme.radii.navPill;
        YGNodeRef n = yb.addBoundChild(navRail, std::move(item));
        YGNodeStyleSetHeight(n, 34.0f);
    };

    // Group 1: 核心 (5 pages)
    addSection("nav_sec_core", tr(locale, "cc.nav.group_core", "核心"), 0.0f);
    addNav("nav_island", PageId::Island, tr(locale, "cc.nav.island", "灵动岛"), IconId::Island);
    addNav("nav_focus_clipboard", PageId::FocusClipboard, tr(locale, "cc.nav.focus_clipboard", "专注与剪贴板"),
           IconId::Clock);
    addNav("nav_widgets", PageId::Widgets, tr(locale, "cc.nav.widgets", "桌面组件"), IconId::Widgets);
    addNav("nav_music_lyrics", PageId::MusicLyrics, tr(locale, "cc.nav.music_lyrics", "音乐与歌词"), IconId::Music);
    const std::string unreadBadge =
        state.live.unreadInbox.totalUnread > 0 ? std::to_string(state.live.unreadInbox.totalUnread) : std::string{};
    addNav("nav_notifications_devices", PageId::NotificationsDevices,
           tr(locale, "cc.nav.notifications_devices", "通知与设备"), IconId::Bell, unreadBadge);

    // Group 2: 智能与效率 (3 pages)
    addSection("nav_sec_smart", tr(locale, "cc.nav.group_smart", "智能与效率"), 8.0f);
    addNav("nav_ai_quota", PageId::AiQuota, tr(locale, "cc.nav.ai_quota", "AI 额度"), IconId::SparkGauge);
    addNav("nav_mail_verify", PageId::MailVerify, tr(locale, "cc.nav.mail_verify", "邮箱验证"), IconId::Mail);
    addNav("nav_health_reminders", PageId::HealthReminders, tr(locale, "cc.nav.health_reminders", "健康提醒"),
           IconId::Heart);

    // Group 3: 系统 (1 page)
    addSection("nav_sec_system", tr(locale, "cc.nav.group_system", "系统"), 8.0f);
    addNav("nav_system", PageId::System, tr(locale, "cc.nav.system", "系统与更新"), IconId::System);

    // Spacer pushing bottom controls to bottom
    YGNodeRef spacer = yb.addChild(navRail);
    YGNodeStyleSetFlexGrow(spacer, 1.0f);

    // Compact Light / Dark Connected Button Group above connection pill
    {
        LayoutItem item{};
        item.id = "theme_switcher";
        item.kind = LayoutItemKind::ThemeSegment;
        item.scrollable = false;
        item.interactive = true;
        item.selectedIndex = (state.themeMode == ThemeMode::Dark) ? 1 : 0;
        item.options = {tr(locale, "cc.theme.light", "浅色"), tr(locale, "cc.theme.dark", "深色")};
        item.radius = theme.radii.fullPill;
        YGNodeRef seg = yb.addBoundChild(navRail, std::move(item));
        YGNodeStyleSetHeight(seg, 32.0f);
        YGNodeStyleSetMargin(seg, YGEdgeBottom, 6.0f);
    }

    // Bottom Clickable Connection Status Pill (Connected / Offline / Reconnecting)
    {
        LayoutItem item{};
        item.id = "nav_footer";
        item.kind = LayoutItemKind::FooterCard;
        item.scrollable = false;
        item.interactive = true;
        item.active = state.live.connected;
        item.value = state.reconnecting ? 1.0f : 0.0f;
        item.title = state.reconnecting
                         ? tr(locale, "cc.nav.footer_reconnecting", "正在重连核心…")
                         : (state.live.connected ? tr(locale, "cc.nav.footer_connected", "已连接 island-core")
                                                 : tr(locale, "cc.nav.footer_offline", "未连接 · 点击重连"));
        item.subtitle = state.live.connected ? tr(locale, "cc.nav.footer_click_refresh", "点击刷新实时状态")
                                             : tr(locale, "cc.nav.footer_click_reconnect", "点击尝试重新连接");
        item.radius = theme.radii.fullPill;
        YGNodeRef pill = yb.addBoundChild(navRail, std::move(item));
        YGNodeStyleSetHeight(pill, 40.0f);
    }
}

void buildSearchResultsCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                            const ThemeTokens& theme, std::string_view locale) {
    if (state.searchInput.value.empty()) {
        return;
    }

    const auto results = searchSettingsCatalog(state.searchInput.value, locale, 8);
    const bool isEn = (locale == "en-US");

    YGNodeRef cardNode = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(cardNode, YGFlexDirectionColumn);
    setPadding(cardNode, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(cardNode, YGGutterRow, 8.0f);
    {
        LayoutItem card{};
        card.id = "card_search_results";
        card.kind = LayoutItemKind::BentoCard;
        card.title = tr(locale, "cc.search.results_title", "设置搜索结果");
        card.subtitle =
            isEn ? ("Query: \"" + state.searchInput.value + "\" · " + std::to_string(results.size()) + " matches")
                 : ("关键词：「" + state.searchInput.value + "」 · 共 " + std::to_string(results.size()) + " 项匹配");
        card.badge = std::to_string(results.size());
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(cardNode, std::move(card));
    }

    // Clear search action button row
    {
        YGNodeRef bar = yb.addChild(cardNode);
        YGNodeStyleSetFlexDirection(bar, YGFlexDirectionRow);
        YGNodeStyleSetJustifyContent(bar, YGJustifyFlexEnd);
        LayoutItem clr{};
        clr.id = "btn_search_clear";
        clr.kind = LayoutItemKind::HeroActionButton;
        clr.interactive = true;
        clr.title = tr(locale, "cc.search.clear", "清除搜索 (Esc)");
        clr.icon = IconId::RotateCcw;
        clr.radius = theme.radii.buttonPill;
        YGNodeRef n = yb.addBoundChild(bar, std::move(clr));
        YGNodeStyleSetWidth(n, 132.0f);
        YGNodeStyleSetHeight(n, 32.0f);
    }

    if (results.empty()) {
        LayoutItem empty{};
        empty.id = "search_results_empty";
        empty.kind = LayoutItemKind::JumpCard;
        empty.interactive = false;
        empty.title = tr(locale, "cc.search.no_results", "未找到匹配的设置项");
        empty.subtitle =
            tr(locale, "cc.search.no_results_sub", "试试输入：灵动岛、番茄钟、歌词、通知、额度、邮箱、喝水、快捷键");
        empty.icon = IconId::Search;
        empty.radius = theme.radii.innerTile;
        YGNodeRef n = yb.addBoundChild(cardNode, std::move(empty));
        YGNodeStyleSetHeight(n, 56.0f);
    } else {
        for (const auto& r : results) {
            LayoutItem item{};
            item.id = "search_result_" + r.id;
            item.kind = LayoutItemKind::JumpCard;
            item.interactive = true;
            item.title = r.title;
            item.subtitle = r.subtitle;
            item.badge = r.pageLabel;
            item.icon = IconId::ChevronRight;
            item.radius = theme.radii.innerTile;
            YGNodeRef n = yb.addBoundChild(cardNode, std::move(item));
            YGNodeStyleSetHeight(n, 54.0f);
        }
    }
}

void appendThemeMonetCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme,
                          bool twoCol);
void appendMaterialFrostCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol);
void appendPluginCardsCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                           const ThemeTokens& theme);

void appendMultiMonitorCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                            const ThemeTokens& theme) {
    const auto& s = state.store.settings();
    auto addSwitch = [&](YGNodeRef parent, std::string id, std::string title, std::string sub, bool on) {
        LayoutItem sw{};
        sw.id = std::move(id);
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = std::move(title);
        sw.subtitle = std::move(sub);
        sw.active = on;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(parent, std::move(sw));
        YGNodeStyleSetHeight(n, 39.0f);
    };

    YGNodeRef mmCard = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(mmCard, YGFlexDirectionColumn);
    setPadding(mmCard, 16.0f, 48.0f, 16.0f, 14.0f);
    YGNodeStyleSetGap(mmCard, YGGutterRow, 10.0f);
    {
        LayoutItem card{};
        card.id = "card_multi_monitor";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "多屏独立岛";
        card.subtitle = "支持仅主屏、跟随光标或多屏独立岛编排，按显示器配置开关、全屏避让与卡片同步策略";
        card.badge = std::string(multiMonitorModeLabel(s.multiMonitor.mode));
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(mmCard, std::move(card));
    }
    {
        LayoutItem seg{};
        seg.id = "seg_multi_monitor_mode";
        seg.kind = LayoutItemKind::SegmentedControl;
        seg.interactive = true;
        seg.title = "多屏模式";
        seg.selectedIndex = multiMonitorModeIndex(s.multiMonitor.mode);
        seg.options = {"仅主屏", "跟随光标", "多屏独立岛"};
        seg.radius = theme.radii.segmentedOuter;
        YGNodeRef n = yb.addBoundChild(mmCard, std::move(seg));
        YGNodeStyleSetHeight(n, 38.0f);
    }

    std::vector<DisplayInfo> monList = state.live.displays;
    if (monList.empty()) {
        monList.push_back(DisplayInfo{"DISPLAY1", R"(\\.\DISPLAY1)", "主显示器（默认）", true});
    }
    const std::size_t maxMon = std::min<std::size_t>(monList.size(), 4);
    for (std::size_t i = 0; i < maxMon; ++i) {
        const auto& mon = monList[i];
        const std::string monId = !mon.id.empty() ? mon.id : mon.device;
        const auto pol = s.multiMonitor.policyFor(monId);
        const std::string monTitle = mon.label.empty() ? monId : mon.label;
        const std::string monSub = std::string(mon.primary ? "主屏 · " : "副屏 · ") +
                                   std::string(visibilityRuleLabel(pol.visibility)) + " · " +
                                   std::string(cardSyncModeLabel(pol.syncMode));
        addSwitch(mmCard, "mm_mon_toggle_" + monId, monTitle, monSub, pol.enabled);

        YGNodeRef polRow = yb.addChild(mmCard);
        YGNodeStyleSetFlexDirection(polRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(polRow, YGGutterColumn, 8.0f);
        {
            LayoutItem fsChip{};
            fsChip.id = "mm_mon_fs_" + monId;
            fsChip.kind = LayoutItemKind::FilterChip;
            fsChip.interactive = true;
            fsChip.active = (pol.visibility == "HideOnFullscreen");
            fsChip.title = (pol.visibility == "HideOnFullscreen") ? "全屏隐藏：开" : "全屏隐藏：关";
            fsChip.radius = 14.0f;
            YGNodeRef fn = yb.addBoundChild(polRow, std::move(fsChip));
            YGNodeStyleSetWidth(fn, 136.0f);
            YGNodeStyleSetHeight(fn, 28.0f);

            LayoutItem syncChip{};
            syncChip.id = "mm_mon_sync_" + monId;
            syncChip.kind = LayoutItemKind::FilterChip;
            syncChip.interactive = true;
            syncChip.active = (pol.syncMode == "Independent");
            syncChip.title = (pol.syncMode == "Independent") ? "模式：独立卡片" : "模式：镜像主屏";
            syncChip.radius = 14.0f;
            YGNodeRef sn = yb.addBoundChild(polRow, std::move(syncChip));
            YGNodeStyleSetWidth(sn, 136.0f);
            YGNodeStyleSetHeight(sn, 28.0f);
        }
    }
}

void appendClipboardCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme,
                         bool twoCol) {
    const auto& s = state.store.settings();
    YGNodeRef cbCard = yb.addChild(parent);
    YGNodeStyleSetFlexDirection(cbCard, YGFlexDirectionColumn);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(cbCard, 1.0f);
        YGNodeStyleSetFlexBasis(cbCard, 0.0f);
    }
    setPadding(cbCard, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(cbCard, YGGutterRow, 10.0f);
    {
        LayoutItem card{};
        card.id = "card_clipboard_history";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "剪贴板历史";
        card.subtitle = formatClipboardSummary(state.live.clipboard, s.clipboard);
        card.badge = std::to_string(state.live.clipboard.totalCount) + " 条 · " +
                     std::to_string(state.live.clipboard.pinnedCount) + " 置顶";
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(cbCard, std::move(card));
    }

    {
        LayoutItem sw{};
        sw.id = "sw_clipboard_enabled";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "启用剪贴板历史监听";
        sw.subtitle = "自动捕获文本、图片与文件路径，支持置顶与一键回填";
        sw.active = s.clipboard.enabled;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem sl{};
        sl.id = "slider_clipboard_limit";
        sl.kind = LayoutItemKind::ThickSlider;
        sl.interactive = true;
        sl.title = "历史记录上限";
        sl.icon = IconId::Clock;
        sl.minValue = 10.0f;
        sl.maxValue = 200.0f;
        sl.value = static_cast<float>(std::clamp(s.clipboard.historyLimit, 10, 200));
        sl.valueText = std::to_string(std::clamp(s.clipboard.historyLimit, 10, 200)) + " 条";
        sl.radius = theme.radii.sliderTrack;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(sl));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    {
        const bool isRecording = (state.recordingHotkeyKey == "ClipboardHotkey");
        const std::string displayKey =
            isRecording ? "请按下快捷键…" : (s.hotkeys.clipboard.empty() ? "未设置" : s.hotkeys.clipboard);
        LayoutItem hk{};
        hk.id = "hk_clipboard_quick";
        hk.kind = LayoutItemKind::HotkeyRow;
        hk.interactive = true;
        hk.active = isRecording;
        hk.widgetId = "ClipboardHotkey";
        hk.title = "呼出快捷键";
        hk.subtitle = "点击录制或切换预设";
        hk.valueText = displayKey;
        hk.icon = IconId::Keyboard;
        hk.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(hk));
        YGNodeStyleSetHeight(n, 48.0f);
    }

    {
        LayoutItem sw{};
        sw.id = "sw_clipboard_ignore_sensitive";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "忽略敏感内容";
        sw.subtitle = "自动跳过密码管理器及私钥、API Token 等敏感片段";
        sw.active = s.clipboard.ignoreSensitive;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem clearBtn{};
        clearBtn.id = "btn_clipboard_clear";
        clearBtn.kind = LayoutItemKind::HeroActionButton;
        clearBtn.interactive = true;
        clearBtn.danger = true;
        clearBtn.title = "一键清空历史（保留置顶）";
        clearBtn.icon = IconId::Trash;
        clearBtn.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(clearBtn));
        YGNodeStyleSetHeight(n, 36.0f);
    }
}

void appendFileShelfCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme,
                         bool twoCol) {
    const auto& s = state.store.settings();
    YGNodeRef shCard = yb.addChild(parent);
    YGNodeStyleSetFlexDirection(shCard, YGFlexDirectionColumn);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(shCard, 1.0f);
        YGNodeStyleSetFlexBasis(shCard, 0.0f);
    }
    setPadding(shCard, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(shCard, YGGutterRow, 10.0f);
    {
        LayoutItem card{};
        card.id = "card_file_shelf";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "拖放文件中转架";
        card.subtitle = formatFileShelfSummary(state.live.fileShelf, s.fileShelf);
        card.badge = std::to_string(state.live.fileShelf.count) + " 个文件 · " +
                     formatByteSizeUtf8(state.live.fileShelf.totalSizeBytes);
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(shCard, std::move(card));
    }

    {
        LayoutItem sw{};
        sw.id = "sw_shelf_enabled";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "启用拖放文件中转架";
        sw.subtitle = "将文件拖至灵动岛即可暂存，支持跨应用拖出复制或移动";
        sw.active = s.fileShelf.enabled;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem sw{};
        sw.id = "sw_shelf_auto_expand";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "拖入时自动展开";
        sw.subtitle = "拖拽文件靠近灵动岛边缘时自动展开中转架接收区";
        sw.active = s.fileShelf.autoExpandOnDrag;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem sw{};
        sw.id = "sw_shelf_clear_on_exit";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "退出时自动清空";
        sw.subtitle = "关闭灵动岛时清理暂存列表，不保留跨会话记录";
        sw.active = s.fileShelf.clearOnExit;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem summaryRow{};
        summaryRow.id = "shelf_live_summary";
        summaryRow.kind = LayoutItemKind::QuotaSourceRow;
        summaryRow.title = "当前暂存统计";
        summaryRow.subtitle = formatFileShelfSummary(state.live.fileShelf, s.fileShelf);
        summaryRow.badge =
            state.live.fileShelf.oversizedWarning ? "大文件提醒" : (s.fileShelf.enabled ? "接收就绪" : "已关闭");
        summaryRow.value = s.fileShelf.maxItems > 0 ? std::clamp(static_cast<float>(state.live.fileShelf.count) *
                                                                     100.0f / static_cast<float>(s.fileShelf.maxItems),
                                                                 0.0f, 100.0f)
                                                    : 0.0f;
        summaryRow.active = s.fileShelf.enabled;
        summaryRow.icon = IconId::FolderOpen;
        summaryRow.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(summaryRow));
        YGNodeStyleSetHeight(n, 50.0f);
    }

    {
        LayoutItem clearBtn{};
        clearBtn.id = "btn_shelf_clear";
        clearBtn.kind = LayoutItemKind::HeroActionButton;
        clearBtn.interactive = true;
        clearBtn.danger = true;
        clearBtn.title = "一键清空中转架";
        clearBtn.icon = IconId::Trash;
        clearBtn.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(clearBtn));
        YGNodeStyleSetHeight(n, 36.0f);
    }
}

void buildIslandPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                     bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    const bool narrowStack = (!twoCol && state.viewportWidth < 520.0f);

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.island", "灵动岛");
        hdr.subtitle = state.live.connected ? "实时预览灵动岛形态，一站调节交互、光学材质、多屏与插件"
                                            : "灵动岛未运行 · 当前处于离线配置模式，修改将原子保存至 settings.json";
        hdr.badge = state.live.connected ? "实时同步中" : "灵动岛未运行";
        hdr.active = state.live.connected;
        hdr.danger = !state.live.connected;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    // 2. Top Connected Button Group Sub-Tabs (M3E Expressive)
    {
        LayoutItem seg{};
        seg.id = "seg_island_subtab";
        seg.kind = LayoutItemKind::SegmentedControl;
        seg.interactive = true;
        seg.selectedIndex = std::clamp(state.islandSubTab, 0, 2);
        seg.options = {"全部", "外观与材质", "多屏与插件"};
        seg.radius = theme.radii.segmentedOuter;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(seg));
        YGNodeStyleSetHeight(n, 40.0f);
    }

    auto addSwitch = [&](YGNodeRef parent, std::string id, std::string title, std::string sub, bool on) {
        LayoutItem sw{};
        sw.id = std::move(id);
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = std::move(title);
        sw.subtitle = std::move(sub);
        sw.active = on;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(parent, std::move(sw));
        YGNodeStyleSetHeight(n, 40.0f);
    };

    auto addSlider = [&](YGNodeRef parent, std::string id, std::string title, IconId icon, float val, float minV,
                         float maxV, std::string valText) {
        LayoutItem sl{};
        sl.id = std::move(id);
        sl.kind = LayoutItemKind::ThickSlider;
        sl.interactive = true;
        sl.title = std::move(title);
        sl.icon = icon;
        sl.value = val;
        sl.minValue = minV;
        sl.maxValue = maxV;
        sl.valueText = std::move(valText);
        sl.radius = theme.radii.sliderTrack;
        YGNodeRef n = yb.addBoundChild(parent, std::move(sl));
        YGNodeStyleSetHeight(n, 44.0f);
    };

    if (state.islandSubTab == 0) {
        // 3. Full-width Hero Interactive Island Preview Card (compact 16:10 height)
        YGNodeRef heroCard = yb.addChild(contentCol);
        YGNodeStyleSetHeight(heroCard, 212.0f);
        YGNodeStyleSetFlexDirection(heroCard, YGFlexDirectionColumn);
        setPaddingAll(heroCard, 16.0f);
        YGNodeStyleSetJustifyContent(heroCard, YGJustifyFlexEnd);
        {
            LayoutItem hero{};
            hero.id = "hero_preview";
            hero.kind = LayoutItemKind::HeroPreviewCard;
            hero.radius = theme.radii.heroCard;
            if (state.live.connected) {
                hero.title = state.live.title.empty() ? "灵动岛待机中" : state.live.title;
                if (!state.live.artist.empty() && !state.live.currentLine.empty()) {
                    hero.subtitle = state.live.artist + " · " + state.live.currentLine;
                } else if (!state.live.currentLine.empty()) {
                    hero.subtitle = state.live.currentLine;
                } else if (!state.live.artist.empty()) {
                    hero.subtitle = state.live.artist;
                } else {
                    hero.subtitle = "暂无媒体播放";
                }
                hero.badge =
                    std::string(state.live.isPlaying ? "正在播放" : "待机中") + " · " +
                    (s.persistent.enabled && s.persistent.stripStyle == "pill_grouped" ? std::string("常驻药丸 A")
                                                                                       : dockModeLabel(s.dockMode)) +
                    " · " + materialLabel(s.islandMaterial);
            } else {
                hero.title = "灵动岛未运行";
                hero.subtitle = "未检测到 LyricIsland.exe 进程，点击「启动灵动岛」恢复实时联动";
                hero.badge =
                    "离线模式 · " +
                    (s.persistent.enabled && s.persistent.stripStyle == "pill_grouped" ? std::string("常驻药丸 A")
                                                                                       : dockModeLabel(s.dockMode)) +
                    " · " + materialLabel(s.islandMaterial);
            }
            hero.active = state.live.expanded;
            yb.bindExisting(heroCard, std::move(hero));
        }

        YGNodeRef heroActions = yb.addChild(heroCard);
        YGNodeStyleSetFlexDirection(heroActions, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(heroActions, YGWrapWrap);
        YGNodeStyleSetJustifyContent(heroActions, YGJustifyFlexEnd);
        YGNodeStyleSetAlignItems(heroActions, YGAlignCenter);
        YGNodeStyleSetGap(heroActions, YGGutterAll, 8.0f);
        if (!narrowStack) {
            YGNodeStyleSetHeight(heroActions, 38.0f);
        }
        if (!state.live.connected) {
            LayoutItem launchBtn{};
            launchBtn.id = "btn_hero_launch_island";
            launchBtn.kind = LayoutItemKind::HeroActionButton;
            launchBtn.interactive = true;
            launchBtn.title = "启动灵动岛";
            launchBtn.icon = IconId::Island;
            launchBtn.active = true;
            launchBtn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(heroActions, std::move(launchBtn));
            YGNodeStyleSetWidth(n, 124.0f);
            YGNodeStyleSetHeight(n, 38.0f);
        }
        {
            // M3E Expressive SplitButton: primary expands/collapses island, secondary toggles visibility
            LayoutItem splitBtn{};
            splitBtn.id = "hero_toggle_expand";
            splitBtn.splitSecondaryId = "hero_toggle_visible";
            splitBtn.kind = LayoutItemKind::SplitButton;
            splitBtn.interactive = true;
            splitBtn.title = state.live.expanded ? "收起胶囊" : "展开大卡";
            splitBtn.subtitle = state.live.islandVisible ? "隐藏岛体" : "显示岛体";
            splitBtn.icon = IconId::Expand;
            splitBtn.active = state.live.connected;
            splitBtn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(heroActions, std::move(splitBtn));
            YGNodeStyleSetWidth(n, 178.0f);
            YGNodeStyleSetHeight(n, 38.0f);
        }

        // 4. Adaptive 2-Column Bento Row: Quick Toggles + Status | Docking & Dimensions
        YGNodeRef bentoRow = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(bentoRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
        YGNodeStyleSetGap(bentoRow, YGGutterAll, 14.0f);

        YGNodeRef leftCol = yb.addChild(bentoRow);
        YGNodeStyleSetFlexDirection(leftCol, YGFlexDirectionColumn);
        YGNodeStyleSetGap(leftCol, YGGutterRow, 14.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(leftCol, 1.04f);
            YGNodeStyleSetFlexBasis(leftCol, 0.0f);
        }

        // Quick Toggles Card (2x2)
        YGNodeRef togglesCard = yb.addChild(leftCol);
        YGNodeStyleSetFlexDirection(togglesCard, YGFlexDirectionColumn);
        setPadding(togglesCard, 16.0f, 50.0f, 16.0f, 14.0f);
        YGNodeStyleSetGap(togglesCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_quick_toggles";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "快捷控制";
            card.subtitle = "高频开关状态实时联动";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(togglesCard, std::move(card));
        }

        auto addTileRow = [&](const LayoutItem& a, const LayoutItem& b) {
            YGNodeRef row = yb.addChild(togglesCard);
            YGNodeStyleSetFlexDirection(row, narrowStack ? YGFlexDirectionColumn : YGFlexDirectionRow);
            YGNodeStyleSetGap(row, YGGutterAll, 10.0f);
            for (const auto& t : {a, b}) {
                YGNodeRef n = yb.addBoundChild(row, t);
                if (!narrowStack) {
                    YGNodeStyleSetFlexGrow(n, 1.0f);
                    YGNodeStyleSetFlexBasis(n, 0.0f);
                }
                YGNodeStyleSetHeight(n, 78.0f);
            }
        };

        LayoutItem tileVisible{};
        tileVisible.id = "tile_island_visible";
        tileVisible.kind = LayoutItemKind::QuickToggleTile;
        tileVisible.interactive = true;
        tileVisible.title = "灵动岛显示";
        tileVisible.subtitle = state.live.islandVisible ? "已开启" : "已隐藏";
        tileVisible.icon = IconId::Eye;
        tileVisible.active = state.live.islandVisible;
        tileVisible.radius = theme.radii.innerTile;

        LayoutItem tileTop{};
        tileTop.id = "tile_always_on_top";
        tileTop.kind = LayoutItemKind::QuickToggleTile;
        tileTop.interactive = true;
        tileTop.title = "窗口置顶";
        tileTop.subtitle = s.alwaysOnTop ? "始终置顶" : "普通层级";
        tileTop.icon = IconId::Pin;
        tileTop.active = s.alwaysOnTop;
        tileTop.radius = theme.radii.innerTile;

        LayoutItem tileFull{};
        tileFull.id = "tile_hide_fullscreen";
        tileFull.kind = LayoutItemKind::QuickToggleTile;
        tileFull.interactive = true;
        tileFull.title = "全屏避让";
        tileFull.subtitle = s.hideWhenFullscreen ? "全屏隐藏" : "保持显示";
        tileFull.icon = IconId::Fullscreen;
        tileFull.active = s.hideWhenFullscreen;
        tileFull.radius = theme.radii.innerTile;

        LayoutItem tileAnim{};
        tileAnim.id = "tile_animation";
        tileAnim.kind = LayoutItemKind::QuickToggleTile;
        tileAnim.interactive = true;
        tileAnim.title = "弹簧物理动画";
        tileAnim.subtitle = s.animation ? "8 轴弹簧" : "已关闭";
        tileAnim.icon = IconId::Sparkles;
        tileAnim.active = s.animation;
        tileAnim.radius = theme.radii.innerTile;

        addTileRow(tileVisible, tileTop);
        addTileRow(tileFull, tileAnim);

        // Compact Status Summary Row (3 mini cards)
        YGNodeRef statusRow = yb.addChild(leftCol);
        YGNodeStyleSetFlexDirection(statusRow, narrowStack ? YGFlexDirectionColumn : YGFlexDirectionRow);
        YGNodeStyleSetGap(statusRow, YGGutterAll, 10.0f);
        auto addStatusCard = [&](std::string id, std::string title, std::string val, IconId icon) {
            LayoutItem c{};
            c.id = std::move(id);
            c.kind = LayoutItemKind::StatusMiniCard;
            c.title = std::move(title);
            c.valueText = std::move(val);
            c.icon = icon;
            c.radius = 20.0f;
            YGNodeRef n = yb.addBoundChild(statusRow, std::move(c));
            if (!narrowStack) {
                YGNodeStyleSetFlexGrow(n, 1.0f);
                YGNodeStyleSetFlexBasis(n, 0.0f);
            }
            YGNodeStyleSetHeight(n, 82.0f);
        };
        addStatusCard("status_dock", "停靠模式", dockModeLabel(s.dockMode), IconId::Dock);
        addStatusCard("status_fs", "全屏状态", state.live.foregroundFullscreen ? "全屏避让中" : "桌面正常",
                      IconId::Fullscreen);
        addStatusCard("status_mat", "光学材质", materialLabel(s.islandMaterial), IconId::Palette);

        // Docking & Interaction Card (Left Column Bottom)
        YGNodeRef dockCard = yb.addChild(leftCol);
        YGNodeStyleSetFlexDirection(dockCard, YGFlexDirectionColumn);
        setPadding(dockCard, 16.0f, 48.0f, 16.0f, 14.0f);
        YGNodeStyleSetGap(dockCard, YGGutterRow, 6.0f);
        {
            LayoutItem card{};
            card.id = "card_dock_interaction";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "停靠与交互";
            card.subtitle = "停靠位置与展开收起触发策略";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(dockCard, std::move(card));
        }
        {
            LayoutItem seg{};
            seg.id = "seg_dock_mode";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "停靠模式";
            seg.selectedIndex = dockModeIndex(s.dockMode);
            seg.options = {"顶部", "侧边", "任务栏"};
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(dockCard, std::move(seg));
            YGNodeStyleSetHeight(n, 38.0f);
            YGNodeStyleSetMargin(n, YGEdgeBottom, 4.0f);
        }
        addSwitch(dockCard, "sw_hover_expand", "悬停自动展开", "鼠标移入胶囊时展开卡片", s.hoverExpand);
        addSwitch(dockCard, "sw_click_expand", "点击任意处展开", "单击岛体空白区域直接展开", s.clickAnywhereExpand);
        addSwitch(dockCard, "sw_hide_paused", "暂停时自动隐藏", "音乐暂停后自动收敛回待机态", s.hideWhenPaused);
        addSwitch(dockCard, "sw_hide_fullscreen", "全屏自动隐藏", "检测全屏游戏或视频时避让", s.hideWhenFullscreen);

        // Right Column: Dimensions & Quick Parameters
        YGNodeRef rightCol = yb.addChild(bentoRow);
        YGNodeStyleSetFlexDirection(rightCol, YGFlexDirectionColumn);
        YGNodeStyleSetGap(rightCol, YGGutterRow, 14.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(rightCol, 1.0f);
            YGNodeStyleSetFlexBasis(rightCol, 0.0f);
        }

        YGNodeRef dimCard = yb.addChild(rightCol);
        YGNodeStyleSetFlexDirection(dimCard, YGFlexDirectionColumn);
        setPadding(dimCard, 16.0f, 48.0f, 16.0f, 14.0f);
        YGNodeStyleSetGap(dimCard, YGGutterRow, 11.0f);
        {
            LayoutItem card{};
            card.id = "card_dimensions";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "尺寸与几何曲率";
            card.subtitle = "拖动滑块即时预览岛体形态变化";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(dimCard, std::move(card));
        }
        addSlider(dimCard, "slider_opacity", "岛体不透明度", IconId::Opacity, static_cast<float>(s.islandOpacity),
                  30.0f, 100.0f, std::to_string(s.islandOpacity) + "%");
        addSlider(dimCard, "slider_width", "胶囊紧凑宽度", IconId::Width, static_cast<float>(s.compactWidth), 180.0f,
                  420.0f, std::to_string(s.compactWidth) + " px");
        addSlider(dimCard, "slider_radius", "胶囊圆角半径", IconId::Radius, static_cast<float>(s.capsuleCornerRadius),
                  8.0f, 32.0f, std::to_string(s.capsuleCornerRadius) + " px");
        addSlider(dimCard, "slider_fontsize", "歌词字号大小", IconId::FontSize, static_cast<float>(s.fontSize), 11.0f,
                  20.0f, std::to_string(s.fontSize) + " pt");

        // Compact Material Preset Picker Card (Right Column Bottom)
        YGNodeRef quickMatCard = yb.addChild(rightCol);
        YGNodeStyleSetFlexDirection(quickMatCard, YGFlexDirectionColumn);
        setPadding(quickMatCard, 16.0f, 48.0f, 16.0f, 14.0f);
        YGNodeStyleSetGap(quickMatCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_lyrics_material";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "光学材质预设";
            card.subtitle = "一键切换灵动岛折射与磨砂质感";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(quickMatCard, std::move(card));
        }
        YGNodeRef matRow = yb.addChild(quickMatCard);
        YGNodeStyleSetFlexDirection(matRow, narrowStack ? YGFlexDirectionColumn : YGFlexDirectionRow);
        YGNodeStyleSetGap(matRow, YGGutterAll, 10.0f);
        auto addMaterial = [&](std::string id, std::string matId, std::string title, std::string sub) {
            LayoutItem m{};
            m.id = std::move(id);
            m.kind = LayoutItemKind::MaterialCard;
            m.interactive = true;
            m.title = std::move(title);
            m.subtitle = std::move(sub);
            m.materialId = matId;
            m.active = (s.islandMaterial == matId);
            m.radius = theme.radii.innerTile;
            YGNodeRef n = yb.addBoundChild(matRow, std::move(m));
            if (!narrowStack) {
                YGNodeStyleSetFlexGrow(n, 1.0f);
                YGNodeStyleSetFlexBasis(n, 0.0f);
            }
            YGNodeStyleSetHeight(n, 78.0f);
        };
        addMaterial("mat_smoked", "SmokedCrystal", "烟熏水晶", "深邃折射");
        addMaterial("mat_light", "LightField", "光场玻璃", "清透柔光");
        addMaterial("mat_acrylic", "AcrylicClassic", "经典亚克力", "轻盈磨砂");
        addSwitch(quickMatCard, "sw_reduce_motion", "减少动态效果", "降低弹性形变幅度以减轻视觉疲劳", s.reduceMotion);

        // 5. Stage 2: Persistent Mode Plan A (M3E Pill-Capsule Grouped Bar) Bento Card
        {
            const auto& pb = s.persistent;
            const int styleIdx = (pb.stripStyle == "stacked") ? 1 : (pb.stripStyle == "compact_line" ? 2 : 0);
            const int themeIdx = (pb.pillTheme == "dark") ? 1 : (pb.pillTheme == "light" ? 2 : 0);
            int orderIdx = 0;
            if (!pb.groupOrder.empty()) {
                if (pb.groupOrder.front() == "telemetry")
                    orderIdx = 1;
                else if (pb.groupOrder.front() == "env")
                    orderIdx = 2;
            }

            YGNodeRef perCard = yb.addChild(contentCol);
            YGNodeStyleSetFlexDirection(perCard, YGFlexDirectionColumn);
            setPadding(perCard, 16.0f, 52.0f, 16.0f, 16.0f);
            YGNodeStyleSetGap(perCard, YGGutterRow, 10.0f);
            {
                LayoutItem card{};
                card.id = "card_persistent_pill_bar";
                card.kind = LayoutItemKind::BentoCard;
                card.title = tr(locale, "cc.persistent.title", "常驻模式 · 药丸胶囊长条");
                card.subtitle = tr(locale, "cc.persistent.subtitle",
                                   "42px 外胶囊容纳三组独立圆角子胶囊，支持 Monet 动态取色、模块显隐与顺序编排");
                card.badge = pb.enabled ? tr(locale, "cc.persistent.badge_on", "方案 A 已启用")
                                        : tr(locale, "cc.persistent.badge_off", "仅活动时显示");
                card.radius = theme.radii.bentoCard;
                yb.bindExisting(perCard, std::move(card));
            }

            addSwitch(
                perCard, "sw_persistent_enabled", tr(locale, "cc.persistent.enabled", "启用常驻药丸胶囊长条"),
                tr(locale, "cc.persistent.enabled_sub", "桌面空闲时保持 42px 药丸长条常驻显示（与常驻状态强联动）"),
                pb.enabled);

            {
                LayoutItem seg{};
                seg.id = "seg_persistent_style";
                seg.kind = LayoutItemKind::SegmentedControl;
                seg.interactive = true;
                seg.title = tr(locale, "cc.persistent.style", "常驻长条样式");
                seg.selectedIndex = styleIdx;
                seg.options = {tr(locale, "cc.persistent.style_pill", "药丸胶囊 A"),
                               tr(locale, "cc.persistent.style_stacked", "双行拼接"),
                               tr(locale, "cc.persistent.style_compact", "单行极简")};
                seg.radius = theme.radii.segmentedOuter;
                YGNodeRef n = yb.addBoundChild(perCard, std::move(seg));
                YGNodeStyleSetHeight(n, 38.0f);
            }

            YGNodeRef segRow = yb.addChild(perCard);
            YGNodeStyleSetFlexDirection(segRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
            YGNodeStyleSetGap(segRow, YGGutterAll, 10.0f);
            {
                LayoutItem segTheme{};
                segTheme.id = "seg_persistent_theme";
                segTheme.kind = LayoutItemKind::SegmentedControl;
                segTheme.interactive = true;
                segTheme.title = tr(locale, "cc.persistent.theme", "外胶囊明暗主题");
                segTheme.selectedIndex = themeIdx;
                segTheme.options = {tr(locale, "cc.persistent.theme_auto", "自适应"),
                                    tr(locale, "cc.persistent.theme_dark", "深色烟熏"),
                                    tr(locale, "cc.persistent.theme_light", "浅色毛玻璃")};
                segTheme.radius = theme.radii.segmentedOuter;
                YGNodeRef n = yb.addBoundChild(segRow, std::move(segTheme));
                if (twoCol) {
                    YGNodeStyleSetFlexGrow(n, 1.0f);
                    YGNodeStyleSetFlexBasis(n, 0.0f);
                }
                YGNodeStyleSetHeight(n, 38.0f);
            }
            {
                LayoutItem segOrder{};
                segOrder.id = "seg_pill_order";
                segOrder.kind = LayoutItemKind::SegmentedControl;
                segOrder.interactive = true;
                segOrder.title = tr(locale, "cc.persistent.order", "子胶囊排列顺序");
                segOrder.selectedIndex = orderIdx;
                segOrder.options = {tr(locale, "cc.persistent.order_mte", "媒体·遥测·环境"),
                                    tr(locale, "cc.persistent.order_tme", "遥测·媒体·环境"),
                                    tr(locale, "cc.persistent.order_etm", "环境·遥测·媒体")};
                segOrder.radius = theme.radii.segmentedOuter;
                YGNodeRef n = yb.addBoundChild(segRow, std::move(segOrder));
                if (twoCol) {
                    YGNodeStyleSetFlexGrow(n, 1.0f);
                    YGNodeStyleSetFlexBasis(n, 0.0f);
                }
                YGNodeStyleSetHeight(n, 38.0f);
            }

            YGNodeRef modGrid = yb.addChild(perCard);
            YGNodeStyleSetFlexDirection(modGrid, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
            YGNodeStyleSetGap(modGrid, YGGutterAll, 10.0f);

            YGNodeRef modLeft = yb.addChild(modGrid);
            YGNodeStyleSetFlexDirection(modLeft, YGFlexDirectionColumn);
            YGNodeStyleSetGap(modLeft, YGGutterRow, 6.0f);
            if (twoCol) {
                YGNodeStyleSetFlexGrow(modLeft, 1.0f);
                YGNodeStyleSetFlexBasis(modLeft, 0.0f);
            }
            addSwitch(modLeft, "sw_pill_media", tr(locale, "cc.persistent.media", "媒体律动子胶囊"),
                      tr(locale, "cc.persistent.media_sub", "专辑封面、歌名/歌词与 4 条律动均衡器"), pb.showMedia);
            addSwitch(modLeft, "sw_pill_monet", tr(locale, "cc.persistent.monet", "Monet 专辑动态取色"),
                      tr(locale, "cc.persistent.monet_sub", "媒体子胶囊自动提取封面色调作为底色"), pb.monetTint);
            addSwitch(modLeft, "sw_pill_media_play_click",
                      tr(locale, "cc.persistent.media_play_click", "单击媒体胶囊切换播放"),
                      tr(locale, "cc.persistent.media_play_click_sub", "关闭时单击展开大卡，开启时直接播放/暂停"),
                      pb.mediaClickTogglePlay);
            addSwitch(modLeft, "sw_pill_clock", tr(locale, "cc.persistent.clock", "环境时钟"),
                      tr(locale, "cc.persistent.clock_sub", "右侧环境胶囊显示当前时间"), pb.showClock);
            addSwitch(modLeft, "sw_pill_weather", tr(locale, "cc.persistent.weather", "实时天气温度"),
                      tr(locale, "cc.persistent.weather_sub", "右侧环境胶囊显示天气与温度"), pb.showWeather);
            addSwitch(modLeft, "sw_pill_mic", tr(locale, "cc.persistent.mic", "麦克风一键静音按钮"),
                      tr(locale, "cc.persistent.mic_sub", "24×24 圆形按钮直接切换系统麦克风静音"), pb.showMic);

            YGNodeRef modRight = yb.addChild(modGrid);
            YGNodeStyleSetFlexDirection(modRight, YGFlexDirectionColumn);
            YGNodeStyleSetGap(modRight, YGGutterRow, 6.0f);
            if (twoCol) {
                YGNodeStyleSetFlexGrow(modRight, 1.0f);
                YGNodeStyleSetFlexBasis(modRight, 0.0f);
            }
            addSwitch(modRight, "sw_pill_cpu", tr(locale, "cc.persistent.cpu", "CPU 环形进度与主频"),
                      tr(locale, "cc.persistent.cpu_sub", "18×18 青色环形进度 + 占用率与频率"), pb.showCpu);
            addSwitch(modRight, "sw_pill_gpu", tr(locale, "cc.persistent.gpu", "GPU 环形进度与显存"),
                      tr(locale, "cc.persistent.gpu_sub", "18×18 靛蓝环形进度 + 占用率与显存"), pb.showGpu);
            addSwitch(modRight, "sw_pill_memory", tr(locale, "cc.persistent.memory", "内存环形进度与用量"),
                      tr(locale, "cc.persistent.memory_sub", "18×18 蔚蓝环形进度 + 占比与已用容量"), pb.showMemory);
            addSwitch(modRight, "sw_pill_network", tr(locale, "cc.persistent.network", "实时上下行网速"),
                      tr(locale, "cc.persistent.network_sub", "双行 ↑/↓ 实时网络吞吐速率"), pb.showNetwork);
            addSwitch(modRight, "sw_pill_pin", tr(locale, "cc.persistent.pin", "常驻锁定（Pin）按钮"),
                      tr(locale, "cc.persistent.pin_sub", "24×24 圆形按钮一键锁定防误收起"), pb.showPin);
            addSwitch(modRight, "sw_pill_avoid_max", tr(locale, "cc.persistent.avoid_max", "最大化窗口自动避让"),
                      tr(locale, "cc.persistent.avoid_max_sub", "前景窗口最大化时自动收敛避免遮挡标题栏"),
                      pb.avoidMaximized);
        }
    }

    if (state.islandSubTab == 0 || state.islandSubTab == 1) {
        if (state.islandSubTab == 1) {
            const auto& activeFont = resolveFontPreset(s.islandFontFamily);
            YGNodeRef heroCard = yb.addChild(contentCol);
            YGNodeStyleSetHeight(heroCard, 224.0f);
            YGNodeStyleSetFlexDirection(heroCard, YGFlexDirectionColumn);
            setPaddingAll(heroCard, 16.0f);
            YGNodeStyleSetJustifyContent(heroCard, YGJustifyFlexEnd);
            {
                LayoutItem hero{};
                hero.id = "appearance_hero_preview";
                hero.kind = LayoutItemKind::AppearanceHeroCard;
                hero.radius = theme.radii.heroCard;
                hero.title = state.live.title;
                hero.subtitle = state.live.artist + " · " + state.live.currentLine;
                hero.badge = materialLabel(s.islandMaterial) + " · " + std::string(activeFont.displayName) + " " +
                             std::to_string(s.fontSize) + "pt";
                hero.colorHex = s.islandDynamicSeedColor;
                hero.fontFamily = s.islandFontFamily;
                hero.active = state.live.expanded;
                yb.bindExisting(heroCard, std::move(hero));
            }
            YGNodeRef heroActions = yb.addChild(heroCard);
            YGNodeStyleSetFlexDirection(heroActions, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(heroActions, YGWrapWrap);
            YGNodeStyleSetJustifyContent(heroActions, YGJustifyFlexEnd);
            YGNodeStyleSetAlignItems(heroActions, YGAlignCenter);
            YGNodeStyleSetGap(heroActions, YGGutterAll, 8.0f);
            {
                LayoutItem expandBtn{};
                expandBtn.id = "appearance_toggle_expand";
                expandBtn.kind = LayoutItemKind::HeroActionButton;
                expandBtn.interactive = true;
                expandBtn.title = state.live.expanded ? "收起胶囊" : "展开大卡";
                expandBtn.icon = IconId::Expand;
                expandBtn.active = true;
                expandBtn.radius = theme.radii.buttonPill;
                YGNodeRef n = yb.addBoundChild(heroActions, std::move(expandBtn));
                YGNodeStyleSetWidth(n, 114.0f);
                YGNodeStyleSetHeight(n, 36.0f);
            }
            {
                LayoutItem resetBtn{};
                resetBtn.id = "appearance_reset_colors";
                resetBtn.kind = LayoutItemKind::HeroActionButton;
                resetBtn.interactive = true;
                resetBtn.title = "重置配色";
                resetBtn.icon = IconId::Refresh;
                resetBtn.active = false;
                resetBtn.radius = theme.radii.buttonPill;
                YGNodeRef n = yb.addBoundChild(heroActions, std::move(resetBtn));
                YGNodeStyleSetWidth(n, 114.0f);
                YGNodeStyleSetHeight(n, 36.0f);
            }
        }

        YGNodeRef midRow = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(midRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
        YGNodeStyleSetGap(midRow, YGGutterAll, 14.0f);
        appendThemeMonetCard(yb, midRow, state, theme, twoCol);
        appendMaterialFrostCard(yb, midRow, state, theme, twoCol);
    }

    if (state.islandSubTab == 0 || state.islandSubTab == 2) {
        appendMultiMonitorCard(yb, contentCol, state, theme);
        appendPluginCardsCard(yb, contentCol, state, theme);
    }
}

int widgetSizeIndex(std::string_view size) {
    if (size == "small") return 0;
    if (size == "large") return 2;
    return 1;
}

int widgetAnchorIndex(const DesktopWidgetItem& w) {
    const bool right = (w.x > 640);
    const bool bottom = (w.y > 420);
    if (!right && !bottom) return 0;
    if (right && !bottom) return 1;
    if (!right && bottom) return 2;
    return 3;
}

void buildWidgetsPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                      bool twoCol) {
    const auto& s = state.store.settings();
    const auto& widgets = s.desktopWidgets;

    // Resolve currently selected widget (fallback to first active widget)
    const DesktopWidgetItem* selected = nullptr;
    for (const auto& w : widgets) {
        if (w.id == state.selectedWidgetId) {
            selected = &w;
            break;
        }
    }
    if (!selected && !widgets.empty()) {
        selected = &widgets.front();
    }

    int visibleCount = 0;
    for (const auto& w : widgets) {
        if (!w.hidden) ++visibleCount;
    }
    const bool anyVisible = (visibleCount > 0);

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = "桌面组件";
        hdr.subtitle = "管理已启用组件与多屏位置参数，从 42 款原生画廊一键添加";
        hdr.badge = s.widgetSystemEnabled
                        ? ("已启用 " + std::to_string(widgets.size()) + " / " + std::to_string(kMaxDesktopWidgets))
                        : "组件系统已暂停";
        hdr.active = s.widgetSystemEnabled;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 48.0f);
    }

    // 2. Top Section: Active Widgets Management Card (Bento Card)
    {
        YGNodeRef activeCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(activeCard, YGFlexDirectionColumn);
        setPadding(activeCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(activeCard, YGGutterRow, 12.0f);
        {
            LayoutItem card{};
            card.id = "card_active_widgets";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "已启用组件";
            card.subtitle = "当前桌面共 " + std::to_string(widgets.size()) + " 个组件（" +
                            std::to_string(visibleCount) + " 个显示中）· 点击卡片选中编辑参数";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(activeCard, std::move(card));
        }

        // Quick action toolbar row inside Active Widgets Card
        YGNodeRef toolbar = yb.addChild(activeCard);
        YGNodeStyleSetFlexDirection(toolbar, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(toolbar, YGWrapWrap);
        YGNodeStyleSetAlignItems(toolbar, YGAlignCenter);
        YGNodeStyleSetGap(toolbar, YGGutterAll, 10.0f);

        auto addActionBtn = [&](std::string id, std::string title, IconId icon, bool primary, float w) {
            LayoutItem btn{};
            btn.id = std::move(id);
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = std::move(title);
            btn.icon = icon;
            btn.active = primary;
            btn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(toolbar, std::move(btn));
            YGNodeStyleSetWidth(n, w);
            YGNodeStyleSetHeight(n, 34.0f);
        };

        addActionBtn("btn_widgets_system", s.widgetSystemEnabled ? "组件系统已开启" : "组件系统已暂停", IconId::Widgets,
                     s.widgetSystemEnabled, 140.0f);
        addActionBtn("btn_widgets_toggle_all", anyVisible ? "全部隐藏" : "全部显示",
                     anyVisible ? IconId::EyeOff : IconId::Eye, false, 108.0f);
        addActionBtn("btn_widgets_reload", "重载组件", IconId::Refresh, false, 108.0f);

        if (widgets.empty()) {
            LayoutItem emptyHint{};
            emptyHint.id = "widgets_empty_hint";
            emptyHint.kind = LayoutItemKind::JumpCard;
            emptyHint.interactive = false;
            emptyHint.title = "桌面暂未摆放组件";
            emptyHint.subtitle = "从下方组件画廊中任选一款卡片，点击「添加」即可立即呈现在桌面上";
            emptyHint.icon = IconId::Widgets;
            emptyHint.radius = theme.radii.innerTile;
            YGNodeRef n = yb.addBoundChild(activeCard, std::move(emptyHint));
            YGNodeStyleSetHeight(n, 74.0f);
        } else {
            const std::size_t cols = twoCol ? 2 : 1;
            for (std::size_t i = 0; i < widgets.size(); i += cols) {
                YGNodeRef row = yb.addChild(activeCard);
                YGNodeStyleSetFlexDirection(row, YGFlexDirectionRow);
                YGNodeStyleSetGap(row, YGGutterColumn, 12.0f);

                for (std::size_t c = 0; c < cols; ++c) {
                    const std::size_t idx = i + c;
                    if (idx >= widgets.size()) {
                        YGNodeRef filler = yb.addChild(row);
                        YGNodeStyleSetFlexGrow(filler, 1.0f);
                        YGNodeStyleSetFlexBasis(filler, 0.0f);
                        continue;
                    }
                    const auto& w = widgets[idx];
                    const auto* entry = findWidgetCatalogEntry(w.kind);
                    const bool isSel = (selected && selected->id == w.id);
                    const std::string dispLabel = resolveWidgetDisplayLabel(state.live.displays, w.displayId);

                    YGNodeRef cardNode = yb.addChild(row);
                    YGNodeStyleSetFlexGrow(cardNode, 1.0f);
                    YGNodeStyleSetFlexBasis(cardNode, 0.0f);
                    YGNodeStyleSetHeight(cardNode, 78.0f);
                    YGNodeStyleSetFlexDirection(cardNode, YGFlexDirectionRow);
                    YGNodeStyleSetAlignItems(cardNode, YGAlignCenter);
                    setPadding(cardNode, 12.0f, 10.0f, 12.0f, 10.0f);
                    YGNodeStyleSetGap(cardNode, YGGutterColumn, 8.0f);

                    LayoutItem item{};
                    item.id = "wcard_select_" + w.id;
                    item.kind = LayoutItemKind::ActiveWidgetCard;
                    item.interactive = true;
                    item.active = isSel;
                    item.widgetId = w.id;
                    item.widgetKind = w.kind;
                    item.materialId = w.material;
                    item.title = widgetKindDisplayName(w.kind);
                    item.subtitle = std::string(widgetSizeGridLabel(w.size)) + " · " + dispLabel + " · " +
                                    std::string(widgetMaterialDisplayLabel(w.material));
                    item.badge = w.hidden ? "已隐藏" : "显示中";
                    item.icon = entry ? entry->icon : IconId::Widgets;
                    item.archetype = entry ? entry->archetype : WidgetPreviewArchetype::QuickMatrix;
                    item.radius = theme.radii.innerTile;
                    yb.bindExisting(cardNode, std::move(item));

                    YGNodeRef spacer = yb.addChild(cardNode);
                    YGNodeStyleSetFlexGrow(spacer, 1.0f);

                    // Visibility toggle button
                    {
                        LayoutItem vis{};
                        vis.id = "wcard_vis_" + w.id;
                        vis.kind = LayoutItemKind::WidgetIconButton;
                        vis.interactive = true;
                        vis.active = !w.hidden;
                        vis.widgetId = w.id;
                        vis.icon = w.hidden ? IconId::EyeOff : IconId::Eye;
                        vis.radius = 10.0f;
                        YGNodeRef bn = yb.addBoundChild(cardNode, std::move(vis));
                        YGNodeStyleSetWidth(bn, 32.0f);
                        YGNodeStyleSetHeight(bn, 32.0f);
                        YGNodeStyleSetFlexShrink(bn, 0.0f);
                    }
                    // Remove button
                    {
                        LayoutItem rm{};
                        rm.id = "wcard_rm_" + w.id;
                        rm.kind = LayoutItemKind::WidgetIconButton;
                        rm.interactive = true;
                        rm.danger = true;
                        rm.widgetId = w.id;
                        rm.icon = IconId::Trash;
                        rm.radius = 10.0f;
                        YGNodeRef bn = yb.addBoundChild(cardNode, std::move(rm));
                        YGNodeStyleSetWidth(bn, 32.0f);
                        YGNodeStyleSetHeight(bn, 32.0f);
                        YGNodeStyleSetFlexShrink(bn, 0.0f);
                    }
                }
            }
        }
    }

    // 3. Middle Section: Selected Widget Parameter & Multi-Monitor Layout Editor Card
    if (selected != nullptr) {
        const std::string effectiveSize = resolveWidgetSizeForKind(selected->kind, selected->size);
        const auto [bw, bh] = widgetSizeDimensions(effectiveSize);
        const std::string dispLabel = resolveWidgetDisplayLabel(state.live.displays, selected->displayId);

        YGNodeRef editorCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(editorCard, YGFlexDirectionColumn);
        setPadding(editorCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(editorCard, YGGutterRow, 14.0f);
        {
            LayoutItem card{};
            card.id = "card_widget_editor";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "组件参数与多屏布局";
            card.subtitle = "正在编辑：" + widgetKindDisplayName(selected->kind) + " (" + selected->id + ") · " +
                            std::to_string(bw) + "×" + std::to_string(bh) + " px · " + dispLabel;
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(editorCard, std::move(card));
        }

        YGNodeRef colsRow = yb.addChild(editorCard);
        YGNodeStyleSetFlexDirection(colsRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
        YGNodeStyleSetGap(colsRow, YGGutterAll, 16.0f);

        // Left Column: Size, Material, Display, Corner Snap segmented selectors
        YGNodeRef leftCol = yb.addChild(colsRow);
        YGNodeStyleSetFlexDirection(leftCol, YGFlexDirectionColumn);
        YGNodeStyleSetGap(leftCol, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(leftCol, 1.0f);
            YGNodeStyleSetFlexBasis(leftCol, 0.0f);
        }

        auto addLabeledSeg = [&](std::string id, std::string title, std::vector<std::string> opts, int selIdx) {
            LayoutItem seg{};
            seg.id = std::move(id);
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = std::move(title);
            seg.options = std::move(opts);
            seg.selectedIndex = selIdx;
            seg.widgetId = selected->id;
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(leftCol, std::move(seg));
            YGNodeStyleSetHeight(n, 58.0f);
        };

        std::vector<std::string> sizeOpts = {"小 2×2", "大 4×2"};
        if (widgetSupportsLargeSize(selected->kind)) {
            sizeOpts.push_back("特大 4×4");
        }
        addLabeledSeg("seg_widget_size", "尺寸规格", std::move(sizeOpts),
                      std::min(widgetSizeIndex(effectiveSize), widgetSizeOptionCount(selected->kind) - 1));
        addLabeledSeg("seg_widget_material", "外观材质", {"纯黑曜石", "纯白极简", "ColorOS 17 浅色", "ColorOS 17 深色"},
                      widgetMaterialIndex(selected->material));

        // Build target display options from live displays (up to 3 options)
        std::vector<std::string> dispOpts;
        int dispSelIdx = 0;
        if (state.live.displays.empty()) {
            dispOpts = {"主显示器（默认）"};
            dispSelIdx = 0;
        } else {
            const std::size_t limit = std::min<std::size_t>(state.live.displays.size(), 3);
            for (std::size_t i = 0; i < limit; ++i) {
                const auto& d = state.live.displays[i];
                dispOpts.push_back(d.label.empty() ? ("显示器 " + std::to_string(i + 1)) : d.label);
                if (!selected->displayId.empty() && (selected->displayId == d.id || selected->displayId == d.device)) {
                    dispSelIdx = static_cast<int>(i);
                } else if (selected->displayId.empty() && d.primary) {
                    dispSelIdx = static_cast<int>(i);
                }
            }
        }
        addLabeledSeg("seg_widget_display", "目标显示器", std::move(dispOpts), dispSelIdx);
        addLabeledSeg("seg_widget_anchor", "快速吸附位置", {"左上", "右上", "左下", "右下"},
                      widgetAnchorIndex(*selected));

        // Right Column: Opacity, Scale, X, Y ThickSliders + Lock Switch
        YGNodeRef rightCol = yb.addChild(colsRow);
        YGNodeStyleSetFlexDirection(rightCol, YGFlexDirectionColumn);
        YGNodeStyleSetGap(rightCol, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(rightCol, 1.0f);
            YGNodeStyleSetFlexBasis(rightCol, 0.0f);
        }

        auto addSlider = [&](std::string id, std::string title, IconId icon, float val, float minV, float maxV,
                             std::string valText) {
            LayoutItem sl{};
            sl.id = std::move(id);
            sl.kind = LayoutItemKind::ThickSlider;
            sl.interactive = true;
            sl.title = std::move(title);
            sl.icon = icon;
            sl.value = val;
            sl.minValue = minV;
            sl.maxValue = maxV;
            sl.valueText = std::move(valText);
            sl.widgetId = selected->id;
            sl.radius = theme.radii.sliderTrack;
            YGNodeRef n = yb.addBoundChild(rightCol, std::move(sl));
            YGNodeStyleSetHeight(n, 44.0f);
        };

        const int opPct = static_cast<int>(std::lround(selected->opacity * 100.0));
        const int scPct = static_cast<int>(std::lround(selected->scale * 100.0));
        addSlider("slider_widget_opacity", "不透明度", IconId::Opacity, static_cast<float>(opPct), 5.0f, 100.0f,
                  std::to_string(opPct) + "%");
        addSlider("slider_widget_scale", "缩放比例", IconId::Expand, static_cast<float>(scPct), 75.0f, 200.0f,
                  std::to_string(scPct) + "%");
        addSlider("slider_widget_x", "水平坐标 X", IconId::Width, static_cast<float>(std::clamp(selected->x, 0, 1920)),
                  0.0f, 1920.0f, std::to_string(selected->x) + " px");
        addSlider("slider_widget_y", "垂直坐标 Y", IconId::Monitor,
                  static_cast<float>(std::clamp(selected->y, 0, 1080)), 0.0f, 1080.0f,
                  std::to_string(selected->y) + " px");

        {
            LayoutItem sw{};
            sw.id = "sw_widget_locked";
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = "锁定桌面位置";
            sw.subtitle = "开启后防止在桌面上误拖动偏移";
            sw.active = selected->locked;
            sw.widgetId = selected->id;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(rightCol, std::move(sw));
            YGNodeStyleSetHeight(n, 39.0f);
        }
    }

    // 4. Bottom Section: Categorized Desktop Widget Gallery (Bento Grid)
    {
        YGNodeRef galleryCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(galleryCard, YGFlexDirectionColumn);
        setPadding(galleryCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(galleryCard, YGGutterRow, 14.0f);
        {
            LayoutItem card{};
            card.id = "card_widget_gallery";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "桌面组件画廊";
            card.subtitle = "按分类浏览全部 42 款组件 · 同心超椭圆视觉预览 · 点击一键添加";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(galleryCard, std::move(card));
        }

        // Category Filter Capsule Pills
        YGNodeRef chipRow = yb.addChild(galleryCard);
        YGNodeStyleSetFlexDirection(chipRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(chipRow, YGWrapWrap);
        YGNodeStyleSetGap(chipRow, YGGutterAll, 8.0f);

        struct CatMeta {
            const char* id;
            WidgetCategory cat;
            float width;
        };
        const CatMeta cats[] = {
            {"cat_all", WidgetCategory::All, 96.0f},
            {"cat_clock", WidgetCategory::ClockCalendar, 132.0f},
            {"cat_music", WidgetCategory::MusicDesktop, 126.0f},
            {"cat_system", WidgetCategory::SystemMonitor, 122.0f},
            {"cat_weather", WidgetCategory::WeatherTools, 122.0f},
        };
        for (const auto& cm : cats) {
            LayoutItem chip{};
            chip.id = cm.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = (state.widgetCategory == cm.cat);
            chip.title =
                std::string(widgetCategoryLabel(cm.cat)) + " (" + std::to_string(widgetCategoryCount(cm.cat)) + ")";
            chip.radius = 17.0f;
            YGNodeRef n = yb.addBoundChild(chipRow, std::move(chip));
            YGNodeStyleSetWidth(n, cm.width);
            YGNodeStyleSetHeight(n, 34.0f);
        }

        // Filtered Bento Gallery Grid
        const auto entries = filterWidgetCatalog(state.widgetCategory);
        const std::size_t cols = twoCol ? 3 : 1;
        const bool atLimit = (widgets.size() >= kMaxDesktopWidgets);

        for (std::size_t i = 0; i < entries.size(); i += cols) {
            YGNodeRef row = yb.addChild(galleryCard);
            YGNodeStyleSetFlexDirection(row, YGFlexDirectionRow);
            YGNodeStyleSetGap(row, YGGutterColumn, 12.0f);

            for (std::size_t c = 0; c < cols; ++c) {
                const std::size_t idx = i + c;
                if (idx >= entries.size()) {
                    YGNodeRef filler = yb.addChild(row);
                    YGNodeStyleSetFlexGrow(filler, 1.0f);
                    YGNodeStyleSetFlexBasis(filler, 0.0f);
                    continue;
                }
                const auto* entry = entries[idx];
                int placedCount = 0;
                for (const auto& w : widgets) {
                    if (w.kind == entry->kind) ++placedCount;
                }

                LayoutItem card{};
                card.id = "wgallery_add_" + std::string(entry->kind);
                card.kind = LayoutItemKind::WidgetGalleryCard;
                card.interactive = !atLimit;
                card.active = (placedCount > 0);
                card.widgetKind = std::string(entry->kind);
                card.title = std::string(entry->title);
                card.subtitle = std::string(entry->description);
                card.options = {std::string(widgetCategoryLabel(entry->category))};
                card.badge = std::string(widgetSizeGridLabel(entry->defaultSize));
                if (atLimit) {
                    card.valueText = "已达上限";
                } else if (placedCount > 0) {
                    card.valueText = "已添 ×" + std::to_string(placedCount);
                } else {
                    card.valueText = "添加";
                }
                card.icon = entry->icon;
                card.archetype = entry->archetype;
                card.radius = theme.radii.innerTile;

                YGNodeRef n = yb.addBoundChild(row, std::move(card));
                YGNodeStyleSetFlexGrow(n, 1.0f);
                YGNodeStyleSetFlexBasis(n, 0.0f);
                YGNodeStyleSetHeight(n, 118.0f);
            }
        }
    }
}

int settingsThemeIndex(std::string_view theme) {
    if (theme == "Dark") return 1;
    if (theme == "System") return 2;
    return 0;
}

int colorSourceIndex(std::string_view src) {
    if (src == "System") return 1;
    if (src == "Custom") return 2;
    return 0;
}

[[maybe_unused]] std::string colorSourceLabel(std::string_view src) {
    if (src == "System") return "系统强调色";
    if (src == "Custom") return "自选主色";
    return "专辑封面取色";
}

void appendThemeMonetCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme,
                          bool twoCol) {
    const auto& s = state.store.settings();
    const uint32_t seedRgb = parseHexColor(s.islandDynamicSeedColor, 0xA9E6CDu);
    const HslColor seedHsl = rgbToHsl(seedRgb);

    auto addSlider = [&](YGNodeRef p, std::string id, std::string title, IconId icon, float val, float minV, float maxV,
                         std::string valText) {
        LayoutItem sl{};
        sl.id = std::move(id);
        sl.kind = LayoutItemKind::ThickSlider;
        sl.interactive = true;
        sl.title = std::move(title);
        sl.icon = icon;
        sl.value = val;
        sl.minValue = minV;
        sl.maxValue = maxV;
        sl.valueText = std::move(valText);
        sl.radius = theme.radii.sliderTrack;
        YGNodeRef n = yb.addBoundChild(p, std::move(sl));
        YGNodeStyleSetHeight(n, 44.0f);
    };

    auto addSwitch = [&](YGNodeRef p, std::string id, std::string title, std::string sub, bool on) {
        LayoutItem sw{};
        sw.id = std::move(id);
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = std::move(title);
        sw.subtitle = std::move(sub);
        sw.active = on;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(p, std::move(sw));
        YGNodeStyleSetHeight(n, 40.0f);
    };

    YGNodeRef monetCard = yb.addChild(parent);
    YGNodeStyleSetFlexDirection(monetCard, YGFlexDirectionColumn);
    setPadding(monetCard, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(monetCard, YGGutterRow, 10.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(monetCard, 1.0f);
        YGNodeStyleSetFlexBasis(monetCard, 0.0f);
    }
    {
        LayoutItem card{};
        card.id = "card_theme_monet";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "主题与 Monet 动态取色";
        card.subtitle = "切换浅深主题、专辑取色策略与 ColorOS 17 清透色板";
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(monetCard, std::move(card));
    }

    {
        LayoutItem seg{};
        seg.id = "seg_settings_theme";
        seg.kind = LayoutItemKind::SegmentedControl;
        seg.interactive = true;
        seg.title = "界面主题模式";
        seg.selectedIndex = settingsThemeIndex(s.settingsTheme);
        seg.options = {"浅色", "深色", "跟随系统"};
        seg.radius = theme.radii.segmentedOuter;
        YGNodeRef n = yb.addBoundChild(monetCard, std::move(seg));
        YGNodeStyleSetHeight(n, 58.0f);
    }

    {
        LayoutItem seg{};
        seg.id = "seg_color_source";
        seg.kind = LayoutItemKind::SegmentedControl;
        seg.interactive = true;
        seg.title = "灵动岛取色来源";
        seg.selectedIndex = colorSourceIndex(s.islandColorSource);
        seg.options = {"专辑封面", "系统强调色", "自选主色"};
        seg.radius = theme.radii.segmentedOuter;
        YGNodeRef n = yb.addBoundChild(monetCard, std::move(seg));
        YGNodeStyleSetHeight(n, 58.0f);
    }

    const auto& swatches = colorSwatchPresets();
    const std::size_t swatchCols = (!twoCol && state.viewportWidth < 460.0f) ? 2 : 4;
    const std::size_t swatchRows = (swatches.size() + swatchCols - 1) / swatchCols;
    for (std::size_t rowIdx = 0; rowIdx < swatchRows; ++rowIdx) {
        YGNodeRef swRow = yb.addChild(monetCard);
        YGNodeStyleSetFlexDirection(swRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(swRow, YGGutterColumn, 8.0f);
        for (std::size_t colIdx = 0; colIdx < swatchCols; ++colIdx) {
            const auto& preset = swatches[rowIdx * swatchCols + colIdx];
            LayoutItem sw{};
            sw.id = std::string(preset.id);
            sw.kind = LayoutItemKind::ColorSwatch;
            sw.interactive = true;
            sw.title = std::string(preset.name);
            sw.colorHex = std::string(preset.hex);
            sw.active = (s.islandDynamicSeedColor == preset.hex);
            sw.radius = 13.0f;
            YGNodeRef n = yb.addBoundChild(swRow, std::move(sw));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetFlexBasis(n, 0.0f);
            YGNodeStyleSetHeight(n, 54.0f);
        }
    }

    const int hueInt = static_cast<int>(std::lround(seedHsl.h)) % 360;
    const int satInt = std::clamp(static_cast<int>(std::lround(seedHsl.s)), 15, 100);
    addSlider(monetCard, "slider_accent_hue", "自定义色相", IconId::Droplet, static_cast<float>(hueInt), 0.0f, 360.0f,
              std::to_string(hueInt) + "° · " + s.islandDynamicSeedColor);
    addSlider(monetCard, "slider_accent_sat", "色彩饱和度", IconId::Contrast, static_cast<float>(satInt), 15.0f, 100.0f,
              std::to_string(satInt) + "%");

    addSwitch(monetCard, "sw_cc_monet", "控制中心 Monet 配色", "界面强调色随自选或专辑主色柔和联动",
              s.controlCenterMonetEnabled);
    addSwitch(monetCard, "sw_expanded_monet", "展开卡片专辑取色", "大卡背景与进度条实时提取专辑主色调",
              s.expandedMonetEnabled);
    addSwitch(monetCard, "sw_cover_bg", "胶囊封面氛围底色", "收起态胶囊同步映射轻柔封面主色", s.coverBackground);
    addSwitch(monetCard, "sw_lyric_cover_color", "歌词随封面流光高亮", "歌词高亮自动适配当前专辑提取色板",
              s.lyricColorFromCover);
}

void appendMaterialFrostCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol) {
    const auto& s = state.store.settings();

    auto addSlider = [&](YGNodeRef p, std::string id, std::string title, IconId icon, float val, float minV, float maxV,
                         std::string valText) {
        LayoutItem sl{};
        sl.id = std::move(id);
        sl.kind = LayoutItemKind::ThickSlider;
        sl.interactive = true;
        sl.title = std::move(title);
        sl.icon = icon;
        sl.value = val;
        sl.minValue = minV;
        sl.maxValue = maxV;
        sl.valueText = std::move(valText);
        sl.radius = theme.radii.sliderTrack;
        YGNodeRef n = yb.addBoundChild(p, std::move(sl));
        YGNodeStyleSetHeight(n, 44.0f);
    };

    auto addSwitch = [&](YGNodeRef p, std::string id, std::string title, std::string sub, bool on) {
        LayoutItem sw{};
        sw.id = std::move(id);
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = std::move(title);
        sw.subtitle = std::move(sub);
        sw.active = on;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(p, std::move(sw));
        YGNodeStyleSetHeight(n, 40.0f);
    };

    YGNodeRef matCard = yb.addChild(parent);
    YGNodeStyleSetFlexDirection(matCard, YGFlexDirectionColumn);
    setPadding(matCard, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(matCard, YGGutterRow, 10.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(matCard, 1.0f);
        YGNodeStyleSetFlexBasis(matCard, 0.0f);
    }
    {
        LayoutItem card{};
        card.id = "card_material_frost";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "材质与通透磨砂";
        card.subtitle = "灵动岛光学材质预设与磨砂、透明度、圆角精调";
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(matCard, std::move(card));
    }

    const bool narrowAppMat = (!twoCol && state.viewportWidth < 520.0f);
    YGNodeRef matRow = yb.addChild(matCard);
    YGNodeStyleSetFlexDirection(matRow, narrowAppMat ? YGFlexDirectionColumn : YGFlexDirectionRow);
    YGNodeStyleSetGap(matRow, YGGutterAll, 10.0f);
    auto addMaterial = [&](std::string id, std::string matId, std::string title, std::string sub) {
        LayoutItem m{};
        m.id = std::move(id);
        m.kind = LayoutItemKind::MaterialCard;
        m.interactive = true;
        m.title = std::move(title);
        m.subtitle = std::move(sub);
        m.materialId = matId;
        m.active = (s.islandMaterial == matId);
        m.radius = theme.radii.innerTile;
        YGNodeRef n = yb.addBoundChild(matRow, std::move(m));
        if (!narrowAppMat) {
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetFlexBasis(n, 0.0f);
        }
        YGNodeStyleSetHeight(n, 80.0f);
    };
    addMaterial("app_mat_smoked", "SmokedCrystal", "烟熏水晶", "深邃折射");
    addMaterial("app_mat_light", "LightField", "光场玻璃", "清透柔光");
    addMaterial("app_mat_acrylic", "AcrylicClassic", "经典亚克力", "轻盈磨砂");

    addSlider(matCard, "slider_app_opacity", "岛体不透明度", IconId::Opacity, static_cast<float>(s.islandOpacity),
              30.0f, 100.0f, std::to_string(s.islandOpacity) + "%");
    addSlider(matCard, "slider_card_frost", "玻璃磨砂模糊", IconId::Layers, static_cast<float>(s.acrylicCardFrost),
              0.0f, 100.0f, std::to_string(s.acrylicCardFrost) + "%");
    addSlider(matCard, "slider_card_acrylic", "亚克力叠层强度", IconId::Sparkles,
              static_cast<float>(s.acrylicCardOpacity), 0.0f, 100.0f, std::to_string(s.acrylicCardOpacity) + "%");
    addSlider(matCard, "slider_capsule_radius", "胶囊圆角半径", IconId::Radius,
              static_cast<float>(s.capsuleCornerRadius), 8.0f, 32.0f, std::to_string(s.capsuleCornerRadius) + " px");
    addSlider(matCard, "slider_expanded_radius", "展开卡片圆角", IconId::Radius,
              static_cast<float>(s.expandedCornerRadius), 8.0f, 48.0f, std::to_string(s.expandedCornerRadius) + " px");

    addSwitch(matCard, "sw_cover_overlay", "封面磨砂氛围叠层", "展开卡片叠加柔焦专辑光影与高光层次",
              s.expandedCoverOverlay);
    addSwitch(matCard, "sw_music_glow", "边缘高光与呼吸光晕", "播放音乐时外围呈现柔和流光阴影", s.musicGlowEnabled);
    addSwitch(matCard, "sw_high_contrast", "高对比度色彩增强", "强化动态取色文字与描边对比度以提升可读性",
              s.dynamicColorHighContrast);
}

void appendTypographyCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                          const ThemeTokens& theme, bool twoCol) {
    const auto& s = state.store.settings();
    const auto& activeFont = resolveFontPreset(s.islandFontFamily);

    auto addSlider = [&](YGNodeRef p, std::string id, std::string title, IconId icon, float val, float minV, float maxV,
                         std::string valText) {
        LayoutItem sl{};
        sl.id = std::move(id);
        sl.kind = LayoutItemKind::ThickSlider;
        sl.interactive = true;
        sl.title = std::move(title);
        sl.icon = icon;
        sl.value = val;
        sl.minValue = minV;
        sl.maxValue = maxV;
        sl.valueText = std::move(valText);
        sl.radius = theme.radii.sliderTrack;
        YGNodeRef n = yb.addBoundChild(p, std::move(sl));
        YGNodeStyleSetHeight(n, 44.0f);
    };

    auto addSwitch = [&](YGNodeRef p, std::string id, std::string title, std::string sub, bool on) {
        LayoutItem sw{};
        sw.id = std::move(id);
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = std::move(title);
        sw.subtitle = std::move(sub);
        sw.active = on;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(p, std::move(sw));
        YGNodeStyleSetHeight(n, 40.0f);
    };

    YGNodeRef typoCard = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(typoCard, YGFlexDirectionColumn);
    setPadding(typoCard, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(typoCard, YGGutterRow, 12.0f);
    {
        LayoutItem card{};
        card.id = "card_typography";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "字体与歌词排版";
        card.subtitle = "同步灵动岛中英文字体、字号层级、双语译文与逐字高亮";
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(typoCard, std::move(card));
    }

    const auto& fonts = fontPresets();
    const std::size_t cols = twoCol ? 3 : 2;
    const std::size_t rows = (fonts.size() + cols - 1) / cols;
    for (std::size_t r = 0; r < rows; ++r) {
        YGNodeRef fRow = yb.addChild(typoCard);
        YGNodeStyleSetFlexDirection(fRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(fRow, YGGutterColumn, 10.0f);
        for (std::size_t c = 0; c < cols; ++c) {
            const std::size_t idx = r * cols + c;
            if (idx >= fonts.size()) {
                YGNodeRef spacer = yb.addChild(fRow);
                YGNodeStyleSetFlexGrow(spacer, 1.0f);
                YGNodeStyleSetFlexBasis(spacer, 0.0f);
                continue;
            }
            const auto& fp = fonts[idx];
            const bool isActive =
                (fp.familyValue.empty() ? (s.islandFontFamily.empty() || s.islandFontFamily == "Noto Sans SC")
                                        : (s.islandFontFamily == fp.familyValue));
            LayoutItem fc{};
            fc.id = std::string(fp.id);
            fc.kind = LayoutItemKind::FontOptionCard;
            fc.interactive = true;
            fc.title = std::string(fp.displayName);
            fc.subtitle = std::string(fp.subtitle);
            fc.badge = std::string(fp.specimen);
            fc.fontFamily = std::string(fp.familyValue);
            fc.active = isActive;
            fc.radius = theme.radii.innerTile;
            YGNodeRef n = yb.addBoundChild(fRow, std::move(fc));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetFlexBasis(n, 0.0f);
            YGNodeStyleSetHeight(n, 70.0f);
        }
    }

    {
        LayoutItem spec{};
        spec.id = "typo_preview";
        spec.kind = LayoutItemKind::TypographyPreviewCard;
        spec.title = state.live.currentLine;
        spec.subtitle = s.chineseTwoLine ? "海风拂过群岛，月光落在指尖的旋律之上"
                                         : "Soft breeze over DotIsle · Native C++23 Typography";
        spec.badge = std::string(activeFont.displayName) + " · " + std::to_string(s.fontSize) + "pt";
        spec.valueText = s.timerMonoDigits ? "01:24 / 03:36 · 等宽" : "01:24 / 03:36";
        spec.fontFamily = s.islandFontFamily;
        spec.value = static_cast<float>(s.fontSize);
        spec.active = s.wordHighlight;
        spec.radius = theme.radii.innerTile;
        YGNodeRef n = yb.addBoundChild(typoCard, std::move(spec));
        YGNodeStyleSetHeight(n, 80.0f);
    }

    YGNodeRef ctrlRow = yb.addChild(typoCard);
    YGNodeStyleSetFlexDirection(ctrlRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(ctrlRow, YGGutterAll, 14.0f);

    YGNodeRef colL = yb.addChild(ctrlRow);
    YGNodeStyleSetFlexDirection(colL, YGFlexDirectionColumn);
    YGNodeStyleSetGap(colL, YGGutterRow, 6.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(colL, 1.0f);
        YGNodeStyleSetFlexBasis(colL, 0.0f);
    }
    addSlider(colL, "slider_app_fontsize", "歌词字号大小", IconId::FontSize, static_cast<float>(s.fontSize), 11.0f,
              20.0f, std::to_string(s.fontSize) + " pt");
    addSwitch(colL, "sw_translation", "双语翻译歌词", "展开卡片与胶囊同步展示译文", s.translation);
    addSwitch(colL, "sw_app_zh_twoline", "中文双行排版", "无译文时自动展示下一句歌词", s.chineseTwoLine);
    addSwitch(colL, "sw_app_word_hl", "逐字流光高亮", "卡拉 OK 逐字推进并附带微光强调", s.wordHighlight);

    YGNodeRef colR = yb.addChild(ctrlRow);
    YGNodeStyleSetFlexDirection(colR, YGFlexDirectionColumn);
    YGNodeStyleSetGap(colR, YGGutterRow, 6.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(colR, 1.0f);
        YGNodeStyleSetFlexBasis(colR, 0.0f);
    }
    addSwitch(colR, "sw_app_compact_trans", "胶囊显示双语译文", "收起态胶囊在原文下方同步展示译文",
              s.compactTranslation);
    addSwitch(colR, "sw_app_mono_digits", "等宽数字防抖动", "进度条时间与番茄钟跳秒不产生位移", s.timerMonoDigits);
    addSwitch(colR, "sw_app_reduce_motion", "减弱动态效果", "降低弹性形变幅度以减轻视觉疲劳", s.reduceMotion);
}

void buildMusicLyricsPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                          const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.music_lyrics", "音乐与歌词");
        hdr.subtitle = "实时媒体控制、专辑封面氛围光效与桌面歌词字体排版";
        hdr.badge = state.live.isPlaying ? "正在播放" : "媒体待机";
        hdr.active = state.live.isPlaying;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    auto addSwitch = [&](YGNodeRef p, std::string id, std::string title, std::string sub, bool on) {
        LayoutItem sw{};
        sw.id = std::move(id);
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = std::move(title);
        sw.subtitle = std::move(sub);
        sw.active = on;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(p, std::move(sw));
        YGNodeStyleSetHeight(n, 40.0f);
    };

    // 2. Top 2-Column Row: Now Playing Controls | Album Cover & Glow Visuals
    YGNodeRef topRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(topRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(topRow, YGGutterAll, 14.0f);

    // Left: Now Playing & Media Transport Controls
    {
        YGNodeRef npCard = yb.addChild(topRow);
        YGNodeStyleSetFlexDirection(npCard, YGFlexDirectionColumn);
        setPadding(npCard, 16.0f, 50.0f, 16.0f, 14.0f);
        YGNodeStyleSetGap(npCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(npCard, 1.0f);
            YGNodeStyleSetFlexBasis(npCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_music_now_playing";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "正在播放与媒体控制";
            card.subtitle = "通过 SMTC 管道与灵动岛同步切歌与播放状态";
            card.badge = state.live.isPlaying ? "播放中" : "已暂停";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(npCard, std::move(card));
        }
        {
            LayoutItem strip{};
            strip.id = "music_live_strip";
            strip.kind = LayoutItemKind::CompactPreviewStrip;
            strip.title = state.live.title.empty() ? "暂无播放曲目" : state.live.title;
            strip.subtitle = (state.live.artist.empty() ? "未知艺术家" : state.live.artist) +
                             (state.live.currentLine.empty() ? "" : (" · " + state.live.currentLine));
            strip.active = state.live.isPlaying;
            strip.radius = theme.radii.innerTile;
            YGNodeRef n = yb.addBoundChild(npCard, std::move(strip));
            YGNodeStyleSetHeight(n, 66.0f);
        }

        YGNodeRef transportRow = yb.addChild(npCard);
        YGNodeStyleSetFlexDirection(transportRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(transportRow, YGGutterColumn, 8.0f);
        auto addTransportBtn = [&](std::string id, std::string title, IconId icon, bool primary) {
            LayoutItem btn{};
            btn.id = std::move(id);
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = std::move(title);
            btn.icon = icon;
            btn.active = primary;
            btn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(transportRow, std::move(btn));
            YGNodeStyleSetFlexGrow(n, primary ? 1.25f : 1.0f);
            YGNodeStyleSetFlexBasis(n, 0.0f);
            YGNodeStyleSetHeight(n, 38.0f);
        };
        addTransportBtn("btn_music_prev", "上一曲", IconId::SkipBack, false);
        addTransportBtn("btn_music_play_pause", state.live.isPlaying ? "暂停播放" : "继续播放",
                        state.live.isPlaying ? IconId::Pause : IconId::Play, true);
        addTransportBtn("btn_music_next", "下一曲", IconId::SkipForward, false);

        addSwitch(npCard, "sw_hide_paused", "暂停时自动隐藏胶囊", "音乐暂停后自动收敛回待机态", s.hideWhenPaused);
    }

    // Right: Cover Atmosphere & Lyric Glow Visuals
    {
        YGNodeRef visCard = yb.addChild(topRow);
        YGNodeStyleSetFlexDirection(visCard, YGFlexDirectionColumn);
        setPadding(visCard, 16.0f, 50.0f, 16.0f, 14.0f);
        YGNodeStyleSetGap(visCard, YGGutterRow, 6.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(visCard, 1.0f);
            YGNodeStyleSetFlexBasis(visCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_music_visuals";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "封面氛围与边缘光效";
            card.subtitle = "专辑取色、柔焦叠层与歌词流光动态联动";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(visCard, std::move(card));
        }
        addSwitch(visCard, "sw_cover_bg", "胶囊封面氛围底色", "收起态胶囊同步映射轻柔封面主色", s.coverBackground);
        addSwitch(visCard, "sw_expanded_monet", "展开卡片专辑取色", "大卡背景与进度条实时提取专辑主色调",
                  s.expandedMonetEnabled);
        addSwitch(visCard, "sw_lyric_cover_color", "歌词随封面流光高亮", "歌词高亮自动适配当前专辑提取色板",
                  s.lyricColorFromCover);
        addSwitch(visCard, "sw_cover_overlay", "封面磨砂氛围叠层", "展开卡片叠加柔焦专辑光影与高光层次",
                  s.expandedCoverOverlay);
        addSwitch(visCard, "sw_music_glow", "边缘高光与呼吸光晕", "播放音乐时外围呈现柔和流光阴影", s.musicGlowEnabled);
        addSwitch(visCard, "sw_music_lyric_glow", "歌词微光跟随节奏", "当前高亮歌词附带轻柔光学辉光", s.musicLyricGlow);
    }

    // 3. Full-Width Typography & Lyric Rendering Card
    appendTypographyCard(yb, contentCol, state, theme, twoCol);
}

void appendNotifOverviewCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol) {
    const auto& s = state.store.settings();
    const int unreadCount =
        std::max(state.live.unreadNotificationCount, countUnreadInboxItems(state.live.notificationHistory));
    const int activeAgentCount = (s.aiQuotaMonitor.codex ? 1 : 0) + (s.aiQuotaMonitor.claude ? 1 : 0) +
                                 (s.aiQuotaMonitor.antigravity ? 1 : 0) + (s.aiQuotaMonitor.cursor ? 1 : 0);

    // 2. Top Status & Quick Action Overview Bento Card
    {
        YGNodeRef overviewCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(overviewCard, YGFlexDirectionColumn);
        setPadding(overviewCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(overviewCard, YGGutterRow, 12.0f);
        {
            LayoutItem card{};
            card.id = "card_int_overview";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "实时运行状态与快捷控制";
            card.subtitle = !state.live.connected ? "灵动岛未运行 · 当前处于离线配置模式，启动灵动岛后恢复实时监听"
                                                  : (state.live.notificationStatusMessage.empty()
                                                         ? "与 LyricIsland.Native.Settings.v1 管道双向同步"
                                                         : state.live.notificationStatusMessage);
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(overviewCard, std::move(card));
        }

        // 4 Status Mini Cards (4-column wide, 2x2 narrow)
        auto addStatusMini = [&](YGNodeRef row, std::string id, std::string title, std::string valueText,
                                 std::string sub, IconId icon, bool active) {
            LayoutItem st{};
            st.id = std::move(id);
            st.kind = LayoutItemKind::StatusMiniCard;
            st.title = std::move(title);
            st.valueText = std::move(valueText);
            st.subtitle = std::move(sub);
            st.icon = icon;
            st.active = active;
            st.radius = theme.radii.innerTile;
            YGNodeRef n = yb.addBoundChild(row, std::move(st));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetFlexBasis(n, 0.0f);
            YGNodeStyleSetHeight(n, 88.0f);
        };

        const std::string notifVal =
            !state.live.connected ? "离线未知"
                                  : (s.pauseNotifications ? "免打扰" : (s.notificationsEnabled ? "监听中" : "已关闭"));
        const std::string notifSub =
            s.notificationWhitelistEnabled
                ? ("白名单 · " + std::to_string(s.notificationAllowedApps.size()) + " 应用")
                : (s.notificationBlacklistEnabled
                       ? ("黑名单 · " + std::to_string(s.notificationBlockedApps.size()) + " 应用")
                       : ("保留 " + std::to_string(s.notificationHistoryDays) + " 天"));

        const int totalSources = static_cast<int>(
            state.live.aiQuotaReadings.empty() ? s.aiQuotaSources.size() : state.live.aiQuotaReadings.size());
        const std::string quotaVal = s.aiQuotaMonitor.enabled ? "监控中" : "已待机";
        const std::string quotaSub =
            std::to_string(activeAgentCount) + " Agent · " + std::to_string(totalSources) + " 来源";

        const std::string remVal = (s.reminderPlugins.hydrationEnabled || s.reminderPlugins.sedentaryEnabled)
                                       ? (std::to_string(state.live.hydrationDrankMl) + " mL")
                                       : "未启用";
        const std::string remSub = std::string(s.reminderPlugins.hydrationEnabled ? "喝水开" : "喝水关") + " · " +
                                   (s.reminderPlugins.sedentaryEnabled ? "久坐开" : "久坐关");

        const std::string inboxVal = unreadCount > 0 ? (std::to_string(unreadCount) + " 未读") : "已读完";
        const std::string inboxSub = "共 " + std::to_string(state.live.notificationHistory.size()) + " 条 · " +
                                     (s.verificationCodeEnabled ? "验证码开" : "验证码关");

        if (twoCol) {
            YGNodeRef statsRow = yb.addChild(overviewCard);
            YGNodeStyleSetFlexDirection(statsRow, YGFlexDirectionRow);
            YGNodeStyleSetGap(statsRow, YGGutterColumn, 10.0f);
            addStatusMini(statsRow, "stat_int_notif", "通知接管", notifVal, notifSub,
                          s.pauseNotifications ? IconId::BellOff : IconId::Bell,
                          s.notificationsEnabled && !s.pauseNotifications);
            addStatusMini(statsRow, "stat_int_quota", "AI 额度", quotaVal, quotaSub, IconId::SparkGauge,
                          s.aiQuotaMonitor.enabled);
            addStatusMini(statsRow, "stat_int_reminders", "健康提醒", remVal, remSub, IconId::Droplet,
                          s.reminderPlugins.hydrationEnabled || s.reminderPlugins.sedentaryEnabled);
            addStatusMini(statsRow, "stat_int_inbox", "本地邮箱", inboxVal, inboxSub, IconId::Inbox,
                          s.mailExtensionEnabled);
        } else {
            YGNodeRef row1 = yb.addChild(overviewCard);
            YGNodeStyleSetFlexDirection(row1, YGFlexDirectionRow);
            YGNodeStyleSetGap(row1, YGGutterColumn, 10.0f);
            addStatusMini(row1, "stat_int_notif", "通知接管", notifVal, notifSub,
                          s.pauseNotifications ? IconId::BellOff : IconId::Bell,
                          s.notificationsEnabled && !s.pauseNotifications);
            addStatusMini(row1, "stat_int_quota", "AI 额度", quotaVal, quotaSub, IconId::SparkGauge,
                          s.aiQuotaMonitor.enabled);

            YGNodeRef row2 = yb.addChild(overviewCard);
            YGNodeStyleSetFlexDirection(row2, YGFlexDirectionRow);
            YGNodeStyleSetGap(row2, YGGutterColumn, 10.0f);
            addStatusMini(row2, "stat_int_reminders", "健康提醒", remVal, remSub, IconId::Droplet,
                          s.reminderPlugins.hydrationEnabled || s.reminderPlugins.sedentaryEnabled);
            addStatusMini(row2, "stat_int_inbox", "本地邮箱", inboxVal, inboxSub, IconId::Inbox,
                          s.mailExtensionEnabled);
        }

        // Quick Action Capsules Row
        YGNodeRef actRow = yb.addChild(overviewCard);
        YGNodeStyleSetFlexDirection(actRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(actRow, YGWrapWrap);
        YGNodeStyleSetGap(actRow, YGGutterAll, 10.0f);

        auto addActionPill = [&](std::string id, std::string title, IconId icon, bool primary, float width) {
            LayoutItem btn{};
            btn.id = std::move(id);
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = std::move(title);
            btn.icon = icon;
            btn.active = primary;
            btn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(actRow, std::move(btn));
            YGNodeStyleSetWidth(n, width);
            YGNodeStyleSetHeight(n, 36.0f);
        };

        addActionPill("btn_int_refresh", "一键刷新状态", IconId::Refresh, true, 140.0f);
        addActionPill("btn_int_dnd", s.pauseNotifications ? "恢复通知接管" : "开启免打扰",
                      s.pauseNotifications ? IconId::Bell : IconId::BellOff, s.pauseNotifications, 134.0f);
        addActionPill("btn_int_mark_all_read", "全部标为已读", IconId::Check, false, 134.0f);
        addActionPill("btn_int_preview_notice", "测试通知上岛", IconId::Sparkles, false, 134.0f);
    }
}

void appendNotifRulesCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme,
                          bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    {
        YGNodeRef notifCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(notifCard, YGFlexDirectionColumn);
        setPadding(notifCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(notifCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(notifCard, 1.0f);
            YGNodeStyleSetFlexBasis(notifCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_notif_rules";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "通知转发与过滤规则";
            card.subtitle = "控制接管开关、免打扰、保留时长及应用黑白名单";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(notifCard, std::move(card));
        }

        auto addSwitch = [&](YGNodeRef parent, std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(parent, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        };

        addSwitch(notifCard, "sw_notif_enabled", "通知接管总开关", "接管 Windows 系统通知并以灵动岛胶囊弹出",
                  s.notificationsEnabled);
        addSwitch(notifCard, "sw_notif_pause", "静默免打扰模式", "临时暂停全部上岛弹窗与提示音，仍可记录历史",
                  s.pauseNotifications);
        addSwitch(notifCard, "sw_notif_click_open", "点击通知打开来源应用", "轻点灵动岛通知胶囊时自动激活对应软件窗口",
                  s.notificationClickOpenApp);
        addSwitch(notifCard, "sw_notif_history", "记录本地通知历史", "持久化近期消息至本地收件箱，支持已读与筛选",
                  s.notificationHistoryEnabled);

        // Thick Slider: Notification History Retention Days (1..30)
        {
            LayoutItem sl{};
            sl.id = "slider_notif_days";
            sl.kind = LayoutItemKind::ThickSlider;
            sl.interactive = true;
            sl.title = "历史保留时长";
            sl.icon = IconId::Clock;
            sl.value = static_cast<float>(s.notificationHistoryDays);
            sl.minValue = 1.0f;
            sl.maxValue = 30.0f;
            sl.valueText = std::to_string(s.notificationHistoryDays) + " 天";
            sl.radius = theme.radii.sliderTrack;
            YGNodeRef n = yb.addBoundChild(notifCard, std::move(sl));
            YGNodeStyleSetHeight(n, 46.0f);
        }

        addSwitch(notifCard, "sw_notif_whitelist", "仅接收白名单应用", "开启后仅允许下方白名单内的应用上岛提醒",
                  s.notificationWhitelistEnabled);
        addSwitch(notifCard, "sw_notif_blacklist", "屏蔽黑名单应用", "开启后忽略黑名单内应用发出的系统通知",
                  s.notificationBlacklistEnabled);

        // Rule list switcher (Whitelist vs Blacklist)
        {
            LayoutItem seg{};
            seg.id = "seg_notif_rule_list";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "应用过滤名单（点击胶囊快速增删）";
            seg.options = {
                "白名单 (" + std::to_string(s.notificationAllowedApps.size()) + ")",
                "黑名单 (" + std::to_string(s.notificationBlockedApps.size()) + ")",
            };
            seg.selectedIndex = state.filterAppsEditingBlacklist ? 1 : 0;
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(notifCard, std::move(seg));
            YGNodeStyleSetHeight(n, 58.0f);
        }

        // App Filter Chips Wrap Row
        YGNodeRef appChips = yb.addChild(notifCard);
        YGNodeStyleSetFlexDirection(appChips, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(appChips, YGWrapWrap);
        YGNodeStyleSetGap(appChips, YGGutterAll, 8.0f);

        const auto& activeList =
            state.filterAppsEditingBlacklist ? s.notificationBlockedApps : s.notificationAllowedApps;
        for (const auto appName : curatedFilterApps()) {
            LayoutItem chip{};
            chip.id = "app_chip_" + std::string(appName);
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.widgetKind = std::string(appName);
            chip.active = containsFilterApp(activeList, appName);
            chip.title = std::string(appName);
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(appChips, std::move(chip));
            YGNodeStyleSetWidth(n, 84.0f);
            YGNodeStyleSetHeight(n, 30.0f);
        }
        // Render user-added custom filter apps not in the curated list so they can be inspected & toggled off
        for (const auto& customApp : activeList) {
            bool isCurated = false;
            for (const auto cur : curatedFilterApps()) {
                if (customApp == cur) {
                    isCurated = true;
                    break;
                }
            }
            if (isCurated || customApp.empty()) continue;
            LayoutItem chip{};
            chip.id = "app_chip_" + customApp;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.widgetKind = customApp;
            chip.active = true;
            chip.title = customApp;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(appChips, std::move(chip));
            YGNodeStyleSetMinWidth(n, 84.0f);
            YGNodeStyleSetPadding(n, YGEdgeHorizontal, 10.0f);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Custom notification filter app input + add button
        {
            YGNodeRef customRow = yb.addChild(notifCard);
            YGNodeStyleSetFlexDirection(customRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(customRow, YGWrapWrap);
            YGNodeStyleSetAlignItems(customRow, YGAlignCenter);
            YGNodeStyleSetGap(customRow, YGGutterAll, 8.0f);

            LayoutItem appInput = makeTextInputItem(
                "input_notif_custom_app", state.customNotifAppInput,
                tr(locale, "cc.integrations.notif_custom_placeholder", "输入应用或进程名（如 Slack.exe）"),
                IconId::Bell);
            YGNodeRef in = yb.addBoundChild(customRow, std::move(appInput));
            YGNodeStyleSetFlexGrow(in, 1.0f);
            YGNodeStyleSetFlexBasis(in, 0.0f);
            YGNodeStyleSetMinWidth(in, 150.0f);
            YGNodeStyleSetHeight(in, 36.0f);

            LayoutItem addBtn{};
            addBtn.id = "btn_notif_add_app";
            addBtn.kind = LayoutItemKind::HeroActionButton;
            addBtn.interactive = true;
            addBtn.active = true;
            addBtn.title = tr(locale, "cc.integrations.notif_add_app", "添加应用");
            addBtn.icon = IconId::Check;
            addBtn.radius = 12.0f;
            YGNodeRef bn = yb.addBoundChild(customRow, std::move(addBtn));
            YGNodeStyleSetWidth(bn, 104.0f);
            YGNodeStyleSetHeight(bn, 36.0f);
            YGNodeStyleSetFlexShrink(bn, 0.0f);
        }
    }
}

void appendAiSessionMonitorCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                                const ThemeTokens& theme) {
    const auto& s = state.store.settings();
    auto addSwitch = [&](YGNodeRef p, std::string id, std::string title, std::string sub, bool active) {
        LayoutItem sw{};
        sw.id = std::move(id);
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = std::move(title);
        sw.subtitle = std::move(sub);
        sw.active = active;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(p, std::move(sw));
        YGNodeStyleSetHeight(n, 40.0f);
    };
    {
        // Card 3A-2: Live AI Session Monitor (2A)
        YGNodeRef sessCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(sessCard, YGFlexDirectionColumn);
        setPadding(sessCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(sessCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_ai_session_monitor";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "实时 AI 任务与会话追踪";
            const std::string watchLabel =
                !state.live.aiSessionWatchPath.empty()
                    ? state.live.aiSessionWatchPath
                    : (s.aiSessionMonitor.watchPath.empty() ? "Data/ai-sessions" : s.aiSessionMonitor.watchPath);
            if (!state.live.aiSessionFeedback.empty()) {
                card.subtitle = state.live.aiSessionFeedback + " · 监听：" + watchLabel;
            } else {
                card.subtitle = "监听路径：" + watchLabel + " · 联动 Token 与 AI 额度";
            }
            if (!s.aiSessionMonitor.enabled) {
                card.badge = "已关闭";
            } else if (state.live.aiSessionActiveCount > 0) {
                card.badge = std::to_string(state.live.aiSessionActiveCount) + " 活跃 · " +
                             formatAiSessionTokens(state.live.aiSessionTotalTokens, 0);
            } else {
                card.badge = "待命";
            }
            card.icon = IconId::Sparkles;
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(sessCard, std::move(card));
        }

        addSwitch(sessCard, "sw_ai_session_enabled", "启用实时 AI 会话追踪",
                  "聚合 IPC、本地 JSON 状态目录与 CLI 会话并上岛展示", s.aiSessionMonitor.enabled);

        // Source adapter chips
        YGNodeRef srcRow = yb.addChild(sessCard);
        YGNodeStyleSetFlexDirection(srcRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(srcRow, YGWrapWrap);
        YGNodeStyleSetGap(srcRow, YGGutterAll, 8.0f);

        struct SessionSourceChipMeta {
            const char* id;
            const char* label;
            bool enabled;
            float w;
        };
        const SessionSourceChipMeta sessionSources[] = {
            {"ai_session_src_watch", "状态目录", s.aiSessionMonitor.watchDirectoryEnabled, 88.0f},
            {"ai_session_src_claude", "Claude Code", s.aiSessionMonitor.claudeCode, 106.0f},
            {"ai_session_src_codex", "Codex", s.aiSessionMonitor.codex, 78.0f},
            {"ai_session_src_gemini", "Gemini CLI", s.aiSessionMonitor.geminiCli, 98.0f},
        };
        for (const auto& src : sessionSources) {
            LayoutItem chip{};
            chip.id = src.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = src.enabled;
            chip.title = src.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(srcRow, std::move(chip));
            YGNodeStyleSetWidth(n, src.w);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        addSwitch(sessCard, "sw_ai_session_notify_approval", "等待确认提醒",
                  "Agent 请求审批或人工确认时立即在灵动岛提醒", s.aiSessionMonitor.notifyAwaitingApproval);
        addSwitch(sessCard, "sw_ai_session_notify_completed", "任务完成提醒", "编码或生成任务完成时弹出摘要提醒",
                  s.aiSessionMonitor.notifyCompleted);
        addSwitch(sessCard, "sw_ai_session_notify_failed", "任务失败提醒", "会话异常中断或失败时弹出告警提醒",
                  s.aiSessionMonitor.notifyFailed);

        {
            LayoutItem sl{};
            sl.id = "slider_ai_session_autohide";
            sl.kind = LayoutItemKind::ThickSlider;
            sl.interactive = true;
            sl.title = "已完成会话自动隐藏";
            sl.icon = IconId::Clock;
            sl.value = static_cast<float>(std::min(s.aiSessionMonitor.autoHideCompletedSeconds, 1800));
            sl.minValue = 0.0f;
            sl.maxValue = 1800.0f;
            sl.valueText = s.aiSessionMonitor.autoHideCompletedSeconds <= 0
                               ? "常驻"
                               : formatAiSessionElapsed(s.aiSessionMonitor.autoHideCompletedSeconds);
            sl.radius = theme.radii.sliderTrack;
            YGNodeRef n = yb.addBoundChild(sessCard, std::move(sl));
            YGNodeStyleSetHeight(n, 46.0f);
        }

        // Action buttons row
        YGNodeRef sessActionRow = yb.addChild(sessCard);
        YGNodeStyleSetFlexDirection(sessActionRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(sessActionRow, YGGutterColumn, 8.0f);
        {
            LayoutItem btn{};
            btn.id = "btn_ai_session_refresh";
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = "刷新会话";
            btn.icon = IconId::Refresh;
            btn.radius = 10.0f;
            YGNodeRef n = yb.addBoundChild(sessActionRow, std::move(btn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);
        }
        {
            LayoutItem btn{};
            btn.id = "btn_ai_session_ack_all";
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = "全部标为已读";
            btn.icon = IconId::Check;
            btn.radius = 10.0f;
            YGNodeRef n = yb.addBoundChild(sessActionRow, std::move(btn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);
        }

        // Live AI Session Preview List (up to 4 rows, with 2B approval & window focus actions)
        if (!state.live.aiSessions.empty()) {
            const std::size_t maxSess = std::min<std::size_t>(state.live.aiSessions.size(), 4);
            for (std::size_t i = 0; i < maxSess; ++i) {
                const auto& sess = state.live.aiSessions[i];
                const bool isAwaiting = (sess.status == "awaiting_approval");
                LayoutItem row{};
                row.id = "ai_session_row_" + sess.id;
                row.kind = LayoutItemKind::QuotaSourceRow;
                row.interactive = true;
                row.title = (sess.title.empty() ? sess.source : sess.title) +
                            (sess.workspace.empty() ? "" : (" · " + sess.workspace));
                std::string sub;
                if (isAwaiting && (!sess.approvalCommand.empty() || !sess.approvalPrompt.empty())) {
                    sub = !sess.approvalCommand.empty() ? ("待审批命令：" + sess.approvalCommand) : sess.approvalPrompt;
                    if (!sess.approvalCommand.empty() && !sess.approvalPrompt.empty()) {
                        sub += " · " + sess.approvalPrompt;
                    }
                } else {
                    sub = sess.model.empty() ? sess.source : sess.model;
                    if (!sess.stage.empty()) sub += " · " + sess.stage;
                    sub += " · " + formatAiSessionTokens(sess.inputTokens, sess.outputTokens);
                    if (sess.quotaRemainingPct >= 0) {
                        sub += " · 余量 " + std::to_string(sess.quotaRemainingPct) + "%";
                    }
                }
                row.subtitle = std::move(sub);
                row.badge = std::string(aiSessionStatusLabel(sess.status));
                row.value = (sess.progress >= 0) ? static_cast<float>(sess.progress)
                                                 : (sess.status == "completed" ? 100.0f : 50.0f);
                row.danger = (sess.status == "failed" || isAwaiting);
                row.active = (sess.status == "running" || sess.status == "completed");
                row.icon = IconId::Sparkles;
                row.radius = 12.0f;
                YGNodeRef n = yb.addBoundChild(sessCard, std::move(row));
                YGNodeStyleSetHeight(n, 54.0f);

                // Inline 2B action buttons row: Approve / Reject (when awaiting) + Focus Window (when targetable)
                if (isAwaiting || sess.canFocusWindow()) {
                    YGNodeRef itemActRow = yb.addChild(sessCard);
                    YGNodeStyleSetFlexDirection(itemActRow, YGFlexDirectionRow);
                    YGNodeStyleSetGap(itemActRow, YGGutterColumn, 8.0f);
                    if (isAwaiting) {
                        LayoutItem approveBtn{};
                        approveBtn.id = "btn_ai_session_approve_" + sess.id;
                        approveBtn.kind = LayoutItemKind::HeroActionButton;
                        approveBtn.interactive = true;
                        approveBtn.active = true;
                        approveBtn.title = "批准";
                        approveBtn.icon = IconId::Check;
                        approveBtn.radius = 10.0f;
                        YGNodeRef bn = yb.addBoundChild(itemActRow, std::move(approveBtn));
                        YGNodeStyleSetFlexGrow(bn, 1.0f);
                        YGNodeStyleSetHeight(bn, 30.0f);

                        LayoutItem rejectBtn{};
                        rejectBtn.id = "btn_ai_session_reject_" + sess.id;
                        rejectBtn.kind = LayoutItemKind::HeroActionButton;
                        rejectBtn.interactive = true;
                        rejectBtn.danger = true;
                        rejectBtn.title = "拒绝";
                        rejectBtn.icon = IconId::BellOff;
                        rejectBtn.radius = 10.0f;
                        YGNodeRef rn = yb.addBoundChild(itemActRow, std::move(rejectBtn));
                        YGNodeStyleSetFlexGrow(rn, 1.0f);
                        YGNodeStyleSetHeight(rn, 30.0f);
                    }
                    if (sess.canFocusWindow()) {
                        LayoutItem focusBtn{};
                        focusBtn.id = "btn_ai_session_focus_" + sess.id;
                        focusBtn.kind = LayoutItemKind::HeroActionButton;
                        focusBtn.interactive = true;
                        focusBtn.title = "回跳窗口";
                        focusBtn.icon = IconId::Terminal;
                        focusBtn.radius = 10.0f;
                        YGNodeRef fn = yb.addBoundChild(itemActRow, std::move(focusBtn));
                        YGNodeStyleSetFlexGrow(fn, 1.0f);
                        YGNodeStyleSetHeight(fn, 30.0f);
                    }
                }
            }
        } else {
            LayoutItem row{};
            row.id = "ai_session_row_empty";
            row.kind = LayoutItemKind::QuotaSourceRow;
            row.title = "暂无活跃 AI 编码会话";
            row.subtitle = "向 Data/ai-sessions/ 写入 JSON 或调用 aiSessionReport IPC 即可实时上岛";
            row.badge = s.aiSessionMonitor.enabled ? "监听中" : "已关闭";
            row.value = s.aiSessionMonitor.enabled ? 100.0f : 0.0f;
            row.active = s.aiSessionMonitor.enabled;
            row.icon = IconId::Sparkles;
            row.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(sessCard, std::move(row));
            YGNodeStyleSetHeight(n, 52.0f);
        }
    }
}

void appendAiQuotaCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme) {
    const auto& s = state.store.settings();
    {
        // Card 3B-1: AI Quota Monitor (ALL 28 providers + SplitButton)
        YGNodeRef quotaCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(quotaCard, YGFlexDirectionColumn);
        setPadding(quotaCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(quotaCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_ai_quota";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "AI 额度监控与来源";
            card.subtitle =
                "支持 " + std::to_string(quotaProviderCatalog().size()) + " 个提供商 · 凭据由 Windows DPAPI 加密保护";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(quotaCard, std::move(card));
        }

        auto addSwitch = [&](YGNodeRef p, std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(p, std::move(sw));
            YGNodeStyleSetHeight(n, 40.0f);
        };

        addSwitch(quotaCard, "sw_quota_enabled", "启用 AI 额度监控", "定时检测已接入来源的余量并支持上岛展示",
                  s.aiQuotaMonitor.enabled);
        addSwitch(quotaCard, "sw_quota_questions", "Agent 交互问答上岛", "接收 Codex 等本地 Agent 的待确认请求",
                  s.aiQuotaMonitor.codexQuestions);

        // M3E SplitButton: Primary refreshes AI quota, Secondary refreshes AI sessions
        {
            YGNodeRef actRow = yb.addChild(quotaCard);
            YGNodeStyleSetFlexDirection(actRow, YGFlexDirectionRow);
            YGNodeStyleSetAlignItems(actRow, YGAlignCenter);
            YGNodeStyleSetGap(actRow, YGGutterColumn, 8.0f);

            LayoutItem splitBtn{};
            splitBtn.id = "btn_int_refresh";
            splitBtn.splitSecondaryId = "btn_ai_sess_refresh";
            splitBtn.kind = LayoutItemKind::SplitButton;
            splitBtn.interactive = true;
            splitBtn.title = "立即刷新全部额度";
            splitBtn.subtitle = "刷新会话";
            splitBtn.icon = IconId::Refresh;
            splitBtn.active = true;
            splitBtn.radius = theme.radii.buttonPill;
            YGNodeRef sn = yb.addBoundChild(actRow, std::move(splitBtn));
            YGNodeStyleSetWidth(sn, 196.0f);
            YGNodeStyleSetHeight(sn, 36.0f);
        }

        // All 28 AI Quota Providers from quotaProviderCatalog()
        YGNodeRef agentRow = yb.addChild(quotaCard);
        YGNodeStyleSetFlexDirection(agentRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(agentRow, YGWrapWrap);
        YGNodeStyleSetGap(agentRow, YGGutterAll, 7.0f);

        for (const auto& provider : quotaProviderCatalog()) {
            LayoutItem chip{};
            chip.id = "quota_agent_" + std::string(provider.id);
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = s.aiQuotaMonitor.isProviderEnabled(provider.id);
            chip.title = std::string(provider.id == "codex"    ? "Codex"
                                     : provider.id == "claude" ? "Claude"
                                                               : provider.displayName);
            chip.radius = 15.0f;
            const float chipW = std::clamp(static_cast<float>(chip.title.size()) * 7.2f + 26.0f, 76.0f, 152.0f);
            YGNodeRef n = yb.addBoundChild(agentRow, std::move(chip));
            YGNodeStyleSetWidth(n, chipW);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Threshold sliders + Currency
        auto addSlider = [&](YGNodeRef p, std::string id, std::string title, IconId icon, float val, float minV,
                             float maxV, std::string valText) {
            LayoutItem sl{};
            sl.id = std::move(id);
            sl.kind = LayoutItemKind::ThickSlider;
            sl.interactive = true;
            sl.title = std::move(title);
            sl.icon = icon;
            sl.value = val;
            sl.minValue = minV;
            sl.maxValue = maxV;
            sl.valueText = std::move(valText);
            sl.radius = theme.radii.sliderTrack;
            YGNodeRef n = yb.addBoundChild(p, std::move(sl));
            YGNodeStyleSetHeight(n, 44.0f);
        };

        addSlider(quotaCard, "slider_quota_5h", "5 小时低额提醒", IconId::SparkGauge,
                  static_cast<float>(s.aiQuotaMonitor.fiveHourThreshold), 5.0f, 95.0f,
                  "≤ " + std::to_string(s.aiQuotaMonitor.fiveHourThreshold) + "%");
        addSlider(quotaCard, "slider_quota_weekly", "每周低额提醒", IconId::Calendar,
                  static_cast<float>(s.aiQuotaMonitor.weeklyThreshold), 5.0f, 95.0f,
                  "≤ " + std::to_string(s.aiQuotaMonitor.weeklyThreshold) + "%");

        {
            LayoutItem seg{};
            seg.id = "seg_quota_currency";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "中转站余额结算货币";
            seg.options = {"USD ($)", "CNY (¥)"};
            seg.selectedIndex = (s.aiQuotaMonitor.relayCurrency == "CNY") ? 1 : 0;
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(quotaCard, std::move(seg));
            YGNodeStyleSetHeight(n, 56.0f);
        }

        // Active Quota Readings / Masked Sources (up to 4 rows)
        if (!state.live.aiQuotaReadings.empty()) {
            const std::size_t maxRows = std::min<std::size_t>(state.live.aiQuotaReadings.size(), 4);
            for (std::size_t i = 0; i < maxRows; ++i) {
                const auto& r = state.live.aiQuotaReadings[i];
                LayoutItem row{};
                row.id = "quota_row_" + std::to_string(i);
                row.kind = LayoutItemKind::QuotaSourceRow;
                row.title = r.name.empty() ? std::string(quotaProviderDisplayName(r.provider)) : r.name;
                row.subtitle = (r.plan.empty() ? "DPAPI 加密凭据" : r.plan) + " · " + r.detail;
                row.badge = r.needsAuth ? "需重授" : (r.percent >= 0 ? (std::to_string(r.percent) + "%") : "就绪");
                row.value = r.percent >= 0 ? static_cast<float>(r.percent) : 0.0f;
                row.danger = r.needsAuth;
                row.active = !r.needsAuth && r.percent >= s.aiQuotaMonitor.fiveHourThreshold;
                row.icon = IconId::Shield;
                row.radius = 12.0f;
                YGNodeRef n = yb.addBoundChild(quotaCard, std::move(row));
                YGNodeStyleSetHeight(n, 52.0f);
            }
        } else {
            LayoutItem row{};
            row.id = "quota_row_empty";
            row.kind = LayoutItemKind::QuotaSourceRow;
            row.title = "本地 Agent 零配置检测";
            row.subtitle = "所有 API 密钥均经 DPAPI 加密脱敏 · 无明文落盘";
            row.badge = s.aiQuotaMonitor.enabled ? "已就绪" : "待启用";
            row.value = s.aiQuotaMonitor.enabled ? 100.0f : 0.0f;
            row.active = s.aiQuotaMonitor.enabled;
            row.icon = IconId::Shield;
            row.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(quotaCard, std::move(row));
            YGNodeStyleSetHeight(n, 52.0f);
        }
    }
}

void appendMailboxInboxCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                            const ThemeTokens& theme, std::string_view locale) {
    (void)locale;
    const int unreadCount =
        std::max(state.live.unreadNotificationCount, countUnreadInboxItems(state.live.notificationHistory));
    // 4. Full-Width Bento Card: Local Mailbox & Notification Inbox
    {
        YGNodeRef inboxCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(inboxCard, YGFlexDirectionColumn);
        setPadding(inboxCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(inboxCard, YGGutterRow, 12.0f);
        {
            LayoutItem card{};
            card.id = "card_mailbox_inbox";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "本地邮箱与通知收件箱";
            card.subtitle = "近期系统通知、验证码、待办与设备提醒 · 与 island-core 实时双向同步";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(inboxCard, std::move(card));
        }

        // Filter Chips + Clear/Mark-All Action Row
        YGNodeRef barRow = yb.addChild(inboxCard);
        YGNodeStyleSetFlexDirection(barRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(barRow, YGWrapWrap);
        YGNodeStyleSetAlignItems(barRow, YGAlignCenter);
        YGNodeStyleSetGap(barRow, YGGutterAll, 8.0f);

        struct InboxCatMeta {
            const char* id;
            InboxFilter filter;
            std::string label;
            float width;
        };
        const InboxCatMeta cats[] = {
            {"inbox_cat_all", InboxFilter::All, "全部 (" + std::to_string(state.live.notificationHistory.size()) + ")",
             90.0f},
            {"inbox_cat_unread", InboxFilter::Unread, "未读 (" + std::to_string(unreadCount) + ")", 90.0f},
            {"inbox_cat_notice", InboxFilter::Notice, "应用通知", 86.0f},
            {"inbox_cat_todo", InboxFilter::Todo, "待办", 66.0f},
            {"inbox_cat_timer", InboxFilter::Timer, "计时", 66.0f},
            {"inbox_cat_device", InboxFilter::Device, "设备", 66.0f},
        };
        for (const auto& cm : cats) {
            LayoutItem chip{};
            chip.id = cm.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = (state.inboxFilter == cm.filter);
            chip.title = cm.label;
            chip.radius = 16.0f;
            YGNodeRef n = yb.addBoundChild(barRow, std::move(chip));
            YGNodeStyleSetWidth(n, cm.width);
            YGNodeStyleSetHeight(n, 32.0f);
        }

        YGNodeRef barSpacer = yb.addChild(barRow);
        YGNodeStyleSetFlexGrow(barSpacer, 1.0f);

        {
            LayoutItem markBtn{};
            markBtn.id = "btn_inbox_mark_all";
            markBtn.kind = LayoutItemKind::HeroActionButton;
            markBtn.interactive = true;
            markBtn.title = "全部已读";
            markBtn.icon = IconId::Check;
            markBtn.active = false;
            markBtn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(barRow, std::move(markBtn));
            YGNodeStyleSetWidth(n, 104.0f);
            YGNodeStyleSetHeight(n, 32.0f);
        }
        {
            LayoutItem clrBtn{};
            clrBtn.id = "btn_inbox_clear";
            clrBtn.kind = LayoutItemKind::HeroActionButton;
            clrBtn.interactive = true;
            clrBtn.title = "清空记录";
            clrBtn.icon = IconId::Trash;
            clrBtn.active = false;
            clrBtn.danger = true;
            clrBtn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(barRow, std::move(clrBtn));
            YGNodeStyleSetWidth(n, 104.0f);
            YGNodeStyleSetHeight(n, 32.0f);
        }

        const auto filtered = filterInboxItems(state.live.notificationHistory, state.inboxFilter);
        if (filtered.empty()) {
            LayoutItem emptyRow{};
            emptyRow.id = "inbox_empty";
            emptyRow.kind = LayoutItemKind::InboxMessageRow;
            emptyRow.title = "当前分类暂无通知或邮件消息";
            emptyRow.subtitle = "新收到的系统通知、邮箱验证码或待办提醒将自动同步至此";
            emptyRow.badge = "已同步";
            emptyRow.icon = IconId::Inbox;
            emptyRow.active = false;
            emptyRow.radius = theme.radii.innerTile;
            YGNodeRef n = yb.addBoundChild(inboxCard, std::move(emptyRow));
            YGNodeStyleSetHeight(n, 68.0f);
        } else {
            const std::size_t maxShown = std::min<std::size_t>(filtered.size(), 8);
            for (std::size_t i = 0; i < maxShown; ++i) {
                const auto* msg = filtered[i];
                YGNodeRef rowNode = yb.addChild(inboxCard);
                YGNodeStyleSetFlexDirection(rowNode, YGFlexDirectionRow);
                YGNodeStyleSetAlignItems(rowNode, YGAlignCenter);
                YGNodeStyleSetJustifyContent(rowNode, YGJustifyFlexEnd);
                setPadding(rowNode, 14.0f, 10.0f, 12.0f, 10.0f);
                YGNodeStyleSetGap(rowNode, YGGutterColumn, 8.0f);
                YGNodeStyleSetHeight(rowNode, 68.0f);

                IconId kindIcon = IconId::Bell;
                if (msg->kind == "todo" || msg->kind == "automation")
                    kindIcon = IconId::Calendar;
                else if (msg->kind == "timer")
                    kindIcon = IconId::Clock;
                else if (msg->kind == "device")
                    kindIcon = IconId::Integrations;
                else if (msg->appName.find("邮箱") != std::string::npos ||
                         msg->appName.find("Mail") != std::string::npos) {
                    kindIcon = IconId::Mail;
                }

                LayoutItem rowItem{};
                rowItem.id = "inbox_row_" + msg->id;
                rowItem.kind = LayoutItemKind::InboxMessageRow;
                rowItem.widgetId = msg->id;
                rowItem.title = msg->title.empty() ? "系统通知" : msg->title;
                rowItem.subtitle = msg->body;
                const std::string srcApp = msg->appName.empty() ? std::string(inboxKindLabel(msg->kind)) : msg->appName;
                rowItem.valueText = srcApp + " · " + (msg->clock.empty() ? msg->date : msg->clock);
                rowItem.badge = msg->unread ? "未读" : std::string(inboxKindLabel(msg->kind));
                rowItem.active = msg->unread;
                rowItem.icon = kindIcon;
                rowItem.radius = theme.radii.innerTile;
                yb.bindExisting(rowNode, std::move(rowItem));

                if (msg->unread) {
                    LayoutItem readBtn{};
                    readBtn.id = "inbox_read_" + msg->id;
                    readBtn.kind = LayoutItemKind::WidgetIconButton;
                    readBtn.interactive = true;
                    readBtn.widgetId = msg->id;
                    readBtn.icon = IconId::Check;
                    readBtn.active = true;
                    readBtn.radius = 10.0f;
                    YGNodeRef rn = yb.addBoundChild(rowNode, std::move(readBtn));
                    YGNodeStyleSetWidth(rn, 32.0f);
                    YGNodeStyleSetHeight(rn, 32.0f);
                }
                {
                    LayoutItem delBtn{};
                    delBtn.id = "inbox_dismiss_" + msg->id;
                    delBtn.kind = LayoutItemKind::WidgetIconButton;
                    delBtn.interactive = true;
                    delBtn.widgetId = msg->id;
                    delBtn.icon = IconId::Trash;
                    delBtn.danger = true;
                    delBtn.radius = 10.0f;
                    YGNodeRef dn = yb.addBoundChild(rowNode, std::move(delBtn));
                    YGNodeStyleSetWidth(dn, 32.0f);
                    YGNodeStyleSetHeight(dn, 32.0f);
                }
            }
        }
    }
}

void appendQuotaCustomSourceCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                                 const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    {
        // Custom AI Quota API Source
        YGNodeRef customQuotaCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(customQuotaCard, YGFlexDirectionColumn);
        setPadding(customQuotaCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(customQuotaCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(customQuotaCard, 1.0f);
            YGNodeStyleSetFlexBasis(customQuotaCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_quota_custom_source";
            card.kind = LayoutItemKind::BentoCard;
            card.title = tr(locale, "cc.integrations.quota_custom_title", "自定义 AI 额度 API 来源");
            card.subtitle =
                tr(locale, "cc.integrations.quota_custom_sub", "添加第三方中转站或自定义端点 · 密钥仅脱敏保存");
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(customQuotaCard, std::move(card));
        }

        if (!s.aiQuotaSources.empty()) {
            const std::size_t maxCustom = std::min<std::size_t>(s.aiQuotaSources.size(), 4);
            for (std::size_t i = 0; i < maxCustom; ++i) {
                const auto& src = s.aiQuotaSources[i];
                YGNodeRef srcRow = yb.addChild(customQuotaCard);
                YGNodeStyleSetFlexDirection(srcRow, YGFlexDirectionRow);
                YGNodeStyleSetAlignItems(srcRow, YGAlignCenter);
                YGNodeStyleSetGap(srcRow, YGGutterColumn, 8.0f);

                LayoutItem row{};
                row.id = "custom_quota_src_" + src.id;
                row.kind = LayoutItemKind::QuotaSourceRow;
                row.title = src.name.empty() ? src.id : src.name;
                row.subtitle = (src.site.empty() ? src.provider : src.site) +
                               (src.maskedCredential.empty() ? std::string{} : (" · " + src.maskedCredential));
                row.badge = tr(locale, "cc.common.enabled", "已启用");
                row.value = 100.0f;
                row.active = true;
                row.icon = IconId::Shield;
                row.radius = 12.0f;
                YGNodeRef rn = yb.addBoundChild(srcRow, std::move(row));
                YGNodeStyleSetFlexGrow(rn, 1.0f);
                YGNodeStyleSetFlexBasis(rn, 0.0f);
                YGNodeStyleSetHeight(rn, 50.0f);

                LayoutItem rmBtn{};
                rmBtn.id = "btn_quota_remove_" + src.id;
                rmBtn.kind = LayoutItemKind::WidgetIconButton;
                rmBtn.interactive = true;
                rmBtn.danger = true;
                rmBtn.icon = IconId::Trash;
                rmBtn.radius = 10.0f;
                YGNodeRef dn = yb.addBoundChild(srcRow, std::move(rmBtn));
                YGNodeStyleSetWidth(dn, 32.0f);
                YGNodeStyleSetHeight(dn, 32.0f);
                YGNodeStyleSetFlexShrink(dn, 0.0f);
            }
        }

        {
            LayoutItem nameIn = makeTextInputItem(
                "input_quota_source_name", state.customQuotaNameInput,
                tr(locale, "cc.integrations.quota_name_placeholder", "自定义来源名称（如 OpenAI Relay）"),
                IconId::SparkGauge);
            YGNodeRef n1 = yb.addBoundChild(customQuotaCard, std::move(nameIn));
            YGNodeStyleSetHeight(n1, 36.0f);

            LayoutItem endpointIn = makeTextInputItem(
                "input_quota_source_endpoint", state.customQuotaEndpointInput,
                tr(locale, "cc.integrations.quota_endpoint_placeholder", "API 端点（如 https://api.example.com/v1）"),
                IconId::Terminal);
            YGNodeRef n2 = yb.addBoundChild(customQuotaCard, std::move(endpointIn));
            YGNodeStyleSetHeight(n2, 36.0f);

            YGNodeRef keyRow = yb.addChild(customQuotaCard);
            YGNodeStyleSetFlexDirection(keyRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(keyRow, YGWrapWrap);
            YGNodeStyleSetAlignItems(keyRow, YGAlignCenter);
            YGNodeStyleSetGap(keyRow, YGGutterAll, 8.0f);

            LayoutItem keyIn =
                makeTextInputItem("input_quota_source_key", state.customQuotaKeyInput,
                                  tr(locale, "cc.integrations.quota_key_placeholder", "API 密钥（仅加密/脱敏保存）"),
                                  IconId::Shield, true);
            YGNodeRef n3 = yb.addBoundChild(keyRow, std::move(keyIn));
            YGNodeStyleSetFlexGrow(n3, 1.0f);
            YGNodeStyleSetFlexBasis(n3, 0.0f);
            YGNodeStyleSetMinWidth(n3, 150.0f);
            YGNodeStyleSetHeight(n3, 36.0f);

            LayoutItem addBtn{};
            addBtn.id = "btn_quota_add_source";
            addBtn.kind = LayoutItemKind::HeroActionButton;
            addBtn.interactive = true;
            addBtn.active = true;
            addBtn.title = tr(locale, "cc.integrations.quota_add_source", "添加来源");
            addBtn.icon = IconId::Check;
            addBtn.radius = 12.0f;
            YGNodeRef bn = yb.addBoundChild(keyRow, std::move(addBtn));
            YGNodeStyleSetWidth(bn, 118.0f);
            YGNodeStyleSetHeight(bn, 36.0f);
            YGNodeStyleSetFlexShrink(bn, 0.0f);
        }
    }
}

void appendImapCredentialsCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                               const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    {
        // IMAP Mailbox Account Credentials
        YGNodeRef imapCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(imapCard, YGFlexDirectionColumn);
        setPadding(imapCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(imapCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(imapCard, 1.0f);
            YGNodeStyleSetFlexBasis(imapCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_imap_credentials";
            card.kind = LayoutItemKind::BentoCard;
            card.title = tr(locale, "cc.integrations.imap_title", "IMAP 邮箱账号配置");
            card.subtitle = tr(locale, "cc.integrations.imap_sub", "只读拉取新邮件与验证码 · 密码永不以明文落盘");
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(imapCard, std::move(card));
        }

        {
            LayoutItem srvIn = makeTextInputItem(
                "input_imap_server", state.imapServerInput,
                tr(locale, "cc.integrations.imap_server_placeholder", "IMAP 服务器（如 imap.gmail.com:993）"),
                IconId::Mail);
            YGNodeRef n1 = yb.addBoundChild(imapCard, std::move(srvIn));
            YGNodeStyleSetHeight(n1, 36.0f);

            LayoutItem addrIn = makeTextInputItem(
                "input_imap_address", state.imapAddressInput,
                tr(locale, "cc.integrations.imap_address_placeholder", "邮箱账号（如 name@example.com）"),
                IconId::Inbox);
            YGNodeRef n2 = yb.addBoundChild(imapCard, std::move(addrIn));
            YGNodeStyleSetHeight(n2, 36.0f);

            YGNodeRef pwdRow = yb.addChild(imapCard);
            YGNodeStyleSetFlexDirection(pwdRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(pwdRow, YGWrapWrap);
            YGNodeStyleSetAlignItems(pwdRow, YGAlignCenter);
            YGNodeStyleSetGap(pwdRow, YGGutterAll, 8.0f);

            const std::string pwdPlaceholder =
                (s.imapAccount.hasPassword && state.imapPasswordInput.value.empty())
                    ? tr(locale, "cc.integrations.imap_password_saved", "已加密保存（输入新密码可更新）")
                    : tr(locale, "cc.integrations.imap_password_placeholder", "应用专用密码 / 授权码");
            LayoutItem pwdIn =
                makeTextInputItem("input_imap_password", state.imapPasswordInput, pwdPlaceholder, IconId::Shield, true);
            YGNodeRef n3 = yb.addBoundChild(pwdRow, std::move(pwdIn));
            YGNodeStyleSetFlexGrow(n3, 1.0f);
            YGNodeStyleSetFlexBasis(n3, 0.0f);
            YGNodeStyleSetMinWidth(n3, 150.0f);
            YGNodeStyleSetHeight(n3, 36.0f);

            LayoutItem saveBtn{};
            saveBtn.id = "btn_imap_save";
            saveBtn.kind = LayoutItemKind::HeroActionButton;
            saveBtn.interactive = true;
            saveBtn.active = true;
            saveBtn.title = tr(locale, "cc.integrations.imap_save", "保存邮箱");
            saveBtn.icon = IconId::Check;
            saveBtn.radius = 12.0f;
            YGNodeRef bn = yb.addBoundChild(pwdRow, std::move(saveBtn));
            YGNodeStyleSetWidth(bn, 104.0f);
            YGNodeStyleSetHeight(bn, 36.0f);
            YGNodeStyleSetFlexShrink(bn, 0.0f);
        }
    }
}

void appendImAggregatorCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                            const ThemeTokens& theme, std::string_view locale) {
    (void)locale;
    const auto& s = state.store.settings();
    // 5. Full-Width Bento Card: IM Message Aggregator (WeChat / QQ / Discord / Telegram)
    {
        YGNodeRef imCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(imCard, YGFlexDirectionColumn);
        setPadding(imCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(imCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_im_aggregator";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "IM 消息聚合（微信 / QQ / 钉钉 / 飞书 / Discord / Telegram）";
            if (!state.live.imFeedback.empty()) {
                card.subtitle = state.live.imFeedback;
            } else {
                card.subtitle = "按来源与会话聚合高频消息 · 支持防刷屏合并、隐私隐藏正文与一键回跳窗口";
            }
            if (!s.imAggregator.enabled) {
                card.badge = "已关闭";
            } else if (state.live.imTotalUnread > 0) {
                card.badge = std::to_string(state.live.imTotalUnread) + " 条未读";
            } else {
                card.badge = "监听中";
            }
            card.icon = IconId::Bell;
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(imCard, std::move(card));
        }

        auto addSwitch = [&](YGNodeRef parent, std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(parent, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        };

        addSwitch(imCard, "sw_im_agg_enabled", "启用 IM 消息聚合",
                  "匹配微信 / QQ / 钉钉 / 飞书 / Discord / Telegram 通知并自动聚合至灵动岛", s.imAggregator.enabled);

        YGNodeRef imSrcRow = yb.addChild(imCard);
        YGNodeStyleSetFlexDirection(imSrcRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(imSrcRow, YGWrapWrap);
        YGNodeStyleSetGap(imSrcRow, YGGutterColumn, 8.0f);
        YGNodeStyleSetGap(imSrcRow, YGGutterRow, 8.0f);
        struct ImSrcChip {
            const char* id;
            const char* label;
            bool active;
            float width;
        };
        const ImSrcChip imChips[] = {
            {"im_agg_src_wechat", "微信", s.imAggregator.wechat, 78.0f},
            {"im_agg_src_qq", "QQ", s.imAggregator.qq, 72.0f},
            {"im_agg_src_dingtalk", "钉钉", s.imAggregator.dingTalkEnabled, 78.0f},
            {"im_agg_src_feishu", "飞书", s.imAggregator.feishuEnabled, 78.0f},
            {"im_agg_src_discord", "Discord", s.imAggregator.discord, 92.0f},
            {"im_agg_src_telegram", "Telegram", s.imAggregator.telegram, 96.0f},
        };
        for (const auto& sc : imChips) {
            LayoutItem chip{};
            chip.id = sc.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = sc.active;
            chip.title = sc.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(imSrcRow, std::move(chip));
            YGNodeStyleSetWidth(n, sc.width);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        addSwitch(imCard, "sw_im_agg_privacy", "隐私模式（隐藏消息正文）",
                  "开启后灵动岛胶囊与卡片仅显示来源与未读数，隐藏具体聊天正文", s.imAggregator.privacyMode);

        addSwitch(imCard, "sw_im_agg_uia_body", "UIA 轻量正文抓取（微信 / 钉钉 / 飞书）",
                  "后台低频读取未发系统 Toast 的 IM 会话列表正文与未读数，不阻塞界面", s.imAggregator.uiaBodyCapture);

        {
            LayoutItem sl{};
            sl.id = "slider_im_agg_merge_window";
            sl.kind = LayoutItemKind::ThickSlider;
            sl.interactive = true;
            sl.title = "同会话防刷屏合并窗口";
            sl.icon = IconId::Clock;
            sl.minValue = 0.0f;
            sl.maxValue = 60.0f;
            sl.value = static_cast<float>(std::min(s.imAggregator.mergeWindowSeconds, 60));
            sl.valueText = formatImMergeWindow(s.imAggregator.mergeWindowSeconds);
            sl.radius = theme.radii.sliderTrack;
            YGNodeRef n = yb.addBoundChild(imCard, std::move(sl));
            YGNodeStyleSetHeight(n, 46.0f);
        }

        // Action row: Mark all read + Clear read
        YGNodeRef imActRow = yb.addChild(imCard);
        YGNodeStyleSetFlexDirection(imActRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(imActRow, YGGutterColumn, 8.0f);
        {
            LayoutItem markAllBtn{};
            markAllBtn.id = "btn_im_agg_mark_all_read";
            markAllBtn.kind = LayoutItemKind::HeroActionButton;
            markAllBtn.interactive = true;
            markAllBtn.active = state.live.imTotalUnread > 0;
            markAllBtn.title = "全部已读";
            markAllBtn.icon = IconId::Check;
            markAllBtn.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(imActRow, std::move(markAllBtn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);

            LayoutItem clearBtn{};
            clearBtn.id = "btn_im_agg_clear_read";
            clearBtn.kind = LayoutItemKind::HeroActionButton;
            clearBtn.interactive = true;
            clearBtn.title = "清理已读";
            clearBtn.icon = IconId::Trash;
            clearBtn.radius = 12.0f;
            YGNodeRef cn = yb.addBoundChild(imActRow, std::move(clearBtn));
            YGNodeStyleSetFlexGrow(cn, 1.0f);
            YGNodeStyleSetHeight(cn, 34.0f);
        }

        // Aggregated conversations list (up to 4 items)
        if (!state.live.imConversations.empty()) {
            const std::size_t maxIm = std::min<std::size_t>(state.live.imConversations.size(), 4);
            for (std::size_t i = 0; i < maxIm; ++i) {
                const auto& conv = state.live.imConversations[i];
                LayoutItem row{};
                row.id = "im_agg_row_" + conv.id;
                row.kind = LayoutItemKind::QuotaSourceRow;
                row.interactive = true;
                row.title = "[" + conv.sourceLabel + "] " + conv.conversation;
                if (s.imAggregator.privacyMode) {
                    row.subtitle = conv.unreadCount > 0 ? (std::to_string(conv.unreadCount) + " 条未读消息（隐私保护）")
                                                        : "已读会话（隐私保护）";
                } else {
                    row.subtitle = conv.displayPreview.empty() ? conv.preview : conv.displayPreview;
                }
                row.badge = conv.unreadCount > 0 ? (std::to_string(conv.unreadCount) + " 未读") : "已读";
                row.value = conv.unreadCount > 0 ? 100.0f : 0.0f;
                row.active = conv.unreadCount > 0;
                row.icon = IconId::Bell;
                row.radius = 12.0f;
                YGNodeRef n = yb.addBoundChild(imCard, std::move(row));
                YGNodeStyleSetHeight(n, 52.0f);

                YGNodeRef convActRow = yb.addChild(imCard);
                YGNodeStyleSetFlexDirection(convActRow, YGFlexDirectionRow);
                YGNodeStyleSetGap(convActRow, YGGutterColumn, 8.0f);
                {
                    LayoutItem focusBtn{};
                    focusBtn.id = "btn_im_agg_focus_" + conv.id;
                    focusBtn.kind = LayoutItemKind::HeroActionButton;
                    focusBtn.interactive = true;
                    focusBtn.title = "回跳窗口";
                    focusBtn.icon = IconId::Terminal;
                    focusBtn.radius = 10.0f;
                    YGNodeRef fn = yb.addBoundChild(convActRow, std::move(focusBtn));
                    YGNodeStyleSetFlexGrow(fn, 1.0f);
                    YGNodeStyleSetHeight(fn, 30.0f);

                    if (conv.unreadCount > 0) {
                        LayoutItem readBtn{};
                        readBtn.id = "btn_im_agg_read_" + conv.id;
                        readBtn.kind = LayoutItemKind::HeroActionButton;
                        readBtn.interactive = true;
                        readBtn.active = true;
                        readBtn.title = "标记已读";
                        readBtn.icon = IconId::Check;
                        readBtn.radius = 10.0f;
                        YGNodeRef rn = yb.addBoundChild(convActRow, std::move(readBtn));
                        YGNodeStyleSetFlexGrow(rn, 1.0f);
                        YGNodeStyleSetHeight(rn, 30.0f);
                    }
                }
            }
        } else {
            LayoutItem row{};
            row.id = "im_agg_row_empty";
            row.kind = LayoutItemKind::QuotaSourceRow;
            row.title = "暂无聚合的 IM 消息";
            row.subtitle = "收到微信 / QQ / 钉钉 / 飞书 / Discord / Telegram 新消息时将自动聚合展示";
            row.badge = s.imAggregator.enabled ? "监听中" : "已关闭";
            row.value = s.imAggregator.enabled ? 100.0f : 0.0f;
            row.active = s.imAggregator.enabled;
            row.icon = IconId::Bell;
            row.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(imCard, std::move(row));
            YGNodeStyleSetHeight(n, 52.0f);
        }
    }
}

void appendPluginCardsCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                           const ThemeTokens& theme) {
    const auto& s = state.store.settings();
    // 7. Full-Width Bento Card: Lightweight Plugins & Custom Cards (Step 5)
    {
        YGNodeRef plCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(plCard, YGFlexDirectionColumn);
        setPadding(plCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(plCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_plugin_cards";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "轻量插件与自定义卡片";
            card.subtitle = "扫描 Data/plugins 本地清单并接收 Named Pipe 扩展卡片推送与操作回调";
            card.badge = std::to_string(state.live.pluginManifests.size()) + " 个插件 · " +
                         std::to_string(state.live.activePluginCards.size()) + " 张活跃卡片";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(plCard, std::move(card));
        }

        // Plugins directory summary + Rescan button
        YGNodeRef dirRow = yb.addChild(plCard);
        YGNodeStyleSetFlexDirection(dirRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(dirRow, YGGutterColumn, 10.0f);
        YGNodeStyleSetAlignItems(dirRow, YGAlignCenter);
        {
            LayoutItem dirInfo{};
            dirInfo.id = "plugin_cards_dir_info";
            dirInfo.kind = LayoutItemKind::QuotaSourceRow;
            dirInfo.title = "本地插件目录";
            dirInfo.subtitle = state.live.pluginsDirectory.empty() ? "Data/plugins/<plugin-id>/manifest.json"
                                                                   : state.live.pluginsDirectory;
            dirInfo.badge = state.live.connected ? "IPC 同步中" : "离线扫描";
            dirInfo.value = state.live.connected ? 100.0f : 50.0f;
            dirInfo.active = state.live.connected;
            dirInfo.icon = IconId::Integrations;
            dirInfo.radius = 12.0f;
            YGNodeRef dn = yb.addBoundChild(dirRow, std::move(dirInfo));
            YGNodeStyleSetFlexGrow(dn, 1.0f);
            YGNodeStyleSetFlexBasis(dn, 0.0f);
            YGNodeStyleSetHeight(dn, 50.0f);

            LayoutItem reloadBtn{};
            reloadBtn.id = "btn_plugins_reload";
            reloadBtn.kind = LayoutItemKind::HeroActionButton;
            reloadBtn.interactive = true;
            reloadBtn.active = true;
            reloadBtn.title = "重新扫描插件";
            reloadBtn.icon = IconId::Refresh;
            reloadBtn.radius = 12.0f;
            YGNodeRef rn = yb.addBoundChild(dirRow, std::move(reloadBtn));
            YGNodeStyleSetWidth(rn, 138.0f);
            YGNodeStyleSetHeight(rn, 36.0f);
        }

        if (!state.live.pluginManifests.empty()) {
            const std::size_t maxPlugins = std::min<std::size_t>(state.live.pluginManifests.size(), 6);
            for (std::size_t i = 0; i < maxPlugins; ++i) {
                const auto& pm = state.live.pluginManifests[i];
                const bool en = s.plugins.isEnabled(pm.id, pm.enabled);
                const std::string title =
                    (pm.name.empty() ? pm.id : pm.name) + (pm.version.empty() ? "" : (" v" + pm.version));
                std::string sub;
                if (!pm.error.empty()) {
                    sub = "清单异常：" + pm.error;
                } else {
                    sub = formatPermissionsSummary(pm.permissions);
                    if (pm.activeCardCount > 0) {
                        sub += " · " + std::to_string(pm.activeCardCount) + " 张活跃卡片";
                    } else if (!pm.author.empty()) {
                        sub += " · " + pm.author;
                    }
                }
                LayoutItem sw{};
                sw.id = "sw_plugin_card_" + pm.id;
                sw.kind = LayoutItemKind::SwitchRow;
                sw.interactive = true;
                sw.title = title;
                sw.subtitle = sub;
                sw.active = en && pm.error.empty();
                sw.radius = 12.0f;
                YGNodeRef sn = yb.addBoundChild(plCard, std::move(sw));
                YGNodeStyleSetHeight(sn, 42.0f);
            }
        } else {
            LayoutItem emptyRow{};
            emptyRow.id = "plugin_cards_empty";
            emptyRow.kind = LayoutItemKind::QuotaSourceRow;
            emptyRow.title = "尚未发现本地轻量插件";
            emptyRow.subtitle = "在 Data/plugins/<plugin-id>/manifest.json 放置清单或通过 Named Pipe 推送自定义卡片";
            emptyRow.badge = "待接入";
            emptyRow.value = 0.0f;
            emptyRow.icon = IconId::Integrations;
            emptyRow.radius = 12.0f;
            YGNodeRef en = yb.addBoundChild(plCard, std::move(emptyRow));
            YGNodeStyleSetHeight(en, 52.0f);
        }

        if (!state.live.activePluginCards.empty()) {
            const std::size_t maxCards = std::min<std::size_t>(state.live.activePluginCards.size(), 4);
            for (std::size_t i = 0; i < maxCards; ++i) {
                const auto& c = state.live.activePluginCards[i];
                LayoutItem crow{};
                crow.id = "plugin_card_row_" + c.pluginId + "_" + c.cardId;
                crow.kind = LayoutItemKind::QuotaSourceRow;
                crow.title = "[" + c.pluginId + "] " + c.title;
                crow.subtitle = c.subtitle.empty() ? c.compactText : c.subtitle;
                crow.badge = c.badge.empty() ? "活跃中" : c.badge;
                crow.value = c.progress >= 0.0 ? static_cast<float>(c.progress * 100.0) : 100.0f;
                crow.active = true;
                crow.icon = IconId::Island;
                crow.radius = 12.0f;
                YGNodeRef cn = yb.addBoundChild(plCard, std::move(crow));
                YGNodeStyleSetHeight(cn, 50.0f);
            }
        }
    }
}

void appendUnreadInboxCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                           const ThemeTokens& theme) {
    const auto& s = state.store.settings();
    // 8. Full-Width Bento Card: Unified Unread Inbox (Step 6)
    {
        YGNodeRef uiCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(uiCard, YGFlexDirectionColumn);
        setPadding(uiCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(uiCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_unread_inbox";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "未读收件箱";
            card.subtitle = formatUnreadInboxSummary(state.live.unreadInbox, s.unreadInbox);
            card.badge = state.live.unreadInbox.totalUnread > 0
                             ? (std::to_string(state.live.unreadInbox.totalUnread) + " 条未读")
                             : "全部已读";
            card.icon = IconId::Mail;
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(uiCard, std::move(card));
        }

        {
            LayoutItem sw{};
            sw.id = "sw_unread_inbox_enabled";
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = "启用统一未读收件箱";
            sw.subtitle = "汇总 IM、系统通知、邮件与插件卡片未读条目，勿扰期间静默收集并在退出后统一浏览";
            sw.active = s.unreadInbox.enabled;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(uiCard, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        }

        // Per-source filter chips with live unread counts
        YGNodeRef srcRow = yb.addChild(uiCard);
        YGNodeStyleSetFlexDirection(srcRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(srcRow, YGWrapWrap);
        YGNodeStyleSetGap(srcRow, YGGutterColumn, 8.0f);
        YGNodeStyleSetGap(srcRow, YGGutterRow, 8.0f);

        struct InboxSrcChip {
            const char* id;
            std::string label;
            bool active;
            float width;
        };
        const InboxSrcChip srcChips[] = {
            {"unread_inbox_src_im", "IM 消息 (" + std::to_string(state.live.unreadInbox.imUnread) + ")",
             s.unreadInbox.includeIm, 118.0f},
            {"unread_inbox_src_system", "系统通知 (" + std::to_string(state.live.unreadInbox.systemUnread) + ")",
             s.unreadInbox.includeSystem, 126.0f},
            {"unread_inbox_src_mail", "邮件提醒 (" + std::to_string(state.live.unreadInbox.mailUnread) + ")",
             s.unreadInbox.includeMail, 126.0f},
            {"unread_inbox_src_plugin", "插件卡片 (" + std::to_string(state.live.unreadInbox.pluginUnread) + ")",
             s.unreadInbox.includePlugin, 126.0f},
        };
        for (const auto& sc : srcChips) {
            LayoutItem chip{};
            chip.id = sc.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = sc.active;
            chip.title = sc.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(srcRow, std::move(chip));
            YGNodeStyleSetWidth(n, sc.width);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Action row: Mark all read + Clear read
        YGNodeRef uiActRow = yb.addChild(uiCard);
        YGNodeStyleSetFlexDirection(uiActRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(uiActRow, YGGutterColumn, 8.0f);
        {
            LayoutItem markAllBtn{};
            markAllBtn.id = "btn_unread_inbox_mark_all_read";
            markAllBtn.kind = LayoutItemKind::HeroActionButton;
            markAllBtn.interactive = true;
            markAllBtn.active = state.live.unreadInbox.totalUnread > 0;
            markAllBtn.title = "一键全部已读";
            markAllBtn.icon = IconId::Check;
            markAllBtn.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(uiActRow, std::move(markAllBtn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);

            LayoutItem clearBtn{};
            clearBtn.id = "btn_unread_inbox_clear_read";
            clearBtn.kind = LayoutItemKind::HeroActionButton;
            clearBtn.interactive = true;
            clearBtn.title = "清理已读条目";
            clearBtn.icon = IconId::Trash;
            clearBtn.radius = 12.0f;
            YGNodeRef cn = yb.addBoundChild(uiActRow, std::move(clearBtn));
            YGNodeStyleSetFlexGrow(cn, 1.0f);
            YGNodeStyleSetHeight(cn, 34.0f);
        }
    }
}

void appendCalendarSyncCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                            const ThemeTokens& theme, bool twoCol) {
    const auto& s = state.store.settings();
    // 9. Bento Card: External Calendar & Todo Sync (Step 7)
    {
        YGNodeRef calCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(calCard, YGFlexDirectionColumn);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(calCard, 1.0f);
            YGNodeStyleSetFlexBasis(calCard, 0.0f);
        }
        setPadding(calCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(calCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_calendar_sync";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "日历与待办外部同步（ICS / CalDAV）";
            card.subtitle = formatCalendarSyncSummary(state.live.calendarSync, s.calendarSync);
            if (state.live.calendarSync.activeReminder.has_value()) {
                card.badge = "会前 " + state.live.calendarSync.activeReminder->countdownText;
            } else if (s.calendarSync.enabled) {
                card.badge = std::to_string(s.calendarSync.sources.size()) + " 个日历源";
            } else {
                card.badge = "已关闭";
            }
            card.icon = IconId::Calendar;
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(calCard, std::move(card));
        }

        // Master switch + Show Todos switch
        {
            LayoutItem sw{};
            sw.id = "sw_calendar_sync_enabled";
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = "启用外部日历与会前倒计时提醒";
            sw.subtitle = "解析 ICS / CalDAV 日程，会前弹出倒计时与一键入会";
            sw.active = s.calendarSync.enabled;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(calCard, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        }
        {
            LayoutItem swTodo{};
            swTodo.id = "sw_calendar_show_todos";
            swTodo.kind = LayoutItemKind::SwitchRow;
            swTodo.interactive = true;
            swTodo.title = "同步并展示 VTODO 待办事项";
            swTodo.subtitle = "合并外部日历中的未完成待办任务（当前 " +
                              std::to_string(state.live.calendarSync.pendingTodoCount) + " 项待办）";
            swTodo.active = s.calendarSync.showTodos;
            swTodo.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(calCard, std::move(swTodo));
            YGNodeStyleSetHeight(n, 42.0f);
        }

        // Reminder lead time chips (5 / 10 / 15 / 30 min)
        YGNodeRef leadRow = yb.addChild(calCard);
        YGNodeStyleSetFlexDirection(leadRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(leadRow, YGWrapWrap);
        YGNodeStyleSetGap(leadRow, YGGutterColumn, 8.0f);
        YGNodeStyleSetGap(leadRow, YGGutterRow, 8.0f);
        struct CalChip {
            const char* id;
            const char* label;
            bool active;
            float width;
        };
        const CalChip leadChips[] = {
            {"cal_lead_5", "提前 5 分钟", s.calendarSync.reminderLeadMinutes == 5, 102.0f},
            {"cal_lead_10", "提前 10 分钟", s.calendarSync.reminderLeadMinutes == 10, 108.0f},
            {"cal_lead_15", "提前 15 分钟", s.calendarSync.reminderLeadMinutes == 15, 108.0f},
            {"cal_lead_30", "提前 30 分钟", s.calendarSync.reminderLeadMinutes == 30, 108.0f},
        };
        for (const auto& lc : leadChips) {
            LayoutItem chip{};
            chip.id = lc.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = lc.active;
            chip.title = lc.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(leadRow, std::move(chip));
            YGNodeStyleSetWidth(n, lc.width);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Sync interval chips (15 / 30 / 60 min)
        YGNodeRef intervalRow = yb.addChild(calCard);
        YGNodeStyleSetFlexDirection(intervalRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(intervalRow, YGWrapWrap);
        YGNodeStyleSetGap(intervalRow, YGGutterColumn, 8.0f);
        YGNodeStyleSetGap(intervalRow, YGGutterRow, 8.0f);
        const CalChip intervalChips[] = {
            {"cal_interval_15", "每 15 分钟同步", s.calendarSync.syncIntervalMinutes == 15, 122.0f},
            {"cal_interval_30", "每 30 分钟同步", s.calendarSync.syncIntervalMinutes == 30, 122.0f},
            {"cal_interval_60", "每 60 分钟同步", s.calendarSync.syncIntervalMinutes == 60, 122.0f},
        };
        for (const auto& ic : intervalChips) {
            LayoutItem chip{};
            chip.id = ic.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = ic.active;
            chip.title = ic.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(intervalRow, std::move(chip));
            YGNodeStyleSetWidth(n, ic.width);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Active upcoming meeting reminder banner (if any)
        if (state.live.calendarSync.activeReminder.has_value()) {
            const auto& rem = *state.live.calendarSync.activeReminder;
            YGNodeRef remRow = yb.addChild(calCard);
            YGNodeStyleSetFlexDirection(remRow, YGFlexDirectionRow);
            YGNodeStyleSetAlignItems(remRow, YGAlignCenter);
            YGNodeStyleSetGap(remRow, YGGutterColumn, 8.0f);

            LayoutItem info{};
            info.id = "cal_active_reminder_banner";
            info.kind = LayoutItemKind::QuotaSourceRow;
            info.title = "即将开始 · " + rem.summary;
            info.subtitle = rem.timeRangeText + (rem.meetingPlatform.empty() ? "" : (" · " + rem.meetingPlatform)) +
                            " · 倒计时 " + rem.countdownText;
            info.badge = rem.countdownText;
            info.icon = IconId::Clock;
            info.radius = 12.0f;
            YGNodeRef inNode = yb.addBoundChild(remRow, std::move(info));
            YGNodeStyleSetFlexGrow(inNode, 1.0f);
            YGNodeStyleSetHeight(inNode, 54.0f);

            if (!rem.meetingUrl.empty()) {
                LayoutItem joinBtn{};
                joinBtn.id = "btn_calendar_join_meeting";
                joinBtn.kind = LayoutItemKind::HeroActionButton;
                joinBtn.interactive = true;
                joinBtn.active = true;
                joinBtn.title = "立即入会";
                joinBtn.icon = IconId::ChevronRight;
                joinBtn.radius = 12.0f;
                YGNodeRef jn = yb.addBoundChild(remRow, std::move(joinBtn));
                YGNodeStyleSetWidth(jn, 108.0f);
                YGNodeStyleSetHeight(jn, 36.0f);
            }

            LayoutItem disBtn{};
            disBtn.id = "btn_calendar_dismiss_reminder";
            disBtn.kind = LayoutItemKind::HeroActionButton;
            disBtn.interactive = true;
            disBtn.title = "知道了";
            disBtn.icon = IconId::Check;
            disBtn.radius = 12.0f;
            YGNodeRef dn = yb.addBoundChild(remRow, std::move(disBtn));
            YGNodeStyleSetWidth(dn, 90.0f);
            YGNodeStyleSetHeight(dn, 36.0f);
        }

        // Subscription sources list (merge live runtime telemetry when available)
        for (std::size_t i = 0; i < s.calendarSync.sources.size() && i < 6; ++i) {
            CalendarSourceItem src = s.calendarSync.sources[i];
            for (const auto& liveSrc : state.live.calendarSync.sources) {
                if (liveSrc.id == src.id) {
                    src.lastSyncTime = liveSrc.lastSyncTime;
                    src.lastError = liveSrc.lastError;
                    src.eventCount = liveSrc.eventCount;
                    src.todoCount = liveSrc.todoCount;
                    break;
                }
            }
            YGNodeRef srcRow = yb.addChild(calCard);
            YGNodeStyleSetFlexDirection(srcRow, YGFlexDirectionRow);
            YGNodeStyleSetAlignItems(srcRow, YGAlignCenter);
            YGNodeStyleSetGap(srcRow, YGGutterColumn, 8.0f);

            LayoutItem sw{};
            sw.id = "cal_src_toggle:" + src.id;
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = src.name + "（" + calendarSourceTypeLabel(src.type) + "）";
            sw.subtitle = formatCalendarSourceMeta(src);
            sw.active = src.enabled;
            sw.radius = 12.0f;
            YGNodeRef sn = yb.addBoundChild(srcRow, std::move(sw));
            YGNodeStyleSetFlexGrow(sn, 1.0f);
            YGNodeStyleSetHeight(sn, 44.0f);

            LayoutItem rmBtn{};
            rmBtn.id = "cal_src_remove:" + src.id;
            rmBtn.kind = LayoutItemKind::HeroActionButton;
            rmBtn.interactive = true;
            rmBtn.title = "移除";
            rmBtn.icon = IconId::Trash;
            rmBtn.radius = 12.0f;
            YGNodeRef rn = yb.addBoundChild(srcRow, std::move(rmBtn));
            YGNodeStyleSetWidth(rn, 84.0f);
            YGNodeStyleSetHeight(rn, 36.0f);
        }

        // Action row: Sync Now + Add Sample/Local Source
        YGNodeRef calActRow = yb.addChild(calCard);
        YGNodeStyleSetFlexDirection(calActRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(calActRow, YGGutterColumn, 8.0f);
        {
            LayoutItem syncBtn{};
            syncBtn.id = "btn_calendar_sync_now";
            syncBtn.kind = LayoutItemKind::HeroActionButton;
            syncBtn.interactive = true;
            syncBtn.active = s.calendarSync.enabled;
            syncBtn.title = state.live.calendarSync.syncing ? "正在同步…" : "立即同步";
            syncBtn.icon = IconId::Refresh;
            syncBtn.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(calActRow, std::move(syncBtn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);

            LayoutItem addBtn{};
            addBtn.id = "btn_calendar_add_sample";
            addBtn.kind = LayoutItemKind::HeroActionButton;
            addBtn.interactive = true;
            addBtn.title = "添加示例/本地订阅源";
            addBtn.icon = IconId::Plus;
            addBtn.radius = 12.0f;
            YGNodeRef an = yb.addBoundChild(calActRow, std::move(addBtn));
            YGNodeStyleSetFlexGrow(an, 1.0f);
            YGNodeStyleSetHeight(an, 34.0f);
        }
    }
}

std::string formatCountdownMmSs(int totalSec) {
    const int clamped = std::max(0, totalSec);
    const int mm = clamped / 60;
    const int ss = clamped % 60;
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d:%02d", mm, ss);
    return std::string(buf);
}

void buildFocusClipboardPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    const auto& ft = state.live.focusTimer;
    const int todayFocusMin = static_cast<int>(ft.todayFocusMs / 60000.0);

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.focus_clipboard", "专注与剪贴板");
        hdr.subtitle = "番茄钟专注节律、剪贴板历史、拖放文件中转架与日历待办同步";
        hdr.badge = ft.running ? "专注计时中" : ("今日专注 " + std::to_string(todayFocusMin) + " 分钟");
        hdr.active = ft.running;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    // 2. Top 2-Column Row: Pomodoro Focus Timer (with 12px CircularProgressRing) | Clipboard History
    YGNodeRef topRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(topRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(topRow, YGGutterAll, 14.0f);

    // Left: Pomodoro Focus Timer Card
    {
        YGNodeRef focusCard = yb.addChild(topRow);
        YGNodeStyleSetFlexDirection(focusCard, YGFlexDirectionColumn);
        setPadding(focusCard, 16.0f, 50.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(focusCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(focusCard, 1.0f);
            YGNodeStyleSetFlexBasis(focusCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_focus_timer";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "番茄钟与专注统计";
            card.subtitle = "与 island-core 实时同步专注周期、倒计时与今日专注时长";
            card.badge = ft.running ? ("第 " + std::to_string(std::max(1, ft.round)) + "/" +
                                       std::to_string(std::max(1, ft.rounds)) + " 轮")
                                    : (std::to_string(state.focusPresetMinutes) + " 分钟预设");
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(focusCard, std::move(card));
        }

        const int totalSec =
            (ft.durationSeconds > 0) ? ft.durationSeconds : std::max(60, state.focusPresetMinutes * 60);
        const int elapsedSec = std::clamp(static_cast<int>(ft.elapsedMs / 1000.0), 0, totalSec);
        const int remainSec = std::max(0, totalSec - elapsedSec);
        const float progressPct =
            totalSec > 0
                ? std::clamp(static_cast<float>(elapsedSec) * 100.0f / static_cast<float>(totalSec), 0.0f, 100.0f)
                : 0.0f;

        // Centered 12px M3E CircularProgressRing
        YGNodeRef ringRow = yb.addChild(focusCard);
        YGNodeStyleSetFlexDirection(ringRow, YGFlexDirectionRow);
        YGNodeStyleSetJustifyContent(ringRow, YGJustifyCenter);
        YGNodeStyleSetAlignItems(ringRow, YGAlignCenter);
        {
            LayoutItem ring{};
            ring.id = "ring_focus_progress";
            ring.kind = LayoutItemKind::CircularProgressRing;
            ring.title = "番茄钟进度";
            ring.value = progressPct;
            ring.minValue = 0.0f;
            ring.maxValue = 100.0f;
            ring.valueText = formatCountdownMmSs(remainSec);
            ring.subtitle = ft.running ? (ft.phase == "rest" ? "休息中" : "专注中")
                                       : (ft.finished ? "本轮已完成" : "就绪 · 点击开始");
            ring.active = ft.running;
            ring.tabularNumerals = true;
            YGNodeRef rn = yb.addBoundChild(ringRow, std::move(ring));
            YGNodeStyleSetWidth(rn, 152.0f);
            YGNodeStyleSetHeight(rn, 152.0f);
        }

        // Preset selector (15 / 25 / 45 / 60 min)
        {
            int presetIdx = 1;
            if (state.focusPresetMinutes <= 15)
                presetIdx = 0;
            else if (state.focusPresetMinutes <= 25)
                presetIdx = 1;
            else if (state.focusPresetMinutes <= 45)
                presetIdx = 2;
            else
                presetIdx = 3;

            LayoutItem seg{};
            seg.id = "seg_focus_preset";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "专注时长预设";
            seg.options = {"15 分", "25 分", "45 分", "60 分"};
            seg.selectedIndex = presetIdx;
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(focusCard, std::move(seg));
            YGNodeStyleSetHeight(n, 54.0f);
        }

        // M3E SplitButton: Primary Start/Pause, Secondary Reset
        {
            YGNodeRef actRow = yb.addChild(focusCard);
            YGNodeStyleSetFlexDirection(actRow, YGFlexDirectionRow);
            YGNodeStyleSetJustifyContent(actRow, YGJustifyCenter);
            LayoutItem splitBtn{};
            splitBtn.id = "btn_focus_start_pause";
            splitBtn.splitSecondaryId = "btn_focus_reset";
            splitBtn.kind = LayoutItemKind::SplitButton;
            splitBtn.interactive = true;
            splitBtn.title = ft.running ? "暂停专注" : "开始专注";
            splitBtn.subtitle = "重置";
            splitBtn.icon = ft.running ? IconId::Pause : IconId::Play;
            splitBtn.active = true;
            splitBtn.radius = theme.radii.buttonPill;
            YGNodeRef bn = yb.addBoundChild(actRow, std::move(splitBtn));
            YGNodeStyleSetWidth(bn, 196.0f);
            YGNodeStyleSetHeight(bn, 38.0f);
        }

        // Compact stats mini row
        YGNodeRef statsRow = yb.addChild(focusCard);
        YGNodeStyleSetFlexDirection(statsRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(statsRow, YGGutterColumn, 10.0f);
        {
            LayoutItem c1{};
            c1.id = "stat_focus_today";
            c1.kind = LayoutItemKind::StatusMiniCard;
            c1.title = "今日专注";
            c1.valueText = std::to_string(todayFocusMin) + " 分钟";
            c1.icon = IconId::Clock;
            c1.active = todayFocusMin > 0;
            c1.radius = theme.radii.innerTile;
            YGNodeRef n1 = yb.addBoundChild(statsRow, std::move(c1));
            YGNodeStyleSetFlexGrow(n1, 1.0f);
            YGNodeStyleSetFlexBasis(n1, 0.0f);
            YGNodeStyleSetHeight(n1, 74.0f);

            LayoutItem c2{};
            c2.id = "stat_focus_round";
            c2.kind = LayoutItemKind::StatusMiniCard;
            c2.title = "当前轮次";
            c2.valueText = std::to_string(std::max(1, ft.round)) + " / " + std::to_string(std::max(1, ft.rounds));
            c2.icon = IconId::Sparkles;
            c2.active = ft.running;
            c2.radius = theme.radii.innerTile;
            YGNodeRef n2 = yb.addBoundChild(statsRow, std::move(c2));
            YGNodeStyleSetFlexGrow(n2, 1.0f);
            YGNodeStyleSetFlexBasis(n2, 0.0f);
            YGNodeStyleSetHeight(n2, 74.0f);
        }

        {
            LayoutItem sw{};
            sw.id = "sw_app_mono_digits";
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = "等宽数字防抖动";
            sw.subtitle = "倒计时与番茄钟跳秒时保持数字对齐";
            sw.active = s.timerMonoDigits;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(focusCard, std::move(sw));
            YGNodeStyleSetHeight(n, 40.0f);
        }
        {
            LayoutItem sw{};
            sw.id = "sw_ext_todo";
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = "待办日程提醒";
            sw.subtitle = "到期任务自动上岛并同步记录到本地收件箱";
            sw.active = s.todoRemindersEnabled;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(focusCard, std::move(sw));
            YGNodeStyleSetHeight(n, 40.0f);
        }
    }

    // Right: Clipboard History Card
    appendClipboardCard(yb, topRow, state, theme, twoCol);

    // 3. Bottom 2-Column Row: File Shelf | External Calendar & Todo Sync
    YGNodeRef botRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(botRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(botRow, YGGutterAll, 14.0f);
    appendFileShelfCard(yb, botRow, state, theme, twoCol);
    appendCalendarSyncCard(yb, botRow, state, theme, twoCol);
}

void buildNotificationsDevicesPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                                   const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    const int unreadCount =
        std::max(state.live.unreadNotificationCount, countUnreadInboxItems(state.live.notificationHistory));

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.notifications_devices", "通知与设备");
        hdr.subtitle = "通知转发与过滤规则、蓝牙与外设提醒、IM 消息聚合及统一未读收件箱";
        if (s.pauseNotifications) {
            hdr.badge = "免打扰已开启";
            hdr.active = false;
        } else if (!s.notificationsEnabled) {
            hdr.badge = "通知接管已暂停";
            hdr.active = false;
        } else {
            hdr.badge =
                unreadCount > 0 ? ("实时监听 · " + std::to_string(unreadCount) + " 条未读") : "实时监听 · 全部已读";
            hdr.active = true;
        }
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    // 2. Top Status Overview Card
    appendNotifOverviewCard(yb, contentCol, state, theme, twoCol);

    // 3. 2-Column Row: Notification Rules | Devices & System Hints
    YGNodeRef midRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(midRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(midRow, YGGutterAll, 14.0f);
    appendNotifRulesCard(yb, midRow, state, theme, twoCol, locale);

    {
        YGNodeRef devCard = yb.addChild(midRow);
        YGNodeStyleSetFlexDirection(devCard, YGFlexDirectionColumn);
        setPadding(devCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(devCard, YGGutterRow, 8.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(devCard, 1.0f);
            YGNodeStyleSetFlexBasis(devCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_devices_reminders";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "设备连接与系统提示";
            card.subtitle = "蓝牙音频、电源充电、天气与系统提示上岛策略";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(devCard, std::move(card));
        }
        auto addSwitch = [&](std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(devCard, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        };
        addSwitch("sw_device_reminders", "外设与蓝牙连接提醒", "耳机、键鼠电量变化与蓝牙接入时在灵动岛提示",
                  s.deviceRemindersEnabled);
        addSwitch("sw_system_hints", "系统状态快捷提示", "音量、亮度、大小写切换与电源接入轻提示",
                  s.systemStateHintsEnabled);
        addSwitch("sw_ext_weather", "天气预警与早晚摘要", "灵动岛同步展示实时天气变化与极端天气提醒",
                  s.weatherAlertsEnabled);
        addSwitch("sw_sys_alert_autodismiss", "提醒自动收起", "通知与设备提示到期后自动折叠回胶囊",
                  s.alertAutoDismissEnabled);
    }

    // 4. IM Aggregator + Unread Inbox + Mailbox/Notification History
    appendImAggregatorCard(yb, contentCol, state, theme, locale);
    appendUnreadInboxCard(yb, contentCol, state, theme);
    appendMailboxInboxCard(yb, contentCol, state, theme, locale);
}

void buildAiQuotaPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                      bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.ai_quota", "AI 额度");
        hdr.subtitle = "覆盖全部 28 个 AI 提供商与本地编码 Agent 会话追踪 · 凭据经 DPAPI 加密保护";
        hdr.badge =
            s.aiQuotaMonitor.enabled ? ("监控中 · " + std::to_string(quotaProviderCatalog().size()) + " 源") : "已待机";
        hdr.active = s.aiQuotaMonitor.enabled;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    // 2. 2-Column Bento Grid: Left = AI Quota Monitor (28 providers), Right = Custom Source + Live AI Session Monitor
    YGNodeRef mainRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(mainRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(mainRow, YGGutterAll, 14.0f);

    YGNodeRef leftCol = yb.addChild(mainRow);
    YGNodeStyleSetFlexDirection(leftCol, YGFlexDirectionColumn);
    YGNodeStyleSetGap(leftCol, YGGutterRow, 14.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(leftCol, 1.08f);
        YGNodeStyleSetFlexBasis(leftCol, 0.0f);
    }
    appendAiQuotaCard(yb, leftCol, state, theme);

    YGNodeRef rightCol = yb.addChild(mainRow);
    YGNodeStyleSetFlexDirection(rightCol, YGFlexDirectionColumn);
    YGNodeStyleSetGap(rightCol, YGGutterRow, 14.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(rightCol, 1.0f);
        YGNodeStyleSetFlexBasis(rightCol, 0.0f);
    }
    appendQuotaCustomSourceCard(yb, rightCol, state, theme, false, locale);
    appendAiSessionMonitorCard(yb, rightCol, state, theme);
}

void buildMailVerifyPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                         const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.mail_verify", "邮箱验证");
        hdr.subtitle = "只读 IMAP 邮箱监听、验证码自动提取与一键复制上岛";
        hdr.badge = s.verificationCodeEnabled ? "验证码提取已开启" : "已关闭";
        hdr.active = s.verificationCodeEnabled || s.mailExtensionEnabled;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    // 2. 2-Column Row: OTP & Mail Extension Controls | IMAP Account Credentials
    YGNodeRef mainRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(mainRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(mainRow, YGGutterAll, 14.0f);

    {
        YGNodeRef otpCard = yb.addChild(mainRow);
        YGNodeStyleSetFlexDirection(otpCard, YGFlexDirectionColumn);
        setPadding(otpCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(otpCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(otpCard, 1.0f);
            YGNodeStyleSetFlexBasis(otpCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_mail_otp";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "邮箱扩展与验证码提取";
            card.subtitle = "自动识别新邮件与通知中的 4-8 位验证码并一键复制";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(otpCard, std::move(card));
        }

        auto addSwitch = [&](std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(otpCard, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        };
        addSwitch("sw_ext_mail", "本地邮箱扩展", "只读连接已加密 IMAP 账户，凭据永不以明文暴露",
                  s.mailExtensionEnabled);
        addSwitch("sw_ext_otp", "验证码自动提取上岛", "识别新邮件与通知中的验证码并一键复制",
                  s.verificationCodeEnabled);

        // Recent OTP / Mail messages preview
        int shown = 0;
        for (const auto& m : state.live.notificationHistory) {
            const bool isMailOrOtp =
                (m.kind == "notice" || m.appId.find("mail") != std::string::npos ||
                 m.title.find("验证") != std::string::npos || m.body.find("验证") != std::string::npos ||
                 m.title.find("OTP") != std::string::npos || m.title.find("Code") != std::string::npos);
            if (!isMailOrOtp) continue;
            LayoutItem row{};
            row.id = "inbox_item_" + m.id;
            row.kind = LayoutItemKind::InboxMessageRow;
            row.interactive = true;
            row.title = m.title.empty() ? m.appName : m.title;
            row.subtitle = m.body;
            row.badge = m.clock.empty() ? "邮件" : m.clock;
            row.active = m.unread;
            row.icon = IconId::Mail;
            row.radius = 12.0f;
            YGNodeRef rn = yb.addBoundChild(otpCard, std::move(row));
            YGNodeStyleSetHeight(rn, 54.0f);
            if (++shown >= 4) break;
        }
        if (shown == 0) {
            LayoutItem emptyRow{};
            emptyRow.id = "mail_otp_empty";
            emptyRow.kind = LayoutItemKind::QuotaSourceRow;
            emptyRow.title = "暂无近期验证码记录";
            emptyRow.subtitle = "配置右侧 IMAP 账户并开启开关后，新验证码将自动提取上岛";
            emptyRow.badge = s.verificationCodeEnabled ? "监听中" : "待启用";
            emptyRow.value = s.verificationCodeEnabled ? 100.0f : 0.0f;
            emptyRow.active = s.verificationCodeEnabled;
            emptyRow.icon = IconId::Mail;
            emptyRow.radius = 12.0f;
            YGNodeRef en = yb.addBoundChild(otpCard, std::move(emptyRow));
            YGNodeStyleSetHeight(en, 52.0f);
        }
    }

    appendImapCredentialsCard(yb, mainRow, state, theme, twoCol, locale);
}

void buildHealthRemindersPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                              const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    const int goalMl = std::max(500, s.reminderPlugins.hydrationGoalMl);
    const int drankMl = std::max(0, state.live.hydrationDrankMl);
    const float hydrationPct =
        std::clamp(static_cast<float>(drankMl) * 100.0f / static_cast<float>(goalMl), 0.0f, 100.0f);

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.health_reminders", "健康提醒");
        hdr.subtitle = "喝水打卡进度环、饮水目标调节与久坐活动拉伸提醒";
        hdr.badge = std::to_string(drankMl) + " / " + std::to_string(goalMl) + " mL";
        hdr.active = s.reminderPlugins.hydrationEnabled || s.reminderPlugins.sedentaryEnabled;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    auto addSwitch = [&](YGNodeRef p, std::string id, std::string title, std::string sub, bool active) {
        LayoutItem sw{};
        sw.id = std::move(id);
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = std::move(title);
        sw.subtitle = std::move(sub);
        sw.active = active;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(p, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    };

    auto addSlider = [&](YGNodeRef p, std::string id, std::string title, IconId icon, float val, float minV, float maxV,
                         std::string valText) {
        LayoutItem sl{};
        sl.id = std::move(id);
        sl.kind = LayoutItemKind::ThickSlider;
        sl.interactive = true;
        sl.title = std::move(title);
        sl.icon = icon;
        sl.value = val;
        sl.minValue = minV;
        sl.maxValue = maxV;
        sl.valueText = std::move(valText);
        sl.radius = theme.radii.sliderTrack;
        YGNodeRef n = yb.addBoundChild(p, std::move(sl));
        YGNodeStyleSetHeight(n, 46.0f);
    };

    // 2. 2-Column Bento Row: Hydration Card (with 12px CircularProgressRing) | Sedentary Card
    YGNodeRef mainRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(mainRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(mainRow, YGGutterAll, 14.0f);

    // Left: Hydration Card
    {
        YGNodeRef hydCard = yb.addChild(mainRow);
        YGNodeStyleSetFlexDirection(hydCard, YGFlexDirectionColumn);
        setPadding(hydCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(hydCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(hydCard, 1.0f);
            YGNodeStyleSetFlexBasis(hydCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_health_hydration";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "喝水打卡与目标进度";
            card.subtitle = "点击打卡即时记录饮水量，并与灵动岛提醒周期联动";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(hydCard, std::move(card));
        }

        // Centered 12px CircularProgressRing for hydration progress
        YGNodeRef ringRow = yb.addChild(hydCard);
        YGNodeStyleSetFlexDirection(ringRow, YGFlexDirectionRow);
        YGNodeStyleSetJustifyContent(ringRow, YGJustifyCenter);
        YGNodeStyleSetAlignItems(ringRow, YGAlignCenter);
        {
            LayoutItem ring{};
            ring.id = "ring_hydration_progress";
            ring.kind = LayoutItemKind::CircularProgressRing;
            ring.title = "今日饮水进度";
            ring.value = hydrationPct;
            ring.minValue = 0.0f;
            ring.maxValue = 100.0f;
            ring.valueText = std::to_string(drankMl) + " mL";
            ring.subtitle = "目标 " + std::to_string(goalMl) + " mL";
            ring.active = s.reminderPlugins.hydrationEnabled;
            ring.tabularNumerals = true;
            YGNodeRef rn = yb.addBoundChild(ringRow, std::move(ring));
            YGNodeStyleSetWidth(rn, 148.0f);
            YGNodeStyleSetHeight(rn, 148.0f);
        }

        addSwitch(hydCard, "sw_rem_hydration", "启用喝水提醒",
                  "今日已饮 " + std::to_string(drankMl) + " / " + std::to_string(goalMl) + " mL",
                  s.reminderPlugins.hydrationEnabled);

        {
            YGNodeRef actRow = yb.addChild(hydCard);
            YGNodeStyleSetFlexDirection(actRow, YGFlexDirectionRow);
            YGNodeStyleSetAlignItems(actRow, YGAlignFlexEnd);
            YGNodeStyleSetGap(actRow, YGGutterColumn, 10.0f);

            LayoutItem seg{};
            seg.id = "seg_rem_hydration_min";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "喝水提醒周期";
            seg.options = {"30分", "45分", "60分", "90分"};
            seg.selectedIndex = reminderMinutesIndex(s.reminderPlugins.hydrationMinutes);
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef sn = yb.addBoundChild(actRow, std::move(seg));
            YGNodeStyleSetFlexGrow(sn, 1.0f);
            YGNodeStyleSetFlexBasis(sn, 0.0f);
            YGNodeStyleSetHeight(sn, 54.0f);

            LayoutItem drinkBtn{};
            drinkBtn.id = "btn_hydration_drink";
            drinkBtn.kind = LayoutItemKind::HeroActionButton;
            drinkBtn.interactive = true;
            drinkBtn.title = "+" + std::to_string(s.reminderPlugins.hydrationServingMl) + "mL";
            drinkBtn.icon = IconId::Droplet;
            drinkBtn.active = true;
            drinkBtn.radius = theme.radii.buttonPill;
            YGNodeRef bn = yb.addBoundChild(actRow, std::move(drinkBtn));
            YGNodeStyleSetWidth(bn, 106.0f);
            YGNodeStyleSetHeight(bn, 38.0f);
        }

        addSlider(hydCard, "slider_hydration_goal", "每日饮水目标", IconId::Droplet, static_cast<float>(goalMl), 500.0f,
                  4000.0f, std::to_string(goalMl) + " mL");
        addSlider(hydCard, "slider_hydration_serving", "单次打卡水量", IconId::Heart,
                  static_cast<float>(s.reminderPlugins.hydrationServingMl), 50.0f, 500.0f,
                  std::to_string(s.reminderPlugins.hydrationServingMl) + " mL");
    }

    // Right: Sedentary Reminder Card
    {
        YGNodeRef sedCard = yb.addChild(mainRow);
        YGNodeStyleSetFlexDirection(sedCard, YGFlexDirectionColumn);
        setPadding(sedCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(sedCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(sedCard, 1.0f);
            YGNodeStyleSetFlexBasis(sedCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_health_sedentary";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "久坐提醒与护眼节律";
            card.subtitle = "连续办公达到设定时长后在灵动岛弹出轻柔活动提示";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(sedCard, std::move(card));
        }

        addSwitch(sedCard, "sw_rem_sedentary", "启用久坐提醒", "定时提醒起身活动、拉伸肩颈并远眺护眼",
                  s.reminderPlugins.sedentaryEnabled);

        {
            LayoutItem seg{};
            seg.id = "seg_rem_sedentary_min";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "久坐提醒周期";
            seg.options = {"30分", "45分", "60分", "90分"};
            seg.selectedIndex = reminderMinutesIndex(s.reminderPlugins.sedentaryMinutes);
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(sedCard, std::move(seg));
            YGNodeStyleSetHeight(n, 54.0f);
        }

        addSwitch(sedCard, "sw_sys_alert_autodismiss", "提醒自动收起", "健康提醒到期后自动折叠，不遮挡工作区",
                  s.alertAutoDismissEnabled);
    }
}

void buildSystemPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                     bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    const auto& live = state.live;
    const std::string versionStr = live.version.empty() ? std::string(DOTISLE_VERSION_STR) : live.version;
    const std::string dataDirDisplay = live.dataDirectory.empty() ? "Data/（便携数据目录）" : live.dataDirectory;

    auto hotkeyValueFor = [&](std::string_view key) -> const std::string& {
        if (key == "QuickReminderHotkey") return s.hotkeys.quickReminder;
        if (key == "IslandExpandHotkey") return s.hotkeys.islandExpand;
        if (key == "IslandToggleVisibleHotkey") return s.hotkeys.islandToggleVisible;
        if (key == "IslandCycleHotkey") return s.hotkeys.islandCycle;
        return s.hotkeys.clipboard;
    };

    int configuredHotkeys = 0;
    for (const auto& spec : hotkeyCatalog()) {
        if (!hotkeyValueFor(spec.key).empty()) ++configuredHotkeys;
    }

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = "系统与更新";
        hdr.subtitle = "系统行为、全局快捷键、诊断维护与 DotIsle.Updater.exe 多源 OTA";
        hdr.badge = "v" + versionStr;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 48.0f);
    }

    // 2. Top System Health & Version Hero Card
    {
        LayoutItem hero{};
        hero.id = "card_system_hero";
        hero.kind = LayoutItemKind::SystemHeroCard;
        hero.title = "点屿 DotIsle · v" + versionStr;
        hero.subtitle = "C++23 · Direct2D 1.1 / DirectComposition · Meta Yoga v3.2.1";
        hero.badge = live.connected ? "IPC 已连接 · 原生默认入口" : "离线预览 · 原生默认入口";
        hero.valueText = "管道：LyricIsland.Native.Settings.v1  ·  数据目录：" + dataDirDisplay;
        hero.icon = IconId::BrandMark;
        hero.active = live.connected;
        hero.radius = theme.radii.bentoCard;
        YGNodeRef heroNode = yb.addBoundChild(contentCol, std::move(hero));
        YGNodeStyleSetFlexDirection(heroNode, YGFlexDirectionColumn);
        YGNodeStyleSetJustifyContent(heroNode, YGJustifyFlexEnd);
        setPadding(heroNode, 22.0f, 18.0f, 22.0f, 18.0f);
        YGNodeStyleSetHeight(heroNode, twoCol ? 156.0f : 186.0f);

        YGNodeRef actionsRow = yb.addChild(heroNode);
        YGNodeStyleSetFlexDirection(actionsRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(actionsRow, YGWrapWrap);
        YGNodeStyleSetGap(actionsRow, YGGutterAll, 10.0f);

        auto addHeroAction = [&](std::string id, std::string title, IconId icon, bool primary, float width) {
            LayoutItem btn{};
            btn.id = std::move(id);
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = std::move(title);
            btn.icon = icon;
            btn.active = primary;
            btn.radius = theme.radii.buttonPill;
            YGNodeRef bn = yb.addBoundChild(actionsRow, std::move(btn));
            YGNodeStyleSetWidth(bn, width);
            YGNodeStyleSetHeight(bn, 36.0f);
        };

        addHeroAction("btn_sys_check_update", "检查更新", IconId::Download, true, 152.0f);
        addHeroAction("btn_sys_open_data", "打开数据目录", IconId::FolderOpen, false, 138.0f);
        addHeroAction("btn_sys_reload_island", "重载灵动岛", IconId::Refresh, false, 126.0f);
    }

    // 3. 3-Column System Health Mini Status Strip
    {
        YGNodeRef strip = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(strip, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
        YGNodeStyleSetGap(strip, YGGutterAll, 14.0f);

        auto addStat = [&](std::string id, std::string title, std::string val, IconId icon) {
            LayoutItem st{};
            st.id = std::move(id);
            st.kind = LayoutItemKind::StatusMiniCard;
            st.title = std::move(title);
            st.valueText = std::move(val);
            st.icon = icon;
            st.radius = theme.radii.bentoCard;
            YGNodeRef n = yb.addBoundChild(strip, std::move(st));
            YGNodeStyleSetHeight(n, 92.0f);
            if (twoCol) {
                YGNodeStyleSetFlexGrow(n, 1.0f);
                YGNodeStyleSetFlexBasis(n, 0.0f);
            }
        };

        addStat("stat_sys_engine", "原生控制中心引擎", "Direct2D 1.1 · Yoga", IconId::Cpu);
        addStat("stat_sys_ipc", "命名管道状态", live.connected ? "实时已连接" : "离线预览模式", IconId::Terminal);
        addStat("stat_sys_hotkeys", "全局快捷键槽位", std::to_string(configuredHotkeys) + " / 5 已配置",
                IconId::Keyboard);
    }

    // 4. Middle Bento Grid: Left (Startup & System Behavior) + Right (Updates & About)
    YGNodeRef midRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(midRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(midRow, YGGutterAll, 16.0f);

    // --- Left Column: Startup, System Behavior & Diagnostics ---
    {
        LayoutItem card{};
        card.id = "card_system_behavior";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "开机启动与系统行为";
        card.subtitle = state.systemStatusBanner.empty() ? "对齐 settings.json 与 island-core 实时行为控制"
                                                         : state.systemStatusBanner;
        card.radius = theme.radii.bentoCard;
        YGNodeRef col = yb.addBoundChild(midRow, std::move(card));
        YGNodeStyleSetFlexDirection(col, YGFlexDirectionColumn);
        setPadding(col, 20.0f, 66.0f, 20.0f, 20.0f);
        YGNodeStyleSetGap(col, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(col, 1.05f);
            YGNodeStyleSetFlexBasis(col, 0.0f);
        }

        auto addSwitch = [&](std::string id, std::string title, std::string sub, bool on) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = on;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(col, std::move(sw));
            YGNodeStyleSetHeight(n, 48.0f);
        };

        addSwitch("sw_sys_autostart", "开机自动启动", "登录 Windows 后自动驻留系统托盘", s.autoStart);
        addSwitch("sw_sys_signature", "启动落墨动画", "打开控制中心时播放点屿品牌入场动画", s.startupSignatureEnabled);
        addSwitch("sw_sys_greeting", "开机问候卡片", "启动时展示昨日用机时长与今日天气摘要", s.startupGreetingEnabled);
        addSwitch("sw_sys_reduce_motion", "减少动态效果", "保留状态反馈，减弱弹性与位移动画", s.reduceMotion);
        addSwitch("sw_sys_alert_autodismiss", "提醒自动收起", "通知与系统提示到期后自动折叠",
                  s.alertAutoDismissEnabled);
        addSwitch("sw_high_contrast", "高对比度色彩增强", "强化动态取色文字与描边对比度以提升可读性",
                  s.dynamicColorHighContrast);

        {
            LayoutItem seg{};
            seg.id = "seg_settings_theme";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "界面主题模式";
            seg.options = {"浅色", "深色", "跟随系统"};
            seg.selectedIndex = settingsThemeIndex(s.settingsTheme);
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(col, std::move(seg));
            YGNodeStyleSetHeight(n, 58.0f);
            YGNodeStyleSetMargin(n, YGEdgeTop, 4.0f);
        }

        {
            LayoutItem seg{};
            seg.id = "seg_sys_language";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = tr(locale, "cc.system.language", "界面语言");
            seg.options = {tr(locale, "cc.system.language_auto", "跟随系统"), "简体中文", "English"};
            seg.selectedIndex = i18n::languageSettingIndex(s.language);
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(col, std::move(seg));
            YGNodeStyleSetHeight(n, 60.0f);
            YGNodeStyleSetMargin(n, YGEdgeTop, 4.0f);
        }

        {
            LayoutItem seg{};
            seg.id = "seg_sys_start_page";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = tr(locale, "cc.system.start_page", "控制中心默认打开页面");
            seg.options = {
                tr(locale, "cc.nav.overview_short", "概览"),     tr(locale, "cc.nav.island_short", "灵动岛"),
                tr(locale, "cc.nav.widgets_short", "组件"),      tr(locale, "cc.nav.appearance_short", "外观"),
                tr(locale, "cc.nav.integrations_short", "集成"), tr(locale, "cc.nav.system_short", "系统"),
            };
            seg.selectedIndex = startPageIndex(s.controlCenterStartPage);
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(col, std::move(seg));
            YGNodeStyleSetHeight(n, 60.0f);
            YGNodeStyleSetMargin(n, YGEdgeTop, 4.0f);
        }

        // Diagnostics & Maintenance Action Capsules
        YGNodeRef diagRow = yb.addChild(col);
        YGNodeStyleSetFlexDirection(diagRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(diagRow, YGWrapWrap);
        YGNodeStyleSetGap(diagRow, YGGutterAll, 8.0f);
        YGNodeStyleSetMargin(diagRow, YGEdgeTop, 6.0f);

        auto addDiagChip = [&](std::string id, std::string title, bool active) {
            LayoutItem chip{};
            chip.id = std::move(id);
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.title = std::move(title);
            chip.active = active;
            chip.radius = 17.0f;
            YGNodeRef cn = yb.addBoundChild(diagRow, std::move(chip));
            YGNodeStyleSetHeight(cn, 34.0f);
            YGNodeStyleSetPadding(cn, YGEdgeHorizontal, 14.0f);
            YGNodeStyleSetMinWidth(cn, 118.0f);
        };

        addDiagChip("btn_sys_collect_logs", "导出诊断快照", true);
        addDiagChip("btn_sys_reset_appearance", "重置外观尺寸", false);
        addDiagChip("btn_sys_reset_colors", "恢复默认配色", false);
    }

    // --- Right Column: Software Updates + About & Licenses ---
    {
        YGNodeRef rightCol = yb.addChild(midRow);
        YGNodeStyleSetFlexDirection(rightCol, YGFlexDirectionColumn);
        YGNodeStyleSetGap(rightCol, YGGutterRow, 16.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(rightCol, 0.95f);
            YGNodeStyleSetFlexBasis(rightCol, 0.0f);
        }

        // Card A: Software Updates (DotIsle.Updater.exe)
        {
            const bool channelLocked = isUpdateChannelLocked(live.softwareUpdate.phase);
            LayoutItem card{};
            card.id = "card_system_updates";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "版本更新与 OTA";
            card.subtitle = channelLocked ? "更新任务进行中，完成后可切换渠道与更新源"
                                          : "对接 DotIsle.Updater.exe · 支持 SHA-256 校验与回滚";
            card.radius = theme.radii.bentoCard;
            YGNodeRef col = yb.addBoundChild(rightCol, std::move(card));
            YGNodeStyleSetFlexDirection(col, YGFlexDirectionColumn);
            setPadding(col, 20.0f, 66.0f, 20.0f, 18.0f);
            YGNodeStyleSetGap(col, YGGutterRow, 12.0f);

            {
                LayoutItem seg{};
                seg.id = "seg_sys_update_channel";
                seg.kind = LayoutItemKind::SegmentedControl;
                seg.interactive = !channelLocked;
                seg.title = "更新通道";
                seg.options = {"正式版 Stable", "测试版 Beta"};
                seg.selectedIndex = (s.updateChannel == "beta") ? 1 : 0;
                seg.radius = theme.radii.segmentedOuter;
                YGNodeRef n = yb.addBoundChild(col, std::move(seg));
                YGNodeStyleSetHeight(n, 58.0f);
            }

            {
                LayoutItem seg{};
                seg.id = "seg_sys_update_source";
                seg.kind = LayoutItemKind::SegmentedControl;
                seg.interactive = !channelLocked;
                seg.title = "下载更新源";
                seg.options = {"GitCode 镜像", "GitHub 官方"};
                seg.selectedIndex = (s.updateSource == "github") ? 1 : 0;
                seg.radius = theme.radii.segmentedOuter;
                YGNodeRef n = yb.addBoundChild(col, std::move(seg));
                YGNodeStyleSetHeight(n, 58.0f);
            }

            {
                LayoutItem sw{};
                sw.id = "sw_sys_auto_update";
                sw.kind = LayoutItemKind::SwitchRow;
                sw.interactive = true;
                sw.title = "后台自动检查更新";
                sw.subtitle = "仅检查新版本，下载与安装由你确认";
                sw.active = s.autoCheckUpdatesEnabled;
                sw.radius = 12.0f;
                YGNodeRef n = yb.addBoundChild(col, std::move(sw));
                YGNodeStyleSetHeight(n, 48.0f);
            }

            // OTA Status & Progress Card + Action Button
            {
                const auto action = updatePrimaryAction(live.softwareUpdate.phase);
                LayoutItem statusCard{};
                statusCard.id = "card_sys_update_status";
                statusCard.kind = LayoutItemKind::UpdateStatusCard;
                statusCard.title = updateStatusTitle(live.softwareUpdate.phase, live.softwareUpdate.version);
                statusCard.subtitle = updateStatusDetail(live.softwareUpdate);
                statusCard.badge = (s.updateChannel == "beta") ? "Beta" : "Stable";
                statusCard.value = updateProgressFraction(live.softwareUpdate);
                statusCard.active = (live.softwareUpdate.phase == "ready" || live.softwareUpdate.phase == "available" ||
                                     live.softwareUpdate.phase == "completed");
                statusCard.danger = (live.softwareUpdate.phase == "failed");
                statusCard.icon = IconId::Download;
                statusCard.radius = theme.radii.innerTile;
                YGNodeRef sn = yb.addBoundChild(col, std::move(statusCard));
                YGNodeStyleSetFlexDirection(sn, YGFlexDirectionColumn);
                YGNodeStyleSetJustifyContent(sn, YGJustifyFlexEnd);
                setPadding(sn, 14.0f, 14.0f, 14.0f, 12.0f);
                YGNodeStyleSetHeight(sn, 124.0f);

                YGNodeRef btnRow = yb.addChild(sn);
                YGNodeStyleSetFlexDirection(btnRow, YGFlexDirectionRow);
                YGNodeStyleSetGap(btnRow, YGGutterColumn, 8.0f);

                LayoutItem actBtn{};
                actBtn.id = "btn_sys_update_action";
                actBtn.kind = LayoutItemKind::HeroActionButton;
                actBtn.interactive = action.enabled;
                actBtn.title = action.label;
                actBtn.widgetId = action.command;
                actBtn.icon = IconId::Download;
                actBtn.active = true;
                actBtn.radius = theme.radii.buttonPill;
                YGNodeRef bn = yb.addBoundChild(btnRow, std::move(actBtn));
                YGNodeStyleSetWidth(bn, 152.0f);
                YGNodeStyleSetHeight(bn, 34.0f);

                if (live.softwareUpdate.phase == "ready") {
                    LayoutItem cancelBtn{};
                    cancelBtn.id = "btn_sys_update_cancel";
                    cancelBtn.kind = LayoutItemKind::HeroActionButton;
                    cancelBtn.interactive = true;
                    cancelBtn.title = "取消";
                    cancelBtn.icon = IconId::RotateCcw;
                    cancelBtn.active = false;
                    cancelBtn.radius = theme.radii.buttonPill;
                    YGNodeRef cn = yb.addBoundChild(btnRow, std::move(cancelBtn));
                    YGNodeStyleSetWidth(cn, 88.0f);
                    YGNodeStyleSetHeight(cn, 34.0f);
                }
            }
        }

        // Card B: About & Open-Source Licenses
        {
            LayoutItem about{};
            about.id = "card_system_about";
            about.kind = LayoutItemKind::AboutCard;
            about.title = "关于点屿 DotIsle";
            about.subtitle = "默认 DotIsle.Center.Native.exe · --legacy-center 回退";
            about.valueText = "MIT License · Meta Yoga v3.2.1 · Direct2D 1.1 · Noto Sans SC";
            about.badge = "v" + versionStr;
            about.icon = IconId::Info;
            about.radius = theme.radii.bentoCard;
            YGNodeRef n = yb.addBoundChild(rightCol, std::move(about));
            YGNodeStyleSetHeight(n, 118.0f);
        }
    }

    // 4.5 Full-Width Bento Card: Config Backup, Import/Export & Factory Reset (Step 4)
    {
        LayoutItem card{};
        card.id = "card_system_backup";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "配置备份与恢复";
        card.subtitle = state.backupStatusMessage.empty()
                            ? "版本化 JSON 快照 + SHA-256 校验 · 导入与恢复默认前自动生成回滚保护备份"
                            : state.backupStatusMessage;
        card.radius = theme.radii.bentoCard;
        YGNodeRef col = yb.addBoundChild(contentCol, std::move(card));
        YGNodeStyleSetFlexDirection(col, YGFlexDirectionColumn);
        setPadding(col, 20.0f, 66.0f, 20.0f, 20.0f);
        YGNodeStyleSetGap(col, YGGutterRow, 12.0f);

        // Summary row: auto-backup count + latest backup timestamp
        {
            YGNodeRef summaryRow = yb.addChild(col);
            YGNodeStyleSetFlexDirection(summaryRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
            YGNodeStyleSetGap(summaryRow, YGGutterAll, 12.0f);

            auto addBackupStat = [&](std::string id, std::string title, std::string val, IconId icon) {
                LayoutItem st{};
                st.id = std::move(id);
                st.kind = LayoutItemKind::StatusMiniCard;
                st.title = std::move(title);
                st.valueText = std::move(val);
                st.icon = icon;
                st.radius = theme.radii.innerTile;
                YGNodeRef n = yb.addBoundChild(summaryRow, std::move(st));
                YGNodeStyleSetHeight(n, 92.0f);
                if (twoCol) {
                    YGNodeStyleSetFlexGrow(n, 1.0f);
                    YGNodeStyleSetFlexBasis(n, 0.0f);
                }
            };

            addBackupStat("stat_backup_count", "自动保护备份", std::to_string(state.autoBackupCount) + " 份可用快照",
                          IconId::Shield);
            addBackupStat("stat_backup_latest", "最近备份时间",
                          state.latestBackupTime.empty() ? "尚未生成备份" : state.latestBackupTime, IconId::Clock);
        }

        // Action buttons row
        {
            YGNodeRef btnRow = yb.addChild(col);
            YGNodeStyleSetFlexDirection(btnRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(btnRow, YGWrapWrap);
            YGNodeStyleSetGap(btnRow, YGGutterAll, 10.0f);

            auto addBackupAction = [&](std::string id, std::string title, IconId icon, bool primary, bool danger,
                                       bool interactive, float width) {
                LayoutItem btn{};
                btn.id = std::move(id);
                btn.kind = LayoutItemKind::HeroActionButton;
                btn.interactive = interactive;
                btn.title = std::move(title);
                btn.icon = icon;
                btn.active = primary;
                btn.danger = danger;
                btn.radius = theme.radii.buttonPill;
                YGNodeRef bn = yb.addBoundChild(btnRow, std::move(btn));
                YGNodeStyleSetWidth(bn, width);
                YGNodeStyleSetHeight(bn, 36.0f);
            };

            addBackupAction("btn_sys_backup_export", "导出配置备份", IconId::Download, true, false, true, 144.0f);
            addBackupAction("btn_sys_backup_import", "导入配置", IconId::FolderOpen, false, false, true, 122.0f);
            addBackupAction("btn_sys_backup_restore_latest", "恢复最近备份", IconId::RotateCcw, false, false,
                            state.autoBackupCount > 0, 140.0f);
            addBackupAction("btn_sys_factory_reset",
                            state.confirmFactoryResetPending ? "确认恢复默认？" : "一键恢复默认", IconId::Trash,
                            state.confirmFactoryResetPending, true, true,
                            state.confirmFactoryResetPending ? 160.0f : 144.0f);

            if (state.confirmFactoryResetPending) {
                LayoutItem cancelChip{};
                cancelChip.id = "btn_sys_factory_reset_cancel";
                cancelChip.kind = LayoutItemKind::FilterChip;
                cancelChip.interactive = true;
                cancelChip.title = "取消重置";
                cancelChip.active = false;
                cancelChip.radius = 16.0f;
                YGNodeRef cn = yb.addBoundChild(btnRow, std::move(cancelChip));
                YGNodeStyleSetHeight(cn, 36.0f);
                YGNodeStyleSetPadding(cn, YGEdgeHorizontal, 14.0f);
                YGNodeStyleSetMinWidth(cn, 96.0f);
            }
        }
    }

    // 5. Bottom Full-Width Bento Card: Global Hotkeys
    {
        LayoutItem card{};
        card.id = "card_system_hotkeys";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "全局快捷键";
        if (!state.hotkeyConflictMessage.empty()) {
            card.subtitle = "冲突提示：" + state.hotkeyConflictMessage;
        } else if (!state.recordingHotkeyKey.empty()) {
            card.subtitle = "录入模式：请直接按下目标组合键（如 Ctrl+Alt+E），按 Esc 取消";
        } else {
            card.subtitle = "点击任一行录入或切换组合键 · 支持跨槽位冲突校验、清除与一键重置";
        }
        card.radius = theme.radii.bentoCard;
        YGNodeRef col = yb.addBoundChild(contentCol, std::move(card));
        YGNodeStyleSetFlexDirection(col, YGFlexDirectionColumn);
        setPadding(col, 20.0f, 66.0f, 20.0f, 20.0f);
        YGNodeStyleSetGap(col, YGGutterRow, 10.0f);

        // Top toolbar inside Hotkeys card
        {
            YGNodeRef bar = yb.addChild(col);
            YGNodeStyleSetFlexDirection(bar, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(bar, YGWrapWrap);
            YGNodeStyleSetGap(bar, YGGutterAll, 8.0f);
            YGNodeStyleSetMargin(bar, YGEdgeBottom, 2.0f);

            LayoutItem resetChip{};
            resetChip.id = "btn_sys_hotkeys_reset";
            resetChip.kind = LayoutItemKind::FilterChip;
            resetChip.interactive = true;
            resetChip.title = "重置默认快捷键";
            resetChip.active = false;
            resetChip.radius = 16.0f;
            YGNodeRef rn = yb.addBoundChild(bar, std::move(resetChip));
            YGNodeStyleSetHeight(rn, 32.0f);
            YGNodeStyleSetPadding(rn, YGEdgeHorizontal, 14.0f);
            YGNodeStyleSetMinWidth(rn, 132.0f);

            if (!state.recordingHotkeyKey.empty()) {
                LayoutItem cancelRec{};
                cancelRec.id = "btn_sys_hotkeys_cancel_rec";
                cancelRec.kind = LayoutItemKind::FilterChip;
                cancelRec.interactive = true;
                cancelRec.title = "取消录入";
                cancelRec.active = true;
                cancelRec.radius = 16.0f;
                YGNodeRef cn = yb.addBoundChild(bar, std::move(cancelRec));
                YGNodeStyleSetHeight(cn, 32.0f);
                YGNodeStyleSetPadding(cn, YGEdgeHorizontal, 14.0f);
                YGNodeStyleSetMinWidth(cn, 94.0f);
            }
        }

        // 5 real hotkey slot rows
        for (const auto& spec : hotkeyCatalog()) {
            const std::string& combo = hotkeyValueFor(spec.key);
            const bool isRecording = (state.recordingHotkeyKey == spec.key);

            bool activeFlag = false;
            bool activeKnown = false;
            std::string errText;
            if (spec.key == "QuickReminderHotkey") {
                activeFlag = live.quickHotkeyActive;
                activeKnown = live.quickHotkeyActiveKnown;
            } else if (spec.key == "IslandExpandHotkey") {
                activeFlag = live.islandExpandHotkeyActive;
                activeKnown = live.islandExpandHotkeyActiveKnown;
            } else if (spec.key == "IslandToggleVisibleHotkey") {
                activeFlag = live.islandToggleVisibleHotkeyActive;
                activeKnown = live.islandToggleVisibleHotkeyActiveKnown;
            } else if (spec.key == "IslandCycleHotkey") {
                activeFlag = live.islandCycleHotkeyActive;
                activeKnown = live.islandCycleHotkeyActiveKnown;
            } else if (spec.key == "ClipboardHotkey") {
                errText = live.clipboardHotkeyError;
                activeFlag =
                    live.clipboardHotkeyActiveKnown ? live.clipboardHotkeyActive : (errText.empty() && !combo.empty());
                activeKnown = live.clipboardHotkeyActiveKnown || !errText.empty() || live.connected;
            }

            LayoutItem row{};
            row.id = "hk_row_" + std::string(spec.key);
            row.kind = LayoutItemKind::HotkeyRow;
            row.interactive = true;
            row.widgetId = std::string(spec.key);
            row.title = std::string(spec.title);
            row.subtitle = isRecording ? "正在等待按键组合…（再次点击可切换推荐预设）" : std::string(spec.subtitle);
            row.valueText = isRecording ? "按下组合键…" : (combo.empty() ? "尚未设置" : combo);
            row.badge = isRecording ? "录入中" : formatHotkeyStatusBadge(combo, activeFlag, activeKnown, errText);
            row.icon = IconId::Keyboard;
            row.active = isRecording || (!combo.empty() && (!activeKnown || activeFlag) && errText.empty());
            row.danger = !errText.empty() || (!combo.empty() && activeKnown && !activeFlag);
            row.radius = theme.radii.innerTile;

            YGNodeRef rowNode = yb.addBoundChild(col, std::move(row));
            YGNodeStyleSetHeight(rowNode, 62.0f);
            YGNodeStyleSetFlexDirection(rowNode, YGFlexDirectionRow);
            YGNodeStyleSetJustifyContent(rowNode, YGJustifyFlexEnd);
            YGNodeStyleSetAlignItems(rowNode, YGAlignCenter);
            setPadding(rowNode, 12.0f, 0.0f, 12.0f, 0.0f);
            YGNodeStyleSetGap(rowNode, YGGutterColumn, 6.0f);

            // Inline clear button when combo is non-empty and not actively recording
            if (!combo.empty() && !isRecording) {
                LayoutItem clr{};
                clr.id = "hk_clr_" + std::string(spec.key);
                clr.kind = LayoutItemKind::WidgetIconButton;
                clr.interactive = true;
                clr.widgetId = std::string(spec.key);
                clr.icon = IconId::Trash;
                clr.danger = true;
                clr.radius = 9.0f;
                YGNodeRef cn = yb.addBoundChild(rowNode, std::move(clr));
                YGNodeStyleSetWidth(cn, 32.0f);
                YGNodeStyleSetHeight(cn, 32.0f);
            }
        }
    }
}

bool isErrorStatusBannerText(std::string_view msg) noexcept {
    return msg.find("失败") != std::string_view::npos || msg.find("错误") != std::string_view::npos ||
           msg.find("冲突") != std::string_view::npos || msg.find("无法") != std::string_view::npos ||
           msg.find("异常") != std::string_view::npos || msg.find("未找到") != std::string_view::npos ||
           msg.find("熔断") != std::string_view::npos || msg.find("拒绝") != std::string_view::npos;
}

void buildGlobalStatusBanner(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol) {
    const bool renderTripped = state.live.connected && state.live.renderHealth.tripped;
    const bool offline = !state.live.connected;
    const bool hasStatusMsg = !state.systemStatusBanner.empty();
    if (!renderTripped && !offline && !hasStatusMsg) {
        return;
    }

    const bool isRow = twoCol || state.viewportWidth >= 720.0f;
    YGNodeRef bannerNode = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(bannerNode, isRow ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetAlignItems(bannerNode, isRow ? YGAlignCenter : YGAlignStretch);
    YGNodeStyleSetJustifyContent(bannerNode, YGJustifySpaceBetween);
    setPadding(bannerNode, 18.0f, 12.0f, 16.0f, 12.0f);
    YGNodeStyleSetGap(bannerNode, YGGutterAll, 10.0f);
    YGNodeStyleSetMinHeight(bannerNode, 58.0f);

    LayoutItem banner{};
    banner.id = "global_status_banner";
    banner.kind = LayoutItemKind::GlobalStatusBanner;
    banner.radius = theme.radii.innerTile;

    std::string actionId;
    std::string actionTitle;
    IconId actionIcon = IconId::Refresh;
    bool actionPrimary = true;
    bool actionDanger = false;
    float actionWidth = 124.0f;

    if (renderTripped) {
        banner.danger = true;
        banner.active = false;
        banner.icon = IconId::Bell;
        banner.title =
            "灵动岛渲染异常已熔断" + (state.live.renderHealth.failures > 0
                                          ? ("（连续失败 " + std::to_string(state.live.renderHealth.failures) + " 次）")
                                          : std::string{});
        banner.subtitle =
            !state.live.renderHealth.lastError.empty()
                ? state.live.renderHealth.lastError
                : (!state.systemStatusBanner.empty() ? state.systemStatusBanner
                                                     : "GPU / DirectComposition 渲染暂停，点击「重试渲染」触发恢复");
        banner.badge = "渲染熔断";
        actionId = "btn_global_render_retry";
        actionTitle = "重试渲染";
        actionIcon = IconId::Refresh;
        actionPrimary = true;
        actionDanger = true;
        actionWidth = 116.0f;
    } else if (offline) {
        banner.danger = hasStatusMsg && isErrorStatusBannerText(state.systemStatusBanner);
        banner.active = false;
        banner.icon = IconId::Island;
        banner.title = "灵动岛未运行 · 离线模式";
        banner.subtitle =
            hasStatusMsg ? state.systemStatusBanner : "当前未连接 LyricIsland.exe，配置修改将原子保存至 settings.json";
        banner.badge = "离线";
        actionId = "btn_global_launch_island";
        actionTitle = "启动灵动岛";
        actionIcon = IconId::Island;
        actionPrimary = true;
        actionDanger = false;
        actionWidth = 124.0f;
    } else {
        banner.danger = isErrorStatusBannerText(state.systemStatusBanner);
        banner.active = !banner.danger;
        banner.icon = banner.danger ? IconId::Bell : IconId::Check;
        banner.title = banner.danger ? "操作提示" : "状态提示";
        banner.subtitle = state.systemStatusBanner;
        banner.badge = banner.danger ? "异常" : "已同步";
        actionId = "btn_global_dismiss_banner";
        actionTitle = "知道了";
        actionIcon = IconId::Check;
        actionPrimary = false;
        actionDanger = false;
        actionWidth = 96.0f;
    }

    yb.bindExisting(bannerNode, std::move(banner));

    // Reserve left/top area for banner text so Yoga never overlaps text with action button.
    YGNodeRef textArea = yb.addChild(bannerNode);
    if (isRow) {
        YGNodeStyleSetFlexGrow(textArea, 1.0f);
        YGNodeStyleSetFlexBasis(textArea, 0.0f);
    }
    YGNodeStyleSetMinHeight(textArea, 34.0f);

    if (!actionId.empty()) {
        LayoutItem btn{};
        btn.id = std::move(actionId);
        btn.kind = LayoutItemKind::HeroActionButton;
        btn.interactive = true;
        btn.title = std::move(actionTitle);
        btn.icon = actionIcon;
        btn.active = actionPrimary;
        btn.danger = actionDanger;
        btn.radius = theme.radii.buttonPill;
        YGNodeRef bn = yb.addBoundChild(bannerNode, std::move(btn));
        YGNodeStyleSetWidth(bn, actionWidth);
        YGNodeStyleSetHeight(bn, 34.0f);
        YGNodeStyleSetFlexShrink(bn, 0.0f);
    }
}

void localizeStringForEnglish(std::string& s) {
    if (s.empty()) return;
    // Fast path: pure ASCII needs no translation
    bool hasNonAscii = false;
    for (unsigned char c : s) {
        if (c >= 0x80) {
            hasNonAscii = true;
            break;
        }
    }
    if (!hasNonAscii) return;

    // 1. Exact catalog reverse-lookup via Assets/Locales/zh-CN.json -> en-US.json
    std::string exact = i18n::trText("en-US", s);
    if (exact != s) {
        s = std::move(exact);
        return;
    }

    // 2. Segment-wise translation for compound strings joined by " · "
    constexpr std::string_view sep = " · ";
    if (s.find(sep) != std::string::npos) {
        std::string rebuilt;
        std::size_t pos = 0;
        bool changed = false;
        while (pos <= s.size()) {
            const std::size_t next = s.find(sep, pos);
            std::string part = (next == std::string::npos) ? s.substr(pos) : s.substr(pos, next - pos);
            std::string translated = i18n::trText("en-US", part);
            if (translated != part) {
                changed = true;
                part = std::move(translated);
            }
            if (!rebuilt.empty()) rebuilt += sep;
            rebuilt += part;
            if (next == std::string::npos) break;
            pos = next + sep.size();
        }
        if (changed) {
            s = std::move(rebuilt);
        }
    }

    // 3. Common dynamic pattern replacements (units, counts, prefixes) for English locale
    static const std::pair<std::string_view, std::string_view> kReplacements[] = {
        {"实时预览灵动岛形态，一站调节交互、光学材质、多屏与插件",
         "Live island preview with interaction, optical material, multi-monitor & plugin controls"},
        {"番茄钟专注节律、剪贴板历史、拖放文件中转架与日历待办同步",
         "Pomodoro focus rhythm, clipboard history, drag-drop file shelf & calendar sync"},
        {"实时媒体控制、专辑封面氛围光效与桌面歌词字体排版",
         "Live media transport, album ambient glow & desktop lyrics typography"},
        {"通知转发与过滤规则、蓝牙与外设提醒、IM 消息聚合及统一未读收件箱",
         "Notification rules, Bluetooth/device alerts, IM aggregator & unified unread inbox"},
        {"覆盖全部 28 个 AI 提供商与本地编码 Agent 会话追踪 · 凭据经 DPAPI 加密保护",
         "Covers all 28 AI providers & local coding agent sessions · DPAPI-encrypted credentials"},
        {"只读 IMAP 邮箱监听、验证码自动提取与一键复制上岛",
         "Read-only IMAP watcher, automatic OTP extraction & one-click island copy"},
        {"喝水打卡进度环、饮水目标调节与久坐活动拉伸提醒",
         "Hydration check-in ring, daily intake goal & sedentary stretch reminders"},
        {"当前桌面共 ", "Desktop has "},
        {" 个组件（", " widgets ("},
        {" 个显示中）· 点击卡片选中编辑参数", " visible) · Click a card to edit"},
        {"正在编辑：", "Editing: "},
        {"管道：", "Pipe: "},
        {"数据目录：", "Data dir: "},
        {"Data/（便携数据目录）", "Data/ (Portable)"},
        {"主显示器（默认）", "Primary Display (Default)"},
        {"显示器 ", "Display "},
        {"宽度 ", "Width "},
        {"圆角 ", "Radius "},
        {"不透明度 ", "Opacity "},
        {"监听路径：", "Watch path: "},
        {"联动 Token 与 AI 额度", "Synced with Token & AI Quota"},
        {"支持 ", "Supports "},
        {" 个提供商", " providers"},
        {"凭据由 Windows DPAPI 加密保护", "Credentials protected by Windows DPAPI"},
        {"今日已饮 ", "Drank today: "},
        {"冲突提示：", "Conflict: "},
        {"待审批命令：", "Pending command: "},
        {"清单异常：", "Manifest error: "},
        {"全屏隐藏：开", "Hide fullscreen: On"},
        {"全屏隐藏：关", "Hide fullscreen: Off"},
        {"模式：独立卡片", "Mode: Independent"},
        {"模式：镜像主屏", "Mode: Mirror"},
        {"已启用 ", "Enabled "},
        {"实时监听 · ", "Live · "},
        {" 条未读消息（隐私保护）", " unread (Privacy)"},
        {" 条未读", " unread"},
        {" 未读", " unread"},
        {" 条置顶", " pinned"},
        {" 置顶", " pinned"},
        {" 条", " items"},
        {" 个文件", " files"},
        {" 个插件", " plugins"},
        {" 张活跃卡片", " active cards"},
        {" 份可用快照", " snapshots"},
        {" / 5 已配置", " / 5 configured"},
        {"白名单 (", "Allowlist ("},
        {"黑名单 (", "Blocklist ("},
        {"白名单", "Allowlist"},
        {"黑名单", "Blocklist"},
        {" 应用", " apps"},
        {"保留 ", "Keep "},
        {" 天", " days"},
        {" 来源", " sources"},
        {"喝水开", "Hydration On"},
        {"喝水关", "Hydration Off"},
        {"久坐开", "Sedentary On"},
        {"久坐关", "Sedentary Off"},
        {"验证码开", "OTP On"},
        {"验证码关", "OTP Off"},
        {"共 ", "Total "},
        {"全部 (", "All ("},
        {"未读 (", "Unread ("},
        {"IM 消息 (", "IM ("},
        {"系统通知 (", "System ("},
        {"邮件提醒 (", "Mail ("},
        {"插件卡片 (", "Plugins ("},
        {"已添 ×", "Added ×"},
        {"已是最新版本", "Up to Date"},
        {"通过 DotIsle.Updater.exe 检查 GitCode / GitHub 双源签名更新",
         "Checks GitCode / GitHub signed updates via DotIsle.Updater.exe"},
        {"系统 ", "System "},
        {"邮件 ", "Mail "},
        {"插件 ", "Plugins "},
        {" 秒", " s"},
        {"（", " ("},
        {"）", ")"},
        {"烟熏水晶", "Smoked Crystal"},
        {"光场玻璃", "Light Field"},
        {"经典亚克力", "Classic Acrylic"},
        {"顶部居中", "Top Center"},
        {"侧边停靠", "Side Dock"},
        {"任务栏", "Taskbar"},
        {"专辑封面取色", "Album Art"},
        {"系统强调色", "System Accent"},
        {"自选主色", "Custom Color"},
        {"等宽", "Mono"},
        {"分", "m"},
        {"已读", "Read"},
        {"未读", "Unread"},
        {"活跃", "Active"},
        {"主屏", "Primary"},
        {"副屏", "Secondary"},
        {"小 2×2", "Small 2×2"},
        {"大 4×2", "Medium 4×2"},
        {"特大 4×4", "Large 4×4"},
        {"离线模式", "Offline"},
        {"正在播放", "Playing"},
        {"待机中", "Idle"},
        {"点屿 DotIsle", "DotIsle"},
    };
    for (const auto& [zh, en] : kReplacements) {
        std::size_t pos = 0;
        while ((pos = s.find(zh, pos)) != std::string::npos) {
            s.replace(pos, zh.size(), en);
            pos += en.size();
        }
    }
}

void localizeTreeItems(std::vector<LayoutItem>& items, std::string_view locale) {
    if (locale != "en-US") return;
    for (auto& item : items) {
        if (item.kind != LayoutItemKind::TextInput) {
            localizeStringForEnglish(item.title);
        }
        localizeStringForEnglish(item.subtitle);
        localizeStringForEnglish(item.badge);
        localizeStringForEnglish(item.valueText);
        localizeStringForEnglish(item.placeholder);
        for (auto& opt : item.options) {
            if (opt != "简体中文" && opt != "English") {
                localizeStringForEnglish(opt);
            }
        }
    }
}

} // namespace

LayoutTree computeLayout(const ControlCenterState& state, const ThemeTokens& theme) {
    const float vw = std::max(320.0f, state.viewportWidth);
    const float vh = std::max(320.0f, state.viewportHeight);
    const float textScale = std::clamp(state.textScaleFactor, 1.0f, 2.0f);
    const std::string locale = i18n::resolveLocale(state.store.settings().language);
    const bool compactNav = (vw < 640.0f);
    constexpr float kNavWidth = 224.0f;
    const float padX = compactNav ? 12.0f : 22.0f;
    const float contentInnerWidth =
        compactNav ? std::max(280.0f, vw - padX * 2.0f) : std::max(320.0f, vw - kNavWidth - padX * 2.0f);
    const bool twoCol = !compactNav && (contentInnerWidth >= 660.0f);

    YogaBuilder yb;
    YGNodeRef root = yb.createRoot(vw, vh, compactNav);

    // Navigation Rail (left sidebar on >= 640px, compact top navigation bar on < 640px)
    YGNodeRef navRail = yb.addChild(root);
    if (compactNav) {
        buildCompactTopNav(yb, navRail, state, theme, locale);
    } else {
        buildNavRail(yb, navRail, state, theme, locale);
    }

    // Main Content Viewport
    YGNodeRef contentViewport = yb.addChild(root);
    YGNodeStyleSetFlexGrow(contentViewport, 1.0f);
    YGNodeStyleSetFlexDirection(contentViewport, YGFlexDirectionColumn);
    if (compactNav) {
        YGNodeStyleSetFlexBasis(contentViewport, 0.0f);
        YGNodeStyleSetWidthPercent(contentViewport, 100.0f);
    } else {
        YGNodeStyleSetHeight(contentViewport, vh);
    }

    // Inner scrollable content column (compact 16:10 spacing)
    YGNodeRef contentCol = yb.addChild(contentViewport);
    YGNodeStyleSetFlexDirection(contentCol, YGFlexDirectionColumn);
    YGNodeStyleSetWidthPercent(contentCol, 100.0f);
    const float padTop = 16.0f;
    const float padBot = 18.0f;
    const float colGap = 14.0f;
    setPadding(contentCol, padX, padTop, padX, padBot);
    YGNodeStyleSetGap(contentCol, YGGutterRow, colGap);

    buildGlobalStatusBanner(yb, contentCol, state, theme, twoCol);
    buildSearchResultsCard(yb, contentCol, state, theme, locale);

    switch (state.activePage) {
    case PageId::Island:
        buildIslandPage(yb, contentCol, state, theme, twoCol, locale);
        break;
    case PageId::FocusClipboard:
        buildFocusClipboardPage(yb, contentCol, state, theme, twoCol, locale);
        break;
    case PageId::Widgets:
        buildWidgetsPage(yb, contentCol, state, theme, twoCol);
        break;
    case PageId::MusicLyrics:
        buildMusicLyricsPage(yb, contentCol, state, theme, twoCol, locale);
        break;
    case PageId::NotificationsDevices:
        buildNotificationsDevicesPage(yb, contentCol, state, theme, twoCol, locale);
        break;
    case PageId::AiQuota:
        buildAiQuotaPage(yb, contentCol, state, theme, twoCol, locale);
        break;
    case PageId::MailVerify:
        buildMailVerifyPage(yb, contentCol, state, theme, twoCol, locale);
        break;
    case PageId::HealthReminders:
        buildHealthRemindersPage(yb, contentCol, state, theme, twoCol, locale);
        break;
    case PageId::System:
        buildSystemPage(yb, contentCol, state, theme, twoCol, locale);
        break;
    }

    if (textScale > 1.001f) {
        applyTextScaleToNode(navRail, textScale);
        applyTextScaleToNode(contentCol, textScale);
    }

    yb.calculate(vw, vh);

    LayoutTree tree{};
    tree.viewportWidth = vw;
    tree.viewportHeight = vh;
    tree.navRailRect = YogaBuilder::absoluteRect(navRail);
    tree.contentViewportRect = YogaBuilder::absoluteRect(contentViewport);
    tree.contentTotalHeight = YGNodeLayoutGetHeight(contentCol);
    tree.twoColumnBento = twoCol;

    const float visibleH = (tree.contentViewportRect.h > 1.0f) ? tree.contentViewportRect.h : vh;
    const float maxScroll = std::max(0.0f, tree.contentTotalHeight - visibleH);
    const float clampedScroll = std::clamp(state.scrollOffsetY, 0.0f, maxScroll);
    tree.items = yb.extractItems(clampedScroll);
    localizeTreeItems(tree.items, locale);

    // M3E post-pass: tag numeric/telemetry items for tabular numerals and assign
    // Segmented List Tile group positions (First / Middle / Last) to stacked rows.
    auto isSegmentedListRow = [](LayoutItemKind kind) noexcept {
        return kind == LayoutItemKind::SwitchRow || kind == LayoutItemKind::HotkeyRow ||
               kind == LayoutItemKind::QuotaSourceRow || kind == LayoutItemKind::InboxMessageRow;
    };
    for (auto& item : tree.items) {
        if (item.kind == LayoutItemKind::ThickSlider || item.kind == LayoutItemKind::StatusMiniCard ||
            item.kind == LayoutItemKind::QuotaSourceRow || item.kind == LayoutItemKind::CircularProgressRing ||
            item.kind == LayoutItemKind::UpdateStatusCard) {
            item.tabularNumerals = true;
        }
    }
    for (std::size_t i = 0; i < tree.items.size();) {
        if (!isSegmentedListRow(tree.items[i].kind)) {
            ++i;
            continue;
        }
        std::size_t j = i + 1;
        while (j < tree.items.size() && tree.items[j].kind == tree.items[i].kind) {
            const Rect& prev = tree.items[j - 1].rect;
            const Rect& curr = tree.items[j].rect;
            const float gap = curr.y - prev.bottom();
            if (std::abs(curr.x - prev.x) <= 2.0f && std::abs(curr.w - prev.w) <= 2.0f && gap >= -0.5f &&
                gap <= 18.0f) {
                ++j;
            } else {
                break;
            }
        }
        const std::size_t runLen = j - i;
        if (runLen >= 2) {
            for (std::size_t k = i; k < j; ++k) {
                if (k == i) {
                    tree.items[k].segmentPosition = SegmentPosition::First;
                } else if (k + 1 == j) {
                    tree.items[k].segmentPosition = SegmentPosition::Last;
                } else {
                    tree.items[k].segmentPosition = SegmentPosition::Middle;
                }
            }
        }
        i = j;
    }

    return tree;
}

} // namespace dotisle::cc
