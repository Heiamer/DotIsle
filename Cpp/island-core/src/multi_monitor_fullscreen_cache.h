#pragma once

#include "fullscreen_guard.h"
#include "multimonitor_runtime_core.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace island::fullscreen {

/// 单个物理显示器的轻量描述符（用于按 HMONITOR 维度刷新与剪枝）。
struct MonitorDescriptor {
    MonitorId monitorId = 0;  ///< 显示器原生句柄数值标识（如 HMONITOR，0 表示无效）
    std::wstring displayKey;  ///< 显示器稳定标识（如 DeviceID）
    Rect bounds{};            ///< 显示器完整屏幕矩形
};

/// 单个显示器的全屏缓存查询结果（显式携带 valid，绝不在失效句柄上静默返回假状态）。
struct MonitorFullscreenStatus {
    bool valid = false;               ///< monitorId 是否存在于当前拓扑缓存中
    bool fullscreen = false;          ///< 是否应因全屏隐藏该屏副岛（EvaluationResult::active）
    bool fullscreenDetected = false;  ///< 该屏是否检测到全屏（即使 perMonitorFullscreenHide=false）
    WindowHandle triggerWindow = 0;   ///< 触发/维持全屏的窗口句柄
    TransitionReason reason = TransitionReason::Inactive;

    constexpr bool operator==(const MonitorFullscreenStatus&) const = default;
};

/// 多显示器异步全屏状态缓存（纯 C++23，无 Win32 依赖，支持多线程并发读写）。
/// - 按 MonitorId（HMONITOR）维度维护独立 FullscreenGuard 状态机实例；
/// - 由外部 WinEvent 钩子通过无锁 markDirty() 按需标脏，消除渲染线程每 250ms 同步 EnumWindows；
/// - 刷新时自动剪除热拔出/失效显示器，并对失效/复用/最小化/cloaked 记忆窗口自动重置。
class MultiMonitorFullscreenCache {
public:
    /// WinEvent 回调调用的无锁标脏入口。
    void markDirty() noexcept {
        dirty_.store(true, std::memory_order_release);
    }

    /// 是否需要重新评估全屏状态。
    bool isDirty() const noexcept {
        return dirty_.load(std::memory_order_acquire);
    }

    /// 显示拓扑变化（热插拔/DPI/唤醒）时标脏拓扑与全屏状态。
    void invalidateTopology() {
        markDirty();
    }

    /// 清空全部缓存与逐屏状态机（用于禁用多屏或彻底重置）。
    void clear() {
        std::unique_lock lock(mutex_);
        entries_.clear();
        activeMonitorId_ = 0;
        activeDisplayKey_.clear();
        // No secondary screen is active; a cleared cache must not keep the host rendering.
        dirty_.store(false, std::memory_order_release);
    }

    /// 按当前显示器列表与前台窗口快照刷新全部逐屏 FullscreenGuard。
    /// snapshotWindow(WindowHandle) 仅针对已记忆且非当前前台的触发窗口调用（O(M)，无 EnumWindows）；
    /// 当调用方在冷启动/拓扑变更/重置时提供可选 zOrderBaseline，则为无记忆触发窗的副屏建立初始 Z 序全屏基线。
    template <class SnapshotWindowFn>
    void refresh(
        std::span<const MonitorDescriptor> monitors,
        const WindowSnapshot& foreground,
        bool enabled,
        SnapshotWindowFn&& snapshotWindow,
        std::int32_t coverTolerancePx = 2,
        std::span<const mm_runtime::ZOrderWindowInfo> zOrderBaseline = {},
        std::span<const std::wstring> allowedProcesses = {}) {
        std::unique_lock lock(mutex_);

        // Consume only events already observed. A WinEvent during lookup belongs to the next pass.
        dirty_.exchange(false, std::memory_order_acq_rel);
        std::unordered_set<MonitorId> activeMonitors;
        activeMonitors.reserve(monitors.size());
        for (const auto& mon : monitors) {
            if (mon.monitorId == 0 || !mon.bounds.valid()) continue;
            activeMonitors.insert(mon.monitorId);
        }

        // 1. 立即剪除已拔出或失效的显示器条目，杜绝热插拔后残留假全屏状态
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (!activeMonitors.contains(it->first)) {
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }

        // 2. 更新活跃前台显示器标识
        activeMonitorId_ = (foreground.handle != 0 && foreground.exists && foreground.monitor != 0)
            ? foreground.monitor
            : 0;
        activeDisplayKey_.clear();

        // 3. 逐屏评估 FullscreenGuard（仅对非前台的记忆触发窗口做单窗口 O(1) 快照）
        for (const auto& mon : monitors) {
            if (mon.monitorId == 0 || !mon.bounds.valid()) continue;

            if (activeMonitorId_ != 0 && mon.monitorId == activeMonitorId_ && activeDisplayKey_.empty()) {
                activeDisplayKey_ = mon.displayKey;
            }

            auto& entry = entries_[mon.monitorId];
            entry.displayKey = mon.displayKey;
            entry.bounds = mon.bounds;

            EvaluationInput input{};
            input.enabled = enabled;
            input.islandMonitor = mon.monitorId;
            input.islandMonitorBounds = mon.bounds;
            input.coverTolerancePx = coverTolerancePx;
            input.foreground = foreground;
            input.allowedProcesses = allowedProcesses;

            if (enabled && entry.guard.triggerWindow() != 0) {
                const WindowHandle rememberedHandle = entry.guard.triggerWindow();
                if (foreground.handle == rememberedHandle && foreground.exists) {
                    input.remembered = foreground;
                } else {
                    input.remembered = snapshotWindow(rememberedHandle);
                }
            }

            EvaluationResult res = entry.guard.evaluate(input);
            if (enabled && !res.active && entry.guard.triggerWindow() == 0 && !zOrderBaseline.empty()) {
                const mm_runtime::RectPx monRectPx{
                    mon.bounds.left, mon.bounds.top, mon.bounds.right, mon.bounds.bottom};
                if (const auto baselineHit = mm_runtime::findMonitorFullscreenZOrderTrigger(
                        mon.monitorId, monRectPx, std::nullopt, zOrderBaseline, coverTolerancePx);
                    baselineHit.has_value() && baselineHit->handle != 0) {
                    const WindowSnapshot baselineSnap =
                        (foreground.handle == baselineHit->handle && foreground.exists)
                            ? foreground
                            : snapshotWindow(baselineHit->handle);
                    const EvaluationResult seeded = entry.guard.seedFromBaseline(
                        baselineSnap, mon.monitorId, mon.bounds, coverTolerancePx, allowedProcesses);
                    if (seeded.active) {
                        res = seeded;
                    }
                }
            }
            entry.status = MonitorFullscreenStatus{
                true,
                res.active,
                res.fullscreenDetected,
                res.triggerWindow,
                res.reason,
            };
        }

        ++generation_;
    }

