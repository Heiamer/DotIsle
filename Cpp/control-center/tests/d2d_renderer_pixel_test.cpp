#ifdef _WIN32

#include "cc/controller.h"
#include "cc/d2d_renderer.h"
#include "cc/runtime_bridge.h"
#include "cc/state.h"
#include "cc/theme.h"

#include <objbase.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

using namespace dotisle::cc;

int gFailures = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++gFailures;
    }
}

struct ComGuard {
    HRESULT hr = E_FAIL;
    ComGuard() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComGuard() {
        if (SUCCEEDED(hr)) {
            CoUninitialize();
        }
    }
};

struct RegionStats {
    std::size_t totalPixels = 0;
    std::size_t nonTransparentPixels = 0;
    std::size_t opaquePixels = 0;
    std::size_t whitePixels = 0;
    std::size_t blackPixels = 0;
    std::size_t nonBgPixels = 0;
    std::size_t distinctColorBuckets = 0;
};

int toByte(float c) noexcept {
    return static_cast<int>(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f));
}

Rect intersectRect(const Rect& a, const Rect& b) noexcept {
    const float x0 = std::max(a.x, b.x);
    const float y0 = std::max(a.y, b.y);
    const float x1 = std::min(a.right(), b.right());
    const float y1 = std::min(a.bottom(), b.bottom());
    if (x1 <= x0 || y1 <= y0) return Rect{};
    return Rect{x0, y0, x1 - x0, y1 - y0};
}

RegionStats analyzeRegion(const std::vector<std::uint8_t>& bgra, UINT width, UINT height, const Rect& dipRect,
                          const Color& bgColor, float dpi = 96.0f) {
    RegionStats stats{};
    if (width == 0 || height == 0 || bgra.size() < static_cast<std::size_t>(width) * height * 4u) {
        return stats;
    }
    const float scale = std::max(1.0f, dpi / 96.0f);
    const int x0 = std::clamp(static_cast<int>(std::floor(dipRect.x * scale)), 0, static_cast<int>(width));
    const int y0 = std::clamp(static_cast<int>(std::floor(dipRect.y * scale)), 0, static_cast<int>(height));
    const int x1 = std::clamp(static_cast<int>(std::ceil(dipRect.right() * scale)), 0, static_cast<int>(width));
    const int y1 = std::clamp(static_cast<int>(std::ceil(dipRect.bottom() * scale)), 0, static_cast<int>(height));
    if (x1 <= x0 || y1 <= y0) return stats;

    const int bgR = toByte(bgColor.r);
    const int bgG = toByte(bgColor.g);
    const int bgB = toByte(bgColor.b);

    std::unordered_set<std::uint32_t> buckets;
    buckets.reserve(256);

    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4u;
            const int b = bgra[idx + 0u];
            const int g = bgra[idx + 1u];
            const int r = bgra[idx + 2u];
            const int a = bgra[idx + 3u];

            ++stats.totalPixels;
            if (a > 0) ++stats.nonTransparentPixels;
            if (a >= 250) ++stats.opaquePixels;
            if (r >= 252 && g >= 252 && b >= 252) ++stats.whitePixels;
            if (r <= 3 && g <= 3 && b <= 3) ++stats.blackPixels;

            const int diff = std::abs(r - bgR) + std::abs(g - bgG) + std::abs(b - bgB);
            if (diff > 18) ++stats.nonBgPixels;

            const std::uint32_t bucket = (static_cast<std::uint32_t>(r >> 4) << 8u) |
                                         (static_cast<std::uint32_t>(g >> 4) << 4u) |
                                         static_cast<std::uint32_t>(b >> 4);
            buckets.insert(bucket);
        }
    }
    stats.distinctColorBuckets = buckets.size();
    return stats;
}

std::size_t countDiffPixelsInRegion(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, UINT width,
                                    UINT height, const Rect& dipRect, float dpi = 96.0f) {
    if (a.size() != b.size() || width == 0 || height == 0) return 0;
    const float scale = std::max(1.0f, dpi / 96.0f);
    const int x0 = std::clamp(static_cast<int>(std::floor(dipRect.x * scale)), 0, static_cast<int>(width));
    const int y0 = std::clamp(static_cast<int>(std::floor(dipRect.y * scale)), 0, static_cast<int>(height));
    const int x1 = std::clamp(static_cast<int>(std::ceil(dipRect.right() * scale)), 0, static_cast<int>(width));
    const int y1 = std::clamp(static_cast<int>(std::ceil(dipRect.bottom() * scale)), 0, static_cast<int>(height));
    std::size_t diffCount = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const std::size_t idx = (static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4u;
            const int d = std::abs(static_cast<int>(a[idx + 0u]) - static_cast<int>(b[idx + 0u])) +
                          std::abs(static_cast<int>(a[idx + 1u]) - static_cast<int>(b[idx + 1u])) +
                          std::abs(static_cast<int>(a[idx + 2u]) - static_cast<int>(b[idx + 2u]));
            if (d > 18) ++diffCount;
        }
    }
    return diffCount;
}

