#include "cc/controller.h"
#include "cc/appearance_model.h"
#include "cc/i18n.h"
#include "cc/m3e_primitives.h"
#include "cc/string_util.h"
#include "cc/system_model.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace dotisle::cc {

Controller::Controller(ControlCenterState& state, ControllerCallbacks callbacks)
    : state_(state), callbacks_(std::move(callbacks)) {}

Controller::LayoutSignature Controller::currentLayoutSignature() const {
    const auto& s = state_.store.settings();
    const float clampedTextScale = std::clamp(state_.textScaleFactor, 1.0f, 2.0f);
    int calEnabledSources = 0;
    std::string calSourcesDigest;
    for (const auto& src : s.calendarSync.sources) {
        if (src.enabled) ++calEnabledSources;
        calSourcesDigest += src.id;
        calSourcesDigest.push_back(src.enabled ? '1' : '0');
        calSourcesDigest += src.type;
        calSourcesDigest.push_back(';');
    }
    return LayoutSignature{
        .viewportWidthQ = static_cast<std::int32_t>(std::lround(state_.viewportWidth * 100.0f)),
        .viewportHeightQ = static_cast<std::int32_t>(std::lround(state_.viewportHeight * 100.0f)),
        .textScaleFactorQ = static_cast<std::int32_t>(std::lround(clampedTextScale * 100.0f)),
        .activePage = state_.activePage,
        .themeMode = state_.themeMode,
        .highContrast = state_.highContrast,
        .islandSubTab = state_.islandSubTab,
        .focusPresetMinutes = state_.focusPresetMinutes,
        .reconnecting = state_.reconnecting,
        .focusRunning = state_.live.focusTimer.running,
        .focusElapsedSec = static_cast<int>(state_.live.focusTimer.elapsedMs / 1000.0),
        .focusPhase = state_.live.focusTimer.phase,
        .hydrationDrankMl = state_.live.hydrationDrankMl,
        .widgetCategory = state_.widgetCategory,
        .inboxFilter = state_.inboxFilter,
        .filterAppsEditingBlacklist = state_.filterAppsEditingBlacklist,
        .confirmFactoryResetPending = state_.confirmFactoryResetPending,
        .liveConnected = state_.live.connected,
        .renderHealthTripped = state_.live.renderHealth.tripped,
        .systemStatusBanner = state_.systemStatusBanner,
        .systemStatusBannerSeverity = state_.systemStatusBannerSeverity,
        .selectedWidgetId = state_.selectedWidgetId,
        .recordingHotkeyKey = state_.recordingHotkeyKey,
        .focusedId = state_.focusedId,
        .multiMonitorMode = s.multiMonitor.mode,
        .displayCount = state_.live.displays.size(),
        .pluginManifestCount = state_.live.pluginManifests.size(),
        .activePluginCardCount = state_.live.activePluginCards.size(),
        .clipboardEnabled = s.clipboard.enabled,
        .clipboardIgnoreSensitive = s.clipboard.ignoreSensitive,
        .clipboardHistoryLimit = s.clipboard.historyLimit,
        .clipboardHotkey = s.hotkeys.clipboard,
        .clipboardTotalCount = state_.live.clipboard.totalCount,
        .clipboardPinnedCount = state_.live.clipboard.pinnedCount,
        .shelfEnabled = s.fileShelf.enabled,
        .shelfAutoExpandOnDrag = s.fileShelf.autoExpandOnDrag,
        .shelfClearOnExit = s.fileShelf.clearOnExit,
        .shelfCount = state_.live.fileShelf.count,
        .shelfTotalSizeBytes = state_.live.fileShelf.totalSizeBytes,
        .unreadInboxEnabled = s.unreadInbox.enabled,
        .unreadInboxIncludeIm = s.unreadInbox.includeIm,
        .unreadInboxIncludeSystem = s.unreadInbox.includeSystem,
        .unreadInboxIncludeMail = s.unreadInbox.includeMail,
        .unreadInboxIncludePlugin = s.unreadInbox.includePlugin,
        .unreadInboxTotalUnread = state_.live.unreadInbox.totalUnread,
        .unreadInboxImUnread = state_.live.unreadInbox.imUnread,
        .unreadInboxSystemUnread = state_.live.unreadInbox.systemUnread,
        .unreadInboxMailUnread = state_.live.unreadInbox.mailUnread,
        .unreadInboxPluginUnread = state_.live.unreadInbox.pluginUnread,
        .language = s.language,
        .resolvedLocale = i18n::resolveLocale(s.language),
        .searchValue = state_.searchInput.value,
        .searchCursor = state_.searchInput.cursorByte,
        .searchSelected = state_.searchInput.selectAll,
        .customNotifValue = state_.customNotifAppInput.value,
        .customNotifCursor = state_.customNotifAppInput.cursorByte,
        .quotaNameValue = state_.customQuotaNameInput.value,
        .quotaEndpointValue = state_.customQuotaEndpointInput.value,
        .quotaKeyValue = state_.customQuotaKeyInput.value,
        .imapServerValue = state_.imapServerInput.value,
        .imapAddressValue = state_.imapAddressInput.value,
        .imapPasswordValue = state_.imapPasswordInput.value,
        .activeInputCursor = [this]() -> std::size_t {
            if (const auto* inp = const_cast<Controller*>(this)->resolveTextInput(state_.focusedId)) {
                return inp->cursorByte;
            }
            return 0;
        }(),
        .activeInputSelected = [this]() -> bool {
            if (const auto* inp = const_cast<Controller*>(this)->resolveTextInput(state_.focusedId)) {
                return inp->selectAll;
            }
            return false;
        }(),
        .notifAllowedCount = s.notificationAllowedApps.size(),
        .notifBlockedCount = s.notificationBlockedApps.size(),
        .aiQuotaSourceCount = s.aiQuotaSources.size(),
        .imapSavedServer = s.imapAccount.server,
        .imapSavedAddress = s.imapAccount.address,
        .imapHasPassword = s.imapAccount.hasPassword,
        .calendarEnabled = s.calendarSync.enabled,
        .calendarShowTodos = s.calendarSync.showTodos,
        .calendarOneClickJoin = s.calendarSync.oneClickJoinEnabled,
        .calendarReminderLeadMinutes = s.calendarSync.reminderLeadMinutes,
        .calendarSyncIntervalMinutes = s.calendarSync.syncIntervalMinutes,
        .calendarSourceCount = s.calendarSync.sources.size(),
        .calendarEnabledSourceCount = calEnabledSources,
        .calendarUpcomingCount = state_.live.calendarSync.totalEventCount,
        .calendarPendingTodoCount = state_.live.calendarSync.pendingTodoCount,
        .calendarSyncing = state_.live.calendarSync.syncing,
        .calendarHasActiveReminder = state_.live.calendarSync.activeReminder.has_value(),
        .calendarActiveReminderCountdown = state_.live.calendarSync.activeReminder
                                               ? state_.live.calendarSync.activeReminder->countdownText
                                               : std::string{},
        .calendarSourcesDigest = std::move(calSourcesDigest),
        .calendarSourceTypeInput = state_.calendarSourceTypeInput,
        .calendarSourceNameValue = state_.calendarSourceNameInput.value,
        .calendarSourceUrlValue = state_.calendarSourceUrlInput.value,
        .calendarSourceUsernameValue = state_.calendarSourceUsernameInput.value,
        .calendarSourceCredentialValue = state_.calendarSourceCredentialInput.value,
        .gestureTutorialSeen = s.gestureTutorialSeen,
        .gesturePracticeSeen = s.gesturePracticeSeen,
        .gesturePracticeActive = state_.live.gesturePractice.active,
        .gesturePracticeIndex = state_.live.gesturePractice.index,
        .gesturePracticeTotal = state_.live.gesturePractice.total,
        .gesturePracticeStep = state_.live.gesturePractice.step,
        .notificationAccess = state_.live.notificationAccess,
        .autoStart = s.autoStart,
        .softwareUpdatePhase = state_.live.softwareUpdate.phase,
        .softwareUpdateReleaseNotes = state_.live.softwareUpdate.releaseNotes,
        .releaseNotesExpanded = state_.releaseNotesExpanded,
    };
}

void Controller::applyScrollTranslation() const noexcept {
    if (cachedLayout_.items.empty() || cachedItemBaseY_.size() != cachedLayout_.items.size()) {
        return;
    }
    const float visibleH = (cachedLayout_.contentViewportRect.h > 1.0f) ? cachedLayout_.contentViewportRect.h
                                                                        : cachedLayout_.viewportHeight;
    const float maxScroll = std::max(0.0f, cachedLayout_.contentTotalHeight - visibleH);
    const float clampedScroll = std::clamp(state_.scrollOffsetY, 0.0f, maxScroll);
    if (std::abs(clampedScroll - appliedScrollOffsetY_) <= 0.0001f) {
        return;
    }
    for (std::size_t i = 0; i < cachedLayout_.items.size(); ++i) {
        if (cachedLayout_.items[i].scrollable) {
            cachedLayout_.items[i].rect.y = cachedItemBaseY_[i] - clampedScroll;
        }
    }
    appliedScrollOffsetY_ = clampedScroll;
}

void Controller::ensureLayout() const {
    const LayoutSignature sig = currentLayoutSignature();
    if (!layoutDirty_ && !cachedLayout_.items.empty() && sig == cachedSignature_) {
        applyScrollTranslation();
        return;
    }
    const auto& s = state_.store.settings();
    if (state_.highContrast) {
        cachedTheme_ = makeTheme(state_.themeMode, true);
    } else if (s.controlCenterMonetEnabled && s.islandColorSource == "Custom") {
        cachedTheme_ = makeThemeWithAccent(state_.themeMode, parseHexColor(s.islandDynamicSeedColor, 0x1668E8u),
                                           s.dynamicColorHighContrast);
    } else {
        cachedTheme_ = makeTheme(state_.themeMode, false);
    }
    cachedLayout_ = computeLayout(state_, cachedTheme_);
    const float visibleH = (cachedLayout_.contentViewportRect.h > 1.0f) ? cachedLayout_.contentViewportRect.h
                                                                        : cachedLayout_.viewportHeight;
    const float maxScroll = std::max(0.0f, cachedLayout_.contentTotalHeight - visibleH);
    const float clampedScroll = std::clamp(state_.scrollOffsetY, 0.0f, maxScroll);
    cachedItemBaseY_.resize(cachedLayout_.items.size());
    for (std::size_t i = 0; i < cachedLayout_.items.size(); ++i) {
        cachedItemBaseY_[i] = cachedLayout_.items[i].scrollable ? (cachedLayout_.items[i].rect.y + clampedScroll)
                                                                : cachedLayout_.items[i].rect.y;
    }
    appliedScrollOffsetY_ = clampedScroll;
    cachedSignature_ = sig;
    layoutDirty_ = false;
    ++layoutBuildCount_;
    motion_.syncFromLayout(cachedLayout_, state_);
}

bool Controller::tickAnimations(float dt) {
    ensureLayout();
    return motion_.tick(dt);
}

bool Controller::hasActiveAnimations() const noexcept {
    return motion_.hasActiveAnimations();
}

LayoutTree Controller::layout() const {
    layoutDirty_ = true;
    ensureLayout();
    return cachedLayout_;
}

const LayoutTree& Controller::cachedLayout() const {
    ensureLayout();
    return cachedLayout_;
}

const ThemeTokens& Controller::cachedTheme() const {
    ensureLayout();
    return cachedTheme_;
}

void Controller::setViewport(float width, float height) {
    const float nextW = std::max(320.0f, width);
    const float nextH = std::max(320.0f, height);
    if (std::abs(state_.viewportWidth - nextW) > 0.01f || std::abs(state_.viewportHeight - nextH) > 0.01f) {
        state_.viewportWidth = nextW;
        state_.viewportHeight = nextH;
        layoutDirty_ = true;
    }
    const float prevScroll = state_.scrollOffsetY;
    clampScroll(cachedLayout());
    if (std::abs(state_.scrollOffsetY - prevScroll) > 0.01f) {
        applyScrollTranslation();
    }
}

bool Controller::setHighContrast(bool enabled) {
    if (state_.highContrast == enabled) return false;
    state_.highContrast = enabled;
    layoutDirty_ = true;
    return true;
}

bool Controller::setTextScaleFactor(float scale) {
    const float clamped = std::clamp(scale, 1.0f, 2.0f);
    if (std::abs(state_.textScaleFactor - clamped) <= 0.005f) return false;
    state_.textScaleFactor = clamped;
    layoutDirty_ = true;
    clampScroll(cachedLayout());
    applyScrollTranslation();
    return true;
}

void Controller::clampScroll(const LayoutTree& tree) {
    const float visibleH = (tree.contentViewportRect.h > 1.0f) ? tree.contentViewportRect.h : tree.viewportHeight;
    state_.maxScrollY = std::max(0.0f, tree.contentTotalHeight - visibleH);
    state_.scrollOffsetY = std::clamp(state_.scrollOffsetY, 0.0f, state_.maxScrollY);
}

const LayoutItem* Controller::hitTest(const LayoutTree& tree, float x, float y) const {
    // Reverse order so top-most children (e.g. buttons inside cards) win over container cards
    for (auto it = tree.items.rbegin(); it != tree.items.rend(); ++it) {
        if (!it->interactive) continue;
        if (it->scrollable && !tree.contentViewportRect.contains(x, y)) continue;
        if (it->rect.contains(x, y)) return &(*it);
    }
    return nullptr;
}

CursorKind Controller::cursorKindAt(float x, float y) const {
    const auto& tree = cachedLayout();
    if (state_.draggingScrollbar) {
        return CursorKind::Hand;
    }
    if (state_.maxScrollY > 0.5f) {
        const auto sb = computeScrollbarGeometry(tree, state_, motion_.overscrollOffset(), motion_.scrollbarWidth());
        if (sb.visible && sb.hitTrackRect.contains(x, y)) {
            return CursorKind::Hand;
        }
    }
    if (const auto* hit = hitTest(tree, x, y)) {
        if (hit->kind == LayoutItemKind::TextInput) {
            return CursorKind::IBeam;
        }
        return CursorKind::Hand;
    }
    return CursorKind::Arrow;
}

std::size_t Controller::hitTestTextInputCaret(const LayoutItem& item, float clickX) const {
    if (item.title.empty()) return 0;
    const float textScale = std::clamp(state_.textScaleFactor, 1.0f, 2.0f);
    if (textCaretHitTest_) {
        std::size_t pos = std::min(textCaretHitTest_(item, clickX, textScale), item.title.size());
        while (pos > 0 && pos < item.title.size() && (static_cast<unsigned char>(item.title[pos]) & 0xC0u) == 0x80u) {
            --pos;
        }
        return pos;
    }
    // Deterministic headless fallback: walk UTF-8 codepoints using approximate glyph advances.
    const float textX = item.rect.x + 32.0f;
    const float relX = clickX - textX;
    if (relX <= 0.0f) return 0;

    float accumX = 0.0f;
    std::size_t pos = 0;
    while (pos < item.title.size()) {
        const std::size_t next = utf8NextCharEnd(item.title, pos);
        const std::size_t byteLen = next - pos;
        float charW = 7.2f * textScale;
        if (item.password) {
            charW = 7.5f * textScale;
        } else if (byteLen >= 3) {
            charW = 12.5f * textScale;
        } else if (byteLen == 1) {
            const char ch = item.title[pos];
            if (ch == 'i' || ch == 'l' || ch == 'I' || ch == '.' || ch == ':' || ch == ' ') {
                charW = 4.2f * textScale;
            } else if (ch == 'm' || ch == 'w' || ch == 'M' || ch == 'W') {
                charW = 10.2f * textScale;
            }
        }
        if (relX < accumX + charW * 0.5f) {
            return pos;
        }
        accumX += charW;
        pos = next;
    }
    return item.title.size();
}

void Controller::placeTextInputCaretAtX(const LayoutItem& item, float clickX) {
    if (auto* inp = resolveTextInput(item.id)) {
        inp->selectAll = false;
        inp->cursorByte = hitTestTextInputCaret(item, clickX);
        inp->clampCursor();
    }
}

void Controller::flushPendingDragEmissions(bool force) {
    if (pendingDragSettings_.empty() && !pendingDragWidgetCmd_ && !pendingDragExtensionCmd_) {
        return;
    }
    const auto now = Clock::now();
    if (!force && sliderDragThrottle_.count() > 0 && lastDragFlushAt_ != Clock::time_point{} &&
        (now - lastDragFlushAt_) < sliderDragThrottle_) {
        return;
    }
    lastDragFlushAt_ = now;
    state_.store.syncToRaw();

    auto settingsBatch = std::move(pendingDragSettings_);
    pendingDragSettings_.clear();
    for (const auto& [key, val] : settingsBatch) {
        if (callbacks_.onSettingChanged) {
            callbacks_.onSettingChanged(key, val);
        }
    }

    if (pendingDragWidgetCmd_) {
        auto cmd = std::move(*pendingDragWidgetCmd_);
        pendingDragWidgetCmd_.reset();
        if (callbacks_.onWidgetCommand) {
            callbacks_.onWidgetCommand(cmd.first, cmd.second);
        }
    }

    if (pendingDragExtensionCmd_) {
        auto cmd = std::move(*pendingDragExtensionCmd_);
        pendingDragExtensionCmd_.reset();
        if (callbacks_.onExtensionCommand) {
            callbacks_.onExtensionCommand(cmd.first, cmd.second);
        }
    }
}

