#pragma once

#include "ai_relay_security.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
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

/// 全部 44 个 AI 额度来源目录（严格按 C++ 原生已实现采样器如实标注能力）。
inline constexpr std::array<SourceTypeInfo, 44> kRegistry = {{
    // 7 个本机原生检测来源（通过 AiQuotaMonitor.<localSettingKey> 开关控制，无需 DPAPI）
    {L"codex", L"Codex", L"local", L"codex", L"none", false, true, L"codex", true},
    {L"claude", L"Claude", L"local", L"claude", L"none", false, true, L"claude", true},
    {L"antigravity", L"Antigravity", L"local", L"antigravity", L"none", false, true, L"antigravity", true},
    {L"cursor", L"Cursor", L"local", L"cursor", L"none", false, true, L"cursor", true},
    {L"gemini", L"Gemini CLI", L"local", L"gemini", L"none", false, true, L"gemini", true},
    {L"copilot", L"GitHub Copilot", L"local", nullptr, L"none", false, true, L"copilot", true},
    {L"local-bridge", L"本机聚合服务", L"local", nullptr, L"none", false, true, L"localBridge", true},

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

    // 官方 API Key 来源（deepseek / kimi-platform / openrouter / glm-cn / glm-global 已实现原生 WinHTTP 采样器）
    {L"glm-cn", L"智谱 GLM", L"key", nullptr, L"token", true, false, L"", true},
    {L"glm-global", L"Z.ai GLM", L"key", nullptr, L"token", true, false, L"", true},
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
    bool hasPlaintextCredentialField = false;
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
    if (profile.hasPlaintextCredentialField) {
        return {false, L"禁止明文传递或保存凭据，请使用 Windows DPAPI 安全存储"};
    }
    if (profile.name.size() > 50) {
        return {false, L"来源名称过长"};
    }
    if (std::wstring_view(info->mode) == L"relay") {
        const auto urlRes = validateRelayUrl(profile.site);
        if (!urlRes.ok) {
            return {false, urlRes.error};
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

/// 严格白名单校验 AI 额度来源 ID（用于 aiQuotaSourceRemove / DPAPI 路径拼接与删除）：
/// - 长度必须在 1..64 之间；
/// - 仅允许 ASCII 字母、数字、'-'、'_'（严禁 '.'、'..'、'/'、'\\'、':'、空白、控制字符）；
/// - 拒绝 Windows 保留设备名（CON/PRN/AUX/NUL/COM1..9/LPT1..9，忽略大小写）。
inline bool isValidQuotaSourceId(std::wstring_view id) noexcept {
    if (id.empty() || id.size() > 64) {
        return false;
    }
    for (wchar_t ch : id) {
        const bool ok = (ch >= L'0' && ch <= L'9') ||
                        (ch >= L'a' && ch <= L'z') ||
                        (ch >= L'A' && ch <= L'Z') ||
                        ch == L'-' || ch == L'_';
        if (!ok) {
            return false;
        }
    }
    // 拒绝 Windows 保留设备名
    std::wstring upper;
    upper.reserve(id.size());
    for (wchar_t ch : id) {
        upper.push_back((ch >= L'a' && ch <= L'z') ? static_cast<wchar_t>(ch - L'a' + L'A') : ch);
    }
    if (upper == L"CON" || upper == L"PRN" || upper == L"AUX" || upper == L"NUL") {
        return false;
    }
    if (upper.size() == 4 &&
        (upper.starts_with(L"COM") || upper.starts_with(L"LPT")) &&
        upper[3] >= L'1' && upper[3] <= L'9') {
        return false;
    }
    return true;
}

/// 解析并校验 AI 额度来源对应的 DPAPI 凭证文件路径：
/// - 严格校验 sourceId 白名单；
/// - 规范化路径后强制断言目标文件父目录精确等于 dataDir/ai-quota，文件名精确为 <sourceId>.dpapi；
/// - 拒绝 ai-quota 目录或目标文件为符号链接/重解析点；
/// - 若目录存在，进一步执行 weakly_canonical 边界校验，杜绝任何路径穿越或符号链接逃逸。
inline bool resolveSafeQuotaDpapiPath(const std::filesystem::path& dataDir,
                                      std::wstring_view sourceId,
                                      std::filesystem::path& outPath,
                                      std::wstring* errorOut = nullptr) {
    outPath.clear();
    if (dataDir.empty()) {
        if (errorOut) *errorOut = L"数据目录为空";
        return false;
    }
    if (!isValidQuotaSourceId(sourceId)) {
        if (errorOut) *errorOut = L"来源 ID 格式无效";
        return false;
    }

    const std::wstring expectedFileName = std::wstring(sourceId) + L".dpapi";
    const std::filesystem::path baseDir = (dataDir / L"ai-quota").lexically_normal();
    const std::filesystem::path candidate = (baseDir / expectedFileName).lexically_normal();

    if (candidate.filename().wstring() != expectedFileName ||
        candidate.extension().wstring() != L".dpapi" ||
        candidate.parent_path() != baseDir) {
        if (errorOut) *errorOut = L"目标凭证路径越界";
        return false;
    }

    std::error_code ec;
    const auto baseStatus = std::filesystem::symlink_status(baseDir, ec);
    if (!ec && std::filesystem::is_symlink(baseStatus)) {
        if (errorOut) *errorOut = L"ai-quota 目录不允许为符号链接";
        return false;
    }

    ec.clear();
    const auto fileStatus = std::filesystem::symlink_status(candidate, ec);
    if (!ec && std::filesystem::is_symlink(fileStatus)) {
        if (errorOut) *errorOut = L"目标 DPAPI 凭证不允许为符号链接";
        return false;
    }

    // 规范化边界复核（防父目录符号链接逃逸）
    ec.clear();
    const auto canonBase = std::filesystem::weakly_canonical(baseDir, ec);
    if (!ec) {
        std::error_code ec2;
        const auto canonTarget = std::filesystem::weakly_canonical(candidate, ec2);
        if (ec2 || canonTarget.parent_path() != canonBase ||
            canonTarget.filename().wstring() != expectedFileName) {
            if (errorOut) *errorOut = L"规范化后的目标路径超出 ai-quota 边界";
            return false;
        }
    }

    outPath = candidate;
    return true;
}

/// 安全删除 AI 额度来源对应的 DPAPI 凭证文件：
/// 严格限制在 dataDir/ai-quota/<valid-sourceId>.dpapi，拒绝删除目录外文件或符号链接。
/// 返回 true 表示校验通过（目标已删除或本就不存在）；返回 false 表示校验拦截或删除失败。
inline bool removeQuotaDpapiFileSafe(const std::filesystem::path& dataDir,
                                     std::wstring_view sourceId,
                                     std::wstring* errorOut = nullptr) {
    std::filesystem::path safePath;
    if (!resolveSafeQuotaDpapiPath(dataDir, sourceId, safePath, errorOut)) {
        return false;
    }
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(safePath, ec);
    if (ec || st.type() == std::filesystem::file_type::not_found) {
        return true;
    }
    if (st.type() != std::filesystem::file_type::regular) {
        if (errorOut) *errorOut = L"目标路径不是常规 DPAPI 文件";
        return false;
    }
    ec.clear();
    std::filesystem::remove(safePath, ec);
    if (ec) {
        if (errorOut) *errorOut = L"删除 DPAPI 文件失败";
        return false;
    }
    return true;
}

inline bool containsWideAsciiIgnoreCase(std::wstring_view haystack, std::wstring_view needle) noexcept {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    auto toLowerAscii = [](wchar_t ch) noexcept -> wchar_t {
        return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
    };
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool ok = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (toLowerAscii(haystack[i + j]) != toLowerAscii(needle[j])) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

/// 判断 Antigravity 额度分组/模型是否属于 Gemini 系列。
inline bool isAntigravityGeminiBucket(std::wstring_view groupName, std::wstring_view bucketId) noexcept {
    return containsWideAsciiIgnoreCase(groupName, L"gemini") ||
           containsWideAsciiIgnoreCase(bucketId, L"gemini");
}

/// 判断 Antigravity 额度分组/模型是否属于 Claude / GPT 第三方模型池。
inline bool isAntigravityClaudeOrGptBucket(std::wstring_view groupName, std::wstring_view bucketId) noexcept {
    return containsWideAsciiIgnoreCase(groupName, L"claude") ||
           containsWideAsciiIgnoreCase(bucketId, L"claude") ||
           containsWideAsciiIgnoreCase(groupName, L"gpt") ||
           containsWideAsciiIgnoreCase(bucketId, L"gpt") ||
           containsWideAsciiIgnoreCase(groupName, L"openai") ||
           containsWideAsciiIgnoreCase(bucketId, L"openai") ||
           containsWideAsciiIgnoreCase(groupName, L"anthropic") ||
           containsWideAsciiIgnoreCase(bucketId, L"anthropic");
}

/// Antigravity 汇总策略：周额度仅统计 Gemini 分组，忽略 Claude / GPT 模型池；
/// 5 小时额度优先采用 Gemini 分组，避免第三方模型池拉低主摘要与卫星环。
struct AntigravitySummaryAccumulator {
    double geminiFiveHour = -1.0;
    double fallbackFiveHour = -1.0;
    double geminiWeekly = -1.0;
    double unnamedWeekly = -1.0;

    void observe(std::wstring_view groupName, std::wstring_view bucketId, std::uint64_t windowMinutes, double leftPct) noexcept {
        if (leftPct < 0.0 || leftPct > 100.0) return;
        const bool isGemini = isAntigravityGeminiBucket(groupName, bucketId);
        const bool isExcluded = isAntigravityClaudeOrGptBucket(groupName, bucketId);
        if (windowMinutes == 300u) {
            if (isGemini) {
                if (geminiFiveHour < 0.0 || leftPct < geminiFiveHour) geminiFiveHour = leftPct;
            } else if (!isExcluded) {
                if (fallbackFiveHour < 0.0 || leftPct < fallbackFiveHour) fallbackFiveHour = leftPct;
            }
        } else if (windowMinutes == 10080u) {
            if (isGemini) {
                if (geminiWeekly < 0.0 || leftPct < geminiWeekly) geminiWeekly = leftPct;
            } else if (groupName.empty() && !isExcluded) {
                if (unnamedWeekly < 0.0 || leftPct < unnamedWeekly) unnamedWeekly = leftPct;
            }
        }
    }

    double resolvedFiveHour() const noexcept {
        return geminiFiveHour >= 0.0 ? geminiFiveHour : fallbackFiveHour;
    }

    double resolvedWeekly() const noexcept {
        return geminiWeekly >= 0.0 ? geminiWeekly : unnamedWeekly;
    }
};

} // namespace island::ai_quota
