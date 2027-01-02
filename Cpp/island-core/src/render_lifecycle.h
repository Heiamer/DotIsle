#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace island::render_lifecycle {

// 便携式 HRESULT 常量（与 Windows SDK 数值逐位一致，便于 Linux ASan/UBSan 单元测试覆盖真实错误码）
inline constexpr int32_t kHrOk = 0;
inline constexpr int32_t kHrFail = static_cast<int32_t>(0x80004005u);
inline constexpr int32_t kHrAccessDenied = static_cast<int32_t>(0x80070005u);
inline constexpr int32_t kHrInvalidArg = static_cast<int32_t>(0x80070057u);
inline constexpr int32_t kHrDxgiInvalidCall = static_cast<int32_t>(0x887A0001u);
inline constexpr int32_t kHrDxgiUnsupported = static_cast<int32_t>(0x887A0004u);
inline constexpr int32_t kHrDxgiDeviceRemoved = static_cast<int32_t>(0x887A0005u);
inline constexpr int32_t kHrDxgiDeviceHung = static_cast<int32_t>(0x887A0006u);
inline constexpr int32_t kHrDxgiDeviceReset = static_cast<int32_t>(0x887A0007u);
inline constexpr int32_t kHrDxgiWasStillDrawing = static_cast<int32_t>(0x887A000Au);
inline constexpr int32_t kHrDxgiDriverInternalError = static_cast<int32_t>(0x887A0020u);
inline constexpr int32_t kHrDxgiSessionDisconnected = static_cast<int32_t>(0x887A0028u);
inline constexpr int32_t kHrD2dRecreateTarget = static_cast<int32_t>(0x8899000Cu);
inline constexpr int32_t kHrDcompWindowAlreadyComposed = static_cast<int32_t>(0x88980800u);

enum class RenderErrorKind {
    None,
    TransientBusy,
    DeviceLost,
    DuplicateTarget,
    FatalOrUnknown,
};

inline bool isDeviceLostHresult(int32_t hr) noexcept {
    switch (hr) {
    case kHrDxgiDeviceRemoved:
    case kHrDxgiDeviceReset:
    case kHrDxgiDeviceHung:
    case kHrDxgiDriverInternalError:
    case kHrDxgiSessionDisconnected:
    case kHrD2dRecreateTarget:
        return true;
    default:
        return false;
    }
}

inline RenderErrorKind classifyRenderHresult(int32_t hr, int32_t deviceRemovedReason = kHrOk) noexcept {
    if (hr >= 0 && deviceRemovedReason >= 0) {
        return RenderErrorKind::None;
    }
    if (hr == kHrDxgiWasStillDrawing && deviceRemovedReason >= 0) {
        return RenderErrorKind::TransientBusy;
    }
    if (isDeviceLostHresult(hr) || isDeviceLostHresult(deviceRemovedReason)) {
        return RenderErrorKind::DeviceLost;
    }
    if (hr == kHrDcompWindowAlreadyComposed || hr == kHrAccessDenied) {
        return RenderErrorKind::DuplicateTarget;
    }
    return RenderErrorKind::FatalOrUnknown;
}

inline bool shouldDropRetainedDevice(int32_t hr, int32_t deviceRemovedReason = kHrOk) noexcept {
    const auto kind = classifyRenderHresult(hr, deviceRemovedReason);
    return kind == RenderErrorKind::DeviceLost || kind == RenderErrorKind::FatalOrUnknown;
}

// 全链路硬件 -> WARP 软渲染降级协调结果
struct DeviceInitResult {
    bool succeeded = false;
    bool usingWarp = false;
    int32_t hardwareHr = kHrOk;
    int32_t warpHr = kHrOk;

    int32_t finalHr() const noexcept {
        if (succeeded) return kHrOk;
        return usingWarp ? warpHr : hardwareHr;
    }
};

// 全链路初始化协调器：
// - forceWarp == false 时，先尝试完整硬件初始化链；若任意环节失败（D3D11/DXGI/DComp/SwapChain/D2D），
//   自动调用 cleanupHardware 并回退到完整 WARP 初始化链；
// - forceWarp == true 时，直接执行 WARP 初始化链，不重复尝试硬件。
template <class TryHardwareFn, class CleanupHardwareFn, class TryWarpFn>
inline DeviceInitResult initDeviceWithWarpFallback(
    bool forceWarp,
    TryHardwareFn&& tryHardware,
    CleanupHardwareFn&& cleanupHardware,
    TryWarpFn&& tryWarp) {
    DeviceInitResult result{};
    if (!forceWarp) {
        result.hardwareHr = tryHardware();
        if (result.hardwareHr >= 0) {
            result.succeeded = true;
            result.usingWarp = false;
            return result;
        }
        cleanupHardware();
    }
    result.usingWarp = true;
    result.warpHr = tryWarp();
    result.succeeded = (result.warpHr >= 0);
    return result;
}

