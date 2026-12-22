#pragma once

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace island::im::wechat4 {

inline std::wstring trimWs(std::wstring_view sv) {
    size_t a = 0;
    while (a < sv.size() && (sv[a] == L' ' || sv[a] == L'\t' || sv[a] == L'\r' || sv[a] == L'\n')) {
        ++a;
    }
    size_t b = sv.size();
    while (b > a && (sv[b - 1] == L' ' || sv[b - 1] == L'\t' || sv[b - 1] == L'\r' || sv[b - 1] == L'\n')) {
        --b;
    }
    return std::wstring(sv.substr(a, b - a));
}

inline std::wstring toLowerAsciiAndWide(std::wstring_view sv) {
    std::wstring out;
    out.reserve(sv.size());
    for (wchar_t ch : sv) {
        if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            out.push_back(static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch))));
        }
    }
    return out;
}

inline bool isAsciiWordChar(wchar_t ch) noexcept {
    return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9') || ch == L'_';
}

inline bool containsAsciiTokenWithBoundary(std::wstring_view lowerText, std::wstring_view lowerToken) noexcept {
    if (lowerToken.empty() || lowerText.size() < lowerToken.size()) {
        return false;
    }
    size_t pos = 0;
    while ((pos = lowerText.find(lowerToken, pos)) != std::wstring_view::npos) {
        const bool leftOk = (pos == 0) || !isAsciiWordChar(lowerText[pos - 1]);
        const size_t end = pos + lowerToken.size();
        const bool rightOk = (end == lowerText.size()) || !isAsciiWordChar(lowerText[end]);
        if (leftOk && rightOk) {
            return true;
        }
        pos += 1;
    }
    return false;
}

inline bool containsPersonalAtMeChinese(std::wstring_view text) noexcept {
    if (text.find(L"有人@我") != std::wstring_view::npos || text.find(L"有人@你") != std::wstring_view::npos) {
        return true;
    }
    size_t pos = 0;
    while ((pos = text.find(L"@我", pos)) != std::wstring_view::npos) {
        const size_t next = pos + 2;
        if (next == text.size()) {
            return true;
        }
        const wchar_t ch = text[next];
        // 避免将 "@我们" 误判为 "@我"
        if (ch != L'们' && !isAsciiWordChar(ch)) {
            return true;
        }
        pos += 2;
    }
    return false;
}

inline bool isMutedMarkerLine(std::wstring_view line) {
    const std::wstring trimmed = trimWs(line);
    if (trimmed.empty()) {
        return false;
    }
    const std::wstring low = toLowerAsciiAndWide(trimmed);
    return low == L"消息免打扰" || low == L"免打扰" || low == L"已静音" || low == L"静音" ||
           low == L"[消息免打扰]" || low == L"[免打扰]" || low == L"[静音]" || low == L"muted" ||
           low == L"[muted]" || low == L"do not disturb" || low == L"[do not disturb]" || low == L"dnd" ||
           low == L"notifications muted" || low == L"mute notifications";
}

inline bool isPersonalMentionLine(std::wstring_view line) {
    const std::wstring trimmed = trimWs(line);
    if (trimmed.empty()) {
        return false;
    }
    const std::wstring low = toLowerAsciiAndWide(trimmed);
    return low == L"有人@我" || low == L"@我" || low == L"[有人@我]" || low == L"有人@你" ||
           low == L"[有人@你]" || low == L"mentioned you" || low == L"[mentioned you]" ||
           low == L"you were mentioned" || low == L"@you" || low == L"[@you]";
}

inline bool isAllMentionLine(std::wstring_view line) {
    const std::wstring trimmed = trimWs(line);
    if (trimmed.empty()) {
        return false;
    }
    const std::wstring low = toLowerAsciiAndWide(trimmed);
    return low == L"@所有人" || low == L"[@所有人]" || low == L"@全体成员" || low == L"[@全体成员]" ||
           low == L"@all" || low == L"[@all]" || low == L"@everyone" || low == L"[@everyone]";
}

