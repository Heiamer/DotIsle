#pragma once

#include "config_backup.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::settings_merge {

inline constexpr int kMaxSettingsMergeDepth = 16;
inline constexpr std::size_t kMaxMediaListItems = 32;

// Single-source-of-truth numeric bounds table shared by Model::configure,
// normalizeSettingsJsonValue, and Go prefs/settings_sync.go & backup_migration.go.
struct NumericRange {
  double min;
  double max;
  double fallback;
};

namespace bounds {
inline constexpr NumericRange kCompactWidth{180.0, 420.0, 260.0};
inline constexpr NumericRange kAutoCompactMaxWidth{260.0, 600.0, 420.0};
inline constexpr NumericRange kFontSize{10.0, 28.0, 14.0};
inline constexpr NumericRange kIslandOpacity{20.0, 100.0, 100.0};
inline constexpr NumericRange kTopFraction{0.0, 0.95, 0.015};
inline constexpr NumericRange kCenterX{0.05, 0.95, 0.5};
inline constexpr NumericRange kTaskbarPosition{0.0, 100.0, 0.0};
inline constexpr NumericRange kTaskbarWidth{220.0, 640.0, 340.0};
inline constexpr NumericRange kOffsetMilliseconds{-10000.0, 10000.0, 0.0};
inline constexpr NumericRange kNotificationHistoryDays{1.0, 30.0, 7.0};
inline constexpr NumericRange kFileShelfMaxItems{5.0, 100.0, 24.0};
inline constexpr NumericRange kFileShelfTtlHours{0.0, 720.0, 0.0};
inline constexpr NumericRange kClipboardMaxItems{5.0, 200.0, 50.0};
inline constexpr NumericRange kClipboardMaxItemBytes{1024.0, 262144.0, 65536.0};
inline constexpr NumericRange kNotificationInboxMaxItems{10.0, 200.0, 80.0};
inline constexpr NumericRange kIslandTopGap{0.0, 32.0, 3.0};
inline constexpr NumericRange kCapsuleCornerRadius{8.0, 32.0, 21.0};
inline constexpr NumericRange kMotionRadius{8.0, 48.0, 30.0};
inline constexpr NumericRange kMotionDuration{250.0, 1200.0, 480.0};
inline constexpr NumericRange kMotionCollapseDuration{150.0, 700.0, 440.0};
inline constexpr NumericRange kMotionGap{0.0, 24.0, 8.0};
inline constexpr NumericRange kSpringStiffness{100.0, 1000.0, 380.0};
inline constexpr NumericRange kSpringDamping{10.0, 80.0, 28.0};
inline constexpr NumericRange kSpringMass{0.3, 2.0, 0.8};
inline constexpr NumericRange kNotificationVolume{0.0, 100.0, 35.0};
inline constexpr NumericRange kTodoVolume{0.0, 100.0, 45.0};
inline constexpr NumericRange kDeviceVolume{0.0, 100.0, 55.0};
inline constexpr NumericRange kTimerVolume{0.0, 100.0, 55.0};

inline bool inRange(double v, NumericRange r) noexcept {
  return std::isfinite(v) && v >= r.min && v <= r.max;
}

inline double clampRange(double v, NumericRange r) noexcept {
  return std::isfinite(v) ? std::clamp(v, r.min, r.max) : r.fallback;
}
} // namespace bounds

// Pure C++23 UTF-8 BOM (EF BB BF) stripping helper shared across store.cpp,
// settings.cpp (Installed.json), and config_backup.cpp.
inline std::string_view stripUtf8Bom(std::string_view input) noexcept {
  if (input.size() >= 3 &&
      static_cast<unsigned char>(input[0]) == 0xEF &&
      static_cast<unsigned char>(input[1]) == 0xBB &&
      static_cast<unsigned char>(input[2]) == 0xBF) {
    return input.substr(3);
  }
  return input;
}

// Pure C++23 write-guard policy: never persist settings.json when the loaded
// config was invalid (State C) or when no persistent data directory is set.
inline constexpr bool canPersistSettings(bool invalidSettings,
                                         bool hasDirectory) noexcept {
  return !invalidSettings && hasDirectory;
}

// Island surfaces use the app's motion controls. Windows client-area
// animation may be off for performance reasons; still report that preference
// to system-following clients without suppressing all island transitions.
inline constexpr bool computeIslandAnimationEnabled(
    bool userAnimationEnabled, bool userReduceMotionEnabled) noexcept {
  return userAnimationEnabled && !userReduceMotionEnabled;
}

// Pure C++23 animation effective state calculation (WCAG 2.2 SC 2.3.3):
// Combines user's Animation toggle, explicit ReduceMotionEnabled, and OS
// SPI_GETCLIENTAREAANIMATION (systemReduceMotion) without mutating stored prefs.
inline constexpr bool computeEffectiveAnimationEnabled(
    bool userAnimationEnabled,
    bool userReduceMotionEnabled,
    bool systemReduceMotion) noexcept {
  return computeIslandAnimationEnabled(userAnimationEnabled, userReduceMotionEnabled) &&
         !systemReduceMotion;
}

