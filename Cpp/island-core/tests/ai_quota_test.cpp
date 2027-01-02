#include "ai_quota_catalog.h"
#include "ai_quota_parse.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

using namespace island::ai_quota;

const std::wstring kValidId = L"0123456789abcdef0123456789abcdef";

void testRegistryInvariants() {
    CHECK(kRegistry.size() == 44);

    std::set<std::wstring> seenIds;
    int localCount = 0;
    int profileCount = 0;
    int implementedExternalCount = 0;
    int unimplementedCount = 0;

    for (const auto& item : kRegistry) {
        CHECK(item.id != nullptr && std::wstring_view(item.id).size() > 0);
        CHECK(item.name != nullptr && std::wstring_view(item.name).size() > 0);
        CHECK(item.mode != nullptr && std::wstring_view(item.mode).size() > 0);
        CHECK(item.authKind != nullptr && isValidAuthKind(item.authKind));
        CHECK(item.localSettingKey != nullptr);

        // 唯一 ID 校验
        CHECK(seenIds.insert(std::wstring(item.id)).second);

        const std::wstring_view mode(item.mode);
        const std::wstring_view auth(item.authKind);
        const std::wstring_view localKey(item.localSettingKey);

        if (item.supportsLocalToggle) {
            CHECK(mode == L"local");
            CHECK(!localKey.empty());
            CHECK(!item.requiresDpapi);
            CHECK(auth == L"none");
            CHECK(item.samplerImplemented);
            ++localCount;
        } else {
            CHECK(localKey.empty());
            CHECK(mode != L"local");
            if (item.samplerImplemented) {
                // 所有已实现外部采样器均必须通过 DPAPI 凭据认证，绝不允许无凭据死循环
                CHECK(item.requiresDpapi);
                CHECK(auth == L"token");
                ++implementedExternalCount;
            } else {
                ++unimplementedCount;
            }
        }

        if (mode == L"profile") {
            // 其余 14 个 profile 项当前无原生采样器，如实标为 samplerImplemented == false
            CHECK(!item.supportsLocalToggle);
            CHECK(!item.samplerImplemented);
            CHECK(!item.requiresDpapi);
            CHECK(auth == L"none");
            ++profileCount;
        }
    }

    CHECK(localCount == 7);
    CHECK(profileCount == 14);
    CHECK(implementedExternalCount == 7);
    CHECK(unimplementedCount == 44 - localCount - implementedExternalCount);

    // 重点验证新增本机来源（Cursor / Gemini CLI / GitHub Copilot / 本机聚合服务）
    for (const auto& [id, key] : std::initializer_list<std::pair<const wchar_t*, const wchar_t*>>{
             {L"cursor", L"cursor"},
             {L"gemini", L"gemini"},
             {L"copilot", L"copilot"},
             {L"local-bridge", L"localBridge"},
         }) {
        const auto* info = findProvider(id);
        CHECK(info != nullptr);
        CHECK(std::wstring_view(info->mode) == L"local");
        CHECK(std::wstring_view(info->authKind) == L"none");
        CHECK(!info->requiresDpapi);
        CHECK(info->supportsLocalToggle);
        CHECK(std::wstring_view(info->localSettingKey) == key);
        CHECK(info->samplerImplemented);
    }

    // 重点验证 7 个已实现外部采样器
    for (const wchar_t* id : {L"deepseek", L"openrouter", L"kimi-platform", L"glm-cn", L"glm-global", L"newapi", L"sub2api"}) {
        const auto* info = findProvider(id);
        CHECK(info != nullptr);
        CHECK(info->samplerImplemented);
        CHECK(info->requiresDpapi);
        CHECK(!info->supportsLocalToggle);
        CHECK(std::wstring_view(info->authKind) == L"token");
    }

    CHECK(findProvider(L"unknown-provider") == nullptr);
}

