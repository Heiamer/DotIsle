#include "host.h"
#include <utility>
#include "handles.h"
#include "media.h"
#include "music_pulse_core.h"
#include "notification_inbox.h"
#include "netease_window.h"
#include "morph.h"
#include "renderer.h"
#include "system.h"
#include "displays.h"
#include "multi_monitor.h"
#include "multimonitor_runtime_core.h"
#include "quick.h"
#include "fullscreen_guard.h"
#include "taskbar.h"
#include "sidedock.h"
#include "expanded_dock_geometry_core.h"
#include "file_shelf.h"
#include "drag_hotzone.h"
#include "host_idle_scheduler.h"
#include "session_lifecycle.h"
#include "render_lifecycle.h"
#include "accessibility_core.h"
#include "accessibility_contrast_core.h"
#include "accessibility_uia.h"
#include "media_hit_guard_core.h"
#include <dbt.h>
#include <filesystem>
#include <dxgi.h>
#include <d2d1.h>
#include <psapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <span>
#include <winrt/base.h>

namespace island {
using Clock = std::chrono::steady_clock;
static float elapsed(Clock::time_point start) {
    return std::chrono::duration<float>(Clock::now()-start).count();
}

static void applyHighContrastToFrame(Frame& f, const accessibility::contrast::HighContrastPalette& hc) noexcept {
    f.highContrast = hc.enabled;
    f.hcWindowBg = hc.windowBg;
    f.hcWindowText = hc.windowText;
    f.hcHighlight = hc.highlight;
    f.hcHighlightText = hc.highlightText;
    f.hcButtonFace = hc.buttonFace;
    f.hcButtonText = hc.buttonText;
    f.hcDisabledText = hc.disabledText;
}

static void report(float cpu, float total, unsigned frames, float seconds) {
    static ULONGLONG lastHandleLogMs = 0;
    const ULONGLONG nowMs = GetTickCount64();
    auto snap = captureResourceSnapshot();
    char line[320];
    if (lastHandleLogMs == 0 || nowMs - lastHandleLogMs >= 60000) {
        lastHandleLogMs = nowMs;
        sprintf_s(line,"[DotIsle] %.1f fps, mean submit %.3f ms, mean interval %.3f ms, private WS %.2f MiB, handles=%lu gdi=%lu user=%lu\n",
            frames/seconds,frames ? cpu/frames : 0, frames ? total/frames : 0, snap.privateWorkingSetMiB,
            snap.kernelHandles, snap.gdiObjects, snap.userObjects);
    } else {
        sprintf_s(line,"[DotIsle] %.1f fps, mean submit %.3f ms, mean interval %.3f ms, private WS %.2f MiB\n",
            frames/seconds,frames ? cpu/frames : 0, frames ? total/frames : 0, snap.privateWorkingSetMiB);
    }
    OutputDebugStringA(line);
    std::fputs(line,stdout);
    std::fflush(stdout);
}

struct BottomHint {
    HWND window{};
    Renderer renderer;
    std::shared_ptr<const Activity> displayed;
    UINT resolution = 0;
    Clock::time_point shownAt{}, hiddenAt{};
    ULONGLONG lastTickMs = 0;
    bool visible = false;
    bool lastHovered = false;
    bool lastFocused = false;
    accessibility::AutoDismissPausePolicy pausePolicy{};
    std::unique_ptr<accessibility::IslandUiaHost> uiaHost;

    uint64_t remainingDismissMs() const noexcept {
        if (!visible || !pausePolicy.active) return 0ULL;
        return (pausePolicy.elapsedMs < pausePolicy.durationMs)
            ? (pausePolicy.durationMs - pausePolicy.elapsedMs)
            : 0ULL;
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BottomHint*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, message, wp, lp);
        switch (message) {
        case WM_GETOBJECT:
            if (self->uiaHost) {
                if (auto res = self->uiaHost->handleGetObject(wp, lp)) return *res;
            }
            break;
        case accessibility::IslandUiaHost::kDefaultAsyncDispatchMessage:
            if (self->uiaHost) self->uiaHost->drainPendingActions();
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE && self->visible) {
                ShowWindow(hwnd, SW_HIDE);
                self->visible = false;
                self->hiddenAt = Clock::now();
                return 0;
            }
            break;
        case WM_NCDESTROY:
            if (self->uiaHost) self->uiaHost->disconnect();
            break;
        default:
            break;
        }
        return DefWindowProcW(hwnd, message, wp, lp);
    }

    void clear() {
        if (uiaHost) {
            uiaHost->disconnect();
            uiaHost.reset();
        }
        if (window) {
            ShowWindow(window,SW_HIDE);
            renderer.SuspendRenderer();
            DestroyWindow(window);
            window = nullptr;
        }
        displayed.reset();
        visible = false;
        lastHovered = false;
        lastFocused = false;
        pausePolicy.reset();
        lastTickMs = 0;
    }

    ~BottomHint() { clear(); }

    void update(HWND anchor, UINT dpi, const std::shared_ptr<const Activity>& notice, const Renderer& mainRenderer,
                const accessibility::contrast::HighContrastPalette& hc = {}, bool mainFocused = false) {
        auto now = Clock::now();
        const ULONGLONG nowMs = GetTickCount64();
        if (!notice) {
            if (visible && window) {
                ShowWindow(window, SW_HIDE);
                visible = false;
                hiddenAt = now;
            }
            displayed.reset();
            lastHovered = false;
            lastFocused = false;
            pausePolicy.reset();
            if (window && !visible && now - hiddenAt >= std::chrono::seconds(30)) clear();
            return;
        }
        if (resolution!=dpi) clear();
        if (displayed==notice) {
            if (visible && window) {
                const uint64_t dtMs = (lastTickMs > 0 && nowMs >= lastTickMs) ? (nowMs - lastTickMs) : 0ULL;
                lastTickMs = nowMs;
                bool hovered = false;
                RECT rc{};
                POINT pt{};
                if (GetWindowRect(window, &rc) && GetCursorPos(&pt)) {
                    hovered = PtInRect(&rc, pt) != FALSE;
                }
                const bool focused = mainFocused || (GetFocus() == window);
                lastHovered = hovered;
                lastFocused = focused;
                if (pausePolicy.tick(dtMs, hovered, focused)) {
                    ShowWindow(window, SW_HIDE);
                    visible = false;
                    lastHovered = false;
                    lastFocused = false;
                    pausePolicy.reset();
                    hiddenAt = now;
                }
            }
            return;
        }
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetMonitorInfoW(MonitorFromWindow(anchor,MONITOR_DEFAULTTOPRIMARY),&monitor)) return;
        auto area = monitor.rcWork;
        int width = MulDiv(272,dpi,96), height = MulDiv(80,dpi,96);
        int left = area.left+(area.right-area.left-width)/2;
        int upper = area.bottom-height-MulDiv(40,dpi,96);
        if (!window) {
            WNDCLASSW wc{};
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpfnWndProc = procedure;
            wc.lpszClassName = L"DotIsle.Core.BottomHint";
            RegisterClassW(&wc);
            window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT,
                wc.lpszClassName,L"点屿 · 系统状态",WS_POPUP,left,upper,width,height,nullptr,nullptr,wc.hInstance,nullptr);
            if (!window) return;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            resolution = dpi;
            renderer.ResumeRenderer(window, dpi, &mainRenderer, canvasWidth, canvasHeight, /*bottomHint=*/true);
            uiaHost = std::make_unique<accessibility::IslandUiaHost>(
                window,
                [this](const accessibility::SemanticNode& node) {
                    if (node.actionKind == accessibility::NodeActionKind::DismissSurface && window && visible) {
                        ShowWindow(window, SW_HIDE);
                        visible = false;
                        hiddenAt = Clock::now();
                    }
                });
        }
        Frame hint;
        hint.bottom = true;
        hint.activity = notice;
        hint.age = 8;
        hint.width = 240;
        hint.height = 44;
        hint.radius = 22;
        applyHighContrastToFrame(hint, hc);
        if (!renderer.draw(hint)) return;
        SetWindowPos(window,HWND_TOPMOST,left,upper,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        displayed = notice;
        shownAt = now;
        lastTickMs = nowMs;
        pausePolicy.start(1600ULL);
        {
            bool hovered = false;
            RECT rc{};
            POINT pt{};
            if (GetWindowRect(window, &rc) && GetCursorPos(&pt)) {
                hovered = PtInRect(&rc, pt) != FALSE;
            }
            lastHovered = hovered;
            lastFocused = mainFocused || (GetFocus() == window);
        }
        visible = true;
        if (uiaHost) {
            accessibility::NativeSurfaceDescriptor desc{};
            desc.kind = accessibility::NativeSurfaceKind::BottomHint;
            desc.visible = true;
            desc.title = L"点屿系统状态提示";
            std::wstring status = notice->title;
            if (!notice->value.empty()) {
                if (!status.empty()) status += L" ";
                status += notice->value;
            }
            if (!notice->detail.empty()) {
                if (!status.empty()) status += L" · ";
                status += notice->detail;
            }
            desc.summary = status;
            desc.windowBounds = {static_cast<double>(left), static_cast<double>(upper),
                                 static_cast<double>(width), static_cast<double>(height)};
            desc.liveSetting = accessibility::LiveSetting::Polite;
            uiaHost->syncTree(accessibility::buildNativeSurfaceTree(desc), L"", true);
            if (!status.empty()) uiaHost->announceLiveRegion(status);
        }
    }
};

struct Host;

UINT queryMonitorDpiOrFallback(HMONITOR mon, UINT fallbackDpi) {
    if (mon) {
        UINT dx = 0, dy = 0;
        if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
            return render_lifecycle::sanitizeDpi(dx);
        }
    }
    return render_lifecycle::sanitizeDpi(fallbackDpi);
}

// 统一跨屏拖拽吸附检测：按光标所在目标显示器工作区、物理边界与目标显示器 DPI 判定，
// 支持底部与顶部水平任务栏吸附与顶部任务栏水平拖动防误脱离仲裁。
mm_runtime::DragSnapResult evaluateWin32DragSnap(
    POINT cursor,
    HMONITOR mon,
    UINT fallbackDpi,
    bool draggingFromTopTaskbar = false) {
    mm_runtime::DragSnapInput in{};
    if (!mon) return {};
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return {};
    in.cursor = {cursor.x, cursor.y};
    in.monitorBounds = {mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom};
    in.workArea = {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
    in.monitorDpi = queryMonitorDpiOrFallback(mon, fallbackDpi);
    in.draggingFromTopTaskbar = draggingFromTopTaskbar;
    if (auto tbProbe = probeTaskbarForMonitor(mon)) {
        in.hasTaskbar = true;
        in.taskbarRect = {tbProbe->taskbar.left, tbProbe->taskbar.top, tbProbe->taskbar.right, tbProbe->taskbar.bottom};
        in.taskbarEdge = tbProbe->edge;
        in.taskbarRevealStrip = tbProbe->isRevealStrip;
    }
    return mm_runtime::evaluateDragSnap(in);
}

std::wstring resolveDisplayIdForMonitor(HMONITOR mon) {
    if (!mon) return {};
    for (const auto& scr : displays()) {
        if (scr.handle == mon) return scr.id;
    }
    return {};
}

media_guard::LiveMediaGuardContext makeLiveMediaGuardContext(
    bool isMusicCard,
    const Media* media,
    const Frame& frame) noexcept {
    media_guard::LiveMediaGuardContext ctx{};
    ctx.isMusicCard = isMusicCard;
    ctx.hasLiveMediaController = (media != nullptr);
    ctx.hasLiveTrack = (frame.live != nullptr);
    if (frame.live) {
        ctx.liveTrackKeyEmpty = frame.live->key.empty();
        ctx.liveSource = frame.live->source;
        ctx.liveCanSeek = frame.live->canSeek;
    }
    ctx.durationSec = frame.duration;
    return ctx;
}

// 检测鼠标是否落入底部任务栏磁吸区（含 56dp 吸附缓冲带），并输出对应任务栏水平百分比 [0, 100]。
bool detectTaskbarSnap(POINT cursor, HMONITOR mon, float scale, double& outPosPct) {
    const UINT fallbackDpi = static_cast<UINT>(std::lround(std::max(1.0f, scale) * 96.0f));
    const auto snap = evaluateWin32DragSnap(cursor, mon, fallbackDpi);
    if (snap.nearTaskbar) {
        outPosPct = snap.taskbarPosPct;
        return true;
    }
    return false;
}

struct TaskbarHost {
    HWND window{};
    Renderer renderer;
    UINT dpi = 96;
    bool hovered = false;
    bool hoverEntering = false;
    bool hoverLeaving = false;
    Clock::time_point hoverEnterAt{}, hoverLeaveAt{};
    bool expanded = false;
    bool topDocked = false;
    bool regionExpanded = false;
    bool hasCursor = false;
    float cursorX = 0.f, cursorY = 0.f;
    bool dragging = false;
    POINT dragDown{};
    RECT lastWorkArea{};
    HMONITOR lastMonitor{};
    double livePosPct = 50.0;
    WindowRegionKey regionCache{};
    Box lastCapsule{};
    Box lastCard{};
    float builtSurfaceW = taskbarCanvasWidth;
    float builtSurfaceH = taskbarCanvasHeight;
    int pressedShelfIndex = -1;
    int pressedShelfDelete = -1;
    bool pressedShelfClear = false;
    TaskbarGeometry geom{};
    std::optional<TaskbarProbe> probe;
    Control hover = Control::none;
    Control pressed = Control::none;
    std::wstring pressedPluginAction;
    bool needsRendererRebuild = false;
    render_lifecycle::HostPresentationGate presentation;
    render_lifecycle::RenderRecoveryState recovery{render_lifecycle::RenderRecoveryState::kDefaultSecondaryBackoffMs};
    accessibility::KeyboardNavigationState keyboardNav;
    std::unique_ptr<accessibility::IslandUiaHost> uiaHost;
    Host* owner{};

    void clear(bool destroy = false) {
        if (window) {
            if (IsWindowVisible(window)) {
                if (GetCapture() == window) ReleaseCapture();
                ShowWindow(window, SW_HIDE);
            }
            if (destroy) {
                keyboardNav.exitFocus();
                if (uiaHost) {
                    uiaHost->disconnect();
                    uiaHost.reset();
                }
                renderer.ResetRenderer();
                DestroyWindow(window);
                window = nullptr;
            } else renderer.PauseRenderer();
        }
        hovered = hoverEntering = hoverLeaving = expanded = topDocked = regionExpanded = hasCursor = dragging = false;
        needsRendererRebuild = false;
        presentation.onCleared();
        regionCache = {};
        hover = pressed = Control::none;
        probe.reset();
        lastCapsule = {};
        lastCard = {};
        builtSurfaceW = taskbarCanvasWidth;
        builtSurfaceH = taskbarCanvasHeight;
        pressedShelfIndex = -1;
        pressedShelfDelete = -1;
        pressedShelfClear = false;
    }

    void presentWindow() {
        if (window && presentation.onFramePresented()) {
            ShowWindow(window, SW_SHOWNOACTIVATE);
        }
    }

    ~TaskbarHost() { clear(true); }

    void updateInputRegion(bool isExpanded) {
        if (!window) return;
        constexpr int guard = 2;
        // 费茨定律修复：底部任务栏命中区下沿延伸至任务栏最底边 0px（顶部任务栏上沿延伸至 0px）
        const Box hitCapsule = geom.capsuleHit.width > 0.f ? geom.capsuleHit : geom.capsule;
        const float surfaceH = geom.surfaceHeightDp > 0.f ? geom.surfaceHeightDp : taskbarCanvasHeight;
        const auto capPx = render_lifecycle::computeTaskbarCapsuleRegionPx(
            {hitCapsule.left, hitCapsule.top, hitCapsule.width, hitCapsule.height},
            geom.topDock,
            surfaceH,
            dpi,
            guard);
        WindowRegionKey key{};
        key.valid = true;
        key.l1 = capPx.left;
        key.t1 = capPx.top;
        key.r1 = capPx.right;
        key.b1 = capPx.bottom;
        key.d1 = capPx.cornerDiameter;
        if (isExpanded) {
            const auto cardPx = render_lifecycle::computeTaskbarCardRegionPx(
                {geom.card.left, geom.card.top, geom.card.width, geom.card.height},
                dpi,
                guard);
            key.hasSecond = true;
            key.secondElliptic = false;
            key.l2 = cardPx.left;
            key.t2 = cardPx.top;
            key.r2 = cardPx.right;
            key.b2 = cardPx.bottom;
            // 严禁 1-bit GDI CreateRoundRectRgn 切伤超椭圆抗锯齿圆角（DirectComposition 已提供像素级透明）
            key.d2 = 0;
        }
        applyWindowRegion(window, key, regionCache);
        regionExpanded = isExpanded;
        lastCapsule = geom.capsule;
        lastCard = isExpanded ? geom.card : Box{};
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp);

    accessibility::SemanticTree buildSurfaceTree(const std::wstring& summary) const {
        accessibility::NativeSurfaceDescriptor desc{};
        desc.kind = accessibility::NativeSurfaceKind::TaskbarBar;
        desc.visible = window && IsWindowVisible(window) != FALSE;
        desc.expanded = expanded;
        desc.title = L"点屿任务栏组件";
        desc.summary = summary;
        if (window) {
            RECT wr{};
            if (GetWindowRect(window, &wr)) {
                const double s = static_cast<double>(render_lifecycle::dpiScale(dpi));
                const Box& b = expanded ? geom.card : geom.capsule;
                desc.windowBounds = {static_cast<double>(wr.left) + b.left * s,
                                     static_cast<double>(wr.top) + b.top * s,
                                     b.width * s, b.height * s};
            }
        }
        return accessibility::buildNativeSurfaceTree(desc);
    }

    void syncAccessibility(const std::wstring& summary, bool emitEvents = false) {
        if (!uiaHost || !window) return;
        const auto tree = buildSurfaceTree(summary);
        keyboardNav.syncTree(tree);
        uiaHost->syncTree(tree, keyboardNav.focusedAutomationId(), emitEvents);
    }

    void ensureUiaHost();

    mm_runtime::TaskbarPlacementStatus syncPlacement(
        const Display& screen,
        const Activity& card,
        const std::optional<TaskbarProbe>& existingProbe,
        uint64_t nowMs,
        MusicCardMode activeMusicMode) {
        probe = existingProbe;
        UINT targetDpi = render_lifecycle::sanitizeDpi(screen.dpi);
        double scale = static_cast<double>(render_lifecycle::dpiScale(targetDpi));
        MONITORINFO info{sizeof(info)};
        RECT monitorRect = screen.area;
        if (GetMonitorInfoW(screen.handle, &info)) monitorRect = info.rcMonitor;

        DockPlacement dock{};
        bool isTop = false;
        int winX = 0, winY = 0;
        int winW = static_cast<int>(std::ceil(taskbarCanvasWidth * scale));
        int winH = static_cast<int>(std::ceil(taskbarCanvasHeight * scale));

        // 通知弹窗恒定由顶部主岛独立弹出，任务栏遇到 Card::notice 时保持原本音乐卡尺寸，严禁压扁成 404x92 导致音乐内容溢框
        const Card effectiveCard = (card.card == Card::notice) ? Card::music : card.card;
        const bool musicDual = (effectiveCard == Card::music && !card.panel);
        const float cardW = musicDual ? MusicLayout::expandedWidthFor(activeMusicMode) : ActivityLayout::widthFor(effectiveCard);
        const float cardH = musicDual ? MusicLayout::expandedHeightFor(activeMusicMode) : ActivityLayout::heightFor(effectiveCard);

        if (probe && mm_runtime::isTaskbarHostSupported(true, probe->edge, probe->isRevealStrip)) {
            isTop = (probe->edge == mm_runtime::TaskbarEdge::Top) || topDock(probe->taskbar, monitorRect);
            dock = computeDockPlacement(*probe, card.taskbar.align, card.taskbar.position,
                taskbarCanvasWidth, card.taskbar.width, static_cast<double>(cardW), scale,
                card.taskbar.autoAvoidIcons, monitorRect, isTop);
            if (card.taskbar.autoAvoidIcons && dock.spaceTier == TaskbarSpaceTier::Hidden) {
                clear();
                return mm_runtime::TaskbarPlacementStatus::SpaceHidden;
            }
            geom = computeTaskbarGeometry(dock, isTop, card.taskbar.width, cardW, cardH);
            winX = dock.winX;
            winY = dock.winY;
            winW = dock.winW;
            winH = dock.winH;
        } else {
            // 无任务栏屏幕、垂直任务栏或自动隐藏收起态不凭空伪造底部任务栏，交由顶部主岛接管显示
            clear();
            return mm_runtime::TaskbarPlacementStatus::UnsupportedHost;
        }
        topDocked = isTop;
        const float surfW = geom.surfaceWidthDp > 0.f ? geom.surfaceWidthDp : taskbarCanvasWidth;
        const float surfH = geom.surfaceHeightDp > 0.f ? geom.surfaceHeightDp : taskbarCanvasHeight;

        if (!window) {
            WNDCLASSW wc{};
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpfnWndProc = procedure;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"DotIsle.Core.Taskbar";
            RegisterClassW(&wc);
            window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                wc.lpszClassName, L"点屿 · 任务栏", WS_POPUP, winX, winY, winW, winH, nullptr, nullptr, wc.hInstance, nullptr);
            if (!window) return mm_runtime::TaskbarPlacementStatus::CreateFailed;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            dpi = targetDpi;
            builtSurfaceW = surfW;
            builtSurfaceH = surfH;
            needsRendererRebuild = false;
            presentation.onWindowCreated();
            renderer.ResumeRenderer(window, dpi, nullptr, surfW, surfH);
            updateInputRegion(expanded);
            ensureUiaHost();
            // 首帧绘制完成后由 presentWindow() 显示，防止未绘先显导致空弹窗闪烁
            return mm_runtime::TaskbarPlacementStatus::Mounted;
        }
        const bool warpRetryDue = renderer.shouldRetryHardwareRecovery(nowMs);
        const bool surfaceResized = expanded_dock::shouldRebuildSecondarySurface(builtSurfaceW, builtSurfaceH, surfW, surfH);
        if (dpi != targetDpi || needsRendererRebuild || !renderer.active() || warpRetryDue || surfaceResized) {
            dpi = targetDpi;
            builtSurfaceW = surfW;
            builtSurfaceH = surfH;
            needsRendererRebuild = false;
            regionCache = {};
            presentation.onRendererReset();
            renderer.SuspendRenderer();
            renderer.ResumeRenderer(window, dpi, nullptr, surfW, surfH);
            updateInputRegion(expanded);
        }
        const UINT showFlag = presentation.shouldShowDuringSync() ? SWP_SHOWWINDOW : 0u;
        SetWindowPos(window, HWND_TOPMOST, winX, winY, winW, winH, SWP_NOACTIVATE | showFlag);
        const bool needRegionRefresh = expanded_dock::shouldRefreshTaskbarInputRegion(
            {lastCapsule.left, lastCapsule.top, lastCapsule.width, lastCapsule.height},
            {geom.capsule.left, geom.capsule.top, geom.capsule.width, geom.capsule.height},
            {lastCard.left, lastCard.top, lastCard.width, lastCard.height},
            {geom.card.left, geom.card.top, geom.card.width, geom.card.height},
            regionExpanded,
            expanded,
            regionCache.valid);
        if (needRegionRefresh) updateInputRegion(expanded);
        return mm_runtime::TaskbarPlacementStatus::Mounted;
    }
};

struct SideDockHost {
    HWND window{};
    Renderer renderer;
    UINT dpi = 96;
    bool hovered = false;
    bool hoverEntering = false;
    bool hoverLeaving = false;
    Clock::time_point hoverEnterAt{}, hoverLeaveAt{};
    bool expanded = false;
    bool regionExpanded = false;
    bool hasCursor = false;
    float cursorX = 0.f, cursorY = 0.f;
    Spring expandSpring{0.0};
    Spring hideSpring{0.0};
    Spring springX{0.0}, springY{16.0}, springW{36.0}, springH{168.0}, springR{18.0};
    bool springsSeeded = false;
    Clock::time_point lastAnimTick = Clock::now();
    bool dragging = false;
    int dragStartWinY = 0;
    float lockedCapY = 16.f;
    POINT dragDown{};
    double dragStartYRatio = 0.45;
    double liveYRatio = 0.45;
    RECT lastWorkArea{};
    WindowRegionKey regionCache{};
    sidedock::Placement place{};
    std::vector<persistent::StripTile> idleTiles;
    Control hover = Control::none;
    Control pressed = Control::none;
    std::wstring pressedPluginAction;
    bool needsRendererRebuild = false;
    Box lastRegionBox{};
    bool lastRegionPreviewOnly = false;
    float builtSurfaceW = sidedock::kCanvasWidth;
    float builtSurfaceH = sidedock::kCanvasHeight;
    bool lastRightEdge = false;
    int pressedShelfIndex = -1;
    int pressedShelfDelete = -1;
    bool pressedShelfClear = false;
    render_lifecycle::HostPresentationGate presentation;
    render_lifecycle::RenderRecoveryState recovery{render_lifecycle::RenderRecoveryState::kDefaultSecondaryBackoffMs};
    accessibility::KeyboardNavigationState keyboardNav;
    std::unique_ptr<accessibility::IslandUiaHost> uiaHost;
    Host* owner{};

    void clear(bool destroy = false) {
        if (window) {
            if (IsWindowVisible(window)) {
                if (GetCapture() == window) ReleaseCapture();
                ShowWindow(window, SW_HIDE);
            }
            if (destroy) {
                keyboardNav.exitFocus();
                if (uiaHost) {
                    uiaHost->disconnect();
                    uiaHost.reset();
                }
                renderer.ResetRenderer();
                DestroyWindow(window);
                window = nullptr;
            } else renderer.PauseRenderer();
        }
        hovered = hoverEntering = hoverLeaving = expanded = regionExpanded = dragging = hasCursor = springsSeeded = false;
        needsRendererRebuild = false;
        presentation.onCleared();
        idleTiles.clear();
        idleTiles.shrink_to_fit();
        expandSpring = Spring{0.0};
        hideSpring = Spring{0.0};
        regionCache = {};
        lastRegionBox = {};
        lastRegionPreviewOnly = false;
        builtSurfaceW = sidedock::kCanvasWidth;
        builtSurfaceH = sidedock::kCanvasHeight;
        pressedShelfIndex = -1;
        pressedShelfDelete = -1;
        pressedShelfClear = false;
        hover = pressed = Control::none;
    }

    void presentWindow() {
        if (window && presentation.onFramePresented()) {
            ShowWindow(window, SW_SHOWNOACTIVATE);
        }
    }

    ~SideDockHost() { clear(true); }

    void updateInputRegion(const Box& activeBox, bool previewOnly) {
        if (!window) return;
        // DirectComposition 背景透明，HRGN 仅负责鼠标命中边界；留足 14 DIP 外扩并用矩形 HRGN，
        // 严禁 1-bit GDI CreateRoundRectRgn 切到 D2D 抗锯齿圆弧导致阶梯锯齿！
        const Box b = previewOnly ? place.capsule : activeBox;
        lastRegionBox = b;
        lastRegionPreviewOnly = previewOnly;
        const auto px = render_lifecycle::computeSideDockRegionPx(
            {b.left, b.top, b.width, b.height},
            dpi,
            14.f);
        WindowRegionKey key{};
        key.valid = true;
        key.l1 = px.left;
        key.t1 = px.top;
        key.r1 = px.right;
        key.b1 = px.bottom;
        key.d1 = px.cornerDiameter; // 零 GDI 硬圆角裁切，100% 交给 Direct2D Per-Primitive 抗锯齿
        applyWindowRegion(window, key, regionCache);
        regionExpanded = (b.width > 120.f);
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp);

    accessibility::SemanticTree buildSurfaceTree(const std::wstring& summary) const {
        accessibility::NativeSurfaceDescriptor desc{};
        desc.kind = accessibility::NativeSurfaceKind::SideDock;
        desc.visible = window && IsWindowVisible(window) != FALSE;
        desc.expanded = expanded;
        desc.title = L"点屿侧边栏";
        desc.summary = summary;
        if (window) {
            RECT wr{};
            if (GetWindowRect(window, &wr)) {
                const double s = static_cast<double>(render_lifecycle::dpiScale(dpi));
                const Box& b = expanded ? place.card : place.capsule;
                desc.windowBounds = {static_cast<double>(wr.left) + b.left * s,
                                     static_cast<double>(wr.top) + b.top * s,
                                     b.width * s, b.height * s};
            }
        }
        return accessibility::buildNativeSurfaceTree(desc);
    }

    void syncAccessibility(const std::wstring& summary, bool emitEvents = false) {
        if (!uiaHost || !window) return;
        const auto tree = buildSurfaceTree(summary);
        keyboardNav.syncTree(tree);
        uiaHost->syncTree(tree, keyboardNav.focusedAutomationId(), emitEvents);
    }

    void ensureUiaHost();

    bool syncPlacement(const Display& screen, const Activity& card, bool previewOnly, bool previewRight, double previewYRatio, float capsuleH, float capsuleW, MusicCardMode activeMusicMode) {
        // 拖动全程由 WM_MOUSEMOVE 直接 1:1 移动窗口，绝不在这里重算 winY 或 capsule.top，彻底消灭抽帧乱跑！
        if (dragging && !previewOnly && window) return true;
        UINT targetDpi = render_lifecycle::sanitizeDpi(screen.dpi);
        double scale = static_cast<double>(render_lifecycle::dpiScale(targetDpi));
        MONITORINFO info{sizeof(info)};
        RECT work = screen.area;
        if (GetMonitorInfoW(screen.handle, &info)) work = info.rcWork;
        lastWorkArea = work;

        bool rightEdge = previewOnly ? previewRight : (card.sideDock.edge == L"Right");
        double yRatio = previewOnly ? previewYRatio : card.sideDock.yRatio;
        // 通知弹窗恒定由顶部主岛独立弹出，侧边栏遇到 Card::notice 时保持原本音乐卡尺寸，严禁压扁成 404x92 导致音乐内容溢框
        const Card effectiveCard = (card.card == Card::notice) ? Card::music : card.card;
        const bool musicDual = (effectiveCard == Card::music && !card.panel);
        float cardW = musicDual ? MusicLayout::expandedWidthFor(activeMusicMode) : ActivityLayout::widthFor(effectiveCard);
        // 音乐三模式展开大卡（并列 560x192 / 纯歌词 464x208 / 纯播放器 356x180）、AI 额度大卡与活动卡与顶部灵动岛 100% 一致
        float cardH = musicDual ? MusicLayout::expandedHeightFor(activeMusicMode) : ActivityLayout::heightFor(effectiveCard);
        place = sidedock::computePlacement(work, rightEdge, yRatio, capsuleH, cardW, cardH, scale, capsuleW);
        if (!previewOnly) liveYRatio = place.clampedYRatio;

        if (!window) {
            WNDCLASSW wc{};
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpfnWndProc = procedure;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"DotIsle.Core.SideDock";
            RegisterClassW(&wc);
            window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                wc.lpszClassName, L"点屿 · 侧边吸附", WS_POPUP,
                place.winX, place.winY, place.winW, place.winH,
                nullptr, nullptr, wc.hInstance, nullptr);
            if (!window) return false;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            dpi = targetDpi;
            builtSurfaceW = place.surfaceW;
            builtSurfaceH = place.surfaceH;
            lastRightEdge = place.rightEdge;
            needsRendererRebuild = false;
            presentation.onWindowCreated();
            renderer.ResumeRenderer(window, dpi, nullptr, place.surfaceW, place.surfaceH);
            updateInputRegion(place.capsule, previewOnly);
            ensureUiaHost();
            // 首帧绘制完成后由 presentWindow() 显示，防止未绘先显导致空弹窗闪烁
            return true;
        }
        if (lastRightEdge != place.rightEdge || dpi != targetDpi) {
            springsSeeded = false;
            lastRightEdge = place.rightEdge;
        }
        const uint64_t nowMs = static_cast<uint64_t>(GetTickCount64());
        const bool warpRetryDue = renderer.shouldRetryHardwareRecovery(nowMs);
        const bool surfaceResized = expanded_dock::shouldRebuildSecondarySurface(builtSurfaceW, builtSurfaceH, place.surfaceW, place.surfaceH);
        if (dpi != targetDpi || needsRendererRebuild || !renderer.active() || warpRetryDue || surfaceResized) {
            dpi = targetDpi;
            builtSurfaceW = place.surfaceW;
            builtSurfaceH = place.surfaceH;
            needsRendererRebuild = false;
            regionCache = {};
            presentation.onRendererReset();
            renderer.SuspendRenderer();
            renderer.ResumeRenderer(window, dpi, nullptr, place.surfaceW, place.surfaceH);
            updateInputRegion(lastRegionBox.width > 0.f ? lastRegionBox : place.capsule, previewOnly);
        }
        const UINT showFlag = presentation.shouldShowDuringSync() ? SWP_SHOWWINDOW : 0u;
        SetWindowPos(window, HWND_TOPMOST, place.winX, place.winY, place.winW, place.winH, SWP_NOACTIVATE | SWP_NOREDRAW | showFlag);
        return true;
    }
};

struct Host {
    static constexpr UINT trayMessage = WM_APP+50;
    NOTIFYICONDATAW icon{};
    UINT trayCreated = RegisterWindowMessageW(L"TaskbarCreated");
    session_lifecycle::TrayRecoveryState trayRecovery;
    session_lifecycle::SessionEndCoordinator sessionEnd;
    session_lifecycle::ModalMenuLifecycle menuLifecycle;

    void requestExit() {
        closing = true;
        menuLifecycle.requestShutdown([this] {
            EndMenu();
            if (window) {
                SendMessageW(window, WM_CANCELMODE, 0, 0);
            }
        });
    }
    bool demoDual = false, hovering = false;
    Clock::time_point hoverLeaveAt{}, edgeEnterAt{}, edgeLeaveAt{}, pagerScrolledAt{}, hoverEnterAt{}, musicModeSwitchedAt{};
    bool hoverLeaving = false, hoverEntering = false, edgeEntering = false, edgeLeaving = false, edgeRevealed = false, regionStrip = false;
    std::optional<MusicCardMode> localMusicModeOverride;
    MusicCardMode lastMusicMode = MusicCardMode::Split;
    MusicCardMode prevMusicMode = MusicCardMode::Split;
    bool musicModeAnimActive = false;
    Clock::time_point lyricsHoverTick = Clock::now();
    std::optional<expanded_dock::DockModeKind> lastDockMode;

