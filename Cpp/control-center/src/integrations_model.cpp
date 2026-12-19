#include "cc/integrations_model.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace dotisle::cc {

namespace {

bool readBool(const JsonValue& obj, std::string_view key, bool fallback) {
    if (const auto* v = obj.find(key); v && v->isBool()) return v->asBool();
    return fallback;
}

int readInt(const JsonValue& obj, std::string_view key, int fallback) {
    if (const auto* v = obj.find(key); v && v->isNumber()) {
        return static_cast<int>(std::lround(v->asNumber()));
    }
    return fallback;
}

std::string readStr(const JsonValue& obj, std::string_view key, std::string fallback = {}) {
    if (const auto* v = obj.find(key); v && v->isString()) return v->asString();
    return fallback;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string trimAscii(std::string_view s) {
    std::size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    std::size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

} // namespace

void AiQuotaMonitorSettings::clamp() {
    fiveHourThreshold = std::clamp(fiveHourThreshold, 5, 95);
    weeklyThreshold = std::clamp(weeklyThreshold, 5, 95);
    if (relayCurrency != "USD" && relayCurrency != "CNY") {
        relayCurrency = "USD";
    }
}

JsonValue AiQuotaMonitorSettings::toJson() const {
    AiQuotaMonitorSettings copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("enabled", copy.enabled);
    obj.set("codex", copy.codex);
    obj.set("claude", copy.claude);
    obj.set("antigravity", copy.antigravity);
    obj.set("cursor", copy.cursor);
    obj.set("codexQuestions", copy.codexQuestions);
    obj.set("fiveHour", copy.fiveHourThreshold);
    obj.set("weekly", copy.weeklyThreshold);
    obj.set("relayCurrency", copy.relayCurrency);
    return obj;
}

AiQuotaMonitorSettings AiQuotaMonitorSettings::fromJson(const JsonValue& obj, const AiQuotaMonitorSettings& fallback) {
    AiQuotaMonitorSettings out = fallback;
    if (!obj.isObject()) {
        out.clamp();
        return out;
    }
    out.enabled = readBool(obj, "enabled", out.enabled);
    out.codex = readBool(obj, "codex", out.codex);
    out.claude = readBool(obj, "claude", out.claude);
    out.antigravity = readBool(obj, "antigravity", out.antigravity);
    out.cursor = readBool(obj, "cursor", out.cursor);
    out.codexQuestions = readBool(obj, "codexQuestions", out.codexQuestions);
    out.fiveHourThreshold = readInt(obj, "fiveHour", out.fiveHourThreshold);
    out.weeklyThreshold = readInt(obj, "weekly", out.weeklyThreshold);
    out.relayCurrency = readStr(obj, "relayCurrency", out.relayCurrency);
    out.clamp();
    return out;
}

JsonValue AiQuotaSourceItem::toJson() const {
    JsonValue obj = JsonValue::object();
    obj.set("id", id);
    obj.set("provider", provider);
    obj.set("site", site);
    obj.set("name", name);
    if (!agent.empty()) {
        obj.set("agent", agent);
    }
    return obj;
}

AiQuotaSourceItem AiQuotaSourceItem::fromJson(const JsonValue& obj) {
    AiQuotaSourceItem out{};
    if (!obj.isObject()) return out;
    out.id = readStr(obj, "id");
    out.provider = readStr(obj, "provider");
    out.site = readStr(obj, "site");
    out.name = readStr(obj, "name");
    out.agent = readStr(obj, "agent");
    // Never store raw secret/token; if a legacy object contains one, immediately mask it.
    if (const auto* tok = obj.find("token"); tok && tok->isString()) {
        out.maskedCredential = maskSecretToken(tok->asString());
    } else if (const auto* key = obj.find("apiKey"); key && key->isString()) {
        out.maskedCredential = maskSecretToken(key->asString());
    } else {
        out.maskedCredential = "已由 DPAPI 加密保护";
    }
    return out;
}

AiQuotaReading AiQuotaReading::fromJson(const JsonValue& obj) {
    AiQuotaReading out{};
    if (!obj.isObject()) return out;
    out.id = readStr(obj, "id");
    out.provider = readStr(obj, "provider");
    out.name = readStr(obj, "name");
    if (out.name.empty()) {
        out.name = std::string(quotaProviderDisplayName(out.provider));
    }
    out.plan = readStr(obj, "plan");
    out.status = readStr(obj, "status");
    out.needsAuth = quotaStatusNeedsAuth(out.status);

    if (const auto* fh = obj.find("fiveHour"); fh && fh->isNumber()) {
        const double v = fh->asNumber();
        if (v >= 0.0 && v <= 100.0) {
            out.percent = static_cast<int>(std::lround(v));
        }
    } else if (const auto* wk = obj.find("weekly"); wk && wk->isNumber()) {
        const double v = wk->asNumber();
        if (v >= 0.0 && v <= 100.0) {
            out.percent = static_cast<int>(std::lround(v));
        }
    } else if (const auto* pct = obj.find("percent"); pct && pct->isNumber()) {
        const double v = pct->asNumber();
        if (v >= 0.0 && v <= 100.0) {
            out.percent = static_cast<int>(std::lround(v));
        }
    }

    if (const auto* metrics = obj.find("metrics"); metrics && metrics->isArray() && !metrics->asArray().empty()) {
        const auto& first = metrics->asArray()[0];
        if (first.isObject()) {
            const std::string val = readStr(first, "value");
            if (!val.empty()) out.detail = val;
            if (out.percent < 0) {
                if (const auto* tq = first.find("tokenQuota"); tq && tq->isObject()) {
                    const auto* rem = tq->find("remaining");
                    const auto* tot = tq->find("total");
                    if (rem && rem->isNumber() && tot && tot->isNumber() && tot->asNumber() > 0.0) {
                        out.percent = std::clamp(
                            static_cast<int>(std::lround(rem->asNumber() / tot->asNumber() * 100.0)),
                            0, 100);
                    }
                }
            }
        }
    }
    if (out.detail.empty()) {
        if (!out.status.empty()) {
            out.detail = out.status;
        } else if (out.percent >= 0) {
            out.detail = "剩余 " + std::to_string(out.percent) + "%";
        } else {
            out.detail = "等待刷新";
        }
    }
    return out;
}

void ReminderPluginConfig::clamp() {
    hydrationMinutes = std::clamp(hydrationMinutes, 1, 1440);
    hydrationGoalMl = std::clamp(hydrationGoalMl, 200, 10000);
    hydrationServingMl = std::clamp(hydrationServingMl, 50, 2000);
    sedentaryMinutes = std::clamp(sedentaryMinutes, 1, 1440);
}

JsonValue ReminderPluginConfig::toJson() const {
    ReminderPluginConfig copy = *this;
    copy.clamp();

    JsonValue hyd = JsonValue::object();
    hyd.set("enabled", copy.hydrationEnabled);
    hyd.set("minutes", copy.hydrationMinutes);
    hyd.set("goalMl", copy.hydrationGoalMl);
    hyd.set("dailyGoalMl", copy.hydrationGoalMl);
    hyd.set("servingMl", copy.hydrationServingMl);

    JsonValue sed = JsonValue::object();
    sed.set("enabled", copy.sedentaryEnabled);
    sed.set("minutes", copy.sedentaryMinutes);

    JsonValue root = JsonValue::object();
    root.set("hydration", std::move(hyd));
    root.set("sedentary", std::move(sed));
    return root;
}

ReminderPluginConfig ReminderPluginConfig::fromJson(const JsonValue& obj, const ReminderPluginConfig& fallback) {
    ReminderPluginConfig out = fallback;
    if (!obj.isObject()) {
        out.clamp();
        return out;
    }
    if (const auto* hyd = obj.find("hydration"); hyd && hyd->isObject()) {
        out.hydrationEnabled = readBool(*hyd, "enabled", out.hydrationEnabled);
        out.hydrationMinutes = readInt(*hyd, "minutes", out.hydrationMinutes);
        if (hyd->find("goalMl")) {
            out.hydrationGoalMl = readInt(*hyd, "goalMl", out.hydrationGoalMl);
        } else if (hyd->find("dailyGoalMl")) {
            out.hydrationGoalMl = readInt(*hyd, "dailyGoalMl", out.hydrationGoalMl);
        }
        out.hydrationServingMl = readInt(*hyd, "servingMl", out.hydrationServingMl);
    }
    if (const auto* sed = obj.find("sedentary"); sed && sed->isObject()) {
        out.sedentaryEnabled = readBool(*sed, "enabled", out.sedentaryEnabled);
        out.sedentaryMinutes = readInt(*sed, "minutes", out.sedentaryMinutes);
    }
    out.clamp();
    return out;
}

NotificationHistoryItem NotificationHistoryItem::fromJson(const JsonValue& obj) {
    NotificationHistoryItem out{};
    if (!obj.isObject()) return out;
    out.id = readStr(obj, "id");
    out.kind = readStr(obj, "kind", "notice");
    out.appId = readStr(obj, "appId");
    out.sourceId = readStr(obj, "sourceId", out.appId);
    out.appName = readStr(obj, "appName");
    out.title = readStr(obj, "title");
    out.body = readStr(obj, "body");
    out.date = readStr(obj, "date");
    out.clock = readStr(obj, "clock");
    out.todoId = readStr(obj, "todoId");
    out.unread = readBool(obj, "unread", false);
    return out;
}

const std::array<std::string_view, kCuratedFilterAppCount>& curatedFilterApps() noexcept {
    static constexpr std::array<std::string_view, kCuratedFilterAppCount> kApps = {
        "QQNT",
        "QQ",
        "WeChat",
        "Feishu",
        "DingTalk",
        "Discord",
        "Outlook",
        "Slack",
    };
    return kApps;
}

std::string maskSecretToken(std::string_view rawToken) {
    const std::string trimmed = trimAscii(rawToken);
    if (trimmed.empty()) {
        return "已由 DPAPI 加密保护";
    }
    if (trimmed.size() <= 8) {
        return "••••••";
    }
    return trimmed.substr(0, 4) + "••••" + trimmed.substr(trimmed.size() - 4);
}

bool containsFilterApp(const std::vector<std::string>& list, std::string_view appName) noexcept {
    for (const auto& item : list) {
        if (equalsIgnoreCase(item, appName)) return true;
    }
    return false;
}

bool toggleFilterApp(std::vector<std::string>& list, std::string_view appName) {
    const std::string cleaned = trimAscii(appName);
    if (cleaned.empty()) return false;
    for (auto it = list.begin(); it != list.end(); ++it) {
        if (equalsIgnoreCase(*it, cleaned)) {
            list.erase(it);
            return false;
        }
    }
    list.push_back(cleaned);
    return true;
}

std::vector<const NotificationHistoryItem*> filterInboxItems(
    const std::vector<NotificationHistoryItem>& items,
    InboxFilter filter) {
    std::vector<const NotificationHistoryItem*> out;
    out.reserve(items.size());
    for (const auto& item : items) {
        bool match = true;
        switch (filter) {
            case InboxFilter::All:
                match = true;
                break;
            case InboxFilter::Unread:
                match = item.unread;
                break;
            case InboxFilter::Notice:
                match = (item.kind == "notice");
                break;
            case InboxFilter::Todo:
                match = (item.kind == "todo" || item.kind == "automation");
                break;
            case InboxFilter::Timer:
                match = (item.kind == "timer");
                break;
            case InboxFilter::Device:
                match = (item.kind == "device");
                break;
        }
        if (match) out.push_back(&item);
    }
    return out;
}

int countUnreadInboxItems(const std::vector<NotificationHistoryItem>& items) noexcept {
    int count = 0;
    for (const auto& item : items) {
        if (item.unread) ++count;
    }
    return count;
}

std::string_view inboxKindLabel(std::string_view kind) noexcept {
    if (kind == "todo") return "待办";
    if (kind == "timer") return "计时";
    if (kind == "device") return "设备";
    if (kind == "automation") return "规则";
    return "应用通知";
}

std::string_view inboxFilterKindKey(InboxFilter filter) noexcept {
    switch (filter) {
        case InboxFilter::Notice: return "notice";
        case InboxFilter::Todo: return "todo";
        case InboxFilter::Timer: return "timer";
        case InboxFilter::Device: return "device";
        case InboxFilter::All:
        case InboxFilter::Unread:
        default:
            return "";
    }
}

std::string_view quotaProviderDisplayName(std::string_view providerId) noexcept {
    if (providerId == "codex") return "Codex CLI";
    if (providerId == "claude") return "Claude Code";
    if (providerId == "antigravity") return "Antigravity";
    if (providerId == "cursor") return "Cursor";
    if (providerId == "openrouter") return "OpenRouter";
    if (providerId == "deepseek") return "DeepSeek";
    if (providerId == "glm-cn") return "智谱 GLM";
    if (providerId == "newapi") return "New API 中转站";
    if (providerId == "sub2api") return "Sub2API 中转站";
    if (providerId == "kimi-api") return "Kimi Code API";
    return providerId.empty() ? "AI 额度来源" : providerId;
}

bool quotaStatusNeedsAuth(std::string_view status) noexcept {
    return status.find("授权") != std::string_view::npos ||
           status.find("过期") != std::string_view::npos ||
           status.find("失效") != std::string_view::npos ||
           status.find("失败") != std::string_view::npos ||
           status.find("错误") != std::string_view::npos;
}

int reminderMinutesIndex(int minutes) noexcept {
    if (minutes <= 37) return 0; // 30
    if (minutes <= 52) return 1; // 45
    if (minutes <= 75) return 2; // 60
    return 3;                    // 90
}

int reminderMinutesFromIndex(int index) noexcept {
    switch (std::clamp(index, 0, 3)) {
        case 0: return 30;
        case 1: return 45;
        case 2: return 60;
        default: return 90;
    }
}

} // namespace dotisle::cc
