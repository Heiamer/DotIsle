#include "cc/layout.h"

#include <yoga/Yoga.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <utility>

namespace dotisle::cc {

namespace {

std::string dockModeLabel(std::string_view mode) {
    if (mode == "Side") return "侧边停靠";
    if (mode == "Taskbar") return "任务栏";
    return "顶部居中";
}

int dockModeIndex(std::string_view mode) {
    if (mode == "Side") return 1;
    if (mode == "Taskbar") return 2;
    return 0;
}

std::string materialLabel(std::string_view mat) {
    if (mat == "LightField") return "光场玻璃";
    if (mat == "AcrylicClassic") return "经典亚克力";
    return "烟熏水晶";
}

struct NodeBinding {
    YGNodeRef node = nullptr;
    LayoutItem item{};
};

class YogaBuilder {
public:
    YogaBuilder() : config_(YGConfigNew()) {
        YGConfigSetPointScaleFactor(config_, 1.0f);
    }

    ~YogaBuilder() {
        if (root_) YGNodeFreeRecursive(root_);
        if (config_) YGConfigFree(config_);
    }

    YogaBuilder(const YogaBuilder&) = delete;
    YogaBuilder& operator=(const YogaBuilder&) = delete;

    YGNodeRef createRoot(float width, float height) {
        root_ = YGNodeNewWithConfig(config_);
        YGNodeStyleSetWidth(root_, width);
        YGNodeStyleSetHeight(root_, height);
        YGNodeStyleSetFlexDirection(root_, YGFlexDirectionRow);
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

    void bindExisting(YGNodeRef node, LayoutItem item) {
        bindings_.push_back({node, std::move(item)});
    }

    void calculate(float width, float height) {
        YGNodeCalculateLayout(root_, width, height, YGDirectionLTR);
    }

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

void buildNavRail(
    YogaBuilder& yb,
    YGNodeRef navRail,
    const ControlCenterState& state,
    const ThemeTokens& theme) {
    YGNodeStyleSetWidth(navRail, 224.0f);
    YGNodeStyleSetFlexShrink(navRail, 0.0f);
    YGNodeStyleSetFlexDirection(navRail, YGFlexDirectionColumn);
    setPadding(navRail, 14.0f, 18.0f, 14.0f, 16.0f);
    YGNodeStyleSetGap(navRail, YGGutterRow, 4.0f);

    // Brand header
    {
        LayoutItem item{};
        item.id = "brand_header";
        item.kind = LayoutItemKind::BrandHeader;
        item.scrollable = false;
        item.title = "点屿 DotIsle";
        item.subtitle = "Control Center";
        item.icon = IconId::BrandMark;
        item.radius = theme.radii.iconBadge;
        YGNodeRef n = yb.addBoundChild(navRail, std::move(item));
        YGNodeStyleSetHeight(n, 54.0f);
        YGNodeStyleSetMargin(n, YGEdgeBottom, 8.0f);
    }

    auto addSection = [&](std::string id, std::string title, float topMargin) {
        LayoutItem item{};
        item.id = std::move(id);
        item.kind = LayoutItemKind::NavSectionLabel;
        item.scrollable = false;
        item.title = std::move(title);
        YGNodeRef n = yb.addBoundChild(navRail, std::move(item));
        YGNodeStyleSetHeight(n, 22.0f);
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
        YGNodeStyleSetHeight(n, 42.0f);
    };

    addSection("nav_sec_core", "核心控制", 0.0f);
    addNav("nav_overview", PageId::Overview, "概览", IconId::Overview);
    addNav("nav_island_core", PageId::IslandCore, "灵动岛", IconId::Island);

    addSection("nav_sec_ext", "扩展与系统", 12.0f);
    addNav("nav_widgets", PageId::Widgets, "桌面组件", IconId::Widgets, "P2");
    addNav("nav_appearance", PageId::Appearance, "外观主题", IconId::Palette, "P3");
    addNav("nav_integrations", PageId::Integrations, "集成与邮箱", IconId::Integrations, "P4");
    addNav("nav_system", PageId::System, "系统与更新", IconId::System, "P5");

    // Spacer pushing footer to bottom
    YGNodeRef spacer = yb.addChild(navRail);
    YGNodeStyleSetFlexGrow(spacer, 1.0f);

    // Bottom status & theme footer card
    YGNodeRef footer = yb.addChild(navRail);
    YGNodeStyleSetFlexDirection(footer, YGFlexDirectionColumn);
    setPaddingAll(footer, 12.0f);
    YGNodeStyleSetGap(footer, YGGutterRow, 10.0f);
    {
        LayoutItem item{};
        item.id = "nav_footer";
        item.kind = LayoutItemKind::FooterCard;
        item.scrollable = false;
        item.title = state.live.connected ? "灵动岛已连接" : "离线预览模式";
        item.subtitle = "v" + state.live.version + " · Native C++23";
        item.active = state.live.connected;
        item.radius = 18.0f;
        yb.bindExisting(footer, std::move(item));
    }

    // Reserve top space for live status row inside footer
    YGNodeRef statusSpacer = yb.addChild(footer);
    YGNodeStyleSetHeight(statusSpacer, 20.0f);

    // Compact Light / Dark theme switcher inside footer
    {
        LayoutItem item{};
        item.id = "theme_switcher";
        item.kind = LayoutItemKind::ThemeSegment;
        item.scrollable = false;
        item.interactive = true;
        item.selectedIndex = (state.themeMode == ThemeMode::Dark) ? 1 : 0;
        item.options = {"浅色", "深色"};
        item.radius = 12.0f;
        YGNodeRef seg = yb.addBoundChild(footer, std::move(item));
        YGNodeStyleSetHeight(seg, 34.0f);
    }

    // Reserve bottom space for version caption inside footer
    YGNodeRef verSpacer = yb.addChild(footer);
    YGNodeStyleSetHeight(verSpacer, 16.0f);
}

void buildOverviewPage(
    YogaBuilder& yb,
    YGNodeRef contentCol,
    const ControlCenterState& state,
    const ThemeTokens& theme,
    bool twoCol) {
    const auto& s = state.store.settings();

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = "控制中心概览";
        hdr.subtitle = "实时预览灵动岛状态，一键调节高频参数";
        hdr.badge = state.live.connected ? "实时同步中" : "ColorOS 17 · Native";
        hdr.active = state.live.connected;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 48.0f);
    }