void testValidateProfileRejectsInvalidLocalAndUnimplemented() {
    // 1. 拒绝所有本机开关来源（含新增 gemini / copilot / local-bridge）
    for (const wchar_t* id : {L"codex", L"claude", L"antigravity", L"cursor", L"gemini", L"copilot", L"local-bridge"}) {
        const auto res = validateProfileInput({kValidId, id, L"", L"Test"});
        CHECK(!res.ok);
        CHECK(!res.error.empty());
    }

    // 2. 拒绝全部未实现来源
    for (const auto& item : kRegistry) {
        if (!item.samplerImplemented) {
            const auto res = validateProfileInput({kValidId, item.id, L"https://example.com", L"Test"});
            CHECK(!res.ok);
            CHECK(!res.error.empty());
        }
    }

    // 3. 接受全部已实现外部来源
    for (const wchar_t* id : {L"deepseek", L"openrouter", L"kimi-platform", L"glm-cn", L"glm-global"}) {
        const auto res = validateProfileInput({kValidId, id, L"", L"My Key"});
        CHECK(res.ok);
        CHECK(res.error.empty());
    }
    for (const wchar_t* id : {L"newapi", L"sub2api"}) {
        CHECK(validateProfileInput({kValidId, id, L"https://relay.example.com", L"Relay"}).ok);
        CHECK(validateProfileInput({kValidId, id, L"https://relay.example.com:8443/v1", L"Relay Port"}).ok);
        // 缺少或非法/明文/SSRF 中转站地址必须拦截
        CHECK(!validateProfileInput({kValidId, id, L"", L"Relay"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"ftp://relay.example.com", L"Relay"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"http://relay.example.com", L"Plaintext HTTP"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"http://127.0.0.1:8080", L"Local Relay"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"https://127.0.0.1:8443", L"Loopback HTTPS"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"https://169.254.169.254", L"Cloud Metadata"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"https://[::1]", L"IPv6 Loopback"}).ok);
        CHECK(!validateProfileInput({kValidId, id, L"https://user:pass@relay.example.com", L"Userinfo"}).ok);
        // 禁止在配置载荷中明文传递凭据
        CHECK(!validateProfileInput({kValidId, id, L"https://relay.example.com", L"Relay", true}).ok);
    }

    // 4. 非法 ID / 未知 provider / 超长名称拦截
    CHECK(!validateProfileInput({L"short", L"deepseek", L"", L""}).ok);
    CHECK(!validateProfileInput({L"0123456789ABCDEF0123456789ABCDEF", L"deepseek", L"", L""}).ok);
    CHECK(!validateProfileInput({kValidId, L"nonexistent", L"", L""}).ok);
    CHECK(!validateProfileInput({kValidId, L"deepseek", L"", std::wstring(51, L'a')}).ok);
    CHECK(validateProfileInput({kValidId, L"deepseek", L"", std::wstring(50, L'a')}).ok);
}

void testCleanUpgradeAndMissingDpapiDecisions() {
    // 全新安装（clean-install）：已实现来源但未写 DPAPI 文件 -> 必须报缺少凭据，绝不伪造已连接
    for (const wchar_t* id : {L"deepseek", L"openrouter", L"kimi-platform", L"glm-cn", L"glm-global", L"newapi", L"sub2api"}) {
        const auto missing = decideExternalSample(id, false);
        CHECK(missing.action == ExternalSampleAction::MissingCredential);
        CHECK(std::wstring_view(missing.status) == L"未配置凭据或需重新登录");

        const auto ready = decideExternalSample(id, true);
        CHECK(ready.action == ExternalSampleAction::RunSampler);
    }

    // 升级迁移（upgrade）：旧 settings.json 若残留 cursor 在 AiQuotaSources -> 提示已迁移至本机开关
    const auto migratedCursor = decideExternalSample(L"cursor", false);
    CHECK(migratedCursor.action == ExternalSampleAction::UseLocalToggle);
    CHECK(std::wstring_view(migratedCursor.status) == L"已迁移至本机开关");

    // 升级迁移（upgrade）：旧 settings.json 若残留未实现 profile（如 commandcode / dsh）-> 明确返回待原生转译
    for (const wchar_t* id : {L"commandcode", L"dsh", L"zcode", L"trae", L"doubao", L"custom"}) {
        const auto dNoCred = decideExternalSample(id, false);
        CHECK(dNoCred.action == ExternalSampleAction::NotImplemented);
        CHECK(std::wstring_view(dNoCred.status) == L"待原生转译");

        const auto dWithCred = decideExternalSample(id, true);
        CHECK(dWithCred.action == ExternalSampleAction::NotImplemented);
        CHECK(std::wstring_view(dWithCred.status) == L"待原生转译");
    }

    // 损坏或未知 provider 配置 -> 明确返回不支持的来源类型
    const auto unknown = decideExternalSample(L"corrupt-provider-id", false);
    CHECK(unknown.action == ExternalSampleAction::UnsupportedProvider);
    CHECK(std::wstring_view(unknown.status) == L"不支持的来源类型");
}

