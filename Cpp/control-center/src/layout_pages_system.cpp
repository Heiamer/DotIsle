#include "layout_internal.h"

#include "cc/integrations_model.h"
#include "cc/system_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace dotisle::cc::layout_detail {

namespace {

void appendClipboardCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme,
                         bool twoCol) {
    const auto& s = state.store.settings();
    YGNodeRef cbCard = yb.addChild(parent);
    YGNodeStyleSetFlexDirection(cbCard, YGFlexDirectionColumn);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(cbCard, 1.0f);
        YGNodeStyleSetFlexBasis(cbCard, 0.0f);
    }
    setPadding(cbCard, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(cbCard, YGGutterRow, 10.0f);
    {
        LayoutItem card{};
        card.id = "card_clipboard_history";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "剪贴板历史";
        card.subtitle = formatClipboardSummary(state.live.clipboard, s.clipboard);
        card.badge = std::to_string(state.live.clipboard.totalCount) + " 条 · " +
                     std::to_string(state.live.clipboard.pinnedCount) + " 置顶";
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(cbCard, std::move(card));
    }

    {
        LayoutItem sw{};
        sw.id = "sw_clipboard_enabled";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "启用剪贴板历史监听";
        sw.subtitle = "自动捕获文本、图片与文件路径，支持置顶与一键回填";
        sw.active = s.clipboard.enabled;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem sl{};
        sl.id = "slider_clipboard_limit";
        sl.kind = LayoutItemKind::ThickSlider;
        sl.interactive = true;
        sl.title = "历史记录上限";
        sl.icon = IconId::Clock;
        sl.minValue = 10.0f;
        sl.maxValue = 200.0f;
        sl.value = static_cast<float>(std::clamp(s.clipboard.historyLimit, 10, 200));
        sl.valueText = std::to_string(std::clamp(s.clipboard.historyLimit, 10, 200)) + " 条";
        sl.radius = theme.radii.sliderTrack;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(sl));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    {
        const bool isRecording = (state.recordingHotkeyKey == "ClipboardHotkey");
        const std::string displayKey =
            isRecording ? "请按下快捷键…" : (s.hotkeys.clipboard.empty() ? "未设置" : s.hotkeys.clipboard);
        LayoutItem hk{};
        hk.id = "hk_clipboard_quick";
        hk.kind = LayoutItemKind::HotkeyRow;
        hk.interactive = true;
        hk.active = isRecording;
        hk.widgetId = "ClipboardHotkey";
        hk.title = "呼出快捷键";
        hk.subtitle = "点击录制或切换预设";
        hk.valueText = displayKey;
        hk.icon = IconId::Keyboard;
        hk.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(hk));
        YGNodeStyleSetHeight(n, 48.0f);
    }

    {
        LayoutItem sw{};
        sw.id = "sw_clipboard_ignore_sensitive";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "忽略敏感内容";
        sw.subtitle = "自动跳过密码管理器及私钥、API Token 等敏感片段";
        sw.active = s.clipboard.ignoreSensitive;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem clearBtn{};
        clearBtn.id = "btn_clipboard_clear";
        clearBtn.kind = LayoutItemKind::HeroActionButton;
        clearBtn.interactive = true;
        clearBtn.danger = true;
        clearBtn.title = "一键清空历史（保留置顶）";
        clearBtn.icon = IconId::Trash;
        clearBtn.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(cbCard, std::move(clearBtn));
        YGNodeStyleSetHeight(n, 36.0f);
    }
}

void appendFileShelfCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state, const ThemeTokens& theme,
                         bool twoCol) {
    const auto& s = state.store.settings();
    YGNodeRef shCard = yb.addChild(parent);
    YGNodeStyleSetFlexDirection(shCard, YGFlexDirectionColumn);
    if (twoCol) {
        YGNodeStyleSetFlexGrow(shCard, 1.0f);
        YGNodeStyleSetFlexBasis(shCard, 0.0f);
    }
    setPadding(shCard, 16.0f, 52.0f, 16.0f, 16.0f);
    YGNodeStyleSetGap(shCard, YGGutterRow, 10.0f);
    {
        LayoutItem card{};
        card.id = "card_file_shelf";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "拖放文件中转架";
        card.subtitle = formatFileShelfSummary(state.live.fileShelf, s.fileShelf);
        card.badge = std::to_string(state.live.fileShelf.count) + " 个文件 · " +
                     formatByteSizeUtf8(state.live.fileShelf.totalSizeBytes);
        card.radius = theme.radii.bentoCard;
        yb.bindExisting(shCard, std::move(card));
    }

    {
        LayoutItem sw{};
        sw.id = "sw_shelf_enabled";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "启用拖放文件中转架";
        sw.subtitle = "将文件拖至灵动岛即可暂存，支持跨应用拖出复制或移动";
        sw.active = s.fileShelf.enabled;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem sw{};
        sw.id = "sw_shelf_auto_expand";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "拖入时自动展开";
        sw.subtitle = "拖拽文件靠近灵动岛边缘时自动展开中转架接收区";
        sw.active = s.fileShelf.autoExpandOnDrag;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem sw{};
        sw.id = "sw_shelf_clear_on_exit";
        sw.kind = LayoutItemKind::SwitchRow;
        sw.interactive = true;
        sw.title = "退出时自动清空";
        sw.subtitle = "关闭灵动岛时清理暂存列表，不保留跨会话记录";
        sw.active = s.fileShelf.clearOnExit;
        sw.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(sw));
        YGNodeStyleSetHeight(n, 42.0f);
    }

    {
        LayoutItem summaryRow{};
        summaryRow.id = "shelf_live_summary";
        summaryRow.kind = LayoutItemKind::QuotaSourceRow;
        summaryRow.title = "当前暂存统计";
        summaryRow.subtitle = formatFileShelfSummary(state.live.fileShelf, s.fileShelf);
        summaryRow.badge =
            state.live.fileShelf.oversizedWarning ? "大文件提醒" : (s.fileShelf.enabled ? "接收就绪" : "已关闭");
        summaryRow.value = s.fileShelf.maxItems > 0 ? std::clamp(static_cast<float>(state.live.fileShelf.count) *
                                                                     100.0f / static_cast<float>(s.fileShelf.maxItems),
                                                                 0.0f, 100.0f)
                                                    : 0.0f;
        summaryRow.active = s.fileShelf.enabled;
        summaryRow.icon = IconId::FolderOpen;
        summaryRow.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(summaryRow));
        YGNodeStyleSetHeight(n, 50.0f);
    }

    {
        LayoutItem clearBtn{};
        clearBtn.id = "btn_shelf_clear";
        clearBtn.kind = LayoutItemKind::HeroActionButton;
        clearBtn.interactive = true;
        clearBtn.danger = true;
        clearBtn.title = "一键清空中转架";
        clearBtn.icon = IconId::Trash;
        clearBtn.radius = 12.0f;
        YGNodeRef n = yb.addBoundChild(shCard, std::move(clearBtn));
        YGNodeStyleSetHeight(n, 36.0f);
    }
}

