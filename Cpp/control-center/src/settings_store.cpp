#include "cc/settings_store.h"
#include "cc/appearance_model.h"
#include "cc/i18n.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <optional>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace dotisle::cc {

namespace {

bool readBool(const JsonValue& obj, std::string_view key, bool fallback) {
    if (const auto* v = obj.find(key); v && v->isBool()) return v->asBool();
    return fallback;
}

int readInt(const JsonValue& obj, std::string_view key, int fallback) {
    if (const auto* v = obj.find(key); v && v->isNumber()) {
        return static_cast<int>(std::lround(v->asNumber()));
    }
    return fallback;
}

std::string readStr(const JsonValue& obj, std::string_view key, std::string fallback) {
    if (const auto* v = obj.find(key); v && v->isString() && !v->asString().empty()) {
        return v->asString();
    }
    return fallback;
}

std::string readStrAllowEmpty(const JsonValue& obj, std::string_view key, std::string fallback) {
    if (const auto* v = obj.find(key); v && v->isString()) {
        return v->asString();
    }
    return fallback;
}

std::optional<std::string> readSettingsFileBounded(const std::filesystem::path& path, std::size_t maxBytes) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return std::nullopt;
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz > maxBytes) return std::nullopt;

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return std::nullopt;

    std::string content;
    content.reserve(static_cast<std::size_t>(std::min<std::uintmax_t>(sz, maxBytes)));
    char buf[8192];
    while (ifs) {
        ifs.read(buf, sizeof(buf));
        const auto got = static_cast<std::size_t>(ifs.gcount());
        if (got == 0) break;
        if (content.size() + got > maxBytes) return std::nullopt;
        content.append(buf, got);
    }
    if (ifs.bad()) return std::nullopt;
    return content;
}

} // namespace

void PersistentBarSettings::clamp() {
    if (mode != "active_only" && mode != "strip" && mode != "compact_idle" && mode != "edge_peek") {
        mode = enabled ? "strip" : "active_only";
    }
    if (enabled && mode == "active_only") {
        mode = "strip";
    } else if (!enabled) {
        mode = "active_only";
    }
    if (stripStyle != "pill_grouped" && stripStyle != "stacked" && stripStyle != "compact_line") {
        stripStyle = "pill_grouped";
    }
    if (pillTheme != "auto" && pillTheme != "dark" && pillTheme != "light") {
        pillTheme = "auto";
    }
    idleOpacity = std::clamp(idleOpacity, 20, 100);

    std::vector<std::string> cleanOrder;
    cleanOrder.reserve(3);
    auto appendUnique = [&](const std::string& g) {
        if (g != "media" && g != "telemetry" && g != "env") return;
        if (std::find(cleanOrder.begin(), cleanOrder.end(), g) == cleanOrder.end()) {
            cleanOrder.push_back(g);
        }
    };
    for (const auto& g : groupOrder) {
        appendUnique(g);
    }
    appendUnique("media");
    appendUnique("telemetry");
    appendUnique("env");
    groupOrder = std::move(cleanOrder);
}

JsonValue PersistentBarSettings::toJson() const {
    PersistentBarSettings copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("mode", copy.enabled ? copy.mode : std::string("active_only"));
    obj.set("strip_style", copy.stripStyle);
    obj.set("strip_compress_on_media", copy.compressOnMedia);
    obj.set("avoid_maximized", copy.avoidMaximized);
    obj.set("idle_opacity", copy.idleOpacity);

    JsonValue pb = JsonValue::object();
    pb.set("theme", copy.pillTheme);
    pb.set("show_media", copy.showMedia);
    pb.set("monet_tint", copy.monetTint);
    pb.set("media_click_toggle_play", copy.mediaClickTogglePlay);
    pb.set("show_cpu", copy.showCpu);
    pb.set("show_gpu", copy.showGpu);
    pb.set("show_memory", copy.showMemory);
    pb.set("show_network", copy.showNetwork);
    pb.set("show_clock", copy.showClock);
    pb.set("show_weather", copy.showWeather);
    pb.set("show_mic", copy.showMic);
    pb.set("show_pin", copy.showPin);
    JsonArray orderArr;
    orderArr.reserve(copy.groupOrder.size());
    for (const auto& g : copy.groupOrder) {
        orderArr.push_back(JsonValue(g));
    }
    pb.set("group_order", JsonValue(std::move(orderArr)));
    obj.set("pill_bar", std::move(pb));
    return obj;
}

