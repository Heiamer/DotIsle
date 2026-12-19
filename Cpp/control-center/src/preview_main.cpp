#include "cc/controller.h"
#include "cc/appearance_model.h"
#include "cc/preview_svg.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    using namespace dotisle::cc;

    std::string outDir = "/tmp";
    std::string fontDirUri;
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--out-dir") outDir = argv[++i];
        else if (arg == "--font-dir-uri") fontDirUri = argv[++i];
    }

    std::filesystem::create_directories(outDir);

    auto writePreview = [&](const std::string& filename, const ControlCenterState& state) {
        const auto& s = state.store.settings();
        const auto theme = (s.controlCenterMonetEnabled && s.islandColorSource == "Custom")
                               ? makeThemeWithAccent(state.themeMode,
                                                     parseHexColor(s.islandDynamicSeedColor, 0x1668E8u),
                                                     s.dynamicColorHighContrast)
                               : makeTheme(state.themeMode);
        const auto tree = computeLayout(state, theme);
        const auto svg = renderControlCenterSvg(state, tree, theme, fontDirUri);
        const auto outPath = std::filesystem::path(outDir) / filename;
        std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
        ofs << svg;
        ofs.close();
        std::cout << "Generated " << outPath.string()
                  << " (" << tree.viewportWidth << "x" << tree.viewportHeight
                  << ", items=" << tree.items.size()
                  << ", contentH=" << tree.contentTotalHeight << ")\n";
    };

    // 1. Overview (Light Theme) — live connected state, expanded hero preview option
    {
        ControlCenterState st{};
        st.activePage = PageId::Overview;
        st.themeMode = ThemeMode::Light;
        st.live.connected = true;
        st.live.expanded = false;
        st.live.title = "Afterglow";
        st.live.artist = "DotIsle Studio";
        st.live.currentLine = "晚风经过海岸 · 轻落桌面之上";
        st.store.settings().islandOpacity = 86;
        st.store.settings().compactWidth = 286;
        st.store.settings().capsuleCornerRadius = 22;
        st.store.settings().hideWhenFullscreen = false;
        writePreview("preview-overview-light.svg", st);
    }

    // 2. Overview (Dark Theme) — live expanded Dynamic Island music card
    {
        ControlCenterState st{};
        st.activePage = PageId::Overview;
        st.themeMode = ThemeMode::Dark;
        st.live.connected = true;
        st.live.expanded = true;
        st.live.title = "Nightfall Reverie";
        st.live.artist = "DotIsle Acoustics";
        st.live.currentLine = "星光落入海面，旋律在夜色中延展";
        st.store.settings().islandOpacity = 96;
        st.store.settings().compactWidth = 310;
        st.store.settings().capsuleCornerRadius = 24;
        writePreview("preview-overview-dark.svg", st);
    }

    // 3. Core Island Settings (Light Theme)
    {
        ControlCenterState st{};
        st.activePage = PageId::IslandCore;
        st.themeMode = ThemeMode::Light;
        st.live.connected = true;
        st.live.title = "Afterglow";
        st.live.artist = "DotIsle Studio";
        st.store.settings().islandOpacity = 92;
        st.store.settings().compactWidth = 286;
        st.store.settings().capsuleCornerRadius = 22;
        st.store.settings().fontSize = 15;
        st.store.settings().hoverExpand = true;
        writePreview("preview-island-core-light.svg", st);
    }

    // 4. Desktop Widgets (Light Theme) — Phase 2 Bento showcase
    {
        ControlCenterState st{};
        st.activePage = PageId::Widgets;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 980.0f;
        st.live.connected = true;
        st.live.displays = {
            {"DISPLAY1", R"(\\.\DISPLAY1)", "主显示器 · 4K", true},
            {"DISPLAY2", R"(\\.\DISPLAY2)", "副屏 · 2K", false},
        };
        st.store.settings().widgetSystemEnabled = true;
        st.store.settings().desktopWidgets = {
            {"w-music-1", "music", "medium", "solidLight", 0.86, 1.25, 36, 40, "", false, false, "", 0, JsonValue::object()},
            {"w-clock-1", "clock", "small", "solidDark", 1.00, 1.25, 1680, 40, "", false, true, "", 0, JsonValue::object()},
            {"w-system-1", "system", "medium", "solidLight", 0.84, 1.15, 36, 260, "DISPLAY2", false, false, "", 0, JsonValue::object()},
            {"w-weather-1", "weather", "medium", "solidLight", 0.88, 1.20, 1460, 260, "", true, false, "", 0, JsonValue::object()},
        };
        st.selectedWidgetId = "w-music-1";
        st.widgetCategory = WidgetCategory::All;
        writePreview("preview-widgets-light.svg", st);
    }

    // 5. Desktop Widgets (Dark Theme) — Phase 2 Bento showcase
    {
        ControlCenterState st{};
        st.activePage = PageId::Widgets;
        st.themeMode = ThemeMode::Dark;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 980.0f;
        st.live.connected = true;
        st.live.displays = {
            {"DISPLAY1", R"(\\.\DISPLAY1)", "主显示器 · 4K", true},
            {"DISPLAY2", R"(\\.\DISPLAY2)", "副屏 · 2K", false},
        };
        st.store.settings().widgetSystemEnabled = true;
        st.store.settings().desktopWidgets = {
            {"w-music-1", "music", "medium", "solidDark", 0.86, 1.25, 36, 40, "", false, false, "", 0, JsonValue::object()},
            {"w-clock-1", "clock", "small", "solidDark", 1.00, 1.25, 1680, 40, "", false, true, "", 0, JsonValue::object()},
            {"w-system-1", "system", "medium", "solidDark", 0.84, 1.15, 480, 260, "DISPLAY2", false, false, "", 0, JsonValue::object()},
            {"w-weather-1", "weather", "medium", "solidLight", 0.88, 1.20, 1460, 260, "", true, false, "", 0, JsonValue::object()},
        };
        st.selectedWidgetId = "w-system-1";
        st.widgetCategory = WidgetCategory::SystemMonitor;
        writePreview("preview-widgets-dark.svg", st);
    }

    // 6. Appearance & Themes (Light Theme) — Phase 3 Bento showcase
    {
        ControlCenterState st{};
        st.activePage = PageId::Appearance;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1540.0f;
        st.live.connected = true;
        st.live.expanded = true;
        st.live.title = "Afterglow";
        st.live.artist = "DotIsle Studio";
        st.live.currentLine = "晚风经过海岸 · 轻落桌面之上";
        auto& s = st.store.settings();
        s.settingsTheme = "Light";
        s.islandColorSource = "Content";
        s.islandDynamicSeedColor = "#2563EB";
        s.controlCenterMonetEnabled = true;
        s.expandedMonetEnabled = true;
        s.coverBackground = true;
        s.lyricColorFromCover = true;
        s.islandMaterial = "SmokedCrystal";
        s.islandOpacity = 86;
        s.acrylicCardFrost = 46;
        s.acrylicCardOpacity = 62;
        s.capsuleCornerRadius = 22;
        s.expandedCornerRadius = 30;
        s.expandedCoverOverlay = true;
        s.musicGlowEnabled = true;
        s.fontSize = 15;
        s.islandFontFamily = "";
        writePreview("preview-appearance-light.svg", st);
    }

    // 7. Appearance & Themes (Dark Theme) — Phase 3 Bento showcase with Monet custom seed
    {
        ControlCenterState st{};
        st.activePage = PageId::Appearance;
        st.themeMode = ThemeMode::Dark;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1540.0f;
        st.live.connected = true;
        st.live.expanded = true;
        st.live.title = "Nightfall Reverie";
        st.live.artist = "DotIsle Acoustics";
        st.live.currentLine = "星光落入海面，旋律在夜色中延展";
        auto& s = st.store.settings();
        s.settingsTheme = "Dark";
        s.islandColorSource = "Custom";
        s.islandDynamicSeedColor = "#10B981";
        s.controlCenterCustomColor = "#10B981";
        s.controlCenterMonetEnabled = true;
        s.expandedMonetEnabled = true;
        s.coverBackground = true;
        s.lyricColorFromCover = true;
        s.islandMaterial = "AcrylicClassic";
        s.islandOpacity = 92;
        s.acrylicCardFrost = 58;
        s.acrylicCardOpacity = 68;
        s.capsuleCornerRadius = 24;
        s.expandedCornerRadius = 32;
        s.expandedCoverOverlay = true;
        s.musicGlowEnabled = true;
        s.fontSize = 15;
        s.islandFontFamily = "LXGW WenKai";
        writePreview("preview-appearance-dark.svg", st);
    }

    return 0;
}
