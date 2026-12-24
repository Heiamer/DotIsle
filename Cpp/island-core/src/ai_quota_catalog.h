#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace island::ai_quota {

/// 单个 AI 额度来源的能力元数据（单一事实来源，供 C++ 采样校验与 Go 控制中心共用）。
/// 本头文件严格零 Win32 / WinRT 依赖，确保 Linux ASan/UBSan 单元测试直接编译运行。
struct SourceTypeInfo {
    const wchar_t* id;
    const wchar_t* name;
    const wchar_t* mode;
    const wchar_t* suggestedAgent;
    const wchar_t* authKind;        // "none" | "token" | "browser" | "cloud-ak" | "script"
    bool requiresDpapi;
    bool supportsLocalToggle;
    const wchar_t* localSettingKey; // 仅本机开关来源非空（如 "codex"/"claude"/"antigravity"/"cursor"）
    bool samplerImplemented;
};

/// 全部 41 个 AI 额度来源目录（严格按 C++ 原生已实现采样器如实标注能力）。
inline constexpr std::array<SourceTypeInfo, 41> kRegistry = {{
    // 4 个本机原生检测来源（通过 AiQuotaMonitor.<localSettingKey> 开关控制，无需 DPAPI）
    {L"codex", L"Codex", L"local", L"codex", L"none", false, true, L"codex", true},
    {L"claude", L"Claude", L"local", L"claude", L"none", false, true, L"claude", true},
    {L"antigravity", L"Antigravity", L"local", L"antigravity", L"none", false, true, L"antigravity", true},
    {L"cursor", L"Cursor", L"local", L"cursor", L"none", false, true, L"cursor", true},

    // 14 个外部 profile 来源（当前 C++ 侧尚未实现原生无密钥采样器，如实标为 samplerImplemented = false）
    {L"grokbot", L"Grok Bot", L"profile", nullptr, L"none", false, false, L"", false},
    {L"zcode", L"ZCode", L"profile", nullptr, L"none", false, false, L"", false},
    {L"dsh", L"DeepSeek Harness", L"profile", nullptr, L"none", false, false, L"", false},
    {L"kimi", L"Kimi Code", L"profile", nullptr, L"none", false, false, L"", false},
    {L"opencode", L"OpenCode", L"profile", nullptr, L"none", false, false, L"", false},
    {L"codeagent", L"CodeAgent", L"profile", nullptr, L"none", false, false, L"", false},
    {L"commandcode", L"Command Code", L"profile", nullptr, L"none", false, false, L"", false},
    {L"workbuddy", L"WorkBuddy", L"browser", nullptr, L"browser", true, false, L"", false},
    {L"workbuddy-ai", L"WorkBuddy AI", L"browser", nullptr, L"browser", true, false, L"", false},
    {L"mimo", L"Xiaomi MiMo 桌面订阅", L"browser", nullptr, L"browser", true, false, L"", false},
    {L"mimo-linked", L"Xiaomi MiMo 已关联套餐", L"profile", nullptr, L"none", false, false, L"", false},
    {L"qoder", L"Qoder", L"profile", nullptr, L"none", false, false, L"", false},
    {L"qoder-cn", L"Qoder CN", L"profile", nullptr, L"none", false, false, L"", false},
    {L"qwenwork-cn", L"千问办公", L"profile", nullptr, L"none", false, false, L"", false},
    {L"qwenwork", L"QwenWork", L"profile", nullptr, L"none", false, false, L"", false},
    {L"trae", L"TRAE", L"profile", L"trae", L"none", false, false, L"", false},
    {L"trae-cn", L"TRAE CN", L"profile", L"trae", L"none", false, false, L"", false},

    // 其余浏览器授权来源（当前未实现原生采样器）
    {L"qianwen", L"千问", L"browser", nullptr, L"browser", true, false, L"", false},
    {L"qwencloud", L"QwenCloud", L"browser", nullptr, L"browser", true, false, L"", false},
    {L"doubao", L"豆包", L"browser", nullptr, L"browser", true, false, L"", false},
    {L"dola", L"Dola", L"browser", nullptr, L"browser", true, false, L"", false},

    // 官方 API Key 来源（仅 deepseek / kimi-platform / openrouter 已实现原生 WinHTTP 采样器）
    {L"glm-cn", L"智谱 GLM", L"key", nullptr, L"token", true, false, L"", false},
    {L"glm-global", L"Z.ai GLM", L"key", nullptr, L"token", true, false, L"", false},
    {L"mimo-api", L"Xiaomi MiMo API", L"key", nullptr, L"token", true, false, L"", false},
    {L"mimo-token-plan", L"Xiaomi MiMo Token Plan", L"key", nullptr, L"token", true, false, L"", false},
    {L"deepseek", L"DeepSeek", L"key", nullptr, L"token", true, false, L"", true},
    {L"kimi-api", L"Kimi Code API", L"key", nullptr, L"token", true, false, L"", false},
    {L"kimi-platform", L"Kimi 开放平台", L"key", nullptr, L"token", true, false, L"", true},
    {L"opencode-go", L"OpenCode Go", L"key", nullptr, L"token", true, false, L"", false},
    {L"commandcode-api", L"Command Code API", L"key", nullptr, L"token", true, false, L"", false},
    {L"openrouter", L"OpenRouter", L"key", nullptr, L"token", true, false, L"", true},

    // 聚合中转站来源（均已实现原生 WinHTTP 采样器）
    {L"newapi", L"New API 中转站", L"relay", nullptr, L"token", true, false, L"", true},
    {L"sub2api", L"Sub2API 中转站", L"relay", nullptr, L"token", true, false, L"", true},

    // 云访问密钥来源（当前未实现原生采样器）
    {L"volcengine-ark", L"火山方舟", L"cloud-ak", nullptr, L"cloud-ak", true, false, L"", false},
    {L"byteplus-ark", L"BytePlus ModelArk", L"cloud-ak", nullptr, L"cloud-ak", true, false, L"", false},
    {L"aliyun-bss", L"阿里云账户余额", L"cloud-ak", nullptr, L"cloud-ak", true, false, L"", false},

    // 自定义脚本来源（当前未实现原生采样器）
    {L"custom", L"自定义 JavaScript", L"custom", nullptr, L"script", true, false, L"", false},
}};

