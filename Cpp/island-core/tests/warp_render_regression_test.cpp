#include "warp_pixel_check.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _WIN32
#include "renderer.h"
#include <objbase.h>
#include <windows.h>
#endif

namespace wp = island::warp_pixel;

namespace {

int g_passed = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, line, expr);
        std::fflush(stderr);
        std::abort();
    }
}

#define CHECK(expr) checkImpl((expr), #expr, __LINE__)

void testPortablePixelEvaluator() {
    // 1. All-zero blank buffer must fail nonBlank / hasOpaqueCore / hasColorDetail
    {
        const uint32_t w = 120, h = 60;
        std::vector<uint8_t> blank(static_cast<std::size_t>(w) * h * 4u, 0u);
        const auto res = wp::evaluateRenderedSurface(blank, w, h, wp::PixelRegion{20, 10, 80, 40}, 64u);
        CHECK(!res.nonBlank);
        CHECK(!res.hasOpaqueCore);
        CHECK(!res.hasColorDetail);
        CHECK(res.cornersTransparent);
    }

    // 2. Non-zero RGB with alpha == 0 must still be treated as blank
    {
        const uint32_t w = 64, h = 64;
        std::vector<uint8_t> transparent(static_cast<std::size_t>(w) * h * 4u, 0u);
        for (std::size_t i = 0; i < transparent.size(); i += 4u) {
            transparent[i + 0] = 200u;
            transparent[i + 1] = 180u;
            transparent[i + 2] = 160u;
            transparent[i + 3] = 0u;
        }
        const auto res = wp::evaluateRenderedSurface(transparent, w, h, wp::PixelRegion{8, 8, 48, 48}, 32u);
        CHECK(!res.nonBlank);
        CHECK(!res.hasOpaqueCore);
        CHECK(!res.hasColorDetail);
    }

    // 3. Valid centered opaque capsule with color detail and transparent corners passes
    {
        const uint32_t w = 160, h = 80;
        std::vector<uint8_t> buf(static_cast<std::size_t>(w) * h * 4u, 0u);
        for (uint32_t y = 16; y < 64; ++y) {
            for (uint32_t x = 24; x < 136; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4u;
                buf[idx + 0] = static_cast<uint8_t>(40u + (x % 90u));
                buf[idx + 1] = static_cast<uint8_t>(60u + (y % 60u));
                buf[idx + 2] = static_cast<uint8_t>(90u + ((x + y) % 80u));
                buf[idx + 3] = 240u;
            }
        }
        const auto res = wp::evaluateRenderedSurface(buf, w, h, wp::PixelRegion{24, 16, 112, 48}, 64u);
        CHECK(res.nonBlank);
        CHECK(res.hasOpaqueCore);
        CHECK(res.hasColorDetail);
        CHECK(res.cornersTransparent);
        CHECK(res.focus.lumaVariance > 1.0);
    }

    // 4. Opaque corner must fail cornersTransparent
    {
        const uint32_t w = 64, h = 64;
        std::vector<uint8_t> buf(static_cast<std::size_t>(w) * h * 4u, 255u);
        const auto res = wp::evaluateRenderedSurface(buf, w, h, wp::PixelRegion{8, 8, 48, 48}, 32u);
        CHECK(res.nonBlank);
        CHECK(!res.cornersTransparent);
    }

    // 5. DPI physical pixel expectations for 96 / 144 / 192
    CHECK(wp::expectedPhysicalPixels(840.f, 96u) == 840u);
    CHECK(wp::expectedPhysicalPixels(260.f, 96u) == 260u);
    CHECK(wp::expectedPhysicalPixels(840.f, 144u) == 1260u);
    CHECK(wp::expectedPhysicalPixels(260.f, 144u) == 390u);
    CHECK(wp::expectedPhysicalPixels(840.f, 192u) == 1680u);
    CHECK(wp::expectedPhysicalPixels(260.f, 192u) == 520u);
    ++g_passed;
}

#ifdef _WIN32

