#pragma once
#include "persistent.h"
#include "idle_fallback.h"
#include "clipboard.h"
#include <string>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace island {
enum class Card { music, timer, todo, clock, notice, quota, extension, inbox, clipboard, shelf, aiSession, im };
struct ImConversationRow {
    std::wstring id, sourceKey, sourceLabel, conversation, preview, timeLabel;
    unsigned unreadCount = 0;
    bool privacyMasked = false;
    bool operator==(const ImConversationRow&) const = default;
};
struct AiSessionRow {
    std::wstring id, source, provider, model, workspace, title, stage, status;
    std::wstring elapsedText, tokenSummary, quotaSummary;
    std::wstring approvalPrompt, approvalCommand, workingDir;
    float progress = -1.f;
    float remainingQuotaPct = -1.f;
    bool unread = false;
    bool awaitingApproval = false;
    bool canFocus = false;
    uint32_t pid = 0;
    uint64_t hwnd = 0;
    std::wstring approvalId;
    bool operator==(const AiSessionRow&) const = default;
};
struct ShelfRow {
    std::wstring id, path, displayName, sizeText;
    uint32_t fileCount = 1;
    bool isDirectory = false;
    bool missing = false;
    bool operator==(const ShelfRow&) const = default;
};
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
    std::optional<std::array<double, 4>> curve;
    double duration = 480, collapse = 440, stiffness = 380, damping = 28, mass = 0.8;
    bool operator==(const Motion&) const = default;
};
struct ProgressStyle {
    std::wstring bar = L"Normal", thumb = L"Pill";
    bool enabled = false, spin = false, glow = true;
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
    bool contains(float xpos, float ypos) const {
        return xpos >= left && xpos < left + width && ypos >= top && ypos < top + height;
    }
};
struct PanelGeometry {
    std::array<Box, 49> boxes{};
    unsigned alignment = 0;
    bool preset = false;
    bool operator==(const PanelGeometry&) const = default;
};
struct TodoRow {
    std::wstring id, title, clock;
    bool operator==(const TodoRow&) const = default;
};
struct InboxRow {
    std::wstring id, appName, title, body, clock, sourceId;
    bool unread = false;
    bool operator==(const InboxRow&) const = default;
};
struct QuotaRow {
    std::wstring provider, name, status, detail;
    float hourPct = -1.f, weekPct = -1.f, percent = -1.f;
    bool operator==(const QuotaRow&) const = default;
};
struct ClipboardRow {
    std::wstring id, preview, badge, timeLabel, sourceApp, searchText;
    ClipboardKind kind = ClipboardKind::text;
    bool pinned = false;
    bool restorable = true;
    uint32_t imageWidth = 0, imageHeight = 0;
    uint32_t thumbnailWidth = 0, thumbnailHeight = 0;
    std::shared_ptr<const std::vector<uint8_t>> thumbnailBgra;
    bool operator==(const ClipboardRow&) const = default;
};
struct NoLyricDisplayConfig {
    std::wstring searching = L"Title"; // Title / Artist / Custom / Empty
    std::wstring instrumental = L"Title";
    std::wstring notFound = L"Title";
    std::wstring customText;
    bool hideSearchingHint = false;
    bool operator==(const NoLyricDisplayConfig&) const = default;
};
struct SideDockConfig {
    std::wstring edge = L"Left";                 // Left / Right
    double yRatio = 0.45;                        // 0.0..1.0
    std::wstring expandTrigger = L"Click";       // Click / Hover
    std::wstring coverProgressStyle = L"Stroke"; // Stroke / Wave / Off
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
    std::wstring expandTrigger = L"Click"; // Click / Hover
    bool showPlayerBadge = true;
    std::wstring coverProgressStyle = L"Stroke"; // Stroke / Wave / Off
    NoLyricDisplayConfig noLyricDisplay;
    bool operator==(const TaskbarConfig&) const = default;
};
struct Activity {
    std::optional<PanelGeometry> panel;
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
    std::wstring classicMaterial = L"SmokedCrystal";
    std::wstring islandMaterial = L"SmokedCrystal";
    std::wstring miniMaterial = L"SmokedCrystal";
    std::wstring popupMaterial = L"SmokedCrystal";
    std::wstring colorSource = L"Content";
    float acrylicCardFrost = 40.f, acrylicCardOpacity = 60.f;
    float acrylicCapsuleFrost = 40.f, acrylicCapsuleOpacity = 0.f;
    unsigned seedColor = 0xa9e6cd;
    bool coverBackground = false, expandedMonet = true, lyricColorFromCover = true, expandedCoverOverlay = false;
    bool musicGlow = false, timerGlow = false, updateGlow = false;
    bool updateAvailable = false;
    std::wstring updateVersion;
    std::wstring musicGlowMode = L"Breath";
    std::wstring display;
    bool floating = false, swipe = true;
    double topFraction = 0.015;
    Card card = Card::music;
    DeviceKind device = DeviceKind::none;
    std::wstring id, title, detail, value, secondary, primary, auxiliary;
    std::vector<TodoRow> todoRows;
    std::vector<InboxRow> inboxRows;
    unsigned unreadNotificationCount = 0;
    std::vector<ExtensionBlock> blocks;
    std::vector<ExtensionButton> buttons;
    std::wstring extensionFeedback;
    // 本地 HTTP API 展示条目（api:<id>）的扩展字段：图标、进度与可点击链接。
    std::wstring displayIcon, displayLink;
    float displayProgress = -1.f;
    bool displayIndeterminate = false;
    std::vector<QuotaRow> quotaRows;
    size_t quotaFocus = 0;
    std::vector<AiSessionRow> aiSessionRows;
    unsigned aiSessionActiveCount = 0, aiSessionApprovalCount = 0, aiSessionUnreadCount = 0;
    std::wstring aiSessionStatus, aiSessionTokenBadge, aiSessionQuotaBadge, aiSessionFeedback;
    std::vector<ImConversationRow> imRows;
    unsigned imTotalUnread = 0, imConversationCount = 0;
    bool imPrivacyMode = false;
    std::wstring imSummary, imFeedback;
    std::vector<ClipboardRow> clipboardRows;
    bool clipboardPaused = false, clipboardAutoPaste = false;
    unsigned clipboardTotalCount = 0, clipboardPinnedCount = 0;
    std::wstring clipboardHotkey = L"Ctrl+Shift+V", clipboardStatus, clipboardFeedback;
    std::vector<ShelfRow> shelfRows;
    std::wstring shelfMode = L"copy";
    size_t shelfMaxItems = 20;
    bool shelfPersist = false;
    std::wstring shelfStatus;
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
    bool residentMicMuted = false;
    struct QuotaGauge {
        std::wstring provider;
        int percent;
        bool operator==(const QuotaGauge&) const = default;
    };
    std::vector<QuotaGauge> residentGauges;
    std::wstring residentQuotaProvider;
    int residentWeatherTemp = -999, residentQuotaPct = -1;
    bool residentBatteryCharging = false;
    persistent::Config persistent = persistent::Config::defaults();
    bool satelliteEnabled = true;
    std::wstring satelliteLabel;
    int satellitePercent = -1;
    bool satellitePaused = false;
    double revision = 0;
    unsigned delivery = 0;
    float progress = 0;
    bool running = false, enabled = true, animation = true, hoverExpand = false, hideFullscreen = true;
    bool hidePaused = true, keepVisible = false, topmost = true, mini = false;
    bool translation = true, wordHighlight = true, compactTranslation = true, clickAnywhere = true;
    bool chineseTwoLine = true, musicClickOpenApp = false, translationButton = true;
    bool notificationClickOpenApp = true, timerMonoDigits = true, edgeHoverReveal = false;
    bool notificationsEnabled = true, pauseNotifications = false, autoStart = false;
    std::wstring hiddenDisplay = L"Strip";
    bool autoCompact = true;
    float compactWidth = 260, maxCompact = 420;
    unsigned lyricColor = 0xddf6ff;
    unsigned expandedTextColor = 0xffffff;
    unsigned expandedComponentColor = 0xa9e6cd;
    float fontSize = 14;
    float opacity = 1, center = 0.5f, radius = 30, gap = 3, capsuleRadius = 21;
    bool hasRenderableSatelliteContent() const {
        if (secondary.empty() || secondary == L"resident") return false;
        if (secondary == L"music" || secondary.starts_with(L"timer:") || secondary.starts_with(L"practice:")) {
            return true;
        }
        return !satelliteLabel.empty() || satellitePercent >= 0;
    }
    bool hasSatellite() const { return satelliteEnabled && !mini && hasRenderableSatelliteContent(); }
    bool operator==(const Activity&) const = default;
};
} // namespace island