void Controller::emitSetting(std::string_view key, const JsonValue& value) {
    if (deferringSliderDrag_) {
        for (auto& [k, v] : pendingDragSettings_) {
            if (k == key) {
                v = value;
                return;
            }
        }
        pendingDragSettings_.emplace_back(std::string(key), value);
        return;
    }
    state_.store.syncToRaw();
    if (callbacks_.onSettingChanged) {
        callbacks_.onSettingChanged(key, value);
    }
}

void Controller::emitAction(std::string_view command) {
    if (callbacks_.onActionCommand) {
        callbacks_.onActionCommand(command);
    }
}

void Controller::emitWidgetCommand(std::string_view command, const JsonValue& payload) {
    if (deferringSliderDrag_) {
        pendingDragWidgetCmd_ = std::make_pair(std::string(command), payload);
        return;
    }
    state_.store.syncToRaw();
    if (callbacks_.onWidgetCommand) {
        callbacks_.onWidgetCommand(command, payload);
    }
}

void Controller::emitExtensionCommand(std::string_view command, const JsonValue& payload) {
    if (deferringSliderDrag_) {
        pendingDragExtensionCmd_ = std::make_pair(std::string(command), payload);
        return;
    }
    state_.store.syncToRaw();
    if (callbacks_.onExtensionCommand) {
        callbacks_.onExtensionCommand(command, payload);
    }
}

void Controller::emitSystemCommand(std::string_view command, const JsonValue& payload) {
    state_.store.syncToRaw();
    if (callbacks_.onSystemCommand) {
        callbacks_.onSystemCommand(command, payload);
    } else if (callbacks_.onActionCommand) {
        callbacks_.onActionCommand(command);
    }
}

namespace {

DesktopWidgetItem* findWidgetById(ControlCenterState& state, std::string_view id) {
    auto& list = state.store.settings().desktopWidgets;
    for (auto& w : list) {
        if (w.id == id) return &w;
    }
    return nullptr;
}

DesktopWidgetItem* resolveSelectedWidget(ControlCenterState& state, std::string_view hintId) {
    if (!hintId.empty()) {
        if (auto* w = findWidgetById(state, hintId)) return w;
    }
    if (!state.selectedWidgetId.empty()) {
        if (auto* w = findWidgetById(state, state.selectedWidgetId)) return w;
    }
    auto& list = state.store.settings().desktopWidgets;
    return list.empty() ? nullptr : &list.front();
}

} // namespace