    MusicCardMode activeMusicCardMode(const Activity& card) const noexcept {
        if (localMusicModeOverride.has_value()) return *localMusicModeOverride;
        return parseMusicCardMode(card.musicCardMode);
    }

    void cycleMusicCardMode() {
        const MusicCardMode cur = frame.activity ? activeMusicCardMode(*frame.activity) : frame.musicCardMode;
        const MusicCardMode next = nextMusicCardMode(cur);
        prevMusicMode = cur;
        lastMusicMode = next;
        localMusicModeOverride = next;
        musicModeSwitchedAt = Clock::now();
        musicModeAnimActive = true;
        frame.prevMusicCardMode = cur;
        frame.musicCardMode = next;
        frame.musicModeMix = 0.f;
        opening = true;
        dirty = true;
        activity = Clock::now();
        settings.send(L"musicCardMode", musicCardModeKey(next));
        SetEvent(settings.wake.value);
    }
    int persistentPageIndex = 0;
    int pendingSwitchDir = 1;
    Spring switchSlide{0};
    bool dragging = false, positioning = false, pendingMove = false;
    POINT down{}, grab{}, pendingPos{};
    Volume volume;
    int wheel = 0;
    unsigned delivered = 0;
    UniqueIcon trayIcon;
    WindowRegionKey regionCache{};
    HWND window{};
    Renderer renderer;
    BottomHint bottom;
    TaskbarHost taskbar;
    SideDockHost sideDock;
    multi_monitor::SecondaryHostManager secondaryIslands;
    int snapPreviewEdge = 0; // -1 左边缘预览, +1 右边缘预览, 0 无
    double snapPreviewYRatio = 0.45;
    bool snapPreviewTop = false; // 从侧边/任务栏拖回屏幕顶部时显示蓝色预定位轮廓框
    double snapPreviewTopX = 0.5;
    bool snapPreviewTaskbar = false; // 从顶部/侧边拖向底部任务栏时显示任务栏预定位预览
    double snapPreviewTaskbarPct = 50.0;
    Settings settings;
    QuickDialog quick{settings};
    std::shared_ptr<Media>& media = settings.media;
    MusicPulse musicPulse;
    Frame frame;
    Spring width{250},height{42},radius{21},posY{top};
    IslandMorph morph;
    MorphMode lastMorphMode = MorphMode::Normal;
    Clock::time_point morphOrigin = Clock::now();
    float candidate = 250, lastCompactCfg = 260, lastMaxCompactCfg = 420, lastFontCfg = 14;
    Clock::time_point candidateSince{};
    bool manual = false, dirty = true, reset = false, closing = false, opening = true, powerOrSessionSuspended = false;
    bool prevGlobalClickDown = false, wasExpandedState = false;
    Clock::time_point expandedSince{};
    bool morphing = false, regionDual = false, hiddenMini = false, regionGlow = false, swiping = false;
    float regionW = 0.f, regionH = 0.f, regionY = -1.f;
    UINT dpi = 96;
    render_lifecycle::RenderRecoveryState renderRecovery;
    Clock::time_point clockTick{};
    Clock::time_point activity = Clock::now(), track = activity-std::chrono::seconds(2);
    Clock::time_point sampled = activity;
    Clock::time_point missing = activity;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    IDropTarget* dropTarget = nullptr;
    bool clipboardListening = false;

    static constexpr UINT_PTR motionIdleTimer = 0x6041;
    void preview() {
        auto request = settings.preview.exchange(nullptr);
        if (!request) return;
        std::wstring png;
        if ((renderer.active() || request->progress || request->layout) &&
            fullscreen::allowLiveUpdates({true, manual, settings.locked.load(), settings.fullscreenSuppressed.load()})) {
            // Previews share playback data, never the live dock, drag or morph coordinates.
            Frame sample;
            sample.activity = frame.activity;
            sample.live = frame.live;
            sample.playing = frame.playing;
            sample.progress = frame.progress;
            sample.duration = frame.duration;
            sample.age = frame.age;
            sample.musicPulse = frame.musicPulse;
            sample.wordFraction = frame.wordFraction;
            sample.liked = frame.liked;
            sample.muted = frame.muted;
            sample.volume = frame.volume;
            sample.alternate = frame.alternate;
            if (request->layout) { sample.activity = request->layout; sample.layoutPreview = true; sample.age = 8; }
            sample.dual = request->mode==1;
            const bool previewMusicDual = request->mode == 2 && sample.activity && sample.activity->card == Card::music && !sample.activity->panel;
            const MusicCardMode previewMusicMode = sample.activity ? activeMusicCardMode(*sample.activity) : MusicCardMode::Split;
            sample.musicCardMode = previewMusicMode;
            sample.prevMusicCardMode = previewMusicMode;
            sample.musicModeMix = 1.f;
            const Card previewCard = sample.activity ? sample.activity->card : Card::clock;
            sample.width = request->mode == 2 ? (previewMusicDual ? MusicLayout::expandedWidthFor(previewMusicMode) : ActivityLayout::widthFor(previewCard)) : sample.dual ? 288.f : 250.f;
            sample.height = request->mode == 2 ? (previewMusicDual ? MusicLayout::expandedHeightFor(previewMusicMode) : ActivityLayout::heightFor(previewCard)) : request->mini ? 14.f : 42.f;
            sample.radius = std::min(sample.height/2,request->radius);
            sample.previewGap = request->gap;
            sample.hover = sample.pressed = Control::none;
            sample.rippleAge = 2;
            try {
                if (request->motionStage) {
                    if (!request->follow || (sample.live && !sample.live->key.empty())) {
                        sample.age = request->follow ? frame.age : request->seconds;
                        sample.radius = request->mode == 2 ? request->radius : std::min(21.f, sample.activity->capsuleRadius);
                        png = renderer.motionPreview(sample, !request->follow);
                        request->width = sample.width;
                        request->height = sample.height;
                        request->radius = sample.radius;
                        if (!SetTimer(window, motionIdleTimer, 1800, nullptr)) renderer.releaseMotionPreview();
                    }
                } else {
                    png = renderer.preview(sample,request->progress);
                }
            }
            catch (HRESULT result) {
                if (render_lifecycle::isDeviceLostHresult(static_cast<int32_t>(result))) reset = true;
            } catch (...) {}
        }
        request->image.set_value(std::move(png));
    }

    bool shelfDropTargetHover = false;
    std::unique_ptr<hotkey_engine::HotkeyRuntimeManager> hotkeyManager;
    bool demoTrackHotkeyRegistered = false;
    static constexpr int kKeyboardFocusHotkeyId = 6;
    bool focusHotkeyRegistered = false;
    bool keyboardFocusWindowActive = false;
    HWND previousForegroundWindow = nullptr;
    accessibility::KeyboardNavigationState keyboardNav;
    std::unique_ptr<accessibility::IslandUiaHost> uiaHost;
    accessibility::contrast::HighContrastPalette highContrastPalette = accessibility::contrast::querySystemHighContrastPalette();
    std::wstring lastLiveAnnouncementKey;

    accessibility::IslandAccessibilitySnapshot buildAccessibilitySnapshot() const {
        accessibility::IslandAccessibilitySnapshot snap{};
        snap.activity = frame.activity;
        snap.live = frame.live;
        snap.tier = settings.tier.load(std::memory_order_relaxed);
        snap.visible = window && IsWindowVisible(window) != FALSE && !closing && !powerOrSessionSuspended;
        snap.hiddenStrip = frame.hiddenStrip;
        snap.hiddenMini = hiddenMini;
        snap.dual = frame.dual;
        snap.hasMedia = (media != nullptr);
        snap.playing = frame.playing;
        snap.liked = frame.liked;
        snap.muted = frame.muted;
        snap.progress = frame.progress;
        snap.shelfScrollX = frame.shelfScrollX;
        snap.inlineStrip = (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.stripTiles.empty());
        snap.stripTiles = frame.stripTiles;
        auto isNeteaseSource = [](std::wstring_view src) {
            std::wstring s(src);
            std::ranges::transform(s, s.begin(), towlower);
            return s.find(L"netease") != std::wstring::npos || s.find(L"cloudmusic") != std::wstring::npos;
        };
        snap.likeAllowed = !media || (frame.live && isNeteaseSource(frame.live->source));
        snap.seekAllowed = !media || (frame.live && (frame.live->canSeek || frame.duration > 0.f));
        snap.todoScroll = frame.todoScroll;
        snap.canvasWidthDip = canvasWidth;
        snap.topOffsetDip = top;
        snap.frameWidthDip = frame.width;
        snap.frameHeightDip = frame.height;
        snap.framePosYDip = frame.posY;
        snap.dpiScale = render_lifecycle::dpiScale(dpi);
        if (window) {
            POINT origin{0, 0};
            if (ClientToScreen(window, &origin) != FALSE) {
                snap.windowScreenLeft = static_cast<double>(origin.x);
                snap.windowScreenTop = static_cast<double>(origin.y);
            }
        }
        return snap;
    }

    void syncAccessibilityState(bool emitEvents = true) {
        const auto snap = buildAccessibilitySnapshot();
        const auto tree = accessibility::buildSemanticTree(snap);
        const bool focusUpdated = keyboardNav.syncTree(tree);
        if (!keyboardNav.isFocusActive() && keyboardFocusWindowActive) {
            exitKeyboardFocusMode(false);
        }
        if (uiaHost) {
            uiaHost->syncState(snap, keyboardNav.focusedAutomationId(), emitEvents);
            if (emitEvents && focusUpdated && keyboardNav.isFocusActive()) {
                uiaHost->notifyFocusChanged();
            }
            if (emitEvents) {
                const auto ann = accessibility::computeLiveAnnouncement(snap);
                if (ann.shouldAnnounce && ann.dedupKey != lastLiveAnnouncementKey) {
                    lastLiveAnnouncementKey = ann.dedupKey;
                    uiaHost->announceLiveRegion(ann.text);
                } else if (!ann.shouldAnnounce) {
                    lastLiveAnnouncementKey.clear();
                }
            }
        }
    }

    void enterKeyboardFocusMode(std::wstring_view preferredAutomationId = {}) {
        if (!window || closing || powerOrSessionSuspended || !frame.activity) return;
        const auto snap = buildAccessibilitySnapshot();
        if (!snap.visible) return;
        const auto tree = accessibility::buildSemanticTree(snap);
        if (!keyboardFocusWindowActive) {
            HWND fg = GetForegroundWindow();
            previousForegroundWindow = (fg && fg != window) ? fg : nullptr;
            const LONG_PTR exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
            if ((exStyle & WS_EX_NOACTIVATE) != 0) {
                SetWindowLongPtrW(window, GWL_EXSTYLE, exStyle & ~static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
            }
            keyboardFocusWindowActive = true;
        }
        SetForegroundWindow(window);
        SetFocus(window);
        keyboardNav.enterFocus(tree, preferredAutomationId);
        if (uiaHost) {
            uiaHost->syncState(snap, keyboardNav.focusedAutomationId(), true);
            uiaHost->notifyFocusChanged();
        }
    }

    void exitKeyboardFocusMode(bool restoreForeground) {
        keyboardNav.exitFocus();
        HWND restoreTarget = nullptr;
        if (keyboardFocusWindowActive) {
            keyboardFocusWindowActive = false;
            restoreTarget = std::exchange(previousForegroundWindow, nullptr);
            if (window) {
                const LONG_PTR exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
                if ((exStyle & WS_EX_NOACTIVATE) == 0) {
                    SetWindowLongPtrW(window, GWL_EXSTYLE, exStyle | static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
                }
            }
        } else {
            previousForegroundWindow = nullptr;
        }
        if (uiaHost && !uiaHost->isDisconnected()) {
            uiaHost->syncState(buildAccessibilitySnapshot(), L"", false);
        }
        if (restoreForeground && restoreTarget && IsWindow(restoreTarget) && IsWindowVisible(restoreTarget)) {
            SetForegroundWindow(restoreTarget);
        }
    }

    void dispatchAccessibilityAction(const accessibility::SemanticNode& node) {
        if (!frame.activity || !node.enabled || closing) return;
        const auto& card = *frame.activity;
        switch (node.actionKind) {
        case accessibility::NodeActionKind::ExpandIsland:
            if (frame.hiddenStrip) {
                opening = true;
                activity = Clock::now();
                settings.send(L"expand");
            } else if (hiddenMini) {
                opening = true;
                activity = Clock::now();
                settings.send(L"toggleVisibility");
            } else if (settings.tier == 0) {
                action(1);
            }
            break;
        case accessibility::NodeActionKind::CollapseIsland:
            if (settings.tier != 0) action(1);
            break;
        case accessibility::NodeActionKind::NoticeActivate: {
            const bool isOtp = accessibility::detail::isOtpNotice(card);
            if (isOtp && !settings.name.starts_with(L"LyricIsland.Settings.test.") && OpenClipboard(window)) {
                writeVerificationCodeToOpenClipboard(card.value);
                CloseClipboard();
            } else if (card.notificationClickOpenApp && !card.id.empty()) {
                settings.send(L"activateApp", card.id);
            }
            settings.send(L"dismissNotice");
            break;
        }
        case accessibility::NodeActionKind::NoticeDismiss:
            settings.send(L"dismissNotice");
            break;
        case accessibility::NodeActionKind::TodoComplete:
            if (!node.actionParam.empty()) settings.send(L"todoComplete", node.actionParam);
            break;
        case accessibility::NodeActionKind::ShelfClear:
            settings.send(L"shelfClear");
            if (settings.wake.value) SetEvent(settings.wake.value);
            break;
        case accessibility::NodeActionKind::ShelfRemove:
            if (!node.actionParam.empty()) {
                settings.send(L"shelfRemove", node.actionParam);
                if (settings.wake.value) SetEvent(settings.wake.value);
            }
            break;
        case accessibility::NodeActionKind::ShelfOpen:
            if (!node.actionParam.empty()) {
                settings.send(L"pluginCardClick", L"shelf:main/open:" + node.actionParam);
                if (settings.wake.value) SetEvent(settings.wake.value);
            }
            break;
        case accessibility::NodeActionKind::StripTileActivate:
            if (!node.actionParam.empty()) {
                opening = true;
                hovering = false;
                activity = Clock::now();
                settings.send(L"stripExpand", node.actionParam);
            }
            break;
        case accessibility::NodeActionKind::SeekStep: {
            const float nextProg = std::clamp(frame.progress + 0.05f, 0.f, 1.f);
            frame.progress = nextProg;
            if (media && frame.live) {
                media->enqueue(Control::seek, *frame.live, nextProg * frame.duration);
            }
            break;
        }
        case accessibility::NodeActionKind::AiSessionFocus:
            if (!node.actionParam.empty()) settings.send(L"aiSessionFocus", node.actionParam);
            break;
        case accessibility::NodeActionKind::ApiDisplayOpen:
            if (!node.actionParam.empty()) settings.send(L"apiDisplayOpen", node.actionParam);
            break;
        case accessibility::NodeActionKind::Control:
            if (media && (node.control == Control::previous || node.control == Control::next || node.control == Control::play)) {
                if (frame.live && !frame.live->key.empty()) {
                    media->enqueue(node.control, *frame.live);
                    activity = Clock::now();
                }
                break;
            }
            switch (node.control) {
            case Control::translation: settings.send(L"translation"); break;
            case Control::musicModeSwitch: cycleMusicCardMode(); break;
            case Control::settings:
                settings.send(card.card == Card::timer ? L"settingsFocus" : L"settings");
                break;
            case Control::todoManage: settings.send(L"settingsFocus"); break;
            case Control::residentCenter: settings.send(L"settings"); break;
            case Control::close:
                if (card.card == Card::timer) settings.send(L"delete", card.id, card.revision);
                else if (card.card == Card::todo) settings.send(L"closeTodoIsland");
                else action(1);
                break;
            case Control::todoNew: case Control::residentTodo:
                PostMessageW(window, Settings::quickOpen, 0, 0);
                break;
            case Control::residentFocus: settings.send(L"timerCreate", L"pomodoro"); break;
            case Control::cycle: pendingSwitchDir = 1; settings.send(L"islandCycle"); break;
            case Control::extensionFirst: case Control::extensionSecond: case Control::extensionThird: case Control::extensionFourth:
            case Control::extensionFifth: case Control::extensionSixth: case Control::extensionSeventh: case Control::extensionEighth: {
                const auto actionKey = pluginActionKey(card, node.control);
                if (!actionKey.empty()) {
                    auto cmd = card.id.starts_with(L"ai_session:") ? L"aiSessionAction"
                        : (card.id.starts_with(L"api:") ? L"apiDisplayChoice" : L"pluginCardClick");
                    settings.send(cmd, actionKey);
                }
                break;
            }
            case Control::primary: case Control::auxiliary:
                settings.send(node.control == Control::primary ? card.primary : card.auxiliary, card.id, card.revision);
                break;
            case Control::like:
                if (media) settings.send(L"favoriteTrack");
                else action(7);
                break;
            case Control::previous: case Control::next: action(2); break;
            case Control::play: action(6); break;
            case Control::audio: if (media) audio(0, true); else action(8); break;
            case Control::sessionSwitch:
                if (media && frame.live) {
                    if (frame.live->sessionCount > 1) media->cycleSession();
                    else if (!frame.live->source.empty()) settings.send(L"activateApp", frame.live->source);
                }
                break;
            default: break;
            }
            break;
        case accessibility::NodeActionKind::None:
        default:
            break;
        }
        dirty = true;
        if (settings.wake.value) SetEvent(settings.wake.value);
        syncAccessibilityState(true);
    }

    bool handleKeyDown(WPARAM vk) {
        const auto key = accessibility::keyboardKeyFromWin32Vk(static_cast<uint32_t>(vk));
        if (key == accessibility::KeyboardKey::Unknown) return false;
        const bool shiftPressed = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const auto snap = buildAccessibilitySnapshot();
        const auto tree = accessibility::buildSemanticTree(snap);
        const bool isExpanded = (snap.tier == 2);
        const auto outcome = keyboardNav.handleKeyDown(key, shiftPressed, isExpanded, tree);
        if (!outcome.handled) return false;
        if (outcome.requestCollapse) {
            action(1);
            syncAccessibilityState(true);
            return true;
        }
        if (outcome.requestExitFocus) {
            exitKeyboardFocusMode(true);
            return true;
        }
        if (outcome.focusChanged && uiaHost) {
            uiaHost->syncState(snap, keyboardNav.focusedAutomationId(), true);
            uiaHost->notifyFocusChanged();
        }
        if (outcome.activateNode) {
            dispatchAccessibilityAction(*outcome.activateNode);
        }
        return true;
    }

    void applyPendingHotkeys() {
        auto req = settings.pendingHotkeyApply.exchange(nullptr);
        if (!req) return;
        std::scoped_lock applyLock(req->applyMutex);
        hotkey_engine::HotkeyRegistrationReport report{};
        if (req->cancelled.load(std::memory_order_acquire) ||
            req->generation != settings.hotkeyApplyGeneration.load(std::memory_order_acquire)) {
            report.allSucceeded = false;
            report.errorCode = "HOTKEY_APPLY_TIMEOUT";
            report.messageZh = "热键应用请求已取消，未改写运行时热键";
        } else if (hotkeyManager) {
            report = hotkeyManager->applyConfig(req->config, req->externalQuickHotkey, req->rollbackOnFailure);
            std::scoped_lock lock(settings.hotkeyLock);
            settings.desiredHotkeys = hotkeyManager->activeConfig();
            settings.hotkeyReport = hotkeyManager->report();
            settings.hotkeyReportRevision.store(settings.hotkeyReport.revision, std::memory_order_release);
        } else {
            report.allSucceeded = false;
            report.errorCode = "HOST_NOT_READY";
            report.messageZh = "宿主窗口尚未就绪";
        }
        req->finished.store(true, std::memory_order_release);
        try {
            req->result.set_value(std::move(report));
        } catch (...) {}
    }
    bool sysDragActive = false;
    bool sysDragRejected = false;
    bool topDragReady = false;
    bool regionTopDrag = false;
    bool regionShelfDragHover = false;
    bool fullscreenDirty = true;
    fullscreen::FullscreenGuard fullscreenGuard;
    fullscreen::FullscreenGuard taskbarFullscreenGuard;
    bool lockKeysDirty = true;
    bool rawInputRegistered = false;
    bool dragCaptureHookEnabled = false;
    HWINEVENTHOOK dragCaptureHook = nullptr;
    HWINEVENTHOOK dragProcessHook = nullptr;
    DWORD dragCapturePid = 0;
    HWINEVENTHOOK fsForegroundHook = nullptr;
    HWINEVENTHOOK fsMinimizeHook = nullptr;
    HWINEVENTHOOK fsMoveSizeHook = nullptr;
    HWINEVENTHOOK fsCloakHook = nullptr;
    struct ScopedHookPair {
        HWINEVENTHOOK locationHook = nullptr;
        HWINEVENTHOOK lifecycleHook = nullptr;
    };
    std::map<mm_runtime::HookTargetKey, ScopedHookPair> fsScopedHooks;
    std::vector<std::uint64_t> watchedFullscreenHwnds;
    static inline Host* g_activeHost = nullptr;

    void clearDragProcessHook() {
        if (dragProcessHook) {
            UnhookWinEvent(dragProcessHook);
            dragProcessHook = nullptr;
        }
        dragCapturePid = 0;
    }

    void syncDragCaptureHook(bool enable) {
        if (enable == dragCaptureHookEnabled) return;
        dragCaptureHookEnabled = enable;
        if (enable) {
            if (!dragCaptureHook) {
                dragCaptureHook = SetWinEventHook(EVENT_SYSTEM_CAPTURESTART, EVENT_SYSTEM_CAPTUREEND, nullptr,
                    &Host::onDragCaptureWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            }
        } else {
            clearDragProcessHook();
            if (dragCaptureHook) {
                UnhookWinEvent(dragCaptureHook);
                dragCaptureHook = nullptr;
            }
            onGlobalFileDragChanged(false);
        }
    }

    void syncRawInputRegistration(bool enable) {
        if (!window || enable == rawInputRegistered) return;
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
        rid.usUsage = 0x06;     // HID_USAGE_GENERIC_KEYBOARD
        rid.dwFlags = enable ? RIDEV_INPUTSINK : RIDEV_REMOVE;
        rid.hwndTarget = enable ? window : nullptr;
        if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
            rawInputRegistered = enable;
        }
    }

    void clearAllFullscreenTargetHooks() {
        for (auto& [key, pair] : fsScopedHooks) {
            (void)key;
            if (pair.locationHook) UnhookWinEvent(pair.locationHook);
            if (pair.lifecycleHook) UnhookWinEvent(pair.lifecycleHook);
        }
        fsScopedHooks.clear();
        watchedFullscreenHwnds.clear();
    }

    void syncFullscreenTargetHooks(HWND fgHwnd, std::span<const HWND> triggerHwnds) {
        std::vector<mm_runtime::HookTargetDescriptor> desired;
        desired.reserve(1 + triggerHwnds.size());
        auto pushTarget = [&](HWND target) {
            if (!target || !IsWindow(target)) return;
            DWORD pid = 0;
            const DWORD tid = GetWindowThreadProcessId(target, &pid);
            if (pid == 0 || tid == 0) return;
            desired.push_back(mm_runtime::HookTargetDescriptor{
                static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target)),
                static_cast<std::uint32_t>(pid),
                static_cast<std::uint32_t>(tid),
            });
        };
        pushTarget(fgHwnd);
        for (HWND trig : triggerHwnds) pushTarget(trig);

        std::vector<mm_runtime::HookTargetKey> currentKeys;
        currentKeys.reserve(fsScopedHooks.size());
        for (const auto& [k, v] : fsScopedHooks) {
            (void)v;
            currentKeys.push_back(k);
        }

        const auto diff = mm_runtime::planFullscreenHookPoolDiff(
            desired, currentKeys, static_cast<std::uint32_t>(GetCurrentProcessId()));

        for (const auto& rem : diff.toRemove) {
            if (auto it = fsScopedHooks.find(rem); it != fsScopedHooks.end()) {
                if (it->second.locationHook) UnhookWinEvent(it->second.locationHook);
                if (it->second.lifecycleHook) UnhookWinEvent(it->second.lifecycleHook);
                fsScopedHooks.erase(it);
            }
        }
        for (const auto& add : diff.toAdd) {
            ScopedHookPair pair{};
            pair.locationHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                &Host::onScopedFullscreenWinEvent, add.pid, add.tid, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            pair.lifecycleHook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, nullptr,
                &Host::onScopedFullscreenWinEvent, add.pid, add.tid, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            if (pair.locationHook || pair.lifecycleHook) {
                fsScopedHooks[add] = pair;
            }
        }
        watchedFullscreenHwnds = diff.watchedHwnds;
    }

    void onGlobalFileDragChanged(bool active) {
        if (settings.locked || closing || !window) return;
        if (active) {
            if (!settings.fileShelfEnabled.load(std::memory_order_relaxed)) return;
            // 仅记录系统正在进行 OLE 拖拽，绝不在屏幕中下部立刻弹出/展开灵动岛；
            // 当光标拖至顶部居中热区后，扩大输入区域承接 IDropTarget::DragEnter 并严格校验 CF_HDROP 真实文件。
            // 同一次拖拽的 SysDragImage 图像窗口可能销毁重建（HIDE/DESTROY -> CREATE/SHOW）并再次触发本回调：
            // 这里绝不修改 sysDragRejected，避免被拒的非文件拖拽在图像窗口重建后重新弹岛。
            // sysDragRejected 只由主循环在左键松开（evaluateExternalTopDrag 中 !lbuttonDown）时复位。
            sysDragActive = true;
        } else {
            if (!sysDragActive && !topDragReady && !frame.shelfDragHover) return;
            sysDragActive = false;
            topDragReady = false;
            if (!shelfDropTargetHover && frame.shelfDragHover) {
                frame.shelfDragHover = false;
                settings.send(L"shelfDragHover", L"0");
                if (frame.activity && frame.activity->shelfTiles.empty()) {
                    settings.tier = 0;
                    opening = false;
                }
                SetEvent(settings.wake.value);
                dirty = true;
            } else if (topDragReady != regionTopDrag || frame.shelfDragHover != regionShelfDragHover) {
                dirty = true;
            }
        }
    }

    static void CALLBACK onFullscreenGlobalWinEvent(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD, DWORD) {
        if (!g_activeHost || g_activeHost->closing) return;
        g_activeHost->fullscreenDirty = true;
        g_activeHost->secondaryIslands.markFullscreenDirty();
        if (event == EVENT_SYSTEM_FOREGROUND && g_activeHost->frame.activity &&
            g_activeHost->frame.activity->persistent.avoidMaximized &&
            g_activeHost->frame.persistentShape == persistent::Shape::TierS_Strip) {
            g_activeHost->dirty = true;
        }
    }

