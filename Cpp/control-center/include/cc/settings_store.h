#pragma once

#include "cc/calendar_sync_model.h"
#include "cc/integrations_model.h"
#include "cc/json.h"
#include "cc/multi_monitor_plugin_model.h"
#include "cc/productivity_model.h"
#include "cc/system_model.h"
#include "cc/widget_catalog.h"

#include <filesystem>
#include <string>
#include <vector>

namespace dotisle::cc {

inline constexpr std::size_t kMaxSettingsFileBytes = 4u * 1024u * 1024u; // 4 MiB

struct PersistentBarSettings {
    bool enabled = false;
    std::string mode = "active_only";        // "active_only", "strip", "compact_idle", "edge_peek"
    std::string stripStyle = "pill_grouped"; // "pill_grouped", "stacked", "compact_line"
    std::string pillTheme = "auto";          // "auto", "dark", "light"
    bool showMedia = true;
    bool monetTint = true;
    bool mediaClickTogglePlay = false;
    bool showCpu = true;
    bool showGpu = true;
    bool showMemory = true;
    bool showNetwork = true;
    bool showClock = true;
    bool showWeather = true;
    bool showMic = true;
    bool showPin = true;
    bool compressOnMedia = false;
    bool avoidMaximized = false;
    int idleOpacity = 55; // 20..100
    std::vector<std::string> groupOrder{"media", "telemetry", "env"};

    void clamp();
    [[nodiscard]] JsonValue toJson() const;
    [[nodiscard]] static PersistentBarSettings fromJson(const JsonValue& obj, const PersistentBarSettings& fallback);
};

struct IslandSettings {
    // Core Island visibility & interaction
    bool alwaysOnTop = true;
    bool hideWhenFullscreen = true;
    bool animation = true;
    bool hoverExpand = false;
    bool clickAnywhereExpand = true;
    bool hideWhenPaused = true;

    // Docking & dimensions
    std::string dockMode = "Top"; // "Top", "Side", "Taskbar"
    int islandOpacity = 100;      // 30..100
    int compactWidth = 260;       // 180..420
    int capsuleCornerRadius = 21; // 8..32
    int fontSize = 14;            // 12..22

    // Lyrics & material
    std::string islandMaterial = "SmokedCrystal"; // "SmokedCrystal", "LightField", "AcrylicClassic"
    bool translation = true;
    bool compactTranslation = true;
    bool wordHighlight = true;
    bool chineseTwoLine = true;
    bool timerMonoDigits = true;
    bool reduceMotion = false;

    // Appearance & Monet dynamic color (Phase 3)
    std::string settingsTheme = "Light";            // "Light", "Dark", "System"
    std::string islandColorSource = "Content";      // "Content", "System", "Custom"
    std::string islandDynamicSeedColor = "#A9E6CD"; // #RRGGBB
    bool controlCenterMonetEnabled = true;
    std::string controlCenterCustomColor = "#9ABFE8"; // #RRGGBB
    std::string settingsLightAccentColor = "#2563EB"; // #RRGGBB
    std::string settingsDarkAccentColor = "#6EA8FF";  // #RRGGBB
    bool dynamicColorHighContrast = false;
    bool coverBackground = false;
    bool expandedMonetEnabled = true;
    bool lyricColorFromCover = true;
    bool expandedCoverOverlay = false;
    std::string expandedTextColor = "#FFFFFF";
    std::string expandedComponentColor = "#A9E6CD";
    std::string lyricProgressColor = "#DDF6FF";

    // Material frost, opacity, glow & expanded radius (Phase 3)
    int acrylicCardFrost = 40;     // 0..100
    int acrylicCardOpacity = 60;   // 0..100
    int acrylicCapsuleFrost = 40;  // 0..100
    int acrylicCapsuleOpacity = 0; // 0..100
    int expandedCornerRadius = 30; // Motion.Radius: 8..48
    bool musicGlowEnabled = false;
    bool musicLyricGlow = true;

    // Font family (Phase 3)
    std::string islandFontFamily; // "" = default Noto Sans SC

    // Desktop Widgets (Phase 2)
    bool widgetSystemEnabled = true;
    std::vector<DesktopWidgetItem> desktopWidgets{};

    // Integrations, Notifications & Mailbox (Phase 4)
    bool notificationsEnabled = true;
    bool pauseNotifications = false;
    bool notificationClickOpenApp = true;
    bool notificationHistoryEnabled = true;
    int notificationHistoryDays = 7; // 1..30
    bool notificationWhitelistEnabled = false;
    bool notificationBlacklistEnabled = false;
    std::vector<std::string> notificationAllowedApps{"QQNT", "QQ"};
    std::vector<std::string> notificationBlockedApps{};
    bool deviceRemindersEnabled = true;
    bool systemStateHintsEnabled = true;

    AiQuotaMonitorSettings aiQuotaMonitor{};
    std::vector<AiQuotaSourceItem> aiQuotaSources{};
    AiSessionMonitorSettings aiSessionMonitor{};
    ImAggregatorSettings imAggregator{};
    ReminderPluginConfig reminderPlugins{};
    ImapAccountSettings imapAccount{};
    bool mailExtensionEnabled = true;
    bool verificationCodeEnabled = true;
    bool todoRemindersEnabled = true;
    bool weatherAlertsEnabled = true;

    // System, Hotkeys & Updates (Phase 5)
    bool autoStart = false;
    bool startupSignatureEnabled = true;
    bool startupGreetingEnabled = true;
    bool alertAutoDismissEnabled = true;
    std::string controlCenterStartPage = "overview"; // "overview", "island", "timers", "todos", "settings"

    HotkeyConfig hotkeys{};

    bool autoCheckUpdatesEnabled = true;
    std::string updateChannel = "stable"; // "stable", "beta"
    std::string updateSource = "gitcode"; // "gitcode", "github", "gitee"
    std::string language = "auto";        // "auto", "zh-CN", "en-US"
    bool gestureTutorialSeen = false;
    bool gesturePracticeSeen = false;

    // Step 5: Multi-monitor independent islands & lightweight plugin cards
    MultiMonitorSettings multiMonitor{};
    PluginSettings plugins{};

    // Step 6: Clipboard history, File Shelf & Unified Unread Inbox
    ClipboardSettings clipboard{};
    FileShelfSettings fileShelf{};
    UnreadInboxSettings unreadInbox{};

    // Step 7: External Calendar & Todo Sync (ICS / CalDAV)
    CalendarSyncSettings calendarSync{};

    // Stage 2: Persistent Mode Plan A (M3E Pill-Capsule Grouped Bar)
    PersistentBarSettings persistent{};
};

class SettingsStore {
public:
    SettingsStore();

    // Loads Data/settings.json preserving all unknown keys. Returns false on I/O or parse failure.
    bool loadFromFile(const std::filesystem::path& path);

    // Parses JSON string directly (preserving all unknown keys).
    bool loadFromJson(std::string_view jsonText);

    // Synchronizes typed settings back into the underlying JsonValue without dropping unknown keys.
    void syncToRaw();

    // Atomically saves settings.json preserving all unknown keys.
    bool saveToFile(const std::filesystem::path& path);

    [[nodiscard]] std::string toJsonString(bool pretty = true);

    [[nodiscard]] IslandSettings& settings() noexcept { return settings_; }
    [[nodiscard]] const IslandSettings& settings() const noexcept { return settings_; }
    [[nodiscard]] const JsonValue& raw() const noexcept { return raw_; }

    void applyFromJsonObject(const JsonValue& obj);

private:
    IslandSettings settings_{};
    JsonValue raw_;

    void clampSettings();
};

} // namespace dotisle::cc