bool Controller::updateSliderFromX(const LayoutItem& slider, float x) {
    if (slider.rect.w <= 1.0f) return false;
    const float t = std::clamp((x - slider.rect.x) / slider.rect.w, 0.0f, 1.0f);
    const int nextVal = static_cast<int>(std::lround(slider.minValue + t * (slider.maxValue - slider.minValue)));
    auto& s = state_.store.settings();

    if ((slider.id == "slider_opacity" || slider.id == "slider_app_opacity") && s.islandOpacity != nextVal) {
        s.islandOpacity = nextVal;
        emitSetting("IslandOpacity", nextVal);
        return true;
    }
    if (slider.id == "slider_width" && s.compactWidth != nextVal) {
        s.compactWidth = nextVal;
        emitSetting("CompactWidth", nextVal);
        return true;
    }
    if ((slider.id == "slider_radius" || slider.id == "slider_capsule_radius") && s.capsuleCornerRadius != nextVal) {
        s.capsuleCornerRadius = nextVal;
        emitSetting("CapsuleCornerRadius", nextVal);
        return true;
    }
    if ((slider.id == "slider_fontsize" || slider.id == "slider_app_fontsize") && s.fontSize != nextVal) {
        s.fontSize = nextVal;
        emitSetting("FontSize", nextVal);
        return true;
    }

    // Phase 3: Appearance frost, expanded radius, and custom accent HSL sliders
    if (slider.id == "slider_card_frost" && s.acrylicCardFrost != nextVal) {
        s.acrylicCardFrost = nextVal;
        emitSetting("AcrylicCardFrost", nextVal);
        return true;
    }
    if (slider.id == "slider_card_acrylic" && s.acrylicCardOpacity != nextVal) {
        s.acrylicCardOpacity = nextVal;
        emitSetting("AcrylicCardOpacity", nextVal);
        return true;
    }
    if (slider.id == "slider_expanded_radius" && s.expandedCornerRadius != nextVal) {
        s.expandedCornerRadius = nextVal;
        emitSetting("MotionRadius", nextVal);
        return true;
    }
    if (slider.id == "slider_accent_hue" || slider.id == "slider_accent_sat") {
        HslColor hsl = rgbToHsl(parseHexColor(s.islandDynamicSeedColor, 0xA9E6CDu));
        if (slider.id == "slider_accent_hue") {
            hsl.h = static_cast<float>(std::clamp(nextVal, 0, 360));
            if (hsl.s < 20.0f) hsl.s = 68.0f;
        } else {
            hsl.s = static_cast<float>(std::clamp(nextVal, 15, 100));
        }
        const float l = std::clamp(hsl.l, 38.0f, 64.0f);
        const std::string nextHex = formatHexColor(hslToRgb(hsl.h, hsl.s, l));
        if (s.islandDynamicSeedColor != nextHex || s.islandColorSource != "Custom") {
            s.islandDynamicSeedColor = nextHex;
            s.controlCenterCustomColor = nextHex;
            s.islandColorSource = "Custom";
            emitSetting("IslandColorSource", s.islandColorSource);
            emitSetting("IslandDynamicSeedColor", s.islandDynamicSeedColor);
            emitSetting("ControlCenterCustomColor", s.controlCenterCustomColor);
            return true;
        }
        return false;
    }

    // Phase 4: Integrations, Notifications & AI Quota sliders
    if (slider.id == "slider_notif_days" && s.notificationHistoryDays != nextVal) {
        s.notificationHistoryDays = std::clamp(nextVal, 1, 30);
        emitSetting("NotificationHistoryDays", s.notificationHistoryDays);
        return true;
    }
    if (slider.id == "slider_quota_5h" && s.aiQuotaMonitor.fiveHourThreshold != nextVal) {
        s.aiQuotaMonitor.fiveHourThreshold = std::clamp(nextVal, 5, 95);
        emitExtensionCommand("aiQuotaConfigure", s.aiQuotaMonitor.toJson());
        return true;
    }
    if (slider.id == "slider_quota_weekly" && s.aiQuotaMonitor.weeklyThreshold != nextVal) {
        s.aiQuotaMonitor.weeklyThreshold = std::clamp(nextVal, 5, 95);
        emitExtensionCommand("aiQuotaConfigure", s.aiQuotaMonitor.toJson());
        return true;
    }
    if (slider.id == "slider_ai_session_autohide" && s.aiSessionMonitor.autoHideCompletedSeconds != nextVal) {
        s.aiSessionMonitor.autoHideCompletedSeconds = std::clamp(nextVal, 0, 3600);
        emitExtensionCommand("aiSessionConfigure", s.aiSessionMonitor.toJson());
        return true;
    }
    if (slider.id == "slider_im_agg_merge_window" && s.imAggregator.mergeWindowSeconds != nextVal) {
        s.imAggregator.mergeWindowSeconds = std::clamp(nextVal, 0, 300);
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (slider.id == "slider_clipboard_limit" && s.clipboard.historyLimit != nextVal) {
        s.clipboard.historyLimit = std::clamp(nextVal, 10, 200);
        emitExtensionCommand("setClipboardConfig", s.clipboard.toConfigPayload());
        return true;
    }
    if (slider.id == "slider_hydration_goal" && s.reminderPlugins.hydrationGoalMl != nextVal) {
        s.reminderPlugins.hydrationGoalMl = std::clamp(nextVal, 500, 5000);
        JsonValue fields = JsonValue::object();
        fields.set("hydrationGoalMl", s.reminderPlugins.hydrationGoalMl);
        JsonValue payload = JsonValue::object();
        payload.set("id", "hydration");
        payload.set("fields", std::move(fields));
        emitExtensionCommand("reminderPluginConfigure", payload);
        return true;
    }
    if (slider.id == "slider_hydration_serving" && s.reminderPlugins.hydrationServingMl != nextVal) {
        s.reminderPlugins.hydrationServingMl = std::clamp(nextVal, 100, 1000);
        JsonValue fields = JsonValue::object();
        fields.set("hydrationServingMl", s.reminderPlugins.hydrationServingMl);
        JsonValue payload = JsonValue::object();
        payload.set("id", "hydration");
        payload.set("fields", std::move(fields));
        emitExtensionCommand("reminderPluginConfigure", payload);
        return true;
    }

    // Desktop widget parameter sliders
    if (auto* w = resolveSelectedWidget(state_, slider.widgetId)) {
        if (slider.id == "slider_widget_opacity") {
            const double nextOp = std::clamp(static_cast<double>(nextVal) / 100.0, 0.05, 1.0);
            if (std::abs(w->opacity - nextOp) > 0.004) {
                w->opacity = nextOp;
                emitWidgetCommand("widgetUpdate", w->toJson());
                return true;
            }
        } else if (slider.id == "slider_widget_scale") {
            const double nextScale = std::clamp(static_cast<double>(nextVal) / 100.0, 0.75, 2.0);
            if (std::abs(w->scale - nextScale) > 0.004) {
                w->scale = nextScale;
                emitWidgetCommand("widgetUpdate", w->toJson());
                return true;
            }
        } else if (slider.id == "slider_widget_x" && w->x != nextVal) {
            w->x = nextVal;
            emitWidgetCommand("widgetUpdate", w->toJson());
            return true;
        } else if (slider.id == "slider_widget_y" && w->y != nextVal) {
            w->y = nextVal;
            emitWidgetCommand("widgetUpdate", w->toJson());
            return true;
        }
    }
    return false;
}

bool Controller::activateItem(const LayoutItem& item, float clickX) {
    auto& s = state_.store.settings();

    if (item.kind == LayoutItemKind::SplitButton && !item.splitSecondaryId.empty()) {
        const float midY = item.rect.y + item.rect.h * 0.5f;
        if (hitTestSplitButton(item.rect, clickX, midY) == SplitButtonPart::Secondary) {
            LayoutItem secondaryCopy = item;
            secondaryCopy.id = item.splitSecondaryId;
            secondaryCopy.kind = LayoutItemKind::HeroActionButton;
            secondaryCopy.splitSecondaryId.clear();
            return activateItem(secondaryCopy, clickX);
        }
    }

    // Navigation items
    if (item.id == "btn_search_clear") {
        if (state_.searchInput.clear()) {
            return true;
        }
        return false;
    }
    if (item.id.starts_with("search_result_")) {
        const std::string targetId = item.id.substr(14);
        const std::string loc = i18n::resolveLocale(s.language);
        const auto results = searchSettingsCatalog(state_.searchInput.value, loc, 16);
        for (const auto& res : results) {
            if (res.id == targetId) {
                state_.activePage = res.page;
                state_.islandSubTab = 0;
                state_.highlightedCardId = res.targetCardId;
                state_.scrollOffsetY = 0.0f;
                state_.searchInput.clear();
                state_.focusedId.clear();
                layoutDirty_ = true;
                if (!res.targetCardId.empty()) {
                    const auto& tree = cachedLayout();
                    if (const auto* card = tree.findById(res.targetCardId)) {
                        if (card->scrollable && card->rect.y > tree.contentViewportRect.y + 24.0f) {
                            state_.scrollOffsetY = std::max(0.0f, card->rect.y - tree.contentViewportRect.y - 16.0f);
                            clampScroll(tree);
                            applyScrollTranslation();
                        }
                    }
                }
                return true;
            }
        }
        return false;
    }
    if (item.kind == LayoutItemKind::TextInput) {
        placeTextInputCaretAtX(item, clickX);
        state_.focusedId = item.id;
        return true;
    }
    auto switchPage = [&](PageId page) {
        state_.activePage = page;
        state_.confirmFactoryResetPending = false;
        state_.highlightedCardId.clear();
        state_.scrollOffsetY = 0.0f;
        return true;
    };
    if (item.id == "nav_island" || item.id == "nav_overview" || item.id == "nav_island_core" ||
        item.id == "nav_appearance" || item.id == "jump_island_core") {
        return switchPage(PageId::Island);
    }
    if (item.id == "nav_focus_clipboard") {
        return switchPage(PageId::FocusClipboard);
    }
    if (item.id == "nav_widgets") {
        return switchPage(PageId::Widgets);
    }
    if (item.id == "nav_music_lyrics") {
        return switchPage(PageId::MusicLyrics);
    }
    if (item.id == "nav_notifications_devices" || item.id == "nav_integrations") {
        return switchPage(PageId::NotificationsDevices);
    }
    if (item.id == "nav_ai_quota") {
        return switchPage(PageId::AiQuota);
    }
    if (item.id == "nav_mail_verify") {
        return switchPage(PageId::MailVerify);
    }
    if (item.id == "nav_health_reminders") {
        return switchPage(PageId::HealthReminders);
    }
    if (item.id == "nav_system") {
        return switchPage(PageId::System);
    }

    // Bottom connection status pill: click to reconnect / refresh live status
    if (item.id == "nav_footer") {
        state_.reconnecting = true;
        emitAction("reconnect");
        return true;
    }

    // Island page Connected Button Group sub-tab filter
    if (item.id == "seg_island_subtab" && !item.options.empty()) {
        const int nextTab = connectedSegmentIndexAtX(item.rect, item.options.size(), clickX);
        if (state_.islandSubTab != nextTab) {
            state_.islandSubTab = nextTab;
            state_.scrollOffsetY = 0.0f;
            return true;
        }
        return false;
    }

    // Focus / Pomodoro timer controls (wired to real island-core timerCreate / timerAction IPC)
    if (item.id == "seg_focus_preset" && !item.options.empty()) {
        static constexpr int kPresets[4] = {15, 25, 45, 60};
        const int idx = std::clamp(connectedSegmentIndexAtX(item.rect, item.options.size(), clickX), 0, 3);
        const int mins = kPresets[idx];
        if (state_.focusPresetMinutes != mins) {
            state_.focusPresetMinutes = mins;
            if (!state_.live.focusTimer.running) {
                state_.live.focusTimer.focusSeconds = mins * 60;
                state_.live.focusTimer.durationSeconds = mins * 60;
                state_.live.focusTimer.elapsedMs = 0.0;
                state_.live.focusTimer.finished = false;
            }
            return true;
        }
        return false;
    }
    if (item.id == "btn_focus_start_pause") {
        auto& ft = state_.live.focusTimer;
        if (ft.id.empty() || ft.finished) {
            ft.mode = "pomodoro";
            ft.phase = "focus";
            ft.focusSeconds = state_.focusPresetMinutes * 60;
            ft.durationSeconds = ft.focusSeconds;
            ft.restSeconds = 300;
            ft.round = 1;
            ft.rounds = 4;
            ft.elapsedMs = 0.0;
            ft.finished = false;
            ft.running = true;
            if (ft.id.empty()) ft.id = "local-pomodoro";
            JsonValue payload = JsonValue::object();
            payload.set("mode", "pomodoro");
            payload.set("name", trState(state_, "cc.focus.pomodoro_name", "番茄钟"));
            payload.set("focus", ft.focusSeconds);
            payload.set("duration", ft.focusSeconds);
            payload.set("rest", ft.restSeconds);
            payload.set("rounds", ft.rounds);
            emitExtensionCommand("timerCreate", payload);
        } else {
            ft.running = !ft.running;
            JsonValue payload = JsonValue::object();
            payload.set("id", ft.id);
            payload.set("action", ft.running ? "resume" : "pause");
            emitExtensionCommand("timerAction", payload);
        }
        return true;
    }
    if (item.id == "btn_focus_reset") {
        auto& ft = state_.live.focusTimer;
        ft.running = false;
        ft.finished = false;
        ft.elapsedMs = 0.0;
        ft.round = 1;
        ft.phase = "focus";
        ft.focusSeconds = state_.focusPresetMinutes * 60;
        ft.durationSeconds = ft.focusSeconds;
        if (!ft.id.empty()) {
            JsonValue payload = JsonValue::object();
            payload.set("id", ft.id);
            payload.set("action", "reset");
            emitExtensionCommand("timerAction", payload);
        }
        return true;
    }

    // Music & Lyrics media playback controls (wired to real island-core `media` IPC)
    if (item.id == "btn_music_prev" || item.id == "btn_music_play_pause" || item.id == "btn_music_next") {
        std::string action = "toggle";
        if (item.id == "btn_music_prev") {
            action = "previous";
        } else if (item.id == "btn_music_next") {
            action = "next";
        } else {
            state_.live.isPlaying = !state_.live.isPlaying;
        }
        JsonValue payload = JsonValue::object();
        payload.set("action", action);
        emitExtensionCommand("media", payload);
        return true;
    }
    if (item.id == "sw_music_lyric_glow") {
        s.musicLyricGlow = !s.musicLyricGlow;
        emitSetting("MusicLyricGlow", s.musicLyricGlow);
        return true;
    }
    if (item.id == "sw_ext_weather") {
        s.weatherAlertsEnabled = !s.weatherAlertsEnabled;
        emitSetting("WeatherAlertsEnabled", s.weatherAlertsEnabled);
        return true;
    }

    // Theme switcher
    if (item.id == "theme_switcher") {
        const bool rightHalf = (clickX >= item.rect.x + item.rect.w * 0.5f);
        const ThemeMode next = rightHalf ? ThemeMode::Dark : ThemeMode::Light;
        if (state_.themeMode != next) {
            state_.themeMode = next;
            s.settingsTheme = (next == ThemeMode::Dark) ? "Dark" : "Light";
            emitSetting("SettingsTheme", s.settingsTheme);
            return true;
        }
        return false;
    }

    // Global status banner & offline recovery actions
    if (item.id == "btn_global_launch_island" || item.id == "btn_hero_launch_island") {
        state_.setStatusBanner(trState(state_, "cc.banner.launching_island", "正在启动灵动岛主程序…"),
                               StatusBannerSeverity::Info);
        emitSystemCommand("launchIsland", JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_global_render_retry") {
        state_.setStatusBanner(trState(state_, "cc.banner.render_recovery_sent", "已向灵动岛发送渲染恢复请求…"),
                               StatusBannerSeverity::Info);
        emitSystemCommand("renderRetry", JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_global_dismiss_banner") {
        if (!state_.systemStatusBanner.empty()) {
            state_.clearStatusBanner();
            return true;
        }
        return false;
    }

    // Hero / preview actions
    if (item.id == "hero_toggle_expand" || item.id == "strip_toggle_expand" || item.id == "appearance_toggle_expand") {
        state_.live.expanded = !state_.live.expanded;
        emitAction(state_.live.expanded ? "expand" : "collapse");
        return true;
    }
    if (item.id == "appearance_reset_colors") {
        s.islandColorSource = "Content";
        s.islandDynamicSeedColor = "#A9E6CD";
        s.controlCenterCustomColor = "#9ABFE8";
        s.settingsLightAccentColor = "#2563EB";
        s.settingsDarkAccentColor = "#6EA8FF";
        s.dynamicColorHighContrast = false;
        emitSetting("IslandColorSource", s.islandColorSource);
        emitSetting("IslandDynamicSeedColor", s.islandDynamicSeedColor);
        emitSetting("DynamicColorHighContrast", s.dynamicColorHighContrast);
        emitAction("resetSettingsColors");
        return true;
    }
    if (item.id == "hero_toggle_visible" || item.id == "tile_island_visible") {
        state_.live.islandVisible = !state_.live.islandVisible;
        emitAction("toggleVisibility");
        return true;
    }

    // Quick toggle tiles & switches
    if (item.id == "tile_always_on_top") {
        s.alwaysOnTop = !s.alwaysOnTop;
        emitSetting("AlwaysOnTop", s.alwaysOnTop);
        return true;
    }
    if (item.id == "tile_hide_fullscreen" || item.id == "sw_hide_fullscreen") {
        s.hideWhenFullscreen = !s.hideWhenFullscreen;
        emitSetting("HideIslandWhenFullscreen", s.hideWhenFullscreen);
        return true;
    }
    if (item.id == "tile_animation") {
        s.animation = !s.animation;
        emitSetting("Animation", s.animation);
        return true;
    }
    if (item.id == "sw_hover_expand") {
        s.hoverExpand = !s.hoverExpand;
        emitSetting("HoverExpand", s.hoverExpand);
        return true;
    }
    if (item.id == "sw_click_expand") {
        s.clickAnywhereExpand = !s.clickAnywhereExpand;
        emitSetting("ClickAnywhereExpand", s.clickAnywhereExpand);
        return true;
    }
    if (item.id == "sw_hide_paused") {
        s.hideWhenPaused = !s.hideWhenPaused;
        emitSetting("HideWhenPaused", s.hideWhenPaused);
        return true;
    }

    // Stage 2: Persistent Mode Plan A (M3E Pill-Capsule Grouped Bar) controls
    auto commitPersistent = [&]() {
        s.persistent.clamp();
        state_.store.syncToRaw();
        emitExtensionCommand("updatePersistent", s.persistent.toJson());
        return true;
    };
    if (item.id == "sw_persistent_enabled") {
        s.persistent.enabled = !s.persistent.enabled;
        s.persistent.mode = s.persistent.enabled ? "strip" : "active_only";
        return commitPersistent();
    }
    if (item.id == "seg_persistent_style" && !item.options.empty()) {
        static constexpr std::string_view kStyles[3] = {"pill_grouped", "stacked", "compact_line"};
        const int idx = std::clamp(connectedSegmentIndexAtX(item.rect, item.options.size(), clickX), 0, 2);
        const std::string next(kStyles[idx]);
        if (s.persistent.stripStyle != next) {
            s.persistent.stripStyle = next;
            return commitPersistent();
        }
        return false;
    }
    if (item.id == "seg_persistent_theme" && !item.options.empty()) {
        static constexpr std::string_view kThemes[3] = {"auto", "dark", "light"};
        const int idx = std::clamp(connectedSegmentIndexAtX(item.rect, item.options.size(), clickX), 0, 2);
        const std::string next(kThemes[idx]);
        if (s.persistent.pillTheme != next) {
            s.persistent.pillTheme = next;
            return commitPersistent();
        }
        return false;
    }
    if (item.id == "seg_pill_order" && !item.options.empty()) {
        const int idx = std::clamp(connectedSegmentIndexAtX(item.rect, item.options.size(), clickX), 0, 2);
        std::vector<std::string> nextOrder;
        if (idx == 0)
            nextOrder = {"media", "telemetry", "env"};
        else if (idx == 1)
            nextOrder = {"telemetry", "media", "env"};
        else
            nextOrder = {"env", "telemetry", "media"};
        if (s.persistent.groupOrder != nextOrder) {
            s.persistent.groupOrder = std::move(nextOrder);
            return commitPersistent();
        }
        return false;
    }
    if (item.id == "sw_pill_media") {
        s.persistent.showMedia = !s.persistent.showMedia;
        return commitPersistent();
    }
    if (item.id == "sw_pill_monet") {
        s.persistent.monetTint = !s.persistent.monetTint;
        return commitPersistent();
    }
    if (item.id == "sw_pill_media_play_click") {
        s.persistent.mediaClickTogglePlay = !s.persistent.mediaClickTogglePlay;
        return commitPersistent();
    }
    if (item.id == "sw_pill_cpu") {
        s.persistent.showCpu = !s.persistent.showCpu;
        return commitPersistent();
    }
    if (item.id == "sw_pill_gpu") {
        s.persistent.showGpu = !s.persistent.showGpu;
        return commitPersistent();
    }
    if (item.id == "sw_pill_memory") {
        s.persistent.showMemory = !s.persistent.showMemory;
        return commitPersistent();
    }
    if (item.id == "sw_pill_network") {
        s.persistent.showNetwork = !s.persistent.showNetwork;
        return commitPersistent();
    }
    if (item.id == "sw_pill_clock") {
        s.persistent.showClock = !s.persistent.showClock;
        return commitPersistent();
    }
    if (item.id == "sw_pill_weather") {
        s.persistent.showWeather = !s.persistent.showWeather;
        return commitPersistent();
    }
    if (item.id == "sw_pill_mic") {
        s.persistent.showMic = !s.persistent.showMic;
        return commitPersistent();
    }
    if (item.id == "sw_pill_pin") {
        s.persistent.showPin = !s.persistent.showPin;
        return commitPersistent();
    }
    if (item.id == "sw_pill_avoid_max") {
        s.persistent.avoidMaximized = !s.persistent.avoidMaximized;
        return commitPersistent();
    }
    if (item.id == "sw_translation") {
        s.translation = !s.translation;
        emitSetting("Translation", s.translation);
        return true;
    }
    if (item.id == "sw_word_hl" || item.id == "sw_app_word_hl") {
        s.wordHighlight = !s.wordHighlight;
        emitSetting("WordHighlight", s.wordHighlight);
        return true;
    }
    if (item.id == "sw_zh_twoline" || item.id == "sw_app_zh_twoline") {
        s.chineseTwoLine = !s.chineseTwoLine;
        emitSetting("ChineseTwoLine", s.chineseTwoLine);
        return true;
    }
    if (item.id == "sw_reduce_motion" || item.id == "sw_app_reduce_motion") {
        s.reduceMotion = !s.reduceMotion;
        emitSetting("ReduceMotionEnabled", s.reduceMotion);
        return true;
    }

    // Phase 3: Appearance & Monet switches
    if (item.id == "sw_cc_monet") {
        s.controlCenterMonetEnabled = !s.controlCenterMonetEnabled;
        emitSetting("ControlCenterMonetEnabled", s.controlCenterMonetEnabled);
        return true;
    }
    if (item.id == "sw_expanded_monet") {
        s.expandedMonetEnabled = !s.expandedMonetEnabled;
        emitSetting("ExpandedMonetEnabled", s.expandedMonetEnabled);
        return true;
    }
    if (item.id == "sw_cover_bg") {
        s.coverBackground = !s.coverBackground;
        emitSetting("CoverBackground", s.coverBackground);
        return true;
    }
    if (item.id == "sw_lyric_cover_color") {
        s.lyricColorFromCover = !s.lyricColorFromCover;
        emitSetting("LyricColorFromCover", s.lyricColorFromCover);
        return true;
    }
    if (item.id == "sw_cover_overlay") {
        s.expandedCoverOverlay = !s.expandedCoverOverlay;
        emitSetting("ExpandedCoverOverlay", s.expandedCoverOverlay);
        return true;
    }
    if (item.id == "sw_music_glow") {
        s.musicGlowEnabled = !s.musicGlowEnabled;
        emitSetting("MusicGlowEnabled", s.musicGlowEnabled);
        return true;
    }
    if (item.id == "sw_high_contrast") {
        s.dynamicColorHighContrast = !s.dynamicColorHighContrast;
        emitSetting("DynamicColorHighContrast", s.dynamicColorHighContrast);
        return true;
    }
    if (item.id == "sw_app_compact_trans") {
        s.compactTranslation = !s.compactTranslation;
        emitSetting("CompactTranslation", s.compactTranslation);
        return true;
    }
    if (item.id == "sw_app_mono_digits") {
        s.timerMonoDigits = !s.timerMonoDigits;
        emitSetting("TimerMonoDigits", s.timerMonoDigits);
        return true;
    }

    // Phase 3: Appearance segmented controls (Theme Mode & Island Color Source)
    if (item.id == "seg_settings_theme" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = std::clamp(static_cast<int>(rel * static_cast<float>(item.options.size())), 0, 2);
        const char* themes[] = {"Light", "Dark", "System"};
        const std::string nextTheme = themes[idx];
        bool changed = (s.settingsTheme != nextTheme);
        s.settingsTheme = nextTheme;
        if (idx == 0 && state_.themeMode != ThemeMode::Light) {
            state_.themeMode = ThemeMode::Light;
            changed = true;
        } else if (idx == 1 && state_.themeMode != ThemeMode::Dark) {
            state_.themeMode = ThemeMode::Dark;
            changed = true;
        }
        if (changed) {
            emitSetting("SettingsTheme", s.settingsTheme);
            return true;
        }
        return false;
    }
    if (item.id == "seg_color_source" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = std::clamp(static_cast<int>(rel * static_cast<float>(item.options.size())), 0, 2);
        const char* sources[] = {"Content", "System", "Custom"};
        const std::string nextSrc = sources[idx];
        if (s.islandColorSource != nextSrc) {
            s.islandColorSource = nextSrc;
            emitSetting("IslandColorSource", s.islandColorSource);
            return true;
        }
        return false;
    }

    // Phase 3: ColorOS 17 curated swatch click
    if (item.kind == LayoutItemKind::ColorSwatch && isValidHexColor(item.colorHex)) {
        const std::string norm = normalizeHexColor(item.colorHex);
        if (s.islandDynamicSeedColor != norm || s.islandColorSource != "Custom") {
            s.islandDynamicSeedColor = norm;
            s.controlCenterCustomColor = norm;
            s.islandColorSource = "Custom";
            emitSetting("IslandColorSource", s.islandColorSource);
            emitSetting("IslandDynamicSeedColor", s.islandDynamicSeedColor);
            emitSetting("ControlCenterCustomColor", s.controlCenterCustomColor);
            return true;
        }
        return false;
    }

    // Phase 3: Font preset card click
    if (item.kind == LayoutItemKind::FontOptionCard) {
        if (s.islandFontFamily != item.fontFamily) {
            s.islandFontFamily = item.fontFamily;
            emitSetting("IslandFontFamily", s.islandFontFamily);
            return true;
        }
        return false;
    }

    // Segmented dock selector
    if (item.id == "seg_dock_mode" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = static_cast<int>(rel * static_cast<float>(item.options.size()));
        const char* modes[] = {"Top", "Side", "Taskbar"};
        const std::string nextMode = modes[std::clamp(idx, 0, 2)];
        if (s.dockMode != nextMode) {
            s.dockMode = nextMode;
            emitSetting("dockMode", s.dockMode);
            return true;
        }
        return false;
    }

    // Material cards
    if (item.kind == LayoutItemKind::MaterialCard && !item.materialId.empty()) {
        if (s.islandMaterial != item.materialId) {
            s.islandMaterial = item.materialId;
            emitSetting("IslandMaterial", s.islandMaterial);
            return true;
        }
        return false;
    }

    // --- Desktop Widgets Page (Phase 2) ---

    // Global widget system switch
    if (item.id == "btn_widgets_system") {
        s.widgetSystemEnabled = !s.widgetSystemEnabled;
        emitSetting("WidgetSystemEnabled", s.widgetSystemEnabled);
        return true;
    }

    // Hide all / Show all active widgets
    if (item.id == "btn_widgets_toggle_all") {
        if (s.desktopWidgets.empty()) return false;
        bool anyVisible = false;
        for (const auto& w : s.desktopWidgets) {
            if (!w.hidden) {
                anyVisible = true;
                break;
            }
        }
        const bool nextHidden = anyVisible;
        bool changed = false;
        for (auto& w : s.desktopWidgets) {
            if (w.hidden != nextHidden) {
                w.hidden = nextHidden;
                emitWidgetCommand("widgetUpdate", w.toJson());
                changed = true;
            }
        }
        return changed;
    }

    // Reload desktop widgets host / state
    if (item.id == "btn_widgets_reload") {
        emitAction("reloadWidgets");
        return true;
    }

    // Select active widget card
    if (item.kind == LayoutItemKind::ActiveWidgetCard && !item.widgetId.empty()) {
        if (state_.selectedWidgetId != item.widgetId) {
            state_.selectedWidgetId = item.widgetId;
            return true;
        }
        return false;
    }

    // Active widget icon buttons (visibility toggle & remove)
    if (item.kind == LayoutItemKind::WidgetIconButton && !item.widgetId.empty() &&
        (item.id.starts_with("wcard_vis_") || item.id.starts_with("wcard_rm_"))) {
        if (item.id.starts_with("wcard_vis_")) {
            if (auto* w = findWidgetById(state_, item.widgetId)) {
                w->hidden = !w->hidden;
                emitWidgetCommand("widgetUpdate", w->toJson());
                return true;
            }
        } else if (item.id.starts_with("wcard_rm_")) {
            auto& list = s.desktopWidgets;
            const auto it = std::find_if(list.begin(), list.end(),
                                         [&](const DesktopWidgetItem& w) { return w.id == item.widgetId; });
            if (it != list.end()) {
                const std::string removedId = it->id;
                list.erase(it);
                if (state_.selectedWidgetId == removedId) {
                    state_.selectedWidgetId = list.empty() ? std::string{} : list.front().id;
                }
                JsonValue payload = JsonValue::object();
                payload.set("id", removedId);
                emitWidgetCommand("widgetRemove", payload);
                clampScroll(layout());
                return true;
            }
        }
        return false;
    }

    // Selected widget segmented controls (size, material, display, corner snap)
    if (item.kind == LayoutItemKind::SegmentedControl && !item.options.empty() &&
        (item.id == "seg_widget_size" || item.id == "seg_widget_material" || item.id == "seg_widget_display" ||
         item.id == "seg_widget_anchor")) {
        auto* w = resolveSelectedWidget(state_, item.widgetId);
        if (!w) return false;
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = static_cast<int>(rel * static_cast<float>(item.options.size()));

        if (item.id == "seg_widget_size") {
            const char* sizes[] = {"small", "medium", "large"};
            const int maxIdx = std::max(0, widgetSizeOptionCount(w->kind) - 1);
            const std::string nextSize = resolveWidgetSizeForKind(w->kind, sizes[std::clamp(idx, 0, maxIdx)]);
            if (w->size != nextSize) {
                w->size = nextSize;
                emitWidgetCommand("widgetUpdate", w->toJson());
                return true;
            }
            return false;
        }
        if (item.id == "seg_widget_material") {
            const std::string nextMat(widgetMaterialFromIndex(std::clamp(idx, 0, 3)));
            if (w->material != nextMat) {
                w->material = nextMat;
                emitWidgetCommand("widgetUpdate", w->toJson());
                return true;
            }
            return false;
        }
        if (item.id == "seg_widget_display") {
            if (idx >= 0 && static_cast<std::size_t>(idx) < state_.live.displays.size()) {
                const auto& disp = state_.live.displays[static_cast<std::size_t>(idx)];
                const std::string nextDisp = disp.primary ? std::string{} : disp.id;
                if (w->displayId != nextDisp) {
                    w->displayId = nextDisp;
                    emitWidgetCommand("widgetUpdate", w->toJson());
                    return true;
                }
            }
            return false;
        }
        if (item.id == "seg_widget_anchor") {
            const auto [nx, ny] = computeSnapPosition(std::clamp(idx, 0, 3), w->size, w->scale);
            if (w->x != nx || w->y != ny) {
                w->x = nx;
                w->y = ny;
                emitWidgetCommand("widgetUpdate", w->toJson());
                return true;
            }
            return false;
        }
    }

    // Selected widget lock switch
    if (item.id == "sw_widget_locked") {
        if (auto* w = resolveSelectedWidget(state_, item.widgetId)) {
            w->locked = !w->locked;
            emitWidgetCommand("widgetUpdate", w->toJson());
            return true;
        }
        return false;
    }

    // Category filter chips (Desktop Widgets gallery)
    if (item.kind == LayoutItemKind::FilterChip && item.id.starts_with("cat_")) {
        WidgetCategory nextCat = state_.widgetCategory;
        if (item.id == "cat_all")
            nextCat = WidgetCategory::All;
        else if (item.id == "cat_clock")
            nextCat = WidgetCategory::ClockCalendar;
        else if (item.id == "cat_music")
            nextCat = WidgetCategory::MusicDesktop;
        else if (item.id == "cat_system")
            nextCat = WidgetCategory::SystemMonitor;
        else if (item.id == "cat_weather")
            nextCat = WidgetCategory::WeatherTools;

        if (state_.widgetCategory != nextCat) {
            state_.widgetCategory = nextCat;
            clampScroll(layout());
            return true;
        }
        return false;
    }

    // Gallery card: one-click add desktop widget
    if (item.kind == LayoutItemKind::WidgetGalleryCard && !item.widgetKind.empty()) {
        if (s.desktopWidgets.size() >= kMaxDesktopWidgets) return false;
        const auto* entry = findWidgetCatalogEntry(item.widgetKind);

        DesktopWidgetItem added{};
        // Generate unique widget ID
        std::string candidate;
        do {
            candidate = "w-" + item.widgetKind + "-" + std::to_string(state_.widgetIdCounter++);
        } while (findWidgetById(state_, candidate) != nullptr);

        added.id = candidate;
        added.kind = item.widgetKind;
        added.size = entry ? std::string(entry->defaultSize) : "medium";
        added.material = (state_.themeMode == ThemeMode::Dark) ? "solidDark" : "solidLight";
        added.opacity = 1.0;
        added.scale = 1.25;
        const int offset = static_cast<int>(s.desktopWidgets.size()) * 28;
        added.x = 32 + (offset % 420);
        added.y = 32 + ((offset / 3) * 28) % 320;
        added.hidden = false;
        added.locked = false;
        added.clamp();

        s.desktopWidgets.push_back(added);
        state_.selectedWidgetId = added.id;
        emitWidgetCommand("widgetAdd", added.toJson());
        return true;
    }

    // --- Integrations, Notifications & Mailbox Page (Phase 4) ---
    if (item.id == "btn_notif_open_windows_settings" || item.id == "btn_onboarding_notif_settings") {
        emitSystemCommand("openUrl", JsonValue("ms-settings:privacy-notifications"));
        return true;
    }
    if (item.id == "btn_notif_recheck_access" || item.id == "btn_onboarding_notif_recheck") {
        if (!state_.live.connected) {
            state_.setStatusBanner(trState(state_, "cc.onboarding.gesture_offline_hint",
                                           "灵动岛未运行，启动灵动岛后即可进行手势实操与权限检测"),
                                   StatusBannerSeverity::Warning);
            return true;
        }
        emitAction("notificationRecheck");
        return true;
    }
    if (item.id == "btn_onboarding_gesture_start" || item.id == "btn_island_replay_gesture") {
        if (!state_.live.connected) {
            state_.setStatusBanner(trState(state_, "cc.onboarding.gesture_offline_hint",
                                           "灵动岛未运行，启动灵动岛后即可进行手势实操与权限检测"),
                                   StatusBannerSeverity::Warning);
            return true;
        }
        JsonValue payload = JsonValue::object();
        payload.set("id", state_.gesturePracticeSessionId.empty() ? std::string("cc-onboarding")
                                                                  : state_.gesturePracticeSessionId);
        payload.set("action", "start");
        emitSystemCommand("gesturePractice", payload);
        return true;
    }
    if (item.id == "btn_onboarding_gesture_finish") {
        JsonValue payload = JsonValue::object();
        payload.set("id", state_.gesturePracticeSessionId.empty() ? std::string("cc-onboarding")
                                                                  : state_.gesturePracticeSessionId);
        payload.set("action", "finish");
        emitSystemCommand("gesturePractice", payload);
        return true;
    }
    if (item.id == "btn_onboarding_gesture_cancel") {
        JsonValue payload = JsonValue::object();
        payload.set("id", state_.gesturePracticeSessionId.empty() ? std::string("cc-onboarding")
                                                                  : state_.gesturePracticeSessionId);
        payload.set("action", "cancel");
        emitSystemCommand("gesturePractice", payload);
        return true;
    }
    if (item.id == "btn_onboarding_monitor") {
        state_.highlightedCardId = "card_multi_monitor";
        state_.setStatusBanner(
            trState(state_, "cc.onboarding.monitor_hint", "请在下方「多显示器独立灵动岛」卡片中确认目标屏幕摆放"),
            StatusBannerSeverity::Info);
        return true;
    }
    if (item.id == "btn_onboarding_autostart") {
        s.autoStart = !s.autoStart;
        emitSetting("AutoStart", s.autoStart);
        return true;
    }
    if (item.id == "btn_onboarding_complete" || item.id == "btn_onboarding_dismiss") {
        s.gestureTutorialSeen = true;
        s.gesturePracticeSeen = true;
        JsonValue payload = JsonValue::object();
        payload.set("id", state_.gesturePracticeSessionId.empty() ? std::string("cc-onboarding")
                                                                  : state_.gesturePracticeSessionId);
        payload.set("action", "skip");
        emitSystemCommand("gesturePractice", payload);
        return true;
    }
    if (item.id == "btn_int_refresh") {
        emitAction("notificationRecheck");
        emitAction("aiQuotaRefresh");
        emitAction("reloadState");
        return true;
    }
    if (item.id == "btn_int_dnd" || item.id == "sw_notif_pause") {
        s.pauseNotifications = !s.pauseNotifications;
        emitSetting("PauseNotifications", s.pauseNotifications);
        return true;
    }
    if (item.id == "btn_int_preview_notice") {
        emitAction("notificationPreview");
        return true;
    }
    if (item.id == "btn_int_mark_all_read" || item.id == "btn_inbox_mark_all") {
        bool changed = (state_.live.unreadNotificationCount > 0);
        for (auto& msg : state_.live.notificationHistory) {
            if (msg.unread) {
                msg.unread = false;
                changed = true;
            }
        }
        state_.live.unreadNotificationCount = 0;
        emitAction("historyMarkAllRead");
        return changed || true;
    }
    if (item.id == "btn_inbox_clear") {
        const std::string kindKey(inboxFilterKindKey(state_.inboxFilter));
        if (kindKey.empty()) {
            state_.live.notificationHistory.clear();
        } else {
            auto& hist = state_.live.notificationHistory;
            hist.erase(std::remove_if(hist.begin(), hist.end(),
                                      [&](const NotificationHistoryItem& m) { return m.kind == kindKey; }),
                       hist.end());
        }
        state_.live.unreadNotificationCount = countUnreadInboxItems(state_.live.notificationHistory);
        JsonValue payload = JsonValue::object();
        if (!kindKey.empty()) payload.set("kind", kindKey);
        emitExtensionCommand("historyClear", payload);
        return true;
    }

    // Notification forwarding & filtering switches
    if (item.id == "sw_notif_enabled") {
        s.notificationsEnabled = !s.notificationsEnabled;
        emitSetting("NotificationsEnabled", s.notificationsEnabled);
        return true;
    }
    if (item.id == "sw_notif_click_open") {
        s.notificationClickOpenApp = !s.notificationClickOpenApp;
        emitSetting("NotificationClickOpenApp", s.notificationClickOpenApp);
        return true;
    }
    if (item.id == "sw_notif_history") {
        s.notificationHistoryEnabled = !s.notificationHistoryEnabled;
        emitSetting("NotificationHistoryEnabled", s.notificationHistoryEnabled);
        return true;
    }
    if (item.id == "sw_notif_whitelist") {
        s.notificationWhitelistEnabled = !s.notificationWhitelistEnabled;
        emitSetting("NotificationWhitelistEnabled", s.notificationWhitelistEnabled);
        return true;
    }
    if (item.id == "sw_notif_blacklist") {
        s.notificationBlacklistEnabled = !s.notificationBlacklistEnabled;
        emitSetting("NotificationBlacklistEnabled", s.notificationBlacklistEnabled);
        return true;
    }
    if (item.id == "seg_notif_rule_list" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = std::clamp(static_cast<int>(rel * static_cast<float>(item.options.size())), 0, 1);
        const bool nextBlacklist = (idx == 1);
        if (state_.filterAppsEditingBlacklist != nextBlacklist) {
            state_.filterAppsEditingBlacklist = nextBlacklist;
            return true;
        }
        return false;
    }
    if (item.id.starts_with("app_chip_") && !item.widgetKind.empty()) {
        auto& targetList = state_.filterAppsEditingBlacklist ? s.notificationBlockedApps : s.notificationAllowedApps;
        toggleFilterApp(targetList, item.widgetKind);
        JsonArray arr;
        arr.reserve(targetList.size());
        for (const auto& app : targetList) {
            arr.push_back(JsonValue(app));
        }
        emitSetting(state_.filterAppsEditingBlacklist ? "NotificationBlockedApps" : "NotificationAllowedApps",
                    JsonValue(std::move(arr)));
        return true;
    }
    if (item.id == "btn_notif_add_app") {
        return submitCustomNotifApp();
    }
    if (item.id == "btn_quota_add_source") {
        return submitCustomQuotaSource();
    }
    if (item.id.starts_with("btn_quota_remove_")) {
        const std::string targetId = item.id.substr(17);
        const auto oldSize = s.aiQuotaSources.size();
        std::erase_if(s.aiQuotaSources, [&](const AiQuotaSourceItem& src) { return src.id == targetId; });
        if (s.aiQuotaSources.size() != oldSize) {
            JsonValue payload = JsonValue::object();
            payload.set("id", targetId);
            emitExtensionCommand("aiQuotaSourceRemove", payload);
            return true;
        }
        return false;
    }
    if (item.id == "btn_imap_save") {
        return submitImapAccount();
    }

    // AI Quota controls
    if (item.id == "sw_quota_enabled") {
        s.aiQuotaMonitor.enabled = !s.aiQuotaMonitor.enabled;
        emitExtensionCommand("aiQuotaConfigure", s.aiQuotaMonitor.toJson());
        return true;
    }
    if (item.id == "sw_quota_questions") {
        s.aiQuotaMonitor.codexQuestions = !s.aiQuotaMonitor.codexQuestions;
        emitExtensionCommand("aiQuotaConfigure", s.aiQuotaMonitor.toJson());
        return true;
    }
    if (item.id == "seg_quota_currency" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = std::clamp(static_cast<int>(rel * static_cast<float>(item.options.size())), 0, 1);
        const std::string nextCurr = (idx == 1) ? "CNY" : "USD";
        if (s.aiQuotaMonitor.relayCurrency != nextCurr) {
            s.aiQuotaMonitor.relayCurrency = nextCurr;
            emitExtensionCommand("aiQuotaConfigure", s.aiQuotaMonitor.toJson());
            return true;
        }
        return false;
    }
    if (item.id.starts_with("quota_agent_")) {
        const std::string_view providerId = std::string_view(item.id).substr(12);
        const bool nextEnabled = !s.aiQuotaMonitor.isProviderEnabled(providerId);
        if (s.aiQuotaMonitor.setProviderEnabled(providerId, nextEnabled)) {
            emitExtensionCommand("aiQuotaConfigure", s.aiQuotaMonitor.toJson());
            return true;
        }
        return false;
    }

    // Live AI Session Monitor controls (2A)
    if (item.id == "sw_ai_session_enabled") {
        s.aiSessionMonitor.enabled = !s.aiSessionMonitor.enabled;
        emitExtensionCommand("aiSessionConfigure", s.aiSessionMonitor.toJson());
        return true;
    }
    if (item.id == "ai_session_src_watch") {
        s.aiSessionMonitor.watchDirectoryEnabled = !s.aiSessionMonitor.watchDirectoryEnabled;
        emitExtensionCommand("aiSessionConfigure", s.aiSessionMonitor.toJson());
        return true;
    }
    if (item.id == "ai_session_src_claude") {
        s.aiSessionMonitor.claudeCode = !s.aiSessionMonitor.claudeCode;
        emitExtensionCommand("aiSessionConfigure", s.aiSessionMonitor.toJson());
        return true;
    }
    if (item.id == "ai_session_src_codex") {
        s.aiSessionMonitor.codex = !s.aiSessionMonitor.codex;
        emitExtensionCommand("aiSessionConfigure", s.aiSessionMonitor.toJson());
        return true;
    }
    if (item.id == "ai_session_src_gemini") {
        s.aiSessionMonitor.geminiCli = !s.aiSessionMonitor.geminiCli;
        emitExtensionCommand("aiSessionConfigure", s.aiSessionMonitor.toJson());
        return true;
    }
    if (item.id == "sw_ai_session_notify_approval") {
        s.aiSessionMonitor.notifyAwaitingApproval = !s.aiSessionMonitor.notifyAwaitingApproval;
        emitExtensionCommand("aiSessionConfigure", s.aiSessionMonitor.toJson());
        return true;
    }
    if (item.id == "sw_ai_session_notify_completed") {
        s.aiSessionMonitor.notifyCompleted = !s.aiSessionMonitor.notifyCompleted;
        emitExtensionCommand("aiSessionConfigure", s.aiSessionMonitor.toJson());
        return true;
    }
    if (item.id == "sw_ai_session_notify_failed") {
        s.aiSessionMonitor.notifyFailed = !s.aiSessionMonitor.notifyFailed;
        emitExtensionCommand("aiSessionConfigure", s.aiSessionMonitor.toJson());
        return true;
    }
    if (item.id == "btn_ai_session_refresh" || item.id == "btn_ai_sess_refresh") {
        emitAction("aiSessionRefresh");
        return true;
    }
    if (item.id == "btn_ai_session_ack_all") {
        for (auto& sess : state_.live.aiSessions) {
            sess.acknowledged = true;
        }
        state_.live.aiSessionUnreadCount = 0;
        JsonValue payload = JsonValue::object();
        payload.set("all", true);
        emitExtensionCommand("aiSessionAck", payload);
        return true;
    }
    if (item.id.starts_with("btn_ai_session_approve_")) {
        const std::string sid = item.id.substr(std::string_view("btn_ai_session_approve_").size());
        std::string apprId;
        for (auto& sess : state_.live.aiSessions) {
            if (sess.id == sid) {
                apprId = sess.approvalId;
                sess.status = "running";
                sess.stage = trState(state_, "cc.controller.ai_session_approved_stage", "已批准继续执行");
                sess.acknowledged = true;
                sess.approvalId.clear();
                sess.approvalCommand.clear();
                sess.approvalPrompt.clear();
                break;
            }
        }
        state_.live.aiSessionApprovalCount = std::max(0, state_.live.aiSessionApprovalCount - 1);
        state_.live.aiSessionFeedback = formatPlaceholder(
            trState(state_, "cc.controller.ai_session_approve_submitted", "已提交批准决策 · {id}"), "{id}", sid);
        JsonValue payload = JsonValue::object();
        payload.set("sessionId", sid);
        if (!apprId.empty()) payload.set("approvalId", apprId);
        payload.set("decision", "approve");
        emitExtensionCommand("aiSessionApprovalDecision", payload);
        return true;
    }
    if (item.id.starts_with("btn_ai_session_reject_")) {
        const std::string sid = item.id.substr(std::string_view("btn_ai_session_reject_").size());
        std::string apprId;
        for (auto& sess : state_.live.aiSessions) {
            if (sess.id == sid) {
                apprId = sess.approvalId;
                sess.status = "failed";
                sess.stage = trState(state_, "cc.controller.ai_session_rejected_stage", "已拒绝审批");
                sess.acknowledged = true;
                sess.approvalId.clear();
                sess.approvalCommand.clear();
                sess.approvalPrompt.clear();
                break;
            }
        }
        state_.live.aiSessionApprovalCount = std::max(0, state_.live.aiSessionApprovalCount - 1);
        state_.live.aiSessionFeedback = formatPlaceholder(
            trState(state_, "cc.controller.ai_session_reject_submitted", "已提交拒绝决策 · {id}"), "{id}", sid);
        JsonValue payload = JsonValue::object();
        payload.set("sessionId", sid);
        if (!apprId.empty()) payload.set("approvalId", apprId);
        payload.set("decision", "reject");
        emitExtensionCommand("aiSessionApprovalDecision", payload);
        return true;
    }
    if (item.id.starts_with("btn_ai_session_focus_")) {
        const std::string sid = item.id.substr(std::string_view("btn_ai_session_focus_").size());
        state_.live.aiSessionFeedback = formatPlaceholder(
            trState(state_, "cc.controller.ai_session_focusing", "正在回跳至会话窗口 · {id}"), "{id}", sid);
        JsonValue payload = JsonValue::object();
        payload.set("sessionId", sid);
        emitExtensionCommand("aiSessionFocusWindow", payload);
        return true;
    }
    if (item.id.starts_with("ai_session_row_") && item.id != "ai_session_row_empty") {
        const std::string sid = item.id.substr(std::string_view("ai_session_row_").size());
        for (auto& sess : state_.live.aiSessions) {
            if (sess.id == sid) {
                sess.acknowledged = true;
                break;
            }
        }
        JsonValue payload = JsonValue::object();
        payload.set("id", sid);
        emitExtensionCommand("aiSessionAck", payload);
        return true;
    }

    // IM Message Aggregator controls (Step 3)
    if (item.id == "sw_im_agg_enabled") {
        s.imAggregator.enabled = !s.imAggregator.enabled;
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (item.id == "im_agg_src_wechat") {
        s.imAggregator.wechat = !s.imAggregator.wechat;
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (item.id == "im_agg_src_qq") {
        s.imAggregator.qq = !s.imAggregator.qq;
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (item.id == "im_agg_src_dingtalk") {
        s.imAggregator.dingTalkEnabled = !s.imAggregator.dingTalkEnabled;
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (item.id == "im_agg_src_feishu") {
        s.imAggregator.feishuEnabled = !s.imAggregator.feishuEnabled;
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (item.id == "im_agg_src_discord") {
        s.imAggregator.discord = !s.imAggregator.discord;
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (item.id == "im_agg_src_telegram") {
        s.imAggregator.telegram = !s.imAggregator.telegram;
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (item.id == "sw_im_agg_privacy") {
        s.imAggregator.privacyMode = !s.imAggregator.privacyMode;
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (item.id == "sw_im_agg_uia_body") {
        s.imAggregator.uiaBodyCapture = !s.imAggregator.uiaBodyCapture;
        emitExtensionCommand("imAggregatorConfigure", s.imAggregator.toJson());
        return true;
    }
    if (item.id == "btn_im_agg_mark_all_read") {
        for (auto& conv : state_.live.imConversations) {
            conv.unreadCount = 0;
        }
        state_.live.imTotalUnread = 0;
        state_.live.imWechatUnread = 0;
        state_.live.imQqUnread = 0;
        state_.live.imDingTalkUnread = 0;
        state_.live.imFeishuUnread = 0;
        state_.live.imDiscordUnread = 0;
        state_.live.imTelegramUnread = 0;
        emitExtensionCommand("imAggregatorMarkAllRead", JsonValue::object());
        return true;
    }
    if (item.id == "btn_im_agg_clear_read") {
        std::erase_if(state_.live.imConversations, [](const ImConversationItem& c) { return c.unreadCount == 0; });
        emitExtensionCommand("imAggregatorClearRead", JsonValue::object());
        return true;
    }
    if (item.id.starts_with("btn_im_agg_read_")) {
        const std::string cid = item.id.substr(std::string_view("btn_im_agg_read_").size());
        int total = 0;
        for (auto& conv : state_.live.imConversations) {
            if (conv.id == cid) conv.unreadCount = 0;
            total += conv.unreadCount;
        }
        state_.live.imTotalUnread = total;
        JsonValue payload = JsonValue::object();
        payload.set("conversationId", cid);
        emitExtensionCommand("imAggregatorMarkRead", payload);
        return true;
    }
    if (item.id.starts_with("btn_im_agg_focus_") ||
        (item.id.starts_with("im_agg_row_") && item.id != "im_agg_row_empty")) {
        const std::string_view prefix = item.id.starts_with("btn_im_agg_focus_") ? std::string_view("btn_im_agg_focus_")
                                                                                 : std::string_view("im_agg_row_");
        const std::string cid = item.id.substr(prefix.size());
        state_.live.imFeedback =
            formatPlaceholder(trState(state_, "cc.controller.im_focusing", "正在回跳至 IM 窗口 · {id}"), "{id}", cid);
        JsonValue payload = JsonValue::object();
        payload.set("conversationId", cid);
        emitExtensionCommand("imAggregatorFocusWindow", payload);
        return true;
    }

    if (item.id == "seg_multi_monitor_mode" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = std::clamp(static_cast<int>(rel * static_cast<float>(item.options.size())), 0, 2);
        const std::string nextMode(multiMonitorModeFromIndex(idx));
        if (s.multiMonitor.mode != nextMode) {
            s.multiMonitor.mode = nextMode;
            emitSystemCommand("setMultiMonitorConfig", s.multiMonitor.toJson());
            return true;
        }
        return false;
    }
    if (item.id.starts_with("mm_mon_toggle_")) {
        const std::string monId = item.id.substr(std::string_view("mm_mon_toggle_").size());
        auto policy = s.multiMonitor.policyFor(monId);
        policy.enabled = !policy.enabled;
        s.multiMonitor.upsertPolicy(policy);
        emitSystemCommand("setMonitorPolicy", policy.toJson());
        return true;
    }
    if (item.id.starts_with("mm_mon_fs_")) {
        const std::string monId = item.id.substr(std::string_view("mm_mon_fs_").size());
        auto policy = s.multiMonitor.policyFor(monId);
        policy.visibility = (policy.visibility == "HideOnFullscreen") ? "AlwaysShow" : "HideOnFullscreen";
        s.multiMonitor.upsertPolicy(policy);
        emitSystemCommand("setMonitorPolicy", policy.toJson());
        return true;
    }
    if (item.id.starts_with("mm_mon_sync_")) {
        const std::string monId = item.id.substr(std::string_view("mm_mon_sync_").size());
        auto policy = s.multiMonitor.policyFor(monId);
        policy.syncMode = (policy.syncMode == "Independent") ? "MirrorPrimary" : "Independent";
        s.multiMonitor.upsertPolicy(policy);
        emitSystemCommand("setMonitorPolicy", policy.toJson());
        return true;
    }
    if (item.id == "btn_plugins_reload") {
        emitExtensionCommand("reloadPlugins", JsonValue(nullptr));
        return true;
    }
    if (item.id.starts_with("sw_plugin_card_")) {
        const std::string pluginId = item.id.substr(std::string_view("sw_plugin_card_").size());
        bool current = s.plugins.isEnabled(pluginId, true);
        for (auto& m : state_.live.pluginManifests) {
            if (m.id == pluginId) {
                current = m.enabled;
                m.enabled = !current;
                break;
            }
        }
        const bool nextEnabled = !current;
        s.plugins.setEnabled(pluginId, nextEnabled);
        JsonValue payload = JsonValue::object();
        payload.set("pluginId", pluginId);
        payload.set("enabled", nextEnabled);
        emitExtensionCommand("setPluginEnabled", payload);
        return true;
    }

    // Step 6: Clipboard History controls
    if (item.id == "sw_clipboard_enabled") {
        s.clipboard.enabled = !s.clipboard.enabled;
        emitExtensionCommand("setClipboardConfig", s.clipboard.toConfigPayload());
        return true;
    }
    if (item.id == "sw_clipboard_ignore_sensitive") {
        s.clipboard.ignoreSensitive = !s.clipboard.ignoreSensitive;
        emitExtensionCommand("setClipboardConfig", s.clipboard.toConfigPayload());
        return true;
    }
    if (item.id == "btn_clipboard_clear") {
        std::erase_if(state_.live.clipboard.recentItems,
                      [](const ClipboardEntrySummary& entry) { return !entry.pinned; });
        state_.live.clipboard.unpinnedCount = 0;
        state_.live.clipboard.totalCount = state_.live.clipboard.pinnedCount;
        JsonValue payload = JsonValue::object();
        payload.set("includePinned", false);
        emitExtensionCommand("clearClipboardHistory", payload);
        return true;
    }

    // Step 6: Drag-and-Drop File Shelf controls
    if (item.id == "sw_shelf_enabled") {
        s.fileShelf.enabled = !s.fileShelf.enabled;
        emitExtensionCommand("setShelfConfig", s.fileShelf.toJson());
        return true;
    }
    if (item.id == "sw_shelf_auto_expand") {
        s.fileShelf.autoExpandOnDrag = !s.fileShelf.autoExpandOnDrag;
        emitExtensionCommand("setShelfConfig", s.fileShelf.toJson());
        return true;
    }
    if (item.id == "sw_shelf_clear_on_exit") {
        s.fileShelf.clearOnExit = !s.fileShelf.clearOnExit;
        emitExtensionCommand("setShelfConfig", s.fileShelf.toJson());
        return true;
    }
    if (item.id == "btn_shelf_clear") {
        state_.live.fileShelf.items.clear();
        state_.live.fileShelf.count = 0;
        state_.live.fileShelf.totalSizeBytes = 0;
        state_.live.fileShelf.totalSizeText = "0 B";
        state_.live.fileShelf.oversizedWarning = false;
        emitExtensionCommand("shelfClear", JsonValue::object());
        return true;
    }

    // Step 6: Unified Unread Inbox controls
    if (item.id == "sw_unread_inbox_enabled") {
        s.unreadInbox.enabled = !s.unreadInbox.enabled;
        emitExtensionCommand("setUnreadInboxConfig", s.unreadInbox.toJson());
        return true;
    }
    if (item.id == "unread_inbox_src_im") {
        s.unreadInbox.includeIm = !s.unreadInbox.includeIm;
        emitExtensionCommand("setUnreadInboxConfig", s.unreadInbox.toJson());
        return true;
    }
    if (item.id == "unread_inbox_src_system") {
        s.unreadInbox.includeSystem = !s.unreadInbox.includeSystem;
        emitExtensionCommand("setUnreadInboxConfig", s.unreadInbox.toJson());
        return true;
    }
    if (item.id == "unread_inbox_src_mail") {
        s.unreadInbox.includeMail = !s.unreadInbox.includeMail;
        emitExtensionCommand("setUnreadInboxConfig", s.unreadInbox.toJson());
        return true;
    }
    if (item.id == "unread_inbox_src_plugin") {
        s.unreadInbox.includePlugin = !s.unreadInbox.includePlugin;
        emitExtensionCommand("setUnreadInboxConfig", s.unreadInbox.toJson());
        return true;
    }
    if (item.id == "btn_unread_inbox_mark_all_read") {
        for (auto& entry : state_.live.unreadInbox.items) {
            entry.unread = false;
        }
        state_.live.unreadInbox.totalUnread = 0;
        state_.live.unreadInbox.imUnread = 0;
        state_.live.unreadInbox.systemUnread = 0;
        state_.live.unreadInbox.mailUnread = 0;
        state_.live.unreadInbox.pluginUnread = 0;
        emitExtensionCommand("inboxMarkAllRead", JsonValue::object());
        return true;
    }
    if (item.id == "btn_unread_inbox_clear_read") {
        std::erase_if(state_.live.unreadInbox.items, [](const UnreadInboxItemSummary& entry) { return !entry.unread; });
        emitExtensionCommand("inboxClearRead", JsonValue::object());
        return true;
    }

    // Step 7: External Calendar & Todo Sync (ICS / CalDAV) controls
    if (item.id == "sw_calendar_sync_enabled") {
        s.calendarSync.enabled = !s.calendarSync.enabled;
        emitExtensionCommand("setCalendarConfig", s.calendarSync.toJson());
        return true;
    }
    if (item.id == "sw_calendar_show_todos") {
        s.calendarSync.showTodos = !s.calendarSync.showTodos;
        emitExtensionCommand("setCalendarConfig", s.calendarSync.toJson());
        return true;
    }
    if (item.id == "cal_lead_5" || item.id == "cal_lead_10" || item.id == "cal_lead_15" || item.id == "cal_lead_30") {
        if (item.id == "cal_lead_5")
            s.calendarSync.reminderLeadMinutes = 5;
        else if (item.id == "cal_lead_10")
            s.calendarSync.reminderLeadMinutes = 10;
        else if (item.id == "cal_lead_15")
            s.calendarSync.reminderLeadMinutes = 15;
        else
            s.calendarSync.reminderLeadMinutes = 30;
        emitExtensionCommand("setCalendarConfig", s.calendarSync.toJson());
        return true;
    }
    if (item.id == "cal_interval_15" || item.id == "cal_interval_30" || item.id == "cal_interval_60") {
        if (item.id == "cal_interval_15")
            s.calendarSync.syncIntervalMinutes = 15;
        else if (item.id == "cal_interval_30")
            s.calendarSync.syncIntervalMinutes = 30;
        else
            s.calendarSync.syncIntervalMinutes = 60;
        emitExtensionCommand("setCalendarConfig", s.calendarSync.toJson());
        return true;
    }
    if (item.id == "btn_calendar_sync_now") {
        emitExtensionCommand("syncCalendarNow", JsonValue::object());
        return true;
    }
    if (item.id == "cal_type_ics_url") {
        state_.calendarSourceTypeInput = "IcsUrl";
        return true;
    }
    if (item.id == "cal_type_caldav") {
        state_.calendarSourceTypeInput = "CalDav";
        return true;
    }
    if (item.id == "cal_type_local_ics") {
        state_.calendarSourceTypeInput = "LocalIcsFile";
        return true;
    }
    if (item.id == "btn_calendar_add_source") {
        return submitCalendarSource();
    }
    if (item.id.starts_with("cal_src_toggle:")) {
        const std::string srcId = item.id.substr(15);
        for (auto& src : s.calendarSync.sources) {
            if (src.id == srcId) {
                src.enabled = !src.enabled;
                JsonValue payload = JsonValue::object();
                payload.set("id", srcId);
                payload.set("enabled", src.enabled);
                emitExtensionCommand("setCalendarSourceEnabled", payload);
                return true;
            }
        }
        return false;
    }
    if (item.id.starts_with("cal_src_remove:")) {
        const std::string srcId = item.id.substr(15);
        std::erase_if(s.calendarSync.sources, [&](const CalendarSourceItem& src) { return src.id == srcId; });
        std::erase_if(state_.live.calendarSync.sources, [&](const CalendarSourceItem& src) { return src.id == srcId; });
        JsonValue payload = JsonValue::object();
        payload.set("id", srcId);
        emitExtensionCommand("removeCalendarSource", payload);
        return true;
    }
    if (item.id == "btn_calendar_join_meeting" && state_.live.calendarSync.activeReminder.has_value()) {
        const auto& rem = *state_.live.calendarSync.activeReminder;
        JsonValue payload = JsonValue::object();
        payload.set("eventId", rem.occurrenceId);
        payload.set("url", rem.meetingUrl);
        emitExtensionCommand("joinCalendarMeeting", payload);
        return true;
    }
    if (item.id == "btn_calendar_dismiss_reminder" && state_.live.calendarSync.activeReminder.has_value()) {
        const std::string occId = state_.live.calendarSync.activeReminder->occurrenceId;
        state_.live.calendarSync.activeReminder.reset();
        JsonValue payload = JsonValue::object();
        payload.set("eventId", occId);
        payload.set("snoozeSeconds", 0);
        emitExtensionCommand("dismissCalendarReminder", payload);
        return true;
    }

    // Reminder plugins & mailbox extensions
    if (item.id == "sw_rem_hydration") {
        s.reminderPlugins.hydrationEnabled = !s.reminderPlugins.hydrationEnabled;
        JsonValue payload = JsonValue::object();
        payload.set("id", "hydration");
        payload.set("enabled", s.reminderPlugins.hydrationEnabled);
        payload.set("minutes", s.reminderPlugins.hydrationMinutes);
        emitExtensionCommand("reminderPluginConfigure", payload);
        return true;
    }
    if (item.id == "seg_rem_hydration_min" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = std::clamp(static_cast<int>(rel * static_cast<float>(item.options.size())), 0, 3);
        const int mins = reminderMinutesFromIndex(idx);
        if (s.reminderPlugins.hydrationMinutes != mins) {
            s.reminderPlugins.hydrationMinutes = mins;
            JsonValue payload = JsonValue::object();
            payload.set("id", "hydration");
            payload.set("minutes", mins);
            emitExtensionCommand("reminderPluginConfigure", payload);
            return true;
        }
        return false;
    }
    if (item.id == "btn_hydration_drink") {
        state_.live.hydrationDrankMl += std::max(50, s.reminderPlugins.hydrationServingMl);
        emitAction("hydrationRecord");
        return true;
    }
    if (item.id == "sw_rem_sedentary") {
        s.reminderPlugins.sedentaryEnabled = !s.reminderPlugins.sedentaryEnabled;
        JsonValue payload = JsonValue::object();
        payload.set("id", "sedentary");
        payload.set("enabled", s.reminderPlugins.sedentaryEnabled);
        payload.set("minutes", s.reminderPlugins.sedentaryMinutes);
        emitExtensionCommand("reminderPluginConfigure", payload);
        return true;
    }
    if (item.id == "seg_rem_sedentary_min" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = std::clamp(static_cast<int>(rel * static_cast<float>(item.options.size())), 0, 3);
        const int mins = reminderMinutesFromIndex(idx);
        if (s.reminderPlugins.sedentaryMinutes != mins) {
            s.reminderPlugins.sedentaryMinutes = mins;
            JsonValue payload = JsonValue::object();
            payload.set("id", "sedentary");
            payload.set("minutes", mins);
            emitExtensionCommand("reminderPluginConfigure", payload);
            return true;
        }
        return false;
    }
    if (item.id == "sw_ext_mail") {
        s.mailExtensionEnabled = !s.mailExtensionEnabled;
        JsonValue payload = JsonValue::object();
        payload.set("id", "mail");
        payload.set("enabled", s.mailExtensionEnabled);
        emitExtensionCommand("extensionSetEnabled", payload);
        return true;
    }
    if (item.id == "sw_ext_otp") {
        s.verificationCodeEnabled = !s.verificationCodeEnabled;
        emitSetting("VerificationCodeEnabled", s.verificationCodeEnabled);
        return true;
    }
    if (item.id == "sw_ext_todo") {
        s.todoRemindersEnabled = !s.todoRemindersEnabled;
        emitSetting("TodoRemindersEnabled", s.todoRemindersEnabled);
        return true;
    }

    // Inbox category filters & per-message actions
    if (item.id == "inbox_cat_all") {
        state_.inboxFilter = InboxFilter::All;
        return true;
    }
    if (item.id == "inbox_cat_unread") {
        state_.inboxFilter = InboxFilter::Unread;
        return true;
    }
    if (item.id == "inbox_cat_notice") {
        state_.inboxFilter = InboxFilter::Notice;
        return true;
    }
    if (item.id == "inbox_cat_todo") {
        state_.inboxFilter = InboxFilter::Todo;
        return true;
    }
    if (item.id == "inbox_cat_timer") {
        state_.inboxFilter = InboxFilter::Timer;
        return true;
    }
    if (item.id == "inbox_cat_device") {
        state_.inboxFilter = InboxFilter::Device;
        return true;
    }

    if (item.id.starts_with("inbox_read_") && !item.widgetId.empty()) {
        for (auto& msg : state_.live.notificationHistory) {
            if (msg.id == item.widgetId) {
                msg.unread = false;
                break;
            }
        }
        state_.live.unreadNotificationCount = countUnreadInboxItems(state_.live.notificationHistory);
        JsonValue payload = JsonValue::object();
        payload.set("id", item.widgetId);
        emitExtensionCommand("historyMarkRead", payload);
        return true;
    }
    if (item.id.starts_with("inbox_dismiss_") && !item.widgetId.empty()) {
        auto& hist = state_.live.notificationHistory;
        hist.erase(std::remove_if(hist.begin(), hist.end(),
                                  [&](const NotificationHistoryItem& m) { return m.id == item.widgetId; }),
                   hist.end());
        state_.live.unreadNotificationCount = countUnreadInboxItems(hist);
        JsonValue payload = JsonValue::object();
        payload.set("id", item.widgetId);
        emitExtensionCommand("historyDismiss", payload);
        return true;
    }

    // --- System, Hotkeys & Updates Page (Phase 5) ---

    auto hotkeyRefFor = [&](std::string_view key) -> std::string* {
        if (key == "QuickReminderHotkey") return &s.hotkeys.quickReminder;
        if (key == "IslandExpandHotkey") return &s.hotkeys.islandExpand;
        if (key == "IslandToggleVisibleHotkey") return &s.hotkeys.islandToggleVisible;
        if (key == "IslandCycleHotkey") return &s.hotkeys.islandCycle;
        if (key == "ClipboardHotkey") return &s.hotkeys.clipboard;
        return nullptr;
    };

    // Hero quick action capsules
    if (item.id == "btn_sys_check_update") {
        state_.live.softwareUpdate.phase = "checking";
        state_.live.softwareUpdate.message = trState(state_, "cc.banner.update_checking", "正在连接更新源检查新版本…");
        state_.setStatusBanner(trState(state_, "cc.banner.update_triggered", "已触发 DotIsle.Updater.exe 检查更新"),
                               StatusBannerSeverity::Info);
        emitSystemCommand("updateCheck", JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_sys_open_data") {
        state_.setStatusBanner(trState(state_, "cc.banner.opening_data_dir", "正在打开数据目录"),
                               StatusBannerSeverity::Info);
        emitAction("openDataDir");
        return true;
    }
    if (item.id == "btn_sys_reload_island") {
        state_.setStatusBanner(trState(state_, "cc.banner.reload_sent", "已向灵动岛发送重载同步指令"),
                               StatusBannerSeverity::Info);
        emitSystemCommand("synchronize", JsonValue(nullptr));
        return true;
    }

    // Startup & System Behavior switches
    if (item.id == "sw_sys_autostart") {
        s.autoStart = !s.autoStart;
        emitSetting("AutoStart", s.autoStart);
        return true;
    }
    if (item.id == "sw_sys_signature") {
        s.startupSignatureEnabled = !s.startupSignatureEnabled;
        emitSetting("StartupSignatureEnabled", s.startupSignatureEnabled);
        return true;
    }
    if (item.id == "sw_sys_greeting") {
        s.startupGreetingEnabled = !s.startupGreetingEnabled;
        emitSetting("StartupGreetingEnabled", s.startupGreetingEnabled);
        return true;
    }
    if (item.id == "sw_sys_reduce_motion") {
        s.reduceMotion = !s.reduceMotion;
        emitSetting("ReduceMotionEnabled", s.reduceMotion);
        return true;
    }
    if (item.id == "sw_sys_alert_autodismiss") {
        s.alertAutoDismissEnabled = !s.alertAutoDismissEnabled;
        emitSetting("AlertAutoDismissEnabled", s.alertAutoDismissEnabled);
        return true;
    }

    // Language selector segmented control (Auto / 简体中文 / English)
    if (item.id == "seg_sys_language" && !item.options.empty()) {
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = std::clamp(static_cast<int>(rel * static_cast<float>(item.options.size())), 0, 2);
        const std::string nextLang = i18n::languageSettingByIndex(idx);
        if (s.language != nextLang) {
            s.language = nextLang;
            i18n::setLanguage(s.language);
            emitSetting("Language", s.language);
            return true;
        }
        return false;
    }

    // Default start page chip selector (9 active Control Center pages)
    if (item.id.starts_with("chip_start_page_")) {
        const std::string_view suffix = std::string_view(item.id).substr(16);
        const int idx = startPageIndex(suffix);
        const std::string nextPage = startPageByIndex(idx);
        if (s.controlCenterStartPage != nextPage) {
            s.controlCenterStartPage = nextPage;
            emitSetting("ControlCenterStartPage", s.controlCenterStartPage);
            return true;
        }
        return false;
    }

    // Diagnostics & Maintenance actions
    if (item.id == "btn_sys_collect_logs") {
        state_.setStatusBanner(trState(state_, "cc.banner.diag_exported", "已导出诊断快照 dotisle-diagnostics.json"),
                               StatusBannerSeverity::Info);
        emitSystemCommand("collectLogs", JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_sys_reset_appearance") {
        s.compactWidth = 260;
        s.capsuleCornerRadius = 21;
        s.fontSize = 14;
        s.islandOpacity = 100;
        state_.setStatusBanner(trState(state_, "cc.banner.island_defaults_restored", "已恢复默认灵动岛尺寸与外观参数"),
                               StatusBannerSeverity::Info);
        emitSystemCommand("resetAppearance", JsonValue(nullptr));
        emitSetting("CapsuleCornerRadius", s.capsuleCornerRadius);
        emitSetting("IslandOpacity", s.islandOpacity);
        return true;
    }
    if (item.id == "btn_sys_reset_colors") {
        s.islandColorSource = "Content";
        s.controlCenterMonetEnabled = true;
        s.settingsLightAccentColor = "#2563EB";
        s.settingsDarkAccentColor = "#6EA8FF";
        state_.setStatusBanner(trState(state_, "cc.banner.theme_defaults_restored", "已恢复控制中心默认配色"),
                               StatusBannerSeverity::Info);
        emitSetting("IslandColorSource", s.islandColorSource);
        emitSetting("ControlCenterMonetEnabled", s.controlCenterMonetEnabled);
        emitSystemCommand("resetSettingsColors", JsonValue(nullptr));
        return true;
    }

    // Software Updates: channel, source, auto-check & OTA action button
    if (item.id == "seg_sys_update_channel" && !item.options.empty()) {
        if (isUpdateChannelLocked(state_.live.softwareUpdate.phase)) return false;
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = static_cast<int>(rel * static_cast<float>(item.options.size()));
        const std::string nextCh = (idx == 1) ? "beta" : "stable";
        if (s.updateChannel != nextCh) {
            s.updateChannel = nextCh;
            emitSystemCommand("updateChannel", JsonValue(nextCh));
            return true;
        }
        return false;
    }
    if (item.id == "seg_sys_update_source" && !item.options.empty()) {
        if (isUpdateChannelLocked(state_.live.softwareUpdate.phase)) return false;
        const float rel = std::clamp((clickX - item.rect.x) / std::max(1.0f, item.rect.w), 0.0f, 0.999f);
        const int idx = static_cast<int>(rel * static_cast<float>(item.options.size()));
        const std::string nextSrc = (idx == 1) ? "github" : "gitcode";
        if (s.updateSource != nextSrc) {
            s.updateSource = nextSrc;
            emitSystemCommand("updateSource", JsonValue(nextSrc));
            return true;
        }
        return false;
    }
    if (item.id == "sw_sys_auto_update") {
        s.autoCheckUpdatesEnabled = !s.autoCheckUpdatesEnabled;
        emitSetting("AutoCheckUpdatesEnabled", s.autoCheckUpdatesEnabled);
        return true;
    }
    if (item.id == "btn_sys_update_action") {
        const auto action = updatePrimaryAction(state_.live.softwareUpdate.phase);
        if (!action.enabled || action.command.empty()) return false;
        if (action.command == "updateCheck") {
            state_.live.softwareUpdate.phase = "checking";
            state_.live.softwareUpdate.message = trState(state_, "cc.banner.update_checking_short", "正在检查更新…");
        } else if (action.command == "updateDownload") {
            state_.live.softwareUpdate.phase = "downloading";
            state_.live.softwareUpdate.message = trState(state_, "cc.banner.update_downloading", "正在下载更新包…");
        } else if (action.command == "updateCancel") {
            state_.live.softwareUpdate.phase = "cancelled";
            state_.live.softwareUpdate.message = trState(state_, "cc.banner.update_cancelled", "已取消更新");
        } else if (action.command == "updateInstall") {
            state_.live.softwareUpdate.phase = "applying";
            state_.live.softwareUpdate.message =
                trState(state_, "cc.banner.updater_launching", "正在启动 DotIsle.Updater.exe…");
        }
        emitSystemCommand(action.command, JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_sys_update_cancel") {
        state_.live.softwareUpdate.phase = "cancelled";
        state_.live.softwareUpdate.message = trState(state_, "cc.banner.update_ready_cancelled", "已取消就绪的更新");
        emitSystemCommand("updateCancel", JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_sys_update_changelog") {
        state_.releaseNotesExpanded = !state_.releaseNotesExpanded;
        if (state_.releaseNotesExpanded && state_.live.softwareUpdate.releaseNotes.empty()) {
            emitSystemCommand("updateReview", JsonValue(nullptr));
        }
        return true;
    }
    if (item.id == "btn_sys_github_issues") {
        emitSystemCommand("openUrl", JsonValue("https://github.com/Heiamer/DotIsle/issues"));
        return true;
    }

    // Config Backup, Import/Export & Factory Reset (Step 4)
    const std::string locBanner = i18n::resolveLocale(s.language);
    if (item.id == "btn_sys_backup_export") {
        state_.confirmFactoryResetPending = false;
        state_.backupStatusMessage = i18n::trFor(locBanner, "cc.banner.backup_exporting", "正在导出配置备份…");
        state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Info);
        emitSystemCommand("backupExport", JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_sys_backup_import") {
        state_.confirmFactoryResetPending = false;
        state_.backupStatusMessage = i18n::trFor(locBanner, "cc.banner.backup_importing", "正在选择并导入配置备份…");
        state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Info);
        emitSystemCommand("backupImport", JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_sys_backup_restore_latest") {
        state_.confirmFactoryResetPending = false;
        if (state_.autoBackupCount <= 0) return false;
        state_.backupStatusMessage =
            i18n::trFor(locBanner, "cc.banner.backup_restoring_latest", "正在恢复最近一次历史备份…");
        state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Info);
        emitSystemCommand("backupRestoreLatest", JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_sys_factory_reset") {
        if (!state_.confirmFactoryResetPending) {
            state_.confirmFactoryResetPending = true;
            state_.backupStatusMessage =
                i18n::trFor(locBanner, "cc.banner.reset_confirm_prompt",
                            "二次确认：再次点击「确认恢复默认？」将重置全部配置（重置前自动生成保护备份）");
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Warning);
            return true;
        }
        state_.confirmFactoryResetPending = false;
        state_.backupStatusMessage =
            i18n::trFor(locBanner, "cc.banner.resetting_defaults", "正在生成保护备份并恢复出厂默认配置…");
        state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Info);
        emitSystemCommand("backupResetDefaults", JsonValue(nullptr));
        return true;
    }
    if (item.id == "btn_sys_factory_reset_cancel") {
        state_.confirmFactoryResetPending = false;
        state_.backupStatusMessage = i18n::trFor(locBanner, "cc.banner.reset_cancelled", "已取消恢复默认操作");
        state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Info);
        return true;
    }

    // Global Hotkeys: reset defaults, cancel recording, clear single slot, click row to record / cycle preset
    if (item.id == "btn_sys_hotkeys_reset") {
        state_.recordingHotkeyKey.clear();
        state_.hotkeyConflictMessage.clear();
        state_.live.clipboardHotkeyError.clear();
        for (const auto& spec : hotkeyCatalog()) {
            if (auto* ref = hotkeyRefFor(spec.key)) {
                const std::string defVal = defaultHotkeyForKey(spec.key);
                if (*ref != defVal) {
                    *ref = defVal;
                    emitSetting(spec.key, *ref);
                }
            }
        }
        return true;
    }
    if (item.id == "btn_sys_hotkeys_cancel_rec") {
        state_.recordingHotkeyKey.clear();
        state_.hotkeyConflictMessage.clear();
        return true;
    }
    if (item.id.starts_with("hk_clr_") && !item.widgetId.empty()) {
        if (auto* ref = hotkeyRefFor(item.widgetId)) {
            state_.recordingHotkeyKey.clear();
            state_.hotkeyConflictMessage.clear();
            if (item.widgetId == "ClipboardHotkey") {
                s.clipboard.hotkey.clear();
                state_.live.clipboardHotkeyError.clear();
            }
            if (!ref->empty()) {
                ref->clear();
                emitSetting(item.widgetId, std::string{});
                return true;
            }
        }
        return false;
    }
    if (item.kind == LayoutItemKind::HotkeyRow && !item.widgetId.empty()) {
        state_.hotkeyConflictMessage.clear();
        if (state_.recordingHotkeyKey == item.widgetId) {
            // Second click on the same row cycles to a non-conflicting recommended preset for pointer-only UX
            if (auto* ref = hotkeyRefFor(item.widgetId)) {
                std::string candidate = nextPresetHotkeyForKey(item.widgetId, *ref);
                for (int tries = 0; tries < 3; ++tries) {
                    const auto conflict = checkHotkeyConflict(s.hotkeys, item.widgetId, candidate);
                    if (!conflict.hasConflict) {
                        *ref = candidate;
                        state_.recordingHotkeyKey.clear();
                        if (item.widgetId == "ClipboardHotkey") {
                            s.clipboard.hotkey = *ref;
                            state_.live.clipboardHotkeyError.clear();
                        }
                        emitSetting(item.widgetId, *ref);
                        return true;
                    }
                    candidate = nextPresetHotkeyForKey(item.widgetId, candidate);
                }
                state_.hotkeyConflictMessage = i18n::trFor(locBanner, "cc.banner.hotkey_presets_conflict",
                                                           "预设组合均与其他槽位冲突，请直接按下自定义快捷键");
                return true;
            }
        } else {
            state_.recordingHotkeyKey = item.widgetId;
            return true;
        }
    }

    return false;
}

bool Controller::onPointerMove(float x, float y) {
    const auto& tree = cachedLayout();
    if (state_.draggingScrollbar) {
        const auto sb = computeScrollbarGeometry(tree, state_, 0.0f, motion_.scrollbarWidth());
        if (sb.visible && state_.maxScrollY > 0.5f) {
            const float travel = std::max(1.0f, sb.trackRect.h - sb.thumbRect.h);
            const float thumbTop = std::clamp(y - scrollbarDragGrabOffset_, sb.trackRect.y, sb.trackRect.y + travel);
            const float ratio = std::clamp((thumbTop - sb.trackRect.y) / travel, 0.0f, 1.0f);
            const float nextScroll = ratio * state_.maxScrollY;
            const bool changed = std::abs(nextScroll - state_.scrollOffsetY) > 0.01f;
            state_.scrollOffsetY = nextScroll;
            clampScroll(tree);
            motion_.resetOverscroll();
            motion_.notifyScrollActivity();
            if (changed) {
                applyScrollTranslation();
            }
            return changed;
        }
        return false;
    }
    if (!state_.draggingSliderId.empty()) {
        if (const auto* sl = tree.findById(state_.draggingSliderId)) {
            const LayoutItem sliderCopy = *sl;
            deferringSliderDrag_ = true;
            const bool changed = updateSliderFromX(sliderCopy, x);
            deferringSliderDrag_ = false;
            if (changed) {
                layoutDirty_ = true;
                flushPendingDragEmissions(false);
                (void)cachedLayout();
            }
            return changed;
        }
    }
    bool scrollbarHoverChanged = false;
    bool nextScrollbarHover = false;
    if (state_.maxScrollY > 0.5f) {
        const auto sb = computeScrollbarGeometry(tree, state_, motion_.overscrollOffset(), motion_.scrollbarWidth());
        nextScrollbarHover = sb.visible && sb.hitTrackRect.contains(x, y);
    }
    if (nextScrollbarHover != state_.scrollbarHovered) {
        state_.scrollbarHovered = nextScrollbarHover;
        motion_.setScrollbarHovered(nextScrollbarHover);
        scrollbarHoverChanged = true;
    }
    const auto* hit = nextScrollbarHover ? nullptr : hitTest(tree, x, y);
    const std::string nextHover = hit ? hit->id : std::string{};
    if (nextHover != state_.hoveredId) {
        state_.hoveredId = nextHover;
        motion_.syncFromLayout(tree, state_);
        return true;
    }
    return scrollbarHoverChanged;
}

bool Controller::onPointerDown(float x, float y) {
    const auto& tree = cachedLayout();
    const bool focusVisChanged = state_.focusVisible;
    state_.focusVisible = false;

    if (state_.maxScrollY > 0.5f) {
        const auto sb = computeScrollbarGeometry(tree, state_, motion_.overscrollOffset(), motion_.scrollbarWidth());
        if (sb.visible && sb.hitTrackRect.contains(x, y)) {
            state_.scrollbarHovered = true;
            state_.draggingScrollbar = true;
            motion_.resetOverscroll();
            motion_.setScrollbarHovered(true);
            motion_.setScrollbarDragging(true);
            if (y >= sb.thumbRect.y && y <= sb.thumbRect.bottom()) {
                scrollbarDragGrabOffset_ = y - sb.thumbRect.y;
            } else {
                // Track click: jump thumb center to click position and allow continued drag.
                const float travel = std::max(1.0f, sb.trackRect.h - sb.thumbRect.h);
                const float targetTop = std::clamp(y - sb.thumbRect.h * 0.5f, sb.trackRect.y, sb.trackRect.y + travel);
                const float ratio = std::clamp((targetTop - sb.trackRect.y) / travel, 0.0f, 1.0f);
                state_.scrollOffsetY = ratio * state_.maxScrollY;
                clampScroll(tree);
                scrollbarDragGrabOffset_ = sb.thumbRect.h * 0.5f;
                applyScrollTranslation();
            }
            return true;
        }
    }

    const auto* hit = hitTest(tree, x, y);
    if (!hit) {
        if (!state_.pressedId.empty()) {
            motion_.onPointerUp(state_.pressedId);
        }
        state_.pressedId.clear();
        if (isTextInputFocused()) {
            state_.focusedId.clear();
            layoutDirty_ = true;
            motion_.syncFromLayout(tree, state_);
            return true;
        }
        return focusVisChanged;
    }
    const bool focusChanged = (state_.focusedId != hit->id);
    const LayoutItem hitCopy = *hit;
    state_.pressedId = hitCopy.id;
    state_.focusedId = hitCopy.id;
    motion_.onPointerDown(hitCopy);
    if (hitCopy.kind == LayoutItemKind::TextInput) {
        placeTextInputCaretAtX(hitCopy, x);
        layoutDirty_ = true;
        motion_.syncFromLayout(tree, state_);
        return true;
    }
    if (hitCopy.kind == LayoutItemKind::ThickSlider) {
        state_.draggingSliderId = hitCopy.id;
        lastDragFlushAt_ = Clock::now();
        deferringSliderDrag_ = true;
        const bool changed = updateSliderFromX(hitCopy, x);
        deferringSliderDrag_ = false;
        if (changed) {
            layoutDirty_ = true;
            (void)cachedLayout();
        } else {
            motion_.syncFromLayout(tree, state_);
        }
        return changed || focusVisChanged;
    }
    if (focusChanged) {
        motion_.syncFromLayout(tree, state_);
    }
    return true;
}

bool Controller::onPointerUp(float x, float y) {
    const auto& tree = cachedLayout();
    if (state_.draggingScrollbar) {
        state_.draggingScrollbar = false;
        const auto sb = computeScrollbarGeometry(tree, state_, motion_.overscrollOffset(), motion_.scrollbarWidth());
        const bool stillHovered = sb.visible && sb.hitTrackRect.contains(x, y);
        state_.scrollbarHovered = stillHovered;
        motion_.setScrollbarDragging(false);
        motion_.setScrollbarHovered(stillHovered);
        return true;
    }
    if (!state_.draggingSliderId.empty()) {
        const auto* sl = tree.findById(state_.draggingSliderId);
        bool changed = false;
        if (sl) {
            const LayoutItem sliderCopy = *sl;
            deferringSliderDrag_ = true;
            changed = updateSliderFromX(sliderCopy, x);
            deferringSliderDrag_ = false;
        }
        const std::string prevPressed = state_.pressedId;
        state_.draggingSliderId.clear();
        state_.pressedId.clear();
        motion_.onPointerUp(prevPressed);
        flushPendingDragEmissions(true);
        if (changed) {
            layoutDirty_ = true;
            (void)cachedLayout();
        } else {
            motion_.syncFromLayout(tree, state_);
        }
        return changed || true;
    }
    const std::string pressed = state_.pressedId;
    state_.pressedId.clear();
    if (pressed.empty()) return false;
    motion_.onPointerUp(pressed);
    const auto* hit = hitTest(tree, x, y);
    if (hit && hit->id == pressed) {
        const LayoutItem hitCopy = *hit;
        const PageId prevPage = state_.activePage;
        const bool activated = activateItem(hitCopy, x);
        if (state_.activePage != prevPage) {
            motion_.onPageChanged(prevPage, state_.activePage);
        }
        if (activated) {
            layoutDirty_ = true;
            (void)cachedLayout();
        }
        return activated;
    }
    return true;
}

bool Controller::onPointerLeave() {
    bool changed = false;
    if (!state_.hoveredId.empty()) {
        state_.hoveredId.clear();
        changed = true;
    }
    if (state_.scrollbarHovered) {
        state_.scrollbarHovered = false;
        motion_.setScrollbarHovered(false);
        changed = true;
    }
    if (state_.draggingScrollbar) {
        state_.draggingScrollbar = false;
        motion_.setScrollbarDragging(false);
        changed = true;
    }
    if (!state_.pressedId.empty()) {
        const std::string prevPressed = state_.pressedId;
        state_.pressedId.clear();
        motion_.onPointerUp(prevPressed);
        changed = true;
    }
    if (!state_.draggingSliderId.empty()) {
        state_.draggingSliderId.clear();
        flushPendingDragEmissions(true);
        changed = true;
    }
    if (changed) {
        motion_.syncFromLayout(cachedLayout(), state_);
    }
    return changed;
}

bool Controller::onWheel(float deltaY) {
    const auto& tree = cachedLayout();
    const float prev = state_.scrollOffsetY;
    const float rawTarget = state_.scrollOffsetY + deltaY;
    state_.scrollOffsetY = rawTarget;
    clampScroll(tree);
    float residual = 0.0f;
    if (rawTarget < 0.0f) {
        residual = rawTarget;
    } else if (rawTarget > state_.maxScrollY) {
        residual = rawTarget - state_.maxScrollY;
    }
    if (std::abs(residual) > 0.01f) {
        const float visibleH = (tree.contentViewportRect.h > 1.0f) ? tree.contentViewportRect.h : tree.viewportHeight;
        motion_.onWheelOverscroll(residual, visibleH);
    }
    const bool changed = std::abs(state_.scrollOffsetY - prev) > 0.01f;
    if (state_.maxScrollY > 0.5f && (changed || std::abs(residual) > 0.01f)) {
        motion_.notifyScrollActivity();
    }
    if (changed) {
        applyScrollTranslation();
    }
    return changed || (std::abs(residual) > 0.01f);
}

bool Controller::onHotkeyCaptured(std::string_view rawCombo) {
    if (state_.recordingHotkeyKey.empty()) return false;
    const std::string targetKey = state_.recordingHotkeyKey;
    auto& s = state_.store.settings();

    const auto normalized = normalizeHotkeyCombo(rawCombo);
    if (!normalized) {
        const std::string loc = i18n::resolveLocale(s.language);
        state_.hotkeyConflictMessage = i18n::trFor(loc, "cc.banner.hotkey_invalid",
                                                   "无效快捷键组合，请包含修饰键（Ctrl / Alt / Shift / Win）与主键");
        layoutDirty_ = true;
        return true;
    }

    const auto conflict = checkHotkeyConflict(s.hotkeys, targetKey, *normalized);
    if (conflict.hasConflict) {
        state_.hotkeyConflictMessage = conflict.message;
        layoutDirty_ = true;
        return true;
    }

    auto setHotkey = [&](std::string_view key, const std::string& val) -> bool {
        if (key == "QuickReminderHotkey") {
            s.hotkeys.quickReminder = val;
            return true;
        }
        if (key == "IslandExpandHotkey") {
            s.hotkeys.islandExpand = val;
            return true;
        }
        if (key == "IslandToggleVisibleHotkey") {
            s.hotkeys.islandToggleVisible = val;
            return true;
        }
        if (key == "IslandCycleHotkey") {
            s.hotkeys.islandCycle = val;
            return true;
        }
        if (key == "ClipboardHotkey") {
            s.hotkeys.clipboard = val;
            s.clipboard.hotkey = val;
            state_.live.clipboardHotkeyError.clear();
            return true;
        }
        return false;
    };

    if (!setHotkey(targetKey, *normalized)) return false;
    state_.recordingHotkeyKey.clear();
    state_.hotkeyConflictMessage.clear();
    layoutDirty_ = true;
    emitSetting(targetKey, *normalized);
    return true;
}

TextInputState* Controller::resolveTextInput(std::string_view id) noexcept {
    if (id == "input_settings_search") return &state_.searchInput;
    if (id == "input_notif_custom_app") return &state_.customNotifAppInput;
    if (id == "input_quota_source_name") return &state_.customQuotaNameInput;
    if (id == "input_quota_source_endpoint") return &state_.customQuotaEndpointInput;
    if (id == "input_quota_source_key") return &state_.customQuotaKeyInput;
    if (id == "input_imap_server") return &state_.imapServerInput;
    if (id == "input_imap_address") return &state_.imapAddressInput;
    if (id == "input_imap_password") return &state_.imapPasswordInput;
    if (id == "input_calendar_source_name") return &state_.calendarSourceNameInput;
    if (id == "input_calendar_source_url") return &state_.calendarSourceUrlInput;
    if (id == "input_calendar_source_username") return &state_.calendarSourceUsernameInput;
    if (id == "input_calendar_source_credential") return &state_.calendarSourceCredentialInput;
    return nullptr;
}

bool Controller::isTextInputFocused() const noexcept {
    return const_cast<Controller*>(this)->resolveTextInput(state_.focusedId) != nullptr;
}

std::string Controller::copyFocusedTextInput() const {
    if (state_.focusedId == "input_imap_password" || state_.focusedId == "input_quota_source_key" ||
        state_.focusedId == "input_calendar_source_credential") {
        return {};
    }
    const auto* inp = const_cast<Controller*>(this)->resolveTextInput(state_.focusedId);
    if (!inp) return {};
    return inp->value;
}

std::string Controller::cutFocusedTextInput() {
    if (state_.focusedId == "input_imap_password" || state_.focusedId == "input_quota_source_key" ||
        state_.focusedId == "input_calendar_source_credential") {
        return {};
    }
    auto* inp = resolveTextInput(state_.focusedId);
    if (!inp || inp->value.empty()) return {};
    std::string cut = inp->value;
    inp->clear();
    layoutDirty_ = true;
    return cut;
}

bool Controller::onTextInput(std::string_view utf8) {
    auto* inp = resolveTextInput(state_.focusedId);
    if (!inp) return false;
    if (!inp->insertUtf8(utf8)) return false;
    layoutDirty_ = true;
    return true;
}

bool Controller::submitCustomNotifApp() {
    auto& raw = state_.customNotifAppInput.value;
    std::size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start])))
        ++start;
    std::size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1])))
        --end;
    const std::string trimmed = raw.substr(start, end - start);
    if (trimmed.empty()) return false;

    auto& s = state_.store.settings();
    auto& targetList = state_.filterAppsEditingBlacklist ? s.notificationBlockedApps : s.notificationAllowedApps;
    if (!containsFilterApp(targetList, trimmed)) {
        targetList.push_back(trimmed);
    }
    state_.customNotifAppInput.clear();

    JsonArray arr;
    arr.reserve(targetList.size());
    for (const auto& app : targetList) {
        arr.push_back(JsonValue(app));
    }
    emitSetting(state_.filterAppsEditingBlacklist ? "NotificationBlockedApps" : "NotificationAllowedApps",
                JsonValue(std::move(arr)));
    layoutDirty_ = true;
    return true;
}

bool Controller::submitCustomQuotaSource() {
    auto trim = [](std::string_view sv) {
        std::size_t a = 0;
        while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a])))
            ++a;
        std::size_t b = sv.size();
        while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1])))
            --b;
        return std::string(sv.substr(a, b - a));
    };
    const std::string name = trim(state_.customQuotaNameInput.value);
    const std::string endpoint = trim(state_.customQuotaEndpointInput.value);
    const std::string apiKey = trim(state_.customQuotaKeyInput.value);
    const std::string loc = i18n::resolveLocale(state_.store.settings().language);
    if (name.empty() || endpoint.empty()) {
        state_.setStatusBanner(i18n::trFor(loc, "cc.quota.custom_invalid", "请填写自定义来源名称和 Endpoint"),
                               StatusBannerSeverity::Error);
        layoutDirty_ = true;
        return true;
    }

    auto& s = state_.store.settings();
    std::string slug = "custom-" + std::to_string(s.aiQuotaSources.size() + 1);
    for (int attempt = 1; attempt <= 100; ++attempt) {
        bool exists = false;
        for (const auto& existing : s.aiQuotaSources) {
            if (existing.id == slug) {
                exists = true;
                break;
            }
        }
        if (!exists) break;
        slug = "custom-" + std::to_string(s.aiQuotaSources.size() + 1 + static_cast<std::size_t>(attempt));
    }

    AiQuotaSourceItem item{};
    item.id = slug;
    item.provider = "custom";
    item.name = name;
    item.site = endpoint;
    item.maskedCredential = maskSecretToken(apiKey);
    s.aiQuotaSources.push_back(item);

    JsonValue payload = item.toJson();
    if (!apiKey.empty()) {
        payload.set("apiKey", apiKey);
    }

    state_.customQuotaNameInput.clear();
    state_.customQuotaEndpointInput.clear();
    state_.customQuotaKeyInput.clear();
    state_.setStatusBanner(i18n::trFor(loc, "cc.quota.custom_added", "已添加自定义 AI 额度 API 源"),
                           StatusBannerSeverity::Info);
    emitExtensionCommand("aiQuotaSourceAdd", payload);
    layoutDirty_ = true;
    return true;
}

