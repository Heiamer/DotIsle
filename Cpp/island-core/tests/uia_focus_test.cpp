#include "uia_focus.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <wrl/client.h>
#endif

using namespace island::a11y;

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

A11yNode makeButton(std::wstring id, std::wstring name, DipRect bounds, bool enabled = true, bool focusable = true) {
    A11yNode n{};
    n.id = std::move(id);
    n.name = std::move(name);
    n.role = A11yRole::Button;
    n.patterns = kPatternInvoke;
    n.bounds = bounds;
    n.enabled = enabled;
    n.focusable = focusable;
    return n;
}

A11yNode makeSlider(std::wstring id, std::wstring name, DipRect bounds, double val, double minV, double maxV,
                    double step) {
    A11yNode n{};
    n.id = std::move(id);
    n.name = std::move(name);
    n.role = A11yRole::Slider;
    n.patterns = kPatternRangeValue;
    n.bounds = bounds;
    n.enabled = true;
    n.focusable = true;
    n.valueReadOnly = false;
    n.rangeValue = val;
    n.rangeMin = minV;
    n.rangeMax = maxV;
    n.rangeStep = step;
    return n;
}

void testFocusOrderTraversal() {
    FocusManager fm;
    std::vector<A11yNode> nodes = {
        makeButton(L"prev", L"上一首", {10.f, 10.f, 32.f, 32.f}, true, true),
        makeButton(L"disabled_btn", L"禁用按钮", {50.f, 10.f, 32.f, 32.f}, false, true),
        makeButton(L"play", L"播放", {90.f, 10.f, 44.f, 44.f}, true, true),
        makeButton(L"label_only", L"纯文本", {140.f, 10.f, 40.f, 20.f}, true, false),
        makeButton(L"next", L"下一首", {190.f, 10.f, 32.f, 32.f}, true, true),
    };
    fm.syncNodes(nodes);
    CHECK(fm.focusableCount() == 3, "only enabled & focusable nodes are in focus order");
    CHECK(!fm.isActive(), "focus mode starts inactive");

    CHECK(fm.enterFocusMode(), "enterFocusMode succeeds when focusable nodes exist");
    CHECK(fm.isActive(), "focus mode active after enter");
    CHECK(fm.focusedId() == L"prev", "initial focus lands on first focusable control");

    auto r1 = fm.handleKey(KeyAction::Tab);
    CHECK(r1.handled && r1.focusChanged && fm.focusedId() == L"play", "Tab skips disabled control and moves to play");

    auto r2 = fm.handleKey(KeyAction::Next);
    CHECK(r2.handled && r2.focusChanged && fm.focusedId() == L"next",
          "Next skips non-focusable node and moves to next");

    auto r3 = fm.handleKey(KeyAction::Tab);
    CHECK(r3.handled && r3.focusChanged && fm.focusedId() == L"prev", "Tab wraps from last to first");

    auto r4 = fm.handleKey(KeyAction::ShiftTab);
    CHECK(r4.handled && r4.focusChanged && fm.focusedId() == L"next", "ShiftTab wraps from first to last");

    auto r5 = fm.handleKey(KeyAction::Home);
    CHECK(r5.handled && fm.focusedId() == L"prev", "Home jumps to first focusable control");

    auto r6 = fm.handleKey(KeyAction::End);
    CHECK(r6.handled && fm.focusedId() == L"next", "End jumps to last focusable control");

    auto rAct = fm.handleKey(KeyAction::Activate);
    CHECK(rAct.handled && rAct.activatedId == L"next", "Activate reports focused control ID");

    // Preserve focus across tree rebuild when focused node remains
    nodes[0].bounds.left = 12.f;
    fm.syncNodes(nodes);
    CHECK(fm.focusedId() == L"next", "syncNodes preserves focused ID when still valid");

    // Fallback to first focusable node when focused node is removed
    nodes.pop_back();
    fm.syncNodes(nodes);
    CHECK(fm.focusedId() == L"prev", "syncNodes falls back to first focusable node when focused node disappears");

    auto rEsc = fm.handleKey(KeyAction::Escape);
    CHECK(rEsc.handled && rEsc.exitedFocusMode && !fm.isActive() && fm.focusedId().empty(), "Escape exits focus mode");

    // Offscreen scrollable popover actions (e.g. Lock, Open Control Center, Delete) remain keyboard-focusable
    // so keyboard navigation and UIA SetFocus can reach and scroll them into view, while hitTestScreen skips them.
    A11yNode onScreenAction = makeButton(L"action_35", L"100% 不透明", {12.f, 300.f, 256.f, 32.f});
    A11yNode offscreenLock = makeButton(L"action_36", L"锁定位置", {12.f, 560.f, 256.f, 32.f});
    offscreenLock.offscreen = true;
    A11yNode offscreenDelete = makeButton(L"action_38", L"移除小组件", {12.f, 628.f, 256.f, 32.f});
    offscreenDelete.offscreen = true;

    CHECK(offscreenLock.isKeyboardFocusable(), "enabled & focusable offscreen action row is keyboard focusable");

    SurfaceAccessibilityState popState;
    A11yTreeSnapshot popSnap{};
    popSnap.surface = SurfaceKind::DesktopWidget;
    popSnap.rootName = L"小组件弹窗";
    popSnap.dpiScale = 1.0f;
    popSnap.nodes = {onScreenAction, offscreenLock, offscreenDelete};
    popState.updateSnapshot(popSnap);

    CHECK(popState.enterFocusMode(L"action_35"), "enter focus mode on first action row");
    const auto stepToLock = popState.handleKey(KeyAction::Tab);
    CHECK(stepToLock.handled && stepToLock.focusChanged && popState.focusedId() == L"action_36",
          "Tab reaches scrolled-off Lock action row");
    const auto jumpToDelete = popState.handleKey(KeyAction::End);
    CHECK(jumpToDelete.handled && jumpToDelete.focusChanged && popState.focusedId() == L"action_38",
          "End reaches scrolled-off Delete action row");
    CHECK(!popState.hitTestScreen(40.0, 640.0).has_value(), "hitTestScreen ignores offscreen action rows");
    CHECK(popState.hitTestScreen(40.0, 316.0).has_value() && popState.hitTestScreen(40.0, 316.0)->id == L"action_35",
          "hitTestScreen still hits visible on-screen action rows");
}

