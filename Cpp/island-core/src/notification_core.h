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

[[nodiscard]] inline bool isAsciiDigit(wchar_t ch) noexcept {
    return ch >= L'0' && ch <= L'9';
}

[[nodiscard]] inline bool isAsciiAlphaNum(wchar_t ch) noexcept {
    return (ch >= L'0' && ch <= L'9') ||
           (ch >= L'A' && ch <= L'Z') ||
           (ch >= L'a' && ch <= L'z');
}

[[nodiscard]] inline uint32_t toLowerAsciiCode(wchar_t ch) noexcept {
    using UnsignedWChar = std::make_unsigned_t<wchar_t>;
    uint32_t u = static_cast<uint32_t>(static_cast<UnsignedWChar>(ch));
    if (u >= L'A' && u <= L'Z') {
        u = u - L'A' + L'a';
    }
    return u;
}

[[nodiscard]] inline bool matchesAsciiWordAt(
    std::wstring_view haystack,
    size_t pos,
    std::wstring_view needleLower) noexcept {
    if (needleLower.empty() || pos + needleLower.size() > haystack.size()) {
        return false;
    }
    if (pos > 0 && isAsciiAlphaNum(haystack[pos - 1])) {
        return false;
    }
    const size_t end = pos + needleLower.size();
    if (end < haystack.size() && isAsciiAlphaNum(haystack[end])) {
        return false;
    }
    using UnsignedWChar = std::make_unsigned_t<wchar_t>;
    for (size_t j = 0; j < needleLower.size(); ++j) {
        if (toLowerAsciiCode(haystack[pos + j]) !=
            static_cast<uint32_t>(static_cast<UnsignedWChar>(needleLower[j]))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool containsAsciiWordIgnoreCase(
    std::wstring_view haystack,
    std::wstring_view needleLower) noexcept {
    if (needleLower.empty() || needleLower.size() > haystack.size()) {
        return false;
    }
    const size_t limit = haystack.size() - needleLower.size();
    for (size_t i = 0; i <= limit; ++i) {
        if (matchesAsciiWordAt(haystack, i, needleLower)) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline bool endsWithAsciiWordIgnoreCase(
    std::wstring_view prefix,
    std::wstring_view wordLower) noexcept {
    if (wordLower.empty() || prefix.size() < wordLower.size()) {
        return false;
    }
    const size_t pos = prefix.size() - wordLower.size();
    if (pos > 0 && isAsciiAlphaNum(prefix[pos - 1])) {
        return false;
    }
    using UnsignedWChar = std::make_unsigned_t<wchar_t>;
    for (size_t j = 0; j < wordLower.size(); ++j) {
        if (toLowerAsciiCode(prefix[pos + j]) !=
            static_cast<uint32_t>(static_cast<UnsignedWChar>(wordLower[j]))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool isExcludedNonOtpDigitRun(
    std::wstring_view text,
    size_t start,
    size_t end) noexcept {
    // 1. 排除紧贴日期/小数/版本号/连字符号码（如 2026-12-26、2026/12/26、1280.00、400-8888、010-12345678）
    if (end < text.size()) {
        const wchar_t next = text[end];
        if (next == L'年' || next == L'元' || next == L'块' || next == L'%' ||
            next == L'点' || next == L'分' || next == L'秒') {
            return true;
        }
        if ((next == L'-' || next == L'/' || next == L'.') &&
            end + 1 < text.size() && isAsciiDigit(text[end + 1])) {
            return true;
        }
    }
    if (start > 0) {
        const wchar_t prev = text[start - 1];
        if (prev == L'¥' || prev == L'￥' || prev == L'$' || prev == L'€' || prev == L'£') {
            return true;
        }
        if ((prev == L'-' || prev == L'/' || prev == L'.') &&
            start >= 2 && isAsciiDigit(text[start - 2])) {
            return true;
        }
    }

    // 2. 排除前缀明确指向银行卡尾号、客服/热线/通道号、订单号等非验证码上下文的数字
    size_t pEnd = start;
    while (pEnd > 0) {
        const wchar_t ch = text[pEnd - 1];
        if (ch == L' ' || ch == L'\t' || ch == L':' || ch == L'：' ||
            ch == L'*' || ch == L'#' || ch == L'(' || ch == L'（' ||
            ch == L'[' || ch == L'【' || ch == L'为' || ch == L'是') {
            --pEnd;
        } else {
            break;
        }
    }
    const std::wstring_view prefix = text.substr(0, pEnd);
    static constexpr std::wstring_view kZhNegativePrefixes[] = {
        L"尾号", L"卡号", L"账号", L"账户", L"银行卡", L"储蓄卡", L"信用卡",
        L"客服热线", L"客服电话", L"服务热线", L"客服", L"热线", L"致电", L"拨打",
        L"电话", L"详询", L"咨询", L"通道号", L"通道", L"短信号", L"接入号",
        L"端口号", L"分机号", L"专线", L"服务号", L"工号", L"订单号", L"运单号",
        L"单号", L"流水号", L"商户号", L"编号",
    };
    for (std::wstring_view neg : kZhNegativePrefixes) {
        if (prefix.ends_with(neg)) {
            return true;
        }
    }
    static constexpr std::wstring_view kEnNegativePrefixes[] = {
        L"ending in", L"card ending", L"card", L"account", L"acct",
        L"hotline", L"support", L"call", L"tel", L"phone", L"order", L"no.",
    };
    for (std::wstring_view neg : kEnNegativePrefixes) {
        if (endsWithAsciiWordIgnoreCase(prefix, neg)) {
            return true;
        }
    }

    // 3. 排除后缀明确为年份/货币/热线词的数字
    size_t sStart = end;
    while (sStart < text.size() && (text[sStart] == L' ' || text[sStart] == L'\t')) {
        ++sStart;
    }
    const std::wstring_view suffix = text.substr(sStart);
    if (suffix.starts_with(L"年") || suffix.starts_with(L"元") ||
        suffix.starts_with(L"客服") || suffix.starts_with(L"热线") ||
        suffix.starts_with(L"RMB") || suffix.starts_with(L"CNY") ||
        suffix.starts_with(L"USD")) {
        return true;
    }
    return false;
}

[[nodiscard]] inline bool hasSentenceBreakBetween(
    std::wstring_view text,
    size_t from,
    size_t to) noexcept {
    if (from >= to || to > text.size()) {
        return false;
    }
    for (size_t i = from; i < to; ++i) {
        const wchar_t ch = text[i];
        if (ch == L'。' || ch == L'！' || ch == L'!' || ch == L'？' || ch == L'?' ||
            ch == L'\n' || ch == L'\r' || ch == L';' || ch == L'；') {
            return true;
        }
        if (ch == L'.' && (i + 1 >= to || text[i + 1] == L' ' || text[i + 1] == L'\t')) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline std::wstring extractVerificationCodeCore(std::wstring_view text) {
    if (text.empty()) {
        return {};
    }

    struct Span {
        size_t start = 0;
        size_t end = 0;
    };

    // 1. 收集所有验证码提示词位置（中文精确子串 + 英文严格 ASCII 词边界）
    std::vector<Span> hints;
    static constexpr std::wstring_view kZhHints[] = {
        L"验证码", L"校验码", L"动态码", L"确认码", L"动态口令",
        L"安全码", L"短信码", L"随机码", L"认证码", L"激活码",
    };
    for (std::wstring_view kw : kZhHints) {
        size_t pos = 0;
        while ((pos = text.find(kw, pos)) != std::wstring_view::npos) {
            hints.push_back({pos, pos + kw.size()});
            pos += kw.size();
        }
    }
    static constexpr std::wstring_view kEnHints[] = {
        L"passcode", L"code", L"otp", L"pin",
    };
    for (std::wstring_view kw : kEnHints) {
        if (kw.size() > text.size()) continue;
        const size_t limit = text.size() - kw.size();
        for (size_t i = 0; i <= limit; ++i) {
            if (matchesAsciiWordAt(text, i, kw)) {
                hints.push_back({i, i + kw.size()});
            }
        }
    }
    if (hints.empty()) {
        return {};
    }

    // 2. 扫描全部 4-8 位纯数字候选，排除年份/日期/银行卡尾号/金额/客服通道号，按提示词邻近度择优
    bool found = false;
    int bestTier = 99;
    size_t bestDist = static_cast<size_t>(-1);
    Span bestSpan{};

    size_t i = 0;
    while (i < text.size()) {
        if (isAsciiDigit(text[i])) {
            const size_t start = i;
            while (i < text.size() && isAsciiDigit(text[i])) {
                ++i;
            }
            const size_t end = i;
            const size_t len = end - start;
            if (len < 4 || len > 8) {
                continue;
            }
            if (isExcludedNonOtpDigitRun(text, start, end)) {
                continue;
            }

            for (const auto& h : hints) {
                int tier = 99;
                size_t dist = 0;
                if (start >= h.end) {
                    dist = start - h.end;
                    const bool crossSentence = hasSentenceBreakBetween(text, h.end, start);
                    tier = crossSentence ? 2 : 0;
                } else if (end <= h.start) {
                    dist = h.start - end;
                    const bool crossSentence = hasSentenceBreakBetween(text, end, h.start);
                    tier = crossSentence ? 3 : 1;
                } else {
                    continue;
                }

                if (!found || tier < bestTier || (tier == bestTier && dist < bestDist)) {
                    found = true;
                    bestTier = tier;
                    bestDist = dist;
                    bestSpan = {start, end};
                }
            }
        } else {
            ++i;
        }
    }

    if (!found) {
        return {};
    }
    return std::wstring(text.substr(bestSpan.start, bestSpan.end - bestSpan.start));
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

inline constexpr uint32_t kOtpClipboardMaxAttempts = 5;
inline constexpr uint32_t kOtpClipboardBaseBackoffMs = 15;

struct ClipboardRetryResult {
    bool succeeded = false;
    uint32_t attempts = 0;
    uint32_t totalBackoffMs = 0;
};

// 对剪贴板写入执行有限次短暂退避重试，避免被其他进程瞬时占用时直接失败。
template <typename AttemptFn, typename SleepFn>
[[nodiscard]] inline ClipboardRetryResult tryClipboardOperationWithRetry(
    AttemptFn&& attempt,
    SleepFn&& sleepMs,
    uint32_t maxAttempts = kOtpClipboardMaxAttempts,
    uint32_t baseBackoffMs = kOtpClipboardBaseBackoffMs) {
    ClipboardRetryResult result{};
    const uint32_t limit = maxAttempts == 0 ? 1u : maxAttempts;
    for (uint32_t i = 0; i < limit; ++i) {
        ++result.attempts;
        if (attempt()) {
            result.succeeded = true;
            return result;
        }
        if (i + 1 < limit && baseBackoffMs > 0) {
            const uint32_t waitMs = baseBackoffMs * (i + 1);
            sleepMs(waitMs);
            result.totalBackoffMs += waitMs;
        }
    }
    return result;
}

enum class NoticePrimaryActionKind : uint8_t {
    None = 0,
    CopyOtp = 1,
    OpenVolume = 2,
    ActivateApp = 3,
};

struct NoticeActivationPlan {
    NoticePrimaryActionKind action = NoticePrimaryActionKind::None;
    bool shouldDismissNotice = true;
    bool shouldOpenSourceApp = false;
    bool shouldShowFeedback = false;
    std::wstring feedbackTitle;
    std::wstring feedbackDetail;
};

// 通知主区域点击 / UIA 激活决策（纯 C++23）：
// - 验证码分支严格与普通通知隔离：剪贴板复制失败时绝不穿透拉起来源应用，
//   且绝不调用 dismissNotice 误删 Windows 系统通知，而是给出明确的中文失败反馈；
// - 移动磁盘主动作交由后端 usbOpen 处理关闭或失败反馈，不盲目先发 dismissNotice。
[[nodiscard]] inline NoticeActivationPlan resolveNoticePrimaryActivation(
    bool isOtp,
    bool isTestPipe,
    bool canOpenVolume,
    bool canOpenApp,
    bool otpCopySucceeded) {
    NoticeActivationPlan plan{};
    if (isOtp) {
        plan.action = NoticePrimaryActionKind::CopyOtp;
        plan.shouldOpenSourceApp = false;
        if (isTestPipe || otpCopySucceeded) {
            plan.shouldDismissNotice = true;
            plan.shouldShowFeedback = false;
        } else {
            plan.shouldDismissNotice = false;
            plan.shouldShowFeedback = true;
            plan.feedbackTitle = L"验证码复制失败";
            plan.feedbackDetail = L"剪贴板正被其他程序占用，已保留通知，请稍后重试";
        }
        return plan;
    }
    if (canOpenVolume) {
        plan.action = NoticePrimaryActionKind::OpenVolume;
        plan.shouldDismissNotice = false;
        plan.shouldOpenSourceApp = false;
        return plan;
    }
    if (canOpenApp) {
        plan.action = NoticePrimaryActionKind::ActivateApp;
        plan.shouldDismissNotice = true;
        plan.shouldOpenSourceApp = true;
        return plan;
    }
    plan.action = NoticePrimaryActionKind::None;
    plan.shouldDismissNotice = true;
    plan.shouldOpenSourceApp = false;
    return plan;
}

}  // namespace island::notification_core