bool Controller::submitImapAccount() {
    auto trim = [](std::string_view sv) {
        std::size_t a = 0;
        while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a])))
            ++a;
        std::size_t b = sv.size();
        while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1])))
            --b;
        return std::string(sv.substr(a, b - a));
    };
    const std::string server = trim(state_.imapServerInput.value);
    const std::string address = trim(state_.imapAddressInput.value);
    const std::string password = trim(state_.imapPasswordInput.value);
    const std::string loc = i18n::resolveLocale(state_.store.settings().language);
    if (server.empty() || address.empty()) {
        state_.setStatusBanner(i18n::trFor(loc, "cc.imap.invalid", "请填写 IMAP 服务器与邮箱账号"),
                               StatusBannerSeverity::Error);
        layoutDirty_ = true;
        return true;
    }

    auto& s = state_.store.settings();
    s.imapAccount.server = server;
    s.imapAccount.address = address;
    if (!password.empty()) {
        s.imapAccount.hasPassword = true;
        s.imapAccount.maskedPassword = maskSecretToken(password);
    }
    s.imapAccount.clamp();

    JsonValue payload = s.imapAccount.toJson();
    if (!password.empty()) {
        payload.set("secret", password);
    }

    // Never retain plaintext password in memory after submission.
    state_.imapPasswordInput.clear();
    state_.setStatusBanner(i18n::trFor(loc, "cc.imap.saved", "IMAP 邮箱配置已安全保存"), StatusBannerSeverity::Info);
    emitExtensionCommand("mailImapConfigure", payload);
    layoutDirty_ = true;
    return true;
}

