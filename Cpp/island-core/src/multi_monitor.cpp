#include "multi_monitor.h"
#include "multimonitor_runtime_core.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <ranges>
#include <set>

#ifdef _WIN32
#include "activity.h"
#include "renderer.h"
#include "render_lifecycle.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <winrt/base.h>
#include <cstdio>
#include <format>
#endif

namespace island::multi_monitor {
namespace {

constexpr std::size_t kMaxEnabledDisplays = 16;
constexpr std::size_t kMaxDisplayIdLength = 256;

bool equalsIgnoreCase(const std::wstring& a, const std::wstring& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) return false;
    }
    return true;
}

std::wstring cleanDisplayId(std::wstring raw) {
    std::erase_if(raw, [](wchar_t ch) { return std::iswcntrl(ch) != 0; });
    while (!raw.empty() && std::iswspace(raw.front())) raw.erase(raw.begin());
    while (!raw.empty() && std::iswspace(raw.back())) raw.pop_back();
    if (raw.size() > kMaxDisplayIdLength) raw.resize(kMaxDisplayIdLength);
    return raw;
}

} // namespace

std::wstring routingModeToString(RoutingMode mode) {
    switch (mode) {
    case RoutingMode::Mirror: return L"Mirror";
    case RoutingMode::PrimaryOnly: return L"PrimaryOnly";
    case RoutingMode::ActiveMonitor: return L"ActiveMonitor";
    }
    return L"Mirror";
}

RoutingMode routingModeFromString(const std::wstring& value, bool* valid) {
    if (value == L"Mirror") {
        if (valid) *valid = true;
        return RoutingMode::Mirror;
    }
    if (value == L"PrimaryOnly") {
        if (valid) *valid = true;
        return RoutingMode::PrimaryOnly;
    }
    if (value == L"ActiveMonitor") {
        if (valid) *valid = true;
        return RoutingMode::ActiveMonitor;
    }
    if (valid) *valid = false;
    return RoutingMode::Mirror;
}

unsigned clampDpi(unsigned dpi) {
    if (dpi == 0) return 96;
    return std::clamp(dpi, 96u, 480u);
}

Config sanitizeConfig(const Config& raw) {
    Config out;
    out.enabled = raw.enabled;
    out.routingMode = raw.routingMode;
    out.perMonitorFullscreenHide = raw.perMonitorFullscreenHide;
    for (const auto& entry : raw.enabledDisplays) {
        if (out.enabledDisplays.size() >= kMaxEnabledDisplays) break;
        auto cleaned = cleanDisplayId(entry);
        if (cleaned.empty()) continue;
        bool duplicate = false;
        for (const auto& existing : out.enabledDisplays) {
            if (equalsIgnoreCase(existing, cleaned)) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) out.enabledDisplays.push_back(std::move(cleaned));
    }
    return out;
}

bool displayListContains(const std::vector<std::wstring>& list, const std::wstring& id, const std::wstring& device) {
    for (const auto& entry : list) {
        if (!id.empty() && equalsIgnoreCase(entry, id)) return true;
        if (!device.empty() && equalsIgnoreCase(entry, device)) return true;
    }
    return false;
}

Rect computeMonitorPlacement(const Rect& workArea, unsigned dpi, const PlacementParams& params) {
    if (!workArea.valid()) return {};
    const double scale = static_cast<double>(clampDpi(dpi)) / 96.0;
    const long workWidth = workArea.width();
    const long workHeight = workArea.height();
    // 防止窄屏或高 DPI 下岛窗口宽度/高度溢出到相邻显示器
    const long width = std::min(workWidth, std::max(1L, std::lround(params.canvasWidth * scale)));
    const long height = std::min(workHeight, std::max(1L, std::lround(params.canvasHeight * scale)));

    const double centerRatio = std::clamp(params.floating ? params.center : 0.5, 0.0, 1.0);
    const long rawLeft = workArea.left + std::lround(static_cast<double>(workWidth) * centerRatio - static_cast<double>(width) * 0.5);
    const long maxLeft = std::max(workArea.left, workArea.right - width);
    const long left = std::clamp(rawLeft, workArea.left, maxLeft);

    long upper = workArea.top + std::lround((params.gap - params.topOffset) * scale);
    if (params.floating) {
        const double frac = std::clamp(params.topFraction, 0.0, 1.0);
        const long rawTop = workArea.top + std::lround((static_cast<double>(workHeight) - 40.0 * scale) * frac - 24.0 * scale);
        const long maxTop = std::max(workArea.top, workArea.bottom - height);
        upper = std::clamp(rawTop, workArea.top, maxTop);
    } else {
        const long minTop = workArea.top - std::lround(params.topOffset * scale);
        const long maxTop = std::max(minTop, workArea.bottom - height);
        upper = std::clamp(upper, minTop, maxTop);
    }
    return {left, upper, left + width, upper + height};
}