inline const SourceTypeInfo* findProvider(std::wstring_view id) noexcept {
    for (const auto& item : kRegistry) {
        if (id == item.id) {
            return &item;
        }
    }
    return nullptr;
}

inline bool isValidAuthKind(std::wstring_view authKind) noexcept {
    return authKind == L"none" || authKind == L"token" || authKind == L"browser" ||
           authKind == L"cloud-ak" || authKind == L"script";
}

struct ProfileInput {
    std::wstring id;
    std::wstring provider;
    std::wstring site;
    std::wstring name;
};

struct ValidationResult {
    bool ok = false;
    std::wstring error;
};

/// 校验外部来源添加请求（对应 AiQuotaMonitor::validateProfile）。
/// 明确拒绝本机开关来源（supportsLocalToggle == true）与未实现原生采样器的来源（samplerImplemented == false）。
inline ValidationResult validateProfileInput(const ProfileInput& profile) {
    if (profile.id.size() != 32 ||
        !std::ranges::all_of(profile.id, [](wchar_t c) {
            return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f');
        })) {
        return {false, L"来源 ID 格式无效"};
    }
    const auto* info = findProvider(profile.provider);
    if (!info) {
        return {false, L"不支持的来源类型"};
    }
    if (info->supportsLocalToggle) {
        return {false, L"该来源为内置本机检测，请直接开启本机开关"};
    }
    if (!info->samplerImplemented) {
        return {false, L"该来源暂未完成原生转译，暂不支持添加"};
    }
    if (profile.name.size() > 50) {
        return {false, L"来源名称过长"};
    }
    if (std::wstring_view(info->mode) == L"relay") {
        if (profile.site.empty() ||
            (!profile.site.starts_with(L"https://") && !profile.site.starts_with(L"http://"))) {
            return {false, L"中转站地址必须以 http:// 或 https:// 开头"};
        }
    }
    return {true, L""};
}

enum class ExternalSampleAction {
    RunSampler,
    UnsupportedProvider,
    UseLocalToggle,
    NotImplemented,
    MissingCredential,
};

struct ExternalSampleDecision {
    ExternalSampleAction action;
    const wchar_t* status;
};

/// 根据目录能力与 DPAPI 凭据状态决定外部来源采样前置行为（绝不伪造已连接或假百分比）。
inline ExternalSampleDecision decideExternalSample(std::wstring_view provider, bool hasValidCredential) noexcept {
    const auto* info = findProvider(provider);
    if (!info) {
        return {ExternalSampleAction::UnsupportedProvider, L"不支持的来源类型"};
    }
    if (info->supportsLocalToggle) {
        return {ExternalSampleAction::UseLocalToggle, L"已迁移至本机开关"};
    }
    if (!info->samplerImplemented) {
        return {ExternalSampleAction::NotImplemented, L"待原生转译"};
    }
    if (info->requiresDpapi && !hasValidCredential) {
        return {ExternalSampleAction::MissingCredential, L"未配置凭据或需重新登录"};
    }
    return {ExternalSampleAction::RunSampler, L"等待检测"};
}

} // namespace island::ai_quota
