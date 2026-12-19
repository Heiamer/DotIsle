#include "cc/integrations_model.h"

#include "test_check.h"
#include <iostream>

int main() {
    using namespace dotisle::cc;

    // 1. Secret / token privacy masking must never expose plaintext
    CC_CHECK(maskSecretToken("") == "已由 DPAPI 加密保护");
    CC_CHECK(maskSecretToken("   ") == "已由 DPAPI 加密保护");
    CC_CHECK(maskSecretToken("12345678") == "••••••");
    CC_CHECK(maskSecretToken("abc") == "••••••");
    {
        const std::string masked = maskSecretToken("sk-live-secret-token-9f2c");
        CC_CHECK(masked == "sk-l••••9f2c");
        CC_CHECK(masked.find("secret") == std::string::npos);
        CC_CHECK(masked.find("token") == std::string::npos);
    }

    // 2. AiQuotaMonitorSettings clamping & JSON round-trip
    {
        AiQuotaMonitorSettings cfg{};
        cfg.enabled = true;
        cfg.codex = true;
        cfg.claude = true;
        cfg.fiveHourThreshold = 120; // should clamp to 95
        cfg.weeklyThreshold = 1;     // should clamp to 5
        cfg.relayCurrency = "EUR";   // invalid -> USD
        const JsonValue json = cfg.toJson();
        const auto parsed = AiQuotaMonitorSettings::fromJson(json);
        CC_CHECK(parsed.enabled);
        CC_CHECK(parsed.codex && parsed.claude && !parsed.cursor);
        CC_CHECK(parsed.fiveHourThreshold == 95);
        CC_CHECK(parsed.weeklyThreshold == 5);
        CC_CHECK(parsed.relayCurrency == "USD");
    }

    // 3. AiQuotaSourceItem masks any legacy token/apiKey and omits plaintext secret on serialization
    {
        JsonValue raw = JsonValue::object();
        raw.set("id", "src-1");
        raw.set("provider", "openrouter");
        raw.set("site", "https://openrouter.ai");
        raw.set("name", "OpenRouter");
        raw.set("apiKey", "sk-or-v1-very-secret-key-41e8");
        const auto src = AiQuotaSourceItem::fromJson(raw);
        CC_CHECK(src.maskedCredential == "sk-o••••41e8");
        CC_CHECK(src.maskedCredential.find("very-secret") == std::string::npos);
        const std::string dumped = stringifyJson(src.toJson(), false);
        CC_CHECK(dumped.find("very-secret") == std::string::npos);
        CC_CHECK(dumped.find("apiKey") == std::string::npos);
    }

    // 4. ReminderPluginConfig clamping & JSON round-trip (syncs both goalMl & dailyGoalMl)
    {
        ReminderPluginConfig rem{};
        rem.hydrationEnabled = true;
        rem.hydrationMinutes = 2000;   // clamp -> 1440
        rem.hydrationGoalMl = 100;     // clamp -> 200
        rem.hydrationServingMl = 5000; // clamp -> 2000
        rem.sedentaryEnabled = true;
        rem.sedentaryMinutes = 0;      // clamp -> 1
        const JsonValue json = rem.toJson();
        CC_CHECK(json.find("hydration")->find("dailyGoalMl")->asNumber() == 200.0);
        const auto parsed = ReminderPluginConfig::fromJson(json);
        CC_CHECK(parsed.hydrationEnabled && parsed.sedentaryEnabled);
        CC_CHECK(parsed.hydrationMinutes == 1440);
        CC_CHECK(parsed.hydrationGoalMl == 200);
        CC_CHECK(parsed.hydrationServingMl == 2000);
        CC_CHECK(parsed.sedentaryMinutes == 1);
    }

    // 5. Filter app list toggle & case-insensitive deduplication
    {
        std::vector<std::string> apps = {"QQNT", "QQ"};
        CC_CHECK(containsFilterApp(apps, "qqnt"));
        CC_CHECK(!toggleFilterApp(apps, "qqnt")); // removed
        CC_CHECK(!containsFilterApp(apps, "QQNT"));
        CC_CHECK(toggleFilterApp(apps, "  Feishu "));
        CC_CHECK(containsFilterApp(apps, "Feishu"));
        CC_CHECK(!toggleFilterApp(apps, "   ")); // ignores empty
    }

    // 6. Inbox filtering & unread counting
    {
        std::vector<NotificationHistoryItem> items = {
            {"h1", "notice", "QQ", "QQ", "QQ", "Hi", "Body", "2026-12-18", "20:00", "", true},
            {"h2", "todo", "Todo", "Todo", "待办", "Task", "Due", "2026-12-18", "20:05", "t1", false},
            {"h3", "timer", "Timer", "Timer", "计时", "Done", "25m", "2026-12-18", "20:10", "", true},
            {"h4", "device", "Dev", "Dev", "设备", "Pods", "90%", "2026-12-18", "20:15", "", false},
        };
        CC_CHECK(countUnreadInboxItems(items) == 2);
        CC_CHECK(filterInboxItems(items, InboxFilter::All).size() == 4);
        CC_CHECK(filterInboxItems(items, InboxFilter::Unread).size() == 2);
        CC_CHECK(filterInboxItems(items, InboxFilter::Notice).size() == 1);
        CC_CHECK(filterInboxItems(items, InboxFilter::Todo).size() == 1);
        CC_CHECK(filterInboxItems(items, InboxFilter::Timer).size() == 1);
        CC_CHECK(filterInboxItems(items, InboxFilter::Device).size() == 1);
    }

    // 7. Reminder interval preset mapping
    CC_CHECK(reminderMinutesIndex(30) == 0);
    CC_CHECK(reminderMinutesIndex(45) == 1);
    CC_CHECK(reminderMinutesIndex(60) == 2);
    CC_CHECK(reminderMinutesIndex(90) == 3);
    CC_CHECK(reminderMinutesFromIndex(0) == 30);
    CC_CHECK(reminderMinutesFromIndex(1) == 45);
    CC_CHECK(reminderMinutesFromIndex(2) == 60);
    CC_CHECK(reminderMinutesFromIndex(3) == 90);

    // 8. AiSessionMonitorSettings clamping & JSON round-trip
    {
        AiSessionMonitorSettings cfg{};
        cfg.enabled = true;
        cfg.watchDirectoryEnabled = true;
        cfg.watchPath = "  Data/custom-sessions  ";
        cfg.claudeCode = true;
        cfg.codex = false;
        cfg.geminiCli = true;
        cfg.notifyAwaitingApproval = true;
        cfg.notifyCompleted = false;
        cfg.notifyFailed = true;
        cfg.autoHideCompletedSeconds = 99999; // clamp -> 3600
        const JsonValue json = cfg.toJson();
        const auto parsed = AiSessionMonitorSettings::fromJson(json);
        CC_CHECK(parsed.enabled);
        CC_CHECK(parsed.watchDirectoryEnabled);
        CC_CHECK(parsed.watchPath == "Data/custom-sessions");
        CC_CHECK(parsed.claudeCode && !parsed.codex && parsed.geminiCli);
        CC_CHECK(parsed.notifyAwaitingApproval && !parsed.notifyCompleted && parsed.notifyFailed);
        CC_CHECK(parsed.autoHideCompletedSeconds == 3600);
    }

    // 9. AiSessionItem parsing and formatting helpers
    {
        JsonValue raw = JsonValue::object();
        raw.set("id", "sess-1");
        raw.set("source", "claude-code");
        raw.set("provider", "claude");
        raw.set("model", "claude-sonnet-4-5");
        raw.set("workspace", "DotIsle");
        raw.set("title", "实现会话监控");
        raw.set("stage", "等待审批");
        raw.set("status", "awaiting_approval");
        raw.set("elapsedSec", 125.0);
        raw.set("progress", 68.0);
        raw.set("inputTokens", 14200.0);
        raw.set("outputTokens", 3800.0);
        JsonValue qObj = JsonValue::object();
        qObj.set("remainingPct", 42.0);
        qObj.set("detail", "5h 剩余 42%");
        raw.set("quota", std::move(qObj));
        raw.set("acknowledged", false);
        raw.set("pid", 4242.0);
        raw.set("approvalId", "ap-1");
        raw.set("approvalPrompt", "允许执行构建检查？");
        raw.set("approvalCommand", "ctest --output-on-failure");
        raw.set("workingDir", "D:\\Projects\\DotIsle");
        const auto item = AiSessionItem::fromJson(raw);
        CC_CHECK(item.id == "sess-1");
        CC_CHECK(item.provider == "claude");
        CC_CHECK(item.status == "awaiting_approval");
        CC_CHECK(item.progress == 68);
        CC_CHECK(item.inputTokens == 14200 && item.outputTokens == 3800);
        CC_CHECK(item.quotaRemainingPct == 42);
        CC_CHECK(item.pid == 4242);
        CC_CHECK(item.approvalId == "ap-1");
        CC_CHECK(item.approvalPrompt == "允许执行构建检查？");
        CC_CHECK(item.approvalCommand == "ctest --output-on-failure");
        CC_CHECK(item.workingDir == "D:\\Projects\\DotIsle");
        CC_CHECK(item.canFocusWindow());
        AiSessionItem unfocusable{};
        CC_CHECK(!unfocusable.canFocusWindow());
        CC_CHECK(aiSessionStatusLabel("running") == "运行中");
        CC_CHECK(aiSessionStatusLabel("awaiting_approval") == "等待确认");
        CC_CHECK(aiSessionStatusLabel("completed") == "已完成");
        CC_CHECK(aiSessionStatusLabel("failed") == "失败");
        CC_CHECK(formatAiSessionTokens(14200, 3800) == "18.0k tok");
        CC_CHECK(formatAiSessionElapsed(125) == "2m 5s");

        JsonValue rec = JsonValue::object();
        rec.set("sessionId", "sess-1");
        rec.set("approvalId", "ap-1");
        rec.set("decision", "approve");
        rec.set("reason", "approved-from-island");
        rec.set("decidedAtMs", 1700009000123.0);
        const auto parsedRec = AiApprovalRecord::fromJson(rec);
        CC_CHECK(parsedRec.sessionId == "sess-1");
        CC_CHECK(parsedRec.approvalId == "ap-1");
        CC_CHECK(parsedRec.decision == "approve");
        CC_CHECK(parsedRec.reason == "approved-from-island");
        CC_CHECK(parsedRec.decidedAtMs == 1700009000123LL);
    }

    // 10. ImAggregatorSettings clamping & JSON round-trip + ImConversationItem & helpers
    {
        ImAggregatorSettings cfg{};
        cfg.enabled = true;
        cfg.wechat = true;
        cfg.qq = false;
        cfg.discord = true;
        cfg.telegram = false;
        cfg.mergeWindowSeconds = 999; // clamp -> 300
        cfg.privacyMode = true;
        const JsonValue json = cfg.toJson();
        const auto parsed = ImAggregatorSettings::fromJson(json);
        CC_CHECK(parsed.enabled);
        CC_CHECK(parsed.wechat && !parsed.qq && parsed.discord && !parsed.telegram);
        CC_CHECK(parsed.mergeWindowSeconds == 300);
        CC_CHECK(parsed.privacyMode);

        ImAggregatorSettings low{};
        low.mergeWindowSeconds = -5; // clamp -> 0
        CC_CHECK(ImAggregatorSettings::fromJson(low.toJson()).mergeWindowSeconds == 0);

        JsonValue convRaw = JsonValue::object();
        convRaw.set("id", "wechat:alice");
        convRaw.set("source", "wechat");
        convRaw.set("sourceLabel", "微信");
        convRaw.set("conversation", "Alice");
        convRaw.set("preview", "今晚一起吃饭？");
        convRaw.set("displayPreview", "今晚一起吃饭？");
        convRaw.set("unreadCount", 4.0);
        convRaw.set("burstMergedCount", 2.0);
        convRaw.set("latestTimestampSec", 1700009100.0);
        convRaw.set("pid", 1234.0);
        const auto conv = ImConversationItem::fromJson(convRaw);
        CC_CHECK(conv.id == "wechat:alice");
        CC_CHECK(conv.source == "wechat");
        CC_CHECK(conv.sourceLabel == "微信");
        CC_CHECK(conv.conversation == "Alice");
        CC_CHECK(conv.preview == "今晚一起吃饭？");
        CC_CHECK(conv.displayPreview == "今晚一起吃饭？");
        CC_CHECK(conv.unreadCount == 4);
        CC_CHECK(conv.burstMergedCount == 2);
        CC_CHECK(conv.latestTimestampSec == 1700009100);
        CC_CHECK(conv.pid == 1234);

        CC_CHECK(imSourceDisplayName("wechat") == "微信");
        CC_CHECK(imSourceDisplayName("qq") == "QQ");
        CC_CHECK(imSourceDisplayName("dingtalk") == "钉钉");
        CC_CHECK(imSourceDisplayName("feishu") == "飞书");
        CC_CHECK(imSourceDisplayName("lark") == "飞书");
        CC_CHECK(imSourceDisplayName("discord") == "Discord");
        CC_CHECK(imSourceDisplayName("telegram") == "Telegram");

        ImAggregatorSettings ext{};
        ext.dingTalkEnabled = false;
        ext.feishuEnabled = true;
        ext.uiaBodyCapture = false;
        const auto extParsed = ImAggregatorSettings::fromJson(ext.toJson());
        CC_CHECK(!extParsed.dingTalkEnabled);
        CC_CHECK(extParsed.feishuEnabled);
        CC_CHECK(!extParsed.uiaBodyCapture);
        CC_CHECK(formatImMergeWindow(0) == "关闭");
        CC_CHECK(formatImMergeWindow(15) == "15 秒");
        CC_CHECK(formatImMergeWindow(60) == "60 秒");
    }

    std::cout << "integrations_model_test PASSED\n";
    return 0;
}
