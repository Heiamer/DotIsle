#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace island::desktop_widget {

struct RectInt {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    constexpr int width() const noexcept { return right - left; }
    constexpr int height() const noexcept { return bottom - top; }
    constexpr bool valid() const noexcept { return right > left && bottom > top; }
    constexpr bool containsPoint(int x, int y) const noexcept {
        return x >= left && x < right && y >= top && y < bottom;
    }
    constexpr bool operator==(const RectInt&) const noexcept = default;
};

struct WidgetDisplayDescriptor {
    std::string id;
    std::string device;
    RectInt workArea{};
    RectInt monitorBounds{};
    bool primary = false;
    std::uint32_t dpi = 96;
};

struct PendingWidgetPosition {
    std::string id;
    int x = 0;
    int y = 0;
    std::string displayId;
    std::uint64_t updatedAtMs = 0;
};

// Pure C++23 debounced & deduplicated coordinate persistence queue.
// Ensures auto-arranged / collision-resolved widget coordinates are written back
// to persistent settings without flooding IPC on every frame and without losing
// coordinates on restart or shutdown.
class WidgetPositionPersistQueue {
public:
    explicit WidgetPositionPersistQueue(std::uint64_t debounceMs = 250) noexcept
        : debounceMs_(debounceMs) {}

    void enqueue(std::string id, int x, int y, std::string displayId, std::uint64_t nowMs) {
        if (id.empty()) return;
        PendingWidgetPosition entry{};
        entry.id = id;
        entry.x = x;
        entry.y = y;
        entry.displayId = std::move(displayId);
        entry.updatedAtMs = nowMs;
        pending_[std::move(id)] = std::move(entry);
    }

    // Clears a pending write if the persisted snapshot already matches (x, y)
    // and displayId, avoiding redundant writebacks.
    void acknowledgeSaved(const std::string& id, int savedX, int savedY, const std::string& savedDisplayId) {
        auto it = pending_.find(id);
        if (it == pending_.end()) return;
        if (it->second.x == savedX && it->second.y == savedY &&
            (it->second.displayId.empty() || it->second.displayId == savedDisplayId)) {
            pending_.erase(it);
        }
    }

    void remove(const std::string& id) {
        pending_.erase(id);
    }

    bool empty() const noexcept { return pending_.empty(); }
    std::size_t size() const noexcept { return pending_.size(); }
    std::uint64_t debounceMs() const noexcept { return debounceMs_; }

    // Collects all entries whose debounce window has elapsed and removes them from the queue.
    std::vector<PendingWidgetPosition> collectDue(std::uint64_t nowMs) {
        std::vector<PendingWidgetPosition> due;
        for (auto it = pending_.begin(); it != pending_.end();) {
            const std::uint64_t elapsed = nowMs >= it->second.updatedAtMs ? (nowMs - it->second.updatedAtMs) : 0ULL;
            if (elapsed >= debounceMs_) {
                due.push_back(std::move(it->second));
                it = pending_.erase(it);
            } else {
                ++it;
            }
        }
        std::sort(due.begin(), due.end(), [](const PendingWidgetPosition& a, const PendingWidgetPosition& b) {
            return a.id < b.id;
        });
        return due;
    }

    // Flushes all pending entries immediately (e.g., on WM_ENDSESSION / shutdown).
    std::vector<PendingWidgetPosition> flushAll() {
        std::vector<PendingWidgetPosition> out;
        out.reserve(pending_.size());
        for (auto& [_, entry] : pending_) {
            out.push_back(std::move(entry));
        }
        pending_.clear();
        std::sort(out.begin(), out.end(), [](const PendingWidgetPosition& a, const PendingWidgetPosition& b) {
            return a.id < b.id;
        });
        return out;
    }

    // Computes the minimum wait time until the next pending entry becomes due.
    std::optional<std::uint32_t> nextWaitMs(std::uint64_t nowMs) const noexcept {
        if (pending_.empty()) return std::nullopt;
        std::uint64_t best = std::numeric_limits<std::uint64_t>::max();
        for (const auto& [_, entry] : pending_) {
            const std::uint64_t elapsed = nowMs >= entry.updatedAtMs ? (nowMs - entry.updatedAtMs) : 0ULL;
            const std::uint64_t rem = elapsed >= debounceMs_ ? 0ULL : (debounceMs_ - elapsed);
            if (rem < best) best = rem;
        }
        if (best > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
            return std::numeric_limits<std::uint32_t>::max();
        }
        return static_cast<std::uint32_t>(best);
    }

private:
    std::uint64_t debounceMs_ = 250;
    std::unordered_map<std::string, PendingWidgetPosition> pending_;
};

inline bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return true;
}

