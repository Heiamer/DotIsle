#include "cc/ipc_client.h"

#include "test_check.h"
#include <iostream>

int main() {
    using namespace dotisle::cc;

    // 1. Pipe name resolution, validation & Windows path formatting
    CC_CHECK(isValidPipeName(kDefaultSettingsPipeName));
    CC_CHECK(isValidPipeName("LyricIsland.Settings.test.42"));
    CC_CHECK(isValidPipeName(std::string(kMaxPipeNameLength, 'a')));
    CC_CHECK(!isValidPipeName(""));
    CC_CHECK(!isValidPipeName("."));
    CC_CHECK(!isValidPipeName(".."));
    CC_CHECK(!isValidPipeName("LyricIsland..evil"));
    CC_CHECK(!isValidPipeName(R"(foo\bar)"));
    CC_CHECK(!isValidPipeName("foo/bar"));
    CC_CHECK(!isValidPipeName(R"(..\evil)"));
    CC_CHECK(!isValidPipeName("../evil"));
    CC_CHECK(!isValidPipeName("pipe with space"));
    CC_CHECK(!isValidPipeName("pipe\nname"));
    CC_CHECK(!isValidPipeName("pipe\rname"));
    CC_CHECK(!isValidPipeName("pipe\tname"));
    CC_CHECK(!isValidPipeName(std::string("pipe\0evil", 9)));
    CC_CHECK(!isValidPipeName("pipe\x1fname"));
    CC_CHECK(!isValidPipeName("pipe\x7fname"));
    CC_CHECK(!isValidPipeName(std::string(kMaxPipeNameLength + 1, 'a')));

    CC_CHECK(resolvePipeName("LyricIsland.Settings.test.42") == "LyricIsland.Settings.test.42");
    CC_CHECK(resolvePipeName(R"(..\evil)") == kDefaultSettingsPipeName);
    CC_CHECK(resolvePipeName("../evil") == kDefaultSettingsPipeName);
    CC_CHECK(resolvePipeName("foo\\bar") == kDefaultSettingsPipeName);
    CC_CHECK(resolvePipeName("foo/bar") == kDefaultSettingsPipeName);
    CC_CHECK(resolvePipeName("a..b") == kDefaultSettingsPipeName);
    CC_CHECK(resolvePipeName("bad\npipe") == kDefaultSettingsPipeName);
    CC_CHECK(resolvePipeName(std::string(kMaxPipeNameLength + 1, 'x')) == kDefaultSettingsPipeName);
    CC_CHECK(IpcClient(R"(..\evil)").pipeName() == kDefaultSettingsPipeName);
    CC_CHECK(IpcClient("LyricIsland.Settings.test.77").pipeName() == "LyricIsland.Settings.test.77");
    CC_CHECK(buildWindowsPipePath("LyricIsland.Native.Settings.v1") == R"(\\.\pipe\LyricIsland.Native.Settings.v1)");

    // 2. v1 request encoding (newline-delimited JSON)
    const auto stateReq = encodeV1Request("state");
    CC_CHECK(!stateReq.empty() && stateReq.back() == '\n');
    auto parsedReq = parseJson(stateReq);
    CC_CHECK(parsedReq && parsedReq->isObject());
    CC_CHECK(parsedReq->find("version")->asNumber() == 1.0);
    CC_CHECK(parsedReq->find("command")->asString() == "state");

    const auto updateReq = encodeUpdateSettingRequest("IslandOpacity", 85);
    CC_CHECK(updateReq.back() == '\n');
    auto parsedUpd = parseJson(updateReq);
    CC_CHECK(parsedUpd && parsedUpd->find("command")->asString() == "update");
    CC_CHECK(parsedUpd->find("value")->find("key")->asString() == "IslandOpacity");
    CC_CHECK(parsedUpd->find("value")->find("value")->asNumber() == 85.0);

    // 3. v1 response decoding & state snapshot application
    const std::string stateRespLine = R"({
        "success": true,
        "version": "5.6.3",
        "islandVisible": true,
        "expanded": true,
        "foregroundFullscreen": false,
        "isPlaying": true,
        "title": "Afterglow",
        "artist": "DotIsle",
        "currentLine": "晚风经过海岸",
        "position": 42,
        "duration": 216,
        "settings": {
            "IslandOpacity": 90,
            "CompactWidth": 300,
            "dockMode": "Side",
            "IslandMaterial": "AcrylicClassic"
        }
    })"
                                      "\n";

    const auto decoded = decodeV1Response(stateRespLine);
    CC_CHECK(decoded.success);

    IslandLiveSnapshot live{};
    SettingsStore store{};
    applyStateSnapshot(decoded.payload, live, store);
    CC_CHECK(live.connected);
    CC_CHECK(live.expanded);
    CC_CHECK(live.title == "Afterglow");
    CC_CHECK(live.currentLine == "晚风经过海岸");
    CC_CHECK(store.settings().islandOpacity == 90);
    CC_CHECK(store.settings().compactWidth == 300);
    CC_CHECK(store.settings().dockMode == "Side");
    CC_CHECK(store.settings().islandMaterial == "AcrylicClassic");

    // 4. Error response decoding
    const auto errResp = decodeV1Response("{\"success\":false,\"message\":\"invalid v1 request\"}\n");
    CC_CHECK(!errResp.success);
    CC_CHECK(errResp.error == "invalid v1 request");

    // 5. Desktop Widget IPC encoding & state snapshot parsing (Phase 2)
    DesktopWidgetItem w{};
    w.id = "w-music-9";
    w.kind = "music";
    w.size = "medium";
    w.material = "solidDark";
    w.opacity = 0.90;
    w.scale = 1.25;
    w.x = 64;
    w.y = 96;
    w.displayId = "DISPLAY2";
    w.locked = true;

    const auto addLine = encodeWidgetAddRequest(w);
    auto addParsed = parseJson(addLine);
    CC_CHECK(addParsed && addParsed->find("command")->asString() == "widgetAdd");
    CC_CHECK(addParsed->find("value")->find("kind")->asString() == "music");
    CC_CHECK(addParsed->find("value")->find("displayPosition")->find("display")->asString() == "DISPLAY2");

    const auto updLine = encodeWidgetUpdateRequest(w);
    auto updParsed = parseJson(updLine);
    CC_CHECK(updParsed && updParsed->find("command")->asString() == "widgetUpdate");
    CC_CHECK(updParsed->find("value")->find("id")->asString() == "w-music-9");
    CC_CHECK(updParsed->find("value")->find("locked")->asBool() == true);

    const auto rmLine = encodeWidgetRemoveRequest("w-music-9");
    auto rmParsed = parseJson(rmLine);
    CC_CHECK(rmParsed && rmParsed->find("command")->asString() == "widgetRemove");
    CC_CHECK(rmParsed->find("value")->find("id")->asString() == "w-music-9");

    const std::string widgetSnap = R"({
        "success": true,
        "displays": [
            { "id": "DISPLAY1", "device": "\\\\.\\DISPLAY1", "label": "主显示器", "primary": true },
            { "id": "DISPLAY2", "device": "\\\\.\\DISPLAY2", "label": "扩展屏", "primary": false }
        ],
        "desktopWidgets": [
            { "id": "w-clock-1", "kind": "clock", "size": "small", "material": "solidLight", "opacity": 0.95, "scale": 1.1, "x": 40, "y": 40, "hidden": false },
            { "id": "w-music-coui", "kind": "music", "size": "medium", "material": "couiLight", "opacity": 1.0, "scale": 1.25, "x": 240, "y": 40, "hidden": false },
            { "id": "w-sys-coui", "kind": "system", "size": "large", "material": "couiDark", "opacity": 1.0, "scale": 1.0, "x": 620, "y": 40, "hidden": false },
            { "id": "w-legacy-m3e-l", "kind": "weather", "size": "medium", "material": "m3eLight", "opacity": 1.0, "scale": 1.0, "x": 80, "y": 240, "hidden": false },
            { "id": "w-legacy-m3e-d", "kind": "battery", "size": "small", "material": "m3eDark", "opacity": 1.0, "scale": 1.0, "x": 460, "y": 240, "hidden": false }
        ],
        "settings": { "WidgetSystemEnabled": true }
    })"
                                   "\n";
    const auto wResp = decodeV1Response(widgetSnap);
    CC_CHECK(wResp.success);
    applyStateSnapshot(wResp.payload, live, store);
    CC_CHECK(live.displays.size() == 2);
    CC_CHECK(live.displays[1].label == "扩展屏");
    CC_CHECK(store.settings().desktopWidgets.size() == 5);
    CC_CHECK(store.settings().desktopWidgets[0].id == "w-clock-1");
    CC_CHECK(store.settings().desktopWidgets[0].material == "solidLight");
    CC_CHECK(store.settings().desktopWidgets[1].id == "w-music-coui");
    CC_CHECK(store.settings().desktopWidgets[1].material == "couiLight");
    CC_CHECK(store.settings().desktopWidgets[2].id == "w-sys-coui");
    CC_CHECK(store.settings().desktopWidgets[2].material == "couiDark");
    CC_CHECK(store.settings().desktopWidgets[3].id == "w-legacy-m3e-l");
    CC_CHECK(store.settings().desktopWidgets[3].material == "couiLight");
    CC_CHECK(store.settings().desktopWidgets[4].id == "w-legacy-m3e-d");
    CC_CHECK(store.settings().desktopWidgets[4].material == "couiDark");

    DesktopWidgetItem couiUpd = store.settings().desktopWidgets[1];
    couiUpd.material = "couiDark";
    const auto couiUpdLine = encodeWidgetUpdateRequest(couiUpd);
    auto couiUpdParsed = parseJson(couiUpdLine);
    CC_CHECK(couiUpdParsed && couiUpdParsed->find("command")->asString() == "widgetUpdate");
    CC_CHECK(couiUpdParsed->find("value")->find("material")->asString() == "couiDark");

    // 6. Phase 3 Appearance IPC encoding & snapshot application
    const auto seedReq = encodeUpdateSettingRequest("IslandDynamicSeedColor", "#6366F1");
    auto seedParsed = parseJson(seedReq);
    CC_CHECK(seedParsed && seedParsed->find("command")->asString() == "update");
    CC_CHECK(seedParsed->find("value")->find("key")->asString() == "IslandDynamicSeedColor");
    CC_CHECK(seedParsed->find("value")->find("value")->asString() == "#6366F1");

    const auto radiusReq = encodeUpdateSettingRequest("MotionRadius", 36);
    auto radiusParsed = parseJson(radiusReq);
    CC_CHECK(radiusParsed && radiusParsed->find("value")->find("key")->asString() == "MotionRadius");
    CC_CHECK(radiusParsed->find("value")->find("value")->asNumber() == 36.0);

    const auto fontReq = encodeUpdateSettingRequest("IslandFontFamily", "Space Mono");
    auto fontParsed = parseJson(fontReq);
    CC_CHECK(fontParsed && fontParsed->find("value")->find("key")->asString() == "IslandFontFamily");
    CC_CHECK(fontParsed->find("value")->find("value")->asString() == "Space Mono");

    const auto resetReq = encodeV1Request("resetSettingsColors");
    auto resetParsed = parseJson(resetReq);
    CC_CHECK(resetParsed && resetParsed->find("command")->asString() == "resetSettingsColors");

    // 6. Phase 4 IPC command encoders
    {
        const auto markReq = encodeHistoryMarkReadRequest("n-101");
        auto parsed = parseJson(markReq);
        CC_CHECK(parsed.has_value());
        CC_CHECK(parsed->find("command")->asString() == "historyMarkRead");
        CC_CHECK(parsed->find("value")->find("id")->asString() == "n-101");

        const auto markAllReq = encodeHistoryMarkAllReadRequest();
        parsed = parseJson(markAllReq);
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "historyMarkAllRead");

        const auto dismissReq = encodeHistoryDismissRequest("n-102");
        parsed = parseJson(dismissReq);
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "historyDismiss");
        CC_CHECK(parsed->find("value")->find("id")->asString() == "n-102");

        const auto clearReq = encodeHistoryClearRequest();
        parsed = parseJson(clearReq);
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "historyClear");

        const auto extReq = encodeExtensionSetEnabledRequest("mail", true);
        parsed = parseJson(extReq);
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "extensionSetEnabled");
        CC_CHECK(parsed->find("value")->find("id")->asString() == "mail");
        CC_CHECK(parsed->find("value")->find("enabled")->asBool() == true);

        JsonValue remFields = JsonValue::object();
        remFields.set("enabled", JsonValue(true));
        remFields.set("minutes", JsonValue(45.0));
        const auto remReq = encodeReminderPluginConfigureRequest("hydration", remFields);
        parsed = parseJson(remReq);
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "reminderPluginConfigure");
        CC_CHECK(parsed->find("value")->find("id")->asString() == "hydration");
        CC_CHECK(parsed->find("value")->find("minutes")->asNumber() == 45.0);

        const auto hydReq = encodeHydrationRecordRequest();
        parsed = parseJson(hydReq);
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "hydrationRecord");

        AiQuotaMonitorSettings qCfg{};
        qCfg.enabled = true;
        qCfg.fiveHourThreshold = 20;
        qCfg.weeklyThreshold = 15;
        qCfg.relayCurrency = "CNY";
        const auto qCfgReq = encodeAiQuotaConfigureRequest(qCfg);
        parsed = parseJson(qCfgReq);
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiQuotaConfigure");
        CC_CHECK(parsed->find("value")->find("fiveHour")->asNumber() == 20.0);
        CC_CHECK(parsed->find("value")->find("relayCurrency")->asString() == "CNY");

        const auto qRefReq = encodeAiQuotaRefreshRequest();
        parsed = parseJson(qRefReq);
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiQuotaRefresh");

        AiSessionMonitorSettings sCfg{};
        sCfg.enabled = true;
        sCfg.watchPath = "Data/ai-sessions";
        sCfg.claudeCode = true;
        sCfg.codex = true;
        sCfg.geminiCli = false;
        sCfg.autoHideCompletedSeconds = 180;
        const auto sCfgReq = encodeAiSessionConfigureRequest(sCfg);
        parsed = parseJson(sCfgReq);
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiSessionConfigure");
        CC_CHECK(parsed->find("value")->find("autoHideCompletedSeconds")->asNumber() == 180.0);
        CC_CHECK(parsed->find("value")->find("geminiCli")->asBool() == false);

        parsed = parseJson(encodeAiSessionRefreshRequest());
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiSessionRefresh");

        parsed = parseJson(encodeAiSessionAckRequest("sess-1"));
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiSessionAck");
        CC_CHECK(parsed->find("value")->find("id")->asString() == "sess-1");

        parsed = parseJson(encodeAiSessionAckRequest(""));
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiSessionAck");
        CC_CHECK(parsed->find("value")->find("all")->asBool() == true);

        parsed = parseJson(encodeAiSessionDismissRequest("sess-1"));
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiSessionDismiss");
        CC_CHECK(parsed->find("value")->find("id")->asString() == "sess-1");

        parsed = parseJson(encodeAiSessionListRequest());
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiSessionList");

        parsed = parseJson(encodeAiSessionApprovalDecisionRequest("sess-1", "ap-9", "approve", "ok-from-cc"));
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiSessionApprovalDecision");
        CC_CHECK(parsed->find("value")->find("sessionId")->asString() == "sess-1");
        CC_CHECK(parsed->find("value")->find("approvalId")->asString() == "ap-9");
        CC_CHECK(parsed->find("value")->find("decision")->asString() == "approve");
        CC_CHECK(parsed->find("value")->find("reason")->asString() == "ok-from-cc");

        parsed = parseJson(encodeAiSessionApprovalDecisionRequest("sess-2", "ap-10", "reject"));
        CC_CHECK(parsed.has_value() && parsed->find("value")->find("decision")->asString() == "reject");

        parsed = parseJson(encodeAiSessionFocusWindowRequest("sess-1"));
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "aiSessionFocusWindow");
        CC_CHECK(parsed->find("value")->find("sessionId")->asString() == "sess-1");
    }

    // 7. Phase 4 state snapshot parsing (notifications, inbox, hydration, aiQuota, aiSessions)
    {
        const std::string p4Snap = R"json({
            "notificationState": {
                "listening": true,
                "access": "granted",
                "message": "通知监听已连接"
            },
            "unreadNotificationCount": 2,
            "notificationHistory": [
                {
                    "id": "msg-1",
                    "kind": "notice",
                    "appName": "Feishu",
                    "title": "设计评审提醒",
                    "body": "15:00 ColorOS 17 评审",
                    "clock": "14:52",
                    "unread": true
                },
                {
                    "id": "msg-2",
                    "kind": "todo",
                    "appName": "DotIsle",
                    "title": "提交代码",
                    "body": "完成 Phase 4 测试",
                    "clock": "13:10",
                    "unread": false
                }
            ],
            "hydrationToday": {
                "drankMl": 1250,
                "goalMl": 2000,
                "servingMl": 250
            },
            "aiQuota": {
                "enabled": true,
                "items": [
                    {
                        "id": "codex-local",
                        "provider": "codex",
                        "name": "Codex",
                        "plan": "Pro",
                        "detail": "5小时余量 82%",
                        "percent": 82,
                        "needsAuth": false
                    }
                ]
            },
            "aiSessions": {
                "enabled": true,
                "watchPath": "Data/ai-sessions",
                "summary": {
                    "activeCount": 1,
                    "awaitingApprovalCount": 1,
                    "unreadCount": 1,
                    "totalInputTokens": 15000,
                    "totalOutputTokens": 3000
                },
                "sessions": [
                    {
                        "id": "sess-ipc-1",
                        "source": "claude-code",
                        "provider": "claude",
                        "model": "claude-sonnet-4-5",
                        "workspace": "DotIsle",
                        "title": "重构 IPC 协议",
                        "stage": "等待确认",
                        "status": "awaiting_approval",
                        "elapsedSec": 75,
                        "progress": 60,
                        "inputTokens": 15000,
                        "outputTokens": 3000,
                        "quota": {
                            "remainingPct": 42,
                            "detail": "5h 剩余 42%"
                        },
                        "acknowledged": false,
                        "pid": 1234,
                        "approvalId": "ap-9",
                        "approvalPrompt": "允许执行测试？",
                        "approvalCommand": "ctest --output-on-failure",
                        "workingDir": "D:\\Projects\\DotIsle"
                    }
                ],
                "recentApprovals": [
                    {
                        "sessionId": "sess-ipc-0",
                        "approvalId": "ap-8",
                        "decision": "approve",
                        "reason": "ok",
                        "decidedAtMs": 1700009000100
                    }
                ]
            }
        })json";

        auto snapVal = parseJson(p4Snap);
        CC_CHECK(snapVal.has_value());
        IslandLiveSnapshot live{};
        SettingsStore store{};
        applyStateSnapshot(*snapVal, live, store);
        CC_CHECK(live.notificationListening);
        CC_CHECK(live.notificationAccess == "granted");
        CC_CHECK(live.unreadNotificationCount == 2);
        CC_CHECK(live.notificationHistory.size() == 2);
        CC_CHECK(live.notificationHistory[0].id == "msg-1");
        CC_CHECK(live.notificationHistory[0].unread);
        CC_CHECK(live.hydrationDrankMl == 1250);
        CC_CHECK(live.aiQuotaReadings.size() == 1);
        CC_CHECK(live.aiQuotaReadings[0].percent == 82);
        CC_CHECK(live.aiSessionWatchPath == "Data/ai-sessions");
        CC_CHECK(live.aiSessionActiveCount == 1);
        CC_CHECK(live.aiSessionApprovalCount == 1);
        CC_CHECK(live.aiSessionUnreadCount == 1);
        CC_CHECK(live.aiSessionTotalTokens == 18000);
        CC_CHECK(live.aiSessions.size() == 1);
        CC_CHECK(live.aiSessions[0].id == "sess-ipc-1");
        CC_CHECK(live.aiSessions[0].quotaRemainingPct == 42);
        CC_CHECK(live.aiSessions[0].approvalId == "ap-9");
        CC_CHECK(live.aiSessions[0].approvalCommand == "ctest --output-on-failure");
        CC_CHECK(live.aiSessions[0].workingDir == "D:\\Projects\\DotIsle");
        CC_CHECK(live.aiSessionRecentApprovals.size() == 1);
        CC_CHECK(live.aiSessionRecentApprovals[0].approvalId == "ap-8");
        CC_CHECK(live.aiSessionRecentApprovals[0].decision == "approve");
    }

    // 8. Phase 5 System, Hotkeys & Software Update IPC encoders and state snapshot parsing
    {
        auto checkCmd = [](const std::string& line, std::string_view expectedCmd) {
            auto parsed = parseJson(line);
            CC_CHECK(parsed.has_value());
            CC_CHECK(parsed->find("version")->asNumber() == 1.0);
            CC_CHECK(parsed->find("command")->asString() == expectedCmd);
            return *parsed;
        };

        auto pCh = checkCmd(encodeUpdateChannelRequest("beta"), "updateChannel");
        CC_CHECK(pCh.find("value")->asString() == "beta");

        auto pSrc = checkCmd(encodeUpdateSourceRequest("github"), "updateSource");
        CC_CHECK(pSrc.find("value")->asString() == "github");

        checkCmd(encodeUpdateCheckRequest(), "updateCheck");
        checkCmd(encodeUpdateDownloadRequest(), "updateDownload");
        checkCmd(encodeUpdateCancelRequest(), "updateCancel");
        checkCmd(encodeUpdateInstallRequest(), "updateInstall");

        checkCmd(encodeToggleAutoStartRequest(), "toggleAutoStart");

        checkCmd(encodeCollectLogsRequest(), "collectLogs");
        checkCmd(encodeSynchronizeRequest(), "synchronize");
        checkCmd(encodeRenderRetryRequest(), "renderRetry");
        checkCmd(encodeResetAppearanceRequest(), "resetAppearance");
        checkCmd(encodeResetSettingsColorsRequest(), "resetSettingsColors");

        const std::string p5Snap = R"json({
            "version": "5.7.0",
            "dataDir": "C:\\Users\\Demo\\AppData\\Local\\DotIsle\\Data",
            "quickHotkeyActive": true,
            "islandExpandHotkeyActive": false,
            "islandToggleVisibleHotkeyActive": true,
            "islandCycleHotkeyActive": false,
            "clipboardHotkeyError": "被其他应用占用",
            "softwareUpdate": {
                "phase": "downloading",
                "version": "v5.8.0",
                "message": "正在下载更新包…",
                "receivedBytes": 6291456,
                "totalBytes": 12582912
            }
        })json";

        auto snapVal = parseJson(p5Snap);
        CC_CHECK(snapVal.has_value());
        IslandLiveSnapshot p5Live{};
        SettingsStore p5Store{};
        applyStateSnapshot(*snapVal, p5Live, p5Store);
        CC_CHECK(p5Live.version == "5.7.0");
        CC_CHECK(p5Live.quickHotkeyActive && p5Live.quickHotkeyActiveKnown);
        CC_CHECK(!p5Live.islandExpandHotkeyActive && p5Live.islandExpandHotkeyActiveKnown);
        CC_CHECK(p5Live.islandToggleVisibleHotkeyActive && p5Live.islandToggleVisibleHotkeyActiveKnown);
        CC_CHECK(!p5Live.islandCycleHotkeyActive && p5Live.islandCycleHotkeyActiveKnown);
        CC_CHECK(p5Live.clipboardHotkeyError == "被其他应用占用");
        CC_CHECK(p5Live.softwareUpdate.phase == "downloading");
        CC_CHECK(p5Live.softwareUpdate.version == "v5.8.0");
        CC_CHECK(p5Live.softwareUpdate.receivedBytes == 6291456);
    }

    // 9. IM Message Aggregator IPC encoders & state snapshot parsing
    {
        ImAggregatorSettings imCfg{};
        imCfg.enabled = true;
        imCfg.wechat = true;
        imCfg.qq = false;
        imCfg.dingTalkEnabled = false;
        imCfg.feishuEnabled = true;
        imCfg.discord = true;
        imCfg.telegram = true;
        imCfg.mergeWindowSeconds = 30;
        imCfg.privacyMode = true;
        imCfg.uiaBodyCapture = false;
        auto parsed = parseJson(encodeImAggregatorConfigureRequest(imCfg));
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "imAggregatorConfigure");
        CC_CHECK(parsed->find("value")->find("qq")->asBool() == false);
        CC_CHECK(parsed->find("value")->find("dingTalkEnabled")->asBool() == false);
        CC_CHECK(parsed->find("value")->find("feishuEnabled")->asBool() == true);
        CC_CHECK(parsed->find("value")->find("uiaBodyCapture")->asBool() == false);
        CC_CHECK(parsed->find("value")->find("mergeWindowSeconds")->asNumber() == 30.0);
        CC_CHECK(parsed->find("value")->find("privacyMode")->asBool() == true);

        parsed = parseJson(encodeImAggregatorMarkReadRequest("wechat:alice"));
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "imAggregatorMarkRead");
        CC_CHECK(parsed->find("value")->find("conversationId")->asString() == "wechat:alice");

        parsed = parseJson(encodeImAggregatorMarkAllReadRequest());
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "imAggregatorMarkAllRead");

        parsed = parseJson(encodeImAggregatorClearReadRequest());
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "imAggregatorClearRead");

        parsed = parseJson(encodeImAggregatorFocusWindowRequest("discord:dev", "discord"));
        CC_CHECK(parsed.has_value() && parsed->find("command")->asString() == "imAggregatorFocusWindow");
        CC_CHECK(parsed->find("value")->find("conversationId")->asString() == "discord:dev");
        CC_CHECK(parsed->find("value")->find("source")->asString() == "discord");

        const std::string imSnap = R"json({
            "imAggregator": {
                "settings": {
                    "enabled": true,
                    "wechat": true,
                    "qq": false,
                    "dingTalkEnabled": true,
                    "feishuEnabled": false,
                    "discord": true,
                    "telegram": true,
                    "mergeWindowSeconds": 20,
                    "privacyMode": true,
                    "uiaBodyCapture": false
                },
                "summary": {
                    "totalUnread": 8,
                    "wechatUnread": 3,
                    "qqUnread": 0,
                    "dingTalkUnread": 2,
                    "feishuUnread": 1,
                    "discordUnread": 2,
                    "telegramUnread": 0
                },
                "conversations": [
                    {
                        "id": "wechat:product",
                        "source": "wechat",
                        "sourceLabel": "微信",
                        "conversation": "产品群",
                        "preview": "原始消息",
                        "displayPreview": "已隐藏消息正文（隐私模式）",
                        "unreadCount": 3,
                        "burstMergedCount": 2,
                        "latestTimestampSec": 1700009100
                    },
                    {
                        "id": "discord:dev",
                        "source": "discord",
                        "sourceLabel": "Discord",
                        "conversation": "#releases",
                        "preview": "v1.0",
                        "displayPreview": "已隐藏消息正文（隐私模式）",
                        "unreadCount": 2,
                        "burstMergedCount": 0,
                        "latestTimestampSec": 1700009000
                    }
                ]
            }
        })json";

        auto snapVal = parseJson(imSnap);
        CC_CHECK(snapVal.has_value());
        IslandLiveSnapshot imLive{};
        SettingsStore imStore{};
        applyStateSnapshot(*snapVal, imLive, imStore);
        CC_CHECK(imStore.settings().imAggregator.privacyMode);
        CC_CHECK(!imStore.settings().imAggregator.uiaBodyCapture);
        CC_CHECK(imStore.settings().imAggregator.dingTalkEnabled);
        CC_CHECK(!imStore.settings().imAggregator.feishuEnabled);
        CC_CHECK(imStore.settings().imAggregator.mergeWindowSeconds == 20);
        CC_CHECK(!imStore.settings().imAggregator.qq);
        CC_CHECK(imLive.imTotalUnread == 8);
        CC_CHECK(imLive.imWechatUnread == 3);
        CC_CHECK(imLive.imQqUnread == 0);
        CC_CHECK(imLive.imDingTalkUnread == 2);
        CC_CHECK(imLive.imFeishuUnread == 1);
        CC_CHECK(imLive.imDiscordUnread == 2);
        CC_CHECK(imLive.imTelegramUnread == 0);
        CC_CHECK(imLive.imConversations.size() == 2);
        CC_CHECK(imLive.imConversations[0].id == "wechat:product");
        CC_CHECK(imLive.imConversations[0].unreadCount == 3);
        CC_CHECK(imLive.imConversations[1].source == "discord");
    }

    // 10. IPC state snapshot dataDirectory validation (reject UNC, device, relative, traversal, control chars)
    {
        IslandLiveSnapshot secLive{};
        SettingsStore secStore{};
        secLive.dataDirectory = R"(C:\Users\DotIsle\InitialData)";

        const std::vector<std::string> badPaths = {
            R"(\\attacker\share\data)",
            "//attacker/share/data",
            R"(\\?\UNC\attacker\share\data)",
            R"(\\.\pipe\evil)",
            R"(relative\dir)",
            R"(C:\Users\..\Windows)",
            std::string("C:\\Users\\bad\r\npath"),
        };
        for (const auto& bad : badPaths) {
            JsonValue payload = JsonValue::object();
            payload.set("success", true);
            payload.set("dataDirectory", bad);
            const auto line = stringifyJson(payload, false) + "\n";
            const auto decodedResp = decodeV1Response(line);
            CC_CHECK(decodedResp.success);
            applyStateSnapshot(decodedResp.payload, secLive, secStore);
            CC_CHECK(secLive.dataDirectory == R"(C:\Users\DotIsle\InitialData)");
        }

        JsonValue validPayload = JsonValue::object();
        validPayload.set("success", true);
        validPayload.set("dataDirectory", R"(D:\DotIsle\ValidatedData)");
        const auto validResp = decodeV1Response(stringifyJson(validPayload, false) + "\n");
        CC_CHECK(validResp.success);
        applyStateSnapshot(validResp.payload, secLive, secStore);
        CC_CHECK(secLive.dataDirectory == R"(D:\DotIsle\ValidatedData)");
    }

    // 11. Honest offline defaults, encodePageSeenRequest, renderHealth & pendingPage snapshot parsing
    {
        IslandLiveSnapshot fresh{};
        CC_CHECK(!fresh.connected);
        CC_CHECK(!fresh.islandVisible);
        CC_CHECK(fresh.title.empty());
        CC_CHECK(fresh.artist.empty());
        CC_CHECK(fresh.currentLine.empty());
        CC_CHECK(!fresh.notificationListening);
        CC_CHECK(fresh.notificationAccess != "granted");
        CC_CHECK(!fresh.renderHealth.tripped);
        CC_CHECK(fresh.pendingPage.empty());
        CC_CHECK(fresh.pendingRequestId == 0);

        const auto seenReq = encodePageSeenRequest(42);
        CC_CHECK(!seenReq.empty() && seenReq.back() == '\n');
        auto seenParsed = parseJson(seenReq);
        CC_CHECK(seenParsed && seenParsed->find("command")->asString() == "pageSeen");
        CC_CHECK(seenParsed->find("value")->find("requestId")->asNumber() == 42.0);

        const auto retryReq = encodeRenderRetryRequest();
        auto retryParsed = parseJson(retryReq);
        CC_CHECK(retryParsed && retryParsed->find("command")->asString() == "renderRetry");

        const std::string healthSnap = R"json({
            "success": true,
            "pendingPage": "todos",
            "pendingRequestId": 99,
            "renderHealth": {
                "tripped": true,
                "failures": 4,
                "lastError": "DXGI_ERROR_DEVICE_REMOVED",
                "logPath": "C:\\Users\\DotIsle\\render.log"
            }
        })json";
        auto healthVal = parseJson(healthSnap);
        CC_CHECK(healthVal.has_value());
        SettingsStore healthStore{};
        applyStateSnapshot(*healthVal, fresh, healthStore);
        CC_CHECK(fresh.connected);
        CC_CHECK(fresh.pendingPage == "todos");
        CC_CHECK(fresh.pendingRequestId == 99);
        CC_CHECK(fresh.renderHealth.tripped);
        CC_CHECK(fresh.renderHealth.failures == 4);
        CC_CHECK(fresh.renderHealth.lastError == "DXGI_ERROR_DEVICE_REMOVED");
        CC_CHECK(fresh.renderHealth.logPath == R"(C:\Users\DotIsle\render.log)");
    }

    // Stage 2: Persistent Mode Plan A IPC encoding & live telemetry snapshot parsing
    {
        PersistentBarSettings cfg{};
        cfg.enabled = true;
        cfg.stripStyle = "pill_grouped";
        cfg.pillTheme = "dark";
        cfg.monetTint = true;
        cfg.showGpu = false;
        cfg.groupOrder = {"telemetry", "media", "env"};

        const std::string req = encodeUpdatePersistentRequest(cfg);
        auto parsed = parseJson(req);
        CC_CHECK(parsed && parsed->isObject());
        CC_CHECK(parsed->find("version")->asNumber() == 1.0);
        CC_CHECK(parsed->find("command")->asString() == "updatePersistent");
        const auto* val = parsed->find("value");
        CC_CHECK(val && val->isObject());
        CC_CHECK(val->find("mode")->asString() == "strip");
        CC_CHECK(val->find("strip_style")->asString() == "pill_grouped");
        const auto* pb = val->find("pill_bar");
        CC_CHECK(pb && pb->isObject());
        CC_CHECK(pb->find("theme")->asString() == "dark");
        CC_CHECK(!pb->find("show_gpu")->asBool());

        const std::string snapJson = R"json({
            "success": true,
            "residentCpu": 48.5,
            "residentCpuFreqGhz": 4.2,
            "residentGpu": 62.0,
            "residentGpuVramGib": 7.1,
            "residentMem": 71.0,
            "residentMemUsedGib": 22.8,
            "residentNetTxKbps": 256.0,
            "residentNetRxKbps": 2048.0,
            "residentWeatherTemp": 26.0,
            "residentMicMuted": true,
            "residentMicInUse": true,
            "persistent": {
                "mode": "strip",
                "strip_style": "pill_grouped",
                "pill_bar": {
                    "theme": "light",
                    "show_mic": true,
                    "group_order": ["env", "telemetry", "media"]
                }
            }
        })json";
        auto snapVal = parseJson(snapJson);
        CC_CHECK(snapVal.has_value());
        IslandLiveSnapshot live{};
        SettingsStore store{};
        applyStateSnapshot(*snapVal, live, store);
        CC_CHECK(live.residentCpu == 48.5);
        CC_CHECK(live.residentGpu == 62.0);
        CC_CHECK(live.residentMem == 71.0);
        CC_CHECK(live.residentWeatherTemp == 26.0);
        CC_CHECK(live.residentMicMuted);
        CC_CHECK(store.settings().persistent.pillTheme == "light");
        CC_CHECK(store.settings().persistent.groupOrder[0] == "env");
    }

    // Gesture practice IPC encoding & live snapshot parsing + releaseNotes reply parsing
    {
        const std::string encoded = encodeGesturePracticeRequest("cc-onboarding", "start");
        CC_CHECK(!encoded.empty() && encoded.back() == '\n');
        auto req = parseJson(encoded);
        CC_CHECK(req.has_value() && req->isObject());
        CC_CHECK(req->find("command") != nullptr && req->find("command")->asString() == "gesturePractice");
        const auto* val = req->find("value");
        CC_CHECK(val != nullptr && val->isObject());
        CC_CHECK(val->find("id")->asString() == "cc-onboarding");
        CC_CHECK(val->find("action")->asString() == "start");

        auto snapActive = parseJson(R"json({
            "settings": {"GestureTutorialSeen": false},
            "gesturePractice": {"id": "cc-onboarding", "index": 1, "total": 5, "step": "clickCollapse"},
            "releaseNotes": "v5.7.0 Changelog"
        })json");
        CC_CHECK(snapActive.has_value());
        IslandLiveSnapshot live{};
        SettingsStore store{};
        applyStateSnapshot(*snapActive, live, store);
        CC_CHECK(live.gesturePractice.active);
        CC_CHECK(live.gesturePractice.id == "cc-onboarding");
        CC_CHECK(live.gesturePractice.index == 1);
        CC_CHECK(live.gesturePractice.total == 5);
        CC_CHECK(live.gesturePractice.step == "clickCollapse");
        CC_CHECK(live.softwareUpdate.releaseNotes == "v5.7.0 Changelog");

        // Full state snapshot omitting gesturePractice clears active practice session
        auto snapInactive = parseJson(R"json({"settings": {"GestureTutorialSeen": true}})json");
        CC_CHECK(snapInactive.has_value());
        applyStateSnapshot(*snapInactive, live, store);
        CC_CHECK(!live.gesturePractice.active);
        CC_CHECK(store.settings().gestureTutorialSeen);
    }

    std::cout << "ipc_protocol_test PASSED\n";
    return 0;
}
