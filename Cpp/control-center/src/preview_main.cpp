#include "cc/controller.h"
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
        const auto theme = makeTheme(state.themeMode);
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

    return 0;
}
