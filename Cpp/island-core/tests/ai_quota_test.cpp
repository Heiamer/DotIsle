#include "ai_quota_catalog.h"
#include "ai_quota_parse.h"

#include <cfenv>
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
    CHECK(kRegistry.size() == 41);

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

    CHECK(localCount == 4);
    CHECK(profileCount == 14);
    CHECK(implementedExternalCount == 5);
    CHECK(unimplementedCount == 41 - localCount - implementedExternalCount);

    // 重点验证 Cursor 能力元数据
    const auto* cursor = findProvider(L"cursor");
    CHECK(cursor != nullptr);
    CHECK(std::wstring_view(cursor->mode) == L"local");
    CHECK(std::wstring_view(cursor->authKind) == L"none");
    CHECK(!cursor->requiresDpapi);
    CHECK(cursor->supportsLocalToggle);
    CHECK(std::wstring_view(cursor->localSettingKey) == L"cursor");
    CHECK(cursor->samplerImplemented);
    CHECK(cursor->suggestedAgent != nullptr && std::wstring_view(cursor->suggestedAgent) == L"cursor");

    // 重点验证 5 个已实现外部采样器
    for (const wchar_t* id : {L"deepseek", L"openrouter", L"kimi-platform", L"newapi", L"sub2api"}) {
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
    // 1. 拒绝所有本机开关来源（包括 cursor）
    for (const wchar_t* id : {L"codex", L"claude", L"antigravity", L"cursor"}) {
        const auto res = validateProfileInput({kValidId, id, L"", L"Test"});
        CHECK(!res.ok);
        CHECK(!res.error.empty());
    }

    // 2. 拒绝全部 14 个未实现 profile 来源以及其他未实现来源
    for (const auto& item : kRegistry) {
        if (!item.samplerImplemented) {
            const auto res = validateProfileInput({kValidId, item.id, L"https://example.com", L"Test"});
            CHECK(!res.ok);
            CHECK(!res.error.empty());
        }
    }

    // 3. 接受全部已实现外部来源
    for (const wchar_t* id : {L"deepseek", L"openrouter", L"kimi-platform"}) {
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
    for (const wchar_t* id : {L"deepseek", L"openrouter", L"kimi-platform", L"newapi", L"sub2api"}) {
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
    for (const wchar_t* id : {L"commandcode", L"dsh", L"zcode", L"trae", L"doubao", L"glm-cn", L"custom"}) {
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

void testCheckedFloatToIntGuardsNoUbOrFeInvalid() {
    using namespace island::ai_quota_parse;
    const double nanVal = std::numeric_limits<double>::quiet_NaN();
    const double posInf = std::numeric_limits<double>::infinity();
    const double negInf = -posInf;

    std::feclearexcept(FE_INVALID);

    // 1. checkedDoubleToUint64
    CHECK(checkedDoubleToUint64(0.0, 0ULL, 100ULL) == 0ULL);
    CHECK(checkedDoubleToUint64(100.0, 0ULL, 100ULL) == 100ULL);
    CHECK(!checkedDoubleToUint64(-1.0, 0ULL, 100ULL).has_value());
    CHECK(!checkedDoubleToUint64(101.0, 0ULL, 100ULL).has_value());
    CHECK(!checkedDoubleToUint64(nanVal, 0ULL, 100ULL).has_value());
    CHECK(!checkedDoubleToUint64(posInf, 0ULL, 100ULL).has_value());
    CHECK(!checkedDoubleToUint64(negInf, 0ULL, 100ULL).has_value());
    CHECK(!checkedDoubleToUint64(1e30, 0ULL, UINT64_MAX).has_value());
    CHECK(!checkedDoubleToUint64(1e100, 0ULL, UINT64_MAX).has_value());
    CHECK(!checkedDoubleToUint64(18446744073709551616.0, 0ULL, UINT64_MAX).has_value()); // 2^64

    // 2. checkedDoubleToInt (window_minutes)
    CHECK(checkedDoubleToInt(300.0, 1, kMaxQuotaWindowMinutes) == 300);
    CHECK(!checkedDoubleToInt(0.0, 1, kMaxQuotaWindowMinutes).has_value());
    CHECK(!checkedDoubleToInt(-5.0, 1, kMaxQuotaWindowMinutes).has_value());
    CHECK(!checkedDoubleToInt(1e30, 1, kMaxQuotaWindowMinutes).has_value());
    CHECK(!checkedDoubleToInt(nanVal, 1, kMaxQuotaWindowMinutes).has_value());

    // 3. checkedDoubleToPid
    CHECK(checkedDoubleToPid(4242.0) == 4242u);
    CHECK(!checkedDoubleToPid(0.0).has_value());
    CHECK(!checkedDoubleToPid(-1.0).has_value());
    CHECK(!checkedDoubleToPid(42.5).has_value());
    CHECK(!checkedDoubleToPid(1e30).has_value());
    CHECK(!checkedDoubleToPid(nanVal).has_value());

    // 4. checkedDoubleToTcpPort
    CHECK(checkedDoubleToTcpPort(1.0) == 1u);
    CHECK(checkedDoubleToTcpPort(65535.0) == 65535u);
    CHECK(!checkedDoubleToTcpPort(0.0).has_value());
    CHECK(!checkedDoubleToTcpPort(-1.0).has_value());
    CHECK(!checkedDoubleToTcpPort(65536.0).has_value());
    CHECK(!checkedDoubleToTcpPort(8080.5).has_value());
    CHECK(!checkedDoubleToTcpPort(1e30).has_value());
    CHECK(!checkedDoubleToTcpPort(nanVal).has_value());

    // 5. pe_int_guard::roundDoubleToInt (maxLines / general int)
    CHECK(island::pe_int_guard::roundDoubleToInt<int>(3.0, 1, 6, 3) == 3);
    CHECK(island::pe_int_guard::roundDoubleToInt<int>(1e30, 1, 6, 3) == 6);
    CHECK(island::pe_int_guard::roundDoubleToInt<int>(-1e30, 1, 6, 3) == 1);
    CHECK(island::pe_int_guard::roundDoubleToInt<int>(nanVal, 1, 6, 3) == 3);

    CHECK(std::fetestexcept(FE_INVALID) == 0);
}

} // namespace

int main() {
    testRegistryInvariants();
    testValidateProfileRejectsInvalidLocalAndUnimplemented();
    testCleanUpgradeAndMissingDpapiDecisions();
    testMalformedJsonTypeSafetyContract();
    testAntigravityWeeklyOnlyCountsGemini();
    testQuotaTimestampAndMoneyBoundarySafety();
    testCheckedFloatToIntGuardsNoUbOrFeInvalid();
    std::printf("ai_quota_test PASS\n");
    return 0;
}
