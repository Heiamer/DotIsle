#include "multi_monitor.h"
#include "multimonitor_runtime_core.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <ranges>
#include <set>

#ifdef _WIN32
#include "activity.h"
#include "accessibility_core.h"
#include "accessibility_uia.h"
#include "drag_hotzone.h"
#include "file_shelf.h"
#include "multi_monitor_fullscreen_cache.h"
#include "renderer.h"
#include "render_lifecycle.h"
#include "taskbar.h"
#include <dwmapi.h>
#include <ole2.h>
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

std::vector<MonitorIdentifyPlan> planMonitorIdentifyOverlays(const std::vector<MonitorInfo>& monitors) {
    std::vector<MonitorIdentifyPlan> plans;
    plans.reserve(monitors.size());
    unsigned seq = 0;
    for (const auto& mon : monitors) {
        const Rect& area = mon.workArea.valid() ? mon.workArea : mon.monitorBounds;
        if (!area.valid()) continue;
        ++seq;
        const unsigned safeDpi = clampDpi(mon.dpi);
        const double scale = static_cast<double>(safeDpi) / 96.0;
        const long boxW = std::min(area.width(), std::max(1L, std::lround(176.0 * scale)));
        const long boxH = std::min(area.height(), std::max(1L, std::lround(96.0 * scale)));
        const long topGap = std::lround(28.0 * scale);
        const long left = area.left + (area.width() - boxW) / 2;
        const long maxTop = std::max(area.top, area.bottom - boxH);
        const long topPos = std::clamp(area.top + topGap, area.top, maxTop);
        MonitorIdentifyPlan item;
        item.number = seq;
        item.monitorId = mon.id;
        item.label = mon.label.empty() ? (L"显示器 " + std::to_wstring(seq)) : mon.label;
        item.bounds = {left, topPos, left + boxW, topPos + boxH};
        item.dpi = safeDpi;
        plans.push_back(std::move(item));
    }
    return plans;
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
    fullscreen::FullscreenGuard guard;
    HWND selfWindow = secondaryWindow ? secondaryWindow : primaryWindow;
    return evaluateFullscreenOnMonitor(monitor, selfWindow, true, guard).active;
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
    void notifyDragHoverChange(std::optional<bool> transition);
    void clearMonitorDragHover(const std::wstring& monitorId);
    void clearAllDragHover();

    struct Instance {
        HWND window{};
        HWND primaryWindow{};
        Impl* ownerImpl{};
        std::wstring monitorId;
        MonitorInfo lastMonitorInfo{};
        Renderer renderer;
        UINT dpi = 96;
        bool dpiDirty = false;
        Rect lastBounds{};
        bool visible = false;
        bool lastTopmost = true;
        bool clickThrough = true;
        uint64_t boundHardwareGen = 0;
        bool usingSharedDevice = false;
        std::wstring monitorLabel;
        render_lifecycle::RenderRecoveryState recovery{render_lifecycle::RenderRecoveryState::kDefaultSecondaryBackoffMs};
        std::unique_ptr<accessibility::IslandUiaHost> uiaHost;
        IDropTarget* dropTarget = nullptr;
        bool dragDropRegistered = false;
        bool sysDragActive = false;
        bool sysDragRejected = false;
        bool topDragReady = false;
        bool shelfDragHover = false;

        void setClickThrough(bool enableClickThrough) {
            if (!window || clickThrough == enableClickThrough) return;
            const LONG_PTR ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
            const LONG_PTR nextEx = enableClickThrough ? (ex | WS_EX_TRANSPARENT) : (ex & ~WS_EX_TRANSPARENT);
            if (nextEx != ex) {
                SetWindowLongPtrW(window, GWL_EXSTYLE, nextEx);
            }
            clickThrough = enableClickThrough;
        }

        void revokeDropTarget() {
            if (window && dragDropRegistered) {
                RevokeDragDrop(window);
                dragDropRegistered = false;
            }
            if (dropTarget) {
                dropTarget->Release();
                dropTarget = nullptr;
            }
            sysDragActive = false;
            sysDragRejected = false;
            topDragReady = false;
            shelfDragHover = false;
            setClickThrough(true);
            if (ownerImpl && !monitorId.empty()) {
                ownerImpl->clearMonitorDragHover(monitorId);
            }
        }

        void ensureDropTarget(const SecondaryDropCallbacks& cb, bool shelfEnabled) {
            if (!window || !shelfEnabled || !cb.onDrop) {
                revokeDropTarget();
                return;
            }
            if (dragDropRegistered && dropTarget) return;
            revokeDropTarget();
            dropTarget = FileShelf::createDropTarget(
                [this, onDrop = cb.onDrop](std::vector<std::wstring> paths) {
                    shelfDragHover = false;
                    sysDragActive = false;
                    topDragReady = false;
                    setClickThrough(true);
                    if (ownerImpl && !monitorId.empty()) {
                        ownerImpl->clearMonitorDragHover(monitorId);
                    }
                    if (onDrop) onDrop(std::move(paths));
                },
                [this](bool entering) {
                    shelfDragHover = entering;
                    if (!entering && !topDragReady) {
                        setClickThrough(true);
                    }
                    if (ownerImpl && !monitorId.empty()) {
                        ownerImpl->notifyDragHoverChange(
                            ownerImpl->dragHoverCoord.setMonitorHover(monitorId, entering));
                    }
                },
                [this, onReject = cb.onRejectNonFile]() {
                    sysDragRejected = true;
                    topDragReady = false;
                    shelfDragHover = false;
                    setClickThrough(true);
                    if (ownerImpl && !monitorId.empty()) {
                        ownerImpl->clearMonitorDragHover(monitorId);
                    }
                    if (onReject) onReject();
                });
            if (dropTarget) {
                if (SUCCEEDED(RegisterDragDrop(window, dropTarget))) {
                    dragDropRegistered = true;
                } else {
                    dropTarget->Release();
                    dropTarget = nullptr;
                }
            }
        }

        void updateDragHotzone(const Activity& card, bool shelfEnabled, bool globalFileDragActive) {
            if (window && dragDropRegistered && shelfEnabled) {
                const bool lbuttonDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
                drag_hotzone::ExternalTopDragInput secDragIn{};
                secDragIn.fileShelfEnabled = shelfEnabled;
                secDragIn.sysDragRejected = sysDragRejected;
                secDragIn.lbuttonDown = lbuttonDown;
                secDragIn.sysDragActive = sysDragActive;
                secDragIn.cardCenter = card.center;
                secDragIn.floating = card.floating;
                secDragIn.hostMonitorDpi = lastMonitorInfo.dpi;
                if (lbuttonDown && !secDragIn.sysDragRejected) {
                    POINT cur{};
                    if (GetCursorPos(&cur)) {
                        secDragIn.hasCursor = true;
                        secDragIn.cursor = {cur.x, cur.y};
                        HMONITOR secMon = reinterpret_cast<HMONITOR>(lastMonitorInfo.nativeHandle);
                        if (!secMon) secMon = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
                        HMONITOR curMon = MonitorFromPoint(cur, MONITOR_DEFAULTTONULL);
                        secDragIn.hostMonitorId = reinterpret_cast<uint64_t>(secMon);
                        secDragIn.cursorMonitorId = reinterpret_cast<uint64_t>(curMon);
                        const Rect& monRect = lastMonitorInfo.monitorBounds.valid() ? lastMonitorInfo.monitorBounds : lastMonitorInfo.workArea;
                        if (monRect.valid()) {
                            secDragIn.hasHostMonitorRect = true;
                            secDragIn.hostMonitorRect = {
                                static_cast<int>(monRect.left), static_cast<int>(monRect.top),
                                static_cast<int>(monRect.right), static_cast<int>(monRect.bottom)};
                            secDragIn.hostWorkArea = {
                                static_cast<int>(lastMonitorInfo.workArea.left), static_cast<int>(lastMonitorInfo.workArea.top),
                                static_cast<int>(lastMonitorInfo.workArea.right), static_cast<int>(lastMonitorInfo.workArea.bottom)};
                        }
                        RECT secWinRc{};
                        if (GetWindowRect(window, &secWinRc) && secWinRc.right > secWinRc.left && secWinRc.bottom > secWinRc.top) {
                            secDragIn.hasWindowRect = true;
                            secDragIn.windowRect = {secWinRc.left, secWinRc.top, secWinRc.right, secWinRc.bottom};
                        }
                        const auto zone = drag_hotzone::computeTopHotzone(secDragIn);
                        if (zone.valid && zone.rect.containsInclusive(secDragIn.cursor)) {
                            secDragIn.sysDragImageWindowPresent = sysDragActive || globalFileDragActive ||
                                (FindWindowW(L"SysDragImage", nullptr) != nullptr);
                        }
                    }
                }
                const auto secDragOut = drag_hotzone::evaluateExternalTopDrag(secDragIn);
                sysDragActive = secDragOut.nextSysDragActive;
                sysDragRejected = secDragOut.nextSysDragRejected;
                topDragReady = secDragOut.externalTopDrag;
                setClickThrough(!(topDragReady || shelfDragHover));
            } else if (window) {
                topDragReady = false;
                setClickThrough(!shelfDragHover);
            }
        }

        static LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
            auto* self = reinterpret_cast<Instance*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
            switch (msg) {
            case WM_DPICHANGED: {
                const UINT newDpi = clampDpi(LOWORD(wp));
                if (mm_runtime::shouldRebuildSecondaryForDpi(self->dpi, newDpi, true)) {
                    self->dpiDirty = true;
                }
                if (self->ownerImpl) {
                    self->ownerImpl->topologyCache.invalidate();
                    self->ownerImpl->fullscreenCache.invalidateTopology();
                }
                if (self->primaryWindow) {
                    PostMessageW(self->primaryWindow, SecondaryHostManager::kDpiChangedMessage, wp, 0);
                }
                return 0;
            }
            case WM_GETOBJECT:
                if (self->uiaHost) {
                    if (auto res = self->uiaHost->handleGetObject(wp, lp)) return *res;
                }
                break;
            case accessibility::IslandUiaHost::kDefaultAsyncDispatchMessage:
                if (self->uiaHost) self->uiaHost->drainPendingActions();
                return 0;
            case WM_KEYDOWN:
                if (wp == VK_ESCAPE) {
                    SetFocus(nullptr);
                    return 0;
                }
                break;
            case WM_NCDESTROY:
                if (self->uiaHost) self->uiaHost->disconnect();
                break;
            default:
                break;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }

        void destroy() {
            revokeDropTarget();
            if (uiaHost) {
                uiaHost->disconnect();
                uiaHost.reset();
            }
            if (window) {
                ShowWindow(window, SW_HIDE);
                try { renderer.ResetRenderer(); } catch (...) {}
                DestroyWindow(window);
                window = nullptr;
            }
            visible = false;
            dpiDirty = false;
            clickThrough = true;
            lastBounds = {};
        }

        ~Instance() { destroy(); }
    };

    struct IdentifyOverlayInstance {
        static constexpr UINT_PTR kDismissTimerId = 1;
        HWND window = nullptr;
        unsigned number = 1;
        std::wstring label;
        unsigned dpi = 96;

        void presentPremultipliedLayered(int x, int y, int width, int height) {
            if (!window || width <= 0 || height <= 0) return;

            HDC screenDc = GetDC(nullptr);
            if (!screenDc) return;
            HDC memDc = CreateCompatibleDC(screenDc);
            HDC maskDc = CreateCompatibleDC(screenDc);

            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = width;
            bmi.bmiHeader.biHeight = -height; // top-down 32-bit BGRA
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            void* bgBits = nullptr;
            void* textBits = nullptr;
            HBITMAP bgBmp = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bgBits, nullptr, 0);
            HBITMAP textBmp = CreateDIBSection(maskDc, &bmi, DIB_RGB_COLORS, &textBits, nullptr, 0);

            if (memDc && maskDc && bgBmp && textBmp && bgBits && textBits) {
                const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
                auto* dstPixels = static_cast<std::uint32_t*>(bgBits);
                auto* maskPixels = static_cast<std::uint32_t*>(textBits);

                const double scale = static_cast<double>(clampDpi(dpi)) / 96.0;
                mm_runtime::IdentifyOverlayBgStyle bgStyle{};
                bgStyle.radiusPx = static_cast<float>(std::max<double>(12.0, static_cast<double>(std::lround(18.0 * scale))));
                bgStyle.borderWidthPx = static_cast<float>(std::max(1.0, 1.5 * scale));
                mm_runtime::rasterizeIdentifyOverlayBackground(
                    width, height, bgStyle, std::span<std::uint32_t>(dstPixels, pixelCount));

                auto compositeTextPass = [&](const std::wstring& text, HFONT font, RECT textRc, UINT flags,
                                             std::uint8_t tr, std::uint8_t tg, std::uint8_t tb) {
                    std::fill_n(maskPixels, pixelCount, 0u);
                    HGDIOBJ oldMaskBmp = SelectObject(maskDc, textBmp);
                    HGDIOBJ oldFont = SelectObject(maskDc, font);
                    SetBkMode(maskDc, TRANSPARENT);
                    SetTextColor(maskDc, RGB(255, 255, 255));
                    DrawTextW(maskDc, text.c_str(), -1, &textRc, flags);
                    GdiFlush();
                    SelectObject(maskDc, oldFont);
                    SelectObject(maskDc, oldMaskBmp);

                    for (std::size_t i = 0; i < pixelCount; ++i) {
                        const std::uint32_t mp = maskPixels[i];
                        const std::uint32_t covByte = std::max({(mp >> 16) & 0xFFu, (mp >> 8) & 0xFFu, mp & 0xFFu});
                        if (covByte == 0u) continue;
                        const float sa = static_cast<float>(covByte) / 255.0f;
                        const float invSa = 1.0f - sa;
                        const std::uint32_t dp = dstPixels[i];
                        const float da = static_cast<float>((dp >> 24) & 0xFFu) / 255.0f;
                        const float dr = static_cast<float>((dp >> 16) & 0xFFu);
                        const float dg = static_cast<float>((dp >> 8) & 0xFFu);
                        const float db = static_cast<float>(dp & 0xFFu);

                        const float outA = std::clamp(sa + da * invSa, 0.0f, 1.0f);
                        const float outR = std::clamp(static_cast<float>(tr) * sa + dr * invSa, 0.0f, 255.0f);
                        const float outG = std::clamp(static_cast<float>(tg) * sa + dg * invSa, 0.0f, 255.0f);
                        const float outB = std::clamp(static_cast<float>(tb) * sa + db * invSa, 0.0f, 255.0f);
                        dstPixels[i] =
                            (static_cast<std::uint32_t>(std::lround(outA * 255.0f)) << 24) |
                            (static_cast<std::uint32_t>(std::lround(outR)) << 16) |
                            (static_cast<std::uint32_t>(std::lround(outG)) << 8) |
                            static_cast<std::uint32_t>(std::lround(outB));
                    }
                };

                RECT fullRc{0, 0, width, height};
                RECT numRc = fullRc;
                numRc.top += static_cast<int>(std::lround(6.0 * scale));
                numRc.bottom = fullRc.top + static_cast<int>(std::lround(58.0 * scale));
                HFONT numFont = CreateFontW(
                    -std::max(28, static_cast<int>(std::lround(42.0 * scale))), 0, 0, 0, FW_BOLD,
                    FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
                if (numFont) {
                    compositeTextPass(std::to_wstring(number), numFont, numRc,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE, 255, 255, 255);
                    DeleteObject(numFont);
                }

                RECT lblRc = fullRc;
                lblRc.left += static_cast<int>(std::lround(10.0 * scale));
                lblRc.right -= static_cast<int>(std::lround(10.0 * scale));
                lblRc.top = numRc.bottom;
                lblRc.bottom -= static_cast<int>(std::lround(8.0 * scale));
                HFONT lblFont = CreateFontW(
                    -std::max(11, static_cast<int>(std::lround(13.0 * scale))), 0, 0, 0, FW_SEMIBOLD,
                    FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
                if (lblFont) {
                    compositeTextPass(label, lblFont, lblRc,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, 191, 219, 254);
                    DeleteObject(lblFont);
                }

                HGDIOBJ oldBgBmp = SelectObject(memDc, bgBmp);
                POINT dstPt{x, y};
                SIZE sz{width, height};
                POINT srcPt{0, 0};
                BLENDFUNCTION blend{};
                blend.BlendOp = AC_SRC_OVER;
                blend.SourceConstantAlpha = 255;
                blend.AlphaFormat = AC_SRC_ALPHA;
                UpdateLayeredWindow(window, screenDc, &dstPt, &sz, memDc, &srcPt, 0, &blend, ULW_ALPHA);
                SelectObject(memDc, oldBgBmp);
            }

            if (textBmp) DeleteObject(textBmp);
            if (bgBmp) DeleteObject(bgBmp);
            if (maskDc) DeleteDC(maskDc);
            if (memDc) DeleteDC(memDc);
            ReleaseDC(nullptr, screenDc);
        }

        static LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
            auto* self = reinterpret_cast<IdentifyOverlayInstance*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            switch (msg) {
            case WM_TIMER:
                if (wp == kDismissTimerId) {
                    KillTimer(hwnd, kDismissTimerId);
                    DestroyWindow(hwnd);
                    return 0;
                }
                break;
            case WM_NCDESTROY:
                if (self) {
                    self->window = nullptr;
                }
                break;
            default:
                break;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }

        void destroy() {
            if (window) {
                KillTimer(window, kDismissTimerId);
                DestroyWindow(window);
                window = nullptr;
            }
        }

        ~IdentifyOverlayInstance() { destroy(); }
    };

    std::map<std::wstring, std::unique_ptr<Instance>> instances;
    std::vector<std::unique_ptr<IdentifyOverlayInstance>> identifyOverlays;
    std::vector<MonitorInfo> cachedMonitors;
    fullscreen::MultiMonitorFullscreenCache fullscreenCache;
    std::map<std::wstring, bool> cachedFullscreen;
    std::wstring cachedActiveMonId;
    bool lastPerMonitorFullscreenHide = true;
    render_lifecycle::TopologyCacheState topologyCache;
    SecondaryDropCallbacks dropCallbacks;
    mm_runtime::SecondaryDragHoverCoordinator dragHoverCoord;
    uint64_t mainHardwareGen = 0;
    bool fileShelfEnabled = true;
};

void SecondaryHostManager::Impl::notifyDragHoverChange(std::optional<bool> transition) {
    if (transition.has_value() && dropCallbacks.onDragHover) {
        dropCallbacks.onDragHover(*transition);
    }
}

void SecondaryHostManager::Impl::clearMonitorDragHover(const std::wstring& monitorId) {
    if (dragHoverCoord.clearMonitor(monitorId) && dropCallbacks.onDragHover) {
        dropCallbacks.onDragHover(false);
    }
}

void SecondaryHostManager::Impl::clearAllDragHover() {
    if (dragHoverCoord.clearAll() && dropCallbacks.onDragHover) {
        dropCallbacks.onDragHover(false);
    }
}

SecondaryHostManager::SecondaryHostManager() : impl_(std::make_unique<Impl>()) {}
SecondaryHostManager::~SecondaryHostManager() { clearAll(); }

void SecondaryHostManager::setDropCallbacks(SecondaryDropCallbacks callbacks) {
    if (!impl_) return;
    impl_->dropCallbacks = std::move(callbacks);
    for (auto& [id, inst] : impl_->instances) {
        if (inst && inst->window) {
            inst->ensureDropTarget(impl_->dropCallbacks, impl_->fileShelfEnabled);
        }
    }
}

void SecondaryHostManager::setFileShelfEnabled(bool enabled) {
    if (!impl_) return;
    if (impl_->fileShelfEnabled == enabled) return;
    impl_->fileShelfEnabled = enabled;
    for (auto& [id, inst] : impl_->instances) {
        if (inst && inst->window) {
            inst->ensureDropTarget(impl_->dropCallbacks, impl_->fileShelfEnabled);
        }
    }
    if (!enabled) {
        impl_->clearAllDragHover();
    }
}

bool SecondaryHostManager::hasActiveTopDrag() const {
    if (!impl_) return false;
    for (const auto& [id, inst] : impl_->instances) {
        if (inst && (inst->topDragReady || inst->shelfDragHover)) return true;
    }
    return impl_->dragHoverCoord.anyHovered();
}

void SecondaryHostManager::syncDragHotzones(const Activity& card, bool globalFileDragActive) {
    if (!impl_) return;
    for (auto& [id, inst] : impl_->instances) {
        if (!inst || !inst->window || !inst->visible) continue;
        inst->updateDragHotzone(card, impl_->fileShelfEnabled, globalFileDragActive);
    }
}

void SecondaryHostManager::setMainHardwareGeneration(uint64_t generation) {
    if (!impl_) return;
    impl_->mainHardwareGen = generation;
}

bool SecondaryHostManager::hasHardwareRecoveryDue(uint64_t nowMs) const {
    if (!impl_) return false;
    for (const auto& [id, inst] : impl_->instances) {
        if (!inst || !inst->window || !inst->visible) continue;
        if (!inst->usingSharedDevice && inst->renderer.shouldRetryHardwareRecovery(nowMs)) {
            return true;
        }
        if (inst->usingSharedDevice && inst->boundHardwareGen != impl_->mainHardwareGen) {
            return true;
        }
    }
    return false;
}

void SecondaryHostManager::dismissIdentifyOverlays() {
    if (!impl_) return;
    impl_->identifyOverlays.clear();
}

void SecondaryHostManager::identifyMonitors(uint32_t durationMs) {
    if (!impl_) return;
    dismissIdentifyOverlays();
    const uint32_t safeDuration = std::clamp<uint32_t>(durationMs, 500u, 8000u);
    std::vector<MonitorInfo> monitors;
    try {
        monitors = enumeratePhysicalMonitors();
    } catch (...) {
        return;
    }
    const auto plans = planMonitorIdentifyOverlays(monitors);
    if (plans.empty()) return;

    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = Impl::IdentifyOverlayInstance::procedure;
    wc.lpszClassName = L"DotIsle.Core.MonitorIdentifyOverlay";
    RegisterClassW(&wc);

    for (const auto& plan : plans) {
        auto overlay = std::make_unique<Impl::IdentifyOverlayInstance>();
        overlay->number = plan.number;
        overlay->label = plan.label;
        overlay->dpi = plan.dpi;
        const DWORD exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
        overlay->window = CreateWindowExW(
            exStyle,
            wc.lpszClassName,
            L"点屿 · 屏幕编号",
            WS_POPUP,
            static_cast<int>(plan.bounds.left),
            static_cast<int>(plan.bounds.top),
            static_cast<int>(plan.bounds.width()),
            static_cast<int>(plan.bounds.height()),
            nullptr,
            nullptr,
            wc.hInstance,
            nullptr);
        if (!overlay->window) continue;
        SetWindowLongPtrW(overlay->window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(overlay.get()));
        overlay->presentPremultipliedLayered(
            static_cast<int>(plan.bounds.left),
            static_cast<int>(plan.bounds.top),
            static_cast<int>(plan.bounds.width()),
            static_cast<int>(plan.bounds.height()));
        SetTimer(overlay->window, Impl::IdentifyOverlayInstance::kDismissTimerId, safeDuration, nullptr);
        ShowWindow(overlay->window, SW_SHOWNOACTIVATE);
        impl_->identifyOverlays.push_back(std::move(overlay));
    }
}

void SecondaryHostManager::clearAll() {
    if (!impl_) return;
    impl_->instances.clear();
    impl_->clearAllDragHover();
    impl_->identifyOverlays.clear();
    impl_->fullscreenCache.clear();
    impl_->cachedFullscreen.clear();
    impl_->cachedActiveMonId.clear();
}

void SecondaryHostManager::invalidateTopology() {
    if (!impl_) return;
    for (auto& [id, inst] : impl_->instances) {
        if (inst) inst->revokeDropTarget();
    }
    impl_->clearAllDragHover();
    impl_->identifyOverlays.clear();
    impl_->topologyCache.invalidate();
    impl_->fullscreenCache.invalidateTopology();
}

void SecondaryHostManager::markFullscreenDirty() {
    if (!impl_) return;
    impl_->fullscreenCache.markDirty();
}

bool SecondaryHostManager::isFullscreenDirty() const {
    if (!impl_) return false;
    return impl_->fullscreenCache.isDirty();
}

HWND SecondaryHostManager::activeTriggerWindow(HWND excludeWindow) const {
    if (!impl_) return nullptr;
    const auto exclude = static_cast<fullscreen::WindowHandle>(reinterpret_cast<std::uintptr_t>(excludeWindow));
    const auto handle = impl_->fullscreenCache.firstActiveTriggerWindow(exclude);
    return reinterpret_cast<HWND>(static_cast<std::uintptr_t>(handle));
}

std::vector<HWND> SecondaryHostManager::activeTriggerWindows(HWND excludeWindow) const {
    std::vector<HWND> out;
    if (!impl_) return out;
    const auto exclude = static_cast<fullscreen::WindowHandle>(reinterpret_cast<std::uintptr_t>(excludeWindow));
    const auto handles = impl_->fullscreenCache.activeTriggerWindows(exclude);
    out.reserve(handles.size());
    for (const auto handle : handles) {
        if (handle != 0) {
            out.push_back(reinterpret_cast<HWND>(static_cast<std::uintptr_t>(handle)));
        }
    }
    return out;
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
    return render_lifecycle::computeEarliestRecoveryWakeMs(
        impl_->instances,
        nowMs,
        [](const auto& entry) -> const render_lifecycle::RenderRecoveryState* {
            return entry.second ? &entry.second->recovery : nullptr;
        },
        [](const auto& entry, uint64_t t) -> std::optional<uint64_t> {
            if (!entry.second || !entry.second->window || !entry.second->visible) return std::nullopt;
            if (entry.second->usingSharedDevice) return std::nullopt;
            return entry.second->renderer.nextHardwareRecoveryMs(t);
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
    bool monitorsRefreshed = false;
    if (impl_->topologyCache.shouldRefreshMonitors(nowMs, effectiveForceReset, impl_->cachedMonitors.empty())) {
        try {
            impl_->cachedMonitors = enumeratePhysicalMonitors();
        } catch (...) {
            impl_->cachedMonitors.clear();
        }
        impl_->topologyCache.markMonitorsRefreshed(nowMs);
        monitorsRefreshed = true;
    }
    const auto& monitors = impl_->cachedMonitors;
    if (monitors.size() <= 1) {
        clearAll();
        return;
    }

    // 复用逐屏 FullscreenGuard + Host WinEvent 标脏按需刷新，彻底消除每 250ms 渲染线程同步 EnumWindows
    const bool hideCfgChanged = (impl_->lastPerMonitorFullscreenHide != card.multiMonitor.perMonitorFullscreenHide);
    if (hideCfgChanged) {
        impl_->lastPerMonitorFullscreenHide = card.multiMonitor.perMonitorFullscreenHide;
        impl_->fullscreenCache.markDirty();
    }
    if (impl_->fullscreenCache.isDirty() || impl_->cachedFullscreen.empty() || monitorsRefreshed || effectiveForceReset) {
        std::vector<fullscreen::MonitorDescriptor> descriptors;
        descriptors.reserve(monitors.size());
        for (const auto& monitor : monitors) {
            const Rect& mb = monitor.monitorBounds.valid() ? monitor.monitorBounds : monitor.workArea;
            descriptors.push_back(fullscreen::MonitorDescriptor{
                static_cast<fullscreen::MonitorId>(monitor.nativeHandle),
                monitor.id,
                fullscreen::Rect{
                    static_cast<std::int32_t>(mb.left),
                    static_cast<std::int32_t>(mb.top),
                    static_cast<std::int32_t>(mb.right),
                    static_cast<std::int32_t>(mb.bottom),
                },
            });
        }
        const auto fgSnapshot = collectFullscreenWindowSnapshot(GetForegroundWindow(), primaryWindow);
        // 仅在冷启动、显示拓扑刷新、强制重置或开关变化等低频事件中执行单次 Z 序基线扫描，常态帧保持 O(M) 零 EnumWindows
        std::vector<mm_runtime::ZOrderWindowInfo> zOrderBaseline;
        if (card.multiMonitor.perMonitorFullscreenHide &&
            (impl_->cachedFullscreen.empty() || monitorsRefreshed || effectiveForceReset || hideCfgChanged)) {
            zOrderBaseline = collectZOrderBaselineWindows(primaryWindow);
        }
        impl_->fullscreenCache.refresh(
            descriptors,
            fgSnapshot,
            card.multiMonitor.perMonitorFullscreenHide,
            [primaryWindow](fullscreen::WindowHandle rememberedHandle) -> fullscreen::WindowSnapshot {
                HWND hwnd = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(rememberedHandle));
                return collectFullscreenWindowSnapshot(hwnd, primaryWindow);
            },
            2,
            zOrderBaseline);
        impl_->cachedFullscreen = impl_->fullscreenCache.snapshotByDisplayKey();
        impl_->cachedActiveMonId = impl_->fullscreenCache.activeDisplayKey();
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
            if (slot) {
                slot->topDragReady = false;
                slot->shelfDragHover = false;
                slot->setClickThrough(true);
                impl_->clearMonitorDragHover(plan.monitor.id);
                if (slot->window && slot->visible) {
                    ShowWindow(slot->window, SW_HIDE);
                    slot->renderer.PauseRenderer();
                    slot->visible = false;
                }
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
        slot->ownerImpl = impl_.get();
        slot->primaryWindow = primaryWindow;
        slot->monitorId = plan.monitor.id;
        slot->lastMonitorInfo = plan.monitor;

        const UINT targetDpi = plan.monitor.dpi;
        if (effectiveForceReset) {
            slot->recovery.reset();
        }
        if (slot->window && (effectiveForceReset || mm_runtime::shouldRebuildSecondaryForDpi(slot->dpi, targetDpi, slot->dpiDirty))) {
            slot->destroy();
        }
        if (!slot->recovery.canAttempt(nowMs)) {
            continue;
        }

        const Renderer* sharedRenderer = mainRenderer.active() ? &mainRenderer : nullptr;
        try {
            if (!slot->window) {
                WNDCLASSW wc{};
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.lpfnWndProc = Impl::Instance::procedure;
                wc.lpszClassName = L"DotIsle.Core.SecondaryIsland";
                RegisterClassW(&wc);
                const DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT |
                    (card.topmost ? WS_EX_TOPMOST : 0);
                slot->window = CreateWindowExW(
                    exStyle,
                    wc.lpszClassName,
                    L"点屿 · 副屏灵动岛",
                    WS_POPUP,
                    static_cast<int>(plan.bounds.left),
                    static_cast<int>(plan.bounds.top),
                    static_cast<int>(plan.bounds.width()),
                    static_cast<int>(plan.bounds.height()),
                    nullptr,
                    nullptr,
                    wc.hInstance,
                    nullptr);
                if (!slot->window) {
                    slot->recovery.recordFailure(nowMs, static_cast<int32_t>(HRESULT_FROM_WIN32(GetLastError())));
                    continue;
                }
                SetWindowLongPtrW(slot->window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(slot.get()));
                slot->dpi = targetDpi;
                slot->lastTopmost = card.topmost;
                slot->monitorLabel = plan.monitor.label;
                slot->renderer.ResumeRenderer(slot->window, targetDpi, sharedRenderer, canvasWidth, canvasHeight, /*bottomHint=*/false);
                slot->usingSharedDevice = (sharedRenderer != nullptr);
                slot->boundHardwareGen = impl_->mainHardwareGen;
                slot->lastBounds = plan.bounds;
                slot->uiaHost = std::make_unique<accessibility::IslandUiaHost>(
                    slot->window, [](const accessibility::SemanticNode&) {});
                slot->ensureDropTarget(impl_->dropCallbacks, impl_->fileShelfEnabled);
            } else {
                const bool sharedHardwareReady = (sharedRenderer != nullptr && !sharedRenderer->usingWarp());
                const bool sharedGenAdvanced = (sharedRenderer != nullptr && slot->usingSharedDevice &&
                                                slot->boundHardwareGen != impl_->mainHardwareGen);
                const bool sharedUpgradedToHardware = (sharedHardwareReady &&
                                                       (!slot->usingSharedDevice || slot->renderer.usingWarp()));
                const bool independentWarpRetry = (!slot->usingSharedDevice &&
                                                   slot->renderer.shouldRetryHardwareRecovery(nowMs));
                if (!slot->renderer.active() || sharedGenAdvanced || sharedUpgradedToHardware || independentWarpRetry) {
                    slot->renderer.ResumeRenderer(slot->window, targetDpi, sharedRenderer, canvasWidth, canvasHeight, /*bottomHint=*/false);
                    slot->usingSharedDevice = (sharedRenderer != nullptr);
                    slot->boundHardwareGen = impl_->mainHardwareGen;
                }
                slot->ensureDropTarget(impl_->dropCallbacks, impl_->fileShelfEnabled);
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

            // 复用 drag_hotzone 为副屏灵动岛宿主评估顶部 OLE 拖放热区，仅在拖拽文件进入该副屏顶部热区时临时开放输入承接 IDropTarget。
            slot->updateDragHotzone(card, impl_->fileShelfEnabled, false);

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
                if (slot->uiaHost) {
                    accessibility::NativeSurfaceDescriptor desc{};
                    desc.kind = accessibility::NativeSurfaceKind::SecondaryIsland;
                    desc.visible = slot->visible;
                    desc.title = slot->monitorLabel.empty() ? L"点屿副屏灵动岛" : (L"点屿副屏灵动岛 · " + slot->monitorLabel);
                    desc.summary = card.title;
                    desc.windowBounds = {static_cast<double>(plan.bounds.left), static_cast<double>(plan.bounds.top),
                                         static_cast<double>(plan.bounds.width()), static_cast<double>(plan.bounds.height())};
                    slot->uiaHost->syncTree(accessibility::buildNativeSurfaceTree(desc), L"", false);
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