void verifyRenderedFrameNotBlank(const std::vector<std::uint8_t>& pixels, UINT w, UINT h, const LayoutTree& tree,
                                 const ThemeTokens& theme, float dpi, const char* label) {
    const Rect fullRect{0.0f, 0.0f, static_cast<float>(w) * 96.0f / dpi, static_cast<float>(h) * 96.0f / dpi};
    const RegionStats full = analyzeRegion(pixels, w, h, fullRect, theme.canvasBg, dpi);
    expect(full.totalPixels == static_cast<std::size_t>(w) * h, label);
    expect(full.opaquePixels == full.totalPixels, "rendered frame must not be transparent");
    expect(full.whitePixels < full.totalPixels, "rendered frame must not be solid white");
    expect(full.blackPixels < full.totalPixels, "rendered frame must not be solid black");
    expect(full.distinctColorBuckets >= 8u, "rendered frame must contain real multi-color UI content");
    expect(full.nonBgPixels > 10000u, "rendered frame must contain substantial non-background pixels");

    // Verify navigation rail has real nav items / active pill / icons / text rendered.
    const RegionStats nav = analyzeRegion(pixels, w, h, tree.navRailRect, theme.navRailBg, dpi);
    expect(nav.totalPixels > 1000u, "navRailRect must be non-empty");
    expect(nav.nonBgPixels > 500u, "navRailRect must contain rendered navigation items and text");
    expect(nav.distinctColorBuckets >= 4u, "navRailRect must have distinct nav colors (bg + pill + text/icons)");

    // Verify content viewport has real cards and text/controls drawn.
    const RegionStats content = analyzeRegion(pixels, w, h, tree.contentViewportRect, theme.canvasBg, dpi);
    expect(content.totalPixels > 10000u, "contentViewportRect must be non-empty");
    expect(content.nonBgPixels > 5000u, "contentViewportRect must contain rendered cards and controls");
    expect(content.distinctColorBuckets >= 6u, "contentViewportRect must contain varied card/text/accent pixels");

    // Verify individual visible cards/controls inside the content viewport contain drawn foreground content.
    std::size_t visibleItemsWithPixels = 0;
    for (const auto& item : tree.items) {
        if (!item.scrollable) continue;
        const Rect vis = intersectRect(item.rect, tree.contentViewportRect);
        if (vis.w < 40.0f || vis.h < 24.0f) continue;
        const RegionStats itemStats = analyzeRegion(pixels, w, h, vis, theme.canvasBg, dpi);
        if (itemStats.nonBgPixels > 80u && itemStats.distinctColorBuckets >= 2u) {
            ++visibleItemsWithPixels;
        }
    }
    expect(visibleItemsWithPixels >= 3u, "at least 3 visible scrollable cards/controls must render real pixels");
}

void testDefaultPageLightAndDarkRender() {
    ControlCenterState state{};
    Controller controller(state);
    controller.setViewport(1200.0f, 780.0f);

    D2DRenderer renderer;
    expect(renderer.initializeOffscreen(1200u, 780u, 96.0f), "D2DRenderer::initializeOffscreen(1200x780) must succeed");

    // Light theme default page
    const LayoutTree& lightTree = controller.cachedLayout();
    const ThemeTokens& lightTheme = controller.cachedTheme();
    renderer.render(state, lightTree, lightTheme, &controller.motionEngine());

    std::vector<std::uint8_t> lightPixels;
    UINT w = 0;
    UINT h = 0;
    expect(renderer.readbackBgra(lightPixels, w, h), "readbackBgra(Light) must succeed");
    expect(w == 1200u && h == 780u, "Light readback dimensions must be 1200x780");
    verifyRenderedFrameNotBlank(lightPixels, w, h, lightTree, lightTheme, 96.0f, "default Light page");

    // Dark theme default page
    state.themeMode = ThemeMode::Dark;
    controller.markLayoutDirty();
    const LayoutTree& darkTree = controller.cachedLayout();
    const ThemeTokens& darkTheme = controller.cachedTheme();
    renderer.render(state, darkTree, darkTheme, &controller.motionEngine());

    std::vector<std::uint8_t> darkPixels;
    UINT dw = 0;
    UINT dh = 0;
    expect(renderer.readbackBgra(darkPixels, dw, dh), "readbackBgra(Dark) must succeed");
    expect(dw == 1200u && dh == 780u, "Dark readback dimensions must be 1200x780");
    verifyRenderedFrameNotBlank(darkPixels, dw, dh, darkTree, darkTheme, 96.0f, "default Dark page");

    const std::size_t themeDiff =
        countDiffPixelsInRegion(lightPixels, darkPixels, w, h, Rect{0.0f, 0.0f, 1200.0f, 780.0f}, 96.0f);
    expect(themeDiff > 200000u, "switching Light -> Dark theme must visibly update rendered pixels");
}