inline bool detectPersonalMentionInPreview(std::wstring_view preview) {
    if (preview.empty()) {
        return false;
    }
    if (containsPersonalAtMeChinese(preview)) {
        return true;
    }
    const std::wstring low = toLowerAsciiAndWide(preview);
    return containsAsciiTokenWithBoundary(low, L"mentioned you") ||
           containsAsciiTokenWithBoundary(low, L"@you");
}

inline bool detectAllMentionInPreview(std::wstring_view preview) {
    if (preview.empty()) {
        return false;
    }
    if (preview.find(L"@所有人") != std::wstring_view::npos ||
        preview.find(L"@全体成员") != std::wstring_view::npos) {
        return true;
    }
    const std::wstring low = toLowerAsciiAndWide(preview);
    return containsAsciiTokenWithBoundary(low, L"@all") ||
           containsAsciiTokenWithBoundary(low, L"@everyone");
}

inline std::wstring extractWeChatSessionKey(std::wstring_view autoId, std::wstring_view fallbackTitle) {
    constexpr std::wstring_view kPrefix = L"session_item_";
    if (autoId.starts_with(kPrefix) && autoId.size() > kPrefix.size()) {
        return std::wstring(autoId.substr(kPrefix.size()));
    }
    return trimWs(fallbackTitle);
}

inline bool isFoldedChatSession(std::wstring_view title, std::wstring_view autoId) {
    const std::wstring titleLow = toLowerAsciiAndWide(trimWs(title));
    if (titleLow == L"折叠的聊天" || titleLow == L"折叠群聊" || titleLow == L"折叠置顶聊天" ||
        titleLow == L"folded chats" || titleLow == L"folded chat" || titleLow == L"folded group") {
        return true;
    }
    const std::wstring keyLow = toLowerAsciiAndWide(extractWeChatSessionKey(autoId, L""));
    const std::wstring idLow = toLowerAsciiAndWide(autoId);
    return keyLow.find(L"foldgroup") != std::wstring::npos || idLow.find(L"foldgroup") != std::wstring::npos ||
           keyLow.find(L"folded_chat") != std::wstring::npos || idLow.find(L"folded_chat") != std::wstring::npos;
}

inline bool isOfficialAccountSession(std::wstring_view title, std::wstring_view autoId) {
    const std::wstring keyLow = toLowerAsciiAndWide(extractWeChatSessionKey(autoId, L""));
    if (!keyLow.empty()) {
        if (keyLow.starts_with(L"gh_") ||
            keyLow.find(L"brandsessionholder") != std::wstring::npos ||
            keyLow.find(L"brandservicesessionholder") != std::wstring::npos ||
            keyLow.find(L"notifymessage") != std::wstring::npos ||
            keyLow.find(L"officialaccounts") != std::wstring::npos) {
            return true;
        }
    }

    const std::wstring idLow = toLowerAsciiAndWide(autoId);
    if (!idLow.empty()) {
        if (idLow.starts_with(L"gh_") ||
            idLow.find(L"brandsessionholder") != std::wstring::npos ||
            idLow.find(L"brandservicesessionholder") != std::wstring::npos ||
            idLow.find(L"notifymessage") != std::wstring::npos ||
            idLow.find(L"officialaccounts") != std::wstring::npos) {
            return true;
        }
    }

    const std::wstring trimmedTitle = trimWs(title);
    static constexpr std::wstring_view kOfficialNames[] = {
        L"公众号",
        L"订阅号",
        L"订阅号消息",
        L"服务号",
        L"服务号消息",
        L"服务通知",
        L"微信支付",
        L"微信运动",
        L"微信团队",
        L"腾讯新闻",
    };
    for (auto name : kOfficialNames) {
        if (trimmedTitle == name) {
            return true;
        }
    }
    return false;
}