bool Controller::submitCalendarSource() {
    auto trim = [](std::string_view sv) {
        std::size_t a = 0;
        while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a])))
            ++a;
        std::size_t b = sv.size();
        while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1])))
            --b;
        return std::string(sv.substr(a, b - a));
    };

    const std::string loc = i18n::resolveLocale(state_.store.settings().language);
    const std::string type =
        (state_.calendarSourceTypeInput == "CalDav" || state_.calendarSourceTypeInput == "LocalIcsFile")
            ? state_.calendarSourceTypeInput
            : std::string("IcsUrl");
    const std::string name = trim(state_.calendarSourceNameInput.value);
    const std::string url = trim(state_.calendarSourceUrlInput.value);
    const std::string username = trim(state_.calendarSourceUsernameInput.value);
    const std::string credential = trim(state_.calendarSourceCredentialInput.value);

    if (url.empty()) {
        state_.setStatusBanner(i18n::trFor(loc, "cc.calendar.url_empty", "请填写日历订阅链接或本地 .ics 文件路径"),
                               StatusBannerSeverity::Error);
        layoutDirty_ = true;
        return true;
    }

    if (!isValidCalendarSourceUrl(type, url)) {
        if (type == "CalDav") {
            state_.setStatusBanner(
                i18n::trFor(loc, "cc.calendar.invalid_caldav_url", "CalDAV 订阅源必须使用有效的 https:// 公网地址"),
                StatusBannerSeverity::Error);
        } else if (type == "LocalIcsFile") {
            state_.setStatusBanner(i18n::trFor(loc, "cc.calendar.invalid_local_path",
                                               "本地日历路径必须以 .ics 结尾且不能包含 .. 或 UNC 路径"),
                                   StatusBannerSeverity::Error);
        } else {
            state_.setStatusBanner(
                i18n::trFor(loc, "cc.calendar.invalid_ics_url", "请输入有效的 http:// 或 https:// 公网 ICS 订阅链接"),
                StatusBannerSeverity::Error);
        }
        layoutDirty_ = true;
        return true;
    }

    auto& s = state_.store.settings();
    const std::size_t idx = s.calendarSync.sources.size() + 1;
    std::string srcId = "cal-" + std::to_string(idx);
    for (int attempt = 1; attempt <= 100; ++attempt) {
        bool exists = false;
        for (const auto& existing : s.calendarSync.sources) {
            if (existing.id == srcId) {
                exists = true;
                break;
            }
        }
        if (!exists) break;
        srcId = "cal-" + std::to_string(idx + static_cast<std::size_t>(attempt));
    }

    CalendarSourceItem src{};
    src.id = srcId;
    if (!name.empty()) {
        src.name = name;
    } else {
        std::string fallbackName = i18n::trFor(loc, "cc.calendar.default_name", "外部日历 #{index}");
        if (const auto pos = fallbackName.find("{index}"); pos != std::string::npos) {
            fallbackName.replace(pos, 7, std::to_string(idx));
        }
        src.name = std::move(fallbackName);
    }
    src.type = type;
    src.url = url;
    src.enabled = true;
    src.colorHex = (idx % 2 == 1) ? "#2563EB" : "#10B981";
    src.refreshIntervalMinutes = s.calendarSync.syncIntervalMinutes;
    if (type == "CalDav") {
        src.username = username;
        src.credentialRef = credential;
    }
    src.clamp();
    s.calendarSync.sources.push_back(src);

    // Clear all form fields and never retain plaintext credential in memory.
    state_.calendarSourceNameInput.clear();
    state_.calendarSourceUrlInput.clear();
    state_.calendarSourceUsernameInput.clear();
    state_.calendarSourceCredentialInput.clear();

    state_.setStatusBanner(i18n::trFor(loc, "cc.calendar.source_added", "已添加日历订阅源"),
                           StatusBannerSeverity::Info);
    emitExtensionCommand("addCalendarSource", src.toConfigJson());
    layoutDirty_ = true;
    return true;
}

