#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace island::ai_quota {

struct SourceTypeInfo {
    const wchar_t* id;
    const wchar_t* name;
    const wchar_t* mode;
    const wchar_t* suggestedAgent;
    bool supported;
};

inline constexpr SourceTypeInfo kRegistry[] = {
    {L"codex", L"Codex", L"local", L"codex", true},
    {L"claude", L"Claude", L"local", L"claude", true},
    {L"antigravity", L"Antigravity", L"local", L"antigravity", true},
    {L"cursor", L"Cursor", L"profile", L"cursor", false},
    {L"grokbot", L"Grok Bot", L"profile", nullptr, false},
    {L"zcode", L"ZCode", L"profile", nullptr, false},
    {L"dsh", L"DeepSeek Harness", L"profile", nullptr, false},
    {L"kimi", L"Kimi Code", L"profile", nullptr, false},
    {L"opencode", L"OpenCode", L"profile", nullptr, false},
    {L"codeagent", L"CodeAgent", L"profile", nullptr, false},
    {L"commandcode", L"Command Code", L"profile", nullptr, false},
    {L"workbuddy", L"WorkBuddy", L"browser", nullptr, false},
    {L"workbuddy-ai", L"WorkBuddy AI", L"browser", nullptr, false},
    {L"mimo", L"Xiaomi MiMo 桌面订阅", L"browser", nullptr, false},
    {L"mimo-linked", L"Xiaomi MiMo 已关联套餐", L"profile", nullptr, false},
    {L"qoder", L"Qoder", L"profile", nullptr, false},
    {L"qoder-cn", L"Qoder CN", L"profile", nullptr, false},
    {L"qwenwork-cn", L"千问办公", L"profile", nullptr, false},
    {L"qwenwork", L"QwenWork", L"profile", nullptr, false},
    {L"trae", L"TRAE", L"profile", L"trae", false},
    {L"trae-cn", L"TRAE CN", L"profile", L"trae", false},
    {L"qianwen", L"千问", L"browser", nullptr, false},
    {L"qwencloud", L"QwenCloud", L"browser", nullptr, false},
    {L"doubao", L"豆包", L"browser", nullptr, false},
    {L"dola", L"Dola", L"browser", nullptr, false},
    {L"glm-cn", L"智谱 GLM", L"key", nullptr, false},
    {L"glm-global", L"Z.ai GLM", L"key", nullptr, false},
    {L"mimo-api", L"Xiaomi MiMo API", L"key", nullptr, false},
    {L"mimo-token-plan", L"Xiaomi MiMo Token Plan", L"key", nullptr, false},
    {L"deepseek", L"DeepSeek", L"key", nullptr, true},
    {L"kimi-api", L"Kimi Code API", L"key", nullptr, false},
    {L"kimi-platform", L"Kimi 开放平台", L"key", nullptr, true},
    {L"opencode-go", L"OpenCode Go", L"key", nullptr, false},
    {L"commandcode-api", L"Command Code API", L"key", nullptr, false},
    {L"openrouter", L"OpenRouter", L"key", nullptr, true},
    {L"newapi", L"New API 中转站", L"relay", nullptr, true},
    {L"sub2api", L"Sub2API 中转站", L"relay", nullptr, true},
    {L"volcengine-ark", L"火山方舟", L"cloud-ak", nullptr, false},
    {L"byteplus-ark", L"BytePlus ModelArk", L"cloud-ak", nullptr, false},
    {L"aliyun-bss", L"阿里云账户余额", L"cloud-ak", nullptr, false},
    {L"custom", L"自定义 JavaScript", L"custom", nullptr, false},
};

inline const SourceTypeInfo* findProvider(std::wstring_view id) noexcept {
    for (const auto& item : kRegistry) {
        if (id == item.id) return &item;
    }
    return nullptr;
}

inline bool isProviderSupported(std::wstring_view id) noexcept {
    const auto* info = findProvider(id);
    return info != nullptr && info->supported;
}

inline std::vector<const SourceTypeInfo*> supportedCatalogEntries() {
    std::vector<const SourceTypeInfo*> out;
    for (const auto& item : kRegistry) {
        if (item.supported) out.push_back(&item);
    }
    return out;
}

