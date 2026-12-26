#pragma once

// 纯 C++23 通知核心逻辑（零 Win32/WinRT 依赖，供 Linux ASan/UBSan 单测与 Windows 运行时共用）：
// 1. 验证码提取与合法性判定、实时通知横幅出队字段映射（严禁将真实验证码覆写为时间戳）；
// 2. Windows 注册表按应用通知开关路径安全构造与 Enabled 值判定；
// 3. 静音/忽略应用列表（NotificationBlockedApps）规范化、大小写无关去重与容量上限守卫。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace island::notification_core {

inline constexpr size_t kMaxBlockedApps = 256;
inline constexpr size_t kMaxAppIdChars = 300;

[[nodiscard]] inline bool isVerificationCodeValue(std::wstring_view value) noexcept {
    if (value.size() < 4 || value.size() > 8) {
        return false;
    }
    for (wchar_t ch : value) {
        if (ch < L'0' || ch > L'9') {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool containsAsciiIgnoreCase(
    std::wstring_view haystack,
    std::wstring_view needleLower) noexcept {
    if (needleLower.empty() || needleLower.size() > haystack.size()) {
        return false;
    }
    using UnsignedWChar = std::make_unsigned_t<wchar_t>;
    const size_t limit = haystack.size() - needleLower.size();
    for (size_t i = 0; i <= limit; ++i) {
        bool matched = true;
        for (size_t j = 0; j < needleLower.size(); ++j) {
            uint32_t ch = static_cast<uint32_t>(static_cast<UnsignedWChar>(haystack[i + j]));
            if (ch >= L'A' && ch <= L'Z') {
                ch = ch - L'A' + L'a';
            }
            if (ch != static_cast<uint32_t>(static_cast<UnsignedWChar>(needleLower[j]))) {
                matched = false;
                break;
            }
        }
        if (matched) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline std::wstring extractVerificationCodeCore(std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    const bool hasHint =
        text.find(L"验证码") != std::wstring_view::npos ||
        text.find(L"校验码") != std::wstring_view::npos ||
        text.find(L"动态码") != std::wstring_view::npos ||
        text.find(L"确认码") != std::wstring_view::npos ||
        containsAsciiIgnoreCase(text, L"code") ||
        containsAsciiIgnoreCase(text, L"otp") ||
        containsAsciiIgnoreCase(text, L"pin");
    if (!hasHint) {
        return {};
    }
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] >= L'0' && text[i] <= L'9') {
            const size_t start = i;
            while (i < text.size() && text[i] >= L'0' && text[i] <= L'9') {
                ++i;
            }
            const size_t len = i - start;
            if (len >= 4 && len <= 8) {
                return std::wstring(text.substr(start, len));
            }
        } else {
            ++i;
        }
    }
    return {};
}

// 实时通知横幅出队字段映射：
// - 若入队时已携带真实验证码（4-8 位纯数字），严格保留该验证码，绝不覆写为时钟文本；
// - 否则回填当前时钟文本（fallbackClock）。
[[nodiscard]] inline std::wstring resolveDequeuedNoticeValue(
    std::wstring_view queuedValue,
    std::wstring_view fallbackClock) {
    if (isVerificationCodeValue(queuedValue)) {
        return std::wstring(queuedValue);
    }
    return std::wstring(fallbackClock);
}

// 收件箱条目验证码解析：优先保留已提取并落盘的真实验证码，缺失时从标题与正文重新提取。
// 严禁伪造假验证码：两者均无有效验证码时返回空字符串。
[[nodiscard]] inline std::wstring resolveInboxVerificationCode(
    std::wstring_view storedCode,
    std::wstring_view title,
    std::wstring_view body) {
    if (isVerificationCodeValue(storedCode)) {
        return std::wstring(storedCode);
    }
    std::wstring combined;
    combined.reserve(title.size() + 1 + body.size());
    combined.append(title);
    combined.push_back(L' ');
    combined.append(body);
    return extractVerificationCodeCore(combined);
}

// 构造 HKCU\Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\<AppId> 子键路径。
// 严格拦截空值、超长值、路径分隔符（\ 或 /）、控制字符及 "." / ".."，防止注册表路径穿越。
[[nodiscard]] inline std::optional<std::wstring> buildWindowsAppNotificationRegSubkey(
    std::wstring_view appId) {
    if (appId.empty() || appId.size() > kMaxAppIdChars) {
        return std::nullopt;
    }
    if (appId == L"." || appId == L"..") {
        return std::nullopt;
    }
    using UnsignedWChar = std::make_unsigned_t<wchar_t>;
    for (wchar_t ch : appId) {
        const uint32_t u = static_cast<uint32_t>(static_cast<UnsignedWChar>(ch));
        if (u < 0x20u || u == 0x7Fu || ch == L'\\' || ch == L'/') {
            return std::nullopt;
        }
    }
    std::wstring subkey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings\\";
    subkey.append(appId);
    return subkey;
}

// Windows 注册表按应用通知开关判定：
// - 键或 Enabled 值不存在（std::nullopt）：Windows 默认开启 -> 放行；
// - Enabled == 0：用户在系统设置中显式关闭该应用通知 -> 拦截；
// - Enabled != 0：用户显式开启 -> 放行。
[[nodiscard]] inline bool shouldAllowByWindowsRegistry(std::optional<uint32_t> enabledDword) noexcept {
    return !enabledDword.has_value() || *enabledDword != 0u;
}

[[nodiscard]] inline bool equalsIgnoreCaseAscii(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    using UnsignedWChar = std::make_unsigned_t<wchar_t>;
    for (size_t i = 0; i < a.size(); ++i) {
        uint32_t ca = static_cast<uint32_t>(static_cast<UnsignedWChar>(a[i]));
        uint32_t cb = static_cast<uint32_t>(static_cast<UnsignedWChar>(b[i]));
        if (ca >= L'A' && ca <= L'Z') ca = ca - L'A' + L'a';
        if (cb >= L'A' && cb <= L'Z') cb = cb - L'A' + L'a';
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

enum class MuteAppStatus : uint8_t {
    Added = 0,
    AlreadyMuted = 1,
    InvalidAppId = 2,
    LimitReached = 3,
};

[[nodiscard]] inline std::optional<std::wstring> normalizeMuteAppId(std::wstring_view raw) {
    size_t start = 0;
    while (start < raw.size() && (raw[start] == L' ' || raw[start] == L'\t' || raw[start] == L'\r' || raw[start] == L'\n')) {
        ++start;
    }
    size_t end = raw.size();
    while (end > start && (raw[end - 1] == L' ' || raw[end - 1] == L'\t' || raw[end - 1] == L'\r' || raw[end - 1] == L'\n')) {
        --end;
    }
    std::wstring_view trimmed = raw.substr(start, end - start);
    if (trimmed.empty() || trimmed.size() > kMaxAppIdChars) {
        return std::nullopt;
    }
    using UnsignedWChar = std::make_unsigned_t<wchar_t>;
    for (wchar_t ch : trimmed) {
        const uint32_t u = static_cast<uint32_t>(static_cast<UnsignedWChar>(ch));
        if (u < 0x20u || u == 0x7Fu) {
            return std::nullopt;
        }
    }
    return std::wstring(trimmed);
}

// 向静音/忽略应用列表追加应用标识（大小写无关去重 + 上限守卫）。
[[nodiscard]] inline MuteAppStatus addMutedAppId(
    std::vector<std::wstring>& blockedApps,
    std::wstring_view rawAppId,
    std::wstring* canonicalOut = nullptr,
    size_t maxEntries = kMaxBlockedApps) {
    auto normalized = normalizeMuteAppId(rawAppId);
    if (!normalized) {
        return MuteAppStatus::InvalidAppId;
    }
    if (canonicalOut) {
        *canonicalOut = *normalized;
    }
    for (const auto& existing : blockedApps) {
        if (equalsIgnoreCaseAscii(existing, *normalized)) {
            return MuteAppStatus::AlreadyMuted;
        }
    }
    if (blockedApps.size() >= maxEntries) {
        return MuteAppStatus::LimitReached;
    }
    blockedApps.push_back(std::move(*normalized));
    return MuteAppStatus::Added;
}

}  // namespace island::notification_core