void testWarmWakeFirstFrameRender() {
    const auto tempDir =
        std::filesystem::temp_directory_path() /
        ("dotisle-cc-warm-pixel-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::create_directories(tempDir, ec);
    struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code rmEc;
            std::filesystem::remove_all(dir, rmEc);
        }
    } cleanup{tempDir};

    auto runWarmCase = [&](const std::vector<std::string>& args, PageId expectedPage, const char* label) {
        const ControlCenterLaunchOptions opts = parseControlCenterArgs(args);
        expect(opts.warm, "parseControlCenterArgs must recognize --warm");

        ControlCenterState state{};
        RuntimeBridge bridge(
            state,
            [](std::string_view /*cmd*/, const JsonValue& /*val*/) {
                IpcResponse resp{};
                resp.ok = false;
                resp.error = "offline";
                return resp;
            },
            tempDir, PlatformOps{});
        Controller controller(state, bridge.makeCallbacks());

        // Exact WinApp::run() --warm startup sequence: bootstrap offline, compute initial DPI size,
        // initialize renderer, and do NOT render while hidden in warm-standby.
        bridge.bootstrap(false, opts.initialPage);
        expect(state.activePage == expectedPage, "warm bootstrap must resolve expected initial page");

        const InitialWindowSizePx winPx = computeInitialWindowClientSizePx(96.0f, 1920, 1080);
        const UINT cw = static_cast<UINT>(std::max(1, winPx.width));
        const UINT ch = static_cast<UINT>(std::max(1, winPx.height));
        controller.setViewport(static_cast<float>(cw), static_cast<float>(ch));

        D2DRenderer renderer;
        expect(renderer.initializeOffscreen(cw, ch, 96.0f), "warm D2DRenderer::initializeOffscreen must succeed");

        // Exact WinApp::showAndActivateWindow() wake sequence: markLayoutDirty + resize + first redraw().
        expect(controller.motionEngine().pageTransition().currentOpacity >= 0.99f,
               "warm wake first frame must start with opaque page transition");
        controller.markLayoutDirty();
        expect(renderer.resize(cw, ch, 96.0f), "warm wake resize must succeed");

        const LayoutTree& tree = controller.cachedLayout();
        const ThemeTokens& theme = controller.cachedTheme();
        renderer.render(state, tree, theme, &controller.motionEngine());

        std::vector<std::uint8_t> pixels;
        UINT rw = 0;
        UINT rh = 0;
        expect(renderer.readbackBgra(pixels, rw, rh), "warm wake first frame readback must succeed");
        expect(rw == cw && rh == ch, "warm wake readback dimensions must match window client size");
        verifyRenderedFrameNotBlank(pixels, rw, rh, tree, theme, 96.0f, label);
    };

    runWarmCase({"--warm"}, PageId::Island, "--warm default page first frame");
    runWarmCase({"--warm", "--page", "appearance"}, PageId::Appearance, "--warm --page appearance first frame");
}