void testSliderKeyboardStepping() {
    FocusManager fm;
    fm.syncNodes({makeSlider(L"seek", L"播放进度", {20.f, 80.f, 200.f, 20.f}, 50.0, 0.0, 100.0, 10.0)});
    CHECK(fm.enterFocusMode(L"seek"), "enter focus mode on slider");

    auto inc = fm.handleKey(KeyAction::Increment);
    CHECK(inc.handled && inc.rangeAdjustedId == L"seek" && std::abs(inc.newRangeValue - 60.0) < 1e-6,
          "Increment steps slider +10");

    for (int i = 0; i < 6; ++i)
        fm.handleKey(KeyAction::Increment);
    auto clampedMax = fm.focusedNode();
    CHECK(clampedMax.has_value() && std::abs(clampedMax->rangeValue - 100.0) < 1e-6, "Slider clamps at maximum");

    for (int i = 0; i < 12; ++i)
        fm.handleKey(KeyAction::Decrement);
    auto clampedMin = fm.focusedNode();
    CHECK(clampedMin.has_value() && std::abs(clampedMin->rangeValue - 0.0) < 1e-6, "Slider clamps at minimum");
}

void testHotkeyFocusHandoffCoordinator() {
    CHECK(!isSurfaceFocusable(SurfaceKind::BottomOsd), "Bottom OSD is non-focusable");
    CHECK(!isSurfaceFocusable(SurfaceKind::UpdaterOverlay), "Updater Overlay is non-focusable");
    CHECK(isSurfaceFocusable(SurfaceKind::MainIsland), "Main Island is focusable");
    CHECK(isSurfaceFocusable(SurfaceKind::TaskbarStrip), "Taskbar Strip is focusable");
    CHECK(isSurfaceFocusable(SurfaceKind::SideDock), "Side Dock is focusable");
    CHECK(isSurfaceFocusable(SurfaceKind::DesktopWidget), "Desktop Widget is focusable");
    CHECK(isSurfaceFocusable(SurfaceKind::ConsentDialog), "Consent Dialog is focusable");

    FocusHandoffCoordinator coord;
    const uintptr_t notepadHwnd = 0x1001u;
    const uintptr_t mainHwnd = 0x2001u;
    const uintptr_t taskbarHwnd = 0x2002u;
    const uintptr_t osdHwnd = 0x2003u;
    const uintptr_t widgetHwnd = 0x2004u;

    std::vector<FocusHandoffCoordinator::CandidateSurface> candidates = {
        {SurfaceKind::BottomOsd, osdHwnd, true},
        {SurfaceKind::MainIsland, mainHwnd, true},
        {SurfaceKind::TaskbarStrip, taskbarHwnd, false}, // hidden
        {SurfaceKind::DesktopWidget, widgetHwnd, true},
    };

    auto d1 = coord.cycleNext(candidates, notepadHwnd);
    CHECK(d1.shouldActivate && d1.targetKind == SurfaceKind::MainIsland && d1.targetWindow == mainHwnd,
          "first hotkey press skips Bottom OSD and activates Main Island");
    CHECK(coord.previousForegroundWindow() == notepadHwnd, "captures prior foreground window");

    auto d2 = coord.cycleNext(candidates, mainHwnd);
    CHECK(d2.shouldActivate && d2.targetKind == SurfaceKind::DesktopWidget && d2.targetWindow == widgetHwnd,
          "second hotkey press skips hidden Taskbar Strip and cycles to Desktop Widget");
    CHECK(coord.previousForegroundWindow() == notepadHwnd,
          "retains original foreground window across internal surface cycles");

    auto d3 = coord.cycleNext(candidates, widgetHwnd);
    CHECK(d3.shouldActivate && d3.targetKind == SurfaceKind::MainIsland && d3.targetWindow == mainHwnd,
          "third hotkey press wraps back to Main Island");

    uintptr_t restored = coord.exitFocusMode(true);
    CHECK(restored == notepadHwnd && !coord.isFocusModeActive(),
          "Escape exits focus mode and returns prior foreground window");

    // External click focus loss
    auto d4 = coord.cycleNext(candidates, notepadHwnd);
    CHECK(d4.shouldActivate && coord.isFocusModeActive(), "re-enter focus mode");
    coord.onExternalFocusLost(0x9999u, {mainHwnd, taskbarHwnd, widgetHwnd});
    CHECK(!coord.isFocusModeActive() && coord.previousForegroundWindow() == 0,
          "external focus loss clears focus mode cleanly");
}

