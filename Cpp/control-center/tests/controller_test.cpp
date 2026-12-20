#include "cc/controller.h"
#include "cc/i18n.h"
#include "cc/preview_svg.h"
#include "cc/render_cache.h"

#include "test_check.h"
#include <filesystem>
#include <iostream>
#include <vector>

namespace {

std::filesystem::path locateRepoLocalesDir() {
    namespace fs = std::filesystem;
    fs::path dir = fs::path(__FILE__).parent_path();
    for (int i = 0; i < 6 && !dir.empty(); ++i) {
        fs::path candidate = dir / "Assets" / "Locales";
        if (fs::exists(candidate / "zh-CN.json") && fs::exists(candidate / "en-US.json")) {
            return candidate;
        }
        dir = dir.parent_path();
    }
    return {};
}

bool containsCjk(std::string_view utf8) {
    for (std::size_t i = 0; i + 2 < utf8.size(); ++i) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
        const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
        if ((b0 & 0xF0u) == 0xE0u && (b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
            const unsigned int cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
            if ((cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

int main() {
    using namespace dotisle::cc;

    ControlCenterState state{};
    state.live.displays = {
        {"DISPLAY1", R"(\\.\DISPLAY1)", "主屏", true},
        {"DISPLAY2", R"(\\.\DISPLAY2)", "副屏", false},
    };
    std::vector<std::string> changedKeys;
    std::vector<std::string> actions;
    std::vector<std::string> widgetCommands;
    std::vector<std::string> extensionCommands;
    std::vector<std::string> systemCommands;

    Controller ctrl(
        state,
        ControllerCallbacks{
            .onSettingChanged = [&](std::string_view key, const JsonValue&) { changedKeys.emplace_back(key); },
            .onActionCommand = [&](std::string_view cmd) { actions.emplace_back(cmd); },
            .onWidgetCommand = [&](std::string_view cmd, const JsonValue&) { widgetCommands.emplace_back(cmd); },
            .onExtensionCommand = [&](std::string_view cmd, const JsonValue&) { extensionCommands.emplace_back(cmd); },
            .onSystemCommand = [&](std::string_view cmd, const JsonValue&) { systemCommands.emplace_back(cmd); },
        });

    auto clickCenter = [&](std::string_view id, float xFrac = 0.5f) {
        auto tree = ctrl.layout();
        const auto* item = tree.findById(id);
        CC_CHECK(item != nullptr);
        if (item->scrollable && (item->rect.y < 0.0f || item->rect.bottom() > state.viewportHeight)) {
            state.scrollOffsetY = std::max(0.0f, state.scrollOffsetY + item->rect.y - 80.0f);
            tree = ctrl.layout();
            item = tree.findById(id);
            CC_CHECK(item != nullptr);
        }
        const float cx = item->rect.x + item->rect.w * xFrac;
        const float cy = item->rect.y + item->rect.h * 0.5f;
        ctrl.onPointerMove(cx, cy);
        ctrl.onPointerDown(cx, cy);
        ctrl.onPointerUp(cx, cy);
    };

    // 1. Toggle theme switcher (click right half -> Dark)
    ctrl.setViewport(1200.0f, 1600.0f);
    CC_CHECK(state.themeMode == ThemeMode::Light);
    clickCenter("theme_switcher", 0.78f);
    CC_CHECK(state.themeMode == ThemeMode::Dark);
    CC_CHECK(state.store.settings().settingsTheme == "Dark");

    // 2. Toggle hero expand action
    CC_CHECK(!state.live.expanded);
    clickCenter("hero_toggle_expand");
    CC_CHECK(state.live.expanded);
    CC_CHECK(!actions.empty() && actions.back() == "expand");

    // 3. Toggle quick tile AlwaysOnTop
    CC_CHECK(state.store.settings().alwaysOnTop);
    clickCenter("tile_always_on_top");
    CC_CHECK(!state.store.settings().alwaysOnTop);

    // 4. Drag thick slider for IslandOpacity to 50% of track
    {
        const auto tree = ctrl.layout();
        const auto* sl = tree.findById("slider_opacity");
        CC_CHECK(sl != nullptr);
        const float cy = sl->rect.y + sl->rect.h * 0.5f;
        ctrl.onPointerDown(sl->rect.x + sl->rect.w * 0.5f, cy);
        ctrl.onPointerMove(sl->rect.x + sl->rect.w * 0.5f, cy);
        ctrl.onPointerUp(sl->rect.x + sl->rect.w * 0.5f, cy);
        CC_CHECK(state.store.settings().islandOpacity == 65);
    }

    // 5. Island page: dock & material selector (already on PageId::Island, subTab 0)
    clickCenter("nav_island");
    CC_CHECK(state.activePage == PageId::Island);
    clickCenter("seg_dock_mode", 0.5f); // Middle option = Side
    CC_CHECK(state.store.settings().dockMode == "Side");
    clickCenter("mat_light");
    CC_CHECK(state.store.settings().islandMaterial == "LightField");

    // 6. Scroll wheel clamping on shorter viewport
    ctrl.setViewport(1200.0f, 600.0f);
    CC_CHECK(ctrl.onWheel(120.0f));
    CC_CHECK(state.scrollOffsetY > 0.0f);
    ctrl.onWheel(-9999.0f);
    CC_CHECK(state.scrollOffsetY == 0.0f);

    // 7. Keyboard navigation
    CC_CHECK(ctrl.onKeyDown(KeyCode::Tab));
    CC_CHECK(!state.focusedId.empty());

    // 8. Desktop Widgets page: category filter, add, edit, visibility, lock, remove, 16-cap
    ctrl.setViewport(1200.0f, 1600.0f);
    clickCenter("nav_widgets");
    CC_CHECK(state.activePage == PageId::Widgets);
    CC_CHECK(state.store.settings().desktopWidgets.empty());

    // Switch category to Music & Desktop and add a music widget
    clickCenter("cat_music");
    CC_CHECK(state.widgetCategory == WidgetCategory::MusicDesktop);
    clickCenter("wgallery_add_music");
    CC_CHECK(state.store.settings().desktopWidgets.size() == 1);
    CC_CHECK(!state.selectedWidgetId.empty());
    CC_CHECK(!widgetCommands.empty() && widgetCommands.back() == "widgetAdd");
    const std::string firstWidgetId = state.selectedWidgetId;

    // Switch back to All and add a clock widget
    clickCenter("cat_all");
    CC_CHECK(state.widgetCategory == WidgetCategory::All);
    clickCenter("wgallery_add_clock");
    CC_CHECK(state.store.settings().desktopWidgets.size() == 2);
    const std::string secondWidgetId = state.selectedWidgetId;
    CC_CHECK(secondWidgetId != firstWidgetId);

    // Edit selected widget parameters
    clickCenter("seg_widget_size", 0.85f); // Large
    CC_CHECK(state.store.settings().desktopWidgets[1].size == "large");
    CC_CHECK(widgetCommands.back() == "widgetUpdate");

    clickCenter("seg_widget_material", 0.375f); // solidLight (index 1 of 4)
    CC_CHECK(state.store.settings().desktopWidgets[1].material == "solidLight");
    CC_CHECK(widgetCommands.back() == "widgetUpdate");

    clickCenter("seg_widget_material", 0.625f); // couiLight (index 2 of 4)
    CC_CHECK(state.store.settings().desktopWidgets[1].material == "couiLight");
    CC_CHECK(widgetCommands.back() == "widgetUpdate");

    clickCenter("seg_widget_material", 0.875f); // couiDark (index 3 of 4)
    CC_CHECK(state.store.settings().desktopWidgets[1].material == "couiDark");
    CC_CHECK(widgetCommands.back() == "widgetUpdate");

    clickCenter("seg_widget_display", 0.75f); // DISPLAY2
    CC_CHECK(state.store.settings().desktopWidgets[1].displayId == "DISPLAY2" ||
             state.store.settings().desktopWidgets[1].displayId == R"(\\.\DISPLAY2)");

    clickCenter("seg_widget_anchor", 0.375f); // 右上 (index 1 of 4)
    CC_CHECK(state.store.settings().desktopWidgets[1].x > 1000);
    CC_CHECK(state.store.settings().desktopWidgets[1].y == 28);

    clickCenter("sw_widget_locked");
    CC_CHECK(state.store.settings().desktopWidgets[1].locked);

    // Drag opacity slider to 50%
    {
        const auto tree = ctrl.layout();
        const auto* sl = tree.findById("slider_widget_opacity");
        CC_CHECK(sl != nullptr);
        const float cy = sl->rect.y + sl->rect.h * 0.5f;
        ctrl.onPointerDown(sl->rect.x + sl->rect.w * 0.5f, cy);
        ctrl.onPointerMove(sl->rect.x + sl->rect.w * 0.5f, cy);
        ctrl.onPointerUp(sl->rect.x + sl->rect.w * 0.5f, cy);
        CC_CHECK(state.store.settings().desktopWidgets[1].opacity > 0.45 &&
                 state.store.settings().desktopWidgets[1].opacity < 0.60);
    }

    // Toggle individual visibility & hide/show all
    clickCenter("wcard_vis_" + firstWidgetId);
    CC_CHECK(state.store.settings().desktopWidgets[0].hidden);

    clickCenter("btn_widgets_toggle_all");
    CC_CHECK(state.store.settings().desktopWidgets[0].hidden);
    CC_CHECK(state.store.settings().desktopWidgets[1].hidden);

    clickCenter("btn_widgets_toggle_all");
    CC_CHECK(!state.store.settings().desktopWidgets[0].hidden);
    CC_CHECK(!state.store.settings().desktopWidgets[1].hidden);

    // Remove second widget
    clickCenter("wcard_rm_" + secondWidgetId);
    CC_CHECK(state.store.settings().desktopWidgets.size() == 1);
    CC_CHECK(widgetCommands.back() == "widgetRemove");
    CC_CHECK(state.selectedWidgetId == firstWidgetId);

    // Enforce 16-widget cap
    for (int i = 0; i < 18; ++i) {
        clickCenter("wgallery_add_clock");
    }
    CC_CHECK(state.store.settings().desktopWidgets.size() == kMaxDesktopWidgets);

    // 9. Appearance & Themes cards on unified Island page + Music & Lyrics typography
    ctrl.setViewport(1200.0f, 1600.0f);
    clickCenter("nav_island");
    CC_CHECK(state.activePage == PageId::Island);

    // Switch theme to Light via seg_settings_theme (left third)
    clickCenter("seg_settings_theme", 0.16f);
    CC_CHECK(state.themeMode == ThemeMode::Light);
    CC_CHECK(state.store.settings().settingsTheme == "Light");

    // Click Emerald swatch -> updates seed color, custom color, and switches color source to Custom
    clickCenter("swatch_emerald");
    CC_CHECK(state.store.settings().islandDynamicSeedColor == "#10B981");
    CC_CHECK(state.store.settings().controlCenterCustomColor == "#10B981");
    CC_CHECK(state.store.settings().islandColorSource == "Custom");

    // Drag frost slider to 50% -> AcrylicCardFrost == 50
    {
        const auto tree = ctrl.layout();
        const auto* sl = tree.findById("slider_card_frost");
        CC_CHECK(sl != nullptr);
        const float cy = sl->rect.y + sl->rect.h * 0.5f;
        ctrl.onPointerDown(sl->rect.x + sl->rect.w * 0.5f, cy);
        ctrl.onPointerUp(sl->rect.x + sl->rect.w * 0.5f, cy);
        CC_CHECK(state.store.settings().acrylicCardFrost == 50);
    }

    // Drag expanded radius slider to 50% (8..48 -> 28)
    {
        const auto tree = ctrl.layout();
        const auto* sl = tree.findById("slider_expanded_radius");
        CC_CHECK(sl != nullptr);
        const float cy = sl->rect.y + sl->rect.h * 0.5f;
        ctrl.onPointerDown(sl->rect.x + sl->rect.w * 0.5f, cy);
        ctrl.onPointerUp(sl->rect.x + sl->rect.w * 0.5f, cy);
        CC_CHECK(state.store.settings().expandedCornerRadius == 28);
        CC_CHECK(!changedKeys.empty() && changedKeys.back() == "MotionRadius");
    }

    // Toggle music glow + high contrast and reset colors
    clickCenter("sw_music_glow");
    CC_CHECK(state.store.settings().musicGlowEnabled);
    clickCenter("sw_high_contrast");
    CC_CHECK(state.store.settings().dynamicColorHighContrast);

    // Reset colors emits resetSettingsColors and restores default seed
    clickCenter("appearance_reset_colors");
    CC_CHECK(state.store.settings().islandColorSource == "Content");
    CC_CHECK(state.store.settings().islandDynamicSeedColor == "#A9E6CD");
    CC_CHECK(!actions.empty() && actions.back() == "resetSettingsColors");

    // Select font preset Space Mono & test media transport on Music & Lyrics page
    clickCenter("nav_music_lyrics");
    CC_CHECK(state.activePage == PageId::MusicLyrics);
    clickCenter("font_mono");
    CC_CHECK(state.store.settings().islandFontFamily == "Space Mono");
    clickCenter("btn_music_play_pause");
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "media");

    // 10. Notifications & Devices, AI Quota, and Health Reminders interactions
    ctrl.setViewport(1200.0f, 3400.0f);
    state.live.unreadNotificationCount = 2;
    state.live.notificationHistory = {
        NotificationHistoryItem{.id = "msg-1",
                                .kind = "notice",
                                .appId = "",
                                .sourceId = "",
                                .appName = "Feishu",
                                .title = "设计评审",
                                .body = "15:00 开始",
                                .date = "2026-12-18",
                                .clock = "14:50",
                                .todoId = "",
                                .unread = true},
        NotificationHistoryItem{.id = "msg-2",
                                .kind = "todo",
                                .appId = "",
                                .sourceId = "",
                                .appName = "DotIsle",
                                .title = "版本校验",
                                .body = "检查单测",
                                .date = "2026-12-18",
                                .clock = "13:10",
                                .todoId = "",
                                .unread = true},
    };
    clickCenter("nav_notifications_devices");
    CC_CHECK(state.activePage == PageId::NotificationsDevices);

    // Toggle Do-Not-Disturb button
    CC_CHECK(!state.store.settings().pauseNotifications);
    clickCenter("btn_int_dnd");
    CC_CHECK(state.store.settings().pauseNotifications);
    CC_CHECK(!changedKeys.empty() && changedKeys.back() == "PauseNotifications");

    // Drag notification history retention slider to 50%
    {
        const auto tree = ctrl.layout();
        const auto* sl = tree.findById("slider_notif_days");
        CC_CHECK(sl != nullptr);
        const float cy = sl->rect.y + sl->rect.h * 0.5f;
        ctrl.onPointerDown(sl->rect.x + sl->rect.w * 0.5f, cy);
        ctrl.onPointerUp(sl->rect.x + sl->rect.w * 0.5f, cy);
        CC_CHECK(state.store.settings().notificationHistoryDays >= 14 &&
                 state.store.settings().notificationHistoryDays <= 17);
        CC_CHECK(!changedKeys.empty() && changedKeys.back() == "NotificationHistoryDays");
    }

    // Toggle Feishu app filter chip in whitelist
    const std::size_t beforeAllowed = state.store.settings().notificationAllowedApps.size();
    clickCenter("app_chip_Feishu");
    CC_CHECK(state.store.settings().notificationAllowedApps.size() == beforeAllowed + 1);
    CC_CHECK(!changedKeys.empty() && changedKeys.back() == "NotificationAllowedApps");

    // Inbox single-item mark read
    clickCenter("inbox_read_msg-1");
    CC_CHECK(!state.live.notificationHistory[0].unread);
    CC_CHECK(state.live.unreadNotificationCount == 1);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "historyMarkRead");

    // Inbox single-item dismiss
    clickCenter("inbox_dismiss_msg-1");
    CC_CHECK(state.live.notificationHistory.size() == 1);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "historyDismiss");

    // Inbox mark all read & clear
    clickCenter("btn_inbox_mark_all");
    CC_CHECK(state.live.unreadNotificationCount == 0);
    CC_CHECK(!actions.empty() && actions.back() == "historyMarkAllRead");

    clickCenter("btn_inbox_clear");
    CC_CHECK(state.live.notificationHistory.empty());
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "historyClear");

    // 10b. Health Reminders page: hydration +250mL button
    clickCenter("nav_health_reminders");
    CC_CHECK(state.activePage == PageId::HealthReminders);
    const int prevDrank = state.live.hydrationDrankMl;
    clickCenter("btn_hydration_drink");
    CC_CHECK(state.live.hydrationDrankMl > prevDrank);
    CC_CHECK(!actions.empty() && actions.back() == "hydrationRecord");

    // 10c. Focus & Clipboard page: Pomodoro timer start/pause/reset
    clickCenter("nav_focus_clipboard");
    CC_CHECK(state.activePage == PageId::FocusClipboard);
    clickCenter("btn_focus_start_pause");
    CC_CHECK(!extensionCommands.empty() &&
             (extensionCommands.back() == "timerCreate" || extensionCommands.back() == "timerAction"));

    // 11. AI Quota & Live AI Session Monitor (2A/2B) controls on AI Quota page
    clickCenter("nav_ai_quota");
    CC_CHECK(state.activePage == PageId::AiQuota);
    const bool prevQuota = state.store.settings().aiQuotaMonitor.enabled;
    clickCenter("sw_quota_enabled");
    CC_CHECK(state.store.settings().aiQuotaMonitor.enabled != prevQuota);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "aiQuotaConfigure");
    state.live.aiSessions = {
        AiSessionItem{.id = "sess-1",
                      .source = "claude-code",
                      .provider = "claude",
                      .model = "claude-sonnet-4-5",
                      .workspace = "DotIsle",
                      .title = "实现 AI 会话追踪",
                      .stage = "等待审批",
                      .status = "awaiting_approval",
                      .elapsedSec = 95,
                      .progress = 64,
                      .inputTokens = 12000,
                      .outputTokens = 3000,
                      .quotaRemainingPct = 42,
                      .quotaDetail = "5h 剩余 42%",
                      .acknowledged = false,
                      .pid = 4242,
                      .hwnd = 0,
                      .approvalId = "ap-1",
                      .approvalPrompt = "允许执行测试？",
                      .approvalCommand = "ctest --output-on-failure",
                      .workingDir = "D:\\Projects\\DotIsle"},
        AiSessionItem{.id = "sess-2",
                      .source = "codex",
                      .provider = "codex",
                      .model = "o3-mini",
                      .workspace = "DotIsle",
                      .title = "数据库迁移",
                      .stage = "等待审批",
                      .status = "awaiting_approval",
                      .elapsedSec = 40,
                      .progress = 20,
                      .inputTokens = 3000,
                      .outputTokens = 1000,
                      .quotaRemainingPct = 80,
                      .quotaDetail = "",
                      .acknowledged = false,
                      .pid = 5353,
                      .hwnd = 0,
                      .approvalId = "ap-2",
                      .approvalPrompt = "允许执行迁移？",
                      .approvalCommand = "migrate up",
                      .workingDir = "D:\\Projects\\DotIsle"},
    };
    state.live.aiSessionActiveCount = 2;
    state.live.aiSessionApprovalCount = 2;
    state.live.aiSessionUnreadCount = 2;
    state.live.aiSessionTotalTokens = 19000;

    const bool prevSessEnabled = state.store.settings().aiSessionMonitor.enabled;
    clickCenter("sw_ai_session_enabled");
    CC_CHECK(state.store.settings().aiSessionMonitor.enabled != prevSessEnabled);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "aiSessionConfigure");