inline bool displayDescriptorMatchesId(const WidgetDisplayDescriptor& display, std::string_view savedDisplayId) noexcept {
    if (savedDisplayId.empty()) return false;
    return (!display.id.empty() && equalsIgnoreCaseAscii(savedDisplayId, display.id)) ||
           (!display.device.empty() && equalsIgnoreCaseAscii(savedDisplayId, display.device));
}

struct TargetMonitorMatch {
    std::optional<WidgetDisplayDescriptor> monitor;
    bool matchedSavedDisplay = false;
};

// Resolves the target monitor for a widget based on persisted displayPosition.display
// (matching either display id or device name case-insensitively), falling back to
// the monitor containing fallbackX/fallbackY, then to the primary monitor.
// matchedSavedDisplay is true only when the saved id/device is currently present.
inline TargetMonitorMatch resolveTargetMonitorMatch(
    const std::vector<WidgetDisplayDescriptor>& displays,
    std::string_view savedDisplayId,
    int fallbackX,
    int fallbackY) {
    TargetMonitorMatch result;
    if (displays.empty()) return result;

    if (!savedDisplayId.empty()) {
        for (const auto& d : displays) {
            if (!d.workArea.valid()) continue;
            if (displayDescriptorMatchesId(d, savedDisplayId)) {
                result.monitor = d;
                result.matchedSavedDisplay = true;
                return result;
            }
        }
    }

    for (const auto& d : displays) {
        if (!d.workArea.valid()) continue;
        if (d.monitorBounds.valid() ? d.monitorBounds.containsPoint(fallbackX, fallbackY)
                                    : d.workArea.containsPoint(fallbackX, fallbackY)) {
            result.monitor = d;
            return result;
        }
    }

    for (const auto& d : displays) {
        if (d.primary && d.workArea.valid()) {
            result.monitor = d;
            return result;
        }
    }

    for (const auto& d : displays) {
        if (d.workArea.valid()) {
            result.monitor = d;
            return result;
        }
    }
    return result;
}

inline std::optional<WidgetDisplayDescriptor> resolveTargetMonitor(
    const std::vector<WidgetDisplayDescriptor>& displays,
    std::string_view savedDisplayId,
    int fallbackX,
    int fallbackY) {
    return resolveTargetMonitorMatch(displays, savedDisplayId, fallbackX, fallbackY).monitor;
}

// Display id that may be written back after placement.
// Widgets without an explicit targetDisplay stay unpinned so cross-monitor drags
// are not snapped back. When a saved monitor is temporarily missing, keep the
// original id so reconnecting that monitor restores the widget there.
inline std::string persistableDisplayId(
    std::string_view savedTargetDisplay,
    const TargetMonitorMatch& resolved) {
    if (savedTargetDisplay.empty()) return {};
    if (!resolved.matchedSavedDisplay) return std::string(savedTargetDisplay);
    if (resolved.monitor && !resolved.monitor->id.empty()) return resolved.monitor->id;
    return std::string(savedTargetDisplay);
}

inline bool shouldProjectOntoSavedMonitor(
    std::string_view savedTargetDisplay,
    const TargetMonitorMatch& resolved) noexcept {
    return !savedTargetDisplay.empty() && resolved.matchedSavedDisplay && resolved.monitor.has_value();
}

// Hidden smart-stack members must not occupy collision slots during drag or placement.
inline bool widgetOccupiesCollisionSlot(bool stackVisible) noexcept {
    return stackVisible;
}

struct ArrangeWidgetEntry {
    std::string id;
    std::string stackId;
    bool stackVisible = true;
    bool locked = false;
};

struct ArrangeFilterResult {
    std::vector<std::string> lockedIds;
    std::vector<std::string> movableIds;
};

// 叠放感知的整理筛选：跳过叠放内隐藏成员，仅将可见主卡纳入锁定占位与网格重排。
inline ArrangeFilterResult filterWidgetsForArrange(const std::vector<ArrangeWidgetEntry>& entries) {
    ArrangeFilterResult out{};
    for (const auto& e : entries) {
        if (e.id.empty() || !widgetOccupiesCollisionSlot(e.stackVisible)) {
            continue;
        }
        if (e.locked) {
            out.lockedIds.push_back(e.id);
        } else {
            out.movableIds.push_back(e.id);
        }
    }
    return out;
}

struct StackFollowerSyncUpdate {
    std::string id;
    int x = 0;
    int y = 0;
    std::string targetDisplay;
};