inline constexpr std::string_view canonicalCoreDefaultsJson() noexcept {
  return R"({
        "Language":"zh-CN",
        "Animation":true,"HoverExpand":false,"AlwaysOnTop":true,"HideWhenPaused":true,
        "ClickAnywhereExpand":true,"CompactTranslation":true,"ChineseTwoLine":true,
        "AutoCompactWidth":true,"CompactWidth":260,"AutoCompactMaxWidth":420,
        "PlayerResponseMode":"All","IgnoredSources":["Browser"],"LocalFolders":[],
        "SelectedSources":["Netease","QQMusic","Kugou","Kuwo","SodaMusic","Spotify","AppleMusic","YouTubeMusic","PotPlayer","Foobar2000","MusicBee","AIMP","SaltPlayer","LXMusic","MusicFree","Cider","YesPlayMusic"],
        "Display":"","Floating":false,"SwipeActivities":true,"TopFraction":0.015,
        "MultiMonitor":{"enabled":false,"routingMode":"Mirror","perMonitorFullscreenHide":true,"enabledDisplays":[]},
        "PluginCards":{"enabled":true,"directory":"","maxCards":8,"refreshIntervalMs":2000},
        "dockMode":"Top","dragToSideDock":true,
        "sideDock":{"edge":"Left","yRatio":0.45,"expandTrigger":"Click","coverProgressStyle":"Stroke","englishRotate90":true},
        "taskbar":{"autoAvoidIcons":true,"alignMode":"Auto","positionPct":0,"expandTrigger":"Click","showPlayerBadge":true,"coverProgressStyle":"Stroke","noLyricDisplay":{"searching":"Title","instrumental":"Title","notFound":"Title","customText":"","hideSearchingHint":false}},
        "idleFallback":{"mode":"FallbackChain","pauseGraceSeconds":15,"sessionDebounceMs":1800,"aiFailureTolerance":2,"allowWheelSwitch":true},
        "TaskbarModeEnabled":false,"TaskbarAlwaysShow":true,"TaskbarStyle":"Transparent","TaskbarDockAlign":"Auto","TaskbarPosition":0,"TaskbarWidth":340,
        "HiddenDisplay":"Strip","EdgeHoverRevealEnabled":false,"CapsuleCornerRadius":21,"AutoStart":false,
        "MusicClickOpenApp":false,"TranslationButton":true,"TimerMonoDigits":true,"NotificationClickOpenApp":true,
        "IslandResidentShowSystem":false,"IslandResidentShowDevices":false,
        "ReduceMotionEnabled":false,"ExpandedTextColor":"#FFFFFF","ExpandedComponentColor":"#A9E6CD",
        "IslandColorSource":"Content","IslandDynamicSeedColor":"#A9E6CD","IslandFontFamily":"",
        "CoverBackground":false,"ExpandedMonetEnabled":true,"LyricColorFromCover":false,"ExpandedCoverOverlay":false,
        "ClassicCapsuleMaterial":"LiquidGlass","IslandMaterial":"LiquidGlass","MiniMaterial":"LiquidGlass","MiniExpandedMaterial":"LiquidGlass","PopupMaterial":"LiquidGlass",
        "AcrylicCardFrost":40,"AcrylicCardOpacity":60,"AcrylicCapsuleFrost":40,"AcrylicCapsuleOpacity":0,
        "MusicGlowEnabled":false,"TimerGlowEnabled":false,"UpdateGlowEnabled":false,"MusicGlowMode":"Breath","MusicLyricGlow":true,
        "MailExtensionEnabled":true,"WidgetSystemEnabled":true,"WeatherAlertsEnabled":true,"WeatherCity":"",
        "StartupSignatureEnabled":true,"StartupGreetingEnabled":true,"HiddenEdgeStripEnabled":true,"DynamicColorHighContrast":false,
        "AcrylicAdjustTarget":"Card","NeteaseCdpPort":"9223","GestureTutorialSeen":false,"GesturePracticeSeen":false,
        "AutoCheckUpdatesEnabled":true,"UpdateChannel":"stable","UpdateSource":"gitcode","WeChatTaskbarWarningAccepted":false,"LocalFoldersConfigured":false,
        "ReminderPlugins":{"hydration":{"enabled":false,"minutes":60,"goalMl":2000,"dailyGoalMl":2000,"servingMl":250},"sedentary":{"enabled":false,"minutes":45}},
        "AiQuotaMonitor":{"enabled":false,"codex":false,"claude":false,"antigravity":false,"cursor":false,"codexQuestions":false,"fiveHour":20,"weekly":10,"relayCurrency":"USD"},
        "AiQuotaSources":[],
        "CalendarSync":{"enabled":false,"refreshMinutes":15,"leadMinutes":15},
        "CalendarSources":[],
        "AiSessionMonitor":{"enabled":false,"claude":true,"codex":true,"gemini":true,"activeWindowSec":600,"staleThresholdSec":600,"staleRetentionSec":1800,"approvalTimeoutSec":300,"allowApproval":true,"jumpToWindow":true},
        "DesktopWidgets":[],"DesktopWidgetSizes":{},
        "DesktopWidgetGlass":{"backdropMode":"wallpaper","refraction":0.65,"dispersion":0.35,"blur":0.55,"saturation":1.35,"specularAngle":135,"borderEnabled":true,"tintStrength":0.32,"pauseOnOccluded":true,"liveCaptureFps":30,"cornerPreset":"medium","widgetTheme":"default","marginLeft":16,"marginTop":16,"marginRight":16,"marginBottom":16,"customFontFamily":""},
        "ImAggregator":{"enabled":true,"uiaReadBody":true,"wechat":false,"qq":true,"discord":true,"telegram":true,"dingtalk":true,"feishu":true,"wecom":true,"dedupeWindowSeconds":8,"uiaTimeoutMs":350,"uiaThrottleMs":1200,"maxConversations":24},
        "WeChatMessageHintsEnabled":false,"WeComMessageHintsEnabled":true,"FeishuMessageHintsEnabled":true,"DingTalkMessageHintsEnabled":true,
        "AppEntryRemindersEnabled":false,"AppUsageRemindersEnabled":false,
        "IslandSizeMode":"Classic","IslandModuleOrder":null,"VerificationCodeEnabled":true,
        "TransportTheme":"Layered","MusicExpandedLayout":"Console","MusicCardMode":"Split","ProgressBarStyle":"Normal","ProgressBarThumb":"Pill","ProgressBarThumbEnabled":false,"ProgressBarThumbSpin":false,
        "LyricEmojiEnabled":false,"LyricSnowEnabled":false,"LyricPetalsEnabled":false,"LyricStarsEnabled":false,
        "Translation":true,"WordHighlight":true,"LyricTransition":"Slide","LyricWordMotion":"None","LyricProgressColor":"#DDF6FF","FontSize":14,
        "HideIslandWhenFullscreen":true,"IslandKeepVisibleEnabled":false,"IslandResidentShowTime":true,
        "IslandOpacity":100,"CenterX":0.5,"ProgressBarGlow":true,"BrowserMediaEnabled":false,"OnlineSongInfo":true,"OffsetMilliseconds":0,
        "TodoIslandEnabled":true,"TodoRemindersEnabled":true,"TodoDefaultColor":"#F3D79B",
        "QuickReminderHotkey":"",
        "IslandHotkeys":{"toggleTier":"Ctrl+Alt+F7","toggleVisibility":"Ctrl+Alt+F9","cycleActivity":"Ctrl+Alt+F10","exitApp":"Ctrl+Alt+F11","openClipboard":"","openFileShelf":"","approveAiSession":"","rejectAiSession":"","toggleFocusTimer":"","joinActiveMeeting":"","toggleWidgetPeek":""},
        "FocusPauseOnLock":false,"FocusCountUp":false,"SettingsTheme":"System","ControlCenterStartPage":"overview",
        "SettingsLightAccentColor":"#2563EB","SettingsDarkAccentColor":"#6EA8FF","ControlCenterMonetEnabled":true,
        "ControlCenterDynamicColorEnabled":false,"ControlCenterColorSource":"Content","ControlCenterCustomColor":"#9ABFE8",
        "NotificationsEnabled":true,"PauseNotifications":false,"DeviceRemindersEnabled":true,"DeviceDisconnectRemindersEnabled":true,
        "SoundLibraryVersion":2,
        "NotificationSoundEnabled":true,"NotificationSound":"Soft","NotificationSoundPath":"","NotificationSoundSource":"Builtin","NotificationVolume":35,
        "TodoSoundEnabled":true,"TodoSound":"Bell","TodoSoundPath":"","TodoSoundSource":"Builtin","TodoVolume":45,
        "DeviceSoundEnabled":true,"DeviceSound":"Connect","DeviceSoundPath":"","DeviceSoundSource":"Builtin","DeviceVolume":55,
        "TimerSoundEnabled":true,"TimerSound":"Finish","TimerSoundPath":"","TimerSoundSource":"Builtin","TimerVolume":55,
        "HeadphoneConnectionRemindersEnabled":true,"SpeakerConnectionRemindersEnabled":true,"GamepadConnectionRemindersEnabled":true,
        "MouseConnectionRemindersEnabled":false,"KeyboardConnectionRemindersEnabled":false,
        "NotificationHistoryEnabled":true,"NotificationHistoryDays":7,"NotificationWhitelistEnabled":false,"NotificationBlacklistEnabled":false,
        "NotificationAllowedApps":["QQNT","QQ"],"NotificationBlockedApps":[],
        "FileShelfEnabled":true,"FileShelfMaxItems":24,"FileShelfTtlHours":0,"FileShelfAutoClearAfterDrag":false,
        "ClipboardHistoryEnabled":false,"ClipboardMaxItems":50,"ClipboardMaxItemBytes":65536,"ClipboardExcludeSensitive":true,"ClipboardIgnoredProcesses":[],
        "NotificationInboxEnabled":true,"NotificationInboxMaxItems":80,
        "IslandTopGap":3,"IslandDualSatellite":true,"Motion":{"Radius":30,"Duration":480,"CollapseDuration":440,"Gap":8,"Lock":false,"Spring":{"Stiffness":380,"Damping":28,"Mass":0.8}},
        "MusicCustomLayout":{"version":1,"enabled":false,"alignment":0,"gap":8,"coverSize":56,"showCover":true,"modules":[{"kind":"header","visible":true},{"kind":"lyrics","visible":true},{"kind":"translation","visible":true},{"kind":"status","visible":true},{"kind":"progress","visible":true},{"kind":"controls","visible":true}],"controls":[9,16,3,4,5,6,7],"transportTheme":"Layered","barStyle":"Normal","thumbStyle":"Pill","thumbEnabled":false,"thumbSpin":false},
        "SystemStateHintPlacement":"Island","SystemStateHintsEnabled":true,"CapsLockHintEnabled":true,"NumLockHintEnabled":true,"MicrophoneMuteHintEnabled":true,"TouchpadHintEnabled":true,
        "WorkflowModules":[{"id":"builtin-thinking","name":"整理思路","minutes":5,"kind":0},{"id":"builtin-focus","name":"专注","minutes":25,"kind":1},
        {"id":"builtin-rest","name":"休息","minutes":5,"kind":2},{"id":"builtin-review","name":"复盘","minutes":10,"kind":3},
        {"id":"builtin-move","name":"活动一下","minutes":3,"kind":4},{"id":"builtin-custom","name":"自定义","minutes":10,"kind":5}]
    })";
}