std::vector<SecondaryIslandPlan> planSecondaryIslands(
    const std::vector<MonitorInfo>& monitors,
    const std::wstring& primaryMonitorId,
    const Config& rawConfig,
    const std::wstring& activeMonitorId,
    const std::map<std::wstring, bool>& fullscreenByMonitorId,
    const PlacementParams& params) {
    std::vector<SecondaryIslandPlan> plans;
    const Config config = sanitizeConfig(rawConfig);

    // Zero ghost islands: disabled, single monitor, or no enabled secondary displays -> empty plan.
    if (!config.enabled || monitors.size() <= 1 || config.enabledDisplays.empty()) {
        return plans;
    }

    // Identify the main island monitor (explicit primaryMonitorId if found, otherwise primary flag or first).
    std::wstring resolvedMainId;
    if (!primaryMonitorId.empty()) {
        for (const auto& m : monitors) {
            if (equalsIgnoreCase(m.id, primaryMonitorId) || equalsIgnoreCase(m.device, primaryMonitorId)) {
                resolvedMainId = m.id;
                break;
            }
        }
    }
    if (resolvedMainId.empty()) {
        for (const auto& m : monitors) {
            if (m.primary) {
                resolvedMainId = m.id;
                break;
            }
        }
    }
    if (resolvedMainId.empty()) {
        resolvedMainId = monitors.front().id;
    }

    std::vector<mm_runtime::RectPx> allMonitorRects;
    allMonitorRects.reserve(monitors.size());
    for (const auto& m : monitors) {
        const Rect& mb = m.monitorBounds.valid() ? m.monitorBounds : m.workArea;
        if (mb.valid()) {
            allMonitorRects.push_back({
                static_cast<std::int32_t>(mb.left),
                static_cast<std::int32_t>(mb.top),
                static_cast<std::int32_t>(mb.right),
                static_cast<std::int32_t>(mb.bottom),
            });
        }
    }

    for (const auto& monitor : monitors) {
        if (!monitor.workArea.valid() || monitor.id.empty()) continue;
        if (equalsIgnoreCase(monitor.id, resolvedMainId)) continue;
        if (!displayListContains(config.enabledDisplays, monitor.id, monitor.device)) continue;

        bool monitorFullscreen = false;
        if (config.perMonitorFullscreenHide) {
            for (const auto& [fsId, isFull] : fullscreenByMonitorId) {
                if (isFull && (equalsIgnoreCase(fsId, monitor.id) || equalsIgnoreCase(fsId, monitor.device))) {
                    monitorFullscreen = true;
                    break;
                }
            }
        }

        bool routedActive = false;
        switch (config.routingMode) {
        case RoutingMode::Mirror:
            routedActive = true;
            break;
        case RoutingMode::PrimaryOnly:
            routedActive = false;
            break;
        case RoutingMode::ActiveMonitor:
            routedActive = !activeMonitorId.empty() &&
                (equalsIgnoreCase(activeMonitorId, monitor.id) || equalsIgnoreCase(activeMonitorId, monitor.device));
            break;
        }

        const Rect& monRect = monitor.monitorBounds.valid() ? monitor.monitorBounds : monitor.workArea;
        mm_runtime::IslandPlacementRequest req{};
        req.workArea = {
            static_cast<std::int32_t>(monitor.workArea.left),
            static_cast<std::int32_t>(monitor.workArea.top),
            static_cast<std::int32_t>(monitor.workArea.right),
            static_cast<std::int32_t>(monitor.workArea.bottom),
        };
        req.monitorBounds = {
            static_cast<std::int32_t>(monRect.left),
            static_cast<std::int32_t>(monRect.top),
            static_cast<std::int32_t>(monRect.right),
            static_cast<std::int32_t>(monRect.bottom),
        };
        req.dpi = monitor.dpi;
        req.floating = params.floating;
        req.useCustomX = false;
        req.center = params.center;
        req.topFraction = params.topFraction;
        req.gap = params.gap;
        req.canvasWidth = params.canvasWidth;
        req.canvasHeight = params.canvasHeight;
        req.topOffset = params.topOffset;
        const auto constrained = mm_runtime::computeConstrainedIslandPlacement(req, allMonitorRects);

        SecondaryIslandPlan plan;
        plan.monitor = monitor;
        plan.bounds = {constrained.left, constrained.top, constrained.right, constrained.bottom};
        plan.fullscreenHidden = monitorFullscreen;
        plan.routedActive = routedActive;
        plan.visible = plan.bounds.valid() && !monitorFullscreen;
        plans.push_back(std::move(plan));
    }

    return plans;
}