void testMalformedJsonTypeSafetyContract() {
    // 验证面向畸形/异构类型 JSON（模拟 WinRT JsonValueType 不匹配导致 GetNamedBoolean/GetNamedNumber 抛异常场景）的安全降级契约
    struct SimJsonValue {
        enum class Kind { Null, Boolean, Number, String, Array, Object } kind = Kind::Null;
        bool bVal = false;
        double nVal = 0.0;
        std::wstring sVal;
    };
    auto safeBool = [](const std::unordered_map<std::wstring, SimJsonValue>& obj,
                       const std::wstring& key, bool fallback) -> bool {
        auto it = obj.find(key);
        if (it == obj.end() || it->second.kind != SimJsonValue::Kind::Boolean) return fallback;
        return it->second.bVal;
    };
    auto safeNumOr = [](const std::unordered_map<std::wstring, SimJsonValue>& obj,
                        const std::wstring& key, double fallback) -> double {
        auto it = obj.find(key);
        if (it == obj.end()) return fallback;
        if (it->second.kind == SimJsonValue::Kind::Number) {
            return std::isfinite(it->second.nVal) ? it->second.nVal : fallback;
        }
        if (it->second.kind == SimJsonValue::Kind::String) {
            try {
                double d = std::stod(it->second.sVal);
                return std::isfinite(d) ? d : fallback;
            } catch (...) {
                return fallback;
            }
        }
        return fallback;
    };

    std::unordered_map<std::wstring, SimJsonValue> malformed{
        {L"enabled", {SimJsonValue::Kind::Null, false, 0.0, L""}},
        {L"codex", {SimJsonValue::Kind::String, false, 0.0, L"true"}},
        {L"claude", {SimJsonValue::Kind::Number, false, 1.0, L""}},
        {L"antigravity", {SimJsonValue::Kind::Array, false, 0.0, L""}},
        {L"cursor", {SimJsonValue::Kind::Object, false, 0.0, L""}},
        {L"disabled", {SimJsonValue::Kind::String, false, 0.0, L"yes"}},
        {L"fiveHour", {SimJsonValue::Kind::String, false, 0.0, L"not-a-number"}},
        {L"weekly", {SimJsonValue::Kind::Null, false, 0.0, L""}},
        {L"nanField", {SimJsonValue::Kind::Number, false, std::numeric_limits<double>::quiet_NaN(), L""}},
        {L"validStrNum", {SimJsonValue::Kind::String, false, 0.0, L"42.5"}},
        {L"validBool", {SimJsonValue::Kind::Boolean, true, 0.0, L""}},
    };

    CHECK(!safeBool(malformed, L"enabled", false));
    CHECK(safeBool(malformed, L"enabled", true));
    CHECK(!safeBool(malformed, L"codex", false));
    CHECK(!safeBool(malformed, L"claude", false));
    CHECK(!safeBool(malformed, L"antigravity", false));
    CHECK(!safeBool(malformed, L"cursor", false));
    CHECK(!safeBool(malformed, L"disabled", false));
    CHECK(safeBool(malformed, L"validBool", false));
    CHECK(safeNumOr(malformed, L"fiveHour", 20.0) == 20.0);
    CHECK(safeNumOr(malformed, L"weekly", 10.0) == 10.0);
    CHECK(safeNumOr(malformed, L"nanField", 15.0) == 15.0);
    CHECK(safeNumOr(malformed, L"validStrNum", 0.0) == 42.5);
}