bool Controller::focusSearch() {
    state_.focusedId = "input_settings_search";
    state_.focusVisible = true;
    if (!state_.searchInput.value.empty()) {
        state_.searchInput.selectAllText();
    } else {
        state_.searchInput.selectAll = false;
        state_.searchInput.cursorByte = 0;
    }
    layoutDirty_ = true;
    return true;
}

bool Controller::submitSearchJump() {
    const std::string loc = i18n::resolveLocale(state_.store.settings().language);
    const auto results = searchSettingsCatalog(state_.searchInput.value, loc, 1);
    if (results.empty()) return false;
    const PageId prevPage = state_.activePage;
    state_.activePage = results.front().page;
    if (state_.activePage != prevPage) {
        motion_.onPageChanged(prevPage, state_.activePage);
    }
    state_.islandSubTab = 0;
    state_.highlightedCardId = results.front().targetCardId;
    state_.scrollOffsetY = 0.0f;
    state_.searchInput.clear();
    state_.focusedId.clear();
    layoutDirty_ = true;
    if (!results.front().targetCardId.empty()) {
        const auto& tree = cachedLayout();
        if (const auto* card = tree.findById(results.front().targetCardId)) {
            if (card->scrollable && card->rect.y > tree.contentViewportRect.y + 24.0f) {
                state_.scrollOffsetY = std::max(0.0f, card->rect.y - tree.contentViewportRect.y - 16.0f);
                clampScroll(tree);
                applyScrollTranslation();
            }
        }
    }
    return true;
}