PersistentBarSettings PersistentBarSettings::fromJson(const JsonValue& obj, const PersistentBarSettings& fallback) {
    PersistentBarSettings out = fallback;
    if (!obj.isObject()) {
        out.clamp();
        return out;
    }
    const std::string parsedMode = readStr(obj, "mode", out.mode);
    out.mode = parsedMode;
    out.enabled = (parsedMode != "active_only");
    out.stripStyle = readStr(obj, "strip_style", out.stripStyle);
    out.compressOnMedia = readBool(obj, "strip_compress_on_media", out.compressOnMedia);
    out.avoidMaximized = readBool(obj, "avoid_maximized", out.avoidMaximized);
    out.idleOpacity = readInt(obj, "idle_opacity", out.idleOpacity);

    if (const auto* pb = obj.find("pill_bar"); pb && pb->isObject()) {
        out.pillTheme = readStr(*pb, "theme", out.pillTheme);
        out.showMedia = readBool(*pb, "show_media", out.showMedia);
        out.monetTint = readBool(*pb, "monet_tint", out.monetTint);
        out.mediaClickTogglePlay = readBool(*pb, "media_click_toggle_play", out.mediaClickTogglePlay);
        out.showCpu = readBool(*pb, "show_cpu", out.showCpu);
        out.showGpu = readBool(*pb, "show_gpu", out.showGpu);
        out.showMemory = readBool(*pb, "show_memory", out.showMemory);
        out.showNetwork = readBool(*pb, "show_network", out.showNetwork);
        out.showClock = readBool(*pb, "show_clock", out.showClock);
        out.showWeather = readBool(*pb, "show_weather", out.showWeather);
        out.showMic = readBool(*pb, "show_mic", out.showMic);
        out.showPin = readBool(*pb, "show_pin", out.showPin);
        if (const auto* arr = pb->find("group_order"); arr && arr->isArray()) {
            std::vector<std::string> parsedOrder;
            for (const auto& entry : arr->asArray()) {
                if (entry.isString() && !entry.asString().empty()) {
                    parsedOrder.push_back(entry.asString());
                }
            }
            if (!parsedOrder.empty()) {
                out.groupOrder = std::move(parsedOrder);
            }
        }
    }
    out.clamp();
    return out;
}

SettingsStore::SettingsStore() : raw_(JsonValue::object()) {
    syncToRaw();
}

void SettingsStore::clampSettings() {
    settings_.islandOpacity = std::clamp(settings_.islandOpacity, 30, 100);
    settings_.compactWidth = std::clamp(settings_.compactWidth, 180, 420);
    settings_.capsuleCornerRadius = std::clamp(settings_.capsuleCornerRadius, 8, 32);
    settings_.fontSize = std::clamp(settings_.fontSize, 11, 20);
    settings_.acrylicCardFrost = std::clamp(settings_.acrylicCardFrost, 0, 100);
    settings_.acrylicCardOpacity = std::clamp(settings_.acrylicCardOpacity, 0, 100);
    settings_.acrylicCapsuleFrost = std::clamp(settings_.acrylicCapsuleFrost, 0, 100);
    settings_.acrylicCapsuleOpacity = std::clamp(settings_.acrylicCapsuleOpacity, 0, 100);
    settings_.expandedCornerRadius = std::clamp(settings_.expandedCornerRadius, 8, 48);

    if (settings_.dockMode != "Top" && settings_.dockMode != "Side" && settings_.dockMode != "Taskbar") {
        settings_.dockMode = "Top";
    }
    if (settings_.islandMaterial != "SmokedCrystal" && settings_.islandMaterial != "LightField" &&
        settings_.islandMaterial != "AcrylicClassic") {
        settings_.islandMaterial = "SmokedCrystal";
    }
    if (settings_.settingsTheme != "Light" && settings_.settingsTheme != "Dark" &&
        settings_.settingsTheme != "System") {
        settings_.settingsTheme = "Light";
    }
    if (settings_.islandColorSource != "Content" && settings_.islandColorSource != "System" &&
        settings_.islandColorSource != "Custom") {
        settings_.islandColorSource = "Content";
    }
    settings_.islandDynamicSeedColor = normalizeHexColor(settings_.islandDynamicSeedColor, "#A9E6CD");
    settings_.controlCenterCustomColor = normalizeHexColor(settings_.controlCenterCustomColor, "#9ABFE8");
    settings_.settingsLightAccentColor = normalizeHexColor(settings_.settingsLightAccentColor, "#2563EB");
    settings_.settingsDarkAccentColor = normalizeHexColor(settings_.settingsDarkAccentColor, "#6EA8FF");
    settings_.expandedTextColor = normalizeHexColor(settings_.expandedTextColor, "#FFFFFF");
    settings_.expandedComponentColor = normalizeHexColor(settings_.expandedComponentColor, "#A9E6CD");
    settings_.lyricProgressColor = normalizeHexColor(settings_.lyricProgressColor, "#DDF6FF");
    if (settings_.islandFontFamily.size() > 128) {
        settings_.islandFontFamily.resize(128);
    }

    if (settings_.desktopWidgets.size() > kMaxDesktopWidgets) {
        settings_.desktopWidgets.resize(kMaxDesktopWidgets);
    }
    for (auto& w : settings_.desktopWidgets) {
        w.clamp();
    }

    // Phase 4: Integrations, Notifications & Mailbox clamping
    settings_.notificationHistoryDays = std::clamp(settings_.notificationHistoryDays, 1, 30);
    settings_.aiQuotaMonitor.clamp();
    settings_.aiSessionMonitor.clamp();
    settings_.imAggregator.clamp();
    settings_.reminderPlugins.clamp();
    settings_.imapAccount.clamp();
    auto cleanAppList = [](std::vector<std::string>& apps) {
        std::vector<std::string> out;
        out.reserve(apps.size());
        for (const auto& app : apps) {
            if (app.empty() || containsFilterApp(out, app)) continue;
            out.push_back(app);
            if (out.size() >= 32) break;
        }
        apps = std::move(out);
    };
    cleanAppList(settings_.notificationAllowedApps);
    cleanAppList(settings_.notificationBlockedApps);

    // Phase 5: System, Hotkeys & Updates normalization
    settings_.controlCenterStartPage = normalizeStartPage(settings_.controlCenterStartPage);
    settings_.updateChannel = normalizeUpdateChannel(settings_.updateChannel);
    settings_.updateSource = normalizeUpdateSource(settings_.updateSource);
    settings_.language = i18n::normalizeLanguageSetting(settings_.language);
    auto cleanHotkey = [](std::string& value) {
        if (value.empty()) return;
        if (auto norm = normalizeHotkeyCombo(value)) {
            value = std::move(*norm);
        }
    };
    cleanHotkey(settings_.hotkeys.quickReminder);
    cleanHotkey(settings_.hotkeys.islandExpand);
    cleanHotkey(settings_.hotkeys.islandToggleVisible);
    cleanHotkey(settings_.hotkeys.islandCycle);
    cleanHotkey(settings_.hotkeys.clipboard);

    settings_.multiMonitor.clamp();
    settings_.plugins.clamp();

    // Step 6: Clipboard, FileShelf & UnreadInbox normalization
    settings_.clipboard.clamp();
    if (!settings_.clipboard.hotkey.empty()) {
        cleanHotkey(settings_.clipboard.hotkey);
    }
    if (settings_.clipboard.hotkey != settings_.hotkeys.clipboard) {
        if (!settings_.hotkeys.clipboard.empty()) {
            settings_.clipboard.hotkey = settings_.hotkeys.clipboard;
        } else {
            settings_.hotkeys.clipboard = settings_.clipboard.hotkey;
        }
    }
    cleanAppList(settings_.clipboard.excludedApps);
    settings_.fileShelf.clamp();
    settings_.unreadInbox.clamp();
    cleanAppList(settings_.unreadInbox.mutedSources);
    settings_.calendarSync.clamp();
    settings_.persistent.clamp();
}