    // 2. Full-width Hero Interactive Island Preview Card
    YGNodeRef heroCard = yb.addChild(contentCol);
    YGNodeStyleSetHeight(heroCard, 238.0f);
    YGNodeStyleSetFlexDirection(heroCard, YGFlexDirectionColumn);
    setPaddingAll(heroCard, 18.0f);
    YGNodeStyleSetJustifyContent(heroCard, YGJustifyFlexEnd);
    {
        LayoutItem hero{};
        hero.id = "hero_preview";
        hero.kind = LayoutItemKind::HeroPreviewCard;
        hero.radius = theme.radii.heroCard;
        hero.title = state.live.title;
        hero.subtitle = state.live.artist + " · " + state.live.currentLine;
        hero.badge = std::string(state.live.isPlaying ? "正在播放" : "已暂停") + " · " +
                     dockModeLabel(s.dockMode) + " · " + materialLabel(s.islandMaterial);
        hero.active = state.live.expanded;
        yb.bindExisting(heroCard, std::move(hero));
    }

    // Bottom action row inside Hero Card
    YGNodeRef heroActions = yb.addChild(heroCard);
    YGNodeStyleSetFlexDirection(heroActions, YGFlexDirectionRow);
    YGNodeStyleSetJustifyContent(heroActions, YGJustifyFlexEnd);
    YGNodeStyleSetAlignItems(heroActions, YGAlignCenter);
    YGNodeStyleSetGap(heroActions, YGGutterColumn, 10.0f);
    YGNodeStyleSetHeight(heroActions, 36.0f);
    {
        LayoutItem expandBtn{};
        expandBtn.id = "hero_toggle_expand";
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
        LayoutItem visBtn{};
        visBtn.id = "hero_toggle_visible";
        visBtn.kind = LayoutItemKind::HeroActionButton;
        visBtn.interactive = true;
        visBtn.title = state.live.islandVisible ? "隐藏岛体" : "显示岛体";
        visBtn.icon = IconId::Eye;
        visBtn.active = false;
        visBtn.radius = theme.radii.buttonPill;
        YGNodeRef n = yb.addBoundChild(heroActions, std::move(visBtn));
        YGNodeStyleSetWidth(n, 114.0f);
        YGNodeStyleSetHeight(n, 36.0f);
    }