inline backup::JsonValue canonicalDefaultSettingsObject() {
  backup::JsonValue out;
  backup::parseJsonStrict(canonicalCoreDefaultsJson(), out, nullptr);
  return out;
}

namespace detail {

inline bool asciiEqualsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    unsigned char ca = static_cast<unsigned char>(a[i]);
    unsigned char cb = static_cast<unsigned char>(b[i]);
    if (std::tolower(ca) != std::tolower(cb)) return false;
  }
  return true;
}

inline std::string trimAsciiWhitespace(std::string_view s) {
  std::size_t start = 0;
  while (start < s.size() &&
         (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' ||
          s[start] == '\n')) {
    ++start;
  }
  std::size_t end = s.size();
  while (end > start &&
         (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' ||
          s[end - 1] == '\n')) {
    --end;
  }
  return std::string(s.substr(start, end - start));
}

inline bool hasAsciiControlChar(std::string_view s) {
  for (unsigned char c : s) {
    if (c < 0x20 || c == 0x7F) return true;
  }
  return false;
}

inline bool isValidWindowsDrivePath(std::string_view p) {
  if (p.size() < 3) return false;
  unsigned char drive = static_cast<unsigned char>(p[0]);
  if (!std::isalpha(drive)) return false;
  if (p[1] != ':') return false;
  if (p[2] != '\\' && p[2] != '/') return false;
  return p.find(':', 2) == std::string_view::npos;
}

inline bool isValidModuleOrder(const backup::JsonValue &v) {
  if (v.isNull()) return true;
  if (!v.isArray()) return false;
  constexpr std::array<std::string_view, 5> kModules = {
      "music", "devices", "verification", "focus", "quota"};
  const auto &arr = v.asArray();
  if (arr.size() != kModules.size()) return false;
  for (std::string_view id : kModules) {
    bool found = false;
    for (const auto &item : arr) {
      if (item.isString() && item.asString() == id) {
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  return true;
}

inline std::string normalizeTransportTheme(std::string_view name) {
  if (name == "Ripple") return "Reef";
  if (name == "Glaze") return "Mist";
  constexpr std::array<std::string_view, 8> kThemes = {
      "Reef", "Sand", "Mist", "InkIsle", "Tide", "Whitespace", "Halo", "Layered"};
  if (std::ranges::find(kThemes, name) != kThemes.end()) {
    return std::string(name);
  }
  return "Layered";
}

inline std::string normalizeLanguageCode(std::string_view lang) {
  std::string lower;
  lower.reserve(lang.size());
  for (unsigned char c : lang) {
    lower.push_back(static_cast<char>(std::tolower(c)));
  }
  if (lower.empty() || lower == "zh" || lower == "zh-cn" || lower == "zh_cn" ||
      lower == "zh-hans") {
    return "zh-CN";
  }
  if (lower == "zh-tw" || lower == "zh_tw" || lower == "zh-hk" ||
      lower == "zh-hant") {
    return "zh-TW";
  }
  if (lower == "en" || lower == "en-us" || lower == "en_us" ||
      lower == "en-gb") {
    return "en-US";
  }
  if (lower == "ja" || lower == "ja-jp" || lower == "ja_jp") {
    return "ja-JP";
  }
  return "zh-CN";
}

inline std::string canonicalizeEnumToken(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char c : raw) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '-' || c == '_') {
      continue;
    }
    out.push_back(static_cast<char>(std::tolower(c)));
  }
  return out;
}

} // namespace detail