void SettingsStore::applyFromJsonObject(const JsonValue& obj) {
    if (!obj.isObject()) return;

    // Merge incoming keys into raw_ so unknown keys are preserved verbatim
    for (const auto& [k, v] : obj.asObject()) {
        raw_.set(k, v);
    }

    settings_.alwaysOnTop = readBool(raw_, "AlwaysOnTop", settings_.alwaysOnTop);
    settings_.hideWhenFullscreen = readBool(raw_, "HideIslandWhenFullscreen", settings_.hideWhenFullscreen);
    settings_.animation = readBool(raw_, "Animation", settings_.animation);
    settings_.hoverExpand = readBool(raw_, "HoverExpand", settings_.hoverExpand);
    settings_.clickAnywhereExpand = readBool(raw_, "ClickAnywhereExpand", settings_.clickAnywhereExpand);
    settings_.hideWhenPaused = readBool(raw_, "HideWhenPaused", settings_.hideWhenPaused);

    settings_.dockMode = readStr(raw_, "dockMode", settings_.dockMode);
    if (readBool(raw_, "TaskbarModeEnabled", false) && !raw_.find("dockMode")) {
        settings_.dockMode = "Taskbar";
    }
    settings_.islandOpacity = readInt(raw_, "IslandOpacity", settings_.islandOpacity);
    settings_.compactWidth = readInt(raw_, "CompactWidth", settings_.compactWidth);
    settings_.capsuleCornerRadius = readInt(raw_, "CapsuleCornerRadius", settings_.capsuleCornerRadius);
    settings_.fontSize = readInt(raw_, "FontSize", settings_.fontSize);

    settings_.islandMaterial = readStr(raw_, "IslandMaterial", settings_.islandMaterial);
    settings_.translation = readBool(raw_, "Translation", settings_.translation);
    settings_.compactTranslation = readBool(raw_, "CompactTranslation", settings_.compactTranslation);
    settings_.wordHighlight = readBool(raw_, "WordHighlight", settings_.wordHighlight);
    settings_.chineseTwoLine = readBool(raw_, "ChineseTwoLine", settings_.chineseTwoLine);
    settings_.timerMonoDigits = readBool(raw_, "TimerMonoDigits", settings_.timerMonoDigits);
    settings_.reduceMotion = readBool(raw_, "ReduceMotionEnabled", settings_.reduceMotion);
    settings_.settingsTheme = readStr(raw_, "SettingsTheme", settings_.settingsTheme);

    // Phase 3: Appearance, Monet, Frost & Typography
    settings_.islandColorSource = readStr(raw_, "IslandColorSource", settings_.islandColorSource);
    settings_.islandDynamicSeedColor = readStr(raw_, "IslandDynamicSeedColor", settings_.islandDynamicSeedColor);
    settings_.controlCenterMonetEnabled =
        readBool(raw_, "ControlCenterMonetEnabled", settings_.controlCenterMonetEnabled);
    settings_.controlCenterCustomColor = readStr(raw_, "ControlCenterCustomColor", settings_.controlCenterCustomColor);
    settings_.settingsLightAccentColor = readStr(raw_, "SettingsLightAccentColor", settings_.settingsLightAccentColor);
    settings_.settingsDarkAccentColor = readStr(raw_, "SettingsDarkAccentColor", settings_.settingsDarkAccentColor);
    settings_.dynamicColorHighContrast = readBool(raw_, "DynamicColorHighContrast", settings_.dynamicColorHighContrast);
    settings_.coverBackground = readBool(raw_, "CoverBackground", settings_.coverBackground);
    settings_.expandedMonetEnabled = readBool(raw_, "ExpandedMonetEnabled", settings_.expandedMonetEnabled);
    settings_.lyricColorFromCover = readBool(raw_, "LyricColorFromCover", settings_.lyricColorFromCover);
    settings_.expandedCoverOverlay = readBool(raw_, "ExpandedCoverOverlay", settings_.expandedCoverOverlay);
    settings_.expandedTextColor = readStr(raw_, "ExpandedTextColor", settings_.expandedTextColor);
    settings_.expandedComponentColor = readStr(raw_, "ExpandedComponentColor", settings_.expandedComponentColor);
    settings_.lyricProgressColor = readStr(raw_, "LyricProgressColor", settings_.lyricProgressColor);

    settings_.acrylicCardFrost = readInt(raw_, "AcrylicCardFrost", settings_.acrylicCardFrost);
    settings_.acrylicCardOpacity = readInt(raw_, "AcrylicCardOpacity", settings_.acrylicCardOpacity);
    settings_.acrylicCapsuleFrost = readInt(raw_, "AcrylicCapsuleFrost", settings_.acrylicCapsuleFrost);
    settings_.acrylicCapsuleOpacity = readInt(raw_, "AcrylicCapsuleOpacity", settings_.acrylicCapsuleOpacity);
    if (const auto* motion = raw_.find("Motion"); motion && motion->isObject()) {
        settings_.expandedCornerRadius = readInt(*motion, "Radius", settings_.expandedCornerRadius);
    }
    settings_.musicGlowEnabled = readBool(raw_, "MusicGlowEnabled", settings_.musicGlowEnabled);
    settings_.musicLyricGlow = readBool(raw_, "MusicLyricGlow", settings_.musicLyricGlow);
    settings_.islandFontFamily = readStrAllowEmpty(raw_, "IslandFontFamily", settings_.islandFontFamily);

    settings_.widgetSystemEnabled = readBool(raw_, "WidgetSystemEnabled", settings_.widgetSystemEnabled);

    if (const auto* arr = obj.find("DesktopWidgets"); arr && arr->isArray()) {
        settings_.desktopWidgets.clear();
        const bool darkDefault = (settings_.settingsTheme == "Dark");
        for (const auto& entry : arr->asArray()) {
            if (!entry.isObject()) continue;
            if (settings_.desktopWidgets.size() >= kMaxDesktopWidgets) break;
            settings_.desktopWidgets.push_back(DesktopWidgetItem::fromJson(entry, darkDefault));
        }
    }

    // Phase 4: Integrations, Notifications & Mailbox
    settings_.notificationsEnabled = readBool(raw_, "NotificationsEnabled", settings_.notificationsEnabled);
    settings_.pauseNotifications = readBool(raw_, "PauseNotifications", settings_.pauseNotifications);
    settings_.notificationClickOpenApp = readBool(raw_, "NotificationClickOpenApp", settings_.notificationClickOpenApp);
    settings_.notificationHistoryEnabled =
        readBool(raw_, "NotificationHistoryEnabled", settings_.notificationHistoryEnabled);
    settings_.notificationHistoryDays = readInt(raw_, "NotificationHistoryDays", settings_.notificationHistoryDays);
    settings_.notificationWhitelistEnabled =
        readBool(raw_, "NotificationWhitelistEnabled", settings_.notificationWhitelistEnabled);
    settings_.notificationBlacklistEnabled =
        readBool(raw_, "NotificationBlacklistEnabled", settings_.notificationBlacklistEnabled);
    if (const auto* allowed = obj.find("NotificationAllowedApps"); allowed && allowed->isArray()) {
        settings_.notificationAllowedApps.clear();
        for (const auto& entry : allowed->asArray()) {
            if (entry.isString() && !entry.asString().empty()) {
                settings_.notificationAllowedApps.push_back(entry.asString());
            }
        }
    }
    if (const auto* blocked = obj.find("NotificationBlockedApps"); blocked && blocked->isArray()) {
        settings_.notificationBlockedApps.clear();
        for (const auto& entry : blocked->asArray()) {
            if (entry.isString() && !entry.asString().empty()) {
                settings_.notificationBlockedApps.push_back(entry.asString());
            }
        }
    }
    settings_.deviceRemindersEnabled = readBool(raw_, "DeviceRemindersEnabled", settings_.deviceRemindersEnabled);
    settings_.systemStateHintsEnabled = readBool(raw_, "SystemStateHintsEnabled", settings_.systemStateHintsEnabled);

    if (const auto* quota = raw_.find("AiQuotaMonitor"); quota && quota->isObject()) {
        settings_.aiQuotaMonitor = AiQuotaMonitorSettings::fromJson(*quota, settings_.aiQuotaMonitor);
    }
    if (const auto* sess = raw_.find("AiSessionMonitor"); sess && sess->isObject()) {
        settings_.aiSessionMonitor = AiSessionMonitorSettings::fromJson(*sess, settings_.aiSessionMonitor);
    }
    if (const auto* im = raw_.find("ImAggregator"); im && im->isObject()) {
        settings_.imAggregator = ImAggregatorSettings::fromJson(*im, settings_.imAggregator);
    }
    if (const auto* qSources = obj.find("AiQuotaSources"); qSources && qSources->isArray()) {
        settings_.aiQuotaSources.clear();
        for (const auto& entry : qSources->asArray()) {
            if (entry.isObject()) {
                settings_.aiQuotaSources.push_back(AiQuotaSourceItem::fromJson(entry));
            }
        }
    }
    if (const auto* rem = raw_.find("ReminderPlugins"); rem && rem->isObject()) {
        settings_.reminderPlugins = ReminderPluginConfig::fromJson(*rem, settings_.reminderPlugins);
    }
    if (const auto* imap = raw_.find("ImapAccount"); imap && imap->isObject()) {
        settings_.imapAccount = ImapAccountSettings::fromJson(*imap, settings_.imapAccount);
    }
    settings_.mailExtensionEnabled = readBool(raw_, "MailExtensionEnabled", settings_.mailExtensionEnabled);
    settings_.verificationCodeEnabled = readBool(raw_, "VerificationCodeEnabled", settings_.verificationCodeEnabled);
    settings_.todoRemindersEnabled = readBool(raw_, "TodoRemindersEnabled", settings_.todoRemindersEnabled);
    settings_.weatherAlertsEnabled = readBool(raw_, "WeatherAlertsEnabled", settings_.weatherAlertsEnabled);

    // Phase 5: System, Hotkeys & Updates
    settings_.autoStart = readBool(raw_, "AutoStart", settings_.autoStart);
    settings_.startupSignatureEnabled = readBool(raw_, "StartupSignatureEnabled", settings_.startupSignatureEnabled);
    settings_.startupGreetingEnabled = readBool(raw_, "StartupGreetingEnabled", settings_.startupGreetingEnabled);
    settings_.alertAutoDismissEnabled = readBool(raw_, "AlertAutoDismissEnabled", settings_.alertAutoDismissEnabled);
    settings_.controlCenterStartPage = readStr(raw_, "ControlCenterStartPage", settings_.controlCenterStartPage);

    settings_.hotkeys.quickReminder = readStrAllowEmpty(raw_, "QuickReminderHotkey", settings_.hotkeys.quickReminder);
    settings_.hotkeys.islandExpand = readStrAllowEmpty(raw_, "IslandExpandHotkey", settings_.hotkeys.islandExpand);
    settings_.hotkeys.islandToggleVisible =
        readStrAllowEmpty(raw_, "IslandToggleVisibleHotkey", settings_.hotkeys.islandToggleVisible);
    settings_.hotkeys.islandCycle = readStrAllowEmpty(raw_, "IslandCycleHotkey", settings_.hotkeys.islandCycle);
    settings_.hotkeys.clipboard = readStrAllowEmpty(raw_, "ClipboardHotkey", settings_.hotkeys.clipboard);

    settings_.autoCheckUpdatesEnabled = readBool(raw_, "AutoCheckUpdatesEnabled", settings_.autoCheckUpdatesEnabled);
    settings_.updateChannel = readStr(raw_, "UpdateChannel", settings_.updateChannel);
    settings_.updateSource = readStr(raw_, "UpdateSource", settings_.updateSource);
    settings_.language = readStr(raw_, "Language", settings_.language);

    if (const auto* mm = raw_.find("multiMonitor"); mm && mm->isObject()) {
        settings_.multiMonitor = MultiMonitorSettings::fromJson(*mm, settings_.multiMonitor);
    }
    if (const auto* pl = raw_.find("plugins"); pl && pl->isObject()) {
        settings_.plugins = PluginSettings::fromJson(*pl, settings_.plugins);
    }

    // Step 6: Clipboard history, File Shelf & Unified Unread Inbox
    settings_.clipboard.enabled = readBool(raw_, "ClipboardEnabled", settings_.clipboard.enabled);
    settings_.clipboard.paused = readBool(raw_, "ClipboardPaused", settings_.clipboard.paused);
    settings_.clipboard.autoPaste = readBool(raw_, "ClipboardAutoPaste", settings_.clipboard.autoPaste);
    settings_.clipboard.ignoreSensitive =
        readBool(raw_, "ClipboardIgnoreSensitive", settings_.clipboard.ignoreSensitive);
    settings_.clipboard.historyLimit = readInt(raw_, "ClipboardHistoryLimit", settings_.clipboard.historyLimit);
    settings_.clipboard.hotkey = settings_.hotkeys.clipboard;
    if (const auto* excl = obj.find("ClipboardExcludedApps"); excl && excl->isArray()) {
        settings_.clipboard.excludedApps.clear();
        for (const auto& entry : excl->asArray()) {
            if (entry.isString() && !entry.asString().empty()) {
                settings_.clipboard.excludedApps.push_back(entry.asString());
            }
        }
    }
    if (const auto* fsObj = raw_.find("FileShelf"); fsObj && fsObj->isObject()) {
        settings_.fileShelf = FileShelfSettings::fromJson(*fsObj, settings_.fileShelf);
    }
    if (const auto* inboxObj = raw_.find("UnreadInbox"); inboxObj && inboxObj->isObject()) {
        settings_.unreadInbox = UnreadInboxSettings::fromJson(*inboxObj, settings_.unreadInbox);
    }
    if (const auto* calObj = raw_.find("CalendarSync"); calObj && calObj->isObject()) {
        settings_.calendarSync = CalendarSyncSettings::fromJson(*calObj, settings_.calendarSync);
    }
    if (const auto* perObj = raw_.find("persistent"); perObj && perObj->isObject()) {
        settings_.persistent = PersistentBarSettings::fromJson(*perObj, settings_.persistent);
    } else if (const auto* keepVis = raw_.find("IslandKeepVisibleEnabled"); keepVis && keepVis->isBool()) {
        settings_.persistent.enabled = keepVis->asBool();
        settings_.persistent.mode = keepVis->asBool() ? "strip" : "active_only";
    }

    clampSettings();
}

