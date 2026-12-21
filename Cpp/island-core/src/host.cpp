#include "host.h"
#include "singleton_retry.h"
#include "startup_signature_win32.h"
#include "a11y_policy.h"
#include "island_interaction.h"
#include "i18n.h"
#include "accessible_palette.h"
#include <utility>
#include "handles.h"
#include "media.h"
#include "morph.h"
#include "renderer.h"
#include "system.h"
#include "displays.h"
#include "quick.h"
#include "floating_menu.h"
#include "activity_pills.h"
#include "taskbar.h"
#include "fullscreen_detector.h"
#include "surface_visibility.h"
#include "sidedock.h"
#include "single_pointer.h"
#include "single_line_input.h"
#include "loop_cache.h"
#include "ole_dnd.h"
#include <imm.h>
#include <ole2.h>
#include "render_recovery.h"
#include "host_input_policy.h"
#include "uia_focus.h"
#include <uiautomation.h>
#include <dbt.h>
#include <filesystem>
#include <dxgi.h>
#include <d2d1.h>
#include <psapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <format>
#include <winrt/base.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include "text_scale.h"

namespace island {
using Clock = std::chrono::steady_clock;
static float elapsed(Clock::time_point start) {
    return std::chrono::duration<float>(Clock::now() - start).count();
}

static bool isSystemDarkTheme() {
    DWORD light = 0;
    DWORD size = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) == ERROR_SUCCESS) {
        return light == 0;
    }
    return true;
}

static fullscreen_detector::NotificationState mapNotificationState(QUERY_USER_NOTIFICATION_STATE state) noexcept {
    switch (state) {
    case QUNS_NOT_PRESENT:
        return fullscreen_detector::NotificationState::NotPresent;
    case QUNS_BUSY:
        return fullscreen_detector::NotificationState::Busy;
    case QUNS_RUNNING_D3D_FULL_SCREEN:
        return fullscreen_detector::NotificationState::RunningD3DFullScreen;
    case QUNS_PRESENTATION_MODE:
        return fullscreen_detector::NotificationState::PresentationMode;
    case QUNS_ACCEPTS_NOTIFICATIONS:
        return fullscreen_detector::NotificationState::AcceptsNotifications;
    case QUNS_QUIET_TIME:
        return fullscreen_detector::NotificationState::QuietTime;
    case QUNS_APP:
        return fullscreen_detector::NotificationState::App;
    default:
        return fullscreen_detector::NotificationState::Unknown;
    }
}

static HMONITOR detectFullscreenMonitor(HWND window) {
    HWND foreground = GetForegroundWindow();
    if (!foreground || foreground == window || foreground == GetShellWindow() || IsIconic(foreground)) return nullptr;

    wchar_t name[128]{};
    const int nameLen = GetClassNameW(foreground, name, ARRAYSIZE(name));
    const std::wstring_view className =
        nameLen > 0 ? std::wstring_view(name, static_cast<std::size_t>(nameLen)) : std::wstring_view{};

    HMONITOR fgMonitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
    if (!fgMonitor) return nullptr;

    MONITORINFO info{};
    info.cbSize = sizeof(info);
    const bool hasMonitorBounds = (GetMonitorInfoW(fgMonitor, &info) != FALSE);

    RECT rect{};
    bool hasWindowBounds =
        SUCCEEDED(DwmGetWindowAttribute(foreground, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect)));
    if (!hasWindowBounds) {
        hasWindowBounds = (GetWindowRect(foreground, &rect) != FALSE);
    }

    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    const bool hasNotificationState = SUCCEEDED(SHQueryUserNotificationState(&quns));

    fullscreen_detector::FullscreenEvalInput evalIn{};
    evalIn.hasForeground = true;
    evalIn.isSelfOrShell = false;
    evalIn.isIconic = false;
    evalIn.className = className;
    evalIn.hasWindowBounds = hasWindowBounds;
    if (hasWindowBounds) {
        evalIn.windowBounds = {static_cast<std::int32_t>(rect.left), static_cast<std::int32_t>(rect.top),
                               static_cast<std::int32_t>(rect.right), static_cast<std::int32_t>(rect.bottom)};
    }
    evalIn.hasMonitorBounds = hasMonitorBounds;
    if (hasMonitorBounds) {
        evalIn.monitorBounds = {
            static_cast<std::int32_t>(info.rcMonitor.left), static_cast<std::int32_t>(info.rcMonitor.top),
            static_cast<std::int32_t>(info.rcMonitor.right), static_cast<std::int32_t>(info.rcMonitor.bottom)};
    }
    evalIn.hasNotificationState = hasNotificationState;
    evalIn.notificationState = mapNotificationState(quns);

    return fullscreen_detector::evaluateForegroundFullscreen(evalIn) ? fgMonitor : nullptr;
}

static std::chrono::nanoseconds queryDwmActiveFrameInterval(HWND hwnd) noexcept {
    uint64_t qpcRefreshPeriod = 0;
    uint64_t qpcFrequency = 0;
    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
        qpcFrequency = static_cast<uint64_t>(freq.QuadPart);
        DWM_TIMING_INFO timing{};
        timing.cbSize = sizeof(DWM_TIMING_INFO);
        if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing))) {
            qpcRefreshPeriod = static_cast<uint64_t>(timing.qpcRefreshPeriod);
        }
    }
    uint32_t monitorHz = 0;
    if (qpcRefreshPeriod == 0 || qpcFrequency == 0) {
        HMONITOR mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY)
                            : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (mon && GetMonitorInfoW(mon, &mi)) {
            DEVMODEW dm{};
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
                monitorHz = static_cast<uint32_t>(dm.dmDisplayFrequency);
            }
        }
    }
    return std::chrono::nanoseconds(
        island_interaction::resolveActiveFrameIntervalNs(qpcRefreshPeriod, qpcFrequency, monitorHz));
}

static void report(float cpu, float total, unsigned frames, float seconds) {
    static ULONGLONG lastHandleLogMs = 0;
    const ULONGLONG nowMs = GetTickCount64();
    auto snap = captureResourceSnapshot();
    std::string line;
    if (lastHandleLogMs == 0 || nowMs - lastHandleLogMs >= 60000) {
        lastHandleLogMs = nowMs;
        line = std::format("[DotIsle] {:.1f} fps, mean submit {:.3f} ms, mean interval {:.3f} ms, private WS {:.2f} "
                           "MiB, handles={} gdi={} user={}\n",
                           frames / seconds, frames ? cpu / frames : 0.f, frames ? total / frames : 0.f,
                           snap.privateWorkingSetMiB, snap.kernelHandles, snap.gdiObjects, snap.userObjects);
    } else {
        line = std::format(
            "[DotIsle] {:.1f} fps, mean submit {:.3f} ms, mean interval {:.3f} ms, private WS {:.2f} MiB\n",
            frames / seconds, frames ? cpu / frames : 0.f, frames ? total / frames : 0.f, snap.privateWorkingSetMiB);
    }
    OutputDebugStringA(line.c_str());
    std::fputs(line.c_str(), stdout);
    std::fflush(stdout);
}

struct BottomHint {
    HWND window{};
    Renderer renderer;
    std::shared_ptr<const Activity> displayed;
    UINT resolution = 0;
    Clock::time_point hiddenAt{};
    a11y::AlertTimer timer;
    bool visible = false;
    bool hovered = false;
    a11y::SurfaceUiaHost uia;

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<BottomHint*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self) {
            if (message == WM_GETOBJECT) {
                LRESULT uiaRes = 0;
                if (self->uia.handleGetObject(hwnd, wp, lp, uiaRes)) return uiaRes;
            } else if (message == WM_DESTROY) {
                self->uia.disconnect();
            }
        }
        return DefWindowProcW(hwnd, message, wp, lp);
    }

    void clear() {
        uia.disconnect();
        if (window) {
            ShowWindow(window, SW_HIDE);
            renderer.ResetRenderer();
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            DestroyWindow(window);
            window = nullptr;
        }
        displayed.reset();
        timer.cancel();
        visible = false;
        hovered = false;
    }

    ~BottomHint() { clear(); }

    bool isHoveredOrFocused() const {
        if (!window || !visible) return false;
        if (GetFocus() == window || GetForegroundWindow() == window) return true;
        POINT pt{};
        RECT wr{};
        return GetCursorPos(&pt) && GetWindowRect(window, &wr) && PtInRect(&wr, pt) != FALSE;
    }

    void update(HWND anchor, UINT dpi, const std::shared_ptr<const Activity>& notice, const Renderer& mainRenderer,
                const a11y::TimingConfig& timing) {
        auto now = Clock::now();
        const ULONGLONG nowMs = GetTickCount64();
        if (!notice) {
            if (visible && window) {
                uia.disconnect();
                ShowWindow(window, SW_HIDE);
                visible = false;
                hiddenAt = now;
            }
            displayed.reset();
            timer.cancel();
            hovered = false;
            if (window && !visible && now - hiddenAt >= std::chrono::seconds(30)) clear();
            return;
        }
        if (resolution != dpi) clear();
        if (displayed == notice) {
            timer.updateConfig(nowMs, timing);
            hovered = isHoveredOrFocused();
            if (visible && timer.tick(nowMs, hovered)) {
                uia.disconnect();
                ShowWindow(window, SW_HIDE);
                visible = false;
                hovered = false;
                hiddenAt = now;
            }
            return;
        }
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetMonitorInfoW(MonitorFromWindow(anchor, MONITOR_DEFAULTTOPRIMARY), &monitor)) return;
        auto area = monitor.rcWork;
        int width = MulDiv(272, dpi, 96), height = MulDiv(80, dpi, 96);
        int left = area.left + (area.right - area.left - width) / 2;
        int upper = area.bottom - height - MulDiv(40, dpi, 96);
        if (!window) {
            WNDCLASSW wc{};
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpfnWndProc = procedure;
            wc.lpszClassName = L"DotIsle.Core.BottomOsd";
            RegisterClassW(&wc);
            const auto osdTitle = i18n::tr("island.a11y.systemStatusRoot", L"点屿 · 系统状态");
            window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
                                         WS_EX_TRANSPARENT,
                                     wc.lpszClassName, osdTitle.c_str(), WS_POPUP, left, upper, width, height, nullptr,
                                     nullptr, wc.hInstance, nullptr);
            if (!window) return;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            resolution = dpi;
            try {
                renderer.ResumeRenderer(window, dpi, &mainRenderer);
            } catch (HRESULT hr) {
                const std::string msg = std::format("[DotIsle] BottomHint ResumeRenderer failed (0x{:08X})\n",
                                                    static_cast<unsigned long>(hr));
                OutputDebugStringA(msg.c_str());
                std::fputs(msg.c_str(), stderr);
                clear();
                return;
            } catch (const std::exception& ex) {
                const std::string msg = std::format("[DotIsle] BottomHint ResumeRenderer exception: {}\n", ex.what());
                OutputDebugStringA(msg.c_str());
                std::fputs(msg.c_str(), stderr);
                clear();
                return;
            } catch (...) {
                OutputDebugStringA("[DotIsle] BottomHint ResumeRenderer unknown exception\n");
                std::fputs("[DotIsle] BottomHint ResumeRenderer unknown exception\n", stderr);
                clear();
                return;
            }
        }
        Frame hint;
        hint.bottom = true;
        hint.activity = notice;
        hint.age = a11y::kCrystalStaticAge;
        hint.rippleAge = a11y::kCrystalStaticRippleAge;
        hint.width = 240;
        hint.height = 44;
        hint.radius = 22;
        bool drew = false;
        try {
            drew = renderer.draw(hint);
        } catch (HRESULT hr) {
            const std::string msg =
                std::format("[DotIsle] BottomHint draw failed (0x{:08X})\n", static_cast<unsigned long>(hr));
            OutputDebugStringA(msg.c_str());
            std::fputs(msg.c_str(), stderr);
            clear();
            return;
        } catch (const std::exception& ex) {
            const std::string msg = std::format("[DotIsle] BottomHint draw exception: {}\n", ex.what());
            OutputDebugStringA(msg.c_str());
            std::fputs(msg.c_str(), stderr);
            clear();
            return;
        } catch (...) {
            OutputDebugStringA("[DotIsle] BottomHint draw unknown exception\n");
            std::fputs("[DotIsle] BottomHint draw unknown exception\n", stderr);
            clear();
            return;
        }
        if (!drew) return;
        SetWindowPos(window, HWND_TOPMOST, left, upper, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        uia.attach(window);
        a11y::A11yTreeSnapshot snap{};
        snap.surface = a11y::SurfaceKind::BottomOsd;
        snap.rootName = i18n::tr("island.a11y.systemStatusRoot", L"点屿 · 系统状态");
        snap.rootRole = a11y::A11yRole::StatusBar;
        snap.interactive = false;
        snap.liveStatus = true;
        snap.liveAssertive = false;
        snap.dpiScale = static_cast<float>(dpi) / 96.f;
        snap.rootBounds = a11y::DipRect{16.f, 18.f, 240.f, 44.f};
        std::wstring statusText = notice->title;
        if (!notice->detail.empty()) {
            if (!statusText.empty()) statusText += L"，";
            statusText += notice->detail;
        }
        if (!notice->value.empty()) {
            if (!statusText.empty()) statusText += L"，";
            statusText += notice->value;
        }
        snap.statusText = statusText;
        a11y::A11yNode statusNode{};
        statusNode.id = L"osd_status";
        statusNode.name =
            notice->title.empty() ? i18n::tr("island.a11y.systemStatusNotice", L"系统状态提示") : notice->title;
        statusNode.value = statusText;
        statusNode.role = a11y::A11yRole::Text;
        statusNode.patterns = a11y::kPatternValue;
        statusNode.bounds = snap.rootBounds;
        statusNode.enabled = true;
        statusNode.focusable = false;
        snap.nodes.push_back(std::move(statusNode));
        uia.syncSnapshot(std::move(snap));
        uia.announce(statusText, false, L"DotIsleBottomOsd");
        displayed = notice;
        visible = true;
        hovered = isHoveredOrFocused();
        timer.start(nowMs, 1600, timing, hovered);
    }
};

struct SecondaryMonitorIslands {
    struct Slot {
        std::string monitorId;
        HWND window{};
        Renderer renderer;
        UINT dpi = 96;
        RECT lastBounds{};
        std::shared_ptr<const Activity> lastActivity;
        float lastWidth = 0.f;
        bool visible = false;

        void close() {
            if (window) {
                ShowWindow(window, SW_HIDE);
                renderer.ResetRenderer();
                DestroyWindow(window);
                window = nullptr;
            }
            lastActivity.reset();
            visible = false;
        }
        ~Slot() { close(); }
    };

    std::vector<std::unique_ptr<Slot>> slots;

    void clear() {
        for (auto& s : slots) {
            if (s) s->close();
        }
        slots.clear();
    }

    ~SecondaryMonitorIslands() { clear(); }

    void update(const std::vector<Display>& displays, const multi_monitor::MonitorIslandPlan* plan,
                const std::wstring& primaryScreenId, const Frame& mainFrame, const Renderer& mainRenderer,
                bool suspended) {
        if (suspended || !plan || plan->mode != multi_monitor::MultiMonitorMode::IndependentPerMonitor ||
            !mainFrame.activity || displays.size() <= 1) {
            if (!slots.empty()) clear();
            return;
        }
        const auto& card = *mainFrame.activity;
        std::vector<std::string> activeIds;
        for (const auto& inst : plan->instances) {
            if (!inst.visible || inst.hiddenByFullscreen) continue;
            const std::wstring wideId(inst.monitorId.begin(), inst.monitorId.end());
            if (!primaryScreenId.empty() && wideId == primaryScreenId) continue;
            const Display* disp = resolveDisplay(displays, wideId);
            if (!disp || disp->id == primaryScreenId) continue;
            activeIds.push_back(inst.monitorId);

            Slot* slot = nullptr;
            for (auto& existing : slots) {
                if (existing && existing->monitorId == inst.monitorId) {
                    slot = existing.get();
                    break;
                }
            }
            if (!slot) {
                auto created = std::make_unique<Slot>();
                created->monitorId = inst.monitorId;
                slot = created.get();
                slots.push_back(std::move(created));
            }

            const UINT targetDpi = disp->dpi ? disp->dpi : 96u;
            double effCenter = 0.5;
            if (inst.anchor == multi_monitor::IslandAnchor::TopLeft)
                effCenter = 0.18;
            else if (inst.anchor == multi_monitor::IslandAnchor::TopRight)
                effCenter = 0.82;

            auto bounds = placement(disp->area, targetDpi, false, effCenter, 0., card.gap);
            if (inst.anchor != multi_monitor::IslandAnchor::TopCenter) {
                const int winW = bounds.right - bounds.left;
                const int workW = disp->area.right - disp->area.left;
                int targetLeft = static_cast<int>(
                    std::llround(disp->area.left + workW * clampBound(effCenter, 0.05, 0.95) - winW * 0.5));
                targetLeft = clampBound<int>(targetLeft, disp->area.left - winW / 3, disp->area.right - winW * 2 / 3);
                bounds.left = targetLeft;
                bounds.right = targetLeft + winW;
            }
            if (inst.offsetX != 0 || inst.offsetY != 0) {
                const double scale = targetDpi / 96.0;
                OffsetRect(&bounds, static_cast<int>(std::lround(inst.offsetX * scale)),
                           static_cast<int>(std::lround(inst.offsetY * scale)));
            }

            if (slot->window && slot->dpi != targetDpi) slot->close();
            if (!slot->window) {
                WNDCLASSW wc{};
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.lpfnWndProc = DefWindowProcW;
                wc.lpszClassName = L"DotIsle.Core.SecondaryIsland";
                RegisterClassW(&wc);
                const auto secTitle = i18n::tr("island.a11y.secondaryRoot", L"点屿 · 副屏灵动岛");
                slot->window = CreateWindowExW(
                    WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                    wc.lpszClassName, secTitle.c_str(), WS_POPUP, bounds.left, bounds.top, bounds.right - bounds.left,
                    bounds.bottom - bounds.top, nullptr, nullptr, wc.hInstance, nullptr);
                if (!slot->window) continue;
                slot->dpi = targetDpi;
                slot->renderer.ResumeRenderer(slot->window, targetDpi, &mainRenderer);
            }

            const float compactW = std::clamp(mainFrame.width, 220.f, 360.f);
            const bool boundsChanged = !slot->visible || slot->lastBounds.left != bounds.left ||
                                       slot->lastBounds.top != bounds.top || slot->lastBounds.right != bounds.right ||
                                       slot->lastBounds.bottom != bounds.bottom;
            const bool contentChanged = !slot->visible || slot->lastActivity != mainFrame.activity ||
                                        std::abs(slot->lastWidth - compactW) > 1.f || mainFrame.playing;
            if (contentChanged) {
                Frame secFrame;
                secFrame.activity = mainFrame.activity;
                secFrame.live = mainFrame.live;
                secFrame.playing = mainFrame.playing;
                secFrame.age = mainFrame.age;
                secFrame.rippleAge = a11y::kCrystalStaticRippleAge;
                secFrame.width = compactW;
                secFrame.height = 42.f;
                secFrame.radius = 21.f;
                secFrame.posY = top;
                secFrame.highContrast = mainFrame.highContrast;
                secFrame.highContrastEpoch = mainFrame.highContrastEpoch;
                secFrame.textScale = mainFrame.textScale;
                if (!slot->renderer.draw(secFrame)) continue;
                slot->lastActivity = mainFrame.activity;
                slot->lastWidth = compactW;
            }
            if (boundsChanged) {
                SetWindowPos(slot->window, card.topmost ? HWND_TOPMOST : HWND_NOTOPMOST, bounds.left, bounds.top,
                             bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                slot->lastBounds = bounds;
                slot->visible = true;
            }
        }

        std::erase_if(slots, [&](const std::unique_ptr<Slot>& s) {
            if (!s) return true;
            if (std::find(activeIds.begin(), activeIds.end(), s->monitorId) == activeIds.end()) {
                s->close();
                return true;
            }
            return false;
        });
    }
};

struct Host;

struct TaskbarHost : TaskbarHoverState {
    HWND window{};
    Renderer renderer;
    UINT dpi = 96;
    UINT regionDpi = 0;
    bool hovered = false;
    bool expanded = false;
    bool topDocked = false;
    bool lastTopDock = false;
    bool regionExpanded = false;
    bool hasCursor = false;
    float cursorX = 0.f, cursorY = 0.f;
    WindowRegionKey regionCache{};
    WindowPlacementCache placementCache{};
    Box lastCapsule{};
    Box lastCapsuleHit{};
    TaskbarGeometry geom{};
    std::optional<TaskbarProbe> probe;
    Control hover = Control::none;
    Control pressed = Control::none;
    std::wstring pressedPluginAction;
    a11y::SurfaceUiaHost uia;
    bool keyboardFocused = false;
    uint64_t lastA11yHash = 0;
    RenderCircuitBreaker renderBreaker;
    Clock::time_point renderRetry{};
    bool dpiRebuildPending = false;
    Host* owner{};

    void clear(bool destroy = false) {
        uia.disconnect();
        keyboardFocused = false;
        lastA11yHash = 0;
        if (window) {
            if (IsWindowVisible(window)) {
                if (GetCapture() == window) ReleaseCapture();
                ShowWindow(window, SW_HIDE);
            }
            if (destroy) {
                renderer.ResetRenderer();
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                DestroyWindow(window);
                window = nullptr;
            } else
                renderer.PauseRenderer();
        }
        TaskbarHoverState::reset();
        hovered = expanded = topDocked = lastTopDock = regionExpanded = hasCursor = false;
        regionDpi = 0;
        regionCache = {};
        placementCache.reset();
        hover = pressed = Control::none;
        probe.reset();
        lastCapsule = {};
        lastCapsuleHit = {};
    }

    ~TaskbarHost() { clear(true); }

    void updateInputRegion(bool isExpanded) {
        if (!window) return;
        const WindowRegionKey key = buildTaskbarInputRegionKey(geom, dpi, isExpanded);
        applyWindowRegion(window, key, regionCache);
        regionExpanded = isExpanded;
        regionDpi = dpi;
        lastCapsule = geom.capsule;
        lastCapsuleHit = geom.capsuleHit;
        lastTopDock = geom.topDock;
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp);

    bool syncPlacement(const Display& screen, const Activity& card, const std::optional<TaskbarProbe>& probed) {
        probe = probed;
        UINT targetDpi = screen.dpi ? screen.dpi : 96;
        double scale = targetDpi / 96.0;
        MONITORINFO info{sizeof(info)};
        RECT monitorRect = screen.area;
        RECT workRect = screen.area;
        if (GetMonitorInfoW(screen.handle, &info)) {
            monitorRect = info.rcMonitor;
            workRect = info.rcWork;
        }

        DockPlacement dock{};
        bool isTop = false;
        int winX = 0, winY = 0;
        int winW = static_cast<int>(std::ceil(taskbarCanvasWidth * scale));
        int winH = static_cast<int>(std::ceil(taskbarCanvasHeight * scale));

        const bool verticalTb = probe && isVerticalTaskbar(probe->taskbar, monitorRect);
        if (probe && !verticalTb) {
            dock = computeDockPlacement(*probe, card.taskbar.align, card.taskbar.position, taskbarCanvasWidth,
                                        card.taskbar.width, 404.0, scale, card.taskbar.autoAvoidIcons);
            if (card.taskbar.autoAvoidIcons && dock.spaceTier == TaskbarSpaceTier::Hidden) {
                clear();
                return false;
            }
            isTop = topDock(probe->taskbar, monitorRect);
            geom = computeTaskbarGeometry(dock, isTop, card.taskbar.width);
            winX = dock.winX;
            if (isTop) {
                winY = probe->taskbar.top;
            } else {
                winY = dock.winBottom - winH;
            }
        } else {
            // 无水平任务栏或竖向任务栏（ABE_LEFT / ABE_RIGHT）：锚定在该显示器工作区底边（支持 x < 0 负坐标副屏）
            const RECT& anchorRect = verticalTb ? workRect : monitorRect;
            dock.winBottom = anchorRect.bottom;
            dock.taskbarHeightDp = 48.0;
            dock.capsuleCenterDp = taskbarCanvasWidth * 0.5;
            dock.cardCenterDp = taskbarCanvasWidth * 0.5;
            dock.effectiveCapsuleWidthDp = card.taskbar.width;
            geom = computeTaskbarGeometry(dock, false, card.taskbar.width);
            winX = clampBound<int>(anchorRect.left + (anchorRect.right - anchorRect.left - winW) / 2, anchorRect.left,
                                   anchorRect.right - winW);
            winY = anchorRect.bottom - winH;
        }
        topDocked = isTop;

        if (!window) {
            WNDCLASSW wc{};
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpfnWndProc = procedure;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"DotIsle.Core.Taskbar";
            RegisterClassW(&wc);
            const auto tbTitle = i18n::tr("island.a11y.taskbarRoot", L"点屿 · 任务栏");
            window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                     wc.lpszClassName, tbTitle.c_str(), WS_POPUP, winX, winY, winW, winH, nullptr,
                                     nullptr, wc.hInstance, nullptr);
            if (!window) return false;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            dpi = targetDpi;
            renderer.ResumeRenderer(window, dpi, nullptr, taskbarCanvasWidth, taskbarCanvasHeight);
            dpiRebuildPending = false;
            updateInputRegion(expanded);
            ShowWindow(window, SW_SHOWNOACTIVATE);
            placementCache.record(winX, winY, winW, winH, dpi, true);
            return true;
        }
        const bool needRebuild = needsDockedSwapchainRebuild(dpi, targetDpi, dpiRebuildPending, renderer.active());
        if (needRebuild) {
            dpi = targetDpi;
            renderer.SuspendRenderer();
            renderer.ResumeRenderer(window, dpi, nullptr, taskbarCanvasWidth, taskbarCanvasHeight);
            dpiRebuildPending = false;
        }
        const bool currentlyVisible = IsWindowVisible(window) != FALSE;
        if (placementCache.needsUpdate(winX, winY, winW, winH, dpi, currentlyVisible)) {
            SetWindowPos(window, HWND_TOPMOST, winX, winY, winW, winH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            placementCache.record(winX, winY, winW, winH, dpi, true);
        }
        if (needRebuild || regionDpi != dpi || lastCapsule != geom.capsule || lastCapsuleHit != geom.capsuleHit ||
            lastTopDock != geom.topDock || regionExpanded != expanded) {
            updateInputRegion(expanded);
        }
        return true;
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
    WindowPlacementCache placementCache{};
    SideDockSpringGate springGate{};
    sidedock::Placement place{};
    std::vector<persistent::StripTile> idleTiles;
    bool idleTilesCacheValid = false;
    bool idleTilesCachedIsIdle = false;
    uint64_t idleTilesActivityGen = 0;
    uint64_t idleTilesDisplayGen = 0;
    int cachedIdleOverflow = 0;
    float cachedIdleCapH = sidedock::kCapsuleHeightIdle;
    Control hover = Control::none;
    Control pressed = Control::none;
    bool pressedActionMenu = false;
    std::wstring pressedPluginAction;
    a11y::SurfaceUiaHost uia;
    bool keyboardFocused = false;
    uint64_t lastA11yHash = 0;
    RenderCircuitBreaker renderBreaker;
    Clock::time_point renderRetry{};
    bool dpiRebuildPending = false;
    Host* owner{};

    void clear(bool destroy = false) {
        uia.disconnect();
        keyboardFocused = false;
        lastA11yHash = 0;
        if (window) {
            if (IsWindowVisible(window)) {
                if (GetCapture() == window) ReleaseCapture();
                ShowWindow(window, SW_HIDE);
            }
            if (destroy) {
                renderer.ResetRenderer();
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                DestroyWindow(window);
                window = nullptr;
            } else
                renderer.PauseRenderer();
        }
        hovered = hoverEntering = hoverLeaving = expanded = regionExpanded = dragging = hasCursor = springsSeeded =
            false;
        idleTiles.clear();
        idleTiles.shrink_to_fit();
        idleTilesCacheValid = false;
        idleTilesCachedIsIdle = false;
        cachedIdleOverflow = 0;
        cachedIdleCapH = sidedock::kCapsuleHeightIdle;
        expandSpring = Spring{0.0};
        hideSpring = Spring{0.0};
        regionCache = {};
        placementCache.reset();
        springGate.reset();
        hover = pressed = Control::none;
        pressedActionMenu = false;
    }

    ~SideDockHost() { clear(true); }

    void updateInputRegion(const Box& activeBox, bool previewOnly) {
        if (!window) return;
        // DirectComposition 背景透明，HRGN 仅负责鼠标命中边界；留足 14 DIP 外扩并用矩形 HRGN，
        // 严禁 1-bit GDI CreateRoundRectRgn 切到 D2D 抗锯齿圆弧导致阶梯锯齿！
        const int guard = static_cast<int>(std::ceil(14.f * dpi / 96.f));
        const float scale = dpi / 96.f;
        const Box visual = previewOnly ? place.capsule : activeBox;
        const Box b = inflateEdgeHitBox(visual, sidedock::kCanvasWidth, sidedock::kCanvasHeight);
        WindowRegionKey key{};
        key.valid = true;
        key.l1 = std::max(0, static_cast<int>(std::floor(b.left * scale)) - guard);
        key.t1 = std::max(0, static_cast<int>(std::floor(b.top * scale)) - guard);
        key.r1 = static_cast<int>(std::ceil((b.left + b.width) * scale)) + guard;
        key.b1 = static_cast<int>(std::ceil((b.top + b.height) * scale)) + guard;
        key.d1 = 0; // 零 GDI 硬圆角裁切，100% 交给 Direct2D Per-Primitive 抗锯齿
        applyWindowRegion(window, key, regionCache);
        regionExpanded = (b.width > 120.f);
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp);

    bool syncPlacement(const Display& screen, const Activity& card, bool previewOnly, bool previewRight,
                       double previewYRatio, float capsuleH, float capsuleW = sidedock::kCapsuleWidth) {
        // 拖动全程由 WM_MOUSEMOVE 直接 1:1 移动窗口，绝不在这里重算 winY 或 capsule.top，彻底消灭抽帧乱跑！
        if (dragging && !previewOnly && window) return true;
        UINT targetDpi = screen.dpi ? screen.dpi : 96;
        double scale = targetDpi / 96.0;
        MONITORINFO info{sizeof(info)};
        RECT work = screen.area;
        if (GetMonitorInfoW(screen.handle, &info)) work = info.rcWork;
        lastWorkArea = work;

        bool rightEdge = previewOnly ? previewRight : (card.sideDock.edge == L"Right");
        double yRatio = previewOnly ? previewYRatio : card.sideDock.yRatio;
        float cardW = 404.f;
        // 音乐 / 番茄钟 / 待办 / AI配额 / 常驻展开卡片统一 168dp，与顶部灵动岛 100% 一致，杜绝截断！
        float cardH = (card.card == Card::notice) ? 92.f : 168.f;
        place = sidedock::computePlacement(work, rightEdge, yRatio, capsuleH, cardW, cardH, scale, capsuleW);
        if (!previewOnly) liveYRatio = place.clampedYRatio;

        if (!window) {
            WNDCLASSW wc{};
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpfnWndProc = procedure;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"DotIsle.Core.SideDock";
            RegisterClassW(&wc);
            const auto sdTitle = i18n::tr("island.a11y.sideDockRoot", L"点屿 · 侧边吸附");
            window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                     wc.lpszClassName, sdTitle.c_str(), WS_POPUP, place.winX, place.winY, place.winW,
                                     place.winH, nullptr, nullptr, wc.hInstance, nullptr);
            if (!window) return false;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            dpi = targetDpi;
            renderer.ResumeRenderer(window, dpi, nullptr, sidedock::kCanvasWidth, sidedock::kCanvasHeight);
            dpiRebuildPending = false;
            updateInputRegion(place.capsule, previewOnly);
            ShowWindow(window, SW_SHOWNOACTIVATE);
            placementCache.record(place.winX, place.winY, place.winW, place.winH, dpi, true);
            return true;
        }
        if (needsDockedSwapchainRebuild(dpi, targetDpi, dpiRebuildPending, renderer.active())) {
            dpi = targetDpi;
            renderer.SuspendRenderer();
            renderer.ResumeRenderer(window, dpi, nullptr, sidedock::kCanvasWidth, sidedock::kCanvasHeight);
            dpiRebuildPending = false;
            updateInputRegion(place.capsule, previewOnly);
        }
        const bool currentlyVisible = IsWindowVisible(window) != FALSE;
        if (placementCache.needsUpdate(place.winX, place.winY, place.winW, place.winH, dpi, currentlyVisible)) {
            SetWindowPos(window, HWND_TOPMOST, place.winX, place.winY, place.winW, place.winH,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOREDRAW);
            placementCache.record(place.winX, place.winY, place.winW, place.winH, dpi, true);
        }
        return true;
    }
};

struct Host {
    static constexpr UINT trayMessage = WM_APP + 50;
    static constexpr UINT textScaleChanged = WM_APP + 60;
    NOTIFYICONDATAW icon{};
    uint64_t lastTrayLocaleGen = 0;
    UINT trayCreated = RegisterWindowMessageW(L"TaskbarCreated");
    bool demoDual = false, hovering = false;
    Clock::time_point hoverLeaveAt{}, edgeEnterAt{}, edgeLeaveAt{}, pagerScrolledAt{}, hoverEnterAt{};
    bool hoverLeaving = false, hoverEntering = false, edgeEntering = false, edgeLeaving = false, edgeRevealed = false,
         regionStrip = false;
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
    SecondaryMonitorIslands secondaryIslands;
    std::wstring primaryDisplayId;
    TaskbarHost taskbar;
    SideDockHost sideDock;
    startup::StartupSignatureOverlay startupSignature;
    int snapPreviewEdge = 0; // -1 左边缘预览, +1 右边缘预览, 0 无
    double snapPreviewYRatio = 0.45;
    bool snapPreviewTop = false; // 从侧边拖回屏幕顶部时显示蓝色预定位轮廓框
    double snapPreviewTopX = 0.5;
    Settings settings;
    QuickDialog quick{settings};
    std::shared_ptr<Media>& media = settings.media;
    Frame frame;
    Spring width{250}, height{42}, radius{21}, posY{top};
    IslandMorph morph;
    MorphMode lastMorphMode = MorphMode::Normal;
    Clock::time_point morphOrigin = Clock::now();
    float candidate = 250, lastCompactCfg = 260, lastMaxCompactCfg = 420, lastFontCfg = 14;
    Clock::time_point candidateSince{};
    bool manual = false, dirty = true, reset = false, closing = false, opening = true, alertFocused = false;
    bool morphing = false, regionDual = false, hiddenMini = false, regionGlow = false, swiping = false;
    bool dropRegistered = false;
    unsigned shelfPreDragTier = 0;
    bool shelfDragOutPending = false;
    int pressedShelfChip = -1;
    bool pressedShelfRemove = false;
    int pressedInboxRow = -1;
    bool pressedInboxDismiss = false;
    int pressedAiSessionRow = -1;
    ActivityLayout::AiSessionRowAction pressedAiSessionAction = ActivityLayout::AiSessionRowAction::none;
    int pressedImRow = -1;
    ActivityLayout::ImRowAction pressedImAction = ActivityLayout::ImRowAction::none;
    int pressedClipRow = -1;
    Control pressedClipAction = Control::none;