// 主卡完成整理或跨屏迁移后，为同 stackId 的隐藏成员生成坐标与目标显示器同步更新。
inline std::vector<StackFollowerSyncUpdate> computeStackFollowerSync(
    std::string_view leaderId,
    std::string_view stackId,
    int leaderX,
    int leaderY,
    std::string_view targetDisplay,
    const std::vector<ArrangeWidgetEntry>& allEntries) {
    std::vector<StackFollowerSyncUpdate> out;
    if (stackId.empty()) return out;
    for (const auto& e : allEntries) {
        if (e.id.empty() || e.id == leaderId || e.stackId != stackId) continue;
        out.push_back(StackFollowerSyncUpdate{e.id, leaderX, leaderY, std::string(targetDisplay)});
    }
    return out;
}

// Local saved coordinates may be treated as persisted only after the IPC write succeeds.
inline bool persistWriteCommitted(bool writeSucceeded) noexcept {
    return writeSucceeded;
}

// Projects a widget's top-left point into targetWorkArea if it is outside.
inline void projectPointIntoWorkArea(int& x, int& y, int width, int height, const RectInt& workArea) noexcept {
    if (!workArea.valid()) return;
    const int maxX = std::max(workArea.left, workArea.right - std::max(0, width));
    const int maxY = std::max(workArea.top, workArea.bottom - std::max(0, height));
    x = std::clamp(x, workArea.left, maxX);
    y = std::clamp(y, workArea.top, maxY);
}

inline std::uint32_t sanitizeWidgetDpi(std::uint32_t rawDpi) noexcept {
    if (rawDpi == 0u) return 96u;
    return std::clamp<std::uint32_t>(rawDpi, 96u, 480u);
}

struct PlacementDpiPrepResult {
    std::uint32_t dpi = 96u;
    bool dpiChanged = false;
    RectInt workArea{};
    int x = 0;
    int y = 0;
    int pixelWidth = 1;
    int pixelHeight = 1;
    float effectiveScale = 1.0f;
    bool projected = false;
};

// 混合 DPI 热插拔重连落位前准备：
// 命中 targetMatch.monitor 后，先将组件 DPI 同步为目标屏 DPI 并重算目标像素尺寸与有效缩放，
// 再执行 projectPointIntoWorkArea 与后续网格避让，彻底消除“先按旧 DPI 落位再按新 DPI 改窗尺寸”导致的重叠与越界。
inline PlacementDpiPrepResult prepareTargetMonitorPlacement(
    int currentX,
    int currentY,
    std::uint32_t currentDpi,
    int logicalWidth,
    int logicalHeight,
    float userScale,
    std::string_view savedTargetDisplay,
    const TargetMonitorMatch& targetMatch,
    const RectInt& fallbackWorkArea) noexcept {
    PlacementDpiPrepResult res{};
    res.x = currentX;
    res.y = currentY;
    res.dpi = sanitizeWidgetDpi(currentDpi);
    res.workArea = fallbackWorkArea;

    if (targetMatch.monitor) {
        if (targetMatch.monitor->workArea.valid()) {
            res.workArea = targetMatch.monitor->workArea;
        }
        if (targetMatch.monitor->dpi > 0u) {
            const std::uint32_t targetDpi = sanitizeWidgetDpi(targetMatch.monitor->dpi);
            if (targetDpi != res.dpi) {
                res.dpi = targetDpi;
                res.dpiChanged = true;
            }
        }
    }

    const float clampedScale = std::clamp(userScale, 0.75f, 2.0f);
    res.effectiveScale = clampedScale * (static_cast<float>(res.dpi) / 96.0f);
    res.pixelWidth = std::max(1, static_cast<int>(static_cast<float>(std::max(1, logicalWidth)) * res.effectiveScale + 0.5f));
    res.pixelHeight = std::max(1, static_cast<int>(static_cast<float>(std::max(1, logicalHeight)) * res.effectiveScale + 0.5f));

    if (targetMatch.monitor && shouldProjectOntoSavedMonitor(savedTargetDisplay, targetMatch)) {
        projectPointIntoWorkArea(res.x, res.y, res.pixelWidth, res.pixelHeight, targetMatch.monitor->workArea);
        res.projected = true;
    }
    return res;
}

// 整理排列（arrangeWidgets）同屏匹配必须比较未扣除桌面边距的原始显示器工作区，
// 再以扣除安全边距后的有效矩形作为网格排布边界，避免非零边距下 EqualRect 恒为 false。
inline constexpr bool isSameRawWorkArea(const RectInt& peerRawWorkArea, const RectInt& ownerRawWorkArea) noexcept {
    return peerRawWorkArea.valid() && peerRawWorkArea == ownerRawWorkArea;
}

struct SmartStackMember {
    std::string id;
    std::string stackId;
    int stackOrder = 0;
    bool hidden = false;
};

struct SmartStackDecision {
    bool visible = true;
    bool inStack = false;
    std::string activeMemberId;
    int stackSize = 1;
    int memberIndex = 0;
};