    /// 按 MonitorId（HMONITOR）并发只读查询缓存的全屏状态。
    /// 若 monitorId 为 0 或已从拓扑剪除，返回 valid=false, fullscreen=false。
    MonitorFullscreenStatus queryByMonitor(MonitorId monitorId) const {
        if (monitorId == 0) {
            return MonitorFullscreenStatus{};
        }
        std::shared_lock lock(mutex_);
        const auto it = entries_.find(monitorId);
        if (it == entries_.end()) {
            return MonitorFullscreenStatus{};
        }
        return it->second.status;
    }

    /// 便捷查询：仅当 monitorId 有效且处于全屏免打扰时返回 true。
    bool isFullscreen(MonitorId monitorId) const {
        const auto st = queryByMonitor(monitorId);
        return st.valid && st.fullscreen;
    }

    /// 导出 displayKey -> fullscreen 映射，供 planSecondaryIslands() 直接消费。
    std::map<std::wstring, bool> snapshotByDisplayKey() const {
        std::shared_lock lock(mutex_);
        std::map<std::wstring, bool> out;
        for (const auto& [monId, entry] : entries_) {
            (void)monId;
            if (!entry.displayKey.empty()) {
                out[entry.displayKey] = entry.status.valid && entry.status.fullscreen;
            }
        }
        return out;
    }

    /// 获取最近一次刷新记录的前台活跃显示器稳定键。
    std::wstring activeDisplayKey() const {
        std::shared_lock lock(mutex_);
        return activeDisplayKey_;
    }

    /// 获取最近一次刷新记录的前台活跃显示器 MonitorId。
    MonitorId activeMonitorId() const {
        std::shared_lock lock(mutex_);
        return activeMonitorId_;
    }

    /// 返回所有处于全屏状态的记忆触发窗口集合（去重，可排除指定窗口，如当前前台窗口），
    /// 供 Host 维护多屏全屏触发窗 WinEvent 钩子池，防止三屏及以上场景退出全屏漏恢复。
    std::vector<WindowHandle> activeTriggerWindows(WindowHandle excludeWindow = 0) const {
        std::shared_lock lock(mutex_);
        std::vector<WindowHandle> out;
        for (const auto& [monId, entry] : entries_) {
            (void)monId;
            const WindowHandle trig = entry.status.triggerWindow;
            if (entry.status.valid && entry.status.fullscreen && trig != 0 && trig != excludeWindow) {
                if (std::find(out.begin(), out.end(), trig) == out.end()) {
                    out.push_back(trig);
                }
            }
        }
        return out;
    }

    /// 返回任一处于全屏状态的记忆触发窗口（可排除指定窗口，如当前前台或主屏触发窗口），
    /// 供 Host 挂载作用域 WinEvent 钩子监听副屏非前台全屏窗口的销毁/隐藏/位置变化。
    WindowHandle firstActiveTriggerWindow(WindowHandle excludeWindow = 0) const {
        const auto all = activeTriggerWindows(excludeWindow);
        return all.empty() ? 0 : all.front();
    }

    /// 当前缓存追踪的物理显示器数量。
    std::size_t monitorCount() const {
        std::shared_lock lock(mutex_);
        return entries_.size();
    }

    /// 单调递增的刷新代数（用于诊断与测试验证零多余刷新）。
    std::uint64_t generation() const {
        std::shared_lock lock(mutex_);
        return generation_;
    }

private:
    struct MonitorEntry {
        std::wstring displayKey;
        Rect bounds{};
        FullscreenGuard guard{};
        MonitorFullscreenStatus status{};
    };

    mutable std::shared_mutex mutex_;
    std::unordered_map<MonitorId, MonitorEntry> entries_;
    MonitorId activeMonitorId_ = 0;
    std::wstring activeDisplayKey_;
    std::uint64_t generation_ = 0;
    std::atomic<bool> dirty_{true};
};

} // namespace island::fullscreen
