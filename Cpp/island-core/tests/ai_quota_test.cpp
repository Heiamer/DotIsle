#include "ai_quota_policy.h"

#include <cstdlib>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace island::ai_quota;

int gFailures = 0;

void expect(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++gFailures;
    }
}

#define EXPECT(...) expect((__VA_ARGS__), #__VA_ARGS__, __LINE__)

struct TestMetric {
    std::wstring label;
    std::wstring value;
    int64_t resetAt = 0;
    uint64_t window = 0;
    double remaining = -1.0;
};

struct TestReading {
    std::wstring id;
    std::wstring provider;
    std::wstring name;
    std::wstring status;
    std::wstring plan;
    double fiveHour = -1.0;
    double weekly = -1.0;
    int64_t sampledAt = 0;
    std::vector<TestMetric> metrics;
    std::wstring errorKind;
    bool stale = false;
    int consecutiveFailures = 0;
};

void testCatalogGatingOnlyExposesEightSupportedProviders() {
    const auto entries = supportedCatalogEntries();
    EXPECT(entries.size() == 8);

    std::set<std::wstring> ids;
    for (const auto* e : entries) {
        EXPECT(e != nullptr);
        EXPECT(e->supported);
        ids.insert(e->id);
    }

    const std::set<std::wstring> expected = {
        L"codex",
        L"claude",
        L"antigravity",
        L"deepseek",
        L"openrouter",
        L"kimi-platform",
        L"newapi",
        L"sub2api",
    };
    EXPECT(ids == expected);

    // 验证其余 33 个未实现真实轮询的来源均被门控隐藏
    size_t unsupportedCount = 0;
    for (const auto& item : kRegistry) {
        if (!item.supported) {
            ++unsupportedCount;
            EXPECT(!isProviderSupported(item.id));
        } else {
            EXPECT(isProviderSupported(item.id));
        }
    }
    EXPECT(unsupportedCount == 33);
    EXPECT(!isProviderSupported(L"cursor"));
    EXPECT(!isProviderSupported(L"doubao"));
    EXPECT(!isProviderSupported(L"custom"));
    EXPECT(!isProviderSupported(L"glm-cn"));
    EXPECT(!isProviderSupported(L"unknown-provider"));
}

void testValidateProfileAcceptsSupportedAndRejectsUnsupported() {
    const std::wstring validId = L"0123456789abcdef0123456789abcdef";
    std::wstring err;

    // 支持的 API Key 来源
    EXPECT(validateProfileFields(validId, L"deepseek", L"", L"DeepSeek", &err));
    EXPECT(validateProfileFields(validId, L"openrouter", L"", L"OpenRouter", &err));
    EXPECT(validateProfileFields(validId, L"kimi-platform", L"", L"Kimi", &err));

    // 支持的中转站来源（校验 URL 前缀）
    EXPECT(validateProfileFields(validId, L"newapi", L"https://relay.example.org", L"NewAPI", &err));
    EXPECT(validateProfileFields(validId, L"sub2api", L"http://127.0.0.1:3000", L"Sub2API", &err));
    err.clear();
    EXPECT(!validateProfileFields(validId, L"newapi", L"ftp://bad.example.org", L"BadRelay", &err));
    EXPECT(!err.empty());

    // 未支持来源禁止新增
    for (const wchar_t* prov : {L"cursor", L"zcode", L"doubao", L"glm-cn", L"custom", L"aliyun-bss", L"nonexistent"}) {
        err.clear();
        EXPECT(!validateProfileFields(validId, prov, L"", L"Legacy", &err));
        EXPECT(!err.empty());
    }

    // 非法 ID 与超长名称拦截
    EXPECT(!validateProfileFields(L"short-id", L"deepseek", L"", L"DS", &err));
    EXPECT(!validateProfileFields(L"0123456789ABCDEF0123456789ABCDEF", L"deepseek", L"", L"DS", &err));
    EXPECT(!validateProfileFields(validId, L"deepseek", L"", std::wstring(51, L'a'), &err));
}