// WinRT Windows.UI.Composition 与经典 DirectComposition 统一安全拆解顺序器：
// 无论在部分初始化失败回退还是析构路径中，都严格按以下顺序幂等执行，防止 DesktopWindowTarget 泄漏导致 duplicate target 崩溃：
//   1. detachWucRoot()        -> wucTarget.Root(nullptr)
//   2. closeWucTarget()       -> wucTarget.Close()
//   3. releaseWucVisuals()    -> 清空 geom / backdrop / content / root / target 引用
//   4. closeWucCompositor()   -> wucCompositor.Close() 并置空
//   5. teardownClassicDcomp() -> visual->SetContent(nullptr), target->SetRoot(nullptr), composition->Commit(), 释放
template <class DetachRootFn, class CloseTargetFn, class ReleaseVisualsFn, class CloseCompositorFn, class TeardownClassicFn>
inline void runCompositionTeardown(
    DetachRootFn&& detachWucRoot,
    CloseTargetFn&& closeWucTarget,
    ReleaseVisualsFn&& releaseWucVisuals,
    CloseCompositorFn&& closeWucCompositor,
    TeardownClassicFn&& teardownClassicDcomp) noexcept {
    try { detachWucRoot(); } catch (...) {}
    try { closeWucTarget(); } catch (...) {}
    try { releaseWucVisuals(); } catch (...) {}
    try { closeWucCompositor(); } catch (...) {}
    try { teardownClassicDcomp(); } catch (...) {}
}

// 有界指数退避渲染恢复状态机（纯 C++23，杜绝 0ms 紧循环自旋）
class RenderRecoveryState {
public:
    static constexpr std::size_t kBackoffLevels = 7;
    static constexpr std::array<uint64_t, kBackoffLevels> kDefaultMainBackoffMs{
        50, 100, 200, 400, 800, 1600, 3000
    };
    static constexpr std::array<uint64_t, kBackoffLevels> kDefaultSecondaryBackoffMs{
        100, 200, 400, 800, 1600, 3000, 3000
    };

    explicit constexpr RenderRecoveryState(
        std::array<uint64_t, kBackoffLevels> scheduleMs = kDefaultMainBackoffMs) noexcept
        : scheduleMs_(scheduleMs) {}

    bool canAttempt(uint64_t nowMs) const noexcept {
        return !inBackoff_ || nowMs >= nextRetryMs_;
    }

    bool inBackoff(uint64_t nowMs) const noexcept {
        return inBackoff_ && nowMs < nextRetryMs_;
    }

    uint64_t recordFailure(uint64_t nowMs, int32_t hr, int32_t deviceRemovedReason = kHrOk) noexcept {
        const std::size_t idx = std::min<std::size_t>(consecutiveFailures_, kBackoffLevels - 1);
        const uint64_t delayMs = std::max<uint64_t>(1u, scheduleMs_[idx]);
        if (consecutiveFailures_ < UINT32_MAX) {
            ++consecutiveFailures_;
        }
        lastError_ = hr;
        lastRemovedReason_ = deviceRemovedReason;
        lastErrorKind_ = classifyRenderHresult(hr, deviceRemovedReason);
        lastDelayMs_ = delayMs;
        nextRetryMs_ = (UINT64_MAX - nowMs < delayMs) ? UINT64_MAX : (nowMs + delayMs);
        inBackoff_ = true;
        return nextRetryMs_;
    }

    void recordSuccess() noexcept {
        consecutiveFailures_ = 0;
        lastError_ = kHrOk;
        lastRemovedReason_ = kHrOk;
        lastErrorKind_ = RenderErrorKind::None;
        lastDelayMs_ = 0;
        nextRetryMs_ = 0;
        inBackoff_ = false;
    }

    // 显式环境变化（唤醒、解锁、显示拓扑/DPI 变化）时立即清除退避窗口以便第一时间重建
    void reset() noexcept {
        recordSuccess();
    }

    uint32_t consecutiveFailures() const noexcept { return consecutiveFailures_; }
    int32_t lastError() const noexcept { return lastError_; }
    int32_t lastRemovedReason() const noexcept { return lastRemovedReason_; }
    RenderErrorKind lastErrorKind() const noexcept { return lastErrorKind_; }
    uint64_t lastDelayMs() const noexcept { return lastDelayMs_; }
    uint64_t nextRetryMs() const noexcept { return nextRetryMs_; }

private:
    std::array<uint64_t, kBackoffLevels> scheduleMs_;
    uint32_t consecutiveFailures_ = 0;
    int32_t lastError_ = kHrOk;
    int32_t lastRemovedReason_ = kHrOk;
    RenderErrorKind lastErrorKind_ = RenderErrorKind::None;
    uint64_t lastDelayMs_ = 0;
    uint64_t nextRetryMs_ = 0;
    bool inBackoff_ = false;
};

// 纯 C++23 多实例渲染退避最早唤醒截止时间计算：
// 遍历所有渲染恢复状态，仅纳入当前处于 inBackoff(nowMs) 的实例，返回最早的 nextRetryMs()。
template <class Range, class Getter>
inline std::optional<uint64_t> computeEarliestBackoffWakeMs(
    const Range& items,
    uint64_t nowMs,
    Getter&& getRecovery) noexcept {
    std::optional<uint64_t> earliest;
    for (const auto& item : items) {
        const RenderRecoveryState* state = getRecovery(item);
        if (!state || !state->inBackoff(nowMs)) continue;
        const uint64_t nextMs = state->nextRetryMs();
        if (!earliest.has_value() || nextMs < *earliest) {
            earliest = nextMs;
        }
    }
    return earliest;
}

