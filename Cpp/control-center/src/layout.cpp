#include "layout_internal.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace dotisle::cc {

namespace {

using namespace layout_detail;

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
        banner.danger = hasStatusMsg && state.systemStatusBannerSeverity == StatusBannerSeverity::Error;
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
        switch (state.systemStatusBannerSeverity) {
        case StatusBannerSeverity::Error:
            banner.danger = true;
            banner.active = false;
            banner.icon = IconId::Bell;
            banner.title = "操作提示";
            banner.badge = "异常";
            break;
        case StatusBannerSeverity::Warning:
            banner.danger = false;
            banner.active = false;
            banner.icon = IconId::Bell;
            banner.title = "操作提示";
            banner.badge = "提示";
            break;
        case StatusBannerSeverity::Info:
        default:
            banner.danger = false;
            banner.active = true;
            banner.icon = IconId::Check;
            banner.title = "状态提示";
            banner.badge = "已同步";
            break;
        }
        banner.subtitle = state.systemStatusBanner;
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
    if (s.contains(sep)) {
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
        {"通过 DotIsle.Updater.exe 检查 GitCode / GitHub 双源签名更新包",
         "Checks GitCode / GitHub signed updates via DotIsle.Updater.exe"},
        {"通过 DotIsle.Updater.exe 检查 GitCode / GitHub 双源签名更新",
         "Checks GitCode / GitHub signed updates via DotIsle.Updater.exe"},
        {"系统 ", "System "},
        {"邮件 ", "Mail "},
        {"插件 ", "Plugins "},
        {" 秒", " s"},
        {" 分钟预设", " min preset"},
        {" 分钟", " min"},
        {" 分", " min"},
        {" 个日历源", " calendar sources"},
        {"提前 ", "Lead "},
        {"每 ", "Every "},
        {"目标 ", "Goal "},
        {"今日专注 ", "Focused today: "},
        {"（", " ("},
        {"）", ")"},
        {"时钟与日程", "Clock & Schedule"},
        {"音乐与桌搭", "Music & Desk"},
        {"系统监控", "System Monitor"},
        {"天气与工具", "Weather & Tools"},
        {"烟熏水晶", "Smoked Crystal"},
        {"光场玻璃", "Light Field"},
        {"经典亚克力", "Classic Acrylic"},
        {"顶部居中", "Top Center"},
        {"侧边停靠", "Side Dock"},
        {"任务栏", "Taskbar"},
        {"专辑封面取色", "Album Art"},
        {"系统强调色", "System Accent"},
        {"自选主色", "Custom Color"},
        {"镜像主屏", "Mirror Primary"},
        {"独立卡片", "Independent Card"},
        {"已读", "Read"},
        {"未读", "Unread"},
        {"活跃", "Active"},
        {"小 2×2", "Small 2×2"},
        {"大 4×2", "Medium 4×2"},
        {"特大 4×4", "Large 4×4"},
        {"离线模式", "Offline"},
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
    using namespace layout_detail;
    const float vw = std::max(320.0f, state.viewportWidth);
    const float vh = std::max(320.0f, state.viewportHeight);
    const float textScale = std::clamp(state.textScaleFactor, 1.0f, 2.0f);
    const std::string locale = i18n::resolveLocale(state.store.settings().language);
    const bool compactNav = (vw < 640.0f);
    constexpr float kNavWidth = 224.0f;
    const float padX = compactNav ? 12.0f : 28.0f;
    const float contentInnerWidth =
        compactNav ? std::max(280.0f, vw - padX * 2.0f) : std::max(320.0f, vw - kNavWidth - padX * 2.0f);
    (void)contentInnerWidth;
    const bool twoCol = false; // ColorOS 17 (COUI): strictly single-column grouped card stream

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

ScrollbarGeometry computeScrollbarGeometry(const LayoutTree& tree, const ControlCenterState& state,
                                           float overscrollOffset, float visualWidth) noexcept {
    ScrollbarGeometry geom{};
    const Rect& vp = tree.contentViewportRect;
    const float visibleH = (vp.h > 1.0f) ? vp.h : tree.viewportHeight;
    const float computedMaxScroll = std::max(0.0f, tree.contentTotalHeight - visibleH);
    const float maxScroll = (state.maxScrollY > 0.5f) ? state.maxScrollY : computedMaxScroll;
    if (maxScroll <= 0.5f || vp.w <= 24.0f || vp.h <= 24.0f) {
        return geom;
    }

    const float padTop = 8.0f;
    const float padBottom = 8.0f;
    const float rightMargin = 4.0f;
    const float trackH = std::max(24.0f, vp.h - padTop - padBottom);
    const float w = std::clamp(visualWidth, 3.0f, 10.0f);
    const float hitW = 14.0f;

    geom.visible = true;
    geom.trackRect = Rect{vp.right() - rightMargin - w, vp.y + padTop, w, trackH};
    geom.hitTrackRect = Rect{vp.right() - rightMargin - hitW, vp.y + padTop, hitW + rightMargin, trackH};

    const float totalH = std::max(visibleH + maxScroll, tree.contentTotalHeight);
    float thumbH = std::clamp(trackH * (visibleH / std::max(1.0f, totalH)), 36.0f, trackH);

    // Coordinate with CouiOverscroll: gently compress thumb while rubber-banding at top/bottom.
    const float absOver = std::abs(overscrollOffset);
    if (absOver > 0.5f) {
        const float compress = std::clamp(1.0f - (absOver / std::max(120.0f, visibleH)) * 0.45f, 0.55f, 1.0f);
        thumbH = std::max(24.0f, thumbH * compress);
    }

    const float scrollRatio = std::clamp(state.scrollOffsetY / maxScroll, 0.0f, 1.0f);
    float thumbY = geom.trackRect.y + (trackH - thumbH) * scrollRatio;
    if (overscrollOffset < -0.5f) {
        thumbY = geom.trackRect.y;
    } else if (overscrollOffset > 0.5f) {
        thumbY = geom.trackRect.bottom() - thumbH;
    }
    geom.thumbRect = Rect{geom.trackRect.x, thumbY, w, thumbH};
    return geom;
}

} // namespace dotisle::cc