void testHttpResponseClassification() {
    // 2xx 成功
    EXPECT(classifyHttpResponse(HttpResponse{200, 0, R"({"ok":true})"}) == QuotaErrorKind::None);
    EXPECT(classifyHttpResponse(HttpResponse{204, 0, ""}) == QuotaErrorKind::None);
    EXPECT(HttpResponse{200, 0, "{}"}.isSuccess());

    // 401 / 403 -> auth_error（唯一应触发重新授权的 HTTP 错误）
    EXPECT(classifyHttpResponse(HttpResponse{401, 0, ""}) == QuotaErrorKind::AuthError);
    EXPECT(classifyHttpResponse(HttpResponse{403, 0, ""}) == QuotaErrorKind::AuthError);
    EXPECT(errorKindToString(QuotaErrorKind::AuthError) == L"auth_error");
    EXPECT(!HttpResponse{401, 0, ""}.isSuccess());

    // 429 -> rate_limited（绝不可归类为 auth_error）
    EXPECT(classifyHttpResponse(HttpResponse{429, 0, ""}) == QuotaErrorKind::RateLimited);
    EXPECT(errorKindToString(QuotaErrorKind::RateLimited) == L"rate_limited");
    EXPECT(formatErrorStatus(QuotaErrorKind::RateLimited, 429).find(L"429") != std::wstring::npos);

    // 5xx -> server_error
    EXPECT(classifyHttpResponse(HttpResponse{500, 0, ""}) == QuotaErrorKind::ServerError);
    EXPECT(classifyHttpResponse(HttpResponse{502, 0, ""}) == QuotaErrorKind::ServerError);
    EXPECT(classifyHttpResponse(HttpResponse{503, 0, ""}) == QuotaErrorKind::ServerError);
    EXPECT(errorKindToString(QuotaErrorKind::ServerError) == L"server_error");
    EXPECT(formatErrorStatus(QuotaErrorKind::ServerError, 503).find(L"503") != std::wstring::npos);

    // 传输错误 / 超时 / 无状态码 -> network_timeout
    EXPECT(classifyHttpResponse(HttpResponse{0, 12002, ""}) == QuotaErrorKind::NetworkTimeout);
    EXPECT(classifyHttpResponse(HttpResponse{0, 0, ""}) == QuotaErrorKind::NetworkTimeout);
    EXPECT(classifyHttpResponse(HttpResponse{200, 12002, ""}) == QuotaErrorKind::NetworkTimeout);
    EXPECT(errorKindToString(QuotaErrorKind::NetworkTimeout) == L"network_timeout");

    // 畸形/缺字段 JSON 归类常量校验
    EXPECT(errorKindToString(QuotaErrorKind::ParseError) == L"parse_error");
    EXPECT(errorKindToString(QuotaErrorKind::Unsupported) == L"unsupported");
}

void testLegacyUnsupportedProfileNeverFakesStatusOrTimestamp() {
    TestReading legacyPrev{
        L"legacy-1",
        L"doubao",
        L"豆包",
        L"已配置",
        L"",
        -1.0,
        -1.0,
        1700000000,
        {{L"余额", L"¥10.00", 0, 0, -1.0}},
        L"",
        false,
        0,
    };
    TestReading legacyFresh{
        L"legacy-1",
        L"doubao",
        L"豆包",
        formatErrorStatus(QuotaErrorKind::Unsupported),
        L"",
        -1.0,
        -1.0,
        0,
        {},
        std::wstring(errorKindToString(QuotaErrorKind::Unsupported)),
        false,
        0,
    };

    const auto merged = mergeReadingWithCache(&legacyPrev, legacyFresh);
    EXPECT(merged.errorKind == L"unsupported");
    EXPECT(merged.sampledAt == 0);
    EXPECT(!merged.stale);
    EXPECT(merged.metrics.empty());
    EXPECT(merged.consecutiveFailures == 0);
}

void testStaleCachePreservesRealSampledAtOnTransientErrors() {
    const int64_t realSampleTime = 1760000123;
    TestReading good{
        L"ds-1",
        L"deepseek",
        L"DeepSeek",
        L"已连接",
        L"",
        -1.0,
        -1.0,
        realSampleTime,
        {{L"账户余额", L"¥42.50", 0, 0, -1.0}},
        L"",
        false,
        0,
    };

    // 首次成功采样：非陈旧，真实时间戳
    const auto afterOk = mergeReadingWithCache<TestReading>(nullptr, good);
    EXPECT(!afterOk.stale);
    EXPECT(afterOk.sampledAt == realSampleTime);
    EXPECT(afterOk.consecutiveFailures == 0);

    // 遭遇 HTTP 429 限流：保留上次真实指标与原始 sampledAt，显式标记 stale=true
    TestReading rateLimited{
        L"ds-1",
        L"deepseek",
        L"DeepSeek",
        formatErrorStatus(QuotaErrorKind::RateLimited, 429),
        L"",
        -1.0,
        -1.0,
        0,
        {},
        L"rate_limited",
        false,
        0,
    };
    const auto after429 = mergeReadingWithCache(&afterOk, rateLimited);
    EXPECT(after429.errorKind == L"rate_limited");
    EXPECT(after429.stale);
    EXPECT(after429.sampledAt == realSampleTime);
    EXPECT(after429.consecutiveFailures == 1);
    EXPECT(after429.metrics.size() == 1);
    EXPECT(after429.metrics[0].value == L"¥42.50");

    // 再次遭遇网络超时：连续失败计数递增，仍保留原始 realSampleTime（绝不伪造新时间戳）
    TestReading timeout{
        L"ds-1",
        L"deepseek",
        L"DeepSeek",
        formatErrorStatus(QuotaErrorKind::NetworkTimeout),
        L"",
        -1.0,
        -1.0,
        0,
        {},
        L"network_timeout",
        false,
        0,
    };
    const auto afterTimeout = mergeReadingWithCache(&after429, timeout);
    EXPECT(afterTimeout.errorKind == L"network_timeout");
    EXPECT(afterTimeout.stale);
    EXPECT(afterTimeout.sampledAt == realSampleTime);
    EXPECT(afterTimeout.consecutiveFailures == 2);
    EXPECT(afterTimeout.metrics.size() == 1);

    // 恢复成功采样：清除 stale 与连续失败计数，更新为新的真实采样时间
    TestReading recovered = good;
    recovered.sampledAt = realSampleTime + 120;
    const auto afterRecover = mergeReadingWithCache(&afterTimeout, recovered);
    EXPECT(afterRecover.errorKind.empty());
    EXPECT(!afterRecover.stale);
    EXPECT(afterRecover.sampledAt == realSampleTime + 120);
    EXPECT(afterRecover.consecutiveFailures == 0);
}