// 纯 C++23 多实例最早唤醒截止时间计算：同时纳入渲染失败退避与 WARP 软渲染硬件恢复重试时间点。
template <class Range, class RecoveryGetter, class WarpWakeGetter>
inline std::optional<uint64_t> computeEarliestSecondaryWakeMs(
    const Range& items,
    uint64_t nowMs,
    RecoveryGetter&& getRecovery,
    WarpWakeGetter&& getWarpNextWakeMs) noexcept {
    std::optional<uint64_t> earliest = computeEarliestBackoffWakeMs(items, nowMs, getRecovery);
    for (const auto& item : items) {
        const std::optional<uint64_t> warpWake = getWarpNextWakeMs(item);
        if (!warpWake.has_value()) continue;
        const uint64_t targetMs = *warpWake > nowMs ? *warpWake : nowMs;
        if (!earliest.has_value() || targetMs < *earliest) {
            earliest = targetMs;
        }
    }
    return earliest;
}

// 系统电源 / 会话 / RDP / 显示拓扑 / DPI / 拖拽事件到恢复动作的纯映射
enum class SystemLifecycleEvent {
    PowerSuspend,
    PowerResumeAutomatic,
    PowerResumeSuspend,
    SessionLock,
    SessionUnlock,
    SessionConsoleConnect,
    SessionConsoleDisconnect,
    SessionRemoteConnect,
    SessionRemoteDisconnect,
    DisplayChange,
    WorkAreaChange,
    DeviceChange,
    DpiChange,
    DragEnded,
};

struct LifecycleAction {
    bool resetRenderer = false;
    bool suspendRenderer = false;
    bool invalidateTopology = false;
    bool forceReposition = false;
    bool markDirty = false;
    bool resetBackoff = false;
    bool sendDevicesReset = false;
    bool sendDisplays = false;
    std::optional<bool> setLocked;

    bool operator==(const LifecycleAction&) const = default;
};

inline LifecycleAction evaluateSystemLifecycleEvent(
    SystemLifecycleEvent event,
    bool dpiChanged = false,
    bool dragging = false) noexcept {
    LifecycleAction a{};
    switch (event) {
    case SystemLifecycleEvent::PowerSuspend:
        a.suspendRenderer = true;
        break;
    case SystemLifecycleEvent::PowerResumeAutomatic:
        a.resetRenderer = true;
        a.invalidateTopology = true;
        a.forceReposition = !dragging;
        a.markDirty = true;
        a.resetBackoff = true;
        a.sendDevicesReset = true;
        a.sendDisplays = true;
        break;
    case SystemLifecycleEvent::PowerResumeSuspend:
        a.resetRenderer = true;
        a.invalidateTopology = true;
        a.forceReposition = !dragging;
        a.markDirty = true;
        a.resetBackoff = true;
        a.sendDisplays = true;
        break;
    case SystemLifecycleEvent::SessionLock:
        a.setLocked = true;
        a.suspendRenderer = true;
        break;
    case SystemLifecycleEvent::SessionUnlock:
        a.setLocked = false;
        a.resetRenderer = true;
        a.invalidateTopology = true;
        a.forceReposition = !dragging;
        a.markDirty = true;
        a.resetBackoff = true;
        a.sendDisplays = true;
        break;
    case SystemLifecycleEvent::SessionConsoleConnect:
    case SystemLifecycleEvent::SessionRemoteConnect:
        a.resetRenderer = true;
        a.invalidateTopology = true;
        a.forceReposition = !dragging;
        a.markDirty = true;
        a.resetBackoff = true;
        a.sendDisplays = true;
        break;
    case SystemLifecycleEvent::SessionConsoleDisconnect:
    case SystemLifecycleEvent::SessionRemoteDisconnect:
        a.suspendRenderer = true;
        a.invalidateTopology = true;
        break;
    case SystemLifecycleEvent::DisplayChange:
    case SystemLifecycleEvent::WorkAreaChange:
        a.resetRenderer = true;
        a.invalidateTopology = true;
        a.forceReposition = !dragging;
        a.markDirty = true;
        a.resetBackoff = true;
        a.sendDisplays = true;
        break;
    case SystemLifecycleEvent::DeviceChange:
        a.invalidateTopology = true;
        break;
    case SystemLifecycleEvent::DpiChange:
        a.resetRenderer = true;
        a.invalidateTopology = true;
        a.forceReposition = !dragging;
        a.markDirty = true;
        a.resetBackoff = true;
        a.sendDisplays = true;
        break;
    case SystemLifecycleEvent::DragEnded:
        if (dpiChanged) {
            a.resetRenderer = true;
            a.markDirty = true;
            a.resetBackoff = true;
        }
        break;
    }
    return a;
}

// 多屏拓扑缓存与热拔插即时失效状态机（消除旧显示器滞留 2.5s 问题）
class TopologyCacheState {
public:
    static constexpr uint64_t kDefaultEnumIntervalMs = 2500;
    static constexpr uint64_t kDefaultProbeIntervalMs = 250;

    void invalidate() noexcept {
        topologyDirty_ = true;
        probesDirty_ = true;
    }

    void requestForceReset() noexcept {
        topologyDirty_ = true;
        probesDirty_ = true;
        pendingForceReset_ = true;
    }

    bool shouldRefreshMonitors(
        uint64_t nowMs,
        bool forceReset,
        bool cacheEmpty,
        uint64_t intervalMs = kDefaultEnumIntervalMs) const noexcept {
        if (forceReset || topologyDirty_ || pendingForceReset_ || cacheEmpty) {
            return true;
        }
        return (nowMs >= lastMonitorEnumMs_) && ((nowMs - lastMonitorEnumMs_) >= intervalMs);
    }