struct ParsedWeChatSession {
    std::wstring key;
    std::wstring automationId;
    std::wstring title;
    std::wstring sender;
    std::wstring body;
    uint32_t unread = 0;
    bool hasUnread = false;
    bool muted = false;
    bool folded = false;
    bool officialAccount = false;
    bool mention = false;    // 明确的个人提及（@我 / 有人@我 / Mentioned you / @You）
    bool mentionAll = false; // 全体成员提及（@所有人 / @All / @全体成员 / @everyone）
    bool selfSent = false;
    bool isSelected = false;
};

inline std::optional<uint32_t> parseUnreadCount(std::wstring_view line) {
    std::wstring s = trimWs(line);
    const bool bracketed = (s.size() >= 2 && s.front() == L'[' && s.back() == L']');
    if (bracketed) {
        s = trimWs(std::wstring_view(s).substr(1, s.size() - 2));
    }
    auto stripSuffix = [](std::wstring_view v, std::wstring_view suf) -> std::optional<std::wstring_view> {
        if (v.size() >= suf.size() && v.substr(v.size() - suf.size()) == suf) {
            return v.substr(0, v.size() - suf.size());
        }
        return std::nullopt;
    };
    const std::wstring sLow = toLowerAsciiAndWide(s);
    std::wstring_view num = sLow;
    bool hadUnit = false;
    for (auto suf : {L"条未读消息", L"条未读", L"条新消息", L"条", L" unread messages", L" unread message", L" unread"}) {
        if (auto r = stripSuffix(num, suf)) {
            num = *r;
            hadUnit = true;
            break;
        }
    }
    if (!hadUnit && !bracketed) {
        return std::nullopt;
    }
    std::wstring n = trimWs(num);
    if (!n.empty() && n.back() == L'+') {
        n.pop_back();
    }
    if (n.empty() || n.size() > 5) {
        return std::nullopt;
    }
    uint32_t val = 0;
    for (wchar_t ch : n) {
        if (ch < L'0' || ch > L'9') {
            return std::nullopt;
        }
        val = val * 10 + static_cast<uint32_t>(ch - L'0');
    }
    return val;
}

inline bool isWeChatTimestamp(std::wstring_view s) {
    if (s == L"刚刚" || s == L"昨天" || s == L"前天" || s == L"Just now" || s == L"Yesterday") {
        return true;
    }
    if (s.starts_with(L"昨天") || s.starts_with(L"星期")) {
        return true;
    }
    int digits = 0;
    bool hasSep = false;
    for (wchar_t ch : s) {
        if (ch >= L'0' && ch <= L'9') {
            ++digits;
        } else if (ch == L':' || ch == L'/' || ch == L'-' || ch == L' ') {
            hasSep = true;
        } else {
            return false;
        }
    }
    return digits >= 3 && hasSep && s.size() <= 16;
}

