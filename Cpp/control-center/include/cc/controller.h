#pragma once

#include "cc/json.h"
#include "cc/layout.h"
#include "cc/motion.h"
#include "cc/state.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dotisle::cc {

enum class KeyCode {
    Up,
    Down,
    Left,
    Right,
    Tab,
    Enter,
    Space,
    PageUp,
    PageDown,
    Escape,
    Backspace,
    Delete,
    Home,
    End,
    SelectAll,
    SearchFocus,
};

enum class CursorKind {
    Arrow,
    Hand,
    IBeam,
};

using TextCaretHitTestFn = std::function<std::size_t(const LayoutItem& item, float clickX, float textScaleFactor)>;

struct ControllerCallbacks {
    std::function<void(std::string_view key, const JsonValue& value)> onSettingChanged;
    std::function<void(std::string_view command)> onActionCommand;
    std::function<void(std::string_view command, const JsonValue& payload)> onWidgetCommand;
    std::function<void(std::string_view command, const JsonValue& payload)> onExtensionCommand;
    std::function<void(std::string_view command, const JsonValue& payload)> onSystemCommand;
};

class Controller {
public:
    explicit Controller(ControlCenterState& state, ControllerCallbacks callbacks = {});

    [[nodiscard]] LayoutTree layout() const;
    [[nodiscard]] const LayoutTree& cachedLayout() const;
    [[nodiscard]] const ThemeTokens& cachedTheme() const;
    void markLayoutDirty() noexcept { layoutDirty_ = true; }
    [[nodiscard]] std::uint64_t layoutBuildCount() const noexcept { return layoutBuildCount_; }

    // Configures the minimum interval (ms) between setting emissions while dragging a slider.
    // Final slider values are always flushed immediately on pointer release.
    void setSliderDragThrottleMs(int ms) noexcept { sliderDragThrottle_ = std::chrono::milliseconds(ms < 0 ? 0 : ms); }
    void setTextCaretHitTest(TextCaretHitTestFn fn) { textCaretHitTest_ = std::move(fn); }

    bool onPointerMove(float x, float y);
    bool onPointerDown(float x, float y);
    bool onPointerUp(float x, float y);
    bool onPointerLeave();
    bool onWheel(float deltaY);
    bool onKeyDown(KeyCode key, bool reverse = false);
    bool onTextInput(std::string_view utf8);
    [[nodiscard]] bool isTextInputFocused() const noexcept;
    [[nodiscard]] std::string copyFocusedTextInput() const;
    [[nodiscard]] std::string cutFocusedTextInput();
    [[nodiscard]] CursorKind cursorKindAt(float x, float y) const;
    bool focusSearch();
    bool onHotkeyCaptured(std::string_view rawCombo);

    void setViewport(float width, float height);
    bool setHighContrast(bool enabled);
    bool setTextScaleFactor(float scale);

    // ColorOS 17 (COUI) physical motion engine lifecycle
    bool tickAnimations(float dt);
    [[nodiscard]] bool hasActiveAnimations() const noexcept;
    [[nodiscard]] const CouiMotionEngine& motionEngine() const noexcept { return motion_; }

private:
    using Clock = std::chrono::steady_clock;