    bool shouldRefreshProbes(
        uint64_t nowMs,
        bool forceReset,
        uint64_t intervalMs = kDefaultProbeIntervalMs) const noexcept {
        if (forceReset || topologyDirty_ || probesDirty_ || pendingForceReset_) {
            return true;
        }
        return (nowMs >= lastProbeMs_) && ((nowMs - lastProbeMs_) >= intervalMs);
    }

    bool consumeForceReset(bool callerForceReset) noexcept {
        const bool effective = callerForceReset || pendingForceReset_;
        pendingForceReset_ = false;
        return effective;
    }

    void markMonitorsRefreshed(uint64_t nowMs) noexcept {
        lastMonitorEnumMs_ = nowMs;
        topologyDirty_ = false;
    }

    void markProbesRefreshed(uint64_t nowMs) noexcept {
        lastProbeMs_ = nowMs;
        probesDirty_ = false;
    }

    void reset() noexcept {
        topologyDirty_ = true;
        probesDirty_ = true;
        pendingForceReset_ = false;
        lastMonitorEnumMs_ = 0;
        lastProbeMs_ = 0;
    }

    bool isDirty() const noexcept { return topologyDirty_; }
    bool hasPendingForceReset() const noexcept { return pendingForceReset_; }

private:
    bool topologyDirty_ = true;
    bool probesDirty_ = true;
    bool pendingForceReset_ = false;
    uint64_t lastMonitorEnumMs_ = 0;
    uint64_t lastProbeMs_ = 0;
};

// 计算热拔插/拓扑变更后应立即销毁的过期副屏 ID 集合
inline std::vector<std::wstring> computeStaleMonitorIds(
    const std::set<std::wstring>& existingIds,
    const std::set<std::wstring>& activeIds) {
    std::vector<std::wstring> stale;
    for (const auto& id : existingIds) {
        if (!activeIds.contains(id)) {
            stale.push_back(id);
        }
    }
    return stale;
}

// 非常驻音乐窗口的显隐只改变整层透明度。中途反向时从上一帧接续，
// 只有已显示的音乐才允许延迟隐藏，避免把上一条通知或空白首帧留在桌面。
class MusicVisibility {
public:
    using Time = std::chrono::steady_clock::time_point;

    bool update(Time now, bool show, bool animate) noexcept {
        const float previous = opacity_;
        const float target = show ? 1.f : 0.f;
        if (!animate || (!show && !music_)) {
            opacity_ = target;
            from_ = target;
        } else if (show != showing_) {
            from_ = opacity_;
            start_ = now;
        }
        showing_ = show;
        music_ = animate;
        if (opacity_ == target) return previous != opacity_;

        const float elapsedMs = std::chrono::duration<float, std::milli>(now - start_).count();
        const float durationMs = show ? 180.f : 150.f;
        const float remaining = 1.f - std::clamp(elapsedMs / durationMs, 0.f, 1.f);
        opacity_ = std::lerp(target, from_, remaining * remaining * remaining);
        return previous != opacity_;
    }

    // 初始化显卡和字体的耗时不计入入场时长。
    void onFirstPresent(Time now) noexcept {
        if (showing_ && opacity_ == 0.f) start_ = now;
    }

    float opacity() const noexcept { return opacity_; }
    bool moving() const noexcept { return opacity_ != (showing_ ? 1.f : 0.f); }
    bool leaving() const noexcept { return !showing_ && opacity_ > 0.f; }
    bool acceptsInput() const noexcept { return showing_ && opacity_ > 0.f; }

private:
    Time start_{};
    float from_ = 0.f;
    float opacity_ = 0.f;
    bool showing_ = false;
    bool music_ = false;
};

// 副屏宿主首帧呈现门控：
// 严格禁止在首帧 renderer.draw() 成功前显示空弹窗，消除启动、恢复与 DPI 重建时的空白闪烁。
class HostPresentationGate {
public:
    void onWindowCreated() noexcept {
        firstFramePresented_ = false;
        windowVisible_ = false;
    }

    void onRendererReset() noexcept {
        firstFramePresented_ = false;
    }

    void onCleared() noexcept {
        firstFramePresented_ = false;
        windowVisible_ = false;
    }

    // syncPlacement 阶段绝不在首帧绘制完成前主动 SWP_SHOWWINDOW / ShowWindow
    bool shouldShowDuringSync() const noexcept {
        return firstFramePresented_ && windowVisible_;
    }

    // renderer.draw() 返回 true 后调用；若需要从隐藏切为 SW_SHOWNOACTIVATE 则返回 true
    bool onFramePresented() noexcept {
        firstFramePresented_ = true;
        if (!windowVisible_) {
            windowVisible_ = true;
            return true;
        }
        return false;
    }

    bool firstFramePresented() const noexcept { return firstFramePresented_; }
    bool isVisible() const noexcept { return windowVisible_; }

private:
    bool firstFramePresented_ = false;
    bool windowVisible_ = false;
};

// 运行时 DPI 清洗、命中测试坐标换算与物理像素输入区域计算（TaskbarHost / SideDockHost 共用）
inline uint32_t sanitizeDpi(uint32_t rawDpi) noexcept {
    if (rawDpi == 0) return 96u;
    return std::clamp<uint32_t>(rawDpi, 48u, 480u);
}