inline std::optional<ParsedWeChatSession> parseWeChat4SessionRow(std::wstring_view rawName, std::wstring_view autoId) {
    std::vector<std::wstring> lines;
    size_t start = 0;
    while (start <= rawName.size()) {
        size_t nl = rawName.find(L'\n', start);
        std::wstring_view part = (nl == std::wstring_view::npos) ? rawName.substr(start) : rawName.substr(start, nl - start);
        std::wstring t = trimWs(part);
        if (!t.empty()) {
            lines.push_back(std::move(t));
        }
        if (nl == std::wstring_view::npos) {
            break;
        }
        start = nl + 1;
    }
    if (lines.size() < 2) {
        return std::nullopt;
    }

    ParsedWeChatSession out;
    out.title = lines[0];
    out.automationId = std::wstring(autoId);
    out.key = extractWeChatSessionKey(autoId, out.title);
    out.folded = isFoldedChatSession(out.title, autoId);
    if (out.folded) {
        out.muted = true;
    }
    out.officialAccount = isOfficialAccountSession(out.title, autoId);

    std::vector<std::wstring> bodyParts;
    for (size_t i = 1; i < lines.size(); ++i) {
        const auto& ln = lines[i];
        if (auto c = parseUnreadCount(ln)) {
            out.unread = *c;
            out.hasUnread = true;
            continue;
        }
        if (isMutedMarkerLine(ln)) {
            out.muted = true;
            continue;
        }
        if (isPersonalMentionLine(ln)) {
            out.mention = true;
            continue;
        }
        if (isAllMentionLine(ln)) {
            out.mentionAll = true;
            continue;
        }
        if (ln == L"已置顶" || ln == L"置顶聊天" || ln == L"有新消息" || ln == L"以下为新消息" ||
            ln == L"群聊" || ln == L"服务号" || ln == L"服务通知" || ln == L"公众号" || ln == L"订阅号" ||
            ln == L"Pinned") {
            continue;
        }
        if (isWeChatTimestamp(ln)) {
            continue;
        }
        bodyParts.push_back(ln);
    }

    std::wstring preview;
    for (const auto& p : bodyParts) {
        if (!preview.empty()) {
            preview += L' ';
        }
        preview += p;
    }

    // 清理行首内嵌 [N条] / [有人@我] / [Mentioned you] / [@所有人] / [@All] 等标记
    while (!preview.empty() && preview.front() == L'[') {
        const size_t close = preview.find(L']');
        if (close == std::wstring::npos || close > 24) {
            break;
        }
        const std::wstring_view tag(preview.data(), close + 1);
        if (isPersonalMentionLine(tag)) {
            out.mention = true;
            preview = trimWs(std::wstring_view(preview).substr(close + 1));
            continue;
        }
        if (isAllMentionLine(tag)) {
            out.mentionAll = true;
            preview = trimWs(std::wstring_view(preview).substr(close + 1));
            continue;
        }
        if (isMutedMarkerLine(tag)) {
            out.muted = true;
            preview = trimWs(std::wstring_view(preview).substr(close + 1));
            continue;
        }
        if (auto c = parseUnreadCount(tag)) {
            if (!out.hasUnread) {
                out.unread = *c;
                out.hasUnread = true;
            }
            preview = trimWs(std::wstring_view(preview).substr(close + 1));
            continue;
        }
        break;
    }

    if (detectPersonalMentionInPreview(preview)) {
        out.mention = true;
    }
    if (detectAllMentionInPreview(preview)) {
        out.mentionAll = true;
    }

    if (preview.starts_with(L"我:") || preview.starts_with(L"我：") ||
        preview.starts_with(L"You:") || preview.starts_with(L"You：")) {
        out.selfSent = true;
    }

    out.sender = out.title;
    out.body = preview;
    return out;
}

// 统一的微信会话提醒准入判定：
// 1) 公众号/服务号/官方通知：一律拦截
// 2) 自发消息或空正文：拦截
// 3) 免打扰/静音/折叠聊天：仅放行明确个人提及（@我 / Mentioned you），显式拦截 @所有人 与普通未读
// 4) 普通会话：需有未读计数或个人提及
inline bool shouldNotifyWeChatSession(const ParsedWeChatSession& session) noexcept {
    if (session.officialAccount) {
        return false;
    }
    if (session.selfSent || session.body.empty()) {
        return false;
    }
    if (session.muted || session.folded) {
        return session.mention;
    }
    return session.unread > 0 || session.mention;
}

// ---- HSHELL_FLASH + UIA 交叉验证状态机（纯 C++23） ----

struct SessionDigest {
    std::wstring key;
    std::wstring title;
    std::wstring body;
    uint32_t unread = 0;
    bool muted = false;
    bool folded = false;
    bool officialAccount = false;
    bool mention = false;
    bool mentionAll = false;
    bool selfSent = false;
    bool eligible = false;