struct ComScope {
    HRESULT hr = E_FAIL;
    ComScope() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

std::shared_ptr<island::Activity> makeActivityForCard(island::Card card, const std::wstring& dockMode) {
    auto act = std::make_shared<island::Activity>();
    act->card = card;
    act->dockMode = dockMode;
    act->enabled = true;
    act->running = true;
    act->animation = true;
    act->classicMaterial = L"SmokedCrystal";
    act->islandMaterial = L"SmokedCrystal";
    act->miniMaterial = L"SmokedCrystal";
    act->popupMaterial = L"SmokedCrystal";
    act->seedColor = 0x5BA8FFu;
    act->lyricColor = 0xDDF6FFu;
    act->expandedTextColor = 0xFFFFFFu;
    act->expandedComponentColor = 0xA9E6CDu;

    if (dockMode == L"Taskbar") {
        act->taskbar.enabled = true;
        act->taskbar.alwaysShow = true;
        act->taskbar.showPlayerBadge = true;
    } else if (dockMode == L"Side") {
        act->sideDock.edge = L"Left";
        act->sideDock.yRatio = 0.45;
    }

    switch (card) {
        case island::Card::music:
            act->id = L"music";
            act->title = L"Nocturne";
            act->detail = L"Jay Chou";
            act->primary = L"Playing lyrics line one";
            act->secondary = L"Translation line two";
            act->progress = 0.42f;
            break;
        case island::Card::timer:
            act->id = L"timer-1";
            act->title = L"Focus Session";
            act->detail = L"Round 1 / 4";
            act->value = L"24:30";
            act->progress = 0.38f;
            break;
        case island::Card::todo:
            act->id = L"todo";
            act->title = L"Today Tasks";
            act->detail = L"2 remaining";
            act->todoDoneCount = 1;
            act->todoTotalCount = 3;
            act->todoRows = {
                {L"t1", L"Verify WARP render pipeline", L"14:00"},
                {L"t2", L"Run IPC parity contract suite", L"16:30"},
            };
            break;
        case island::Card::clock:
            act->id = L"clock";
            act->title = L"12:34";
            act->detail = L"Dec 25 Thu";
            act->residentClock = L"12:34";
            act->residentDate = L"12/25";
            act->residentCpu = 28;
            act->residentMem = 54;
            break;
        case island::Card::notice:
            act->id = L"notice-1";
            act->title = L"Build Succeeded";
            act->detail = L"All regression checks passed";
            act->displayProgress = 0.75f;
            break;
        case island::Card::quota:
            act->id = L"quota";
            act->title = L"AI Quota";
            act->detail = L"2 active sources";
            act->quotaRows = {
                {L"codex", L"Codex Pro", L"OK", L"5h 42%", 42.f, 68.f, 42.f},
                {L"claude", L"Claude Team", L"OK", L"5h 21%", 21.f, 35.f, 21.f},
            };
            break;
        case island::Card::calendar:
            act->id = L"calendar-1";
            act->title = L"Architecture Review";
            act->detail = L"Core rendering and IPC sync";
            act->calendarRange = L"14:00 - 15:00";
            act->calendarLocation = L"Room A";
            act->calendarOngoing = true;
            break;
        case island::Card::extension:
            act->id = L"ext-demo";
            act->title = L"Extension Card";
            act->detail = L"Plugin status active";
            act->blocks = {
                {L"text", L"Pipeline healthy", L"Status", 0.f},
                {L"progress", L"78%", L"Completion", 0.78f},
            };
            act->buttons = {
                {L"refresh", L"Refresh", true},
                {L"open", L"Open", true},
            };
            break;
    }
    return act;
}

island::Frame makeFrameForMode(const std::shared_ptr<island::Activity>& act,
                               const std::wstring& dockMode,
                               wp::PixelRegion& outFocusDip) {
    island::Frame frame{};
    frame.activity = act;
    frame.playing = true;
    frame.progress = 0.42f;
    frame.duration = 216.f;
    frame.age = 0.5f;

    if (act->card == island::Card::music) {
        auto live = std::make_shared<island::Playback>();
        live->title = act->title;
        live->artist = act->detail;
        live->line = act->primary;
        live->translation = act->secondary;
        live->playing = true;
        live->ready = true;
        live->duration = 216.0;
        live->position = 90.0;
        frame.live = live;
    }

    if (dockMode == L"Side") {
        frame.sideDock = true;
        frame.sideRight = false;
        frame.sideExpanded = true;
        frame.sideExpandMix = 1.f;
        frame.sideCapsule = {0.f, 46.f, 36.f, 168.f};
        frame.sideCard = {12.f, 40.f, 360.f, 160.f};
        frame.sideMorphBox = frame.sideCard;
        frame.sideMorphRadius = 24.f;
        frame.width = 360.f;
        frame.height = 160.f;
        frame.radius = 24.f;
        outFocusDip = wp::PixelRegion{12u, 40u, 360u, 160u};
    } else if (dockMode == L"Taskbar") {
        frame.taskbar = true;
        frame.taskbarExpanded = true;
        frame.taskbarCapsule = {260.f, 212.f, 320.f, 40.f};
        frame.taskbarCard = {220.f, 40.f, 400.f, 160.f};
        frame.width = 400.f;
        frame.height = 160.f;
        frame.radius = 24.f;
        outFocusDip = wp::PixelRegion{220u, 40u, 400u, 212u};
    } else {
        frame.width = 400.f;
        frame.height = 148.f;
        frame.radius = 28.f;
        frame.posY = island::top;
        frame.classicAlpha = 1.f;
        frame.cardAlpha = 1.f;
        const uint32_t leftDip = static_cast<uint32_t>((island::canvasWidth - frame.width) * 0.5f);
        outFocusDip = wp::PixelRegion{leftDip, static_cast<uint32_t>(island::top), 400u, 148u};
    }
    return frame;
}

wp::PixelRegion scaleFocusRegion(wp::PixelRegion dip, UINT dpi, UINT surfaceW, UINT surfaceH) {
    const double scale = static_cast<double>(dpi) / 96.0;
    const uint32_t x = static_cast<uint32_t>(std::floor(dip.x * scale));
    const uint32_t y = static_cast<uint32_t>(std::floor(dip.y * scale));
    const uint32_t w = static_cast<uint32_t>(std::ceil(dip.width * scale));
    const uint32_t h = static_cast<uint32_t>(std::ceil(dip.height * scale));
    wp::PixelRegion out{};
    out.x = x < surfaceW ? x : 0u;
    out.y = y < surfaceH ? y : 0u;
    out.width = (out.x + w <= surfaceW) ? w : (surfaceW - out.x);
    out.height = (out.y + h <= surfaceH) ? h : (surfaceH - out.y);
    return out;
}

void testWarpOffscreenCardAndDockMatrix() {
    const island::Card cards[] = {
        island::Card::music,
        island::Card::timer,
        island::Card::todo,
        island::Card::clock,
        island::Card::notice,
        island::Card::quota,
        island::Card::calendar,
        island::Card::extension,
    };
    const std::wstring dockModes[] = {L"Top", L"Side", L"Taskbar"};

    island::Renderer renderer;
    for (island::Card card : cards) {
        for (const auto& dockMode : dockModes) {
            auto act = makeActivityForCard(card, dockMode);
            wp::PixelRegion focusDip{};
            auto frame = makeFrameForMode(act, dockMode, focusDip);

            const auto pixels = renderer.renderOffscreenWarp(frame, 96u, island::canvasWidth, island::canvasHeight);
            CHECK(pixels.usingWarp);
            CHECK(pixels.width == wp::expectedPhysicalPixels(island::canvasWidth, 96u));
            CHECK(pixels.height == wp::expectedPhysicalPixels(island::canvasHeight, 96u));
            CHECK(pixels.bgra.size() == static_cast<std::size_t>(pixels.width) * pixels.height * 4u);

            const auto focusPx = scaleFocusRegion(focusDip, 96u, pixels.width, pixels.height);
            const auto checkRes = wp::evaluateRenderedSurface(pixels.bgra, pixels.width, pixels.height, focusPx, 64u);
            if (!checkRes.nonBlank || !checkRes.hasOpaqueCore || !checkRes.hasColorDetail) {
                std::fprintf(stderr,
                             "WARP card=%d dock=%ls failed: nonBlank=%d core=%d color=%d fullNonTrans=%llu focusNonTrans=%llu maxA=%u maxCh=%u\n",
                             static_cast<int>(card),
                             dockMode.c_str(),
                             checkRes.nonBlank ? 1 : 0,
                             checkRes.hasOpaqueCore ? 1 : 0,
                             checkRes.hasColorDetail ? 1 : 0,
                             static_cast<unsigned long long>(checkRes.full.nonTransparentPixels),
                             static_cast<unsigned long long>(checkRes.focus.nonTransparentPixels),
                             static_cast<unsigned>(checkRes.focus.maxAlpha),
                             static_cast<unsigned>(checkRes.focus.maxChannel));
            }
            CHECK(checkRes.nonBlank);
            CHECK(checkRes.hasOpaqueCore);
            CHECK(checkRes.hasColorDetail);
            CHECK(checkRes.cornersTransparent);
        }
    }

    std::vector<std::vector<uint8_t>> cardFrames;
    for (island::Card card : cards) {
        auto act = makeActivityForCard(card, L"Top");
        wp::PixelRegion focusDip{};
        auto frame = makeFrameForMode(act, L"Top", focusDip);
        const auto pixels = renderer.renderOffscreenWarp(frame, 96u, island::canvasWidth, island::canvasHeight);
        CHECK(pixels.usingWarp);
        cardFrames.push_back(pixels.bgra);
    }
    for (std::size_t i = 0; i < cardFrames.size(); ++i) {
        for (std::size_t j = i + 1; j < cardFrames.size(); ++j) {
            CHECK(cardFrames[i] != cardFrames[j]);
        }
    }
    ++g_passed;
}

void testWarpOffscreenDpiMatrix() {
    const UINT dpis[] = {96u, 144u, 192u};
    const std::wstring dockModes[] = {L"Top", L"Side", L"Taskbar"};

    island::Renderer renderer;
    for (UINT dpi : dpis) {
        for (const auto& dockMode : dockModes) {
            auto act = makeActivityForCard(island::Card::music, dockMode);
            wp::PixelRegion focusDip{};
            auto frame = makeFrameForMode(act, dockMode, focusDip);

            const auto pixels = renderer.renderOffscreenWarp(frame, dpi, island::canvasWidth, island::canvasHeight);
            CHECK(pixels.usingWarp);
            CHECK(pixels.width == wp::expectedPhysicalPixels(island::canvasWidth, dpi));
            CHECK(pixels.height == wp::expectedPhysicalPixels(island::canvasHeight, dpi));

            const auto focusPx = scaleFocusRegion(focusDip, dpi, pixels.width, pixels.height);
            const auto checkRes = wp::evaluateRenderedSurface(pixels.bgra, pixels.width, pixels.height, focusPx, 64u);
            CHECK(checkRes.nonBlank);
            CHECK(checkRes.hasOpaqueCore);
            CHECK(checkRes.hasColorDetail);
            CHECK(checkRes.cornersTransparent);
        }
    }
    ++g_passed;
}

void testRealHandleLeakRegression() {
    auto act = makeActivityForCard(island::Card::music, L"Top");
    wp::PixelRegion focusDip{};
    auto frame = makeFrameForMode(act, L"Top", focusDip);

    auto runCycle = [&](UINT dpi) {
        HWND hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            L"STATIC",
            L"DotIsleWarpLeakHost",
            WS_POPUP,
            -32000, -32000, 320, 120,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        CHECK(hwnd != nullptr);

        {
            island::Renderer renderer;
            // Exercise offscreen WARP render + real HWND Resume/Draw/Pause/Suspend/Reset lifecycle
            const auto offscreen = renderer.renderOffscreenWarp(frame, dpi, island::canvasWidth, island::canvasHeight);
            CHECK(offscreen.usingWarp);
            CHECK(!offscreen.bgra.empty());

            renderer.ResumeRendererWarp(hwnd, dpi, island::canvasWidth, island::canvasHeight);
            CHECK(renderer.active());
            CHECK(renderer.draw(frame));
            renderer.PauseRenderer();
            renderer.draw(frame);
            renderer.SuspendRenderer();
            renderer.ResetRenderer();
        }
        CHECK(DestroyWindow(hwnd) != FALSE);
    };

    // Warmup cycles to stabilize one-time D2D/DWrite/WARP factory & thread-pool allocations
    for (int i = 0; i < 3; ++i) {
        runCycle(96u);
    }

    const HANDLE proc = GetCurrentProcess();
    const DWORD baseGdi = GetGuiResources(proc, GR_GDIOBJECTS);
    const DWORD baseUser = GetGuiResources(proc, GR_USEROBJECTS);
    DWORD baseHandles = 0;
    CHECK(GetProcessHandleCount(proc, &baseHandles) != FALSE);

    for (int i = 0; i < 16; ++i) {
        runCycle((i % 2 == 0) ? 96u : 144u);
    }

    const DWORD midGdi = GetGuiResources(proc, GR_GDIOBJECTS);
    const DWORD midUser = GetGuiResources(proc, GR_USEROBJECTS);
    DWORD midHandles = 0;
    CHECK(GetProcessHandleCount(proc, &midHandles) != FALSE);

    for (int i = 0; i < 16; ++i) {
        runCycle((i % 2 == 0) ? 144u : 192u);
    }

    const DWORD endGdi = GetGuiResources(proc, GR_GDIOBJECTS);
    const DWORD endUser = GetGuiResources(proc, GR_USEROBJECTS);
    DWORD endHandles = 0;
    CHECK(GetProcessHandleCount(proc, &endHandles) != FALSE);

    // Steady-state delta between batch 1 and batch 2 must be strictly zero/noise-bounded (no per-cycle leak).
    const long long gdiDrift = static_cast<long long>(endGdi) - static_cast<long long>(midGdi);
    const long long userDrift = static_cast<long long>(endUser) - static_cast<long long>(midUser);
    const long long handleDrift = static_cast<long long>(endHandles) - static_cast<long long>(midHandles);
    const long long totalGdiDrift = static_cast<long long>(endGdi) - static_cast<long long>(baseGdi);
    const long long totalUserDrift = static_cast<long long>(endUser) - static_cast<long long>(baseUser);

    if (gdiDrift != 0 || userDrift != 0 || handleDrift != 0 || totalGdiDrift != 0 || totalUserDrift != 0) {
        std::fprintf(stderr,
                     "Handle leak detected: GDI base=%lu mid=%lu end=%lu | USER base=%lu mid=%lu end=%lu | Handles base=%lu mid=%lu end=%lu\n",
                     static_cast<unsigned long>(baseGdi), static_cast<unsigned long>(midGdi), static_cast<unsigned long>(endGdi),
                     static_cast<unsigned long>(baseUser), static_cast<unsigned long>(midUser), static_cast<unsigned long>(endUser),
                     static_cast<unsigned long>(baseHandles), static_cast<unsigned long>(midHandles), static_cast<unsigned long>(endHandles));
    }
    CHECK(gdiDrift == 0);
    CHECK(userDrift == 0);
    CHECK(handleDrift == 0);
    CHECK(totalGdiDrift == 0);
    CHECK(totalUserDrift == 0);

    island::Renderer::shutdownThreadDispatcherQueue();
    ++g_passed;
}

#endif // _WIN32

} // namespace

int main() {
    testPortablePixelEvaluator();
#ifdef _WIN32
    ComScope com;
    testWarpOffscreenCardAndDockMatrix();
    testWarpOffscreenDpiMatrix();
    testRealHandleLeakRegression();
#endif
    std::printf("warp_render_regression_test: %d/%d groups PASSED\n", g_passed, g_passed);
    return 0;
}
