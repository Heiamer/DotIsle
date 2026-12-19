#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::plugin_cards {

inline constexpr std::size_t kMaxDiscoveredPlugins = 64;
inline constexpr std::size_t kMaxActivePluginCards = 32;
inline constexpr std::size_t kMaxCardActions = 4;
inline constexpr std::size_t kMaxActionEventQueue = 64;
inline constexpr std::size_t kMaxManifestBytes = 64u * 1024u;
inline constexpr std::uint32_t kDefaultRefreshIntervalMs = 5000;
inline constexpr std::uint32_t kDefaultCardTtlSeconds = 60;
inline constexpr std::uint32_t kMaxCardTtlSeconds = 86400;

struct PluginManifest {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    std::vector<std::string> permissions;
    std::string entryType = "ipc"; // "ipc" | "state-file" | "command" | "card"
    std::uint32_t refreshIntervalMs = kDefaultRefreshIntervalMs;
    bool defaultEnabled = true;

    // Runtime fields
    std::string directoryPath;
    bool enabled = true;
    std::string error;

    bool operator==(const PluginManifest&) const = default;
};

struct PluginCardAction {
    std::string id;
    std::string label;
    std::string style = "default"; // "default" | "primary" | "danger"
    bool enabled = true;

    bool operator==(const PluginCardAction&) const = default;
};

struct PluginCardPayload {
    std::string cardId;
    std::string pluginId;
    std::string title;
    std::string subtitle;
    std::string badge;
    double progress = -1.0;  // -1.0 = omitted, else 0.0..1.0
    std::string accentColor; // optional #RRGGBB
    std::string compactText;
    std::vector<PluginCardAction> actions;
    std::uint32_t ttlSeconds = kDefaultCardTtlSeconds;

    // Runtime timestamps (milliseconds)
    std::int64_t createdAtMs = 0;
    std::int64_t updatedAtMs = 0;
    std::int64_t expiresAtMs = 0;

    bool operator==(const PluginCardPayload&) const = default;
};

struct PluginActionEvent {
    std::uint64_t sequence = 0;
    std::string pluginId;
    std::string cardId;
    std::string actionId;
    std::string payload;
    std::int64_t timestampMs = 0;

    bool operator==(const PluginActionEvent&) const = default;
};

struct ValidationResult {
    bool ok = false;
    std::string error;
};

struct PluginSettingsState {
    std::map<std::string, bool> enabledOverrides;

    bool operator==(const PluginSettingsState&) const = default;
};

// Strict validation helpers (zero Win32 dependencies).
[[nodiscard]] bool isValidPluginId(std::string_view id) noexcept;
[[nodiscard]] bool isValidPermissionToken(std::string_view token) noexcept;
[[nodiscard]] bool isValidHexColor(std::string_view color) noexcept;
[[nodiscard]] bool isSafePluginSubdir(const std::filesystem::path& pluginsRoot,
                                      const std::filesystem::path& candidateDir) noexcept;

[[nodiscard]] ValidationResult validateManifest(const PluginManifest& manifest);
[[nodiscard]] ValidationResult validateCardPayload(const PluginCardPayload& payload);

// Pure C++23 JSON helpers for manifest parsing, settings persistence, and IPC snapshots.
[[nodiscard]] bool parseManifestJson(std::string_view jsonText, PluginManifest& out, std::string* outError = nullptr);
[[nodiscard]] bool parseCardPayloadJson(std::string_view jsonText, PluginCardPayload& out,
                                        std::string* outError = nullptr);
[[nodiscard]] std::string serializeSettingsJson(const PluginSettingsState& settings);
[[nodiscard]] PluginSettingsState parseSettingsJson(std::string_view jsonText,
                                                    const PluginSettingsState& fallback = {});

// Pure C++23 Plugin & Custom Card Registry (zero Win32 dependencies).
class PluginCardRegistry {
public:
    PluginCardRegistry() = default;

    // Configures per-plugin push rate limit (default: 20 pushes per 10,000 ms).
    void setRateLimit(std::size_t maxPushesPerWindow, std::int64_t windowMs) noexcept;

    // Persisted enable/disable overrides (synced with Data/settings.json `plugins` section).
    void loadSettings(PluginSettingsState settings);
    [[nodiscard]] const PluginSettingsState& settings() const noexcept { return settings_; }

    // Scans <dataDir>/plugins/<plugin-id>/manifest.json with strict path traversal & schema checks.
    std::size_t discoverFromDirectory(const std::filesystem::path& dataDir);
    [[nodiscard]] const std::filesystem::path& pluginsDirectory() const noexcept { return pluginsDir_; }

    // Registers or updates a manifest directly (e.g. from tests or dynamic IPC registration).
    bool registerManifest(PluginManifest manifest, std::string* outError = nullptr);

    // Enable / disable a plugin (updates persisted overrides; disables & clears active cards when turned off).
    bool setPluginEnabled(std::string_view pluginId, bool enabled, std::string* outError = nullptr);
    [[nodiscard]] bool isPluginEnabled(std::string_view pluginId) const noexcept;

    // Push / update a custom card with validation, enabled-check, anti-spam rate limiting, and TTL.
    bool pushCard(PluginCardPayload payload, std::int64_t nowMs, std::string* outError = nullptr);

    // Remove a specific card or all cards for a plugin.
    bool removeCard(std::string_view pluginId, std::string_view cardId);
    std::size_t removeCardsByPlugin(std::string_view pluginId);

    // Expires cards whose expiresAtMs <= nowMs. Returns number of removed cards.
    std::size_t expireCards(std::int64_t nowMs);

    // Triggers an action button click on an active card and enqueues a structured PluginActionEvent.
    std::optional<PluginActionEvent> triggerAction(std::string_view pluginId, std::string_view cardId,
                                                   std::string_view actionId, std::int64_t nowMs,
                                                   std::string payload = {}, std::string* outError = nullptr);

    // Queries
    [[nodiscard]] std::vector<PluginManifest> manifests() const;
    [[nodiscard]] const PluginManifest* findManifest(std::string_view pluginId) const noexcept;
    [[nodiscard]] std::vector<PluginCardPayload> activeCards() const;
    [[nodiscard]] const PluginCardPayload* findCard(std::string_view pluginId, std::string_view cardId) const noexcept;
    [[nodiscard]] std::size_t activeCardCountForPlugin(std::string_view pluginId) const noexcept;
    [[nodiscard]] std::vector<PluginActionEvent> recentActionEvents() const;
    std::vector<PluginActionEvent> drainActionEvents();

    // Serializes the full runtime snapshot JSON for Named Pipe IPC (`pluginCards` node).
    [[nodiscard]] std::string serializeSnapshotJson(std::int64_t nowMs) const;

private:
    std::filesystem::path pluginsDir_;
    PluginSettingsState settings_{};
    std::map<std::string, PluginManifest> manifests_;
    std::map<std::string, PluginCardPayload> cards_;              // key: "<pluginId>:<cardId>"
    std::map<std::string, std::deque<std::int64_t>> pushHistory_; // per-plugin sliding window
    std::deque<PluginActionEvent> actionEvents_;
    std::uint64_t actionSequence_ = 0;
    std::size_t rateLimitMaxPushes_ = 20;
    std::int64_t rateLimitWindowMs_ = 10000;

    [[nodiscard]] static std::string cardKey(std::string_view pluginId, std::string_view cardId);
    [[nodiscard]] bool checkAndRecordRateLimit(const std::string& pluginId, std::int64_t nowMs);
};

} // namespace island::plugin_cards