SecondaryRoutingDecision evaluateSecondaryRouting(
    const SecondaryIslandPlan& plan,
    bool isNoticeCard,
    bool isExpanded) {
    SecondaryRoutingDecision decision;
    if (!plan.visible) {
        return decision;
    }
    if (plan.routedActive) {
        decision.allowRender = true;
        decision.allowExpanded = true;
        decision.allowNotice = true;
        decision.clampToCompact = false;
        return decision;
    }
    // PrimaryOnly or non-focused monitor in ActiveMonitor:
    // suppress popup notices and collapse expanded interactive states to compact pill.
    decision.allowNotice = false;
    decision.allowExpanded = false;
    if (isNoticeCard) {
        decision.allowRender = false;
        return decision;
    }
    decision.allowRender = true;
    decision.clampToCompact = isExpanded;
    return decision;
}

#ifdef _WIN32

namespace {

BOOL CALLBACK enumMonitorProc(HMONITOR monitor, HDC, LPRECT, LPARAM payload) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info) || !info.szDevice[0]) return TRUE;
    const Rect workArea{info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom};
    if (!workArea.valid()) return TRUE;

    MonitorInfo item;
    item.nativeHandle = reinterpret_cast<std::uintptr_t>(monitor);
    item.workArea = workArea;
    item.monitorBounds = {info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.bottom};
    item.device = info.szDevice;
    item.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;

    const long width = item.monitorBounds.width();
    const long height = item.monitorBounds.height();
    const auto index = item.device.rfind(L"DISPLAY");
    item.label = std::format(L"显示器 {}{} ({}×{})",
        index == std::wstring::npos ? item.device : item.device.substr(index + 7),
        item.primary ? L" · 主屏" : L"", width, height);

    UINT horizontal = 96;
    UINT vertical = 96;
    if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &horizontal, &vertical)) && horizontal > 0) {
        item.dpi = clampDpi(horizontal);
    } else {
        item.dpi = 96;
    }

    DISPLAY_DEVICEW adapter{};
    adapter.cb = sizeof(adapter);
    for (DWORD number = 0; EnumDisplayDevicesW(info.szDevice, number, &adapter, EDD_GET_DEVICE_INTERFACE_NAME); ++number) {
        if ((adapter.StateFlags & DISPLAY_DEVICE_ACTIVE) && adapter.DeviceID[0]) {
            item.id = adapter.DeviceID;
            break;
        }
    }
    if (item.id.empty()) {
        item.id = std::format(L"{}@{},{}:{}x{}", item.device, item.monitorBounds.left, item.monitorBounds.top, width, height);
    }

    reinterpret_cast<std::vector<MonitorInfo>*>(payload)->push_back(std::move(item));
    return TRUE;
}

} // namespace

std::vector<MonitorInfo> enumeratePhysicalMonitors() {
    std::vector<MonitorInfo> result;
    EnumDisplayMonitors(nullptr, nullptr, enumMonitorProc, reinterpret_cast<LPARAM>(&result));
    std::ranges::sort(result, [](const MonitorInfo& left, const MonitorInfo& right) {
        return left.primary == right.primary ? left.device < right.device : left.primary;
    });
    return result;
}

