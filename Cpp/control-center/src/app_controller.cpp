#include "center/app_controller.h"
#include <algorithm>
#include <cstdio>

namespace dotisle::center {

namespace {

int dockModeToIndex(std::string_view mode) noexcept {
    if (mode == "Side") return 1;
    if (mode == "Taskbar") return 2;
    return 0;
}

std::string indexToDockMode(int idx) {
    if (idx == 1) return "Side";
    if (idx == 2) return "Taskbar";
    return "Top";
}

std::string dockModeLabel(std::string_view mode) {
    if (mode == "Side") return "侧边吸附";
    if (mode == "Taskbar") return "任务栏模式";
    return "顶部灵动岛";
}

int materialToIndex(std::string_view mat) noexcept {
    if (mat == "LightField") return 1;
    if (mat == "Acrylic") return 2;
    return 0;
}

std::string indexToMaterial(int idx) {
    if (idx == 1) return "LightField";
    if (idx == 2) return "Acrylic";
    return "SmokedCrystal";
}

} // namespace

NavPage parseNavPage(std::string_view name) noexcept {
    if (name == "island" || name == "IslandSettings") return NavPage::IslandSettings;
    if (name == "widgets" || name == "Widgets") return NavPage::Widgets;
    if (name == "appearance" || name == "Appearance" || name == "themes") return NavPage::Appearance;
    if (name == "integrations" || name == "Integrations" || name == "mailbox") return NavPage::Integrations;
    if (name == "system" || name == "System" || name == "updates") return NavPage::SystemUpdates;
    return NavPage::Overview;
}

std::string_view navPageToString(NavPage page) noexcept {
    switch (page) {
    case NavPage::Overview: return "overview";
    case NavPage::IslandSettings: return "island";
    case NavPage::Widgets: return "widgets";
    case NavPage::Appearance: return "appearance";
    case NavPage::Integrations: return "integrations";
    case NavPage::SystemUpdates: return "system";
    }
    return "overview";
}

AppController::AppController()
    : theme_(makeColorOS17Theme(false, false)) {}

void AppController::setDataDirectory(std::filesystem::path dataDir) {
    dataDir_ = std::move(dataDir);
    loadLocalSettings();
}

void AppController::loadLocalSettings() {
    if (dataDir_.empty()) return;
    std::string err;
    settings_ = loadSettingsFile(dataDir_ / "settings.json", &preservedSettings_, &err);
    if (!err.empty()) {
        statusBanner_ = "本地设置读取提示：" + err;
    }
    refreshTheme();
}

void AppController::setSystemDark(bool dark) {
    if (systemDark_ == dark) return;
    systemDark_ = dark;
    refreshTheme();
}

void AppController::setThemeMode(ThemeMode mode) {
    settings_.settingsTheme = mode;
    refreshTheme();
    updateSetting("SettingsTheme", json::Value(std::string(themeModeToString(mode))));
}

void AppController::toggleDarkLight() {
    const ThemeMode next = theme_.isDark ? ThemeMode::Light : ThemeMode::Dark;
    setThemeMode(next);
}

void AppController::refreshTheme() {
    const bool useDark = (settings_.settingsTheme == ThemeMode::Dark)
        || (settings_.settingsTheme == ThemeMode::System && systemDark_);
    theme_ = makeColorOS17Theme(useDark, settings_.reduceMotion);
}

void AppController::navigate(NavPage page) {
    if (currentPage_ == page) return;
    currentPage_ = page;
    tree_.scrollY = 0.f;
    tree_.targetScrollY = 0.f;
    rebuildAndLayout(lastViewportW_, lastViewportH_);
}

void AppController::applySnapshot(const IslandSnapshot& snapshot) {
    snapshot_ = snapshot;
    if (snapshot.connected && snapshot.hasSettings) {
        settings_ = snapshot.settings;
        preservedSettings_ = snapshot.rawSettings;
        refreshTheme();
    }
    if (!snapshot.connected && !snapshot.errorMessage.empty()) {
        statusBanner_ = snapshot.errorMessage;
    } else if (snapshot.connected) {
        statusBanner_.clear();
    }
    rebuildAndLayout(lastViewportW_, lastViewportH_);
}

void AppController::updateSetting(std::string_view key, const json::Value& value) {
    settings_.applySingleKey(key, value);
    if (key == "SettingsTheme" || key == "ReduceMotionEnabled") {
        refreshTheme();
    }
    if (sink_.sendCommand) {
        json::Object payload;
        payload["key"] = json::Value(key);
        payload["value"] = value;
        sink_.sendCommand("update", json::Value(std::move(payload)));
    }
    if (!dataDir_.empty() && !snapshot_.connected) {
        std::string err;
        (void)saveSettingsFile(dataDir_ / "settings.json", settings_, &preservedSettings_, &err);
    }
    rebuildAndLayout(lastViewportW_, lastViewportH_);
}

void AppController::dispatchAction(std::string_view command, const json::Value& value) {
    if (command == "resetAppearance") {
        settings_.compactWidth = 260.0;
        settings_.fontSize = 14.0;
    } else if (command == "toggleVisibility") {
        snapshot_.islandVisible = !snapshot_.islandVisible;
    } else if (command == "expand") {
        snapshot_.expanded = true;
        snapshot_.islandVisible = true;
    } else if (command == "collapse") {
        snapshot_.expanded = false;
    }
    if (sink_.sendCommand) {
        sink_.sendCommand(command, value);
    }
    rebuildAndLayout(lastViewportW_, lastViewportH_);
}

void AppController::rebuildAndLayout(float viewportWidth, float viewportHeight) {
    lastViewportW_ = std::max(640.f, viewportWidth);
    lastViewportH_ = std::max(460.f, viewportHeight);

    auto root = ui::makeContainer("shell-root", yoga::FlexDirection::Row, 0.f);
    root->layout->setAlignItems(yoga::Align::Stretch);

    buildSidebar(root);

    auto scroll = ui::makeScrollViewport("content-scroll");
    auto contentOuter = ui::makeContainer("content-outer", yoga::FlexDirection::Column, 0.f);
    contentOuter->layout->setAlignItems(yoga::Align::Center);
    contentOuter->layout->setPadding(yoga::Edge::Horizontal, theme_.spacing.contentPaddingX);
    contentOuter->layout->setPadding(yoga::Edge::Vertical, theme_.spacing.contentPaddingY);

    auto content = ui::makeContainer("content-column", yoga::FlexDirection::Column, theme_.spacing.lg);
    content->layout->setWidthPercent(100.f);
    content->layout->setMaxWidth(theme_.spacing.contentMaxWidth);

    switch (currentPage_) {
    case NavPage::Overview:
        buildOverviewPage(content);
        break;
    case NavPage::IslandSettings:
        buildIslandSettingsPage(content);
        break;
    case NavPage::Widgets:
        buildPlaceholderPage(
            content,
            "桌面组件",
            "网格小组件、布局摆放与组件库",
            "Phase 2 规划中",
            "桌面组件编辑器将在下一阶段迁入原生 C++23 控制中心，期间可继续使用原有控制中心。",
            {
                "42 款网格桌面组件浏览、预览与一键添加",
                "跨屏与叠放位置可视化管理",
                "与 dotisle_desktop.dll 原生桥接直连",
            });
        break;
    case NavPage::Appearance:
        buildPlaceholderPage(
            content,
            "外观与主题",
            "莫奈取色、材质参数与壁纸光场",
            "Phase 3 规划中",
            "完整的色彩工坊、自定义字体选择与动态壁纸叠层将在 Phase 3 迁移。",
            {
                "专辑封面莫奈取色与自定义主色拾色器",
                "展开卡片与胶囊亚克力磨砂/叠层精细调节",
                "灵动岛自定义字体选择与实时预览",
            });
        break;
    case NavPage::Integrations:
        buildPlaceholderPage(
            content,
            "扩展与邮箱",
            "通知规则、AI 额度监控与本地邮箱扩展",
            "Phase 4 规划中",
            "扩展插件管理、通知过滤规则与 AI 额度监控源将在 Phase 4 迁移。",
            {
                "消息通知白名单/黑名单与应用提醒规则",
                "AI 额度监控源配置与余额刷新",
                "喝水 / 久坐提醒插件与本地邮箱集成",
            });
        break;
    case NavPage::SystemUpdates:
        buildPlaceholderPage(
            content,
            "系统与更新",
            "开机自启、快捷键、日志诊断与 OTA 更新",
            "Phase 5 规划中",
            "系统快捷键绑定、诊断日志收集与 GitHub / GitCode 双源更新管理将在 Phase 5 迁移。",
            {
                "全局快捷键录制与冲突检测",
                "GitHub / GitCode 更新通道切换与版本说明",
                "一键收集诊断日志与开机自启设置",
            });
        break;
    }

    contentOuter->addChild(content);
    scroll->addChild(contentOuter);
    root->addChild(scroll);

    tree_.root = std::move(root);
    tree_.layout(lastViewportW_, lastViewportH_);
    tree_.syncAnimationTargets(theme_);
}

void AppController::buildSidebar(const std::shared_ptr<Widget>& root) {
    auto sidebar = ui::makeSidebar("sidebar", theme_.spacing.sidebarWidth);

    // Brand header
    auto brand = ui::makeContainer("sidebar-brand", yoga::FlexDirection::Column, 4.f);
    brand->layout->setPadding(yoga::Edge::Horizontal, 8.f);
    brand->layout->setMargin(yoga::Edge::Bottom, 12.f);
    auto brandTitle = ui::makeTextBlock("brand-title", "点屿 · DotIsle", 18.f, true);
    auto brandSub = ui::makeTextBlock("brand-sub", "Control Center · C++23", 11.5f, false);
    brand->addChild(brandTitle);
    brand->addChild(brandSub);
    sidebar->addChild(brand);

    // Primary nav group
    sidebar->addChild(ui::makeNavItem(
        "nav-overview", "◉", "概览", "",
        currentPage_ == NavPage::Overview,
        [this]() { navigate(NavPage::Overview); }));

    sidebar->addChild(ui::makeNavItem(
        "nav-island", "◈", "灵动岛", "",
        currentPage_ == NavPage::IslandSettings,
        [this]() { navigate(NavPage::IslandSettings); }));

    auto divider = ui::makeDivider("sidebar-nav-divider");
    divider->layout->setMargin(yoga::Edge::Vertical, 6.f);
    sidebar->addChild(divider);

    sidebar->addChild(ui::makeNavItem(
        "nav-widgets", "⊞", "桌面组件", "P2",
        currentPage_ == NavPage::Widgets,
        [this]() { navigate(NavPage::Widgets); }));

    sidebar->addChild(ui::makeNavItem(
        "nav-appearance", "◐", "外观与主题", "P3",
        currentPage_ == NavPage::Appearance,
        [this]() { navigate(NavPage::Appearance); }));

    sidebar->addChild(ui::makeNavItem(
        "nav-integrations", "✦", "扩展与邮箱", "P4",
        currentPage_ == NavPage::Integrations,
        [this]() { navigate(NavPage::Integrations); }));

    sidebar->addChild(ui::makeNavItem(
        "nav-system", "⚙", "系统与更新", "P5",
        currentPage_ == NavPage::SystemUpdates,
        [this]() { navigate(NavPage::SystemUpdates); }));

    // Flexible spacer pushing footer to bottom
    auto spacer = ui::makeContainer("sidebar-spacer");
    spacer->layout->setFlexGrow(1.f);
    sidebar->addChild(spacer);

    // Footer status & theme toggle
    auto footer = ui::makeContainer("sidebar-footer", yoga::FlexDirection::Column, 10.f);
    footer->layout->setPadding(yoga::Edge::Horizontal, 4.f);
    footer->addChild(ui::makeStatusChip(
        "sidebar-conn-chip",
        snapshot_.connected ? "灵动岛已连接" : "等待灵动岛连接",
        snapshot_.connected ? ChipTone::Success : ChipTone::Warning));

    auto themeBtn = ui::makeButton(
        "sidebar-theme-btn",
        theme_.isDark ? "切换浅色外观" : "切换深色外观",
        ButtonVariant::Secondary,
        [this]() { toggleDarkLight(); });
    themeBtn->layout->setWidthPercent(100.f);
    footer->addChild(themeBtn);

    sidebar->addChild(footer);
    root->addChild(sidebar);
}

void AppController::buildOverviewPage(const std::shared_ptr<Widget>& content) {
    // Page header
    auto header = ui::makeContainer("overview-header", yoga::FlexDirection::Column, 4.f);
    header->addChild(ui::makeTextBlock("overview-title", "概览", theme_.typography.pageTitle, true));
    header->addChild(ui::makeTextBlock(
        "overview-subtitle",
        "实时查看灵动岛运行状态，快速切换常用开关",
        theme_.typography.body,
        false));
    content->addChild(header);

    // Hero connection & live island card
    auto hero = ui::makeHeroCard("overview-hero", 22.f, 14.f);

    auto heroTop = ui::makeContainer("hero-top-row", yoga::FlexDirection::Row, 12.f);
    heroTop->layout->setJustifyContent(yoga::Justify::SpaceBetween);
    heroTop->layout->setAlignItems(yoga::Align::Center);

    auto heroTitleCol = ui::makeContainer("hero-title-col", yoga::FlexDirection::Column, 4.f);
    heroTitleCol->layout->setFlexGrow(1.f);
    heroTitleCol->addChild(ui::makeTextBlock(
        "hero-status-title",
        snapshot_.connected ? "点屿灵动岛运行中" : "灵动岛尚未连接",
        18.f,
        true));

    std::string detail;
    if (snapshot_.connected) {
        detail = "版本 " + (snapshot_.version.empty() ? "5.6.2" : snapshot_.version)
            + " · " + (snapshot_.renderer.empty() ? "Direct2D 1.1" : snapshot_.renderer);
        if (snapshot_.processId > 0) {
            detail += " · PID " + std::to_string(snapshot_.processId);
        }
    } else {
        detail = statusBanner_.empty()
            ? "启动 LyricIsland.exe 后将自动通过命名管道同步实时状态"
            : statusBanner_;
    }
    heroTitleCol->addChild(ui::makeTextBlock("hero-status-detail", std::move(detail), 13.f, false));
    heroTop->addChild(heroTitleCol);

    heroTop->addChild(ui::makeStatusChip(
        "hero-status-chip",
        snapshot_.connected ? "IPC 在线" : "离线模式",
        snapshot_.connected ? ChipTone::Success : ChipTone::Warning));
    hero->addChild(heroTop);

    // Live media preview strip inside hero card
    if (snapshot_.connected && !snapshot_.title.empty()) {
        std::string mediaLine = (snapshot_.isPlaying ? "正在播放：" : "已暂停：")
            + snapshot_.title
            + (snapshot_.artist.empty() ? "" : (" — " + snapshot_.artist));
        auto mediaRow = ui::makeTextBlock("hero-media-line", std::move(mediaLine), 13.5f, false);
        hero->addChild(mediaRow);
    }

    // Quick action pill buttons
    auto actions = ui::makeContainer("hero-actions", yoga::FlexDirection::Row, 10.f);
    actions->layout->setFlexWrap(yoga::FlexWrap::Wrap);
    actions->addChild(ui::makeButton(
        "btn-toggle-visible",
        snapshot_.islandVisible ? "隐藏灵动岛" : "显示灵动岛",
        ButtonVariant::Primary,
        [this]() { dispatchAction("toggleVisibility"); }));
    actions->addChild(ui::makeButton(
        "btn-toggle-expand",
        snapshot_.expanded ? "收起卡片" : "展开卡片",
        ButtonVariant::Secondary,
        [this]() { dispatchAction(snapshot_.expanded ? "collapse" : "expand"); }));
    actions->addChild(ui::makeButton(
        "btn-sync-state",
        "刷新状态",
        ButtonVariant::Ghost,
        [this]() {
            if (sink_.requestRefresh) sink_.requestRefresh();
        }));
    hero->addChild(actions);
    content->addChild(hero);

    // 3-column summary metrics row
    auto metricsRow = ui::makeContainer("overview-metrics", yoga::FlexDirection::Row, 14.f);
    metricsRow->addChild(ui::makeMetricCard(
        "metric-dock",
        "停靠形态",
        dockModeLabel(settings_.dockMode),
        "在「灵动岛」页切换"));
    metricsRow->addChild(ui::makeMetricCard(
        "metric-visibility",
        "当前可见性",
        snapshot_.islandVisible ? (snapshot_.expanded ? "已展开" : "胶囊显示") : "已隐藏",
        snapshot_.foregroundFullscreen ? "前台全屏检测中" : "桌面正常显示"));
    metricsRow->addChild(ui::makeMetricCard(
        "metric-theme",
        "界面外观",
        theme_.isDark ? "深色模式" : "浅色模式",
        "ColorOS 17 极简风格"));
    content->addChild(metricsRow);

    // Quick toggles card
    content->addChild(ui::makeSectionHeader("overview-quick-hdr", "常用快捷开关"));
    auto quickCard = ui::makeCard("overview-quick-card", 18.f, 0.f);
    quickCard->addChild(ui::makeSwitchRow(
        "quick-keep-visible",
        "灵动岛常驻",
        "空闲待机时保持顶部常驻状态显示",
        settings_.keepVisible,
        [this](bool v) { updateSetting("IslandKeepVisibleEnabled", json::Value(v)); }));
    quickCard->addChild(ui::makeDivider("quick-div-1"));
    quickCard->addChild(ui::makeSwitchRow(
        "quick-hide-fullscreen",
        "全屏自动隐藏",
        "游戏或全屏观看视频时自动避让隐藏",
        settings_.hideWhenFullscreen,
        [this](bool v) { updateSetting("HideIslandWhenFullscreen", json::Value(v)); }));
    quickCard->addChild(ui::makeDivider("quick-div-2"));
    quickCard->addChild(ui::makeSwitchRow(
        "quick-pause-notif",
        "暂停消息通知",
        "临时静默通知弹窗与设备连接提示",
        settings_.pauseNotifications,
        [this](bool v) { updateSetting("PauseNotifications", json::Value(v)); }));
    quickCard->addChild(ui::makeDivider("quick-div-3"));
    quickCard->addChild(ui::makeSwitchRow(
        "quick-reduce-motion",
        "减少动态效果",
        "减弱界面与岛体的弹性形变过渡",
        settings_.reduceMotion,
        [this](bool v) { updateSetting("ReduceMotionEnabled", json::Value(v)); }));
    content->addChild(quickCard);
}

void AppController::buildIslandSettingsPage(const std::shared_ptr<Widget>& content) {
    auto header = ui::makeContainer("island-header", yoga::FlexDirection::Column, 4.f);
    header->addChild(ui::makeTextBlock("island-title", "灵动岛设置", theme_.typography.pageTitle, true));
    header->addChild(ui::makeTextBlock(
        "island-subtitle",
        "与现有 settings.json 完整互通，修改后实时同步至灵动岛内核",
        theme_.typography.body,
        false));
    content->addChild(header);

    // Section 1: Docking & Interaction
    content->addChild(ui::makeSectionHeader("sec-dock", "形态与交互"));
    auto dockCard = ui::makeCard("card-dock", 18.f, 4.f);
    dockCard->addChild(ui::makeSegmentedControl(
        "seg-dock-mode",
        "停靠模式",
        {"顶部灵动岛", "侧边吸附", "任务栏"},
        dockModeToIndex(settings_.dockMode),
        [this](int idx) { updateSetting("dockMode", json::Value(indexToDockMode(idx))); }));
    dockCard->addChild(ui::makeDivider("dock-div-1"));
    dockCard->addChild(ui::makeSwitchRow(
        "sw-hover-expand",
        "悬停自动展开",
        "鼠标移入胶囊后自动展开为大卡片",
        settings_.hoverExpand,
        [this](bool v) { updateSetting("HoverExpand", json::Value(v)); }));
    dockCard->addChild(ui::makeDivider("dock-div-2"));
    dockCard->addChild(ui::makeSwitchRow(
        "sw-click-expand",
        "点击任意位置展开",
        "点击胶囊任意空白处即可展开详情卡片",
        settings_.clickAnywhereExpand,
        [this](bool v) { updateSetting("ClickAnywhereExpand", json::Value(v)); }));
    dockCard->addChild(ui::makeDivider("dock-div-3"));
    dockCard->addChild(ui::makeSwitchRow(
        "sw-always-top",
        "始终置顶显示",
        "保持灵动岛位于普通桌面窗口之上",
        settings_.alwaysOnTop,
        [this](bool v) { updateSetting("AlwaysOnTop", json::Value(v)); }));
    dockCard->addChild(ui::makeDivider("dock-div-4"));
    dockCard->addChild(ui::makeSwitchRow(
        "sw-hide-paused",
        "暂停播放时隐藏",
        "媒体暂停且无常驻内容时自动收起",
        settings_.hideWhenPaused,
        [this](bool v) { updateSetting("HideWhenPaused", json::Value(v)); }));
    dockCard->addChild(ui::makeDivider("dock-div-5"));
    dockCard->addChild(ui::makeSwitchRow(
        "sw-keep-visible",
        "灵动岛常驻",
        "空闲时保持显示时间与自定义常驻状态条",
        settings_.keepVisible,
        [this](bool v) { updateSetting("IslandKeepVisibleEnabled", json::Value(v)); }));
    content->addChild(dockCard);

    // Section 2: Dimensions & Typography
    content->addChild(ui::makeSectionHeader("sec-size", "尺寸与排版"));
    auto sizeCard = ui::makeCard("card-size", 18.f, 4.f);
    sizeCard->addChild(ui::makeSwitchRow(
        "sw-auto-width",
        "随歌词自适应宽度",
        "根据当前歌词与译文长度平滑伸缩胶囊宽度",
        settings_.autoCompactWidth,
        [this](bool v) { updateSetting("AutoCompactWidth", json::Value(v)); }));
    sizeCard->addChild(ui::makeDivider("size-div-1"));
    sizeCard->addChild(ui::makeSliderRow(
        "slider-compact-width",
        "胶囊基础宽度",
        settings_.compactWidth, 140.0, 480.0, 10.0, "px",
        [this](double v) { updateSetting("CompactWidth", json::Value(v)); }));
    sizeCard->addChild(ui::makeDivider("size-div-2"));
    sizeCard->addChild(ui::makeSliderRow(
        "slider-max-width",
        "自适应宽度上限",
        settings_.autoCompactMaxWidth, 140.0, 480.0, 10.0, "px",
        [this](double v) { updateSetting("AutoCompactMaxWidth", json::Value(v)); }));
    sizeCard->addChild(ui::makeDivider("size-div-3"));
    sizeCard->addChild(ui::makeSliderRow(
        "slider-corner-radius",
        "胶囊圆角半径",
        settings_.capsuleCornerRadius, 8.0, 32.0, 1.0, "px",
        [this](double v) { updateSetting("CapsuleCornerRadius", json::Value(v)); }));
    sizeCard->addChild(ui::makeDivider("size-div-4"));
    sizeCard->addChild(ui::makeSliderRow(
        "slider-font-size",
        "歌词字号",
        settings_.fontSize, 11.0, 20.0, 1.0, "px",
        [this](double v) { updateSetting("FontSize", json::Value(v)); }));
    sizeCard->addChild(ui::makeDivider("size-div-5"));
    sizeCard->addChild(ui::makeSliderRow(
        "slider-opacity",
        "灵动岛透明度",
        settings_.islandOpacity, 25.0, 100.0, 5.0, "%",
        [this](double v) { updateSetting("IslandOpacity", json::Value(v)); }));
    content->addChild(sizeCard);

    // Section 3: Lyrics & Material
    content->addChild(ui::makeSectionHeader("sec-lyrics", "歌词与材质"));
    auto lyricsCard = ui::makeCard("card-lyrics", 18.f, 4.f);
    lyricsCard->addChild(ui::makeSegmentedControl(
        "seg-material",
        "展开卡片材质",
        {"玄墨水晶", "光场质感", "亚克力"},
        materialToIndex(settings_.islandMaterial),
        [this](int idx) { updateSetting("IslandMaterial", json::Value(indexToMaterial(idx))); }));
    lyricsCard->addChild(ui::makeDivider("lyr-div-1"));
    lyricsCard->addChild(ui::makeSwitchRow(
        "sw-word-highlight",
        "逐字高亮",
        "跟随演唱进度逐字点亮当前歌词",
        settings_.wordHighlight,
        [this](bool v) { updateSetting("WordHighlight", json::Value(v)); }));
    lyricsCard->addChild(ui::makeDivider("lyr-div-2"));
    lyricsCard->addChild(ui::makeSwitchRow(
        "sw-translation",
        "展开卡片显示翻译",
        "展开卡片时优先显示可用译文歌词",
        settings_.translation,
        [this](bool v) { updateSetting("Translation", json::Value(v)); }));
    lyricsCard->addChild(ui::makeDivider("lyr-div-3"));
    lyricsCard->addChild(ui::makeSwitchRow(
        "sw-compact-trans",
        "经典胶囊显示翻译",
        "收起状态在原文下方展示精简译文",
        settings_.compactTranslation,
        [this](bool v) { updateSetting("CompactTranslation", json::Value(v)); }));
    lyricsCard->addChild(ui::makeDivider("lyr-div-4"));
    lyricsCard->addChild(ui::makeSwitchRow(
        "sw-chinese-twoline",
        "中文双行歌词",
        "无翻译时在第二行预告下一句歌词",
        settings_.chineseTwoLine,
        [this](bool v) { updateSetting("ChineseTwoLine", json::Value(v)); }));
    content->addChild(lyricsCard);

    // Reset row
    auto footerRow = ui::makeContainer("island-footer-actions", yoga::FlexDirection::Row, 10.f);
    footerRow->layout->setJustifyContent(yoga::Justify::FlexEnd);
    footerRow->addChild(ui::makeButton(
        "btn-reset-appearance",
        "恢复默认尺寸与字号",
        ButtonVariant::Secondary,
        [this]() { dispatchAction("resetAppearance"); }));
    content->addChild(footerRow);
}

void AppController::buildPlaceholderPage(
    const std::shared_ptr<Widget>& content,
    std::string_view pageTitle,
    std::string_view pageSubtitle,
    std::string_view phaseLabel,
    std::string_view summary,
    const std::vector<std::string>& roadmapItems) {
    auto header = ui::makeContainer("ph-header", yoga::FlexDirection::Column, 4.f);
    header->addChild(ui::makeTextBlock("ph-title", std::string(pageTitle), theme_.typography.pageTitle, true));
    header->addChild(ui::makeTextBlock("ph-subtitle", std::string(pageSubtitle), theme_.typography.body, false));
    content->addChild(header);

    auto hero = ui::makeHeroCard("ph-hero", 22.f, 14.f);
    auto topRow = ui::makeContainer("ph-top", yoga::FlexDirection::Row, 12.f);
    topRow->layout->setJustifyContent(yoga::Justify::SpaceBetween);
    topRow->layout->setAlignItems(yoga::Align::Center);
    topRow->addChild(ui::makeTextBlock("ph-card-title", "渐进式迁移模块", 17.f, true));
    topRow->addChild(ui::makeStatusChip("ph-chip", std::string(phaseLabel), ChipTone::Accent));
    hero->addChild(topRow);
    hero->addChild(ui::makeTextBlock("ph-summary", std::string(summary), 13.5f, false));

    auto actions = ui::makeContainer("ph-actions", yoga::FlexDirection::Row, 10.f);
    actions->addChild(ui::makeButton(
        "ph-back-overview",
        "返回概览",
        ButtonVariant::Primary,
        [this]() { navigate(NavPage::Overview); }));
    actions->addChild(ui::makeButton(
        "ph-go-island",
        "前往灵动岛设置",
        ButtonVariant::Secondary,
        [this]() { navigate(NavPage::IslandSettings); }));
    hero->addChild(actions);
    content->addChild(hero);

    content->addChild(ui::makeSectionHeader("ph-roadmap-hdr", "计划迁移能力"));
    auto listCard = ui::makeCard("ph-roadmap-card", 18.f, 8.f);
    for (size_t i = 0; i < roadmapItems.size(); ++i) {
        if (i > 0) listCard->addChild(ui::makeDivider("ph-div-" + std::to_string(i)));
        listCard->addChild(ui::makeTextBlock(
            "ph-item-" + std::to_string(i),
            "•  " + roadmapItems[i],
            14.f,
            false));
    }
    content->addChild(listCard);
}

} // namespace dotisle::center