void testColdStartFailureAndAuthErrorNeverFabricateSampledAt() {
    // 冷启动首次请求即超时：无缓存可回退，sampledAt 必须为 0 且 stale 为 false
    TestReading coldTimeout{
        L"or-1",
        L"openrouter",
        L"OpenRouter",
        formatErrorStatus(QuotaErrorKind::NetworkTimeout),
        L"",
        -1.0,
        -1.0,
        0,
        {},
        L"network_timeout",
        false,
        0,
    };
    const auto mergedCold = mergeReadingWithCache<TestReading>(nullptr, coldTimeout);
    EXPECT(mergedCold.sampledAt == 0);
    EXPECT(!mergedCold.stale);
    EXPECT(mergedCold.metrics.empty());
    EXPECT(mergedCold.consecutiveFailures == 1);

    // 畸形 JSON 解析失败（冷启动）：sampledAt 必须为 0
    TestReading parseFail{
        L"or-1",
        L"openrouter",
        L"OpenRouter",
        formatErrorStatus(QuotaErrorKind::ParseError),
        L"",
        -1.0,
        -1.0,
        0,
        {},
        L"parse_error",
        false,
        0,
    };
    const auto mergedParse = mergeReadingWithCache<TestReading>(nullptr, parseFail);
    EXPECT(mergedParse.errorKind == L"parse_error");
    EXPECT(mergedParse.sampledAt == 0);
    EXPECT(!mergedParse.stale);

    // 401 鉴权失败：不保留旧指标，若存在历史采样时间则保留真实历史时间并标记 stale=true
    TestReading prevOk{
        L"or-1",
        L"openrouter",
        L"OpenRouter",
        L"已连接",
        L"",
        -1.0,
        -1.0,
        1760000500,
        {{L"账户余额", L"$12.00", 0, 0, -1.0}},
        L"",
        false,
        0,
    };
    TestReading authFail{
        L"or-1",
        L"openrouter",
        L"OpenRouter",
        formatErrorStatus(QuotaErrorKind::AuthError, 401),
        L"",
        -1.0,
        -1.0,
        0,
        {},
        L"auth_error",
        false,
        0,
    };
    const auto mergedAuth = mergeReadingWithCache(&prevOk, authFail);
    EXPECT(mergedAuth.errorKind == L"auth_error");
    EXPECT(mergedAuth.metrics.empty());
    EXPECT(mergedAuth.sampledAt == 1760000500);
    EXPECT(mergedAuth.stale);
    EXPECT(mergedAuth.consecutiveFailures == 1);

    // 本地来源无记录时（空 metrics）：sampledAt 必须归零，禁止伪造时间戳
    TestReading emptyLocal{
        L"codex-local",
        L"codex",
        L"Codex",
        L"暂无额度记录",
        L"",
        -1.0,
        -1.0,
        1760000999,
        {},
        L"",
        false,
        0,
    };
    const auto mergedEmptyLocal = mergeReadingWithCache<TestReading>(nullptr, emptyLocal);
    EXPECT(mergedEmptyLocal.sampledAt == 0);
    EXPECT(!mergedEmptyLocal.stale);
}

} // namespace

int main() {
    testCatalogGatingOnlyExposesEightSupportedProviders();
    testValidateProfileAcceptsSupportedAndRejectsUnsupported();
    testHttpResponseClassification();
    testLegacyUnsupportedProfileNeverFakesStatusOrTimestamp();
    testStaleCachePreservesRealSampledAtOnTransientErrors();
    testColdStartFailureAndAuthErrorNeverFabricateSampledAt();

    if (gFailures > 0) {
        std::cerr << "ai_quota_test failed with " << gFailures << " error(s).\n";
        return EXIT_FAILURE;
    }
    std::cout << "ai_quota_test: all 6 test suites passed.\n";
    return EXIT_SUCCESS;
}