    const bool prevClaudeSrc = state.store.settings().aiSessionMonitor.claudeCode;
    clickCenter("ai_session_src_claude");
    CC_CHECK(state.store.settings().aiSessionMonitor.claudeCode != prevClaudeSrc);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "aiSessionConfigure");

    clickCenter("btn_ai_session_refresh");
    CC_CHECK(!actions.empty() && actions.back() == "aiSessionRefresh");

    clickCenter("ai_session_row_sess-1");
    CC_CHECK(state.live.aiSessions[0].acknowledged);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "aiSessionAck");

    clickCenter("btn_ai_session_focus_sess-1");
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "aiSessionFocusWindow");

    clickCenter("btn_ai_session_approve_sess-1");
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "aiSessionApprovalDecision");
    CC_CHECK(state.live.aiSessions[0].status == "running");
    CC_CHECK(state.live.aiSessions[0].approvalId.empty());
    CC_CHECK(state.live.aiSessionApprovalCount == 1);

    clickCenter("btn_ai_session_reject_sess-2");
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "aiSessionApprovalDecision");
    CC_CHECK(state.live.aiSessions[1].status == "failed");
    CC_CHECK(state.live.aiSessions[1].approvalId.empty());
    CC_CHECK(state.live.aiSessionApprovalCount == 0);

    clickCenter("btn_ai_session_ack_all");
    CC_CHECK(state.live.aiSessionUnreadCount == 0);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "aiSessionAck");

    // 11b. IM Message Aggregator controls on Notifications & Devices page (Section 5)
    clickCenter("nav_notifications_devices");
    CC_CHECK(state.activePage == PageId::NotificationsDevices);
    ctrl.setViewport(1200.0f, 3400.0f);
    state.live.imTotalUnread = 5;
    state.live.imWechatUnread = 3;
    state.live.imDiscordUnread = 2;
    state.live.imConversations = {
        ImConversationItem{.id = "wechat:alice",
                           .source = "wechat",
                           .sourceLabel = "微信",
                           .conversation = "Alice",
                           .preview = "下午三点开会",
                           .displayPreview = "下午三点开会",
                           .unreadCount = 3,
                           .burstMergedCount = 1,
                           .latestTimestampSec = 1700009100,
                           .pid = 0,
                           .hwnd = 0},
        ImConversationItem{.id = "discord:dev",
                           .source = "discord",
                           .sourceLabel = "Discord",
                           .conversation = "#general",
                           .preview = "PR merged",
                           .displayPreview = "PR merged",
                           .unreadCount = 2,
                           .burstMergedCount = 0,
                           .latestTimestampSec = 1700009050,
                           .pid = 0,
                           .hwnd = 0},
    };

    const bool prevImEnabled = state.store.settings().imAggregator.enabled;
    clickCenter("sw_im_agg_enabled");
    CC_CHECK(state.store.settings().imAggregator.enabled != prevImEnabled);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorConfigure");

    const bool prevImQq = state.store.settings().imAggregator.qq;
    clickCenter("im_agg_src_qq");
    CC_CHECK(state.store.settings().imAggregator.qq != prevImQq);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorConfigure");

    const bool prevImPrivacy = state.store.settings().imAggregator.privacyMode;
    clickCenter("sw_im_agg_privacy");
    CC_CHECK(state.store.settings().imAggregator.privacyMode != prevImPrivacy);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorConfigure");

    const bool prevDingTalk = state.store.settings().imAggregator.dingTalkEnabled;
    clickCenter("im_agg_src_dingtalk");
    CC_CHECK(state.store.settings().imAggregator.dingTalkEnabled != prevDingTalk);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorConfigure");

    const bool prevFeishu = state.store.settings().imAggregator.feishuEnabled;
    clickCenter("im_agg_src_feishu");
    CC_CHECK(state.store.settings().imAggregator.feishuEnabled != prevFeishu);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorConfigure");

    const bool prevUiaBody = state.store.settings().imAggregator.uiaBodyCapture;
    clickCenter("sw_im_agg_uia_body");
    CC_CHECK(state.store.settings().imAggregator.uiaBodyCapture != prevUiaBody);
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorConfigure");

    {
        const auto tree = ctrl.layout();
        const auto* sl = tree.findById("slider_im_agg_merge_window");
        CC_CHECK(sl != nullptr);
        const float cy = sl->rect.y + sl->rect.h * 0.5f;
        ctrl.onPointerDown(sl->rect.x + sl->rect.w * 0.5f, cy);
        ctrl.onPointerUp(sl->rect.x + sl->rect.w * 0.5f, cy);
        CC_CHECK(state.store.settings().imAggregator.mergeWindowSeconds >= 27 &&
                 state.store.settings().imAggregator.mergeWindowSeconds <= 33);
        CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorConfigure");
    }

    clickCenter("btn_im_agg_focus_wechat:alice");
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorFocusWindow");

    clickCenter("btn_im_agg_read_wechat:alice");
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorMarkRead");
    CC_CHECK(state.live.imConversations[0].unreadCount == 0);
    CC_CHECK(state.live.imTotalUnread == 2);

    clickCenter("btn_im_agg_mark_all_read");
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorMarkAllRead");
    CC_CHECK(state.live.imTotalUnread == 0);

    clickCenter("btn_im_agg_clear_read");
    CC_CHECK(!extensionCommands.empty() && extensionCommands.back() == "imAggregatorClearRead");
    CC_CHECK(state.live.imConversations.empty());

    // 12. Phase 5 (System, Hotkeys, Updates & Diagnostics) interactions
    ctrl.setViewport(1200.0f, 1660.0f);
    clickCenter("nav_system");
    CC_CHECK(state.activePage == PageId::System);

    // Toggle AutoStart -> emits AutoStart setting
    CC_CHECK(!state.store.settings().autoStart);
    clickCenter("sw_sys_autostart");
    CC_CHECK(state.store.settings().autoStart);
    CC_CHECK(!changedKeys.empty() && changedKeys.back() == "AutoStart");

    // Toggle ReduceMotionEnabled & AlertAutoDismissEnabled
    clickCenter("sw_sys_reduce_motion");
    CC_CHECK(state.store.settings().reduceMotion);
    CC_CHECK(!changedKeys.empty() && changedKeys.back() == "ReduceMotionEnabled");

    clickCenter("sw_sys_alert_autodismiss");
    CC_CHECK(!state.store.settings().alertAutoDismissEnabled);
    CC_CHECK(!changedKeys.empty() && changedKeys.back() == "AlertAutoDismissEnabled");

    // Change ControlCenterStartPage chip selector (9 active pages)
    clickCenter("chip_start_page_music_lyrics");
    CC_CHECK(state.store.settings().controlCenterStartPage == "music_lyrics");
    CC_CHECK(!changedKeys.empty() && changedKeys.back() == "ControlCenterStartPage");
    clickCenter("chip_start_page_ai_quota");
    CC_CHECK(state.store.settings().controlCenterStartPage == "ai_quota");
    CC_CHECK(!changedKeys.empty() && changedKeys.back() == "ControlCenterStartPage");

    // Hero actions: Check Update, Open Data Dir, Reload Island
    clickCenter("btn_sys_check_update");
    CC_CHECK(state.live.softwareUpdate.phase == "checking");
    CC_CHECK(!systemCommands.empty() && systemCommands.back() == "updateCheck");

    // While checking, update channel is locked (clicking it should not change channel)
    const std::string prevChannel = state.store.settings().updateChannel;
    clickCenter("seg_sys_update_channel", 0.78f);
    CC_CHECK(state.store.settings().updateChannel == prevChannel);

    // Return update phase to idle, then switch update channel to beta & source to github
    state.live.softwareUpdate.phase = "idle";
    clickCenter("seg_sys_update_channel", 0.78f);
    CC_CHECK(state.store.settings().updateChannel == "beta");
    CC_CHECK(!systemCommands.empty() && systemCommands.back() == "updateChannel");

    clickCenter("seg_sys_update_source", 0.78f);
    CC_CHECK(state.store.settings().updateSource == "github");
    CC_CHECK(!systemCommands.empty() && systemCommands.back() == "updateSource");

    clickCenter("btn_sys_open_data");
    CC_CHECK(!actions.empty() && actions.back() == "openDataDir");

    clickCenter("btn_sys_reload_island");
    CC_CHECK(!systemCommands.empty() && systemCommands.back() == "synchronize");

    // Diagnostics & Maintenance buttons
    clickCenter("btn_sys_collect_logs");
    CC_CHECK(!systemCommands.empty() && systemCommands.back() == "collectLogs");
    clickCenter("btn_sys_reset_appearance");
    CC_CHECK(!systemCommands.empty() && systemCommands.back() == "resetAppearance");
    clickCenter("btn_sys_reset_colors");
    CC_CHECK(!systemCommands.empty() && systemCommands.back() == "resetSettingsColors");

    // Hotkey recording, valid capture, conflict rejection, Escape cancel, clear, and reset defaults
    clickCenter("hk_row_QuickReminderHotkey", 0.30f);
    CC_CHECK(state.recordingHotkeyKey == "QuickReminderHotkey");

    // Attempt to assign conflicting combo (ClipboardHotkey is "Ctrl+Shift+V")
    CC_CHECK(ctrl.onHotkeyCaptured("Ctrl+Shift+V"));
    CC_CHECK(!state.hotkeyConflictMessage.empty());
    CC_CHECK(state.store.settings().hotkeys.quickReminder.empty());

    // Capture a valid non-conflicting combo
    CC_CHECK(ctrl.onHotkeyCaptured("ctrl+alt+n"));
    CC_CHECK(state.recordingHotkeyKey.empty());
    CC_CHECK(state.hotkeyConflictMessage.empty());
    CC_CHECK(state.store.settings().hotkeys.quickReminder == "Ctrl+Alt+N");
    CC_CHECK(!changedKeys.empty() && changedKeys.back() == "QuickReminderHotkey");

    // Start recording and cancel via Escape
    clickCenter("hk_row_IslandExpandHotkey", 0.30f);
    CC_CHECK(state.recordingHotkeyKey == "IslandExpandHotkey");
    CC_CHECK(ctrl.onKeyDown(KeyCode::Escape));
    CC_CHECK(state.recordingHotkeyKey.empty());

    // Clear QuickReminderHotkey via inline trash button
    clickCenter("hk_clr_QuickReminderHotkey");
    CC_CHECK(state.store.settings().hotkeys.quickReminder.empty());

    // Reset all hotkeys to defaults
    clickCenter("btn_sys_hotkeys_reset");
    CC_CHECK(state.store.settings().hotkeys.clipboard == "Ctrl+Shift+V");
    CC_CHECK(state.store.settings().hotkeys.quickReminder.empty());

    // 12. Performance regression: hover pointer-move reuses cached Yoga layout without recomputing,
    // and rapid hue slider dragging coalesces setting emissions until throttle window / pointer release.
    {
        clickCenter("nav_island");
        state.islandSubTab = 1;
        ctrl.markLayoutDirty();
        CC_CHECK(state.activePage == PageId::Island);
        ctrl.setViewport(1200.0f, 1600.0f);
        const auto& cachedBefore = ctrl.cachedLayout();
        const auto buildsBeforeHover = ctrl.layoutBuildCount();

        // Repeated hover moves + simulated redraws (cachedLayout + cachedTheme) must NOT rebuild layout.
        for (int i = 0; i < 20; ++i) {
            ctrl.onPointerMove(120.0f + static_cast<float>(i * 15), 220.0f + static_cast<float>(i * 10));
            const auto& redrawTree = ctrl.cachedLayout();
            const auto& redrawTheme = ctrl.cachedTheme();
            (void)redrawTheme;
            CC_CHECK(&redrawTree == &cachedBefore);
        }
        CC_CHECK(ctrl.layoutBuildCount() == buildsBeforeHover);

        // No-op setViewport with identical dimensions must NOT trigger a rebuild.
        ctrl.setViewport(1200.0f, 1600.0f);
        (void)ctrl.cachedLayout();
        CC_CHECK(ctrl.layoutBuildCount() == buildsBeforeHover);

        // Viewport resize immediately invalidates and rebuilds layout.
        ctrl.setViewport(1024.0f, 768.0f);
        (void)ctrl.cachedLayout();
        const auto buildsAfterResize = ctrl.layoutBuildCount();
        CC_CHECK(buildsAfterResize > buildsBeforeHover);

        // Direct state signature change (e.g. activePage switched externally) also triggers rebuild.
        state.activePage = PageId::FocusClipboard;
        (void)ctrl.cachedLayout();
        const auto buildsAfterPageSwitch = ctrl.layoutBuildCount();
        CC_CHECK(buildsAfterPageSwitch == buildsAfterResize + 1);

        // Restore Island Appearance sub-tab and viewport for slider drag test.
        clickCenter("nav_island");
        state.islandSubTab = 1;
        ctrl.markLayoutDirty();
        ctrl.setViewport(1200.0f, 1600.0f);
        CC_CHECK(state.activePage == PageId::Island);

        // Rapid slider drag on slider_accent_hue coalesces 3-key updates during drag and flushes final values on up.
        const auto* hueSliderInit = ctrl.cachedLayout().findById("slider_accent_hue");
        CC_CHECK(hueSliderInit != nullptr);
        state.scrollOffsetY = std::max(0.0f, state.scrollOffsetY + hueSliderInit->rect.y - 80.0f);
        const auto* hueSlider = ctrl.cachedLayout().findById("slider_accent_hue");
        CC_CHECK(hueSlider != nullptr);
        const Rect hueRect = hueSlider->rect;
        const float cy = hueRect.y + hueRect.h * 0.5f;
        ctrl.setSliderDragThrottleMs(500);
        const std::size_t keysBeforeDrag = changedKeys.size();
        ctrl.onPointerDown(hueRect.x + hueRect.w * 0.10f, cy);
        for (int step = 1; step <= 10; ++step) {
            const float frac = 0.10f + 0.08f * static_cast<float>(step);
            ctrl.onPointerMove(hueRect.x + hueRect.w * frac, cy);
        }
        // Within the 500ms throttle window, rapid drag moves do not spam synchronous IPC callbacks.
        CC_CHECK(changedKeys.size() == keysBeforeDrag);
        // Pointer release immediately flushes the coalesced final 3 keys.
        ctrl.onPointerUp(hueRect.x + hueRect.w * 0.90f, cy);
        CC_CHECK(changedKeys.size() == keysBeforeDrag + 3);
    }

    // 13. WCAG 2.2 keyboard accessibility: Ctrl+K search focus, nav_footer reconnect,
    //     Tab / Shift+Tab wrap-around, auto scroll-into-view, SegmentedControl cycling, HighContrast / TextScaleFactor
    {
        clickCenter("nav_island");
        state.islandSubTab = 0;
        ctrl.markLayoutDirty();
        CC_CHECK(state.activePage == PageId::Island);

        // Ctrl+K focuses search input
        CC_CHECK(ctrl.onKeyDown(KeyCode::SearchFocus));
        CC_CHECK(ctrl.isTextInputFocused());
        CC_CHECK(state.focusedId == "input_settings_search");
        CC_CHECK(ctrl.onKeyDown(KeyCode::Escape));

        // Clicking bottom connection status pill triggers reconnect action
        clickCenter("nav_footer");
        CC_CHECK(!actions.empty() && actions.back() == "reconnect");

        ctrl.setViewport(1200.0f, 420.0f);
        state.scrollOffsetY = 0.0f;
        state.focusedId.clear();
        ctrl.markLayoutDirty();

        // Collect all focusable item IDs on Island page
        const auto initialTree = ctrl.cachedLayout();
        std::vector<std::string> focusIds;
        for (const auto& item : initialTree.items) {
            if (item.interactive) focusIds.push_back(item.id);
        }
        CC_CHECK(focusIds.size() >= 6);

        // First Tab focuses the first interactive item
        CC_CHECK(ctrl.onKeyDown(KeyCode::Tab, false));
        CC_CHECK(state.focusedId == focusIds.front());

        // Shift+Tab from first item wraps around to the last interactive item and scrolls it into view
        CC_CHECK(ctrl.onKeyDown(KeyCode::Tab, true));
        CC_CHECK(state.focusedId == focusIds.back());
        CC_CHECK(state.scrollOffsetY > 0.0f);
        {
            const auto& scrolledTree = ctrl.cachedLayout();
            const auto* focused = scrolledTree.findById(state.focusedId);
            CC_CHECK(focused != nullptr);
            if (focused->scrollable) {
                CC_CHECK(focused->rect.y >= scrolledTree.contentViewportRect.y - 0.5f);
                CC_CHECK(focused->rect.bottom() <= scrolledTree.contentViewportRect.bottom() + 0.5f);
            }
        }

        // Shift+Tab again moves backward to penultimate item
        CC_CHECK(ctrl.onKeyDown(KeyCode::Tab, true));
        CC_CHECK(state.focusedId == focusIds[focusIds.size() - 2]);

        // Tab forward returns to last item, then wraps back to first item
        CC_CHECK(ctrl.onKeyDown(KeyCode::Tab, false));
        CC_CHECK(state.focusedId == focusIds.back());
        CC_CHECK(ctrl.onKeyDown(KeyCode::Tab, false));
        CC_CHECK(state.focusedId == focusIds.front());

        // Focus seg_dock_mode (3 options: Top -> Side -> Taskbar) and cycle with Enter / Space / Right / Left
        state.store.settings().dockMode = "Top";
        state.focusedId = "seg_dock_mode";
        ctrl.markLayoutDirty();
        (void)ctrl.cachedLayout();

        CC_CHECK(ctrl.onKeyDown(KeyCode::Enter));
        CC_CHECK(state.store.settings().dockMode == "Side");

        CC_CHECK(ctrl.onKeyDown(KeyCode::Space));
        CC_CHECK(state.store.settings().dockMode == "Taskbar");

        // Wrap-around from last option back to first via Enter
        CC_CHECK(ctrl.onKeyDown(KeyCode::Enter));
        CC_CHECK(state.store.settings().dockMode == "Top");

        // Left arrow wraps backward from Top -> Taskbar
        CC_CHECK(ctrl.onKeyDown(KeyCode::Left));
        CC_CHECK(state.store.settings().dockMode == "Taskbar");

        // Right arrow wraps forward from Taskbar -> Top
        CC_CHECK(ctrl.onKeyDown(KeyCode::Right));
        CC_CHECK(state.store.settings().dockMode == "Top");

        // HighContrast & TextScaleFactor clamp and invalidate cached theme/layout
        CC_CHECK(ctrl.setHighContrast(true));
        CC_CHECK(ctrl.cachedTheme().highContrast);
        CC_CHECK(!ctrl.setHighContrast(true)); // no-op

        const float heightAt1x = ctrl.cachedLayout().contentTotalHeight;
        CC_CHECK(ctrl.setTextScaleFactor(2.5f)); // clamped to 2.0f
        CC_CHECK(state.textScaleFactor == 2.0f);
        CC_CHECK(ctrl.cachedLayout().contentTotalHeight > heightAt1x * 1.4f);

        // Narrow viewport (360px) accepted without 640px clamp
        ctrl.setViewport(360.0f, 640.0f);
        CC_CHECK(std::abs(state.viewportWidth - 360.0f) < 0.5f);
        CC_CHECK(std::abs(ctrl.cachedLayout().viewportWidth - 360.0f) < 0.5f);
    }

    // 14. Global status banner recovery actions (launchIsland, renderRetry, dismiss)
    {
        ctrl.setTextScaleFactor(1.0f);
        ctrl.setHighContrast(false);
        ctrl.setViewport(1200.0f, 820.0f);
        state.activePage = PageId::Island;
        state.scrollOffsetY = 0.0f;

        // Offline -> clicking btn_global_launch_island emits launchIsland
        state.live.connected = false;
        state.live.renderHealth.tripped = false;
        state.systemStatusBanner.clear();
        ctrl.markLayoutDirty();
        clickCenter("btn_global_launch_island");
        CC_CHECK(!systemCommands.empty() && systemCommands.back() == "launchIsland");

        // Online + renderHealth.tripped -> clicking btn_global_render_retry emits renderRetry
        state.live.connected = true;
        state.live.renderHealth.tripped = true;
        state.live.renderHealth.failures = 3;
        ctrl.markLayoutDirty();
        clickCenter("btn_global_render_retry");
        CC_CHECK(!systemCommands.empty() && systemCommands.back() == "renderRetry");

        // Online + healthy + systemStatusBanner -> clicking btn_global_dismiss_banner clears banner
        state.live.renderHealth.tripped = false;
        state.systemStatusBanner = "IPC 同步失败：管道忙";
        ctrl.markLayoutDirty();
        clickCenter("btn_global_dismiss_banner");
        CC_CHECK(state.systemStatusBanner.empty());
    }

    // 15. Stage 2: Persistent Mode Plan A controls end-to-end wiring & live SVG preview
    {
        state.store.settings().language = "zh-CN";
        state.activePage = PageId::Island;
        state.islandSubTab = 0;
        state.live.expanded = false;
        state.scrollOffsetY = 0.0f;
        ctrl.markLayoutDirty();

        // Scroll down so Plan A Bento card is within viewport if needed, then click switches
        auto clickScrollable = [&](std::string_view id, float fracX = 0.5f) {
            const auto& tree = ctrl.layout();
            const auto* item = tree.findById(id);
            CC_CHECK(item != nullptr);
            if (item->rect.y < 20.0f || item->rect.bottom() > state.viewportHeight - 20.0f) {
                state.scrollOffsetY = std::max(0.0f, state.scrollOffsetY + item->rect.y - 120.0f);
                ctrl.markLayoutDirty();
            }
            const auto* visibleItem = ctrl.layout().findById(id);
            CC_CHECK(visibleItem != nullptr);
            const float x = visibleItem->rect.x + visibleItem->rect.w * fracX;
            const float y = visibleItem->rect.y + visibleItem->rect.h * 0.5f;
            CC_CHECK(ctrl.onPointerDown(x, y));
            ctrl.onPointerUp(x, y);
        };

        // Fresh default is active_only (disabled); toggle on to exercise Plan A pill bar controls
        CC_CHECK(!state.store.settings().persistent.enabled);
        CC_CHECK(state.store.settings().persistent.mode == "active_only");
        clickScrollable("sw_persistent_enabled");
        CC_CHECK(state.store.settings().persistent.enabled);
        CC_CHECK(state.store.settings().persistent.mode == "strip");

        const std::size_t prevExtCount = extensionCommands.size();
        clickScrollable("sw_pill_monet");
        CC_CHECK(!state.store.settings().persistent.monetTint);
        CC_CHECK(extensionCommands.size() == prevExtCount + 1);
        CC_CHECK(extensionCommands.back() == "updatePersistent");

        clickScrollable("seg_persistent_theme", 0.85f); // Light
        CC_CHECK(state.store.settings().persistent.pillTheme == "light");
        CC_CHECK(extensionCommands.back() == "updatePersistent");

        clickScrollable("seg_pill_order", 0.5f); // Telemetry · Media · Env
        CC_CHECK(state.store.settings().persistent.groupOrder[0] == "telemetry");

        clickScrollable("sw_pill_mic");
        CC_CHECK(!state.store.settings().persistent.showMic);

        // Render SVG preview and verify Plan A grouped pill bar is emitted
        state.scrollOffsetY = 0.0f;
        ctrl.markLayoutDirty();
        const std::string svg = renderControlCenterSvg(state, ctrl.layout(), makeTheme(state.themeMode));
        CC_CHECK(svg.find("preview_pill_grouped_bar") != std::string::npos);

        // Toggle off persistent bar -> switches to active_only
        clickScrollable("sw_persistent_enabled");
        CC_CHECK(!state.store.settings().persistent.enabled);
        CC_CHECK(state.store.settings().persistent.mode == "active_only");

        // Initial render invariants: default viewport must produce opaque canvas, full page opacity,
        // and visible non-scrollable + scrollable items inside contentViewportRect (no blank window).
        {
            ControlCenterState freshState{};
            Controller freshCtrl(freshState, {});
            freshCtrl.setViewport(1200.0f, 780.0f);
            const auto& freshTree = freshCtrl.cachedLayout();
            const auto& freshTheme = freshCtrl.cachedTheme();
            CC_CHECK(freshTheme.canvasBg.a >= 0.999f);
            CC_CHECK(makeTheme(ThemeMode::Dark, false).canvasBg.a >= 0.999f);
            CC_CHECK(freshCtrl.motionEngine().pageTransition().currentOpacity >= 0.999f);
            CC_CHECK(freshTree.contentViewportRect.w > 100.0f && freshTree.contentViewportRect.h > 100.0f);
            std::size_t visibleStatic = 0;
            std::size_t visibleScrollable = 0;
            for (const auto& it : freshTree.items) {
                if (!it.scrollable) {
                    if (it.rect.w > 1.0f && it.rect.h > 1.0f) ++visibleStatic;
                } else if (isItemVisibleInViewport(it.rect, freshTree.contentViewportRect, 0.0f, 0.0f, 12.0f)) {
                    ++visibleScrollable;
                }
            }
            CC_CHECK(visibleStatic >= 5);
            CC_CHECK(visibleScrollable >= 3);
        }
    }

    // 16. Desktop Ergonomics: cursorKindAt, focusVisible, onPointerLeave, overlay scrollbar drag & track click
    {
        ctrl.setViewport(1200.0f, 460.0f);
        state.activePage = PageId::Island;
        state.islandSubTab = 0;
        state.scrollOffsetY = 0.0f;
        ctrl.markLayoutDirty();
        const auto tree = ctrl.layout();
        CC_CHECK(state.maxScrollY > 40.0f);

        // Cursor kind over TextInput -> IBeam, over nav item -> Hand, over non-interactive header -> Arrow
        const auto* searchItem = tree.findById("input_settings_search");
        const auto* navItem = tree.findById("nav_island");
        const auto* headerItem = tree.findById("page_header");
        CC_CHECK(searchItem != nullptr && navItem != nullptr && headerItem != nullptr);
        CC_CHECK(ctrl.cursorKindAt(searchItem->rect.x + searchItem->rect.w * 0.5f,
                                   searchItem->rect.y + searchItem->rect.h * 0.5f) == CursorKind::IBeam);
        CC_CHECK(ctrl.cursorKindAt(navItem->rect.x + navItem->rect.w * 0.5f,
                                   navItem->rect.y + navItem->rect.h * 0.5f) == CursorKind::Hand);
        CC_CHECK(ctrl.cursorKindAt(headerItem->rect.x + 8.0f, headerItem->rect.y + 8.0f) == CursorKind::Arrow);

        // focusVisible: keyboard navigation sets true; pointer click sets false
        CC_CHECK(ctrl.onKeyDown(KeyCode::Tab, false));
        CC_CHECK(state.focusVisible);
        clickCenter("nav_island");
        CC_CHECK(!state.focusVisible);
        CC_CHECK(ctrl.onKeyDown(KeyCode::Down));
        CC_CHECK(state.focusVisible);

        // Overlay scrollbar geometry, hover, cursor, thumb drag, and track click
        const auto sb = computeScrollbarGeometry(tree, state, 0.0f);
        CC_CHECK(sb.visible);
        const float thumbCx = sb.thumbRect.x + sb.thumbRect.w * 0.5f;
        const float thumbCy = sb.thumbRect.y + sb.thumbRect.h * 0.5f;
        CC_CHECK(ctrl.cursorKindAt(thumbCx, thumbCy) == CursorKind::Hand);
        ctrl.onPointerMove(thumbCx, thumbCy);
        CC_CHECK(state.scrollbarHovered);

        // Drag scrollbar thumb downward
        CC_CHECK(ctrl.onPointerDown(thumbCx, thumbCy));
        CC_CHECK(state.draggingScrollbar);
        CC_CHECK(ctrl.onPointerMove(thumbCx, sb.trackRect.bottom() - 8.0f));
        CC_CHECK(state.scrollOffsetY > 0.0f);
        CC_CHECK(ctrl.onPointerUp(thumbCx, sb.trackRect.bottom() - 8.0f));
        CC_CHECK(!state.draggingScrollbar);

        // Track click near top jumps back toward 0
        const float scrollBeforeTrackClick = state.scrollOffsetY;
        const float trackTopY = sb.trackRect.y + 6.0f;
        CC_CHECK(ctrl.onPointerDown(thumbCx, trackTopY));
        CC_CHECK(state.scrollOffsetY < scrollBeforeTrackClick);
        ctrl.onPointerUp(thumbCx, trackTopY);

        // onPointerLeave clears hoveredId, pressedId, scrollbarHovered, draggingScrollbar
        ctrl.onPointerMove(navItem->rect.x + navItem->rect.w * 0.5f, navItem->rect.y + navItem->rect.h * 0.5f);
        CC_CHECK(!state.hoveredId.empty());
        state.scrollbarHovered = true;
        state.draggingScrollbar = true;
        CC_CHECK(ctrl.onPointerLeave());
        CC_CHECK(state.hoveredId.empty());
        CC_CHECK(state.pressedId.empty());
        CC_CHECK(!state.scrollbarHovered);
        CC_CHECK(!state.draggingScrollbar);
    }

    // 17. Unified Noto Sans SC font stack & tabular numerals in SVG preview (aligned with D2D runtime)
    {
        state.activePage = PageId::Island;
        state.scrollOffsetY = 0.0f;
        ctrl.markLayoutDirty();
        const auto tree = ctrl.layout();
        const auto theme = makeTheme(ThemeMode::Light);

        const std::string svgBundled = renderControlCenterSvg(state, tree, theme, "file:///Assets/Fonts");
        CC_CHECK(svgBundled.find("font-family: 'DotIsleNotoSC'") != std::string::npos);
        CC_CHECK(svgBundled.find("NotoSansSC.ttf") != std::string::npos);
        CC_CHECK(svgBundled.find("text { font-family: 'DotIsleNotoSC', 'Noto Sans SC', 'Segoe UI Variable', "
                                 "'Microsoft YaHei UI', sans-serif; }") != std::string::npos);
        CC_CHECK(svgBundled.find("DotIsleSans") == std::string::npos);
        CC_CHECK(svgBundled.find("font-feature-settings: 'tnum' 1") != std::string::npos);
        CC_CHECK(svgBundled.find("class=\"tnum\"") != std::string::npos);

        const std::string svgFallback = renderControlCenterSvg(state, tree, theme, "");
        CC_CHECK(svgFallback.find("text { font-family: 'Noto Sans SC', 'Segoe UI Variable', 'Microsoft YaHei UI', "
                                  "sans-serif; }") != std::string::npos);
    }

    // 18. en-US dynamic feedback localization in Controller (zero CJK leakage)
    {
        const auto localesDir = locateRepoLocalesDir();
        CC_CHECK(!localesDir.empty());
        CC_CHECK(i18n::loadFromLocalesDir(localesDir));

        ControlCenterState enState{};
        enState.store.settings().language = "en-US";
        i18n::setLanguage("en-US");

        Controller enCtrl(enState, ControllerCallbacks{});
        enCtrl.setViewport(1200.0f, 1800.0f);

        auto clickScrollableEn = [&](std::string_view id) {
            enState.scrollOffsetY = 0.0f;
            enCtrl.markLayoutDirty();
            const auto tree = enCtrl.layout();
            const auto* item = tree.findById(id);
            CC_CHECK(item != nullptr);
            if (item->scrollable && (item->rect.y < tree.contentViewportRect.y + 8.0f ||
                                     item->rect.bottom() > tree.contentViewportRect.bottom() - 8.0f)) {
                enState.scrollOffsetY = std::max(0.0f, enState.scrollOffsetY + item->rect.y - 120.0f);
                enCtrl.markLayoutDirty();
            }
            const auto tree2 = enCtrl.layout();
            const auto* visible = tree2.findById(id);
            CC_CHECK(visible != nullptr);
            const float cx = visible->rect.x + visible->rect.w * 0.5f;
            const float cy = visible->rect.y + visible->rect.h * 0.5f;
            CC_CHECK(enCtrl.onPointerDown(cx, cy));
            CC_CHECK(enCtrl.onPointerUp(cx, cy));
        };

        auto isEnglish = [](const std::string& text) { return !text.empty() && !containsCjk(text); };

        // Global banner recovery actions
        enState.activePage = PageId::Island;
        enState.live.connected = false;
        clickScrollableEn("btn_global_launch_island");
        CC_CHECK(isEnglish(enState.systemStatusBanner));

        enState.live.connected = true;
        enState.live.renderHealth.tripped = true;
        clickScrollableEn("btn_global_render_retry");
        CC_CHECK(isEnglish(enState.systemStatusBanner));
        enState.live.renderHealth.tripped = false;

        // System page hero, diagnostics, and software update status messages
        enState.activePage = PageId::System;
        clickScrollableEn("btn_sys_check_update");
        CC_CHECK(isEnglish(enState.live.softwareUpdate.message));
        CC_CHECK(isEnglish(enState.systemStatusBanner));

        clickScrollableEn("btn_sys_open_data");
        CC_CHECK(isEnglish(enState.systemStatusBanner));

        clickScrollableEn("btn_sys_reload_island");
        CC_CHECK(isEnglish(enState.systemStatusBanner));

        clickScrollableEn("btn_sys_collect_logs");
        CC_CHECK(isEnglish(enState.systemStatusBanner));

        clickScrollableEn("btn_sys_reset_appearance");
        CC_CHECK(isEnglish(enState.systemStatusBanner));

        clickScrollableEn("btn_sys_reset_colors");
        CC_CHECK(isEnglish(enState.systemStatusBanner));

        enState.live.softwareUpdate.phase = "available";
        clickScrollableEn("btn_sys_update_action");
        CC_CHECK(isEnglish(enState.live.softwareUpdate.message));

        enState.live.softwareUpdate.phase = "ready";
        clickScrollableEn("btn_sys_update_action");
        CC_CHECK(isEnglish(enState.live.softwareUpdate.message));

        enState.live.softwareUpdate.phase = "ready";
        clickScrollableEn("btn_sys_update_cancel");
        CC_CHECK(isEnglish(enState.live.softwareUpdate.message));

        // AI Session dynamic approval / rejection / focus feedback
        enState.activePage = PageId::AiQuota;
        enState.store.settings().aiSessionMonitor.enabled = true;
        AiSessionItem sessA{};
        sessA.id = "sess-en-approve";
        sessA.provider = "claude";
        sessA.title = "Claude Code";
        sessA.status = "awaiting_approval";
        sessA.approvalId = "ap-1";
        sessA.pid = 1234;
        AiSessionItem sessB{};
        sessB.id = "sess-en-reject";
        sessB.provider = "codex";
        sessB.title = "Codex CLI";
        sessB.status = "awaiting_approval";
        sessB.approvalId = "ap-2";
        sessB.pid = 2345;
        enState.live.aiSessions = {sessA, sessB};
        enState.live.aiSessionApprovalCount = 2;

        clickScrollableEn("btn_ai_session_approve_sess-en-approve");
        CC_CHECK(isEnglish(enState.live.aiSessionFeedback));
        CC_CHECK(enState.live.aiSessionFeedback.find("sess-en-approve") != std::string::npos);
        CC_CHECK(isEnglish(enState.live.aiSessions[0].stage));

        clickScrollableEn("btn_ai_session_reject_sess-en-reject");
        CC_CHECK(isEnglish(enState.live.aiSessionFeedback));
        CC_CHECK(enState.live.aiSessionFeedback.find("sess-en-reject") != std::string::npos);
        CC_CHECK(isEnglish(enState.live.aiSessions[1].stage));

        clickScrollableEn("btn_ai_session_focus_sess-en-approve");
        CC_CHECK(isEnglish(enState.live.aiSessionFeedback));
        CC_CHECK(enState.live.aiSessionFeedback.find("sess-en-approve") != std::string::npos);

        // IM Aggregator focus dynamic feedback
        enState.activePage = PageId::NotificationsDevices;
        enState.store.settings().imAggregator.enabled = true;
        ImConversationItem conv{};
        conv.id = "wechat:en-user";
        conv.source = "wechat";
        conv.conversation = "Alice";
        conv.preview = "Hello";
        conv.unreadCount = 1;
        conv.pid = 5678;
        enState.live.imConversations = {conv};
        clickScrollableEn("btn_im_agg_focus_wechat:en-user");
        CC_CHECK(isEnglish(enState.live.imFeedback));
        CC_CHECK(enState.live.imFeedback.find("wechat:en-user") != std::string::npos);

        // Calendar inline form default English name when name input is left blank
        enState.activePage = PageId::FocusClipboard;
        enState.store.settings().calendarSync.enabled = true;
        enState.calendarSourceTypeInput = "IcsUrl";
        enState.calendarSourceNameInput.clear();
        enState.calendarSourceUrlInput.value = "https://calendar.example.com/en.ics";
        clickScrollableEn("btn_calendar_add_source");
        CC_CHECK(!enState.store.settings().calendarSync.sources.empty());
        CC_CHECK(isEnglish(enState.store.settings().calendarSync.sources.back().name));
        CC_CHECK(enState.systemStatusBannerSeverity == StatusBannerSeverity::Info);

        i18n::setLanguage("zh-CN");
    }

    // Inline calendar source form + explicit StatusBannerSeverity tests
    {
        ControlCenterState calState{};
        calState.store.settings().language = "zh-CN";
        calState.activePage = PageId::FocusClipboard;
        calState.store.settings().calendarSync.enabled = true;
        calState.viewportWidth = 1200.0f;
        calState.viewportHeight = 820.0f;

        std::vector<std::pair<std::string, JsonValue>> extCalls;
        ControllerCallbacks calCb{};
        calCb.onExtensionCommand = [&](std::string_view cmd, const JsonValue& payload) {
            extCalls.emplace_back(std::string(cmd), payload);
        };
        Controller calCtrl(calState, std::move(calCb));

        auto clickCal = [&](std::string_view id) {
            calState.scrollOffsetY = 0.0f;
            calCtrl.markLayoutDirty();
            const auto tree = calCtrl.layout();
            const auto* item = tree.findById(id);
            if (!item) return false;
            if (item->scrollable && (item->rect.y < tree.contentViewportRect.y + 8.0f ||
                                     item->rect.bottom() > tree.contentViewportRect.bottom() - 8.0f)) {
                calState.scrollOffsetY = std::max(0.0f, calState.scrollOffsetY + item->rect.y - 120.0f);
                calCtrl.markLayoutDirty();
            }
            const auto tree2 = calCtrl.layout();
            const auto* visible = tree2.findById(id);
            if (!visible) return false;
            const float cx = visible->rect.x + visible->rect.w * 0.5f;
            const float cy = visible->rect.y + visible->rect.h * 0.5f;
            return calCtrl.onPointerDown(cx, cy) && calCtrl.onPointerUp(cx, cy);
        };

        // 1. Empty URL -> validation error with Error severity, no IPC emitted
        CC_CHECK(clickCal("btn_calendar_add_source"));
        CC_CHECK(extCalls.empty());
        CC_CHECK(calState.systemStatusBannerSeverity == StatusBannerSeverity::Error);
        CC_CHECK(!calState.systemStatusBanner.empty());

        // Dismiss banner clears text and resets severity to Info
        calState.clearStatusBanner();
        CC_CHECK(calState.systemStatusBanner.empty());
        CC_CHECK(calState.systemStatusBannerSeverity == StatusBannerSeverity::Info);

        // 2. Switch to CalDAV via FilterChip -> http:// rejected, https:// accepted and clears credential
        CC_CHECK(clickCal("cal_type_caldav"));
        CC_CHECK(calState.calendarSourceTypeInput == "CalDav");
        calState.calendarSourceNameInput.value = "Company CalDAV";
        calState.calendarSourceUrlInput.value = "http://insecure.example.com/dav/";
        CC_CHECK(clickCal("btn_calendar_add_source"));
        CC_CHECK(extCalls.empty());
        CC_CHECK(calState.systemStatusBannerSeverity == StatusBannerSeverity::Error);

        // Valid CalDAV with username + credential (verify copy blocked on credential input)
        calState.calendarSourceUrlInput.value = "https://caldav.example.com/dav/user/";
        calState.calendarSourceUsernameInput.value = "alice@example.com";
        calState.calendarSourceCredentialInput.value = "top-secret-app-pwd";
        CC_CHECK(clickCal("input_calendar_source_credential"));
        calState.calendarSourceCredentialInput.selectAll = true;
        CC_CHECK(calCtrl.copyFocusedTextInput().empty());
        CC_CHECK(calCtrl.cutFocusedTextInput().empty());
        CC_CHECK(calState.calendarSourceCredentialInput.value == "top-secret-app-pwd");

        // Pressing Enter submits the calendar source form
        calCtrl.onKeyDown(KeyCode::Enter);
        CC_CHECK(extCalls.size() == 1);
        CC_CHECK(extCalls.back().first == "addCalendarSource");
        CC_CHECK(extCalls.back().second.find("type") != nullptr &&
                 extCalls.back().second.find("type")->asString() == "CalDav");
        CC_CHECK(extCalls.back().second.find("username") != nullptr &&
                 extCalls.back().second.find("username")->asString() == "alice@example.com");
        CC_CHECK(extCalls.back().second.find("credentialRef") != nullptr &&
                 extCalls.back().second.find("credentialRef")->asString() == "top-secret-app-pwd");
        CC_CHECK(calState.calendarSourceNameInput.value.empty());
        CC_CHECK(calState.calendarSourceUrlInput.value.empty());
        CC_CHECK(calState.calendarSourceUsernameInput.value.empty());
        CC_CHECK(calState.calendarSourceCredentialInput.value.empty());
        CC_CHECK(calState.systemStatusBannerSeverity == StatusBannerSeverity::Info);

        // 3. Switch to LocalIcsFile -> rejects path traversal, accepts .ics path
        CC_CHECK(clickCal("cal_type_local_ics"));
        CC_CHECK(calState.calendarSourceTypeInput == "LocalIcsFile");
        calState.calendarSourceUrlInput.value = "C:\\Calendars\\..\\secret.ics";
        CC_CHECK(clickCal("btn_calendar_add_source"));
        CC_CHECK(extCalls.size() == 1);
        CC_CHECK(calState.systemStatusBannerSeverity == StatusBannerSeverity::Error);

        calState.calendarSourceUrlInput.value = "C:\\Calendars\\work.ics";
        CC_CHECK(clickCal("btn_calendar_add_source"));
        CC_CHECK(extCalls.size() == 2);
        CC_CHECK(extCalls.back().second.find("type") != nullptr &&
                 extCalls.back().second.find("type")->asString() == "LocalIcsFile");
        CC_CHECK(calState.systemStatusBannerSeverity == StatusBannerSeverity::Info);
    }

    // 18. Scroll offset decoupled from LayoutSignature: wheel, scrollbar drag/track click, and direct scrollOffsetY
    //     mutation translate scrollable items in-place without rebuilding Yoga layout, while structural invalidations
    //     recompute baseY cleanly.
    {
        ControlCenterState scrollState{};
        scrollState.viewportWidth = 1040.0f;
        scrollState.viewportHeight = 620.0f;
        scrollState.activePage = PageId::System;
        Controller scrollCtrl(scrollState);

        const auto& initialTree = scrollCtrl.cachedLayout();
        CC_CHECK(initialTree.contentTotalHeight > initialTree.contentViewportRect.h + 200.0f);
        const std::uint64_t baselineBuilds = scrollCtrl.layoutBuildCount();

        auto assertMatchesFreshLayout = [&]() {
            const auto& cached = scrollCtrl.cachedLayout();
            const auto fresh = computeLayout(scrollState, scrollCtrl.cachedTheme());
            CC_CHECK(cached.items.size() == fresh.items.size());
            for (std::size_t i = 0; i < cached.items.size(); ++i) {
                CC_CHECK(cached.items[i].id == fresh.items[i].id);
                CC_CHECK(std::abs(cached.items[i].rect.x - fresh.items[i].rect.x) <= 0.01f);
                CC_CHECK(std::abs(cached.items[i].rect.y - fresh.items[i].rect.y) <= 0.01f);
                CC_CHECK(std::abs(cached.items[i].rect.w - fresh.items[i].rect.w) <= 0.01f);
                CC_CHECK(std::abs(cached.items[i].rect.h - fresh.items[i].rect.h) <= 0.01f);
            }
        };

        // 18a. Mouse wheel ticks must NOT trigger full Yoga rebuilds.
        for (int i = 0; i < 6; ++i) {
            CC_CHECK(scrollCtrl.onWheel(120.0f));
        }
        CC_CHECK(scrollState.scrollOffsetY > 100.0f);
        CC_CHECK(scrollCtrl.layoutBuildCount() == baselineBuilds);
        assertMatchesFreshLayout();

        // 18b. Direct scrollOffsetY mutation + cachedLayout() translates in-place without rebuilding.
        scrollState.scrollOffsetY = 240.0f;
        assertMatchesFreshLayout();
        CC_CHECK(scrollCtrl.layoutBuildCount() == baselineBuilds);

        // 18c. Scrollbar track click & thumb drag must NOT trigger full Yoga rebuilds.
        const auto sb = computeScrollbarGeometry(scrollCtrl.cachedLayout(), scrollState, 0.0f, 7.0f);
        CC_CHECK(sb.visible);
        const float trackClickX = sb.hitTrackRect.x + sb.hitTrackRect.w * 0.5f;
        const float trackClickY = sb.trackRect.bottom() - 12.0f;
        CC_CHECK(scrollCtrl.onPointerDown(trackClickX, trackClickY));
        CC_CHECK(scrollState.draggingScrollbar);
        CC_CHECK(scrollCtrl.layoutBuildCount() == baselineBuilds);
        assertMatchesFreshLayout();

        scrollCtrl.onPointerMove(trackClickX, sb.trackRect.y + sb.trackRect.h * 0.35f);
        scrollCtrl.onPointerUp(trackClickX, sb.trackRect.y + sb.trackRect.h * 0.35f);
        CC_CHECK(!scrollState.draggingScrollbar);
        CC_CHECK(scrollCtrl.layoutBuildCount() == baselineBuilds);
        assertMatchesFreshLayout();

        // 18d. Structural change (textScaleFactor / viewport resize) MUST rebuild and recompute baseY accurately.
        CC_CHECK(scrollCtrl.setTextScaleFactor(1.5f));
        (void)scrollCtrl.cachedLayout();
        const std::uint64_t afterScaleBuilds = scrollCtrl.layoutBuildCount();
        CC_CHECK(afterScaleBuilds > baselineBuilds);
        assertMatchesFreshLayout();

        // Scrolling again after structural rebuild uses the new baseY with zero additional builds.
        CC_CHECK(scrollCtrl.onWheel(180.0f));
        CC_CHECK(scrollCtrl.layoutBuildCount() == afterScaleBuilds);
        assertMatchesFreshLayout();
    }

    // 19. Changelog review, GitHub Issues dispatch, onboarding checklist, and notification denied recovery
    {
        ControlCenterState st{};
        st.viewportWidth = 1280.0f;
        st.viewportHeight = 2800.0f;
        st.live.connected = true;
        st.live.notificationAccess = "denied";
        st.store.settings().gestureTutorialSeen = false;

        std::vector<std::string> sysCmds;
        std::vector<JsonValue> sysPayloads;
        std::vector<std::string> actCmds;
        ControllerCallbacks cbs{};
        cbs.onSystemCommand = [&](std::string_view cmd, const JsonValue& payload) {
            sysCmds.emplace_back(cmd);
            sysPayloads.push_back(payload);
        };
        cbs.onActionCommand = [&](std::string_view cmd) { actCmds.emplace_back(cmd); };

        Controller c(st, cbs);
        auto clickItem = [&](std::string_view id) {
            const auto& tree = c.cachedLayout();
            const auto* item = tree.findById(id);
            CC_CHECK(item != nullptr);
            const float cx = item->rect.x + item->rect.w * 0.5f;
            const float cy = item->rect.y + item->rect.h * 0.5f;
            c.onPointerDown(cx, cy);
            c.onPointerUp(cx, cy);
        };

        // Island page onboarding checklist: start gesture practice & dismiss
        st.activePage = PageId::Island;
        clickItem("btn_onboarding_gesture_start");
        CC_CHECK(!sysCmds.empty() && sysCmds.back() == "gesturePractice");
        CC_CHECK(sysPayloads.back().isObject() && sysPayloads.back().find("action")->asString() == "start");

        clickItem("btn_onboarding_dismiss");
        CC_CHECK(st.store.settings().gestureTutorialSeen);
        CC_CHECK(sysCmds.back() == "gesturePractice");
        CC_CHECK(sysPayloads.back().isObject() && sysPayloads.back().find("action")->asString() == "skip");
        CC_CHECK(c.cachedLayout().findById("card_island_onboarding") == nullptr);

        // Notifications page denied recovery banner buttons
        st.activePage = PageId::NotificationsDevices;
        clickItem("btn_notif_open_windows_settings");
        CC_CHECK(sysCmds.back() == "openUrl");
        CC_CHECK(sysPayloads.back().isString() && sysPayloads.back().asString() == "ms-settings:privacy-notifications");

        clickItem("btn_notif_recheck_access");
        CC_CHECK(!actCmds.empty() && actCmds.back() == "notificationRecheck");

        // System page changelog review & GitHub Issues link
        st.activePage = PageId::System;
        st.live.softwareUpdate.phase = "available";
        st.live.softwareUpdate.releaseNotes.clear();
        clickItem("btn_sys_update_changelog");
        CC_CHECK(st.releaseNotesExpanded);
        CC_CHECK(sysCmds.back() == "updateReview");

        clickItem("btn_sys_github_issues");
        CC_CHECK(sysCmds.back() == "openUrl");
        CC_CHECK(sysPayloads.back().isString() &&
                 sysPayloads.back().asString() == "https://github.com/Heiamer/DotIsle/issues");
    }

    std::cout << "controller_test PASSED\n";
    return 0;
}