inline float dpiScale(uint32_t dpi) noexcept {
    return static_cast<float>(sanitizeDpi(dpi)) / 96.f;
}

inline float physicalToDip(int32_t physicalCoord, uint32_t dpi) noexcept {
    return static_cast<float>(physicalCoord) / dpiScale(dpi);
}

struct DipRect {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;
};

struct PhysicalRegionRect {
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
    int32_t cornerDiameter = 0;

    bool operator==(const PhysicalRegionRect&) const = default;
};

struct DpiTransitionResult {
    uint32_t dpi = 96u;
    bool changed = false;
    bool rebuildRenderer = false;
    bool invalidateRegionCache = false;

    bool operator==(const DpiTransitionResult&) const = default;
};

inline DpiTransitionResult evaluateRuntimeDpiChange(uint32_t currentDpi, uint32_t incomingDpi) noexcept {
    const uint32_t cur = sanitizeDpi(currentDpi);
    const uint32_t next = sanitizeDpi(incomingDpi);
    const bool changed = (next != cur);
    return {
        next,
        changed,
        changed,
        changed,
    };
}

inline PhysicalRegionRect computeTaskbarCapsuleRegionPx(
    const DipRect& hitCapsule,
    bool topDock,
    float canvasHeightDip,
    uint32_t dpi,
    int32_t guardPx = 2) noexcept {
    const float scale = dpiScale(dpi);
    PhysicalRegionRect r{};
    r.left = static_cast<int32_t>(std::floor(hitCapsule.left * scale)) - guardPx;
    r.top = topDock ? 0 : (static_cast<int32_t>(std::floor(hitCapsule.top * scale)) - guardPx);
    r.right = static_cast<int32_t>(std::ceil((hitCapsule.left + hitCapsule.width) * scale)) + guardPx;
    r.bottom = topDock
        ? (static_cast<int32_t>(std::ceil((hitCapsule.top + hitCapsule.height) * scale)) + guardPx)
        : static_cast<int32_t>(std::ceil(canvasHeightDip * scale));
    r.cornerDiameter = static_cast<int32_t>(std::lround(6.f * 2.f * scale)) + 2 * guardPx;
    return r;
}

inline PhysicalRegionRect computeTaskbarCardRegionPx(
    const DipRect& cardRect,
    uint32_t dpi,
    int32_t guardPx = 2) noexcept {
    const float scale = dpiScale(dpi);
    PhysicalRegionRect r{};
    r.left = static_cast<int32_t>(std::floor(cardRect.left * scale)) - guardPx;
    r.top = static_cast<int32_t>(std::floor(cardRect.top * scale)) - guardPx;
    r.right = static_cast<int32_t>(std::ceil((cardRect.left + cardRect.width) * scale)) + guardPx;
    r.bottom = static_cast<int32_t>(std::ceil((cardRect.top + cardRect.height) * scale)) + guardPx;
    r.cornerDiameter = static_cast<int32_t>(std::lround(24.f * 2.f * scale)) + 2 * guardPx;
    return r;
}

inline PhysicalRegionRect computeSideDockRegionPx(
    const DipRect& activeBox,
    uint32_t dpi,
    float guardDip = 14.f) noexcept {
    const float scale = dpiScale(dpi);
    const int32_t guardPx = static_cast<int32_t>(std::ceil(guardDip * scale));
    PhysicalRegionRect r{};
    r.left = std::max<int32_t>(0, static_cast<int32_t>(std::floor(activeBox.left * scale)) - guardPx);
    r.top = std::max<int32_t>(0, static_cast<int32_t>(std::floor(activeBox.top * scale)) - guardPx);
    r.right = static_cast<int32_t>(std::ceil((activeBox.left + activeBox.width) * scale)) + guardPx;
    r.bottom = static_cast<int32_t>(std::ceil((activeBox.top + activeBox.height) * scale)) + guardPx;
    r.cornerDiameter = 0;
    return r;
}

// 解耦「共享 D3D/D2D 设备」与「底部提示窗精简模式」的纯策略规划：
// - StandardIsland（主岛/副屏岛）：允许启用 WUC HostBackdropBrush，不施加 -104*scale 偏移，完整初始化几何体。
// - BottomHint（底部系统状态提示窗）：跳过 WUC，施加 -104*scale/-2*scale 偏移，窗口模式下清空背板后早退。
enum class SurfaceCompositionRole : uint8_t {
    StandardIsland,
    BottomHint,
};

struct SurfaceCompositionPlan {
    bool attemptWuc = true;
    bool applyBottomHintOffset = false;
    bool skipFullGeometryInit = false;

    bool operator==(const SurfaceCompositionPlan&) const = default;
};

inline constexpr SurfaceCompositionPlan planSurfaceComposition(
    SurfaceCompositionRole role,
    bool hasWindow) noexcept {
    const bool isBottomHint = (role == SurfaceCompositionRole::BottomHint);
    return SurfaceCompositionPlan{
        .attemptWuc = !isBottomHint,
        .applyBottomHintOffset = isBottomHint,
        .skipFullGeometryInit = isBottomHint && hasWindow,
    };
}

