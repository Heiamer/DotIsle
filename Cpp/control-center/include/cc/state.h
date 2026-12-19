#pragma once

#include "cc/ipc_client.h"
#include "cc/settings_store.h"
#include "cc/text_input.h"
#include "cc/theme.h"
#include "cc/widget_catalog.h"

#include <string>

namespace dotisle::cc {

enum class PageId {
    Overview = 0,
    IslandCore = 1,
    Widgets = 2,
    Appearance = 3,
    Integrations = 4,
    System = 5,
};

struct ControlCenterState {
    PageId activePage = PageId::Overview;
    ThemeMode themeMode = ThemeMode::Light;
    SettingsStore store{};
    IslandLiveSnapshot live{};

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
    float scrollOffsetY = 0.0f;
    float maxScrollY = 0.0f;
    float viewportWidth = 1200.0f;
    float viewportHeight = 780.0f;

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
};

} // namespace dotisle::cc
