#include "layout_internal.h"

#include "cc/appearance_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace dotisle::cc::layout_detail {

namespace {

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
        YGNodeStyleSetHeight(n, 58.0f);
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

} // namespace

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

    {
        LayoutItem resetBtn{};
        resetBtn.id = "appearance_reset_colors";
        resetBtn.kind = LayoutItemKind::HeroActionButton;
        resetBtn.interactive = true;
        resetBtn.title = "恢复默认配色";
        resetBtn.icon = IconId::Refresh;
        resetBtn.active = false;
        resetBtn.radius = theme.radii.buttonPill;
        YGNodeRef rn = yb.addBoundChild(monetCard, std::move(resetBtn));
        YGNodeStyleSetWidth(rn, 148.0f);
        YGNodeStyleSetHeight(rn, 36.0f);
    }
}

void appendMaterialFrostCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol) {
    const auto& s = state.store.settings();
    const std::string locale = i18n::resolveLocale(s.language);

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
        YGNodeStyleSetHeight(n, 92.0f);
    };
    addMaterial("mat_smoked", "SmokedCrystal", tr(locale, "cc.material.smoked", "烟熏水晶"),
                tr(locale, "cc.material.smoked_sub", "深邃折射"));
    addMaterial("mat_light", "LightField", tr(locale, "cc.material.light_field", "光场玻璃"),
                tr(locale, "cc.material.light_field_sub", "清透柔光"));
    addMaterial("mat_acrylic", "AcrylicClassic", tr(locale, "cc.material.acrylic", "经典亚克力"),
                tr(locale, "cc.material.acrylic_sub", "轻盈磨砂"));

    addSlider(matCard, "slider_card_frost", "玻璃磨砂模糊", IconId::Layers, static_cast<float>(s.acrylicCardFrost),
              0.0f, 100.0f, std::to_string(s.acrylicCardFrost) + "%");
    addSlider(matCard, "slider_card_acrylic", "亚克力叠层强度", IconId::Sparkles,
              static_cast<float>(s.acrylicCardOpacity), 0.0f, 100.0f, std::to_string(s.acrylicCardOpacity) + "%");
    addSlider(matCard, "slider_expanded_radius", "展开卡片圆角", IconId::Radius,
              static_cast<float>(s.expandedCornerRadius), 8.0f, 48.0f, std::to_string(s.expandedCornerRadius) + " px");

    addSwitch(matCard, "sw_cover_overlay", "封面磨砂氛围叠层", "展开卡片叠加柔焦专辑光影与高光层次",
              s.expandedCoverOverlay);
    addSwitch(matCard, "sw_music_glow", "边缘高光与呼吸光晕", "播放音乐时外围呈现柔和流光阴影", s.musicGlowEnabled);
    addSwitch(matCard, "sw_high_contrast", "高对比度色彩增强", "强化动态取色文字与描边对比度以提升可读性",
              s.dynamicColorHighContrast);
    addSwitch(matCard, "sw_reduce_motion", tr(locale, "cc.island.sw.reduce_motion", "减少动态效果"),
              tr(locale, "cc.island.sw.reduce_motion_sub", "降低弹性形变幅度以减轻视觉疲劳"), s.reduceMotion);
}

void buildIslandPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                     bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();

    // 1. COUI Page Top Bar: Large title on left + borderless blue action link on right
    {
        YGNodeRef topBar = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(topBar, YGFlexDirectionRow);
        YGNodeStyleSetAlignItems(topBar, YGAlignCenter);
        YGNodeStyleSetJustifyContent(topBar, YGJustifySpaceBetween);
        YGNodeStyleSetGap(topBar, YGGutterColumn, 12.0f);

        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.island", "灵动岛");
        hdr.subtitle = state.live.connected ? tr(locale, "cc.island.header.sub_connected",
                                                 "实时预览灵动岛形态，一站调节交互、光学材质、多屏与插件")
                                            : tr(locale, "cc.island.header.sub_offline",
                                                 "灵动岛未运行 · 当前处于离线配置模式，修改将原子保存至 settings.json");
        hdr.active = state.live.connected;
        hdr.danger = !state.live.connected;
        YGNodeRef hn = yb.addBoundChild(topBar, std::move(hdr));
        YGNodeStyleSetFlexGrow(hn, 1.0f);
        YGNodeStyleSetFlexBasis(hn, 0.0f);
        YGNodeStyleSetHeight(hn, 54.0f);

        YGNodeRef rightActions = yb.addChild(topBar);
        YGNodeStyleSetFlexDirection(rightActions, YGFlexDirectionRow);
        YGNodeStyleSetAlignItems(rightActions, YGAlignCenter);
        YGNodeStyleSetGap(rightActions, YGGutterColumn, 8.0f);

        if (!state.live.connected) {
            LayoutItem launchBtn{};
            launchBtn.id = "btn_hero_launch_island";
            launchBtn.kind = LayoutItemKind::HeroActionButton;
            launchBtn.interactive = true;
            launchBtn.title = tr(locale, "cc.island.action.launch", "启动灵动岛");
            launchBtn.badge = "link";
            launchBtn.icon = IconId::Island;
            launchBtn.active = true;
            launchBtn.radius = theme.radii.buttonPill;
            YGNodeRef ln = yb.addBoundChild(rightActions, std::move(launchBtn));
            YGNodeStyleSetWidth(ln, 108.0f);
            YGNodeStyleSetHeight(ln, 34.0f);
        }
        if (s.gestureTutorialSeen) {
            LayoutItem replayBtn{};
            replayBtn.id = "btn_island_replay_gesture";
            replayBtn.kind = LayoutItemKind::HeroActionButton;
            replayBtn.interactive = state.live.connected;
            replayBtn.title = tr(locale, "cc.onboarding.replay_gesture", "重玩手势教程");
            replayBtn.badge = "link";
            replayBtn.icon = IconId::Sparkles;
            replayBtn.active = state.live.connected;
            replayBtn.radius = theme.radii.buttonPill;
            YGNodeRef rpn = yb.addBoundChild(rightActions, std::move(replayBtn));
            YGNodeStyleSetWidth(rpn, 128.0f);
            YGNodeStyleSetHeight(rpn, 34.0f);
        }
        {
            LayoutItem previewLink{};
            previewLink.id = "hero_toggle_expand";
            previewLink.kind = LayoutItemKind::HeroActionButton;
            previewLink.interactive = true;
            previewLink.title = state.live.expanded ? tr(locale, "cc.island.action.collapse", "收起胶囊")
                                                    : tr(locale, "cc.island.action.preview", "预览灵动岛");
            previewLink.badge = "link";
            previewLink.icon = IconId::Expand;
            previewLink.active = state.live.connected;
            previewLink.radius = theme.radii.buttonPill;
            YGNodeRef pn = yb.addBoundChild(rightActions, std::move(previewLink));
            YGNodeStyleSetWidth(pn, 116.0f);
            YGNodeStyleSetHeight(pn, 34.0f);
        }
    }

    // 1.5 First-run Onboarding Checklist Card (dismissible, non-blocking)
    if (!s.gestureTutorialSeen) {
        YGNodeRef onboardCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(onboardCard, YGFlexDirectionColumn);
        setPadding(onboardCard, 18.0f, 56.0f, 18.0f, 16.0f);
        YGNodeStyleSetGap(onboardCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_island_onboarding";
            card.kind = LayoutItemKind::BentoCard;
            card.title = tr(locale, "cc.onboarding.title", "首次使用引导清单");
            card.subtitle = !state.live.connected
                                ? tr(locale, "cc.onboarding.subtitle_offline",
                                     "当前处于离线模式，启动灵动岛后可进行手势实操与通知权限检测")
                                : (state.live.gesturePractice.active
                                       ? tr(locale, "cc.onboarding.subtitle_practice_active",
                                            "手势实操进行中，请直接在顶部灵动岛上按提示完成操作")
                                       : tr(locale, "cc.onboarding.subtitle",
                                            "完成手势实操、显示器摆放、开机自启与通知权限检查即可快速上手"));
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(onboardCard, std::move(card));
        }

        YGNodeRef stepRow = yb.addChild(onboardCard);
        YGNodeStyleSetFlexDirection(stepRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(stepRow, YGWrapWrap);
        YGNodeStyleSetGap(stepRow, YGGutterAll, 8.0f);

        auto addStepBtn = [&](std::string id, std::string title, IconId icon, bool primary, bool interactive,
                              bool danger, float width) {
            LayoutItem btn{};
            btn.id = std::move(id);
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = interactive;
            btn.title = std::move(title);
            btn.icon = icon;
            btn.active = primary;
            btn.danger = danger;
            btn.radius = theme.radii.buttonPill;
            YGNodeRef bn = yb.addBoundChild(stepRow, std::move(btn));
            YGNodeStyleSetWidth(bn, width);
            YGNodeStyleSetHeight(bn, 34.0f);
        };

        // Step 1: Gesture practice
        if (state.live.gesturePractice.active) {
            if (state.live.gesturePractice.step == "done") {
                addStepBtn("btn_onboarding_gesture_finish",
                           tr(locale, "cc.onboarding.gesture_finish", "1. 完成手势实操"), IconId::Check, true,
                           state.live.connected, false, 196.0f);
            } else {
                addStepBtn("btn_onboarding_gesture_cancel",
                           tr(locale, "cc.onboarding.gesture_cancel", "1. 取消当前实操"), IconId::RotateCcw, false,
                           state.live.connected, false, 196.0f);
            }
        } else {
            addStepBtn("btn_onboarding_gesture_start",
                       s.gesturePracticeSeen ? tr(locale, "cc.onboarding.step_gesture_done", "1. 手势实操（已完成）")
                                             : tr(locale, "cc.onboarding.step_gesture", "1. 开始手势实操"),
                       IconId::Sparkles, !s.gesturePracticeSeen && state.live.connected, state.live.connected, false,
                       208.0f);
        }

        // Step 2: Monitor placement
        addStepBtn("btn_onboarding_monitor", tr(locale, "cc.onboarding.step_monitor", "2. 确认显示器摆放"),
                   IconId::Monitor, false, true, false, 174.0f);

        // Step 3: Auto-start
        addStepBtn("btn_onboarding_autostart",
                   s.autoStart ? tr(locale, "cc.onboarding.step_autostart_on", "3. 开机自启：已开启")
                               : tr(locale, "cc.onboarding.step_autostart_off", "3. 开机自启：未开启"),
                   IconId::Check, s.autoStart, true, false, 176.0f);

        // Step 4: Notification access check
        const bool notifDenied = (state.live.connected && state.live.notificationAccess == "denied");
        if (!notifDenied) {
            const bool notifGranted = (state.live.connected && state.live.notificationAccess == "granted");
            addStepBtn("btn_onboarding_notif_recheck",
                       !state.live.connected
                           ? tr(locale, "cc.onboarding.step_notif_offline", "4. 通知权限（离线）")
                           : (notifGranted ? tr(locale, "cc.onboarding.step_notif_granted", "4. 通知权限：已授权")
                                           : tr(locale, "cc.onboarding.step_notif_check", "4. 检测通知权限")),
                       IconId::Bell, notifGranted, state.live.connected, false, 182.0f);
        }

        // Step 4 (Denied): Inline recovery banner inside onboarding card
        if (notifDenied) {
            LayoutItem banner{};
            banner.id = "card_onboarding_notif_denied";
            banner.kind = LayoutItemKind::GlobalStatusBanner;
            banner.danger = true;
            banner.active = false;
            banner.icon = IconId::BellOff;
            banner.title = tr(locale, "cc.notif.denied_title", "Windows 通知访问权限已被拒绝");
            banner.subtitle = tr(locale, "cc.notif.denied_subtitle",
                                 "请前往系统设置开启通知访问权限，完成后点击下方按钮立即重新检测");
            banner.radius = theme.radii.innerTile;
            YGNodeRef bn = yb.addBoundChild(onboardCard, std::move(banner));
            YGNodeStyleSetFlexDirection(bn, YGFlexDirectionColumn);
            setPadding(bn, 14.0f, 56.0f, 14.0f, 14.0f);
            YGNodeStyleSetMinHeight(bn, 106.0f);

            YGNodeRef recRow = yb.addChild(bn);
            YGNodeStyleSetFlexDirection(recRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(recRow, YGWrapWrap);
            YGNodeStyleSetGap(recRow, YGGutterAll, 8.0f);

            LayoutItem openBtn{};
            openBtn.id = "btn_onboarding_notif_settings";
            openBtn.kind = LayoutItemKind::HeroActionButton;
            openBtn.interactive = true;
            openBtn.title = tr(locale, "cc.notif.denied_open_settings", "打开 Windows 通知设置");
            openBtn.icon = IconId::Bell;
            openBtn.active = true;
            openBtn.danger = true;
            openBtn.radius = theme.radii.buttonPill;
            YGNodeRef obn = yb.addBoundChild(recRow, std::move(openBtn));
            YGNodeStyleSetWidth(obn, 206.0f);
            YGNodeStyleSetHeight(obn, 34.0f);

            LayoutItem recBtn{};
            recBtn.id = "btn_onboarding_notif_recheck";
            recBtn.kind = LayoutItemKind::HeroActionButton;
            recBtn.interactive = true;
            recBtn.title = tr(locale, "cc.notif.denied_recheck", "重新检测权限");
            recBtn.icon = IconId::Refresh;
            recBtn.active = false;
            recBtn.radius = theme.radii.buttonPill;
            YGNodeRef rbn = yb.addBoundChild(recRow, std::move(recBtn));
            YGNodeStyleSetWidth(rbn, 152.0f);
            YGNodeStyleSetHeight(rbn, 34.0f);
        }

        // Footer actions: Finish / Skip onboarding
        YGNodeRef footerRow = yb.addChild(onboardCard);
        YGNodeStyleSetFlexDirection(footerRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(footerRow, YGWrapWrap);
        YGNodeStyleSetGap(footerRow, YGGutterAll, 8.0f);

        LayoutItem doneBtn{};
        doneBtn.id = "btn_onboarding_complete";
        doneBtn.kind = LayoutItemKind::HeroActionButton;
        doneBtn.interactive = true;
        doneBtn.title = tr(locale, "cc.onboarding.complete", "完成引导");
        doneBtn.icon = IconId::Check;
        doneBtn.active = true;
        doneBtn.radius = theme.radii.buttonPill;
        YGNodeRef dn = yb.addBoundChild(footerRow, std::move(doneBtn));
        YGNodeStyleSetWidth(dn, 126.0f);
        YGNodeStyleSetHeight(dn, 32.0f);

        LayoutItem skipBtn{};
        skipBtn.id = "btn_onboarding_dismiss";
        skipBtn.kind = LayoutItemKind::HeroActionButton;
        skipBtn.interactive = true;
        skipBtn.title = tr(locale, "cc.onboarding.skip", "跳过引导");
        skipBtn.icon = IconId::RotateCcw;
        skipBtn.active = false;
        skipBtn.radius = theme.radii.buttonPill;
        YGNodeRef skn = yb.addBoundChild(footerRow, std::move(skipBtn));
        YGNodeStyleSetWidth(skn, 126.0f);
        YGNodeStyleSetHeight(skn, 32.0f);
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
        YGNodeStyleSetHeight(n, 52.0f);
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
        YGNodeStyleSetHeight(n, 48.0f);
    };

    // 2. Full-width COUI Top Live Preview Card (pure white/dark card + centered nested preview stage)
    {
        YGNodeRef heroCard = yb.addChild(contentCol);
        YGNodeStyleSetHeight(heroCard, 196.0f);
        YGNodeStyleSetFlexDirection(heroCard, YGFlexDirectionColumn);
        setPaddingAll(heroCard, 16.0f);
        {
            LayoutItem hero{};
            hero.id = "hero_preview";
            hero.kind = LayoutItemKind::HeroPreviewCard;
            hero.radius = theme.radii.bentoCard;
            if (state.live.connected) {
                hero.title =
                    state.live.title.empty() ? tr(locale, "cc.island.preview.idle", "灵动岛待机中") : state.live.title;
                if (!state.live.artist.empty() && !state.live.currentLine.empty()) {
                    hero.subtitle = state.live.artist + " · " + state.live.currentLine;
                } else if (!state.live.currentLine.empty()) {
                    hero.subtitle = state.live.currentLine;
                } else if (!state.live.artist.empty()) {
                    hero.subtitle = state.live.artist;
                } else {
                    hero.subtitle = tr(locale, "cc.island.preview.no_media", "暂无媒体播放");
                }
                hero.badge = (state.live.isPlaying ? tr(locale, "cc.island.status.playing", "正在播放")
                                                   : tr(locale, "cc.island.status.standby", "待机中")) +
                             " · " +
                             (s.persistent.enabled && s.persistent.stripStyle == "pill_grouped"
                                  ? tr(locale, "cc.persistent.style_pill", "常驻药丸 A")
                                  : dockModeLabel(s.dockMode)) +
                             " · " + materialLabel(s.islandMaterial);
            } else {
                hero.title = tr(locale, "cc.island.preview.not_running", "灵动岛未运行");
                hero.subtitle = tr(locale, "cc.island.preview.offline_sub",
                                   "未检测到 LyricIsland.exe 进程，点击「启动灵动岛」恢复实时联动");
                hero.badge = tr(locale, "cc.island.status.offline", "离线模式") + " · " +
                             (s.persistent.enabled && s.persistent.stripStyle == "pill_grouped"
                                  ? tr(locale, "cc.persistent.style_pill", "常驻药丸 A")
                                  : dockModeLabel(s.dockMode)) +
                             " · " + materialLabel(s.islandMaterial);
            }
            hero.active = state.live.expanded;
            yb.bindExisting(heroCard, std::move(hero));
        }
    }

    // 3. Group 1 — Basic Controls (single-column COUI grouped switch rows with 16px inset dividers)
    {
        YGNodeRef togglesCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(togglesCard, YGFlexDirectionColumn);
        setPadding(togglesCard, 0.0f, 50.0f, 0.0f, 6.0f);
        YGNodeStyleSetGap(togglesCard, YGGutterRow, 0.0f);
        {
            LayoutItem card{};
            card.id = "card_quick_toggles";
            card.kind = LayoutItemKind::BentoCard;
            card.title = tr(locale, "cc.island.card.basic_controls", "基础控制");
            card.subtitle = tr(locale, "cc.island.card.basic_controls_sub", "高频开关状态实时联动");
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(togglesCard, std::move(card));
        }
        addSwitch(togglesCard, "tile_island_visible", tr(locale, "cc.island.toggle.visible", "灵动岛显示"),
                  state.live.islandVisible ? tr(locale, "cc.island.toggle.visible_on", "当前已显示在桌面")
                                           : tr(locale, "cc.island.toggle.visible_off", "当前已隐藏"),
                  state.live.islandVisible);
        addSwitch(togglesCard, "tile_always_on_top", tr(locale, "cc.island.toggle.topmost", "窗口置顶"),
                  s.alwaysOnTop ? tr(locale, "cc.island.toggle.topmost_on", "始终置顶显示在应用上方")
                                : tr(locale, "cc.island.toggle.topmost_off", "保持普通窗口层级"),
                  s.alwaysOnTop);
        addSwitch(togglesCard, "tile_hide_fullscreen", tr(locale, "cc.island.toggle.fullscreen", "全屏避让"),
                  s.hideWhenFullscreen ? tr(locale, "cc.island.toggle.fullscreen_on", "进入全屏游戏或视频时自动隐藏")
                                       : tr(locale, "cc.island.toggle.fullscreen_off", "全屏时仍保持显示"),
                  s.hideWhenFullscreen);
        addSwitch(togglesCard, "tile_animation", tr(locale, "cc.island.toggle.animation", "弹簧物理动画"),
                  s.animation ? tr(locale, "cc.island.toggle.animation_on", "启用 8 轴弹簧形变动效")
                              : tr(locale, "cc.island.toggle.animation_off", "已关闭弹性形变动画"),
                  s.animation);
    }

    // 4. Group 2 — Dimensions & Geometry (single-column COUI SeekBars)
    {
        YGNodeRef dimCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(dimCard, YGFlexDirectionColumn);
        setPadding(dimCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(dimCard, YGGutterRow, 12.0f);
        {
            LayoutItem card{};
            card.id = "card_dimensions";
            card.kind = LayoutItemKind::BentoCard;
            card.title = tr(locale, "cc.island.card.dimensions", "尺寸与几何曲率");
            card.subtitle = tr(locale, "cc.island.card.dimensions_sub", "拖动滑块即时预览岛体形态变化");
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(dimCard, std::move(card));
        }
        addSlider(dimCard, "slider_opacity", tr(locale, "cc.island.slider.opacity", "岛体不透明度"), IconId::Opacity,
                  static_cast<float>(s.islandOpacity), 30.0f, 100.0f, std::to_string(s.islandOpacity) + "%");
        addSlider(dimCard, "slider_width", tr(locale, "cc.island.slider.width", "胶囊紧凑宽度"), IconId::Width,
                  static_cast<float>(s.compactWidth), 180.0f, 420.0f, std::to_string(s.compactWidth) + " px");
        addSlider(dimCard, "slider_radius", tr(locale, "cc.island.slider.radius", "胶囊圆角半径"), IconId::Radius,
                  static_cast<float>(s.capsuleCornerRadius), 8.0f, 32.0f,
                  std::to_string(s.capsuleCornerRadius) + " px");
        addSlider(dimCard, "slider_fontsize", tr(locale, "cc.island.slider.fontsize", "歌词字号大小"), IconId::FontSize,
                  static_cast<float>(s.fontSize), 11.0f, 20.0f, std::to_string(s.fontSize) + " pt");
    }

    // 5. Group 3 — Docking & Interaction
    {
        YGNodeRef dockCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(dockCard, YGFlexDirectionColumn);
        setPadding(dockCard, 16.0f, 52.0f, 16.0f, 12.0f);
        YGNodeStyleSetGap(dockCard, YGGutterRow, 0.0f);
        {
            LayoutItem card{};
            card.id = "card_dock_interaction";
            card.kind = LayoutItemKind::BentoCard;
            card.title = tr(locale, "cc.island.card.dock", "停靠与交互");
            card.subtitle = tr(locale, "cc.island.card.dock_sub", "停靠位置与展开收起触发策略");
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(dockCard, std::move(card));
        }
        {
            LayoutItem seg{};
            seg.id = "seg_dock_mode";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = tr(locale, "cc.island.dock_mode", "停靠模式");
            seg.selectedIndex = dockModeIndex(s.dockMode);
            seg.options = {tr(locale, "cc.island.dock.top", "顶部"), tr(locale, "cc.island.dock.side", "侧边"),
                           tr(locale, "cc.island.dock.taskbar", "任务栏")};
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(dockCard, std::move(seg));
            YGNodeStyleSetHeight(n, 58.0f);
            YGNodeStyleSetMargin(n, YGEdgeBottom, 8.0f);
        }
        addSwitch(dockCard, "sw_hover_expand", tr(locale, "cc.island.sw.hover_expand", "悬停自动展开"),
                  tr(locale, "cc.island.sw.hover_expand_sub", "鼠标移入胶囊时展开卡片"), s.hoverExpand);
        addSwitch(dockCard, "sw_click_expand", tr(locale, "cc.island.sw.click_expand", "点击任意处展开"),
                  tr(locale, "cc.island.sw.click_expand_sub", "单击岛体空白区域直接展开"), s.clickAnywhereExpand);
        addSwitch(dockCard, "sw_hide_paused", tr(locale, "cc.island.sw.hide_paused", "暂停时自动隐藏"),
                  tr(locale, "cc.island.sw.hide_paused_sub", "音乐暂停后自动收敛回待机态"), s.hideWhenPaused);
    }

    // 6. Group 4 — Persistent Mode Plan A (Pill-Capsule Grouped Bar)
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

        addSwitch(perCard, "sw_persistent_enabled", tr(locale, "cc.persistent.enabled", "启用常驻药丸胶囊长条"),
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
            YGNodeStyleSetHeight(n, 58.0f);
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
            YGNodeStyleSetHeight(n, 58.0f);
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
            YGNodeStyleSetHeight(n, 58.0f);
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

    // 8. Group 6 — Appearance, Monet & Frost Material (single-column grouped cards)
    appendThemeMonetCard(yb, contentCol, state, theme, false);
    appendMaterialFrostCard(yb, contentCol, state, theme, false);

    // 9. Group 7 — Multi-Monitor & Plugins (single-column grouped cards)
    appendMultiMonitorCard(yb, contentCol, state, theme);
    appendPluginCardsCard(yb, contentCol, state, theme);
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

} // namespace dotisle::cc::layout_detail