void testDpiScreenRectAndStateCallbacksAndTeardown() {
    // 100%, 150%, 200% DPI scaling checks
    const DipRect dip{10.f, 20.f, 100.f, 40.f};
    const auto r100 = dipRectToScreen(dip, 1.0f, 50, 60);
    CHECK(std::abs(r100.left - 60.0) < 1e-6 && std::abs(r100.top - 80.0) < 1e-6 &&
              std::abs(r100.width - 100.0) < 1e-6 && std::abs(r100.height - 40.0) < 1e-6,
          "100% DPI screen rect");

    const auto r150 = dipRectToScreen(dip, 1.5f, 50, 60);
    CHECK(std::abs(r150.left - 65.0) < 1e-6 && std::abs(r150.top - 90.0) < 1e-6 &&
              std::abs(r150.width - 150.0) < 1e-6 && std::abs(r150.height - 60.0) < 1e-6,
          "150% DPI screen rect");

    const auto r200 = dipRectToScreen(dip, 2.0f, 50, 60);
    CHECK(std::abs(r200.left - 70.0) < 1e-6 && std::abs(r200.top - 100.0) < 1e-6 &&
              std::abs(r200.width - 200.0) < 1e-6 && std::abs(r200.height - 80.0) < 1e-6,
          "200% DPI screen rect");

    SurfaceAccessibilityState state;
    A11yTreeSnapshot snap{};
    snap.surface = SurfaceKind::MainIsland;
    snap.rootName = L"点屿 · 灵动岛";
    snap.dpiScale = 2.0f;
    snap.screenOriginX = 100;
    snap.screenOriginY = 200;
    snap.nodes = {
        makeButton(L"play", L"播放", {10.f, 10.f, 40.f, 40.f}),
        makeSlider(L"seek", L"播放进度", {60.f, 10.f, 100.f, 20.f}, 25.0, 0.0, 100.0, 5.0),
    };
    state.updateSnapshot(snap);

    // Hit test in screen pixels at 200% DPI: (100 + 20*2, 200 + 20*2) = (140, 240) hits "play"
    auto hit = state.hitTestScreen(140.0, 240.0);
    CHECK(hit.has_value() && hit->id == L"play", "screen hit test accounts for 200% DPI scaling");

    std::wstring invoked;
    double setVal = -1.0;
    state.setCallbacks({.onInvoke =
                            [&](const std::wstring& id) {
                                invoked = id;
                                return true;
                            },
                        .onToggle =
                            [&](const std::wstring& id) {
                                invoked = L"toggle:" + id;
                                return true;
                            },
                        .onSetRangeValue =
                            [&](const std::wstring&, double v) {
                                setVal = v;
                                return true;
                            },
                        .onSetFocus = {}});

    CHECK(state.invokeNode(L"play") && invoked == L"play", "invoke callback fires while alive");
    CHECK(state.toggleNode(L"play") && invoked == L"toggle:play", "toggle callback fires while alive");
    CHECK(state.setRangeValue(L"seek", 72.5) && std::abs(setVal - 72.5) < 1e-6, "range callback fires while alive");

    // Notification deduplication
    NotificationTracker tracker;
    auto a1 = tracker.nextAnnouncement(L"音量", L"扬声器", L"60%");
    CHECK(a1.has_value() && *a1 == L"音量，扬声器，60%", "formats first live announcement");
    auto a2 = tracker.nextAnnouncement(L"音量", L"扬声器", L"60%");
    CHECK(!a2.has_value(), "deduplicates identical consecutive announcements");
    auto a3 = tracker.nextAnnouncement(L"音量", L"扬声器", L"65%");
    CHECK(a3.has_value() && *a3 == L"音量，扬声器，65%", "emits announcement when value changes");

    // Focus ring high contrast & reduced motion
    const auto normalRing = resolveFocusRingStyle(false, false);
    CHECK(!normalRing.highContrast && normalRing.outerColorRgb != normalRing.innerColorRgb,
          "two-color focus ring in standard mode");
    const auto hcRing = resolveFocusRingStyle(true, true, 0x00FF00u, 0x000000u);
    CHECK(hcRing.highContrast && hcRing.reducedMotion && hcRing.innerColorRgb == 0x00FF00u &&
              hcRing.outerColorRgb == 0x000000u,
          "high-contrast and reduced-motion settings are respected");

    // Teardown safety
    state.invalidate();
    CHECK(!state.isAlive(), "state marked dead after invalidate");
    CHECK(!state.invokeNode(L"play"), "invoke returns false safely after invalidate");
    CHECK(!state.setRangeValue(L"seek", 10.0), "range update returns false safely after invalidate");
    CHECK(!state.enterFocusMode(), "enterFocusMode returns false safely after invalidate");
}