bool isFullscreenOnMonitor(HMONITOR monitor, HWND primaryWindow, HWND secondaryWindow) {
    if (!monitor) return false;
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return false;
    const mm_runtime::RectPx monBounds{
        static_cast<std::int32_t>(info.rcMonitor.left),
        static_cast<std::int32_t>(info.rcMonitor.top),
        static_cast<std::int32_t>(info.rcMonitor.right),
        static_cast<std::int32_t>(info.rcMonitor.bottom),
    };
    const std::uint64_t targetMonitorId = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(monitor));
    const DWORD currentPid = GetCurrentProcessId();
    const HWND shellWindow = GetShellWindow();

    auto snapshotWindow = [&](HWND hwnd) -> mm_runtime::ZOrderWindowInfo {
        mm_runtime::ZOrderWindowInfo out{};
        if (!hwnd) return out;
        out.handle = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(hwnd));
        out.visible = (IsWindowVisible(hwnd) != FALSE);
        out.minimized = (IsIconic(hwnd) != FALSE);
        if (!out.visible || out.minimized) return out;

        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
            out.cloaked = (cloaked != 0);
        }
        if (out.cloaked) return out;

        if (HMONITOR winMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL)) {
            out.monitorId = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(winMon));
        }
        if (out.monitorId != targetMonitorId) return out;

        DWORD winPid = 0;
        GetWindowThreadProcessId(hwnd, &winPid);
        out.isSelfProcess = (primaryWindow && hwnd == primaryWindow) ||
            (secondaryWindow && hwnd == secondaryWindow) ||
            (winPid != 0 && winPid == currentPid);

        wchar_t className[128]{};
        GetClassNameW(hwnd, className, ARRAYSIZE(className));
        out.isShellOrSystem = (hwnd == shellWindow) ||
            !wcscmp(className, L"Progman") ||
            !wcscmp(className, L"WorkerW") ||
            !wcscmp(className, L"Shell_TrayWnd") ||
            !wcscmp(className, L"Shell_SecondaryTrayWnd") ||
            !wcscmp(className, L"NotifyIconOverflowWindow") ||
            !wcscmp(className, L"TopLevelWindowForOverflowXamlIsland") ||
            !wcscmp(className, L"XamlExplorerHostIslandWindow") ||
            !wcscmp(className, L"MultitaskingViewFrame") ||
            !wcscmp(className, L"Shell_Dim");

        const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        out.isTopmost = (exStyle & WS_EX_TOPMOST) != 0;
        out.isToolWindow = (exStyle & WS_EX_TOOLWINDOW) != 0;
        out.isTransparent = (exStyle & WS_EX_TRANSPARENT) != 0;
        out.isNoActivate = (exStyle & WS_EX_NOACTIVATE) != 0;
        out.isOwned = (GetWindow(hwnd, GW_OWNER) != nullptr);
        out.zoomed = (IsZoomed(hwnd) != FALSE);
        out.captionedMaximized = ((style & WS_CAPTION) == WS_CAPTION) && out.zoomed;

        RECT frame{};
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))) &&
            frame.right > frame.left && frame.bottom > frame.top) {
            out.frameBounds = {
                static_cast<std::int32_t>(frame.left),
                static_cast<std::int32_t>(frame.top),
                static_cast<std::int32_t>(frame.right),
                static_cast<std::int32_t>(frame.bottom),
            };
        } else if (GetWindowRect(hwnd, &frame)) {
            out.frameBounds = {
                static_cast<std::int32_t>(frame.left),
                static_cast<std::int32_t>(frame.top),
                static_cast<std::int32_t>(frame.right),
                static_cast<std::int32_t>(frame.bottom),
            };
        }

        RECT client{};
        if (GetClientRect(hwnd, &client) && client.right > client.left && client.bottom > client.top) {
            MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
            out.clientBounds = {
                static_cast<std::int32_t>(client.left),
                static_cast<std::int32_t>(client.top),
                static_cast<std::int32_t>(client.right),
                static_cast<std::int32_t>(client.bottom),
            };
        }
        return out;
    };

    std::optional<mm_runtime::ZOrderWindowInfo> fgSnap;
    if (HWND fg = GetForegroundWindow()) {
        auto s = snapshotWindow(fg);
        if (s.monitorId == targetMonitorId) fgSnap = s;
    }
    if (fgSnap.has_value() && mm_runtime::isZOrderWindowFullscreen(*fgSnap, targetMonitorId, monBounds, 2)) {
        return true;
    }

    struct CollectCtx {
        HMONITOR target;
        const decltype(snapshotWindow)* snap;
        std::vector<mm_runtime::ZOrderWindowInfo> list;
    } ctx{monitor, &snapshotWindow, {}};
    ctx.list.reserve(16);

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<CollectCtx*>(lp);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
        if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL) != c->target) return TRUE;
        auto info = (*c->snap)(hwnd);
        if (!info.cloaked && info.monitorId != 0) {
            c->list.push_back(info);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return mm_runtime::evaluateMonitorFullscreenZOrder(targetMonitorId, monBounds, fgSnap, ctx.list, 2);
}