inline constexpr std::array<std::string_view, 5> kIslandMaterialKeys = {
    "ClassicCapsuleMaterial",
    "IslandMaterial",
    "MiniMaterial",
    "MiniExpandedMaterial",
    "PopupMaterial",
};

inline std::string normalizeMusicCardMode(std::string_view raw,
                                          bool *wasKnown = nullptr) {
  const std::string token = detail::canonicalizeEnumToken(raw);
  if (token == "split") {
    if (wasKnown) *wasKnown = true;
    return "Split";
  }
  if (token == "lyricsonly" || token == "lyrics") {
    if (wasKnown) *wasKnown = true;
    return "LyricsOnly";
  }
  if (token == "playeronly" || token == "player") {
    if (wasKnown) *wasKnown = true;
    return "PlayerOnly";
  }
  if (wasKnown) *wasKnown = false;
  return "Split";
}

inline std::string normalizeIslandMaterial(std::string_view raw,
                                           bool *wasKnown = nullptr) {
  const std::string token = detail::canonicalizeEnumToken(raw);
  if (token == "liquidglass" || token == "glass" || token == "lumen" ||
      token == "lightfield" || token == "luminous" || token == "luminousglass") {
    if (wasKnown) *wasKnown = true;
    return "LiquidGlass";
  }
  if (token == "monetfrost" || token == "mica" || token == "micaalt") {
    if (wasKnown) *wasKnown = true;
    return "MonetFrost";
  }
  if (token == "monetglass" || token == "monetblur") {
    if (wasKnown) *wasKnown = true;
    return "MonetGlass";
  }
  if (token == "colorcard") {
    if (wasKnown) *wasKnown = true;
    return "ColorCard";
  }
  if (token == "soliddark" || token == "solidlight" || token == "obsidian" ||
      token == "smokedcrystal" || token == "acrylic" ||
      token == "acrylicclassic") {
    if (wasKnown) *wasKnown = true;
    return "SolidDark";
  }
  if (wasKnown) *wasKnown = false;
  return "LiquidGlass";
}

/// 纯 C++23 音乐卡片形态乐观切换状态机：带 2500ms 有界超时与失败/只读强制回滚，杜绝乐观态死锁。
struct MusicModeOverrideState {
  static constexpr std::int64_t kTimeoutMs = 2500;
  std::optional<std::string> pendingMode;
  std::string rollbackMode = "Split";
  std::int64_t startedAtMs = 0;

  void begin(std::string_view currentAuthoritativeMode,
             std::string_view targetMode,
             std::int64_t nowMs) {
    rollbackMode = normalizeMusicCardMode(currentAuthoritativeMode);
    pendingMode = normalizeMusicCardMode(targetMode);
    startedAtMs = nowMs;
  }

  /// 与内核权威配置和单调时钟对账；当确认一致、超时或显式回滚时清除乐观态并返回 true。
  bool reconcile(std::string_view authoritativeMode,
                 std::int64_t nowMs,
                 bool forceRollback = false) {
    if (!pendingMode.has_value()) return false;
    const std::string auth = normalizeMusicCardMode(authoritativeMode);
    const bool confirmed = (*pendingMode == auth);
    const bool timedOut = (nowMs >= startedAtMs && (nowMs - startedAtMs) >= kTimeoutMs);
    if (forceRollback || confirmed || timedOut) {
      pendingMode.reset();
      return true;
    }
    return false;
  }

  [[nodiscard]] std::string effectiveMode(
      std::string_view authoritativeMode) const {
    if (pendingMode.has_value()) return *pendingMode;
    return normalizeMusicCardMode(authoritativeMode);
  }
};

// Bounded recursive deep-merge: merges src into dst in-place.
// - Nested JSON objects merge recursively up to kMaxSettingsMergeDepth.
// - JSON arrays are treated as user-owned values (not element-merged).
// - Type mismatches against existing canonical defaults keep the default.
// - Unknown keys (e.g. WaterDate, WaterMl, persistent, AllowedSources) are
//   preserved.
inline void deepMergeObject(backup::JsonValue &dst,
                            const backup::JsonValue &src, int depth = 0) {
  if (!dst.isObject() || !src.isObject()) return;
  if (depth >= kMaxSettingsMergeDepth) return;

  auto &dstObj = dst.asObject();
  for (const auto &[k, v] : src.asObject()) {
    if (depth == 0) {
      if (v.isNull() && std::string_view(k).ends_with("SoundSource")) {
        continue;
      }
      if (k == "CapsuleCornerRadius" && v.isNull()) {
        continue;
      }
      if (k == "IslandModuleOrder") {
        if (detail::isValidModuleOrder(v)) {
          dstObj[k] = v;
        }
        continue;
      }
    }

    auto it = dstObj.find(k);
    if (it != dstObj.end()) {
      if (it->second.isObject() && v.isObject()) {
        deepMergeObject(it->second, v, depth + 1);
        continue;
      }
      if (it->second.data.index() != v.data.index()) {
        // Type mismatch: keep canonical default for this field.
        continue;
      }
      dstObj[k] = v;
    } else {
      dstObj[k] = v;
    }
  }
}