#ifdef _WIN32
void testWin32UiaProviderPropertiesAndDisconnect() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"DotIsle.Test.UiaHost";
        RegisterClassW(&wc);

        HWND hwnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"UIA Test Surface",
                                    WS_POPUP, 100, 120, 300, 100, nullptr, nullptr, wc.hInstance, nullptr);
        CHECK(hwnd != nullptr, "test HWND created");
        if (hwnd) {
            SurfaceUiaHost uia;
            uia.attach(hwnd);
            A11yTreeSnapshot snap{};
            snap.surface = SurfaceKind::MainIsland;
            snap.rootName = L"点屿 · 测试岛";
            snap.rootRole = A11yRole::Pane;
            snap.dpiScale = 1.5f;
            snap.rootBounds = DipRect{0.f, 0.f, 200.f, 60.f};
            snap.nodes.push_back(makeButton(L"play", L"播放", {10.f, 10.f, 40.f, 40.f}));
            uia.syncSnapshot(snap);

            LRESULT res = 0;
            CHECK(uia.handleGetObject(hwnd, 0, static_cast<LPARAM>(UiaRootObjectId), res),
                  "WM_GETOBJECT handled for UiaRootObjectId");
            CHECK(!uia.handleGetObject(hwnd, 0, OBJID_CLIENT, res), "WM_GETOBJECT ignores non-UIA object IDs");

            uia.disconnect();
            CHECK(!uia.state().isAlive(), "disconnect invalidates provider state");

            // Dynamic node churn across snapshots should prune stale child providers cleanly
            CHECK(uia.attach(hwnd), "re-attach after disconnect succeeds");
            CHECK(uia.handleGetObject(hwnd, 0, static_cast<LPARAM>(UiaRootObjectId), res),
                  "WM_GETOBJECT after re-attach succeeds");
            for (int round = 0; round < 40; ++round) {
                A11yTreeSnapshot churn{};
                churn.surface = SurfaceKind::MainIsland;
                churn.rootName = L"点屿 · 动态节点测试";
                churn.rootRole = A11yRole::Pane;
                churn.dpiScale = 1.0f;
                churn.rootBounds = DipRect{0.f, 0.f, 200.f, 60.f};
                for (int j = 0; j < 8; ++j) {
                    const std::wstring id = L"dyn_" + std::to_wstring(round) + L"_" + std::to_wstring(j);
                    churn.nodes.push_back(makeButton(id, id, {static_cast<float>(j * 20), 10.f, 18.f, 24.f}));
                }
                uia.syncSnapshot(std::move(churn));
                uia.state().setFocusById(L"dyn_" + std::to_wstring(round) + L"_0");
                uia.notifyFocusChanged();
            }
            uia.disconnect();
            CHECK(!uia.state().isAlive(), "disconnect after dynamic node churn succeeds cleanly");
            DestroyWindow(hwnd);
        }
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
    }
    CoUninitialize();
}
#endif