inline bool validateProfileFields(std::wstring_view id, std::wstring_view provider, std::wstring_view site,
                                  std::wstring_view name, std::wstring* errorOut = nullptr) {
    if (id.size() != 32 ||
        !std::ranges::all_of(id, [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'); })) {
        if (errorOut) *errorOut = L"来源 ID 格式无效";
        return false;
    }
    const auto* info = findProvider(provider);
    if (!info || !info->supported) {
        if (errorOut) *errorOut = L"暂不支持该来源类型";
        return false;
    }
    if (name.size() > 50) {
        if (errorOut) *errorOut = L"来源名称过长";
        return false;
    }
    if (std::wstring_view(info->mode) == L"relay") {
        if (site.empty() || (!site.starts_with(L"https://") && !site.starts_with(L"http://"))) {
            if (errorOut) *errorOut = L"中转站地址必须以 http:// 或 https:// 开头";
            return false;
        }
    }
    return true;
}

struct HttpResponse {
    int statusCode = 0;
    uint32_t transportError = 0;
    std::string body;

    [[nodiscard]] bool isSuccess() const noexcept {
        return transportError == 0 && statusCode >= 200 && statusCode < 300;
    }
};

enum class QuotaErrorKind {
    None,
    AuthError,
    RateLimited,
    ServerError,
    NetworkTimeout,
    ParseError,
    Unsupported,
};

inline constexpr std::wstring_view errorKindToString(QuotaErrorKind kind) noexcept {
    switch (kind) {
        case QuotaErrorKind::None:
            return L"";
        case QuotaErrorKind::AuthError:
            return L"auth_error";
        case QuotaErrorKind::RateLimited:
            return L"rate_limited";
        case QuotaErrorKind::ServerError:
            return L"server_error";
        case QuotaErrorKind::NetworkTimeout:
            return L"network_timeout";
        case QuotaErrorKind::ParseError:
            return L"parse_error";
        case QuotaErrorKind::Unsupported:
            return L"unsupported";
    }
    return L"";
}

inline constexpr QuotaErrorKind classifyHttpResponse(const HttpResponse& resp) noexcept {
    if (resp.transportError != 0 || resp.statusCode <= 0) return QuotaErrorKind::NetworkTimeout;
    if (resp.statusCode >= 200 && resp.statusCode < 300) return QuotaErrorKind::None;
    if (resp.statusCode == 401 || resp.statusCode == 403) return QuotaErrorKind::AuthError;
    if (resp.statusCode == 429) return QuotaErrorKind::RateLimited;
    if (resp.statusCode >= 500 && resp.statusCode <= 599) return QuotaErrorKind::ServerError;
    return QuotaErrorKind::ServerError;
}

inline constexpr bool isTransientErrorKind(std::wstring_view kind) noexcept {
    return kind == L"rate_limited" || kind == L"server_error" || kind == L"network_timeout" || kind == L"parse_error";
}

inline std::wstring formatErrorStatus(QuotaErrorKind kind, int statusCode = 0) {
    switch (kind) {
        case QuotaErrorKind::None:
            return L"已连接";
        case QuotaErrorKind::AuthError:
            if (statusCode == 401 || statusCode == 403) {
                return L"凭证已失效（HTTP " + std::to_wstring(statusCode) + L"），需重新授权";
            }
            return L"凭证已失效，需重新授权";
        case QuotaErrorKind::RateLimited:
            return L"触发限流（HTTP 429），请稍后重试";
        case QuotaErrorKind::ServerError:
            if (statusCode > 0) {
                return L"服务异常（HTTP " + std::to_wstring(statusCode) + L"）";
            }
            return L"上游服务异常";
        case QuotaErrorKind::NetworkTimeout:
            return L"网络超时或连接失败";
        case QuotaErrorKind::ParseError:
            return L"响应格式异常，无法解析额度";
        case QuotaErrorKind::Unsupported:
            return L"暂不支持实时采集";
    }
    return L"";
}

template <typename ReadingT>
inline bool readingHasQuotaData(const ReadingT& r) noexcept {
    return !r.metrics.empty() || r.fiveHour >= 0.0 || r.weekly >= 0.0;
}

/// 将新采样结果与上次有效缓存合并：
/// - 成功采样：重置 stale=false 与 consecutiveFailures=0，保留真实 sampledAt。
/// - 瞬态错误（限流/5xx/超时/解析异常）：若上次有真实有效缓存，保留上次指标与原始 sampledAt 并标记 stale=true，严禁伪造 sampledAt。
/// - 鉴权失败（auth_error）：不保留旧指标，保留真实历史 sampledAt（无则为 0），标记 stale=(sampledAt>0) 并累计失败次数。
/// - 不支持来源（unsupported）：始终保持 sampledAt=0、stale=false、空指标。
template <typename ReadingT>
inline ReadingT mergeReadingWithCache(const ReadingT* prev, ReadingT fresh) {
    if (fresh.errorKind == L"unsupported") {
        fresh.metrics.clear();
        fresh.fiveHour = -1.0;
        fresh.weekly = -1.0;
        fresh.sampledAt = 0;
        fresh.stale = false;
        fresh.consecutiveFailures = 0;
        return fresh;
    }

    if (fresh.errorKind.empty()) {
        if (readingHasQuotaData(fresh) && fresh.sampledAt > 0) {
            fresh.stale = false;
            fresh.consecutiveFailures = 0;
            return fresh;
        }
        // 本地来源尚无有效记录：绝不伪造 sampledAt
        fresh.sampledAt = 0;
        fresh.stale = false;
        fresh.consecutiveFailures = 0;
        return fresh;
    }

    const int nextFailures = prev ? std::min(prev->consecutiveFailures + 1, 999) : 1;
    fresh.consecutiveFailures = nextFailures;

    if (isTransientErrorKind(fresh.errorKind) && prev && prev->sampledAt > 0 && readingHasQuotaData(*prev)) {
        fresh.plan = prev->plan;
        fresh.fiveHour = prev->fiveHour;
        fresh.weekly = prev->weekly;
        fresh.sampledAt = prev->sampledAt;
        fresh.metrics = prev->metrics;
        fresh.stale = true;
        return fresh;
    }

    if (fresh.errorKind == L"auth_error" && prev && prev->sampledAt > 0) {
        fresh.sampledAt = prev->sampledAt;
        fresh.stale = true;
        return fresh;
    }

    fresh.sampledAt = 0;
    fresh.stale = false;
    return fresh;
}

} // namespace island::ai_quota
