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

    std::cout << "integrations_model_test PASSED\n";
    return 0;
}