// Element-by-element sanitizer for SelectedSources, IgnoredSources, and
// LocalFolders. Drops non-string or invalid items instead of aborting the whole
// array migration.
inline backup::JsonValue sanitizeMediaStringList(const backup::JsonValue &input,
                                                 bool isLocalFolders,
                                                 std::size_t maxLen) {
  backup::JsonValue::Array out;
  if (!input.isArray()) return backup::JsonValue(std::move(out));

  for (const auto &entry : input.asArray()) {
    if (out.size() >= kMaxMediaListItems) break;
    if (!entry.isString()) continue;
    std::string item = detail::trimAsciiWhitespace(entry.asString());
    if (item.empty() || item.size() > maxLen) continue;
    if (detail::hasAsciiControlChar(item)) continue;
    if (isLocalFolders && !detail::isValidWindowsDrivePath(item)) continue;

    bool seen = false;
    for (const auto &existing : out) {
      if (detail::asciiEqualsIgnoreCase(existing.asString(), item)) {
        seen = true;
        break;
      }
    }
    if (!seen) {
      out.emplace_back(std::move(item));
    }
  }
  return backup::JsonValue(std::move(out));
}

inline void migrateMediaFields(backup::JsonValue &config,
                               const backup::JsonValue *defaults = nullptr) {
  if (!config.isObject()) return;
  auto &obj = config.asObject();

  if (auto it = obj.find("AllowedSources"); it != obj.end()) {
    if (it->second.isArray()) {
      constexpr std::array<std::string_view, 9> kLegacyPlayers = {
          "Netease", "QQMusic",    "Kugou",    "Kuwo", "Spotify",
          "Foobar2000", "MusicBee", "AIMP", "Browser"};
      backup::JsonValue::Array ignored;
      for (std::string_view id : kLegacyPlayers) {
        bool found = false;
        for (const auto &player : it->second.asArray()) {
          if (player.isString() &&
              detail::asciiEqualsIgnoreCase(player.asString(), id)) {
            found = true;
            break;
          }
        }
        if (!found) ignored.emplace_back(std::string(id));
      }
      obj["IgnoredSources"] = backup::JsonValue(std::move(ignored));
      obj["PlayerFilterVersion"] = backup::JsonValue(2.0);
    }
    obj.erase("AllowedSources");
  }

  auto sanitizeKey = [&](const char *key, bool isFolders, std::size_t maxLen) {
    auto it = obj.find(key);
    if (it != obj.end()) {
      const bool inputNonEmpty =
          it->second.isArray() && !it->second.asArray().empty();
      backup::JsonValue cleaned =
          sanitizeMediaStringList(it->second, isFolders, maxLen);
      // 非空用户数组若全被清洗为无效项，回退到该字段规范默认值，避免 Selected 模式静默全禁所有来源。
      if (inputNonEmpty && cleaned.asArray().empty() && defaults != nullptr &&
          defaults->isObject()) {
        const auto dit = defaults->asObject().find(key);
        if (dit != defaults->asObject().end()) {
          obj[key] = dit->second;
          return;
        }
      }
      obj[key] = std::move(cleaned);
    }
  };
  sanitizeKey("SelectedSources", false, 64);
  sanitizeKey("IgnoredSources", false, 256);
  sanitizeKey("LocalFolders", true, 32767);
}

// Bounded recursive partial object merge: merges incoming partial patch into
// existing object in-place without clobbering sibling nested keys (such as
// taskbar.noLyricDisplay.{searching,instrumental,notFound,customText,hideSearchingHint}).
inline void mergePartialObject(backup::JsonValue &existing,
                               const backup::JsonValue &incoming,
                               int depth = 0) {
  if (!existing.isObject() || !incoming.isObject()) return;
  if (depth >= kMaxSettingsMergeDepth) return;
  auto &dstObj = existing.asObject();
  for (const auto &[k, v] : incoming.asObject()) {
    auto it = dstObj.find(k);
    if (it != dstObj.end() && it->second.isObject() && v.isObject()) {
      mergePartialObject(it->second, v, depth + 1);
    } else {
      dstObj[k] = v;
    }
  }
}

inline void sanitizeMotionObject(backup::JsonValue &config,
                                 const backup::JsonValue &defaultsObj) {
  if (!config.isObject() || !defaultsObj.isObject()) return;
  auto &obj = config.asObject();
  const auto &defMotion = defaultsObj.asObject().at("Motion");
  const auto &defMotionObj = defMotion.asObject();
  const auto &defSpringObj = defMotionObj.at("Spring").asObject();

  auto mIt = obj.find("Motion");
  if (mIt == obj.end() || !mIt->second.isObject()) {
    obj["Motion"] = defMotion;
    mIt = obj.find("Motion");
  }
  auto &motion = mIt->second.asObject();

  // Migrate legacy flat Motion*/Spring* aliases into nested Motion only when the
  // nested field is still at its default, then erase flat shadow keys so stale
  // aliases can never override canonical nested Motion values.
  auto absorbFlatNumber = [&](const char *flatKey,
                              backup::JsonValue::Object &target,
                              const backup::JsonValue::Object &defObj,
                              const char *nestedKey) {
    auto fIt = obj.find(flatKey);
    if (fIt == obj.end()) return;
    if (fIt->second.isNumber() && std::isfinite(fIt->second.asNumber())) {
      auto tIt = target.find(nestedKey);
      const bool nestedUnchanged =
          (tIt == target.end() || !tIt->second.isNumber() ||
           tIt->second.asNumber() == defObj.at(nestedKey).asNumber());
      if (nestedUnchanged) {
        target[nestedKey] = fIt->second;
      }
    }
    obj.erase(fIt);
  };

  auto sItPre = motion.find("Spring");
  if (sItPre == motion.end() || !sItPre->second.isObject()) {
    motion["Spring"] = defMotionObj.at("Spring");
    sItPre = motion.find("Spring");
  }
  auto &springPre = sItPre->second.asObject();

  absorbFlatNumber("MotionRadius", motion, defMotionObj, "Radius");
  absorbFlatNumber("MotionDuration", motion, defMotionObj, "Duration");
  absorbFlatNumber("MotionCollapseDuration", motion, defMotionObj, "CollapseDuration");
  absorbFlatNumber("MotionGap", motion, defMotionObj, "Gap");
  absorbFlatNumber("SpringStiffness", springPre, defSpringObj, "Stiffness");
  absorbFlatNumber("SpringDamping", springPre, defSpringObj, "Damping");
  absorbFlatNumber("SpringMass", springPre, defSpringObj, "Mass");

  if (auto fcIt = obj.find("MotionCurve"); fcIt != obj.end()) {
    if (motion.find("Curve") == motion.end() || motion["Curve"].isNull()) {
      motion["Curve"] = fcIt->second;
    }
    obj.erase(fcIt);
  }
  if (auto flIt = obj.find("MotionLock"); flIt != obj.end()) {
    if (flIt->second.isBool()) {
      auto lIt = motion.find("Lock");
      if (lIt == motion.end() || !lIt->second.isBool() || !lIt->second.asBool()) {
        motion["Lock"] = flIt->second;
      }
    }
    obj.erase(flIt);
  }

  auto clampMotionField = [&](backup::JsonValue::Object &target,
                              const backup::JsonValue::Object &defObj,
                              const char *k, NumericRange r) {
    auto it = target.find(k);
    if (it == target.end() || !it->second.isNumber() ||
        !std::isfinite(it->second.asNumber())) {
      target[k] = defObj.at(k);
    } else {
      target[k] = backup::JsonValue(bounds::clampRange(it->second.asNumber(), r));
    }
  };

  clampMotionField(motion, defMotionObj, "Radius", bounds::kMotionRadius);
  clampMotionField(motion, defMotionObj, "Duration", bounds::kMotionDuration);
  clampMotionField(motion, defMotionObj, "CollapseDuration", bounds::kMotionCollapseDuration);
  clampMotionField(motion, defMotionObj, "Gap", bounds::kMotionGap);

  if (auto lIt = motion.find("Lock"); lIt == motion.end() || !lIt->second.isBool()) {
    motion["Lock"] = backup::JsonValue(false);
  }

  if (auto cIt = motion.find("Curve"); cIt != motion.end() && !cIt->second.isNull()) {
    bool validCurve = false;
    if (cIt->second.isArray() && cIt->second.asArray().size() == 4) {
      validCurve = true;
      for (const auto &pt : cIt->second.asArray()) {
        if (!pt.isNumber() || !std::isfinite(pt.asNumber()) ||
            pt.asNumber() < 0.0 || pt.asNumber() > 1.0) {
          validCurve = false;
          break;
        }
      }
    }
    if (!validCurve) {
      motion["Curve"] = backup::JsonValue(nullptr);
    }
  }

  auto sIt = motion.find("Spring");
  if (sIt == motion.end() || !sIt->second.isObject()) {
    motion["Spring"] = defMotionObj.at("Spring");
  } else {
    auto &spring = sIt->second.asObject();
    clampMotionField(spring, defSpringObj, "Stiffness", bounds::kSpringStiffness);
    clampMotionField(spring, defSpringObj, "Damping", bounds::kSpringDamping);
    clampMotionField(spring, defSpringObj, "Mass", bounds::kSpringMass);
  }
}