    static SessionDigest fromParsed(const ParsedWeChatSession& s) {
        SessionDigest d;
        d.key = s.key;
        d.title = s.title;
        d.body = s.body;
        d.unread = s.unread;
        d.muted = s.muted;
        d.folded = s.folded;
        d.officialAccount = s.officialAccount;
        d.mention = s.mention;
        d.mentionAll = s.mentionAll;
        d.selfSent = s.selfSent;
        d.eligible = shouldNotifyWeChatSession(s);
        return d;
    }
};

struct WeChatSessionSnapshot {
    bool available = false;
    std::vector<SessionDigest> sessions;
};

enum class FlashVerdict : uint8_t {
    NotifyWithUia = 0,
    SuppressNoise,
    FallbackUiaUnavailable,
    PendingRetry,
};

struct FlashEvaluation {
    FlashVerdict verdict = FlashVerdict::FallbackUiaUnavailable;
    std::optional<SessionDigest> matchedSession;
    bool suppressedNoiseDetected = false;
    std::wstring reason;
};

inline FlashEvaluation evaluateFlashCrossValidation(
    const std::optional<WeChatSessionSnapshot>& baseline,
    const WeChatSessionSnapshot& current,
    bool isFinalAttempt) {
    FlashEvaluation eval;
    if (!current.available) {
        if (!isFinalAttempt) {
            eval.verdict = FlashVerdict::PendingRetry;
            eval.reason = L"UIA 暂未就绪，等待重试";
        } else {
            eval.verdict = FlashVerdict::FallbackUiaUnavailable;
            eval.reason = L"UIA 不可用，回退真实闪烁提醒";
        }
        return eval;
    }

    const bool hasBaseline = baseline.has_value() && baseline->available;
    if (hasBaseline) {
        std::unordered_map<std::wstring, const SessionDigest*> prevMap;
        prevMap.reserve(baseline->sessions.size());
        for (const auto& s : baseline->sessions) {
            prevMap[s.key] = &s;
        }

        bool noiseChanged = false;
        for (const auto& cur : current.sessions) {
            auto it = prevMap.find(cur.key);
            const bool isNew = (it == prevMap.end());
            const bool changed = isNew ||
                                 (cur.unread > it->second->unread) ||
                                 (cur.body != it->second->body) ||
                                 (cur.mention && !it->second->mention) ||
                                 (cur.mentionAll && !it->second->mentionAll);
            if (!changed) {
                continue;
            }
            if (cur.eligible) {
                eval.verdict = FlashVerdict::NotifyWithUia;
                eval.matchedSession = cur;
                eval.reason = L"UIA 交叉验证确认有效新消息";
                return eval;
            }
            if (cur.muted || cur.folded || cur.officialAccount) {
                noiseChanged = true;
            }
        }

        if (noiseChanged) {
            eval.verdict = FlashVerdict::SuppressNoise;
            eval.suppressedNoiseDetected = true;
            eval.reason = L"仅免打扰/折叠聊天/公众号会话发生变化，已抑制误报闪烁提醒";
            return eval;
        }

        if (!isFinalAttempt) {
            eval.verdict = FlashVerdict::PendingRetry;
            eval.reason = L"会话快照尚未更新，继续短暂等待";
            return eval;
        }

        eval.verdict = FlashVerdict::SuppressNoise;
        eval.suppressedNoiseDetected = false;
        eval.reason = L"UIA 已确认无有效未读新消息，已抑制空闪烁提醒";
        return eval;
    }

    // 无基线时的首次交叉验证：优先寻找有效未读/@我，其次识别噪声未读
    bool hasNoiseUnread = false;
    for (const auto& cur : current.sessions) {
        if (cur.eligible) {
            eval.verdict = FlashVerdict::NotifyWithUia;
            eval.matchedSession = cur;
            eval.reason = L"UIA 读取到有效未读消息";
            return eval;
        }
        if ((cur.muted || cur.folded || cur.officialAccount) && (cur.unread > 0 || cur.mentionAll)) {
            hasNoiseUnread = true;
        }
    }

    if (hasNoiseUnread) {
        eval.verdict = FlashVerdict::SuppressNoise;
        eval.suppressedNoiseDetected = true;
        eval.reason = L"当前仅存在免打扰/折叠聊天/公众号未读，已抑制误报闪烁提醒";
        return eval;
    }

    if (!isFinalAttempt) {
        eval.verdict = FlashVerdict::PendingRetry;
        eval.reason = L"首次采样未发现变化，短暂重试确认";
        return eval;
    }

    eval.verdict = FlashVerdict::SuppressNoise;
    eval.suppressedNoiseDetected = false;
    eval.reason = L"UIA 已确认无有效未读消息，已抑制误报闪烁提醒";
    return eval;
}

