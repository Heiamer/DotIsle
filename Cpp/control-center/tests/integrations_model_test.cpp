#include "cc/integrations_model.h"

#include "test_check.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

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

    // 11. DotIsle 5.6.3 AI quota 28-provider catalog, uniqueness, and providers.txt / brands.png parity
    {
        const auto& catalog = quotaProviderCatalog();
        CC_CHECK(catalog.size() == 28);
        CC_CHECK(catalog.size() == kQuotaBrandAtlasRowCount);

        std::set<std::string> ids;
        std::set<std::string> names;
        int localAgentCount = 0;
        for (std::size_t i = 0; i < catalog.size(); ++i) {
            const auto& entry = catalog[i];
            CC_CHECK(!entry.id.empty());
            CC_CHECK(!entry.displayName.empty());
            CC_CHECK(!entry.mode.empty());
            CC_CHECK(!entry.logoKey.empty());
            CC_CHECK(entry.logoAtlasRow == static_cast<std::uint16_t>(i));
            CC_CHECK(entry.brandColorRgb != 0u);
            CC_CHECK(ids.emplace(entry.id).second);
            CC_CHECK(names.emplace(entry.displayName).second);
            CC_CHECK(findQuotaProviderMeta(entry.id) == &entry);
            CC_CHECK(quotaProviderLogoRow(entry.id) == entry.logoAtlasRow);
            CC_CHECK(quotaProviderDisplayName(entry.id) == entry.displayName);
            CC_CHECK(quotaProviderBrandColor(entry.id) == entry.brandColorRgb);
            if (entry.localAgentDefault) ++localAgentCount;
        }
        CC_CHECK(ids.size() == 28);
        CC_CHECK(names.size() == 28);
        CC_CHECK(localAgentCount == 4);

        // Case-insensitive & trimmed lookup + unknown fallback to custom row (27)
        CC_CHECK(quotaProviderLogoRow("  Codex ") == 0);
        CC_CHECK(quotaProviderLogoRow("DEEPSEEK") == 6);
        CC_CHECK(quotaProviderDisplayName("dsh") == "DeepSeek Harness");
        CC_CHECK(quotaProviderDisplayName("qwenwork-cn") == "千问办公");
        CC_CHECK(quotaProviderDisplayName("volcengine-ark") == "火山方舟");
        CC_CHECK(quotaProviderLogoRow("unknown-future-provider") == kQuotaCustomLogoRow);
        CC_CHECK(quotaProviderDisplayName("") == "AI 额度来源");

        // Verify exact row-by-row parity with Go/settings-center/ui/quota_logos/providers.txt
#ifdef DOTISLE_REPO_ROOT
        const std::filesystem::path repoRoot(DOTISLE_REPO_ROOT);
#else
        const std::filesystem::path repoRoot = std::filesystem::current_path();
#endif
        const std::filesystem::path providersPath = repoRoot / std::filesystem::path(kQuotaLogoProvidersAssetPath);
        std::ifstream pfs(providersPath);
        CC_CHECK(pfs.is_open());
        std::vector<std::vector<std::string>> rows;
        std::string line;
        while (std::getline(pfs, line)) {
            std::istringstream iss(line);
            std::vector<std::string> tokens;
            std::string tok;
            while (iss >> tok) {
                tokens.push_back(tok);
            }
            if (!tokens.empty()) {
                rows.push_back(std::move(tokens));
            }
        }
        CC_CHECK(rows.size() == kQuotaBrandAtlasRowCount);
        for (std::size_t row = 0; row < rows.size(); ++row) {
            CC_CHECK(catalog[row].id == rows[row][0]);
            CC_CHECK(catalog[row].logoKey == rows[row][0]);
            for (const auto& token : rows[row]) {
                const auto* meta = findQuotaProviderMeta(token);
                CC_CHECK(meta != nullptr);
                CC_CHECK(meta->logoAtlasRow == static_cast<std::uint16_t>(row));
                CC_CHECK(quotaProviderLogoRow(token) == static_cast<std::uint16_t>(row));
                CC_CHECK(!quotaProviderDisplayName(token).empty());
            }
        }

        // Verify brands.png PNG header & 2-column x 28-row sprite atlas geometry
        const std::filesystem::path atlasPath = repoRoot / std::filesystem::path(kQuotaLogoAtlasAssetPath);
        std::ifstream afs(atlasPath, std::ios::binary);
        CC_CHECK(afs.is_open());
        unsigned char header[24]{};
        afs.read(reinterpret_cast<char*>(header), sizeof(header));
        CC_CHECK(afs.gcount() == 24);
        CC_CHECK(header[0] == 0x89 && header[1] == 'P' && header[2] == 'N' && header[3] == 'G');
        const auto readBe32 = [](const unsigned char* p) -> std::uint32_t {
            return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
                   (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
        };
        const std::uint32_t atlasW = readBe32(header + 16);
        const std::uint32_t atlasH = readBe32(header + 20);
        CC_CHECK(atlasW >= 2 && (atlasW % 2) == 0);
        CC_CHECK(atlasH == (atlasW / 2) * static_cast<std::uint32_t>(kQuotaBrandAtlasRowCount));

        // AiQuotaMonitorSettings POINTS currency + generic provider toggle helpers + backward-compatible JSON
        AiQuotaMonitorSettings qCfg{};
        qCfg.relayCurrency = "POINTS";
        CC_CHECK(qCfg.setProviderEnabled("codex", true));
        CC_CHECK(qCfg.isProviderEnabled("codex"));
        CC_CHECK(qCfg.codex);
        // When no extra providerToggles are set, providerToggles key is omitted from JSON
        CC_CHECK(qCfg.toJson().find("providerToggles") == nullptr);
        CC_CHECK(qCfg.setProviderEnabled("deepseek", true));
        CC_CHECK(qCfg.isProviderEnabled("deepseek"));
        CC_CHECK(!qCfg.setProviderEnabled("nonexistent-provider", true));
        const auto qRoundTrip = AiQuotaMonitorSettings::fromJson(qCfg.toJson());
        CC_CHECK(qRoundTrip.relayCurrency == "POINTS");
        CC_CHECK(qRoundTrip.isProviderEnabled("codex"));
        CC_CHECK(qRoundTrip.isProviderEnabled("deepseek"));

        // AiQuotaReading resolves logoAtlasRow and localized name from provider ID
        JsonValue readingRaw = JsonValue::object();
        readingRaw.set("id", "r-ark");
        readingRaw.set("provider", "volcengine-ark");
        readingRaw.set("percent", 64.0);
        const auto reading = AiQuotaReading::fromJson(readingRaw);
        CC_CHECK(reading.name == "火山方舟");
        CC_CHECK(reading.logoAtlasRow == 23);
    }

    std::cout << "integrations_model_test PASSED\n";
    return 0;
}
