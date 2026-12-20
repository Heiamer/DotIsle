#include "cc/controller.h"
#include "cc/appearance_model.h"
#include "cc/i18n.h"
#include "cc/preview_svg.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <tuple>
#include <vector>

int main(int argc, char** argv) {
    using namespace dotisle::cc;

    std::string outDir = "/tmp";
    std::string fontDirUri;
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--out-dir")
            outDir = argv[++i];
        else if (arg == "--font-dir-uri")
            fontDirUri = argv[++i];
    }

    std::filesystem::create_directories(outDir);

    // Load localization catalogs so en-US and zh-CN previews render complete translations
    if (std::filesystem::exists("Assets/Locales")) {
        i18n::loadFromLocalesDir("Assets/Locales");
    } else if (std::filesystem::exists("../../Assets/Locales")) {
        i18n::loadFromLocalesDir("../../Assets/Locales");
    }

    auto writePreview = [&](const std::string& filename, const ControlCenterState& state) {
        const auto& s = state.store.settings();
        const auto theme =
            (s.controlCenterMonetEnabled && s.islandColorSource == "Custom")
                ? makeThemeWithAccent(state.themeMode, parseHexColor(s.islandDynamicSeedColor, 0x1668E8u),
                                      s.dynamicColorHighContrast)
                : makeTheme(state.themeMode);
        const auto tree = computeLayout(state, theme);
        const auto svg = renderControlCenterSvg(state, tree, theme, fontDirUri);
        const auto outPath = std::filesystem::path(outDir) / filename;
        std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
        ofs << svg;
        ofs.close();
        std::cout << "Generated " << outPath.string() << " (" << tree.viewportWidth << "x" << tree.viewportHeight
                  << ", items=" << tree.items.size() << ", contentH=" << tree.contentTotalHeight << ")\n";
    };

    // 1. Dynamic Island (Light Theme, 16:10 1200x760, zh-CN)
    {
        ControlCenterState st{};
        st.activePage = PageId::Island;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.live.connected = true;
        st.live.islandVisible = true;
        st.live.expanded = false;
        st.live.title = "Afterglow";
        st.live.artist = "DotIsle Studio";
        st.live.currentLine = "晚风经过海岸 · 轻落桌面之上";
        st.store.settings().language = "zh-CN";
        st.store.settings().islandOpacity = 86;
        st.store.settings().compactWidth = 286;
        st.store.settings().capsuleCornerRadius = 22;
        st.store.settings().hideWhenFullscreen = false;
        writePreview("preview-island-light.svg", st);

        // 1b. Dynamic Island (Light Theme, 16:10 1200x760, en-US) — P2 i18n showcase
        st.store.settings().language = "en-US";
        st.live.currentLine = "Evening breeze over the coast · Softly resting on desktop";
        writePreview("preview-island-en-light.svg", st);
    }

    // 2. Dynamic Island (Dark Theme, 16:10 1200x760) — live expanded Dynamic Island music card
    {
        ControlCenterState st{};
        st.activePage = PageId::Island;
        st.themeMode = ThemeMode::Dark;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.live.connected = true;
        st.live.islandVisible = true;
        st.live.expanded = true;
        st.live.title = "Nightfall Reverie";
        st.live.artist = "DotIsle Acoustics";
        st.live.currentLine = "星光落入海面，旋律在夜色中延展";
        st.store.settings().language = "zh-CN";
        st.store.settings().islandOpacity = 96;
        st.store.settings().compactWidth = 310;
        st.store.settings().capsuleCornerRadius = 24;
        writePreview("preview-island-dark.svg", st);

        // 2b. Dynamic Island (Dark Theme, 16:10 1200x760, en-US) — Dark i18n parity showcase
        st.store.settings().language = "en-US";
        st.live.currentLine = "Starlight falls softly across the night sea";
        writePreview("preview-island-en-dark.svg", st);
    }

    // 3. Focus & Clipboard (Light & Dark 16:10) — with 12px CircularProgressRing Pomodoro timer
    {
        ControlCenterState st{};
        st.activePage = PageId::FocusClipboard;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.live.connected = true;
        st.live.focusTimer.id = "pomo-1";
        st.live.focusTimer.mode = "pomodoro";
        st.live.focusTimer.phase = "focus";
        st.live.focusTimer.round = 2;
        st.live.focusTimer.rounds = 4;
        st.live.focusTimer.focusSeconds = 1500;
        st.live.focusTimer.durationSeconds = 1500;
        st.live.focusTimer.elapsedMs = 630000.0; // 10:30 elapsed -> 14:30 remaining (42%)
        st.live.focusTimer.running = true;
        st.live.focusTimer.todayFocusMs = 75 * 60000.0;
        st.live.clipboard.totalCount = 18;
        st.live.clipboard.pinnedCount = 3;
        st.live.clipboard.unpinnedCount = 15;
        st.live.fileShelf.count = 3;
        st.live.fileShelf.totalSizeBytes = 14820480u;
        st.live.fileShelf.totalSizeText = "14.1 MB";
        auto& s = st.store.settings();
        s.clipboard.enabled = true;
        s.clipboard.historyLimit = 50;
        s.clipboard.ignoreSensitive = true;
        s.hotkeys.clipboard = "Ctrl+Shift+V";
        s.fileShelf.enabled = true;
        s.fileShelf.autoExpandOnDrag = true;
        s.fileShelf.clearOnExit = true;
        writePreview("preview-focus-light.svg", st);

        st.themeMode = ThemeMode::Dark;
        writePreview("preview-focus-dark.svg", st);
    }

    // 4. Desktop Widgets (Light Theme) — Phase 2 Bento showcase
    {
        ControlCenterState st{};
        st.activePage = PageId::Widgets;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 980.0f;
        st.live.connected = true;
        st.live.displays = {
            {"DISPLAY1", R"(\\.\DISPLAY1)", "主显示器 · 4K", true},
            {"DISPLAY2", R"(\\.\DISPLAY2)", "副屏 · 2K", false},
        };
        st.store.settings().widgetSystemEnabled = true;
        st.store.settings().desktopWidgets = {
            {"w-music-1", "music", "medium", "couiLight", 1.00, 1.25, 36, 40, "", false, false, "", 0,
             JsonValue::object()},
            {"w-clock-1", "clock", "small", "solidDark", 1.00, 1.25, 1680, 40, "", false, true, "", 0,
             JsonValue::object()},
            {"w-system-1", "system", "medium", "couiDark", 1.00, 1.15, 36, 260, "DISPLAY2", false, false, "", 0,
             JsonValue::object()},
            {"w-weather-1", "weather", "medium", "solidLight", 0.88, 1.20, 1460, 260, "", true, false, "", 0,
             JsonValue::object()},
        };
        st.selectedWidgetId = "w-music-1";
        st.widgetCategory = WidgetCategory::All;
        writePreview("preview-widgets-light.svg", st);
    }

    // 5. Desktop Widgets (Dark Theme) — Phase 2 Bento showcase
    {
        ControlCenterState st{};
        st.activePage = PageId::Widgets;
        st.themeMode = ThemeMode::Dark;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 980.0f;
        st.live.connected = true;
        st.live.displays = {
            {"DISPLAY1", R"(\\.\DISPLAY1)", "主显示器 · 4K", true},
            {"DISPLAY2", R"(\\.\DISPLAY2)", "副屏 · 2K", false},
        };
        st.store.settings().widgetSystemEnabled = true;
        st.store.settings().desktopWidgets = {
            {"w-music-1", "music", "medium", "couiLight", 1.00, 1.25, 36, 40, "", false, false, "", 0,
             JsonValue::object()},
            {"w-clock-1", "clock", "small", "solidDark", 1.00, 1.25, 1680, 40, "", false, true, "", 0,
             JsonValue::object()},
            {"w-system-1", "system", "medium", "couiDark", 1.00, 1.15, 480, 260, "DISPLAY2", false, false, "", 0,
             JsonValue::object()},
            {"w-weather-1", "weather", "medium", "solidLight", 0.88, 1.20, 1460, 260, "", true, false, "", 0,
             JsonValue::object()},
        };
        st.selectedWidgetId = "w-system-1";
        st.widgetCategory = WidgetCategory::SystemMonitor;
        writePreview("preview-widgets-dark.svg", st);
    }

    // 6. Island Appearance Sub-Tab (Light Theme)
    {
        ControlCenterState st{};
        st.activePage = PageId::Island;
        st.islandSubTab = 1;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1120.0f;
        st.live.connected = true;
        st.live.expanded = true;
        st.live.title = "Afterglow";
        st.live.artist = "DotIsle Studio";
        st.live.currentLine = "晚风经过海岸 · 轻落桌面之上";
        auto& s = st.store.settings();
        s.settingsTheme = "Light";
        s.islandColorSource = "Content";
        s.islandDynamicSeedColor = "#2563EB";
        s.controlCenterMonetEnabled = true;
        s.expandedMonetEnabled = true;
        s.coverBackground = true;
        s.lyricColorFromCover = true;
        s.islandMaterial = "SmokedCrystal";
        s.islandOpacity = 86;
        s.acrylicCardFrost = 46;
        s.acrylicCardOpacity = 62;
        s.capsuleCornerRadius = 22;
        s.expandedCornerRadius = 30;
        s.expandedCoverOverlay = true;
        s.musicGlowEnabled = true;
        s.fontSize = 15;
        s.islandFontFamily = "";
        writePreview("preview-appearance-light.svg", st);
    }

    // 7. Music & Lyrics (Dark Theme)
    {
        ControlCenterState st{};
        st.activePage = PageId::MusicLyrics;
        st.themeMode = ThemeMode::Dark;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.live.connected = true;
        st.live.expanded = true;
        st.live.title = "Nightfall Reverie";
        st.live.artist = "DotIsle Acoustics";
        st.live.currentLine = "星光落入海面，旋律在夜色中延展";
        auto& s = st.store.settings();
        s.settingsTheme = "Dark";
        s.islandColorSource = "Custom";
        s.islandDynamicSeedColor = "#10B981";
        s.controlCenterCustomColor = "#10B981";
        s.controlCenterMonetEnabled = true;
        s.expandedMonetEnabled = true;
        s.coverBackground = true;
        s.lyricColorFromCover = true;
        s.islandMaterial = "AcrylicClassic";
        s.islandOpacity = 92;
        s.acrylicCardFrost = 58;
        s.acrylicCardOpacity = 68;
        s.capsuleCornerRadius = 24;
        s.expandedCornerRadius = 32;
        s.expandedCoverOverlay = true;
        s.musicGlowEnabled = true;
        s.fontSize = 15;
        s.islandFontFamily = "LXGW WenKai";
        writePreview("preview-appearance-dark.svg", st);
    }

    // 8. Notifications & Devices (Light Theme)
    {
        ControlCenterState st{};
        st.activePage = PageId::NotificationsDevices;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.live.connected = true;
        st.live.pluginsDirectory = R"(C:\Users\DotIsle\AppData\Local\DotIsle\Data\plugins)";
        st.live.pluginManifests = {
            {"ci.watch",
             "CI 流水线监视器",
             "1.1.0",
             "DotIsle Labs",
             "实时展示 GitHub Actions 构建进度",
             {"card.push", "card.actions"},
             "ipc",
             3000,
             true,
             true,
             "",
             1},
            {"pomodoro.lite",
             "轻量番茄钟",
             "1.0.2",
             "Community",
             "桌面专注计时与休息提醒卡片",
             {"card.push"},
             "state-file",
             5000,
             true,
             false,
             "",
             0},
        };
        st.live.activePluginCards = {
            {"build-main",
             "ci.watch",
             "DotIsle CI #412",
             "cpp-build-test · 14/14 用例运行中",
             "运行中",
             0.72,
             "#2563EB",
             "CI 72%",
             {{"open-log", "查看日志", "primary", true}},
             45000},
        };
        st.live.notificationAccess = "granted";
        st.live.notificationListening = true;
        st.live.notificationStatusMessage = "Windows 通知监听正常 · 与 LyricIsland.Native.Settings.v1 实时同步";
        st.live.hydrationDrankMl = 750;
        st.live.aiQuotaReadings = {
            {"q-codex", "codex", "Codex CLI", "Pro Plan · 本机零配置", "剩余 78%", 78, "5h 窗口剩余 78%", false},
            {"q-claude", "claude", "Claude Code", "Max · DPAPI 加密", "剩余 42%", 42, "sk-a••••9f2c · 正常", false},
            {"q-openrouter", "openrouter", "OpenRouter", "API 中转 · DPAPI", "剩余 $18.40", 64, "sk-o••••41e8 · 正常",
             false},
        };
        st.live.aiSessions = {
            {"sess-claude-1",
             "claude-code",
             "claude",
             "claude-sonnet-4-5",
             "DotIsle",
             "实现 AI 会话追踪引擎",
             "等待执行 ctest 审批",
             "awaiting_approval",
             142,
             72,
             18400,
             4200,
             42,
             "5h 剩余 42%",
             false,
             4242,
             0,
             "ap-1",
             "允许在终端运行 CTest 回归套件？",
             "ctest --test-dir build --output-on-failure",
             "D:\\Projects\\DotIsle"},
            {"sess-codex-2",
             "codex",
             "codex",
             "gpt-5-codex",
             "DotIsle",
             "接入控制中心 IPC",
             "编写单元测试",
             "running",
             65,
             55,
             9600,
             2100,
             78,
             "5h 剩余 78%",
             false,
             5120,
             0,
             "",
             "",
             "",
             "D:\\Projects\\DotIsle"},
        };
        st.live.aiSessionActiveCount = 2;
        st.live.aiSessionApprovalCount = 1;
        st.live.aiSessionUnreadCount = 2;
        st.live.aiSessionTotalTokens = 34300;
        st.live.aiSessionWatchPath = "Data/ai-sessions";
        st.live.imConversations = {
            {"wechat:林清", "wechat", "微信", "林清", "晚上 8 点发版前再核对一下灵动岛 IM 卡片间距",
             "晚上 8 点发版前再核对一下灵动岛 IM 卡片间距", 3, 2, 1766064000, 0, 0},
            {"feishu:DotIsle 研发群", "feishu", "飞书", "DotIsle 研发群", "PR #105 UIA 轻量正文抓取单测已全部通过",
             "PR #105 UIA 轻量正文抓取单测已全部通过", 2, 0, 1766063920, 0, 0},
            {"dingtalk:审批通知", "dingtalk", "钉钉", "审批通知", "v5.6.3 发布单已审批通过，可准备打包",
             "v5.6.3 发布单已审批通过，可准备打包", 1, 0, 1766063800, 0, 0},
        };
        st.live.imTotalUnread = 6;
        st.live.imWechatUnread = 3;
        st.live.imFeishuUnread = 2;
        st.live.imDingTalkUnread = 1;
        st.live.notificationHistory = {
            {"h-101", "notice", "Mail.OTP", "Mail.OTP", "QQ 邮箱 · 验证码", "登录验证码 849206",
             "点屿已自动提取 6 位验证码，点击灵动岛可直接复制", "2026-12-18", "21:18", "", true},
            {"h-102", "notice", "Tencent.QQNT", "Tencent.QQNT", "QQNT", "设计评审群 · 林清",
             "ColorOS 17 第四阶段原型已上传，请确认 Bento 卡片间距", "2026-12-18", "20:54", "", true},
            {"h-103", "todo", "LyricIsland.Todo", "LyricIsland.Todo", "待办提醒", "提交 C++23 单元测试与预览图",
             "晚上 22:00 前完成 GCC / Clang 双编译回归验证", "2026-12-18", "19:30", "todo-9", false},
            {"h-104", "device", "LyricIsland.Device", "LyricIsland.Device", "蓝牙设备", "AirPods Pro 已连接",
             "左耳 92% · 右耳 88% · 充电盒 76%", "2026-12-18", "18:45", "", false},
        };
        st.live.unreadNotificationCount = 2;
        st.live.unreadInbox.totalUnread = 10;
        st.live.unreadInbox.imUnread = 6;
        st.live.unreadInbox.systemUnread = 2;
        st.live.unreadInbox.mailUnread = 1;
        st.live.unreadInbox.pluginUnread = 1;
        st.live.calendarSync.enabledSourceCount = 2;
        st.live.calendarSync.totalEventCount = 4;
        st.live.calendarSync.pendingTodoCount = 3;
        st.live.calendarSync.activeReminder = CalendarReminderSummary{
            .uid = "mtg-arch",
            .occurrenceId = "mtg-arch@1766064330",
            .sourceId = "work-ics",
            .sourceName = "飞书工作日历",
            .colorHex = "#2563EB",
            .summary = "DotIsle v5.7 发布评审会",
            .location = "线上会议",
            .meetingUrl = "https://vc.feishu.cn/j/88442211",
            .meetingPlatform = "飞书会议",
            .startUtcSec = 1766064330,
            .endUtcSec = 1766066130,
            .secondsUntilStart = 330,
            .countdownText = "05:30",
            .timeRangeText = "14:30 - 15:00",
        };
        st.live.calendarSync.sources = {
            {"work-ics", "飞书工作日历", "IcsUrl", "https://calendar.example.com/work.ics", true, "#2563EB", 30, "", "",
             1766064000, "", 3, 2},
            {"icloud-caldav", "个人 iCloud 日历", "CalDav", "https://caldav.icloud.com/home/", true, "#10B981", 30,
             "alice@example.com", "${CALDAV_PASS}", 1766064000, "", 1, 1},
        };

        auto& s = st.store.settings();
        s.notificationsEnabled = true;
        s.pauseNotifications = false;
        s.notificationClickOpenApp = true;
        s.notificationHistoryEnabled = true;
        s.notificationHistoryDays = 14;
        s.notificationWhitelistEnabled = true;
        s.notificationBlacklistEnabled = false;
        s.notificationAllowedApps = {"QQNT", "QQ", "Feishu", "Outlook"};
        s.notificationBlockedApps = {"Discord"};
        s.aiQuotaMonitor.enabled = true;
        s.aiQuotaMonitor.codex = true;
        s.aiQuotaMonitor.claude = true;
        s.aiQuotaMonitor.antigravity = true;
        s.aiQuotaMonitor.cursor = false;
        s.aiQuotaMonitor.codexQuestions = true;
        s.aiQuotaMonitor.fiveHourThreshold = 20;
        s.aiQuotaMonitor.weeklyThreshold = 15;
        s.aiQuotaMonitor.relayCurrency = "USD";
        s.reminderPlugins.hydrationEnabled = true;
        s.reminderPlugins.hydrationMinutes = 60;
        s.reminderPlugins.hydrationGoalMl = 2000;
        s.reminderPlugins.hydrationServingMl = 250;
        s.reminderPlugins.sedentaryEnabled = true;
        s.reminderPlugins.sedentaryMinutes = 45;
        s.mailExtensionEnabled = true;
        s.verificationCodeEnabled = true;
        s.todoRemindersEnabled = true;
        s.calendarSync.enabled = true;
        s.calendarSync.reminderLeadMinutes = 10;
        s.calendarSync.syncIntervalMinutes = 30;
        s.calendarSync.showTodos = true;
        s.calendarSync.oneClickJoinEnabled = true;
        s.calendarSync.sources = st.live.calendarSync.sources;
        writePreview("preview-integrations-light.svg", st);
    }

    // 9. AI Quota (Light & Dark 16:10) — all 28 AI providers
    {
        ControlCenterState st{};
        st.activePage = PageId::AiQuota;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.live.connected = true;
        st.live.pluginsDirectory = R"(D:\Apps\DotIsle\Data\plugins)";
        st.live.pluginManifests = {
            {"ci.watch",
             "CI 流水线监视器",
             "1.1.0",
             "DotIsle Labs",
             "实时展示 GitHub Actions 构建进度",
             {"card.push", "card.actions"},
             "ipc",
             3000,
             true,
             true,
             "",
             1},
            {"pomodoro.lite",
             "轻量番茄钟",
             "1.0.2",
             "Community",
             "桌面专注计时与休息提醒卡片",
             {"card.push"},
             "state-file",
             5000,
             true,
             true,
             "",
             0},
        };
        st.live.activePluginCards = {
            {"build-main",
             "ci.watch",
             "DotIsle CI #412",
             "Release MSVC x64 · 构建通过",
             "已通过",
             1.0,
             "#10B981",
             "CI 100%",
             {{"open-log", "查看报告", "primary", true}},
             30000},
        };
        st.live.notificationAccess = "granted";
        st.live.notificationListening = true;
        st.live.notificationStatusMessage = "深色沉浸模式 · 通知监听与 DPAPI 加密收件箱同步中";
        st.live.hydrationDrankMl = 1250;
        st.live.aiQuotaReadings = {
            {"q-codex", "codex", "Codex CLI", "Pro Plan · 本机零配置", "剩余 82%", 82, "5h 窗口剩余 82%", false},
            {"q-claude", "claude", "Claude Code", "Max · DPAPI 加密", "剩余 16%", 16, "低于 20% 预警阈值", false},
            {"q-relay", "newapi", "New API 中转站", "中转站 · DPAPI", "授权已过期", 0, "请重新验证密钥", true},
        };
        st.live.aiSessions = {
            {"sess-claude-dark",
             "claude-code",
             "claude",
             "claude-sonnet-4-5",
             "DotIsle",
             "执行数据库迁移脚本",
             "等待确认 · migrate_v4.sql",
             "awaiting_approval",
             185,
             72,
             62400,
             14800,
             16,
             "剩余 16%",
             false,
             4812,
             0,
             "ap-dark-1",
             "允许执行 schema 迁移？",
             "psql -f migrations/migrate_v4.sql",
             "D:\\Projects\\DotIsle"},
            {"sess-codex-dark",
             "codex",
             "codex",
             "gpt-5-codex",
             "DotIsle",
             "重构控制中心主题渲染",
             "运行单元测试 (9/9)",
             "running",
             96,
             54,
             51000,
             20000,
             82,
             "5h 窗口剩余 82%",
             false,
             5304,
             0,
             "",
             "",
             "",
             "D:\\Projects\\DotIsle"},
        };
        st.live.aiSessionActiveCount = 2;
        st.live.aiSessionApprovalCount = 1;
        st.live.aiSessionUnreadCount = 2;
        st.live.aiSessionTotalTokens = 148200;
        st.live.aiSessionWatchPath = "Data/ai-sessions";
        st.live.imConversations = {
            {"dingtalk:产品研发群", "dingtalk", "钉钉", "产品研发群", "UIA 后台抓取已识别 2 条未读正文",
             "UIA 后台抓取已识别 2 条未读正文", 2, 1, 1766064100, 0, 0},
            {"feishu:设计评审", "feishu", "飞书", "设计评审", "6 来源 Chip 排版清晰无裁切",
             "6 来源 Chip 排版清晰无裁切", 4, 3, 1766063950, 0, 0},
        };
        st.live.imTotalUnread = 6;
        st.live.imDingTalkUnread = 2;
        st.live.imFeishuUnread = 4;
        st.live.notificationHistory = {
            {"h-201", "notice", "Mail.OTP", "Mail.OTP", "网易 163 邮箱", "安全登录验证码 319540",
             "IMAP 只读提取 · 凭据已由当前 Windows 账户 DPAPI 加密", "2026-12-18", "21:20", "", true},
            {"h-202", "timer", "LyricIsland.Timer", "LyricIsland.Timer", "专注计时", "番茄钟 25 分钟已完成",
             "建议起身活动 5 分钟并补充水分", "2026-12-18", "21:00", "", true},
            {"h-203", "notice", "Feishu", "Feishu", "飞书", "CI 流水线通知",
             "DotIsle cpp-build-test 全部单元测试已通过", "2026-12-18", "20:15", "", false},
            {"h-204", "device", "LyricIsland.Device", "LyricIsland.Device", "无线外设", "MX Master 3S 电量偏低",
             "当前剩余电量 15%，建议连接充电", "2026-12-18", "19:40", "", false},
        };
        st.live.unreadNotificationCount = 2;
        st.live.unreadInbox.totalUnread = 9;
        st.live.unreadInbox.imUnread = 6;
        st.live.unreadInbox.systemUnread = 1;
        st.live.unreadInbox.mailUnread = 1;
        st.live.unreadInbox.pluginUnread = 1;
        st.live.calendarSync.enabledSourceCount = 2;
        st.live.calendarSync.totalEventCount = 5;
        st.live.calendarSync.pendingTodoCount = 2;
        st.live.calendarSync.activeReminder = CalendarReminderSummary{
            .uid = "mtg-night",
            .occurrenceId = "mtg-night@1766065000",
            .sourceId = "team-ics",
            .sourceName = "研发团队订阅",
            .colorHex = "#6EA8FF",
            .summary = "夜间自动化构建与 UI 验收",
            .location = "腾讯会议",
            .meetingUrl = "https://meeting.tencent.com/dm/123456789",
            .meetingPlatform = "腾讯会议",
            .startUtcSec = 1766065000,
            .endUtcSec = 1766066800,
            .secondsUntilStart = 210,
            .countdownText = "03:30",
            .timeRangeText = "21:30 - 22:00",
        };
        st.live.calendarSync.sources = {
            {"team-ics", "研发团队订阅", "IcsUrl", "https://calendar.example.com/team.ics", true, "#6EA8FF", 15, "", "",
             1766064100, "", 4, 2},
            {"local-todo", "本地项目计划", "LocalIcsFile", "Data/project-plan.ics", true, "#10B981", 15, "", "",
             1766064100, "", 1, 0},
        };

        auto& s = st.store.settings();
        s.settingsTheme = "Dark";
        s.notificationsEnabled = true;
        s.pauseNotifications = false;
        s.notificationClickOpenApp = true;
        s.notificationHistoryEnabled = true;
        s.notificationHistoryDays = 7;
        s.notificationWhitelistEnabled = false;
        s.notificationBlacklistEnabled = true;
        s.notificationAllowedApps = {"QQNT", "WeChat", "Feishu"};
        s.notificationBlockedApps = {"Discord", "Slack"};
        st.filterAppsEditingBlacklist = true;
        s.aiQuotaMonitor.enabled = true;
        s.aiQuotaMonitor.codex = true;
        s.aiQuotaMonitor.claude = true;
        s.aiQuotaMonitor.antigravity = false;
        s.aiQuotaMonitor.cursor = true;
        s.aiQuotaMonitor.codexQuestions = true;
        s.aiQuotaMonitor.fiveHourThreshold = 20;
        s.aiQuotaMonitor.weeklyThreshold = 10;
        s.aiQuotaMonitor.relayCurrency = "CNY";
        s.reminderPlugins.hydrationEnabled = true;
        s.reminderPlugins.hydrationMinutes = 45;
        s.reminderPlugins.hydrationGoalMl = 2000;
        s.reminderPlugins.hydrationServingMl = 250;
        s.reminderPlugins.sedentaryEnabled = true;
        s.reminderPlugins.sedentaryMinutes = 60;
        s.mailExtensionEnabled = true;
        s.verificationCodeEnabled = true;
        s.todoRemindersEnabled = true;
        s.calendarSync.enabled = true;
        s.calendarSync.reminderLeadMinutes = 15;
        s.calendarSync.syncIntervalMinutes = 15;
        s.calendarSync.showTodos = true;
        s.calendarSync.oneClickJoinEnabled = true;
        s.calendarSync.sources = st.live.calendarSync.sources;
        writePreview("preview-integrations-dark.svg", st);
    }

    // 10. System, Hotkeys & Updates (Light Theme) — Phase 5 + Step 4 Backup Bento showcase
    {
        ControlCenterState st{};
        st.activePage = PageId::System;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1760.0f;
        st.live.connected = true;
        st.live.version = DOTISLE_VERSION_STR;
        st.live.dataDirectory = R"(C:\Users\DotIsle\AppData\Local\DotIsle\Data)";
        st.autoBackupCount = 4;
        st.latestBackupTime = "2026-12-19T04:15:00Z";
        st.latestBackupName = "pre-import-20261219-041500-0001.json";
        st.backupStatusMessage = "已导出配置备份 · SHA-256 校验通过（含 settings.json 与桌面小组件）";
        st.live.quickHotkeyActive = true;
        st.live.quickHotkeyActiveKnown = true;
        st.live.islandExpandHotkeyActive = true;
        st.live.islandExpandHotkeyActiveKnown = true;
        st.live.islandToggleVisibleHotkeyActive = false;
        st.live.islandToggleVisibleHotkeyActiveKnown = true;
        st.live.islandCycleHotkeyActive = false;
        st.live.islandCycleHotkeyActiveKnown = false;
        st.live.softwareUpdate = SoftwareUpdateState{
            .phase = "available",
            .version = "5.7.0",
            .message = "发现正式版 v5.7.0 · 原生控制中心默认入口与多源 OTA 校验增强",
            .receivedBytes = 0,
            .totalBytes = 0,
        };

        auto& s = st.store.settings();
        s.settingsTheme = "Light";
        s.autoStart = true;
        s.startupSignatureEnabled = true;
        s.startupGreetingEnabled = true;
        s.reduceMotion = false;
        s.alertAutoDismissEnabled = true;
        s.controlCenterStartPage = "overview";
        s.updateChannel = "stable";
        s.updateSource = "gitcode";
        s.autoCheckUpdatesEnabled = true;
        s.hotkeys.quickReminder = "Ctrl+Alt+R";
        s.hotkeys.islandExpand = "Ctrl+Alt+E";
        s.hotkeys.islandToggleVisible = "Ctrl+Alt+W";
        s.hotkeys.islandCycle = "";
        s.hotkeys.clipboard = "Ctrl+Shift+V";
        writePreview("preview-system-light.svg", st);
    }

    // 11. System, Hotkeys & Updates (Dark Theme) — Phase 5 + Step 4 Backup (confirm reset state)
    {
        ControlCenterState st{};
        st.activePage = PageId::System;
        st.themeMode = ThemeMode::Dark;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1760.0f;
        st.live.connected = true;
        st.live.version = DOTISLE_VERSION_STR;
        st.live.dataDirectory = R"(D:\Apps\DotIsle\Data)";
        st.autoBackupCount = 6;
        st.latestBackupTime = "2026-12-19T04:18:30Z";
        st.latestBackupName = "pre-reset-20261219-041830-0002.json";
        st.confirmFactoryResetPending = true;
        st.backupStatusMessage = "二次确认：再次点击「确认恢复默认？」将重置全部配置（重置前自动生成保护备份）";
        st.live.quickHotkeyActive = true;
        st.live.quickHotkeyActiveKnown = true;
        st.live.islandExpandHotkeyActive = true;
        st.live.islandExpandHotkeyActiveKnown = true;
        st.live.islandToggleVisibleHotkeyActive = true;
        st.live.islandToggleVisibleHotkeyActiveKnown = true;
        st.live.islandCycleHotkeyActive = true;
        st.live.islandCycleHotkeyActiveKnown = true;
        st.live.softwareUpdate = SoftwareUpdateState{
            .phase = "downloading",
            .version = "5.7.0-beta.1",
            .message = "",
            .receivedBytes = 18 * 1048576ULL + 419430ULL,
            .totalBytes = 24 * 1048576ULL,
        };
        st.recordingHotkeyKey = "IslandCycleHotkey";

        auto& s = st.store.settings();
        s.settingsTheme = "Dark";
        s.autoStart = true;
        s.startupSignatureEnabled = false;
        s.startupGreetingEnabled = true;
        s.reduceMotion = false;
        s.alertAutoDismissEnabled = true;
        s.controlCenterStartPage = "island";
        s.updateChannel = "beta";
        s.updateSource = "github";
        s.autoCheckUpdatesEnabled = true;
        s.hotkeys.quickReminder = "Ctrl+Alt+R";
        s.hotkeys.islandExpand = "Ctrl+Alt+E";
        s.hotkeys.islandToggleVisible = "Ctrl+Alt+W";
        s.hotkeys.islandCycle = "Ctrl+Alt+N";
        s.hotkeys.clipboard = "Ctrl+Shift+V";
        writePreview("preview-system-dark.svg", st);
    }

    // 12. Health Reminders (Light 16:10) — with 12px hydration CircularProgressRing
    {
        ControlCenterState st{};
        st.activePage = PageId::HealthReminders;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.live.connected = true;
        st.live.hydrationDrankMl = 1250;
        st.store.settings().reminderPlugins.hydrationEnabled = true;
        st.store.settings().reminderPlugins.hydrationGoalMl = 2000;
        st.store.settings().reminderPlugins.sedentaryEnabled = true;
        writePreview("preview-health-light.svg", st);
    }

    // 13. Narrow Viewport Reflow (480x760) — compact top 3x3 nav + 1-column Bento
    {
        ControlCenterState st{};
        st.activePage = PageId::Island;
        st.themeMode = ThemeMode::Light;
        st.viewportWidth = 480.0f;
        st.viewportHeight = 760.0f;
        st.live.connected = true;
        st.live.title = "Afterglow";
        st.live.artist = "DotIsle Studio";
        writePreview("preview-narrow-light.svg", st);
    }

    // 14. Stage 2: Persistent Mode Plan A (Light & Dark, 1200x1420 full view including Plan A Bento card)
    for (const bool dark : {false, true}) {
        ControlCenterState st{};
        st.activePage = PageId::Island;
        st.themeMode = dark ? ThemeMode::Dark : ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1480.0f;
        st.live.connected = true;
        st.live.islandVisible = true;
        st.live.expanded = false;
        st.live.isPlaying = true;
        st.live.title = "稻香 · 周杰伦";
        st.live.artist = "周杰伦";
        st.live.currentLine = "还记得你说家是唯一的城堡";
        st.live.residentCpu = 32.0;
        st.live.residentGpu = 45.0;
        st.live.residentMem = 64.0;
        st.live.residentWeatherTemp = 24.0;
        st.store.settings().language = "zh-CN";
        st.store.settings().islandMaterial = dark ? "SmokedCrystal" : "LightField";
        st.store.settings().persistent.enabled = true;
        st.store.settings().persistent.stripStyle = "pill_grouped";
        st.store.settings().persistent.pillTheme = dark ? "dark" : "light";
        writePreview(dark ? "preview-island-plan-a-dark.svg" : "preview-island-plan-a-light.svg", st);
    }

    // 15. Sponsor & Support Card Showcase (Light, Dark, and en-US Light, scrolled directly to SponsorCard)
    for (const auto& cfg : std::vector<std::tuple<const char*, bool, const char*>>{
             {"preview-sponsor-light.svg", false, "zh-CN"},
             {"preview-sponsor-dark.svg", true, "zh-CN"},
             {"preview-sponsor-en-light.svg", false, "en-US"},
         }) {
        ControlCenterState st{};
        st.activePage = PageId::System;
        st.themeMode = std::get<1>(cfg) ? ThemeMode::Dark : ThemeMode::Light;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.live.connected = true;
        st.live.version = DOTISLE_VERSION_STR;
        st.store.settings().language = std::get<2>(cfg);
        const auto theme = makeTheme(st.themeMode);
        const auto probeTree = computeLayout(st, theme);
        if (const auto* sp = probeTree.findById("card_system_sponsor")) {
            st.scrollOffsetY = std::max(0.0f, sp->rect.y - 120.0f);
        }
        writePreview(std::get<0>(cfg), st);
    }

    return 0;
}