class FlashCrossValidator {
public:
    FlashCrossValidator(int maxAttempts = 4, int retryDelayMs = 80)
        : maxAttempts_(std::clamp(maxAttempts, 1, 8)),
          retryDelayMs_(std::clamp(retryDelayMs, 0, 500)) {}

    void seedBaseline(WeChatSessionSnapshot snapshot) {
        if (snapshot.available) {
            baseline_ = std::move(snapshot);
        }
    }

    const std::optional<WeChatSessionSnapshot>& baseline() const noexcept {
        return baseline_;
    }

    void reset() noexcept {
        baseline_.reset();
    }

    template <typename ProbeSnapshotFn, typename SleepFn>
    FlashEvaluation validateFlash(ProbeSnapshotFn&& probeFn, SleepFn&& sleepFn) {
        FlashEvaluation lastEval;
        for (int attempt = 0; attempt < maxAttempts_; ++attempt) {
            const bool isFinal = (attempt + 1 >= maxAttempts_);
            WeChatSessionSnapshot snap = probeFn(attempt);
            lastEval = evaluateFlashCrossValidation(baseline_, snap, isFinal);
            if (lastEval.verdict != FlashVerdict::PendingRetry) {
                if (snap.available) {
                    baseline_ = std::move(snap);
                }
                return lastEval;
            }
            if (!isFinal && retryDelayMs_ > 0) {
                sleepFn(retryDelayMs_);
            }
        }
        return lastEval;
    }

private:
    int maxAttempts_ = 4;
    int retryDelayMs_ = 80;
    std::optional<WeChatSessionSnapshot> baseline_;
};

// ---- 注册表 weixin:// 协议命令安全校验（纯 C++23） ----

struct WeixinProtocolValidation {
    bool valid = false;
    std::wstring executablePath;
    std::wstring reason;
};