void testViewportClippingBeforeAndAfterScroll() {
    ControlCenterState state{};
    Controller controller(state);
    controller.setViewport(1200.0f, 780.0f);

    D2DRenderer renderer;
    expect(renderer.initializeOffscreen(1200u, 780u, 96.0f), "scroll test initializeOffscreen must succeed");

    // 1. Before scroll (scrollOffsetY == 0)
    const LayoutTree& treeBefore = controller.cachedLayout();
    const ThemeTokens& theme = controller.cachedTheme();
    expect(state.maxScrollY > 40.0f, "default page must be scrollable at 1200x780");
    renderer.render(state, treeBefore, theme, &controller.motionEngine());

    std::vector<std::uint8_t> beforePixels;
    UINT w = 0;
    UINT h = 0;
    expect(renderer.readbackBgra(beforePixels, w, h), "before-scroll readback must succeed");
    verifyRenderedFrameNotBlank(beforePixels, w, h, treeBefore, theme, 96.0f, "before-scroll frame");

    // 2. Scroll down significantly and verify visible items are not clipped empty
    const float scrollDelta = std::min(state.maxScrollY, 360.0f);
    expect(controller.onWheel(scrollDelta), "onWheel(scrollDelta) must scroll content");
    expect(state.scrollOffsetY > 30.0f, "scrollOffsetY must advance after scrolling down");

    const LayoutTree& treeAfter = controller.cachedLayout();
    renderer.render(state, treeAfter, theme, &controller.motionEngine());

    std::vector<std::uint8_t> afterPixels;
    UINT aw = 0;
    UINT ah = 0;
    expect(renderer.readbackBgra(afterPixels, aw, ah), "after-scroll readback must succeed");
    verifyRenderedFrameNotBlank(afterPixels, aw, ah, treeAfter, theme, 96.0f, "after-scroll frame");

    const std::size_t viewportDiff =
        countDiffPixelsInRegion(beforePixels, afterPixels, w, h, treeAfter.contentViewportRect, 96.0f);
    expect(viewportDiff > 15000u, "scrolling must visibly move rendered content inside contentViewportRect");

    // Verify every visible card/control item intersecting contentViewportRect is actually drawn (not clipped blank)
    auto isVisibleSurfaceItem = [](LayoutItemKind kind) noexcept {
        switch (kind) {
        case LayoutItemKind::HeroPreviewCard:
        case LayoutItemKind::BentoCard:
        case LayoutItemKind::SwitchRow:
        case LayoutItemKind::QuickToggleTile:
        case LayoutItemKind::StatusMiniCard:
        case LayoutItemKind::ThickSlider:
        case LayoutItemKind::JumpCard:
        case LayoutItemKind::CompactPreviewStrip:
        case LayoutItemKind::SegmentedControl:
            return true;
        default:
            return false;
        }
    };
    std::size_t checkedVisibleAfterScroll = 0;
    std::size_t drawnVisibleAfterScroll = 0;
    for (const auto& item : treeAfter.items) {
        if (!item.scrollable || !isVisibleSurfaceItem(item.kind)) continue;
        const Rect vis = intersectRect(item.rect, treeAfter.contentViewportRect);
        if (vis.w < 60.0f || vis.h < 28.0f) continue;
        ++checkedVisibleAfterScroll;
        const RegionStats st = analyzeRegion(afterPixels, aw, ah, vis, theme.canvasBg, 96.0f);
        if (st.nonBgPixels > 40u) {
            ++drawnVisibleAfterScroll;
        }
    }
    expect(checkedVisibleAfterScroll >= 2u, "after scroll must have >= 2 visible scrollable card/control items");
    expect(drawnVisibleAfterScroll == checkedVisibleAfterScroll,
           "viewport clipping after scroll must not clip any visible scrollable item to blank");

    // 3. Scroll back to top and verify top frame renders cleanly again
    expect(controller.onWheel(-scrollDelta), "onWheel(-scrollDelta) must scroll back to top");
    expect(state.scrollOffsetY <= 1.0f, "scrollOffsetY must return to top");
    const LayoutTree& treeTop = controller.cachedLayout();
    renderer.render(state, treeTop, theme, &controller.motionEngine());

    std::vector<std::uint8_t> topPixels;
    UINT tw = 0;
    UINT th = 0;
    expect(renderer.readbackBgra(topPixels, tw, th), "scroll-back-to-top readback must succeed");
    verifyRenderedFrameNotBlank(topPixels, tw, th, treeTop, theme, 96.0f, "scroll-back-to-top frame");
}

void testRealHwndSwapChainSmoke() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"DotIsleCcD2dPixelTestWindow";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"DotIsle D2D Smoke", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                CW_USEDEFAULT, 800, 600, nullptr, nullptr, wc.hInstance, nullptr);
    expect(hwnd != nullptr, "CreateWindowExW(exStyle=0) must succeed");
    if (!hwnd) return;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    const UINT cw = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT ch = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));

    ControlCenterState state{};
    Controller controller(state);
    controller.setViewport(static_cast<float>(cw), static_cast<float>(ch));

    D2DRenderer renderer;
    expect(renderer.initialize(hwnd, cw, ch, 96.0f),
           "D2DRenderer::initialize(HWND) with CreateSwapChainForHwnd must succeed");
    renderer.render(state, controller.cachedLayout(), controller.cachedTheme(), &controller.motionEngine());

    expect(renderer.resize(1024u, 700u, 96.0f), "D2DRenderer::resize(HWND) must succeed");
    controller.setViewport(1024.0f, 700.0f);
    renderer.render(state, controller.cachedLayout(), controller.cachedTheme(), &controller.motionEngine());

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}

} // namespace

int main() {
    ComGuard com;
    testDefaultPageLightAndDarkRender();
    testWarmWakeFirstFrameRender();
    testViewportClippingBeforeAndAfterScroll();
    testRealHwndSwapChainSmoke();

    if (gFailures == 0) {
        std::puts("[PASS] Control Center Windows D2D/WARP pixel & viewport clipping regression tests passed.");
        return 0;
    }
    std::fprintf(stderr, "[SUMMARY] %d Control Center D2D pixel test failure(s).\n", gFailures);
    return 1;
}

#else

int main() {
    return 0;
}

#endif // _WIN32