    // 3. Adaptive 2-Column Bento Grid below Hero
    YGNodeRef bentoRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(bentoRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(bentoRow, YGGutterAll, 16.0f);

    // Left Column: Quick Toggles (2x2) + 3 Compact Status Summary Pills
    YGNodeRef leftCol = yb.addChild(bentoRow);
    YGNodeStyleSetFlexDirection(leftCol, YGFlexDirectionColumn);
    YGNodeStyleSetGap(leftCol, YGGutterRow, 16.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(leftCol, 1.12f);
        YGNodeStyleSetFlexBasis(leftCol, 0.0f);
    }

    // Quick Toggles Card
    YGNodeRef togglesCard = yb.addChild(leftCol);
    YGNodeStyleSetFlexDirection(togglesCard, YGFlexDirectionColumn);
    setPadding(togglesCard, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(togglesCard, YGGutterRow, 12.0f);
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
        YGNodeStyleSetFlexDirection(row, YGFlexDirectionRow);
        YGNodeStyleSetGap(row, YGGutterColumn, 12.0f);
        for (const auto& t : {a, b}) {
            YGNodeRef n = yb.addBoundChild(row, t);
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetFlexBasis(n, 0.0f);
            YGNodeStyleSetHeight(n, 84.0f);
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

    // Compact Status & Mode Summary Row (3 mini cards)
    YGNodeRef statusRow = yb.addChild(leftCol);
    YGNodeStyleSetFlexDirection(statusRow, YGFlexDirectionRow);
    YGNodeStyleSetGap(statusRow, YGGutterColumn, 12.0f);

    auto addStatusCard = [&](std::string id, std::string title, std::string val, IconId icon) {
        LayoutItem c{};
        c.id = std::move(id);
        c.kind = LayoutItemKind::StatusMiniCard;
        c.title = std::move(title);
        c.valueText = std::move(val);
        c.icon = icon;
        c.radius = 20.0f;
        YGNodeRef n = yb.addBoundChild(statusRow, std::move(c));
        YGNodeStyleSetFlexGrow(n, 1.0f);
        YGNodeStyleSetFlexBasis(n, 0.0f);
        YGNodeStyleSetHeight(n, 88.0f);
    };
    addStatusCard("status_dock", "停靠模式", dockModeLabel(s.dockMode), IconId::Dock);
    addStatusCard("status_fs", "全屏状态", state.live.foregroundFullscreen ? "全屏避让中" : "桌面正常", IconId::Fullscreen);
    addStatusCard("status_mat", "光学材质", materialLabel(s.islandMaterial), IconId::Palette);

    // Right Column: Quick Parameter Sliders Card + Jump to Core Island Settings Card
    YGNodeRef rightCol = yb.addChild(bentoRow);
    YGNodeStyleSetFlexDirection(rightCol, YGFlexDirectionColumn);
    YGNodeStyleSetGap(rightCol, YGGutterRow, 16.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(rightCol, 1.0f);
        YGNodeStyleSetFlexBasis(rightCol, 0.0f);
    }

    YGNodeRef paramsCard = yb.addChild(rightCol);
    YGNodeStyleSetFlexDirection(paramsCard, YGFlexDirectionColumn);
    setPadding(paramsCard, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(paramsCard, YGGutterRow, 15.0f);
    {
        LayoutItem card{};
        card.id = "card_quick_params";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "快捷参数调节";
        card.subtitle = "拖动滑块即时预览形态变化";
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(paramsCard, std::move(card));
    }

    auto addSlider = [&](YGNodeRef parent, std::string id, std::string title, IconId icon,
                         float val, float minV, float maxV, std::string valText) {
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
        YGNodeStyleSetHeight(n, 50.0f);
    };

    addSlider(paramsCard, "slider_opacity", "岛体不透明度", IconId::Opacity,
              static_cast<float>(s.islandOpacity), 30.0f, 100.0f,
              std::to_string(s.islandOpacity) + "%");
    addSlider(paramsCard, "slider_width", "胶囊紧凑宽度", IconId::Width,
              static_cast<float>(s.compactWidth), 180.0f, 420.0f,
              std::to_string(s.compactWidth) + " px");
    addSlider(paramsCard, "slider_radius", "胶囊圆角半径", IconId::Radius,
              static_cast<float>(s.capsuleCornerRadius), 8.0f, 32.0f,
              std::to_string(s.capsuleCornerRadius) + " px");

    // Core Island Settings quick jump card
    {
        LayoutItem jump{};
        jump.id = "jump_island_core";
        jump.kind = LayoutItemKind::JumpCard;
        jump.interactive = true;
        jump.title = "灵动岛核心设置";
        jump.subtitle = "停靠方式、交互手势、歌词排版与材质精调";
        jump.icon = IconId::Island;
        jump.radius = 20.0f;
        YGNodeRef n = yb.addBoundChild(rightCol, std::move(jump));
        YGNodeStyleSetHeight(n, 88.0f);
    }
}

void buildIslandCorePage(
    YogaBuilder& yb,
    YGNodeRef contentCol,
    const ControlCenterState& state,
    const ThemeTokens& theme,
    bool twoCol) {
    const auto& s = state.store.settings();

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = "灵动岛核心设置";
        hdr.subtitle = "停靠交互、几何尺寸、歌词排版与光学材质";
        hdr.badge = "Phase 1 · 实时生效";
        hdr.active = true;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 48.0f);
    }

    // 2. Compact Live-Preview Header Strip
    YGNodeRef strip = yb.addChild(contentCol);
    YGNodeStyleSetHeight(strip, 72.0f);
    YGNodeStyleSetFlexDirection(strip, YGFlexDirectionRow);
    YGNodeStyleSetJustifyContent(strip, YGJustifyFlexEnd);
    YGNodeStyleSetAlignItems(strip, YGAlignCenter);
    setPadding(strip, 18.0f, 12.0f, 18.0f, 12.0f);
    {
        LayoutItem item{};
        item.id = "compact_preview_strip";
        item.kind = LayoutItemKind::CompactPreviewStrip;
        item.title = state.live.title;
        item.subtitle = "宽度 " + std::to_string(s.compactWidth) + "px · 圆角 " +
                        std::to_string(s.capsuleCornerRadius) + "px · 不透明度 " +
                        std::to_string(s.islandOpacity) + "% · " + materialLabel(s.islandMaterial);
        item.active = state.live.expanded;
        item.radius = theme.radii.bentoCard;
        yb.bindExisting(strip, std::move(item));
    }
    {
        LayoutItem btn{};
        btn.id = "strip_toggle_expand";
        btn.kind = LayoutItemKind::HeroActionButton;
        btn.interactive = true;
        btn.title = state.live.expanded ? "收起预览" : "展开预览";
        btn.icon = IconId::Expand;
        btn.active = true;
        btn.radius = theme.radii.buttonPill;
        YGNodeRef n = yb.addBoundChild(strip, std::move(btn));
        YGNodeStyleSetWidth(n, 110.0f);
        YGNodeStyleSetHeight(n, 36.0f);
    }

    // 3. Adaptive 2-Column Bento Row (Docking & Interaction | Dimensions & Typography)
    YGNodeRef topRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(topRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(topRow, YGGutterAll, 14.0f);

    // Card A: Docking & Interaction
    YGNodeRef dockCard = yb.addChild(topRow);
    YGNodeStyleSetFlexDirection(dockCard, YGFlexDirectionColumn);
    setPadding(dockCard, 16.0f, 48.0f, 16.0f, 14.0f);
    YGNodeStyleSetGap(dockCard, YGGutterRow, 8.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(dockCard, 1.0f);
        YGNodeStyleSetFlexBasis(dockCard, 0.0f);
    }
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
        YGNodeStyleSetMargin(n, YGEdgeBottom, 2.0f);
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
        YGNodeStyleSetHeight(n, 39.0f);
    };

    addSwitch(dockCard, "sw_hover_expand", "悬停自动展开", "鼠标移入胶囊时展开卡片", s.hoverExpand);
    addSwitch(dockCard, "sw_click_expand", "点击任意处展开", "单击岛体空白区域直接展开", s.clickAnywhereExpand);
    addSwitch(dockCard, "sw_hide_paused", "暂停时自动隐藏", "音乐暂停后自动收敛回待机态", s.hideWhenPaused);
    addSwitch(dockCard, "sw_hide_fullscreen", "全屏自动隐藏", "检测全屏游戏或视频时避让", s.hideWhenFullscreen);

    // Card B: Dimensions & Typography
    YGNodeRef dimCard = yb.addChild(topRow);
    YGNodeStyleSetFlexDirection(dimCard, YGFlexDirectionColumn);
    setPadding(dimCard, 16.0f, 48.0f, 16.0f, 14.0f);
    YGNodeStyleSetGap(dimCard, YGGutterRow, 11.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(dimCard, 1.0f);
        YGNodeStyleSetFlexBasis(dimCard, 0.0f);
    }
    {
        LayoutItem card{};
        card.id = "card_dimensions";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "尺寸与排版";
        card.subtitle = "自由曲率比例、透明度与字号";
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(dimCard, std::move(card));
    }

    auto addSlider = [&](YGNodeRef parent, std::string id, std::string title, IconId icon,
                         float val, float minV, float maxV, std::string valText) {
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

    addSlider(dimCard, "slider_opacity", "岛体不透明度", IconId::Opacity,
              static_cast<float>(s.islandOpacity), 30.0f, 100.0f,
              std::to_string(s.islandOpacity) + "%");
    addSlider(dimCard, "slider_width", "胶囊紧凑宽度", IconId::Width,
              static_cast<float>(s.compactWidth), 180.0f, 420.0f,
              std::to_string(s.compactWidth) + " px");
    addSlider(dimCard, "slider_radius", "胶囊圆角半径", IconId::Radius,
              static_cast<float>(s.capsuleCornerRadius), 8.0f, 32.0f,
              std::to_string(s.capsuleCornerRadius) + " px");
    addSlider(dimCard, "slider_fontsize", "歌词字号大小", IconId::FontSize,
              static_cast<float>(s.fontSize), 12.0f, 22.0f,
              std::to_string(s.fontSize) + " pt");

    // 4. Full-Width Bottom Bento Card: Lyrics & Material
    YGNodeRef matCard = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(matCard, YGFlexDirectionColumn);
    setPadding(matCard, 16.0f, 48.0f, 16.0f, 14.0f);
    YGNodeStyleSetGap(matCard, YGGutterRow, 12.0f);
    {
        LayoutItem card{};
        card.id = "card_lyrics_material";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "歌词与光学材质";
        card.subtitle = "切换岛体光学材质并微调歌词渲染特性";
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(matCard, std::move(card));
    }

    // Visual Material Selector Cards row
    YGNodeRef matRow = yb.addChild(matCard);
    YGNodeStyleSetFlexDirection(matRow, YGFlexDirectionRow);
    YGNodeStyleSetGap(matRow, YGGutterColumn, 12.0f);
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
        YGNodeStyleSetFlexGrow(n, 1.0f);
        YGNodeStyleSetFlexBasis(n, 0.0f);
        YGNodeStyleSetHeight(n, 80.0f);
    };
    addMaterial("mat_smoked", "SmokedCrystal", "烟熏水晶", "深邃光学折射 · 推荐");
    addMaterial("mat_light", "LightField", "光场玻璃", "清透柔光高反差");
    addMaterial("mat_acrylic", "AcrylicClassic", "经典亚克力", "轻盈磨砂半透明");

    // 2-Column lyric switch grid
    YGNodeRef swGrid = yb.addChild(matCard);
    YGNodeStyleSetFlexDirection(swGrid, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(swGrid, YGGutterAll, 14.0f);

    YGNodeRef swCol1 = yb.addChild(swGrid);
    YGNodeStyleSetFlexDirection(swCol1, YGFlexDirectionColumn);
    YGNodeStyleSetGap(swCol1, YGGutterRow, 6.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(swCol1, 1.0f);
        YGNodeStyleSetFlexBasis(swCol1, 0.0f);
    }
    addSwitch(swCol1, "sw_translation", "双语翻译歌词", "展开卡片与胶囊同步展示译文", s.translation);
    addSwitch(swCol1, "sw_word_hl", "逐字高亮进度", "支持卡拉 OK 逐字流光高亮", s.wordHighlight);

    YGNodeRef swCol2 = yb.addChild(swGrid);
    YGNodeStyleSetFlexDirection(swCol2, YGFlexDirectionColumn);
    YGNodeStyleSetGap(swCol2, YGGutterRow, 6.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(swCol2, 1.0f);
        YGNodeStyleSetFlexBasis(swCol2, 0.0f);
    }
    addSwitch(swCol2, "sw_zh_twoline", "中文双行排版", "长句歌词自动优雅折行显示", s.chineseTwoLine);
    addSwitch(swCol2, "sw_reduce_motion", "减少动态效果", "降低弹性形变幅度以减轻视觉疲劳", s.reduceMotion);
}

void buildPlaceholderPage(
    YogaBuilder& yb,
    YGNodeRef contentCol,
    PageId page,
    const ThemeTokens& theme,
    bool twoCol) {
    struct PageMeta {
        const char* title;
        const char* subtitle;
        const char* phase;
        IconId icon;
        const char* card1Title;
        const char* card1Sub;
        const char* card2Title;
        const char* card2Sub;
    };

    PageMeta meta{};
    switch (page) {
        case PageId::Widgets:
            meta = {"桌面小组件", "42 款半格几何网格组件 · 原生画廊与实时预览", "Phase 2 规划中",
                    IconId::Widgets, "组件画廊与布局管理", "支持 2×2 / 4×2 / 4×4 网格预览、叠放与跨屏配置",
                    "与 Go 控制中心并行兼容", "当前可通过默认 LyricIsland.Center.exe 管理全部桌面组件"};
            break;
        case PageId::Appearance:
            meta = {"外观与主题", "莫奈动态取色、材质实验室与字体排版", "Phase 3 规划中",
                    IconId::Palette, "莫奈取色与光学材质", "支持封面取色、动态高对比度与自定义进度条样式",
                    "与 Go 控制中心并行兼容", "Phase 1 已率先支持 ColorOS 17 浅色/深色与三种核心材质"};
            break;
        case PageId::Integrations:
            meta = {"集成与邮箱", "媒体来源、AI 额度监控、待办与通知规则", "Phase 4 规划中",
                    IconId::Integrations, "多源连接与提醒编排", "覆盖本地歌词目录、蓝牙设备、邮箱验证码与插件桥接",
                    "与 Go 控制中心并行兼容", "所有 settings.json 扩展配置字段已在 Phase 1 完整无损保留"};
            break;
        default:
            meta = {"系统与更新", "开机自启、日志诊断、快捷键与多源 OTA 更新", "Phase 5 规划中",
                    IconId::System, "原生更新器与诊断中心", "直接对接 DotIsle.Updater.exe 与 GitHub / GitCode 双源渠道",
                    "与 Go 控制中心并行兼容", "通过 --native-center 可随时在原生与 Go 控制中心间无损切换"};
            break;
    }

    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = meta.title;
        hdr.subtitle = meta.subtitle;
        hdr.badge = meta.phase;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 48.0f);
    }

    YGNodeRef row = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(row, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(row, YGGutterAll, 16.0f);

    auto addRoadmap = [&](std::string id, std::string title, std::string sub, std::string badge) {
        LayoutItem c{};
        c.id = std::move(id);
        c.kind = LayoutItemKind::RoadmapCard;
        c.title = std::move(title);
        c.subtitle = std::move(sub);
        c.badge = std::move(badge);
        c.icon = meta.icon;
        c.radius = theme.radii.bentoCard;
        YGNodeRef n = yb.addBoundChild(row, std::move(c));
        YGNodeStyleSetHeight(n, 168.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetFlexBasis(n, 0.0f);
        }
    };

    addRoadmap("roadmap_primary", meta.card1Title, meta.card1Sub, meta.phase);
    addRoadmap("roadmap_compat", meta.card2Title, meta.card2Sub, "无缝共存");
}

} // namespace

LayoutTree computeLayout(const ControlCenterState& state, const ThemeTokens& theme) {
    const float vw = std::max(640.0f, state.viewportWidth);
    const float vh = std::max(480.0f, state.viewportHeight);
    constexpr float kNavWidth = 224.0f;
    constexpr float kPadX = 28.0f;
    const float contentInnerWidth = std::max(320.0f, vw - kNavWidth - kPadX * 2.0f);
    const bool twoCol = contentInnerWidth >= 680.0f;

    YogaBuilder yb;
    YGNodeRef root = yb.createRoot(vw, vh);

    // Left Navigation Rail
    YGNodeRef navRail = yb.addChild(root);
    buildNavRail(yb, navRail, state, theme);

    // Main Content Viewport
    YGNodeRef contentViewport = yb.addChild(root);
    YGNodeStyleSetFlexGrow(contentViewport, 1.0f);
    YGNodeStyleSetFlexDirection(contentViewport, YGFlexDirectionColumn);
    YGNodeStyleSetHeight(contentViewport, vh);

    // Inner scrollable content column
    YGNodeRef contentCol = yb.addChild(contentViewport);
    YGNodeStyleSetFlexDirection(contentCol, YGFlexDirectionColumn);
    YGNodeStyleSetWidthPercent(contentCol, 100.0f);
    const float padTop = (state.activePage == PageId::IslandCore) ? 18.0f : 22.0f;
    const float padBot = (state.activePage == PageId::IslandCore) ? 18.0f : 24.0f;
    const float colGap = (state.activePage == PageId::IslandCore) ? 13.0f : 16.0f;
    setPadding(contentCol, kPadX, padTop, kPadX, padBot);
    YGNodeStyleSetGap(contentCol, YGGutterRow, colGap);

    switch (state.activePage) {
        case PageId::Overview:
            buildOverviewPage(yb, contentCol, state, theme, twoCol);
            break;
        case PageId::IslandCore:
            buildIslandCorePage(yb, contentCol, state, theme, twoCol);
            break;
        case PageId::Widgets:
        case PageId::Appearance:
        case PageId::Integrations:
        case PageId::System:
            buildPlaceholderPage(yb, contentCol, state.activePage, theme, twoCol);
            break;
    }

    yb.calculate(vw, vh);

    LayoutTree tree{};
    tree.viewportWidth = vw;
    tree.viewportHeight = vh;
    tree.navRailRect = YogaBuilder::absoluteRect(navRail);
    tree.contentViewportRect = YogaBuilder::absoluteRect(contentViewport);
    tree.contentTotalHeight = YGNodeLayoutGetHeight(contentCol);
    tree.twoColumnBento = twoCol;

    const float maxScroll = std::max(0.0f, tree.contentTotalHeight - vh);
    const float clampedScroll = std::clamp(state.scrollOffsetY, 0.0f, maxScroll);
    tree.items = yb.extractItems(clampedScroll);
    return tree;
}

} // namespace dotisle::cc