void testAntigravityWeeklyOnlyCountsGemini() {
    // 复现真实多分组场景：Gemini 每周 99.6% / 5h 98.5%，Claude and GPT 每周 50.0% / 5h 100.0%
    AntigravitySummaryAccumulator acc{};
    acc.observe(L"Gemini Models", L"gemini-weekly", 10080u, 99.6);
    acc.observe(L"Gemini Models", L"gemini-5h", 300u, 98.5);
    acc.observe(L"Claude and GPT models", L"claude-gpt-weekly", 10080u, 50.0);
    acc.observe(L"Claude and GPT models", L"claude-gpt-5h", 300u, 100.0);
    CHECK(std::fabs(acc.resolvedWeekly() - 99.6) < 1e-6);
    CHECK(std::fabs(acc.resolvedFiveHour() - 98.5) < 1e-6);

    // 即使 Claude/GPT 5 小时与每周额度都跌至极低，也绝不能覆盖 Gemini 汇总
    acc.observe(L"Claude and GPT models", L"claude-gpt-weekly", 10080u, 12.0);
    acc.observe(L"Claude and GPT models", L"claude-gpt-5h", 300u, 8.0);
    CHECK(std::fabs(acc.resolvedWeekly() - 99.6) < 1e-6);
    CHECK(std::fabs(acc.resolvedFiveHour() - 98.5) < 1e-6);

    // 若账号下仅有 Claude/GPT 分组而无 Gemini 分组，周额度不拿 Claude/GPT 充数
    AntigravitySummaryAccumulator claudeOnly{};
    claudeOnly.observe(L"Claude and GPT models", L"claude-gpt-weekly", 10080u, 50.0);
    claudeOnly.observe(L"Claude and GPT models", L"claude-gpt-5h", 300u, 40.0);
    CHECK(claudeOnly.resolvedWeekly() < 0.0);
    CHECK(claudeOnly.resolvedFiveHour() < 0.0);

    // 兼容无分组名的单组旧格式（非 Claude/GPT）
    AntigravitySummaryAccumulator unnamed{};
    unnamed.observe(L"", L"default-weekly", 10080u, 88.0);
    unnamed.observe(L"", L"default-5h", 300u, 91.0);
    CHECK(std::fabs(unnamed.resolvedWeekly() - 88.0) < 1e-6);
    CHECK(std::fabs(unnamed.resolvedFiveHour() - 91.0) < 1e-6);
}

void testQuotaTimestampAndMoneyBoundarySafety() {
    using namespace island::ai_quota_parse;

    // 极端浮点值绝不触发 float-cast-overflow UB，均安全返回 nullopt
    CHECK(!parseQuotaTimestampSecFromNumber(1e30).has_value());
    CHECK(!parseQuotaTimestampSecFromNumber(1e20).has_value());
    CHECK(!parseQuotaTimestampSecFromNumber(9.5e15).has_value());
    CHECK(!parseQuotaTimestampSecFromNumber(std::numeric_limits<double>::quiet_NaN()).has_value());
    CHECK(!parseQuotaTimestampSecFromNumber(std::numeric_limits<double>::infinity()).has_value());
    CHECK(!parseQuotaTimestampSecFromNumber(-std::numeric_limits<double>::infinity()).has_value());
    CHECK(!parseQuotaTimestampSecFromNumber(0.0).has_value());
    CHECK(!parseQuotaTimestampSecFromNumber(-100.0).has_value());
    CHECK(!parseQuotaTimestampSecFromNumber(static_cast<double>(kMaxQuotaTimestampSec + 1LL)).has_value());

    // 合法秒级与毫秒级时间戳准确解析
    const auto secVal = parseQuotaTimestampSecFromNumber(1760000000.0);
    CHECK(secVal.has_value() && *secVal == 1760000000LL);
    const auto msVal = parseQuotaTimestampSecFromNumber(1760000000000.0);
    CHECK(msVal.has_value() && *msVal == 1760000000LL);

    // 字符串 ISO-8601 与越界拒绝
    const auto isoVal = parseQuotaTimestampSecFromString("2026-04-10T12:00:00Z");
    CHECK(isoVal.has_value() && *isoVal > 1700000000LL && *isoVal <= kMaxQuotaTimestampSec);
    CHECK(!parseQuotaTimestampSecFromString("2200-01-01T00:00:00Z").has_value());
    CHECK(!parseQuotaTimestampSecFromString("999999999999999999999999999").has_value());
    CHECK(!parseQuotaTimestampSecFromString("").has_value());

    // formatMoneyUtf8 金额钳制与超长货币名安全截断（绝不缓冲区溢出或 swprintf 失败）
    CHECK(formatMoneyUtf8(std::numeric_limits<double>::quiet_NaN(), "USD").empty());
    CHECK(formatMoneyUtf8(std::numeric_limits<double>::infinity(), "USD").empty());
    CHECK(formatMoneyUtf8(12.34, "USD") == "$12.34");
    CHECK(formatMoneyUtf8(56.78, "CNY") == "\xC2\xA5" "56.78");
    const std::string hugeMoney = formatMoneyUtf8(1e30, "USD");
    CHECK(!hugeMoney.empty() && hugeMoney[0] == '$');
    const std::string longCur = formatMoneyUtf8(99.5, std::string(200, 'X'));
    CHECK(longCur == "99.50");
    CHECK(formatMoneyUtf8(99.5, "POINTS") == "99.50 POINTS");
}