    static Control aiSessionActionControl(ActivityLayout::AiSessionRowAction act) noexcept {
        switch (act) {
        case ActivityLayout::AiSessionRowAction::approve:
            return Control::aiSessionRowApprove;
        case ActivityLayout::AiSessionRowAction::reject:
            return Control::aiSessionRowReject;
        case ActivityLayout::AiSessionRowAction::focus:
            return Control::aiSessionRowFocus;
        case ActivityLayout::AiSessionRowAction::dismiss:
            return Control::aiSessionRowDismiss;
        default:
            return Control::none;
        }
    }
    float regionW = 0.f, regionH = 0.f, regionY = -1.f;
    UINT dpi = 96;
    float textScale = 1.f;
    TextScaleSubscription textScaleSub;
    Clock::time_point clockTick{};
    Clock::time_point activity = Clock::now(), track = activity - std::chrono::seconds(2);
    Clock::time_point sampled = activity;
    Clock::time_point missing = activity;
    static constexpr UINT_PTR kClipboardRetryTimerId = 4101;
    bool clipboardListenerActive = false;
    int clipboardRetryAttempt = 0;
    HWND clipboardPrevForeground = nullptr;
    SingleLineInputState clipboardInput{{}, {}, 0, false, 96u};
    bool clipboardImeComposing = false;
    HWINEVENTHOOK foregroundHook = nullptr;
    HWINEVENTHOOK moveSizeHook = nullptr;
    HWINEVENTHOOK locationHook = nullptr;
    DWORD locationHookPid = 0;
    DWORD locationHookTid = 0;
    bool rawKeyboardRegistered = false;
    bool shellProbeRequested = true;
    bool dwmIntervalValid = false;
    std::chrono::nanoseconds cachedActiveFrameInterval{island_interaction::kMaxFrameIntervalNs};
    static inline Host* eventHookHost = nullptr;

    std::chrono::nanoseconds activeFrameInterval() noexcept {
        if (!dwmIntervalValid) {
            cachedActiveFrameInterval = queryDwmActiveFrameInterval(window);
            dwmIntervalValid = true;
        }
        return cachedActiveFrameInterval;
    }

    void invalidateDwmFrameInterval() noexcept { dwmIntervalValid = false; }

    void syncLockKeyState() {
        if (!frame.activity) return;
        const bool monitor = media && !settings.name.starts_with(L"LyricIsland.Settings.test.") &&
                             frame.activity->enabled && settings.osdEnabled && !manual && !settings.locked &&
                             !settings.fullscreen;
        if (monitor) {
            const int bits = (GetKeyState(VK_CAPITAL) & 1) | ((GetKeyState(VK_NUMLOCK) & 1) << 1);
            const int previous = settings.locks.exchange(bits);
            if (previous >= 0) {
                if ((previous ^ bits) & 1) settings.send(L"caps", bits & 1 ? L"on" : L"off");
                if ((previous ^ bits) & 2) settings.send(L"num", bits & 2 ? L"on" : L"off");
            }
        } else {
            settings.locks = -1;
        }
    }

    void unhookLocationHook() noexcept {
        if (locationHook) {
            UnhookWinEvent(locationHook);
            locationHook = nullptr;
        }
        locationHookPid = 0;
        locationHookTid = 0;
    }

    void syncLocationHook() {
        LocationHookInputs in{};
        if (frame.activity) {
            in.hideFullscreen = frame.activity->hideFullscreen;
            in.avoidMaximized = frame.activity->persistent.avoidMaximized;
        }
        in.sessionLocked = settings.locked.load();
        in.selfPid = GetCurrentProcessId();
        wchar_t fgCls[64]{};
        if (HWND fg = GetForegroundWindow()) {
            DWORD fgPid = 0;
            const DWORD fgTid = GetWindowThreadProcessId(fg, &fgPid);
            in.foregroundPid = fgPid;
            in.foregroundTid = fgTid;
            const int n = GetClassNameW(fg, fgCls, ARRAYSIZE(fgCls));
            if (n > 0) in.foregroundClassName = std::wstring_view(fgCls, static_cast<size_t>(n));
        }
        const LocationHookTarget target = computeLocationHookTarget(in);
        if (!target.shouldHook) {
            unhookLocationHook();
            return;
        }
        if (locationHook && locationHookPid == target.pid && locationHookTid == target.tid) {
            return;
        }
        unhookLocationHook();
        constexpr DWORD hookFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
        locationHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, winEventProc,
                                       target.pid, target.tid, hookFlags);
        if (locationHook) {
            locationHookPid = target.pid;
            locationHookTid = target.tid;
            shellProbeRequested = true;
        }
    }

    void syncRawKeyboardSubscription() {
        if (!window) return;
        RawKeyboardPolicyInputs in{};
        in.isTestPipe = settings.name.starts_with(L"LyricIsland.Settings.test.");
        in.activityEnabled = frame.activity && frame.activity->enabled;
        in.osdEnabled = settings.osdEnabled.load();
        in.manualHidden = manual;
        in.sessionLocked = settings.locked.load();
        in.fullscreen = settings.fullscreen.load();
        const bool want = shouldSubscribeRawKeyboard(in);
        if (want == rawKeyboardRegistered) return;
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
        rid.usUsage = 0x06;     // HID_USAGE_GENERIC_KEYBOARD
        if (want) {
            rid.dwFlags = RIDEV_INPUTSINK;
            rid.hwndTarget = window;
            rawKeyboardRegistered = (RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE);
        } else {
            rid.dwFlags = RIDEV_REMOVE;
            rid.hwndTarget = nullptr;
            RegisterRawInputDevices(&rid, 1, sizeof(rid));
            rawKeyboardRegistered = false;
        }
    }

