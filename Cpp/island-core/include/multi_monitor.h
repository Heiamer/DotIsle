#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace island::multi_monitor {

struct Rect {
    long left = 0;
    long top = 0;
    long right = 0;
    long bottom = 0;

    long width() const { return right - left; }
    long height() const { return bottom - top; }
    bool valid() const { return right > left && bottom > top; }
    bool operator==(const Rect&) const = default;
};

struct MonitorInfo {
    std::wstring id;
    std::wstring device;
    std::wstring label;
    Rect workArea{};
    Rect monitorBounds{};
    unsigned dpi = 96;
    bool primary = false;
    std::uintptr_t nativeHandle = 0;

    bool operator==(const MonitorInfo&) const = default;
};

enum class RoutingMode {
    Mirror,
    PrimaryOnly,
    ActiveMonitor,
    CursorMonitor,
};

struct Config {
    bool enabled = false;
    RoutingMode routingMode = RoutingMode::Mirror;
    bool perMonitorFullscreenHide = true;
    std::vector<std::wstring> enabledDisplays;

    bool operator==(const Config&) const = default;
};

struct PlacementParams {
    double canvasWidth = 440.0;
    double canvasHeight = 320.0;
    double topOffset = 10.0;
    bool floating = false;
    double center = 0.5;
    double topFraction = 0.015;
    double gap = 3.0;
};

struct SecondaryIslandPlan {
    MonitorInfo monitor;
    Rect bounds{};
    bool fullscreenHidden = false;
    bool routedActive = false;
    bool visible = false;

    bool operator==(const SecondaryIslandPlan&) const = default;
};

struct SecondaryRoutingDecision {
    bool allowRender = false;
    bool allowExpanded = false;
    bool allowNotice = false;
    bool clampToCompact = false;

    bool operator==(const SecondaryRoutingDecision&) const = default;
};

struct MonitorIdentifyPlan {
    unsigned number = 1;
    std::wstring monitorId;
    std::wstring label;
    Rect bounds{};
    unsigned dpi = 96;

    bool operator==(const MonitorIdentifyPlan&) const = default;
};

std::wstring routingModeToString(RoutingMode mode);
RoutingMode routingModeFromString(const std::wstring& value, bool* valid = nullptr);

unsigned clampDpi(unsigned dpi);
Config sanitizeConfig(const Config& raw);
bool displayListContains(const std::vector<std::wstring>& list, const std::wstring& id, const std::wstring& device);

Rect computeMonitorPlacement(const Rect& workArea, unsigned dpi, const PlacementParams& params);
std::vector<MonitorIdentifyPlan> planMonitorIdentifyOverlays(const std::vector<MonitorInfo>& monitors);

std::vector<SecondaryIslandPlan> planSecondaryIslands(
    const std::vector<MonitorInfo>& monitors,
    const std::wstring& primaryMonitorId,
    const Config& config,
    const std::wstring& activeMonitorId,
    const std::map<std::wstring, bool>& fullscreenByMonitorId,
    const PlacementParams& params);

SecondaryRoutingDecision evaluateSecondaryRouting(
    const SecondaryIslandPlan& plan,
    bool isNoticeCard,
    bool isExpanded);

} // namespace island::multi_monitor

#ifdef _WIN32
#include <windows.h>
#include <functional>
#include <memory>

namespace island {
struct Activity;
struct Frame;
class Renderer;
} // namespace island

namespace island::multi_monitor {

std::vector<MonitorInfo> enumeratePhysicalMonitors();
bool isFullscreenOnMonitor(HMONITOR monitor, HWND primaryWindow, HWND secondaryWindow = nullptr);
std::wstring foregroundMonitorId(const std::vector<MonitorInfo>& monitors);

struct SecondaryDropCallbacks {
    std::function<void(std::vector<std::wstring>)> onDrop;
    std::function<void(bool)> onDragHover;
    std::function<void()> onRejectNonFile;
};

struct SecondaryInputCallbacks {
    std::function<void(UINT msg, int clientX, int clientY, UINT dpi)> onPointer;
    std::function<void()> onLeave;
    std::function<void()> onRightClick;
    std::function<void(int wheelDelta)> onWheel;
};

class SecondaryHostManager {
public:
    static constexpr UINT kDpiChangedMessage = WM_APP + 62;
    SecondaryHostManager();
    ~SecondaryHostManager();

    SecondaryHostManager(const SecondaryHostManager&) = delete;
    SecondaryHostManager& operator=(const SecondaryHostManager&) = delete;

    void setDropCallbacks(SecondaryDropCallbacks callbacks);
    void setInputCallbacks(SecondaryInputCallbacks callbacks);
    void setFileShelfEnabled(bool enabled);
    bool hasActiveTopDrag() const;
    void identifyMonitors(uint32_t durationMs = 2000);
    void dismissIdentifyOverlays();

    void clearAll();
    void invalidateTopology();
    void markFullscreenDirty();
    bool isFullscreenDirty() const;
    HWND activeTriggerWindow(HWND excludeWindow = nullptr) const;
    std::vector<HWND> activeTriggerWindows(HWND excludeWindow = nullptr) const;
    void sync(
        const Activity& card,
        const Frame& baseFrame,
        const Renderer& mainRenderer,
        HWND primaryWindow,
        bool primarySuspended,
        bool forceReset);
    std::size_t activeWindowCount() const;
    std::size_t visibleWindowCount() const;
    std::optional<uint64_t> earliestBackoffWakeMs(uint64_t nowMs) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace island::multi_monitor
#endif