    static void CALLBACK onScopedFullscreenWinEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
        if (!g_activeHost || g_activeHost->closing) return;
        if (host_idle::shouldAcceptScopedFullscreenEvent(
                static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(hwnd)),
                static_cast<std::int32_t>(idObject),
                static_cast<std::int32_t>(idChild),
                g_activeHost->watchedFullscreenHwnds)) {
            g_activeHost->fullscreenDirty = true;
            g_activeHost->secondaryIslands.markFullscreenDirty();
        }
    }

    static void CALLBACK onDragCaptureWinEvent(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD idProcess, DWORD) {
        if (!g_activeHost || g_activeHost->closing) return;
        if (event == EVENT_SYSTEM_CAPTURESTART) {
            if (host_idle::shouldMonitorDragProcess(
                    g_activeHost->settings.fileShelfEnabled.load(std::memory_order_relaxed),
                    g_activeHost->settings.locked.load(std::memory_order_relaxed),
                    idProcess,
                    GetCurrentProcessId())) {
                if (g_activeHost->dragCapturePid != idProcess) {
                    g_activeHost->clearDragProcessHook();
                    g_activeHost->dragCapturePid = idProcess;
                    g_activeHost->dragProcessHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr,
                        &Host::onSysDragWinEvent, idProcess, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
                }
                if (FindWindowW(L"SysDragImage", nullptr) != nullptr) {
                    g_activeHost->onGlobalFileDragChanged(true);
                }
            }
        } else if (event == EVENT_SYSTEM_CAPTUREEND) {
            if (g_activeHost->dragCapturePid != 0 && idProcess == g_activeHost->dragCapturePid) {
                g_activeHost->clearDragProcessHook();
                g_activeHost->onGlobalFileDragChanged(false);
            }
        }
    }

    static void CALLBACK onSysDragWinEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
        if (!g_activeHost || idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
        wchar_t cls[64]{};
        if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) <= 0) return;
        if (wcscmp(cls, L"SysDragImage") != 0) return;
        if (event == EVENT_OBJECT_SHOW) {
            g_activeHost->onGlobalFileDragChanged(true);
        } else if (event == EVENT_OBJECT_HIDE) {
            g_activeHost->onGlobalFileDragChanged(false);
        }
    }

    void refreshActivity(bool animate) {
        auto next = settings.activity.load();
        if (!next) return;
        auto old = frame.activity;
        if (!old || old->id!=next->id || old->card!=next->card || old->panel!=next->panel) {
            if (GetCapture()==window) ReleaseCapture();
            frame.hover = frame.pressed = Control::none;
            if (old && old->card != Card::notice && next->card != Card::notice && next->animation) {
                switchSlide = Spring{pendingSwitchDir * 48.0};
                frame.switchOffset = static_cast<float>(switchSlide.position);
            }
            animate = true;
        }
        if (!old || old->card != Card::timer || next->card != Card::timer || old->id != next->id ||
            !old->running || !next->running || !next->animation || next->persistent.reducedMotion) {
            frame.previousClock.clear();
        } else if (old->value != next->value) {
            frame.previousClock = old->value;
            clockTick = Clock::now();
        }
        frame.activity = next;
        frame.dual = next->hasSatellite() || (demoDual && next->satelliteEnabled && !next->mini && next->card==Card::music);
        if (!old || old->center!=next->center || old->topmost!=next->topmost || old->gap!=next->gap ||
            old->display!=next->display || old->floating!=next->floating || old->topFraction!=next->topFraction ||
            (old->card==Card::notice)!=(next->card==Card::notice) || old->dockMode!=next->dockMode) position(false);
        if (animate && !(old && old->card == Card::music && next->card == Card::music && frame.live && frame.live->key.empty())) {
            activity = Clock::now();
            opening = settings.tier!=0;
        }
        dirty = true;
        syncAccessibilityState(true);
    }

    void trayMenu() {
        if (closing || !menuLifecycle.beginMenu()) return;
        struct MenuScope {
            session_lifecycle::ModalMenuLifecycle& lc;
            ~MenuScope() noexcept { lc.endMenu(); }
        } menuScope{menuLifecycle};
        POINT cursor{};
        GetCursorPos(&cursor);
        auto menu = CreatePopupMenu();
        if (!menu) return;
        // 1:1 还原原版 DotIsle 托盘右键菜单（Rust/crates/lyric-native/src/main.rs）
        const auto& card = *frame.activity;
        AppendMenuW(menu, MF_STRING, 1, L"展开灵动岛");
        AppendMenuW(menu, MF_STRING, 2, L"显示 / 隐藏灵动岛");
        AppendMenuW(menu, MF_STRING, 3, L"设置");
        AppendMenuW(menu, MF_STRING | (card.autoStart ? MF_CHECKED : MF_UNCHECKED), 7, L"开机启动");
        const bool notifActive = card.notificationsEnabled && !card.pauseNotifications;
        const wchar_t* notifLabel = !card.notificationsEnabled ? L"开启通知"
            : (card.pauseNotifications ? L"恢复通知（已暂停）" : L"暂停通知（已开启）");
        AppendMenuW(menu, MF_STRING | (notifActive ? MF_CHECKED : MF_UNCHECKED), 6, notifLabel);
        AppendMenuW(menu, MF_STRING, 5, L"重启点屿");
        AppendMenuW(menu, MF_STRING, 4, L"退出");
        SetForegroundWindow(window);
        auto result = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, window, nullptr);
        DestroyMenu(menu);
        PostMessageW(window, WM_NULL, 0, 0);
        if (closing || menuLifecycle.isShutdownRequested()) return;
        switch (result) {
        case 1: settings.send(L"expand"); break;
        case 2: settings.send(L"toggleVisibility"); break;
        case 3: settings.send(L"settings"); break;
        case 7: settings.send(L"toggleAutoStart"); break;
        case 6: settings.send(L"toggleNotifications"); break;
        case 5: {
            if (window) ShowWindow(window, SW_HIDE);
            bottom.clear();
            taskbar.clear(true);
            sideDock.clear(true);
            secondaryIslands.clearAll();
            if (icon.hWnd) { Shell_NotifyIconW(NIM_DELETE, &icon); icon.hWnd = nullptr; }
            wchar_t exe[32768]{};
            if (GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe)) > 0) {
                STARTUPINFOW si{sizeof(si)};
                PROCESS_INFORMATION pi{};
                std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --wait-pid " + std::to_wstring(GetCurrentProcessId());
                if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi)) {
                    CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
                }
                if (pi.hThread) CloseHandle(pi.hThread);
                if (pi.hProcess) CloseHandle(pi.hProcess);
            }
            requestExit();
            break;
        }
        case 4:
            if (window) ShowWindow(window, SW_HIDE);
            bottom.clear();
            taskbar.clear(true);
            sideDock.clear(true);
            secondaryIslands.clearAll();
            if (icon.hWnd) { Shell_NotifyIconW(NIM_DELETE, &icon); icon.hWnd = nullptr; }
            requestExit();
            break;
        }
    }

    void syncProgress() {
        if (!frame.live || frame.pressed==Control::seek) return;
        double extra = frame.playing ? std::min(0.12f,elapsed(sampled))*frame.live->rate : 0.;
        frame.wordFraction = static_cast<float>(std::clamp(frame.live->wordFraction+(frame.live->wordDuration>0 ? extra/frame.live->wordDuration : 0),0.,1.));
        frame.progress = frame.duration ? static_cast<float>(std::min(1.,(frame.live->position+extra)/frame.live->duration)) : 0.f;
    }

    void audio(int delta,bool toggle) {
        if (!media || settings.name.starts_with(L"LyricIsland.Settings.test.")) return;
        volume.apply(delta,toggle);
        frame.volume = volume.level;
        frame.muted = volume.muted;
        dirty = true;
    }

    void scroll(int delta) {
        wheel += delta;
        int steps = wheel/WHEEL_DELTA;
        wheel %= WHEEL_DELTA;
        if (!steps) return;
        const auto& card = *frame.activity;
        if (settings.tier==2 && card.card==Card::extension && card.id==L"shelf:main" && !card.shelfTiles.empty()) {
            const float maxX = ActivityLayout::ShelfGrid::maxScroll(ActivityLayout::width, card.shelfTiles.size());
            frame.shelfScrollX = std::clamp(frame.shelfScrollX + (steps > 0 ? -ActivityLayout::ShelfGrid::step : ActivityLayout::ShelfGrid::step), 0.f, maxX);
            dirty = true;
            return;
        }
        if (settings.tier==2 && card.card==Card::todo && card.todoRows.size()>3) {
            int maxScroll = static_cast<int>(card.todoRows.size()) - 3;
            frame.todoScroll = std::clamp(frame.todoScroll + (steps > 0 ? -1 : 1), 0, maxScroll);
            dirty = true;
            return;
        }
        if (frame.hover==Control::audio) audio(steps*2,false);
        else if (card.swipe || card.persistent.wheelPagingEnabled) {
            pagerScrolledAt = Clock::now();
            const bool isCompactPager = (settings.tier == 0 && frame.persistentShape == persistent::Shape::TierS_Strip && card.persistent.layoutStyle == persistent::LayoutStyle::CompactPager);
            if (isCompactPager) {
                int enabledCount = 0;
                for (const auto& w : card.persistent.widgets) if (w.enabled) ++enabledCount;
                if (enabledCount > 1) {
                    persistentPageIndex = persistent::cyclePageIndex(persistentPageIndex, steps > 0 ? -1 : 1, enabledCount);
                    frame.pagerIndex = persistentPageIndex;
                    frame.pagerTotal = enabledCount;
                }
            } else {
                // 非空闲常驻分页条时，页码圆点严格对应当前实际已激活的灵动岛卡片总数（绝不拿 12 个常驻槽位数充数）
                const int activeCards = std::max(0, card.componentCount);
                if (activeCards > 1) {
                    frame.pagerTotal = activeCards;
                    frame.pagerIndex = (card.componentIndex + (steps > 0 ? activeCards - 1 : 1)) % activeCards;
                } else {
                    frame.pagerTotal = 0;
                    frame.pagerIndex = 0;
                }
            }
            pendingSwitchDir = steps > 0 ? -1 : 1;
            settings.send(L"islandCycle",L"",pendingSwitchDir);
        }
    }

    void refreshMedia() {
        if (!media) return;
        auto current = media->latest.load();
        if (!current || current==frame.live) {
            SetEvent(settings.wake.value);
            return;
        }
        const auto& old = *frame.live;
        bool changed = current->key!=old.key;
        bool content = changed || current->title!=old.title || current->artist!=old.artist || current->line!=old.line || current->translation!=old.translation || current->nextLine!=old.nextLine ||
            current->artwork!=old.artwork || current->playing!=old.playing || current->canSeek!=old.canSeek ||
            current->duration!=old.duration || current->ready!=old.ready || current->failed!=old.failed;
        bool tick = static_cast<int>(current->position)!=static_cast<int>(old.position);
        const bool newWord = old.wordStart!=current->wordStart || old.wordEnd!=current->wordEnd;
        const auto& act = *frame.activity;
        const bool timedFx = act.animation && !act.persistent.reducedMotion &&
            (act.lyricEmoji || act.lyricSnow || act.lyricStars || act.lyricPetals);
        bool highlighting = (act.wordHighlight || act.animatesWords() || timedFx) && (newWord || old.wordFraction!=current->wordFraction);
        if (changed) {
            if (GetCapture()==window) ReleaseCapture();
            if (!current->key.empty()) activity = track = Clock::now();
        } else if (current->line != old.line) {
            activity = Clock::now();
        }
        if (frame.pressed==Control::seek && !current->canSeek) ReleaseCapture();
        frame.live = current;
        settings.live.store(current);
        if (content) settings.send(L"refresh");
        frame.playing = current->playing;
        frame.duration = static_cast<float>(current->duration);
        sampled = Clock::now();
        if (frame.activity->card==Card::music && (content || (tick && settings.tier!=0) || highlighting)) dirty = true;
        if (content) syncAccessibilityState(true);
        if (content || tick) SetEvent(settings.wake.value);
    }

    void action(int id) {
        if (media && id > 5 && (id < 10 || id > 16)) return;
        switch (id) {
        case 1:
            settings.tier = settings.tier==0 ? 2 : 0;
            opening = settings.tier!=0;
            frame.hover = Control::none;
            settings.send(settings.tier!=0 ? L"practiceClickExpand" : L"practiceClickCollapse");
            break;
        case 2:
            if (media) return;
            settings.alternate = frame.alternate = !frame.alternate;
            settings.liked = frame.liked = false;
            settings.seconds = 0;
            frame.progress = 0;
            track = Clock::now();
            break;
        case 3: manual = !manual; settings.manual = manual; settings.send(L"refresh"); break;
        case 4:
            if (media) { pendingSwitchDir = 1; settings.send(L"islandCycle"); return; }
            demoDual = !demoDual;
            refreshActivity(false);
            if (settings.tier==0) opening = frame.dual;
            break;
        case 5: requestExit(); break;
        case 6: settings.playing = frame.playing = !frame.playing; break;
        case 7: settings.liked = frame.liked = !frame.liked; break;
        case 8: settings.muted = frame.muted = !frame.muted; break;
        case 10:
            settings.tier = 2;
            opening = true;
            settings.send(L"hotkeyWorkflow", L"openClipboard");
            break;
        case 11:
            settings.tier = 2;
            opening = true;
            settings.send(L"hotkeyWorkflow", L"openFileShelf");
            break;
        case 12:
            settings.send(L"hotkeyWorkflow", L"approveAiSession");
            break;
        case 13:
            settings.send(L"hotkeyWorkflow", L"rejectAiSession");
            break;
        case 14:
            settings.send(L"hotkeyWorkflow", L"toggleFocusTimer");
            break;
        case 15:
            settings.send(L"hotkeyWorkflow", L"joinActiveMeeting");
            break;
        case 16:
            settings.send(L"hotkeyWorkflow", L"toggleWidgetPeek");
            break;
        default: return;
        }
        dirty = true;
        activity = Clock::now();
        syncAccessibilityState(true);
        SetEvent(settings.wake.value);
    }

    std::wstring pressedPluginAction;
    std::wstring pressedStripTile;
    bool pressedStripExpandable = false;
    int pressedShelfIndex = -1;
    int pressedShelfDelete = -1;
    bool pressedShelfClear = false;

    void pointer(UINT message, LPARAM param) {
        const float scale = dpi/96.f;
        const float xpos = GET_X_LPARAM(param)/scale - (canvasWidth-frame.width)/2;
        const float ypos = GET_Y_LPARAM(param)/scale - top;
        const auto& card = *frame.activity;
        MusicLayout layout(frame.width,scale,activeMusicCardMode(card));
        bool music = card.card==Card::music;
        bool inMain = xpos >= -2.f && xpos <= frame.width + 2.f && ypos >= -2.f && ypos <= frame.height + 2.f;
        bool inSat = settings.tier==0 && frame.dual && frame.height>=33.f && frame.height<=44.f && Satellite::contains(frame.width,xpos,ypos);
        if (!inMain && !inSat && frame.pressed == Control::none && !dragging && !frame.hiddenStrip) return;
        auto hit = Control::surface;
        const float cw = ActivityLayout::widthFor(card.card);
        const float ch = ActivityLayout::heightFor(card.card);
        const float fit = ActivityLayout::fitScale(frame.width, frame.height, card.card);
        const float cardX = (xpos - frame.switchOffset - frame.width / 2) / fit + cw / 2;
        const float cardY = (ypos + top - frame.posY - frame.height / 2) / fit + ch / 2;
        if (settings.tier==2 && frame.height>154) {
            if (!music) hit = ActivityLayout::hit(card, cw, ch, cardX, cardY);
            else hit = card.panel ? panelHit(*card.panel,xpos,ypos) : layout.hit(xpos,ypos);
        } else if (settings.tier==0 && frame.height>=33.f && frame.height<=46.f && ActivityLayout::isCompactAiApproval(card)) {
            const auto [allowBox, rejectBox] = ActivityLayout::compactSessionApprovalBoxes(frame.width, frame.height);
            if (allowBox.contains(xpos, ypos)) hit = Control::extensionFirst;
            else if (rejectBox.contains(xpos, ypos)) hit = Control::extensionSecond;
        }
        if (settings.tier==0 && frame.dual && frame.height>=33.f && frame.height<=44.f && Satellite::contains(frame.width,xpos,ypos)) hit = Control::cycle;
        if (hit==Control::translation && !card.translationButton) hit = Control::none;
        const auto mediaGuardCtx = makeLiveMediaGuardContext(music, media.get(), frame);
        hit = media_guard::filterLiveMediaControlHit(hit, mediaGuardCtx);
        if (message==WM_MOUSEMOVE) {
            TRACKMOUSEEVENT trackMouse{sizeof(trackMouse), TME_LEAVE, window, 0};
            TrackMouseEvent(&trackMouse);
        }
        const float rawX = GET_X_LPARAM(param)/scale, rawY = GET_Y_LPARAM(param)/scale;
        if (!frame.hasCursor || std::abs(frame.cursorX - rawX) >= 0.5f || std::abs(frame.cursorY - rawY) >= 0.5f) {
            frame.hasCursor = true;
            frame.cursorX = rawX;
            frame.cursorY = rawY;
            dirty = true;
        }
        // §5.2 展开长条按格独立命中（必须在 SetCapture 之前处理 display_only 穿透，防止锁死捕获）
        if (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.stripTiles.empty()) {
            int hitTile = -1;
            for (size_t i = 0; i < frame.stripTiles.size(); ++i) {
                const auto& t = frame.stripTiles[i];
                if (xpos >= t.x - 4.f && xpos <= t.x + t.width + 4.f && ypos >= 0.f && ypos <= frame.height) {
                    hitTile = static_cast<int>(i);
                    break;
                }
            }
            const bool stripHoverable = card.hoverExpand && card.persistent.expandTrigger == persistent::ExpandTrigger::Hover &&
                settings.tier==0 && frame.pressed==Control::none && !card.persistent.globalClickThrough;
            int nextHover = (hitTile >= 0 && !frame.stripTiles[static_cast<size_t>(hitTile)].isOverflow &&
                frame.stripTiles[static_cast<size_t>(hitTile)].interactMode == persistent::InteractMode::Expandable) ? hitTile : -1;
            if (frame.stripHoverTile != nextHover) {
                frame.stripHoverTile = nextHover;
                dirty = true;
                if (nextHover >= 0 && stripHoverable && message == WM_MOUSEMOVE) {
                    hoverEntering = true;
                    hoverEnterAt = Clock::now();
                    hoverLeaving = false;
                } else if (nextHover < 0) {
                    hoverEntering = false;
                }
            }
            if (hitTile >= 0 && card.persistent.globalClickThrough) {
                if (GetCapture() == window) ReleaseCapture();
                frame.pressed = Control::none;
                return;
            }
        } else if (frame.stripHoverTile != -1) {
            frame.stripHoverTile = -1;
            dirty = true;
        }
        if (message==WM_LBUTTONDOWN) {
            SetCapture(window);
            dragging = false;
            swiping = false;
            grab = down = {GET_X_LPARAM(param),GET_Y_LPARAM(param)};
            ClientToScreen(window,&down);
            frame.pressed = hit;
            pressedPluginAction = pluginActionKey(card,hit);
            pressedStripTile.clear();
            pressedStripExpandable = false;
            pressedShelfIndex = -1;
            pressedShelfDelete = -1;
            pressedShelfClear = false;
            if (settings.tier==2 && frame.height>154 && card.card==Card::extension && card.id==L"shelf:main") {
                if (!card.shelfTiles.empty() && ActivityLayout::shelfClearBox(ActivityLayout::width).contains(cardX, cardY)) {
                    pressedShelfClear = true;
                } else if (cardX >= ActivityLayout::ShelfGrid::left && cardX <= ActivityLayout::width - ActivityLayout::ShelfGrid::left &&
                           cardY >= ActivityLayout::ShelfGrid::top && cardY <= ActivityLayout::ShelfGrid::top + ActivityLayout::ShelfGrid::cardH + 6.f) {
                    const float maxX = ActivityLayout::ShelfGrid::maxScroll(ActivityLayout::width, card.shelfTiles.size());
                    const float sx = std::clamp(frame.shelfScrollX, 0.f, maxX);
                    for (size_t i = 0; i < card.shelfTiles.size(); ++i) {
                        auto cb = ActivityLayout::ShelfGrid::cardBox(i, sx);
                        if (ActivityLayout::ShelfGrid::deleteHitBox(cb).contains(cardX, cardY)) {
                            pressedShelfDelete = static_cast<int>(i);
                            break;
                        }
                        if (cb.contains(cardX, cardY)) {
                            pressedShelfIndex = static_cast<int>(i);
                            break;
                        }
                    }
                }
            }
            if (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.stripTiles.empty()) {
                for (const auto& t : frame.stripTiles) {
                    if (xpos >= t.x - 4.f && xpos <= t.x + t.width + 4.f && ypos >= 0.f && ypos <= frame.height) {
                        pressedStripTile = t.id;
                        pressedStripExpandable = !t.isOverflow && t.interactMode == persistent::InteractMode::Expandable;
                        break;
                    }
                }
            }
            dirty = true;
        }
        if (frame.hiddenStrip || hiddenMini) {
            TRACKMOUSEEVENT trackMouse{sizeof(trackMouse), TME_LEAVE, window, 0};
            TrackMouseEvent(&trackMouse);
            if (frame.hiddenStrip && card.edgeHoverReveal && !edgeEntering) {
                edgeEntering = true;
                edgeLeaving = false;
                edgeEnterAt = Clock::now();
            }
            if (message == WM_LBUTTONUP && frame.pressed == Control::surface) {
                frame.pressed = Control::none;
                ReleaseCapture();
                if (frame.hiddenStrip) {
                    // 1:1 原版交互：左键点击顶部蓝条直接从蓝条一气呵成展开为大卡片
                    opening = true;
                    activity = Clock::now();
                    settings.send(L"expand");
                } else {
                    opening = true;
                    activity = Clock::now();
                    settings.send(L"toggleVisibility");
                }
            }
            return;
        }
        // 文件中转站悬停态、右上角 × 删除、清空以及按住文件卡片直接 OLE 拖出中转
        if (settings.tier==2 && frame.height>154 && card.card==Card::extension && card.id==L"shelf:main") {
            const float maxX = ActivityLayout::ShelfGrid::maxScroll(ActivityLayout::width, card.shelfTiles.size());
            frame.shelfScrollX = std::clamp(frame.shelfScrollX, 0.f, maxX);
            int nextHoverItem = -1, nextHoverDel = -1;
            if (cardX >= ActivityLayout::ShelfGrid::left && cardX <= ActivityLayout::width - ActivityLayout::ShelfGrid::left &&
                cardY >= ActivityLayout::ShelfGrid::top && cardY <= ActivityLayout::ShelfGrid::top + ActivityLayout::ShelfGrid::cardH + 6.f) {
                for (size_t i = 0; i < card.shelfTiles.size(); ++i) {
                    auto cb = ActivityLayout::ShelfGrid::cardBox(i, frame.shelfScrollX);
                    if (ActivityLayout::ShelfGrid::deleteHitBox(cb).contains(cardX, cardY)) {
                        nextHoverItem = static_cast<int>(i);
                        nextHoverDel = static_cast<int>(i);
                        break;
                    }
                    if (cb.contains(cardX, cardY)) {
                        nextHoverItem = static_cast<int>(i);
                        break;
                    }
                }
            }
            if (frame.shelfHoverItem != nextHoverItem || frame.shelfHoverDelete != nextHoverDel) {
                frame.shelfHoverItem = nextHoverItem;
                frame.shelfHoverDelete = nextHoverDel;
                dirty = true;
            }
            // 按住文件卡片拖动 > 5px：立刻启动原生 Windows OLE 拖出到微信/浏览器/桌面完成中转
            if (pressedShelfIndex >= 0 && static_cast<size_t>(pressedShelfIndex) < card.shelfTiles.size() &&
                message == WM_MOUSEMOVE && GetCapture() == window) {
                POINT cursor{GET_X_LPARAM(param), GET_Y_LPARAM(param)};
                ClientToScreen(window, &cursor);
                if (std::hypot((cursor.x - down.x) / scale, (cursor.y - down.y) / scale) > 5.f) {
                    const auto dragPath = card.shelfTiles[static_cast<size_t>(pressedShelfIndex)].path;
                    pressedShelfIndex = -1;
                    frame.pressed = Control::none;
                    ReleaseCapture();
                    if (!dragPath.empty()) {
                        DWORD dropEffect = DROPEFFECT_NONE;
                        FileShelf::startOleDrag({dragPath}, &dropEffect);
                        if (dropEffect != DROPEFFECT_NONE) {
                            settings.send(L"shelfDragCompleted", dragPath, static_cast<double>(dropEffect));
                            SetEvent(settings.wake.value);
                        }
                    }
                    dirty = true;
                    return;
                }
            }
            if (message == WM_LBUTTONUP && (pressedShelfClear || pressedShelfDelete >= 0 || pressedShelfIndex >= 0)) {
                const bool doClear = pressedShelfClear && ActivityLayout::shelfClearBox(ActivityLayout::width).contains(cardX, cardY);
                const int doDel = pressedShelfDelete;
                pressedShelfClear = false;
                pressedShelfDelete = -1;
                pressedShelfIndex = -1;
                frame.pressed = Control::none;
                if (GetCapture() == window) ReleaseCapture();
                if (doClear) {
                    settings.send(L"shelfClear");
                    SetEvent(settings.wake.value);
                } else if (doDel >= 0 && static_cast<size_t>(doDel) < card.shelfTiles.size() && nextHoverDel == doDel) {
                    settings.send(L"shelfRemove", card.shelfTiles[static_cast<size_t>(doDel)].id);
                    SetEvent(settings.wake.value);
                }
                dirty = true;
                return;
            }
        } else if (frame.shelfHoverItem != -1 || frame.shelfHoverDelete != -1) {
            frame.shelfHoverItem = -1;
            frame.shelfHoverDelete = -1;
            dirty = true;
        }
        int todoRowHit = -1;
        if (settings.tier==2 && frame.height>154 && card.card==Card::todo && !card.todoRows.empty()) {
            const int row = ActivityLayout::todoRowAt(ActivityLayout::width, cardX, cardY);
            int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
            int start = std::clamp(frame.todoScroll, 0, maxScroll);
            if (row >= 0 && start + row < static_cast<int>(card.todoRows.size())) todoRowHit = row;
        }
        if (frame.todoHoverRow != todoRowHit) {
            frame.todoHoverRow = todoRowHit;
            dirty = true;
        }
        if (frame.pressed==Control::surface && GetCapture()==window && message!=WM_LBUTTONDOWN && card.card!=Card::notice) {
            POINT cursor{};
            GetCursorPos(&cursor);
            float horizontal = (cursor.x-down.x)/scale, vertical = (cursor.y-down.y)/scale;
            // 切换活动已改为鼠标滚轮手势，拖拽手势专职「自由浮动」或「三态沿屏边拖拽吸附（顶栏↔侧边↔任务栏）」
            if ((card.floating || card.dragToSideDock) && (dragging || std::hypot(horizontal,vertical)>6)) {
                dragging = true;
                pressedStripTile.clear();
                pressedStripExpandable = false;
                HMONITOR curMon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{sizeof(mi)};
                bool hasMi = GetMonitorInfoW(curMon, &mi) != FALSE;
                const UINT monDpi = queryMonitorDpiOrFallback(curMon, dpi);
                const float sc = render_lifecycle::dpiScale(monDpi);
                const auto dragSnap = hasMi ? evaluateWin32DragSnap(cursor, curMon, monDpi) : mm_runtime::DragSnapResult{};
                double tbPct = dragSnap.taskbarPosPct;
                const bool nearTaskbar = dragSnap.nearTaskbar;
                const bool nearLeft = dragSnap.nearLeft;
                const bool nearRight = dragSnap.nearRight;
                if (dragSnap.valid) {
                    snapPreviewYRatio = dragSnap.sideYRatio;
                }
                if (message==WM_MOUSEMOVE) {
                    if (card.floating) {
                        // 纯自由浮动模式：任意 (x, y) 移动，拖到左右屏边或底部任务栏同样支持吸附切换
                        snapPreviewTaskbar = nearTaskbar;
                        snapPreviewTaskbarPct = tbPct;
                        snapPreviewEdge = nearTaskbar ? 0 : (nearLeft ? -1 : (nearRight ? 1 : 0));
                        pendingPos = {cursor.x-grab.x, cursor.y-grab.y};
                        pendingMove = true;
                        dirty = true;
                    } else if (card.dragToSideDock && hasMi) {
                        // 沿屏边拖拽模式：支持拖向底部任务栏（自动切任务栏模式）、左/右屏边（自动切侧边模式），否则沿顶边滑行或跟手拉下
                        if (nearTaskbar) {
                            snapPreviewTaskbar = true;
                            snapPreviewTaskbarPct = tbPct;
                            snapPreviewEdge = 0;
                            dirty = true;
                        } else if (nearLeft) {
                            snapPreviewTaskbar = false;
                            snapPreviewEdge = -1;
                            dirty = true;
                        } else if (nearRight) {
                            snapPreviewTaskbar = false;
                            snapPreviewEdge = 1;
                            dirty = true;
                        } else {
                            snapPreviewTaskbar = false;
                            snapPreviewEdge = 0;
                            RECT wr{};
                            GetWindowRect(window, &wr);
                            int winW = wr.right - wr.left;
                            int maxClampedX = std::max<int>(mi.rcWork.left, mi.rcWork.right - winW);
                            int clampedX = std::clamp<int>(cursor.x - grab.x, mi.rcWork.left, maxClampedX);
                            // 往下拉超过 44dp 时让灵动岛跟手移动，直觉引导拖往任务栏或侧边
                            int targetY = (vertical > 44.f)
                                ? std::clamp<int>(cursor.y - grab.y, mi.rcWork.top, mi.rcMonitor.bottom - static_cast<int>(64.f * sc))
                                : wr.top;
                            pendingPos = {clampedX, targetY};
                            pendingMove = true;
                            dirty = true;
                        }
                    }
                } else {
                    if (pendingMove) {
                        pendingMove = false;
                        SetWindowPos(window,nullptr,pendingPos.x,pendingPos.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOREDRAW);
                    }
                    dragging = false;
                    frame.pressed = Control::none;
                    ReleaseCapture();
                    const bool commitTaskbar = nearTaskbar || snapPreviewTaskbar;
                    const double commitTbPct = nearTaskbar ? tbPct : snapPreviewTaskbarPct;
                    const int commitEdge = nearLeft ? -1 : (nearRight ? 1 : snapPreviewEdge);
                    const std::wstring targetDisplayId = resolveDisplayIdForMonitor(curMon);
                    snapPreviewTaskbar = false;
                    snapPreviewEdge = 0;
                    if (commitTaskbar) {
                        settings.send(L"taskbarSnap", mm_runtime::encodeDockCommandPayload(L"", targetDisplayId), commitTbPct);
                    } else if (commitEdge != 0) {
                        const std::wstring_view edgeStr = commitEdge > 0 ? L"Right" : L"Left";
                        settings.send(L"sideDockSnap", mm_runtime::encodeDockCommandPayload(edgeStr, targetDisplayId), snapPreviewYRatio);
                    } else if (card.dragToSideDock && !card.floating) {
                        RECT wr{};
                        if (GetWindowRect(window, &wr) && hasMi) {
                            double workW = std::max(1.0, static_cast<double>(mi.rcWork.right - mi.rcWork.left));
                            double cx = ((wr.left + wr.right) * 0.5 - mi.rcWork.left) / workW;
                            settings.send(L"topEdgeMoveX", mm_runtime::encodeDockCommandPayload(L"", targetDisplayId), std::clamp(cx, 0.05, 0.95));
                        }
                        position(false);
                    } else if (card.floating) {
                        settings.send(L"placement");
                        const UINT curDpi = render_lifecycle::sanitizeDpi(GetDpiForWindow(window));
                        const bool dpiChanged = (curDpi != dpi);
                        if (dpiChanged) dpi = curDpi;
                        applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                            render_lifecycle::SystemLifecycleEvent::DragEnded, dpiChanged, false));
                    }
                }
                return;
            }
        }
        if (frame.hover != hit) {
            TRACKMOUSEEVENT trackMouse{sizeof(trackMouse),TME_LEAVE,window,0};
            TrackMouseEvent(&trackMouse);
            hoverLeaving = false;
            frame.hover = hit;
            if (hit==Control::audio) audio(0,false);
            dirty = true;
            const bool allowHover = card.hoverExpand && card.persistent.expandTrigger == persistent::ExpandTrigger::Hover &&
                settings.tier==0 && frame.pressed==Control::none;
            if (message==WM_MOUSEMOVE && hit==Control::surface && allowHover) {
                hoverEntering = true;
                hoverEnterAt = Clock::now();
            }
        }
        if (frame.pressed==Control::seek) {
            float left = card.panel ? card.panel->boxes[6].left+4 : layout.railLeft;
            float length = card.panel ? card.panel->boxes[6].width-8 : layout.railWidth;
            frame.progress = std::clamp((xpos-left)/std::max(length,1.f),0.f,1.f);
            if (!media) settings.seconds = static_cast<int>(std::round(frame.progress*frame.duration));
            dirty = true;
        }
        if (message!=WM_LBUTTONUP) return;
        auto pressed = frame.pressed;
        auto pressedAction = std::exchange(pressedPluginAction,std::wstring{});
        frame.pressed = Control::none;
        ReleaseCapture();
        dirty = true;
        if (!pressedStripTile.empty()) {
            // 常驻长条按格点击：仅“可展开”格打开对应详情卡片；“仅翻页/纯展示”格不展开。
            std::wstring tileId = std::move(pressedStripTile);
            pressedStripTile.clear();
            const bool expandable = std::exchange(pressedStripExpandable, false);
            if (expandable && !card.persistent.globalClickThrough) {
                opening = true;
                hovering = false;
                activity = Clock::now();
                settings.send(L"stripExpand", tileId);
            }
            return;
        }
        pressedStripExpandable = false;
        if (pressed==Control::seek) {
            const auto rel = media_guard::resolveMediaReleaseAction(pressed, hit, mediaGuardCtx);
            if (rel == media_guard::MediaReleaseAction::EnqueueSeek && media && frame.live && !frame.live->key.empty()) {
                media->enqueue(pressed, *frame.live, frame.progress * frame.duration);
            }
            SetEvent(settings.wake.value);
            return;
        }
        if (pressed!=hit) return;
        const auto mediaRelease = media_guard::resolveMediaReleaseAction(pressed, hit, mediaGuardCtx);
        if (mediaRelease == media_guard::MediaReleaseAction::EnqueueTransport) {
            if (media && frame.live && !frame.live->key.empty()) {
                media->enqueue(hit, *frame.live);
                activity = Clock::now();
            }
            return;
        }
        if (mediaRelease == media_guard::MediaReleaseAction::SendFavoriteTrack) {
            settings.send(L"favoriteTrack");
            return;
        }
        if (mediaRelease == media_guard::MediaReleaseAction::DemoActionLike) {
            action(7);
            return;
        }
        if (mediaRelease == media_guard::MediaReleaseAction::DemoActionTrackSwitch) {
            action(2);
            return;
        }
        if (mediaRelease == media_guard::MediaReleaseAction::DemoActionPlayToggle) {
            action(6);
            return;
        }
        if (hit == Control::like || hit == Control::previous || hit == Control::next || hit == Control::play) {
            return;
        }
        switch (hit) {
        case Control::translation: settings.send(L"translation"); break;
        case Control::musicModeSwitch: cycleMusicCardMode(); break;
        case Control::settings:
            settings.send(card.card == Card::timer ? L"settingsFocus" : L"settings");
            break;
        case Control::todoManage: settings.send(L"settingsFocus"); break;
        case Control::residentCenter: settings.send(L"settings"); break;
        case Control::close:
            if (card.card == Card::timer) settings.send(L"delete", card.id, card.revision);
            else if (card.card == Card::todo) settings.send(L"closeTodoIsland");
            else action(1);
            break;
        case Control::todoNew: case Control::residentTodo: PostMessageW(window, Settings::quickOpen, 0, 0); break;
        case Control::residentFocus: settings.send(L"timerCreate", L"pomodoro"); break;
        case Control::cycle: pendingSwitchDir = 1; settings.send(L"islandCycle"); break;
        case Control::extensionFirst: case Control::extensionSecond: case Control::extensionThird: case Control::extensionFourth:
        case Control::extensionFifth: case Control::extensionSixth: case Control::extensionSeventh: case Control::extensionEighth:
            if (!pressedAction.empty() && pressedAction == pluginActionKey(card,hit)) {
                auto cmd = card.id.starts_with(L"ai_session:") ? L"aiSessionAction"
                    : (card.id.starts_with(L"api:") ? L"apiDisplayChoice" : L"pluginCardClick");
                settings.send(cmd, pressedAction);
            }
            break;
        case Control::primary: case Control::auxiliary:
            settings.send(hit==Control::primary ? card.primary : card.auxiliary,card.id,card.revision);
            break;
        case Control::like:
            if (media) settings.send(L"favoriteTrack");
            else action(7);
            break;
        case Control::previous: case Control::next: action(2); break;
        case Control::play: action(6); break;
        case Control::audio: if (media) audio(0,true); else action(8); break;
        case Control::sessionSwitch:
            if (media && frame.live) {
                if (frame.live->sessionCount > 1) media->cycleSession();
                else if (!frame.live->source.empty()) settings.send(L"activateApp",frame.live->source);
            }
            break;
        case Control::surface:
            if (settings.tier==2 && card.card==Card::extension && card.id.starts_with(L"ai_session:")) {
                settings.send(L"aiSessionFocus", card.id.substr(11));
                break;
            }
            if (settings.tier==2 && card.card==Card::extension && card.id.starts_with(L"api:") && !card.displayLink.empty()) {
                settings.send(L"apiDisplayOpen",card.id.substr(4));
                break;
            }
            if (todoRowHit >= 0) {
                int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
                int start = std::clamp(frame.todoScroll, 0, maxScroll);
                if (start + todoRowHit < static_cast<int>(card.todoRows.size())) {
                    settings.send(cardX >= ActivityLayout::width - 96.f ? L"todoSnooze" : L"todoComplete", card.todoRows[start + todoRowHit].id);
                    break;
                }
            }
            if (card.card==Card::notice) {
                bool isOtp = card.device==DeviceKind::none && card.value.size()>=4 && card.value.size()<=8 &&
                    std::ranges::all_of(card.value, [](wchar_t c) { return c>=L'0' && c<=L'9'; });
                if (isOtp && !settings.name.starts_with(L"LyricIsland.Settings.test.") && OpenClipboard(window)) {
                    writeVerificationCodeToOpenClipboard(card.value);
                    CloseClipboard();
                } else if (card.id == L"dotisle:openMail") {
                    settings.send(L"settingsMail");
                } else if (xpos < frame.width - 54.f && card.notificationClickOpenApp && !card.id.empty()) {
                    settings.send(L"activateApp",card.id);
                }
                settings.send(L"dismissNotice");
                break;
            }
            if (card.card==Card::music && media && card.musicClickOpenApp && !card.mini && settings.tier==0 &&
                xpos>=10 && xpos<=40 && ypos>=6 && ypos<=36 && !frame.live->source.empty()) {
                settings.send(L"activateApp",frame.live->source);
                break;
            }
            if (settings.tier!=0 || card.clickAnywhere || card.mini || (xpos>=10 && xpos<=40 && ypos>=6 && ypos<=36)) action(1);
            break;
        default: break;
        }
    }

    void position(bool recreate = true) {
        if (positioning || dragging) return;
        auto list = displays();
        const auto& card = frame.activity;
        auto screen = resolveDisplay(list,card ? card->display : L"");
        if (!screen) return;
        // 通知弹窗恒定固定在屏幕顶部居中，绝不随侧边模式或顶边偏移漂移
        const bool isNotice = (card && card->card == Card::notice);
        double effCenter = isNotice ? 0.5 : (snapPreviewTop ? snapPreviewTopX : (card ? card->center : 0.5));
        bool useCustomX = !isNotice && (snapPreviewTop || (card && (card->floating || card->dragToSideDock)));
        std::vector<mm_runtime::RectPx> allMonBounds;
        allMonBounds.reserve(list.size());
        for (const auto& d : list) {
            const RECT& mb = (d.monitorBounds.right > d.monitorBounds.left && d.monitorBounds.bottom > d.monitorBounds.top)
                ? d.monitorBounds : d.area;
            allMonBounds.push_back({mb.left, mb.top, mb.right, mb.bottom});
        }
        const RECT& targetMonRect = (screen->monitorBounds.right > screen->monitorBounds.left &&
            screen->monitorBounds.bottom > screen->monitorBounds.top) ? screen->monitorBounds : screen->area;
        mm_runtime::IslandPlacementRequest req{};
        req.workArea = {screen->area.left, screen->area.top, screen->area.right, screen->area.bottom};
        req.monitorBounds = {targetMonRect.left, targetMonRect.top, targetMonRect.right, targetMonRect.bottom};
        req.dpi = screen->dpi;
        req.floating = !isNotice && card && card->floating;
        req.useCustomX = useCustomX;
        req.center = effCenter;
        req.topFraction = isNotice ? 0. : (card ? card->topFraction : 0.);
        req.gap = card ? card->gap : 3.;
        req.canvasWidth = static_cast<double>(canvasWidth);
        req.canvasHeight = static_cast<double>(canvasHeight);
        req.topOffset = static_cast<double>(top);
        const auto constrained = mm_runtime::computeConstrainedIslandPlacement(req, allMonBounds);
        RECT bounds{constrained.left, constrained.top, constrained.right, constrained.bottom};
        positioning = true;
        SetWindowPos(window,!card || card->topmost ? HWND_TOPMOST : HWND_NOTOPMOST,bounds.left,bounds.top,
            bounds.right-bounds.left,bounds.bottom-bounds.top,SWP_NOACTIVATE);
        positioning = false;
        auto resolution = render_lifecycle::sanitizeDpi(GetDpiForWindow(window));
        reset |= recreate || resolution!=dpi;
        dpi = resolution;
    }

    void applyLifecycleAction(const render_lifecycle::LifecycleAction& act) {
        if (act.setLocked.has_value()) {
            settings.locked = *act.setLocked;
        }
        if (act.invalidateTopology) {
            secondaryIslands.invalidateTopology();
        }
        if (act.resetBackoff) {
            renderRecovery.reset();
            taskbar.recovery.reset();
            sideDock.recovery.reset();
        }
        if (act.suspendRenderer && !act.resetRenderer) {
            if (!act.setLocked.has_value()) {
                powerOrSessionSuspended = true;
            }
            if (window) {
                if (GetCapture() == window) ReleaseCapture();
                frame.hover = frame.pressed = Control::none;
                exitKeyboardFocusMode(false);
                ShowWindow(window, SW_HIDE);
            }
            if (settings.visible.exchange(false)) SetEvent(settings.wake.value);
            renderer.SuspendRenderer();
            taskbar.clear();
            sideDock.clear();
            secondaryIslands.clearAll();
        } else if (act.resetRenderer || (act.setLocked.has_value() && !*act.setLocked)) {
            powerOrSessionSuspended = false;
        }
        if (act.forceReposition) {
            position(act.resetRenderer);
        } else if (act.resetRenderer) {
            reset = true;
        }
        if (act.markDirty) {
            dirty = true;
        }
        if (act.sendDevicesReset) {
            settings.send(L"devicesReset");
        }
        if (act.sendDisplays) {
            settings.send(L"displays");
        }
    }

    bool registerTrayIcon() {
        if (!icon.hWnd) return true;
        if (Shell_NotifyIconW(NIM_ADD, &icon) != FALSE) return true;
        return Shell_NotifyIconW(NIM_MODIFY, &icon) != FALSE;
    }

    void handleTaskbarCreated(ULONGLONG nowMs) {
        session_lifecycle::handleExplorerRestart(
            trayRecovery,
            static_cast<uint64_t>(nowMs),
            icon.hWnd != nullptr,
            [this] { return registerTrayIcon(); },
            [this] { taskbar.clear(); },
            [this] { sideDock.clear(); },
            [this] {
                secondaryIslands.clearAll();
                secondaryIslands.invalidateTopology();
            },
            [this] {
                fullscreenGuard.reset();
                taskbarFullscreenGuard.reset();
                fullscreenDirty = true;
                if (window && !dragging) position(false);
                dirty = true;
                if (settings.wake.value) SetEvent(settings.wake.value);
            });
    }

    void handleEndSession() {
        sessionEnd.onEndSession(true, [this] {
            requestExit();
            trayRecovery.reset();
            if (icon.hWnd) {
                Shell_NotifyIconW(NIM_DELETE, &icon);
                icon.hWnd = nullptr;
            }
            if (settings.worker.joinable()) {
                if (settings.stop.value) SetEvent(settings.stop.value);
                settings.worker.join();
            }
            if (!settings.data.empty()) {
                session_lifecycle::cleanupLocalApiEndpoint(std::filesystem::path(settings.data));
            }
            PostQuitMessage(0);
        });
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM key, LPARAM param) {
        auto host = reinterpret_cast<Host*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (host) {
            if (host->trayCreated != 0 && message == host->trayCreated) {
                host->handleTaskbarCreated(GetTickCount64());
                return 0;
            }
            switch (message) {
            case WM_QUERYENDSESSION:
                return host->sessionEnd.onQueryEndSession() ? TRUE : FALSE;
            case WM_ENDSESSION:
                if (key != 0) host->handleEndSession();
                return 0;
            case Settings::quickOpen:
                if (fullscreen::allowQuickOpen({true, host->manual, host->settings.locked.load(), host->settings.fullscreenSuppressed.load()})) host->quick.open();
                return 0;
            case Settings::quickReady: host->quick.receive(); return 0;
            case Settings::shelfDragStart: {
                auto paths = host->settings.pendingShelfDrag.exchange(nullptr);
                if (paths && !paths->empty()) {
                    DWORD dropEffect = DROPEFFECT_NONE;
                    FileShelf::startOleDrag(*paths, &dropEffect);
                    if (dropEffect != DROPEFFECT_NONE) {
                        for (const auto& dragged : *paths) {
                            host->settings.send(L"shelfDragCompleted", dragged, static_cast<double>(dropEffect));
                        }
                        SetEvent(host->settings.wake.value);
                    }
                }
                return 0;
            }
            case Settings::clipboardDragStart: {
                auto paths = host->settings.pendingClipboardDrag.exchange(nullptr);
                if (paths && !paths->empty()) {
                    DWORD dropEffect = DROPEFFECT_NONE;
                    FileShelf::startOleDrag(*paths, &dropEffect, DROPEFFECT_COPY);
                }
                return 0;
            }
            case WM_CLIPBOARDUPDATE:
                if (host->settings.clipboardEnabled.load(std::memory_order_relaxed)) {
                    host->settings.send(L"clipboardUpdate");
                    SetEvent(host->settings.wake.value);
                }
                return 0;
            case Settings::previewMessage: host->preview(); return 0;
            case WM_TIMER:
                if (key == motionIdleTimer) {
                    KillTimer(host->window, motionIdleTimer);
                    host->renderer.releaseMotionPreview();
                    return 0;
                }
                break;
            case WM_POWERBROADCAST:
                if (key == PBT_APMSUSPEND) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::PowerSuspend, false, host->dragging));
                } else if (key == PBT_APMRESUMEAUTOMATIC) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::PowerResumeAutomatic, false, host->dragging));
                } else if (key == PBT_APMRESUMESUSPEND) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::PowerResumeSuspend, false, host->dragging));
                }
                return TRUE;
            case Settings::deviceChanged: case WM_DEVICECHANGE:
                if (message==Settings::deviceChanged || key==DBT_DEVICEARRIVAL || key==DBT_DEVICEREMOVECOMPLETE || key==DBT_DEVNODES_CHANGED) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::DeviceChange, false, host->dragging));
                    host->settings.send(L"devicesChanged");
                }
                return TRUE;
            case WM_INPUT: {
                UINT sz = sizeof(RAWINPUT);
                RAWINPUT raw{};
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(param), RID_INPUT, &raw, &sz, sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1) &&
                    raw.header.dwType == RIM_TYPEKEYBOARD &&
                    (raw.data.keyboard.VKey == VK_CAPITAL || raw.data.keyboard.VKey == VK_NUMLOCK)) {
                    host->lockKeysDirty = true;
                }
                return DefWindowProcW(hwnd, message, key, param);
            }
            case Settings::changed:
                host->refreshActivity(key!=0);
                host->fullscreenDirty = true;
                host->lockKeysDirty = true;
                return 0;
            case Settings::hotkeysChanged:
                host->applyPendingHotkeys();
                return 0;
            case WM_WTSSESSION_CHANGE:
                if (key == WTS_SESSION_LOCK) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::SessionLock, false, host->dragging));
                    host->fullscreenDirty = true;
                    host->lockKeysDirty = true;
                    host->settings.send(L"lock");
                } else if (key == WTS_SESSION_UNLOCK) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::SessionUnlock, false, host->dragging));
                    host->fullscreenDirty = true;
                    host->lockKeysDirty = true;
                    host->settings.send(L"unlock");
                } else if (key == WTS_CONSOLE_CONNECT) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::SessionConsoleConnect, false, host->dragging));
                    host->fullscreenDirty = true;
                    host->lockKeysDirty = true;
                } else if (key == WTS_CONSOLE_DISCONNECT) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::SessionConsoleDisconnect, false, host->dragging));
                } else if (key == WTS_REMOTE_CONNECT) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::SessionRemoteConnect, false, host->dragging));
                    host->fullscreenDirty = true;
                    host->lockKeysDirty = true;
                } else if (key == WTS_REMOTE_DISCONNECT) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        render_lifecycle::SystemLifecycleEvent::SessionRemoteDisconnect, false, host->dragging));
                }
                return 0;
            case trayMessage:
                if (param==WM_RBUTTONUP) host->trayMenu();
                if (param==WM_LBUTTONUP) host->settings.send(L"settings");
                return 0;
            case Media::changed: host->refreshMedia(); return 0;
            case WM_CLOSE: host->requestExit(); return 0;
            case WM_DPICHANGED: {
                const UINT newDpi = render_lifecycle::sanitizeDpi(LOWORD(key));
                if (host->dragging) {
                    auto rect = reinterpret_cast<RECT*>(param);
                    host->grab.x = MulDiv(host->grab.x, static_cast<int>(newDpi), static_cast<int>(render_lifecycle::sanitizeDpi(host->dpi)));
                    host->grab.y = MulDiv(host->grab.y, static_cast<int>(newDpi), static_cast<int>(render_lifecycle::sanitizeDpi(host->dpi)));
                    host->dpi = newDpi;
                    if (rect) {
                        SetWindowPos(hwnd,nullptr,rect->left,rect->top,rect->right-rect->left,rect->bottom-rect->top,SWP_NOZORDER|SWP_NOACTIVATE);
                    }
                }
                host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                    render_lifecycle::SystemLifecycleEvent::DpiChange, true, host->dragging));
                return 0;
            }
            case WM_DWMCOLORIZATIONCOLORCHANGED:
                Renderer::notifySystemAccentChanged(static_cast<unsigned>(key & 0xffffffu));
                host->dirty = true;
                return 0;
            case Renderer::asyncAssetReadyMessage:
                host->dirty = true;
                return 0;
            case multi_monitor::SecondaryHostManager::kDpiChangedMessage:
                host->secondaryIslands.invalidateTopology();
                host->dirty = true;
                if (host->settings.wake.value) SetEvent(host->settings.wake.value);
                return 0;
            case Settings::identifyMonitors:
                host->secondaryIslands.identifyMonitors(2000);
                return 0;
            case WM_SYSCOLORCHANGE: case WM_THEMECHANGED:
                host->highContrastPalette = accessibility::contrast::querySystemHighContrastPalette();
                host->dirty = true;
                break;
            case WM_DISPLAYCHANGE: case WM_SETTINGCHANGE:
                host->highContrastPalette = accessibility::contrast::querySystemHighContrastPalette();
                if (message == WM_SETTINGCHANGE && param != 0) {
                    const auto* settingName = reinterpret_cast<const wchar_t*>(param);
                    if (wcscmp(settingName, L"ImmersiveColorSet") == 0) {
                        Renderer::invalidateSystemAccent();
                        host->dirty = true;
                    } else if (mm_runtime::isTaskbarLayoutSettingChange(settingName)) {
                        host->dirty = true;
                        if (host->settings.wake.value) SetEvent(host->settings.wake.value);
                    }
                }
                if (message == WM_SETTINGCHANGE && key == SPI_SETHIGHCONTRAST) {
                    host->dirty = true;
                }
                if (message==WM_DISPLAYCHANGE || key==SPI_SETWORKAREA) {
                    host->applyLifecycleAction(render_lifecycle::evaluateSystemLifecycleEvent(
                        message == WM_DISPLAYCHANGE ? render_lifecycle::SystemLifecycleEvent::DisplayChange : render_lifecycle::SystemLifecycleEvent::WorkAreaChange,
                        false, host->dragging));
                    host->fullscreenDirty = true;
                }
                break;
            case WM_GETOBJECT:
                if (host->uiaHost) {
                    host->syncAccessibilityState(false);
                    if (auto uiaRes = host->uiaHost->handleGetObject(key, param)) {
                        return *uiaRes;
                    }
                }
                break;
            case accessibility::IslandUiaHost::kDefaultAsyncDispatchMessage:
                if (host->uiaHost) host->uiaHost->drainPendingActions();
                return 0;
            case WM_KEYDOWN:
                if (host->handleKeyDown(key)) return 0;
                break;
            case WM_KILLFOCUS:
                host->exitKeyboardFocusMode(false);
                return 0;
            case WM_ACTIVATE:
                if (LOWORD(key) == WA_INACTIVE) host->exitKeyboardFocusMode(false);
                return 0;
            case WM_NCDESTROY:
                host->exitKeyboardFocusMode(false);
                if (host->uiaHost) host->uiaHost->disconnect();
                break;
            case WM_HOTKEY:
                if (static_cast<int>(key) == kKeyboardFocusHotkeyId) {
                    if (host->keyboardFocusWindowActive) host->exitKeyboardFocusMode(true);
                    else host->enterKeyboardFocusMode();
                    return 0;
                }
                host->action(static_cast<int>(key));
                return 0;
            case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
            case WM_NCHITTEST: {
                // 常驻长条里的“仅展示”格（display_only）对鼠标真正穿透，不拦截下方窗口的点击。
                if (host->settings.tier == 0 && !host->dragging &&
                    host->frame.persistentShape == persistent::Shape::TierS_Strip && !host->frame.stripTiles.empty()) {
                    POINT pt{GET_X_LPARAM(param), GET_Y_LPARAM(param)};
                    if (ScreenToClient(hwnd, &pt)) {
                        const float scale = host->dpi / 96.f;
                        const float xpos = pt.x / scale - (canvasWidth - host->frame.width) / 2.f;
                        const float ypos = pt.y / scale - top;
                        const auto& card = *host->frame.activity;
                        for (const auto& tile : host->frame.stripTiles) {
                            if (xpos >= tile.x - 4.f && xpos <= tile.x + tile.width + 4.f && ypos >= 0.f && ypos <= host->frame.height) {
                                if (!tile.isOverflow && persistent::isTileClickThrough(tile.interactMode, card.persistent.globalClickThrough))
                                    return HTTRANSPARENT;
                                break;
                            }
                        }
                    }
                }
                break;
            }
            case WM_MOUSEWHEEL: host->scroll(GET_WHEEL_DELTA_WPARAM(key)); return 0;
            case WM_MOUSEHWHEEL: host->scroll(-GET_WHEEL_DELTA_WPARAM(key)); return 0;
            case WM_RBUTTONUP:
                // 原版行为：右键灵动岛直接隐藏成蓝条/迷你条或恢复显示（带弹簧动画，非弹出菜单）
                if (host->frame.hiddenStrip || host->hiddenMini) {
                    host->opening = true;
                    host->activity = Clock::now();
                    host->settings.send(L"toggleVisibility");
                } else if (!host->frame.activity->taskbar.enabled && host->frame.activity->card != Card::notice) {
                    host->settings.tier = 0;
                    host->opening = false;
                    host->activity = Clock::now();
                    host->settings.send(L"toggleVisibility");
                }
                return 0;
            case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_MOUSEMOVE: host->pointer(message,param); return 0;
            case WM_MOUSELEAVE:
                host->frame.hover = Control::none;
                host->frame.hasCursor = false;
                host->frame.todoHoverRow = -1;
                host->frame.stripHoverTile = -1;
                host->frame.edgePeekHovered = false;
                host->hoverEntering = false;
                host->edgeEntering = false;
                if (host->edgeRevealed) {
                    host->edgeLeaving = true;
                    host->edgeLeaveAt = Clock::now();
                }
                if (host->hovering) {
                    host->hoverLeaving = true;
                    host->hoverLeaveAt = Clock::now();
                }
                host->dirty = true;
                return 0;
            case WM_CAPTURECHANGED:
                if (host->dragging) { host->dragging = false; host->position(false); }
                host->snapPreviewEdge = 0;
                host->snapPreviewTaskbar = false;
                host->pressedStripTile.clear();
                host->pressedStripExpandable = false;
                host->pressedPluginAction.clear();
                host->frame.pressed = Control::none; host->dirty = true; return 0;
            }
        }
        return DefWindowProcW(hwnd,message,key,param);
    }

    void updateInputRegion(bool moving) {
        const auto& card = *frame.activity;
        const bool needGlowPad = !frame.hiddenStrip && !hiddenMini && frame.height >= 36.f &&
            (card.musicGlow || card.timerGlow || card.updateGlow);
        const float scale = dpi/96.f;
        const int guard = needGlowPad ? static_cast<int>(std::ceil(14.f * scale)) : 2;
        regionGlow = needGlowPad;
        regionTopDrag = topDragReady;
        regionShelfDragHover = frame.shelfDragHover;
        if (drag_hotzone::shouldKeepExpandedDragRegion(topDragReady, frame.shelfDragHover)) {
            drag_hotzone::DragRegionInput dragIn{};
            dragIn.canvasWidthDip = canvasWidth;
            dragIn.currentFrameWidthDip = frame.width;
            dragIn.currentFrameHeightDip = frame.height;
            dragIn.currentFramePosYDip = frame.posY;
            dragIn.currentFrameRadiusDip = frame.radius;
            dragIn.targetCardWidthDip = drag_hotzone::kExpandedShelfWidthDip;
            dragIn.targetCardHeightDip = drag_hotzone::kExpandedShelfHeightDip;
            dragIn.targetCardTopDip = top;
            dragIn.targetCardRadiusDip = static_cast<float>(std::min<double>(card.radius, drag_hotzone::kExpandedShelfHeightDip * 0.5));
            dragIn.dpi = dpi;
            dragIn.guardPx = guard;
            const auto uni = drag_hotzone::computeDragActiveUnionRegion(dragIn);
            WindowRegionKey key{};
            key.valid = true;
            key.l1 = uni.primary.left;
            key.r1 = uni.primary.right;
            key.t1 = uni.primary.top;
            key.b1 = uni.primary.bottom;
            key.d1 = uni.primary.diameter;
            key.hasSecond = uni.hasSecond;
            key.secondElliptic = false;
            key.l2 = uni.secondary.left;
            key.r2 = uni.secondary.right;
            key.t2 = uni.secondary.top;
            key.b2 = uni.secondary.bottom;
            key.d2 = uni.secondary.diameter;
            applyWindowRegion(window, key, regionCache);
            morphing = moving;
            regionDual = false;
            regionStrip = false;
            regionW = uni.boundW;
            regionH = uni.boundH;
            regionY = uni.boundY;
            return;
        }
        if (frame.hiddenStrip && !frame.morphActive) {
            WindowRegionKey key{};
            key.valid = true;
            key.l1 = static_cast<int>(std::floor((canvasWidth - 72.f) * 0.5f * scale)) - guard;
            key.r1 = static_cast<int>(std::ceil((canvasWidth + 72.f) * 0.5f * scale)) + guard;
            key.t1 = static_cast<int>(std::floor(std::max(0.f, frame.posY - 3.f) * scale)) - guard;
            key.b1 = static_cast<int>(std::ceil((frame.posY + 10.f) * scale)) + guard;
            key.d1 = 8;
            applyWindowRegion(window, key, regionCache);
            morphing = false;
            regionDual = false;
            regionStrip = true;
            regionW = 72.f;
            regionH = 13.f;
            regionY = frame.posY;
            return;
        }
        regionStrip = false;
        const float span = frame.width;
        const float depth = frame.height;
        const float corner = frame.radius;
        const float yOrigin = frame.posY;
        regionW = span;
        regionH = depth;
        regionY = yOrigin;
        WindowRegionKey key{};
        key.valid = true;
        // 展开卡片（depth > 48dp）采用超椭圆轮廓，严禁 1-bit GDI CreateRoundRectRgn 切伤 45° 圆角导致毛刺锯齿
        const int expandGuard = (depth > 48.f) ? std::max(guard, static_cast<int>(std::ceil(8.f * scale))) : guard;
        key.l1 = static_cast<int>(std::floor((canvasWidth-span)*0.5f*scale))-expandGuard;
        key.r1 = static_cast<int>(std::ceil((canvasWidth+span)*0.5f*scale))+expandGuard;
        key.t1 = static_cast<int>(std::floor(yOrigin*scale))-expandGuard;
        key.b1 = static_cast<int>(std::ceil((yOrigin+depth)*scale))+expandGuard;
        key.d1 = (depth > 48.f) ? 0 : (std::lround(corner*2*scale)+2*guard);
        if (!frame.topSnapPreview && frame.dual && frame.height>=33.f && frame.height<=44.f) {
            const float center = Satellite::center(span);
            const int satPad = std::max(guard, static_cast<int>(std::ceil(4.f * scale)));
            key.hasSecond = true;
            key.secondElliptic = true;
            key.l2 = static_cast<int>(std::floor((center - Satellite::radius) * scale)) - satPad;
            key.r2 = static_cast<int>(std::ceil((center + Satellite::radius) * scale)) + satPad;
            key.t2 = static_cast<int>(std::floor(top * scale)) - satPad;
            key.b2 = static_cast<int>(std::ceil((top + Satellite::radius * 2.f) * scale)) + satPad;
        }
        applyWindowRegion(window, key, regionCache);
        morphing = moving;
        regionDual = frame.dual;
    }

    void open(bool standalone) {
        taskbar.owner = this;
        sideDock.owner = this;
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = procedure;
        wc.hCursor = LoadCursorW(nullptr,IDC_ARROW);
        wc.lpszClassName = L"DotIsle.Core.Poc";
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) throw HRESULT_FROM_WIN32(GetLastError());
        window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            wc.lpszClassName,L"DotIsle POC",WS_POPUP,0,0,static_cast<int>(canvasWidth),static_cast<int>(canvasHeight),nullptr,nullptr,wc.hInstance,nullptr);
        if (!window) throw HRESULT_FROM_WIN32(GetLastError());
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        uiaHost = std::make_unique<accessibility::IslandUiaHost>(
            window,
            accessibility::IslandUiaCallbacks{
                [this](const accessibility::SemanticNode& node) {
                    dispatchAccessibilityAction(node);
                },
                [this](const std::wstring& automationId) {
                    enterKeyboardFocusMode(automationId);
                },
            });
        position();
        if (!settings.start(window,standalone)) { closing = true; return; }
        refreshActivity(false);
        WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION);
        auto aliveGuard = alive;
        dropTarget = FileShelf::createDropTarget(
            [this, aliveGuard](std::vector<std::wstring> paths) {
                if (!aliveGuard || !aliveGuard->load(std::memory_order_acquire)) return;
                shelfDropTargetHover = false;
                sysDragActive = false;
                topDragReady = false;
                if (frame.shelfDragHover) {
                    frame.shelfDragHover = false;
                    settings.send(L"shelfDragHover", L"0");
                }
                frame.hiddenStrip = false;
                hiddenMini = false;
                settings.tier = 2;
                opening = true;
                activity = Clock::now();
                for (const auto& p : paths) settings.send(L"shelfDrop", p);
                SetEvent(settings.wake.value);
                dirty = true;
            },
            [this, aliveGuard](bool entering) {
                if (!aliveGuard || !aliveGuard->load(std::memory_order_acquire)) return;
                if (entering && !settings.fileShelfEnabled.load(std::memory_order_relaxed)) return;
                shelfDropTargetHover = entering;
                if (entering == frame.shelfDragHover) return;
                frame.shelfDragHover = entering;
                if (entering) {
                    // 仅当真正拖入本地文件(CF_HDROP)悬停至灵动岛时才取消隐藏并展开示意投放
                    frame.hiddenStrip = false;
                    hiddenMini = false;
                    settings.tier = 2;
                    opening = true;
                    activity = Clock::now();
                    ShowWindow(window, SW_SHOWNOACTIVATE);
                    settings.send(L"shelfDragHover", L"1");
                } else {
                    settings.send(L"shelfDragHover", L"0");
                    if (frame.activity && frame.activity->shelfTiles.empty()) {
                        settings.tier = 0;
                        opening = false;
                    }
                }
                SetEvent(settings.wake.value);
                dirty = true;
            },
            [this, aliveGuard]() {
                if (!aliveGuard || !aliveGuard->load(std::memory_order_acquire)) return;
                sysDragRejected = true;
                topDragReady = false;
                dirty = true;
            });
        if (dropTarget && FAILED(RegisterDragDrop(window, dropTarget))) {
            dropTarget->Release();
            dropTarget = nullptr;
        }
        secondaryIslands.setDropCallbacks(multi_monitor::SecondaryDropCallbacks{
            .onDrop = [this, aliveGuard](std::vector<std::wstring> paths) {
                if (!aliveGuard || !aliveGuard->load(std::memory_order_acquire)) return;
                shelfDropTargetHover = false;
                if (frame.shelfDragHover) {
                    frame.shelfDragHover = false;
                    settings.send(L"shelfDragHover", L"0");
                }
                frame.hiddenStrip = false;
                hiddenMini = false;
                settings.tier = 2;
                opening = true;
                activity = Clock::now();
                for (const auto& p : paths) settings.send(L"shelfDrop", p);
                SetEvent(settings.wake.value);
                dirty = true;
            },
            .onDragHover = [this, aliveGuard](bool entering) {
                if (!aliveGuard || !aliveGuard->load(std::memory_order_acquire)) return;
                if (entering && !settings.fileShelfEnabled.load(std::memory_order_relaxed)) return;
                shelfDropTargetHover = entering;
                if (entering == frame.shelfDragHover) return;
                frame.shelfDragHover = entering;
                if (entering) {
                    frame.hiddenStrip = false;
                    hiddenMini = false;
                    settings.tier = 2;
                    opening = true;
                    activity = Clock::now();
                    settings.send(L"shelfDragHover", L"1");
                } else {
                    settings.send(L"shelfDragHover", L"0");
                    if (frame.activity && frame.activity->shelfTiles.empty()) {
                        settings.tier = 0;
                        opening = false;
                    }
                }
                SetEvent(settings.wake.value);
                dirty = true;
            },
            .onRejectNonFile = [this, aliveGuard]() {
                if (!aliveGuard || !aliveGuard->load(std::memory_order_acquire)) return;
                dirty = true;
            },
        });
        g_activeHost = this;
        fsForegroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
            &Host::onFullscreenGlobalWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        fsMinimizeHook = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr,
            &Host::onFullscreenGlobalWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        fsMoveSizeHook = SetWinEventHook(EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND, nullptr,
            &Host::onFullscreenGlobalWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        fsCloakHook = SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr,
            &Host::onFullscreenGlobalWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (!settings.name.starts_with(L"LyricIsland.Settings.test.")) {
            syncDragCaptureHook(settings.fileShelfEnabled.load(std::memory_order_relaxed));
        }
        clipboardListening = AddClipboardFormatListener(window) != FALSE;
        if (!settings.name.starts_with(L"LyricIsland.Settings.test.")) {
            icon.cbSize = sizeof(icon);
            icon.uID = 1;
            icon.hWnd = window;
            icon.uFlags = NIF_MESSAGE|NIF_ICON|NIF_TIP;
            icon.uCallbackMessage = trayMessage;
            wchar_t path[32768]{};
            GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
            auto image = std::filesystem::path(path).parent_path()/L"Assets"/L"DotIsle-Tray.ico";
            trayIcon.reset(static_cast<HICON>(LoadImageW(nullptr,image.c_str(),IMAGE_ICON,0,0,LR_LOADFROMFILE|LR_DEFAULTSIZE)));
            icon.hIcon = trayIcon ? trayIcon.get() : LoadIconW(nullptr,IDI_APPLICATION);
            wcscpy_s(icon.szTip,L"点屿 · DotIsle");
            trayRecovery.onTaskbarCreated(GetTickCount64(), registerTrayIcon());
        }
        frame.live = settings.live.load();
        if (frame.live) {
            frame.playing = false;
            frame.progress = frame.duration = 0;
            media->start(window,settings);
        }
        hotkeyManager = std::make_unique<hotkey_engine::HotkeyRuntimeManager>(
            [this](int win32Id, uint32_t mods, uint32_t vk, uint32_t& outSysErr) -> bool {
                if (RegisterHotKey(window, win32Id, static_cast<UINT>(mods), static_cast<UINT>(vk)) != FALSE) {
                    outSysErr = 0;
                    return true;
                }
                outSysErr = static_cast<uint32_t>(GetLastError());
                return false;
            },
            [this](int win32Id) -> bool {
                return UnregisterHotKey(window, win32Id) != FALSE;
            });
        {
            hotkey_engine::HotkeyConfigMap initialHotkeys;
            std::string initialQuick;
            {
                std::scoped_lock lock(settings.hotkeyLock);
                initialHotkeys = settings.desiredHotkeys;
                initialQuick = settings.desiredQuickHotkey;
            }
            const auto report = hotkeyManager->applyConfig(initialHotkeys, initialQuick, false);
            {
                std::scoped_lock lock(settings.hotkeyLock);
                settings.desiredHotkeys = hotkeyManager->activeConfig();
                settings.hotkeyReport = report;
                settings.hotkeyReportRevision.store(report.revision, std::memory_order_release);
            }
            for (const auto& entry : report.entries) {
                if (entry.status == hotkey_engine::RegistrationStatus::Conflict ||
                    entry.status == hotkey_engine::RegistrationStatus::Failed) {
                    std::fprintf(stderr, "Hotkey %s (%s) unavailable (err=%u)\n",
                                 entry.actionId.c_str(), entry.canonicalHotkey.c_str(),
                                 static_cast<unsigned>(entry.systemError));
                }
            }
        }
        if (!media) {
            demoTrackHotkeyRegistered = RegisterHotKey(window, 2, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F8) != FALSE;
            if (!demoTrackHotkeyRegistered) std::fprintf(stderr, "Hotkey Ctrl+Alt+F8 unavailable\n");
        }
        if (!settings.name.starts_with(L"LyricIsland.Settings.test.")) {
            focusHotkeyRegistered = RegisterHotKey(window, kKeyboardFocusHotkeyId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F6) != FALSE;
        }
        syncAccessibilityState(false);
        std::printf("pipe=%ls hotkeys initialized (%zu registered, %zu disabled, %zu failed)\n",
                    settings.name.c_str(),
                    hotkeyManager->report().registeredCount,
                    hotkeyManager->report().disabledCount,
                    hotkeyManager->report().failedCount);
        std::fflush(stdout);
    }

    ~Host() {
        if (alive) alive->store(false, std::memory_order_release);
        syncRawInputRegistration(false);
        syncDragCaptureHook(false);
        clearAllFullscreenTargetHooks();
        if (fsCloakHook) { UnhookWinEvent(fsCloakHook); fsCloakHook = nullptr; }
        if (fsMoveSizeHook) { UnhookWinEvent(fsMoveSizeHook); fsMoveSizeHook = nullptr; }
        if (fsMinimizeHook) { UnhookWinEvent(fsMinimizeHook); fsMinimizeHook = nullptr; }
        if (fsForegroundHook) { UnhookWinEvent(fsForegroundHook); fsForegroundHook = nullptr; }
        if (g_activeHost == this) g_activeHost = nullptr;
        if (window) ShowWindow(window, SW_HIDE);
        if (icon.hWnd) { Shell_NotifyIconW(NIM_DELETE, &icon); icon.hWnd = nullptr; }
        quick.close();
        bottom.clear();
        taskbar.clear(true);
        sideDock.clear(true);
        secondaryIslands.clearAll();
        if (settings.worker.joinable()) {
            SetEvent(settings.stop.value);
            settings.worker.join();
        }
        media.reset();
        NeteaseWindow::shutdownAttentionGuard();
        renderer.ResetRenderer();
        if (window) {
            if (clipboardListening) {
                RemoveClipboardFormatListener(window);
                clipboardListening = false;
            }
            if (dropTarget) {
                RevokeDragDrop(window);
                dropTarget->Release();
                dropTarget = nullptr;
            }
            trayIcon.reset();
            WTSUnRegisterSessionNotification(window);
            if (hotkeyManager) {
                hotkeyManager->unregisterAll();
                hotkeyManager.reset();
            }
            if (demoTrackHotkeyRegistered) {
                UnregisterHotKey(window, 2);
                demoTrackHotkeyRegistered = false;
            }
            if (focusHotkeyRegistered) {
                UnregisterHotKey(window, kKeyboardFocusHotkeyId);
                focusHotkeyRegistered = false;
            }
            exitKeyboardFocusMode(false);
            if (uiaHost) {
                uiaHost->disconnect();
                uiaHost.reset();
            }
            DestroyWindow(window);
            UnregisterClassW(L"DotIsle.Core.Poc",GetModuleHandleW(nullptr));
        }
    }

    void loop() {
        Handle timer(CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS));
        if (!timer.value) timer.value = CreateWaitableTimerExW(nullptr,nullptr,0,TIMER_ALL_ACCESS);
        if (!timer.value) throw HRESULT_FROM_WIN32(GetLastError());
        auto last = Clock::now(), sample = last, next = last;
        float cpu = 0, total = 0;
        unsigned frames = 0;
        bool animate = true;
        bool mediaPaused = false;
        bool prevFsSuppressed = false;
        fullscreenGuard.reset();
        taskbarFullscreenGuard.reset();
        bool lastHideFullscreen = true;
        Clock::time_point renderRetry{};
        std::optional<Clock::time_point> retireRendererAt;
        while (!closing) {
            MSG message{};
            while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
                if (message.message==WM_QUIT) closing = true;
                if (quick.translate(message)) continue;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (closing) break;
            if (icon.hWnd && trayRecovery.isPending()) {
                const uint64_t trayNow = GetTickCount64();
                if (trayRecovery.shouldRetry(trayNow)) {
                    trayRecovery.recordRetryResult(trayNow, registerTrayIcon());
                }
            }
            if (pendingMove) {
                pendingMove = false;
                SetWindowPos(window,nullptr,pendingPos.x,pendingPos.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOREDRAW);
            }
            auto now = Clock::now();
            const auto& pcfgNow = frame.activity->persistent;
            if (hoverEntering && now - hoverEnterAt >= std::chrono::milliseconds(std::clamp(pcfgNow.hoverExpandDelayMs, 150, 600))) {
                hoverEntering = false;
                if (frame.hover == Control::surface && settings.tier == 0) {
                    if (frame.persistentShape == persistent::Shape::TierS_Strip) {
                        if (frame.stripHoverTile >= 0 && static_cast<size_t>(frame.stripHoverTile) < frame.stripTiles.size()) {
                            const auto& tile = frame.stripTiles[static_cast<size_t>(frame.stripHoverTile)];
                            if (tile.interactMode == persistent::InteractMode::Expandable && !frame.activity->persistent.globalClickThrough) {
                                hovering = true;
                                opening = true;
                                activity = now;
                                settings.send(L"stripExpand", tile.id);
                                settings.send(L"practiceHoverExpand");
                            }
                        }
                    } else {
                        hovering = true;
                        settings.send(L"expand");
                        settings.send(L"practiceHoverExpand");
                    }
                }
            }
            if (hoverLeaving && now - hoverLeaveAt >= std::chrono::milliseconds(std::clamp(pcfgNow.collapseDelayMs, 200, 1500))) {
                // §5.3 防误收「左右三角保持区」二次校验
                POINT cur{};
                GetCursorPos(&cur);
                ScreenToClient(window, &cur);
                const float sc = dpi / 96.f;
                const bool keepMusicDual = frame.activity && frame.activity->card == Card::music && !frame.activity->panel;
                const MusicCardMode keepMusicMode = frame.activity ? activeMusicCardMode(*frame.activity) : MusicCardMode::Split;
                const float keepW = keepMusicDual ? MusicLayout::expandedWidthFor(keepMusicMode) : 404.f;
                const float keepH = keepMusicDual ? MusicLayout::expandedHeightFor(keepMusicMode) : 168.f;
                const persistent::RectF sRect{(canvasWidth - 250.f) * 0.5f, top, (canvasWidth + 250.f) * 0.5f, top + 42.f};
                const persistent::RectF mRect{(canvasWidth - keepW) * 0.5f, top, (canvasWidth + keepW) * 0.5f, top + keepH};
                if (persistent::isInsideKeepZone(cur.x / sc, cur.y / sc, sRect, mRect)) {
                    hoverLeaveAt = now;
                } else {
                    hoverLeaving = false;
                    if (hovering) {
                        hovering = false;
                        settings.tier = 0;
                        opening = false;
                        activity = now;
                        dirty = true;
                        settings.send(L"practiceHoverCollapse");
                    }
                }
            }
            if (edgeEntering && now - edgeEnterAt >= std::chrono::milliseconds(160)) {
                edgeEntering = false;
                edgeRevealed = true;
                edgeLeaving = false;
                activity = now;
                dirty = true;
            }
            if (edgeLeaving && now - edgeLeaveAt >= std::chrono::milliseconds(900)) {
                edgeLeaving = false;
                edgeRevealed = false;
                settings.tier = 0;
                dirty = true;
            }
            const bool hideFullscreenCfg = frame.activity ? frame.activity->hideFullscreen : true;
            if (hideFullscreenCfg != lastHideFullscreen) {
                lastHideFullscreen = hideFullscreenCfg;
                if (!hideFullscreenCfg) {
                    fullscreenGuard.reset();
                    taskbarFullscreenGuard.reset();
                }
                fullscreenDirty = true;
            }
            if (!settings.name.starts_with(L"LyricIsland.Settings.test.")) {
                syncDragCaptureHook(settings.fileShelfEnabled.load(std::memory_order_relaxed) && !settings.locked.load(std::memory_order_relaxed));
            }
            if (fullscreenDirty || reset) {
                fullscreenDirty = false;
                secondaryIslands.markFullscreenDirty();
                HMONITOR islandMon = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
                auto fsResult = evaluateFullscreenOnMonitor(islandMon, window, hideFullscreenCfg, fullscreenGuard);
                const bool full = fsResult.fullscreenDetected;
                const bool suppressed = fsResult.active;
                settings.fullscreenTriggerWindow = fsResult.triggerWindow;
                settings.fullscreenTriggerMonitor = fsResult.triggerMonitor;
                const bool detectedChanged = (settings.fullscreen.exchange(full) != full);
                const bool suppressedChanged = (settings.fullscreenSuppressed.exchange(suppressed) != suppressed);
                HWND fgHwnd = GetForegroundWindow();
                if (fgHwnd && fgHwnd != window) {
                    DWORD fgPid = 0;
                    GetWindowThreadProcessId(fgHwnd, &fgPid);
                    if (fgPid != 0 && fgPid != GetCurrentProcessId()) {
                        settings.lastExternalForegroundHwnd.store(reinterpret_cast<uint64_t>(fgHwnd), std::memory_order_relaxed);
                    }
                }
                std::vector<HWND> triggerList;
                if (fsResult.triggerWindow != 0) {
                    triggerList.push_back(reinterpret_cast<HWND>(static_cast<std::uintptr_t>(fsResult.triggerWindow)));
                }
                for (HWND secTrigger : secondaryIslands.activeTriggerWindows(fgHwnd)) {
                    if (secTrigger) triggerList.push_back(secTrigger);
                }
                syncFullscreenTargetHooks(fgHwnd, triggerList);
                if (detectedChanged || suppressedChanged) {
                    std::fprintf(stderr,"Fullscreen: detected=%d suppressed=%d (hwnd=0x%llx, reason=%u)\n",
                        static_cast<int>(full),
                        static_cast<int>(suppressed),
                        static_cast<unsigned long long>(fsResult.triggerWindow),
                        static_cast<unsigned>(fsResult.reason));
                    settings.send(L"refresh");
                    SetEvent(settings.wake.value);
                    dirty = true;
                }
                lockKeysDirty = true;
            }
            {
                fullscreen::RuntimeGateInput osdMonitorGate{};
                osdMonitorGate.enabled = frame.activity->enabled;
                osdMonitorGate.manualHidden = manual;
                osdMonitorGate.sessionLocked = settings.locked.load();
                osdMonitorGate.suppressedByFullscreen = settings.fullscreenSuppressed.load() && hideFullscreenCfg;
                osdMonitorGate.osdEnabled = settings.osdEnabled.load();
                const bool monitor = media && !settings.name.starts_with(L"LyricIsland.Settings.test.") &&
                    fullscreen::allowOsd(osdMonitorGate);
                syncRawInputRegistration(monitor);
                if (monitor) {
                    if (lockKeysDirty || reset) {
                        lockKeysDirty = false;
                        int bits = (GetKeyState(VK_CAPITAL)&1) | ((GetKeyState(VK_NUMLOCK)&1)<<1);
                        int previous = settings.locks.exchange(bits);
                        if (previous>=0) {
                            if ((previous^bits)&1) settings.send(L"caps",bits&1 ? L"on" : L"off");
                            if ((previous^bits)&2) settings.send(L"num",bits&2 ? L"on" : L"off");
                        }
                    }
                } else {
                    settings.locks = -1;
                    lockKeysDirty = false;
                }
            }
            frame.tickMix = frame.previousClock.empty() ? 1.f : std::min(1.f,elapsed(clockTick)/.21f);
            const bool ticking = frame.tickMix < 1.f;
            if (!ticking) frame.previousClock.clear();
            auto snapshot = frame.activity;
            const auto& card = *snapshot;
            const bool isSideMode = (card.dockMode == L"Side" && card.dragToSideDock && !card.floating);
            const bool isTaskbarMode = !isSideMode && card.taskbar.enabled;
            const auto curDockMode = isSideMode
                ? expanded_dock::DockModeKind::Side
                : (isTaskbarMode ? expanded_dock::DockModeKind::Taskbar : expanded_dock::DockModeKind::Top);
            if (lastDockMode.has_value()) {
                const auto transition = expanded_dock::evaluateDockModeTransition(
                    *lastDockMode, curDockMode, settings.tier.load());
                if (transition.modeChanged) {
                    if (transition.shouldCollapseTier) {
                        settings.tier = 0;
                        opening = false;
                    }
                    hovering = hoverEntering = hoverLeaving = false;
                    frame.hover = frame.pressed = Control::none;
                    frame.todoHoverRow = -1;
                    frame.shelfHoverItem = -1;
                    frame.shelfHoverDelete = -1;
                    taskbar.hovered = taskbar.hoverEntering = taskbar.hoverLeaving = false;
                    taskbar.hover = taskbar.pressed = Control::none;
                    sideDock.hovered = sideDock.hoverEntering = sideDock.hoverLeaving = false;
                    sideDock.hover = sideDock.pressed = Control::none;
                    sideDock.springsSeeded = false;
                    dirty = true;
                }
            }
            lastDockMode = curDockMode;
            const bool fsSuppressed = settings.fullscreenSuppressed.load() && card.hideFullscreen;
            const bool sessionPaused = settings.locked.load() || powerOrSessionSuspended;
            bool stripMode = !card.enabled && !isTaskbarMode && !isSideMode && card.hiddenDisplay == L"Strip" && !manual && !fsSuppressed && !sessionPaused;
            bool sideStripMode = !card.enabled && !isTaskbarMode && isSideMode && card.hiddenDisplay == L"Strip" && !manual && !fsSuppressed && !sessionPaused;
            if (!stripMode) { edgeRevealed = edgeEntering = edgeLeaving = false; }
            hiddenMini = false;
            bool suspended = manual || fsSuppressed || sessionPaused || (!card.enabled && !stripMode && !sideStripMode);
            frame.hiddenStrip = stripMode && !edgeRevealed;
            const bool secondaryMusicVisible = fsSuppressed && !isSideMode && !isTaskbarMode &&
                card.multiMonitor.enabled && card.multiMonitor.perMonitorFullscreenHide &&
                secondaryIslands.visibleWindowCount() > 0 && !card.mini;
            const bool taskbarMusicVisible = isTaskbarMode && !fsSuppressed &&
                taskbar.window != nullptr && IsWindowVisible(taskbar.window) != FALSE && taskbar.expanded;
            // 仅在屏幕上存在可见音波或律动光晕时唤醒 40Hz WASAPI 采样，迷你/隐藏/空闲省电态传空源立即休眠
            const bool showMusicPulse = music_pulse::shouldSampleMusicPulse(music_pulse::VisibilityInput{
                .mediaAvailable = static_cast<bool>(media),
                .cardEnabled = card.enabled,
                .manualHidden = manual,
                .sessionPaused = sessionPaused,
                .fullscreenSuppressed = fsSuppressed,
                .playing = frame.playing,
                .hasLiveTrackKey = frame.live && !frame.live->key.empty(),
                .animationEnabled = card.animation,
                .reducedMotion = card.persistent.reducedMotion,
                .isMusicCardOrDualMusic = (card.card == Card::music || (frame.dual && card.secondary == L"music")),
                .miniMode = card.mini,
                .hiddenStrip = frame.hiddenStrip,
                .stopMediaAnimation = card.idleState.stopMediaAnimation,
                .secondaryMusicVisible = secondaryMusicVisible,
                .taskbarMusicVisible = taskbarMusicVisible,
            });
            std::wstring_view audioSource;
            if (showMusicPulse) audioSource = frame.live->source.empty() ? L"*" : std::wstring_view(frame.live->source);
            frame.musicPulse = musicPulse.sample(audioSource);
            if (!fullscreen::allowQuickOpen({card.enabled, manual, sessionPaused, fsSuppressed})) quick.close();
            if (reset || suspended || !fullscreen::allowOsd({card.enabled, manual, sessionPaused, fsSuppressed, settings.osdEnabled.load()})) bottom.clear();
            else {
                try { bottom.update(window, dpi, settings.bottom.load(), renderer, highContrastPalette, keyboardFocusWindowActive); }
                catch (...) { bottom.clear(); }
            }
            bool bottomShown = bottom.window && IsWindowVisible(bottom.window);
            if (settings.bottomVisible.exchange(bottomShown)!=bottomShown) SetEvent(settings.wake.value);

            // 任务栏/侧边/顶部共享实时音乐进度、三模式切换过渡与纯歌词悬停浮层驱动（避免主岛暂停时侧边/任务栏卡死）
            syncProgress();
            const bool sharedEffectiveAnim = card.animation && !card.persistent.reducedMotion;
            const MusicCardMode cfgMusicMode = parseMusicCardMode(card.musicCardMode);
            if (localMusicModeOverride.has_value() && *localMusicModeOverride == cfgMusicMode) {
                localMusicModeOverride.reset();
            }
            const MusicCardMode curMusicMode = activeMusicCardMode(card);
            if (curMusicMode != lastMusicMode) {
                prevMusicMode = lastMusicMode;
                lastMusicMode = curMusicMode;
                musicModeSwitchedAt = now;
                musicModeAnimActive = sharedEffectiveAnim;
                opening = true;
                dirty = true;
            }
            frame.musicCardMode = curMusicMode;
            frame.prevMusicCardMode = prevMusicMode;
            if (musicModeAnimActive && sharedEffectiveAnim) {
                constexpr float kModeAnimSec = 0.28f;
                const float sinceSwitch = std::chrono::duration<float>(now - musicModeSwitchedAt).count();
                if (sinceSwitch >= kModeAnimSec) {
                    frame.musicModeMix = 1.f;
                    prevMusicMode = curMusicMode;
                    frame.prevMusicCardMode = curMusicMode;
                    musicModeAnimActive = false;
                } else {
                    frame.musicModeMix = std::clamp(sinceSwitch / kModeAnimSec, 0.f, 1.f);
                }
            } else {
                musicModeAnimActive = false;
                prevMusicMode = curMusicMode;
                frame.prevMusicCardMode = curMusicMode;
                frame.musicModeMix = 1.f;
            }
            const float lyricsHoverDt = std::clamp(
                std::chrono::duration<float>(now - lyricsHoverTick).count(), 0.f, 0.05f);
            lyricsHoverTick = now;
            bool lyricsHoverAnimating = false;
            const bool anyExpandedMusic = (settings.tier.load() != 0 && card.card == Card::music && !card.panel);
            if (anyExpandedMusic && curMusicMode == MusicCardMode::LyricsOnly) {
                const bool hostHover = (frame.hover != Control::none || frame.pressed != Control::none) ||
                    (isTaskbarMode && (taskbar.hover != Control::none || taskbar.pressed != Control::none)) ||
                    (isSideMode && (sideDock.hover != Control::none || sideDock.pressed != Control::none));
                const float targetHover = hostHover ? 1.f : 0.f;
                if (sharedEffectiveAnim) {
                    const float step = lyricsHoverDt / (targetHover > frame.lyricsHoverMix ? 0.18f : 0.22f);
                    if (frame.lyricsHoverMix < targetHover) {
                        frame.lyricsHoverMix = std::min(targetHover, frame.lyricsHoverMix + step);
                    } else if (frame.lyricsHoverMix > targetHover) {
                        frame.lyricsHoverMix = std::max(targetHover, frame.lyricsHoverMix - step);
                    }
                    if (std::abs(frame.lyricsHoverMix - targetHover) > 0.002f) {
                        lyricsHoverAnimating = true;
                    }
                } else {
                    frame.lyricsHoverMix = targetHover;
                }
            } else {
                frame.lyricsHoverMix = 0.f;
            }

            // 任务栏悬停展开（150ms 停留防误触）与悬停离开自动收起（仅 Hover 模式生效）
            if (taskbar.hoverEntering && now - taskbar.hoverEnterAt >= std::chrono::milliseconds(150)) {
                taskbar.hoverEntering = false;
                if (taskbar.hovered && settings.tier.load() == 0 && card.taskbar.expandTrigger == L"Hover") {
                    settings.tier = 2;
                    activity = now;
                    dirty = true;
                }
            }
            if (taskbar.hoverLeaving && now - taskbar.hoverLeaveAt >= std::chrono::milliseconds(380)) {
                taskbar.hoverLeaving = false;
                if (!taskbar.hovered && settings.tier.load() != 0 && isTaskbarMode &&
                    expanded_dock::parseExpandTriggerKind(card.taskbar.expandTrigger) == expanded_dock::ExpandTriggerKind::Hover) {
                    settings.tier = 0;
                    activity = now;
                    dirty = true;
                }
            }

            const uint64_t nowMs = static_cast<uint64_t>(GetTickCount64());
            // 任务栏模式独立窗口与固定上限画布（720×360 DIP）生命周期管理（事务化切换 + 拖拽磁吸实时预览）
            const bool tbPreviewOnly = snapPreviewTaskbar && !isTaskbarMode && !suspended && !reset;
            bool taskbarActive = (isTaskbarMode || tbPreviewOnly) && !suspended && !reset;
            bool tbSuppressed = false;
            bool tbFullscreenSuppressed = false;
            bool tbIdleHidden = false;
            auto tbPlacementStatus = mm_runtime::TaskbarPlacementStatus::UnsupportedHost;
            if (taskbarActive) {
                auto list = displays();
                if (auto screen = resolveDisplay(list, card.display)) {
                    auto tbProbe = probeTaskbarForMonitor(screen->handle);
                    const bool tbHostSupported = mm_runtime::isTaskbarHostSupported(
                        tbProbe.has_value(),
                        tbProbe ? tbProbe->edge : mm_runtime::TaskbarEdge::None,
                        tbProbe ? tbProbe->isRevealStrip : false);
                    tbFullscreenSuppressed = !tbPreviewOnly && tbHostSupported && shouldSuppressTaskbar(
                        screen->handle,
                        tbProbe,
                        taskbar.window,
                        &taskbarFullscreenGuard,
                        card.hideFullscreen);
                    tbSuppressed = tbFullscreenSuppressed || (!tbPreviewOnly && !tbHostSupported);
                    tbIdleHidden = !tbPreviewOnly && (
                        (card.idleState.phase == idle::Phase::Idle && card.idleState.hideCapsule) ||
                        (media && card.card == Card::music && !card.taskbar.alwaysShow &&
                         card.idleState.phase == idle::Phase::Idle && card.idleState.activeSource == idle::Source::None));
                    if (!tbHostSupported) {
                        taskbarFullscreenGuard.reset();
                        taskbar.clear();
                        tbPlacementStatus = mm_runtime::TaskbarPlacementStatus::UnsupportedHost;
                    } else if (tbFullscreenSuppressed || tbIdleHidden) {
                        taskbar.clear();
                        tbPlacementStatus = mm_runtime::TaskbarPlacementStatus::UnsupportedHost;
                    } else if (taskbar.recovery.canAttempt(nowMs)) {
                        Activity tbCard = card;
                        if (tbPreviewOnly) {
                            tbCard.taskbar.enabled = true;
                            tbCard.taskbar.position = static_cast<float>(snapPreviewTaskbarPct);
                            tbCard.taskbar.autoAvoidIcons = false;
                        }
                        const bool tbWasShown = taskbar.window && IsWindowVisible(taskbar.window);
                        const bool tbPrevExpanded = taskbar.expanded;
                        taskbar.expanded = !tbPreviewOnly && (settings.tier.load() != 0);
                        try {
                            tbPlacementStatus = taskbar.syncPlacement(*screen, tbCard, tbProbe, nowMs, curMusicMode);
                            if (tbPlacementStatus == mm_runtime::TaskbarPlacementStatus::Mounted) {
                                if (taskbar.probe && isBehindTaskbar(taskbar.window, taskbar.probe->hwnd)) {
                                    SetWindowPos(taskbar.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                                }
                                const bool tbNeedsDraw = !tbWasShown || !taskbar.presentation.shouldShowDuringSync() || (tbPrevExpanded != taskbar.expanded) || musicModeAnimActive || lyricsHoverAnimating || dirty || (animate && now >= next);
                                if (tbNeedsDraw) {
                                    Frame tbFrame = frame;
                                    tbFrame.taskbar = true;
                                    tbFrame.taskbarLight = isSystemLightTaskbar();
                                    tbFrame.taskbarHovered = taskbar.hovered;
                                    tbFrame.taskbarExpanded = taskbar.expanded;
                                    tbFrame.taskbarShowControls = taskbar.geom.showControls;
                                    tbFrame.taskbarCapsule = taskbar.geom.capsule;
                                    tbFrame.taskbarCard = taskbar.geom.card;
                                    tbFrame.hasCursor = taskbar.hasCursor;
                                    tbFrame.cursorX = taskbar.cursorX;
                                    tbFrame.cursorY = taskbar.cursorY;
                                    tbFrame.hover = taskbar.hover;
                                    tbFrame.pressed = taskbar.pressed;
                                    tbFrame.width = taskbar.geom.card.width;
                                    tbFrame.height = taskbar.geom.card.height;
                                    tbFrame.radius = std::min(tbFrame.height * 0.5f, card.radius);
                                    const bool tbContinuousAnim = accessibility::shouldAnimateContinuousLoop(card.animation, card.persistent.reducedMotion);
                                    tbFrame.age = tbContinuousAnim ? elapsed(activity) : 8.f;
                                    tbFrame.rippleAge = tbContinuousAnim && card.card == Card::music ? elapsed(track) : 2.f;
                                    applyHighContrastToFrame(tbFrame, highContrastPalette);
                                    tbFrame.hasFocusRect = false;
                                    if (taskbar.keyboardNav.isFocusActive()) {
                                        const Box& fb = taskbar.expanded ? taskbar.geom.card : taskbar.geom.capsule;
                                        tbFrame.hasFocusRect = true;
                                        tbFrame.focusRect = fb;
                                        tbFrame.focusRectRadius = taskbar.expanded ? tbFrame.radius : (fb.height * 0.5f);
                                    }
                                    if (card.card == Card::notice) {
                                        // 顶部通知由主岛独立显示，任务栏微条显示音乐/常驻兜底
                                        auto fallback = std::make_shared<Activity>(card);
                                        fallback->card = Card::music;
                                        tbFrame.activity = fallback;
                                    }
                                    taskbar.syncAccessibility(card.title, false);
                                    if (taskbar.renderer.draw(tbFrame)) {
                                        taskbar.presentWindow();
                                        taskbar.recovery.recordSuccess();
                                        if (card.card != Card::notice) dirty = false;
                                    }
                                }
                            }
                        } catch (HRESULT hr) {
                            tbPlacementStatus = mm_runtime::TaskbarPlacementStatus::CreateFailed;
                            const HRESULT removedReason = taskbar.renderer.deviceRemovedReason();
                            taskbar.clear(true);
                            taskbar.recovery.recordFailure(nowMs, static_cast<int32_t>(hr), static_cast<int32_t>(removedReason));
                            std::fprintf(stderr, "[DotIsle] taskbar host HRESULT 0x%08lX (removed=0x%08lX), backoff %llu ms (#%u)\n",
                                static_cast<unsigned long>(hr), static_cast<unsigned long>(removedReason),
                                static_cast<unsigned long long>(taskbar.recovery.lastDelayMs()), taskbar.recovery.consecutiveFailures());
                        } catch (const winrt::hresult_error& we) {
                            tbPlacementStatus = mm_runtime::TaskbarPlacementStatus::CreateFailed;
                            const HRESULT hr = static_cast<HRESULT>(we.code());
                            const HRESULT removedReason = taskbar.renderer.deviceRemovedReason();
                            taskbar.clear(true);
                            taskbar.recovery.recordFailure(nowMs, static_cast<int32_t>(hr), static_cast<int32_t>(removedReason));
                            std::fprintf(stderr, "[DotIsle] taskbar host winrt 0x%08lX, backoff %llu ms (#%u)\n",
                                static_cast<unsigned long>(hr),
                                static_cast<unsigned long long>(taskbar.recovery.lastDelayMs()), taskbar.recovery.consecutiveFailures());
                        } catch (const std::exception& se) {
                            tbPlacementStatus = mm_runtime::TaskbarPlacementStatus::CreateFailed;
                            const HRESULT removedReason = taskbar.renderer.deviceRemovedReason();
                            taskbar.clear(true);
                            taskbar.recovery.recordFailure(nowMs, render_lifecycle::kHrFail, static_cast<int32_t>(removedReason));
                            std::fprintf(stderr, "[DotIsle] taskbar host std::exception: %s, backoff %llu ms (#%u)\n",
                                se.what(), static_cast<unsigned long long>(taskbar.recovery.lastDelayMs()), taskbar.recovery.consecutiveFailures());
                        } catch (...) {
                            tbPlacementStatus = mm_runtime::TaskbarPlacementStatus::CreateFailed;
                            const HRESULT removedReason = taskbar.renderer.deviceRemovedReason();
                            taskbar.clear(true);
                            taskbar.recovery.recordFailure(nowMs, render_lifecycle::kHrFail, static_cast<int32_t>(removedReason));
                            std::fprintf(stderr, "[DotIsle] taskbar host unexpected error, backoff %llu ms (#%u)\n",
                                static_cast<unsigned long long>(taskbar.recovery.lastDelayMs()), taskbar.recovery.consecutiveFailures());
                        }
                    } else {
                        tbPlacementStatus = mm_runtime::TaskbarPlacementStatus::CreateFailed;
                    }
                } else {
                    taskbar.clear();
                    tbPlacementStatus = mm_runtime::TaskbarPlacementStatus::UnsupportedHost;
                }
            } else {
                taskbarFullscreenGuard.reset();
                taskbar.clear();
            }
            bool tbShown = taskbar.window && IsWindowVisible(taskbar.window);
            if (settings.taskbarVisible.exchange(tbShown) != tbShown) SetEvent(settings.wake.value);
            settings.taskbarSuppressed = tbSuppressed;
            settings.taskbarTopDock = taskbar.topDocked;

            // 侧边吸附方案一独立窗口（36dp 极窄竖胶囊 + 横向内展标准卡片 + 拖拽磁吸预览）
            if (sideDock.hoverEntering && now - sideDock.hoverEnterAt >= std::chrono::milliseconds(150)) {
                sideDock.hoverEntering = false;
                if (sideDock.hovered && settings.tier.load() == 0 && card.sideDock.expandTrigger == L"Hover") {
                    settings.tier = 2;
                    activity = now;
                    dirty = true;
                }
            }
            if (sideDock.hoverLeaving && now - sideDock.hoverLeaveAt >= std::chrono::milliseconds(380)) {
                sideDock.hoverLeaving = false;
                if (!sideDock.hovered && settings.tier.load() != 0 && isSideMode &&
                    expanded_dock::parseExpandTriggerKind(card.sideDock.expandTrigger) == expanded_dock::ExpandTriggerKind::Hover) {
                    settings.tier = 0;
                    activity = now;
                    dirty = true;
                }
            }
            // 唯一常驻真相：必须同时满足开启常驻开关且非 ActiveOnly 模式，顶部/侧边 100% 同步
            const bool residentEnabled = card.keepVisible && (card.persistent.mode != persistent::Mode::ActiveOnly);
            bool quiet = media && card.card==Card::music && !residentEnabled && frame.live->ready &&
                (frame.live->key.empty() || (!frame.playing && card.hidePaused));
            if (!quiet) missing = now;
            // 无播放会话（暂无播放）直接隐藏，暂停隐藏等待 3s（不再受后台周期刷新 activity 干扰导致反复闪现）
            const bool noTrackQuiet = quiet && frame.live->key.empty();
            const bool islandQuietHidden = quiet && settings.tier == 0 && (noTrackQuiet || elapsed(missing) > 3);

            const bool sidePreviewActive = (snapPreviewEdge != 0 && !card.floating &&
                (card.dragToSideDock || card.taskbar.enabled) && !suspended && !reset);
            // 侧边灵动岛严格遵守与顶部完全一致的显示/隐藏规则：
            // 1) 未开启常驻时，无歌/暂停立刻自动隐藏，绝不渲染灰色空封面占位条；
            // 2) 开启常驻时，复用顶部常驻用户启用的全部微件展示；
            // 3) 右键隐藏（!card.enabled）、全屏隐藏、锁屏隐藏与顶部完全一致。
            const bool sideModeActive = (card.dockMode == L"Side" && card.dragToSideDock && !card.floating &&
                (card.enabled || sideStripMode) && !suspended && !reset && (!islandQuietHidden || sideStripMode));
            const bool sideMediaActive = (card.card == Card::music && frame.live && !frame.live->key.empty() &&
                (frame.playing || !card.hidePaused));
            // 仅当当前主活动是音乐时才按空闲/无歌隐藏；番茄钟/待办/AI配额等活跃任务绝不隐藏！
            const bool sideIdleHidden = sideModeActive && !sideStripMode && (card.card == Card::music) &&
                (!residentEnabled ? !sideMediaActive
                                  : (card.idleState.phase == idle::Phase::Idle && card.idleState.hideCapsule));
            bool sideShown = false;
            bool sideMorphMoving = false;
            auto buildEffectivePersistent = [](const Activity& src) {
                auto cfg = src.persistent;
                for (auto& w : cfg.widgets) {
                    if (!w.enabled) continue;
                    if (w.id == L"mic" || w.id == L"pin") w.enabled = false;
                    else if (w.id == L"weather" && src.residentWeatherTemp <= -900) w.enabled = false;
                    else if (w.id == L"ai_quota" && src.residentQuotaPct < 0 && src.residentGauges.empty()) w.enabled = false;
                    else if (w.id == L"battery" && src.residentHostBattery < 0) w.enabled = false;
                    else if (w.id == L"devices" && src.residentDeviceBattery < 0) w.enabled = false;
                    else if (w.id == L"system_load" && src.residentCpu < 0 && src.residentMem < 0) w.enabled = false;
                    else if (w.id == L"cpu" && src.residentCpu < 0) w.enabled = false;
                    else if (w.id == L"gpu" && src.residentGpu < 0 && src.residentGpuVramGib < 0.0) w.enabled = false;
                    else if (w.id == L"memory" && src.residentMem < 0) w.enabled = false;
                    else if (w.id == L"network" && src.residentNetRxKbps < 0.0 && src.residentNetTxKbps < 0.0) w.enabled = false;
                    else if (w.id == L"disk" && src.residentDiskReadKbps < 0.0 && src.residentDiskWriteKbps < 0.0) w.enabled = false;
                }
                return cfg;
            };
            if (sidePreviewActive || (sideModeActive && !sideIdleHidden)) {
                auto list = displays();
                if (auto screen = resolveDisplay(list, card.display)) {
                    // 与顶部常驻 100% 一致：Card::clock（常驻卡）或无歌/停止/暂停音乐态，开启常驻立刻切回常驻微件视图，绝不落入播歌态画灰封面！
                    const bool sideMediaPlaying = (card.card == Card::music && frame.playing && frame.live && !frame.live->key.empty());
                    const bool isIdle = !sideStripMode && residentEnabled && (
                        card.card == Card::clock ||
                        (card.card == Card::music && (!sideMediaPlaying || card.idleState.phase == idle::Phase::Idle))
                    );
                    const bool noLyric = !sideStripMode && !isIdle && card.card == Card::music && frame.live && frame.live->line.empty() && !frame.live->key.empty();

                    // 侧边常驻 100% 复用顶部常驻用户启用的微件列表与排序，没数据的自动跳过不占坑
                    std::vector<persistent::StripTile> sideIdleTiles;
                    int sideOverflow = 0;
                    float idleCapH = sidedock::kCapsuleHeightIdle;
                    if (isIdle) {
                        auto eff = buildEffectivePersistent(card);
                        MONITORINFO smi{sizeof(smi)};
                        RECT sWork = screen->area;
                        if (GetMonitorInfoW(screen->handle, &smi)) sWork = smi.rcWork;
                        const double sScale = std::max(1.0, static_cast<double>(screen->dpi ? screen->dpi : 96) / 96.0);
                        const float workHDp = static_cast<float>((sWork.bottom - sWork.top) / sScale);
                        const float maxSideH = std::min(sidedock::kCanvasHeight - 24.f, std::max(168.f, workHDp - 40.f));
                        const float satReserve = card.hasSatellite() ? 20.f : 0.f;
                        const float topPad = 8.f;
                        const float botPad = 8.f + satReserve;
                        const float tileGap = 4.f;

                        std::vector<persistent::WidgetEntry> activeWidgets;
                        for (const auto& w : eff.widgets) {
                            if (w.enabled) activeWidgets.push_back(w);
                        }
                        if (activeWidgets.empty()) {
                            activeWidgets.push_back({L"clock", true, persistent::InteractMode::DisplayOnly});
                        }

                        float curY = topPad;
                        for (size_t wi = 0; wi < activeWidgets.size(); ++wi) {
                            const auto& w = activeWidgets[wi];
                            const float th = sidedock::sideTileHeight(w.id);
                            const float gap = sideIdleTiles.empty() ? 0.f : tileGap;
                            const bool hasMore = (wi + 1 < activeWidgets.size());
                            const float overflowNeed = hasMore ? (tileGap + sidedock::sideTileHeight(L"overflow")) : 0.f;
                            if (!sideIdleTiles.empty() && (curY + gap + th + overflowNeed + botPad > maxSideH)) {
                                sideOverflow = static_cast<int>(activeWidgets.size() - wi);
                                persistent::StripTile ov{};
                                ov.id = L"overflow";
                                ov.x = curY + tileGap;
                                ov.width = sidedock::sideTileHeight(L"overflow");
                                ov.isOverflow = true;
                                sideIdleTiles.push_back(ov);
                                curY = ov.x + ov.width;
                                break;
                            }
                            persistent::StripTile st{};
                            st.id = w.id;
                            st.x = curY + gap;
                            st.width = th;
                            st.interactMode = w.interactMode;
                            sideIdleTiles.push_back(st);
                            curY = st.x + st.width;
                        }
                        idleCapH = std::clamp(curY + botPad, 76.f, maxSideH);
                    }

                    const float capW = isIdle ? sidedock::kCapsuleWidthIdle : sidedock::kCapsuleWidth;
                    float capH = sidePreviewActive
                        ? sidedock::kCapsuleHeightMedia
                        : (isIdle ? idleCapH : (noLyric ? sidedock::kCapsuleHeightInstrumental : sidedock::kCapsuleHeightMedia));
                    sideDock.idleTiles = sideIdleTiles;
                    sideDock.expanded = !sidePreviewActive && !sideStripMode && (settings.tier.load() != 0);
                    double sdDt = std::clamp(std::chrono::duration<double>(now - sideDock.lastAnimTick).count(), 0.001, 0.033);
                    sideDock.lastAnimTick = now;

                    if (sideDock.recovery.canAttempt(nowMs)) {
                        try {
                            if (sideDock.syncPlacement(*screen, card, sidePreviewActive, snapPreviewEdge > 0, snapPreviewYRatio, capH, capW, curMusicMode)) {
                                // 目标盒与圆角：正常竖胶囊 / 展开卡片 / 右键隐藏竖蓝条（6x72dp）三态统一四轴弹簧驱动
                                Box targetBox = sideDock.place.capsule;
                                double targetRad = sidedock::kInnerCornerRadius;
                                if (sideStripMode) {
                                    const float sw = 6.f, sh = 72.f;
                                    const float sx = sideDock.place.rightEdge ? (sideDock.place.surfaceW - sw) : 0.f;
                                    const float sy = sideDock.place.capsule.top + (sideDock.place.capsule.height - sh) * 0.5f;
                                    targetBox = {sx, sy, sw, sh};
                                    targetRad = 3.0;
                                } else if (sideDock.expanded) {
                                    targetBox = sideDock.place.card;
                                    targetRad = std::min(targetBox.height * 0.5f, card.radius);
                                }

                                const double targetExpand = (!sideStripMode && sideDock.expanded) ? 1.0 : 0.0;
                                const double targetHide = sideStripMode ? 1.0 : 0.0;
                                const bool reduceSideMotion = card.card != Card::music && card.persistent.reducedMotion;
                                if (!sideDock.springsSeeded || !card.animation || reduceSideMotion || sidePreviewActive || sideDock.dragging) {
                                    sideDock.springX = Spring{targetBox.left};
                                    sideDock.springY = Spring{targetBox.top};
                                    sideDock.springW = Spring{targetBox.width};
                                    sideDock.springH = Spring{targetBox.height};
                                    sideDock.springR = Spring{targetRad};
                                    sideDock.expandSpring = Spring{targetExpand};
                                    sideDock.hideSpring = Spring{targetHide};
                                    sideDock.springsSeeded = true;
                                } else {
                                    bool openingAnim = sideDock.expanded && !sideStripMode;
                                    sideMorphMoving |= sideDock.springX.step(targetBox.left, sdDt, openingAnim, card.motion);
                                    sideMorphMoving |= sideDock.springY.step(targetBox.top, sdDt, openingAnim, card.motion);
                                    sideMorphMoving |= sideDock.springW.step(targetBox.width, sdDt, openingAnim, card.motion);
                                    sideMorphMoving |= sideDock.springH.step(targetBox.height, sdDt, openingAnim, card.motion);
                                    sideMorphMoving |= sideDock.springR.step(targetRad, sdDt, openingAnim, card.motion);
                                    sideMorphMoving |= sideDock.expandSpring.step(targetExpand, sdDt, openingAnim, card.motion);
                                    sideMorphMoving |= sideDock.hideSpring.step(targetHide, sdDt, !sideStripMode, card.motion);
                                }

                                Box morphBox{
                                    static_cast<float>(sideDock.springX.position),
                                    static_cast<float>(sideDock.springY.position),
                                    std::max(4.f, static_cast<float>(sideDock.springW.position)),
                                    std::max(16.f, static_cast<float>(sideDock.springH.position))
                                };
                                const float curMix = static_cast<float>(std::clamp(sideDock.expandSpring.position, 0.0, 1.0));
                                const float curHide = static_cast<float>(std::clamp(sideDock.hideSpring.position, 0.0, 1.0));
                                sideDock.updateInputRegion(morphBox, sidePreviewActive);

                                const bool sideWasShown = sideDock.window && IsWindowVisible(sideDock.window);
                                const bool sideNeedsDraw = !sideWasShown || !sideDock.presentation.shouldShowDuringSync() || sideMorphMoving || sidePreviewActive || musicModeAnimActive || lyricsHoverAnimating || dirty || (animate && now >= next);
                                if (sideNeedsDraw) {
                                    Frame sdFrame = frame;
                                    sdFrame.sideDock = true;
                                    sdFrame.sidePreview = sidePreviewActive;
                                    sdFrame.sideHiddenStrip = sideStripMode;
                                    sdFrame.sideRight = sideDock.place.rightEdge;
                                    sdFrame.sideExpanded = (curMix > 0.5f);
                                    sdFrame.sideExpandMix = curMix;
                                    sdFrame.sideHideMix = curHide;
                                    sdFrame.sideMorphBox = morphBox;
                                    sdFrame.sideMorphRadius = static_cast<float>(sideDock.springR.position);
                                    sdFrame.sideStackUp = sideDock.place.stackUp;
                                    sdFrame.sideCapsule = sideDock.place.capsule;
                                    sdFrame.sideCard = sideDock.place.card;
                                    sdFrame.stripTiles = std::move(sideIdleTiles);
                                    sdFrame.stripOverflowCount = sideOverflow;
                                    sdFrame.hasCursor = sideDock.hasCursor;
                                    sdFrame.cursorX = sideDock.cursorX;
                                    sdFrame.cursorY = sideDock.cursorY;
                                    sdFrame.hover = sideDock.hover;
                                    sdFrame.pressed = sideDock.pressed;
                                    sdFrame.width = sideDock.place.card.width;
                                    sdFrame.height = sideDock.place.card.height;
                                    sdFrame.radius = std::min(sdFrame.height * 0.5f, card.radius);
                                    const bool sdContinuousAnim = accessibility::shouldAnimateContinuousLoop(card.animation, card.persistent.reducedMotion);
                                    sdFrame.age = sdContinuousAnim ? elapsed(activity) : 8.f;
                                    sdFrame.rippleAge = sdContinuousAnim && card.card == Card::music ? elapsed(track) : 2.f;
                                    applyHighContrastToFrame(sdFrame, highContrastPalette);
                                    sdFrame.hasFocusRect = false;
                                    if (sideDock.keyboardNav.isFocusActive()) {
                                        const Box& fb = sideDock.expanded ? sideDock.place.card : sideDock.place.capsule;
                                        sdFrame.hasFocusRect = true;
                                        sdFrame.focusRect = fb;
                                        sdFrame.focusRectRadius = sideDock.expanded ? sdFrame.radius : (fb.width * 0.5f);
                                    }
                                    if (card.card == Card::notice) {
                                        // 通知弹窗恒定由顶部主岛在屏幕上方独立弹出，侧边保持原本的音乐/常驻展示
                                        auto fallback = std::make_shared<Activity>(card);
                                        fallback->card = Card::music;
                                        sdFrame.activity = fallback;
                                    }
                                    sideDock.syncAccessibility(card.title, false);
                                    if (sideDock.renderer.draw(sdFrame)) {
                                        sideDock.presentWindow();
                                        sideDock.recovery.recordSuccess();
                                        if (!sidePreviewActive && card.card != Card::notice) dirty = false;
                                    }
                                }
                                sideShown = sideDock.window && IsWindowVisible(sideDock.window);
                            }
                        } catch (HRESULT hr) {
                            const HRESULT removedReason = sideDock.renderer.deviceRemovedReason();
                            sideDock.clear(true);
                            sideDock.recovery.recordFailure(nowMs, static_cast<int32_t>(hr), static_cast<int32_t>(removedReason));
                            std::fprintf(stderr, "[DotIsle] sideDock host HRESULT 0x%08lX (removed=0x%08lX), backoff %llu ms (#%u)\n",
                                static_cast<unsigned long>(hr), static_cast<unsigned long>(removedReason),
                                static_cast<unsigned long long>(sideDock.recovery.lastDelayMs()), sideDock.recovery.consecutiveFailures());
                        } catch (const winrt::hresult_error& we) {
                            const HRESULT hr = static_cast<HRESULT>(we.code());
                            const HRESULT removedReason = sideDock.renderer.deviceRemovedReason();
                            sideDock.clear(true);
                            sideDock.recovery.recordFailure(nowMs, static_cast<int32_t>(hr), static_cast<int32_t>(removedReason));
                            std::fprintf(stderr, "[DotIsle] sideDock host winrt 0x%08lX, backoff %llu ms (#%u)\n",
                                static_cast<unsigned long>(hr),
                                static_cast<unsigned long long>(sideDock.recovery.lastDelayMs()), sideDock.recovery.consecutiveFailures());
                        } catch (const std::exception& se) {
                            const HRESULT removedReason = sideDock.renderer.deviceRemovedReason();
                            sideDock.clear(true);
                            sideDock.recovery.recordFailure(nowMs, render_lifecycle::kHrFail, static_cast<int32_t>(removedReason));
                            std::fprintf(stderr, "[DotIsle] sideDock host std::exception: %s, backoff %llu ms (#%u)\n",
                                se.what(), static_cast<unsigned long long>(sideDock.recovery.lastDelayMs()), sideDock.recovery.consecutiveFailures());
                        } catch (...) {
                            const HRESULT removedReason = sideDock.renderer.deviceRemovedReason();
                            sideDock.clear(true);
                            sideDock.recovery.recordFailure(nowMs, render_lifecycle::kHrFail, static_cast<int32_t>(removedReason));
                            std::fprintf(stderr, "[DotIsle] sideDock host unexpected error, backoff %llu ms (#%u)\n",
                                static_cast<unsigned long long>(sideDock.recovery.lastDelayMs()), sideDock.recovery.consecutiveFailures());
                        }
                    }
                } else {
                    sideDock.clear();
                }
            } else {
                sideDock.clear();
            }

            // 仅当开启文件暂存架且存在 OLE 拖拽（SysDragImage）进入主宿主所在显示器的顶部热区（440x88 DIP，按所属显示器 DPI 与实际水平中心对齐）时
            // 临时准备窗口与输入区域承接 IDropTarget::DragEnter；由 DragEnter 严格校验 CF_HDROP 真实文件后才展开暂存架，
            // 副屏光标与非文件拖拽（文字/链接等，标记 sysDragRejected）均严格忽略，拖动标题栏/浏览器标签或屏幕中下部拖拽零误弹。
            const bool lbuttonDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            const bool rbuttonDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
            const bool anyClickDown = lbuttonDown || rbuttonDown;
            const bool clickEdge = anyClickDown && !prevGlobalClickDown;
            prevGlobalClickDown = anyClickDown;

            // 展开卡片点击外部任意位置自动优雅收起（不抢占窗口焦点，不拦截用户对外部应用的正常点击）
            const bool expandedRaw = (settings.tier == 2 || sideDock.expanded || taskbar.expanded) &&
                card.card != Card::notice && !frame.hiddenStrip && !hiddenMini;
            const bool expandedClickEligible = host_idle::isExpandedClickPollEligible(host_idle::ExpandedPollInput{
                .expanded = expandedRaw,
                .paused = suspended,
                .locked = settings.locked.load(),
                .fullscreenSuppressed = fsSuppressed,
                .manualHidden = manual,
                .cardEnabled = card.enabled,
            });
            if (expandedClickEligible && !wasExpandedState) {
                expandedSince = now;
            }
            wasExpandedState = expandedClickEligible;
            if (clickEdge && expandedClickEligible && !dragging && !sideDock.dragging && !taskbar.dragging &&
                GetCapture() == nullptr && (now - expandedSince >= std::chrono::milliseconds(220))) {
                POINT cur{};
                if (GetCursorPos(&cur)) {
                    bool insideIsland = false;
                    if (isSideMode && sideDock.window && IsWindowVisible(sideDock.window)) {
                        POINT cpt = cur;
                        if (ScreenToClient(sideDock.window, &cpt)) {
                            const float sc = render_lifecycle::dpiScale(sideDock.dpi);
                            const float lx = cpt.x / sc;
                            const float ly = cpt.y / sc;
                            insideIsland = expanded_dock::isPointInsideDockVisibleSurface(
                                lx, ly,
                                {sideDock.place.capsule.left, sideDock.place.capsule.top, sideDock.place.capsule.width, sideDock.place.capsule.height},
                                {sideDock.place.card.left, sideDock.place.card.top, sideDock.place.card.width, sideDock.place.card.height},
                                sideDock.expanded, 6.f);
                        }
                    } else if (isTaskbarMode && taskbar.window && IsWindowVisible(taskbar.window)) {
                        POINT cpt = cur;
                        if (ScreenToClient(taskbar.window, &cpt)) {
                            const float sc = render_lifecycle::dpiScale(taskbar.dpi);
                            const float lx = cpt.x / sc;
                            const float ly = cpt.y / sc;
                            const Box& capHit = taskbar.geom.capsuleHit.width > 0.f ? taskbar.geom.capsuleHit : taskbar.geom.capsule;
                            insideIsland = expanded_dock::isPointInsideDockVisibleSurface(
                                lx, ly,
                                {capHit.left, capHit.top, capHit.width, capHit.height},
                                {taskbar.geom.card.left, taskbar.geom.card.top, taskbar.geom.card.width, taskbar.geom.card.height},
                                taskbar.expanded, 6.f);
                        }
                    } else if (window) {
                        POINT cpt = cur;
                        if (ScreenToClient(window, &cpt)) {
                            const float sc = dpi / 96.f;
                            const float lx = cpt.x / sc - (canvasWidth - frame.width) * 0.5f;
                            const float ly = cpt.y / sc - frame.posY;
                            if (lx >= -6.f && lx <= frame.width + 6.f && ly >= -6.f && ly <= frame.height + 6.f) {
                                insideIsland = true;
                            }
                        }
                    }
                    if (!insideIsland) {
                        settings.tier = 0;
                        opening = false;
                        hovering = false;
                        hoverEntering = false;
                        hoverLeaving = false;
                        activity = now;
                        dirty = true;
                        SetEvent(settings.wake.value);
                    }
                }
            }
            drag_hotzone::ExternalTopDragInput topDragIn{};
            topDragIn.locked = settings.locked;
            topDragIn.hostDragging = dragging;
            topDragIn.hasHostCapture = (GetCapture() == window);
            topDragIn.fileShelfEnabled = settings.fileShelfEnabled.load(std::memory_order_relaxed);
            topDragIn.sysDragRejected = sysDragRejected;
            topDragIn.lbuttonDown = lbuttonDown;
            topDragIn.sysDragActive = sysDragActive;
            topDragIn.cardCenter = card.center;
            topDragIn.useCustomCenter = (card.card != Card::notice) && (snapPreviewTop || card.floating || card.dragToSideDock);
            // 与 position() 对齐：自由浮动卡不钳制到工作区，仅侧边吸附/顶边预览钳制。
            topDragIn.clampToWorkArea = topDragIn.useCustomCenter && !card.floating;
            topDragIn.floating = card.floating;
            if (lbuttonDown && !topDragIn.locked && !topDragIn.hostDragging && !topDragIn.hasHostCapture &&
                topDragIn.fileShelfEnabled && !topDragIn.sysDragRejected) {
                POINT cur{};
                if (GetCursorPos(&cur)) {
                    topDragIn.hasCursor = true;
                    topDragIn.cursor = {cur.x, cur.y};
                    HMONITOR hostMon = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
                    HMONITOR curMon = MonitorFromPoint(cur, MONITOR_DEFAULTTONULL);
                    topDragIn.hostMonitorId = reinterpret_cast<uint64_t>(hostMon);
                    topDragIn.cursorMonitorId = reinterpret_cast<uint64_t>(curMon);
                    MONITORINFO hostMi{sizeof(hostMi)};
                    if (hostMon && GetMonitorInfoW(hostMon, &hostMi)) {
                        topDragIn.hasHostMonitorRect = true;
                        topDragIn.hostMonitorRect = {hostMi.rcMonitor.left, hostMi.rcMonitor.top, hostMi.rcMonitor.right, hostMi.rcMonitor.bottom};
                        topDragIn.hostWorkArea = {hostMi.rcWork.left, hostMi.rcWork.top, hostMi.rcWork.right, hostMi.rcWork.bottom};
                    }
                    RECT winRect{};
                    if (window && GetWindowRect(window, &winRect) && winRect.right > winRect.left && winRect.bottom > winRect.top) {
                        topDragIn.hasWindowRect = true;
                        topDragIn.windowRect = {winRect.left, winRect.top, winRect.right, winRect.bottom};
                    }
                    UINT monDpiX = 0, monDpiY = 0;
                    if (hostMon && SUCCEEDED(GetDpiForMonitor(hostMon, MDT_EFFECTIVE_DPI, &monDpiX, &monDpiY)) && monDpiX > 0) {
                        topDragIn.hostMonitorDpi = monDpiX;
                    } else {
                        const UINT winDpi = window ? GetDpiForWindow(window) : 0;
                        topDragIn.hostMonitorDpi = winDpi > 0 ? winDpi : (dpi > 0 ? dpi : 96u);
                    }
                    // FindWindowW 会枚举全部顶层窗口，每帧调用是纯浪费：
                    // 先用廉价几何预判确认光标已落入主宿主显示器顶部热区，再探测拖拽图像窗口。
                    const auto zone = drag_hotzone::computeTopHotzone(topDragIn);
                    if (zone.valid && zone.rect.containsInclusive(topDragIn.cursor)) {
                        topDragIn.sysDragImageWindowPresent = sysDragActive || (FindWindowW(L"SysDragImage", nullptr) != nullptr);
                    }
                }
            }
            const auto topDragOut = drag_hotzone::evaluateExternalTopDrag(topDragIn);
            sysDragActive = topDragOut.nextSysDragActive;
            sysDragRejected = topDragOut.nextSysDragRejected;
            const bool externalTopDrag = topDragOut.externalTopDrag;
            topDragReady = externalTopDrag;
            if (topDragReady != regionTopDrag || frame.shelfDragHover != regionShelfDragHover) dirty = true;
            const bool shelfForceShow = frame.shelfDragHover || externalTopDrag;
            // 事务化切模式：仅当任务栏岛正常挂载/空间避让或合法全屏/空闲隐藏时压制主岛；
            // 无任务栏副屏、垂直任务栏、自动隐藏收起态或创建失败时由顶部主岛自动接管显示，消除双岛黑洞。
            mm_runtime::MainIslandTaskbarFallbackInput tbFallbackIn{};
            tbFallbackIn.shelfForceShow = shelfForceShow;
            tbFallbackIn.snapPreviewTop = snapPreviewTop;
            tbFallbackIn.taskbarModeEnabled = isTaskbarMode;
            tbFallbackIn.isNoticeCard = (card.card == Card::notice);
            tbFallbackIn.placementStatus = tbShown ? mm_runtime::TaskbarPlacementStatus::Mounted : tbPlacementStatus;
            tbFallbackIn.taskbarFullscreenSuppressed = tbFullscreenSuppressed;
            tbFallbackIn.taskbarIdleHidden = tbIdleHidden;
            bool mainHiddenForTaskbar = mm_runtime::shouldHideMainIslandForTaskbar(tbFallbackIn);
            bool mainHiddenForSide = !shelfForceShow && (card.dockMode == L"Side" && card.dragToSideDock && !card.floating) &&
                card.card != Card::notice && !snapPreviewTop && (sideShown || sideIdleHidden || islandQuietHidden);
            bool paused = !shelfForceShow && (suspended || mainHiddenForTaskbar || mainHiddenForSide || (!snapPreviewTop && islandQuietHidden));
            frame.topSnapPreview = snapPreviewTop;
            if (snapPreviewTop) frame.dual = false; // 顶部预定位蓝框绝不渲染卫星岛轮廓
            if (mainHiddenForSide && sideShown) {
                bool sdPlayingAnim = !sideStripMode && !card.idleState.stopMediaAnimation && frame.playing && card.card == Card::music && card.animation;
                animate = ticking || sideMorphMoving || musicModeAnimActive || lyricsHoverAnimating || (sideDock.expanded && elapsed(activity) < 8.f) || sdPlayingAnim || frame.rippleAge < 0.82f;
                if (sideMorphMoving || musicModeAnimActive || lyricsHoverAnimating || frame.rippleAge < 0.82f) {
                    next = now + std::chrono::nanoseconds(8333333); // 120Hz 丝滑弹簧 Morph 与音乐模式切换
                } else if (sdPlayingAnim || ticking) {
                    next = now + std::chrono::nanoseconds(16666667); // 60Hz 平滑歌词滚动与波浪
                } else if (animate) {
                    next = now + std::chrono::nanoseconds(33333333); // 30Hz 展开卡片收尾动效
                }
            }
            if (mainHiddenForTaskbar && tbShown) {
                bool tbPlayingAnim = !card.idleState.stopMediaAnimation && frame.playing && card.card == Card::music && card.animation;
                bool tbKaraoke = tbPlayingAnim && frame.live && !card.persistent.reducedMotion &&
                    (card.wordHighlight || card.animatesWords() || card.lyricEmoji || card.lyricSnow || card.lyricPetals || card.lyricStars) &&
                    frame.live->wordDuration > 0 && frame.wordFraction < 1 && elapsed(sampled) < 0.12f;
                bool tbWaveAnim = tbPlayingAnim && card.taskbar.coverProgressStyle == L"Wave";
                const bool tbMeter = taskbar.expanded && showMusicPulse;
                const bool tbParticles=tbPlayingAnim && taskbar.renderer.lyricParticlesActive(frame);
                animate = ticking || musicModeAnimActive || lyricsHoverAnimating || (taskbar.expanded && elapsed(activity) < 8.f) || tbKaraoke || tbWaveAnim || tbParticles || tbMeter;
                if (ticking || musicModeAnimActive || lyricsHoverAnimating || tbKaraoke || tbWaveAnim || tbParticles) {
                    next = now + std::chrono::nanoseconds(16666667);
                } else if (animate) {
                    next = now + std::chrono::nanoseconds(33333333);
                }
            }
            bool secondaryForceReset = false;
            if (reset || paused) {
                if (renderer.active() && (reset || settings.visible)) {
                    if (paused || !dragging) {
                        if (GetCapture()==window) ReleaseCapture();
                        frame.hover = frame.pressed = Control::none;
                        ShowWindow(window,SW_HIDE);
                    }
                    if (!reset) renderer.PauseRenderer();
                    settings.visible = false;
                    SetEvent(settings.wake.value);
                }
                if (reset) {
                    secondaryForceReset = true;
                    if (!renderRecovery.inBackoff(nowMs)) renderRetry = {};
                    renderer.ResetRenderer();
                    taskbar.clear(true);
                    sideDock.clear(true);
                    secondaryIslands.clearAll();
                    secondaryIslands.invalidateTopology();
                }
                const bool globalSuspended = manual || sessionPaused || !card.enabled || isSideMode || card.taskbar.enabled || islandQuietHidden || stripMode || sideStripMode;
                if (!reset && paused) {
                    if (card.multiMonitor.enabled && !globalSuspended && fsSuppressed && card.multiMonitor.perMonitorFullscreenHide) {
                        if (dirty || now >= next || secondaryIslands.visibleWindowCount() == 0 || secondaryIslands.isFullscreenDirty()) {
                            frame.age = card.animation ? elapsed(activity) : 8.f;
                            frame.rippleAge = card.animation && card.card == Card::music ? elapsed(track) : 2.f;
                            try {
                                secondaryIslands.setFileShelfEnabled(settings.fileShelfEnabled.load(std::memory_order_relaxed));
                                secondaryIslands.sync(card, frame, renderer, window, false, false);
                            } catch (...) {
                                secondaryIslands.clearAll();
                            }
                        }
                    } else {
                        secondaryIslands.clearAll();
                    }
                }
                reset = false;
            }
            // Keep the device warm for brief interruptions. Retire it only once
            // the primary window and all dependent surfaces have gone idle.
            if (!paused || !renderer.active() || tbShown || sideShown || bottom.visible ||
                secondaryIslands.visibleWindowCount() != 0) {
                retireRendererAt.reset();
            } else if (!retireRendererAt) {
                retireRendererAt = now + std::chrono::seconds(8);
            } else if (now >= *retireRendererAt) {
                // Reuse the device across hide/show cycles. Recreating it can
                // accumulate driver events even after the swap chain is gone.
                renderer.SuspendRenderer();
                retireRendererAt.reset();
            }
            const bool secondaryEffectiveAnim = card.animation && !card.persistent.reducedMotion;
            const bool secondaryPlayingAnim = card.animation && !card.idleState.stopMediaAnimation &&
                frame.playing && card.card == Card::music;
            const bool secondaryKaraoke = secondaryPlayingAnim && frame.live && (card.wordHighlight || card.animatesWords() || card.lyricEmoji || card.lyricSnow || card.lyricPetals || card.lyricStars) && secondaryEffectiveAnim &&
                frame.live->wordDuration > 0 && frame.wordFraction < 1 && elapsed(sampled) < 0.12f;
            const bool secondaryFastAnim = ticking || secondaryKaraoke || frame.rippleAge < 0.820f;
            const bool secondaryGlowOrWave = card.animation && (
                (card.card == Card::music && frame.playing && (card.musicGlow || !card.mini)) ||
                (card.card == Card::timer && card.running && (card.timerGlow || card.timerIndefinite)) ||
                (card.card == Card::extension && card.displayIndeterminate) ||
                (secondaryEffectiveAnim && card.updateGlow));
            const bool secondaryNeeds1Hz = residentEnabled &&
                (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24 ||
                 std::ranges::any_of(frame.stripTiles, [](const auto& t) { return t.id == L"system_load"; }));
            mm_runtime::RuntimePacingInput pacingIn{};
            pacingIn.manualHidden = manual;
            pacingIn.sessionPaused = sessionPaused;
            pacingIn.cardEnabled = card.enabled;
            pacingIn.stripMode = stripMode;
            pacingIn.sideStripMode = sideStripMode;
            pacingIn.primaryFullscreenSuppressed = fsSuppressed;
            pacingIn.prevPrimaryFullscreenSuppressed = prevFsSuppressed;
            pacingIn.multiMonitorEnabled = card.multiMonitor.enabled;
            pacingIn.perMonitorFullscreenHide = card.multiMonitor.perMonitorFullscreenHide;
            pacingIn.visibleSecondaryCount = secondaryIslands.visibleWindowCount();
            pacingIn.mainIslandVisible = !paused;
            pacingIn.sideDockShown = mainHiddenForSide && sideShown;
            pacingIn.taskbarShown = mainHiddenForTaskbar && tbShown;
            pacingIn.secondaryPlayingAnim = secondaryPlayingAnim;
            pacingIn.secondaryFastAnim = secondaryFastAnim;
            pacingIn.secondaryGlowOrWaveAnim = secondaryGlowOrWave;
            pacingIn.secondaryNeeds1Hz = secondaryNeeds1Hz;
            pacingIn.secondaryAgeUnder8s = card.animation && frame.age < 8.f;
            const auto pacingDecision = mm_runtime::evaluateRuntimePacingAndSuspension(pacingIn);
            prevFsSuppressed = fsSuppressed;
            if (pacingDecision.smoothResumeFromFullscreen) {
                last = now;
                dirty = true;
            }
            if (pacingDecision.secondaryPacingActive) {
                animate = pacingDecision.secondaryShouldAnimate;
                if (animate && pacingDecision.secondaryIntervalNs > 0) {
                    const auto secInterval = std::chrono::nanoseconds(pacingDecision.secondaryIntervalNs);
                    if (dirty || now >= next) {
                        if (dirty || now - next >= secInterval) next = now;
                        next += secInterval;
                    }
                }
                dirty = false;
            }
            if (media && mediaPaused != pacingDecision.suspendMedia) {
                mediaPaused = pacingDecision.suspendMedia;
                media->suspend(pacingDecision.suspendMedia);
            }
            const bool mainWarpRetryDue = renderer.shouldRetryHardwareRecovery(nowMs);
            if (!paused && renderRecovery.canAttempt(nowMs) && now>=renderRetry && (!settings.visible || !renderer.active() || mainWarpRetryDue || dirty || (card.multiMonitor.enabled && secondaryIslands.isFullscreenDirty()) || (animate && now>=next))) {
                try {
                    if (!renderer.active() || mainWarpRetryDue) {
                        position(false);
                        renderer.ResumeRenderer(window,dpi);
                        ++settings.generation;
                        last = now = Clock::now();
                        dirty = true;
                    }
                    const float frameInterval = std::chrono::duration<float>(now-last).count();
                    const float dt = frameInterval>0.25f ? 0.f : frameInterval;
                    last = now;
                    unsigned tier = hiddenMini ? 0 : (card.card==Card::notice ? 1 : settings.tier.load());
                    float desired = renderer.compactWidth(frame);
                    float compact = settings.compactTarget.load();
                    bool sizeCfgChanged = lastCompactCfg != card.compactWidth || lastMaxCompactCfg != card.maxCompact || lastFontCfg != card.fontSize;
                    if (sizeCfgChanged) {
                        lastCompactCfg = card.compactWidth;
                        lastMaxCompactCfg = card.maxCompact;
                        lastFontCfg = card.fontSize;
                    }
                    bool pending = false;
                    if (desired!=candidate) {
                        candidate = desired;
                        candidateSince = now;
                    }
                    if (!sizeCfgChanged && card.autoCompact && card.animation && frame.live && card.card==Card::music && !tier && settings.visible &&
                        (!frame.dual || compact<=376)) {
                        if (std::abs(desired-compact)*dpi/96<2) desired = compact;
                        else pending = now-candidateSince<std::chrono::milliseconds(desired<compact ? 300 : 80);
                    }
                    if (!pending) compact = desired;
                    settings.compactTarget = compact;
                    const bool isCompactOsd = card.card == Card::notice && card.device == DeviceKind::none && card.detail == L"系统状态";
                    const bool isCompactDevice = card.card == Card::notice && card.device != DeviceKind::none;
                    // 常驻模式：在纯待机收起态下应用 InlineStrip 展开长条或 EdgePeekTop 微光条
                    const bool mediaPlayingNow = (card.card == Card::music && frame.playing && frame.live && !frame.live->key.empty());
                    const bool isActiveAiSession = (card.card == Card::extension && card.id.starts_with(L"ai_session:"));
                    const bool isPureIdleStandby = residentEnabled && !frame.hiddenStrip && !hiddenMini && !card.mini && tier == 0 &&
                        card.card != Card::notice && (!mediaPlayingNow || !card.persistent.stripCompressOnMedia) &&
                        card.card != Card::timer && !isActiveAiSession;
                    if (isPureIdleStandby && card.persistent.mode == persistent::Mode::EdgePeek && !edgeRevealed) {
                        frame.persistentShape = persistent::Shape::EdgePeekTop;
                        frame.stripTiles.clear();
                        frame.stripOverflowCount = 0;
                    } else if (isPureIdleStandby && card.persistent.layoutStyle == persistent::LayoutStyle::InlineStrip &&
                               card.persistent.mode != persistent::Mode::ActiveOnly) {
                        MONITORINFO mi{sizeof(mi)};
                        float monW = 1920.f;
                        if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &mi)) {
                            monW = static_cast<float>(mi.rcMonitor.right - mi.rcMonitor.left) * 96.f / std::max<UINT>(96, dpi);
                        }
                        // 没数据的微件自动跳过不占坑，保证展开长条里每一格都是真实有效数据
                        auto effectiveCfg = buildEffectivePersistent(card);
                        const float satReserve = frame.dual ? 64.f : 0.f;
                        effectiveCfg.stripMaxWidth = std::min(effectiveCfg.stripMaxWidth, static_cast<int>(canvasWidth - 28.f - satReserve));
                        auto strip = persistent::buildStripTiles(effectiveCfg, monW);
                        if (!strip.tiles.empty()) {
                            frame.persistentShape = persistent::Shape::TierS_Strip;
                            frame.stripTiles = std::move(strip.tiles);
                            frame.stripOverflowCount = strip.overflowCount;
                            compact = strip.totalWidthDip;
                        } else {
                            frame.persistentShape = persistent::Shape::TierS_Single;
                            frame.stripTiles.clear();
                            frame.stripOverflowCount = 0;
                        }
                        // 最大化窗口低打扰降透明（被图钉钉住或鼠标移入时保持 100%）
                        if (card.persistent.avoidMaximized && !frame.stripPinned && !frame.hasCursor && frame.persistentShape == persistent::Shape::TierS_Strip) {
                            HWND fg = GetForegroundWindow();
                            bool fgMax = false;
                            if (fg && fg != window && IsZoomed(fg)) {
                                wchar_t cls[64]{};
                                GetClassNameW(fg, cls, ARRAYSIZE(cls));
                                std::wstring_view cv(cls);
                                if (cv != L"Progman" && cv != L"WorkerW" && cv != L"Shell_TrayWnd") {
                                    fgMax = (MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) == MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST));
                                }
                            }
                            frame.stripOpacity = fgMax ? (std::clamp(card.persistent.idleOpacity, 20, 100) / 100.f) : 1.f;
                        } else {
                            frame.stripOpacity = 1.f;
                        }
                    } else {
                        frame.persistentShape = tier == 2 ? persistent::Shape::TierL : (frame.dual ? persistent::Shape::TierS_Dual : persistent::Shape::TierS_Single);
                        // Retain the outgoing strip while the resident card opens.
                        if (tier != 2 || card.card != Card::clock) {
                            frame.stripTiles.clear();
                            frame.stripOverflowCount = 0;
                        }
                    }
                    // 更新底部 3px 页码圆点（始终同步最新真实卡片数量与索引；停滚 1200ms 后 300ms 淡出）
                    if (!(settings.tier == 0 && frame.persistentShape == persistent::Shape::TierS_Strip && card.persistent.layoutStyle == persistent::LayoutStyle::CompactPager)) {
                        frame.pagerTotal = card.componentCount > 1 ? card.componentCount : 0;
                        frame.pagerIndex = card.componentCount > 1 ? std::clamp(card.componentIndex, 0, card.componentCount - 1) : 0;
                    }
                    if (frame.pagerTotal > 1) {
                        float sinceScroll = std::chrono::duration<float>(now - pagerScrolledAt).count();
                        if (sinceScroll <= 1.2f) frame.pagerDotsAlpha = 1.f;
                        else if (sinceScroll < 1.5f) frame.pagerDotsAlpha = 1.f - (sinceScroll - 1.2f) / 0.3f;
                        else frame.pagerDotsAlpha = 0.f;
                    } else {
                        frame.pagerDotsAlpha = 0.f;
                    }
                    // 仅当用户在点屿设置中主动关闭动画或开启「减弱动效」时降级，不被 Windows 系统性能选项静默杀死动画
                    const bool effectiveAnim = card.animation && !card.persistent.reducedMotion;
                    const bool isEdgePeekTop = (frame.persistentShape == persistent::Shape::EdgePeekTop);
                    const bool isInlineThin = (frame.persistentShape == persistent::Shape::TierS_Strip && card.persistent.stripStyle == persistent::StripStyle::Inline);
                    const bool musicDualCard = (tier == 2 && card.card == Card::music && !card.panel);
                    // musicCardMode / musicModeMix / lyricsHoverMix 已在上方三宿主共享阶段统一更新，此处直接复用 curMusicMode 与 lyricsHoverAnimating
                    const double actW = static_cast<double>(ActivityLayout::widthFor(card.card));
                    const double actH = static_cast<double>(ActivityLayout::heightFor(card.card));
                    double destination = frame.hiddenStrip ? 56. : (isEdgePeekTop ? 120. : (isCompactOsd ? 220. : isCompactDevice ? 276. : musicDualCard ? static_cast<double>(MusicLayout::expandedWidthFor(curMusicMode)) : tier==2 ? actW : tier ? 404. : compact));
                    double depth = frame.hiddenStrip ? 5. : (isEdgePeekTop ? 6. : (isCompactOsd ? 44. : isCompactDevice ? 48. : musicDualCard ? static_cast<double>(MusicLayout::expandedHeightFor(curMusicMode)) : tier==2 ? actH : tier==1 ? 92. : (card.mini || hiddenMini) ? 14. : (isInlineThin ? 34. : 42.)));
                    double corner = frame.hiddenStrip ? 2.5 : (isEdgePeekTop ? 3. : (isCompactOsd ? 22. : isCompactDevice ? 24. : tier ? std::min<double>(card.radius,depth/2) : std::min<double>(isInlineThin ? 17.0 : static_cast<double>(card.capsuleRadius),depth/2)));
                    double targetY = frame.hiddenStrip ? std::max<double>(1.0, top - card.gap + 1.0) : (isEdgePeekTop ? 0.0 : static_cast<double>(top));

                    MorphMode targetMode = MorphMode::Normal;
                    if (frame.hiddenStrip) targetMode = MorphMode::Strip;
                    else if (tier == 2 && card.card != Card::music) targetMode = MorphMode::Card;
                    else if (hiddenMini || card.mini) targetMode = MorphMode::Mini;
                    else if (tier == 2) targetMode = MorphMode::Card;

                    const double nowSec = std::chrono::duration<double>(now - morphOrigin).count();
                    const MorphRect toRect{(canvasWidth - destination) * 0.5, targetY, destination, depth};
                    if (card.card == Card::notice || (!effectiveAnim && card.card != Card::music)) {
                        morph.cancel();
                        lastMorphMode = targetMode;
                    } else if (targetMode != lastMorphMode) {
                        const MorphRect fromRect{(canvasWidth - frame.width) * 0.5, frame.posY, frame.width, frame.height};
                        const double fromStrip = lastMorphMode == MorphMode::Strip ? 1. : 0.;
                        const double fromMini = lastMorphMode == MorphMode::Mini ? 1. : 0.;
                        const double fromCard = lastMorphMode == MorphMode::Card ? 1. : 0.;
                        morph.transition(fromRect, frame.radius, fromStrip, fromMini, fromCard,
                            targetMode, toRect, corner, nowSec, effectiveAnim,
                            card.card == Card::music ? 480. : tier == 2 ? card.motion.duration : card.motion.collapse);
                        lastMorphMode = targetMode;
                    } else if (morph.active()) {
                        morph.updateTarget(toRect, corner, nowSec);
                    }

                    bool moving = false;
                    if (morph.active()) {
                        if (morph.tick(nowSec)) {
                            const auto pres = morph.presentation(nowSec, canvasWidth, canvasHeight);
                            frame.morphActive = pres.active;
                            frame.width = static_cast<float>(pres.rect.w);
                            frame.height = static_cast<float>(pres.rect.h);
                            frame.radius = std::min(frame.height * 0.5f, static_cast<float>(pres.radius));
                            frame.posY = static_cast<float>(pres.rect.y);
                            frame.stripMix = static_cast<float>(pres.stripMix);
                            frame.miniMix = static_cast<float>(pres.miniMix);
                            frame.cardMix = static_cast<float>(pres.cardMix);
                            frame.classicAlpha = pres.classicAlpha;
                            frame.miniAlpha = pres.miniAlpha;
                            frame.cardAlpha = pres.cardAlpha;
                            width = Spring{pres.rect.w};
                            height = Spring{pres.rect.h};
                            radius = Spring{pres.radius};
                            posY = Spring{pres.rect.y};
                            moving = true;
                        } else {
                            frame.morphActive = false;
                            width = Spring{destination};
                            height = Spring{depth};
                            radius = Spring{corner};
                            posY = Spring{targetY};
                            frame.width = static_cast<float>(destination);
                            frame.height = static_cast<float>(depth);
                            frame.radius = std::min(frame.height * 0.5f, static_cast<float>(corner));
                            frame.posY = static_cast<float>(targetY);
                            frame.stripMix = targetMode == MorphMode::Strip ? 1.f : 0.f;
                            frame.miniMix = targetMode == MorphMode::Mini ? 1.f : 0.f;
                            frame.cardMix = targetMode == MorphMode::Card ? 1.f : 0.f;
                            frame.classicAlpha = targetMode == MorphMode::Normal ? 1.f : 0.f;
                            frame.miniAlpha = targetMode == MorphMode::Mini ? 1.f : 0.f;
                            frame.cardAlpha = targetMode == MorphMode::Card ? 1.f : 0.f;
                            dirty = true;
                        }
                    } else {
                        if (!effectiveAnim) {
                            width = Spring{destination};
                            height = Spring{depth};
                            radius = Spring{corner};
                            posY = Spring{targetY};
                        }
                        moving = width.step(destination,dt,opening,card.motion);
                        moving |= height.step(depth,dt,opening,card.motion);
                        moving |= radius.step(corner,dt,opening,card.motion);
                        moving |= posY.step(targetY,dt,opening,card.motion);
                        frame.morphActive = false;
                        frame.width = static_cast<float>(width.position);
                        frame.height = static_cast<float>(height.position);
                        frame.radius = std::min(frame.height*0.5f,static_cast<float>(radius.position));
                        frame.posY = static_cast<float>(posY.position);
                        frame.stripMix = frame.hiddenStrip ? 1.f : 0.f;
                        frame.miniMix = (!frame.hiddenStrip && (hiddenMini || card.mini)) ? 1.f : 0.f;
                        frame.cardMix = (!frame.hiddenStrip && tier == 2) ? 1.f : 0.f;
                        frame.classicAlpha = (!frame.hiddenStrip && !hiddenMini && !card.mini && tier != 2) ? 1.f : 0.f;
                        frame.miniAlpha = (!frame.hiddenStrip && (hiddenMini || card.mini) && tier != 2) ? 1.f : 0.f;
                        frame.cardAlpha = (!frame.hiddenStrip && tier == 2) ? 1.f : 0.f;
                    }
                    if (musicModeAnimActive || lyricsHoverAnimating) moving = true;
                    if (std::abs(switchSlide.position)>0.05 || std::abs(switchSlide.velocity)>0.05) {
                        moving |= switchSlide.step(0.0, dt, true, card.motion);
                        frame.switchOffset = static_cast<float>(switchSlide.position);
                    } else {
                        switchSlide = Spring{0};
                        frame.switchOffset = 0.f;
                    }
                    settings.compactWidth = tier ? compact : frame.width;
                    const bool continuousAnim = accessibility::shouldAnimateContinuousLoop(card.animation, card.persistent.reducedMotion);
                    frame.age = continuousAnim ? elapsed(activity) : 8.f;
                    frame.steadyTime = continuousAnim ? static_cast<float>(nowSec) : 0.f;
                    frame.rippleAge = continuousAnim && card.card==Card::music ? elapsed(track) : 2.f;
                    applyHighContrastToFrame(frame, highContrastPalette);
                    frame.hasFocusRect = false;
                    if (keyboardNav.isFocusActive()) {
                        const auto a11ySnap = buildAccessibilitySnapshot();
                        const auto a11yTree = accessibility::buildSemanticTree(a11ySnap);
                        if (const auto* focused = keyboardNav.focusedNode(a11yTree)) {
                            const auto fr = accessibility::computeCanvasFocusRect(a11ySnap, focused);
                            frame.hasFocusRect = fr.visible;
                            frame.focusRect = fr.rect;
                            frame.focusRectRadius = fr.radius;
                        }
                    }
                    syncProgress();
                    if (!media && frame.playing && frame.age<8 && frame.pressed!=Control::seek) {
                        frame.progress = std::min(1.f,frame.progress+dt/frame.duration);
                        settings.seconds = static_cast<int>(frame.progress*frame.duration);
                    }
                    bool needGlowPad = !frame.hiddenStrip && !hiddenMini && frame.height >= 36.f &&
                        (card.musicGlow || card.timerGlow || card.updateGlow);
                    bool geomChanged = std::abs(frame.width - regionW) > 0.5f ||
                        std::abs(frame.height - regionH) > 0.5f ||
                        std::abs(frame.posY - regionY) > 0.5f;
                    if (drag_hotzone::needsInputRegionUpdate(
                            geomChanged, moving, morphing,
                            frame.dual, regionDual,
                            frame.hiddenStrip, regionStrip,
                            needGlowPad, regionGlow,
                            topDragReady, regionTopDrag,
                            frame.shelfDragHover, regionShelfDragHover,
                            settings.visible.load(), effectiveAnim, dirty)) {
                        updateInputRegion(moving);
                    }
                    auto start = Clock::now();
                    bool presented = renderer.draw(frame);
                    if (presented) {
                        settings.residentIdle = isPureIdleStandby;
                        cpu += elapsed(start)*1000;
                        total += frameInterval*1000;
                        ++frames;
                        ++settings.frames;
                        renderRecovery.recordSuccess();
                    }
                    try {
                        secondaryIslands.setFileShelfEnabled(settings.fileShelfEnabled.load(std::memory_order_relaxed));
                        secondaryIslands.sync(card, frame, renderer, window,
                            manual || settings.locked || !card.enabled || isSideMode || card.taskbar.enabled || islandQuietHidden || stripMode || sideStripMode,
                            secondaryForceReset);
                        // 若冷启动/重置 Z 序基线刚发现新的副屏全屏触发窗，立即同步多触发窗钩子池
                        if (card.multiMonitor.enabled) {
                            HWND fgNow = GetForegroundWindow();
                            auto secTriggers = secondaryIslands.activeTriggerWindows(fgNow);
                            bool needHookResync = false;
                            for (HWND st : secTriggers) {
                                const auto hVal = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(st));
                                if (std::find(watchedFullscreenHwnds.begin(), watchedFullscreenHwnds.end(), hVal) == watchedFullscreenHwnds.end()) {
                                    needHookResync = true;
                                    break;
                                }
                            }
                            if (needHookResync) {
                                if (const auto mainTrig = settings.fullscreenTriggerWindow.load(); mainTrig != 0) {
                                    secTriggers.push_back(reinterpret_cast<HWND>(static_cast<std::uintptr_t>(mainTrig)));
                                }
                                syncFullscreenTargetHooks(fgNow, secTriggers);
                            }
                        }
                    } catch (...) {
                        secondaryIslands.clearAll();
                    }
                    if (presented && !settings.visible.exchange(true)) {
                        ShowWindow(window,SW_SHOWNOACTIVATE);
                        SetEvent(settings.wake.value);
                    }
                    if (presented && card.delivery && delivered!=card.delivery && !fsSuppressed && !settings.locked) {
                        delivered = card.delivery;
                        settings.send(L"delivered",card.id,delivered);
                    }
                    bool karaoke = frame.live && frame.playing && card.card==Card::music && (card.wordHighlight || card.animatesWords() || card.lyricEmoji || card.lyricSnow || card.lyricPetals || card.lyricStars) && effectiveAnim &&
                        frame.height>=32 && frame.live->wordDuration>0 && frame.wordFraction<1 && elapsed(sampled)<0.12f;
                    bool updateGlowAnim = effectiveAnim && card.updateGlow && frame.height >= 36.f && !frame.hiddenStrip;
                    bool glowAnim = effectiveAnim && (renderer.glowFading() || (card.card==Card::music && card.musicGlow && frame.playing) || (card.card==Card::timer && card.timerGlow && card.running));
                    // 只要有可见的音波律动条（收起态 5 根频谱条 / 卫星 3 根频谱条）、动态进度条或无限旋转计时环，持续推进动画帧，防止 8 秒后卡死
                    const bool extIndeterminateAnim = card.animation && card.card == Card::extension && card.displayIndeterminate && tier == 2;
                    bool waveAnim = renderer.lyricParticlesActive(frame) || (card.animation && (
                        (card.card==Card::music && frame.playing && !card.mini && effectiveAnim) ||
                        (frame.dual && card.secondary==L"music" && frame.playing && tier==0 && effectiveAnim) ||
                        (card.card==Card::timer && card.timerIndefinite && card.running) ||
                        extIndeterminateAnim
                    ));
                    bool fastAnim = ticking || moving || pending || karaoke || (extIndeterminateAnim && effectiveAnim) ||
                        (card.card == Card::music && effectiveAnim && renderer.lyricTransitionActive()) || frame.rippleAge<0.820f || frame.pagerDotsAlpha > 0.01f;
                    // §7.1 四档帧率状态机：P3 静态待机态（非 120Hz 动效）降频至 Event1Hz 或 EventDriven（0% 轮询）
                    bool needs1Hz = (frame.persistentShape == persistent::Shape::TierS_Strip || isPureIdleStandby) &&
                        (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24 ||
                         std::ranges::any_of(frame.stripTiles, [](const auto& t) { return t.id == L"system_load"; }));
                    const bool lyricScroll60 = musicDualCard && frame.playing && effectiveAnim &&
                        frame.musicCardMode != MusicCardMode::PlayerOnly && frame.live &&
                        (!frame.live->line.empty() || !frame.live->translation.empty());
                    const auto interval = fastAnim || updateGlowAnim || lyricScroll60
                        ? std::chrono::nanoseconds(fastAnim && effectiveAnim ? 8333333 : 16666667)
                        : (needs1Hz && !glowAnim && !waveAnim ? std::chrono::seconds(1) : std::chrono::nanoseconds(33333333));
                    if (dirty || now-next>=interval) next = now;
                    next += interval;
                    dirty = false;
                    if (!presented) {
                        renderRetry = now+std::chrono::milliseconds(16);
                        next = renderRetry;
                    }
                    animate = !presented || updateGlowAnim || fastAnim || glowAnim || waveAnim || (needs1Hz && isPureIdleStandby) || (frame.age < 8 && !isPureIdleStandby);
                } catch (HRESULT result) {
                    const HRESULT removedReason = renderer.deviceRemovedReason();
                    renderRecovery.recordFailure(nowMs, static_cast<int32_t>(result), static_cast<int32_t>(removedReason));
                    std::fprintf(stderr, "[DotIsle] render HRESULT 0x%08lX (removed=0x%08lX), backoff %llu ms (#%u)\n",
                        static_cast<unsigned long>(result), static_cast<unsigned long>(removedReason),
                        static_cast<unsigned long long>(renderRecovery.lastDelayMs()), renderRecovery.consecutiveFailures());
                    std::fflush(stderr);
                    renderRetry = Clock::now() + std::chrono::milliseconds(renderRecovery.lastDelayMs());
                    reset = true;
                } catch (const winrt::hresult_error& we) {
                    const HRESULT hr = static_cast<HRESULT>(we.code());
                    const HRESULT removedReason = renderer.deviceRemovedReason();
                    renderRecovery.recordFailure(nowMs, static_cast<int32_t>(hr), static_cast<int32_t>(removedReason));
                    std::fprintf(stderr, "[DotIsle] render winrt 0x%08lX (removed=0x%08lX): %ls, backoff %llu ms (#%u)\n",
                        static_cast<unsigned long>(hr), static_cast<unsigned long>(removedReason), we.message().c_str(),
                        static_cast<unsigned long long>(renderRecovery.lastDelayMs()), renderRecovery.consecutiveFailures());
                    std::fflush(stderr);
                    renderRetry = Clock::now() + std::chrono::milliseconds(renderRecovery.lastDelayMs());
                    reset = true;
                } catch (const std::exception& se) {
                    const HRESULT removedReason = renderer.deviceRemovedReason();
                    renderRecovery.recordFailure(nowMs, render_lifecycle::kHrFail, static_cast<int32_t>(removedReason));
                    std::fprintf(stderr, "[DotIsle] render std::exception: %s, backoff %llu ms (#%u)\n",
                        se.what(), static_cast<unsigned long long>(renderRecovery.lastDelayMs()), renderRecovery.consecutiveFailures());
                    std::fflush(stderr);
                    renderRetry = Clock::now() + std::chrono::milliseconds(renderRecovery.lastDelayMs());
                    reset = true;
                } catch (...) {
                    const HRESULT removedReason = renderer.deviceRemovedReason();
                    renderRecovery.recordFailure(nowMs, render_lifecycle::kHrFail, static_cast<int32_t>(removedReason));
                    std::fprintf(stderr, "[DotIsle] unexpected render exception, backoff %llu ms (#%u)\n",
                        static_cast<unsigned long long>(renderRecovery.lastDelayMs()), renderRecovery.consecutiveFailures());
                    std::fflush(stderr);
                    renderRetry = Clock::now() + std::chrono::milliseconds(renderRecovery.lastDelayMs());
                    reset = true;
                }
            }
            if (!settings.visible) settings.residentIdle = false;
            settings.rendererLoaded = renderer.active();
            if (frames > 0 && elapsed(sample)>=1) {
                report(cpu,total,frames,elapsed(sample));
                frames = 0;
                total = cpu = 0;
                sample = Clock::now();
            }
            const auto waitNow = Clock::now();
            const auto toNs = [](Clock::time_point tp) -> std::int64_t {
                return std::chrono::duration_cast<std::chrono::nanoseconds>(tp.time_since_epoch()).count();
            };
            std::optional<Clock::time_point> backoffWake = retireRendererAt;
            if (renderRetry > waitNow && (!backoffWake || renderRetry < *backoffWake)) backoffWake = renderRetry;
            auto scheduleBackoffWake = [&](const render_lifecycle::RenderRecoveryState& state) {
                if (!state.inBackoff(nowMs)) return;
                const uint64_t waitMs = state.nextRetryMs() - nowMs;
                const auto wakeAt = now + std::chrono::milliseconds(waitMs);
                if (!backoffWake || wakeAt < *backoffWake) {
                    backoffWake = wakeAt;
                }
            };
            scheduleBackoffWake(renderRecovery);
            if (taskbarActive) scheduleBackoffWake(taskbar.recovery);
            if (sidePreviewActive || (sideModeActive && !sideIdleHidden)) scheduleBackoffWake(sideDock.recovery);
            auto scheduleWarpRetryWake = [&](const std::optional<uint64_t>& nextRetryMs) {
                if (!nextRetryMs) return;
                const uint64_t waitMs = (*nextRetryMs > nowMs) ? (*nextRetryMs - nowMs) : 0u;
                const auto wakeAt = now + std::chrono::milliseconds(waitMs);
                if (!backoffWake || wakeAt < *backoffWake) {
                    backoffWake = wakeAt;
                }
            };
            if (!paused) scheduleWarpRetryWake(renderer.nextHardwareRecoveryMs(nowMs));
            if (taskbarActive) scheduleWarpRetryWake(taskbar.renderer.nextHardwareRecoveryMs(nowMs));
            if (sidePreviewActive || (sideModeActive && !sideIdleHidden)) scheduleWarpRetryWake(sideDock.renderer.nextHardwareRecoveryMs(nowMs));
            if (const auto secondaryWakeMs = secondaryIslands.earliestBackoffWakeMs(nowMs)) {
                const uint64_t waitMs = (*secondaryWakeMs > nowMs) ? (*secondaryWakeMs - nowMs) : 0u;
                const auto wakeAt = now + std::chrono::milliseconds(waitMs);
                if (!backoffWake || wakeAt < *backoffWake) {
                    backoffWake = wakeAt;
                }
            }
            // 仅当卡片处于真实可见展开态（非暂停/锁屏/全屏抑制/手动隐藏/禁用）时才武装 45ms 外部点击检测，
            // 避免锁屏或全屏游戏期间主线程持续 22.2 Hz 无效唤醒。
            const bool anyExpandedVisible = (settings.tier == 2 && !paused) ||
                (sideDock.expanded && sideShown) || (taskbar.expanded && tbShown);
            const bool expandedPollEligible = host_idle::isExpandedClickPollEligible(host_idle::ExpandedPollInput{
                .expanded = expandedRaw && anyExpandedVisible,
                .paused = suspended || (!anyExpandedVisible && paused),
                .locked = settings.locked.load(),
                .fullscreenSuppressed = fsSuppressed,
                .manualHidden = manual,
                .cardEnabled = card.enabled,
            });
            if (expandedPollEligible) {
                const auto clickPollAt = waitNow + std::chrono::milliseconds(host_idle::kExpandedClickPollIntervalMs);
                if (!backoffWake || clickPollAt < *backoffWake) {
                    backoffWake = clickPollAt;
                }
            }

            host_idle::LoopWaitInput waitIn{};
            waitIn.nowNs = toNs(waitNow);
            waitIn.animationPaced = (!paused || (mainHiddenForSide && sideShown) || (mainHiddenForTaskbar && tbShown) || pacingDecision.secondaryPacingActive) && animate;
            waitIn.animationNextNs = toNs(next);
            waitIn.hasRenderRetry = backoffWake.has_value();
            if (backoffWake) waitIn.renderRetryNs = toNs(*backoffWake);
            if (icon.hWnd && trayRecovery.isPending()) {
                waitIn.trayRecoveryPending = true;
                const uint64_t trayNow = GetTickCount64();
                const uint64_t nextMs = trayRecovery.nextRetryMs();
                waitIn.trayRecoveryRemainingNs = nextMs > trayNow
                    ? static_cast<std::int64_t>(nextMs - trayNow) * 1'000'000LL
                    : 0LL;
            }
            waitIn.hoverEntering = hoverEntering;
            waitIn.hoverEnterDeadlineNs = toNs(hoverEnterAt + std::chrono::milliseconds(std::clamp(pcfgNow.hoverExpandDelayMs, 150, 600)));
            waitIn.hoverLeaving = hoverLeaving;
            waitIn.hoverLeaveDeadlineNs = toNs(hoverLeaveAt + std::chrono::milliseconds(std::clamp(pcfgNow.collapseDelayMs, 200, 1500)));
            waitIn.edgeEntering = edgeEntering;
            waitIn.edgeEnterDeadlineNs = toNs(edgeEnterAt + std::chrono::milliseconds(160));
            waitIn.edgeLeaving = edgeLeaving;
            waitIn.edgeLeaveDeadlineNs = toNs(edgeLeaveAt + std::chrono::milliseconds(900));
            waitIn.taskbarHoverEntering = taskbar.hoverEntering;
            waitIn.taskbarHoverEnterDeadlineNs = toNs(taskbar.hoverEnterAt + std::chrono::milliseconds(150));
            waitIn.sideHoverEntering = sideDock.hoverEntering;
            waitIn.sideHoverEnterDeadlineNs = toNs(sideDock.hoverEnterAt + std::chrono::milliseconds(150));
            waitIn.sideHoverLeaving = sideDock.hoverLeaving;
            waitIn.sideHoverLeaveDeadlineNs = toNs(sideDock.hoverLeaveAt + std::chrono::milliseconds(380));
            waitIn.quietHidePending = quiet && settings.tier == 0 && !noTrackQuiet && !islandQuietHidden;
            waitIn.quietHideDeadlineNs = toNs(missing + std::chrono::milliseconds(3005));
            const auto bottomWait = host_idle::computeBottomHintWaitSchedule({
                bottom.visible,
                bottom.pausePolicy.active,
                bottom.lastHovered,
                bottom.lastFocused,
                bottom.remainingDismissMs(),
                waitIn.nowNs,
            });
            waitIn.bottomHidePending = bottomWait.pending;
            waitIn.bottomHideDeadlineNs = bottomWait.deadlineNs;
            waitIn.bottomCleanupPending = (bottom.window != nullptr) && !bottom.visible;
            waitIn.bottomCleanupDeadlineNs = toNs(bottom.hiddenAt + std::chrono::seconds(30));
            waitIn.activeExternalDrag = sysDragActive && lbuttonDown && settings.fileShelfEnabled.load(std::memory_order_relaxed);

            const auto waitPlan = host_idle::computeLoopWaitPlan(waitIn);
            if (waitPlan.armWaitableTimer) {
                LARGE_INTEGER due{};
                due.QuadPart = -std::max<INT64>(1, waitPlan.timerDelayNs / 100);
                if (!SetWaitableTimer(timer.value,&due,0,nullptr,nullptr,FALSE)) throw HRESULT_FROM_WIN32(GetLastError());
            }
            if (MsgWaitForMultipleObjectsEx(
                    waitPlan.armWaitableTimer ? 1 : 0,
                    waitPlan.armWaitableTimer ? &timer.value : nullptr,
                    waitPlan.msgWaitTimeoutMs,
                    QS_ALLINPUT,
                    MWMO_INPUTAVAILABLE)==WAIT_FAILED)
                throw HRESULT_FROM_WIN32(GetLastError());
        }
    }
};