// 经典 IDCompositionDevice 逐级解析来源（避免主岛开启 WUC 导致 shared->composition 为空时解引用崩溃）
enum class ClassicCompositionSource : uint8_t {
    SharedResources,
    SharedRetainedDevice,
    OwnRetainedDevice,
    CreateFromDxgi,
};

inline constexpr ClassicCompositionSource resolveClassicCompositionSource(
    bool hasSharedResourcesComp,
    bool hasSharedRetainedComp,
    bool hasOwnRetainedComp) noexcept {
    if (hasSharedResourcesComp) return ClassicCompositionSource::SharedResources;
    if (hasSharedRetainedComp) return ClassicCompositionSource::SharedRetainedDevice;
    if (hasOwnRetainedComp) return ClassicCompositionSource::OwnRetainedDevice;
    return ClassicCompositionSource::CreateFromDxgi;
}

// Renderer::compactWidth 在 resources 或 activity 为空时的安全回退宽度
inline float fallbackCompactWidth(bool hasActivity, float cardCompactWidth, bool dual) noexcept {
    if (!hasActivity) {
        return dual ? 288.f : 250.f;
    }
    const float limit = dual ? 376.f : 476.f;
    const float baseWidth = std::min(limit, std::clamp(cardCompactWidth, 140.f, 480.f));
    return dual ? std::max(288.f, baseWidth) : baseWidth;
}

// 极窄任务栏场景下的安全胶囊宽度裁剪：杜绝 availableWidthDp < 180 时 std::clamp 区间倒置 UB
inline double clampTaskbarFullCapsuleWidthDp(double capsuleWidthDp, double availableWidthDp) noexcept {
    const double safeAvail = std::max(0.0, availableWidthDp);
    const double hi = std::min(640.0, safeAvail);
    if (hi < 180.0) {
        return hi;
    }
    return std::clamp(capsuleWidthDp, 180.0, hi);
}

// 极窄任务栏场景下的安全卡片左边界裁剪：确保 minCardLeft <= maxCardLeft，杜绝 std::clamp 区间倒置 UB
inline double clampTaskbarCardLeftPx(
    double desiredCardLeft,
    double tbLeft,
    double tbRight,
    double cardPx,
    double scale) noexcept {
    const double safeScale = std::max(1.0, scale);
    const double minCardLeft = tbLeft + 8.0 * safeScale;
    const double maxCardLeft = std::max(minCardLeft, tbRight - cardPx - 8.0 * safeScale);
    return std::clamp(desiredCardLeft, minCardLeft, maxCardLeft);
}

// 网易云极窄窗口下的进度条安全坐标裁剪：保证全部 std::clamp 调用满足 low <= high
struct NeteaseSeekCoords {
    double left = 0.0;
    double right = 0.0;
    int x = 1;
    int y = 1;
    int startX = 1;
};

inline std::optional<NeteaseSeekCoords> clampNeteaseSeekCoords(
    double trackLeft,
    double trackRight,
    double trackY,
    double fraction,
    int rectRight,
    int rectBottom,
    double scale) noexcept {
    if (rectRight < 4 || rectBottom < 4) {
        return std::nullopt;
    }
    const double safeScale = std::max(1.0, scale);
    const double safeFraction = std::clamp(fraction, 0.0, 1.0);
    // 保留至少 2px 进度条宽度：left <= rectRight - 3 确保 left + 2.0 <= rectRight - 1
    const double maxLeft = static_cast<double>(rectRight - 3);
    const double left = std::clamp(trackLeft, 0.0, maxLeft);
    const double minRight = left + 2.0;
    const double maxRight = std::max(minRight, static_cast<double>(rectRight - 1));
    const double right = std::clamp(trackRight, minRight, maxRight);
    const int maxY = std::max(1, rectBottom - 2);
    const int maxX = std::max(1, rectRight - 2);
    const int y = std::clamp<int>(static_cast<int>(std::lround(trackY)), 1, maxY);
    const int x = std::clamp<int>(static_cast<int>(std::lround(left + safeFraction * (right - left))), 1, maxX);
    const int safeLeft = static_cast<int>(std::ceil(left + 16.0 * safeScale));
    const int safeRight = static_cast<int>(std::floor(right - 16.0 * safeScale));
    const int startX = (safeLeft <= safeRight) ? std::clamp(x, safeLeft, safeRight) : x;
    return NeteaseSeekCoords{left, right, x, y, startX};
}

// WARP 软渲染降级后的硬件恢复重试退避状态机（纯 C++23）：
// 防止休眠唤醒 / TDR 瞬时失败后永久锁死 WARP，同时用有界指数退避防止无硬件 GPU 环境紧循环探测。
class HardwareRecoveryBackoff {
public:
    static constexpr std::size_t kBackoffLevels = 5;
    static constexpr std::array<uint64_t, kBackoffLevels> kDefaultScheduleMs{
        5000, 10000, 20000, 40000, 60000
    };

    explicit constexpr HardwareRecoveryBackoff(
        std::array<uint64_t, kBackoffLevels> scheduleMs = kDefaultScheduleMs) noexcept
        : scheduleMs_(scheduleMs) {}

    bool shouldRetryHardware(uint64_t nowMs) const noexcept {
        return !inBackoff_ || nowMs >= nextRetryMs_;
    }

    bool inBackoff(uint64_t nowMs) const noexcept {
        return inBackoff_ && nowMs < nextRetryMs_;
    }