void testConcurrentStateInvalidationAndDynamicChurn() {
    auto state = std::make_shared<SurfaceAccessibilityState>();
    std::atomic<bool> done{false};

    std::thread reader([&] {
        while (!done.load(std::memory_order_acquire)) {
            (void)state->snapshot();
            (void)state->findNode(L"btn_0");
            (void)state->hitTestScreen(15.0, 15.0);
            (void)state->focusedNode();
        }
    });

    for (int round = 0; round < 60; ++round) {
        A11yTreeSnapshot snap{};
        snap.surface = SurfaceKind::MainIsland;
        snap.rootName = L"并发更新";
        snap.dpiScale = 1.0f;
        snap.nodes.push_back(makeButton(L"btn_" + std::to_wstring(round), L"按钮", {10.f, 10.f, 30.f, 30.f}));
        state->updateSnapshot(std::move(snap));
        state->enterFocusMode();
    }
    state->invalidate();
    done.store(true, std::memory_order_release);
    reader.join();

    CHECK(!state->isAlive(), "state is invalidated cleanly under concurrent reader");
}

void testCachedFocusRingStyle() {
    const auto refreshed = refreshSystemFocusRingStyle();
    const auto cached = cachedSystemFocusRingStyle();
    CHECK(cached.outerColorRgb == refreshed.outerColorRgb && cached.innerColorRgb == refreshed.innerColorRgb &&
              cached.highContrast == refreshed.highContrast && cached.outerStrokeDip >= 2.0f &&
              cached.innerStrokeDip >= 2.0f,
          "cachedSystemFocusRingStyle matches refreshed system style with >= 2dp strokes");
}

} // namespace

int main() {
    testFocusOrderTraversal();
    testSliderKeyboardStepping();
    testHotkeyFocusHandoffCoordinator();
    testDpiScreenRectAndStateCallbacksAndTeardown();
    testCachedFocusRingStyle();
    testConcurrentStateInvalidationAndDynamicChurn();
#ifdef _WIN32
    testWin32UiaProviderPropertiesAndDisconnect();
#endif

    if (g_failures != 0) {
        std::fprintf(stderr, "uia_focus_test FAILED with %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("uia_focus_test PASSED\n");
    return EXIT_SUCCESS;
}