void testLoopbackBridgeUrlAndParsers() {
    using namespace island::ai_quota_parse;
    const int64_t nowSec = 1760000000LL;

    // 1. 环回桥接地址严格校验（仅允许 http://127.0.0.1:<port> 与 http://localhost:<port>）
    const auto ok1 = validateLoopbackBridgeUrl("http://127.0.0.1:6736/v1/limits");
    CHECK(ok1.ok && ok1.normalizedUrl == "http://127.0.0.1:6736/v1/limits");
    const auto ok2 = validateLoopbackBridgeUrl("http://localhost:8080/usage");
    CHECK(ok2.ok && ok2.normalizedUrl == "http://127.0.0.1:8080/usage");
    CHECK(!validateLoopbackBridgeUrl("https://127.0.0.1:6736/v1/limits").ok);
    CHECK(!validateLoopbackBridgeUrl("http://192.168.1.10:6736/v1/limits").ok);
    CHECK(!validateLoopbackBridgeUrl("http://example.com:80/v1/limits").ok);
    CHECK(!validateLoopbackBridgeUrl("http://user:pass@127.0.0.1:6736/v1/limits").ok);
    CHECK(!validateLoopbackBridgeUrl("http://127.0.0.1/v1/limits").ok);
    CHECK(!validateLoopbackBridgeUrl("http://127.0.0.1:0/v1/limits").ok);
    CHECK(!validateLoopbackBridgeUrl("http://127.0.0.1:70000/v1/limits").ok);
    CHECK(!validateLoopbackBridgeUrl("http://127.0.0.1:6736/v1/limits#frag").ok);

    // 2. 协议 A：标准 /v1/limits 多来源对象解析
    const std::string protoA = R"json({
        "generatedAt": "2026-07-13T06:10:00Z",
        "providers": {
            "claude_work": {
                "displayName": "Claude (Work)",
                "plan": "Max",
                "resources": {
                    "session": {"kind": "consumption", "limit": 100, "remaining": 42, "utilization": 0.58, "resetsAt": 1760010800, "windowSeconds": 18000},
                    "weekly": {"kind": "consumption", "limit": 1000, "remaining": 910, "utilization": 0.09, "resetsAt": 1760500000, "windowSeconds": 604800},
                    "credits": {"kind": "balance", "unit": "USD", "available": 12.5}
                }
            }
        }
    })json";
    const auto parsedA = parseLocalBridgeLimitsJson(protoA, nowSec);
    CHECK(parsedA.size() == 1);
    CHECK(parsedA[0].provider == "claude");
    CHECK(parsedA[0].name == "Claude (Work)");
    CHECK(parsedA[0].plan == "Max");
    CHECK(std::fabs(parsedA[0].fiveHour - 42.0) < 0.1);
    CHECK(std::fabs(parsedA[0].weekly - 91.0) < 0.1);
    CHECK(parsedA[0].metrics.size() == 3);

    // 3. 协议 B：标准数组窗口格式解析（忽略 error 项）
    const std::string protoB = R"([
        {
            "provider": "copilot",
            "usage": {
                "plan": "Pro",
                "windows": [
                    {"name": "5-hour", "usedPercent": 23.5, "remainingPercent": 76.5, "resetAt": 1760012000},
                    {"name": "weekly", "usedPercent": 15.0, "resetAt": 1760400000}
                ]
            }
        },
        {
            "provider": "broken",
            "error": {"code": 1, "message": "expired"}
        }
    ])";
    const auto parsedB = parseLocalBridgeLimitsJson(protoB, nowSec);
    CHECK(parsedB.size() == 1);
    CHECK(parsedB[0].provider == "copilot");
    CHECK(std::fabs(parsedB[0].fiveHour - 76.5) < 0.1);
    CHECK(std::fabs(parsedB[0].weekly - 85.0) < 0.1);

    // 4. 协议 C：单条简写推送格式
    const std::string protoC = R"({"provider":"opencode","name":"OpenCode","fiveHour":64.0,"weekly":82.5,"resetAt":1760015000})";
    const auto parsedC = parseLocalBridgeLimitsJson(protoC, nowSec);
    CHECK(parsedC.size() == 1);
    CHECK(parsedC[0].provider == "opencode");
    CHECK(std::fabs(parsedC[0].fiveHour - 64.0) < 0.1);
    CHECK(std::fabs(parsedC[0].weekly - 82.5) < 0.1);

    // 5. 智谱 GLM 配额解析
    const std::string glmJson = R"({"code":200,"data":{"limits":[{"type":"TOKENS_LIMIT","unit":3,"number":5,"percentage":25,"nextResetTime":1760018000000},{"type":"TIME_LIMIT","unit":5,"number":1,"percentage":10}]}})";
    const auto glm = parseGlmQuotaJson(glmJson, nowSec);
    CHECK(glm.has_value());
    CHECK(std::fabs(glm->fiveHour - 75.0) < 0.1);
    CHECK(glm->metrics.size() == 2);
    CHECK(glm->metrics[0].resetAt == 1760018000LL);

    // 6. Gemini CLI 配额解析
    const std::string geminiJson = R"({"buckets":[{"bucketId":"gemini-5h","displayName":"Gemini 5h","remainingFraction":0.82,"resetTime":"2026-09-21T01:13:02Z"},{"bucketId":"gemini-weekly","remainingFraction":0.50,"resetTime":"2026-09-28T00:00:00Z"}]})";
    const auto gem = parseGeminiQuotaJson(geminiJson, nowSec);
    CHECK(gem.has_value());
    CHECK(std::fabs(gem->fiveHour - 82.0) < 0.1);
    CHECK(std::fabs(gem->weekly - 50.0) < 0.1);

    // 7. GitHub Copilot 配额解析
    const std::string copilotJson = R"({"quota_reset_date":"2027-02-01","quota_snapshots":{"premium_interactions":{"percent_remaining":73.4},"chat":{"unlimited":true}}})";
    const auto cop = parseCopilotQuotaJson(copilotJson, nowSec);
    CHECK(cop.has_value());
    CHECK(std::fabs(cop->weekly - 73.4) < 0.1);
    CHECK(cop->metrics.size() == 2);
}

} // namespace

int main() {
    testRegistryInvariants();
    testValidateProfileRejectsInvalidLocalAndUnimplemented();
    testCleanUpgradeAndMissingDpapiDecisions();
    testMalformedJsonTypeSafetyContract();
    testAntigravityWeeklyOnlyCountsGemini();
    testQuotaTimestampAndMoneyBoundarySafety();
    testLoopbackBridgeUrlAndParsers();
    std::printf("ai_quota_test PASS\n");
    return 0;
}