// Resolves smart stack visibility and ordering for desktop widgets.
// Members sharing a non-empty stackId with >= 2 visible items collapse into a single
// active slot (sorted by stackOrder ascending, then id ascending) so inactive peers
// do not trigger spurious collision-avoidance shifts.
inline std::unordered_map<std::string, SmartStackDecision> resolveSmartStackVisibility(
    const std::vector<SmartStackMember>& members,
    const std::unordered_map<std::string, std::string>& activeOverrideByStack = {}) {
    std::unordered_map<std::string, SmartStackDecision> result;
    std::map<std::string, std::vector<const SmartStackMember*>> groups;

    for (const auto& m : members) {
        if (m.id.empty()) continue;
        if (m.hidden) {
            result[m.id] = SmartStackDecision{false, !m.stackId.empty(), "", 0, 0};
            continue;
        }
        if (m.stackId.empty()) {
            result[m.id] = SmartStackDecision{true, false, m.id, 1, 0};
            continue;
        }
        groups[m.stackId].push_back(&m);
    }

    for (auto& [stackId, list] : groups) {
        std::sort(list.begin(), list.end(), [](const SmartStackMember* a, const SmartStackMember* b) {
            if (a->stackOrder != b->stackOrder) return a->stackOrder < b->stackOrder;
            return a->id < b->id;
        });

        const int stackSize = static_cast<int>(list.size());
        std::string activeId = list.front()->id;
        if (auto it = activeOverrideByStack.find(stackId); it != activeOverrideByStack.end() && !it->second.empty()) {
            for (const auto* item : list) {
                if (item->id == it->second) {
                    activeId = item->id;
                    break;
                }
            }
        }

        for (int idx = 0; idx < stackSize; ++idx) {
            const auto* item = list[static_cast<std::size_t>(idx)];
            SmartStackDecision d{};
            d.inStack = stackSize >= 2;
            d.visible = (stackSize < 2) || (item->id == activeId);
            d.activeMemberId = activeId;
            d.stackSize = stackSize;
            d.memberIndex = idx;
            result[item->id] = std::move(d);
        }
    }

    return result;
}

// Parses appFolder grid mode configuration (config.caption or config.gridMode).
// Supports "9", "3x3", "3×3", "3*3" (case-insensitive, trimmed) -> 3 (3x3 grid = 9 slots).
// Defaults to 2 (2x2 grid = 4 slots).
inline int resolveAppFolderGridSide(std::string_view rawMode) noexcept {
    std::size_t start = 0;
    while (start < rawMode.size() && std::isspace(static_cast<unsigned char>(rawMode[start]))) ++start;
    std::size_t end = rawMode.size();
    while (end > start && std::isspace(static_cast<unsigned char>(rawMode[end - 1]))) --end;
    const std::string_view trimmed = rawMode.substr(start, end - start);
    if (trimmed.empty()) return 2;
    if (trimmed == "9" ||
        equalsIgnoreCaseAscii(trimmed, "3x3") ||
        trimmed == "3\xC3\x97" "3" ||
        trimmed == "3*3") {
        return 3;
    }
    return 2;
}

inline int resolveAppFolderGridSide(std::wstring_view rawMode) noexcept {
    std::size_t start = 0;
    while (start < rawMode.size() && (rawMode[start] == L' ' || rawMode[start] == L'\t' || rawMode[start] == L'\r' || rawMode[start] == L'\n')) ++start;
    std::size_t end = rawMode.size();
    while (end > start && (rawMode[end - 1] == L' ' || rawMode[end - 1] == L'\t' || rawMode[end - 1] == L'\r' || rawMode[end - 1] == L'\n')) --end;
    const std::wstring_view trimmed = rawMode.substr(start, end - start);
    if (trimmed.empty()) return 2;
    if (trimmed == L"9" ||
        trimmed == L"3x3" || trimmed == L"3X3" ||
        trimmed == L"3\u00D73" ||
        trimmed == L"3*3") {
        return 3;
    }
    return 2;
}

// Decides whether a widget's placed coordinate must be enqueued for persistent writeback.
inline bool shouldPersistPlacedPosition(
    int placedX,
    int placedY,
    int savedX,
    int savedY,
    bool hadSavedCoordinates,
    std::string_view resolvedDisplayId,
    std::string_view savedDisplayId) noexcept {
    if (!hadSavedCoordinates) return true;
    if (placedX != savedX || placedY != savedY) return true;
    if (!resolvedDisplayId.empty() && !equalsIgnoreCaseAscii(resolvedDisplayId, savedDisplayId)) return true;
    return false;
}

} // namespace island::desktop_widget