    uint64_t recordWarpFallback(uint64_t nowMs) noexcept {
        const std::size_t idx = std::min<std::size_t>(consecutiveFallbacks_, kBackoffLevels - 1);
        const uint64_t delayMs = std::max<uint64_t>(1u, scheduleMs_[idx]);
        if (consecutiveFallbacks_ < UINT32_MAX) {
            ++consecutiveFallbacks_;
        }
        lastDelayMs_ = delayMs;
        nextRetryMs_ = (UINT64_MAX - nowMs < delayMs) ? UINT64_MAX : (nowMs + delayMs);
        inBackoff_ = true;
        return nextRetryMs_;
    }

    void recordHardwareSuccess() noexcept {
        consecutiveFallbacks_ = 0;
        lastDelayMs_ = 0;
        nextRetryMs_ = 0;
        inBackoff_ = false;
    }

    void reset() noexcept {
        recordHardwareSuccess();
    }

    uint32_t consecutiveFallbacks() const noexcept { return consecutiveFallbacks_; }
    uint64_t lastDelayMs() const noexcept { return lastDelayMs_; }
    uint64_t nextRetryMs() const noexcept { return nextRetryMs_; }

private:
    std::array<uint64_t, kBackoffLevels> scheduleMs_;
    uint32_t consecutiveFallbacks_ = 0;
    uint64_t lastDelayMs_ = 0;
    uint64_t nextRetryMs_ = 0;
    bool inBackoff_ = false;
};

/// 活跃态 WARP 硬件恢复到期判定（纯 C++23）：
/// 当渲染器当前处于活跃 WARP 软件渲染模式且退避窗口已到期时返回 true，驱动宿主重新探测硬件设备。
inline bool shouldAttemptActiveWarpHardwareRecovery(
    bool rendererActive,
    bool usingWarp,
    const HardwareRecoveryBackoff& backoff,
    uint64_t nowMs) noexcept {
    return rendererActive && usingWarp && backoff.shouldRetryHardware(nowMs);
}

/// 返回下一次活跃态 WARP 硬件恢复探测的到期时间戳（毫秒）；非 WARP 活跃态或未处于退避期时返回 nullopt。
inline std::optional<uint64_t> nextActiveWarpHardwareRecoveryMs(
    bool rendererActive,
    bool usingWarp,
    const HardwareRecoveryBackoff& backoff,
    uint64_t nowMs) noexcept {
    if (!rendererActive || !usingWarp || !backoff.inBackoff(nowMs)) {
        return std::nullopt;
    }
    return backoff.nextRetryMs();
}

/// 纯 C++23 灵动岛字体解析器：
/// - configuredFamily 为空或为默认占位（"Noto Sans SC" / "Default" / "默认" / "默认字体"）时，
///   保持原有默认回退链（日文假名 -> Noto Sans JP，CJK -> Noto Sans SC，拉丁/数字 -> Google Sans Flex），
///   且 useSystemCollection = false（走内置私有字体集）。
/// - configuredFamily 为有效自定义字体名时，优先使用用户指定字体；
///   若属于内置私有字体（Noto Sans SC / Noto Sans JP / Google Sans Flex / Space Mono / Doto），useSystemCollection = false，
///   否则 useSystemCollection = true（走系统字体集以支持任意已安装系统字体）。
struct ResolvedFontFamily {
    std::wstring family;
    bool useSystemCollection = false;

    bool operator==(const ResolvedFontFamily&) const = default;
};

inline std::wstring_view trimWideWhitespace(std::wstring_view value) noexcept {
    while (!value.empty() && (value.front() == L' ' || value.front() == L'\t' || value.front() == L'\r' || value.front() == L'\n')) {
        value.remove_prefix(1);
    }
    while (!value.empty() && (value.back() == L' ' || value.back() == L'\t' || value.back() == L'\r' || value.back() == L'\n')) {
        value.remove_suffix(1);
    }
    return value;
}

inline bool isDefaultIslandFontFamily(std::wstring_view configuredFamily) noexcept {
    const std::wstring_view trimmed = trimWideWhitespace(configuredFamily);
    return trimmed.empty() ||
        trimmed == L"Noto Sans SC" ||
        trimmed == L"Default" ||
        trimmed == L"default" ||
        trimmed == L"默认" ||
        trimmed == L"默认字体";
}

inline ResolvedFontFamily resolveIslandFontFamily(std::wstring_view configuredFamily, std::wstring_view text) {
    const std::wstring_view trimmed = trimWideWhitespace(configuredFamily);
    if (!isDefaultIslandFontFamily(trimmed)) {
        const bool isBundled =
            trimmed == L"Noto Sans JP" ||
            trimmed == L"Google Sans Flex" ||
            trimmed == L"Space Mono" ||
            trimmed == L"Doto";
        return ResolvedFontFamily{std::wstring(trimmed), !isBundled};
    }
    for (wchar_t point : text) {
        if (point >= 0x3040 && point <= 0x30ff) {
            return ResolvedFontFamily{L"Noto Sans JP", false};
        }
    }
    for (wchar_t point : text) {
        if (point >= 0x2e80) {
            return ResolvedFontFamily{L"Noto Sans SC", false};
        }
    }
    return ResolvedFontFamily{L"Google Sans Flex", false};
}

