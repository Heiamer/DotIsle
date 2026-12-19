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

std::string toLowerTrimmedAscii(std::string_view s) {
    std::string out = trimAscii(s);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

struct QuotaProviderAlias {
    std::string_view alias;
    std::string_view displayName;
    std::uint16_t logoAtlasRow;
};

// Matches all alias tokens in Go/settings-center/ui/quota_logos/providers.txt and Cpp/island-core/src/ai_quota.cpp.
constexpr QuotaProviderAlias kQuotaProviderAliases[] = {
    {"dsh", "DeepSeek Harness", 6},
    {"kimi-api", "Kimi Code API", 7},
    {"kimi-platform", "Kimi 开放平台", 7},
    {"opencode-go", "OpenCode Go", 8},
    {"commandcode-api", "Command Code API", 10},
    {"workbuddy-ai", "WorkBuddy AI", 11},
    {"mimo-api", "Xiaomi MiMo API", 12},
    {"mimo-linked", "Xiaomi MiMo 已关联套餐", 12},
    {"mimo-token-plan", "Xiaomi MiMo Token Plan", 12},
    {"qoder-cn", "Qoder CN", 13},
    {"qwen", "千问", 14},
    {"qwenwork", "QwenWork", 14},
    {"qwenwork-cn", "千问办公", 14},
    {"qwencloud", "QwenCloud", 14},
    {"trae-cn", "TRAE CN", 15},
    {"zhipu", "智谱 GLM", 18},
    {"zai", "Z.ai GLM", 19},
};

} // namespace

bool AiQuotaMonitorSettings::isProviderEnabled(std::string_view providerId) const noexcept {
    const std::string key = toLowerTrimmedAscii(providerId);
    if (key == "codex") return codex;
    if (key == "claude") return claude;
    if (key == "antigravity") return antigravity;
    if (key == "cursor") return cursor;
    if (const auto it = providerToggles.find(key); it != providerToggles.end()) {
        return it->second;
    }
    return false;
}

bool AiQuotaMonitorSettings::setProviderEnabled(std::string_view providerId, bool isEnabled) {
    const std::string key = toLowerTrimmedAscii(providerId);
    if (key.empty()) return false;
    if (key == "codex") {
        codex = isEnabled;
        return true;
    }
    if (key == "claude") {
        claude = isEnabled;
        return true;
    }
    if (key == "antigravity") {
        antigravity = isEnabled;
        return true;
    }
    if (key == "cursor") {
        cursor = isEnabled;
        return true;
    }
    if (!findQuotaProviderMeta(key)) return false;
    providerToggles[key] = isEnabled;
    return true;
}

