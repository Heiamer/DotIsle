#pragma once
#include "persistent.h"
#include "idle_fallback.h"
#include "multi_monitor.h"
#include <string>
#include <array>
#include <optional>
#include <vector>

namespace island {
enum class Card { music, timer, todo, clock, notice, quota, calendar, extension };
struct ExtensionButton {
    std::wstring id, label;
    bool enabled = true;
    bool operator==(const ExtensionButton&) const = default;
};
struct ExtensionBlock {
    std::wstring kind, text, label;
    float value = 0;
    bool operator==(const ExtensionBlock&) const = default;
};
enum class DeviceKind { none, headphones, speaker, gamepad, mouse, keyboard, phone, volume, usb };
struct Motion {
    std::optional<std::array<double,4>> curve;
    double duration = 480, collapse = 440, stiffness = 380, damping = 28, mass = 0.8;
    bool operator==(const Motion&) const = default;
};
struct ProgressStyle {
    std::wstring bar = L"Normal", thumb = L"Pill";
    bool enabled = false, spin = false, glow = true;
    bool standardRail() const noexcept { return bar == L"Normal" && !enabled; }
    bool operator==(const ProgressStyle&) const = default;
};
struct ProgressPreview {
    ProgressStyle style;
    unsigned width = 360, ink = 0x28486a, rail = 0xc5ceda;
    bool animate = true;
};
struct Box {
    float left = 0, top = 0, width = 0, height = 0;
    bool operator==(const Box&) const = default;
    bool contains(float xpos,float ypos) const {
        return xpos>=left && xpos<left+width && ypos>=top && ypos<top+height;
    }
};
struct PanelGeometry {
    std::array<Box,49> boxes{};
    unsigned alignment = 0;
    bool preset = false;
    bool operator==(const PanelGeometry&) const = default;
};
struct TodoRow {
    std::wstring id, title, clock;
    bool operator==(const TodoRow&) const = default;
};
struct WorkbenchAudioRow {
    std::wstring id, name;
    int level = -1;
    bool muted = false;
    std::wstring actionId;
    bool operator==(const WorkbenchAudioRow&) const = default;
};
struct QuotaMetric {
    std::wstring label, value, resetText;
    float remaining = -1.f;
    bool operator==(const QuotaMetric&) const = default;
};
struct QuotaRow {
    std::wstring provider, name, plan, status, detail;
    float hourPct = -1.f, weekPct = -1.f, percent = -1.f;
    std::vector<QuotaMetric> metrics;
    bool operator==(const QuotaRow&) const = default;
};
struct WorkbenchSnapshot {
    std::vector<TodoRow> todos;
    std::wstring timerId, timerTitle, timerValue, timerAction, meetingId, meetingTitle, meetingTime;
    double timerRevision = 0;
    bool timerRunning = false, canJoin = false;
    float timerProgress = 0.f;
    bool todosEnabled = true;
    std::wstring dateLabel;
    int dayOfMonth = 0, firstWeekday = 0, daysInMonth = 0, daysInPreviousMonth = 0;
    int cpuPercent = -1, memPercent = -1;
    std::vector<int> cpuHistory, memHistory;
    std::vector<WorkbenchAudioRow> audioRows;
    bool quotaEnabled = false, quotaPending = false;
    std::vector<QuotaRow> quotaRows;
    bool operator==(const WorkbenchSnapshot&) const = default;
};
struct ShelfTile {
    std::wstring id, path, name, sizeText;
    bool isDirectory = false, missing = false;
    bool operator==(const ShelfTile&) const = default;
};
struct NoLyricDisplayConfig {
    std::wstring searching = L"Title";     // Title / Artist / Custom / Empty
    std::wstring instrumental = L"Title";
    std::wstring notFound = L"Title";
    std::wstring customText;
    bool hideSearchingHint = false;
    bool operator==(const NoLyricDisplayConfig&) const = default;
};
struct SideDockConfig {
    std::wstring edge = L"Left";                // Left / Right
    double yRatio = 0.45;                       // 0.0..1.0
    std::wstring expandTrigger = L"Click";      // Click / Hover
    std::wstring coverProgressStyle = L"Stroke";// Stroke / Wave / Off
    bool englishRotate90 = true;
    bool operator==(const SideDockConfig&) const = default;
};
struct TaskbarConfig {
    bool enabled = false;
    bool alwaysShow = true;
    bool transparent = true;
    bool autoAvoidIcons = true;
    std::wstring align = L"Auto";
    float position = 0.f;
    float width = 340.f;
    std::wstring expandTrigger = L"Click";      // Click / Hover
    bool showPlayerBadge = true;
    std::wstring coverProgressStyle = L"Stroke";// Stroke / Wave / Off
    NoLyricDisplayConfig noLyricDisplay;
    bool operator==(const TaskbarConfig&) const = default;
};
struct Activity {
    std::optional<PanelGeometry> panel;
    std::optional<WorkbenchSnapshot> workbench;
    std::wstring dockMode = L"Top"; // Top / Side / Taskbar
    bool dragToSideDock = true;
    SideDockConfig sideDock;
    TaskbarConfig taskbar;
    idle::Config idleFallback;
    idle::Decision idleState;
    Motion motion;
    ProgressStyle style;
    std::wstring transport = L"Layered";
    std::wstring musicLayout = L"Console";
    std::wstring musicCardMode = L"Split"; // Split / LyricsOnly / PlayerOnly
    std::wstring classicMaterial = L"LiquidGlass";
    std::wstring islandMaterial = L"LiquidGlass";
    std::wstring miniMaterial = L"LiquidGlass";
    std::wstring popupMaterial = L"LiquidGlass";
    std::wstring colorSource = L"Content";
    float acrylicCardFrost = 40.f, acrylicCardOpacity = 60.f;
    float acrylicCapsuleFrost = 40.f, acrylicCapsuleOpacity = 0.f;
    unsigned seedColor = 0xa9e6cd;
    bool coverBackground = false, expandedMonet = true, lyricColorFromCover = false, expandedCoverOverlay = false;
    bool musicGlow = false, timerGlow = false, updateGlow = false, updateAvailable = false;
    std::wstring musicGlowMode = L"Breath";
    std::wstring display;
    multi_monitor::Config multiMonitor;
    bool floating = false, swipe = true;
    double topFraction = 0.015;
    Card card = Card::music;
    DeviceKind device = DeviceKind::none;
    std::wstring id, title, detail, value, secondary, primary, auxiliary;
    uint32_t systemNotificationId = 0;
    std::vector<TodoRow> todoRows;
    std::vector<ShelfTile> shelfTiles;
    std::vector<ExtensionBlock> blocks;
    std::vector<ExtensionButton> buttons;
    std::wstring extensionFeedback;
    // 本地 HTTP API 展示条目（api:<id>）的扩展字段：图标、进度与可点击链接。
    std::wstring displayIcon, displayLink;
    std::wstring calendarLocation, calendarRange;
    bool calendarOngoing = false;
    float displayProgress = -1.f;
    bool displayIndeterminate = false;
    std::vector<QuotaRow> quotaRows;
    size_t quotaFocus = 0;
    unsigned todoDoneCount = 0, todoTotalCount = 0;
    bool timerIndefinite = false;
    unsigned residentPage = 0;
    std::wstring residentClock, residentDate, residentDeviceName;
    int residentCpu = -1, residentMem = -1, residentDeviceBattery = -1;
    double residentCpuFreqGhz = -1.0, residentMemUsedGib = -1.0;
    int residentGpu = -1;
    double residentGpuVramGib = -1.0;
    double residentNetRxKbps = -1.0, residentNetTxKbps = -1.0;
    double residentDiskReadKbps = -1.0, residentDiskWriteKbps = -1.0;
    int residentHostBattery = -1;
    bool residentHostCharging = false;
    bool residentMicMuted = false, residentMicInUse = false;
    struct QuotaGauge {
        std::wstring provider;
        int percent;
        bool operator==(const QuotaGauge&) const = default;
    };
    std::vector<QuotaGauge> residentGauges;
    std::wstring residentQuotaProvider;
    int residentWeatherTemp = -999, residentWeatherCode = -1, residentQuotaPct = -1;
    bool residentBatteryCharging = false;
    persistent::Config persistent = persistent::Config::defaults();
    bool satelliteEnabled = true;
    std::wstring satelliteLabel;
    int satellitePercent = -1;
    bool satellitePaused = false;
    double revision = 0;
    unsigned delivery = 0;
    float progress = 0;
    bool running = false, enabled = true, animation = true, hoverExpand = false, hideFullscreen = true, suppressedByFullscreen = false;
    bool hidePaused = true, keepVisible = false, topmost = true, mini = false;
    enum class LyricTransition { Slide, Scatter, Ink, Flip, Curtain, Wave, Zoom, Comet };
    LyricTransition lyricTransition = LyricTransition::Slide;
    enum class WordMotion { None, Bounce, Wave, Pop, Flip, Swing, Glow, Stretch, Kick, Tilt, Squeeze, Drop, Shake, Typewriter, JumpIn, WipeIn, FadeIn };
    WordMotion wordMotion = WordMotion::None;
    bool animatesWords() const noexcept { return wordMotion != WordMotion::None && animation && !persistent.reducedMotion; }
    bool lyricEmoji = false, lyricSnow = false, lyricPetals = false, lyricStars = false;
    bool translation = true, wordHighlight = true, compactTranslation = true, clickAnywhere = true;
    bool chineseTwoLine = true, musicClickOpenApp = false, translationButton = true;
    bool notificationClickOpenApp = true, timerMonoDigits = true, edgeHoverReveal = false;
    bool notificationsEnabled = true, pauseNotifications = false, autoStart = false;
    std::wstring hiddenDisplay = L"Strip";
    bool autoCompact = true;
    float compactWidth = 260, maxCompact = 420;
    unsigned lyricColor = 0xffffff;
    unsigned expandedTextColor = 0xffffff;
    unsigned expandedComponentColor = 0xa9e6cd;
    float fontSize = 14;
    std::wstring fontFamily;
    float opacity = 1, center = 0.5f, radius = 30, gap = 3, capsuleRadius = 21;
    int componentIndex = 0, componentCount = 0;
    bool hasSatellite() const { return satelliteEnabled && !mini && !secondary.empty(); }
    bool operator==(const Activity&) const = default;
};
}