bool SettingsStore::loadFromJson(std::string_view jsonText) {
    auto parsed = parseJson(jsonText);
    if (!parsed || !parsed->isObject()) return false;
    raw_ = std::move(*parsed);
    applyFromJsonObject(raw_);
    return true;
}

bool SettingsStore::loadFromFile(const std::filesystem::path& path) {
    auto content = readSettingsFileBounded(path, kMaxSettingsFileBytes);
    if (!content) return false;
    return loadFromJson(*content);
}

void SettingsStore::syncToRaw() {
    clampSettings();
    raw_.set("AlwaysOnTop", settings_.alwaysOnTop);
    raw_.set("HideIslandWhenFullscreen", settings_.hideWhenFullscreen);
    raw_.set("Animation", settings_.animation);
    raw_.set("HoverExpand", settings_.hoverExpand);
    raw_.set("ClickAnywhereExpand", settings_.clickAnywhereExpand);
    raw_.set("HideWhenPaused", settings_.hideWhenPaused);

    raw_.set("dockMode", settings_.dockMode);
    raw_.set("TaskbarModeEnabled", settings_.dockMode == "Taskbar");
    raw_.set("IslandOpacity", settings_.islandOpacity);
    raw_.set("CompactWidth", settings_.compactWidth);
    raw_.set("CapsuleCornerRadius", settings_.capsuleCornerRadius);
    raw_.set("FontSize", settings_.fontSize);

    raw_.set("IslandMaterial", settings_.islandMaterial);
    raw_.set("ClassicCapsuleMaterial", settings_.islandMaterial);
    raw_.set("Translation", settings_.translation);
    raw_.set("CompactTranslation", settings_.compactTranslation);
    raw_.set("WordHighlight", settings_.wordHighlight);
    raw_.set("ChineseTwoLine", settings_.chineseTwoLine);
    raw_.set("TimerMonoDigits", settings_.timerMonoDigits);
    raw_.set("ReduceMotionEnabled", settings_.reduceMotion);
    raw_.set("SettingsTheme", settings_.settingsTheme);

    // Phase 3: Appearance, Monet, Frost & Typography
    raw_.set("IslandColorSource", settings_.islandColorSource);
    raw_.set("IslandDynamicSeedColor", settings_.islandDynamicSeedColor);
    raw_.set("ControlCenterMonetEnabled", settings_.controlCenterMonetEnabled);
    raw_.set("ControlCenterCustomColor", settings_.controlCenterCustomColor);
    raw_.set("SettingsLightAccentColor", settings_.settingsLightAccentColor);
    raw_.set("SettingsDarkAccentColor", settings_.settingsDarkAccentColor);
    raw_.set("DynamicColorHighContrast", settings_.dynamicColorHighContrast);
    raw_.set("CoverBackground", settings_.coverBackground);
    raw_.set("ExpandedMonetEnabled", settings_.expandedMonetEnabled);
    raw_.set("LyricColorFromCover", settings_.lyricColorFromCover);
    raw_.set("ExpandedCoverOverlay", settings_.expandedCoverOverlay);
    raw_.set("ExpandedTextColor", settings_.expandedTextColor);
    raw_.set("ExpandedComponentColor", settings_.expandedComponentColor);
    raw_.set("LyricProgressColor", settings_.lyricProgressColor);

    raw_.set("AcrylicCardFrost", settings_.acrylicCardFrost);
    raw_.set("AcrylicCardOpacity", settings_.acrylicCardOpacity);
    raw_.set("AcrylicCapsuleFrost", settings_.acrylicCapsuleFrost);
    raw_.set("AcrylicCapsuleOpacity", settings_.acrylicCapsuleOpacity);
    {
        JsonValue motionObj = JsonValue::object();
        if (const auto* existing = raw_.find("Motion"); existing && existing->isObject()) {
            motionObj = *existing;
        }
        motionObj.set("Radius", settings_.expandedCornerRadius);
        raw_.set("Motion", std::move(motionObj));
    }
    raw_.set("MusicGlowEnabled", settings_.musicGlowEnabled);
    raw_.set("MusicLyricGlow", settings_.musicLyricGlow);
    raw_.set("IslandFontFamily", settings_.islandFontFamily);

    raw_.set("WidgetSystemEnabled", settings_.widgetSystemEnabled);

    JsonArray widgetsArr;
    widgetsArr.reserve(settings_.desktopWidgets.size());
    for (const auto& w : settings_.desktopWidgets) {
        widgetsArr.push_back(w.toJson());
    }
    raw_.set("DesktopWidgets", JsonValue(std::move(widgetsArr)));

    // Phase 4: Integrations, Notifications & Mailbox (preserving unknown nested keys)
    raw_.set("NotificationsEnabled", settings_.notificationsEnabled);
    raw_.set("PauseNotifications", settings_.pauseNotifications);
    raw_.set("NotificationClickOpenApp", settings_.notificationClickOpenApp);
    raw_.set("NotificationHistoryEnabled", settings_.notificationHistoryEnabled);
    raw_.set("NotificationHistoryDays", settings_.notificationHistoryDays);
    raw_.set("NotificationWhitelistEnabled", settings_.notificationWhitelistEnabled);
    raw_.set("NotificationBlacklistEnabled", settings_.notificationBlacklistEnabled);
    {
        JsonArray allowedArr;
        allowedArr.reserve(settings_.notificationAllowedApps.size());
        for (const auto& app : settings_.notificationAllowedApps) {
            allowedArr.push_back(JsonValue(app));
        }
        raw_.set("NotificationAllowedApps", JsonValue(std::move(allowedArr)));
    }
    {
        JsonArray blockedArr;
        blockedArr.reserve(settings_.notificationBlockedApps.size());
        for (const auto& app : settings_.notificationBlockedApps) {
            blockedArr.push_back(JsonValue(app));
        }
        raw_.set("NotificationBlockedApps", JsonValue(std::move(blockedArr)));
    }
    raw_.set("DeviceRemindersEnabled", settings_.deviceRemindersEnabled);
    raw_.set("SystemStateHintsEnabled", settings_.systemStateHintsEnabled);

    {
        JsonValue quotaObj = JsonValue::object();
        if (const auto* existing = raw_.find("AiQuotaMonitor"); existing && existing->isObject()) {
            quotaObj = *existing;
        }
        const JsonValue fresh = settings_.aiQuotaMonitor.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            quotaObj.set(k, v);
        }
        raw_.set("AiQuotaMonitor", std::move(quotaObj));
    }
    {
        JsonValue sessObj = JsonValue::object();
        if (const auto* existing = raw_.find("AiSessionMonitor"); existing && existing->isObject()) {
            sessObj = *existing;
        }
        const JsonValue fresh = settings_.aiSessionMonitor.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            sessObj.set(k, v);
        }
        raw_.set("AiSessionMonitor", std::move(sessObj));
    }
    {
        JsonValue imObj = JsonValue::object();
        if (const auto* existing = raw_.find("ImAggregator"); existing && existing->isObject()) {
            imObj = *existing;
        }
        const JsonValue fresh = settings_.imAggregator.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            imObj.set(k, v);
        }
        raw_.set("ImAggregator", std::move(imObj));
    }
    {
        JsonArray sourcesArr;
        sourcesArr.reserve(settings_.aiQuotaSources.size());
        for (const auto& src : settings_.aiQuotaSources) {
            sourcesArr.push_back(src.toJson());
        }
        raw_.set("AiQuotaSources", JsonValue(std::move(sourcesArr)));
    }
    {
        JsonValue remObj = JsonValue::object();
        if (const auto* existing = raw_.find("ReminderPlugins"); existing && existing->isObject()) {
            remObj = *existing;
        }
        const JsonValue fresh = settings_.reminderPlugins.toJson();
        for (const auto& [sectionKey, sectionVal] : fresh.asObject()) {
            JsonValue mergedSection = JsonValue::object();
            if (const auto* exSec = remObj.find(sectionKey); exSec && exSec->isObject()) {
                mergedSection = *exSec;
            }
            for (const auto& [k, v] : sectionVal.asObject()) {
                mergedSection.set(k, v);
            }
            remObj.set(sectionKey, std::move(mergedSection));
        }
        raw_.set("ReminderPlugins", std::move(remObj));
    }
    raw_.set("MailExtensionEnabled", settings_.mailExtensionEnabled);
    {
        JsonValue imapObj = JsonValue::object();
        if (const auto* existing = raw_.find("ImapAccount"); existing && existing->isObject()) {
            imapObj = *existing;
        }
        const JsonValue fresh = settings_.imapAccount.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            imapObj.set(k, v);
        }
        raw_.set("ImapAccount", std::move(imapObj));
    }
    raw_.set("VerificationCodeEnabled", settings_.verificationCodeEnabled);
    raw_.set("TodoRemindersEnabled", settings_.todoRemindersEnabled);
    raw_.set("WeatherAlertsEnabled", settings_.weatherAlertsEnabled);

    // Phase 5: System, Hotkeys & Updates
    raw_.set("AutoStart", settings_.autoStart);
    raw_.set("StartupSignatureEnabled", settings_.startupSignatureEnabled);
    raw_.set("StartupGreetingEnabled", settings_.startupGreetingEnabled);
    raw_.set("AlertAutoDismissEnabled", settings_.alertAutoDismissEnabled);
    raw_.set("ControlCenterStartPage", settings_.controlCenterStartPage);

    raw_.set("QuickReminderHotkey", settings_.hotkeys.quickReminder);
    raw_.set("IslandExpandHotkey", settings_.hotkeys.islandExpand);
    raw_.set("IslandToggleVisibleHotkey", settings_.hotkeys.islandToggleVisible);
    raw_.set("IslandCycleHotkey", settings_.hotkeys.islandCycle);
    raw_.set("ClipboardHotkey", settings_.hotkeys.clipboard);
    raw_.set("ClipboardEnabled", settings_.clipboard.enabled);
    raw_.set("ClipboardPaused", settings_.clipboard.paused);
    raw_.set("ClipboardAutoPaste", settings_.clipboard.autoPaste);
    raw_.set("ClipboardIgnoreSensitive", settings_.clipboard.ignoreSensitive);
    raw_.set("ClipboardHistoryLimit", settings_.clipboard.historyLimit);
    {
        JsonArray exclArr;
        exclArr.reserve(settings_.clipboard.excludedApps.size());
        for (const auto& app : settings_.clipboard.excludedApps) {
            exclArr.push_back(JsonValue(app));
        }
        raw_.set("ClipboardExcludedApps", JsonValue(std::move(exclArr)));
    }
    {
        JsonValue fsObj = JsonValue::object();
        if (const auto* existing = raw_.find("FileShelf"); existing && existing->isObject()) {
            fsObj = *existing;
        }
        const JsonValue fresh = settings_.fileShelf.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            fsObj.set(k, v);
        }
        raw_.set("FileShelf", std::move(fsObj));
    }
    {
        JsonValue inboxObj = JsonValue::object();
        if (const auto* existing = raw_.find("UnreadInbox"); existing && existing->isObject()) {
            inboxObj = *existing;
        }
        const JsonValue fresh = settings_.unreadInbox.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            inboxObj.set(k, v);
        }
        raw_.set("UnreadInbox", std::move(inboxObj));
    }

    {
        JsonValue calObj = JsonValue::object();
        if (const auto* existing = raw_.find("CalendarSync"); existing && existing->isObject()) {
            calObj = *existing;
        }
        const JsonValue fresh = settings_.calendarSync.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            calObj.set(k, v);
        }
        raw_.set("CalendarSync", std::move(calObj));
    }

    raw_.set("AutoCheckUpdatesEnabled", settings_.autoCheckUpdatesEnabled);
    raw_.set("UpdateChannel", settings_.updateChannel);
    raw_.set("UpdateSource", settings_.updateSource);
    raw_.set("Language", settings_.language);

    {
        JsonValue mmObj = JsonValue::object();
        if (const auto* existing = raw_.find("multiMonitor"); existing && existing->isObject()) {
            mmObj = *existing;
        }
        const JsonValue fresh = settings_.multiMonitor.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            mmObj.set(k, v);
        }
        raw_.set("multiMonitor", std::move(mmObj));
    }
    {
        JsonValue plObj = JsonValue::object();
        if (const auto* existing = raw_.find("plugins"); existing && existing->isObject()) {
            plObj = *existing;
        }
        const JsonValue fresh = settings_.plugins.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            plObj.set(k, v);
        }
        raw_.set("plugins", std::move(plObj));
    }
    {
        JsonValue perObj = JsonValue::object();
        if (const auto* existing = raw_.find("persistent"); existing && existing->isObject()) {
            perObj = *existing;
        }
        const JsonValue fresh = settings_.persistent.toJson();
        for (const auto& [k, v] : fresh.asObject()) {
            if (k == "pill_bar" && v.isObject()) {
                JsonValue mergedPb = JsonValue::object();
                if (const auto* exPb = perObj.find("pill_bar"); exPb && exPb->isObject()) {
                    mergedPb = *exPb;
                }
                for (const auto& [pk, pv] : v.asObject()) {
                    mergedPb.set(pk, pv);
                }
                perObj.set("pill_bar", std::move(mergedPb));
            } else {
                perObj.set(k, v);
            }
        }
        raw_.set("persistent", std::move(perObj));
        raw_.set("IslandKeepVisibleEnabled", settings_.persistent.enabled);
    }
}

std::string SettingsStore::toJsonString(bool pretty) {
    syncToRaw();
    return stringifyJson(raw_, pretty);
}

bool SettingsStore::saveToFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return false;
    }
    const auto payload = toJsonString(true) + "\n";
    auto tmpPath = path;
    tmpPath += ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs.good()) return false;
    }
#ifdef _WIN32
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
#else
    std::filesystem::rename(tmpPath, path, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
#endif
    return true;
}

} // namespace dotisle::cc