// Keep paired flat/nested dock & taskbar aliases consistent after normalization.
inline void syncBidirectionalAliases(backup::JsonValue &config,
                                    const backup::JsonValue *originalInput = nullptr) {
  if (!config.isObject()) return;
  auto &dst = config.asObject();
  const backup::JsonValue::Object *inputObj =
      (originalInput && originalInput->isObject()) ? &originalInput->asObject() : nullptr;
  auto inputHas = [&](const char *key) {
    return inputObj && inputObj->find(key) != inputObj->end();
  };
  auto nestedInputHas = [&](const char *key) {
    if (!inputObj) return false;
    auto tbIt = inputObj->find("taskbar");
    if (tbIt == inputObj->end() || !tbIt->second.isObject()) return false;
    return tbIt->second.asObject().find(key) != tbIt->second.asObject().end();
  };

  // dockMode <-> TaskbarModeEnabled
  std::string dm = "Top";
  if (auto it = dst.find("dockMode"); it != dst.end() && it->second.isString()) {
    const auto &s = it->second.asString();
    if (s == "Top" || s == "Side" || s == "Taskbar") dm = s;
  }
  const bool tbEnabled = (dst.find("TaskbarModeEnabled") != dst.end() &&
                          dst["TaskbarModeEnabled"].isBool() &&
                          dst["TaskbarModeEnabled"].asBool());
  if (dm == "Top" && tbEnabled) {
    dm = "Taskbar";
  }
  dst["dockMode"] = backup::JsonValue(dm);
  dst["TaskbarModeEnabled"] = backup::JsonValue(dm == "Taskbar");

  // Floating <-> dragToSideDock / dockMode="Side" mutual exclusion
  bool floating = (dst.find("Floating") != dst.end() &&
                   dst["Floating"].isBool() && dst["Floating"].asBool());
  bool dragSide = (dst.find("dragToSideDock") != dst.end() &&
                   dst["dragToSideDock"].isBool() &&
                   dst["dragToSideDock"].asBool());
  if (dm == "Side") {
    dragSide = true;
    floating = false;
  } else if (floating && dragSide) {
    dragSide = false;
  }
  dst["Floating"] = backup::JsonValue(floating);
  dst["dragToSideDock"] = backup::JsonValue(dragSide);

  // TaskbarDockAlign <-> taskbar.alignMode and TaskbarPosition <-> taskbar.positionPct
  if (auto tbIt = dst.find("taskbar"); tbIt != dst.end() && tbIt->second.isObject()) {
    auto &tb = tbIt->second.asObject();
    auto alignIt = tb.find("alignMode");
    auto flatAlignIt = dst.find("TaskbarDockAlign");
    std::string align = "Auto";
    const bool flatAlignExplicit = inputHas("TaskbarDockAlign");
    const bool nestedAlignExplicit = nestedInputHas("alignMode");
    if (flatAlignExplicit && flatAlignIt != dst.end() && flatAlignIt->second.isString()) {
      const auto &s = flatAlignIt->second.asString();
      if (s == "Free" || s == "Auto" || s == "Left" || s == "Right") align = s;
    } else if (nestedAlignExplicit && alignIt != tb.end() && alignIt->second.isString()) {
      const auto &s = alignIt->second.asString();
      if (s == "Free" || s == "Auto" || s == "Left" || s == "Right") align = s;
    } else {
      if (flatAlignIt != dst.end() && flatAlignIt->second.isString()) {
        const auto &s = flatAlignIt->second.asString();
        if (s == "Free" || s == "Auto" || s == "Left" || s == "Right") align = s;
      }
      if (alignIt != tb.end() && alignIt->second.isString()) {
        const auto &s = alignIt->second.asString();
        if ((s == "Free" || s == "Left" || s == "Right") && align == "Auto") align = s;
      }
    }
    tb["alignMode"] = backup::JsonValue(align);
    dst["TaskbarDockAlign"] = backup::JsonValue(align);

    double pos = 0.0;
    const bool flatPosExplicit = inputHas("TaskbarPosition");
    const bool nestedPosExplicit = nestedInputHas("positionPct");
    auto readPos = [](const backup::JsonValue &v, double fallback) {
      if (v.isNumber() && std::isfinite(v.asNumber())) return std::clamp(v.asNumber(), 0.0, 100.0);
      return fallback;
    };
    if (flatPosExplicit) {
      if (auto pIt = dst.find("TaskbarPosition"); pIt != dst.end()) pos = readPos(pIt->second, 0.0);
    } else if (nestedPosExplicit) {
      if (auto npIt = tb.find("positionPct"); npIt != tb.end()) pos = readPos(npIt->second, 0.0);
    } else {
      if (auto pIt = dst.find("TaskbarPosition");
          pIt != dst.end() && pIt->second.isNumber() && std::isfinite(pIt->second.asNumber())) {
        pos = std::clamp(pIt->second.asNumber(), 0.0, 100.0);
      }
      if (auto npIt = tb.find("positionPct");
          npIt != tb.end() && npIt->second.isNumber() && std::isfinite(npIt->second.asNumber())) {
        const double nestedPos = std::clamp(npIt->second.asNumber(), 0.0, 100.0);
        if (pos == 0.0 && nestedPos != 0.0) pos = nestedPos;
      }
    }
    tb["positionPct"] = backup::JsonValue(pos);
    dst["TaskbarPosition"] = backup::JsonValue(pos);
  }
}