std::wstring foregroundMonitorId(const std::vector<MonitorInfo>& monitors) {
    HWND foreground = GetForegroundWindow();
    if (!foreground) return {};
    HMONITOR fgMonitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL);
    if (!fgMonitor) return {};
    const auto handle = reinterpret_cast<std::uintptr_t>(fgMonitor);
    for (const auto& m : monitors) {
        if (m.nativeHandle == handle) return m.id;
    }
    return {};
}

struct SecondaryHostManager::Impl {
    struct Instance {
        HWND window{};
        Renderer renderer;
        UINT dpi = 96;
        Rect lastBounds{};
        bool visible = false;
        bool lastTopmost = true;
        render_lifecycle::RenderRecoveryState recovery{render_lifecycle::RenderRecoveryState::kDefaultSecondaryBackoffMs};

        void destroy() {
            if (window) {
                ShowWindow(window, SW_HIDE);
                try { renderer.ResetRenderer(); } catch (...) {}
                DestroyWindow(window);
                window = nullptr;
            }
            visible = false;
            lastBounds = {};
        }

        ~Instance() { destroy(); }
    };

    std::map<std::wstring, std::unique_ptr<Instance>> instances;
    std::vector<MonitorInfo> cachedMonitors;
    std::map<std::wstring, bool> cachedFullscreen;
    std::wstring cachedActiveMonId;
    render_lifecycle::TopologyCacheState topologyCache;
};

SecondaryHostManager::SecondaryHostManager() : impl_(std::make_unique<Impl>()) {}
SecondaryHostManager::~SecondaryHostManager() { clearAll(); }

void SecondaryHostManager::clearAll() {
    if (!impl_) return;
    impl_->instances.clear();
    impl_->cachedFullscreen.clear();
}

void SecondaryHostManager::invalidateTopology() {
    if (!impl_) return;
    impl_->topologyCache.invalidate();
}

std::size_t SecondaryHostManager::activeWindowCount() const {
    if (!impl_) return 0;
    return impl_->instances.size();
}

std::size_t SecondaryHostManager::visibleWindowCount() const {
    if (!impl_) return 0;
    std::size_t count = 0;
    for (const auto& [id, inst] : impl_->instances) {
        if (inst && inst->window && inst->visible) {
            ++count;
        }
    }
    return count;
}

std::optional<uint64_t> SecondaryHostManager::earliestBackoffWakeMs(uint64_t nowMs) const {
    if (!impl_) return std::nullopt;
    return render_lifecycle::computeEarliestBackoffWakeMs(
        impl_->instances,
        nowMs,
        [](const auto& entry) -> const render_lifecycle::RenderRecoveryState* {
            return entry.second ? &entry.second->recovery : nullptr;
        });
}