bool Controller::onKeyDown(KeyCode key, bool reverse) {
    if (key == KeyCode::SearchFocus) {
        return focusSearch();
    }
    if (auto* activeInput = resolveTextInput(state_.focusedId)) {
        if (key == KeyCode::Backspace) {
            if (activeInput->backspace()) {
                layoutDirty_ = true;
                return true;
            }
            return false;
        }
        if (key == KeyCode::Delete) {
            if (activeInput->deleteForward()) {
                layoutDirty_ = true;
                return true;
            }
            return false;
        }
        if (key == KeyCode::Left) {
            if (activeInput->moveLeft()) {
                layoutDirty_ = true;
                return true;
            }
            return false;
        }
        if (key == KeyCode::Right) {
            if (activeInput->moveRight()) {
                layoutDirty_ = true;
                return true;
            }
            return false;
        }
        if (key == KeyCode::Home) {
            if (activeInput->moveHome()) {
                layoutDirty_ = true;
                return true;
            }
            return false;
        }
        if (key == KeyCode::End) {
            if (activeInput->moveEnd()) {
                layoutDirty_ = true;
                return true;
            }
            return false;
        }
        if (key == KeyCode::SelectAll) {
            if (activeInput->selectAllText()) {
                layoutDirty_ = true;
                return true;
            }
            return false;
        }
        if (key == KeyCode::Escape) {
            if (state_.focusedId == "input_settings_search" && !activeInput->value.empty()) {
                activeInput->clear();
            } else {
                activeInput->selectAll = false;
            }
            state_.focusedId.clear();
            layoutDirty_ = true;
            return true;
        }
        if (key == KeyCode::Enter) {
            if (state_.focusedId == "input_settings_search") return submitSearchJump();
            if (state_.focusedId == "input_notif_custom_app") return submitCustomNotifApp();
            if (state_.focusedId == "input_quota_source_name" || state_.focusedId == "input_quota_source_endpoint" ||
                state_.focusedId == "input_quota_source_key") {
                return submitCustomQuotaSource();
            }
            if (state_.focusedId == "input_imap_server" || state_.focusedId == "input_imap_address" ||
                state_.focusedId == "input_imap_password") {
                return submitImapAccount();
            }
            if (state_.focusedId == "input_calendar_source_name" || state_.focusedId == "input_calendar_source_url" ||
                state_.focusedId == "input_calendar_source_username" ||
                state_.focusedId == "input_calendar_source_credential") {
                return submitCalendarSource();
            }
            return false;
        }
        if (key == KeyCode::Space) {
            if (activeInput->insertUtf8(" ")) {
                layoutDirty_ = true;
                return true;
            }
            return false;
        }
    }

    if (key == KeyCode::Escape && state_.confirmFactoryResetPending) {
        state_.confirmFactoryResetPending = false;
        const std::string loc = i18n::resolveLocale(state_.store.settings().language);
        state_.backupStatusMessage = i18n::trFor(loc, "cc.banner.reset_cancelled", "已取消恢复默认操作");
        layoutDirty_ = true;
        return true;
    }
    if (key == KeyCode::Escape && !state_.recordingHotkeyKey.empty()) {
        state_.recordingHotkeyKey.clear();
        state_.hotkeyConflictMessage.clear();
        layoutDirty_ = true;
        return true;
    }
    if (key == KeyCode::PageDown) return onWheel(160.0f);
    if (key == KeyCode::PageUp) return onWheel(-160.0f);

    const auto& tree = cachedLayout();
    std::vector<const LayoutItem*> focusable;
    for (const auto& item : tree.items) {
        if (item.interactive) focusable.push_back(&item);
    }
    if (focusable.empty()) return false;

    std::size_t currentIdx = 0;
    bool found = false;
    for (std::size_t i = 0; i < focusable.size(); ++i) {
        if (focusable[i]->id == state_.focusedId) {
            currentIdx = i;
            found = true;
            break;
        }
    }

    auto scrollFocusedIntoView = [&](const LayoutItem& target) {
        if (!target.scrollable) return;
        const float visibleH = (tree.contentViewportRect.h > 1.0f) ? tree.contentViewportRect.h : tree.viewportHeight;
        const float margin = std::min(20.0f, std::max(4.0f, (visibleH - target.rect.h) * 0.25f));
        const float viewTop = tree.contentViewportRect.y + margin;
        const float viewBottom = tree.contentViewportRect.bottom() - margin;
        const float prevScroll = state_.scrollOffsetY;
        if (target.rect.y < viewTop) {
            state_.scrollOffsetY += (target.rect.y - viewTop);
        } else if (target.rect.bottom() > viewBottom) {
            state_.scrollOffsetY += (target.rect.bottom() - viewBottom);
        }
        clampScroll(tree);
        if (std::abs(state_.scrollOffsetY - prevScroll) > 0.01f) {
            applyScrollTranslation();
        }
    };

    if ((key == KeyCode::Tab && !reverse) || key == KeyCode::Down) {
        currentIdx = found ? ((currentIdx + 1) % focusable.size()) : 0;
        const LayoutItem targetCopy = *focusable[currentIdx];
        state_.focusedId = targetCopy.id;
        state_.focusVisible = true;
        scrollFocusedIntoView(targetCopy);
        return true;
    }
    if ((key == KeyCode::Tab && reverse) || key == KeyCode::Up) {
        currentIdx = found ? ((currentIdx + focusable.size() - 1) % focusable.size()) : (focusable.size() - 1);
        const LayoutItem targetCopy = *focusable[currentIdx];
        state_.focusedId = targetCopy.id;
        state_.focusVisible = true;
        scrollFocusedIntoView(targetCopy);
        return true;
    }

    const LayoutItem currentCopy = *focusable[currentIdx];
    if (key == KeyCode::Left || key == KeyCode::Right) {
        state_.focusVisible = true;
        const float dir = (key == KeyCode::Right) ? 1.0f : -1.0f;
        if (currentCopy.kind == LayoutItemKind::ThickSlider) {
            const float step = std::max(1.0f, (currentCopy.maxValue - currentCopy.minValue) * 0.05f);
            const float norm = (std::clamp(currentCopy.value + dir * step, currentCopy.minValue, currentCopy.maxValue) -
                                currentCopy.minValue) /
                               std::max(1.0f, currentCopy.maxValue - currentCopy.minValue);
            const bool changed = updateSliderFromX(currentCopy, currentCopy.rect.x + norm * currentCopy.rect.w);
            if (changed) layoutDirty_ = true;
            return changed;
        }
        if (currentCopy.id == "theme_switcher") {
            const bool changed = activateItem(currentCopy, key == KeyCode::Right ? currentCopy.rect.right() - 2.0f
                                                                                 : currentCopy.rect.x + 2.0f);
            if (changed) layoutDirty_ = true;
            return changed;
        }
        if (currentCopy.kind == LayoutItemKind::SegmentedControl && !currentCopy.options.empty()) {
            const int count = static_cast<int>(currentCopy.options.size());
            const int cur = std::clamp(currentCopy.selectedIndex, 0, count - 1);
            const int next = (cur + static_cast<int>(dir) + count) % count;
            const float segW = currentCopy.rect.w / static_cast<float>(count);
            const bool changed =
                activateItem(currentCopy, currentCopy.rect.x + segW * (static_cast<float>(next) + 0.5f));
            if (changed) layoutDirty_ = true;
            return changed;
        }
        return false;
    }

    if (key == KeyCode::Enter || key == KeyCode::Space) {
        bool changed = false;
        const PageId prevPage = state_.activePage;
        if (currentCopy.id == "theme_switcher") {
            const bool toDark = (state_.themeMode == ThemeMode::Light);
            changed = activateItem(currentCopy, toDark ? currentCopy.rect.right() - 2.0f : currentCopy.rect.x + 2.0f);
        } else if (currentCopy.kind == LayoutItemKind::SegmentedControl && !currentCopy.options.empty()) {
            const int count = static_cast<int>(currentCopy.options.size());
            const int cur = std::clamp(currentCopy.selectedIndex, 0, count - 1);
            const int next = (cur + 1) % count;
            const float segW = currentCopy.rect.w / static_cast<float>(count);
            changed = activateItem(currentCopy, currentCopy.rect.x + segW * (static_cast<float>(next) + 0.5f));
        } else {
            changed = activateItem(currentCopy, currentCopy.rect.x + currentCopy.rect.w * 0.5f);
        }
        if (state_.activePage != prevPage) {
            motion_.onPageChanged(prevPage, state_.activePage);
        }
        if (changed) {
            layoutDirty_ = true;
            (void)cachedLayout();
        }
        return changed;
    }

    return false;
}

} // namespace dotisle::cc