// Canonical settings normalizer shared by Model::Model, Model::reloadSettings,
// and backup::normalizeSettingsObject.
inline backup::JsonValue normalizeSettingsJsonValue(
    const backup::JsonValue &input, bool stripSensitive = false) {
  backup::JsonValue defaultsObj = canonicalDefaultSettingsObject();
  backup::JsonValue merged = defaultsObj;
  if (input.isObject()) {
    deepMergeObject(merged, input, 0);
  }

  migrateMediaFields(merged, &defaultsObj);
  sanitizeMotionObject(merged, defaultsObj);

  auto &dst = merged.asObject();
  auto clampField = [&](const char *key, NumericRange r) {
    auto it = dst.find(key);
    double v = (it != dst.end() && it->second.isNumber())
                   ? it->second.asNumber()
                   : r.fallback;
    dst[key] = backup::JsonValue(bounds::clampRange(v, r));
  };

  clampField("CompactWidth", bounds::kCompactWidth);
  clampField("AutoCompactMaxWidth", bounds::kAutoCompactMaxWidth);
  clampField("FontSize", bounds::kFontSize);
  clampField("IslandOpacity", bounds::kIslandOpacity);
  clampField("TopFraction", bounds::kTopFraction);
  clampField("CenterX", bounds::kCenterX);
  clampField("TaskbarPosition", bounds::kTaskbarPosition);
  clampField("TaskbarWidth", bounds::kTaskbarWidth);
  clampField("OffsetMilliseconds", bounds::kOffsetMilliseconds);
  clampField("NotificationHistoryDays", bounds::kNotificationHistoryDays);
  clampField("FileShelfMaxItems", bounds::kFileShelfMaxItems);
  clampField("FileShelfTtlHours", bounds::kFileShelfTtlHours);
  clampField("ClipboardMaxItems", bounds::kClipboardMaxItems);
  clampField("ClipboardMaxItemBytes", bounds::kClipboardMaxItemBytes);
  clampField("NotificationInboxMaxItems", bounds::kNotificationInboxMaxItems);
  clampField("IslandTopGap", bounds::kIslandTopGap);
  clampField("NotificationVolume", bounds::kNotificationVolume);
  clampField("TodoVolume", bounds::kTodoVolume);
  clampField("DeviceVolume", bounds::kDeviceVolume);
  clampField("TimerVolume", bounds::kTimerVolume);
  for (const char *prefix : {"Notification", "Todo", "Device", "Timer"}) {
    const std::string srcKey = std::string(prefix) + "SoundSource";
    const std::string pathKey = std::string(prefix) + "SoundPath";
    // 旧配置可能未记录来源，不能将补齐的默认值视为用户显式选择。
    if (input.isObject()) {
      const auto &stored = input.asObject();
      const auto src = stored.find(srcKey);
      if (src != stored.end() && src->second.isString() &&
          (src->second.asString() == "Builtin" || src->second.asString() == "Custom")) {
        continue;
      }
      auto pathIt = dst.find(pathKey);
      const bool hasPath =
          (pathIt != dst.end() && pathIt->second.isString() && !pathIt->second.asString().empty());
      dst[srcKey] = backup::JsonValue(std::string(hasPath ? "Custom" : "Builtin"));
    }
  }
  {
    auto it = dst.find("CapsuleCornerRadius");
    double r = (it != dst.end() && it->second.isNumber() &&
                std::isfinite(it->second.asNumber()))
                   ? it->second.asNumber()
                   : bounds::kCapsuleCornerRadius.fallback;
    dst["CapsuleCornerRadius"] = backup::JsonValue(
        r <= 0.0 ? bounds::kCapsuleCornerRadius.fallback
                 : bounds::clampRange(r, bounds::kCapsuleCornerRadius));
  }

  if (auto it = dst.find("TransportTheme");
      it != dst.end() && it->second.isString()) {
    dst["TransportTheme"] =
        backup::JsonValue(detail::normalizeTransportTheme(it->second.asString()));
  } else {
    dst["TransportTheme"] = backup::JsonValue(std::string("Layered"));
  }
  if (auto it = dst.find("MusicCardMode");
      it != dst.end() && it->second.isString()) {
    dst["MusicCardMode"] =
        backup::JsonValue(normalizeMusicCardMode(it->second.asString()));
  } else {
    dst["MusicCardMode"] = backup::JsonValue(std::string("Split"));
  }
  for (std::string_view matKey : kIslandMaterialKeys) {
    const std::string keyStr(matKey);
    if (auto it = dst.find(keyStr); it != dst.end() && it->second.isString()) {
      dst[keyStr] = backup::JsonValue(normalizeIslandMaterial(it->second.asString()));
    } else {
      dst[keyStr] = backup::JsonValue(std::string("LiquidGlass"));
    }
  }
  if (auto it = dst.find("Language");
      it != dst.end() && it->second.isString()) {
    dst["Language"] =
        backup::JsonValue(detail::normalizeLanguageCode(it->second.asString()));
  } else {
    dst["Language"] = backup::JsonValue(std::string("zh-CN"));
  }
  if (auto it = dst.find("TaskbarStyle");
      it == dst.end() || !it->second.isString() ||
      (it->second.asString() != "Transparent" &&
       it->second.asString() != "Pill")) {
    dst["TaskbarStyle"] = backup::JsonValue(std::string("Transparent"));
  }
  if (auto it = dst.find("TaskbarDockAlign");
      it == dst.end() || !it->second.isString() ||
      (it->second.asString() != "Free" && it->second.asString() != "Auto" &&
       it->second.asString() != "Left" && it->second.asString() != "Right")) {
    dst["TaskbarDockAlign"] = backup::JsonValue(std::string("Auto"));
  }
  // 迁移层统一收敛已移除的 Mini 枚举：HiddenDisplay=="Mini" -> "Strip"，非 "Classic" 的 IslandSizeMode -> "Classic"
  if (auto it = dst.find("HiddenDisplay");
      it == dst.end() || !it->second.isString() ||
      (it->second.asString() != "None" && it->second.asString() != "Strip")) {
    dst["HiddenDisplay"] = backup::JsonValue(std::string("Strip"));
  }
  if (auto it = dst.find("IslandSizeMode");
      it == dst.end() || !it->second.isString() ||
      it->second.asString() != "Classic") {
    dst["IslandSizeMode"] = backup::JsonValue(std::string("Classic"));
  }
  if (auto it = dst.find("SettingsTheme");
      it == dst.end() || !it->second.isString() ||
      (it->second.asString() != "System" && it->second.asString() != "Light" &&
       it->second.asString() != "Dark")) {
    dst["SettingsTheme"] = backup::JsonValue(std::string("System"));
  }
  {
    auto &glassVal = dst["DesktopWidgetGlass"];
    if (!glassVal.isObject()) {
      glassVal = defaultsObj.asObject().at("DesktopWidgetGlass");
    }
    auto &g = glassVal.asObject();
    auto clampGlassNum = [&](const char *k, double lo, double hi, double fb) {
      auto it = g.find(k);
      double v = (it != g.end() && it->second.isNumber() && std::isfinite(it->second.asNumber()))
                     ? it->second.asNumber()
                     : fb;
      g[k] = backup::JsonValue(std::clamp(v, lo, hi));
    };
    auto ensureGlassBool = [&](const char *k, bool fb) {
      auto it = g.find(k);
      g[k] = backup::JsonValue((it != g.end() && it->second.isBool()) ? it->second.asBool() : fb);
    };
    if (auto it = g.find("backdropMode");
        it == g.end() || !it->second.isString() ||
        (it->second.asString() != "wallpaper" && it->second.asString() != "live")) {
      g["backdropMode"] = backup::JsonValue(std::string("wallpaper"));
    }
    clampGlassNum("refraction", 0.0, 1.0, 0.65);
    clampGlassNum("dispersion", 0.0, 1.0, 0.35);
    clampGlassNum("blur", 0.0, 1.0, 0.55);
    clampGlassNum("saturation", 0.0, 2.0, 1.35);
    clampGlassNum("specularAngle", 0.0, 360.0, 135.0);
    clampGlassNum("tintStrength", 0.0, 1.0, 0.32);
    clampGlassNum("liveCaptureFps", 15.0, 60.0, 30.0);
    clampGlassNum("marginLeft", 0.0, 160.0, 16.0);
    clampGlassNum("marginTop", 0.0, 160.0, 16.0);
    clampGlassNum("marginRight", 0.0, 160.0, 16.0);
    clampGlassNum("marginBottom", 0.0, 160.0, 16.0);
    ensureGlassBool("borderEnabled", true);
    ensureGlassBool("pauseOnOccluded", true);
    if (auto it = g.find("cornerPreset");
        it == g.end() || !it->second.isString() ||
        (it->second.asString() != "small" && it->second.asString() != "medium" && it->second.asString() != "large")) {
      g["cornerPreset"] = backup::JsonValue(std::string("medium"));
    }
    if (auto it = g.find("widgetTheme");
        it == g.end() || !it->second.isString() ||
        (it->second.asString() != "default" && it->second.asString() != "macos")) {
      g["widgetTheme"] = backup::JsonValue(std::string("default"));
    }
    if (auto it = g.find("customFontFamily"); it == g.end() || !it->second.isString()) {
      g["customFontFamily"] = backup::JsonValue(std::string(""));
    }
  }

  syncBidirectionalAliases(merged, input.isObject() ? &input : nullptr);

  if (stripSensitive) {
    backup::stripSensitiveFields(merged);
  }
  return merged;
}