/// ResumeRenderer 纯 C++23 设备恢复与单次健康硬件重建编排结果。
struct ResumeDeviceOutcome {
    bool succeeded = false;
    bool usingWarp = false;
    bool droppedRemovedRetained = false;
    bool retriedFreshHardware = false;
    bool fellBackToWarp = false;
};

/// 纯 C++23 渲染器恢复决策状态机（供 Renderer::ResumeRenderer 行为与 Linux ASan/UBSan 单测共同验证）：
/// 1. 复用非 WARP retainedDevice 前先通过 shouldDropRetainedDevice(kHrOk, queryRemovedReason()) 预检，失效则立即丢弃；
/// 2. 处于 WARP 且退避到期时，暂存旧 WARP 设备并尝试新建硬件设备；
/// 3. 复用旧硬件设备建图失败时，先丢弃旧设备并单次新建全新硬件设备重试建图；仅当全新硬件再次失败时才降级 WARP 并记录退避。
template <
    class HasRetainedFn,
    class IsRetainedWarpFn,
    class QueryRemovedReasonFn,
    class DropRetainedFn,
    class StashWarpFn,
    class RestoreWarpFn,
    class HasStashedWarpFn,
    class CreateHardwareFn,
    class CreateWarpFn,
    class BuildResourcesFn>
inline ResumeDeviceOutcome orchestrateDeviceResume(
    bool ownsDevice,
    HardwareRecoveryBackoff& backoff,
    uint64_t nowMs,
    HasRetainedFn&& hasRetained,
    IsRetainedWarpFn&& isRetainedWarp,
    QueryRemovedReasonFn&& queryRemovedReason,
    DropRetainedFn&& dropRetained,
    StashWarpFn&& stashWarp,
    RestoreWarpFn&& restoreWarp,
    HasStashedWarpFn&& hasStashedWarp,
    CreateHardwareFn&& createHardware,
    CreateWarpFn&& createWarp,
    BuildResourcesFn&& buildResources,
    bool sharedDeviceIsWarp = false) {
    ResumeDeviceOutcome out{};

    // 1. 恢复前预检保留的非 WARP 硬件设备是否已失效（如休眠唤醒 / GPU TDR）
    if (ownsDevice && hasRetained() && !isRetainedWarp()) {
        const int32_t removedReason = queryRemovedReason();
        if (shouldDropRetainedDevice(kHrOk, removedReason)) {
            dropRetained();
            out.droppedRemovedRetained = true;
        }
    }

    // 2. 若之前降级至 WARP 且退避到期，暂存 WARP 设备并尝试切回硬件
    if (ownsDevice && hasRetained() && isRetainedWarp() && backoff.shouldRetryHardware(nowMs)) {
        stashWarp();
    }

    const bool reusedRetainedHardware = ownsDevice && hasRetained() && !isRetainedWarp();

    // 3. 若当前无设备，优先新建硬件设备
    if (ownsDevice && !hasRetained()) {
        if (!createHardware()) {
            if (hasStashedWarp()) {
                restoreWarp();
                backoff.recordWarpFallback(nowMs);
            } else {
                return out;
            }
        }
    }

    // 4. 使用当前设备建图
    if (buildResources()) {
        out.succeeded = true;
        if (ownsDevice && hasRetained()) {
            out.usingWarp = isRetainedWarp();
            if (isRetainedWarp()) {
                if (!backoff.inBackoff(nowMs)) {
                    backoff.recordWarpFallback(nowMs);
                }
            } else {
                backoff.recordHardwareSuccess();
            }
        } else if (!ownsDevice) {
            // 副屏切回主屏共享设备时释放残留的私有 WARP 设备，并在共享设备为硬件设备时重置退避，
            // 防止 usingWarp() 永久滞留 true 引发每帧销毁/重建交换链风暴。
            if (hasRetained()) {
                dropRetained();
            }
            if (!sharedDeviceIsWarp) {
                backoff.recordHardwareSuccess();
            } else if (!backoff.inBackoff(nowMs)) {
                backoff.recordWarpFallback(nowMs);
            }
            out.usingWarp = sharedDeviceIsWarp;
        } else {
            out.usingWarp = false;
        }
        return out;
    }

    if (!ownsDevice || !hasRetained()) {
        return out;
    }
    if (isRetainedWarp()) {
        backoff.recordWarpFallback(nowMs);
        out.usingWarp = true;
        return out;
    }

    // 5. 复用旧硬件设备建图失败：在降级 WARP 前先丢弃旧设备并单次尝试全新健康硬件设备
    if (reusedRetainedHardware) {
        out.retriedFreshHardware = true;
        dropRetained();
        if (createHardware() && buildResources()) {
            out.succeeded = true;
            out.usingWarp = hasRetained() && isRetainedWarp();
            if (out.usingWarp) {
                if (!backoff.inBackoff(nowMs)) {
                    backoff.recordWarpFallback(nowMs);
                }
            } else {
                backoff.recordHardwareSuccess();
            }
            return out;
        }
    }

    // 6. 全新硬件仍失败：记录退避并降级至 WARP（优先复用既有 WARP 设备）
    out.fellBackToWarp = true;
    backoff.recordWarpFallback(nowMs);
    if (hasStashedWarp()) {
        restoreWarp();
    } else if (!createWarp()) {
        return out;
    }
    out.usingWarp = true;
    out.succeeded = buildResources();
    return out;
}

} // namespace island::render_lifecycle