void AiQuotaMonitorSettings::clamp() {
    fiveHourThreshold = std::clamp(fiveHourThreshold, 5, 95);
    weeklyThreshold = std::clamp(weeklyThreshold, 5, 95);
    if (relayCurrency != "USD" && relayCurrency != "CNY" && relayCurrency != "POINTS") {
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
    if (!copy.providerToggles.empty()) {
        JsonValue toggles = JsonValue::object();
        for (const auto& [k, v] : copy.providerToggles) {
            toggles.set(k, v);
        }
        obj.set("providerToggles", std::move(toggles));
    }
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
    if (const auto* toggles = obj.find("providerToggles"); toggles && toggles->isObject()) {
        for (const auto& [k, v] : toggles->asObject()) {
            if (v.isBool()) {
                out.setProviderEnabled(k, v.asBool());
            }
        }
    }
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
    if (!maskedCredential.empty() && maskedCredential != "已由 DPAPI 加密保护") {
        obj.set("maskedCredential", maskedCredential);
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
    } else if (const auto* mc = obj.find("maskedCredential"); mc && mc->isString() && !mc->asString().empty()) {
        out.maskedCredential = mc->asString();
    } else {
        out.maskedCredential = "已由 DPAPI 加密保护";
    }
    return out;
}

void ImapAccountSettings::clamp() {
    server = trimAscii(server);
    address = trimAscii(address);
    if (server.size() > 256) server.resize(256);
    if (address.size() > 256) address.resize(256);
    if (maskedPassword.size() > 64) maskedPassword.resize(64);
    if (maskedPassword.empty()) {
        hasPassword = false;
    }
}

JsonValue ImapAccountSettings::toJson() const {
    ImapAccountSettings copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("server", copy.server);
    obj.set("address", copy.address);
    obj.set("hasPassword", copy.hasPassword);
    if (!copy.maskedPassword.empty()) {
        obj.set("maskedPassword", copy.maskedPassword);
    }
    return obj;
}

ImapAccountSettings ImapAccountSettings::fromJson(const JsonValue& obj, const ImapAccountSettings& fallback) {
    ImapAccountSettings out = fallback;
    if (!obj.isObject()) {
        out.clamp();
        return out;
    }
    out.server = readStr(obj, "server", out.server);
    out.address = readStr(obj, "address", out.address);
    out.hasPassword = readBool(obj, "hasPassword", out.hasPassword);
    if (const auto* pw = obj.find("password"); pw && pw->isString() && !pw->asString().empty()) {
        out.maskedPassword = maskSecretToken(pw->asString());
        out.hasPassword = true;
    } else if (const auto* sec = obj.find("secret"); sec && sec->isString() && !sec->asString().empty()) {
        out.maskedPassword = maskSecretToken(sec->asString());
        out.hasPassword = true;
    } else if (const auto* mp = obj.find("maskedPassword"); mp && mp->isString()) {
        out.maskedPassword = mp->asString();
        if (!out.maskedPassword.empty()) out.hasPassword = true;
    }
    out.clamp();
    return out;
}

AiQuotaReading AiQuotaReading::fromJson(const JsonValue& obj) {
    AiQuotaReading out{};
    if (!obj.isObject()) return out;
    out.id = readStr(obj, "id");
    out.provider = readStr(obj, "provider");
    out.logoAtlasRow = quotaProviderLogoRow(out.provider);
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

void AiSessionMonitorSettings::clamp() {
    autoHideCompletedSeconds = std::clamp(autoHideCompletedSeconds, 0, 3600);
    if (watchPath.size() > 512) {
        watchPath.resize(512);
    }
}

JsonValue AiSessionMonitorSettings::toJson() const {
    AiSessionMonitorSettings copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("enabled", copy.enabled);
    obj.set("watchPath", copy.watchPath);
    obj.set("watchDirectoryEnabled", copy.watchDirectoryEnabled);
    obj.set("claudeCode", copy.claudeCode);
    obj.set("codex", copy.codex);
    obj.set("geminiCli", copy.geminiCli);
    obj.set("notifyAwaitingApproval", copy.notifyAwaitingApproval);
    obj.set("notifyCompleted", copy.notifyCompleted);
    obj.set("notifyFailed", copy.notifyFailed);
    obj.set("autoHideCompletedSeconds", copy.autoHideCompletedSeconds);
    return obj;
}

AiSessionMonitorSettings AiSessionMonitorSettings::fromJson(const JsonValue& obj,
                                                            const AiSessionMonitorSettings& fallback) {
    AiSessionMonitorSettings out = fallback;
    if (!obj.isObject()) {
        out.clamp();
        return out;
    }
    out.enabled = readBool(obj, "enabled", out.enabled);
    out.watchPath = trimAscii(readStr(obj, "watchPath", out.watchPath));
    out.watchDirectoryEnabled = readBool(obj, "watchDirectoryEnabled", out.watchDirectoryEnabled);
    out.claudeCode = readBool(obj, "claudeCode", out.claudeCode);
    out.codex = readBool(obj, "codex", out.codex);
    out.geminiCli = readBool(obj, "geminiCli", out.geminiCli);
    out.notifyAwaitingApproval = readBool(obj, "notifyAwaitingApproval", out.notifyAwaitingApproval);
    out.notifyCompleted = readBool(obj, "notifyCompleted", out.notifyCompleted);
    out.notifyFailed = readBool(obj, "notifyFailed", out.notifyFailed);
    out.autoHideCompletedSeconds = readInt(obj, "autoHideCompletedSeconds", out.autoHideCompletedSeconds);
    out.clamp();
    return out;
}

AiSessionItem AiSessionItem::fromJson(const JsonValue& obj) {
    AiSessionItem out{};
    if (!obj.isObject()) return out;
    out.id = readStr(obj, "id");
    out.source = readStr(obj, "source", "custom");
    out.provider = readStr(obj, "provider");
    out.model = readStr(obj, "model");
    out.workspace = readStr(obj, "workspace");
    out.title = readStr(obj, "title");
    out.stage = readStr(obj, "stage");
    out.status = readStr(obj, "status", "running");
    if (const auto* el = obj.find("elapsedSec"); el && el->isNumber()) {
        out.elapsedSec = std::max<std::int64_t>(0, static_cast<std::int64_t>(std::llround(el->asNumber())));
    }
    if (const auto* prog = obj.find("progress"); prog && prog->isNumber()) {
        out.progress = std::clamp(static_cast<int>(std::lround(prog->asNumber())), 0, 100);
    }
    if (const auto* inT = obj.find("inputTokens"); inT && inT->isNumber()) {
        out.inputTokens = static_cast<std::uint64_t>(std::max(0.0, inT->asNumber()));
    }
    if (const auto* outT = obj.find("outputTokens"); outT && outT->isNumber()) {
        out.outputTokens = static_cast<std::uint64_t>(std::max(0.0, outT->asNumber()));
    }
    out.acknowledged = readBool(obj, "acknowledged", false);
    if (const auto* pid = obj.find("pid"); pid && pid->isNumber()) {
        out.pid = static_cast<std::uint32_t>(std::max(0.0, pid->asNumber()));
    }
    if (const auto* hwnd = obj.find("hwnd"); hwnd && hwnd->isNumber()) {
        out.hwnd = static_cast<std::uint64_t>(std::max(0.0, hwnd->asNumber()));
    }
    out.approvalId = readStr(obj, "approvalId");
    out.approvalPrompt = readStr(obj, "approvalPrompt");
    out.approvalCommand = readStr(obj, "approvalCommand");
    out.workingDir = readStr(obj, "workingDir");
    if (const auto* q = obj.find("quota"); q && q->isObject()) {
        if (const auto* rem = q->find("remainingPct"); rem && rem->isNumber()) {
            out.quotaRemainingPct = std::clamp(static_cast<int>(std::lround(rem->asNumber())), 0, 100);
        }
        out.quotaDetail = readStr(*q, "detail");
    }
    return out;
}

AiApprovalRecord AiApprovalRecord::fromJson(const JsonValue& obj) {
    AiApprovalRecord out{};
    if (!obj.isObject()) return out;
    out.sessionId = readStr(obj, "sessionId");
    out.approvalId = readStr(obj, "approvalId");
    out.decision = readStr(obj, "decision");
    out.reason = readStr(obj, "reason");
    if (const auto* ts = obj.find("decidedAtMs"); ts && ts->isNumber()) {
        out.decidedAtMs = std::max<std::int64_t>(0, static_cast<std::int64_t>(std::llround(ts->asNumber())));
    }
    out.decisionFile = readStr(obj, "decisionFile");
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

const std::array<AiQuotaProviderMeta, kQuotaBrandAtlasRowCount>& quotaProviderCatalog() noexcept {
    // Row order 0..27 matches Go/settings-center/ui/quota_logos/providers.txt and brands.png exactly.
    static constexpr std::array<AiQuotaProviderMeta, kQuotaBrandAtlasRowCount> kCatalog = {{
        {"codex", "Codex CLI", "local", "codex", 0x1C1C1Eu, 0, "codex", true, false},
        {"claude", "Claude Code", "local", "claude", 0xD97757u, 1, "claude", true, false},
        {"antigravity", "Antigravity", "local", "antigravity", 0x1E88E5u, 2, "antigravity", true, false},
        {"cursor", "Cursor", "profile", "cursor", 0x5B5B60u, 3, "cursor", true, false},
        {"grokbot", "Grok Bot", "profile", "", 0x1C1C1Eu, 4, "grokbot", false, false},
        {"zcode", "ZCode", "profile", "", 0x0A84FFu, 5, "zcode", false, false},
        {"deepseek", "DeepSeek", "key", "", 0x4D6BFEu, 6, "deepseek", false, false},
        {"kimi", "Kimi Code", "profile", "", 0x1F2937u, 7, "kimi", false, false},
        {"opencode", "OpenCode", "profile", "", 0x2563EBu, 8, "opencode", false, false},
        {"codeagent", "CodeAgent", "profile", "", 0x30B0C7u, 9, "codeagent", false, false},
        {"commandcode", "Command Code", "profile", "", 0x0A84FFu, 10, "commandcode", false, false},
        {"workbuddy", "WorkBuddy", "browser", "", 0x34C759u, 11, "workbuddy", false, false},
        {"mimo", "Xiaomi MiMo 桌面订阅", "browser", "", 0xFF6900u, 12, "mimo", false, false},
        {"qoder", "Qoder", "profile", "", 0x7C4DFFu, 13, "qoder", false, false},
        {"qianwen", "千问", "browser", "", 0x615CEDu, 14, "qianwen", false, false},
        {"trae", "TRAE", "profile", "trae", 0x32F08Cu, 15, "trae", false, false},
        {"doubao", "豆包", "browser", "", 0x3B82F6u, 16, "doubao", false, false},
        {"dola", "Dola", "browser", "", 0x6366F1u, 17, "dola", false, false},
        {"glm-cn", "智谱 GLM", "key", "", 0x3B5BFFu, 18, "glm-cn", false, false},
        {"glm-global", "Z.ai GLM", "key", "", 0x2563EBu, 19, "glm-global", false, false},
        {"openrouter", "OpenRouter", "key", "", 0x2F8F6Bu, 20, "openrouter", false, false},
        {"newapi", "New API 中转站", "relay", "", 0x7C4DFFu, 21, "newapi", false, false},
        {"sub2api", "Sub2API 中转站", "relay", "", 0xAF52DEu, 22, "sub2api", false, false},
        {"volcengine-ark", "火山方舟", "cloud-ak", "", 0x2468F2u, 23, "volcengine-ark", false, false},
        {"byteplus-ark", "BytePlus ModelArk", "cloud-ak", "", 0x1664FFu, 24, "byteplus-ark", false, false},
        {"aliyun-bss", "阿里云账户余额", "cloud-ak", "", 0xFF6A00u, 25, "aliyun-bss", false, false},
        {"gemini", "Gemini", "key", "", 0x4285F4u, 26, "gemini", false, false},
        {"custom", "自定义 JavaScript", "custom", "", 0xFF9F0Au, 27, "custom", false, false},
    }};
    return kCatalog;
}

const AiQuotaProviderMeta* findQuotaProviderMeta(std::string_view providerId) noexcept {
    const std::string key = toLowerTrimmedAscii(providerId);
    if (key.empty()) return nullptr;
    const auto& catalog = quotaProviderCatalog();
    for (const auto& entry : catalog) {
        if (entry.id == key) return &entry;
    }
    for (const auto& alias : kQuotaProviderAliases) {
        if (alias.alias == key && alias.logoAtlasRow < catalog.size()) {
            return &catalog[alias.logoAtlasRow];
        }
    }
    return nullptr;
}

std::uint16_t quotaProviderLogoRow(std::string_view providerId) noexcept {
    if (const auto* meta = findQuotaProviderMeta(providerId)) {
        return meta->logoAtlasRow;
    }
    return kQuotaCustomLogoRow;
}

std::uint32_t quotaProviderBrandColor(std::string_view providerId) noexcept {
    if (const auto* meta = findQuotaProviderMeta(providerId)) {
        return meta->brandColorRgb;
    }
    return quotaProviderCatalog()[kQuotaCustomLogoRow].brandColorRgb;
}

std::string_view quotaProviderDisplayName(std::string_view providerId) noexcept {
    const std::string key = toLowerTrimmedAscii(providerId);
    if (key.empty()) return "AI 额度来源";
    for (const auto& entry : quotaProviderCatalog()) {
        if (entry.id == key) return entry.displayName;
    }
    for (const auto& alias : kQuotaProviderAliases) {
        if (alias.alias == key) return alias.displayName;
    }
    return providerId;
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

std::string_view aiSessionStatusLabel(std::string_view status) noexcept {
    if (status == "awaiting_approval") return "等待确认";
    if (status == "completed") return "已完成";
    if (status == "failed") return "失败";
    if (status == "idle") return "空闲";
    return "运行中";
}

std::string formatAiSessionTokens(std::uint64_t inputTokens, std::uint64_t outputTokens) {
    const std::uint64_t total = inputTokens + outputTokens;
    if (total == 0) return "0 tok";
    char buf[64]{};
    if (total >= 1000000ULL) {
        std::snprintf(buf, sizeof(buf), "%.1fM tok", static_cast<double>(total) / 1000000.0);
    } else if (total >= 1000ULL) {
        std::snprintf(buf, sizeof(buf), "%.1fk tok", static_cast<double>(total) / 1000.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu tok", static_cast<unsigned long long>(total));
    }
    return buf;
}

std::string formatAiSessionElapsed(std::int64_t seconds) {
    if (seconds < 0) seconds = 0;
    if (seconds < 60) return std::to_string(seconds) + "s";
    const std::int64_t mins = seconds / 60;
    const std::int64_t secs = seconds % 60;
    if (mins < 60) {
        return secs == 0 ? (std::to_string(mins) + "m") : (std::to_string(mins) + "m " + std::to_string(secs) + "s");
    }
    return std::to_string(mins / 60) + "h " + std::to_string(mins % 60) + "m";
}

void ImAggregatorSettings::clamp() {
    mergeWindowSeconds = std::clamp(mergeWindowSeconds, 0, 300);
}

JsonValue ImAggregatorSettings::toJson() const {
    ImAggregatorSettings copy = *this;
    copy.clamp();
    JsonValue obj = JsonValue::object();
    obj.set("enabled", copy.enabled);
    obj.set("wechat", copy.wechat);
    obj.set("qq", copy.qq);
    obj.set("dingTalkEnabled", copy.dingTalkEnabled);
    obj.set("feishuEnabled", copy.feishuEnabled);
    obj.set("discord", copy.discord);
    obj.set("telegram", copy.telegram);
    obj.set("mergeWindowSeconds", copy.mergeWindowSeconds);
    obj.set("privacyMode", copy.privacyMode);
    obj.set("uiaBodyCapture", copy.uiaBodyCapture);
    return obj;
}

ImAggregatorSettings ImAggregatorSettings::fromJson(const JsonValue& obj, const ImAggregatorSettings& fallback) {
    ImAggregatorSettings out = fallback;
    if (!obj.isObject()) {
        out.clamp();
        return out;
    }
    out.enabled = readBool(obj, "enabled", out.enabled);
    out.wechat = readBool(obj, "wechat", out.wechat);
    out.qq = readBool(obj, "qq", out.qq);
    out.dingTalkEnabled = readBool(obj, "dingTalkEnabled", readBool(obj, "dingtalk", out.dingTalkEnabled));
    out.feishuEnabled = readBool(obj, "feishuEnabled", readBool(obj, "feishu", out.feishuEnabled));
    out.discord = readBool(obj, "discord", out.discord);
    out.telegram = readBool(obj, "telegram", out.telegram);
    out.mergeWindowSeconds = readInt(obj, "mergeWindowSeconds", out.mergeWindowSeconds);
    out.privacyMode = readBool(obj, "privacyMode", out.privacyMode);
    out.uiaBodyCapture = readBool(obj, "uiaBodyCapture", out.uiaBodyCapture);
    out.clamp();
    return out;
}

ImConversationItem ImConversationItem::fromJson(const JsonValue& obj) {
    ImConversationItem out{};
    if (!obj.isObject()) return out;
    out.id = readStr(obj, "id");
    out.source = readStr(obj, "source");
    out.sourceLabel = readStr(obj, "sourceLabel");
    if (out.sourceLabel.empty()) {
        out.sourceLabel = std::string(imSourceDisplayName(out.source));
    }
    out.conversation = readStr(obj, "conversation");
    out.preview = readStr(obj, "preview");
    out.displayPreview = readStr(obj, "displayPreview", out.preview);
    out.unreadCount = std::max(0, readInt(obj, "unreadCount", 0));
    out.burstMergedCount = std::max(0, readInt(obj, "burstMergedCount", 0));
    if (const auto* ts = obj.find("latestTimestampSec"); ts && ts->isNumber()) {
        out.latestTimestampSec = static_cast<std::int64_t>(std::llround(ts->asNumber()));
    }
    if (const auto* p = obj.find("pid"); p && p->isNumber() && p->asNumber() > 0.0) {
        out.pid = static_cast<std::uint32_t>(p->asNumber());
    }
    if (const auto* h = obj.find("hwnd"); h && h->isNumber() && h->asNumber() > 0.0) {
        out.hwnd = static_cast<std::uint64_t>(h->asNumber());
    }
    return out;
}

std::string_view imSourceDisplayName(std::string_view source) noexcept {
    if (source == "wechat" || source == "WeChat") return "微信";
    if (source == "qq" || source == "QQ" || source == "QQNT") return "QQ";
    if (source == "dingtalk" || source == "DingTalk") return "钉钉";
    if (source == "feishu" || source == "Feishu" || source == "lark" || source == "Lark") return "飞书";
    if (source == "discord" || source == "Discord") return "Discord";
    if (source == "telegram" || source == "Telegram") return "Telegram";
    return "IM";
}

std::string formatImMergeWindow(int seconds) {
    if (seconds <= 0) return "关闭";
    return std::to_string(seconds) + " 秒";
}

} // namespace dotisle::cc