void TaskbarHost::ensureUiaHost() {
    if (uiaHost || !window) return;
    uiaHost = std::make_unique<accessibility::IslandUiaHost>(
        window,
        [this](const accessibility::SemanticNode& node) {
            if (!owner) return;
            if (node.actionKind == accessibility::NodeActionKind::ExpandIsland && !expanded) {
                owner->action(1);
            } else if (node.actionKind == accessibility::NodeActionKind::CollapseIsland && expanded) {
                owner->action(1);
            } else {
                owner->dispatchAccessibilityAction(node);
            }
        });
}

void SideDockHost::ensureUiaHost() {
    if (uiaHost || !window) return;
    uiaHost = std::make_unique<accessibility::IslandUiaHost>(
        window,
        [this](const accessibility::SemanticNode& node) {
            if (!owner) return;
            if (node.actionKind == accessibility::NodeActionKind::ExpandIsland && !expanded) {
                owner->action(1);
            } else if (node.actionKind == accessibility::NodeActionKind::CollapseIsland && expanded) {
                owner->action(1);
            } else {
                owner->dispatchAccessibilityAction(node);
            }
        });
}

LRESULT CALLBACK TaskbarHost::procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<TaskbarHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || !self->owner) return DefWindowProcW(hwnd, message, wp, lp);
    Host& host = *self->owner;
    const float scale = render_lifecycle::dpiScale(self->dpi);
    switch (message) {
    case WM_GETOBJECT:
        if (self->uiaHost) {
            self->syncAccessibility(host.frame.activity ? host.frame.activity->title : L"", false);
            if (auto res = self->uiaHost->handleGetObject(wp, lp)) return *res;
        }
        break;
    case accessibility::IslandUiaHost::kDefaultAsyncDispatchMessage:
        if (self->uiaHost) self->uiaHost->drainPendingActions();
        return 0;
    case WM_KEYDOWN: {
        const auto key = accessibility::keyboardKeyFromWin32Vk(static_cast<uint32_t>(wp));
        if (key != accessibility::KeyboardKey::Unknown) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const auto tree = self->buildSurfaceTree(host.frame.activity ? host.frame.activity->title : L"");
            const auto outcome = self->keyboardNav.handleKeyDown(key, shift, self->expanded, tree);
            if (outcome.handled) {
                if (outcome.requestCollapse && self->expanded) host.action(1);
                else if (outcome.requestExitFocus) self->keyboardNav.exitFocus();
                else if (outcome.activateNode) {
                    if (outcome.activateNode->actionKind == accessibility::NodeActionKind::ExpandIsland && !self->expanded) host.action(1);
                    else if (outcome.activateNode->actionKind == accessibility::NodeActionKind::CollapseIsland && self->expanded) host.action(1);
                }
                self->syncAccessibility(host.frame.activity ? host.frame.activity->title : L"", true);
                if (outcome.focusChanged && self->uiaHost) self->uiaHost->notifyFocusChanged();
                host.dirty = true;
                return 0;
            }
        }
        break;
    }
    case WM_KILLFOCUS:
        self->keyboardNav.exitFocus();
        host.dirty = true;
        return 0;
    case WM_NCDESTROY:
        if (self->uiaHost) self->uiaHost->disconnect();
        break;
    case WM_DPICHANGED: {
        const auto transition = render_lifecycle::evaluateRuntimeDpiChange(self->dpi, LOWORD(wp));
        self->dpi = transition.dpi;
        if (transition.invalidateRegionCache) self->regionCache = {};
        if (transition.rebuildRenderer) {
            self->needsRendererRebuild = true;
            self->presentation.onRendererReset();
            self->recovery.reset();
        }
        if (auto* rect = reinterpret_cast<const RECT*>(lp)) {
            SetWindowPos(hwnd, nullptr, rect->left, rect->top,
                rect->right - rect->left, rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        self->updateInputRegion(self->expanded);
        host.secondaryIslands.invalidateTopology();
        host.dirty = true;
        host.settings.send(L"displays");
        return 0;
    }
    case WM_QUERYENDSESSION:
        return host.sessionEnd.onQueryEndSession() ? TRUE : FALSE;
    case WM_ENDSESSION:
        if (wp != 0) host.handleEndSession();
        return 0;
    case WM_CLOSE:
        host.requestExit();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta != 0) host.scroll(delta);
        return 0;
    }
    case WM_RBUTTONUP:
        // 与顶部灵动岛右键隐藏逻辑完全一致：未展开时右键隐藏/恢复，展开时弹出菜单
        if (!self->expanded && host.frame.activity->card != Card::notice) {
            host.settings.tier = 0;
            host.opening = false;
            host.activity = Clock::now();
            host.settings.send(L"toggleVisibility");
        } else {
            host.trayMenu();
        }
        return 0;
    case WM_MOUSELEAVE:
        self->hovered = false;
        self->hasCursor = false;
        self->hoverEntering = false;
        if (expanded_dock::shouldAutoCollapseOnMouseLeave(
                self->expanded,
                expanded_dock::parseExpandTriggerKind(host.frame.activity->taskbar.expandTrigger))) {
            self->hoverLeaving = true;
            self->hoverLeaveAt = Clock::now();
        }
        self->hover = Control::none;
        host.frame.todoHoverRow = -1;
        host.frame.shelfHoverItem = -1;
        host.frame.shelfHoverDelete = -1;
        host.dirty = true;
        return 0;
    case WM_CAPTURECHANGED:
        self->dragging = false;
        host.snapPreviewTop = false;
        host.snapPreviewEdge = 0;
        host.snapPreviewTaskbar = false;
        self->pressed = Control::none;
        host.dirty = true;
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEMOVE: {
        float x = GET_X_LPARAM(lp) / scale;
        float y = GET_Y_LPARAM(lp) / scale;
        self->hasCursor = true;
        self->cursorX = x;
        self->cursorY = y;
        const auto& card = *host.frame.activity;
        // 费茨定律热区：底部任务栏 0px 底边与顶部任务栏 0px 顶边均可稳定命中
        const Box hitCap = self->geom.capsuleHit.width > 0.f ? self->geom.capsuleHit : self->geom.capsule;
        bool inCapsule = hitCap.contains(x, y);
        bool inCard = self->expanded && self->geom.card.contains(x, y);
        if (!self->hovered && (inCapsule || inCard)) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->hovered = true;
            self->hoverLeaving = false;
            if (inCapsule && !self->expanded && card.taskbar.expandTrigger == L"Hover") {
                self->hoverEntering = true;
                self->hoverEnterAt = Clock::now();
            }
            host.dirty = true;
        }
        Control hit = Control::none;
        float cardX = 0.f, cardY = 0.f;
        int todoRowHit = -1;
        if (inCard) {
            const float cx = x - self->geom.card.left;
            const float cy = y - self->geom.card.top;
            const float canonW = ActivityLayout::widthFor(card.card);
            const float canonH = ActivityLayout::heightFor(card.card);
            const float zoom = std::max(0.01f, ActivityLayout::fitScale(self->geom.card.width, self->geom.card.height, card.card));
            cardX = (cx - (self->geom.card.width - canonW * zoom) * 0.5f) / zoom;
            cardY = (cy - (self->geom.card.height - canonH * zoom) * 0.5f) / zoom;
            MusicLayout layout(self->geom.card.width, scale, host.activeMusicCardMode(card));
            if (card.card != Card::music) hit = ActivityLayout::hit(card, self->geom.card.width, self->geom.card.height, cx, cy);
            else hit = card.panel ? panelHit(*card.panel, cx, cy) : layout.hit(cx, cy);
        } else if (inCapsule) {
            hit = Control::surface;
            bool hasTrack = card.card == Card::music && card.idleState.phase != idle::Phase::Idle &&
                (!host.frame.live || !host.frame.live->key.empty());
            if (hasTrack && self->hovered && self->geom.showControls) {
                for (const auto& [ctrl, box] : taskbarWidgetButtons(self->geom.capsule)) {
                    if (box.contains(x, y)) { hit = ctrl; break; }
                }
            }
        }
        const auto tbMediaGuardCtx = makeLiveMediaGuardContext(card.card == Card::music, host.media.get(), host.frame);
        hit = media_guard::filterLiveMediaControlHit(hit, tbMediaGuardCtx);
        if (message == WM_LBUTTONDOWN) {
            SetCapture(hwnd);
            self->pressed = hit;
            self->pressedPluginAction = pluginActionKey(card,hit);
            self->dragging = false;
            self->pressedShelfIndex = -1;
            self->pressedShelfDelete = -1;
            self->pressedShelfClear = false;
            if (inCard && card.card == Card::extension && card.id == L"shelf:main") {
                if (!card.shelfTiles.empty() && ActivityLayout::shelfClearBox(ActivityLayout::width).contains(cardX, cardY)) {
                    self->pressedShelfClear = true;
                } else if (cardX >= ActivityLayout::ShelfGrid::left && cardX <= ActivityLayout::width - ActivityLayout::ShelfGrid::left &&
                           cardY >= ActivityLayout::ShelfGrid::top && cardY <= ActivityLayout::ShelfGrid::top + ActivityLayout::ShelfGrid::cardH + 6.f) {
                    const float maxX = ActivityLayout::ShelfGrid::maxScroll(ActivityLayout::width, card.shelfTiles.size());
                    const float sx = std::clamp(host.frame.shelfScrollX, 0.f, maxX);
                    for (size_t i = 0; i < card.shelfTiles.size(); ++i) {
                        const auto cb = ActivityLayout::ShelfGrid::cardBox(i, sx);
                        if (ActivityLayout::ShelfGrid::deleteHitBox(cb).contains(cardX, cardY)) {
                            self->pressedShelfDelete = static_cast<int>(i);
                            break;
                        }
                        if (cb.contains(cardX, cardY)) {
                            self->pressedShelfIndex = static_cast<int>(i);
                            break;
                        }
                    }
                }
            }
            if (!self->expanded && hit == Control::surface) {
                GetCursorPos(&self->dragDown);
                self->lastMonitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(self->lastMonitor, &mi)) self->lastWorkArea = mi.rcWork;
                self->livePosPct = card.taskbar.position;
            }
            host.dirty = true;
        }
        if (inCard && card.card == Card::extension && card.id == L"shelf:main") {
            const float maxX = ActivityLayout::ShelfGrid::maxScroll(ActivityLayout::width, card.shelfTiles.size());
            host.frame.shelfScrollX = std::clamp(host.frame.shelfScrollX, 0.f, maxX);
            int nextHoverItem = -1, nextHoverDel = -1;
            if (cardX >= ActivityLayout::ShelfGrid::left && cardX <= ActivityLayout::width - ActivityLayout::ShelfGrid::left &&
                cardY >= ActivityLayout::ShelfGrid::top && cardY <= ActivityLayout::ShelfGrid::top + ActivityLayout::ShelfGrid::cardH + 6.f) {
                for (size_t i = 0; i < card.shelfTiles.size(); ++i) {
                    const auto cb = ActivityLayout::ShelfGrid::cardBox(i, host.frame.shelfScrollX);
                    if (ActivityLayout::ShelfGrid::deleteHitBox(cb).contains(cardX, cardY)) {
                        nextHoverItem = static_cast<int>(i);
                        nextHoverDel = static_cast<int>(i);
                        break;
                    }
                    if (cb.contains(cardX, cardY)) {
                        nextHoverItem = static_cast<int>(i);
                        break;
                    }
                }
            }
            if (host.frame.shelfHoverItem != nextHoverItem || host.frame.shelfHoverDelete != nextHoverDel) {
                host.frame.shelfHoverItem = nextHoverItem;
                host.frame.shelfHoverDelete = nextHoverDel;
                host.dirty = true;
            }
            if (message == WM_LBUTTONUP && (self->pressedShelfClear || self->pressedShelfDelete >= 0 || self->pressedShelfIndex >= 0)) {
                const bool doClear = self->pressedShelfClear && ActivityLayout::shelfClearBox(ActivityLayout::width).contains(cardX, cardY);
                const int doDel = self->pressedShelfDelete;
                self->pressedShelfClear = false;
                self->pressedShelfDelete = -1;
                self->pressedShelfIndex = -1;
                self->pressed = Control::none;
                if (GetCapture() == hwnd) ReleaseCapture();
                if (doClear) {
                    host.settings.send(L"shelfClear");
                    SetEvent(host.settings.wake.value);
                } else if (doDel >= 0 && static_cast<size_t>(doDel) < card.shelfTiles.size() && nextHoverDel == doDel) {
                    host.settings.send(L"shelfRemove", card.shelfTiles[static_cast<size_t>(doDel)].id);
                    SetEvent(host.settings.wake.value);
                }
                host.dirty = true;
                return 0;
            }
        } else if (host.frame.shelfHoverItem != -1 || host.frame.shelfHoverDelete != -1) {
            host.frame.shelfHoverItem = -1;
            host.frame.shelfHoverDelete = -1;
            host.dirty = true;
        }
        if (inCard && card.card == Card::todo && !card.todoRows.empty()) {
            const int row = ActivityLayout::todoRowAt(ActivityLayout::width, cardX, cardY);
            const int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
            const int start = std::clamp(host.frame.todoScroll, 0, maxScroll);
            if (row >= 0 && start + row < static_cast<int>(card.todoRows.size())) todoRowHit = row;
        }
        if (host.frame.todoHoverRow != todoRowHit) {
            host.frame.todoHoverRow = todoRowHit;
            host.dirty = true;
        }
        // 任务栏收起态胶囊支持拖拽切换：拖到顶边 -> 顶栏灵动岛；拖到左/右边 -> 侧边灵动岛；在任务栏水平拖动 -> 调节任务栏位置
        if (!self->expanded && self->pressed == Control::surface && (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)) {
            POINT screenPt{};
            GetCursorPos(&screenPt);
            const float dx = static_cast<float>(screenPt.x - self->dragDown.x) / scale;
            const float dy = static_cast<float>(screenPt.y - self->dragDown.y) / scale;
            HMONITOR curMon = MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST);
            const UINT curMonDpi = queryMonitorDpiOrFallback(curMon, self->dpi);
            const auto dragSnap = evaluateWin32DragSnap(screenPt, curMon, curMonDpi, self->topDocked);
            const bool nearTopEdge = dragSnap.nearTop;
            const bool nearLeftEdge = dragSnap.nearLeft;
            const bool nearRightEdge = dragSnap.nearRight;
            double tbPct = dragSnap.nearTaskbar ? dragSnap.taskbarPosPct : self->livePosPct;
            const bool nearTaskbar = dragSnap.nearTaskbar;

            if (message == WM_MOUSEMOVE) {
                if (self->dragging || std::hypot(dx, dy) > 6.f) {
                    self->dragging = true;
                    self->hoverEntering = false;
                    if (nearTopEdge) {
                        host.snapPreviewTopX = dragSnap.topXRatio;
                        host.snapPreviewTop = true;
                        host.snapPreviewEdge = 0;
                        host.position(false);
                        host.dirty = true;
                    } else if (nearLeftEdge) {
                        host.snapPreviewTop = false;
                        host.snapPreviewEdge = -1;
                        host.snapPreviewYRatio = dragSnap.sideYRatio;
                        host.dirty = true;
                    } else if (nearRightEdge) {
                        host.snapPreviewTop = false;
                        host.snapPreviewEdge = 1;
                        host.snapPreviewYRatio = dragSnap.sideYRatio;
                        host.dirty = true;
                    } else {
                        if (nearTaskbar) self->livePosPct = tbPct;
                        if (host.snapPreviewTop || host.snapPreviewEdge != 0) {
                            host.snapPreviewTop = false;
                            host.snapPreviewEdge = 0;
                            host.dirty = true;
                        }
                    }
                }
                return 0;
            }
            if (self->dragging) {
                self->dragging = false;
                const double finalTopX = host.snapPreviewTopX;
                const double finalYRatio = host.snapPreviewYRatio;
                const int finalEdge = host.snapPreviewEdge;
                const std::wstring targetDisplayId = resolveDisplayIdForMonitor(curMon);
                host.snapPreviewTop = false;
                host.snapPreviewEdge = 0;
                self->pressed = Control::none;
                ReleaseCapture();
                if (nearTopEdge) {
                    host.settings.send(L"sideDockToTop", mm_runtime::encodeDockCommandPayload(L"", targetDisplayId), finalTopX);
                } else if (nearLeftEdge || finalEdge < 0) {
                    host.settings.send(L"sideDockSnap", mm_runtime::encodeDockCommandPayload(L"Left", targetDisplayId), finalYRatio);
                } else if (nearRightEdge || finalEdge > 0) {
                    host.settings.send(L"sideDockSnap", mm_runtime::encodeDockCommandPayload(L"Right", targetDisplayId), finalYRatio);
                } else if (nearTaskbar) {
                    host.settings.send(L"taskbarSnap", mm_runtime::encodeDockCommandPayload(L"", targetDisplayId), tbPct);
                }
                host.dirty = true;
                return 0;
            }
        }
        if (self->hover != hit) {
            self->hover = hit;
            host.dirty = true;
        }
        if (self->pressed == Control::seek && inCard) {
            MusicLayout layout(self->geom.card.width, scale, host.activeMusicCardMode(card));
            float cx = x - self->geom.card.left;
            float left = card.panel ? card.panel->boxes[6].left + 4 : layout.railLeft;
            float length = card.panel ? card.panel->boxes[6].width - 8 : layout.railWidth;
            host.frame.progress = std::clamp((cx - left) / std::max(length, 1.f), 0.f, 1.f);
            if (!host.media) host.settings.seconds = static_cast<int>(std::round(host.frame.progress * host.frame.duration));
            host.dirty = true;
        }
        if (message != WM_LBUTTONUP) return 0;
        Control down = self->pressed;
        auto pressedAction = std::exchange(self->pressedPluginAction,std::wstring{});
        self->pressed = Control::none;
        ReleaseCapture();
        host.dirty = true;
        if (down == Control::seek || down == Control::like || down == Control::previous || down == Control::next || down == Control::play) {
            const auto mediaAction = media_guard::resolveMediaReleaseAction(down, hit, tbMediaGuardCtx);
            switch (mediaAction) {
            case media_guard::MediaReleaseAction::EnqueueSeek:
                if (host.media && host.frame.live) {
                    host.media->enqueue(Control::seek, *host.frame.live, host.frame.progress * host.frame.duration);
                }
                SetEvent(host.settings.wake.value);
                return 0;
            case media_guard::MediaReleaseAction::SendFavoriteTrack:
                host.settings.send(L"favoriteTrack", host.frame.live ? host.frame.live->key : std::wstring{});
                host.activity = Clock::now();
                return 0;
            case media_guard::MediaReleaseAction::EnqueueTransport:
                if (host.media && host.frame.live) {
                    host.media->enqueue(hit, *host.frame.live);
                    host.activity = Clock::now();
                }
                return 0;
            case media_guard::MediaReleaseAction::DemoActionLike:
                host.action(7);
                return 0;
            case media_guard::MediaReleaseAction::DemoActionTrackSwitch:
                host.action(2);
                return 0;
            case media_guard::MediaReleaseAction::DemoActionPlayToggle:
                host.action(6);
                return 0;
            case media_guard::MediaReleaseAction::None:
                if (down == Control::seek) SetEvent(host.settings.wake.value);
                return 0;
            }
        }
        if (down != hit) return 0;
        switch (hit) {
        case Control::translation: host.settings.send(L"translation"); break;
        case Control::musicModeSwitch: host.cycleMusicCardMode(); break;
        case Control::settings:
            host.settings.send(card.card == Card::timer ? L"settingsFocus" : L"settings");
            break;
        case Control::todoManage: host.settings.send(L"settingsFocus"); break;
        case Control::residentCenter: host.settings.send(L"settings"); break;
        case Control::close:
            if (card.card == Card::timer) host.settings.send(L"delete", card.id, card.revision);
            else if (card.card == Card::todo) host.settings.send(L"closeTodoIsland");
            else host.action(1);
            break;
        case Control::todoNew: case Control::residentTodo: PostMessageW(host.window, Settings::quickOpen, 0, 0); break;
        case Control::residentFocus: host.settings.send(L"timerCreate", L"pomodoro"); break;
        case Control::extensionFirst: case Control::extensionSecond: case Control::extensionThird: case Control::extensionFourth:
        case Control::extensionFifth: case Control::extensionSixth: case Control::extensionSeventh: case Control::extensionEighth:
            if (!pressedAction.empty() && pressedAction == pluginActionKey(card,hit)) {
                auto cmd = card.id.starts_with(L"ai_session:") ? L"aiSessionAction"
                    : (card.id.starts_with(L"api:") ? L"apiDisplayChoice" : L"pluginCardClick");
                host.settings.send(cmd, pressedAction);
            }
            break;
        case Control::primary:
        case Control::auxiliary:
            host.settings.send(hit == Control::primary ? card.primary : card.auxiliary, card.id, card.revision);
            break;
        case Control::like: host.action(7); break;
        case Control::previous:
        case Control::next: host.action(2); break;
        case Control::play: host.action(6); break;
        case Control::audio: if (host.media) host.audio(0, true); else host.action(8); break;
        case Control::sessionSwitch:
            if (host.media && host.frame.live) {
                if (host.frame.live->sessionCount > 1) host.media->cycleSession();
                else if (!host.frame.live->source.empty()) host.settings.send(L"activateApp", host.frame.live->source);
            }
            break;
        case Control::surface:
            if (inCard && card.card == Card::extension && card.id.starts_with(L"ai_session:")) {
                host.settings.send(L"aiSessionFocus", card.id.substr(11));
            } else if (inCard && card.card == Card::extension && card.id.starts_with(L"api:") && !card.displayLink.empty()) {
                host.settings.send(L"apiDisplayOpen", card.id.substr(4));
            } else if (inCard && todoRowHit >= 0) {
                const int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
                const int start = std::clamp(host.frame.todoScroll, 0, maxScroll);
                if (start + todoRowHit < static_cast<int>(card.todoRows.size())) {
                    host.settings.send(
                        cardX >= ActivityLayout::width - 96.f ? L"todoSnooze" : L"todoComplete",
                        card.todoRows[static_cast<size_t>(start + todoRowHit)].id);
                }
            } else {
                host.action(1);
            }
            break;
        default: break;
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

LRESULT CALLBACK SideDockHost::procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<SideDockHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || !self->owner) return DefWindowProcW(hwnd, message, wp, lp);
    Host& host = *self->owner;
    const float scale = render_lifecycle::dpiScale(self->dpi);
    switch (message) {
    case WM_GETOBJECT:
        if (self->uiaHost) {
            self->syncAccessibility(host.frame.activity ? host.frame.activity->title : L"", false);
            if (auto res = self->uiaHost->handleGetObject(wp, lp)) return *res;
        }
        break;
    case accessibility::IslandUiaHost::kDefaultAsyncDispatchMessage:
        if (self->uiaHost) self->uiaHost->drainPendingActions();
        return 0;
    case WM_KEYDOWN: {
        const auto key = accessibility::keyboardKeyFromWin32Vk(static_cast<uint32_t>(wp));
        if (key != accessibility::KeyboardKey::Unknown) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const auto tree = self->buildSurfaceTree(host.frame.activity ? host.frame.activity->title : L"");
            const auto outcome = self->keyboardNav.handleKeyDown(key, shift, self->expanded, tree);
            if (outcome.handled) {
                if (outcome.requestCollapse && self->expanded) host.action(1);
                else if (outcome.requestExitFocus) self->keyboardNav.exitFocus();
                else if (outcome.activateNode) {
                    if (outcome.activateNode->actionKind == accessibility::NodeActionKind::ExpandIsland && !self->expanded) host.action(1);
                    else if (outcome.activateNode->actionKind == accessibility::NodeActionKind::CollapseIsland && self->expanded) host.action(1);
                }
                self->syncAccessibility(host.frame.activity ? host.frame.activity->title : L"", true);
                if (outcome.focusChanged && self->uiaHost) self->uiaHost->notifyFocusChanged();
                host.dirty = true;
                return 0;
            }
        }
        break;
    }
    case WM_KILLFOCUS:
        self->keyboardNav.exitFocus();
        host.dirty = true;
        return 0;
    case WM_NCDESTROY:
        if (self->uiaHost) self->uiaHost->disconnect();
        break;
    case WM_DPICHANGED: {
        const auto transition = render_lifecycle::evaluateRuntimeDpiChange(self->dpi, LOWORD(wp));
        self->dpi = transition.dpi;
        if (transition.invalidateRegionCache) self->regionCache = {};
        if (transition.rebuildRenderer) {
            self->needsRendererRebuild = true;
            self->presentation.onRendererReset();
            self->recovery.reset();
        }
        if (auto* rect = reinterpret_cast<const RECT*>(lp)) {
            SetWindowPos(hwnd, nullptr, rect->left, rect->top,
                rect->right - rect->left, rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        const Box activeBox = self->lastRegionBox.width > 0.f ? self->lastRegionBox : self->place.capsule;
        self->updateInputRegion(activeBox, self->lastRegionPreviewOnly);
        host.secondaryIslands.invalidateTopology();
        host.dirty = true;
        host.settings.send(L"displays");
        return 0;
    }
    case WM_QUERYENDSESSION:
        return host.sessionEnd.onQueryEndSession() ? TRUE : FALSE;
    case WM_ENDSESSION:
        if (wp != 0) host.handleEndSession();
        return 0;
    case WM_CLOSE:
        host.requestExit();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta != 0) host.scroll(delta);
        return 0;
    }
    case WM_RBUTTONUP:
        // 与顶部灵动岛右键隐藏逻辑完全一致：未展开时右键隐藏/恢复，展开时弹出菜单
        if (!self->expanded && host.frame.activity->card != Card::notice) {
            host.settings.tier = 0;
            host.opening = false;
            host.activity = Clock::now();
            host.settings.send(L"toggleVisibility");
        } else {
            host.trayMenu();
        }
        return 0;
    case WM_MOUSELEAVE:
        self->hovered = false;
        self->hasCursor = false;
        self->hoverEntering = false;
        if (expanded_dock::shouldAutoCollapseOnMouseLeave(
                self->expanded,
                expanded_dock::parseExpandTriggerKind(host.frame.activity->sideDock.expandTrigger))) {
            self->hoverLeaving = true;
            self->hoverLeaveAt = Clock::now();
        }
        self->hover = Control::none;
        host.frame.todoHoverRow = -1;
        host.frame.shelfHoverItem = -1;
        host.frame.shelfHoverDelete = -1;
        host.dirty = true;
        return 0;
    case WM_CAPTURECHANGED:
        self->dragging = false;
        host.snapPreviewTop = false;
        host.snapPreviewTaskbar = false;
        self->pressed = Control::none;
        host.dirty = true;
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEMOVE: {
        float x = GET_X_LPARAM(lp) / scale;
        float y = GET_Y_LPARAM(lp) / scale;
        self->hasCursor = true;
        self->cursorX = x;
        self->cursorY = y;
        const auto& card = *host.frame.activity;
        bool inCapsule = self->place.capsule.contains(x, y);
        bool inCard = self->expanded && self->place.card.contains(x, y);
        if (!self->hovered && (inCapsule || inCard)) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->hovered = true;
            self->hoverLeaving = false;
            if (inCapsule && !self->expanded && card.sideDock.expandTrigger == L"Hover") {
                self->hoverEntering = true;
                self->hoverEnterAt = Clock::now();
            }
            host.dirty = true;
        }
        POINT screenPt{};
        GetCursorPos(&screenPt);
        // 严格限定：只有收起态竖胶囊（!self->expanded）才允许拖动；展开卡片点击空白处绝不乱移动！
        if (!self->expanded && message == WM_LBUTTONDOWN && inCapsule) {
            if (!card.enabled) {
                // 点击侧边隐藏蓝条直接原地恢复显示（带弹簧还原动画）
                host.settings.send(L"toggleVisibility");
                return 0;
            }
            // 点击侧边底部多任务卫星微徽章：直接切换到下一个运行中的灵动岛胶囊！
            if (card.hasSatellite() && y >= (self->place.capsule.top + self->place.capsule.height - 22.f)) {
                host.settings.send(L"islandCycle", {}, 1);
                return 0;
            }
            SetCapture(hwnd);
            self->pressed = Control::surface;
            self->dragDown = screenPt;
            self->dragStartYRatio = self->liveYRatio;
            RECT curWr{};
            GetWindowRect(hwnd, &curWr);
            self->dragStartWinY = curWr.top;
            self->lockedCapY = self->place.capsule.top;
            self->dragging = false;
            host.dirty = true;
            return 0;
        }
        if (!self->expanded && self->pressed == Control::surface && (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)) {
            float dy = static_cast<float>(screenPt.y - self->dragDown.y) / scale;
            HMONITOR curMon = MonitorFromPoint(screenPt, MONITOR_DEFAULTTONEAREST);
            const UINT curMonDpi = queryMonitorDpiOrFallback(curMon, self->dpi);
            MONITORINFO curMi{sizeof(curMi)};
            const RECT curWorkArea = (curMon && GetMonitorInfoW(curMon, &curMi)) ? curMi.rcWork : self->lastWorkArea;
            const auto dragSnap = evaluateWin32DragSnap(screenPt, curMon, curMonDpi);
            const bool nearTopEdge = dragSnap.nearTop;
            const bool nearLeftEdge = dragSnap.nearLeft;
            const bool nearRightEdge = dragSnap.nearRight;
            double tbPct = dragSnap.taskbarPosPct;
            const bool nearTaskbar = dragSnap.nearTaskbar;

            if (message == WM_MOUSEMOVE) {
                if (std::abs(dy) > 4.f || std::abs(screenPt.x - self->dragDown.x) > static_cast<int>(10.f * scale)) {
                    self->dragging = true;
                    // 按光标所在显示器的实时工作区与 DPI 钳位，兼容负坐标与混合 DPI 跨屏拖拽
                    mm_runtime::SideDockDragClampInput clampIn{};
                    clampIn.cursorY = screenPt.y;
                    clampIn.dragDownY = self->dragDown.y;
                    clampIn.dragStartWinY = self->dragStartWinY;
                    clampIn.workArea = {curWorkArea.left, curWorkArea.top, curWorkArea.right, curWorkArea.bottom};
                    clampIn.monitorDpi = curMonDpi;
                    clampIn.capsuleHeightDp = self->place.capsule.height;
                    clampIn.lockedCapYDp = self->lockedCapY;
                    clampIn.safeMarginDp = sidedock::kSafeMarginDp;
                    const auto clampOut = mm_runtime::computeSideDockDragClamp(clampIn);
                    if (clampOut.valid) {
                        if (clampOut.clampedWinY != self->place.winY) {
                            self->place.winY = clampOut.clampedWinY;
                            SetWindowPos(hwnd, HWND_TOPMOST, self->place.winX, clampOut.clampedWinY, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
                        }
                        self->liveYRatio = clampOut.liveYRatio;
                    }
                    // 拖到顶边时激活顶部蓝色预定位轮廓框；拖到底部/顶部水平任务栏时激活任务栏预览
                    if (nearTaskbar) {
                        host.snapPreviewTaskbar = true;
                        host.snapPreviewTaskbarPct = tbPct;
                        host.snapPreviewTop = false;
                        host.dirty = true;
                    } else if (nearTopEdge) {
                        host.snapPreviewTopX = dragSnap.topXRatio;
                        host.snapPreviewTop = true;
                        host.snapPreviewTaskbar = false;
                        host.position(false);
                        host.dirty = true;
                    } else if (host.snapPreviewTop || host.snapPreviewTaskbar) {
                        host.snapPreviewTop = false;
                        host.snapPreviewTaskbar = false;
                        host.dirty = true;
                    }
                }
                return 0;
            }
            // WM_LBUTTONUP：明确拖到任务栏、屏幕顶边或对侧/跨屏侧边时切换形态，其余情况稳稳留在当前侧边
            bool wasDragging = self->dragging;
            self->dragging = false;
            double finalTopX = host.snapPreviewTopX;
            double finalTbPct = host.snapPreviewTaskbarPct;
            bool finalTb = host.snapPreviewTaskbar || nearTaskbar;
            const std::wstring targetDisplayId = resolveDisplayIdForMonitor(curMon);
            const bool crossMonitor = !targetDisplayId.empty() && targetDisplayId != card.display;
            host.snapPreviewTop = false;
            host.snapPreviewTaskbar = false;
            self->pressed = Control::none;
            ReleaseCapture();
            if (wasDragging) {
                if (finalTb) {
                    host.settings.send(L"taskbarSnap", mm_runtime::encodeDockCommandPayload(L"", targetDisplayId), nearTaskbar ? tbPct : finalTbPct);
                } else if (nearTopEdge) {
                    host.settings.send(L"sideDockToTop", mm_runtime::encodeDockCommandPayload(L"", targetDisplayId), finalTopX);
                } else if (nearRightEdge && (!self->place.rightEdge || crossMonitor)) {
                    host.settings.send(L"sideDockSnap", mm_runtime::encodeDockCommandPayload(L"Right", targetDisplayId), self->liveYRatio);
                } else if (nearLeftEdge && (self->place.rightEdge || crossMonitor)) {
                    host.settings.send(L"sideDockSnap", mm_runtime::encodeDockCommandPayload(L"Left", targetDisplayId), self->liveYRatio);
                } else {
                    host.settings.send(L"sideDockMoveY", {}, self->liveYRatio);
                }
            } else if (inCapsule) {
                host.action(1);
            }
            host.dirty = true;
            return 0;
        }

        // 展开态标准横向卡片命中与交互（与主岛 / TaskbarHost 共享媒体守卫与 Todo/Shelf/API 交互）
        Control hit = Control::none;
        float cardX = 0.f, cardY = 0.f;
        int todoRowHit = -1;
        if (inCard) {
            const float cx = x - self->place.card.left;
            const float cy = y - self->place.card.top;
            const float canonW = ActivityLayout::widthFor(card.card);
            const float canonH = ActivityLayout::heightFor(card.card);
            const float zoom = std::max(0.01f, ActivityLayout::fitScale(self->place.card.width, self->place.card.height, card.card));
            cardX = (cx - (self->place.card.width - canonW * zoom) * 0.5f) / zoom;
            cardY = (cy - (self->place.card.height - canonH * zoom) * 0.5f) / zoom;
            MusicLayout layout(self->place.card.width, scale, host.activeMusicCardMode(card));
            if (card.card != Card::music) hit = ActivityLayout::hit(card, self->place.card.width, self->place.card.height, cx, cy);
            else hit = card.panel ? panelHit(*card.panel, cx, cy) : layout.hit(cx, cy);
        } else if (inCapsule) {
            hit = Control::surface;
        }
        const auto sdMediaGuardCtx = makeLiveMediaGuardContext(card.card == Card::music, host.media.get(), host.frame);
        hit = media_guard::filterLiveMediaControlHit(hit, sdMediaGuardCtx);
        if (message == WM_LBUTTONDOWN) {
            SetCapture(hwnd);
            self->pressed = hit;
            self->pressedPluginAction = pluginActionKey(card,hit);
            self->pressedShelfIndex = -1;
            self->pressedShelfDelete = -1;
            self->pressedShelfClear = false;
            if (inCard && card.card == Card::extension && card.id == L"shelf:main") {
                if (!card.shelfTiles.empty() && ActivityLayout::shelfClearBox(ActivityLayout::width).contains(cardX, cardY)) {
                    self->pressedShelfClear = true;
                } else if (cardX >= ActivityLayout::ShelfGrid::left && cardX <= ActivityLayout::width - ActivityLayout::ShelfGrid::left &&
                           cardY >= ActivityLayout::ShelfGrid::top && cardY <= ActivityLayout::ShelfGrid::top + ActivityLayout::ShelfGrid::cardH + 6.f) {
                    const float maxX = ActivityLayout::ShelfGrid::maxScroll(ActivityLayout::width, card.shelfTiles.size());
                    const float sx = std::clamp(host.frame.shelfScrollX, 0.f, maxX);
                    for (size_t i = 0; i < card.shelfTiles.size(); ++i) {
                        const auto cb = ActivityLayout::ShelfGrid::cardBox(i, sx);
                        if (ActivityLayout::ShelfGrid::deleteHitBox(cb).contains(cardX, cardY)) {
                            self->pressedShelfDelete = static_cast<int>(i);
                            break;
                        }
                        if (cb.contains(cardX, cardY)) {
                            self->pressedShelfIndex = static_cast<int>(i);
                            break;
                        }
                    }
                }
            }
            host.dirty = true;
        }
        if (inCard && card.card == Card::extension && card.id == L"shelf:main") {
            const float maxX = ActivityLayout::ShelfGrid::maxScroll(ActivityLayout::width, card.shelfTiles.size());
            host.frame.shelfScrollX = std::clamp(host.frame.shelfScrollX, 0.f, maxX);
            int nextHoverItem = -1, nextHoverDel = -1;
            if (cardX >= ActivityLayout::ShelfGrid::left && cardX <= ActivityLayout::width - ActivityLayout::ShelfGrid::left &&
                cardY >= ActivityLayout::ShelfGrid::top && cardY <= ActivityLayout::ShelfGrid::top + ActivityLayout::ShelfGrid::cardH + 6.f) {
                for (size_t i = 0; i < card.shelfTiles.size(); ++i) {
                    const auto cb = ActivityLayout::ShelfGrid::cardBox(i, host.frame.shelfScrollX);
                    if (ActivityLayout::ShelfGrid::deleteHitBox(cb).contains(cardX, cardY)) {
                        nextHoverItem = static_cast<int>(i);
                        nextHoverDel = static_cast<int>(i);
                        break;
                    }
                    if (cb.contains(cardX, cardY)) {
                        nextHoverItem = static_cast<int>(i);
                        break;
                    }
                }
            }
            if (host.frame.shelfHoverItem != nextHoverItem || host.frame.shelfHoverDelete != nextHoverDel) {
                host.frame.shelfHoverItem = nextHoverItem;
                host.frame.shelfHoverDelete = nextHoverDel;
                host.dirty = true;
            }
            if (message == WM_LBUTTONUP && (self->pressedShelfClear || self->pressedShelfDelete >= 0 || self->pressedShelfIndex >= 0)) {
                const bool doClear = self->pressedShelfClear && ActivityLayout::shelfClearBox(ActivityLayout::width).contains(cardX, cardY);
                const int doDel = self->pressedShelfDelete;
                self->pressedShelfClear = false;
                self->pressedShelfDelete = -1;
                self->pressedShelfIndex = -1;
                self->pressed = Control::none;
                if (GetCapture() == hwnd) ReleaseCapture();
                if (doClear) {
                    host.settings.send(L"shelfClear");
                    SetEvent(host.settings.wake.value);
                } else if (doDel >= 0 && static_cast<size_t>(doDel) < card.shelfTiles.size() && nextHoverDel == doDel) {
                    host.settings.send(L"shelfRemove", card.shelfTiles[static_cast<size_t>(doDel)].id);
                    SetEvent(host.settings.wake.value);
                }
                host.dirty = true;
                return 0;
            }
        } else if (host.frame.shelfHoverItem != -1 || host.frame.shelfHoverDelete != -1) {
            host.frame.shelfHoverItem = -1;
            host.frame.shelfHoverDelete = -1;
            host.dirty = true;
        }
        if (inCard && card.card == Card::todo && !card.todoRows.empty()) {
            const int row = ActivityLayout::todoRowAt(ActivityLayout::width, cardX, cardY);
            const int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
            const int start = std::clamp(host.frame.todoScroll, 0, maxScroll);
            if (row >= 0 && start + row < static_cast<int>(card.todoRows.size())) todoRowHit = row;
        }
        if (host.frame.todoHoverRow != todoRowHit) {
            host.frame.todoHoverRow = todoRowHit;
            host.dirty = true;
        }
        if (self->hover != hit) {
            self->hover = hit;
            host.dirty = true;
        }
        if (self->pressed == Control::seek && inCard) {
            MusicLayout layout(self->place.card.width, scale, host.activeMusicCardMode(card));
            float cx = x - self->place.card.left;
            float left = card.panel ? card.panel->boxes[6].left + 4 : layout.railLeft;
            float length = card.panel ? card.panel->boxes[6].width - 8 : layout.railWidth;
            host.frame.progress = std::clamp((cx - left) / std::max(length, 1.f), 0.f, 1.f);
            if (!host.media) host.settings.seconds = static_cast<int>(std::round(host.frame.progress * host.frame.duration));
            host.dirty = true;
        }
        if (message != WM_LBUTTONUP) return 0;
        Control down = self->pressed;
        auto pressedAction = std::exchange(self->pressedPluginAction,std::wstring{});
        self->pressed = Control::none;
        ReleaseCapture();
        host.dirty = true;
        if (down == Control::seek || down == Control::like || down == Control::previous || down == Control::next || down == Control::play) {
            const auto mediaAction = media_guard::resolveMediaReleaseAction(down, hit, sdMediaGuardCtx);
            switch (mediaAction) {
            case media_guard::MediaReleaseAction::EnqueueSeek:
                if (host.media && host.frame.live) {
                    host.media->enqueue(Control::seek, *host.frame.live, host.frame.progress * host.frame.duration);
                }
                SetEvent(host.settings.wake.value);
                return 0;
            case media_guard::MediaReleaseAction::SendFavoriteTrack:
                host.settings.send(L"favoriteTrack", host.frame.live ? host.frame.live->key : std::wstring{});
                host.activity = Clock::now();
                return 0;
            case media_guard::MediaReleaseAction::EnqueueTransport:
                if (host.media && host.frame.live) {
                    host.media->enqueue(hit, *host.frame.live);
                    host.activity = Clock::now();
                }
                return 0;
            case media_guard::MediaReleaseAction::DemoActionLike:
                host.action(7);
                return 0;
            case media_guard::MediaReleaseAction::DemoActionTrackSwitch:
                host.action(2);
                return 0;
            case media_guard::MediaReleaseAction::DemoActionPlayToggle:
                host.action(6);
                return 0;
            case media_guard::MediaReleaseAction::None:
                if (down == Control::seek) SetEvent(host.settings.wake.value);
                return 0;
            }
        }
        if (down != hit) return 0;
        switch (hit) {
        case Control::translation: host.settings.send(L"translation"); break;
        case Control::musicModeSwitch: host.cycleMusicCardMode(); break;
        case Control::settings: host.settings.send(card.card == Card::timer ? L"settingsFocus" : L"settings"); break;
        case Control::todoManage: host.settings.send(L"settingsFocus"); break;
        case Control::residentCenter: host.settings.send(L"settings"); break;
        case Control::close:
            if (card.card == Card::timer) host.settings.send(L"delete", card.id, card.revision);
            else if (card.card == Card::todo) host.settings.send(L"closeTodoIsland");
            else host.action(1);
            break;
        case Control::todoNew: case Control::residentTodo: PostMessageW(host.window, Settings::quickOpen, 0, 0); break;
        case Control::residentFocus: host.settings.send(L"timerCreate", L"pomodoro"); break;
        case Control::extensionFirst: case Control::extensionSecond: case Control::extensionThird: case Control::extensionFourth:
        case Control::extensionFifth: case Control::extensionSixth: case Control::extensionSeventh: case Control::extensionEighth:
            if (!pressedAction.empty() && pressedAction == pluginActionKey(card,hit)) {
                auto cmd = card.id.starts_with(L"ai_session:") ? L"aiSessionAction"
                    : (card.id.starts_with(L"api:") ? L"apiDisplayChoice" : L"pluginCardClick");
                host.settings.send(cmd, pressedAction);
            }
            break;
        case Control::primary:
        case Control::auxiliary:
            host.settings.send(hit == Control::primary ? card.primary : card.auxiliary, card.id, card.revision);
            break;
        case Control::like: host.action(7); break;
        case Control::previous:
        case Control::next: host.action(2); break;
        case Control::play: host.action(6); break;
        case Control::audio: if (host.media) host.audio(0, true); else host.action(8); break;
        case Control::sessionSwitch:
            if (host.media && host.frame.live) {
                if (host.frame.live->sessionCount > 1) host.media->cycleSession();
                else if (!host.frame.live->source.empty()) host.settings.send(L"activateApp", host.frame.live->source);
            }
            break;
        case Control::surface:
            if (inCard && card.card == Card::extension && card.id.starts_with(L"ai_session:")) {
                host.settings.send(L"aiSessionFocus", card.id.substr(11));
            } else if (inCard && card.card == Card::extension && card.id.starts_with(L"api:") && !card.displayLink.empty()) {
                host.settings.send(L"apiDisplayOpen", card.id.substr(4));
            } else if (inCard && todoRowHit >= 0) {
                const int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
                const int start = std::clamp(host.frame.todoScroll, 0, maxScroll);
                if (start + todoRowHit < static_cast<int>(card.todoRows.size())) {
                    host.settings.send(
                        cardX >= ActivityLayout::width - 96.f ? L"todoSnooze" : L"todoComplete",
                        card.todoRows[static_cast<size_t>(start + todoRowHit)].id);
                }
            } else {
                host.action(1);
            }
            break;
        default: break;
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

int run(bool standalone) noexcept {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HRESULT init = OleInitialize(nullptr);
    HRESULT error = S_OK;
    std::optional<session_lifecycle::ShutdownWatchdog> exitWatchdog;
    try {
        check(init);
        Host host;
        host.open(standalone);
        host.loop();
        // 主事件循环退出后启动可立即唤醒并 join 的 2.8s 防僵尸退出看门狗（零 detach）：
        // 正常析构与刷盘完成后立即 cancelAndJoin() 回收线程；仅当后台阻塞挂死超时才输出诊断日志并兜底退出。
        if (!standalone) {
            exitWatchdog.emplace(2800u, []() {
                const char* msg = "[DotIsle] 退出看门狗超时（2800ms），仍有析构/后台线程未返回，执行兜底退出\n";
                OutputDebugStringA(msg);
                std::fputs(msg, stderr);
                std::fflush(nullptr);
                ::_exit(0);
            });
        }
    } catch (HRESULT result) { error = result; }
      catch (const winrt::hresult_error& exception) { error = exception.code(); }
      catch (...) { error = E_FAIL; }
    Renderer::shutdownAsyncWorkers();
    Renderer::shutdownThreadDispatcherQueue();
    if (SUCCEEDED(init)) OleUninitialize();
    if (previous) SetThreadDpiAwarenessContext(previous);
    if (exitWatchdog) {
        exitWatchdog->cancelAndJoin();
        exitWatchdog.reset();
    }
    if (FAILED(error)) {
        char line[128];
        sprintf_s(line,"DotIsle POC failed: 0x%08lX\n",static_cast<unsigned long>(error));
        OutputDebugStringA(line);
        std::fputs(line,stderr);
        return 1;
    }
    return 0;
}
}