    struct LayoutSignature {
        std::int32_t viewportWidthQ = 0;
        std::int32_t viewportHeightQ = 0;
        std::int32_t textScaleFactorQ = 100;
        PageId activePage = PageId::Island;
        ThemeMode themeMode = ThemeMode::Light;
        bool highContrast = false;
        int islandSubTab = 0;
        int focusPresetMinutes = 25;
        bool reconnecting = false;
        bool focusRunning = false;
        int focusElapsedSec = 0;
        std::string focusPhase{};
        int hydrationDrankMl = 0;
        WidgetCategory widgetCategory = WidgetCategory::All;
        InboxFilter inboxFilter = InboxFilter::All;
        bool filterAppsEditingBlacklist = false;
        bool confirmFactoryResetPending = false;
        bool liveConnected = false;
        bool renderHealthTripped = false;
        std::string systemStatusBanner{};
        StatusBannerSeverity systemStatusBannerSeverity = StatusBannerSeverity::Info;
        std::string selectedWidgetId{};
        std::string recordingHotkeyKey{};
        std::string focusedId{};
        std::string multiMonitorMode{};
        std::size_t displayCount = 0;
        std::size_t pluginManifestCount = 0;
        std::size_t activePluginCardCount = 0;
        bool clipboardEnabled = true;
        bool clipboardIgnoreSensitive = true;
        int clipboardHistoryLimit = 30;
        std::string clipboardHotkey{};
        int clipboardTotalCount = 0;
        int clipboardPinnedCount = 0;
        bool shelfEnabled = true;
        bool shelfAutoExpandOnDrag = true;
        bool shelfClearOnExit = true;
        int shelfCount = 0;
        std::uint64_t shelfTotalSizeBytes = 0;
        bool unreadInboxEnabled = true;
        bool unreadInboxIncludeIm = true;
        bool unreadInboxIncludeSystem = true;
        bool unreadInboxIncludeMail = true;
        bool unreadInboxIncludePlugin = true;
        int unreadInboxTotalUnread = 0;
        int unreadInboxImUnread = 0;
        int unreadInboxSystemUnread = 0;
        int unreadInboxMailUnread = 0;
        int unreadInboxPluginUnread = 0;
        std::string language{};
        std::string resolvedLocale{};
        std::string searchValue{};
        std::size_t searchCursor = 0;
        bool searchSelected = false;
        std::string customNotifValue{};
        std::size_t customNotifCursor = 0;
        std::string quotaNameValue{};
        std::string quotaEndpointValue{};
        std::string quotaKeyValue{};
        std::string imapServerValue{};
        std::string imapAddressValue{};
        std::string imapPasswordValue{};
        std::size_t activeInputCursor = 0;
        bool activeInputSelected = false;
        std::size_t notifAllowedCount = 0;
        std::size_t notifBlockedCount = 0;
        std::size_t aiQuotaSourceCount = 0;
        std::string imapSavedServer{};
        std::string imapSavedAddress{};
        bool imapHasPassword = false;
        bool calendarEnabled = true;
        bool calendarShowTodos = true;
        bool calendarOneClickJoin = true;
        int calendarReminderLeadMinutes = 10;
        int calendarSyncIntervalMinutes = 30;
        std::size_t calendarSourceCount = 0;
        int calendarEnabledSourceCount = 0;
        int calendarUpcomingCount = 0;
        int calendarPendingTodoCount = 0;
        bool calendarSyncing = false;
        bool calendarHasActiveReminder = false;
        std::string calendarActiveReminderCountdown{};
        std::string calendarSourcesDigest{};
        std::string calendarSourceTypeInput{};
        std::string calendarSourceNameValue{};
        std::string calendarSourceUrlValue{};
        std::string calendarSourceUsernameValue{};
        std::string calendarSourceCredentialValue{};
        bool gestureTutorialSeen = false;
        bool gesturePracticeSeen = false;
        bool gesturePracticeActive = false;
        int gesturePracticeIndex = 0;
        int gesturePracticeTotal = 0;
        std::string gesturePracticeStep{};
        std::string notificationAccess{};
        bool autoStart = false;
        std::string softwareUpdatePhase{};
        std::string softwareUpdateReleaseNotes{};
        bool releaseNotesExpanded = false;

        bool operator==(const LayoutSignature&) const = default;
    };

    ControlCenterState& state_;
    ControllerCallbacks callbacks_;

    mutable ThemeTokens cachedTheme_{};
    mutable LayoutTree cachedLayout_{};
    mutable std::vector<float> cachedItemBaseY_{};
    mutable float appliedScrollOffsetY_ = 0.0f;
    mutable LayoutSignature cachedSignature_{};
    mutable bool layoutDirty_ = true;
    mutable std::uint64_t layoutBuildCount_ = 0;
    mutable CouiMotionEngine motion_{};

    bool deferringSliderDrag_ = false;
    float scrollbarDragGrabOffset_ = 0.0f;
    TextCaretHitTestFn textCaretHitTest_{};
    std::chrono::milliseconds sliderDragThrottle_{50};
    Clock::time_point lastDragFlushAt_{};
    std::vector<std::pair<std::string, JsonValue>> pendingDragSettings_{};
    std::optional<std::pair<std::string, JsonValue>> pendingDragWidgetCmd_{};
    std::optional<std::pair<std::string, JsonValue>> pendingDragExtensionCmd_{};

    [[nodiscard]] LayoutSignature currentLayoutSignature() const;
    void applyScrollTranslation() const noexcept;
    void ensureLayout() const;
    void flushPendingDragEmissions(bool force);
    [[nodiscard]] const LayoutItem* hitTest(const LayoutTree& tree, float x, float y) const;
    [[nodiscard]] std::size_t hitTestTextInputCaret(const LayoutItem& item, float clickX) const;
    void placeTextInputCaretAtX(const LayoutItem& item, float clickX);
    bool updateSliderFromX(const LayoutItem& slider, float x);
    bool activateItem(const LayoutItem& item, float clickX);
    [[nodiscard]] TextInputState* resolveTextInput(std::string_view id) noexcept;
    bool submitCustomNotifApp();
    bool submitCustomQuotaSource();
    bool submitImapAccount();
    bool submitCalendarSource();
    bool submitSearchJump();
    void emitSetting(std::string_view key, const JsonValue& value);
    void emitAction(std::string_view command);
    void emitWidgetCommand(std::string_view command, const JsonValue& payload);
    void emitExtensionCommand(std::string_view command, const JsonValue& payload);
    void emitSystemCommand(std::string_view command, const JsonValue& payload);
    void clampScroll(const LayoutTree& tree);
};

} // namespace dotisle::cc