inline WeixinProtocolValidation validateWeixinProtocolCommand(std::wstring_view rawCommand) {
    WeixinProtocolValidation out;
    const std::wstring cmd = trimWs(rawCommand);
    if (cmd.empty()) {
        out.reason = L"未注册 weixin:// 协议命令";
        return out;
    }
    if (cmd.size() > 1024) {
        out.reason = L"weixin:// 协议命令过长";
        return out;
    }
    // 禁止命令注入或控制字符
    for (wchar_t ch : cmd) {
        if (ch < 0x20 || ch == L'&' || ch == L'|' || ch == L';' || ch == L'>' || ch == L'<' || ch == L'`') {
            out.reason = L"weixin:// 协议命令包含非法字符";
            return out;
        }
    }

    std::wstring exePath;
    if (cmd.front() == L'"') {
        const size_t close = cmd.find(L'"', 1);
        if (close == std::wstring::npos || close <= 1) {
            out.reason = L"weixin:// 协议命令引号未闭合";
            return out;
        }
        exePath = trimWs(std::wstring_view(cmd).substr(1, close - 1));
    } else {
        const size_t space = cmd.find_first_of(L" \t");
        exePath = (space == std::wstring::npos) ? cmd : cmd.substr(0, space);
    }

    if (exePath.size() < 6) {
        out.reason = L"weixin:// 可执行路径无效";
        return out;
    }
    // 必须为标准 Windows 绝对驱动器路径（如 C:\...），拒绝相对路径与目录穿越
    const bool hasDrivePrefix =
        ((exePath[0] >= L'A' && exePath[0] <= L'Z') || (exePath[0] >= L'a' && exePath[0] <= L'z')) &&
        exePath[1] == L':' && (exePath[2] == L'\\' || exePath[2] == L'/');
    if (!hasDrivePrefix) {
        out.reason = L"weixin:// 可执行路径必须为绝对路径";
        return out;
    }
    if (exePath.find(L"..") != std::wstring::npos) {
        out.reason = L"weixin:// 可执行路径包含非法穿越段";
        return out;
    }

    const size_t slash = exePath.find_last_of(L"\\/");
    const std::wstring fileLower = toLowerAsciiAndWide(
        slash == std::wstring::npos ? std::wstring_view(exePath) : std::wstring_view(exePath).substr(slash + 1));
    if (fileLower != L"weixin.exe" && fileLower != L"wechat.exe") {
        out.reason = L"weixin:// 协议目标程序非微信客户端";
        return out;
    }

    out.valid = true;
    out.executablePath = std::move(exePath);
    out.reason = L"已通过 weixin:// 协议安全校验";
    return out;
}

// ---- 安全微信窗口唤起策略规划（纯 C++23） ----

struct WeChatWindowState {
    bool hasWindow = false;
    bool isVisible = false;
    bool isMinimized = false;
    bool isHung = false;
    bool protocolRegisteredAndValid = false;
};

enum class WeChatActivationAction : uint8_t {
    ForegroundOnly = 0,
    RestoreAndForeground,
    InvokeWeixinProtocol,
    CannotActivate,
};

inline WeChatActivationAction planWeChatWindowActivation(const WeChatWindowState& state) noexcept {
    if (state.hasWindow && state.isHung) {
        return WeChatActivationAction::CannotActivate;
    }
    if (state.hasWindow && state.isVisible) {
        return state.isMinimized
                   ? WeChatActivationAction::RestoreAndForeground
                   : WeChatActivationAction::ForegroundOnly;
    }
    // 隐藏的 Qt 微信主窗口绝不直接 ShowWindow（会白屏），也绝不重复拉起 Weixin.exe（会弹登录框）
    // 仅在 weixin:// 协议已注册且通过安全校验时通过协议唤起
    if (state.protocolRegisteredAndValid) {
        return WeChatActivationAction::InvokeWeixinProtocol;
    }
    return WeChatActivationAction::CannotActivate;
}

// ---- UIA session_item_* 会话行跳转策略规划（纯 C++23） ----

struct SessionRowState {
    bool found = false;
    bool isSelected = false;
    bool supportsScrollItem = false;
    bool supportsSelectionItem = false;
    bool supportsInvoke = false;
};

enum class SessionJumpAction : uint8_t {
    NotFound = 0,
    ScrollOnlyAlreadySelected,
    ScrollAndSelect,
    ScrollAndInvoke,
    NoSupportedPattern,
};

inline SessionJumpAction planSessionRowJump(const SessionRowState& state) noexcept {
    if (!state.found) {
        return SessionJumpAction::NotFound;
    }
    if (state.isSelected) {
        return SessionJumpAction::ScrollOnlyAlreadySelected;
    }
    if (state.supportsSelectionItem) {
        return SessionJumpAction::ScrollAndSelect;
    }
    if (state.supportsInvoke) {
        return SessionJumpAction::ScrollAndInvoke;
    }
    return SessionJumpAction::NoSupportedPattern;
}

} // namespace island::im::wechat4