/// 纯 C++23 滑块样式 IPC 配置前置校验与安全对象查找助手（与 Model::configure 的 ProgressBarThumbSelection 保持同源契约）。
inline bool applyProgressBarThumbSelection(backup::JsonValue &settings,
                                           const backup::JsonValue &value,
                                           std::string &errOut) {
  if (!settings.isObject()) {
    errOut = "配置对象无效";
    return false;
  }
  if (!value.isString()) {
    errOut = "滑块样式参数类型错误";
    return false;
  }
  const std::string &shape = value.asString();
  const bool thumbEnabled = (shape != "None");
  if (thumbEnabled) {
    constexpr std::array<std::string_view, 8> kValidThumbs = {
        "Pill", "Circle", "Square", "Diamond", "Heart", "Flower", "Clam", "Puffy"};
    if (std::ranges::find(kValidThumbs, std::string_view(shape)) == kValidThumbs.end()) {
      errOut = "滑块样式无效";
      return false;
    }
  }
  auto &root = settings.asObject();
  auto it = root.find("MusicCustomLayout");
  if (it == root.end() || !it->second.isObject()) {
    backup::JsonValue defaultsObj = canonicalDefaultSettingsObject();
    if (auto defIt = defaultsObj.asObject().find("MusicCustomLayout");
        defIt != defaultsObj.asObject().end() && defIt->second.isObject()) {
      root["MusicCustomLayout"] = defIt->second;
    } else {
      root["MusicCustomLayout"] = backup::JsonValue(backup::JsonValue::Object{});
    }
  }
  auto &layout = root["MusicCustomLayout"].asObject();
  if (thumbEnabled) {
    root["ProgressBarThumb"] = backup::JsonValue(shape);
    layout["thumbStyle"] = backup::JsonValue(shape);
  }
  layout["thumbEnabled"] = backup::JsonValue(thumbEnabled);
  root["ProgressBarThumbEnabled"] = backup::JsonValue(thumbEnabled);
  errOut.clear();
  return true;
}

} // namespace island::settings_merge
