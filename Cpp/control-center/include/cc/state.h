#pragma once

#include "cc/i18n.h"
#include "cc/ipc_client.h"
#include "cc/settings_store.h"
#include "cc/text_input.h"
#include "cc/theme.h"
#include "cc/widget_catalog.h"

#include <string>

namespace dotisle::cc {

enum class PageId {
    Island = 0,               // 核心: 灵动岛
    FocusClipboard = 1,       // 核心: 专注与剪贴板
    Widgets = 2,              // 核心: 桌面组件
    MusicLyrics = 3,          // 核心: 音乐与歌词
    NotificationsDevices = 4, // 核心: 通知与设备
    AiQuota = 5,              // 智能与效率: AI 额度
    MailVerify = 6,           // 智能与效率: 邮箱验证
    HealthReminders = 7,      // 智能与效率: 健康提醒
    System = 8,               // 系统: 系统与更新
};

enum class StatusBannerSeverity {
    Info,
    Warning,
    Error,
};

struct ControlCenterState {
    PageId activePage = PageId::Island;
    ThemeMode themeMode = ThemeMode::Light;
    SettingsStore store{};
    IslandLiveSnapshot live{};

    // M3E 9-page sub-view & live interaction state
    int islandSubTab = 0;        // 0 = 全部, 1 = 外观与材质, 2 = 多屏与插件
    int focusPresetMinutes = 25; // 15 / 25 / 45 / 60
    bool reconnecting = false;
    std::string highlightedCardId;

    // Desktop Widgets page state (Phase 2)
    WidgetCategory widgetCategory = WidgetCategory::All;
    std::string selectedWidgetId;
    int widgetIdCounter = 1;

    // Integrations, Notifications & Mailbox page state (Phase 4)
    InboxFilter inboxFilter = InboxFilter::All;
    bool filterAppsEditingBlacklist = false;

    // System, Hotkeys & Updates page state (Phase 5)
    std::string recordingHotkeyKey;
    std::string hotkeyConflictMessage;
    std::string systemStatusBanner;
    StatusBannerSeverity systemStatusBannerSeverity = StatusBannerSeverity::Info;
    bool releaseNotesExpanded = false;
    std::string gesturePracticeSessionId = "cc-onboarding";

    void setStatusBanner(std::string message, StatusBannerSeverity severity = StatusBannerSeverity::Info) {
        systemStatusBanner = std::move(message);
        systemStatusBannerSeverity = systemStatusBanner.empty() ? StatusBannerSeverity::Info : severity;
    }

    void clearStatusBanner() noexcept {
        systemStatusBanner.clear();
        systemStatusBannerSeverity = StatusBannerSeverity::Info;
    }

    // Config Backup, Import/Export & Factory Reset state (Step 4)
    bool confirmFactoryResetPending = false;
    int autoBackupCount = 0;
    std::string latestBackupTime;
    std::string latestBackupName;
    std::string backupStatusMessage;

    // Interactive UI state
    std::string hoveredId;
    std::string pressedId;
    std::string focusedId;
    std::string draggingSliderId;
    bool focusVisible = false;
    bool caretVisible = true;
    bool scrollbarHovered = false;
    bool draggingScrollbar = false;
    float scrollOffsetY = 0.0f;
    float maxScrollY = 0.0f;
    float viewportWidth = 1200.0f;
    float viewportHeight = 760.0f;

    // Accessibility state (Windows High Contrast & TextScaleFactor)
    bool highContrast = false;
    float textScaleFactor = 1.0f;

    // Text input states (Settings Search, Custom Notification Filter, Custom AI Quota API, IMAP Mailbox)
    TextInputState searchInput{};
    TextInputState customNotifAppInput{};
    TextInputState customQuotaNameInput{};
    TextInputState customQuotaEndpointInput{};
    TextInputState customQuotaKeyInput{};
    TextInputState imapServerInput{};
    TextInputState imapAddressInput{};
    TextInputState imapPasswordInput{};

    // Inline Calendar Source form state (ICS URL / CalDAV / Local ICS File)
    std::string calendarSourceTypeInput = "IcsUrl";
    TextInputState calendarSourceNameInput{};
    TextInputState calendarSourceUrlInput{};
    TextInputState calendarSourceUsernameInput{};
    TextInputState calendarSourceCredentialInput{};
};

[[nodiscard]] inline std::string trState(const ControlCenterState& state, std::string_view key,
                                         std::string_view fallback = {}) {
    const std::string loc = i18n::resolveLocale(state.store.settings().language);
    return i18n::trFor(loc, key, fallback);
}

} // namespace dotisle::cc