void SecondaryHostManager::sync(
    const Activity& card,
    const Frame& baseFrame,
    const Renderer& mainRenderer,
    HWND primaryWindow,
    bool primarySuspended,
    bool forceReset) {
    if (!impl_) return;

    // Never create secondary islands when disabled, hidden, or in taskbar/side-only suspended state.
    if (!card.multiMonitor.enabled || !card.enabled || primarySuspended) {
        clearAll();
        return;
    }

    const uint64_t nowMs = static_cast<uint64_t>(GetTickCount64());
    const bool effectiveForceReset = impl_->topologyCache.consumeForceReset(forceReset);
    // 节流显示器枚举（每 2500ms），但在 forceReset 或拓扑脏标记（热拔插/唤醒/DPI变化）时立即刷新，杜绝残留旧显示器 2.5s
    if (impl_->topologyCache.shouldRefreshMonitors(nowMs, effectiveForceReset, impl_->cachedMonitors.empty())) {
        try {
            impl_->cachedMonitors = enumeratePhysicalMonitors();
        } catch (...) {
            impl_->cachedMonitors.clear();
        }
        impl_->topologyCache.markMonitorsRefreshed(nowMs);
    }
    const auto& monitors = impl_->cachedMonitors;
    if (monitors.size() <= 1) {
        clearAll();
        return;
    }

    // 节流全屏与前台显示器检测（每 250ms 或 forceReset/拓扑变化时立即刷新）
    if (impl_->topologyCache.shouldRefreshProbes(nowMs, effectiveForceReset)) {
        impl_->cachedFullscreen.clear();
        for (const auto& monitor : monitors) {
            HWND secondaryWindow = nullptr;
            if (auto it = impl_->instances.find(monitor.id); it != impl_->instances.end() && it->second && it->second->window) {
                secondaryWindow = it->second->window;
            }
            impl_->cachedFullscreen[monitor.id] = isFullscreenOnMonitor(
                reinterpret_cast<HMONITOR>(monitor.nativeHandle), primaryWindow, secondaryWindow);
        }
        impl_->cachedActiveMonId = foregroundMonitorId(monitors);
        impl_->topologyCache.markProbesRefreshed(nowMs);
    }

    PlacementParams params;
    params.canvasWidth = static_cast<double>(canvasWidth);
    params.canvasHeight = static_cast<double>(canvasHeight);
    params.topOffset = static_cast<double>(top);
    params.floating = card.floating;
    params.center = card.center;
    params.topFraction = card.topFraction;
    params.gap = card.gap;

    const auto plans = planSecondaryIslands(monitors, card.display, card.multiMonitor, impl_->cachedActiveMonId, impl_->cachedFullscreen, params);
    if (plans.empty()) {
        clearAll();
        return;
    }

    std::set<std::wstring> activeIds;
    for (const auto& plan : plans) activeIds.insert(plan.monitor.id);

    // Immediately destroy windows for removed/unplugged/disabled monitors.
    for (auto it = impl_->instances.begin(); it != impl_->instances.end();) {
        if (!activeIds.contains(it->first)) {
            it = impl_->instances.erase(it);
        } else {
            ++it;
        }
    }

    for (const auto& plan : plans) {
        auto& slot = impl_->instances[plan.monitor.id];
        Frame secondaryFrame = baseFrame;
        secondaryFrame.taskbar = false;
        secondaryFrame.sideDock = false;
        secondaryFrame.hiddenStrip = false;

        const bool isNotice = (card.card == Card::notice);
        const bool isExpanded = (secondaryFrame.height > 44.f || secondaryFrame.cardMix > 0.01f || secondaryFrame.morphActive);
        const auto routing = evaluateSecondaryRouting(plan, isNotice, isExpanded);

        if (!routing.allowRender) {
            if (slot && slot->window && slot->visible) {
                ShowWindow(slot->window, SW_HIDE);
                slot->renderer.PauseRenderer();
                slot->visible = false;
            }
            continue;
        }

        if (routing.clampToCompact) {
            const float compactW = std::clamp(card.compactWidth, 160.f, std::max(160.f, card.maxCompact));
            secondaryFrame.width = std::min(secondaryFrame.width, compactW);
            secondaryFrame.height = 42.f;
            secondaryFrame.radius = std::min(card.capsuleRadius > 0.f ? card.capsuleRadius : 21.f, 21.f);
            secondaryFrame.morphActive = false;
            secondaryFrame.cardMix = 0.f;
            secondaryFrame.cardAlpha = 0.f;
            secondaryFrame.classicAlpha = 1.f;
            secondaryFrame.stripMix = 0.f;
            secondaryFrame.miniMix = 0.f;
            secondaryFrame.miniAlpha = 0.f;
            secondaryFrame.dual = false;
            secondaryFrame.switchOffset = 0.f;
            secondaryFrame.hover = Control::none;
            secondaryFrame.pressed = Control::none;
            secondaryFrame.hasCursor = false;
        }

        if (!slot) slot = std::make_unique<Impl::Instance>();

        const UINT targetDpi = plan.monitor.dpi;
        if (effectiveForceReset) {
            slot->recovery.reset();
        }
        if (slot->window && (effectiveForceReset || slot->dpi != targetDpi)) {
            slot->destroy();
        }
        if (!slot->recovery.canAttempt(nowMs)) {
            continue;
        }

        const Renderer* anchorRenderer = mainRenderer.active() ? &mainRenderer : nullptr;
        try {
            if (!slot->window) {
                const DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT |
                    (card.topmost ? WS_EX_TOPMOST : 0);
                slot->window = CreateWindowExW(
                    exStyle,
                    L"STATIC",
                    L"点屿 · 副屏灵动岛",
                    WS_POPUP,
                    static_cast<int>(plan.bounds.left),
                    static_cast<int>(plan.bounds.top),
                    static_cast<int>(plan.bounds.width()),
                    static_cast<int>(plan.bounds.height()),
                    nullptr,
                    nullptr,
                    GetModuleHandleW(nullptr),
                    nullptr);
                if (!slot->window) {
                    slot->recovery.recordFailure(nowMs, static_cast<int32_t>(HRESULT_FROM_WIN32(GetLastError())));
                    continue;
                }
                slot->dpi = targetDpi;
                slot->lastTopmost = card.topmost;
                slot->renderer.ResumeRenderer(slot->window, targetDpi, anchorRenderer);
                slot->lastBounds = plan.bounds;
            } else {
                if (!slot->renderer.active()) {
                    slot->renderer.ResumeRenderer(slot->window, targetDpi, anchorRenderer);
                }
                if (slot->lastBounds != plan.bounds || slot->lastTopmost != card.topmost) {
                    SetWindowPos(
                        slot->window,
                        card.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                        static_cast<int>(plan.bounds.left),
                        static_cast<int>(plan.bounds.top),
                        static_cast<int>(plan.bounds.width()),
                        static_cast<int>(plan.bounds.height()),
                        SWP_NOACTIVATE);
                    slot->lastBounds = plan.bounds;
                    slot->lastTopmost = card.topmost;
                }
            }

            if (slot->renderer.draw(secondaryFrame)) {
                slot->recovery.recordSuccess();
                if (!slot->visible) {
                    SetWindowPos(
                        slot->window,
                        card.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                        static_cast<int>(plan.bounds.left),
                        static_cast<int>(plan.bounds.top),
                        static_cast<int>(plan.bounds.width()),
                        static_cast<int>(plan.bounds.height()),
                        SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    slot->visible = true;
                    slot->lastTopmost = card.topmost;
                }
            }
        } catch (HRESULT hr) {
            const HRESULT removedReason = slot->renderer.deviceRemovedReason();
            slot->destroy();
            slot->recovery.recordFailure(nowMs, static_cast<int32_t>(hr), static_cast<int32_t>(removedReason));
            std::fprintf(stderr, "[DotIsle] secondary island HRESULT 0x%08lX (removed=0x%08lX), backoff %llu ms (#%u)\n",
                static_cast<unsigned long>(hr), static_cast<unsigned long>(removedReason),
                static_cast<unsigned long long>(slot->recovery.lastDelayMs()), slot->recovery.consecutiveFailures());
        } catch (const winrt::hresult_error& we) {
            const HRESULT hr = static_cast<HRESULT>(we.code());
            const HRESULT removedReason = slot->renderer.deviceRemovedReason();
            slot->destroy();
            slot->recovery.recordFailure(nowMs, static_cast<int32_t>(hr), static_cast<int32_t>(removedReason));
            std::fprintf(stderr, "[DotIsle] secondary island winrt 0x%08lX, backoff %llu ms (#%u)\n",
                static_cast<unsigned long>(hr),
                static_cast<unsigned long long>(slot->recovery.lastDelayMs()), slot->recovery.consecutiveFailures());
        } catch (...) {
            const HRESULT removedReason = slot->renderer.deviceRemovedReason();
            slot->destroy();
            slot->recovery.recordFailure(nowMs, render_lifecycle::kHrFail, static_cast<int32_t>(removedReason));
            std::fprintf(stderr, "[DotIsle] secondary island unexpected error, backoff %llu ms (#%u)\n",
                static_cast<unsigned long long>(slot->recovery.lastDelayMs()), slot->recovery.consecutiveFailures());
        }
    }
}

#endif

} // namespace island::multi_monitor
