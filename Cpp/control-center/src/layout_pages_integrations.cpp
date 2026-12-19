#include "layout_internal.h"

#include "cc/integrations_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <utility>

namespace dotisle::cc::layout_detail {

namespace {

void appendNotifOverviewCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol) {
    const auto& s = state.store.settings();
    const int unreadCount =
        std::max(state.live.unreadNotificationCount, countUnreadInboxItems(state.live.notificationHistory));
    const int activeAgentCount = (s.aiQuotaMonitor.codex ? 1 : 0) + (s.aiQuotaMonitor.claude ? 1 : 0) +
                                 (s.aiQuotaMonitor.antigravity ? 1 : 0) + (s.aiQuotaMonitor.cursor ? 1 : 0);

    // 2. Top Status & Quick Action Overview Bento Card
    {
        YGNodeRef overviewCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(overviewCard, YGFlexDirectionColumn);
        setPadding(overviewCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(overviewCard, YGGutterRow, 12.0f);
        {
            LayoutItem card{};
            card.id = "card_int_overview";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "实时运行状态与快捷控制";
            card.subtitle = !state.live.connected ? "灵动岛未运行 · 当前处于离线配置模式，启动灵动岛后恢复实时监听"
                                                  : (state.live.notificationStatusMessage.empty()
                                                         ? "与 LyricIsland.Native.Settings.v1 管道双向同步"
                                                         : state.live.notificationStatusMessage);
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(overviewCard, std::move(card));
        }

        // 4 Status Mini Cards (4-column wide, 2x2 narrow)
        auto addStatusMini = [&](YGNodeRef row, std::string id, std::string title, std::string valueText,
                                 std::string sub, IconId icon, bool active) {
            LayoutItem st{};
            st.id = std::move(id);
            st.kind = LayoutItemKind::StatusMiniCard;
            st.title = std::move(title);
            st.valueText = std::move(valueText);
            st.subtitle = std::move(sub);
            st.icon = icon;
            st.active = active;
            st.radius = theme.radii.innerTile;
            YGNodeRef n = yb.addBoundChild(row, std::move(st));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetFlexBasis(n, 0.0f);
            YGNodeStyleSetHeight(n, 88.0f);
        };

        const std::string notifVal =
            !state.live.connected ? "离线未知"
                                  : (s.pauseNotifications ? "免打扰" : (s.notificationsEnabled ? "监听中" : "已关闭"));
        const std::string notifSub =
            s.notificationWhitelistEnabled
                ? ("白名单 · " + std::to_string(s.notificationAllowedApps.size()) + " 应用")
                : (s.notificationBlacklistEnabled
                       ? ("黑名单 · " + std::to_string(s.notificationBlockedApps.size()) + " 应用")
                       : ("保留 " + std::to_string(s.notificationHistoryDays) + " 天"));

        const int totalSources = static_cast<int>(
            state.live.aiQuotaReadings.empty() ? s.aiQuotaSources.size() : state.live.aiQuotaReadings.size());
        const std::string quotaVal = s.aiQuotaMonitor.enabled ? "监控中" : "已待机";
        const std::string quotaSub =
            std::to_string(activeAgentCount) + " Agent · " + std::to_string(totalSources) + " 来源";

        const std::string remVal = (s.reminderPlugins.hydrationEnabled || s.reminderPlugins.sedentaryEnabled)
                                       ? (std::to_string(state.live.hydrationDrankMl) + " mL")
                                       : "未启用";
        const std::string remSub = std::string(s.reminderPlugins.hydrationEnabled ? "喝水开" : "喝水关") + " · " +
                                   (s.reminderPlugins.sedentaryEnabled ? "久坐开" : "久坐关");

        const std::string inboxVal = unreadCount > 0 ? (std::to_string(unreadCount) + " 未读") : "已读完";
        const std::string inboxSub = "共 " + std::to_string(state.live.notificationHistory.size()) + " 条 · " +
                                     (s.verificationCodeEnabled ? "验证码开" : "验证码关");

        if (twoCol) {
            YGNodeRef statsRow = yb.addChild(overviewCard);
            YGNodeStyleSetFlexDirection(statsRow, YGFlexDirectionRow);
            YGNodeStyleSetGap(statsRow, YGGutterColumn, 10.0f);
            addStatusMini(statsRow, "stat_int_notif", "通知接管", notifVal, notifSub,
                          s.pauseNotifications ? IconId::BellOff : IconId::Bell,
                          s.notificationsEnabled && !s.pauseNotifications);
            addStatusMini(statsRow, "stat_int_quota", "AI 额度", quotaVal, quotaSub, IconId::SparkGauge,
                          s.aiQuotaMonitor.enabled);
            addStatusMini(statsRow, "stat_int_reminders", "健康提醒", remVal, remSub, IconId::Droplet,
                          s.reminderPlugins.hydrationEnabled || s.reminderPlugins.sedentaryEnabled);
            addStatusMini(statsRow, "stat_int_inbox", "本地邮箱", inboxVal, inboxSub, IconId::Inbox,
                          s.mailExtensionEnabled);
        } else {
            YGNodeRef row1 = yb.addChild(overviewCard);
            YGNodeStyleSetFlexDirection(row1, YGFlexDirectionRow);
            YGNodeStyleSetGap(row1, YGGutterColumn, 10.0f);
            addStatusMini(row1, "stat_int_notif", "通知接管", notifVal, notifSub,
                          s.pauseNotifications ? IconId::BellOff : IconId::Bell,
                          s.notificationsEnabled && !s.pauseNotifications);
            addStatusMini(row1, "stat_int_quota", "AI 额度", quotaVal, quotaSub, IconId::SparkGauge,
                          s.aiQuotaMonitor.enabled);

            YGNodeRef row2 = yb.addChild(overviewCard);
            YGNodeStyleSetFlexDirection(row2, YGFlexDirectionRow);
            YGNodeStyleSetGap(row2, YGGutterColumn, 10.0f);
            addStatusMini(row2, "stat_int_reminders", "健康提醒", remVal, remSub, IconId::Droplet,
                          s.reminderPlugins.hydrationEnabled || s.reminderPlugins.sedentaryEnabled);
            addStatusMini(row2, "stat_int_inbox", "本地邮箱", inboxVal, inboxSub, IconId::Inbox,
                          s.mailExtensionEnabled);
        }

        // Quick Action Capsules Row
        YGNodeRef actRow = yb.addChild(overviewCard);
        YGNodeStyleSetFlexDirection(actRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(actRow, YGWrapWrap);
        YGNodeStyleSetGap(actRow, YGGutterAll, 10.0f);

        auto addActionPill = [&](std::string id, std::string title, IconId icon, bool primary, float width) {
            LayoutItem btn{};
            btn.id = std::move(id);
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = std::move(title);
            btn.icon = icon;
            btn.active = primary;
            btn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(actRow, std::move(btn));
            YGNodeStyleSetWidth(n, width);
            YGNodeStyleSetHeight(n, 36.0f);
        };

        addActionPill("btn_int_refresh", "一键刷新状态", IconId::Refresh, true, 140.0f);
        addActionPill("btn_int_dnd", s.pauseNotifications ? "恢复通知接管" : "开启免打扰",
                      s.pauseNotifications ? IconId::Bell : IconId::BellOff, s.pauseNotifications, 134.0f);
        addActionPill("btn_int_mark_all_read", "全部标为已读", IconId::Check, false, 134.0f);
        addActionPill("btn_int_preview_notice", "测试通知上岛", IconId::Sparkles, false, 134.0f);
    }
}

void appendNotifRulesCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme,
                          bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    {
        YGNodeRef notifCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(notifCard, YGFlexDirectionColumn);
        setPadding(notifCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(notifCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(notifCard, 1.0f);
            YGNodeStyleSetFlexBasis(notifCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_notif_rules";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "通知转发与过滤规则";
            card.subtitle = "控制接管开关、免打扰、保留时长及应用黑白名单";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(notifCard, std::move(card));
        }

        auto addSwitch = [&](YGNodeRef parent, std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(parent, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        };

        addSwitch(notifCard, "sw_notif_enabled", "通知接管总开关", "接管 Windows 系统通知并以灵动岛胶囊弹出",
                  s.notificationsEnabled);
        addSwitch(notifCard, "sw_notif_pause", "静默免打扰模式", "临时暂停全部上岛弹窗与提示音，仍可记录历史",
                  s.pauseNotifications);
        addSwitch(notifCard, "sw_notif_click_open", "点击通知打开来源应用", "轻点灵动岛通知胶囊时自动激活对应软件窗口",
                  s.notificationClickOpenApp);
        addSwitch(notifCard, "sw_notif_history", "记录本地通知历史", "持久化近期消息至本地收件箱，支持已读与筛选",
                  s.notificationHistoryEnabled);

        // Thick Slider: Notification History Retention Days (1..30)
        {
            LayoutItem sl{};
            sl.id = "slider_notif_days";
            sl.kind = LayoutItemKind::ThickSlider;
            sl.interactive = true;
            sl.title = "历史保留时长";
            sl.icon = IconId::Clock;
            sl.value = static_cast<float>(s.notificationHistoryDays);
            sl.minValue = 1.0f;
            sl.maxValue = 30.0f;
            sl.valueText = std::to_string(s.notificationHistoryDays) + " 天";
            sl.radius = theme.radii.sliderTrack;
            YGNodeRef n = yb.addBoundChild(notifCard, std::move(sl));
            YGNodeStyleSetHeight(n, 46.0f);
        }

        addSwitch(notifCard, "sw_notif_whitelist", "仅接收白名单应用", "开启后仅允许下方白名单内的应用上岛提醒",
                  s.notificationWhitelistEnabled);
        addSwitch(notifCard, "sw_notif_blacklist", "屏蔽黑名单应用", "开启后忽略黑名单内应用发出的系统通知",
                  s.notificationBlacklistEnabled);

        // Rule list switcher (Whitelist vs Blacklist)
        {
            LayoutItem seg{};
            seg.id = "seg_notif_rule_list";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "应用过滤名单（点击胶囊快速增删）";
            seg.options = {
                "白名单 (" + std::to_string(s.notificationAllowedApps.size()) + ")",
                "黑名单 (" + std::to_string(s.notificationBlockedApps.size()) + ")",
            };
            seg.selectedIndex = state.filterAppsEditingBlacklist ? 1 : 0;
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(notifCard, std::move(seg));
            YGNodeStyleSetHeight(n, 58.0f);
        }

        // App Filter Chips Wrap Row
        YGNodeRef appChips = yb.addChild(notifCard);
        YGNodeStyleSetFlexDirection(appChips, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(appChips, YGWrapWrap);
        YGNodeStyleSetGap(appChips, YGGutterAll, 8.0f);

        const auto& activeList =
            state.filterAppsEditingBlacklist ? s.notificationBlockedApps : s.notificationAllowedApps;
        for (const auto appName : curatedFilterApps()) {
            LayoutItem chip{};
            chip.id = "app_chip_" + std::string(appName);
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.widgetKind = std::string(appName);
            chip.active = containsFilterApp(activeList, appName);
            chip.title = std::string(appName);
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(appChips, std::move(chip));
            YGNodeStyleSetWidth(n, 84.0f);
            YGNodeStyleSetHeight(n, 30.0f);
        }
        // Render user-added custom filter apps not in the curated list so they can be inspected & toggled off
        for (const auto& customApp : activeList) {
            bool isCurated = false;
            for (const auto cur : curatedFilterApps()) {
                if (customApp == cur) {
                    isCurated = true;
                    break;
                }
            }
            if (isCurated || customApp.empty()) continue;
            LayoutItem chip{};
            chip.id = "app_chip_" + customApp;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.widgetKind = customApp;
            chip.active = true;
            chip.title = customApp;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(appChips, std::move(chip));
            YGNodeStyleSetMinWidth(n, 84.0f);
            YGNodeStyleSetPadding(n, YGEdgeHorizontal, 10.0f);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Custom notification filter app input + add button
        {
            YGNodeRef customRow = yb.addChild(notifCard);
            YGNodeStyleSetFlexDirection(customRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(customRow, YGWrapWrap);
            YGNodeStyleSetAlignItems(customRow, YGAlignCenter);
            YGNodeStyleSetGap(customRow, YGGutterAll, 8.0f);

            LayoutItem appInput = makeTextInputItem(
                "input_notif_custom_app", state.customNotifAppInput,
                tr(locale, "cc.integrations.notif_custom_placeholder", "输入应用或进程名（如 Slack.exe）"),
                IconId::Bell);
            YGNodeRef in = yb.addBoundChild(customRow, std::move(appInput));
            YGNodeStyleSetFlexGrow(in, 1.0f);
            YGNodeStyleSetFlexBasis(in, 0.0f);
            YGNodeStyleSetMinWidth(in, 150.0f);
            YGNodeStyleSetHeight(in, 36.0f);

            LayoutItem addBtn{};
            addBtn.id = "btn_notif_add_app";
            addBtn.kind = LayoutItemKind::HeroActionButton;
            addBtn.interactive = true;
            addBtn.active = true;
            addBtn.title = tr(locale, "cc.integrations.notif_add_app", "添加应用");
            addBtn.icon = IconId::Check;
            addBtn.radius = 12.0f;
            YGNodeRef bn = yb.addBoundChild(customRow, std::move(addBtn));
            YGNodeStyleSetWidth(bn, 104.0f);
            YGNodeStyleSetHeight(bn, 36.0f);
            YGNodeStyleSetFlexShrink(bn, 0.0f);
        }
    }
}

void appendAiSessionMonitorCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                                const ThemeTokens& theme) {
    const auto& s = state.store.settings();
    auto addSwitch = [&](YGNodeRef p, std::string id, std::string title, std::string sub, bool active) {
        LayoutItem sw{};
        sw.id = std::move(id);
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = std::move(title);
        sw.subtitle = std::move(sub);
        sw.active = active;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(p, std::move(sw));
        YGNodeStyleSetHeight(n, 40.0f);
    };
    {
        // Card 3A-2: Live AI Session Monitor (2A)
        YGNodeRef sessCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(sessCard, YGFlexDirectionColumn);
        setPadding(sessCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(sessCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_ai_session_monitor";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "实时 AI 任务与会话追踪";
            const std::string watchLabel =
                !state.live.aiSessionWatchPath.empty()
                    ? state.live.aiSessionWatchPath
                    : (s.aiSessionMonitor.watchPath.empty() ? "Data/ai-sessions" : s.aiSessionMonitor.watchPath);
            if (!state.live.aiSessionFeedback.empty()) {
                card.subtitle = state.live.aiSessionFeedback + " · 监听：" + watchLabel;
            } else {
                card.subtitle = "监听路径：" + watchLabel + " · 联动 Token 与 AI 额度";
            }
            if (!s.aiSessionMonitor.enabled) {
                card.badge = "已关闭";
            } else if (state.live.aiSessionActiveCount > 0) {
                card.badge = std::to_string(state.live.aiSessionActiveCount) + " 活跃 · " +
                             formatAiSessionTokens(state.live.aiSessionTotalTokens, 0);
            } else {
                card.badge = "待命";
            }
            card.icon = IconId::Sparkles;
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(sessCard, std::move(card));
        }

        addSwitch(sessCard, "sw_ai_session_enabled", "启用实时 AI 会话追踪",
                  "聚合 IPC、本地 JSON 状态目录与 CLI 会话并上岛展示", s.aiSessionMonitor.enabled);

        // Source adapter chips
        YGNodeRef srcRow = yb.addChild(sessCard);
        YGNodeStyleSetFlexDirection(srcRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(srcRow, YGWrapWrap);
        YGNodeStyleSetGap(srcRow, YGGutterAll, 8.0f);

        struct SessionSourceChipMeta {
            const char* id;
            const char* label;
            bool enabled;
            float w;
        };
        const SessionSourceChipMeta sessionSources[] = {
            {"ai_session_src_watch", "状态目录", s.aiSessionMonitor.watchDirectoryEnabled, 88.0f},
            {"ai_session_src_claude", "Claude Code", s.aiSessionMonitor.claudeCode, 106.0f},
            {"ai_session_src_codex", "Codex", s.aiSessionMonitor.codex, 78.0f},
            {"ai_session_src_gemini", "Gemini CLI", s.aiSessionMonitor.geminiCli, 98.0f},
        };
        for (const auto& src : sessionSources) {
            LayoutItem chip{};
            chip.id = src.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = src.enabled;
            chip.title = src.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(srcRow, std::move(chip));
            YGNodeStyleSetWidth(n, src.w);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        addSwitch(sessCard, "sw_ai_session_notify_approval", "等待确认提醒",
                  "Agent 请求审批或人工确认时立即在灵动岛提醒", s.aiSessionMonitor.notifyAwaitingApproval);
        addSwitch(sessCard, "sw_ai_session_notify_completed", "任务完成提醒", "编码或生成任务完成时弹出摘要提醒",
                  s.aiSessionMonitor.notifyCompleted);
        addSwitch(sessCard, "sw_ai_session_notify_failed", "任务失败提醒", "会话异常中断或失败时弹出告警提醒",
                  s.aiSessionMonitor.notifyFailed);

        {
            LayoutItem sl{};
            sl.id = "slider_ai_session_autohide";
            sl.kind = LayoutItemKind::ThickSlider;
            sl.interactive = true;
            sl.title = "已完成会话自动隐藏";
            sl.icon = IconId::Clock;
            sl.value = static_cast<float>(std::min(s.aiSessionMonitor.autoHideCompletedSeconds, 1800));
            sl.minValue = 0.0f;
            sl.maxValue = 1800.0f;
            sl.valueText = s.aiSessionMonitor.autoHideCompletedSeconds <= 0
                               ? "常驻"
                               : formatAiSessionElapsed(s.aiSessionMonitor.autoHideCompletedSeconds);
            sl.radius = theme.radii.sliderTrack;
            YGNodeRef n = yb.addBoundChild(sessCard, std::move(sl));
            YGNodeStyleSetHeight(n, 46.0f);
        }

        // Action buttons row
        YGNodeRef sessActionRow = yb.addChild(sessCard);
        YGNodeStyleSetFlexDirection(sessActionRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(sessActionRow, YGGutterColumn, 8.0f);
        {
            LayoutItem btn{};
            btn.id = "btn_ai_session_refresh";
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = "刷新会话";
            btn.icon = IconId::Refresh;
            btn.radius = 10.0f;
            YGNodeRef n = yb.addBoundChild(sessActionRow, std::move(btn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);
        }
        {
            LayoutItem btn{};
            btn.id = "btn_ai_session_ack_all";
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = "全部标为已读";
            btn.icon = IconId::Check;
            btn.radius = 10.0f;
            YGNodeRef n = yb.addBoundChild(sessActionRow, std::move(btn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);
        }

        // Live AI Session Preview List (up to 4 rows, with 2B approval & window focus actions)
        if (!state.live.aiSessions.empty()) {
            const std::size_t maxSess = std::min<std::size_t>(state.live.aiSessions.size(), 4);
            for (std::size_t i = 0; i < maxSess; ++i) {
                const auto& sess = state.live.aiSessions[i];
                const bool isAwaiting = (sess.status == "awaiting_approval");
                LayoutItem row{};
                row.id = "ai_session_row_" + sess.id;
                row.kind = LayoutItemKind::QuotaSourceRow;
                row.interactive = true;
                row.title = (sess.title.empty() ? sess.source : sess.title) +
                            (sess.workspace.empty() ? "" : (" · " + sess.workspace));
                std::string sub;
                if (isAwaiting && (!sess.approvalCommand.empty() || !sess.approvalPrompt.empty())) {
                    sub = !sess.approvalCommand.empty() ? ("待审批命令：" + sess.approvalCommand) : sess.approvalPrompt;
                    if (!sess.approvalCommand.empty() && !sess.approvalPrompt.empty()) {
                        sub += " · " + sess.approvalPrompt;
                    }
                } else {
                    sub = sess.model.empty() ? sess.source : sess.model;
                    if (!sess.stage.empty()) sub += " · " + sess.stage;
                    sub += " · " + formatAiSessionTokens(sess.inputTokens, sess.outputTokens);
                    if (sess.quotaRemainingPct >= 0) {
                        sub += " · 余量 " + std::to_string(sess.quotaRemainingPct) + "%";
                    }
                }
                row.subtitle = std::move(sub);
                row.badge = std::string(aiSessionStatusLabel(sess.status));
                row.value = (sess.progress >= 0) ? static_cast<float>(sess.progress)
                                                 : (sess.status == "completed" ? 100.0f : 50.0f);
                row.danger = (sess.status == "failed" || isAwaiting);
                row.active = (sess.status == "running" || sess.status == "completed");
                row.icon = IconId::Sparkles;
                row.radius = 12.0f;
                YGNodeRef n = yb.addBoundChild(sessCard, std::move(row));
                YGNodeStyleSetHeight(n, 54.0f);

                // Inline 2B action buttons row: Approve / Reject (when awaiting) + Focus Window (when targetable)
                if (isAwaiting || sess.canFocusWindow()) {
                    YGNodeRef itemActRow = yb.addChild(sessCard);
                    YGNodeStyleSetFlexDirection(itemActRow, YGFlexDirectionRow);
                    YGNodeStyleSetGap(itemActRow, YGGutterColumn, 8.0f);
                    if (isAwaiting) {
                        LayoutItem approveBtn{};
                        approveBtn.id = "btn_ai_session_approve_" + sess.id;
                        approveBtn.kind = LayoutItemKind::HeroActionButton;
                        approveBtn.interactive = true;
                        approveBtn.active = true;
                        approveBtn.title = "批准";
                        approveBtn.icon = IconId::Check;
                        approveBtn.radius = 10.0f;
                        YGNodeRef bn = yb.addBoundChild(itemActRow, std::move(approveBtn));
                        YGNodeStyleSetFlexGrow(bn, 1.0f);
                        YGNodeStyleSetHeight(bn, 30.0f);

                        LayoutItem rejectBtn{};
                        rejectBtn.id = "btn_ai_session_reject_" + sess.id;
                        rejectBtn.kind = LayoutItemKind::HeroActionButton;
                        rejectBtn.interactive = true;
                        rejectBtn.danger = true;
                        rejectBtn.title = "拒绝";
                        rejectBtn.icon = IconId::BellOff;
                        rejectBtn.radius = 10.0f;
                        YGNodeRef rn = yb.addBoundChild(itemActRow, std::move(rejectBtn));
                        YGNodeStyleSetFlexGrow(rn, 1.0f);
                        YGNodeStyleSetHeight(rn, 30.0f);
                    }
                    if (sess.canFocusWindow()) {
                        LayoutItem focusBtn{};
                        focusBtn.id = "btn_ai_session_focus_" + sess.id;
                        focusBtn.kind = LayoutItemKind::HeroActionButton;
                        focusBtn.interactive = true;
                        focusBtn.title = "回跳窗口";
                        focusBtn.icon = IconId::Terminal;
                        focusBtn.radius = 10.0f;
                        YGNodeRef fn = yb.addBoundChild(itemActRow, std::move(focusBtn));
                        YGNodeStyleSetFlexGrow(fn, 1.0f);
                        YGNodeStyleSetHeight(fn, 30.0f);
                    }
                }
            }
        } else {
            LayoutItem row{};
            row.id = "ai_session_row_empty";
            row.kind = LayoutItemKind::QuotaSourceRow;
            row.title = "暂无活跃 AI 编码会话";
            row.subtitle = "向 Data/ai-sessions/ 写入 JSON 或调用 aiSessionReport IPC 即可实时上岛";
            row.badge = s.aiSessionMonitor.enabled ? "监听中" : "已关闭";
            row.value = s.aiSessionMonitor.enabled ? 100.0f : 0.0f;
            row.active = s.aiSessionMonitor.enabled;
            row.icon = IconId::Sparkles;
            row.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(sessCard, std::move(row));
            YGNodeStyleSetHeight(n, 52.0f);
        }
    }
}

void appendAiQuotaCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme) {
    const auto& s = state.store.settings();
    {
        // Card 3B-1: AI Quota Monitor (ALL 28 providers + SplitButton)
        YGNodeRef quotaCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(quotaCard, YGFlexDirectionColumn);
        setPadding(quotaCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(quotaCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_ai_quota";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "AI 额度监控与来源";
            card.subtitle =
                "支持 " + std::to_string(quotaProviderCatalog().size()) + " 个提供商 · 凭据由 Windows DPAPI 加密保护";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(quotaCard, std::move(card));
        }

        auto addSwitch = [&](YGNodeRef p, std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(p, std::move(sw));
            YGNodeStyleSetHeight(n, 40.0f);
        };

        addSwitch(quotaCard, "sw_quota_enabled", "启用 AI 额度监控", "定时检测已接入来源的余量并支持上岛展示",
                  s.aiQuotaMonitor.enabled);
        addSwitch(quotaCard, "sw_quota_questions", "Agent 交互问答上岛", "接收 Codex 等本地 Agent 的待确认请求",
                  s.aiQuotaMonitor.codexQuestions);

        // M3E SplitButton: Primary refreshes AI quota, Secondary refreshes AI sessions
        {
            YGNodeRef actRow = yb.addChild(quotaCard);
            YGNodeStyleSetFlexDirection(actRow, YGFlexDirectionRow);
            YGNodeStyleSetAlignItems(actRow, YGAlignCenter);
            YGNodeStyleSetGap(actRow, YGGutterColumn, 8.0f);

            LayoutItem splitBtn{};
            splitBtn.id = "btn_int_refresh";
            splitBtn.splitSecondaryId = "btn_ai_sess_refresh";
            splitBtn.kind = LayoutItemKind::SplitButton;
            splitBtn.interactive = true;
            splitBtn.title = "立即刷新全部额度";
            splitBtn.subtitle = "刷新会话";
            splitBtn.icon = IconId::Refresh;
            splitBtn.active = true;
            splitBtn.radius = theme.radii.buttonPill;
            YGNodeRef sn = yb.addBoundChild(actRow, std::move(splitBtn));
            YGNodeStyleSetWidth(sn, 196.0f);
            YGNodeStyleSetHeight(sn, 36.0f);
        }

        // All 28 AI Quota Providers from quotaProviderCatalog()
        YGNodeRef agentRow = yb.addChild(quotaCard);
        YGNodeStyleSetFlexDirection(agentRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(agentRow, YGWrapWrap);
        YGNodeStyleSetGap(agentRow, YGGutterAll, 7.0f);

        for (const auto& provider : quotaProviderCatalog()) {
            LayoutItem chip{};
            chip.id = "quota_agent_" + std::string(provider.id);
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = s.aiQuotaMonitor.isProviderEnabled(provider.id);
            chip.title = std::string(provider.id == "codex"    ? "Codex"
                                     : provider.id == "claude" ? "Claude"
                                                               : provider.displayName);
            chip.radius = 15.0f;
            const float chipW = std::clamp(static_cast<float>(chip.title.size()) * 7.2f + 26.0f, 76.0f, 152.0f);
            YGNodeRef n = yb.addBoundChild(agentRow, std::move(chip));
            YGNodeStyleSetWidth(n, chipW);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Threshold sliders + Currency
        auto addSlider = [&](YGNodeRef p, std::string id, std::string title, IconId icon, float val, float minV,
                             float maxV, std::string valText) {
            LayoutItem sl{};
            sl.id = std::move(id);
            sl.kind = LayoutItemKind::ThickSlider;
            sl.interactive = true;
            sl.title = std::move(title);
            sl.icon = icon;
            sl.value = val;
            sl.minValue = minV;
            sl.maxValue = maxV;
            sl.valueText = std::move(valText);
            sl.radius = theme.radii.sliderTrack;
            YGNodeRef n = yb.addBoundChild(p, std::move(sl));
            YGNodeStyleSetHeight(n, 44.0f);
        };

        addSlider(quotaCard, "slider_quota_5h", "5 小时低额提醒", IconId::SparkGauge,
                  static_cast<float>(s.aiQuotaMonitor.fiveHourThreshold), 5.0f, 95.0f,
                  "≤ " + std::to_string(s.aiQuotaMonitor.fiveHourThreshold) + "%");
        addSlider(quotaCard, "slider_quota_weekly", "每周低额提醒", IconId::Calendar,
                  static_cast<float>(s.aiQuotaMonitor.weeklyThreshold), 5.0f, 95.0f,
                  "≤ " + std::to_string(s.aiQuotaMonitor.weeklyThreshold) + "%");

        {
            LayoutItem seg{};
            seg.id = "seg_quota_currency";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "中转站余额结算货币";
            seg.options = {"USD ($)", "CNY (¥)"};
            seg.selectedIndex = (s.aiQuotaMonitor.relayCurrency == "CNY") ? 1 : 0;
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(quotaCard, std::move(seg));
            YGNodeStyleSetHeight(n, 56.0f);
        }

        // Active Quota Readings / Masked Sources (up to 4 rows)
        if (!state.live.aiQuotaReadings.empty()) {
            const std::size_t maxRows = std::min<std::size_t>(state.live.aiQuotaReadings.size(), 4);
            for (std::size_t i = 0; i < maxRows; ++i) {
                const auto& r = state.live.aiQuotaReadings[i];
                LayoutItem row{};
                row.id = "quota_row_" + std::to_string(i);
                row.kind = LayoutItemKind::QuotaSourceRow;
                row.title = r.name.empty() ? std::string(quotaProviderDisplayName(r.provider)) : r.name;
                row.subtitle = (r.plan.empty() ? "DPAPI 加密凭据" : r.plan) + " · " + r.detail;
                row.badge = r.needsAuth ? "需重授" : (r.percent >= 0 ? (std::to_string(r.percent) + "%") : "就绪");
                row.value = r.percent >= 0 ? static_cast<float>(r.percent) : 0.0f;
                row.danger = r.needsAuth;
                row.active = !r.needsAuth && r.percent >= s.aiQuotaMonitor.fiveHourThreshold;
                row.icon = IconId::Shield;
                row.radius = 12.0f;
                YGNodeRef n = yb.addBoundChild(quotaCard, std::move(row));
                YGNodeStyleSetHeight(n, 52.0f);
            }
        } else {
            LayoutItem row{};
            row.id = "quota_row_empty";
            row.kind = LayoutItemKind::QuotaSourceRow;
            row.title = "本地 Agent 零配置检测";
            row.subtitle = "所有 API 密钥均经 DPAPI 加密脱敏 · 无明文落盘";
            row.badge = s.aiQuotaMonitor.enabled ? "已就绪" : "待启用";
            row.value = s.aiQuotaMonitor.enabled ? 100.0f : 0.0f;
            row.active = s.aiQuotaMonitor.enabled;
            row.icon = IconId::Shield;
            row.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(quotaCard, std::move(row));
            YGNodeStyleSetHeight(n, 52.0f);
        }
    }
}

void appendMailboxInboxCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                            const ThemeTokens& theme, std::string_view locale) {
    (void)locale;
    const int unreadCount =
        std::max(state.live.unreadNotificationCount, countUnreadInboxItems(state.live.notificationHistory));
    // 4. Full-Width Bento Card: Local Mailbox & Notification Inbox
    {
        YGNodeRef inboxCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(inboxCard, YGFlexDirectionColumn);
        setPadding(inboxCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(inboxCard, YGGutterRow, 12.0f);
        {
            LayoutItem card{};
            card.id = "card_mailbox_inbox";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "本地邮箱与通知收件箱";
            card.subtitle = "近期系统通知、验证码、待办与设备提醒 · 与 island-core 实时双向同步";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(inboxCard, std::move(card));
        }

        // Filter Chips + Clear/Mark-All Action Row
        YGNodeRef barRow = yb.addChild(inboxCard);
        YGNodeStyleSetFlexDirection(barRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(barRow, YGWrapWrap);
        YGNodeStyleSetAlignItems(barRow, YGAlignCenter);
        YGNodeStyleSetGap(barRow, YGGutterAll, 8.0f);

        struct InboxCatMeta {
            const char* id;
            InboxFilter filter;
            std::string label;
            float width;
        };
        const InboxCatMeta cats[] = {
            {"inbox_cat_all", InboxFilter::All, "全部 (" + std::to_string(state.live.notificationHistory.size()) + ")",
             90.0f},
            {"inbox_cat_unread", InboxFilter::Unread, "未读 (" + std::to_string(unreadCount) + ")", 90.0f},
            {"inbox_cat_notice", InboxFilter::Notice, "应用通知", 86.0f},
            {"inbox_cat_todo", InboxFilter::Todo, "待办", 66.0f},
            {"inbox_cat_timer", InboxFilter::Timer, "计时", 66.0f},
            {"inbox_cat_device", InboxFilter::Device, "设备", 66.0f},
        };
        for (const auto& cm : cats) {
            LayoutItem chip{};
            chip.id = cm.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = (state.inboxFilter == cm.filter);
            chip.title = cm.label;
            chip.radius = 16.0f;
            YGNodeRef n = yb.addBoundChild(barRow, std::move(chip));
            YGNodeStyleSetWidth(n, cm.width);
            YGNodeStyleSetHeight(n, 32.0f);
        }

        YGNodeRef barSpacer = yb.addChild(barRow);
        YGNodeStyleSetFlexGrow(barSpacer, 1.0f);

        {
            LayoutItem markBtn{};
            markBtn.id = "btn_inbox_mark_all";
            markBtn.kind = LayoutItemKind::HeroActionButton;
            markBtn.interactive = true;
            markBtn.title = "全部已读";
            markBtn.icon = IconId::Check;
            markBtn.active = false;
            markBtn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(barRow, std::move(markBtn));
            YGNodeStyleSetWidth(n, 104.0f);
            YGNodeStyleSetHeight(n, 32.0f);
        }
        {
            LayoutItem clrBtn{};
            clrBtn.id = "btn_inbox_clear";
            clrBtn.kind = LayoutItemKind::HeroActionButton;
            clrBtn.interactive = true;
            clrBtn.title = "清空记录";
            clrBtn.icon = IconId::Trash;
            clrBtn.active = false;
            clrBtn.danger = true;
            clrBtn.radius = theme.radii.buttonPill;
            YGNodeRef n = yb.addBoundChild(barRow, std::move(clrBtn));
            YGNodeStyleSetWidth(n, 104.0f);
            YGNodeStyleSetHeight(n, 32.0f);
        }

        const auto filtered = filterInboxItems(state.live.notificationHistory, state.inboxFilter);
        if (filtered.empty()) {
            LayoutItem emptyRow{};
            emptyRow.id = "inbox_empty";
            emptyRow.kind = LayoutItemKind::InboxMessageRow;
            emptyRow.title = "当前分类暂无通知或邮件消息";
            emptyRow.subtitle = "新收到的系统通知、邮箱验证码或待办提醒将自动同步至此";
            emptyRow.badge = "已同步";
            emptyRow.icon = IconId::Inbox;
            emptyRow.active = false;
            emptyRow.radius = theme.radii.innerTile;
            YGNodeRef n = yb.addBoundChild(inboxCard, std::move(emptyRow));
            YGNodeStyleSetHeight(n, 68.0f);
        } else {
            const std::size_t maxShown = std::min<std::size_t>(filtered.size(), 8);
            for (std::size_t i = 0; i < maxShown; ++i) {
                const auto* msg = filtered[i];
                YGNodeRef rowNode = yb.addChild(inboxCard);
                YGNodeStyleSetFlexDirection(rowNode, YGFlexDirectionRow);
                YGNodeStyleSetAlignItems(rowNode, YGAlignCenter);
                YGNodeStyleSetJustifyContent(rowNode, YGJustifyFlexEnd);
                setPadding(rowNode, 14.0f, 10.0f, 12.0f, 10.0f);
                YGNodeStyleSetGap(rowNode, YGGutterColumn, 8.0f);
                YGNodeStyleSetHeight(rowNode, 68.0f);

                IconId kindIcon = IconId::Bell;
                if (msg->kind == "todo" || msg->kind == "automation")
                    kindIcon = IconId::Calendar;
                else if (msg->kind == "timer")
                    kindIcon = IconId::Clock;
                else if (msg->kind == "device")
                    kindIcon = IconId::Integrations;
                else if (msg->appName.contains("邮箱") || msg->appName.contains("Mail")) {
                    kindIcon = IconId::Mail;
                }

                LayoutItem rowItem{};
                rowItem.id = "inbox_row_" + msg->id;
                rowItem.kind = LayoutItemKind::InboxMessageRow;
                rowItem.widgetId = msg->id;
                rowItem.title = msg->title.empty() ? "系统通知" : msg->title;
                rowItem.subtitle = msg->body;
                const std::string srcApp = msg->appName.empty() ? std::string(inboxKindLabel(msg->kind)) : msg->appName;
                rowItem.valueText = srcApp + " · " + (msg->clock.empty() ? msg->date : msg->clock);
                rowItem.badge = msg->unread ? "未读" : std::string(inboxKindLabel(msg->kind));
                rowItem.active = msg->unread;
                rowItem.icon = kindIcon;
                rowItem.radius = theme.radii.innerTile;
                yb.bindExisting(rowNode, std::move(rowItem));

                if (msg->unread) {
                    LayoutItem readBtn{};
                    readBtn.id = "inbox_read_" + msg->id;
                    readBtn.kind = LayoutItemKind::WidgetIconButton;
                    readBtn.interactive = true;
                    readBtn.widgetId = msg->id;
                    readBtn.icon = IconId::Check;
                    readBtn.active = true;
                    readBtn.radius = 10.0f;
                    YGNodeRef rn = yb.addBoundChild(rowNode, std::move(readBtn));
                    YGNodeStyleSetWidth(rn, 32.0f);
                    YGNodeStyleSetHeight(rn, 32.0f);
                }
                {
                    LayoutItem delBtn{};
                    delBtn.id = "inbox_dismiss_" + msg->id;
                    delBtn.kind = LayoutItemKind::WidgetIconButton;
                    delBtn.interactive = true;
                    delBtn.widgetId = msg->id;
                    delBtn.icon = IconId::Trash;
                    delBtn.danger = true;
                    delBtn.radius = 10.0f;
                    YGNodeRef dn = yb.addBoundChild(rowNode, std::move(delBtn));
                    YGNodeStyleSetWidth(dn, 32.0f);
                    YGNodeStyleSetHeight(dn, 32.0f);
                }
            }
        }
    }
}

void appendQuotaCustomSourceCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                                 const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    {
        // Custom AI Quota API Source
        YGNodeRef customQuotaCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(customQuotaCard, YGFlexDirectionColumn);
        setPadding(customQuotaCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(customQuotaCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(customQuotaCard, 1.0f);
            YGNodeStyleSetFlexBasis(customQuotaCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_quota_custom_source";
            card.kind = LayoutItemKind::BentoCard;
            card.title = tr(locale, "cc.integrations.quota_custom_title", "自定义 AI 额度 API 来源");
            card.subtitle =
                tr(locale, "cc.integrations.quota_custom_sub", "添加第三方中转站或自定义端点 · 密钥仅脱敏保存");
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(customQuotaCard, std::move(card));
        }

        if (!s.aiQuotaSources.empty()) {
            const std::size_t maxCustom = std::min<std::size_t>(s.aiQuotaSources.size(), 4);
            for (std::size_t i = 0; i < maxCustom; ++i) {
                const auto& src = s.aiQuotaSources[i];
                YGNodeRef srcRow = yb.addChild(customQuotaCard);
                YGNodeStyleSetFlexDirection(srcRow, YGFlexDirectionRow);
                YGNodeStyleSetAlignItems(srcRow, YGAlignCenter);
                YGNodeStyleSetGap(srcRow, YGGutterColumn, 8.0f);

                LayoutItem row{};
                row.id = "custom_quota_src_" + src.id;
                row.kind = LayoutItemKind::QuotaSourceRow;
                row.title = src.name.empty() ? src.id : src.name;
                row.subtitle = (src.site.empty() ? src.provider : src.site) +
                               (src.maskedCredential.empty() ? std::string{} : (" · " + src.maskedCredential));
                row.badge = tr(locale, "cc.common.enabled", "已启用");
                row.value = 100.0f;
                row.active = true;
                row.icon = IconId::Shield;
                row.radius = 12.0f;
                YGNodeRef rn = yb.addBoundChild(srcRow, std::move(row));
                YGNodeStyleSetFlexGrow(rn, 1.0f);
                YGNodeStyleSetFlexBasis(rn, 0.0f);
                YGNodeStyleSetHeight(rn, 50.0f);

                LayoutItem rmBtn{};
                rmBtn.id = "btn_quota_remove_" + src.id;
                rmBtn.kind = LayoutItemKind::WidgetIconButton;
                rmBtn.interactive = true;
                rmBtn.danger = true;
                rmBtn.icon = IconId::Trash;
                rmBtn.radius = 10.0f;
                YGNodeRef dn = yb.addBoundChild(srcRow, std::move(rmBtn));
                YGNodeStyleSetWidth(dn, 32.0f);
                YGNodeStyleSetHeight(dn, 32.0f);
                YGNodeStyleSetFlexShrink(dn, 0.0f);
            }
        }

        {
            LayoutItem nameIn = makeTextInputItem(
                "input_quota_source_name", state.customQuotaNameInput,
                tr(locale, "cc.integrations.quota_name_placeholder", "自定义来源名称（如 OpenAI Relay）"),
                IconId::SparkGauge);
            YGNodeRef n1 = yb.addBoundChild(customQuotaCard, std::move(nameIn));
            YGNodeStyleSetHeight(n1, 36.0f);

            LayoutItem endpointIn = makeTextInputItem(
                "input_quota_source_endpoint", state.customQuotaEndpointInput,
                tr(locale, "cc.integrations.quota_endpoint_placeholder", "API 端点（如 https://api.example.com/v1）"),
                IconId::Terminal);
            YGNodeRef n2 = yb.addBoundChild(customQuotaCard, std::move(endpointIn));
            YGNodeStyleSetHeight(n2, 36.0f);

            YGNodeRef keyRow = yb.addChild(customQuotaCard);
            YGNodeStyleSetFlexDirection(keyRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(keyRow, YGWrapWrap);
            YGNodeStyleSetAlignItems(keyRow, YGAlignCenter);
            YGNodeStyleSetGap(keyRow, YGGutterAll, 8.0f);

            LayoutItem keyIn =
                makeTextInputItem("input_quota_source_key", state.customQuotaKeyInput,
                                  tr(locale, "cc.integrations.quota_key_placeholder", "API 密钥（仅加密/脱敏保存）"),
                                  IconId::Shield, true);
            YGNodeRef n3 = yb.addBoundChild(keyRow, std::move(keyIn));
            YGNodeStyleSetFlexGrow(n3, 1.0f);
            YGNodeStyleSetFlexBasis(n3, 0.0f);
            YGNodeStyleSetMinWidth(n3, 150.0f);
            YGNodeStyleSetHeight(n3, 36.0f);

            LayoutItem addBtn{};
            addBtn.id = "btn_quota_add_source";
            addBtn.kind = LayoutItemKind::HeroActionButton;
            addBtn.interactive = true;
            addBtn.active = true;
            addBtn.title = tr(locale, "cc.integrations.quota_add_source", "添加来源");
            addBtn.icon = IconId::Check;
            addBtn.radius = 12.0f;
            YGNodeRef bn = yb.addBoundChild(keyRow, std::move(addBtn));
            YGNodeStyleSetWidth(bn, 118.0f);
            YGNodeStyleSetHeight(bn, 36.0f);
            YGNodeStyleSetFlexShrink(bn, 0.0f);
        }
    }
}

void appendImapCredentialsCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                               const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    {
        // IMAP Mailbox Account Credentials
        YGNodeRef imapCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(imapCard, YGFlexDirectionColumn);
        setPadding(imapCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(imapCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(imapCard, 1.0f);
            YGNodeStyleSetFlexBasis(imapCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_imap_credentials";
            card.kind = LayoutItemKind::BentoCard;
            card.title = tr(locale, "cc.integrations.imap_title", "IMAP 邮箱账号配置");
            card.subtitle = tr(locale, "cc.integrations.imap_sub", "只读拉取新邮件与验证码 · 密码永不以明文落盘");
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(imapCard, std::move(card));
        }

        {
            LayoutItem srvIn = makeTextInputItem(
                "input_imap_server", state.imapServerInput,
                tr(locale, "cc.integrations.imap_server_placeholder", "IMAP 服务器（如 imap.gmail.com:993）"),
                IconId::Mail);
            YGNodeRef n1 = yb.addBoundChild(imapCard, std::move(srvIn));
            YGNodeStyleSetHeight(n1, 36.0f);

            LayoutItem addrIn = makeTextInputItem(
                "input_imap_address", state.imapAddressInput,
                tr(locale, "cc.integrations.imap_address_placeholder", "邮箱账号（如 name@example.com）"),
                IconId::Inbox);
            YGNodeRef n2 = yb.addBoundChild(imapCard, std::move(addrIn));
            YGNodeStyleSetHeight(n2, 36.0f);

            YGNodeRef pwdRow = yb.addChild(imapCard);
            YGNodeStyleSetFlexDirection(pwdRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(pwdRow, YGWrapWrap);
            YGNodeStyleSetAlignItems(pwdRow, YGAlignCenter);
            YGNodeStyleSetGap(pwdRow, YGGutterAll, 8.0f);

            const std::string pwdPlaceholder =
                (s.imapAccount.hasPassword && state.imapPasswordInput.value.empty())
                    ? tr(locale, "cc.integrations.imap_password_saved", "已加密保存（输入新密码可更新）")
                    : tr(locale, "cc.integrations.imap_password_placeholder", "应用专用密码 / 授权码");
            LayoutItem pwdIn =
                makeTextInputItem("input_imap_password", state.imapPasswordInput, pwdPlaceholder, IconId::Shield, true);
            YGNodeRef n3 = yb.addBoundChild(pwdRow, std::move(pwdIn));
            YGNodeStyleSetFlexGrow(n3, 1.0f);
            YGNodeStyleSetFlexBasis(n3, 0.0f);
            YGNodeStyleSetMinWidth(n3, 150.0f);
            YGNodeStyleSetHeight(n3, 36.0f);

            LayoutItem saveBtn{};
            saveBtn.id = "btn_imap_save";
            saveBtn.kind = LayoutItemKind::HeroActionButton;
            saveBtn.interactive = true;
            saveBtn.active = true;
            saveBtn.title = tr(locale, "cc.integrations.imap_save", "保存邮箱");
            saveBtn.icon = IconId::Check;
            saveBtn.radius = 12.0f;
            YGNodeRef bn = yb.addBoundChild(pwdRow, std::move(saveBtn));
            YGNodeStyleSetWidth(bn, 104.0f);
            YGNodeStyleSetHeight(bn, 36.0f);
            YGNodeStyleSetFlexShrink(bn, 0.0f);
        }
    }
}

void appendImAggregatorCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                            const ThemeTokens& theme, std::string_view locale) {
    (void)locale;
    const auto& s = state.store.settings();
    // 5. Full-Width Bento Card: IM Message Aggregator (WeChat / QQ / Discord / Telegram)
    {
        YGNodeRef imCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(imCard, YGFlexDirectionColumn);
        setPadding(imCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(imCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_im_aggregator";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "IM 消息聚合（微信 / QQ / 钉钉 / 飞书 / Discord / Telegram）";
            if (!state.live.imFeedback.empty()) {
                card.subtitle = state.live.imFeedback;
            } else {
                card.subtitle = "按来源与会话聚合高频消息 · 支持防刷屏合并、隐私隐藏正文与一键回跳窗口";
            }
            if (!s.imAggregator.enabled) {
                card.badge = "已关闭";
            } else if (state.live.imTotalUnread > 0) {
                card.badge = std::to_string(state.live.imTotalUnread) + " 条未读";
            } else {
                card.badge = "监听中";
            }
            card.icon = IconId::Bell;
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(imCard, std::move(card));
        }

        auto addSwitch = [&](YGNodeRef parent, std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(parent, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        };

        addSwitch(imCard, "sw_im_agg_enabled", "启用 IM 消息聚合",
                  "匹配微信 / QQ / 钉钉 / 飞书 / Discord / Telegram 通知并自动聚合至灵动岛", s.imAggregator.enabled);

        YGNodeRef imSrcRow = yb.addChild(imCard);
        YGNodeStyleSetFlexDirection(imSrcRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(imSrcRow, YGWrapWrap);
        YGNodeStyleSetGap(imSrcRow, YGGutterColumn, 8.0f);
        YGNodeStyleSetGap(imSrcRow, YGGutterRow, 8.0f);
        struct ImSrcChip {
            const char* id;
            const char* label;
            bool active;
            float width;
        };
        const ImSrcChip imChips[] = {
            {"im_agg_src_wechat", "微信", s.imAggregator.wechat, 78.0f},
            {"im_agg_src_qq", "QQ", s.imAggregator.qq, 72.0f},
            {"im_agg_src_dingtalk", "钉钉", s.imAggregator.dingTalkEnabled, 78.0f},
            {"im_agg_src_feishu", "飞书", s.imAggregator.feishuEnabled, 78.0f},
            {"im_agg_src_discord", "Discord", s.imAggregator.discord, 92.0f},
            {"im_agg_src_telegram", "Telegram", s.imAggregator.telegram, 96.0f},
        };
        for (const auto& sc : imChips) {
            LayoutItem chip{};
            chip.id = sc.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = sc.active;
            chip.title = sc.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(imSrcRow, std::move(chip));
            YGNodeStyleSetWidth(n, sc.width);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        addSwitch(imCard, "sw_im_agg_privacy", "隐私模式（隐藏消息正文）",
                  "开启后灵动岛胶囊与卡片仅显示来源与未读数，隐藏具体聊天正文", s.imAggregator.privacyMode);

        addSwitch(imCard, "sw_im_agg_uia_body", "UIA 轻量正文抓取（微信 / 钉钉 / 飞书）",
                  "后台低频读取未发系统 Toast 的 IM 会话列表正文与未读数，不阻塞界面", s.imAggregator.uiaBodyCapture);

        {
            LayoutItem sl{};
            sl.id = "slider_im_agg_merge_window";
            sl.kind = LayoutItemKind::ThickSlider;
            sl.interactive = true;
            sl.title = "同会话防刷屏合并窗口";
            sl.icon = IconId::Clock;
            sl.minValue = 0.0f;
            sl.maxValue = 60.0f;
            sl.value = static_cast<float>(std::min(s.imAggregator.mergeWindowSeconds, 60));
            sl.valueText = formatImMergeWindow(s.imAggregator.mergeWindowSeconds);
            sl.radius = theme.radii.sliderTrack;
            YGNodeRef n = yb.addBoundChild(imCard, std::move(sl));
            YGNodeStyleSetHeight(n, 46.0f);
        }

        // Action row: Mark all read + Clear read
        YGNodeRef imActRow = yb.addChild(imCard);
        YGNodeStyleSetFlexDirection(imActRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(imActRow, YGGutterColumn, 8.0f);
        {
            LayoutItem markAllBtn{};
            markAllBtn.id = "btn_im_agg_mark_all_read";
            markAllBtn.kind = LayoutItemKind::HeroActionButton;
            markAllBtn.interactive = true;
            markAllBtn.active = state.live.imTotalUnread > 0;
            markAllBtn.title = "全部已读";
            markAllBtn.icon = IconId::Check;
            markAllBtn.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(imActRow, std::move(markAllBtn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);

            LayoutItem clearBtn{};
            clearBtn.id = "btn_im_agg_clear_read";
            clearBtn.kind = LayoutItemKind::HeroActionButton;
            clearBtn.interactive = true;
            clearBtn.title = "清理已读";
            clearBtn.icon = IconId::Trash;
            clearBtn.radius = 12.0f;
            YGNodeRef cn = yb.addBoundChild(imActRow, std::move(clearBtn));
            YGNodeStyleSetFlexGrow(cn, 1.0f);
            YGNodeStyleSetHeight(cn, 34.0f);
        }

        // Aggregated conversations list (up to 4 items)
        if (!state.live.imConversations.empty()) {
            const std::size_t maxIm = std::min<std::size_t>(state.live.imConversations.size(), 4);
            for (std::size_t i = 0; i < maxIm; ++i) {
                const auto& conv = state.live.imConversations[i];
                LayoutItem row{};
                row.id = "im_agg_row_" + conv.id;
                row.kind = LayoutItemKind::QuotaSourceRow;
                row.interactive = true;
                row.title = "[" + conv.sourceLabel + "] " + conv.conversation;
                if (s.imAggregator.privacyMode) {
                    row.subtitle = conv.unreadCount > 0 ? (std::to_string(conv.unreadCount) + " 条未读消息（隐私保护）")
                                                        : "已读会话（隐私保护）";
                } else {
                    row.subtitle = conv.displayPreview.empty() ? conv.preview : conv.displayPreview;
                }
                row.badge = conv.unreadCount > 0 ? (std::to_string(conv.unreadCount) + " 未读") : "已读";
                row.value = conv.unreadCount > 0 ? 100.0f : 0.0f;
                row.active = conv.unreadCount > 0;
                row.icon = IconId::Bell;
                row.radius = 12.0f;
                YGNodeRef n = yb.addBoundChild(imCard, std::move(row));
                YGNodeStyleSetHeight(n, 52.0f);

                YGNodeRef convActRow = yb.addChild(imCard);
                YGNodeStyleSetFlexDirection(convActRow, YGFlexDirectionRow);
                YGNodeStyleSetGap(convActRow, YGGutterColumn, 8.0f);
                {
                    LayoutItem focusBtn{};
                    focusBtn.id = "btn_im_agg_focus_" + conv.id;
                    focusBtn.kind = LayoutItemKind::HeroActionButton;
                    focusBtn.interactive = true;
                    focusBtn.title = "回跳窗口";
                    focusBtn.icon = IconId::Terminal;
                    focusBtn.radius = 10.0f;
                    YGNodeRef fn = yb.addBoundChild(convActRow, std::move(focusBtn));
                    YGNodeStyleSetFlexGrow(fn, 1.0f);
                    YGNodeStyleSetHeight(fn, 30.0f);

                    if (conv.unreadCount > 0) {
                        LayoutItem readBtn{};
                        readBtn.id = "btn_im_agg_read_" + conv.id;
                        readBtn.kind = LayoutItemKind::HeroActionButton;
                        readBtn.interactive = true;
                        readBtn.active = true;
                        readBtn.title = "标记已读";
                        readBtn.icon = IconId::Check;
                        readBtn.radius = 10.0f;
                        YGNodeRef rn = yb.addBoundChild(convActRow, std::move(readBtn));
                        YGNodeStyleSetFlexGrow(rn, 1.0f);
                        YGNodeStyleSetHeight(rn, 30.0f);
                    }
                }
            }
        } else {
            LayoutItem row{};
            row.id = "im_agg_row_empty";
            row.kind = LayoutItemKind::QuotaSourceRow;
            row.title = "暂无聚合的 IM 消息";
            row.subtitle = "收到微信 / QQ / 钉钉 / 飞书 / Discord / Telegram 新消息时将自动聚合展示";
            row.badge = s.imAggregator.enabled ? "监听中" : "已关闭";
            row.value = s.imAggregator.enabled ? 100.0f : 0.0f;
            row.active = s.imAggregator.enabled;
            row.icon = IconId::Bell;
            row.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(imCard, std::move(row));
            YGNodeStyleSetHeight(n, 52.0f);
        }
    }
}

void appendUnreadInboxCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                           const ThemeTokens& theme) {
    const auto& s = state.store.settings();
    // 8. Full-Width Bento Card: Unified Unread Inbox (Step 6)
    {
        YGNodeRef uiCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(uiCard, YGFlexDirectionColumn);
        setPadding(uiCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(uiCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_unread_inbox";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "未读收件箱";
            card.subtitle = formatUnreadInboxSummary(state.live.unreadInbox, s.unreadInbox);
            card.badge = state.live.unreadInbox.totalUnread > 0
                             ? (std::to_string(state.live.unreadInbox.totalUnread) + " 条未读")
                             : "全部已读";
            card.icon = IconId::Mail;
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(uiCard, std::move(card));
        }

        {
            LayoutItem sw{};
            sw.id = "sw_unread_inbox_enabled";
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = "启用统一未读收件箱";
            sw.subtitle = "汇总 IM、系统通知、邮件与插件卡片未读条目，勿扰期间静默收集并在退出后统一浏览";
            sw.active = s.unreadInbox.enabled;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(uiCard, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        }

        // Per-source filter chips with live unread counts
        YGNodeRef srcRow = yb.addChild(uiCard);
        YGNodeStyleSetFlexDirection(srcRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(srcRow, YGWrapWrap);
        YGNodeStyleSetGap(srcRow, YGGutterColumn, 8.0f);
        YGNodeStyleSetGap(srcRow, YGGutterRow, 8.0f);

        struct InboxSrcChip {
            const char* id;
            std::string label;
            bool active;
            float width;
        };
        const InboxSrcChip srcChips[] = {
            {"unread_inbox_src_im", "IM 消息 (" + std::to_string(state.live.unreadInbox.imUnread) + ")",
             s.unreadInbox.includeIm, 118.0f},
            {"unread_inbox_src_system", "系统通知 (" + std::to_string(state.live.unreadInbox.systemUnread) + ")",
             s.unreadInbox.includeSystem, 126.0f},
            {"unread_inbox_src_mail", "邮件提醒 (" + std::to_string(state.live.unreadInbox.mailUnread) + ")",
             s.unreadInbox.includeMail, 126.0f},
            {"unread_inbox_src_plugin", "插件卡片 (" + std::to_string(state.live.unreadInbox.pluginUnread) + ")",
             s.unreadInbox.includePlugin, 126.0f},
        };
        for (const auto& sc : srcChips) {
            LayoutItem chip{};
            chip.id = sc.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = sc.active;
            chip.title = sc.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(srcRow, std::move(chip));
            YGNodeStyleSetWidth(n, sc.width);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Action row: Mark all read + Clear read
        YGNodeRef uiActRow = yb.addChild(uiCard);
        YGNodeStyleSetFlexDirection(uiActRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(uiActRow, YGGutterColumn, 8.0f);
        {
            LayoutItem markAllBtn{};
            markAllBtn.id = "btn_unread_inbox_mark_all_read";
            markAllBtn.kind = LayoutItemKind::HeroActionButton;
            markAllBtn.interactive = true;
            markAllBtn.active = state.live.unreadInbox.totalUnread > 0;
            markAllBtn.title = "一键全部已读";
            markAllBtn.icon = IconId::Check;
            markAllBtn.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(uiActRow, std::move(markAllBtn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);

            LayoutItem clearBtn{};
            clearBtn.id = "btn_unread_inbox_clear_read";
            clearBtn.kind = LayoutItemKind::HeroActionButton;
            clearBtn.interactive = true;
            clearBtn.title = "清理已读条目";
            clearBtn.icon = IconId::Trash;
            clearBtn.radius = 12.0f;
            YGNodeRef cn = yb.addBoundChild(uiActRow, std::move(clearBtn));
            YGNodeStyleSetFlexGrow(cn, 1.0f);
            YGNodeStyleSetHeight(cn, 34.0f);
        }
    }
}

} // namespace

void appendPluginCardsCard(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                           const ThemeTokens& theme) {
    const auto& s = state.store.settings();
    // 7. Full-Width Bento Card: Lightweight Plugins & Custom Cards (Step 5)
    {
        YGNodeRef plCard = yb.addChild(contentCol);
        YGNodeStyleSetFlexDirection(plCard, YGFlexDirectionColumn);
        setPadding(plCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(plCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_plugin_cards";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "轻量插件与自定义卡片";
            card.subtitle = "扫描 Data/plugins 本地清单并接收 Named Pipe 扩展卡片推送与操作回调";
            card.badge = std::to_string(state.live.pluginManifests.size()) + " 个插件 · " +
                         std::to_string(state.live.activePluginCards.size()) + " 张活跃卡片";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(plCard, std::move(card));
        }

        // Plugins directory summary + Rescan button
        YGNodeRef dirRow = yb.addChild(plCard);
        YGNodeStyleSetFlexDirection(dirRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(dirRow, YGGutterColumn, 10.0f);
        YGNodeStyleSetAlignItems(dirRow, YGAlignCenter);
        {
            LayoutItem dirInfo{};
            dirInfo.id = "plugin_cards_dir_info";
            dirInfo.kind = LayoutItemKind::QuotaSourceRow;
            dirInfo.title = "本地插件目录";
            dirInfo.subtitle = state.live.pluginsDirectory.empty() ? "Data/plugins/<plugin-id>/manifest.json"
                                                                   : state.live.pluginsDirectory;
            dirInfo.badge = state.live.connected ? "IPC 同步中" : "离线扫描";
            dirInfo.value = state.live.connected ? 100.0f : 50.0f;
            dirInfo.active = state.live.connected;
            dirInfo.icon = IconId::Integrations;
            dirInfo.radius = 12.0f;
            YGNodeRef dn = yb.addBoundChild(dirRow, std::move(dirInfo));
            YGNodeStyleSetFlexGrow(dn, 1.0f);
            YGNodeStyleSetFlexBasis(dn, 0.0f);
            YGNodeStyleSetHeight(dn, 50.0f);

            LayoutItem reloadBtn{};
            reloadBtn.id = "btn_plugins_reload";
            reloadBtn.kind = LayoutItemKind::HeroActionButton;
            reloadBtn.interactive = true;
            reloadBtn.active = true;
            reloadBtn.title = "重新扫描插件";
            reloadBtn.icon = IconId::Refresh;
            reloadBtn.radius = 12.0f;
            YGNodeRef rn = yb.addBoundChild(dirRow, std::move(reloadBtn));
            YGNodeStyleSetWidth(rn, 138.0f);
            YGNodeStyleSetHeight(rn, 36.0f);
        }

        if (!state.live.pluginManifests.empty()) {
            const std::size_t maxPlugins = std::min<std::size_t>(state.live.pluginManifests.size(), 6);
            for (std::size_t i = 0; i < maxPlugins; ++i) {
                const auto& pm = state.live.pluginManifests[i];
                const bool en = s.plugins.isEnabled(pm.id, pm.enabled);
                const std::string title =
                    (pm.name.empty() ? pm.id : pm.name) + (pm.version.empty() ? "" : (" v" + pm.version));
                std::string sub;
                if (!pm.error.empty()) {
                    sub = "清单异常：" + pm.error;
                } else {
                    sub = formatPermissionsSummary(pm.permissions);
                    if (pm.activeCardCount > 0) {
                        sub += " · " + std::to_string(pm.activeCardCount) + " 张活跃卡片";
                    } else if (!pm.author.empty()) {
                        sub += " · " + pm.author;
                    }
                }
                LayoutItem sw{};
                sw.id = "sw_plugin_card_" + pm.id;
                sw.kind = LayoutItemKind::SwitchRow;
                sw.interactive = true;
                sw.title = title;
                sw.subtitle = sub;
                sw.active = en && pm.error.empty();
                sw.radius = 12.0f;
                YGNodeRef sn = yb.addBoundChild(plCard, std::move(sw));
                YGNodeStyleSetHeight(sn, 42.0f);
            }
        } else {
            LayoutItem emptyRow{};
            emptyRow.id = "plugin_cards_empty";
            emptyRow.kind = LayoutItemKind::QuotaSourceRow;
            emptyRow.title = "尚未发现本地轻量插件";
            emptyRow.subtitle = "在 Data/plugins/<plugin-id>/manifest.json 放置清单或通过 Named Pipe 推送自定义卡片";
            emptyRow.badge = "待接入";
            emptyRow.value = 0.0f;
            emptyRow.icon = IconId::Integrations;
            emptyRow.radius = 12.0f;
            YGNodeRef en = yb.addBoundChild(plCard, std::move(emptyRow));
            YGNodeStyleSetHeight(en, 52.0f);
        }

        if (!state.live.activePluginCards.empty()) {
            const std::size_t maxCards = std::min<std::size_t>(state.live.activePluginCards.size(), 4);
            for (std::size_t i = 0; i < maxCards; ++i) {
                const auto& c = state.live.activePluginCards[i];
                LayoutItem crow{};
                crow.id = "plugin_card_row_" + c.pluginId + "_" + c.cardId;
                crow.kind = LayoutItemKind::QuotaSourceRow;
                crow.title = "[" + c.pluginId + "] " + c.title;
                crow.subtitle = c.subtitle.empty() ? c.compactText : c.subtitle;
                crow.badge = c.badge.empty() ? "活跃中" : c.badge;
                crow.value = c.progress >= 0.0 ? static_cast<float>(c.progress * 100.0) : 100.0f;
                crow.active = true;
                crow.icon = IconId::Island;
                crow.radius = 12.0f;
                YGNodeRef cn = yb.addBoundChild(plCard, std::move(crow));
                YGNodeStyleSetHeight(cn, 50.0f);
            }
        }
    }
}

void buildNotificationsDevicesPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                                   const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    const int unreadCount =
        std::max(state.live.unreadNotificationCount, countUnreadInboxItems(state.live.notificationHistory));

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.notifications_devices", "通知与设备");
        hdr.subtitle = "通知转发与过滤规则、蓝牙与外设提醒、IM 消息聚合及统一未读收件箱";
        if (s.pauseNotifications) {
            hdr.badge = "免打扰已开启";
            hdr.active = false;
        } else if (!s.notificationsEnabled) {
            hdr.badge = "通知接管已暂停";
            hdr.active = false;
        } else {
            hdr.badge =
                unreadCount > 0 ? ("实时监听 · " + std::to_string(unreadCount) + " 条未读") : "实时监听 · 全部已读";
            hdr.active = true;
        }
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    // 2. Top Status Overview Card
    appendNotifOverviewCard(yb, contentCol, state, theme, twoCol);

    // 3. 2-Column Row: Notification Rules | Devices & System Hints
    YGNodeRef midRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(midRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(midRow, YGGutterAll, 14.0f);
    appendNotifRulesCard(yb, midRow, state, theme, twoCol, locale);

    {
        YGNodeRef devCard = yb.addChild(midRow);
        YGNodeStyleSetFlexDirection(devCard, YGFlexDirectionColumn);
        setPadding(devCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(devCard, YGGutterRow, 8.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(devCard, 1.0f);
            YGNodeStyleSetFlexBasis(devCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_devices_reminders";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "设备连接与系统提示";
            card.subtitle = "蓝牙音频、电源充电、天气与系统提示上岛策略";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(devCard, std::move(card));
        }
        auto addSwitch = [&](std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(devCard, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        };
        addSwitch("sw_device_reminders", "外设与蓝牙连接提醒", "耳机、键鼠电量变化与蓝牙接入时在灵动岛提示",
                  s.deviceRemindersEnabled);
        addSwitch("sw_system_hints", "系统状态快捷提示", "音量、亮度、大小写切换与电源接入轻提示",
                  s.systemStateHintsEnabled);
        addSwitch("sw_ext_weather", "天气预警与早晚摘要", "灵动岛同步展示实时天气变化与极端天气提醒",
                  s.weatherAlertsEnabled);
        addSwitch("sw_sys_alert_autodismiss", "提醒自动收起", "通知与设备提示到期后自动折叠回胶囊",
                  s.alertAutoDismissEnabled);
    }

    // 4. IM Aggregator + Unread Inbox + Mailbox/Notification History
    appendImAggregatorCard(yb, contentCol, state, theme, locale);
    appendUnreadInboxCard(yb, contentCol, state, theme);
    appendMailboxInboxCard(yb, contentCol, state, theme, locale);
}

void buildAiQuotaPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                      bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.ai_quota", "AI 额度");
        hdr.subtitle = "覆盖全部 28 个 AI 提供商与本地编码 Agent 会话追踪 · 凭据经 DPAPI 加密保护";
        hdr.badge =
            s.aiQuotaMonitor.enabled ? ("监控中 · " + std::to_string(quotaProviderCatalog().size()) + " 源") : "已待机";
        hdr.active = s.aiQuotaMonitor.enabled;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    // 2. 2-Column Bento Grid: Left = AI Quota Monitor (28 providers), Right = Custom Source + Live AI Session Monitor
    YGNodeRef mainRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(mainRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(mainRow, YGGutterAll, 14.0f);

    YGNodeRef leftCol = yb.addChild(mainRow);
    YGNodeStyleSetFlexDirection(leftCol, YGFlexDirectionColumn);
    YGNodeStyleSetGap(leftCol, YGGutterRow, 14.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(leftCol, 1.08f);
        YGNodeStyleSetFlexBasis(leftCol, 0.0f);
    }
    appendAiQuotaCard(yb, leftCol, state, theme);

    YGNodeRef rightCol = yb.addChild(mainRow);
    YGNodeStyleSetFlexDirection(rightCol, YGFlexDirectionColumn);
    YGNodeStyleSetGap(rightCol, YGGutterRow, 14.0f);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(rightCol, 1.0f);
        YGNodeStyleSetFlexBasis(rightCol, 0.0f);
    }
    appendQuotaCustomSourceCard(yb, rightCol, state, theme, false, locale);
    appendAiSessionMonitorCard(yb, rightCol, state, theme);
}

void buildMailVerifyPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                         const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.mail_verify", "邮箱验证");
        hdr.subtitle = "只读 IMAP 邮箱监听、验证码自动提取与一键复制上岛";
        hdr.badge = s.verificationCodeEnabled ? "验证码提取已开启" : "已关闭";
        hdr.active = s.verificationCodeEnabled || s.mailExtensionEnabled;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    // 2. 2-Column Row: OTP & Mail Extension Controls | IMAP Account Credentials
    YGNodeRef mainRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(mainRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(mainRow, YGGutterAll, 14.0f);

    {
        YGNodeRef otpCard = yb.addChild(mainRow);
        YGNodeStyleSetFlexDirection(otpCard, YGFlexDirectionColumn);
        setPadding(otpCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(otpCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(otpCard, 1.0f);
            YGNodeStyleSetFlexBasis(otpCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_mail_otp";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "邮箱扩展与验证码提取";
            card.subtitle = "自动识别新邮件与通知中的 4-8 位验证码并一键复制";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(otpCard, std::move(card));
        }

        auto addSwitch = [&](std::string id, std::string title, std::string sub, bool active) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = active;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(otpCard, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        };
        addSwitch("sw_ext_mail", "本地邮箱扩展", "只读连接已加密 IMAP 账户，凭据永不以明文暴露",
                  s.mailExtensionEnabled);
        addSwitch("sw_ext_otp", "验证码自动提取上岛", "识别新邮件与通知中的验证码并一键复制",
                  s.verificationCodeEnabled);

        // Recent OTP / Mail messages preview
        int shown = 0;
        for (const auto& m : state.live.notificationHistory) {
            const bool isMailOrOtp = (m.kind == "notice" || m.appId.contains("mail") || m.title.contains("验证") ||
                                      m.body.contains("验证") || m.title.contains("OTP") || m.title.contains("Code"));
            if (!isMailOrOtp) continue;
            LayoutItem row{};
            row.id = "inbox_item_" + m.id;
            row.kind = LayoutItemKind::InboxMessageRow;
            row.interactive = true;
            row.title = m.title.empty() ? m.appName : m.title;
            row.subtitle = m.body;
            row.badge = m.clock.empty() ? "邮件" : m.clock;
            row.active = m.unread;
            row.icon = IconId::Mail;
            row.radius = 12.0f;
            YGNodeRef rn = yb.addBoundChild(otpCard, std::move(row));
            YGNodeStyleSetHeight(rn, 54.0f);
            if (++shown >= 4) break;
        }
        if (shown == 0) {
            LayoutItem emptyRow{};
            emptyRow.id = "mail_otp_empty";
            emptyRow.kind = LayoutItemKind::QuotaSourceRow;
            emptyRow.title = "暂无近期验证码记录";
            emptyRow.subtitle = "配置右侧 IMAP 账户并开启开关后，新验证码将自动提取上岛";
            emptyRow.badge = s.verificationCodeEnabled ? "监听中" : "待启用";
            emptyRow.value = s.verificationCodeEnabled ? 100.0f : 0.0f;
            emptyRow.active = s.verificationCodeEnabled;
            emptyRow.icon = IconId::Mail;
            emptyRow.radius = 12.0f;
            YGNodeRef en = yb.addBoundChild(otpCard, std::move(emptyRow));
            YGNodeStyleSetHeight(en, 52.0f);
        }
    }

    appendImapCredentialsCard(yb, mainRow, state, theme, twoCol, locale);
}

} // namespace dotisle::cc::layout_detail
