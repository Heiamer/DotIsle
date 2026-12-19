#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::multi_monitor {

struct Rect {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;

    [[nodiscard]] constexpr std::int32_t width() const noexcept { return right > left ? right - left : 0; }
    [[nodiscard]] constexpr std::int32_t height() const noexcept { return bottom > top ? bottom - top : 0; }
    [[nodiscard]] constexpr bool valid() const noexcept { return right > left && bottom > top; }

    bool operator==(const Rect&) const = default;
};

struct MonitorDescriptor {
    std::string monitorId;
    std::string deviceName;
    std::string friendlyName;
    bool primary = false;
    Rect bounds{};
    Rect workArea{};
    std::uint32_t dpi = 96;
    bool fullscreenActive = false;
    bool focused = false;

    [[nodiscard]] double dpiScale() const noexcept { return dpi > 0 ? static_cast<double>(dpi) / 96.0 : 1.0; }

    bool operator==(const MonitorDescriptor&) const = default;
};

enum class MultiMonitorMode {
    PrimaryOnly = 0,
    FollowCursor = 1,
    IndependentPerMonitor = 2,
};

enum class IslandAnchor {
    TopCenter = 0,
    TopLeft = 1,
    TopRight = 2,
    LeftEdge = 3,
    RightEdge = 4,
    Taskbar = 5,
};

enum class VisibilityRule {
    AlwaysShow = 0,
    HideOnFullscreen = 1,
    OnlyWhenActive = 2,
};

enum class CardSyncMode {
    MirrorPrimary = 0,
    Independent = 1,
};

struct MonitorIslandPolicy {
    std::string monitorId;
    bool enabled = true;
    IslandAnchor anchor = IslandAnchor::TopCenter;
    std::int32_t offsetX = 0;
    std::int32_t offsetY = 0;
    VisibilityRule visibility = VisibilityRule::HideOnFullscreen;
    CardSyncMode syncMode = CardSyncMode::MirrorPrimary;
    std::vector<std::string> cardWhitelist;

    void clamp();
    bool operator==(const MonitorIslandPolicy&) const = default;
};

struct MultiMonitorConfig {
    MultiMonitorMode mode = MultiMonitorMode::PrimaryOnly;
    std::vector<MonitorIslandPolicy> monitors;

    [[nodiscard]] const MonitorIslandPolicy* findPolicy(std::string_view monitorId) const noexcept;
    [[nodiscard]] MonitorIslandPolicy policyFor(std::string_view monitorId) const;
    void upsertPolicy(MonitorIslandPolicy policy);
    void clamp();

    bool operator==(const MultiMonitorConfig&) const = default;
};

struct MonitorIslandInstance {
    std::string monitorId;
    std::string deviceName;
    std::string friendlyName;
    bool primary = false;
    bool visible = true;
    bool hiddenByFullscreen = false;
    bool hiddenByInactive = false;
    Rect bounds{};
    Rect workArea{};
    std::uint32_t dpi = 96;
    IslandAnchor anchor = IslandAnchor::TopCenter;
    std::int32_t offsetX = 0;
    std::int32_t offsetY = 0;
    VisibilityRule visibility = VisibilityRule::HideOnFullscreen;
    CardSyncMode syncMode = CardSyncMode::MirrorPrimary;
    std::vector<std::string> cardWhitelist;
    std::uint64_t geometryHash = 0;

    bool operator==(const MonitorIslandInstance&) const = default;
};

enum class InstanceAction {
    Create = 0,
    Update = 1,
    Hide = 2,
    Show = 3,
    Destroy = 4,
};

struct InstanceDelta {
    InstanceAction action = InstanceAction::Create;
    std::string monitorId;
    MonitorIslandInstance instance{};

    bool operator==(const InstanceDelta&) const = default;
};

struct MonitorIslandPlan {
    MultiMonitorMode mode = MultiMonitorMode::PrimaryOnly;
    std::string primaryMonitorId;
    std::string activeMonitorId;
    std::vector<MonitorIslandInstance> instances;
    std::vector<InstanceDelta> deltas;
    std::uint64_t revision = 0;

    [[nodiscard]] const MonitorIslandInstance* findInstance(std::string_view monitorId) const noexcept;
    [[nodiscard]] std::size_t visibleCount() const noexcept;
};

// Enum string conversions
[[nodiscard]] std::string_view toString(MultiMonitorMode mode) noexcept;
[[nodiscard]] MultiMonitorMode
parseMultiMonitorMode(std::string_view text, MultiMonitorMode fallback = MultiMonitorMode::PrimaryOnly) noexcept;

[[nodiscard]] std::string_view toString(IslandAnchor anchor) noexcept;
[[nodiscard]] IslandAnchor parseIslandAnchor(std::string_view text,
                                             IslandAnchor fallback = IslandAnchor::TopCenter) noexcept;

[[nodiscard]] std::string_view toString(VisibilityRule rule) noexcept;
[[nodiscard]] VisibilityRule parseVisibilityRule(std::string_view text,
                                                 VisibilityRule fallback = VisibilityRule::HideOnFullscreen) noexcept;

[[nodiscard]] std::string_view toString(CardSyncMode mode) noexcept;
[[nodiscard]] CardSyncMode parseCardSyncMode(std::string_view text,
                                             CardSyncMode fallback = CardSyncMode::MirrorPrimary) noexcept;

[[nodiscard]] std::string_view toString(InstanceAction action) noexcept;

// Pure C++23 JSON serialization/deserialization for `multiMonitor` settings section & IPC snapshots.
[[nodiscard]] std::string serializeConfigJson(const MultiMonitorConfig& config);
[[nodiscard]] MultiMonitorConfig parseConfigJson(std::string_view jsonText, const MultiMonitorConfig& fallback = {});

[[nodiscard]] std::string serializePlanJson(const MonitorIslandPlan& plan, const MultiMonitorConfig& config);

// Pure C++23 deterministic lifecycle coordinator (zero Win32 dependencies).
class MultiMonitorCoordinator {
public:
    MultiMonitorCoordinator() = default;

    [[nodiscard]] const MultiMonitorConfig& config() const noexcept { return config_; }
    [[nodiscard]] const std::vector<MonitorDescriptor>& topology() const noexcept { return topology_; }
    [[nodiscard]] const MonitorIslandPlan& currentPlan() const noexcept { return lastPlan_; }
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

    MonitorIslandPlan setConfig(MultiMonitorConfig config);
    MonitorIslandPlan setMode(MultiMonitorMode mode);
    MonitorIslandPlan upsertPolicy(MonitorIslandPolicy policy);
    MonitorIslandPlan updateTopology(std::vector<MonitorDescriptor> monitors);
    MonitorIslandPlan recompute();

    // Resolves the best target monitor ID for single-host fallback or active focus routing.
    [[nodiscard]] std::string resolveTargetMonitorId(std::string_view preferredId = {}) const;

private:
    MultiMonitorConfig config_{};
    std::vector<MonitorDescriptor> topology_{};
    MonitorIslandPlan lastPlan_{};
    std::uint64_t revision_ = 0;

    [[nodiscard]] static std::uint64_t computeGeometryHash(const MonitorIslandInstance& inst) noexcept;
};

} // namespace island::multi_monitor