void appendCalendarSyncCard(YogaBuilder& yb, YGNodeRef parent, const ControlCenterState& state,
                            const ThemeTokens& theme, bool twoCol) {
    const auto& s = state.store.settings();
    // 9. Bento Card: External Calendar & Todo Sync (Step 7)
    {
        YGNodeRef calCard = yb.addChild(parent);
        YGNodeStyleSetFlexDirection(calCard, YGFlexDirectionColumn);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(calCard, 1.0f);
            YGNodeStyleSetFlexBasis(calCard, 0.0f);
        }
        setPadding(calCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(calCard, YGGutterRow, 10.0f);
        {
            LayoutItem card{};
            card.id = "card_calendar_sync";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "日历与待办外部同步（ICS / CalDAV）";
            card.subtitle = formatCalendarSyncSummary(state.live.calendarSync, s.calendarSync);
            if (state.live.calendarSync.activeReminder.has_value()) {
                card.badge = "会前 " + state.live.calendarSync.activeReminder->countdownText;
            } else if (s.calendarSync.enabled) {
                card.badge = std::to_string(s.calendarSync.sources.size()) + " 个日历源";
            } else {
                card.badge = "已关闭";
            }
            card.icon = IconId::Calendar;
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(calCard, std::move(card));
        }

        // Master switch + Show Todos switch
        {
            LayoutItem sw{};
            sw.id = "sw_calendar_sync_enabled";
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = "启用外部日历与会前倒计时提醒";
            sw.subtitle = "解析 ICS / CalDAV 日程，会前弹出倒计时与一键入会";
            sw.active = s.calendarSync.enabled;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(calCard, std::move(sw));
            YGNodeStyleSetHeight(n, 42.0f);
        }
        {
            LayoutItem swTodo{};
            swTodo.id = "sw_calendar_show_todos";
            swTodo.kind = LayoutItemKind::SwitchRow;
            swTodo.interactive = true;
            swTodo.title = "同步并展示 VTODO 待办事项";
            const std::string locale = i18n::resolveLocale(state.store.settings().language);
            swTodo.subtitle = tr(locale, "cc.calendar.show_todos_sub_prefix", "合并外部日历中的未完成待办任务（当前 ") +
                              std::to_string(state.live.calendarSync.pendingTodoCount) +
                              tr(locale, "cc.calendar.show_todos_sub_suffix", " 项待办）");
            swTodo.active = s.calendarSync.showTodos;
            swTodo.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(calCard, std::move(swTodo));
            YGNodeStyleSetHeight(n, 42.0f);
        }

        // Reminder lead time chips (5 / 10 / 15 / 30 min)
        YGNodeRef leadRow = yb.addChild(calCard);
        YGNodeStyleSetFlexDirection(leadRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(leadRow, YGWrapWrap);
        YGNodeStyleSetGap(leadRow, YGGutterColumn, 8.0f);
        YGNodeStyleSetGap(leadRow, YGGutterRow, 8.0f);
        struct CalChip {
            const char* id;
            const char* label;
            bool active;
            float width;
        };
        const CalChip leadChips[] = {
            {"cal_lead_5", "提前 5 分钟", s.calendarSync.reminderLeadMinutes == 5, 102.0f},
            {"cal_lead_10", "提前 10 分钟", s.calendarSync.reminderLeadMinutes == 10, 108.0f},
            {"cal_lead_15", "提前 15 分钟", s.calendarSync.reminderLeadMinutes == 15, 108.0f},
            {"cal_lead_30", "提前 30 分钟", s.calendarSync.reminderLeadMinutes == 30, 108.0f},
        };
        for (const auto& lc : leadChips) {
            LayoutItem chip{};
            chip.id = lc.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = lc.active;
            chip.title = lc.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(leadRow, std::move(chip));
            YGNodeStyleSetWidth(n, lc.width);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Sync interval chips (15 / 30 / 60 min)
        YGNodeRef intervalRow = yb.addChild(calCard);
        YGNodeStyleSetFlexDirection(intervalRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(intervalRow, YGWrapWrap);
        YGNodeStyleSetGap(intervalRow, YGGutterColumn, 8.0f);
        YGNodeStyleSetGap(intervalRow, YGGutterRow, 8.0f);
        const CalChip intervalChips[] = {
            {"cal_interval_15", "每 15 分钟同步", s.calendarSync.syncIntervalMinutes == 15, 122.0f},
            {"cal_interval_30", "每 30 分钟同步", s.calendarSync.syncIntervalMinutes == 30, 122.0f},
            {"cal_interval_60", "每 60 分钟同步", s.calendarSync.syncIntervalMinutes == 60, 122.0f},
        };
        for (const auto& ic : intervalChips) {
            LayoutItem chip{};
            chip.id = ic.id;
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.active = ic.active;
            chip.title = ic.label;
            chip.radius = 15.0f;
            YGNodeRef n = yb.addBoundChild(intervalRow, std::move(chip));
            YGNodeStyleSetWidth(n, ic.width);
            YGNodeStyleSetHeight(n, 30.0f);
        }

        // Active upcoming meeting reminder banner (if any)
        if (state.live.calendarSync.activeReminder.has_value()) {
            const auto& rem = *state.live.calendarSync.activeReminder;
            YGNodeRef remRow = yb.addChild(calCard);
            YGNodeStyleSetFlexDirection(remRow, YGFlexDirectionRow);
            YGNodeStyleSetAlignItems(remRow, YGAlignCenter);
            YGNodeStyleSetGap(remRow, YGGutterColumn, 8.0f);

            LayoutItem info{};
            info.id = "cal_active_reminder_banner";
            info.kind = LayoutItemKind::QuotaSourceRow;
            info.title = "即将开始 · " + rem.summary;
            info.subtitle = rem.timeRangeText + (rem.meetingPlatform.empty() ? "" : (" · " + rem.meetingPlatform)) +
                            " · 倒计时 " + rem.countdownText;
            info.badge = rem.countdownText;
            info.icon = IconId::Clock;
            info.radius = 12.0f;
            YGNodeRef inNode = yb.addBoundChild(remRow, std::move(info));
            YGNodeStyleSetFlexGrow(inNode, 1.0f);
            YGNodeStyleSetHeight(inNode, 54.0f);

            if (!rem.meetingUrl.empty()) {
                LayoutItem joinBtn{};
                joinBtn.id = "btn_calendar_join_meeting";
                joinBtn.kind = LayoutItemKind::HeroActionButton;
                joinBtn.interactive = true;
                joinBtn.active = true;
                joinBtn.title = "立即入会";
                joinBtn.icon = IconId::ChevronRight;
                joinBtn.radius = 12.0f;
                YGNodeRef jn = yb.addBoundChild(remRow, std::move(joinBtn));
                YGNodeStyleSetWidth(jn, 108.0f);
                YGNodeStyleSetHeight(jn, 36.0f);
            }

            LayoutItem disBtn{};
            disBtn.id = "btn_calendar_dismiss_reminder";
            disBtn.kind = LayoutItemKind::HeroActionButton;
            disBtn.interactive = true;
            disBtn.title = "知道了";
            disBtn.icon = IconId::Check;
            disBtn.radius = 12.0f;
            YGNodeRef dn = yb.addBoundChild(remRow, std::move(disBtn));
            YGNodeStyleSetWidth(dn, 90.0f);
            YGNodeStyleSetHeight(dn, 36.0f);
        }

        // Subscription sources list (merge live runtime telemetry when available)
        for (std::size_t i = 0; i < s.calendarSync.sources.size() && i < 6; ++i) {
            CalendarSourceItem src = s.calendarSync.sources[i];
            for (const auto& liveSrc : state.live.calendarSync.sources) {
                if (liveSrc.id == src.id) {
                    src.lastSyncTime = liveSrc.lastSyncTime;
                    src.lastError = liveSrc.lastError;
                    src.eventCount = liveSrc.eventCount;
                    src.todoCount = liveSrc.todoCount;
                    break;
                }
            }
            YGNodeRef srcRow = yb.addChild(calCard);
            YGNodeStyleSetFlexDirection(srcRow, YGFlexDirectionRow);
            YGNodeStyleSetAlignItems(srcRow, YGAlignCenter);
            YGNodeStyleSetGap(srcRow, YGGutterColumn, 8.0f);

            LayoutItem sw{};
            sw.id = "cal_src_toggle:" + src.id;
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = src.name + "（" + calendarSourceTypeLabel(src.type) + "）";
            sw.subtitle = formatCalendarSourceMeta(src);
            sw.active = src.enabled;
            sw.radius = 12.0f;
            YGNodeRef sn = yb.addBoundChild(srcRow, std::move(sw));
            YGNodeStyleSetFlexGrow(sn, 1.0f);
            YGNodeStyleSetHeight(sn, 44.0f);

            LayoutItem rmBtn{};
            rmBtn.id = "cal_src_remove:" + src.id;
            rmBtn.kind = LayoutItemKind::HeroActionButton;
            rmBtn.interactive = true;
            rmBtn.title = "移除";
            rmBtn.icon = IconId::Trash;
            rmBtn.radius = 12.0f;
            YGNodeRef rn = yb.addBoundChild(srcRow, std::move(rmBtn));
            YGNodeStyleSetWidth(rn, 84.0f);
            YGNodeStyleSetHeight(rn, 36.0f);
        }

        // Inline calendar subscription source form (ICS URL / CalDAV / Local ICS File)
        const std::string calLocale = i18n::resolveLocale(state.store.settings().language);
        const std::string& selectedCalType =
            state.calendarSourceTypeInput.empty() ? std::string("IcsUrl") : state.calendarSourceTypeInput;
        {
            YGNodeRef typeRow = yb.addChild(calCard);
            YGNodeStyleSetFlexDirection(typeRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(typeRow, YGWrapWrap);
            YGNodeStyleSetGap(typeRow, YGGutterColumn, 8.0f);
            YGNodeStyleSetGap(typeRow, YGGutterRow, 8.0f);

            struct TypeChip {
                const char* id;
                std::string label;
                bool active;
                float width;
            };
            const TypeChip typeChips[] = {
                {"cal_type_ics_url", tr(calLocale, "cc.calendar.type_ics_sub", "ICS 订阅"), selectedCalType == "IcsUrl",
                 108.0f},
                {"cal_type_caldav", "CalDAV", selectedCalType == "CalDav", 92.0f},
                {"cal_type_local_ics", tr(calLocale, "cc.calendar.type_local_ics", "本地 ICS"),
                 selectedCalType == "LocalIcsFile", 108.0f},
            };
            for (const auto& tc : typeChips) {
                LayoutItem chip{};
                chip.id = tc.id;
                chip.kind = LayoutItemKind::FilterChip;
                chip.interactive = true;
                chip.active = tc.active;
                chip.title = tc.label;
                chip.radius = 15.0f;
                YGNodeRef n = yb.addBoundChild(typeRow, std::move(chip));
                YGNodeStyleSetWidth(n, tc.width);
                YGNodeStyleSetHeight(n, 30.0f);
            }

            LayoutItem nameIn = makeTextInputItem(
                "input_calendar_source_name", state.calendarSourceNameInput,
                tr(calLocale, "cc.calendar.name_placeholder", "订阅源名称（如 工作日历，可选）"), IconId::Calendar);
            YGNodeRef nName = yb.addBoundChild(calCard, std::move(nameIn));
            YGNodeStyleSetHeight(nName, 36.0f);

            std::string urlPlaceholder;
            if (selectedCalType == "CalDav") {
                urlPlaceholder = tr(calLocale, "cc.calendar.url_placeholder_caldav",
                                    "CalDAV 地址（仅支持 https://caldav.example.com/...）");
            } else if (selectedCalType == "LocalIcsFile") {
                urlPlaceholder = tr(calLocale, "cc.calendar.url_placeholder_local",
                                    "本地 .ics 文件路径（如 C:\\Calendars\\work.ics）");
            } else {
                urlPlaceholder = tr(calLocale, "cc.calendar.url_placeholder_ics",
                                    "ICS 订阅链接（https://calendar.example.com/basic.ics）");
            }
            const IconId urlIcon = (selectedCalType == "LocalIcsFile") ? IconId::FolderOpen : IconId::Integrations;
            LayoutItem urlIn = makeTextInputItem("input_calendar_source_url", state.calendarSourceUrlInput,
                                                 std::move(urlPlaceholder), urlIcon);
            YGNodeRef nUrl = yb.addBoundChild(calCard, std::move(urlIn));
            YGNodeStyleSetHeight(nUrl, 36.0f);

            if (selectedCalType == "CalDav") {
                YGNodeRef authRow = yb.addChild(calCard);
                YGNodeStyleSetFlexDirection(authRow, YGFlexDirectionRow);
                YGNodeStyleSetFlexWrap(authRow, YGWrapWrap);
                YGNodeStyleSetGap(authRow, YGGutterAll, 8.0f);

                LayoutItem userIn = makeTextInputItem(
                    "input_calendar_source_username", state.calendarSourceUsernameInput,
                    tr(calLocale, "cc.calendar.username_placeholder", "CalDAV 用户名（可选）"), IconId::Mail);
                YGNodeRef nUser = yb.addBoundChild(authRow, std::move(userIn));
                YGNodeStyleSetFlexGrow(nUser, 1.0f);
                YGNodeStyleSetFlexBasis(nUser, 0.0f);
                YGNodeStyleSetMinWidth(nUser, 140.0f);
                YGNodeStyleSetHeight(nUser, 36.0f);

                LayoutItem credIn = makeTextInputItem(
                    "input_calendar_source_credential", state.calendarSourceCredentialInput,
                    tr(calLocale, "cc.calendar.credential_placeholder", "凭据引用 / 应用密码（提交后自动清除）"),
                    IconId::Shield, true);
                YGNodeRef nCred = yb.addBoundChild(authRow, std::move(credIn));
                YGNodeStyleSetFlexGrow(nCred, 1.0f);
                YGNodeStyleSetFlexBasis(nCred, 0.0f);
                YGNodeStyleSetMinWidth(nCred, 140.0f);
                YGNodeStyleSetHeight(nCred, 36.0f);
            }
        }

        // Action row: Sync Now + Add Source
        YGNodeRef calActRow = yb.addChild(calCard);
        YGNodeStyleSetFlexDirection(calActRow, YGFlexDirectionRow);
        YGNodeStyleSetGap(calActRow, YGGutterColumn, 8.0f);
        {
            LayoutItem syncBtn{};
            syncBtn.id = "btn_calendar_sync_now";
            syncBtn.kind = LayoutItemKind::HeroActionButton;
            syncBtn.interactive = true;
            syncBtn.active = s.calendarSync.enabled;
            syncBtn.title = state.live.calendarSync.syncing ? "正在同步…" : "立即同步";
            syncBtn.icon = IconId::Refresh;
            syncBtn.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(calActRow, std::move(syncBtn));
            YGNodeStyleSetFlexGrow(n, 1.0f);
            YGNodeStyleSetHeight(n, 34.0f);

            LayoutItem addBtn{};
            addBtn.id = "btn_calendar_add_source";
            addBtn.kind = LayoutItemKind::HeroActionButton;
            addBtn.interactive = true;
            addBtn.active = true;
            addBtn.title = tr(calLocale, "cc.calendar.add_source", "添加订阅源");
            addBtn.icon = IconId::Plus;
            addBtn.radius = 12.0f;
            YGNodeRef an = yb.addBoundChild(calActRow, std::move(addBtn));
            YGNodeStyleSetFlexGrow(an, 1.0f);
            YGNodeStyleSetHeight(an, 34.0f);
        }
    }
}

std::string formatCountdownMmSs(int totalSec) {
    const int clamped = std::max(0, totalSec);
    const int mm = clamped / 60;
    const int ss = clamped % 60;
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d:%02d", mm, ss);
    return std::string(buf);
}

} // namespace

void buildFocusClipboardPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                             const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    const auto& ft = state.live.focusTimer;
    const int todayFocusMin = static_cast<int>(ft.todayFocusMs / 60000.0);

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.focus_clipboard", "专注与剪贴板");
        hdr.subtitle = "番茄钟专注节律、剪贴板历史、拖放文件中转架与日历待办同步";
        hdr.badge = ft.running ? "专注计时中" : ("今日专注 " + std::to_string(todayFocusMin) + " 分钟");
        hdr.active = ft.running;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
    }

    // 2. Top 2-Column Row: Pomodoro Focus Timer (with 12px CircularProgressRing) | Clipboard History
    YGNodeRef topRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(topRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(topRow, YGGutterAll, 14.0f);

    // Left: Pomodoro Focus Timer Card
    {
        YGNodeRef focusCard = yb.addChild(topRow);
        YGNodeStyleSetFlexDirection(focusCard, YGFlexDirectionColumn);
        setPadding(focusCard, 16.0f, 50.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(focusCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(focusCard, 1.0f);
            YGNodeStyleSetFlexBasis(focusCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_focus_timer";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "番茄钟与专注统计";
            card.subtitle = "与 island-core 实时同步专注周期、倒计时与今日专注时长";
            card.badge = ft.running ? ("第 " + std::to_string(std::max(1, ft.round)) + "/" +
                                       std::to_string(std::max(1, ft.rounds)) + " 轮")
                                    : (std::to_string(state.focusPresetMinutes) + " 分钟预设");
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(focusCard, std::move(card));
        }

        const int totalSec =
            (ft.durationSeconds > 0) ? ft.durationSeconds : std::max(60, state.focusPresetMinutes * 60);
        const int elapsedSec = std::clamp(static_cast<int>(ft.elapsedMs / 1000.0), 0, totalSec);
        const int remainSec = std::max(0, totalSec - elapsedSec);
        const float progressPct =
            totalSec > 0
                ? std::clamp(static_cast<float>(elapsedSec) * 100.0f / static_cast<float>(totalSec), 0.0f, 100.0f)
                : 0.0f;

        // Centered 12px M3E CircularProgressRing
        YGNodeRef ringRow = yb.addChild(focusCard);
        YGNodeStyleSetFlexDirection(ringRow, YGFlexDirectionRow);
        YGNodeStyleSetJustifyContent(ringRow, YGJustifyCenter);
        YGNodeStyleSetAlignItems(ringRow, YGAlignCenter);
        {
            LayoutItem ring{};
            ring.id = "ring_focus_progress";
            ring.kind = LayoutItemKind::CircularProgressRing;
            ring.title = "番茄钟进度";
            ring.value = progressPct;
            ring.minValue = 0.0f;
            ring.maxValue = 100.0f;
            ring.valueText = formatCountdownMmSs(remainSec);
            ring.subtitle = ft.running ? (ft.phase == "rest" ? "休息中" : "专注中")
                                       : (ft.finished ? "本轮已完成" : "就绪 · 点击开始");
            ring.active = ft.running;
            ring.tabularNumerals = true;
            YGNodeRef rn = yb.addBoundChild(ringRow, std::move(ring));
            YGNodeStyleSetWidth(rn, 152.0f);
            YGNodeStyleSetHeight(rn, 152.0f);
        }

        // Preset selector (15 / 25 / 45 / 60 min)
        {
            int presetIdx = 1;
            if (state.focusPresetMinutes <= 15)
                presetIdx = 0;
            else if (state.focusPresetMinutes <= 25)
                presetIdx = 1;
            else if (state.focusPresetMinutes <= 45)
                presetIdx = 2;
            else
                presetIdx = 3;

            LayoutItem seg{};
            seg.id = "seg_focus_preset";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "专注时长预设";
            seg.options = {"15 分", "25 分", "45 分", "60 分"};
            seg.selectedIndex = presetIdx;
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(focusCard, std::move(seg));
            YGNodeStyleSetHeight(n, 54.0f);
        }

        // COUI Capsule Action Buttons: Start/Pause + Reset
        {
            YGNodeRef actRow = yb.addChild(focusCard);
            YGNodeStyleSetFlexDirection(actRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(actRow, YGWrapWrap);
            YGNodeStyleSetJustifyContent(actRow, YGJustifyCenter);
            YGNodeStyleSetGap(actRow, YGGutterAll, 10.0f);

            LayoutItem startBtn{};
            startBtn.id = "btn_focus_start_pause";
            startBtn.kind = LayoutItemKind::HeroActionButton;
            startBtn.interactive = true;
            startBtn.title = ft.running ? tr(locale, "cc.focus.action.pause", "暂停专注")
                                        : tr(locale, "cc.focus.action.start", "开始专注");
            startBtn.icon = ft.running ? IconId::Pause : IconId::Play;
            startBtn.active = true;
            startBtn.radius = theme.radii.buttonPill;
            YGNodeRef bn = yb.addBoundChild(actRow, std::move(startBtn));
            YGNodeStyleSetWidth(bn, 136.0f);
            YGNodeStyleSetHeight(bn, 38.0f);

            LayoutItem resetBtn{};
            resetBtn.id = "btn_focus_reset";
            resetBtn.kind = LayoutItemKind::HeroActionButton;
            resetBtn.interactive = true;
            resetBtn.title = tr(locale, "cc.focus.action.reset", "重置");
            resetBtn.icon = IconId::Refresh;
            resetBtn.active = false;
            resetBtn.radius = theme.radii.buttonPill;
            YGNodeRef rn = yb.addBoundChild(actRow, std::move(resetBtn));
            YGNodeStyleSetWidth(rn, 96.0f);
            YGNodeStyleSetHeight(rn, 38.0f);
        }
        (void)todayFocusMin;

        {
            LayoutItem sw{};
            sw.id = "sw_app_mono_digits";
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = "等宽数字防抖动";
            sw.subtitle = "倒计时与番茄钟跳秒时保持数字对齐";
            sw.active = s.timerMonoDigits;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(focusCard, std::move(sw));
            YGNodeStyleSetHeight(n, 40.0f);
        }
        {
            LayoutItem sw{};
            sw.id = "sw_ext_todo";
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = "待办日程提醒";
            sw.subtitle = "到期任务自动上岛并同步记录到本地收件箱";
            sw.active = s.todoRemindersEnabled;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(focusCard, std::move(sw));
            YGNodeStyleSetHeight(n, 40.0f);
        }
    }

    // Right: Clipboard History Card
    appendClipboardCard(yb, topRow, state, theme, twoCol);

    // 3. Bottom 2-Column Row: File Shelf | External Calendar & Todo Sync
    YGNodeRef botRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(botRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(botRow, YGGutterAll, 14.0f);
    appendFileShelfCard(yb, botRow, state, theme, twoCol);
    appendCalendarSyncCard(yb, botRow, state, theme, twoCol);
}

void buildHealthRemindersPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state,
                              const ThemeTokens& theme, bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    const int goalMl = std::max(500, s.reminderPlugins.hydrationGoalMl);
    const int drankMl = std::max(0, state.live.hydrationDrankMl);
    const float hydrationPct =
        std::clamp(static_cast<float>(drankMl) * 100.0f / static_cast<float>(goalMl), 0.0f, 100.0f);

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = tr(locale, "cc.nav.health_reminders", "健康提醒");
        hdr.subtitle = "喝水打卡进度环、饮水目标调节与久坐活动拉伸提醒";
        hdr.badge = std::to_string(drankMl) + " / " + std::to_string(goalMl) + " mL";
        hdr.active = s.reminderPlugins.hydrationEnabled || s.reminderPlugins.sedentaryEnabled;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 46.0f);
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
        YGNodeStyleSetHeight(n, 42.0f);
    };

    auto addSlider = [&](YGNodeRef p, std::string id, std::string title, IconId icon, float val, float minV, float maxV,
                         std::string valText) {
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
        YGNodeStyleSetHeight(n, 46.0f);
    };

    // 2. 2-Column Bento Row: Hydration Card (with 12px CircularProgressRing) | Sedentary Card
    YGNodeRef mainRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(mainRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(mainRow, YGGutterAll, 14.0f);

    // Left: Hydration Card
    {
        YGNodeRef hydCard = yb.addChild(mainRow);
        YGNodeStyleSetFlexDirection(hydCard, YGFlexDirectionColumn);
        setPadding(hydCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(hydCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(hydCard, 1.0f);
            YGNodeStyleSetFlexBasis(hydCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_health_hydration";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "喝水打卡与目标进度";
            card.subtitle = "点击打卡即时记录饮水量，并与灵动岛提醒周期联动";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(hydCard, std::move(card));
        }

        // Centered 12px CircularProgressRing for hydration progress
        YGNodeRef ringRow = yb.addChild(hydCard);
        YGNodeStyleSetFlexDirection(ringRow, YGFlexDirectionRow);
        YGNodeStyleSetJustifyContent(ringRow, YGJustifyCenter);
        YGNodeStyleSetAlignItems(ringRow, YGAlignCenter);
        {
            LayoutItem ring{};
            ring.id = "ring_hydration_progress";
            ring.kind = LayoutItemKind::CircularProgressRing;
            ring.title = "今日饮水进度";
            ring.value = hydrationPct;
            ring.minValue = 0.0f;
            ring.maxValue = 100.0f;
            ring.valueText = std::to_string(drankMl) + " mL";
            ring.subtitle = "目标 " + std::to_string(goalMl) + " mL";
            ring.active = s.reminderPlugins.hydrationEnabled;
            ring.tabularNumerals = true;
            YGNodeRef rn = yb.addBoundChild(ringRow, std::move(ring));
            YGNodeStyleSetWidth(rn, 148.0f);
            YGNodeStyleSetHeight(rn, 148.0f);
        }

        addSwitch(hydCard, "sw_rem_hydration", "启用喝水提醒",
                  "今日已饮 " + std::to_string(drankMl) + " / " + std::to_string(goalMl) + " mL",
                  s.reminderPlugins.hydrationEnabled);

        {
            YGNodeRef actRow = yb.addChild(hydCard);
            YGNodeStyleSetFlexDirection(actRow, YGFlexDirectionRow);
            YGNodeStyleSetAlignItems(actRow, YGAlignFlexEnd);
            YGNodeStyleSetGap(actRow, YGGutterColumn, 10.0f);

            LayoutItem seg{};
            seg.id = "seg_rem_hydration_min";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "喝水提醒周期";
            seg.options = {"30分", "45分", "60分", "90分"};
            seg.selectedIndex = reminderMinutesIndex(s.reminderPlugins.hydrationMinutes);
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef sn = yb.addBoundChild(actRow, std::move(seg));
            YGNodeStyleSetFlexGrow(sn, 1.0f);
            YGNodeStyleSetFlexBasis(sn, 0.0f);
            YGNodeStyleSetHeight(sn, 54.0f);

            LayoutItem drinkBtn{};
            drinkBtn.id = "btn_hydration_drink";
            drinkBtn.kind = LayoutItemKind::HeroActionButton;
            drinkBtn.interactive = true;
            drinkBtn.title = "+" + std::to_string(s.reminderPlugins.hydrationServingMl) + "mL";
            drinkBtn.icon = IconId::Droplet;
            drinkBtn.active = true;
            drinkBtn.radius = theme.radii.buttonPill;
            YGNodeRef bn = yb.addBoundChild(actRow, std::move(drinkBtn));
            YGNodeStyleSetWidth(bn, 106.0f);
            YGNodeStyleSetHeight(bn, 38.0f);
        }

        addSlider(hydCard, "slider_hydration_goal", "每日饮水目标", IconId::Droplet, static_cast<float>(goalMl), 500.0f,
                  4000.0f, std::to_string(goalMl) + " mL");
        addSlider(hydCard, "slider_hydration_serving", "单次打卡水量", IconId::Heart,
                  static_cast<float>(s.reminderPlugins.hydrationServingMl), 50.0f, 500.0f,
                  std::to_string(s.reminderPlugins.hydrationServingMl) + " mL");
    }

    // Right: Sedentary Reminder Card
    {
        YGNodeRef sedCard = yb.addChild(mainRow);
        YGNodeStyleSetFlexDirection(sedCard, YGFlexDirectionColumn);
        setPadding(sedCard, 16.0f, 52.0f, 16.0f, 16.0f);
        YGNodeStyleSetGap(sedCard, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(sedCard, 1.0f);
            YGNodeStyleSetFlexBasis(sedCard, 0.0f);
        }
        {
            LayoutItem card{};
            card.id = "card_health_sedentary";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "久坐提醒与护眼节律";
            card.subtitle = "连续办公达到设定时长后在灵动岛弹出轻柔活动提示";
            card.radius = theme.radii.bentoCard;
            yb.bindExisting(sedCard, std::move(card));
        }

        addSwitch(sedCard, "sw_rem_sedentary", "启用久坐提醒", "定时提醒起身活动、拉伸肩颈并远眺护眼",
                  s.reminderPlugins.sedentaryEnabled);

        {
            LayoutItem seg{};
            seg.id = "seg_rem_sedentary_min";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "久坐提醒周期";
            seg.options = {"30分", "45分", "60分", "90分"};
            seg.selectedIndex = reminderMinutesIndex(s.reminderPlugins.sedentaryMinutes);
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(sedCard, std::move(seg));
            YGNodeStyleSetHeight(n, 54.0f);
        }

        addSwitch(sedCard, "sw_sys_alert_autodismiss", "提醒自动收起", "健康提醒到期后自动折叠，不遮挡工作区",
                  s.alertAutoDismissEnabled);
    }
}

void buildSystemPage(YogaBuilder& yb, YGNodeRef contentCol, const ControlCenterState& state, const ThemeTokens& theme,
                     bool twoCol, std::string_view locale) {
    const auto& s = state.store.settings();
    const auto& live = state.live;
    const std::string versionStr = live.version.empty() ? std::string(DOTISLE_VERSION_STR) : live.version;
    const std::string dataDirDisplay = live.dataDirectory.empty() ? "Data/（便携数据目录）" : live.dataDirectory;

    auto hotkeyValueFor = [&](std::string_view key) -> const std::string& {
        if (key == "QuickReminderHotkey") return s.hotkeys.quickReminder;
        if (key == "IslandExpandHotkey") return s.hotkeys.islandExpand;
        if (key == "IslandToggleVisibleHotkey") return s.hotkeys.islandToggleVisible;
        if (key == "IslandCycleHotkey") return s.hotkeys.islandCycle;
        return s.hotkeys.clipboard;
    };

    int configuredHotkeys = 0;
    for (const auto& spec : hotkeyCatalog()) {
        if (!hotkeyValueFor(spec.key).empty()) ++configuredHotkeys;
    }

    // 1. Page Header
    {
        LayoutItem hdr{};
        hdr.id = "page_header";
        hdr.kind = LayoutItemKind::PageHeader;
        hdr.title = "系统与更新";
        hdr.subtitle = "系统行为、全局快捷键、诊断维护与 DotIsle.Updater.exe 多源 OTA";
        hdr.badge = "v" + versionStr;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(hdr));
        YGNodeStyleSetHeight(n, 48.0f);
    }

    // 2. Top System Health & Version Hero Card
    {
        LayoutItem hero{};
        hero.id = "card_system_hero";
        hero.kind = LayoutItemKind::SystemHeroCard;
        hero.title = "点屿 DotIsle · v" + versionStr;
        hero.subtitle = "C++23 · Direct2D 1.1 / DirectComposition · Meta Yoga v3.2.1";
        hero.badge = live.connected ? "IPC 已连接 · 原生默认入口" : "离线预览 · 原生默认入口";
        hero.valueText = "管道：LyricIsland.Native.Settings.v1  ·  数据目录：" + dataDirDisplay;
        hero.icon = IconId::BrandMark;
        hero.active = live.connected;
        hero.radius = theme.radii.bentoCard;
        YGNodeRef heroNode = yb.addBoundChild(contentCol, std::move(hero));
        YGNodeStyleSetFlexDirection(heroNode, YGFlexDirectionColumn);
        YGNodeStyleSetJustifyContent(heroNode, YGJustifyFlexEnd);
        setPadding(heroNode, 22.0f, 18.0f, 22.0f, 18.0f);
        YGNodeStyleSetHeight(heroNode, twoCol ? 156.0f : 186.0f);

        YGNodeRef actionsRow = yb.addChild(heroNode);
        YGNodeStyleSetFlexDirection(actionsRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(actionsRow, YGWrapWrap);
        YGNodeStyleSetGap(actionsRow, YGGutterAll, 10.0f);

        auto addHeroAction = [&](std::string id, std::string title, IconId icon, bool primary, float width) {
            LayoutItem btn{};
            btn.id = std::move(id);
            btn.kind = LayoutItemKind::HeroActionButton;
            btn.interactive = true;
            btn.title = std::move(title);
            btn.icon = icon;
            btn.active = primary;
            btn.radius = theme.radii.buttonPill;
            YGNodeRef bn = yb.addBoundChild(actionsRow, std::move(btn));
            YGNodeStyleSetWidth(bn, width);
            YGNodeStyleSetHeight(bn, 36.0f);
        };

        addHeroAction("btn_sys_check_update", tr(locale, "cc.sys.action.check_update", "检查更新"), IconId::Download,
                      true, 152.0f);
        addHeroAction("btn_sys_open_data", tr(locale, "cc.sys.action.open_data", "打开数据目录"), IconId::FolderOpen,
                      false, 138.0f);
        addHeroAction("btn_sys_reload_island", tr(locale, "cc.sys.action.reload_island", "重载灵动岛"), IconId::Refresh,
                      false, 126.0f);
    }
    (void)configuredHotkeys;

    // 3. Single-column COUI Grouped Cards: Startup & Behavior, Updates & About
    YGNodeRef midRow = yb.addChild(contentCol);
    YGNodeStyleSetFlexDirection(midRow, twoCol ? YGFlexDirectionRow : YGFlexDirectionColumn);
    YGNodeStyleSetGap(midRow, YGGutterAll, 16.0f);

    // --- Left Column: Startup, System Behavior & Diagnostics ---
    {
        LayoutItem card{};
        card.id = "card_system_behavior";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "开机启动与系统行为";
        card.subtitle = state.systemStatusBanner.empty() ? "对齐 settings.json 与 island-core 实时行为控制"
                                                         : state.systemStatusBanner;
        card.radius = theme.radii.bentoCard;
        YGNodeRef col = yb.addBoundChild(midRow, std::move(card));
        YGNodeStyleSetFlexDirection(col, YGFlexDirectionColumn);
        setPadding(col, 20.0f, 66.0f, 20.0f, 20.0f);
        YGNodeStyleSetGap(col, YGGutterRow, 10.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(col, 1.05f);
            YGNodeStyleSetFlexBasis(col, 0.0f);
        }

        auto addSwitch = [&](std::string id, std::string title, std::string sub, bool on) {
            LayoutItem sw{};
            sw.id = std::move(id);
            sw.kind = LayoutItemKind::SwitchRow;
            sw.interactive = true;
            sw.title = std::move(title);
            sw.subtitle = std::move(sub);
            sw.active = on;
            sw.radius = 12.0f;
            YGNodeRef n = yb.addBoundChild(col, std::move(sw));
            YGNodeStyleSetHeight(n, 48.0f);
        };

        addSwitch("sw_sys_autostart", "开机自动启动", "登录 Windows 后自动驻留系统托盘", s.autoStart);
        addSwitch("sw_sys_signature", "启动落墨动画", "打开控制中心时播放点屿品牌入场动画", s.startupSignatureEnabled);
        addSwitch("sw_sys_greeting", "开机问候卡片", "启动时展示昨日用机时长与今日天气摘要", s.startupGreetingEnabled);
        addSwitch("sw_sys_reduce_motion", "减少动态效果", "保留状态反馈，减弱弹性与位移动画", s.reduceMotion);
        addSwitch("sw_sys_alert_autodismiss", "提醒自动收起", "通知与系统提示到期后自动折叠",
                  s.alertAutoDismissEnabled);
        addSwitch("sw_high_contrast", "高对比度色彩增强", "强化动态取色文字与描边对比度以提升可读性",
                  s.dynamicColorHighContrast);

        {
            LayoutItem seg{};
            seg.id = "seg_settings_theme";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = "界面主题模式";
            seg.options = {"浅色", "深色", "跟随系统"};
            seg.selectedIndex = settingsThemeIndex(s.settingsTheme);
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(col, std::move(seg));
            YGNodeStyleSetHeight(n, 58.0f);
            YGNodeStyleSetMargin(n, YGEdgeTop, 4.0f);
        }

        {
            LayoutItem seg{};
            seg.id = "seg_sys_language";
            seg.kind = LayoutItemKind::SegmentedControl;
            seg.interactive = true;
            seg.title = tr(locale, "cc.system.language", "界面语言");
            seg.options = {tr(locale, "cc.system.language_auto", "跟随系统"), "简体中文", "English"};
            seg.selectedIndex = i18n::languageSettingIndex(s.language);
            seg.radius = theme.radii.segmentedOuter;
            YGNodeRef n = yb.addBoundChild(col, std::move(seg));
            YGNodeStyleSetHeight(n, 60.0f);
            YGNodeStyleSetMargin(n, YGEdgeTop, 4.0f);
        }

        {
            LayoutItem lbl{};
            lbl.id = "lbl_sys_start_page";
            lbl.kind = LayoutItemKind::NavSectionLabel;
            lbl.title = tr(locale, "cc.system.start_page", "控制中心默认打开页面");
            YGNodeRef ln = yb.addBoundChild(col, std::move(lbl));
            YGNodeStyleSetHeight(ln, 18.0f);
            YGNodeStyleSetMargin(ln, YGEdgeTop, 6.0f);

            YGNodeRef startPageRow = yb.addChild(col);
            YGNodeStyleSetFlexDirection(startPageRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(startPageRow, YGWrapWrap);
            YGNodeStyleSetGap(startPageRow, YGGutterAll, 8.0f);

            const int activeStartIdx = startPageIndex(s.controlCenterStartPage);
            const std::array<std::pair<const char*, std::string>, 9> startPages = {{
                {"island", tr(locale, "cc.nav.island_short", "灵动岛")},
                {"focus_clipboard", tr(locale, "cc.nav.focus_clipboard_short", "专注")},
                {"widgets", tr(locale, "cc.nav.widgets_short", "组件")},
                {"music_lyrics", tr(locale, "cc.nav.music_lyrics_short", "音乐")},
                {"notifications_devices", tr(locale, "cc.nav.notifications_devices_short", "通知")},
                {"ai_quota", tr(locale, "cc.nav.ai_quota_short", "额度")},
                {"mail_verify", tr(locale, "cc.nav.mail_verify_short", "邮箱")},
                {"health_reminders", tr(locale, "cc.nav.health_reminders_short", "健康")},
                {"system", tr(locale, "cc.nav.system_short", "系统")},
            }};
            for (int idx = 0; idx < static_cast<int>(startPages.size()); ++idx) {
                LayoutItem chip{};
                chip.id = std::string("chip_start_page_") + startPages[idx].first;
                chip.kind = LayoutItemKind::FilterChip;
                chip.interactive = true;
                chip.title = startPages[idx].second;
                chip.active = (activeStartIdx == idx);
                chip.radius = 16.0f;
                YGNodeRef cn = yb.addBoundChild(startPageRow, std::move(chip));
                YGNodeStyleSetHeight(cn, 32.0f);
                YGNodeStyleSetPadding(cn, YGEdgeHorizontal, 12.0f);
                YGNodeStyleSetMinWidth(cn, 84.0f);
            }
        }

        // Diagnostics & Maintenance Action Capsules
        YGNodeRef diagRow = yb.addChild(col);
        YGNodeStyleSetFlexDirection(diagRow, YGFlexDirectionRow);
        YGNodeStyleSetFlexWrap(diagRow, YGWrapWrap);
        YGNodeStyleSetGap(diagRow, YGGutterAll, 8.0f);
        YGNodeStyleSetMargin(diagRow, YGEdgeTop, 6.0f);

        auto addDiagChip = [&](std::string id, std::string title, bool active) {
            LayoutItem chip{};
            chip.id = std::move(id);
            chip.kind = LayoutItemKind::FilterChip;
            chip.interactive = true;
            chip.title = std::move(title);
            chip.active = active;
            chip.radius = 17.0f;
            YGNodeRef cn = yb.addBoundChild(diagRow, std::move(chip));
            YGNodeStyleSetHeight(cn, 34.0f);
            YGNodeStyleSetPadding(cn, YGEdgeHorizontal, 14.0f);
            YGNodeStyleSetMinWidth(cn, 118.0f);
        };

        addDiagChip("btn_sys_collect_logs", "导出诊断快照", true);
        addDiagChip("btn_sys_reset_appearance", "重置外观尺寸", false);
        addDiagChip("btn_sys_reset_colors", "恢复默认配色", false);
    }

    // --- Right Column: Software Updates + About & Licenses ---
    {
        YGNodeRef rightCol = yb.addChild(midRow);
        YGNodeStyleSetFlexDirection(rightCol, YGFlexDirectionColumn);
        YGNodeStyleSetGap(rightCol, YGGutterRow, 16.0f);
        if (twoCol) {
            YGNodeStyleSetFlexGrow(rightCol, 0.95f);
            YGNodeStyleSetFlexBasis(rightCol, 0.0f);
        }

        // Card A: Software Updates (DotIsle.Updater.exe)
        {
            const bool channelLocked = isUpdateChannelLocked(live.softwareUpdate.phase);
            LayoutItem card{};
            card.id = "card_system_updates";
            card.kind = LayoutItemKind::BentoCard;
            card.title = "版本更新与 OTA";
            card.subtitle = channelLocked ? "更新任务进行中，完成后可切换渠道与更新源"
                                          : "对接 DotIsle.Updater.exe · 支持 SHA-256 校验与回滚";
            card.radius = theme.radii.bentoCard;
            YGNodeRef col = yb.addBoundChild(rightCol, std::move(card));
            YGNodeStyleSetFlexDirection(col, YGFlexDirectionColumn);
            setPadding(col, 20.0f, 66.0f, 20.0f, 18.0f);
            YGNodeStyleSetGap(col, YGGutterRow, 12.0f);

            {
                LayoutItem seg{};
                seg.id = "seg_sys_update_channel";
                seg.kind = LayoutItemKind::SegmentedControl;
                seg.interactive = !channelLocked;
                seg.title = "更新通道";
                seg.options = {"正式版 Stable", "测试版 Beta"};
                seg.selectedIndex = (s.updateChannel == "beta") ? 1 : 0;
                seg.radius = theme.radii.segmentedOuter;
                YGNodeRef n = yb.addBoundChild(col, std::move(seg));
                YGNodeStyleSetHeight(n, 58.0f);
            }

            {
                LayoutItem seg{};
                seg.id = "seg_sys_update_source";
                seg.kind = LayoutItemKind::SegmentedControl;
                seg.interactive = !channelLocked;
                seg.title = "下载更新源";
                seg.options = {"GitCode 镜像", "GitHub 官方"};
                seg.selectedIndex = (s.updateSource == "github") ? 1 : 0;
                seg.radius = theme.radii.segmentedOuter;
                YGNodeRef n = yb.addBoundChild(col, std::move(seg));
                YGNodeStyleSetHeight(n, 58.0f);
            }

            {
                LayoutItem sw{};
                sw.id = "sw_sys_auto_update";
                sw.kind = LayoutItemKind::SwitchRow;
                sw.interactive = true;
                sw.title = "后台自动检查更新";
                sw.subtitle = "仅检查新版本，下载与安装由你确认";
                sw.active = s.autoCheckUpdatesEnabled;
                sw.radius = 12.0f;
                YGNodeRef n = yb.addBoundChild(col, std::move(sw));
                YGNodeStyleSetHeight(n, 48.0f);
            }

            // OTA Status & Progress Card + Action Button
            {
                const auto action = updatePrimaryAction(live.softwareUpdate.phase);
                LayoutItem statusCard{};
                statusCard.id = "card_sys_update_status";
                statusCard.kind = LayoutItemKind::UpdateStatusCard;
                statusCard.title = updateStatusTitle(live.softwareUpdate.phase, live.softwareUpdate.version);
                statusCard.subtitle = updateStatusDetail(live.softwareUpdate);
                statusCard.badge = (s.updateChannel == "beta") ? "Beta" : "Stable";
                statusCard.value = updateProgressFraction(live.softwareUpdate);
                statusCard.active = (live.softwareUpdate.phase == "ready" || live.softwareUpdate.phase == "available" ||
                                     live.softwareUpdate.phase == "completed");
                statusCard.danger = (live.softwareUpdate.phase == "failed");
                statusCard.icon = IconId::Download;
                statusCard.radius = theme.radii.innerTile;
                YGNodeRef sn = yb.addBoundChild(col, std::move(statusCard));
                YGNodeStyleSetFlexDirection(sn, YGFlexDirectionColumn);
                YGNodeStyleSetJustifyContent(sn, YGJustifyFlexEnd);
                setPadding(sn, 14.0f, 14.0f, 14.0f, 12.0f);
                YGNodeStyleSetMinHeight(sn, 124.0f);

                YGNodeRef btnRow = yb.addChild(sn);
                YGNodeStyleSetFlexDirection(btnRow, YGFlexDirectionRow);
                YGNodeStyleSetFlexWrap(btnRow, YGWrapWrap);
                YGNodeStyleSetGap(btnRow, YGGutterAll, 8.0f);

                LayoutItem actBtn{};
                actBtn.id = "btn_sys_update_action";
                actBtn.kind = LayoutItemKind::HeroActionButton;
                actBtn.interactive = action.enabled;
                actBtn.title = action.label;
                actBtn.widgetId = action.command;
                actBtn.icon = IconId::Download;
                actBtn.active = true;
                actBtn.radius = theme.radii.buttonPill;
                YGNodeRef bn = yb.addBoundChild(btnRow, std::move(actBtn));
                YGNodeStyleSetWidth(bn, 152.0f);
                YGNodeStyleSetHeight(bn, 34.0f);

                if (live.softwareUpdate.phase == "ready") {
                    LayoutItem cancelBtn{};
                    cancelBtn.id = "btn_sys_update_cancel";
                    cancelBtn.kind = LayoutItemKind::HeroActionButton;
                    cancelBtn.interactive = true;
                    cancelBtn.title = tr(locale, "cc.common.cancel", "取消");
                    cancelBtn.icon = IconId::RotateCcw;
                    cancelBtn.active = false;
                    cancelBtn.radius = theme.radii.buttonPill;
                    YGNodeRef cn = yb.addBoundChild(btnRow, std::move(cancelBtn));
                    YGNodeStyleSetWidth(cn, 88.0f);
                    YGNodeStyleSetHeight(cn, 34.0f);
                }

                const bool showChangelogTrigger =
                    (live.softwareUpdate.phase == "available" || live.softwareUpdate.phase == "ready" ||
                     live.softwareUpdate.phase == "upToDate" || live.softwareUpdate.phase == "idle" ||
                     !live.softwareUpdate.releaseNotes.empty());
                if (showChangelogTrigger) {
                    LayoutItem notesBtn{};
                    notesBtn.id = "btn_sys_update_changelog";
                    notesBtn.kind = LayoutItemKind::HeroActionButton;
                    notesBtn.interactive = true;
                    notesBtn.title = state.releaseNotesExpanded
                                         ? tr(locale, "cc.system.changelog_hide", "收起更新日志")
                                         : tr(locale, "cc.system.changelog_view", "查看更新日志");
                    notesBtn.icon = IconId::Info;
                    notesBtn.active = false;
                    notesBtn.radius = theme.radii.buttonPill;
                    YGNodeRef rnBtn = yb.addBoundChild(btnRow, std::move(notesBtn));
                    YGNodeStyleSetWidth(rnBtn, 136.0f);
                    YGNodeStyleSetHeight(rnBtn, 34.0f);
                }
            }

            // Bounded collapsible release notes block when phase is available/ready/upToDate or user expanded
            const bool phaseShowsNotes =
                (live.softwareUpdate.phase == "available" || live.softwareUpdate.phase == "ready" ||
                 live.softwareUpdate.phase == "upToDate");
            if ((phaseShowsNotes && !live.softwareUpdate.releaseNotes.empty()) || state.releaseNotesExpanded) {
                auto summarizeNotes = [](std::string_view raw) -> std::string {
                    std::string out;
                    out.reserve(std::min<std::size_t>(raw.size(), 160u));
                    bool prevSpace = false;
                    std::size_t codepoints = 0;
                    for (std::size_t i = 0; i < raw.size() && codepoints < 78u;) {
                        const unsigned char c = static_cast<unsigned char>(raw[i]);
                        if (c == '\r' || c == '\n') {
                            if (!out.empty() && !prevSpace) {
                                out += " · ";
                                prevSpace = true;
                                ++codepoints;
                            }
                            ++i;
                            continue;
                        }
                        if (c == ' ' || c == '\t') {
                            if (!out.empty() && !prevSpace) {
                                out.push_back(' ');
                                prevSpace = true;
                                ++codepoints;
                            }
                            ++i;
                            continue;
                        }
                        prevSpace = false;
                        std::size_t seqLen = 1u;
                        if ((c & 0xE0u) == 0xC0u)
                            seqLen = 2u;
                        else if ((c & 0xF0u) == 0xE0u)
                            seqLen = 3u;
                        else if ((c & 0xF8u) == 0xF0u)
                            seqLen = 4u;
                        if (i + seqLen > raw.size()) break;
                        out.append(raw.substr(i, seqLen));
                        i += seqLen;
                        ++codepoints;
                    }
                    if (codepoints >= 78u) {
                        out += "…";
                    }
                    return out;
                };

                const std::string notesVer =
                    live.softwareUpdate.version.empty() ? versionStr : live.softwareUpdate.version;
                LayoutItem notesCard{};
                notesCard.id = "card_sys_release_notes";
                notesCard.kind = LayoutItemKind::GlobalStatusBanner;
                notesCard.active = true;
                notesCard.danger = false;
                notesCard.icon = IconId::Info;
                notesCard.title = tr(locale, "cc.system.changelog_title", "版本更新日志") + " · v" + notesVer;
                notesCard.subtitle =
                    live.softwareUpdate.releaseNotes.empty()
                        ? tr(locale, "cc.system.changelog_empty", "暂无缓存的更新日志，点击「查看更新日志」拉取")
                        : summarizeNotes(live.softwareUpdate.releaseNotes);
                notesCard.radius = theme.radii.innerTile;
                YGNodeRef rnc = yb.addBoundChild(col, std::move(notesCard));
                YGNodeStyleSetHeight(rnc, 64.0f);
            }
        }

        // Card B: About & Open-Source Licenses + GitHub Issues Feedback Link
        {
            LayoutItem about{};
            about.id = "card_system_about";
            about.kind = LayoutItemKind::AboutCard;
            about.title = "关于点屿 DotIsle";
            about.subtitle = "默认 DotIsle.Center.Native.exe · --legacy-center 回退";
            about.valueText = "MIT License · Meta Yoga v3.2.1 · Direct2D 1.1 · Noto Sans SC";
            about.badge = "v" + versionStr;
            about.icon = IconId::Info;
            about.radius = theme.radii.bentoCard;
            YGNodeRef n = yb.addBoundChild(rightCol, std::move(about));
            YGNodeStyleSetFlexDirection(n, YGFlexDirectionColumn);
            YGNodeStyleSetJustifyContent(n, YGJustifyFlexEnd);
            setPadding(n, 18.0f, 18.0f, 18.0f, 14.0f);
            YGNodeStyleSetHeight(n, 154.0f);

            YGNodeRef aboutBtnRow = yb.addChild(n);
            YGNodeStyleSetFlexDirection(aboutBtnRow, YGFlexDirectionRow);
            YGNodeStyleSetGap(aboutBtnRow, YGGutterColumn, 8.0f);

            LayoutItem issuesBtn{};
            issuesBtn.id = "btn_sys_github_issues";
            issuesBtn.kind = LayoutItemKind::HeroActionButton;
            issuesBtn.interactive = true;
            issuesBtn.title = tr(locale, "cc.system.github_issues", "反馈问题 (GitHub Issues)");
            issuesBtn.icon = IconId::Info;
            issuesBtn.active = false;
            issuesBtn.radius = theme.radii.buttonPill;
            YGNodeRef ibn = yb.addBoundChild(aboutBtnRow, std::move(issuesBtn));
            YGNodeStyleSetWidth(ibn, 212.0f);
            YGNodeStyleSetHeight(ibn, 32.0f);
        }
    }

    // 4.5 Full-Width Bento Card: Config Backup, Import/Export & Factory Reset (Step 4)
    {
        LayoutItem card{};
        card.id = "card_system_backup";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "配置备份与恢复";
        card.subtitle = state.backupStatusMessage.empty()
                            ? "版本化 JSON 快照 + SHA-256 校验 · 导入与恢复默认前自动生成回滚保护备份"
                            : state.backupStatusMessage;
        card.radius = theme.radii.bentoCard;
        YGNodeRef col = yb.addBoundChild(contentCol, std::move(card));
        YGNodeStyleSetFlexDirection(col, YGFlexDirectionColumn);
        setPadding(col, 20.0f, 66.0f, 20.0f, 20.0f);
        YGNodeStyleSetGap(col, YGGutterRow, 12.0f);

        // Action buttons row (backup count & latest timestamp shown in card subtitle)
        {
            YGNodeRef btnRow = yb.addChild(col);
            YGNodeStyleSetFlexDirection(btnRow, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(btnRow, YGWrapWrap);
            YGNodeStyleSetGap(btnRow, YGGutterAll, 10.0f);

            auto addBackupAction = [&](std::string id, std::string title, IconId icon, bool primary, bool danger,
                                       bool interactive, float width) {
                LayoutItem btn{};
                btn.id = std::move(id);
                btn.kind = LayoutItemKind::HeroActionButton;
                btn.interactive = interactive;
                btn.title = std::move(title);
                btn.icon = icon;
                btn.active = primary;
                btn.danger = danger;
                btn.radius = theme.radii.buttonPill;
                YGNodeRef bn = yb.addBoundChild(btnRow, std::move(btn));
                YGNodeStyleSetWidth(bn, width);
                YGNodeStyleSetHeight(bn, 36.0f);
            };

            addBackupAction("btn_sys_backup_export", "导出配置备份", IconId::Download, true, false, true, 144.0f);
            addBackupAction("btn_sys_backup_import", "导入配置", IconId::FolderOpen, false, false, true, 122.0f);
            addBackupAction("btn_sys_backup_restore_latest", "恢复最近备份", IconId::RotateCcw, false, false,
                            state.autoBackupCount > 0, 140.0f);
            addBackupAction("btn_sys_factory_reset",
                            state.confirmFactoryResetPending ? "确认恢复默认？" : "一键恢复默认", IconId::Trash,
                            state.confirmFactoryResetPending, true, true,
                            state.confirmFactoryResetPending ? 160.0f : 144.0f);

            if (state.confirmFactoryResetPending) {
                LayoutItem cancelChip{};
                cancelChip.id = "btn_sys_factory_reset_cancel";
                cancelChip.kind = LayoutItemKind::FilterChip;
                cancelChip.interactive = true;
                cancelChip.title = "取消重置";
                cancelChip.active = false;
                cancelChip.radius = 16.0f;
                YGNodeRef cn = yb.addBoundChild(btnRow, std::move(cancelChip));
                YGNodeStyleSetHeight(cn, 36.0f);
                YGNodeStyleSetPadding(cn, YGEdgeHorizontal, 14.0f);
                YGNodeStyleSetMinWidth(cn, 96.0f);
            }
        }
    }

    // 5. Bottom Full-Width Bento Card: Global Hotkeys
    {
        LayoutItem card{};
        card.id = "card_system_hotkeys";
        card.kind = LayoutItemKind::BentoCard;
        card.title = "全局快捷键";
        if (!state.hotkeyConflictMessage.empty()) {
            card.subtitle = "冲突提示：" + state.hotkeyConflictMessage;
        } else if (!state.recordingHotkeyKey.empty()) {
            card.subtitle = "录入模式：请直接按下目标组合键（如 Ctrl+Alt+E），按 Esc 取消";
        } else {
            card.subtitle = "点击任一行录入或切换组合键 · 支持跨槽位冲突校验、清除与一键重置";
        }
        card.radius = theme.radii.bentoCard;
        YGNodeRef col = yb.addBoundChild(contentCol, std::move(card));
        YGNodeStyleSetFlexDirection(col, YGFlexDirectionColumn);
        setPadding(col, 20.0f, 66.0f, 20.0f, 20.0f);
        YGNodeStyleSetGap(col, YGGutterRow, 10.0f);

        // Top toolbar inside Hotkeys card
        {
            YGNodeRef bar = yb.addChild(col);
            YGNodeStyleSetFlexDirection(bar, YGFlexDirectionRow);
            YGNodeStyleSetFlexWrap(bar, YGWrapWrap);
            YGNodeStyleSetGap(bar, YGGutterAll, 8.0f);
            YGNodeStyleSetMargin(bar, YGEdgeBottom, 2.0f);

            LayoutItem resetChip{};
            resetChip.id = "btn_sys_hotkeys_reset";
            resetChip.kind = LayoutItemKind::FilterChip;
            resetChip.interactive = true;
            resetChip.title = "重置默认快捷键";
            resetChip.active = false;
            resetChip.radius = 16.0f;
            YGNodeRef rn = yb.addBoundChild(bar, std::move(resetChip));
            YGNodeStyleSetHeight(rn, 32.0f);
            YGNodeStyleSetPadding(rn, YGEdgeHorizontal, 14.0f);
            YGNodeStyleSetMinWidth(rn, 132.0f);

            if (!state.recordingHotkeyKey.empty()) {
                LayoutItem cancelRec{};
                cancelRec.id = "btn_sys_hotkeys_cancel_rec";
                cancelRec.kind = LayoutItemKind::FilterChip;
                cancelRec.interactive = true;
                cancelRec.title = "取消录入";
                cancelRec.active = true;
                cancelRec.radius = 16.0f;
                YGNodeRef cn = yb.addBoundChild(bar, std::move(cancelRec));
                YGNodeStyleSetHeight(cn, 32.0f);
                YGNodeStyleSetPadding(cn, YGEdgeHorizontal, 14.0f);
                YGNodeStyleSetMinWidth(cn, 94.0f);
            }
        }

        // 5 real hotkey slot rows
        for (const auto& spec : hotkeyCatalog()) {
            const std::string& combo = hotkeyValueFor(spec.key);
            const bool isRecording = (state.recordingHotkeyKey == spec.key);

            bool activeFlag = false;
            bool activeKnown = false;
            std::string errText;
            if (spec.key == "QuickReminderHotkey") {
                activeFlag = live.quickHotkeyActive;
                activeKnown = live.quickHotkeyActiveKnown;
            } else if (spec.key == "IslandExpandHotkey") {
                activeFlag = live.islandExpandHotkeyActive;
                activeKnown = live.islandExpandHotkeyActiveKnown;
            } else if (spec.key == "IslandToggleVisibleHotkey") {
                activeFlag = live.islandToggleVisibleHotkeyActive;
                activeKnown = live.islandToggleVisibleHotkeyActiveKnown;
            } else if (spec.key == "IslandCycleHotkey") {
                activeFlag = live.islandCycleHotkeyActive;
                activeKnown = live.islandCycleHotkeyActiveKnown;
            } else if (spec.key == "ClipboardHotkey") {
                errText = live.clipboardHotkeyError;
                activeFlag =
                    live.clipboardHotkeyActiveKnown ? live.clipboardHotkeyActive : (errText.empty() && !combo.empty());
                activeKnown = live.clipboardHotkeyActiveKnown || !errText.empty() || live.connected;
            }

            LayoutItem row{};
            row.id = "hk_row_" + std::string(spec.key);
            row.kind = LayoutItemKind::HotkeyRow;
            row.interactive = true;
            row.widgetId = std::string(spec.key);
            row.title = std::string(spec.title);
            row.subtitle = isRecording ? "正在等待按键组合…（再次点击可切换推荐预设）" : std::string(spec.subtitle);
            row.valueText = isRecording ? "按下组合键…" : (combo.empty() ? "尚未设置" : combo);
            row.badge = isRecording ? "录入中" : formatHotkeyStatusBadge(combo, activeFlag, activeKnown, errText);
            row.icon = IconId::Keyboard;
            row.active = isRecording || (!combo.empty() && (!activeKnown || activeFlag) && errText.empty());
            row.danger = !errText.empty() || (!combo.empty() && activeKnown && !activeFlag);
            row.radius = theme.radii.innerTile;

            YGNodeRef rowNode = yb.addBoundChild(col, std::move(row));
            YGNodeStyleSetHeight(rowNode, 62.0f);
            YGNodeStyleSetFlexDirection(rowNode, YGFlexDirectionRow);
            YGNodeStyleSetJustifyContent(rowNode, YGJustifyFlexEnd);
            YGNodeStyleSetAlignItems(rowNode, YGAlignCenter);
            setPadding(rowNode, 12.0f, 0.0f, 12.0f, 0.0f);
            YGNodeStyleSetGap(rowNode, YGGutterColumn, 6.0f);

            // Inline clear button when combo is non-empty and not actively recording
            if (!combo.empty() && !isRecording) {
                LayoutItem clr{};
                clr.id = "hk_clr_" + std::string(spec.key);
                clr.kind = LayoutItemKind::WidgetIconButton;
                clr.interactive = true;
                clr.widgetId = std::string(spec.key);
                clr.icon = IconId::Trash;
                clr.danger = true;
                clr.radius = 9.0f;
                YGNodeRef cn = yb.addBoundChild(rowNode, std::move(clr));
                YGNodeStyleSetWidth(cn, 32.0f);
                YGNodeStyleSetHeight(cn, 32.0f);
            }
        }
    }

    // 6. Full-Width Sponsor & Support Card (WeChat Appreciation & Alipay QR + Donor Wall)
    {
        LayoutItem sponsor{};
        sponsor.id = "card_system_sponsor";
        sponsor.kind = LayoutItemKind::SponsorCard;
        sponsor.title = tr(locale, "cc.sponsor.title", "支持与赞助");
        sponsor.subtitle = tr(locale, "cc.sponsor.subtitle", "点屿由个人独立开源维护，感谢每一份鼓励与支持");
        sponsor.badge = tr(locale, "cc.sponsor.badge", "感谢支持");
        sponsor.valueText = tr(locale, "cc.sponsor.note", "请在转账的时候备注您的id，以便我们将您的id写在捐赠名单上");
        sponsor.options = {
            tr(locale, "cc.sponsor.wechat.title", "微信赞赏码"),
            tr(locale, "cc.sponsor.wechat.subtitle", "打开微信扫一扫"),
            tr(locale, "cc.sponsor.alipay.title", "支付宝收款码"),
            tr(locale, "cc.sponsor.alipay.subtitle", "打开支付宝扫一扫"),
            tr(locale, "cc.sponsor.wall.title", "捐赠名单 · 致谢墙"),
            tr(locale, "cc.sponsor.wall.subtitle", "感谢以下朋友的赞助支持，你们的鼓励是点屿持续更新的最大动力"),
        };
        sponsor.sponsorNames = {"💖 爱发电用户_cd84b"};
        sponsor.icon = IconId::Heart;
        sponsor.radius = theme.radii.bentoCard;
        const float textScale = std::clamp(state.textScaleFactor, 1.0f, 2.0f);
        const bool stackedQr = (state.viewportWidth < 780.0f) || (textScale >= 1.5f && state.viewportWidth < 960.0f);
        const float headerH = std::max(46.0f, std::ceil(46.0f * textScale));
        const float noteH = std::max(38.0f, std::ceil(38.0f * textScale * (textScale > 1.35f ? 1.35f : 1.0f)));
        const float qrHeaderH = std::max(54.0f, std::ceil(54.0f * textScale));
        const float qrFrameH = stackedQr ? 178.0f : 192.0f;
        const float qrCardH = qrHeaderH + qrFrameH;
        const float qrSectionH = stackedQr ? (qrCardH * 2.0f + 12.0f) : qrCardH;
        const std::size_t donorRows = std::max<std::size_t>(1, (sponsor.sponsorNames.size() + 1) / 2);
        const float wallHeaderH =
            (stackedQr || textScale > 1.15f) ? std::ceil(52.0f * textScale) : std::ceil(30.0f * textScale);
        const float chipH = std::max(28.0f, std::ceil(28.0f * textScale));
        const float wallH =
            std::max(78.0f, wallHeaderH + 10.0f + static_cast<float>(donorRows) * (chipH + 8.0f) + 12.0f);
        const float targetSponsorH = 18.0f + headerH + 10.0f + noteH + 12.0f + qrSectionH + 12.0f + wallH + 16.0f;
        const float preScaleH = (textScale > 1.001f) ? (targetSponsorH / textScale) : targetSponsorH;
        YGNodeRef n = yb.addBoundChild(contentCol, std::move(sponsor));
        YGNodeStyleSetHeight(n, preScaleH);
    }
}

} // namespace dotisle::cc::layout_detail