    static void CALLBACK winEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD,
                                      DWORD) {
        Host* host = eventHookHost;
        if (!host || !host->window || host->closing) return;
        if (event == EVENT_SYSTEM_FOREGROUND) {
            host->syncLocationHook();
        } else if (event == EVENT_OBJECT_LOCATIONCHANGE) {
            if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd || hwnd == host->window) return;
            if (hwnd != GetForegroundWindow()) return;
        }
        host->shellProbeRequested = true;
        if (host->frame.activity && host->frame.activity->persistent.avoidMaximized &&
            host->frame.persistentShape == persistent::Shape::TierS_Strip) {
            host->dirty = true;
        }
    }

    bool isInteractiveCursorPoint(HWND hwnd) const {
        if (!frame.activity) return false;
        POINT pt{};
        if (!GetCursorPos(&pt) || !ScreenToClient(hwnd, &pt)) return false;
        const float scale = dpi / 96.f;
        const float rawX = pt.x / scale;
        const float rawY = pt.y / scale;
        const float xpos = rawX - (canvasWidth - frame.width) * 0.5f;
        const float ypos = rawY - top;
        const auto& card = *frame.activity;
        const bool music = card.card == Card::music;
        const Box mainHit = inflateEdgeHitBox(
            Box{(canvasWidth - frame.width) * 0.5f, frame.posY, frame.width, frame.height}, canvasWidth, canvasHeight);
        const bool inMain = rawX >= mainHit.left - 2.f && rawX <= mainHit.left + mainHit.width + 2.f &&
                            rawY >= mainHit.top - 2.f && rawY <= mainHit.top + mainHit.height + 2.f;
        const bool inSat = settings.tier == 0 && frame.dual && frame.height >= 33.f && frame.height <= 44.f &&
                           Satellite::contains(frame.width, xpos, ypos);
        if (frame.hiddenStrip || hiddenMini) return inMain;
        if (!inMain && !inSat) return false;
        if (inSat) return true;

        const float cardH = ActivityLayout::expandedHeight(card);
        const float fit = ActivityLayout::fitScale(frame.width, frame.height, cardH);
        const float cardX = (xpos - frame.switchOffset - frame.width * 0.5f) / fit + ActivityLayout::width * 0.5f;
        const float cardY = (ypos + top - frame.posY - frame.height * 0.5f) / fit + cardH * 0.5f;
        const bool expandedReady = settings.tier == 2 && frame.height > cardH - 14.f;
        if (expandedReady) {
            const auto pills = currentActivityPillMetrics(card.clipboardPaused);
            MusicLayout layout(frame.width, scale);
            Control hit = Control::surface;
            if (!music)
                hit = ActivityLayout::hit(card, ActivityLayout::width, cardH, cardX, cardY, pills);
            else
                hit = card.panel ? panelHit(*card.panel, xpos, ypos) : layout.hit(xpos, ypos);
            if (hit == Control::translation && !card.translationButton) hit = Control::none;
            auto isNeteaseSource = [](std::wstring_view src) {
                std::wstring s(src);
                std::ranges::transform(s, s.begin(), towlower);
                return s.contains(L"netease") || s.contains(L"cloudmusic");
            };
            const bool likeAllowed = !media || (frame.live && isNeteaseSource(frame.live->source));
            const bool seekAllowed = !media || (frame.live && (frame.live->canSeek || frame.duration > 0.f));
            if (music && media && hit != Control::cycle && hit != Control::settings && hit != Control::translation &&
                ((hit == Control::like && !likeAllowed) || (hit == Control::seek && !seekAllowed) ||
                 (hit != Control::surface && frame.live && frame.live->key.empty()))) {
                hit = Control::none;
            }
            if (hit != Control::none && hit != Control::surface) return true;
            if (card.card == Card::notice) return true;
            if (single_pointer::hitExpandedIslandActionMenu(frame.width, music, xpos, ypos)) return true;
            if (card.card == Card::todo && !card.todoRows.empty() && cardX >= 18.f &&
                cardX <= ActivityLayout::width - 18.f && cardY >= 40.f && cardY < cardH - 32.f) {
                const int row = static_cast<int>((cardY - 40.f) / 32.f);
                const int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
                const int start = std::clamp(frame.todoScroll, 0, maxScroll);
                if (row >= 0 && row < 3 && start + row < static_cast<int>(card.todoRows.size())) return true;
            }
            if (card.card == Card::shelf && hitShelfChip(card, xpos, ypos) >= 0) return true;
            if (card.card == Card::inbox && !card.inboxRows.empty() && xpos >= 18.f && xpos <= frame.width - 18.f &&
                ypos >= 40.f && ypos < cardH - 32.f) {
                const int row = static_cast<int>((ypos - 40.f) / 32.f);
                const int maxScroll = std::max(0, static_cast<int>(card.inboxRows.size()) - 3);
                const int start = std::clamp(frame.inboxScroll, 0, maxScroll);
                if (row >= 0 && row < 3 && start + row < static_cast<int>(card.inboxRows.size())) return true;
            }
            if (card.card == Card::aiSession && !card.aiSessionRows.empty()) {
                const int maxScroll = std::max(0, static_cast<int>(card.aiSessionRows.size()) - 3);
                const int start = std::clamp(frame.aiSessionScroll, 0, maxScroll);
                const int visible = std::min(3, static_cast<int>(card.aiSessionRows.size()) - start);
                for (int row = 0; row < visible; ++row) {
                    const auto& item = card.aiSessionRows[static_cast<size_t>(start + row)];
                    const auto geom = ActivityLayout::aiSessionRowGeometry(frame.width, row, item.awaitingApproval,
                                                                           item.canFocus, pills);
                    if (geom.hitTest(xpos, ypos) != ActivityLayout::AiSessionRowAction::none) return true;
                }
            }
            if (card.card == Card::im && !card.imRows.empty()) {
                const int maxScroll = std::max(0, static_cast<int>(card.imRows.size()) - 3);
                const int start = std::clamp(frame.imScroll, 0, maxScroll);
                const int visible = std::min(3, static_cast<int>(card.imRows.size()) - start);
                for (int row = 0; row < visible; ++row) {
                    const auto& item = card.imRows[static_cast<size_t>(start + row)];
                    const auto geom = ActivityLayout::imRowGeometry(frame.width, row, item.unreadCount > 0, pills);
                    if (geom.hitTest(xpos, ypos) != ActivityLayout::ImRowAction::none) return true;
                }
            }
            if (card.card == Card::clipboard && xpos >= 18.f && xpos <= frame.width - 16.f &&
                ypos >= ActivityLayout::clipboardListTop &&
                ypos < ActivityLayout::clipboardListTop +
                           ActivityLayout::clipboardVisibleRows * ActivityLayout::clipboardRowHeight) {
                const auto filtered = filteredClipboardIndices();
                const int total = static_cast<int>(filtered.size());
                const int maxScroll = std::max(0, total - ActivityLayout::clipboardVisibleRows);
                const int start = std::clamp(frame.clipboardScroll, 0, maxScroll);
                const int row =
                    static_cast<int>((ypos - ActivityLayout::clipboardListTop) / ActivityLayout::clipboardRowHeight);
                if (row >= 0 && row < ActivityLayout::clipboardVisibleRows && start + row < total) return true;
            }
            return false;
        }

        if (frame.persistentShape == persistent::Shape::TierS_Strip) {
            if (card.persistent.globalClickThrough) return false;
            if (!frame.pillBarLayout.groups.empty()) {
                const auto hitPill = persistent::hitTestPillBar(frame.pillBarLayout, xpos, ypos);
                return hitPill.zoneIndex >= 0 && hitPill.action != persistent::PillActionKind::None;
            }
            if (!frame.stripTiles.empty()) {
                for (const auto& t : frame.stripTiles) {
                    if (xpos >= t.x - 4.f && xpos <= t.x + t.width + 4.f && ypos >= 0.f && ypos <= frame.height) {
                        return t.isOverflow || t.interactMode == persistent::InteractMode::Expandable;
                    }
                }
                return false;
            }
        }
        return true;
    }

    std::vector<size_t> filteredClipboardIndices() const {
        std::vector<size_t> indices;
        if (!frame.activity) return indices;
        const auto& rows = frame.activity->clipboardRows;
        indices.reserve(rows.size());
        std::wstring_view q = frame.clipboardQuery;
        while (!q.empty() && (q.front() == L' ' || q.front() == L'\t'))
            q.remove_prefix(1);
        while (!q.empty() && (q.back() == L' ' || q.back() == L'\t'))
            q.remove_suffix(1);
        for (size_t i = 0; i < rows.size(); ++i) {
            if (q.empty() || clipboardContainsInsensitive(rows[i].preview, q) ||
                clipboardContainsInsensitive(rows[i].searchText, q) ||
                clipboardContainsInsensitive(rows[i].sourceApp, q) || clipboardContainsInsensitive(rows[i].badge, q)) {
                indices.push_back(i);
            }
        }
        return indices;
    }

    void syncClipboardInputToFrame(bool resetSelection) {
        frame.clipboardQuery = clipboardInput.inputText;
        frame.clipboardComposition = clipboardInput.compositionText;
        frame.clipboardCaret = clipboardInput.caret;
        frame.clipboardSelectAll = clipboardInput.selectAll;
        if (resetSelection) {
            frame.clipboardScroll = 0;
            auto filtered = filteredClipboardIndices();
            frame.clipboardSelectedRow = filtered.empty() ? -1 : 0;
        }
        dirty = true;
    }

    void updateClipboardImePosition() {
        if (!window || !frame.clipboardSearchActive) return;
        HIMC imc = ImmGetContext(window);
        if (!imc) return;
        const float scale = static_cast<float>(dpi) / 96.f;
        const float originX = (canvasWidth - frame.width) * 0.5f;
        const float originY = frame.posY;
        const auto sb = ActivityLayout::clipboardSearchBox(frame.width);
        const size_t caretPos = std::min(clipboardInput.caret, clipboardInput.inputText.size());
        const float prefixW =
            renderer.measureTextWidthDip(std::wstring_view(clipboardInput.inputText).substr(0, caretPos), 11.5f);
        const float compW = renderer.measureTextWidthDip(clipboardInput.compositionText, 11.5f);
        const float caretDipX = std::clamp(originX + sb.left + 25.f + prefixW + compW, originX + sb.left + 25.f,
                                           originX + sb.left + sb.width - 9.f);
        COMPOSITIONFORM cf{};
        cf.dwStyle = CFS_POINT;
        cf.ptCurrentPos.x = static_cast<LONG>(std::lround(caretDipX * scale));
        cf.ptCurrentPos.y = static_cast<LONG>(std::lround((originY + sb.top + sb.height + 2.f) * scale));
        ImmSetCompositionWindow(imc, &cf);
        ImmReleaseContext(window, imc);
    }

    void cancelClipboardImeComposition() {
        clipboardImeComposing = false;
        clipboardInput.clearComposition();
        if (window) {
            if (HIMC imc = ImmGetContext(window)) {
                ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
                ImmReleaseContext(window, imc);
            }
        }
    }

    void enterClipboardSearch(bool saveForeground) {
        if (!window) return;
        if (saveForeground || !clipboardPrevForeground) {
            HWND fg = GetForegroundWindow();
            if (fg && fg != window && IsWindow(fg)) clipboardPrevForeground = fg;
        }
        LONG_PTR ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
        if (ex & WS_EX_NOACTIVATE) {
            SetWindowLongPtrW(window, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
        }
        cancelClipboardImeComposition();
        frame.clipboardSearchActive = true;
        syncClipboardInputToFrame(false);
        auto filtered = filteredClipboardIndices();
        if (!filtered.empty() && frame.clipboardSelectedRow < 0) frame.clipboardSelectedRow = 0;
        SetForegroundWindow(window);
        SetFocus(window);
        updateClipboardImePosition();
        dirty = true;
    }

    void exitClipboardSearch(bool restoreFocus, bool collapse) {
        HWND prev = clipboardPrevForeground;
        if (frame.clipboardSearchActive) {
            cancelClipboardImeComposition();
            clipboardInput.reset();
            frame.clipboardSearchActive = false;
            frame.clipboardQuery.clear();
            frame.clipboardComposition.clear();
            frame.clipboardCaret = 0;
            frame.clipboardSelectAll = false;
            frame.clipboardSelectedRow = -1;
            frame.clipboardScroll = 0;
            if (window) {
                LONG_PTR ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
                if (!(ex & WS_EX_NOACTIVATE)) {
                    SetWindowLongPtrW(window, GWL_EXSTYLE, ex | static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
                }
            }
            dirty = true;
        }
        if (collapse && settings.tier == 2) {
            settings.tier = 0;
            opening = false;
            activity = Clock::now();
            dirty = true;
            if (frame.activity && frame.activity->card == Card::clipboard) settings.send(L"refresh");
        }
        if (restoreFocus) {
            clipboardPrevForeground = nullptr;
            if (prev && prev != window && IsWindow(prev)) {
                SetForegroundWindow(prev);
            }
        }
    }

    void tryCaptureClipboard(int attempt) {
        if (!window || !settings.clipboardCaptureEnabled.load() || settings.clipboardCapturePaused.load()) {
            KillTimer(window, kClipboardRetryTimerId);
            clipboardRetryAttempt = 0;
            return;
        }
        const DWORD seq = GetClipboardSequenceNumber();
        if (seq != 0 && seq == settings.clipboardIgnoreSeq.load()) {
            KillTimer(window, kClipboardRetryTimerId);
            clipboardRetryAttempt = 0;
            return;
        }
        auto captured = captureWin32Clipboard(window, 16384, 64, 4u * 1024u * 1024u);
        if (captured.locked) {
            // Bounded non-blocking retry with exponential backoff on OpenClipboard lock contention.
            static constexpr UINT kBackoffMs[]{25, 50, 100, 200, 300};
            if (attempt < static_cast<int>(std::size(kBackoffMs))) {
                clipboardRetryAttempt = attempt + 1;
                SetTimer(window, kClipboardRetryTimerId, kBackoffMs[attempt], nullptr);
            } else {
                KillTimer(window, kClipboardRetryTimerId);
                clipboardRetryAttempt = 0;
            }
            return;
        }
        KillTimer(window, kClipboardRetryTimerId);
        clipboardRetryAttempt = 0;
        if (!captured.valid) return;
        {
            std::scoped_lock lock(settings.clipboardLock);
            if (settings.clipboardCaptured.size() >= 16) settings.clipboardCaptured.pop_front();
            settings.clipboardCaptured.push_back(std::move(captured));
        }
        settings.send(L"clipboardCaptured");
    }

    void handleClipboardWrite() {
        auto entry = settings.clipboardPendingWrite.exchange(nullptr);
        bool wantAutoPaste = settings.clipboardPendingAutoPaste.exchange(false);
        if (!entry || !window) return;
        DWORD seq = 0;
        if (writeWin32Clipboard(window, *entry, seq)) {
            if (seq != 0) settings.clipboardIgnoreSeq.store(seq);
            if (wantAutoPaste) {
                HWND prev = clipboardPrevForeground;
                exitClipboardSearch(true, true);
                if (prev && prev != window && IsWindow(prev)) {
                    sendClipboardPasteChord();
                }
            }
        } else {
            settings.send(L"clipboardWriteFailed");
        }
    }

    void handleClipboardChar(WPARAM ch) {
        if (!frame.clipboardSearchActive || !frame.activity || frame.activity->card != Card::clipboard) return;
        if (ch < 0x20 || ch == L'\r' || ch == L'\n' || ch == L'\b' || ch == 0x1B) return; // handled in WM_KEYDOWN
        const wchar_t wch = static_cast<wchar_t>(ch);
        if (clipboardInput.insertText(std::wstring_view(&wch, 1))) {
            syncClipboardInputToFrame(true);
            updateClipboardImePosition();
        }
    }

    void handleClipboardKeyDown(WPARAM vk) {
        if (!frame.clipboardSearchActive || !frame.activity || frame.activity->card != Card::clipboard) return;
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool imeActive = clipboardImeComposing || clipboardInput.hasComposition();
        auto filtered = filteredClipboardIndices();
        const auto action = resolveClipboardSearchKeyDown(static_cast<uint32_t>(vk), ctrl, imeActive, filtered.size());

        switch (action) {
        case ClipboardSearchKeyAction::Ignore:
        case ClipboardSearchKeyAction::StayOpen:
            return;
        case ClipboardSearchKeyAction::ExitSearch:
            exitClipboardSearch(true, true);
            return;
        case ClipboardSearchKeyAction::MoveSelectionDown:
            if (!filtered.empty()) {
                int next =
                    std::min<int>(static_cast<int>(filtered.size()) - 1, std::max(0, frame.clipboardSelectedRow + 1));
                frame.clipboardSelectedRow = next;
                if (next >= frame.clipboardScroll + ActivityLayout::clipboardVisibleRows) {
                    frame.clipboardScroll = next - ActivityLayout::clipboardVisibleRows + 1;
                }
                dirty = true;
            }
            return;
        case ClipboardSearchKeyAction::MoveSelectionUp:
            if (!filtered.empty()) {
                int next = std::max(0, frame.clipboardSelectedRow - 1);
                frame.clipboardSelectedRow = next;
                if (next < frame.clipboardScroll) frame.clipboardScroll = next;
                dirty = true;
            }
            return;
        case ClipboardSearchKeyAction::ActivateSelected:
            if (!filtered.empty()) {
                int idx = std::clamp(frame.clipboardSelectedRow < 0 ? 0 : frame.clipboardSelectedRow, 0,
                                     static_cast<int>(filtered.size()) - 1);
                const auto& row = frame.activity->clipboardRows[filtered[static_cast<size_t>(idx)]];
                if (!row.restorable) {
                    settings.send(L"clipboardCopy", row.id);
                } else if (frame.activity->clipboardAutoPaste) {
                    settings.send(L"clipboardCopyPaste", row.id);
                } else {
                    settings.send(L"clipboardCopy", row.id);
                    exitClipboardSearch(true, true);
                }
            }
            return;
        case ClipboardSearchKeyAction::SelectAll:
            if (clipboardInput.selectAllText()) {
                syncClipboardInputToFrame(false);
                updateClipboardImePosition();
            }
            return;
        case ClipboardSearchKeyAction::Copy:
        case ClipboardSearchKeyAction::Cut:
            if (!clipboardInput.inputText.empty() && window && OpenClipboard(window)) {
                EmptyClipboard();
                const size_t bytes = (clipboardInput.inputText.size() + 1) * sizeof(wchar_t);
                if (HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                    if (void* p = GlobalLock(hMem)) {
                        std::memcpy(p, clipboardInput.inputText.c_str(), bytes);
                        GlobalUnlock(hMem);
                        if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
                            GlobalFree(hMem);
                        }
                    } else {
                        GlobalFree(hMem);
                    }
                }
                CloseClipboard();
                const DWORD seq = GetClipboardSequenceNumber();
                if (seq != 0) settings.clipboardIgnoreSeq.store(seq);
                if (action == ClipboardSearchKeyAction::Cut && clipboardInput.setInputText(L"")) {
                    syncClipboardInputToFrame(true);
                    updateClipboardImePosition();
                }
            }
            return;
        case ClipboardSearchKeyAction::Paste:
            if (window && OpenClipboard(window)) {
                if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
                    if (const auto* raw = static_cast<const wchar_t*>(GlobalLock(hData))) {
                        std::wstring pasted(raw);
                        GlobalUnlock(hData);
                        if (clipboardInput.insertText(pasted)) {
                            syncClipboardInputToFrame(true);
                            updateClipboardImePosition();
                        }
                    }
                }
                CloseClipboard();
            }
            return;
        case ClipboardSearchKeyAction::Backspace:
            if (clipboardInput.backspace()) {
                syncClipboardInputToFrame(true);
                updateClipboardImePosition();
            }
            return;
        case ClipboardSearchKeyAction::DeleteWordBackward:
            if (clipboardInput.deleteWordBackward()) {
                syncClipboardInputToFrame(true);
                updateClipboardImePosition();
            }
            return;
        case ClipboardSearchKeyAction::DeleteForward:
            if (clipboardInput.deleteForward()) {
                syncClipboardInputToFrame(true);
                updateClipboardImePosition();
            }
            return;
        case ClipboardSearchKeyAction::MoveCaretLeft:
            if (clipboardInput.moveCaretLeft()) {
                syncClipboardInputToFrame(false);
                updateClipboardImePosition();
            }
            return;
        case ClipboardSearchKeyAction::MoveCaretRight:
            if (clipboardInput.moveCaretRight()) {
                syncClipboardInputToFrame(false);
                updateClipboardImePosition();
            }
            return;
        case ClipboardSearchKeyAction::MoveCaretHome:
            if (clipboardInput.moveCaretHome()) {
                syncClipboardInputToFrame(false);
                updateClipboardImePosition();
            }
            return;
        case ClipboardSearchKeyAction::MoveCaretEnd:
            if (clipboardInput.moveCaretEnd()) {
                syncClipboardInputToFrame(false);
                updateClipboardImePosition();
            }
            return;
        }
    }

    DisplayCache<Display> displayCache;
    TaskbarSystemCache taskbarSystemCache;
    TaskbarProbeThrottle<HMONITOR, TaskbarProbe> taskbarProbeCache;
    bool taskbarSpaceHidden = false;
    uint64_t activityGeneration = 0;
    RenderCircuitBreaker renderBreaker;
    RotatingRenderLog renderLog;
    Clock::time_point renderRetry{};

    void ensureRenderLogPath() {
        if (renderLog.path().empty() && !settings.data.empty()) {
            renderLog.setPath(std::filesystem::path(settings.data) / L"logs" / L"island-render.log");
        }
    }

    void recoverRenderer(const wchar_t* reason, bool forceReset = false) {
        const bool wasTripped = renderBreaker.isTripped();
        const bool hadFault = renderBreaker.reset();
        renderRetry = Clock::time_point{};
        const bool tbHadFault = taskbar.renderBreaker.reset();
        taskbar.renderRetry = Clock::time_point{};
        const bool sdHadFault = sideDock.renderBreaker.reset();
        sideDock.renderRetry = Clock::time_point{};
        if (shouldTriggerForcedRecovery(forceReset, hadFault || tbHadFault || sdHadFault, wasTripped)) {
            ensureRenderLogPath();
            renderLog.append(std::format("render recovery triggered ({}, forceReset={})",
                                         winrt::to_string(reason ? reason : L"unknown"),
                                         forceReset ? "true" : "false"));
            dirty = true;
            reset = true;
            if (wasTripped) {
                settings.send(L"renderRecovered", reason ? std::wstring(reason) : std::wstring{});
            }
        }
    }

    a11y::SurfaceUiaHost uia;
    a11y::FocusHandoffCoordinator focusCoordinator;
    UINT focusWidgetMsg = RegisterWindowMessageW(a11y::kFocusWidgetMessageName);
    bool keyboardFocused = false;
    bool focusHotkeyRegistered = false;
    uint64_t lastMainA11yHash = 0;

    static a11y::DipRect offsetBox(const Box& b, float dx, float dy) noexcept {
        return a11y::DipRect{b.left + dx, b.top + dy, b.width, b.height};
    }

    static std::wstring controlA11yId(Control c) {
        switch (c) {
        case Control::surface:
            return L"surface";
        case Control::like:
            return L"like";
        case Control::previous:
            return L"previous";
        case Control::play:
            return L"play";
        case Control::next:
            return L"next";
        case Control::audio:
            return L"audio";
        case Control::seek:
            return L"seek";
        case Control::primary:
            return L"primary";
        case Control::auxiliary:
            return L"auxiliary";
        case Control::cycle:
            return L"cycle";
        case Control::translation:
            return L"translation";
        case Control::settings:
            return L"settings";
        case Control::sessionSwitch:
            return L"sessionSwitch";
        case Control::close:
            return L"close";
        case Control::todoNew:
            return L"todoNew";
        case Control::todoManage:
            return L"todoManage";
        case Control::residentFocus:
            return L"residentFocus";
        case Control::residentTodo:
            return L"residentTodo";
        case Control::residentCenter:
            return L"residentCenter";
        case Control::extensionFirst:
            return L"extension0";
        case Control::extensionSecond:
            return L"extension1";
        case Control::extensionThird:
            return L"extension2";
        case Control::extensionFourth:
            return L"extension3";
        default:
            return L"surface";
        }
    }

    std::wstring controlA11yName(const Activity& card, Control c) const {
        switch (c) {
        case Control::surface:
            return settings.tier == 0 ? i18n::tr("island.a11y.expandCard", L"展开灵动岛卡片")
                                      : i18n::tr("island.a11y.collapseCard", L"收起灵动岛卡片");
        case Control::like:
            return frame.liked ? i18n::tr("island.a11y.unlike", L"取消收藏")
                               : i18n::tr("island.a11y.like", L"收藏歌曲");
        case Control::previous:
            return i18n::tr("island.a11y.previous", L"上一首");
        case Control::play:
            return frame.playing ? i18n::tr("island.a11y.pause", L"暂停播放")
                                 : i18n::tr("island.a11y.play", L"开始播放");
        case Control::next:
            return i18n::tr("island.a11y.next", L"下一首");
        case Control::audio:
            return frame.muted ? i18n::tr("island.a11y.unmute", L"取消静音")
                               : i18n::tr("island.a11y.audio", L"静音或调节音量");
        case Control::seek:
            return i18n::tr("island.a11y.seek", L"播放进度");
        case Control::primary:
            return card.card == Card::timer ? (card.running ? i18n::tr("island.a11y.pauseTimer", L"暂停计时")
                                                            : i18n::tr("island.a11y.resumeTimer", L"继续计时"))
                                            : i18n::tr("island.a11y.primaryAction", L"主要操作");
        case Control::auxiliary:
            return card.card == Card::timer ? i18n::tr("island.a11y.resetTimer", L"重置计时")
                                            : i18n::tr("island.a11y.secondaryAction", L"次要操作");
        case Control::cycle:
            return i18n::tr("island.a11y.cycleActivity", L"切换活动卡片");
        case Control::translation:
            return card.translation ? i18n::tr("island.a11y.disableTranslation", L"关闭歌词翻译")
                                    : i18n::tr("island.a11y.enableTranslation", L"开启歌词翻译");
        case Control::settings:
            return i18n::tr("island.a11y.openSettings", L"打开设置");
        case Control::sessionSwitch:
            return i18n::tr("island.a11y.sessionSwitch", L"切换音频会话");
        case Control::close:
            return i18n::tr("island.a11y.close", L"关闭");
        case Control::todoNew:
            return i18n::tr("island.a11y.todoNew", L"新建待办");
        case Control::todoManage:
            return i18n::tr("island.a11y.todoManage", L"管理待办");
        case Control::residentFocus:
            return i18n::tr("island.a11y.residentFocus", L"启动番茄钟");
        case Control::residentTodo:
            return i18n::tr("island.a11y.residentTodo", L"快速添加待办");
        case Control::residentCenter:
            return i18n::tr("island.a11y.residentCenter", L"打开控制中心");
        case Control::extensionFirst:
        case Control::extensionSecond:
        case Control::extensionThird:
        case Control::extensionFourth: {
            int idx = extensionButtonIndex(c);
            if (idx >= 0 && static_cast<size_t>(idx) < card.buttons.size() &&
                !card.buttons[static_cast<size_t>(idx)].label.empty()) {
                return card.buttons[static_cast<size_t>(idx)].label;
            }
            return i18n::tr("island.a11y.pluginAction", L"插件操作");
        }
        default:
            return i18n::tr("island.a11y.islandAction", L"灵动岛操作");
        }
    }

    void appendCardControls(std::vector<a11y::A11yNode>& out, const Activity& card, float originX, float originY,
                            float cardW, float cardH, float scale) const {
        auto addCtrl = [&](Control ctrl, const Box& localBox, float radius = 10.f, bool enabled = true) {
            if (localBox.width <= 0.f || localBox.height <= 0.f) return;
            a11y::A11yNode node{};
            node.id = controlA11yId(ctrl);
            node.name = controlA11yName(card, ctrl);
            node.bounds = offsetBox(localBox, originX, originY);
            node.cornerRadius = radius;
            node.enabled = enabled;
            node.focusable = true;
            if (ctrl == Control::play || ctrl == Control::like || ctrl == Control::translation ||
                ctrl == Control::audio) {
                node.role = a11y::A11yRole::ToggleButton;
                node.patterns = a11y::kPatternToggle | a11y::kPatternInvoke;
                if (ctrl == Control::play)
                    node.toggleState = frame.playing ? a11y::ToggleValue::On : a11y::ToggleValue::Off;
                else if (ctrl == Control::like)
                    node.toggleState = frame.liked ? a11y::ToggleValue::On : a11y::ToggleValue::Off;
                else if (ctrl == Control::translation)
                    node.toggleState = card.translation ? a11y::ToggleValue::On : a11y::ToggleValue::Off;
                else if (ctrl == Control::audio) {
                    node.toggleState = frame.muted ? a11y::ToggleValue::On : a11y::ToggleValue::Off;
                    node.patterns |= a11y::kPatternRangeValue;
                    node.valueReadOnly = false;
                    node.rangeMin = 0.0;
                    node.rangeMax = 100.0;
                    node.rangeStep = 5.0;
                    node.rangeValue = frame.volume >= 0 ? static_cast<double>(frame.volume) : 50.0;
                }
            } else if (ctrl == Control::seek) {
                node.role = a11y::A11yRole::Slider;
                node.patterns = a11y::kPatternRangeValue;
                node.valueReadOnly = false;
                node.rangeMin = 0.0;
                node.rangeMax = 100.0;
                node.rangeStep = 5.0;
                node.rangeValue = std::clamp(static_cast<double>(frame.progress) * 100.0, 0.0, 100.0);
            } else {
                node.role = a11y::A11yRole::Button;
                node.patterns = a11y::kPatternInvoke;
            }
            out.push_back(std::move(node));
        };

        if (card.card == Card::music) {
            if (card.panel) {
                for (auto [idx, ctrl] : panelButtons) {
                    if (ctrl == Control::translation && !card.translationButton) continue;
                    addCtrl(ctrl, card.panel->boxes[idx], 12.f);
                }
                addCtrl(Control::seek, card.panel->boxes[6], 6.f);
            } else {
                MusicLayout layout(cardW, scale);
                addCtrl(Control::sessionSwitch, MusicLayout::sessionBox(cardW), 10.f);
                addCtrl(Control::seek,
                        Box{MusicLayout::railLeft - 4.f, MusicLayout::railY - 12.f, layout.railWidth + 8.f, 24.f}, 6.f);
                for (const auto& btn : layout.buttons) {
                    addCtrl(btn.control,
                            Box{btn.center - btn.size * 0.5f, MusicLayout::row - btn.size * 0.5f, btn.size, btn.size},
                            btn.size * 0.5f);
                }
            }
            return;
        }

        addCtrl(Control::close, ActivityLayout::closeBox(cardW), 11.f);
        if (card.card == Card::timer && !card.primary.empty()) {
            for (const auto& [ctrl, box] : ActivityLayout::timerButtons(cardW, cardH)) {
                addCtrl(ctrl, box, 12.f);
            }
        } else if (card.card == Card::todo) {
            const auto pills = currentActivityPillMetrics(card.clipboardPaused);
            addCtrl(Control::todoNew, ActivityLayout::todoNewBox(cardW, pills), 10.f);
            int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
            int start = std::clamp(frame.todoScroll, 0, maxScroll);
            for (int r = 0; r < 3 && start + r < static_cast<int>(card.todoRows.size()); ++r) {
                const auto& row = card.todoRows[static_cast<size_t>(start + r)];
                a11y::A11yNode rowNode{};
                rowNode.id = L"todo:" + row.id;
                rowNode.name =
                    i18n::trFormat("island.a11y.completeTodo", L"完成待办：{title}", {{L"title", row.title}});
                rowNode.role = a11y::A11yRole::Button;
                rowNode.patterns = a11y::kPatternInvoke;
                rowNode.bounds =
                    offsetBox(Box{18.f, 40.f + r * 32.f, std::max(40.f, cardW - 36.f), 30.f}, originX, originY);
                rowNode.cornerRadius = 8.f;
                rowNode.enabled = true;
                rowNode.focusable = true;
                out.push_back(std::move(rowNode));
            }
            addCtrl(Control::todoManage, ActivityLayout::todoFooterBox(cardW, cardH, pills), 8.f);
        } else if (card.card == Card::clock) {
            for (const auto& [ctrl, box] : ActivityLayout::residentButtons(cardW, cardH)) {
                addCtrl(ctrl, box, 12.f);
            }
        } else if (card.card == Card::quota) {
            auto btns = ActivityLayout::residentButtons(cardW, cardH);
            addCtrl(Control::primary, btns[0].second, 12.f);
            addCtrl(Control::auxiliary, btns[2].second, 12.f);
        } else if (card.card == Card::aiSession || card.card == Card::im) {
            auto btns = ActivityLayout::residentButtons(cardW, cardH);
            addCtrl(Control::primary, btns[0].second, 12.f);
            addCtrl(Control::auxiliary, btns[1].second, 12.f);
            addCtrl(Control::settings, btns[2].second, 12.f);
        } else if (card.card == Card::extension) {
            for (unsigned i = 0; i < card.buttons.size(); ++i) {
                addCtrl(extensionButtonControl(i),
                        extensionButtonBox(cardW, cardH, i, static_cast<unsigned>(card.buttons.size())), 10.f,
                        card.buttons[i].enabled);
            }
            if (card.id.starts_with(L"api:") && !card.displayLink.empty()) {
                addCtrl(Control::surface, Box{14.f, 14.f, std::max(40.f, cardW - 60.f), std::max(28.f, cardH - 64.f)},
                        14.f);
            }
        } else if (card.card == Card::notice) {
            addCtrl(Control::surface, Box{6.f, 6.f, std::max(40.f, cardW - 12.f), std::max(28.f, cardH - 12.f)}, 18.f);
        }
    }

    bool invokeA11yNode(const std::wstring& id) {
        if (!frame.activity) return false;
        const auto& card = *frame.activity;
        if (id.starts_with(L"strip:")) {
            opening = true;
            hovering = false;
            activity = Clock::now();
            settings.send(L"stripExpand", id.substr(6));
            dirty = true;
            return true;
        }
        if (id.starts_with(L"todo:")) {
            settings.send(L"todoComplete", id.substr(5));
            dirty = true;
            return true;
        }
        if (id == L"surface") {
            if (frame.hiddenStrip) {
                opening = true;
                activity = Clock::now();
                settings.send(L"expand");
            } else if (card.card == Card::notice) {
                if (card.notificationClickOpenApp && !card.id.empty()) settings.send(L"activateApp", card.id);
                settings.send(L"dismissNotice");
            } else if (settings.tier == 2 && card.card == Card::extension && card.id.starts_with(L"api:") &&
                       !card.displayLink.empty()) {
                settings.send(L"apiDisplayOpen", card.id.substr(4));
            } else {
                action(1);
            }
            dirty = true;
            return true;
        }
        if (id == L"cycle") {
            pendingSwitchDir = 1;
            settings.send(L"islandCycle");
            dirty = true;
            return true;
        }
        if (id == L"previous") {
            if (media && frame.live) {
                media->enqueue(Control::previous, *frame.live);
                activity = Clock::now();
            } else
                action(2);
            return true;
        }
        if (id == L"next") {
            if (media && frame.live) {
                media->enqueue(Control::next, *frame.live);
                activity = Clock::now();
            } else
                action(2);
            return true;
        }
        if (id == L"play") {
            if (media && frame.live) {
                media->enqueue(Control::play, *frame.live);
                activity = Clock::now();
            } else
                action(6);
            return true;
        }
        if (id == L"like") {
            if (media)
                settings.send(L"favoriteTrack");
            else
                action(7);
            return true;
        }
        if (id == L"audio") {
            if (media)
                audio(0, true);
            else
                action(8);
            return true;
        }
        if (id == L"translation") {
            settings.send(L"translation");
            return true;
        }
        if (id == L"settings") {
            if (dispatchAiSessionBottom(card, Control::settings)) return true;
            settings.send(card.card == Card::timer ? L"settingsFocus" : L"settings");
            return true;
        }
        if (id == L"todoManage") {
            settings.send(L"settingsFocus");
            return true;
        }
        if (id == L"residentCenter") {
            settings.send(card.updateAvailable ? L"settingsSystem" : L"settings");
            return true;
        }
        if (id == L"close") {
            if (card.card == Card::timer)
                settings.send(L"delete", card.id, card.revision);
            else if (card.card == Card::todo)
                settings.send(L"closeTodoIsland");
            else
                action(1);
            return true;
        }
        if (id == L"todoNew" || id == L"residentTodo") {
            PostMessageW(window, Settings::quickOpen, 0, 0);
            return true;
        }
        if (id == L"residentFocus") {
            settings.send(L"timerCreate", L"pomodoro");
            return true;
        }
        if (id == L"primary") {
            if (dispatchAiSessionBottom(card, Control::primary)) return true;
            settings.send(card.primary, card.id, card.revision);
            return true;
        }
        if (id == L"auxiliary") {
            if (dispatchAiSessionBottom(card, Control::auxiliary)) return true;
            settings.send(card.auxiliary, card.id, card.revision);
            return true;
        }
        if (id == L"sessionSwitch") {
            if (media && frame.live) {
                if (frame.live->sessionCount > 1)
                    media->cycleSession();
                else if (!frame.live->source.empty())
                    settings.send(L"activateApp", frame.live->source);
                return true;
            }
            return false;
        }
        if (id.starts_with(L"extension") && id.size() == 10) {
            unsigned idx = static_cast<unsigned>(id[9] - L'0');
            auto key = pluginActionKey(card, extensionButtonControl(idx));
            if (!key.empty()) {
                settings.send(card.id.starts_with(L"api:") ? L"apiDisplayChoice" : L"pluginCardClick", key);
                return true;
            }
        }
        return false;
    }

    bool setA11yRangeValue(const std::wstring& id, double pct) {
        const double clamped = std::clamp(pct, 0.0, 100.0);
        if (id == L"seek") {
            frame.progress = static_cast<float>(clamped / 100.0);
            if (media && frame.live) {
                media->enqueue(Control::seek, *frame.live, frame.progress * frame.duration);
            } else {
                settings.seconds = static_cast<int>(std::round(frame.progress * frame.duration));
            }
            dirty = true;
            SetEvent(settings.wake.get());
            return true;
        }
        if (id == L"audio") {
            const int cur = frame.volume >= 0 ? frame.volume : 50;
            const int delta = static_cast<int>(std::lround(clamped)) - cur;
            if (media)
                audio(delta, false);
            else {
                frame.volume = static_cast<int>(std::lround(clamped));
                dirty = true;
            }
            return true;
        }
        return false;
    }

    void bindA11yCallbacks(a11y::SurfaceUiaHost& hostUia, HWND targetHwnd, bool& focusFlag) {
        hostUia.setCallbacks(
            {.onInvoke = [this](const std::wstring& id) { return invokeA11yNode(id); },
             .onToggle = [this](const std::wstring& id) { return invokeA11yNode(id); },
             .onSetRangeValue = [this](const std::wstring& id, double val) { return setA11yRangeValue(id, val); },
             .onSetFocus =
                 [this, &hostUia, targetHwnd, &focusFlag](const std::wstring&) {
                     if (targetHwnd && IsWindow(targetHwnd)) {
                         focusFlag = true;
                         a11y::activateForKeyboardFocus(targetHwnd);
                         hostUia.notifyFocusChanged();
                         dirty = true;
                     }
                     return true;
                 }});
    }

    void syncMainA11y(bool force = false) {
        if (!window || !frame.activity) return;
        const auto& card = *frame.activity;
        if (uia.attach(window)) {
            bindA11yCallbacks(uia, window, keyboardFocused);
            lastMainA11yHash = 0;
        }
        const bool isLiveNotice = (card.card == Card::notice);
        if (!force && !keyboardFocused && !isLiveNotice && !a11y::hasUiaClientsListening()) {
            frame.focusVisible = false;
            return;
        }

        const float scale = dpi / 96.f;
        const float originX = (canvasWidth - frame.width) * 0.5f;
        const float originY = frame.posY;

        uint64_t sig = 14695981039346656037ULL;
        auto mix = [&](uint64_t v) {
            sig ^= v;
            sig *= 1099511628211ULL;
        };
        mix(static_cast<uint64_t>(card.card));
        mix(static_cast<uint64_t>(card.revision));
        mix(static_cast<uint64_t>(settings.tier));
        mix(static_cast<uint64_t>(dpi));
        mix(static_cast<uint64_t>(std::llround(frame.width * 2.f)));
        mix(static_cast<uint64_t>(std::llround(frame.height * 2.f)));
        mix(static_cast<uint64_t>(std::llround(frame.posY * 2.f)));
        mix(static_cast<uint64_t>(frame.persistentShape));
        mix(static_cast<uint64_t>(frame.stripTiles.size()));
        mix(static_cast<uint64_t>(frame.todoScroll));
        mix(static_cast<uint64_t>(frame.shelfScroll));
        mix(static_cast<uint64_t>(frame.volume));
        mix(static_cast<uint64_t>(std::llround(frame.progress * 100.f)));
        mix((frame.playing ? 1ULL : 0ULL) | (frame.liked ? 2ULL : 0ULL) | (frame.muted ? 4ULL : 0ULL) |
            (frame.dual ? 8ULL : 0ULL) | (frame.hiddenStrip ? 16ULL : 0ULL) | (card.running ? 32ULL : 0ULL) |
            (card.translation ? 64ULL : 0ULL) | (keyboardFocused ? 128ULL : 0ULL));
        if (sig == 0) sig = 1;

        if (!force && sig == lastMainA11yHash) {
            if (keyboardFocused) {
                if (auto focused = uia.state().focusedNode()) {
                    frame.focusVisible = true;
                    frame.focusRect =
                        Box{focused->bounds.left, focused->bounds.top, focused->bounds.width, focused->bounds.height};
                    frame.focusRadius = focused->cornerRadius;
                } else {
                    frame.focusVisible = false;
                }
            } else {
                frame.focusVisible = false;
            }
            return;
        }
        lastMainA11yHash = sig;

        a11y::A11yTreeSnapshot snap{};
        snap.surface = a11y::SurfaceKind::MainIsland;
        snap.rootName = card.title.empty() ? i18n::tr("island.a11y.mainRoot", L"点屿 · 灵动岛")
                                           : i18n::trFormat("island.a11y.mainRootWithTitle", L"点屿 · {title}",
                                                            {{L"title", card.title}});
        snap.rootRole = a11y::A11yRole::Pane;
        snap.interactive = true;
        snap.liveStatus = (card.card == Card::notice);
        snap.dpiScale = scale;
        snap.rootBounds = a11y::DipRect{originX, originY, frame.width, frame.height};

        if (card.card == Card::notice) {
            std::wstring msg = card.title;
            if (!card.detail.empty()) {
                if (!msg.empty()) msg += L"，";
                msg += card.detail;
            }
            if (!card.value.empty()) {
                if (!msg.empty()) msg += L"，";
                msg += card.value;
            }
            snap.statusText = msg;
        }

        if (settings.tier == 2 && frame.height > ActivityLayout::expandedHeight(card) - 14.f) {
            appendCardControls(snap.nodes, card, originX, originY, frame.width, frame.height, scale);
        } else if (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.pillBarLayout.groups.empty()) {
            for (const auto& zone : frame.pillBarLayout.hitZones) {
                a11y::A11yNode node{};
                node.id = L"pill:" + zone.id;
                if (zone.action == persistent::PillActionKind::ToggleMicMute) {
                    node.name = card.residentMicMuted ? i18n::tr("island.a11y.unmuteMic", L"取消麦克风静音")
                                                      : i18n::tr("island.a11y.muteMic", L"麦克风静音");
                } else if (zone.action == persistent::PillActionKind::TogglePin) {
                    node.name = frame.stripPinned ? i18n::tr("island.a11y.unpinStrip", L"取消置顶常驻条")
                                                  : i18n::tr("island.a11y.pinStrip", L"置顶常驻条");
                } else if (zone.action == persistent::PillActionKind::ExpandMedia ||
                           zone.action == persistent::PillActionKind::TogglePlayback) {
                    node.name = i18n::tr("island.a11y.pillMedia", L"媒体律动子药丸");
                } else if (zone.action == persistent::PillActionKind::ExpandTelemetry) {
                    node.name = i18n::tr("island.a11y.pillTelemetry", L"系统遥测子药丸");
                } else {
                    node.name = i18n::tr("island.a11y.pillTimeWeather", L"时间与天气子药丸");
                }
                node.role = a11y::A11yRole::Button;
                node.patterns = a11y::kPatternInvoke;
                node.bounds = a11y::DipRect{originX + zone.rect.left, originY + zone.rect.top, zone.rect.width(),
                                            zone.rect.height()};
                node.cornerRadius = zone.radius;
                node.enabled = !card.persistent.globalClickThrough;
                node.focusable = true;
                snap.nodes.push_back(std::move(node));
            }
        } else if (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.stripTiles.empty()) {
            for (const auto& tile : frame.stripTiles) {
                if (tile.isOverflow || tile.interactMode != persistent::InteractMode::Expandable) continue;
                a11y::A11yNode node{};
                node.id = L"strip:" + tile.id;
                node.name = i18n::trFormat("island.a11y.expandStripTile", L"展开常驻卡片 · {id}", {{L"id", tile.id}});
                node.role = a11y::A11yRole::Button;
                node.patterns = a11y::kPatternInvoke;
                node.bounds = a11y::DipRect{originX + tile.x, originY, tile.width, frame.height};
                node.cornerRadius = frame.radius;
                node.enabled = !card.persistent.globalClickThrough;
                node.focusable = true;
                snap.nodes.push_back(std::move(node));
            }
        } else {
            a11y::A11yNode capsule{};
            capsule.id = L"surface";
            capsule.name = frame.hiddenStrip
                               ? i18n::tr("island.a11y.expandHidden", L"展开隐藏灵动岛")
                               : (card.title.empty() ? i18n::tr("island.a11y.expandDefault", L"展开灵动岛")
                                                     : i18n::trFormat("island.a11y.expandNamed", L"展开 {title}",
                                                                      {{L"title", card.title}}));
            capsule.role = a11y::A11yRole::Button;
            capsule.patterns = a11y::kPatternInvoke;
            capsule.bounds = a11y::DipRect{originX, originY, frame.width, frame.height};
            capsule.cornerRadius = frame.radius;
            capsule.enabled = true;
            capsule.focusable = true;
            snap.nodes.push_back(std::move(capsule));
            if (frame.dual && frame.height >= 33.f && frame.height <= 44.f) {
                const float satCx = Satellite::center(frame.width);
                a11y::A11yNode sat{};
                sat.id = L"cycle";
                sat.name = i18n::tr("island.a11y.cycleSatellite", L"切换卫星活动");
                sat.role = a11y::A11yRole::Button;
                sat.patterns = a11y::kPatternInvoke;
                sat.bounds =
                    a11y::DipRect{satCx - Satellite::radius, top, Satellite::radius * 2.f, Satellite::radius * 2.f};
                sat.cornerRadius = Satellite::radius;
                sat.enabled = true;
                sat.focusable = true;
                snap.nodes.push_back(std::move(sat));
            }
        }

        const std::wstring liveNotice = snap.liveStatus ? snap.statusText : std::wstring{};
        uia.syncSnapshot(std::move(snap));
        if (!liveNotice.empty()) {
            uia.announce(liveNotice, false, L"DotIsleMainNotice");
        }
        if (keyboardFocused) {
            if (auto focused = uia.state().focusedNode()) {
                frame.focusVisible = true;
                frame.focusRect =
                    Box{focused->bounds.left, focused->bounds.top, focused->bounds.width, focused->bounds.height};
                frame.focusRadius = focused->cornerRadius;
            } else {
                frame.focusVisible = false;
            }
        } else {
            frame.focusVisible = false;
        }
    }

    void syncTaskbarA11y(Frame& tbFrame, bool force = false) {
        if (!taskbar.window || !tbFrame.activity) return;
        const auto& card = *tbFrame.activity;
        if (taskbar.uia.attach(taskbar.window)) {
            bindA11yCallbacks(taskbar.uia, taskbar.window, taskbar.keyboardFocused);
            taskbar.lastA11yHash = 0;
        }
        if (!force && !taskbar.keyboardFocused && !a11y::hasUiaClientsListening()) {
            tbFrame.focusVisible = false;
            return;
        }
        const float scale = taskbar.dpi / 96.f;
        uint64_t sig = 14695981039346656037ULL;
        auto mix = [&](uint64_t v) {
            sig ^= v;
            sig *= 1099511628211ULL;
        };
        mix(static_cast<uint64_t>(card.card));
        mix(static_cast<uint64_t>(card.revision));
        mix(static_cast<uint64_t>(taskbar.dpi));
        mix(static_cast<uint64_t>(std::llround(taskbar.geom.capsule.width * 2.f)));
        mix(static_cast<uint64_t>(std::llround(taskbar.geom.card.width * 2.f)));
        mix((taskbar.expanded ? 1ULL : 0ULL) | (taskbar.geom.showControls ? 2ULL : 0ULL) |
            (frame.playing ? 4ULL : 0ULL) | (taskbar.keyboardFocused ? 8ULL : 0ULL));
        if (sig == 0) sig = 1;
        if (!force && sig == taskbar.lastA11yHash) {
            if (taskbar.keyboardFocused) {
                if (auto focused = taskbar.uia.state().focusedNode()) {
                    tbFrame.focusVisible = true;
                    tbFrame.focusRect =
                        Box{focused->bounds.left, focused->bounds.top, focused->bounds.width, focused->bounds.height};
                    tbFrame.focusRadius = focused->cornerRadius;
                } else {
                    tbFrame.focusVisible = false;
                }
            } else {
                tbFrame.focusVisible = false;
            }
            return;
        }
        taskbar.lastA11yHash = sig;

        a11y::A11yTreeSnapshot snap{};
        snap.surface = a11y::SurfaceKind::TaskbarStrip;
        snap.rootName = i18n::tr("island.a11y.taskbarRoot", L"点屿 · 任务栏");
        snap.rootRole = a11y::A11yRole::Pane;
        snap.interactive = true;
        snap.dpiScale = scale;
        snap.rootBounds = offsetBox(taskbar.expanded ? taskbar.geom.card : taskbar.geom.capsule, 0.f, 0.f);

        a11y::A11yNode cap{};
        cap.id = L"surface";
        cap.name = taskbar.expanded ? i18n::tr("island.a11y.collapseTaskbar", L"收起任务栏灵动岛")
                                    : i18n::tr("island.a11y.expandTaskbar", L"展开任务栏灵动岛");
        cap.role = a11y::A11yRole::Button;
        cap.patterns = a11y::kPatternInvoke;
        cap.bounds = offsetBox(taskbar.geom.capsule, 0.f, 0.f);
        cap.cornerRadius = 12.f;
        cap.enabled = true;
        cap.focusable = true;
        snap.nodes.push_back(std::move(cap));

        if (taskbar.geom.showControls && card.card == Card::music) {
            for (const auto& [ctrl, box] : taskbarWidgetButtons(taskbar.geom.capsule)) {
                a11y::A11yNode btn{};
                btn.id = controlA11yId(ctrl);
                btn.name = controlA11yName(card, ctrl);
                btn.role = (ctrl == Control::play) ? a11y::A11yRole::ToggleButton : a11y::A11yRole::Button;
                btn.patterns =
                    (ctrl == Control::play) ? (a11y::kPatternToggle | a11y::kPatternInvoke) : a11y::kPatternInvoke;
                btn.toggleState = frame.playing ? a11y::ToggleValue::On : a11y::ToggleValue::Off;
                btn.bounds = offsetBox(box, 0.f, 0.f);
                btn.cornerRadius = 8.f;
                btn.enabled = true;
                btn.focusable = true;
                snap.nodes.push_back(std::move(btn));
            }
        }
        if (taskbar.expanded) {
            appendCardControls(snap.nodes, card, taskbar.geom.card.left, taskbar.geom.card.top, taskbar.geom.card.width,
                               taskbar.geom.card.height, scale);
        }

        taskbar.uia.syncSnapshot(std::move(snap));
        if (taskbar.keyboardFocused) {
            if (auto focused = taskbar.uia.state().focusedNode()) {
                tbFrame.focusVisible = true;
                tbFrame.focusRect =
                    Box{focused->bounds.left, focused->bounds.top, focused->bounds.width, focused->bounds.height};
                tbFrame.focusRadius = focused->cornerRadius;
            } else {
                tbFrame.focusVisible = false;
            }
        } else {
            tbFrame.focusVisible = false;
        }
    }

    void syncSideDockA11y(Frame& sdFrame, bool force = false) {
        if (!sideDock.window || !sdFrame.activity) return;
        const auto& card = *sdFrame.activity;
        if (sideDock.uia.attach(sideDock.window)) {
            bindA11yCallbacks(sideDock.uia, sideDock.window, sideDock.keyboardFocused);
            sideDock.lastA11yHash = 0;
        }
        if (!force && !sideDock.keyboardFocused && !a11y::hasUiaClientsListening()) {
            sdFrame.focusVisible = false;
            return;
        }
        const float scale = sideDock.dpi / 96.f;
        uint64_t sig = 14695981039346656037ULL;
        auto mix = [&](uint64_t v) {
            sig ^= v;
            sig *= 1099511628211ULL;
        };
        mix(static_cast<uint64_t>(card.card));
        mix(static_cast<uint64_t>(card.revision));
        mix(static_cast<uint64_t>(sideDock.dpi));
        mix(static_cast<uint64_t>(std::llround(sideDock.place.capsule.height * 2.f)));
        mix(static_cast<uint64_t>(std::llround(sideDock.place.card.height * 2.f)));
        mix((sideDock.expanded ? 1ULL : 0ULL) | (card.hasSatellite() ? 2ULL : 0ULL) | (frame.playing ? 4ULL : 0ULL) |
            (sideDock.keyboardFocused ? 8ULL : 0ULL));
        if (sig == 0) sig = 1;
        if (!force && sig == sideDock.lastA11yHash) {
            if (sideDock.keyboardFocused) {
                if (auto focused = sideDock.uia.state().focusedNode()) {
                    sdFrame.focusVisible = true;
                    sdFrame.focusRect =
                        Box{focused->bounds.left, focused->bounds.top, focused->bounds.width, focused->bounds.height};
                    sdFrame.focusRadius = focused->cornerRadius;
                } else {
                    sdFrame.focusVisible = false;
                }
            } else {
                sdFrame.focusVisible = false;
            }
            return;
        }
        sideDock.lastA11yHash = sig;

        a11y::A11yTreeSnapshot snap{};
        snap.surface = a11y::SurfaceKind::SideDock;
        snap.rootName = i18n::tr("island.a11y.sideDockRoot", L"点屿 · 侧边吸附");
        snap.rootRole = a11y::A11yRole::Pane;
        snap.interactive = true;
        snap.dpiScale = scale;
        snap.rootBounds = offsetBox(sideDock.expanded ? sideDock.place.card : sideDock.place.capsule, 0.f, 0.f);

        a11y::A11yNode cap{};
        cap.id = L"surface";
        cap.name = sideDock.expanded ? i18n::tr("island.a11y.collapseSideDock", L"收起侧边灵动岛")
                                     : i18n::tr("island.a11y.expandSideDock", L"展开侧边灵动岛");
        cap.role = a11y::A11yRole::Button;
        cap.patterns = a11y::kPatternInvoke;
        cap.bounds = offsetBox(sideDock.place.capsule, 0.f, 0.f);
        cap.cornerRadius = 18.f;
        cap.enabled = true;
        cap.focusable = true;
        snap.nodes.push_back(std::move(cap));

        if (!sideDock.expanded && card.hasSatellite()) {
            a11y::A11yNode sat{};
            sat.id = L"cycle";
            sat.name = i18n::tr("island.a11y.cycleSideSatellite", L"切换侧边卫星活动");
            sat.role = a11y::A11yRole::Button;
            sat.patterns = a11y::kPatternInvoke;
            sat.bounds = a11y::DipRect{sideDock.place.capsule.left,
                                       sideDock.place.capsule.top + sideDock.place.capsule.height - 22.f,
                                       sideDock.place.capsule.width, 22.f};
            sat.cornerRadius = 10.f;
            sat.enabled = true;
            sat.focusable = true;
            snap.nodes.push_back(std::move(sat));
        }
        if (sideDock.expanded) {
            appendCardControls(snap.nodes, card, sideDock.place.card.left, sideDock.place.card.top,
                               sideDock.place.card.width, sideDock.place.card.height, scale);
        }

        sideDock.uia.syncSnapshot(std::move(snap));
        if (sideDock.keyboardFocused) {
            if (auto focused = sideDock.uia.state().focusedNode()) {
                sdFrame.focusVisible = true;
                sdFrame.focusRect =
                    Box{focused->bounds.left, focused->bounds.top, focused->bounds.width, focused->bounds.height};
                sdFrame.focusRadius = focused->cornerRadius;
            } else {
                sdFrame.focusVisible = false;
            }
        } else {
            sdFrame.focusVisible = false;
        }
    }

    void cycleKeyboardFocusSurface() {
        std::vector<a11y::FocusHandoffCoordinator::CandidateSurface> candidates;
        if (window && IsWindowVisible(window)) {
            candidates.push_back({a11y::SurfaceKind::MainIsland, reinterpret_cast<uintptr_t>(window), true});
        }
        if (taskbar.window && IsWindowVisible(taskbar.window)) {
            candidates.push_back({a11y::SurfaceKind::TaskbarStrip, reinterpret_cast<uintptr_t>(taskbar.window), true});
        }
        if (sideDock.window && IsWindowVisible(sideDock.window)) {
            candidates.push_back({a11y::SurfaceKind::SideDock, reinterpret_cast<uintptr_t>(sideDock.window), true});
        }
        for (HWND w = FindWindowExW(nullptr, nullptr, L"DotIsle.DesktopWidget.Native", nullptr); w != nullptr;
             w = FindWindowExW(nullptr, w, L"DotIsle.DesktopWidget.Native", nullptr)) {
            if (IsWindowVisible(w)) {
                candidates.push_back({a11y::SurfaceKind::DesktopWidget, reinterpret_cast<uintptr_t>(w), true});
            }
        }

        const auto decision =
            focusCoordinator.cycleNext(candidates, reinterpret_cast<uintptr_t>(GetForegroundWindow()));
        if (!decision.shouldActivate || decision.targetWindow == 0) return;

        HWND target = reinterpret_cast<HWND>(decision.targetWindow);
        if (decision.targetKind == a11y::SurfaceKind::DesktopWidget) {
            if (focusWidgetMsg != 0) {
                PostMessageW(target, focusWidgetMsg, static_cast<WPARAM>(focusCoordinator.previousForegroundWindow()),
                             0);
            }
            return;
        }
        if (target == window) {
            keyboardFocused = true;
            syncMainA11y(true);
            a11y::activateForKeyboardFocus(window);
            uia.state().enterFocusMode();
            uia.notifyFocusChanged();
        } else if (target == taskbar.window) {
            taskbar.keyboardFocused = true;
            a11y::activateForKeyboardFocus(taskbar.window);
            taskbar.uia.state().enterFocusMode();
            taskbar.uia.notifyFocusChanged();
        } else if (target == sideDock.window) {
            sideDock.keyboardFocused = true;
            a11y::activateForKeyboardFocus(sideDock.window);
            sideDock.uia.state().enterFocusMode();
            sideDock.uia.notifyFocusChanged();
        }
        dirty = true;
    }

    bool handleSurfaceKeyDown(a11y::SurfaceUiaHost& surfaceUia, HWND hwnd, bool& focusFlag, WPARAM vk) {
        const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        auto focused = surfaceUia.state().focusedNode();
        const bool isSlider = focused && (focused->patterns & a11y::kPatternRangeValue) != 0;
        const auto act = a11y::translateWin32Key(vk, shiftDown, isSlider);
        const auto res = surfaceUia.state().handleKey(act);
        if (res.exitedFocusMode) {
            focusFlag = false;
            const uintptr_t prev = focusCoordinator.exitFocusMode(true);
            a11y::restorePassiveNoActivate(hwnd, reinterpret_cast<HWND>(prev));
            dirty = true;
            return true;
        }
        if (res.focusChanged) {
            surfaceUia.notifyFocusChanged();
            dirty = true;
        }
        if (!res.activatedId.empty()) {
            invokeA11yNode(res.activatedId);
            dirty = true;
        }
        if (!res.rangeAdjustedId.empty()) {
            setA11yRangeValue(res.rangeAdjustedId, res.newRangeValue);
            dirty = true;
        }
        return res.handled;
    }

    void handleSurfaceKillFocus(a11y::SurfaceUiaHost& surfaceUia, HWND hwnd, bool& focusFlag, HWND nextFocused) {
        focusFlag = false;
        surfaceUia.state().exitFocusMode();
        a11y::restorePassiveNoActivate(hwnd, nullptr);
        std::vector<uintptr_t> own;
        if (window) own.push_back(reinterpret_cast<uintptr_t>(window));
        if (taskbar.window) own.push_back(reinterpret_cast<uintptr_t>(taskbar.window));
        if (sideDock.window) own.push_back(reinterpret_cast<uintptr_t>(sideDock.window));
        focusCoordinator.onExternalFocusLost(reinterpret_cast<uintptr_t>(nextFocused), own);
        dirty = true;
    }

    const std::vector<Display>& cachedDisplays() { return displayCache.get(displays); }

    void invalidateDisplays() noexcept { displayCache.invalidate(); }

    void invalidateTaskbarCache() noexcept {
        taskbarSystemCache.invalidate();
        taskbarProbeCache.invalidate();
        taskbarSpaceHidden = false;
    }

    int hitShelfChip(const Activity& card, float xpos, float ypos, bool* onRemove = nullptr) const {
        if (onRemove) *onRemove = false;
        if (card.card != Card::shelf || settings.tier != 2 || card.shelfRows.empty()) return -1;
        const unsigned total = static_cast<unsigned>(card.shelfRows.size());
        const int maxScroll = total > 4u ? static_cast<int>(total - 4u) : 0;
        const int start = std::clamp(frame.shelfScroll, 0, maxScroll);
        const unsigned visible = std::min<unsigned>(total - static_cast<unsigned>(start), 4u);
        for (unsigned i = 0; i < visible; ++i) {
            const Box chip = ActivityLayout::shelfChipBox(frame.width, frame.height, i, visible);
            if (chip.contains(xpos, ypos)) {
                if (onRemove) *onRemove = ActivityLayout::shelfChipRemoveHitBox(chip).contains(xpos, ypos);
                return start + static_cast<int>(i);
            }
        }
        return -1;
    }

    void beginShelfDragOut(int chipIndex) {
        const auto& card = *frame.activity;
        if (card.card != Card::shelf || card.shelfRows.empty()) return;
        std::vector<std::wstring> paths;
        std::wstring singleId;
        if (chipIndex >= 0 && static_cast<size_t>(chipIndex) < card.shelfRows.size()) {
            const auto& row = card.shelfRows[static_cast<size_t>(chipIndex)];
            std::error_code ec;
            if (!row.missing && std::filesystem::exists(std::filesystem::path(row.path), ec) && !ec) {
                paths.push_back(row.path);
                singleId = row.id;
            }
        } else if (chipIndex == -2) {
            for (const auto& row : card.shelfRows) {
                std::error_code ec;
                if (!row.missing && std::filesystem::exists(std::filesystem::path(row.path), ec) && !ec) {
                    paths.push_back(row.path);
                }
            }
        }
        if (paths.empty()) {
            settings.send(L"shelfValidate");
            return;
        }
        const auto mode = shelf::modeFromString(card.shelfMode);
        DWORD performed = DROPEFFECT_NONE;
        if (dnd::startFileDragOut(paths, mode, performed) && (performed & DROPEFFECT_MOVE) != 0) {
            if (!singleId.empty())
                settings.send(L"shelfRemove", singleId);
            else
                settings.send(L"shelfValidate");
        }
    }

    floating_menu::FloatingMenuOptions makeMenuOptions(const std::wstring& rootName) const {
        floating_menu::FloatingMenuOptions opts{};
        opts.dark = isSystemDarkTheme();
        if (frame.activity) {
            opts.animationEnabled = frame.activity->animation;
            opts.persistentReducedMotion = frame.activity->persistent.reducedMotion;
        }
        opts.reduceMotionEnabled = false;
        opts.accessibleName = rootName;
        return opts;
    }

    void showShelfMenu(POINT screenPt, int chipIndex) {
        const auto activitySnap = frame.activity;
        if (!activitySnap) return;
        const auto& card = *activitySnap;
        if (card.card != Card::shelf) return;
        const bool hasChip = chipIndex >= 0 && static_cast<size_t>(chipIndex) < card.shelfRows.size();
        const std::wstring chipId = hasChip ? card.shelfRows[static_cast<size_t>(chipIndex)].id : std::wstring{};
        const bool chipMissing = hasChip && card.shelfRows[static_cast<size_t>(chipIndex)].missing;
        const bool isMove = (card.shelfMode == L"move");
        const auto items = floating_menu::buildShelfMenuItems(hasChip, chipMissing, isMove, card.shelfRows.empty());
        const UINT choice = floating_menu::showFloatingMenu(
            window, screenPt, items, makeMenuOptions(i18n::tr("menu.root.shelf", L"点屿 · 暂存台菜单")));
        if (choice == 1 && hasChip)
            settings.send(L"shelfOpenItem", chipId);
        else if (choice == 2 && hasChip)
            settings.send(L"shelfRevealItem", chipId);
        else if (choice == 3 && hasChip)
            settings.send(L"shelfRemove", chipId);
        else if (choice == 4)
            settings.send(L"shelfToggleMode");
        else if (choice == 5)
            settings.send(L"shelfClear");
    }

    void preview() {
        auto request = settings.preview.exchange(nullptr);
        if (!request) return;
        std::wstring png;
        if ((renderer.active() || request->progress || request->layout) && !settings.fullscreen && !settings.locked &&
            !manual) {
            // Previews share playback data, never the live dock, drag or morph coordinates.
            Frame sample;
            sample.activity = frame.activity;
            sample.live = frame.live;
            sample.playing = frame.playing;
            sample.progress = frame.progress;
            sample.duration = frame.duration;
            sample.age = frame.age;
            sample.wordFraction = frame.wordFraction;
            sample.liked = frame.liked;
            sample.muted = frame.muted;
            sample.volume = frame.volume;
            sample.alternate = frame.alternate;
            if (request->layout) {
                sample.activity = request->layout;
                sample.layoutPreview = true;
                sample.age = 8;
            }
            sample.dual = request->mode == 1;
            sample.width = request->mode == 2 ? 404.f : sample.dual ? 288.f : 250.f;
            sample.height = request->mode == 2 ? 168.f : request->mini ? 14.f : 42.f;
            sample.radius = std::min(sample.height / 2, request->radius);
            sample.previewGap = request->gap;
            sample.hover = sample.pressed = Control::none;
            sample.rippleAge = 2;
            sample.textScale = textScale;
            try {
                if (request->mode != 2 && !request->progress) sample.width = renderer.compactWidth(sample);
                png = renderer.preview(sample, request->progress);
            } catch (HRESULT result) {
                if (result == D2DERR_RECREATE_TARGET || result == DXGI_ERROR_DEVICE_REMOVED ||
                    result == DXGI_ERROR_DEVICE_RESET)
                    recoverRenderer(L"preview_device_lost", true);
            } catch (...) {}
        }
        request->image.set_value(std::move(png));
    }

    void refreshTrayTooltip(bool force = false) {
        if (!icon.hWnd) return;
        const uint64_t gen = i18n::localeGeneration();
        if (!force && gen == lastTrayLocaleGen) return;
        const auto tip = i18n::tr("island.a11y.appTitle", L"点屿 · DotIsle");
        wcsncpy_s(icon.szTip, ARRAYSIZE(icon.szTip), tip.c_str(), _TRUNCATE);
        lastTrayLocaleGen = gen;
        Shell_NotifyIconW(NIM_MODIFY, &icon);
    }

    void refreshActivity(bool animate) {
        refreshTrayTooltip();
        auto next = settings.activity.load();
        if (!next) return;
        auto old = frame.activity;
        if (!old || old->id != next->id || old->card != next->card || old->panel != next->panel) {
            if (old && old->card == Card::clipboard && next->card != Card::clipboard) {
                exitClipboardSearch(false, false);
            }
            if (GetCapture() == window) ReleaseCapture();
            frame.hover = frame.pressed = Control::none;
            if (old && old->card != Card::notice && next->card != Card::notice && next->animation) {
                switchSlide = Spring{pendingSwitchDir * 48.0};
                frame.switchOffset = static_cast<float>(switchSlide.position);
            }
            animate = true;
        }
        if (!old || old->card != Card::timer || next->card != Card::timer || old->id != next->id || !old->running ||
            !next->running || !next->animation || next->persistent.reducedMotion) {
            frame.previousClock.clear();
        } else if (old->value != next->value) {
            frame.previousClock = old->value;
            clockTick = Clock::now();
        }
        if (!old || shouldRequestShellProbeOnActivityChange(old->hideFullscreen, old->persistent.avoidMaximized,
                                                            next->hideFullscreen, next->persistent.avoidMaximized)) {
            shellProbeRequested = true;
        }
        frame.activity = next;
        const int shelfMaxScroll = next->shelfRows.size() > 4u ? static_cast<int>(next->shelfRows.size() - 4u) : 0;
        frame.shelfScroll = std::clamp(frame.shelfScroll, 0, shelfMaxScroll);
        ++activityGeneration;
        frame.dual =
            next->hasSatellite() || (demoDual && next->satelliteEnabled && !next->mini && next->card == Card::music);
        if (!old || old->center != next->center || old->topmost != next->topmost || old->gap != next->gap ||
            old->display != next->display || old->floating != next->floating || old->topFraction != next->topFraction ||
            (old->card == Card::notice) != (next->card == Card::notice) || old->dockMode != next->dockMode)
            position(false);
        if (animate &&
            !(old && old->card == Card::music && next->card == Card::music && frame.live && frame.live->key.empty())) {
            activity = Clock::now();
            opening = settings.tier != 0;
        }
        syncLocationHook();
        syncRawKeyboardSubscription();
        dirty = true;
    }

    void trayMenu() {
        POINT cursor{};
        GetCursorPos(&cursor);
        const auto activitySnap = frame.activity;
        if (!activitySnap) return;
        const auto& card = *activitySnap;
        const auto items = floating_menu::buildTrayMenuItems(renderBreaker.isTripped(), card.autoStart,
                                                             card.notificationsEnabled, card.pauseNotifications);
        const UINT result = floating_menu::showFloatingMenu(
            window, cursor, items, makeMenuOptions(i18n::tr("menu.root.tray", L"点屿 · 托盘菜单")));
        switch (result) {
        case 1:
            settings.send(L"expand");
            break;
        case 2:
            settings.send(L"toggleVisibility");
            break;
        case 3:
            settings.send(L"settings");
            break;
        case 7:
            settings.send(L"toggleAutoStart");
            break;
        case 6:
            settings.send(L"toggleNotifications");
            break;
        case 8:
            recoverRenderer(L"tray");
            break;
        case 5: {
            if (window) ShowWindow(window, SW_HIDE);
            bottom.clear();
            secondaryIslands.clear();
            taskbar.clear();
            if (icon.hWnd) {
                Shell_NotifyIconW(NIM_DELETE, &icon);
                icon.hWnd = nullptr;
            }
            settings.restartRequested.store(true, std::memory_order_release);
            closing = true;
            break;
        }
        case 4:
            if (window) ShowWindow(window, SW_HIDE);
            bottom.clear();
            secondaryIslands.clear();
            taskbar.clear();
            if (icon.hWnd) {
                Shell_NotifyIconW(NIM_DELETE, &icon);
                icon.hWnd = nullptr;
            }
            closing = true;
            break;
        }
    }

    void islandActionMenu(HWND menuOwner, POINT anchor, bool fromSideDock) {
        const auto activitySnap = frame.activity;
        if (!menuOwner || !activitySnap) return;
        const auto& card = *activitySnap;
        const bool isNotice = card.card == Card::notice;
        const bool isTaskbar = card.taskbar.enabled || card.dockMode == L"Taskbar";
        const bool isSide = fromSideDock || card.dockMode == L"Side";
        const bool isRightEdge = card.sideDock.edge == L"Right";
        const auto caps = single_pointer::resolveIslandMenuCapabilities(isNotice, isTaskbar, isSide, isRightEdge,
                                                                        card.floating, card.dragToSideDock);

        const bool expandedNow = fromSideDock ? sideDock.expanded : (settings.tier != 0);
        const auto items =
            floating_menu::buildIslandActionMenuItems(expandedNow, isNotice, isSide, card.floating, caps);
        const UINT result = floating_menu::showFloatingMenu(
            menuOwner, anchor, items, makeMenuOptions(i18n::tr("menu.root.island", L"点屿 · 灵动岛菜单")));

        auto nudgeFloating = [&](long dxDp, long dyDp) {
            if (!window || !caps.canMoveFloating) return;
            RECT wr{};
            MONITORINFO mi{sizeof(mi)};
            if (!GetWindowRect(window, &wr) ||
                !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi))
                return;
            const double scale = std::max(1.0, static_cast<double>(dpi) / 96.0);
            const long dxPx = std::lround(static_cast<double>(dxDp) * scale);
            const long dyPx = std::lround(static_cast<double>(dyDp) * scale);
            const single_pointer::WorkArea work{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
            const auto next = single_pointer::nudgeRectInWorkArea(work, wr.left, wr.top, wr.right - wr.left,
                                                                  wr.bottom - wr.top, dxPx, dyPx);
            SetWindowPos(window, nullptr, static_cast<int>(next.x), static_cast<int>(next.y), 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
            settings.send(L"placement");
        };

        switch (result) {
        case 1:
            action(1);
            break;
        case 2:
            pendingSwitchDir = -1;
            settings.send(L"islandCycle", L"", -1);
            break;
        case 3:
            pendingSwitchDir = 1;
            settings.send(L"islandCycle", L"", 1);
            break;
        case 10:
            if (caps.canMoveSideDock) {
                const double nextY =
                    single_pointer::stepSideDockYRatio(sideDock.liveYRatio, -single_pointer::kSideDockStepY);
                settings.send(L"sideDockMoveY", {}, nextY);
            }
            break;
        case 11:
            if (caps.canMoveSideDock) {
                const double nextY =
                    single_pointer::stepSideDockYRatio(sideDock.liveYRatio, single_pointer::kSideDockStepY);
                settings.send(L"sideDockMoveY", {}, nextY);
            }
            break;
        case 12:
            if (caps.canMoveSideDock) settings.send(L"sideDockMoveY", {}, 0.5);
            break;
        case 20:
            nudgeFloating(0, -static_cast<long>(single_pointer::kFloatingNudgeDp));
            break;
        case 21:
            nudgeFloating(0, static_cast<long>(single_pointer::kFloatingNudgeDp));
            break;
        case 22:
            nudgeFloating(-static_cast<long>(single_pointer::kFloatingNudgeDp), 0);
            break;
        case 23:
            nudgeFloating(static_cast<long>(single_pointer::kFloatingNudgeDp), 0);
            break;
        case 30:
            if (caps.canMoveTopEdge) {
                settings.send(L"topEdgeMoveX", {},
                              single_pointer::stepTopEdgeCenterX(card.center, -single_pointer::kTopEdgeStepX));
            }
            break;
        case 31:
            if (caps.canMoveTopEdge) {
                settings.send(L"topEdgeMoveX", {},
                              single_pointer::stepTopEdgeCenterX(card.center, single_pointer::kTopEdgeStepX));
            }
            break;
        case 32:
            if (caps.canMoveTopEdge) settings.send(L"topEdgeMoveX", {}, 0.5);
            break;
        case 40:
            if (caps.canDockToTop) {
                settings.send(L"sideDockToTop", {},
                              std::clamp(static_cast<double>(card.center), single_pointer::kTopEdgeMinX,
                                         single_pointer::kTopEdgeMaxX));
            }
            break;
        case 41:
            if (caps.canSnapLeft) {
                const double yRatio = isSide ? sideDock.liveYRatio : card.sideDock.yRatio;
                settings.send(L"sideDockSnap", L"Left", std::clamp(yRatio, 0.0, 1.0));
            }
            break;
        case 42:
            if (caps.canSnapRight) {
                const double yRatio = isSide ? sideDock.liveYRatio : card.sideDock.yRatio;
                settings.send(L"sideDockSnap", L"Right", std::clamp(yRatio, 0.0, 1.0));
            }
            break;
        case 50:
            if (caps.canHide) {
                settings.tier = 0;
                opening = false;
                activity = Clock::now();
                settings.send(L"toggleVisibility");
            }
            break;
        case 51:
            settings.send(L"settings");
            break;
        default:
            break;
        }
        dirty = true;
    }

    void syncProgress() {
        if (!frame.live || frame.pressed == Control::seek) return;
        double extra = frame.playing ? std::min(0.12f, elapsed(sampled)) * frame.live->rate : 0.;
        frame.wordFraction = static_cast<float>(std::clamp(
            frame.live->wordFraction + (frame.live->wordDuration > 0 ? extra / frame.live->wordDuration : 0), 0., 1.));
        frame.progress = frame.duration
                             ? static_cast<float>(std::min(1., (frame.live->position + extra) / frame.live->duration))
                             : 0.f;
    }

    void audio(int delta, bool toggle) {
        if (!media || settings.name.starts_with(L"LyricIsland.Settings.test.")) return;
        volume.apply(delta, toggle);
        frame.volume = volume.level;
        frame.muted = volume.muted;
        dirty = true;
    }

    void scroll(int delta) {
        wheel += delta;
        int steps = wheel / WHEEL_DELTA;
        wheel %= WHEEL_DELTA;
        if (!steps) return;
        const auto& card = *frame.activity;
        if (settings.tier == 2 && card.card == Card::todo && card.todoRows.size() > 3) {
            int maxScroll = static_cast<int>(card.todoRows.size()) - 3;
            frame.todoScroll = std::clamp(frame.todoScroll + (steps > 0 ? -1 : 1), 0, maxScroll);
            dirty = true;
            return;
        }
        if (settings.tier == 2 && card.card == Card::inbox && card.inboxRows.size() > 3) {
            int maxScroll = static_cast<int>(card.inboxRows.size()) - 3;
            frame.inboxScroll = std::clamp(frame.inboxScroll + (steps > 0 ? -1 : 1), 0, maxScroll);
            dirty = true;
            return;
        }
        if (settings.tier == 2 && card.card == Card::aiSession && card.aiSessionRows.size() > 3) {
            int maxScroll = static_cast<int>(card.aiSessionRows.size()) - 3;
            frame.aiSessionScroll = std::clamp(frame.aiSessionScroll + (steps > 0 ? -1 : 1), 0, maxScroll);
            dirty = true;
            return;
        }
        if (settings.tier == 2 && card.card == Card::im && card.imRows.size() > 3) {
            int maxScroll = static_cast<int>(card.imRows.size()) - 3;
            frame.imScroll = std::clamp(frame.imScroll + (steps > 0 ? -1 : 1), 0, maxScroll);
            dirty = true;
            return;
        }
        if (settings.tier == 2 && card.card == Card::shelf && card.shelfRows.size() > 4) {
            const int maxScroll = static_cast<int>(card.shelfRows.size()) - 4;
            const int prev = std::clamp(frame.shelfScroll, 0, maxScroll);
            const int next = std::clamp(prev + (steps > 0 ? -2 : 2), 0, maxScroll);
            frame.shelfScroll = next;
            if (next != prev) {
                dirty = true;
                return;
            }
        }
        if (settings.tier == 2 && card.card == Card::clipboard) {
            auto filtered = filteredClipboardIndices();
            if (static_cast<int>(filtered.size()) > ActivityLayout::clipboardVisibleRows) {
                int maxScroll = static_cast<int>(filtered.size()) - ActivityLayout::clipboardVisibleRows;
                frame.clipboardScroll = std::clamp(frame.clipboardScroll + (steps > 0 ? -1 : 1), 0, maxScroll);
                dirty = true;
                return;
            }
        }
        if (frame.hover == Control::audio)
            audio(steps * 2, false);
        else if (card.swipe || card.persistent.wheelPagingEnabled) {
            pagerScrolledAt = Clock::now();
            int enabledCount = 0;
            for (const auto& w : card.persistent.widgets)
                if (w.enabled) ++enabledCount;
            if (enabledCount > 1) {
                persistentPageIndex = persistent::cyclePageIndex(persistentPageIndex, steps > 0 ? -1 : 1, enabledCount);
                frame.pagerIndex = persistentPageIndex;
                frame.pagerTotal = enabledCount;
            }
            pendingSwitchDir = steps > 0 ? -1 : 1;
            settings.send(L"islandCycle", L"", pendingSwitchDir);
        }
    }

    void refreshMedia() {
        if (!media) return;
        auto current = media->latest.load();
        if (!current || current == frame.live) {
            SetEvent(settings.wake.get());
            return;
        }
        const auto& old = *frame.live;
        bool changed = current->key != old.key;
        bool content = changed || current->title != old.title || current->artist != old.artist ||
                       current->line != old.line || current->translation != old.translation ||
                       current->nextLine != old.nextLine || current->artwork != old.artwork ||
                       current->playing != old.playing || current->canSeek != old.canSeek ||
                       current->duration != old.duration || current->ready != old.ready ||
                       current->failed != old.failed || current->backend != old.backend;
        bool tick = static_cast<int>(current->position) != static_cast<int>(old.position);
        bool highlighting =
            frame.activity->wordHighlight && (old.wordStart != current->wordStart || old.wordEnd != current->wordEnd ||
                                              old.wordFraction != current->wordFraction);
        if (changed) {
            if (GetCapture() == window) ReleaseCapture();
            if (!current->key.empty()) activity = track = Clock::now();
        } else if (current->line != old.line) {
            activity = Clock::now();
        }
        if (frame.pressed == Control::seek && !current->canSeek) ReleaseCapture();
        frame.live = current;
        settings.live.store(current);
        if (content) settings.send(L"refresh");
        frame.playing = current->playing;
        frame.duration = static_cast<float>(current->duration);
        sampled = Clock::now();
        const bool tbStrokeTick =
            tick && frame.activity->taskbar.enabled && frame.activity->taskbar.coverProgressStyle == L"Stroke";
        if (frame.activity->card == Card::music &&
            (content || (tick && settings.tier != 0) || tbStrokeTick || highlighting))
            dirty = true;
        if (content || tick) SetEvent(settings.wake.get());
    }

    void action(int id) {
        if (id == a11y::kFocusCycleHotkeyId) {
            cycleKeyboardFocusSurface();
            return;
        }
        if (media && id > 5) return;
        switch (id) {
        case 1:
            settings.tier = settings.tier == 0 ? 2 : 0;
            opening = settings.tier != 0;
            frame.hover = Control::none;
            settings.send(settings.tier != 0 ? L"practiceClickExpand" : L"practiceClickCollapse");
            break;
        case 2:
            if (media) return;
            settings.alternate = frame.alternate = !frame.alternate;
            settings.liked = frame.liked = false;
            settings.seconds = 0;
            frame.progress = 0;
            track = Clock::now();
            break;
        case 3:
            manual = !manual;
            settings.manual = manual;
            syncRawKeyboardSubscription();
            settings.send(L"refresh");
            break;
        case 4:
            if (media) {
                pendingSwitchDir = 1;
                settings.send(L"islandCycle");
                return;
            }
            demoDual = !demoDual;
            refreshActivity(false);
            if (settings.tier == 0) opening = frame.dual;
            break;
        case 6:
            settings.playing = frame.playing = !frame.playing;
            break;
        case 7:
            settings.liked = frame.liked = !frame.liked;
            break;
        case 8:
            settings.muted = frame.muted = !frame.muted;
            break;
        default:
            return;
        }
        dirty = true;
        activity = Clock::now();
        SetEvent(settings.wake.get());
    }

    std::wstring pressedPluginAction;
    std::wstring pressedStripTile;
    bool pressedStripExpandable = false;
    persistent::PillActionKind pressedPillAction = persistent::PillActionKind::None;
    bool pressedActionMenu = false;

    void pointer(UINT message, LPARAM param) {
        const float scale = dpi / 96.f;
        const float rawX = GET_X_LPARAM(param) / scale, rawY = GET_Y_LPARAM(param) / scale;
        const float xpos = rawX - (canvasWidth - frame.width) / 2;
        const float ypos = rawY - top;
        MusicLayout layout(frame.width, scale);
        const auto& card = *frame.activity;
        bool music = card.card == Card::music;
        const Box mainHit = inflateEdgeHitBox(
            Box{(canvasWidth - frame.width) * 0.5f, frame.posY, frame.width, frame.height}, canvasWidth, canvasHeight);
        bool inMain = rawX >= mainHit.left - 2.f && rawX <= mainHit.left + mainHit.width + 2.f &&
                      rawY >= mainHit.top - 2.f && rawY <= mainHit.top + mainHit.height + 2.f;
        bool inSat = settings.tier == 0 && frame.dual && frame.height >= 33.f && frame.height <= 44.f &&
                     Satellite::contains(frame.width, xpos, ypos);
        if (!inMain && !inSat && frame.pressed == Control::none && !dragging && !frame.hiddenStrip) return;
        auto hit = Control::surface;
        const float cardH = ActivityLayout::expandedHeight(card);
        const float fit = ActivityLayout::fitScale(frame.width, frame.height, cardH);
        const float cardX = (xpos - frame.switchOffset - frame.width / 2) / fit + ActivityLayout::width / 2;
        const float cardY = (ypos + top - frame.posY - frame.height / 2) / fit + cardH / 2;
        const bool expandedReady = settings.tier == 2 && frame.height > cardH - 14.f;
        const auto pills = currentActivityPillMetrics(card.clipboardPaused);
        if (expandedReady) {
            if (!music)
                hit = ActivityLayout::hit(card, ActivityLayout::width, cardH, cardX, cardY, pills);
            else
                hit = card.panel ? panelHit(*card.panel, xpos, ypos) : layout.hit(xpos, ypos);
        }
        if (settings.tier == 0 && frame.dual && frame.height >= 33.f && frame.height <= 44.f &&
            Satellite::contains(frame.width, xpos, ypos))
            hit = Control::cycle;
        if (hit == Control::translation && !card.translationButton) hit = Control::none;
        auto isNeteaseSource = [](std::wstring_view src) {
            std::wstring s(src);
            std::ranges::transform(s, s.begin(), towlower);
            return s.contains(L"netease") || s.contains(L"cloudmusic");
        };
        bool likeAllowed = !media || (frame.live && isNeteaseSource(frame.live->source));
        bool seekAllowed = !media || (frame.live && (frame.live->canSeek || frame.duration > 0.f));
        if (music && media && hit != Control::cycle && hit != Control::settings && hit != Control::translation &&
            ((hit == Control::like && !likeAllowed) || (hit == Control::seek && !seekAllowed) ||
             (hit != Control::surface && frame.live->key.empty())))
            hit = Control::none;
        if (message == WM_MOUSEMOVE) {
            TRACKMOUSEEVENT trackMouse{sizeof(trackMouse), TME_LEAVE, window, 0};
            TrackMouseEvent(&trackMouse);
        }
        if (!frame.hasCursor || std::abs(frame.cursorX - rawX) >= 0.5f || std::abs(frame.cursorY - rawY) >= 0.5f) {
            frame.hasCursor = true;
            frame.cursorX = rawX;
            frame.cursorY = rawY;
            dirty = true;
        }
        // §5.2 展开长条按格独立命中（必须在 SetCapture 之前处理 display_only 穿透，防止锁死捕获）
        if (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.pillBarLayout.groups.empty()) {
            const auto hitPill = persistent::hitTestPillBar(frame.pillBarLayout, xpos, ypos);
            if (frame.pillHoverGroup != hitPill.groupIndex || frame.pillHoverZone != hitPill.zoneIndex) {
                frame.pillHoverGroup = hitPill.groupIndex;
                frame.pillHoverZone = hitPill.zoneIndex;
                dirty = true;
            }
            if (frame.stripHoverTile != -1) {
                frame.stripHoverTile = -1;
                dirty = true;
            }
            if (hitPill.zoneIndex >= 0 && card.persistent.globalClickThrough) {
                if (GetCapture() == window) ReleaseCapture();
                frame.pressed = Control::none;
                return;
            }
        } else if (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.stripTiles.empty()) {
            if (frame.pillHoverGroup != -1 || frame.pillHoverZone != -1) {
                frame.pillHoverGroup = -1;
                frame.pillHoverZone = -1;
                dirty = true;
            }
            int hitTile = -1;
            for (size_t i = 0; i < frame.stripTiles.size(); ++i) {
                const auto& t = frame.stripTiles[i];
                if (xpos >= t.x - 4.f && xpos <= t.x + t.width + 4.f && ypos >= 0.f && ypos <= frame.height) {
                    hitTile = static_cast<int>(i);
                    break;
                }
            }
            const bool stripHoverable =
                card.hoverExpand && card.persistent.expandTrigger == persistent::ExpandTrigger::Hover &&
                settings.tier == 0 && frame.pressed == Control::none && !card.persistent.globalClickThrough;
            int nextHover =
                (hitTile >= 0 && !frame.stripTiles[static_cast<size_t>(hitTile)].isOverflow &&
                 frame.stripTiles[static_cast<size_t>(hitTile)].interactMode == persistent::InteractMode::Expandable)
                    ? hitTile
                    : -1;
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
        } else if (frame.stripHoverTile != -1 || frame.pillHoverGroup != -1 || frame.pillHoverZone != -1) {
            frame.stripHoverTile = -1;
            frame.pillHoverGroup = -1;
            frame.pillHoverZone = -1;
            dirty = true;
        }
        if (message == WM_LBUTTONDOWN) {
            SetCapture(window);
            dragging = false;
            swiping = false;
            grab = down = {GET_X_LPARAM(param), GET_Y_LPARAM(param)};
            ClientToScreen(window, &down);
            frame.pressed = hit;
            pressedPluginAction = pluginActionKey(card, hit);
            pressedActionMenu = expandedReady && card.card != Card::notice && hit == Control::surface &&
                                single_pointer::hitExpandedIslandActionMenu(frame.width, music, xpos, ypos);
            pressedStripTile.clear();
            pressedStripExpandable = false;
            pressedPillAction = persistent::PillActionKind::None;
            shelfDragOutPending = false;
            pressedShelfChip = -1;
            pressedShelfRemove = false;
            if (card.card == Card::shelf && settings.tier == 2) {
                bool onRemove = false;
                int chipIdx = hitShelfChip(card, xpos, ypos, &onRemove);
                if (chipIdx >= 0) {
                    pressedShelfChip = chipIdx;
                    pressedShelfRemove = onRemove;
                    shelfDragOutPending = !onRemove;
                    if (onRemove) frame.pressed = Control::shelfItemRemove;
                } else if (hit == Control::shelfDragAll && !card.shelfRows.empty()) {
                    pressedShelfChip = -2;
                    shelfDragOutPending = true;
                }
            }
            if (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.pillBarLayout.groups.empty()) {
                const auto hitPill = persistent::hitTestPillBar(frame.pillBarLayout, xpos, ypos);
                pressedPillAction = hitPill.action;
            } else if (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.stripTiles.empty()) {
                for (const auto& t : frame.stripTiles) {
                    if (xpos >= t.x - 4.f && xpos <= t.x + t.width + 4.f && ypos >= 0.f && ypos <= frame.height) {
                        pressedStripTile = t.id;
                        pressedStripExpandable =
                            !t.isOverflow && t.interactMode == persistent::InteractMode::Expandable;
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
            if (message == WM_LBUTTONUP) {
                const bool wasSurface = (frame.pressed == Control::surface);
                frame.pressed = Control::none;
                if (GetCapture() == window) ReleaseCapture();
                if (wasSurface) {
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
            }
            return;
        }
        int todoRowHit = -1;
        if (expandedReady && card.card == Card::todo && !card.todoRows.empty() && cardX >= 18 &&
            cardX <= ActivityLayout::width - 18 && cardY >= 40 && cardY < cardH - 32.f) {
            int row = static_cast<int>((cardY - 40.f) / 32.f);
            int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
            int start = std::clamp(frame.todoScroll, 0, maxScroll);
            if (row >= 0 && row < 3 && start + row < static_cast<int>(card.todoRows.size())) todoRowHit = row;
        }
        if (frame.todoHoverRow != todoRowHit) {
            frame.todoHoverRow = todoRowHit;
            dirty = true;
        }
        bool shelfRemoveHit = false;
        int shelfChipHit = hitShelfChip(card, xpos, ypos, &shelfRemoveHit);
        if (frame.shelfHoverChip != shelfChipHit) {
            frame.shelfHoverChip = shelfChipHit;
            dirty = true;
        }
        int inboxRowHit = -1;
        bool inboxDismissHit = false;
        if (expandedReady && card.card == Card::inbox && !card.inboxRows.empty() && xpos >= 18 &&
            xpos <= frame.width - 16 && ypos >= 40 && ypos < cardH - 32.f) {
            int row = static_cast<int>((ypos - 40.f) / 32.f);
            int maxScroll = std::max(0, static_cast<int>(card.inboxRows.size()) - 3);
            int start = std::clamp(frame.inboxScroll, 0, maxScroll);
            if (row >= 0 && row < 3 && start + row < static_cast<int>(card.inboxRows.size())) {
                inboxRowHit = row;
                inboxDismissHit = ActivityLayout::inboxRowDismissHitBox(frame.width, row).contains(xpos, ypos);
            }
        }
        if (frame.inboxHoverRow != inboxRowHit || frame.inboxHoverDismiss != inboxDismissHit) {
            frame.inboxHoverRow = inboxRowHit;
            frame.inboxHoverDismiss = inboxDismissHit;
            dirty = true;
        }
        int aiSessionRowHit = -1;
        auto aiSessionActionHit = ActivityLayout::AiSessionRowAction::none;
        if (expandedReady && card.card == Card::aiSession && !card.aiSessionRows.empty()) {
            int maxScroll = std::max(0, static_cast<int>(card.aiSessionRows.size()) - 3);
            int start = std::clamp(frame.aiSessionScroll, 0, maxScroll);
            int visible = std::min(3, static_cast<int>(card.aiSessionRows.size()) - start);
            for (int row = 0; row < visible; ++row) {
                const auto& item = card.aiSessionRows[static_cast<size_t>(start + row)];
                const auto geom =
                    ActivityLayout::aiSessionRowGeometry(frame.width, row, item.awaitingApproval, item.canFocus, pills);
                const auto act = geom.hitTest(xpos, ypos);
                if (act != ActivityLayout::AiSessionRowAction::none) {
                    aiSessionRowHit = row;
                    aiSessionActionHit = act;
                    break;
                }
            }
        }
        if (frame.aiSessionHoverRow != aiSessionRowHit || frame.aiSessionHoverAction != aiSessionActionHit) {
            frame.aiSessionHoverRow = aiSessionRowHit;
            frame.aiSessionHoverAction = aiSessionActionHit;
            dirty = true;
        }
        int imRowHit = -1;
        auto imActionHit = ActivityLayout::ImRowAction::none;
        bool imFocusBtnHit = false;
        if (expandedReady && card.card == Card::im && !card.imRows.empty()) {
            int maxScroll = std::max(0, static_cast<int>(card.imRows.size()) - 3);
            int start = std::clamp(frame.imScroll, 0, maxScroll);
            int visible = std::min(3, static_cast<int>(card.imRows.size()) - start);
            for (int row = 0; row < visible; ++row) {
                const auto& item = card.imRows[static_cast<size_t>(start + row)];
                const auto geom = ActivityLayout::imRowGeometry(frame.width, row, item.unreadCount > 0, pills);
                const auto act = geom.hitTest(xpos, ypos);
                if (act != ActivityLayout::ImRowAction::none) {
                    imRowHit = row;
                    imActionHit = act;
                    imFocusBtnHit =
                        (act == ActivityLayout::ImRowAction::focus) && geom.focusHitBox.contains(xpos, ypos);
                    break;
                }
            }
        }
        if (frame.imHoverRow != imRowHit || frame.imHoverAction != imActionHit) {
            frame.imHoverRow = imRowHit;
            frame.imHoverAction = imActionHit;
            dirty = true;
        }
        int clipRowHit = -1;
        Control clipActionHit = Control::none;
        if (expandedReady && card.card == Card::clipboard) {
            auto filtered = filteredClipboardIndices();
            int total = static_cast<int>(filtered.size());
            int maxScroll = std::max(0, total - ActivityLayout::clipboardVisibleRows);
            int start = std::clamp(frame.clipboardScroll, 0, maxScroll);
            if (xpos >= 18.f && xpos <= frame.width - 16.f && ypos >= ActivityLayout::clipboardListTop &&
                ypos < ActivityLayout::clipboardListTop +
                           ActivityLayout::clipboardVisibleRows * ActivityLayout::clipboardRowHeight) {
                int row =
                    static_cast<int>((ypos - ActivityLayout::clipboardListTop) / ActivityLayout::clipboardRowHeight);
                if (row >= 0 && row < ActivityLayout::clipboardVisibleRows && start + row < total) {
                    clipRowHit = row;
                    if (ActivityLayout::clipboardPinHitBox(frame.width, row).contains(xpos, ypos))
                        clipActionHit = Control::clipboardPin;
                    else if (ActivityLayout::clipboardDeleteHitBox(frame.width, row).contains(xpos, ypos))
                        clipActionHit = Control::clipboardDelete;
                }
            }
        }
        if (frame.clipboardHoverRow != clipRowHit || frame.clipboardHoverAction != clipActionHit) {
            frame.clipboardHoverRow = clipRowHit;
            frame.clipboardHoverAction = clipActionHit;
            dirty = true;
        }
        if (message == WM_LBUTTONDOWN) {
            pressedInboxRow = -1;
            pressedInboxDismiss = false;
            pressedAiSessionRow = -1;
            pressedAiSessionAction = ActivityLayout::AiSessionRowAction::none;
            pressedImRow = -1;
            pressedImAction = ActivityLayout::ImRowAction::none;
            pressedClipRow = -1;
            pressedClipAction = Control::none;
            if (hit == Control::surface) {
                if (inboxRowHit >= 0 && inboxDismissHit) {
                    pressedInboxRow = inboxRowHit;
                    pressedInboxDismiss = true;
                    frame.pressed = Control::inboxRowDismiss;
                } else if (aiSessionRowHit >= 0 && aiSessionActionHit != ActivityLayout::AiSessionRowAction::none &&
                           aiSessionActionHit != ActivityLayout::AiSessionRowAction::ack) {
                    pressedAiSessionRow = aiSessionRowHit;
                    pressedAiSessionAction = aiSessionActionHit;
                    frame.pressed = aiSessionActionControl(aiSessionActionHit);
                } else if (imRowHit >= 0 && (imActionHit == ActivityLayout::ImRowAction::markRead || imFocusBtnHit)) {
                    pressedImRow = imRowHit;
                    pressedImAction = imActionHit;
                    frame.pressed = (imActionHit == ActivityLayout::ImRowAction::markRead) ? Control::imRowMarkRead
                                                                                           : Control::imRowFocus;
                } else if (clipRowHit >= 0 &&
                           (clipActionHit == Control::clipboardPin || clipActionHit == Control::clipboardDelete)) {
                    pressedClipRow = clipRowHit;
                    pressedClipAction = clipActionHit;
                    frame.pressed = clipActionHit;
                }
            }
        } else if (message == WM_MOUSEMOVE && GetCapture() == window) {
            Control nextPressed = frame.pressed;
            if (pressedShelfChip >= 0 && pressedShelfRemove) {
                nextPressed =
                    (shelfChipHit == pressedShelfChip && shelfRemoveHit) ? Control::shelfItemRemove : Control::none;
            } else if (pressedInboxRow >= 0 && pressedInboxDismiss) {
                nextPressed =
                    (inboxRowHit == pressedInboxRow && inboxDismissHit) ? Control::inboxRowDismiss : Control::none;
            } else if (pressedAiSessionRow >= 0) {
                nextPressed = (aiSessionRowHit == pressedAiSessionRow && aiSessionActionHit == pressedAiSessionAction)
                                  ? aiSessionActionControl(pressedAiSessionAction)
                                  : Control::none;
            } else if (pressedImRow >= 0) {
                const bool stillOnImBtn = (imRowHit == pressedImRow) &&
                                          ((pressedImAction == ActivityLayout::ImRowAction::markRead &&
                                            imActionHit == ActivityLayout::ImRowAction::markRead) ||
                                           (pressedImAction == ActivityLayout::ImRowAction::focus && imFocusBtnHit));
                nextPressed = stillOnImBtn
                                  ? ((pressedImAction == ActivityLayout::ImRowAction::markRead) ? Control::imRowMarkRead
                                                                                                : Control::imRowFocus)
                                  : Control::none;
            } else if (pressedClipRow >= 0) {
                nextPressed = (clipRowHit == pressedClipRow && clipActionHit == pressedClipAction) ? pressedClipAction
                                                                                                   : Control::none;
            }
            if (nextPressed != frame.pressed) {
                frame.pressed = nextPressed;
                dirty = true;
            }
        }
        if (shelfDragOutPending && GetCapture() == window && message == WM_MOUSEMOVE) {
            POINT cursor{GET_X_LPARAM(param), GET_Y_LPARAM(param)};
            ClientToScreen(window, &cursor);
            int dx = std::abs(cursor.x - down.x);
            int dy = std::abs(cursor.y - down.y);
            int cxDrag = std::max(4, GetSystemMetrics(SM_CXDRAG));
            int cyDrag = std::max(4, GetSystemMetrics(SM_CYDRAG));
            if (dx >= cxDrag || dy >= cyDrag) {
                int targetChip = pressedShelfChip;
                shelfDragOutPending = false;
                pressedShelfChip = -1;
                pressedShelfRemove = false;
                frame.pressed = Control::none;
                ReleaseCapture();
                beginShelfDragOut(targetChip);
                dirty = true;
                return;
            }
        }
        if (frame.pressed == Control::surface && !shelfDragOutPending && GetCapture() == window &&
            message != WM_LBUTTONDOWN && card.card != Card::notice) {
            POINT cursor{GET_X_LPARAM(param), GET_Y_LPARAM(param)};
            ClientToScreen(window, &cursor);
            float horizontal = (cursor.x - down.x) / scale, vertical = (cursor.y - down.y) / scale;
            // 切换活动已改为鼠标滚轮手势，拖拽手势 100% 专职「自由浮动」或「沿屏边拖拽吸附」（二者互斥、零冲突）
            if ((card.floating || card.dragToSideDock) && (dragging || std::hypot(horizontal, vertical) > 6)) {
                dragging = true;
                pressedActionMenu = false;
                pressedStripTile.clear();
                pressedStripExpandable = false;
                if (message == WM_MOUSEMOVE) {
                    MONITORINFO mi{sizeof(mi)};
                    bool hasMi = GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &mi) != FALSE;
                    if (card.floating) {
                        // 纯自由浮动模式：任意 (x, y) 移动，绝不触发侧边磁吸
                        snapPreviewEdge = 0;
                        pendingPos = {cursor.x - grab.x, cursor.y - grab.y};
                        pendingMove = true;
                    } else if (card.dragToSideDock && hasMi) {
                        // 沿屏边拖拽模式：在顶部仅沿顶边水平滑行，接近左/右屏边 <28dp 触发侧边磁吸预览
                        const float sc = dpi / 96.f;
                        const float snapPx = 28.f * sc;
                        const double workH = std::max(1.0, static_cast<double>(mi.rcWork.bottom - mi.rcWork.top));
                        snapPreviewYRatio =
                            std::clamp((static_cast<double>(cursor.y - mi.rcWork.top) - 84.0 * sc) / workH, 0.0, 1.0);
                        if (static_cast<float>(cursor.x - mi.rcWork.left) < snapPx) {
                            snapPreviewEdge = -1;
                        } else if (static_cast<float>(mi.rcWork.right - cursor.x) < snapPx) {
                            snapPreviewEdge = 1;
                        } else {
                            snapPreviewEdge = 0;
                            RECT wr{};
                            GetWindowRect(window, &wr);
                            int winW = wr.right - wr.left;
                            int clampedX = clampBound<int>(cursor.x - grab.x, mi.rcWork.left - winW / 3,
                                                           mi.rcWork.right - winW * 2 / 3);
                            pendingPos = {clampedX, wr.top};
                            pendingMove = true;
                        }
                    }
                } else {
                    if (pendingMove) {
                        pendingMove = false;
                        SetWindowPos(window, nullptr, pendingPos.x, pendingPos.y, 0, 0,
                                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
                    }
                    dragging = false;
                    frame.pressed = Control::none;
                    ReleaseCapture();
                    if (card.dragToSideDock && !card.floating) {
                        if (snapPreviewEdge != 0) {
                            const wchar_t* edgeStr = snapPreviewEdge > 0 ? L"Right" : L"Left";
                            double yr = snapPreviewYRatio;
                            snapPreviewEdge = 0;
                            settings.send(L"sideDockSnap", edgeStr, yr);
                        } else {
                            MONITORINFO mi{sizeof(mi)};
                            RECT wr{};
                            if (GetWindowRect(window, &wr) &&
                                GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi)) {
                                double workW = std::max(1.0, static_cast<double>(mi.rcWork.right - mi.rcWork.left));
                                double cx = ((wr.left + wr.right) * 0.5 - mi.rcWork.left) / workW;
                                settings.send(L"topEdgeMoveX", {}, std::clamp(cx, 0.05, 0.95));
                            }
                        }
                    } else if (card.floating) {
                        settings.send(L"placement");
                    }
                }
                return;
            }
        }
        const Control hoverTarget = (expandedReady && card.card == Card::shelf && shelfChipHit >= 0 && shelfRemoveHit &&
                                     hit == Control::surface)
                                        ? Control::shelfItemRemove
                                        : hit;
        if (frame.hover != hoverTarget) {
            TRACKMOUSEEVENT trackMouse{sizeof(trackMouse), TME_LEAVE, window, 0};
            TrackMouseEvent(&trackMouse);
            hoverLeaving = false;
            frame.hover = hoverTarget;
            if (hoverTarget == Control::audio) audio(0, false);
            dirty = true;
            const bool allowHover = card.hoverExpand &&
                                    card.persistent.expandTrigger == persistent::ExpandTrigger::Hover &&
                                    settings.tier == 0 && frame.pressed == Control::none;
            if (message == WM_MOUSEMOVE && hoverTarget == Control::surface && allowHover) {
                hoverEntering = true;
                hoverEnterAt = Clock::now();
            }
        }
        if (frame.pressed == Control::seek) {
            float left = card.panel ? card.panel->boxes[6].left + 4 : layout.railLeft;
            float length = card.panel ? card.panel->boxes[6].width - 8 : layout.railWidth;
            frame.progress = std::clamp((xpos - left) / std::max(length, 1.f), 0.f, 1.f);
            if (!media) settings.seconds = static_cast<int>(std::round(frame.progress * frame.duration));
            dirty = true;
        }
        if (message != WM_LBUTTONUP) return;
        auto pressed = frame.pressed;
        auto pressedAction = std::exchange(pressedPluginAction, std::wstring{});
        const bool wasShelfRemove = std::exchange(pressedShelfRemove, false);
        const int wasShelfChip = std::exchange(pressedShelfChip, -1);
        const int wasInboxRow = std::exchange(pressedInboxRow, -1);
        const bool wasInboxDismiss = std::exchange(pressedInboxDismiss, false);
        const int wasAiSessionRow = std::exchange(pressedAiSessionRow, -1);
        const auto wasAiSessionAction = std::exchange(pressedAiSessionAction, ActivityLayout::AiSessionRowAction::none);
        const int wasImRow = std::exchange(pressedImRow, -1);
        const auto wasImAction = std::exchange(pressedImAction, ActivityLayout::ImRowAction::none);
        const int wasClipRow = std::exchange(pressedClipRow, -1);
        const Control wasClipAction = std::exchange(pressedClipAction, Control::none);
        shelfDragOutPending = false;
        const bool wasActionMenu = std::exchange(pressedActionMenu, false);
        frame.pressed = Control::none;
        ReleaseCapture();
        dirty = true;
        if (wasInboxRow >= 0 && wasInboxDismiss) {
            if (card.card == Card::inbox && inboxRowHit == wasInboxRow && inboxDismissHit) {
                const int maxScroll = std::max(0, static_cast<int>(card.inboxRows.size()) - 3);
                const int start = std::clamp(frame.inboxScroll, 0, maxScroll);
                if (start + wasInboxRow < static_cast<int>(card.inboxRows.size())) {
                    settings.send(L"historyDismiss", card.inboxRows[static_cast<size_t>(start + wasInboxRow)].id);
                }
            }
            return;
        }
        if (wasAiSessionRow >= 0 && wasAiSessionAction != ActivityLayout::AiSessionRowAction::none &&
            wasAiSessionAction != ActivityLayout::AiSessionRowAction::ack) {
            if (card.card == Card::aiSession && aiSessionRowHit == wasAiSessionRow &&
                aiSessionActionHit == wasAiSessionAction) {
                const int maxScroll = std::max(0, static_cast<int>(card.aiSessionRows.size()) - 3);
                const int start = std::clamp(frame.aiSessionScroll, 0, maxScroll);
                if (start + wasAiSessionRow < static_cast<int>(card.aiSessionRows.size())) {
                    const auto& row = card.aiSessionRows[static_cast<size_t>(start + wasAiSessionRow)];
                    if (wasAiSessionAction == ActivityLayout::AiSessionRowAction::approve)
                        settings.send(L"aiSessionApprove", row.id);
                    else if (wasAiSessionAction == ActivityLayout::AiSessionRowAction::reject)
                        settings.send(L"aiSessionReject", row.id);
                    else if (wasAiSessionAction == ActivityLayout::AiSessionRowAction::focus)
                        settings.send(L"aiSessionFocus", row.id);
                    else if (wasAiSessionAction == ActivityLayout::AiSessionRowAction::dismiss)
                        settings.send(L"aiSessionDismiss", row.id);
                }
            }
            return;
        }
        if (wasImRow >= 0 && wasImAction != ActivityLayout::ImRowAction::none) {
            const bool matchedRelease = (card.card == Card::im && imRowHit == wasImRow) &&
                                        ((wasImAction == ActivityLayout::ImRowAction::markRead &&
                                          imActionHit == ActivityLayout::ImRowAction::markRead) ||
                                         (wasImAction == ActivityLayout::ImRowAction::focus && imFocusBtnHit));
            if (matchedRelease) {
                const int maxScroll = std::max(0, static_cast<int>(card.imRows.size()) - 3);
                const int start = std::clamp(frame.imScroll, 0, maxScroll);
                if (start + wasImRow < static_cast<int>(card.imRows.size())) {
                    const auto& row = card.imRows[static_cast<size_t>(start + wasImRow)];
                    settings.send(wasImAction == ActivityLayout::ImRowAction::markRead ? L"imMarkRead"
                                                                                       : L"imFocusWindow",
                                  row.id);
                }
            }
            return;
        }
        if (wasClipRow >= 0 && (wasClipAction == Control::clipboardPin || wasClipAction == Control::clipboardDelete)) {
            if (card.card == Card::clipboard && clipRowHit == wasClipRow && clipActionHit == wasClipAction) {
                const auto filtered = filteredClipboardIndices();
                const int total = static_cast<int>(filtered.size());
                const int maxScroll = std::max(0, total - ActivityLayout::clipboardVisibleRows);
                const int start = std::clamp(frame.clipboardScroll, 0, maxScroll);
                if (start + wasClipRow < total) {
                    const auto& row = card.clipboardRows[filtered[static_cast<size_t>(start + wasClipRow)]];
                    settings.send(wasClipAction == Control::clipboardPin ? L"clipboardPin" : L"clipboardDelete",
                                  row.id);
                }
            }
            return;
        }
        if (card.card == Card::shelf && settings.tier == 2 && wasShelfChip >= 0 &&
            static_cast<size_t>(wasShelfChip) < card.shelfRows.size()) {
            bool onRemove = false;
            int releaseChip = hitShelfChip(card, xpos, ypos, &onRemove);
            if (releaseChip == wasShelfChip) {
                if (wasShelfRemove && onRemove) {
                    settings.send(L"shelfRemove", card.shelfRows[static_cast<size_t>(wasShelfChip)].id);
                } else if (!wasShelfRemove && !onRemove) {
                    settings.send(L"shelfOpenItem", card.shelfRows[static_cast<size_t>(wasShelfChip)].id);
                }
            }
            return;
        }
        if (wasActionMenu && pressed == Control::surface && hit == Control::surface && expandedReady &&
            card.card != Card::notice && single_pointer::hitExpandedIslandActionMenu(frame.width, music, xpos, ypos)) {
            POINT anchor{GET_X_LPARAM(param), GET_Y_LPARAM(param)};
            ClientToScreen(window, &anchor);
            islandActionMenu(window, anchor, false);
            return;
        }
        if (pressedPillAction != persistent::PillActionKind::None) {
            const auto action = std::exchange(pressedPillAction, persistent::PillActionKind::None);
            if (!card.persistent.globalClickThrough) {
                switch (action) {
                case persistent::PillActionKind::ExpandMedia:
                    opening = true;
                    hovering = false;
                    activity = Clock::now();
                    settings.send(L"stripExpand", L"music");
                    break;
                case persistent::PillActionKind::TogglePlayback:
                    if (media && frame.live && !frame.live->key.empty()) {
                        media->enqueue(Control::play, *frame.live);
                    } else {
                        opening = true;
                        settings.send(L"stripExpand", L"music");
                    }
                    activity = Clock::now();
                    break;
                case persistent::PillActionKind::ExpandTelemetry:
                    opening = true;
                    hovering = false;
                    activity = Clock::now();
                    settings.send(L"stripExpand", L"telemetry");
                    break;
                case persistent::PillActionKind::ExpandClockWeather:
                    opening = true;
                    hovering = false;
                    activity = Clock::now();
                    settings.send(L"stripExpand", L"weather");
                    break;
                case persistent::PillActionKind::ToggleMicMute:
                    activity = Clock::now();
                    settings.send(L"toggleMicMute");
                    break;
                case persistent::PillActionKind::TogglePin:
                    frame.stripPinned = !frame.stripPinned;
                    dirty = true;
                    activity = Clock::now();
                    break;
                case persistent::PillActionKind::None:
                    break;
                }
            }
            return;
        }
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
        if (pressed == Control::seek) {
            if (media) media->enqueue(pressed, *frame.live, frame.progress * frame.duration);
            SetEvent(settings.wake.get());
            return;
        }
        if (pressed != hit) return;
        if (media && (hit == Control::previous || hit == Control::next || hit == Control::play)) {
            media->enqueue(hit, *frame.live);
            activity = Clock::now();
            return;
        }
        switch (hit) {
        case Control::translation:
            settings.send(L"translation");
            break;
        case Control::settings:
            if (!dispatchAiSessionBottom(card, Control::settings))
                settings.send(card.card == Card::timer ? L"settingsFocus" : L"settings");
            break;
        case Control::todoManage:
            settings.send(L"settingsFocus");
            break;
        case Control::inboxMarkAllRead:
            settings.send(L"historyMarkAllRead");
            break;
        case Control::inboxSettings:
            settings.send(L"settingsNotifications");
            break;
        case Control::residentCenter:
            settings.send(card.updateAvailable ? L"settingsSystem" : L"settings");
            break;
        case Control::close:
            if (card.card == Card::timer)
                settings.send(L"delete", card.id, card.revision);
            else if (card.card == Card::todo)
                settings.send(L"closeTodoIsland");
            else if (card.card == Card::clipboard)
                exitClipboardSearch(frame.clipboardSearchActive, true);
            else
                action(1);
            break;
        case Control::shelfModeToggle:
            settings.send(L"shelfToggleMode");
            break;
        case Control::shelfClear:
            settings.send(L"shelfClear");
            break;
        case Control::shelfDragAll:
            break;
        case Control::clipboardSearch:
            if (settings.tier == 2 && card.card == Card::clipboard) enterClipboardSearch(true);
            break;
        case Control::clipboardPause:
            settings.send(L"clipboardTogglePause");
            break;
        case Control::clipboardClear:
            settings.send(L"clipboardClearUnpinned");
            break;
        case Control::todoNew:
        case Control::residentTodo:
            PostMessageW(window, Settings::quickOpen, 0, 0);
            break;
        case Control::residentFocus:
            settings.send(L"timerCreate", L"pomodoro");
            break;
        case Control::cycle:
            pendingSwitchDir = 1;
            settings.send(L"islandCycle");
            break;
        case Control::extensionFirst:
        case Control::extensionSecond:
        case Control::extensionThird:
        case Control::extensionFourth:
            if (!pressedAction.empty() && pressedAction == pluginActionKey(card, hit))
                settings.send(card.id.starts_with(L"api:") ? L"apiDisplayChoice" : L"pluginCardClick", pressedAction);
            break;
        case Control::primary:
        case Control::auxiliary:
            if (!dispatchAiSessionBottom(card, hit))
                settings.send(hit == Control::primary ? card.primary : card.auxiliary, card.id, card.revision);
            break;
        case Control::like:
            if (media)
                settings.send(L"favoriteTrack");
            else
                action(7);
            break;
        case Control::previous:
        case Control::next:
            action(2);
            break;
        case Control::play:
            action(6);
            break;
        case Control::audio:
            if (media)
                audio(0, true);
            else
                action(8);
            break;
        case Control::surface:
            if (settings.tier == 2 && card.card == Card::extension && card.id.starts_with(L"api:") &&
                !card.displayLink.empty()) {
                settings.send(L"apiDisplayOpen", card.id.substr(4));
                break;
            }
            if (settings.tier == 2 && card.card == Card::extension && card.id == L"calendar:reminder" &&
                !card.buttons.empty() && card.buttons.front().enabled) {
                const auto key = pluginActionKey(card, Control::extensionFirst);
                if (!key.empty()) {
                    settings.send(L"pluginCardClick", key);
                    break;
                }
            }
            if (todoRowHit >= 0) {
                int maxScroll = std::max(0, static_cast<int>(card.todoRows.size()) - 3);
                int start = std::clamp(frame.todoScroll, 0, maxScroll);
                if (start + todoRowHit < static_cast<int>(card.todoRows.size())) {
                    settings.send(cardX >= ActivityLayout::width - 96.f ? L"todoSnooze" : L"todoComplete",
                                  card.todoRows[start + todoRowHit].id);
                    break;
                }
            }
            if (inboxRowHit >= 0) {
                int maxScroll = std::max(0, static_cast<int>(card.inboxRows.size()) - 3);
                int start = std::clamp(frame.inboxScroll, 0, maxScroll);
                if (start + inboxRowHit < static_cast<int>(card.inboxRows.size())) {
                    const auto& row = card.inboxRows[start + inboxRowHit];
                    settings.send(inboxDismissHit ? L"historyDismiss" : L"historyOpen", row.id);
                    break;
                }
            }
            if (aiSessionRowHit >= 0) {
                int maxScroll = std::max(0, static_cast<int>(card.aiSessionRows.size()) - 3);
                int start = std::clamp(frame.aiSessionScroll, 0, maxScroll);
                if (start + aiSessionRowHit < static_cast<int>(card.aiSessionRows.size())) {
                    const auto& row = card.aiSessionRows[static_cast<size_t>(start + aiSessionRowHit)];
                    if (aiSessionActionHit == ActivityLayout::AiSessionRowAction::approve) {
                        settings.send(L"aiSessionApprove", row.id);
                    } else if (aiSessionActionHit == ActivityLayout::AiSessionRowAction::reject) {
                        settings.send(L"aiSessionReject", row.id);
                    } else if (aiSessionActionHit == ActivityLayout::AiSessionRowAction::focus) {
                        settings.send(L"aiSessionFocus", row.id);
                    } else if (aiSessionActionHit == ActivityLayout::AiSessionRowAction::dismiss) {
                        settings.send(L"aiSessionDismiss", row.id);
                    } else {
                        settings.send(L"aiSessionAck", row.id);
                    }
                    break;
                }
            }
            if (imRowHit >= 0) {
                int maxScroll = std::max(0, static_cast<int>(card.imRows.size()) - 3);
                int start = std::clamp(frame.imScroll, 0, maxScroll);
                if (start + imRowHit < static_cast<int>(card.imRows.size())) {
                    const auto& row = card.imRows[static_cast<size_t>(start + imRowHit)];
                    if (imActionHit == ActivityLayout::ImRowAction::markRead) {
                        settings.send(L"imMarkRead", row.id);
                    } else {
                        settings.send(L"imFocusWindow", row.id);
                    }
                    break;
                }
            }
            if (clipRowHit >= 0 && card.card == Card::clipboard) {
                auto filtered = filteredClipboardIndices();
                int total = static_cast<int>(filtered.size());
                int maxScroll = std::max(0, total - ActivityLayout::clipboardVisibleRows);
                int start = std::clamp(frame.clipboardScroll, 0, maxScroll);
                if (start + clipRowHit < total) {
                    const auto& row = card.clipboardRows[filtered[static_cast<size_t>(start + clipRowHit)]];
                    if (clipActionHit == Control::clipboardPin) {
                        settings.send(L"clipboardPin", row.id);
                    } else if (clipActionHit == Control::clipboardDelete) {
                        settings.send(L"clipboardDelete", row.id);
                    } else if (!row.restorable) {
                        settings.send(L"clipboardCopy", row.id);
                    } else if (frame.clipboardSearchActive) {
                        if (card.clipboardAutoPaste) {
                            settings.send(L"clipboardCopyPaste", row.id);
                        } else {
                            settings.send(L"clipboardCopy", row.id);
                            exitClipboardSearch(true, true);
                        }
                    } else {
                        // Search inactive: copy directly without stealing focus from target window.
                        settings.send(L"clipboardCopy", row.id);
                    }
                    break;
                }
            }
            if (card.card == Card::notice) {
                bool isOtp = card.device == DeviceKind::none && card.value.size() >= 4 && card.value.size() <= 8 &&
                             std::ranges::all_of(card.value, [](wchar_t c) { return c >= L'0' && c <= L'9'; });
                if (isOtp && !settings.name.starts_with(L"LyricIsland.Settings.test.") && OpenClipboard(window)) {
                    EmptyClipboard();
                    size_t bytes = (card.value.size() + 1) * sizeof(wchar_t);
                    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                        if (auto* dst = static_cast<wchar_t*>(GlobalLock(mem))) {
                            memcpy(dst, card.value.c_str(), bytes);
                            GlobalUnlock(mem);
                            SetClipboardData(CF_UNICODETEXT, mem);
                        } else
                            GlobalFree(mem);
                    }
                    CloseClipboard();
                    settings.clipboardIgnoreSeq.store(GetClipboardSequenceNumber());
                } else if (xpos < frame.width - 54.f && card.notificationClickOpenApp && !card.id.empty()) {
                    settings.send(L"activateApp", card.id);
                }
                settings.send(L"dismissNotice", L"interacted");
                break;
            }
            if (card.card == Card::music && media && card.musicClickOpenApp && !card.mini && settings.tier == 0 &&
                xpos >= 10 && xpos <= 40 && ypos >= 6 && ypos <= 36 && !frame.live->source.empty()) {
                settings.send(L"activateApp", frame.live->source);
                break;
            }
            if (settings.tier == 2 && card.card == Card::aiSession) {
                const auto target = resolveAiSessionBottomTarget(card);
                if (!target.focusSessionId.empty())
                    settings.send(L"aiSessionFocus", target.focusSessionId);
                else
                    settings.send(L"settings");
                break;
            }
            if (settings.tier == 2 && card.card == Card::im) {
                if (!card.imRows.empty())
                    settings.send(L"imFocusWindow", card.imRows.front().id);
                else
                    settings.send(L"settings");
                break;
            }
            if (settings.tier != 0 || card.clickAnywhere || card.mini ||
                (xpos >= 10 && xpos <= 40 && ypos >= 6 && ypos <= 36))
                action(1);
            break;
        default:
            break;
        }
    }

    void position(bool recreate = true) {
        if (positioning || dragging) return;
        const auto& list = cachedDisplays();
        const auto& card = frame.activity;
        const auto plan = settings.multiMonitorPlan.load();
        const Display* screen = nullptr;
        const multi_monitor::MonitorIslandInstance* matchedInst = nullptr;
        if (plan && !list.empty()) {
            if (plan->mode == multi_monitor::MultiMonitorMode::FollowCursor) {
                POINT cursor{};
                if (GetCursorPos(&cursor)) {
                    HMONITOR cursorMon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
                    for (const auto& display : list) {
                        if (display.handle == cursorMon) {
                            screen = &display;
                            break;
                        }
                    }
                }
            } else if (plan->mode == multi_monitor::MultiMonitorMode::PrimaryOnly) {
                for (const auto& display : list) {
                    if (display.primary) {
                        screen = &display;
                        break;
                    }
                }
            } else if (plan->mode == multi_monitor::MultiMonitorMode::IndependentPerMonitor) {
                if (!plan->activeMonitorId.empty()) {
                    const std::wstring activeWide(plan->activeMonitorId.begin(), plan->activeMonitorId.end());
                    screen = resolveDisplay(list, activeWide);
                }
            }
        }
        if (!screen) {
            screen = resolveDisplay(list, card ? card->display : L"");
        }
        if (!screen) return;
        primaryDisplayId = screen->id;
        if (plan) {
            std::string screenIdUtf8;
            screenIdUtf8.reserve(screen->id.size());
            for (wchar_t ch : screen->id) {
                if (ch >= 0 && ch < 128) screenIdUtf8.push_back(static_cast<char>(ch));
            }
            matchedInst = plan->findInstance(screenIdUtf8);
        }
        // 通知弹窗恒定固定在屏幕顶部居中，绝不随侧边模式或顶边偏移漂移
        const bool isNotice = (card && card->card == Card::notice);
        double effCenter = isNotice ? 0.5 : (snapPreviewTop ? snapPreviewTopX : (card ? card->center : 0.5));
        if (!isNotice && !snapPreviewTop && matchedInst) {
            if (matchedInst->anchor == multi_monitor::IslandAnchor::TopLeft)
                effCenter = 0.18;
            else if (matchedInst->anchor == multi_monitor::IslandAnchor::TopRight)
                effCenter = 0.82;
        }
        bool useCustomX = !isNotice && (snapPreviewTop || (card && (card->floating || card->dragToSideDock)) ||
                                        (matchedInst && matchedInst->anchor != multi_monitor::IslandAnchor::TopCenter));
        auto bounds = placement(screen->area, screen->dpi, !isNotice && card && card->floating, effCenter,
                                isNotice ? 0. : (card ? card->topFraction : 0.), card ? card->gap : 3.);
        if (useCustomX && !(card && card->floating)) {
            int winW = bounds.right - bounds.left;
            int workW = screen->area.right - screen->area.left;
            int targetLeft = static_cast<int>(
                std::llround(screen->area.left + workW * clampBound(effCenter, 0.05, 0.95) - winW * 0.5));
            targetLeft = clampBound<int>(targetLeft, screen->area.left - winW / 3, screen->area.right - winW * 2 / 3);
            bounds.left = targetLeft;
            bounds.right = targetLeft + winW;
        }
        if (!isNotice && matchedInst && (matchedInst->offsetX != 0 || matchedInst->offsetY != 0)) {
            const double scale = screen->dpi / 96.0;
            const long dx = std::lround(matchedInst->offsetX * scale);
            const long dy = std::lround(matchedInst->offsetY * scale);
            OffsetRect(&bounds, static_cast<int>(dx), static_cast<int>(dy));
        }
        positioning = true;
        SetWindowPos(window, !card || card->topmost ? HWND_TOPMOST : HWND_NOTOPMOST, bounds.left, bounds.top,
                     bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOACTIVATE);
        positioning = false;
        auto resolution = GetDpiForWindow(window);
        reset |= recreate || resolution != dpi;
        dpi = resolution;
    }

    void refreshHighContrast() {
        const auto hc = accessible::refreshHighContrastCache();
        a11y::refreshSystemFocusRingStyle();
        frame.highContrast = hc.active;
        ++frame.highContrastEpoch;
        dirty = true;
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM key, LPARAM param) {
        auto host = reinterpret_cast<Host*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (host) {
            if (message == host->trayCreated) {
                if (host->icon.hWnd) {
                    const auto tip = i18n::tr("island.a11y.appTitle", L"点屿 · DotIsle");
                    wcsncpy_s(host->icon.szTip, ARRAYSIZE(host->icon.szTip), tip.c_str(), _TRUNCATE);
                    host->lastTrayLocaleGen = i18n::localeGeneration();
                    Shell_NotifyIconW(NIM_ADD, &host->icon);
                }
                // Explorer 重启后自动重挂任务栏宿主
                host->taskbar.clear();
                host->invalidateTaskbarCache();
                host->dirty = true;
            }
            switch (message) {
            case Settings::quickOpen:
                if (!host->settings.locked && !host->settings.fullscreen && !host->manual) {
                    const bool animOn = host->frame.activity ? host->frame.activity->animation : true;
                    const bool reduced = host->frame.activity ? host->frame.activity->persistent.reducedMotion : false;
                    host->quick.open(true, isSystemDarkTheme(), animOn, false, reduced);
                }
                return 0;
            case Settings::quickReady:
                host->quick.receive();
                return 0;
            case Settings::clipboardSummon:
                if (!host->settings.locked && !host->settings.fullscreen && !host->manual) {
                    host->opening = true;
                    host->activity = Clock::now();
                    host->clipboardInput.reset();
                    host->syncClipboardInputToFrame(true);
                    host->frame.clipboardScroll = 0;
                    host->frame.clipboardSelectedRow = 0;
                    host->enterClipboardSearch(true);
                }
                return 0;
            case Settings::clipboardWrite:
                host->handleClipboardWrite();
                return 0;
            case WM_CLIPBOARDUPDATE:
                host->tryCaptureClipboard(0);
                return 0;
            case WM_TIMER:
                if (key == kClipboardRetryTimerId) {
                    KillTimer(hwnd, kClipboardRetryTimerId);
                    host->tryCaptureClipboard(host->clipboardRetryAttempt);
                    return 0;
                }
                break;
            case WM_IME_STARTCOMPOSITION:
                if (host->frame.clipboardSearchActive && host->frame.activity &&
                    host->frame.activity->card == Card::clipboard) {
                    host->clipboardImeComposing = true;
                    host->updateClipboardImePosition();
                    return 0;
                }
                break;
            case WM_IME_COMPOSITION:
                if (host->frame.clipboardSearchActive && host->frame.activity &&
                    host->frame.activity->card == Card::clipboard) {
                    if (HIMC imc = ImmGetContext(hwnd)) {
                        bool textChanged = false;
                        if (param & GCS_RESULTSTR) {
                            const LONG bytes = ImmGetCompositionStringW(imc, GCS_RESULTSTR, nullptr, 0);
                            if (bytes > 0) {
                                std::wstring committed(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                                ImmGetCompositionStringW(imc, GCS_RESULTSTR, committed.data(),
                                                         static_cast<DWORD>(bytes));
                                textChanged = host->clipboardInput.commitComposition(committed) || textChanged;
                            }
                        }
                        if (param & GCS_COMPSTR) {
                            const LONG bytes = ImmGetCompositionStringW(imc, GCS_COMPSTR, nullptr, 0);
                            if (bytes > 0) {
                                std::wstring comp(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                                ImmGetCompositionStringW(imc, GCS_COMPSTR, comp.data(), static_cast<DWORD>(bytes));
                                host->clipboardInput.setComposition(comp);
                            } else {
                                host->clipboardInput.clearComposition();
                            }
                        }
                        ImmReleaseContext(hwnd, imc);
                        host->syncClipboardInputToFrame(textChanged);
                        host->updateClipboardImePosition();
                    }
                    return 0;
                }
                break;
            case WM_IME_ENDCOMPOSITION:
                if (host->frame.clipboardSearchActive && host->frame.activity &&
                    host->frame.activity->card == Card::clipboard) {
                    host->clipboardImeComposing = false;
                    host->clipboardInput.clearComposition();
                    host->syncClipboardInputToFrame(false);
                    return 0;
                }
                break;
            case WM_CHAR:
                if (host->frame.clipboardSearchActive) {
                    host->handleClipboardChar(key);
                    return 0;
                }
                break;
            case WM_KEYDOWN:
                if (host->frame.clipboardSearchActive) {
                    host->handleClipboardKeyDown(key);
                    return 0;
                }
                if (key == VK_ESCAPE && host->frame.activity && host->frame.activity->card == Card::notice) {
                    host->settings.send(L"dismissNotice");
                    if (host->keyboardFocused) host->handleSurfaceKeyDown(host->uia, hwnd, host->keyboardFocused, key);
                    return 0;
                }
                if (host->handleSurfaceKeyDown(host->uia, hwnd, host->keyboardFocused, key)) return 0;
                break;
            case WM_KILLFOCUS:
                if (host->frame.clipboardSearchActive) host->exitClipboardSearch(false, false);
                host->alertFocused = false;
                host->handleSurfaceKillFocus(host->uia, hwnd, host->keyboardFocused, reinterpret_cast<HWND>(key));
                return 0;
            case WM_ACTIVATE:
                if (LOWORD(key) == WA_INACTIVE && host->frame.clipboardSearchActive) {
                    host->exitClipboardSearch(false, false);
                }
                return 0;
            case Settings::previewMessage:
                host->preview();
                return 0;
            case Settings::renderReset:
                host->recoverRenderer(L"manual", true);
                return 0;
            case WM_POWERBROADCAST: {
                const auto action = classifyPowerBroadcast(static_cast<std::uint32_t>(key));
                if (action == PowerBroadcastAction::Suspend) {
                    host->renderer.SuspendRenderer();
                    host->taskbar.renderer.SuspendRenderer();
                    host->sideDock.renderer.SuspendRenderer();
                    host->bottom.clear();
                    host->secondaryIslands.clear();
                } else if (action == PowerBroadcastAction::Resume) {
                    host->invalidateDisplays();
                    host->invalidateTaskbarCache();
                    host->invalidateDwmFrameInterval();
                    host->shellProbeRequested = true;
                    host->settings.send(L"devicesReset");
                    host->recoverRenderer(L"power_resume", true);
                }
                return TRUE;
            }
            case Settings::deviceChanged:
            case WM_DEVICECHANGE:
                if (message == Settings::deviceChanged || key == DBT_DEVICEARRIVAL || key == DBT_DEVICEREMOVECOMPLETE ||
                    key == DBT_DEVNODES_CHANGED)
                    host->settings.send(L"devicesChanged");
                return TRUE;
            case Settings::changed:
                host->refreshActivity(key != 0);
                return 0;
            case WM_WTSSESSION_CHANGE: {
                const auto action = classifyWtsSessionChange(static_cast<std::uint32_t>(key));
                if (action == WtsSessionAction::Lock) {
                    host->settings.locked = true;
                    host->settings.send(L"lock");
                    host->shellProbeRequested = true;
                    host->syncLocationHook();
                    host->syncRawKeyboardSubscription();
                } else if (action == WtsSessionAction::Unlock) {
                    host->settings.locked = false;
                    host->settings.send(L"unlock");
                    host->shellProbeRequested = true;
                    host->invalidateDisplays();
                    host->invalidateTaskbarCache();
                    host->invalidateDwmFrameInterval();
                    host->recoverRenderer(L"session_unlock", true);
                    host->syncLocationHook();
                    host->syncRawKeyboardSubscription();
                } else if (action == WtsSessionAction::Disconnect) {
                    host->shellProbeRequested = true;
                    host->renderer.SuspendRenderer();
                    host->taskbar.renderer.SuspendRenderer();
                    host->sideDock.renderer.SuspendRenderer();
                    host->bottom.clear();
                    host->secondaryIslands.clear();
                } else if (action == WtsSessionAction::Connect) {
                    host->shellProbeRequested = true;
                    host->invalidateDisplays();
                    host->invalidateTaskbarCache();
                    host->invalidateDwmFrameInterval();
                    host->recoverRenderer(key == WTS_REMOTE_CONNECT ? L"remote_connect" : L"console_connect", true);
                    host->syncLocationHook();
                    host->syncRawKeyboardSubscription();
                }
                return 0;
            }
            case WM_INPUT: {
                RAWINPUT raw{};
                UINT size = sizeof(raw);
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(param), RID_INPUT, &raw, &size,
                                    sizeof(RAWINPUTHEADER)) != static_cast<UINT>(-1) &&
                    raw.header.dwType == RIM_TYPEKEYBOARD) {
                    const USHORT vk = raw.data.keyboard.VKey;
                    if (vk == VK_CAPITAL || vk == VK_NUMLOCK) {
                        host->syncLockKeyState();
                    }
                }
                break;
            }
            case WM_DWMCOMPOSITIONCHANGED:
                host->invalidateDwmFrameInterval();
                break;
            case WM_SETCURSOR:
                if (LOWORD(param) == HTCLIENT) {
                    const auto cursorKind =
                        island_interaction::resolveIslandCursor(host->isInteractiveCursorPoint(hwnd));
                    SetCursor(LoadCursorW(
                        nullptr, cursorKind == island_interaction::IslandCursorKind::Hand ? IDC_HAND : IDC_ARROW));
                    return TRUE;
                }
                break;
            case trayMessage:
                if (param == WM_RBUTTONUP) host->trayMenu();
                if (param == WM_LBUTTONUP) host->settings.send(L"settings");
                return 0;
            case Media::changed:
                host->refreshMedia();
                return 0;
            case WM_CLOSE:
                host->closing = true;
                return 0;
            case WM_DPICHANGED:
                host->invalidateDisplays();
                host->invalidateTaskbarCache();
                host->invalidateDwmFrameInterval();
                host->shellProbeRequested = true;
                host->recoverRenderer(L"dpi_change");
                host->dirty = true;
                if (host->dragging) {
                    auto rect = reinterpret_cast<RECT*>(param);
                    host->grab.x = MulDiv(host->grab.x, LOWORD(key), host->dpi);
                    host->grab.y = MulDiv(host->grab.y, LOWORD(key), host->dpi);
                    host->dpi = LOWORD(key);
                    host->reset = true;
                    SetWindowPos(hwnd, nullptr, rect->left, rect->top, rect->right - rect->left,
                                 rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
                } else
                    host->position();
                host->settings.send(L"displays");
                return 0;
            case WM_DISPLAYCHANGE:
                host->invalidateDisplays();
                host->invalidateTaskbarCache();
                host->invalidateDwmFrameInterval();
                host->shellProbeRequested = true;
                host->recoverRenderer(L"display_change");
                host->dirty = true;
                host->position();
                host->settings.send(L"displays");
                break;
            case textScaleChanged:
                host->textScale = host->textScaleSub.current();
                host->frame.textScale = host->textScale;
                host->dirty = true;
                return 0;
            case WM_SETTINGCHANGE:
                a11y::refreshSystemClientAreaAnimation();
                host->invalidateTaskbarCache();
                host->invalidateDwmFrameInterval();
                host->shellProbeRequested = true;
                host->textScale = host->textScaleSub.current();
                host->frame.textScale = host->textScale;
                if (key == SPI_SETWORKAREA) {
                    host->invalidateDisplays();
                    host->position();
                    host->settings.send(L"displays");
                }
                host->refreshHighContrast();
                host->settings.send(L"refresh");
                if (host->settings.wake) SetEvent(host->settings.wake.get());
                host->dirty = true;
                break;
            case WM_SYSCOLORCHANGE:
                host->refreshHighContrast();
                break;
            case WM_GETOBJECT: {
                if (static_cast<long>(param) == UiaRootObjectId) {
                    host->syncMainA11y(true);
                }
                LRESULT uiaRes = 0;
                if (host->uia.handleGetObject(hwnd, key, param, uiaRes)) return uiaRes;
                break;
            }
            case WM_HOTKEY:
                host->action(static_cast<int>(key));
                return 0;
            case WM_MOUSEACTIVATE:
                return (host->keyboardFocused || host->frame.clipboardSearchActive) ? MA_ACTIVATE : MA_NOACTIVATE;
            case WM_SETFOCUS:
                host->alertFocused = true;
                if (!host->frame.clipboardSearchActive) {
                    host->keyboardFocused = true;
                    host->syncMainA11y(true);
                    host->uia.state().enterFocusMode();
                    host->uia.notifyFocusChanged();
                }
                host->dirty = true;
                return 0;
            case WM_DESTROY:
                host->uia.disconnect();
                return 0;
            case WM_NCHITTEST: {
                // 常驻长条里的“仅展示”格（display_only）对鼠标真正穿透，不拦截下方窗口的点击。
                if (host->settings.tier == 0 && !host->dragging &&
                    host->frame.persistentShape == persistent::Shape::TierS_Strip) {
                    const auto& card = *host->frame.activity;
                    if (!host->frame.pillBarLayout.groups.empty()) {
                        if (card.persistent.globalClickThrough) return HTTRANSPARENT;
                        break;
                    }
                    if (!host->frame.stripTiles.empty()) {
                        POINT pt{GET_X_LPARAM(param), GET_Y_LPARAM(param)};
                        if (ScreenToClient(hwnd, &pt)) {
                            const float scale = host->dpi / 96.f;
                            const float xpos = pt.x / scale - (canvasWidth - host->frame.width) / 2.f;
                            const float ypos = pt.y / scale - top;
                            for (const auto& tile : host->frame.stripTiles) {
                                if (xpos >= tile.x - 4.f && xpos <= tile.x + tile.width + 4.f && ypos >= 0.f &&
                                    ypos <= host->frame.height) {
                                    if (!tile.isOverflow && persistent::isTileClickThrough(
                                                                tile.interactMode, card.persistent.globalClickThrough))
                                        return HTTRANSPARENT;
                                    break;
                                }
                            }
                        }
                    }
                }
                break;
            }
            case WM_MOUSEWHEEL:
                host->scroll(GET_WHEEL_DELTA_WPARAM(key));
                return 0;
            case WM_RBUTTONUP:
                if (host->frame.activity && host->frame.activity->card == Card::shelf && host->settings.tier == 2) {
                    POINT pt{GET_X_LPARAM(param), GET_Y_LPARAM(param)};
                    const float scale = host->dpi / 96.f;
                    const float xpos = pt.x / scale - (canvasWidth - host->frame.width) / 2.f;
                    const float ypos = pt.y / scale - host->frame.posY;
                    int chipIdx = host->hitShelfChip(*host->frame.activity, xpos, ypos);
                    ClientToScreen(hwnd, &pt);
                    host->showShelfMenu(pt, chipIdx);
                    return 0;
                }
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
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_MOUSEMOVE:
                host->pointer(message, param);
                return 0;
            case WM_MOUSELEAVE:
                host->frame.hover = Control::none;
                host->frame.hasCursor = false;
                host->frame.todoHoverRow = -1;
                host->frame.shelfHoverChip = -1;
                host->frame.inboxHoverRow = -1;
                host->frame.inboxHoverDismiss = false;
                host->frame.aiSessionHoverRow = -1;
                host->frame.aiSessionHoverAction = ActivityLayout::AiSessionRowAction::none;
                host->frame.imHoverRow = -1;
                host->frame.imHoverAction = ActivityLayout::ImRowAction::none;
                host->frame.clipboardHoverRow = -1;
                host->frame.clipboardHoverAction = Control::none;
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
                if (host->dragging) {
                    host->dragging = false;
                    host->position(false);
                }
                host->snapPreviewEdge = 0;
                host->pendingMove = false;
                host->pressedPillAction = persistent::PillActionKind::None;
                host->shelfDragOutPending = false;
                host->pressedShelfChip = -1;
                host->pressedShelfRemove = false;
                host->pressedInboxRow = -1;
                host->pressedInboxDismiss = false;
                host->pressedAiSessionRow = -1;
                host->pressedAiSessionAction = ActivityLayout::AiSessionRowAction::none;
                host->pressedImRow = -1;
                host->pressedImAction = ActivityLayout::ImRowAction::none;
                host->pressedClipRow = -1;
                host->pressedClipAction = Control::none;
                host->pressedStripTile.clear();
                host->pressedStripExpandable = false;
                host->pressedPluginAction.clear();
                host->pressedActionMenu = false;
                host->frame.pressed = Control::none;
                host->dirty = true;
                return 0;
            }
        }
        return DefWindowProcW(hwnd, message, key, param);
    }

    void updateInputRegion(bool moving) {
        const auto& card = *frame.activity;
        const bool needGlowPad = !frame.hiddenStrip && !hiddenMini && frame.height >= 36.f &&
                                 (card.musicGlow || card.timerGlow || card.updateGlow);
        const float scale = dpi / 96.f;
        const int guard = needGlowPad ? static_cast<int>(std::ceil(14.f * scale)) : 2;
        regionGlow = needGlowPad;
        if (frame.hiddenStrip && !frame.morphActive) {
            const Box stripHit =
                inflateEdgeHitBox(Box{(canvasWidth - 72.f) * 0.5f, std::max(0.f, frame.posY - 3.f), 72.f, 13.f},
                                  canvasWidth, canvasHeight);
            WindowRegionKey key{};
            key.valid = true;
            key.l1 = static_cast<int>(std::floor(stripHit.left * scale)) - guard;
            key.r1 = static_cast<int>(std::ceil((stripHit.left + stripHit.width) * scale)) + guard;
            key.t1 = static_cast<int>(std::floor(stripHit.top * scale)) - guard;
            key.b1 = static_cast<int>(std::ceil((stripHit.top + stripHit.height) * scale)) + guard;
            key.d1 = 8;
            applyWindowRegion(window, key, regionCache);
            morphing = false;
            regionDual = false;
            regionStrip = true;
            regionW = stripHit.width;
            regionH = stripHit.height;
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
        const Box hitBox =
            inflateEdgeHitBox(Box{(canvasWidth - span) * 0.5f, yOrigin, span, depth}, canvasWidth, canvasHeight);
        WindowRegionKey key{};
        key.valid = true;
        key.l1 = static_cast<int>(std::floor(hitBox.left * scale)) - guard;
        key.r1 = static_cast<int>(std::ceil((hitBox.left + hitBox.width) * scale)) + guard;
        key.t1 = static_cast<int>(std::floor(hitBox.top * scale)) - guard;
        key.b1 = static_cast<int>(std::ceil((hitBox.top + hitBox.height) * scale)) + guard;
        key.d1 = std::lround(corner * 2 * scale) + 2 * guard;
        if (!frame.topSnapPreview && frame.dual && frame.height >= 33.f && frame.height <= 44.f) {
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
        refreshHighContrast();
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = procedure;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"DotIsle.Core.Poc";
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            throw HRESULT_FROM_WIN32(GetLastError());
        const auto appTitle = i18n::tr("island.a11y.appTitle", L"点屿 · DotIsle");
        window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                 wc.lpszClassName, appTitle.c_str(), WS_POPUP, 0, 0, static_cast<int>(canvasWidth),
                                 static_cast<int>(canvasHeight), nullptr, nullptr, wc.hInstance, nullptr);
        if (!window) throw HRESULT_FROM_WIN32(GetLastError());
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        {
            dnd::FileDropCallbacks cb;
            cb.onDragEnter = [this](POINTL, DWORD keyState, DWORD allowed) -> DWORD {
                shelfPreDragTier = settings.tier.load();
                frame.shelfDragHover = true;
                opening = true;
                activity = Clock::now();
                settings.tier = 2;
                settings.send(L"shelfDragEnter");
                dirty = true;
                return shelf::resolveDropEffect(
                    shelf::modeFromString(frame.activity ? frame.activity->shelfMode : L"copy"), keyState, allowed);
            };
            cb.onDragOver = [this](POINTL, DWORD keyState, DWORD allowed) -> DWORD {
                frame.shelfDragHover = true;
                return shelf::resolveDropEffect(
                    shelf::modeFromString(frame.activity ? frame.activity->shelfMode : L"copy"), keyState, allowed);
            };
            cb.onDragLeave = [this]() {
                frame.shelfDragHover = false;
                if (!frame.activity || frame.activity->shelfRows.empty()) {
                    settings.tier = shelfPreDragTier;
                    opening = (shelfPreDragTier == 2);
                }
                settings.send(L"shelfDragLeave");
                dirty = true;
            };
            cb.onDrop = [this](std::vector<std::wstring> paths, DWORD, DWORD) {
                frame.shelfDragHover = false;
                opening = true;
                activity = Clock::now();
                settings.tier = 2;
                settings.sendPaths(L"shelfDropPaths", std::move(paths));
                dirty = true;
            };
            dropRegistered = SUCCEEDED(dnd::registerFileDropTarget(window, std::move(cb)));
        }
        textScale = textScaleSub.start(window, textScaleChanged);
        frame.textScale = textScale;
        position();
        if (!settings.start(window, standalone)) {
            closing = true;
            return;
        }
        refreshActivity(false);
        {
            startup::LaunchContext launchCtx{};
            launchCtx.standalone = standalone;
            launchCtx.isTestPipe = settings.name.starts_with(L"LyricIsland.Settings.test.");
            launchCtx.skipEnvSet = environment(L"DOTISLE_SKIP_STARTUP") == L"1";
            int argc = 0;
            std::unique_ptr<LPWSTR, decltype(&LocalFree)> argv(CommandLineToArgvW(GetCommandLineW(), &argc), LocalFree);
            for (int i = 1; argv && i < argc; ++i) {
                const std::wstring_view opt(argv.get()[i]);
                if (opt == L"--warm") launchCtx.warmLaunch = true;
                if (opt == L"--module-check") launchCtx.moduleCheck = true;
            }
            const bool motionHint = frame.activity ? frame.activity->animation : true;
            startupSignature.tryStart(settings.data, launchCtx, motionHint);
        }
        WTSRegisterSessionNotification(window, NOTIFY_FOR_THIS_SESSION);
        eventHookHost = this;
        {
            constexpr DWORD hookFlags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
            foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, winEventProc, 0,
                                             0, hookFlags);
            moveSizeHook = SetWinEventHook(EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND, nullptr, winEventProc, 0,
                                           0, hookFlags);
        }
        syncLocationHook();
        if (!settings.name.starts_with(L"LyricIsland.Settings.test.")) {
            clipboardListenerActive = (AddClipboardFormatListener(window) != FALSE);
        }
        syncRawKeyboardSubscription();
        if (!settings.name.starts_with(L"LyricIsland.Settings.test.")) {
            icon.cbSize = sizeof(icon);
            icon.uID = 1;
            icon.hWnd = window;
            icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
            icon.uCallbackMessage = trayMessage;
            wchar_t path[32768]{};
            GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
            auto image = std::filesystem::path(path).parent_path() / L"Assets" / L"DotIsle-Tray.ico";
            trayIcon.reset(static_cast<HICON>(
                LoadImageW(nullptr, image.c_str(), IMAGE_ICON, 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE)));
            icon.hIcon = trayIcon ? trayIcon.get() : LoadIconW(nullptr, IDI_APPLICATION);
            const auto tip = i18n::tr("island.a11y.appTitle", L"点屿 · DotIsle");
            wcsncpy_s(icon.szTip, ARRAYSIZE(icon.szTip), tip.c_str(), _TRUNCATE);
            lastTrayLocaleGen = i18n::localeGeneration();
            Shell_NotifyIconW(NIM_ADD, &icon);
        }
        frame.live = settings.live.load();
        if (frame.live) {
            frame.playing = false;
            frame.progress = frame.duration = 0;
            media->start(window, settings);
        }
        if (!settings.name.starts_with(L"LyricIsland.Settings.test.")) {
            focusHotkeyRegistered = RegisterHotKey(window, a11y::kFocusCycleHotkeyId,
                                                   MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'I') != FALSE;
        }
        uia.attach(window);
        bindA11yCallbacks(uia, window, keyboardFocused);
        std::printf("pipe=%ls %s\n", settings.name.c_str(), media ? "live media" : "demo");
        std::fflush(stdout);
    }

    bool dispatchAiSessionBottom(const Activity& card, Control hit) {
        if (card.card != Card::aiSession) return false;
        const auto target = resolveAiSessionBottomTarget(card);
        if (target.mode == AiSessionBottomMode::approval) {
            if (hit == Control::primary) {
                settings.send(L"aiSessionApprove", target.approvalSessionId);
                return true;
            }
            if (hit == Control::auxiliary) {
                settings.send(L"aiSessionReject", target.approvalSessionId);
                return true;
            }
            if (hit == Control::settings) {
                if (!target.focusSessionId.empty())
                    settings.send(L"aiSessionFocus", target.focusSessionId);
                else
                    settings.send(L"settings");
                return true;
            }
        } else if (target.mode == AiSessionBottomMode::focus) {
            if (hit == Control::primary) {
                settings.send(L"aiSessionFocus", target.focusSessionId);
                return true;
            }
            if (hit == Control::auxiliary) {
                settings.send(L"aiSessionAckAll");
                return true;
            }
        } else {
            if (hit == Control::primary) {
                settings.send(L"aiSessionAckAll");
                return true;
            }
            if (hit == Control::auxiliary) {
                settings.send(L"aiSessionRefresh");
                return true;
            }
        }
        return false;
    }

    ~Host() {
        uia.disconnect();
        if (foregroundHook) {
            UnhookWinEvent(foregroundHook);
            foregroundHook = nullptr;
        }
        if (moveSizeHook) {
            UnhookWinEvent(moveSizeHook);
            moveSizeHook = nullptr;
        }
        unhookLocationHook();
        if (eventHookHost == this) eventHookHost = nullptr;
        if (rawKeyboardRegistered) {
            RAWINPUTDEVICE rid{};
            rid.usUsagePage = 0x01;
            rid.usUsage = 0x06;
            rid.dwFlags = RIDEV_REMOVE;
            rid.hwndTarget = nullptr;
            RegisterRawInputDevices(&rid, 1, sizeof(rid));
            rawKeyboardRegistered = false;
        }
        if (window && focusHotkeyRegistered) {
            UnregisterHotKey(window, a11y::kFocusCycleHotkeyId);
            focusHotkeyRegistered = false;
        }
        textScaleSub.stop();
        if (window) ShowWindow(window, SW_HIDE);
        if (icon.hWnd) {
            Shell_NotifyIconW(NIM_DELETE, &icon);
            icon.hWnd = nullptr;
        }
        quick.close();
        startupSignature.destroy();
        bottom.clear();
        secondaryIslands.clear();
        taskbar.clear(true);
        sideDock.clear(true);
        if (settings.worker.joinable()) {
            SetEvent(settings.stop.get());
            settings.worker.join();
        }
        media.reset();
        renderer.SuspendRenderer();
        if (window) {
            if (dropRegistered) {
                dnd::revokeFileDropTarget(window);
                dropRegistered = false;
            }
            if (clipboardListenerActive) {
                RemoveClipboardFormatListener(window);
                clipboardListenerActive = false;
            }
            KillTimer(window, kClipboardRetryTimerId);
            trayIcon.reset();
            WTSUnRegisterSessionNotification(window);
            DestroyWindow(window);
            UnregisterClassW(L"DotIsle.Core.Poc", GetModuleHandleW(nullptr));
        }
    }

    void loop() {
        UniqueHandle timer(
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS));
        if (!timer) timer.reset(CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS));
        if (!timer) throw HRESULT_FROM_WIN32(GetLastError());
        auto last = Clock::now(), sample = last, next = last;
        auto tbNext = last, sdNext = last, tbLast = last, sdLast = last;
        auto sigNext = last;
        float cpu = 0, total = 0;
        unsigned frames = 0;
        bool animate = true;
        bool tbAnimate = false, sdAnimate = false;
        bool lastSidePreviewActive = false, lastSideStripMode = false;
        int lastSnapPreviewEdge = 0;
        double lastSnapPreviewYRatio = 0.45;
        bool mediaPaused = false;
        bool timerArmed = false;
        shellProbeRequested = true;
        invalidateDwmFrameInterval();
        renderRetry = Clock::time_point{};
        ensureRenderLogPath();
        a11y::refreshSystemClientAreaAnimation();
        while (!closing) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) closing = true;
                if (quick.translate(message)) continue;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (closing) break;
            if (pendingMove) {
                pendingMove = false;
                SetWindowPos(window, nullptr, pendingPos.x, pendingPos.y, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
            }
            auto now = Clock::now();
            const auto dwmFrameInterval = activeFrameInterval();
            if (startupSignature.active() && now >= sigNext) {
                startupSignature.tickAndRender();
                sigNext = now + dwmFrameInterval;
            }
            const auto& pcfgNow = frame.activity->persistent;
            if (hoverEntering &&
                now - hoverEnterAt >= std::chrono::milliseconds(std::clamp(pcfgNow.hoverExpandDelayMs, 150, 600))) {
                hoverEntering = false;
                if (frame.hover == Control::surface && settings.tier == 0) {
                    if (frame.persistentShape == persistent::Shape::TierS_Strip) {
                        if (frame.stripHoverTile >= 0 &&
                            static_cast<size_t>(frame.stripHoverTile) < frame.stripTiles.size()) {
                            const auto& tile = frame.stripTiles[static_cast<size_t>(frame.stripHoverTile)];
                            if (tile.interactMode == persistent::InteractMode::Expandable &&
                                !frame.activity->persistent.globalClickThrough) {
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
            if (hoverLeaving &&
                now - hoverLeaveAt >= std::chrono::milliseconds(std::clamp(pcfgNow.collapseDelayMs, 200, 1500))) {
                // §5.3 防误收「左右三角保持区」二次校验
                POINT cur{};
                GetCursorPos(&cur);
                ScreenToClient(window, &cur);
                const float sc = dpi / 96.f;
                const persistent::RectF sRect{(canvasWidth - 250.f) * 0.5f, top, (canvasWidth + 250.f) * 0.5f,
                                              top + 42.f};
                const persistent::RectF mRect{(canvasWidth - 404.f) * 0.5f, top, (canvasWidth + 404.f) * 0.5f,
                                              top + 168.f};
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
                        if (frame.activity && frame.activity->card == Card::clipboard) settings.send(L"refresh");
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
            const bool shellProbeTick = std::exchange(shellProbeRequested, false) || reset;
            if (shellProbeTick) {
                HMONITOR fsMon = detectFullscreenMonitor(window);
                HMONITOR primaryMon = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
                bool full = (fsMon != nullptr && primaryMon != nullptr && fsMon == primaryMon);
                const bool fsMonChanged = (settings.fullscreenMonitor.exchange(fsMon) != fsMon);
                const bool primaryFsChanged = (settings.fullscreen.exchange(full) != full);
                if (primaryFsChanged) {
                    std::fprintf(stderr, "Fullscreen: %d\n", static_cast<int>(full));
                    syncRawKeyboardSubscription();
                    settings.send(L"refresh");
                }
                if (fsMonChanged) {
                    settings.send(L"displays");
                }
                if (primaryFsChanged || fsMonChanged) {
                    SetEvent(settings.wake.get());
                }
                syncLockKeyState();
            }
            frame.tickMix = frame.previousClock.empty() ? 1.f : std::min(1.f, elapsed(clockTick) / .21f);
            const bool ticking = frame.tickMix < 1.f;
            if (!ticking) frame.previousClock.clear();
            auto snapshot = frame.activity;
            const auto& card = *snapshot;
            const bool isSideMode = (card.dockMode == L"Side" && card.dragToSideDock && !card.floating);
            bool stripMode = !card.enabled && !card.taskbar.enabled && !isSideMode && card.hiddenDisplay == L"Strip" &&
                             !manual && !(settings.fullscreen && card.hideFullscreen) && !settings.locked;
            bool sideStripMode = !card.enabled && !card.taskbar.enabled && isSideMode &&
                                 card.hiddenDisplay == L"Strip" && !manual &&
                                 !(settings.fullscreen && card.hideFullscreen) && !settings.locked;
            if (!stripMode) {
                edgeRevealed = edgeEntering = edgeLeaving = false;
            }
            hiddenMini = false;
            const bool primaryFullscreenSuspended = settings.fullscreen.load() && card.hideFullscreen;
            const bool globalSuspended = manual || settings.locked || (!card.enabled && !stripMode && !sideStripMode);
            bool suspended = globalSuspended || primaryFullscreenSuspended;
            frame.hiddenStrip = stripMode && !edgeRevealed;
            if (manual || settings.fullscreen || settings.locked) quick.close();
            const a11y::TimingConfig alertTiming{
                .autoDismiss = settings.alertAutoDismiss.load(std::memory_order_acquire),
                .multiplier = settings.alertTimingMultiplier.load(std::memory_order_acquire),
            };
            if (reset || suspended || settings.fullscreen || !settings.osdEnabled)
                bottom.clear();
            else {
                try {
                    bottom.update(window, dpi, settings.bottom.load(), renderer, alertTiming);
                } catch (...) {
                    bottom.clear();
                }
            }
            bool bottomShown = bottom.window && IsWindowVisible(bottom.window);
            if (settings.bottomVisible.exchange(bottomShown) != bottomShown) SetEvent(settings.wake.get());
            {
                const bool mainAlertActive = (card.card == Card::notice) || !card.extensionFeedback.empty();
                const bool mainAlertPaused = mainAlertActive && (frame.hasCursor || frame.hover != Control::none ||
                                                                 alertFocused || GetFocus() == window);
                const bool pauseAlerts = mainAlertPaused || (bottomShown && bottom.hovered);
                if (settings.alertPaused.exchange(pauseAlerts, std::memory_order_acq_rel) != pauseAlerts &&
                    settings.wake) {
                    SetEvent(settings.wake.get());
                }
            }

            // 任务栏/侧边/顶部共享实时音乐进度与逐字 wordFraction（避免主岛隐藏时进度条卡死）
            syncProgress();

            // 任务栏悬停展开（150ms 停留防误触）与离开收起（380ms 自动归零）
            const auto tbHoverAction =
                taskbar.poll(now, taskbar.hovered, settings.tier.load(), card.taskbar.expandTrigger,
                             taskbar.pressed != Control::none, taskbar.keyboardFocused);
            if (tbHoverAction == TaskbarHoverAction::Expand) {
                settings.tier = 2;
                activity = now;
                dirty = true;
            } else if (tbHoverAction == TaskbarHoverAction::Collapse) {
                settings.tier = 0;
                activity = now;
                dirty = true;
                if (card.card == Card::clipboard) settings.send(L"refresh");
            }

            // 统一可见性策略输入（Top / SideDock / Taskbar / 副屏共享同一真相）
            SurfaceVisibilityInputs visIn{};
            visIn.card = card.card;
            visIn.cardId = card.id;
            visIn.tier = settings.tier.load();
            visIn.keepVisible = card.keepVisible;
            visIn.persistentMode = card.persistent.mode;
            visIn.hidePaused = card.hidePaused;
            visIn.hasMediaService = static_cast<bool>(media);
            visIn.liveReady = frame.live && frame.live->ready;
            visIn.liveHasTrack = frame.live && !frame.live->key.empty();
            visIn.playing = frame.playing;
            visIn.idlePhase = card.idleState.phase;
            visIn.idleActiveSource = card.idleState.activeSource;
            visIn.idleHideCapsule = card.idleState.hideCapsule;
            visIn.taskbarEnabled = card.taskbar.enabled;
            visIn.taskbarAlwaysShow = card.taskbar.alwaysShow;
            visIn.sideDockActive = (card.dockMode == L"Side" && card.dragToSideDock && !card.floating);
            visIn.sideStripMode = sideStripMode;
            visIn.snapPreviewTop = snapPreviewTop;
            visIn.suspended = globalSuspended;
            visIn.primaryFullscreenSuspended = primaryFullscreenSuspended;
            visIn.reset = reset;

            const auto tbPreVis = evaluateSurfaceVisibility(visIn);

            // 任务栏模式独立窗口与固定上限画布（720×260 DIP）生命周期管理（事务化切换 + 防首帧闪烁）
            bool taskbarActive = card.taskbar.enabled && !suspended && !reset;
            bool tbSuppressed = false;
            bool tbSpaceHidden = false;
            bool tbRendered = false;
            if (taskbarActive) {
                const auto& list = cachedDisplays();
                if (auto screen = resolveDisplay(list, card.display)) {
                    const bool needTaskbarProbe = taskbarProbeCache.shouldRunProbe(shellProbeTick, screen->handle);
                    if (taskbarProbeCache.refreshIfNeeded(
                            shellProbeTick, screen->handle,
                            [this](HMONITOR mon) {
                                return probeTaskbarForMonitor(mon, taskbarSystemCache.centered(isTaskbarCentered));
                            },
                            [this](HMONITOR mon, const std::optional<TaskbarProbe>& probed) {
                                return shouldSuppressTaskbar(mon, probed, taskbar.window);
                            })) {
                        dirty = true;
                        taskbarSpaceHidden = false;
                    }
                    tbSuppressed = taskbarProbeCache.suppressed();
                    if (tbSuppressed || tbPreVis.tbQuiet) {
                        taskbar.clear();
                        taskbarSpaceHidden = false;
                    } else {
                        const bool tbExpanded = (settings.tier.load() != 0);
                        if (taskbar.expanded != tbExpanded) {
                            taskbar.expanded = tbExpanded;
                            dirty = true;
                        }
                        const bool tbVisibleNow =
                            taskbar.window && IsWindowVisible(taskbar.window) && taskbar.renderer.active();
                        const bool tbNeedRender =
                            FrameGate::shouldRender(tbVisibleNow || taskbarSpaceHidden, dirty, tbAnimate, now, tbNext);
                        if (tbNeedRender && canAttemptDockedRender(taskbar.renderBreaker, taskbar.renderRetry, now)) {
                            try {
                                if (taskbar.syncPlacement(*screen, card, taskbarProbeCache.probe())) {
                                    taskbarSpaceHidden = false;
                                    if (needTaskbarProbe && taskbar.probe &&
                                        isBehindTaskbar(taskbar.window, taskbar.probe->hwnd)) {
                                        SetWindowPos(taskbar.window, HWND_TOPMOST, 0, 0, 0, 0,
                                                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                                    }
                                    Frame tbFrame = frame;
                                    tbFrame.taskbar = true;
                                    tbFrame.taskbarLight = taskbarSystemCache.lightTheme(isSystemLightTaskbar);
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
                                    tbFrame.age = card.animation ? elapsed(activity) : 8.f;
                                    tbFrame.rippleAge =
                                        card.animation && card.card == Card::music ? elapsed(track) : 2.f;
                                    if (card.card == Card::notice) {
                                        // 顶部通知由主岛独立显示，任务栏微条显示音乐/常驻兜底
                                        auto fallback = std::make_shared<Activity>(card);
                                        fallback->card = Card::music;
                                        tbFrame.activity = fallback;
                                    }
                                    auto start = Clock::now();
                                    const float tbInterval = std::chrono::duration<float>(now - tbLast).count();
                                    syncTaskbarA11y(tbFrame);
                                    if (taskbar.renderer.draw(tbFrame)) {
                                        taskbar.renderBreaker.recordSuccess(now);
                                        tbRendered = true;
                                        tbLast = now;
                                        if (card.card != Card::notice) {
                                            cpu += elapsed(start) * 1000.f;
                                            total += tbInterval * 1000.f;
                                            ++frames;
                                            ++settings.frames;
                                            dirty = false;
                                        }
                                    }
                                } else {
                                    tbSpaceHidden = true;
                                    taskbarSpaceHidden = true;
                                }
                            } catch (HRESULT hr) {
                                taskbar.clear(true);
                                const auto failNow = Clock::now();
                                const std::string detail =
                                    std::format("taskbar HRESULT 0x{:08X}", static_cast<unsigned long>(hr));
                                const auto decision =
                                    recordDockedRenderFailure(taskbar.renderBreaker, taskbar.renderRetry, failNow,
                                                              detail, static_cast<std::uint32_t>(hr));
                                ensureRenderLogPath();
                                renderLog.append(std::format("{} ({}/{}, tripped={}, retryMs={})", detail,
                                                             decision.failures, RenderCircuitBreaker::kDefaultThreshold,
                                                             decision.tripped ? "true" : "false",
                                                             decision.retryDelay.count()));
                            } catch (const std::exception& ex) {
                                taskbar.clear(true);
                                const auto failNow = Clock::now();
                                const std::string detail = std::format("taskbar exception: {}", ex.what());
                                const auto decision = recordDockedRenderFailure(taskbar.renderBreaker,
                                                                                taskbar.renderRetry, failNow, detail);
                                ensureRenderLogPath();
                                renderLog.append(std::format("{} ({}/{}, tripped={}, retryMs={})", detail,
                                                             decision.failures, RenderCircuitBreaker::kDefaultThreshold,
                                                             decision.tripped ? "true" : "false",
                                                             decision.retryDelay.count()));
                            } catch (...) {
                                taskbar.clear(true);
                                const auto failNow = Clock::now();
                                const std::string detail = "taskbar unexpected render exception";
                                const auto decision = recordDockedRenderFailure(taskbar.renderBreaker,
                                                                                taskbar.renderRetry, failNow, detail);
                                ensureRenderLogPath();
                                renderLog.append(std::format("{} ({}/{}, tripped={}, retryMs={})", detail,
                                                             decision.failures, RenderCircuitBreaker::kDefaultThreshold,
                                                             decision.tripped ? "true" : "false",
                                                             decision.retryDelay.count()));
                            }
                        } else {
                            tbSpaceHidden = taskbarSpaceHidden;
                            if (needTaskbarProbe && tbVisibleNow && taskbar.probe &&
                                isBehindTaskbar(taskbar.window, taskbar.probe->hwnd)) {
                                SetWindowPos(taskbar.window, HWND_TOPMOST, 0, 0, 0, 0,
                                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                            }
                        }
                    }
                } else {
                    taskbar.clear();
                    taskbarProbeCache.reset();
                    taskbarSpaceHidden = false;
                }
            } else {
                taskbar.clear();
                taskbarProbeCache.reset();
                taskbarSpaceHidden = false;
            }
            bool tbShown = taskbar.window && IsWindowVisible(taskbar.window);
            if (settings.taskbarVisible.exchange(tbShown) != tbShown) SetEvent(settings.wake.get());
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
                if (!sideDock.hovered && settings.tier.load() != 0 && card.dockMode == L"Side") {
                    settings.tier = 0;
                    activity = now;
                    dirty = true;
                    if (card.card == Card::clipboard) settings.send(L"refresh");
                }
            }
            visIn.tier = settings.tier.load();
            visIn.taskbarShown = tbShown;
            visIn.taskbarSuppressed = tbSuppressed;
            visIn.taskbarSpaceHidden = tbSpaceHidden;
            auto preVis = evaluateSurfaceVisibility(visIn);
            // 唯一常驻真相：必须同时满足开启常驻开关且非 ActiveOnly 模式，顶部/侧边 100% 同步
            const bool residentEnabled = preVis.residentEnabled;
            const bool quiet = preVis.topQuiet;
            if (!quiet) missing = now;
            visIn.pauseGraceElapsed = (elapsed(missing) > 3.f);
            preVis = evaluateSurfaceVisibility(visIn);
            // 无播放会话（暂无播放）直接隐藏，暂停隐藏等待 3s（不再受后台周期刷新 activity 干扰导致反复闪现）
            const bool noTrackQuiet = preVis.noTrackQuiet;
            const bool islandQuietHidden = preVis.islandQuietHidden;

            const bool sidePreviewActive =
                (snapPreviewEdge != 0 && card.dragToSideDock && !card.floating && !suspended && !reset);
            // 侧边灵动岛严格遵守与顶部完全一致的显示/隐藏规则：
            // 1) 未开启常驻时，无歌/暂停立刻自动隐藏，绝不渲染灰色空封面占位条；
            // 2) 开启常驻时，复用顶部常驻用户启用的全部微件展示；
            // 3) 右键隐藏（!card.enabled）、全屏隐藏、锁屏隐藏与顶部完全一致。
            const bool sideModeActive = (visIn.sideDockActive && (card.enabled || sideStripMode) && !suspended &&
                                         !reset && (!islandQuietHidden || sideStripMode));
            visIn.sideModeActive = sideModeActive;
            const bool sideIdleHidden = evaluateSurfaceVisibility(visIn).sideIdleHidden;
            bool sideShown = false;
            bool sideMorphMoving = false;
            bool sdRendered = false;
            auto buildEffectivePersistent = [](const Activity& src) {
                auto cfg = src.persistent;
                for (auto& w : cfg.widgets) {
                    if (!w.enabled) continue;
                    if (w.id == L"mic" || w.id == L"pin")
                        w.enabled = false;
                    else if (w.id == L"weather" && src.residentWeatherTemp <= -900)
                        w.enabled = false;
                    else if (w.id == L"ai_quota" && src.residentQuotaPct < 0 && src.residentGauges.empty())
                        w.enabled = false;
                    else if (w.id == L"battery" && src.residentHostBattery < 0)
                        w.enabled = false;
                    else if (w.id == L"devices" && src.residentDeviceBattery < 0)
                        w.enabled = false;
                    else if (w.id == L"system_load" && src.residentCpu < 0 && src.residentMem < 0)
                        w.enabled = false;
                    else if (w.id == L"cpu" && src.residentCpu < 0)
                        w.enabled = false;
                    else if (w.id == L"gpu" && src.residentGpu < 0 && src.residentGpuVramGib < 0.0)
                        w.enabled = false;
                    else if (w.id == L"memory" && src.residentMem < 0)
                        w.enabled = false;
                    else if (w.id == L"network" && src.residentNetRxKbps < 0.0 && src.residentNetTxKbps < 0.0)
                        w.enabled = false;
                    else if (w.id == L"disk" && src.residentDiskReadKbps < 0.0 && src.residentDiskWriteKbps < 0.0)
                        w.enabled = false;
                }
                return cfg;
            };
            if (sidePreviewActive || (sideModeActive && !sideIdleHidden)) {
                const bool sdExpanded = !sidePreviewActive && !sideStripMode && (settings.tier.load() != 0);
                const bool sdStateChanged = (sidePreviewActive != lastSidePreviewActive) ||
                                            (sideStripMode != lastSideStripMode) || (sdExpanded != sideDock.expanded) ||
                                            (sidePreviewActive && (snapPreviewEdge != lastSnapPreviewEdge ||
                                                                   snapPreviewYRatio != lastSnapPreviewYRatio));
                lastSidePreviewActive = sidePreviewActive;
                lastSideStripMode = sideStripMode;
                lastSnapPreviewEdge = snapPreviewEdge;
                lastSnapPreviewYRatio = snapPreviewYRatio;
                const bool sideVisibleNow =
                    sideDock.window && IsWindowVisible(sideDock.window) && sideDock.renderer.active();
                const bool sdNeedRender =
                    FrameGate::shouldRender(sideVisibleNow, dirty || sdStateChanged, sdAnimate, now, sdNext);
                if (!sdNeedRender) {
                    sideShown = sideVisibleNow;
                    sideMorphMoving = sideDock.springGate.isMoving();
                } else {
                    const auto& list = cachedDisplays();
                    if (auto screen = resolveDisplay(list, card.display)) {
                        // 与顶部常驻 100% 一致：Card::clock（常驻卡）或无歌/停止/暂停音乐态，开启常驻立刻切回常驻微件视图，绝不落入播歌态画灰封面！
                        const bool sideMediaPlaying =
                            (card.card == Card::music && frame.playing && frame.live && !frame.live->key.empty());
                        const bool isIdle = !sideStripMode && residentEnabled &&
                                            (card.card == Card::clock ||
                                             (card.card == Card::music &&
                                              (!sideMediaPlaying || card.idleState.phase == idle::Phase::Idle)));
                        const bool noLyric = !sideStripMode && !isIdle && card.card == Card::music && frame.live &&
                                             frame.live->line.empty() && !frame.live->key.empty();

                        // 侧边常驻 100% 复用顶部常驻用户启用的微件列表与排序，没数据的自动跳过不占坑
                        const uint64_t curDisplayGen = displayCache.generation();
                        if (!sideDock.idleTilesCacheValid || sideDock.idleTilesCachedIsIdle != isIdle ||
                            sideDock.idleTilesActivityGen != activityGeneration ||
                            sideDock.idleTilesDisplayGen != curDisplayGen) {
                            std::vector<persistent::StripTile> sideIdleTiles;
                            int sideOverflow = 0;
                            float idleCapH = sidedock::kCapsuleHeightIdle;
                            if (isIdle) {
                                auto eff = buildEffectivePersistent(card);
                                MONITORINFO smi{sizeof(smi)};
                                RECT sWork = screen->area;
                                if (GetMonitorInfoW(screen->handle, &smi)) sWork = smi.rcWork;
                                const double sScale =
                                    std::max(1.0, static_cast<double>(screen->dpi ? screen->dpi : 96) / 96.0);
                                const float workHDp = static_cast<float>((sWork.bottom - sWork.top) / sScale);
                                const float maxSideH =
                                    std::min(sidedock::kCanvasHeight - 24.f, std::max(168.f, workHDp - 40.f));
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
                                    const float overflowNeed =
                                        hasMore ? (tileGap + sidedock::sideTileHeight(L"overflow")) : 0.f;
                                    if (!sideIdleTiles.empty() &&
                                        (curY + gap + th + overflowNeed + botPad > maxSideH)) {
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
                                idleCapH = clampBound(curY + botPad, 76.f, maxSideH);
                            }
                            sideDock.idleTiles = std::move(sideIdleTiles);
                            sideDock.cachedIdleOverflow = sideOverflow;
                            sideDock.cachedIdleCapH = idleCapH;
                            sideDock.idleTilesCacheValid = true;
                            sideDock.idleTilesCachedIsIdle = isIdle;
                            sideDock.idleTilesActivityGen = activityGeneration;
                            sideDock.idleTilesDisplayGen = curDisplayGen;
                        }

                        const float capW = isIdle ? sidedock::kCapsuleWidthIdle : sidedock::kCapsuleWidth;
                        float capH = sidePreviewActive ? sidedock::kCapsuleHeightMedia
                                                       : (isIdle ? sideDock.cachedIdleCapH
                                                                 : (noLyric ? sidedock::kCapsuleHeightInstrumental
                                                                            : sidedock::kCapsuleHeightMedia));
                        sideDock.expanded = sdExpanded;
                        double sdDt = std::clamp(std::chrono::duration<double>(now - sideDock.lastAnimTick).count(),
                                                 0.001, 0.033);
                        sideDock.lastAnimTick = now;

                        if (canAttemptDockedRender(sideDock.renderBreaker, sideDock.renderRetry, now)) {
                            try {
                                if (sideDock.syncPlacement(*screen, card, sidePreviewActive, snapPreviewEdge > 0,
                                                           snapPreviewYRatio, capH, capW)) {
                                    // 目标盒与圆角：正常竖胶囊 / 展开卡片 / 右键隐藏竖蓝条（6x72dp）三态统一四轴弹簧驱动
                                    Box targetBox = sideDock.place.capsule;
                                    double targetRad = sidedock::kInnerCornerRadius;
                                    if (sideStripMode) {
                                        const float sw = 6.f, sh = 72.f;
                                        const float sx = sideDock.place.rightEdge ? (sidedock::kCanvasWidth - sw) : 0.f;
                                        const float sy =
                                            sideDock.place.capsule.top + (sideDock.place.capsule.height - sh) * 0.5f;
                                        targetBox = {sx, sy, sw, sh};
                                        targetRad = 3.0;
                                    } else if (sideDock.expanded) {
                                        targetBox = sideDock.place.card;
                                        targetRad = std::min(targetBox.height * 0.5f, card.radius);
                                    }

                                    const double targetExpand = (!sideStripMode && sideDock.expanded) ? 1.0 : 0.0;
                                    const double targetHide = sideStripMode ? 1.0 : 0.0;
                                    const bool reduceSideMotion =
                                        card.card != Card::music && card.persistent.reducedMotion;
                                    const bool forceSnap =
                                        !card.animation || reduceSideMotion || sidePreviewActive || sideDock.dragging;
                                    if (sideDock.springGate.needsStep(targetBox.left, targetBox.top, targetBox.width,
                                                                      targetBox.height, targetRad, targetExpand,
                                                                      targetHide, sideDock.springsSeeded, forceSnap)) {
                                        if (!sideDock.springsSeeded || forceSnap) {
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
                                            sideMorphMoving |=
                                                sideDock.springX.step(targetBox.left, sdDt, openingAnim, card.motion);
                                            sideMorphMoving |=
                                                sideDock.springY.step(targetBox.top, sdDt, openingAnim, card.motion);
                                            sideMorphMoving |=
                                                sideDock.springW.step(targetBox.width, sdDt, openingAnim, card.motion);
                                            sideMorphMoving |=
                                                sideDock.springH.step(targetBox.height, sdDt, openingAnim, card.motion);
                                            sideMorphMoving |=
                                                sideDock.springR.step(targetRad, sdDt, openingAnim, card.motion);
                                            sideMorphMoving |= sideDock.expandSpring.step(targetExpand, sdDt,
                                                                                          openingAnim, card.motion);
                                            sideMorphMoving |=
                                                sideDock.hideSpring.step(targetHide, sdDt, !sideStripMode, card.motion);
                                        }
                                        sideDock.springGate.recordResult(targetBox.left, targetBox.top, targetBox.width,
                                                                         targetBox.height, targetRad, targetExpand,
                                                                         targetHide, sideMorphMoving);
                                    }

                                    Box morphBox{static_cast<float>(sideDock.springX.position),
                                                 static_cast<float>(sideDock.springY.position),
                                                 std::max(4.f, static_cast<float>(sideDock.springW.position)),
                                                 std::max(16.f, static_cast<float>(sideDock.springH.position))};
                                    const float curMix =
                                        static_cast<float>(std::clamp(sideDock.expandSpring.position, 0.0, 1.0));
                                    const float curHide =
                                        static_cast<float>(std::clamp(sideDock.hideSpring.position, 0.0, 1.0));
                                    sideDock.updateInputRegion(morphBox, sidePreviewActive);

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
                                    sdFrame.stripTiles = sideDock.idleTiles;
                                    sdFrame.stripOverflowCount = sideDock.cachedIdleOverflow;
                                    sdFrame.hasCursor = sideDock.hasCursor;
                                    sdFrame.cursorX = sideDock.cursorX;
                                    sdFrame.cursorY = sideDock.cursorY;
                                    sdFrame.hover = sideDock.hover;
                                    sdFrame.pressed = sideDock.pressed;
                                    sdFrame.width = sideDock.place.card.width;
                                    sdFrame.height = sideDock.place.card.height;
                                    sdFrame.radius = std::min(sdFrame.height * 0.5f, card.radius);
                                    sdFrame.age = card.animation ? elapsed(activity) : 8.f;
                                    sdFrame.rippleAge =
                                        card.animation && card.card == Card::music ? elapsed(track) : 2.f;
                                    if (card.card == Card::notice) {
                                        // 通知弹窗恒定由顶部主岛在屏幕上方独立弹出，侧边保持原本的音乐/常驻展示
                                        auto fallback = std::make_shared<Activity>(card);
                                        fallback->card = Card::music;
                                        sdFrame.activity = fallback;
                                    }
                                    auto start = Clock::now();
                                    const float sdInterval = std::chrono::duration<float>(now - sdLast).count();
                                    syncSideDockA11y(sdFrame);
                                    if (sideDock.renderer.draw(sdFrame)) {
                                        sideDock.renderBreaker.recordSuccess(now);
                                        sdRendered = true;
                                        sdLast = now;
                                        if (!sidePreviewActive && card.card != Card::notice) {
                                            cpu += elapsed(start) * 1000.f;
                                            total += sdInterval * 1000.f;
                                            ++frames;
                                            ++settings.frames;
                                            dirty = false;
                                        }
                                    }
                                    sideShown = true;
                                }
                            } catch (HRESULT hr) {
                                sideDock.clear(true);
                                const auto failNow = Clock::now();
                                const std::string detail =
                                    std::format("sideDock HRESULT 0x{:08X}", static_cast<unsigned long>(hr));
                                const auto decision =
                                    recordDockedRenderFailure(sideDock.renderBreaker, sideDock.renderRetry, failNow,
                                                              detail, static_cast<std::uint32_t>(hr));
                                ensureRenderLogPath();
                                renderLog.append(std::format("{} ({}/{}, tripped={}, retryMs={})", detail,
                                                             decision.failures, RenderCircuitBreaker::kDefaultThreshold,
                                                             decision.tripped ? "true" : "false",
                                                             decision.retryDelay.count()));
                            } catch (const std::exception& ex) {
                                sideDock.clear(true);
                                const auto failNow = Clock::now();
                                const std::string detail = std::format("sideDock exception: {}", ex.what());
                                const auto decision = recordDockedRenderFailure(sideDock.renderBreaker,
                                                                                sideDock.renderRetry, failNow, detail);
                                ensureRenderLogPath();
                                renderLog.append(std::format("{} ({}/{}, tripped={}, retryMs={})", detail,
                                                             decision.failures, RenderCircuitBreaker::kDefaultThreshold,
                                                             decision.tripped ? "true" : "false",
                                                             decision.retryDelay.count()));
                            } catch (...) {
                                sideDock.clear(true);
                                const auto failNow = Clock::now();
                                const std::string detail = "sideDock unexpected render exception";
                                const auto decision = recordDockedRenderFailure(sideDock.renderBreaker,
                                                                                sideDock.renderRetry, failNow, detail);
                                ensureRenderLogPath();
                                renderLog.append(std::format("{} ({}/{}, tripped={}, retryMs={})", detail,
                                                             decision.failures, RenderCircuitBreaker::kDefaultThreshold,
                                                             decision.tripped ? "true" : "false",
                                                             decision.retryDelay.count()));
                            }
                        }
                    } else {
                        sideDock.clear();
                    }
                }
            } else {
                lastSidePreviewActive = false;
                lastSideStripMode = false;
                sideDock.clear();
            }

            // 事务化切模式：由统一可见性策略计算主岛停靠隐藏、暂停态与副屏顶岛同步暂停态
            visIn.sideShown = sideShown;
            visIn.renderBreakerTripped = renderBreaker.isTripped();
            const auto vis = evaluateSurfaceVisibility(visIn);
            const bool mainHiddenForTaskbar = vis.mainHiddenForTaskbar;
            const bool mainHiddenForSide = vis.mainHiddenForSide;
            frame.topSnapPreview = snapPreviewTop;
            if (snapPreviewTop) frame.dual = false; // 顶部预定位蓝框绝不渲染卫星岛轮廓
            if (mainHiddenForSide && sideShown) {
                bool sdPlayingAnim = !sideStripMode && !card.idleState.stopMediaAnimation && frame.playing &&
                                     card.card == Card::music && card.animation;
                bool sdRippleAnim = card.animation && card.card == Card::music && elapsed(track) < 0.82f;
                const bool sdButtonSpringAnim = sideDock.renderer.hasActiveButtonSprings();
                sdAnimate = ticking || sideMorphMoving || sdButtonSpringAnim ||
                            (sideDock.expanded && elapsed(activity) < 8.f) || sdPlayingAnim || sdRippleAnim;
                if (sdAnimate) {
                    const auto sdInterval = (sideMorphMoving || sdRippleAnim || sdButtonSpringAnim)
                                                ? dwmFrameInterval
                                                : std::max(dwmFrameInterval, std::chrono::nanoseconds(16666667));
                    sdNext = FrameGate::advanceDeadline(now, sdNext, sdInterval, sdRendered);
                }
            } else {
                sdAnimate = false;
            }
            if (mainHiddenForTaskbar && tbShown) {
                bool tbPlayingAnim =
                    !card.idleState.stopMediaAnimation && frame.playing && card.card == Card::music && card.animation;
                bool tbKaraoke = tbPlayingAnim && frame.live && card.wordHighlight && frame.live->wordDuration > 0 &&
                                 frame.wordFraction < 1 && elapsed(sampled) < 0.12f;
                bool tbWaveAnim = tbPlayingAnim && card.taskbar.coverProgressStyle == L"Wave";
                const bool tbButtonSpringAnim = taskbar.renderer.hasActiveButtonSprings();
                tbAnimate = ticking || tbButtonSpringAnim || (taskbar.expanded && elapsed(activity) < 8.f) ||
                            tbKaraoke || tbWaveAnim;
                if (tbAnimate) {
                    const auto tbInterval = tbButtonSpringAnim
                                                ? dwmFrameInterval
                                                : std::max(dwmFrameInterval, std::chrono::nanoseconds(16666667));
                    tbNext = FrameGate::advanceDeadline(now, tbNext, tbInterval, tbRendered);
                }
            } else {
                tbAnimate = false;
            }
            const auto mmPlan = settings.multiMonitorPlan.load();
            const bool hasVisibleSecondary =
                hasVisibleSecondaryIsland(mmPlan.get(), std::wstring_view(primaryDisplayId)) ||
                (!vis.secondarySuspended && !secondaryIslands.slots.empty());
            const bool mediaShouldSuspend = shouldSuspendMedia(globalSuspended, primaryFullscreenSuspended,
                                                               vis.secondarySuspended, hasVisibleSecondary);
            if (media && mediaPaused != mediaShouldSuspend) {
                mediaPaused = mediaShouldSuspend;
                media->suspend(mediaShouldSuspend);
            }
            const bool renderPaused = vis.renderPaused;
            // 延后至 renderPaused 计算完成之后、reset 清零之前更新副屏顶岛，确保停靠/空闲/熔断态副屏同步隐藏不留幽灵残影
            try {
                secondaryIslands.update(cachedDisplays(), mmPlan.get(), primaryDisplayId, frame, renderer,
                                        shouldSuspendSecondaryIslands(vis.secondarySuspended, now < renderRetry,
                                                                      renderer.active(), primaryFullscreenSuspended));
            } catch (...) {
                secondaryIslands.clear();
            }
            if (reset || renderPaused) {
                if (renderer.active() && (reset || settings.visible)) {
                    if (renderPaused || !dragging) {
                        if (GetCapture() == window) ReleaseCapture();
                        frame.hover = frame.pressed = Control::none;
                        frame.focusVisible = false;
                        keyboardFocused = false;
                        uia.disconnect();
                        a11y::restorePassiveNoActivate(window, nullptr);
                        ShowWindow(window, SW_HIDE);
                    }
                    if (!reset) renderer.PauseRenderer();
                    settings.visible = false;
                    SetEvent(settings.wake.get());
                }
                if (reset) {
                    bottom.clear();
                    secondaryIslands.clear();
                    taskbar.clear(true);
                    sideDock.clear(true);
                    renderer.ResetRenderer();
                }
                reset = false;
            }
            if (!renderPaused && now >= renderRetry &&
                (!settings.visible || !renderer.active() || dirty || (animate && now >= next))) {
                try {
                    if (!renderer.active()) {
                        position(false);
                        renderer.ResumeRenderer(window, dpi);
                        ++settings.generation;
                        last = now = Clock::now();
                        dirty = true;
                    }
                    const float frameInterval = std::chrono::duration<float>(now - last).count();
                    const float dt = frameInterval > 0.25f ? 0.f : frameInterval;
                    last = now;
                    unsigned tier = hiddenMini ? 0 : (card.card == Card::notice ? 1 : settings.tier.load());
                    float desired = renderer.compactWidth(frame);
                    float compact = settings.compactTarget.load();
                    bool sizeCfgChanged = lastCompactCfg != card.compactWidth || lastMaxCompactCfg != card.maxCompact ||
                                          lastFontCfg != card.fontSize;
                    if (sizeCfgChanged) {
                        lastCompactCfg = card.compactWidth;
                        lastMaxCompactCfg = card.maxCompact;
                        lastFontCfg = card.fontSize;
                    }
                    bool pending = false;
                    if (desired != candidate) {
                        candidate = desired;
                        candidateSince = now;
                    }
                    if (!sizeCfgChanged && card.autoCompact && card.animation && frame.live &&
                        card.card == Card::music && !tier && settings.visible && (!frame.dual || compact <= 376)) {
                        if (std::abs(desired - compact) * dpi / 96 < 2)
                            desired = compact;
                        else
                            pending = now - candidateSince < std::chrono::milliseconds(desired < compact ? 300 : 80);
                    }
                    if (!pending) compact = desired;
                    settings.compactTarget = compact;
                    const bool isCompactOsd = card.card == Card::notice && card.device == DeviceKind::none &&
                                              (card.detail == L"系统状态" || card.detail == L"System Status" ||
                                               card.detail == i18n::tr("island.card.notice.systemStatus", L"系统状态"));
                    const bool isCompactDevice = card.card == Card::notice && card.device != DeviceKind::none;
                    // 常驻模式：在纯待机收起态下应用 InlineStrip 展开长条或 EdgePeekTop 微光条
                    const bool mediaPlayingNow =
                        (card.card == Card::music && frame.playing && frame.live && !frame.live->key.empty());
                    const bool isPureIdleStandby = residentEnabled && !frame.hiddenStrip && !hiddenMini && !card.mini &&
                                                   tier == 0 && card.card != Card::notice &&
                                                   (!mediaPlayingNow || !card.persistent.stripCompressOnMedia) &&
                                                   card.card != Card::timer;
                    if (isPureIdleStandby && card.persistent.mode == persistent::Mode::EdgePeek && !edgeRevealed) {
                        frame.persistentShape = persistent::Shape::EdgePeekTop;
                        frame.stripTiles.clear();
                        frame.pillBarLayout = {};
                        frame.stripOverflowCount = 0;
                    } else if (isPureIdleStandby &&
                               card.persistent.layoutStyle == persistent::LayoutStyle::InlineStrip &&
                               card.persistent.mode != persistent::Mode::ActiveOnly) {
                        MONITORINFO mi{sizeof(mi)};
                        float monW = 1920.f;
                        if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &mi)) {
                            monW = static_cast<float>(mi.rcMonitor.right - mi.rcMonitor.left) * 96.f /
                                   std::max<UINT>(96, dpi);
                        }
                        frame.textScale = textScale;
                        if (card.persistent.stripStyle == persistent::StripStyle::PillGrouped) {
                            persistent::PillBarMetrics pm{};
                            pm.hasWeather = (card.residentWeatherTemp > -900);
                            pm.micMuted = card.residentMicMuted;
                            pm.pinned = frame.stripPinned;
                            if (frame.live && !frame.live->title.empty()) {
                                pm.hasMediaTitle = true;
                                pm.mediaText = !frame.live->line.empty()
                                                   ? frame.live->line
                                                   : (frame.live->artist.empty()
                                                          ? frame.live->title
                                                          : (frame.live->title + L" · " + frame.live->artist));
                            } else if (!card.title.empty() && card.card == Card::music) {
                                pm.hasMediaTitle = true;
                                pm.mediaText = card.title;
                            }
                            auto pillCfg = card.persistent;
                            const float satReserve = frame.dual ? 64.f : 0.f;
                            pillCfg.stripMaxWidth =
                                std::min(pillCfg.stripMaxWidth, static_cast<int>(canvasWidth - 28.f - satReserve));
                            auto pill = persistent::buildPillBarLayout(pillCfg, pm, monW, textScale);
                            if (!pill.groups.empty()) {
                                frame.persistentShape = persistent::Shape::TierS_Strip;
                                frame.pillBarLayout = std::move(pill);
                                frame.stripTiles.clear();
                                frame.stripOverflowCount = 0;
                                compact = frame.pillBarLayout.totalWidthDip;
                            } else {
                                frame.persistentShape = persistent::Shape::TierS_Single;
                                frame.pillBarLayout = {};
                                frame.stripTiles.clear();
                                frame.stripOverflowCount = 0;
                            }
                        } else {
                            frame.pillBarLayout = {};
                            // 没数据的微件自动跳过不占坑，保证展开长条里每一格都是真实有效数据
                            auto effectiveCfg = buildEffectivePersistent(card);
                            const float satReserve = frame.dual ? 64.f : 0.f;
                            effectiveCfg.stripMaxWidth =
                                std::min(effectiveCfg.stripMaxWidth, static_cast<int>(canvasWidth - 28.f - satReserve));
                            auto strip = persistent::buildStripTiles(effectiveCfg, monW, textScale);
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
                        }
                        // 最大化窗口低打扰降透明（被图钉钉住或鼠标移入时保持 100%）
                        if (card.persistent.avoidMaximized && !frame.stripPinned && !frame.hasCursor &&
                            frame.persistentShape == persistent::Shape::TierS_Strip) {
                            HWND fg = GetForegroundWindow();
                            bool fgMax = false;
                            if (fg && fg != window && IsZoomed(fg)) {
                                wchar_t cls[64]{};
                                GetClassNameW(fg, cls, ARRAYSIZE(cls));
                                std::wstring_view cv(cls);
                                if (cv != L"Progman" && cv != L"WorkerW" && cv != L"Shell_TrayWnd") {
                                    fgMax = (MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) ==
                                             MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST));
                                }
                            }
                            frame.stripOpacity =
                                (fgMax && !frame.highContrast)
                                    ? (std::clamp(card.persistent.idleOpacity, accessible::kMinIdleOpacityPct, 100) /
                                       100.f)
                                    : 1.f;
                        } else {
                            frame.stripOpacity = 1.f;
                        }
                    } else {
                        frame.persistentShape =
                            tier == 2 ? persistent::Shape::TierL
                                      : (frame.dual ? persistent::Shape::TierS_Dual : persistent::Shape::TierS_Single);
                        // Retain the outgoing strip while the resident card opens.
                        if (tier != 2 || card.card != Card::clock) {
                            frame.stripTiles.clear();
                            frame.pillBarLayout = {};
                            frame.stripOverflowCount = 0;
                        }
                    }
                    // 更新 compact_pager 底部 3px 页码圆点透明度（停滚 1200ms 后 300ms 淡出）
                    if (frame.pagerTotal > 1) {
                        float sinceScroll = std::chrono::duration<float>(now - pagerScrolledAt).count();
                        if (sinceScroll <= 1.2f)
                            frame.pagerDotsAlpha = 1.f;
                        else if (sinceScroll < 1.5f)
                            frame.pagerDotsAlpha = 1.f - (sinceScroll - 1.2f) / 0.3f;
                        else
                            frame.pagerDotsAlpha = 0.f;
                    } else {
                        frame.pagerDotsAlpha = 0.f;
                    }
                    // 仅当用户在点屿设置中主动关闭动画或开启「减弱动效」时降级，不被 Windows 系统性能选项静默杀死动画
                    const bool effectiveAnim = card.animation && !card.persistent.reducedMotion;
                    const bool isEdgePeekTop = (frame.persistentShape == persistent::Shape::EdgePeekTop);
                    const bool isInlineThin = (frame.persistentShape == persistent::Shape::TierS_Strip &&
                                               card.persistent.stripStyle == persistent::StripStyle::Inline);
                    double destination = frame.hiddenStrip ? 56.
                                                           : (isEdgePeekTop ? 120.
                                                                            : (isCompactOsd      ? 220.
                                                                               : isCompactDevice ? 276.
                                                                               : tier            ? 404.
                                                                                                 : compact));
                    double depth =
                        frame.hiddenStrip
                            ? 5.
                            : (isEdgePeekTop ? 6.
                                             : (isCompactOsd      ? 44.
                                                : isCompactDevice ? 48.
                                                : tier == 2 ? static_cast<double>(ActivityLayout::expandedHeight(card))
                                                : tier == 1 ? 92.
                                                : (card.mini || hiddenMini) ? 14.
                                                                            : (isInlineThin ? 34. : 42.)));
                    double corner =
                        frame.hiddenStrip
                            ? 2.5
                            : (isEdgePeekTop
                                   ? 3.
                                   : (isCompactOsd      ? 22.
                                      : isCompactDevice ? 24.
                                      : tier            ? (card.card == Card::music
                                                               ? std::min<double>(card.radius, depth / 2)
                                                               : std::min<double>(
                                                          static_cast<double>(apple_hig::expandedRadiusForHeight(
                                                              static_cast<float>(depth))),
                                                          depth / 2))
                                                        : std::min<double>(isInlineThin ? 17.0
                                                                                        : static_cast<double>(card.capsuleRadius),
                                                                depth / 2)));
                    double targetY = frame.hiddenStrip ? std::max<double>(1.0, top - card.gap + 1.0)
                                                       : (isEdgePeekTop ? 0.0 : static_cast<double>(top));

                    MorphMode targetMode = MorphMode::Normal;
                    if (frame.hiddenStrip)
                        targetMode = MorphMode::Strip;
                    else if (tier == 2 && card.card != Card::music)
                        targetMode = MorphMode::Card;
                    else if (hiddenMini || card.mini)
                        targetMode = MorphMode::Mini;
                    else if (tier == 2)
                        targetMode = MorphMode::Card;

                    const double nowSec = std::chrono::duration<double>(now - morphOrigin).count();
                    const MorphRect toRect{(canvasWidth - destination) * 0.5, targetY, destination, depth};
                    if (card.card == Card::notice || (!effectiveAnim && card.card != Card::music)) {
                        morph.cancel();
                        lastMorphMode = targetMode;
                    } else if (targetMode != lastMorphMode) {
                        const MorphRect fromRect{(canvasWidth - frame.width) * 0.5, frame.posY, frame.width,
                                                 frame.height};
                        const double fromStrip = lastMorphMode == MorphMode::Strip ? 1. : 0.;
                        const double fromMini = lastMorphMode == MorphMode::Mini ? 1. : 0.;
                        const double fromCard = lastMorphMode == MorphMode::Card ? 1. : 0.;
                        morph.transition(fromRect, frame.radius, fromStrip, fromMini, fromCard, targetMode, toRect,
                                         corner, nowSec, effectiveAnim,
                                         card.card == Card::music ? 480.
                                         : tier == 2              ? card.motion.duration
                                                                  : card.motion.collapse);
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
                        moving = width.step(destination, dt, opening, card.motion);
                        moving |= height.step(depth, dt, opening, card.motion);
                        moving |= radius.step(corner, dt, opening, card.motion);
                        moving |= posY.step(targetY, dt, opening, card.motion);
                        frame.morphActive = false;
                        frame.width = static_cast<float>(width.position);
                        frame.height = static_cast<float>(height.position);
                        frame.radius = std::min(frame.height * 0.5f, static_cast<float>(radius.position));
                        frame.posY = static_cast<float>(posY.position);
                        frame.stripMix = frame.hiddenStrip ? 1.f : 0.f;
                        frame.miniMix = (!frame.hiddenStrip && (hiddenMini || card.mini)) ? 1.f : 0.f;
                        frame.cardMix = (!frame.hiddenStrip && tier == 2) ? 1.f : 0.f;
                        frame.classicAlpha = (!frame.hiddenStrip && !hiddenMini && !card.mini && tier != 2) ? 1.f : 0.f;
                        frame.miniAlpha = (!frame.hiddenStrip && (hiddenMini || card.mini) && tier != 2) ? 1.f : 0.f;
                        frame.cardAlpha = (!frame.hiddenStrip && tier == 2) ? 1.f : 0.f;
                    }
                    if (std::abs(switchSlide.position) > 0.05 || std::abs(switchSlide.velocity) > 0.05) {
                        moving |= switchSlide.step(0.0, dt, true, card.motion);
                        frame.switchOffset = static_cast<float>(switchSlide.position);
                    } else {
                        switchSlide = Spring{0};
                        frame.switchOffset = 0.f;
                    }
                    settings.compactWidth = tier ? compact : frame.width;
                    const auto crystalTiming = a11y::clampCrystalTiming(
                        elapsed(activity), card.card == Card::music ? elapsed(track) : a11y::kCrystalStaticRippleAge,
                        effectiveAnim);
                    frame.age = crystalTiming.age;
                    frame.rippleAge = crystalTiming.rippleAge;
                    syncProgress();
                    if (!media && frame.playing && frame.age < 8 && frame.pressed != Control::seek) {
                        frame.progress = std::min(1.f, frame.progress + dt / frame.duration);
                        settings.seconds = static_cast<int>(frame.progress * frame.duration);
                    }
                    bool needGlowPad = !frame.hiddenStrip && !hiddenMini && frame.height >= 36.f &&
                                       (card.musicGlow || card.timerGlow || card.updateGlow);
                    bool geomChanged = std::abs(frame.width - regionW) > 0.5f ||
                                       std::abs(frame.height - regionH) > 0.5f || std::abs(frame.posY - regionY) > 0.5f;
                    if (geomChanged || moving || moving != morphing || frame.dual != regionDual ||
                        frame.hiddenStrip != regionStrip || needGlowPad != regionGlow || !settings.visible ||
                        (!effectiveAnim && dirty))
                        updateInputRegion(moving);
                    auto start = Clock::now();
                    syncMainA11y();
                    bool presented = renderer.draw(frame);
                    if (presented) {
                        cpu += elapsed(start) * 1000;
                        total += frameInterval * 1000;
                        ++frames;
                        ++settings.frames;
                        renderBreaker.recordSuccess(now);
                    }
                    if (presented && !settings.visible.exchange(true)) {
                        ShowWindow(window, SW_SHOWNOACTIVATE);
                        SetEvent(settings.wake.get());
                    }
                    if (presented && card.delivery && delivered != card.delivery && !settings.fullscreen &&
                        !settings.locked) {
                        delivered = card.delivery;
                        settings.send(L"delivered", card.id, delivered);
                    }
                    bool karaoke = frame.live && frame.playing && card.card == Card::music && card.wordHighlight &&
                                   card.animation && frame.height >= 42 && frame.live->wordDuration > 0 &&
                                   frame.wordFraction < 1 && elapsed(sampled) < 0.12f;
                    bool updateGlowAnim =
                        effectiveAnim && card.updateGlow && frame.height >= 36.f && !frame.hiddenStrip;
                    bool glowAnim = card.animation && ((card.card == Card::music && card.musicGlow && frame.playing) ||
                                                       (card.card == Card::timer && card.timerGlow && card.running));
                    // 只要有可见的音波律动条（收起态 5 根频谱条 / 卫星 3 根频谱条）、动态进度条或无限旋转计时环，持续推进动画帧，防止 8 秒后卡死
                    bool waveAnim =
                        card.animation &&
                        ((card.card == Card::music && frame.playing && !card.mini &&
                          (tier < 2 || card.style.bar != L"Normal" || card.style.enabled || card.style.glow)) ||
                         (frame.dual && card.secondary == L"music" && frame.playing && tier == 0) ||
                         (card.card == Card::timer && card.timerIndefinite && card.running));
                    const bool buttonSpringAnim = renderer.hasActiveButtonSprings();
                    bool fastAnim = ticking || moving || pending || karaoke || buttonSpringAnim ||
                                    frame.rippleAge < 0.820f || frame.pagerDotsAlpha > 0.01f;
                    // §7.1 四档帧率状态机：活跃动画按 DWM 合成周期（60Hz-120Hz）节拍，P3 静态待机态降频至 Event1Hz 或 INFINITE 事件驱动
                    bool needs1Hz =
                        (frame.persistentShape == persistent::Shape::TierS_Strip || isPureIdleStandby) &&
                        (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24 ||
                         std::ranges::any_of(frame.stripTiles, [](const auto& t) { return t.id == L"system_load"; }));
                    const auto interval = fastAnim || updateGlowAnim ? dwmFrameInterval
                                                                     : (needs1Hz && !glowAnim && !waveAnim
                                                                            ? std::chrono::seconds(1)
                                                                            : std::chrono::nanoseconds(33333333));
                    if (dirty || now - next >= interval) next = now;
                    next += interval;
                    dirty = false;
                    if (!presented) {
                        renderRetry = now + std::chrono::milliseconds(16);
                        next = renderRetry;
                    }
                    animate = !presented || updateGlowAnim || fastAnim || glowAnim || waveAnim ||
                              (needs1Hz && isPureIdleStandby) || (frame.age < 8 && !isPureIdleStandby);
                } catch (HRESULT result) {
                    const auto code = static_cast<unsigned long>(result);
                    const auto failNow = Clock::now();
                    const std::string detail = std::format("HRESULT 0x{:08X}", code);
                    const auto decision =
                        renderBreaker.recordFailure(failNow, detail, static_cast<std::uint32_t>(result));
                    ensureRenderLogPath();
                    if (decision.tripped) {
                        const std::string msg =
                            std::format("render {} failed ({}/{}), circuit breaker tripped; rendering paused", detail,
                                        decision.failures, RenderCircuitBreaker::kDefaultThreshold);
                        renderLog.append(msg);
                        std::fprintf(stderr, "[DotIsle] %s\n", msg.c_str());
                        renderRetry = Clock::time_point{};
                        animate = false;
                        if (decision.newlyTripped) {
                            settings.send(L"renderFault", winrt::to_hstring(detail).c_str(),
                                          static_cast<double>(decision.failures));
                        }
                    } else {
                        const std::string msg = std::format(
                            "render {} failed ({}/{}), resetting renderer; retry in {}ms", detail, decision.failures,
                            RenderCircuitBreaker::kDefaultThreshold, decision.retryDelay.count());
                        renderLog.append(msg);
                        std::fprintf(stderr, "[DotIsle] %s\n", msg.c_str());
                        renderRetry = failNow + decision.retryDelay;
                    }
                    reset = true;
                } catch (const std::exception& ex) {
                    const auto failNow = Clock::now();
                    const std::string detail = std::format("exception: {}", ex.what());
                    const auto decision = renderBreaker.recordFailure(failNow, detail);
                    ensureRenderLogPath();
                    if (decision.tripped) {
                        const std::string msg =
                            std::format("render {} ({}/{}), circuit breaker tripped; rendering paused", detail,
                                        decision.failures, RenderCircuitBreaker::kDefaultThreshold);
                        renderLog.append(msg);
                        std::fprintf(stderr, "[DotIsle] %s\n", msg.c_str());
                        renderRetry = Clock::time_point{};
                        animate = false;
                        if (decision.newlyTripped) {
                            settings.send(L"renderFault", winrt::to_hstring(detail).c_str(),
                                          static_cast<double>(decision.failures));
                        }
                    } else {
                        const std::string msg = std::format(
                            "render {} ({}/{}), resetting renderer; retry in {}ms", detail, decision.failures,
                            RenderCircuitBreaker::kDefaultThreshold, decision.retryDelay.count());
                        renderLog.append(msg);
                        std::fprintf(stderr, "[DotIsle] %s\n", msg.c_str());
                        renderRetry = failNow + decision.retryDelay;
                    }
                    reset = true;
                } catch (...) {
                    const auto failNow = Clock::now();
                    const std::string detail = "unexpected render exception";
                    const auto decision = renderBreaker.recordFailure(failNow, detail);
                    ensureRenderLogPath();
                    if (decision.tripped) {
                        const std::string msg =
                            std::format("{} ({}/{}), circuit breaker tripped; rendering paused", detail,
                                        decision.failures, RenderCircuitBreaker::kDefaultThreshold);
                        renderLog.append(msg);
                        std::fprintf(stderr, "[DotIsle] %s\n", msg.c_str());
                        renderRetry = Clock::time_point{};
                        animate = false;
                        if (decision.newlyTripped) {
                            settings.send(L"renderFault", winrt::to_hstring(detail).c_str(),
                                          static_cast<double>(decision.failures));
                        }
                    } else {
                        const std::string msg =
                            std::format("{} ({}/{}), resetting renderer; retry in {}ms", detail, decision.failures,
                                        RenderCircuitBreaker::kDefaultThreshold, decision.retryDelay.count());
                        renderLog.append(msg);
                        std::fprintf(stderr, "[DotIsle] %s\n", msg.c_str());
                        renderRetry = failNow + decision.retryDelay;
                    }
                    reset = true;
                }
            }
            if (elapsed(sample) >= 1) {
                report(cpu, total, frames, elapsed(sample));
                frames = 0;
                total = cpu = 0;
                sample = Clock::now();
            }
            if (!renderBreaker.isTripped() && renderRetry > now && next < renderRetry) next = renderRetry;
            const bool mainPaced = !renderPaused && animate;
            const bool sidePaced = mainHiddenForSide && sideShown && sdAnimate;
            const bool tbPaced = mainHiddenForTaskbar && tbShown && tbAnimate;
            const bool retryPaced = !renderBreaker.isTripped() && renderRetry > now;
            const bool tbRetryPaced = taskbarActive && !tbSuppressed && !tbPreVis.tbQuiet &&
                                      hasPendingDockedRetry(taskbar.renderBreaker, taskbar.renderRetry, now);
            const bool sdRetryPaced = (sidePreviewActive || (sideModeActive && !sideIdleHidden)) &&
                                      hasPendingDockedRetry(sideDock.renderBreaker, sideDock.renderRetry, now);
            const bool sigPaced = startupSignature.active();
            Clock::time_point waitDeadline = Clock::time_point::max();
            if (mainPaced) waitDeadline = std::min(waitDeadline, next);
            if (sidePaced) waitDeadline = std::min(waitDeadline, sdNext);
            if (tbPaced) waitDeadline = std::min(waitDeadline, tbNext);
            if (retryPaced) waitDeadline = std::min(waitDeadline, renderRetry);
            if (tbRetryPaced) waitDeadline = std::min(waitDeadline, taskbar.renderRetry);
            if (sdRetryPaced) waitDeadline = std::min(waitDeadline, sideDock.renderRetry);
            if (sigPaced) waitDeadline = std::min(waitDeadline, sigNext);
            bool hasPendingDelay = false;
            auto scheduleDelay = [&](Clock::time_point deadline) {
                hasPendingDelay = true;
                waitDeadline = std::min(waitDeadline, deadline);
            };
            if (hoverEntering) {
                scheduleDelay(hoverEnterAt +
                              std::chrono::milliseconds(std::clamp(pcfgNow.hoverExpandDelayMs, 150, 600)));
            }
            if (hoverLeaving) {
                scheduleDelay(hoverLeaveAt + std::chrono::milliseconds(std::clamp(pcfgNow.collapseDelayMs, 200, 1500)));
            }
            if (edgeEntering) scheduleDelay(edgeEnterAt + std::chrono::milliseconds(160));
            if (edgeLeaving) scheduleDelay(edgeLeaveAt + std::chrono::milliseconds(900));
            if (const auto tbDue = taskbar.nextDeadline()) scheduleDelay(*tbDue);
            if (sideDock.hoverEntering) scheduleDelay(sideDock.hoverEnterAt + std::chrono::milliseconds(150));
            if (sideDock.hoverLeaving) scheduleDelay(sideDock.hoverLeaveAt + std::chrono::milliseconds(380));
            if (quiet && settings.tier == 0 && !noTrackQuiet && !islandQuietHidden) {
                scheduleDelay(missing + std::chrono::seconds(3));
            }
            if (bottom.visible && bottom.timer.active() && !bottom.timer.paused()) {
                const uint64_t remMs = std::max<uint64_t>(1u, bottom.timer.remainingMs(GetTickCount64()));
                scheduleDelay(now + std::chrono::milliseconds(remMs));
            }
            const bool hasActiveAnim = mainPaced || sidePaced || tbPaced || sigPaced;
            const int64_t nextDeadlineNs =
                (waitDeadline < Clock::time_point::max())
                    ? std::chrono::duration_cast<std::chrono::nanoseconds>(waitDeadline - Clock::now()).count()
                    : 0;
            const auto waitPlan = island_interaction::computeIdleWaitPlan(island_interaction::IdleWaitInputs{
                .hasActiveAnimation = hasActiveAnim,
                .hasPendingDelay = hasPendingDelay,
                .hasStandby1Hz = false,
                .hasRenderRetry = retryPaced || tbRetryPaced || sdRetryPaced,
                .nextDeadlineNs = nextDeadlineNs,
            });
            if (waitPlan.armWaitableTimer) {
                LARGE_INTEGER due{};
                due.QuadPart = -std::max<INT64>(1, waitPlan.timerDueNs / 100);
                if (!SetWaitableTimer(timer.get(), &due, 0, nullptr, nullptr, FALSE))
                    throw HRESULT_FROM_WIN32(GetLastError());
                timerArmed = true;
            } else if (timerArmed) {
                CancelWaitableTimer(timer.get());
                timerArmed = false;
            }
            HANDLE timerHandle = timer.get();
            if (MsgWaitForMultipleObjectsEx(waitPlan.armWaitableTimer ? 1 : 0,
                                            waitPlan.armWaitableTimer ? &timerHandle : nullptr,
                                            waitPlan.msgWaitTimeoutMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_FAILED)
                throw HRESULT_FROM_WIN32(GetLastError());
        }
    }
};

LRESULT CALLBACK TaskbarHost::procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<TaskbarHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || !self->owner) return DefWindowProcW(hwnd, message, wp, lp);
    Host& host = *self->owner;
    const float scale = self->dpi / 96.f;
    switch (message) {
    case WM_SETCURSOR: {
        if (LOWORD(lp) != HTCLIENT) return DefWindowProcW(hwnd, message, wp, lp);
        bool interactive = false;
        POINT pt{};
        if (host.frame.activity && GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
            const float x = pt.x / scale;
            const float y = pt.y / scale;
            const auto& card = *host.frame.activity;
            const Box hitCap = self->geom.capsuleHit.width > 0.f ? self->geom.capsuleHit : self->geom.capsule;
            const bool inCapsule = hitCap.contains(x, y);
            const bool inCard = self->expanded && self->geom.card.contains(x, y);
            if (inCard) {
                const float cx = x - self->geom.card.left;
                const float cy = y - self->geom.card.top;
                MusicLayout layout(self->geom.card.width, scale);
                Control hit = Control::none;
                if (card.card != Card::music)
                    hit = ActivityLayout::hit(card, self->geom.card.width, self->geom.card.height, cx, cy,
                                              currentActivityPillMetrics(card.clipboardPaused));
                else
                    hit = card.panel ? panelHit(*card.panel, cx, cy) : layout.hit(cx, cy);
                if (card.card == Card::music && host.media && hit != Control::surface && hit != Control::settings &&
                    hit != Control::translation &&
                    (hit == Control::like || (hit == Control::seek && host.frame.live && !host.frame.live->canSeek) ||
                     (host.frame.live && host.frame.live->key.empty()))) {
                    hit = Control::none;
                }
                interactive = (hit != Control::none && hit != Control::surface);
            } else if (inCapsule) {
                interactive = true;
            }
        }
        const auto cursorKind = island_interaction::resolveIslandCursor(interactive);
        SetCursor(
            LoadCursorW(nullptr, cursorKind == island_interaction::IslandCursorKind::Hand ? IDC_HAND : IDC_ARROW));
        return TRUE;
    }
    case WM_GETOBJECT: {
        LRESULT uiaRes = 0;
        if (self->uia.handleGetObject(hwnd, wp, lp, uiaRes)) return uiaRes;
        return DefWindowProcW(hwnd, message, wp, lp);
    }
    case WM_MOUSEACTIVATE:
        return self->keyboardFocused ? MA_ACTIVATE : MA_NOACTIVATE;
    case WM_DPICHANGED:
        self->renderer.SuspendRenderer();
        self->dpiRebuildPending = true;
        self->renderBreaker.reset();
        self->renderRetry = Clock::time_point{};
        self->regionCache = {};
        self->placementCache.reset();
        host.invalidateDisplays();
        host.invalidateTaskbarCache();
        host.dirty = true;
        return 0;
    case WM_SETFOCUS:
        self->keyboardFocused = true;
        self->uia.state().enterFocusMode();
        self->uia.notifyFocusChanged();
        host.dirty = true;
        return 0;
    case WM_KILLFOCUS:
        host.handleSurfaceKillFocus(self->uia, hwnd, self->keyboardFocused, reinterpret_cast<HWND>(wp));
        return 0;
    case WM_KEYDOWN:
        if (host.handleSurfaceKeyDown(self->uia, hwnd, self->keyboardFocused, wp)) return 0;
        return DefWindowProcW(hwnd, message, wp, lp);
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        host.refreshHighContrast();
        return 0;
    case WM_DESTROY:
        self->uia.disconnect();
        return 0;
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
    case WM_MOUSELEAVE: {
        self->hovered = false;
        self->hasCursor = false;
        const std::wstring_view trigger =
            host.frame.activity ? std::wstring_view(host.frame.activity->taskbar.expandTrigger) : std::wstring_view{};
        self->onPointerLeave(self->expanded, trigger, self->pressed != Control::none, self->keyboardFocused,
                             Clock::now());
        self->hover = Control::none;
        host.dirty = true;
        return 0;
    }
    case WM_CAPTURECHANGED:
        self->pressed = Control::none;
        host.dirty = true;
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEMOVE: {
        float x = GET_X_LPARAM(lp) / scale;
        float y = GET_Y_LPARAM(lp) / scale;
        if (!self->hasCursor || std::abs(self->cursorX - x) >= 0.5f || std::abs(self->cursorY - y) >= 0.5f) {
            self->hasCursor = true;
            self->cursorX = x;
            self->cursorY = y;
            host.dirty = true;
        }
        const auto& card = *host.frame.activity;
        // 费茨定律热区：底部任务栏 0px 底边与顶部任务栏 0px 顶边均可稳定命中
        const Box hitCap = self->geom.capsuleHit.width > 0.f ? self->geom.capsuleHit : self->geom.capsule;
        bool inCapsule = hitCap.contains(x, y);
        bool inCard = self->expanded && self->geom.card.contains(x, y);
        if (!self->hovered && (inCapsule || inCard)) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->hovered = true;
            self->onPointerEnter(inCapsule, self->expanded, card.taskbar.expandTrigger, Clock::now());
            host.dirty = true;
        } else if (self->hoverLeaving && (inCapsule || inCard)) {
            self->hoverLeaving = false;
        }
        Control hit = Control::none;
        if (inCard) {
            float cx = x - self->geom.card.left;
            float cy = y - self->geom.card.top;
            MusicLayout layout(self->geom.card.width, scale);
            if (card.card != Card::music)
                hit = ActivityLayout::hit(card, self->geom.card.width, self->geom.card.height, cx, cy,
                                          currentActivityPillMetrics(card.clipboardPaused));
            else
                hit = card.panel ? panelHit(*card.panel, cx, cy) : layout.hit(cx, cy);
        } else if (inCapsule) {
            hit = Control::surface;
            bool hasTrack = card.card == Card::music && card.idleState.phase != idle::Phase::Idle &&
                            (!host.frame.live || !host.frame.live->key.empty());
            if (hasTrack && self->hovered && self->geom.showControls) {
                for (const auto& [ctrl, box] : taskbarWidgetButtons(self->geom.capsule)) {
                    if (box.contains(x, y)) {
                        hit = ctrl;
                        break;
                    }
                }
            }
        }
        if (card.card == Card::music && host.media && hit != Control::surface && hit != Control::settings &&
            hit != Control::translation &&
            (hit == Control::like || (hit == Control::seek && !host.frame.live->canSeek) ||
             host.frame.live->key.empty())) {
            hit = Control::none;
        }
        if (message == WM_LBUTTONDOWN) {
            SetCapture(hwnd);
            self->pressed = hit;
            self->pressedPluginAction = pluginActionKey(card, hit);
            host.dirty = true;
        }
        if (self->hover != hit) {
            self->hover = hit;
            host.dirty = true;
        }
        if (self->pressed == Control::seek && inCard) {
            MusicLayout layout(self->geom.card.width, scale);
            float cx = x - self->geom.card.left;
            float left = card.panel ? card.panel->boxes[6].left + 4 : layout.railLeft;
            float length = card.panel ? card.panel->boxes[6].width - 8 : layout.railWidth;
            host.frame.progress = std::clamp((cx - left) / std::max(length, 1.f), 0.f, 1.f);
            if (!host.media)
                host.settings.seconds = static_cast<int>(std::round(host.frame.progress * host.frame.duration));
            host.dirty = true;
        }
        if (message != WM_LBUTTONUP) return 0;
        Control down = self->pressed;
        auto pressedAction = std::exchange(self->pressedPluginAction, std::wstring{});
        self->pressed = Control::none;
        ReleaseCapture();
        host.dirty = true;
        if (down == Control::seek) {
            if (host.media) host.media->enqueue(down, *host.frame.live, host.frame.progress * host.frame.duration);
            SetEvent(host.settings.wake.get());
            return 0;
        }
        if (down != hit) return 0;
        if (host.media && (hit == Control::previous || hit == Control::next || hit == Control::play)) {
            host.media->enqueue(hit, *host.frame.live);
            host.activity = Clock::now();
            return 0;
        }
        switch (hit) {
        case Control::translation:
            host.settings.send(L"translation");
            break;
        case Control::settings:
            host.settings.send(card.card == Card::timer ? L"settingsFocus" : L"settings");
            break;
        case Control::todoManage:
            host.settings.send(L"settingsFocus");
            break;
        case Control::residentCenter:
            host.settings.send(card.updateAvailable ? L"settingsSystem" : L"settings");
            break;
        case Control::close:
            if (card.card == Card::timer)
                host.settings.send(L"delete", card.id, card.revision);
            else if (card.card == Card::todo)
                host.settings.send(L"closeTodoIsland");
            else
                host.action(1);
            break;
        case Control::todoNew:
        case Control::residentTodo:
            PostMessageW(host.window, Settings::quickOpen, 0, 0);
            break;
        case Control::residentFocus:
            host.settings.send(L"timerCreate", L"pomodoro");
            break;
        case Control::extensionFirst:
        case Control::extensionSecond:
        case Control::extensionThird:
        case Control::extensionFourth:
            if (!pressedAction.empty() && pressedAction == pluginActionKey(card, hit))
                host.settings.send(card.id.starts_with(L"api:") ? L"apiDisplayChoice" : L"pluginCardClick",
                                   pressedAction);
            break;
        case Control::primary:
        case Control::auxiliary:
            host.settings.send(hit == Control::primary ? card.primary : card.auxiliary, card.id, card.revision);
            break;
        case Control::like:
            host.action(7);
            break;
        case Control::previous:
        case Control::next:
            host.action(2);
            break;
        case Control::play:
            host.action(6);
            break;
        case Control::audio:
            if (host.media)
                host.audio(0, true);
            else
                host.action(8);
            break;
        case Control::sessionSwitch:
            if (host.media && host.frame.live) {
                if (host.frame.live->sessionCount > 1)
                    host.media->cycleSession();
                else if (!host.frame.live->source.empty())
                    host.settings.send(L"activateApp", host.frame.live->source);
            }
            break;
        case Control::surface:
            host.action(1);
            break;
        default:
            break;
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
    const float scale = self->dpi / 96.f;
    switch (message) {
    case WM_SETCURSOR: {
        if (LOWORD(lp) != HTCLIENT) return DefWindowProcW(hwnd, message, wp, lp);
        bool interactive = false;
        POINT pt{};
        if (host.frame.activity && GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
            const float x = pt.x / scale;
            const float y = pt.y / scale;
            const auto& card = *host.frame.activity;
            const bool inCapsule =
                inflateEdgeHitBox(self->place.capsule, sidedock::kCanvasWidth, sidedock::kCanvasHeight).contains(x, y);
            const bool inCard = self->expanded && self->place.card.contains(x, y);
            if (inCard) {
                const float cx = x - self->place.card.left;
                const float cy = y - self->place.card.top;
                MusicLayout layout(self->place.card.width, scale);
                Control hit = Control::none;
                if (card.card != Card::music)
                    hit = ActivityLayout::hit(card, self->place.card.width, self->place.card.height, cx, cy,
                                              currentActivityPillMetrics(card.clipboardPaused));
                else
                    hit = card.panel ? panelHit(*card.panel, cx, cy) : layout.hit(cx, cy);
                const bool onActionMenu = card.card != Card::notice &&
                                          single_pointer::hitExpandedIslandActionMenu(self->place.card.width,
                                                                                      card.card == Card::music, cx, cy);
                interactive = (hit != Control::none && hit != Control::surface) || onActionMenu;
            } else if (inCapsule) {
                interactive = true;
            }
        }
        const auto cursorKind = island_interaction::resolveIslandCursor(interactive);
        SetCursor(
            LoadCursorW(nullptr, cursorKind == island_interaction::IslandCursorKind::Hand ? IDC_HAND : IDC_ARROW));
        return TRUE;
    }
    case WM_GETOBJECT: {
        LRESULT uiaRes = 0;
        if (self->uia.handleGetObject(hwnd, wp, lp, uiaRes)) return uiaRes;
        return DefWindowProcW(hwnd, message, wp, lp);
    }
    case WM_MOUSEACTIVATE:
        return self->keyboardFocused ? MA_ACTIVATE : MA_NOACTIVATE;
    case WM_DPICHANGED:
        self->renderer.SuspendRenderer();
        self->dpiRebuildPending = true;
        self->renderBreaker.reset();
        self->renderRetry = Clock::time_point{};
        self->regionCache = {};
        self->placementCache.reset();
        self->idleTilesCacheValid = false;
        host.invalidateDisplays();
        host.invalidateTaskbarCache();
        host.dirty = true;
        return 0;
    case WM_SETFOCUS:
        self->keyboardFocused = true;
        self->uia.state().enterFocusMode();
        self->uia.notifyFocusChanged();
        host.dirty = true;
        return 0;
    case WM_KILLFOCUS:
        host.handleSurfaceKillFocus(self->uia, hwnd, self->keyboardFocused, reinterpret_cast<HWND>(wp));
        return 0;
    case WM_KEYDOWN:
        if (host.handleSurfaceKeyDown(self->uia, hwnd, self->keyboardFocused, wp)) return 0;
        return DefWindowProcW(hwnd, message, wp, lp);
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        host.refreshHighContrast();
        return 0;
    case WM_DESTROY:
        self->uia.disconnect();
        return 0;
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
        if (self->expanded) {
            self->hoverLeaving = true;
            self->hoverLeaveAt = Clock::now();
        }
        self->hover = Control::none;
        host.dirty = true;
        return 0;
    case WM_CAPTURECHANGED:
        self->dragging = false;
        host.snapPreviewTop = false;
        self->pressed = Control::none;
        self->pressedActionMenu = false;
        host.dirty = true;
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEMOVE: {
        float x = GET_X_LPARAM(lp) / scale;
        float y = GET_Y_LPARAM(lp) / scale;
        if (!self->hasCursor || std::abs(self->cursorX - x) >= 0.5f || std::abs(self->cursorY - y) >= 0.5f) {
            self->hasCursor = true;
            self->cursorX = x;
            self->cursorY = y;
            host.dirty = true;
        }
        const auto& card = *host.frame.activity;
        bool inCapsule =
            inflateEdgeHitBox(self->place.capsule, sidedock::kCanvasWidth, sidedock::kCanvasHeight).contains(x, y);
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
            self->pressedActionMenu = (card.card != Card::notice) &&
                                      single_pointer::sideCapsuleActionBox(
                                          self->place.capsule.left, self->place.capsule.top, self->place.capsule.width,
                                          self->place.capsule.height, card.hasSatellite())
                                          .contains(x, y);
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
        if (!self->expanded && self->pressed == Control::surface &&
            (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)) {
            float dy = static_cast<float>(screenPt.y - self->dragDown.y) / scale;
            const float edgeZonePx = 28.f * scale;
            const bool nearTopEdge = (screenPt.y - self->lastWorkArea.top) < static_cast<LONG>(edgeZonePx);
            const bool nearLeftEdge = (screenPt.x - self->lastWorkArea.left) < static_cast<LONG>(edgeZonePx);
            const bool nearRightEdge = (self->lastWorkArea.right - screenPt.x) < static_cast<LONG>(edgeZonePx);

            if (message == WM_MOUSEMOVE) {
                if (std::abs(dy) > 4.f || std::abs(screenPt.x - self->dragDown.x) > static_cast<int>(10.f * scale)) {
                    self->dragging = true;
                    self->pressedActionMenu = false;
                    // 直接在 WM_MOUSEMOVE 里 1:1 移动原生窗口，画布内部零重排、零抽帧乱跑！
                    const double safePx = sidedock::kSafeMarginDp * scale;
                    const double capHPx = self->place.capsule.height * scale;
                    const double capOffPx = self->lockedCapY * scale;
                    const double minCapTop = static_cast<double>(self->lastWorkArea.top) + safePx;
                    const double maxCapTop =
                        std::max(minCapTop, static_cast<double>(self->lastWorkArea.bottom) - capHPx - safePx);
                    const int minWinY = static_cast<int>(std::llround(minCapTop - capOffPx));
                    const int maxWinY = static_cast<int>(std::llround(maxCapTop - capOffPx));
                    const int newWinY = clampBound<int>(
                        static_cast<int>(self->dragStartWinY + (screenPt.y - self->dragDown.y)), minWinY, maxWinY);
                    if (newWinY != self->place.winY) {
                        self->place.winY = newWinY;
                        SetWindowPos(hwnd, HWND_TOPMOST, self->place.winX, newWinY, 0, 0,
                                     SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
                        self->placementCache.record(self->place.winX, newWinY, self->place.winW, self->place.winH,
                                                    self->dpi, true);
                    }
                    const double curCapTop = static_cast<double>(newWinY) + capOffPx;
                    self->liveYRatio = (maxCapTop > minCapTop)
                                           ? std::clamp((curCapTop - minCapTop) / (maxCapTop - minCapTop), 0.0, 1.0)
                                           : 0.0;
                    // 拖到顶边时激活顶部蓝色预定位轮廓框并实时跟随鼠标水平位置
                    if (nearTopEdge) {
                        double workW =
                            std::max(1.0, static_cast<double>(self->lastWorkArea.right - self->lastWorkArea.left));
                        host.snapPreviewTopX =
                            std::clamp(static_cast<double>(screenPt.x - self->lastWorkArea.left) / workW, 0.12, 0.88);
                        host.snapPreviewTop = true;
                        host.position(false);
                        host.dirty = true;
                    } else if (host.snapPreviewTop) {
                        host.snapPreviewTop = false;
                        host.dirty = true;
                    }
                }
                return 0;
            }
            // WM_LBUTTONUP：仅当明确拖到屏幕顶边或对侧边时才切换形态，其余情况稳稳留在当前侧边
            bool wasDragging = self->dragging;
            bool wasActionMenu = std::exchange(self->pressedActionMenu, false);
            self->dragging = false;
            double finalTopX = host.snapPreviewTopX;
            host.snapPreviewTop = false;
            self->pressed = Control::none;
            ReleaseCapture();
            if (wasDragging) {
                if (nearTopEdge) {
                    host.settings.send(L"sideDockToTop", {}, finalTopX);
                } else if (!self->place.rightEdge && nearRightEdge) {
                    host.settings.send(L"sideDockSnap", L"Right", self->liveYRatio);
                } else if (self->place.rightEdge && nearLeftEdge) {
                    host.settings.send(L"sideDockSnap", L"Left", self->liveYRatio);
                } else {
                    host.settings.send(L"sideDockMoveY", {}, self->liveYRatio);
                }
            } else if (wasActionMenu && card.card != Card::notice &&
                       single_pointer::sideCapsuleActionBox(self->place.capsule.left, self->place.capsule.top,
                                                            self->place.capsule.width, self->place.capsule.height,
                                                            card.hasSatellite())
                           .contains(x, y)) {
                host.islandActionMenu(hwnd, screenPt, true);
            } else if (inCapsule) {
                host.action(1);
            }
            host.dirty = true;
            return 0;
        }

        // 展开态标准横向卡片命中与交互（与 TaskbarHost 完全一致）
        Control hit = Control::none;
        if (inCard) {
            float cx = x - self->place.card.left;
            float cy = y - self->place.card.top;
            MusicLayout layout(self->place.card.width, scale);
            if (card.card != Card::music)
                hit = ActivityLayout::hit(card, self->place.card.width, self->place.card.height, cx, cy,
                                          currentActivityPillMetrics(card.clipboardPaused));
            else
                hit = card.panel ? panelHit(*card.panel, cx, cy) : layout.hit(cx, cy);
        } else if (inCapsule) {
            hit = Control::surface;
        }
        if (message == WM_LBUTTONDOWN) {
            SetCapture(hwnd);
            self->pressed = hit;
            self->pressedPluginAction = pluginActionKey(card, hit);
            self->pressedActionMenu =
                inCard && hit == Control::surface && card.card != Card::notice &&
                single_pointer::hitExpandedIslandActionMenu(self->place.card.width, card.card == Card::music,
                                                            x - self->place.card.left, y - self->place.card.top);
            host.dirty = true;
        }
        if (self->hover != hit) {
            self->hover = hit;
            host.dirty = true;
        }
        if (self->pressed == Control::seek && inCard) {
            MusicLayout layout(self->place.card.width, scale);
            float cx = x - self->place.card.left;
            float left = card.panel ? card.panel->boxes[6].left + 4 : layout.railLeft;
            float length = card.panel ? card.panel->boxes[6].width - 8 : layout.railWidth;
            host.frame.progress = std::clamp((cx - left) / std::max(length, 1.f), 0.f, 1.f);
            if (!host.media)
                host.settings.seconds = static_cast<int>(std::round(host.frame.progress * host.frame.duration));
            host.dirty = true;
        }
        if (message != WM_LBUTTONUP) return 0;
        Control down = self->pressed;
        auto pressedAction = std::exchange(self->pressedPluginAction, std::wstring{});
        const bool wasActionMenu = std::exchange(self->pressedActionMenu, false);
        self->pressed = Control::none;
        ReleaseCapture();
        host.dirty = true;
        if (wasActionMenu && down == Control::surface && hit == Control::surface && inCard &&
            card.card != Card::notice &&
            single_pointer::hitExpandedIslandActionMenu(self->place.card.width, card.card == Card::music,
                                                        x - self->place.card.left, y - self->place.card.top)) {
            host.islandActionMenu(hwnd, screenPt, true);
            return 0;
        }
        if (down == Control::seek) {
            if (host.media) host.media->enqueue(down, *host.frame.live, host.frame.progress * host.frame.duration);
            SetEvent(host.settings.wake.get());
            return 0;
        }
        if (down != hit) return 0;
        if (host.media && (hit == Control::previous || hit == Control::next || hit == Control::play)) {
            host.media->enqueue(hit, *host.frame.live);
            host.activity = Clock::now();
            return 0;
        }
        switch (hit) {
        case Control::translation:
            host.settings.send(L"translation");
            break;
        case Control::settings:
            host.settings.send(card.card == Card::timer ? L"settingsFocus" : L"settings");
            break;
        case Control::todoManage:
            host.settings.send(L"settingsFocus");
            break;
        case Control::residentCenter:
            host.settings.send(card.updateAvailable ? L"settingsSystem" : L"settings");
            break;
        case Control::close:
            if (card.card == Card::timer)
                host.settings.send(L"delete", card.id, card.revision);
            else if (card.card == Card::todo)
                host.settings.send(L"closeTodoIsland");
            else
                host.action(1);
            break;
        case Control::todoNew:
        case Control::residentTodo:
            PostMessageW(host.window, Settings::quickOpen, 0, 0);
            break;
        case Control::residentFocus:
            host.settings.send(L"timerCreate", L"pomodoro");
            break;
        case Control::extensionFirst:
        case Control::extensionSecond:
        case Control::extensionThird:
        case Control::extensionFourth:
            if (!pressedAction.empty() && pressedAction == pluginActionKey(card, hit))
                host.settings.send(card.id.starts_with(L"api:") ? L"apiDisplayChoice" : L"pluginCardClick",
                                   pressedAction);
            break;
        case Control::primary:
        case Control::auxiliary:
            host.settings.send(hit == Control::primary ? card.primary : card.auxiliary, card.id, card.revision);
            break;
        case Control::like:
            host.action(7);
            break;
        case Control::previous:
        case Control::next:
            host.action(2);
            break;
        case Control::play:
            host.action(6);
            break;
        case Control::audio:
            if (host.media)
                host.audio(0, true);
            else
                host.action(8);
            break;
        case Control::sessionSwitch:
            if (host.media && host.frame.live) {
                if (host.frame.live->sessionCount > 1)
                    host.media->cycleSession();
                else if (!host.frame.live->source.empty())
                    host.settings.send(L"activateApp", host.frame.live->source);
            }
            break;
        case Control::surface:
            host.action(1);
            break;
        default:
            break;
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
    bool shouldRestart = false;
    bool alreadyRunningWoken = false;
    try {
        check(init);
        Host host;
        host.open(standalone);
        host.loop();
        shouldRestart = host.settings.restartRequested.load(std::memory_order_acquire);
        alreadyRunningWoken = host.settings.alreadyRunningWoken.load(std::memory_order_acquire);
    } catch (HRESULT result) {
        error = result;
    } catch (const winrt::hresult_error& exception) {
        error = exception.code();
    } catch (...) {
        error = E_FAIL;
    }
    if (SUCCEEDED(init)) OleUninitialize();
    if (previous) SetThreadDpiAwarenessContext(previous);
    if (FAILED(error)) {
        const auto line = std::format("DotIsle POC failed: 0x{:08X}\n", static_cast<unsigned long>(error));
        OutputDebugStringA(line.c_str());
        std::fputs(line.c_str(), stderr);
        return kRunStatusFailed;
    }
    if (alreadyRunningWoken) {
        return kRunStatusAlreadyRunningWoken;
    }
    if (shouldRestart) {
        wchar_t exe[32768]{};
        const DWORD len = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
        if (len == 0 || len >= ARRAYSIZE(exe)) {
            std::fputs("DotIsle restart failed: unable to resolve module path\n", stderr);
            return kRunStatusFailed;
        }
        std::wstring cmd = buildRestartCommandLine(std::wstring_view(exe, len), GetCurrentProcessId());
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, /*bInheritHandles=*/FALSE, DETACHED_PROCESS, nullptr,
                            nullptr, &si, &pi)) {
            const DWORD spawnErr = GetLastError();
            const auto line =
                std::format("DotIsle restart CreateProcessW failed: {}\n", static_cast<unsigned long>(spawnErr));
            OutputDebugStringA(line.c_str());
            std::fputs(line.c_str(), stderr);
            return kRunStatusFailed;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return kRunStatusOk;
}
} // namespace island
