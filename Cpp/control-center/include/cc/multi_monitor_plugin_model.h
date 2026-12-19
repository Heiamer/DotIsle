#pragma once

#include "cc/json.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

struct MonitorIslandPolicyItem {
    std::string monitorId;
    bool enabled = true;
    std::string anchor = "TopCenter";            // TopCenter | TopLeft | TopRight | LeftEdge | RightEdge | Taskbar
    int offsetX = 0;                             // -2000..2000
    int offsetY = 0;                             // -2000..2000
    std::string visibility = "HideOnFullscreen"; // AlwaysShow | HideOnFullscreen | OnlyWhenActive
    std::string syncMode = "MirrorPrimary";      // MirrorPrimary | Independent
    std::vector<std::string> cardWhitelist{};

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    static MonitorIslandPolicyItem fromJson(const JsonValue& obj);
    bool operator==(const MonitorIslandPolicyItem&) const = default;
};

struct MultiMonitorSettings {
    std::string mode = "PrimaryOnly"; // PrimaryOnly | FollowCursor | IndependentPerMonitor
    std::vector<MonitorIslandPolicyItem> monitors{};

    [[nodiscard]] const MonitorIslandPolicyItem* findPolicy(std::string_view monitorId) const noexcept;
    [[nodiscard]] MonitorIslandPolicyItem policyFor(std::string_view monitorId) const;
    void upsertPolicy(MonitorIslandPolicyItem policy);
    void clamp();

    [[nodiscard]] JsonValue toJson() const;
    static MultiMonitorSettings fromJson(const JsonValue& obj, const MultiMonitorSettings& fallback);
    static MultiMonitorSettings fromJson(const JsonValue& obj) { return fromJson(obj, MultiMonitorSettings{}); }
    bool operator==(const MultiMonitorSettings&) const = default;
};

struct PluginCardManifestItem {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    std::vector<std::string> permissions{};
    std::string entryType = "ipc";
    int refreshIntervalMs = 5000;
    bool defaultEnabled = true;
    bool enabled = true;
    std::string error;
    int activeCardCount = 0;

    static PluginCardManifestItem fromJson(const JsonValue& obj);
    bool operator==(const PluginCardManifestItem&) const = default;
};

struct PluginCardActionItem {
    std::string id;
    std::string label;
    std::string style = "default";
    bool enabled = true;

    [[nodiscard]] JsonValue toJson() const;
    static PluginCardActionItem fromJson(const JsonValue& obj);
    bool operator==(const PluginCardActionItem&) const = default;
};

struct PluginCardRuntimeItem {
    std::string cardId;
    std::string pluginId;
    std::string title;
    std::string subtitle;
    std::string badge;
    double progress = -1.0;
    std::string accentColor;
    std::string compactText;
    std::vector<PluginCardActionItem> actions{};
    std::int64_t expiresInMs = 0;

    static PluginCardRuntimeItem fromJson(const JsonValue& obj);
    bool operator==(const PluginCardRuntimeItem&) const = default;
};

struct PluginSettings {
    std::map<std::string, bool> enabledOverrides{};

    [[nodiscard]] bool isEnabled(std::string_view pluginId, bool defaultEnabled = true) const noexcept;
    void setEnabled(std::string_view pluginId, bool enabled);
    void clamp();

    [[nodiscard]] JsonValue toJson() const;
    static PluginSettings fromJson(const JsonValue& obj, const PluginSettings& fallback);
    static PluginSettings fromJson(const JsonValue& obj) { return fromJson(obj, PluginSettings{}); }
    bool operator==(const PluginSettings&) const = default;
};

// Localization & index helpers for UI
[[nodiscard]] int multiMonitorModeIndex(std::string_view mode) noexcept;
[[nodiscard]] std::string_view multiMonitorModeFromIndex(int index) noexcept;
[[nodiscard]] std::string_view multiMonitorModeLabel(std::string_view mode) noexcept;
[[nodiscard]] std::string_view visibilityRuleLabel(std::string_view rule) noexcept;
[[nodiscard]] std::string_view cardSyncModeLabel(std::string_view syncMode) noexcept;
[[nodiscard]] std::string formatPermissionsSummary(const std::vector<std::string>& permissions);

// Offline local plugin directory discovery (<dataDir>/plugins/<id>/manifest.json) with strict traversal protection.
[[nodiscard]] std::vector<PluginCardManifestItem> discoverLocalPlugins(const std::filesystem::path& dataDir,
                                                                       const PluginSettings& pluginSettings);

} // namespace dotisle::cc
