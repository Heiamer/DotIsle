#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cwctype>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace island::im::wechat4 {

inline bool isUnicodeSpace(wchar_t ch) noexcept {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' ||
           ch == 0x00A0 || ch == 0x1680 || (ch >= 0x2000 && ch <= 0x200A) ||
           ch == 0x202F || ch == 0x205F || ch == 0x3000 || ch == 0xFEFF;
}

inline bool isZeroWidthFormatChar(wchar_t ch) noexcept {
    return ch == 0x200B || ch == 0x200C || ch == 0x200D || ch == 0x2060;
}

inline std::wstring trimWs(std::wstring_view sv) {
    size_t a = 0;
    while (a < sv.size() && (isUnicodeSpace(sv[a]) || isZeroWidthFormatChar(sv[a]))) {
        ++a;
    }
    size_t b = sv.size();
    while (b > a && (isUnicodeSpace(sv[b - 1]) || isZeroWidthFormatChar(sv[b - 1]))) {
        --b;
    }
    return std::wstring(sv.substr(a, b - a));
}

inline std::wstring normalizeUnicodeForMatching(std::wstring_view sv) {
    std::wstring out;
    out.reserve(sv.size());
    bool prevSpace = true;
    for (wchar_t ch : sv) {
        if (isZeroWidthFormatChar(ch)) {
            continue;
        }
        if (isUnicodeSpace(ch)) {
            if (!prevSpace) {
                out.push_back(L' ');
                prevSpace = true;
            }
            continue;
        }
        // 全角 ASCII（U+FF01..U+FF5E）折叠为半角 ASCII（0x21..0x7E）
        if (ch >= 0xFF01 && ch <= 0xFF5E) {
            ch = static_cast<wchar_t>(ch - 0xFF01 + 0x21);
        }
        out.push_back(ch);
        prevSpace = false;
    }
    while (!out.empty() && out.back() == L' ') {
        out.pop_back();
    }
    return out;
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

inline std::wstring normalizeForMatch(std::wstring_view sv) {
    return toLowerAsciiAndWide(normalizeUnicodeForMatching(sv));
}

inline bool isAsciiWordChar(wchar_t ch) noexcept {
    return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9') || ch == L'_';
}

inline bool isCjkIdeograph(wchar_t ch) noexcept {
    return (ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0x3400 && ch <= 0x4DBF);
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

inline bool containsPersonalAtMeChinese(std::wstring_view text) {
    const std::wstring norm = normalizeUnicodeForMatching(text);
    if (norm.empty()) {
        return false;
    }
    auto matchPhraseWithBoundary = [&](std::wstring_view token, bool checkLeftCjk) -> bool {
        size_t pos = 0;
        while ((pos = norm.find(token, pos)) != std::wstring::npos) {
            const bool leftOk = (pos == 0) ||
                                (!isAsciiWordChar(norm[pos - 1]) && (!checkLeftCjk || !isCjkIdeograph(norm[pos - 1])));
            const size_t end = pos + token.size();
            const bool rightOk = (end == norm.size()) ||
                                 (!isAsciiWordChar(norm[end]) && !isCjkIdeograph(norm[end]));
            if (leftOk && rightOk) {
                return true;
            }
            pos += 1;
        }
        return false;
    };
    if (matchPhraseWithBoundary(L"有人@我", true) || matchPhraseWithBoundary(L"有人@你", true)) {
        return true;
    }
    return matchPhraseWithBoundary(L"@我", false);
}

inline bool isMutedMarkerLine(std::wstring_view line) {
    const std::wstring low = normalizeForMatch(line);
    if (low.empty()) {
        return false;
    }
    return low == L"消息免打扰" || low == L"免打扰" || low == L"已静音" || low == L"静音" ||
           low == L"[消息免打扰]" || low == L"[免打扰]" || low == L"[静音]" || low == L"muted" ||
           low == L"[muted]" || low == L"do not disturb" || low == L"[do not disturb]" || low == L"dnd" ||
           low == L"notifications muted" || low == L"mute notifications";
}

inline bool isAmbiguousShortMuteMarker(std::wstring_view line) {
    const std::wstring low = normalizeForMatch(line);
    return low == L"静音" || low == L"dnd";
}

inline bool isPersonalMentionLine(std::wstring_view line) {
    const std::wstring low = normalizeForMatch(line);
    if (low.empty()) {
        return false;
    }
    return low == L"有人@我" || low == L"@我" || low == L"[有人@我]" || low == L"有人@你" ||
           low == L"[有人@你]" || low == L"mentioned you" || low == L"[mentioned you]" ||
           low == L"you were mentioned" || low == L"@you" || low == L"[@you]";
}

inline bool isAllMentionLine(std::wstring_view line) {
    const std::wstring low = normalizeForMatch(line);
    if (low.empty()) {
        return false;
    }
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
    const std::wstring low = normalizeForMatch(preview);
    return containsAsciiTokenWithBoundary(low, L"mentioned you") ||
           containsAsciiTokenWithBoundary(low, L"@you");
}

inline bool detectAllMentionInPreview(std::wstring_view preview) {
    if (preview.empty()) {
        return false;
    }
    const std::wstring low = normalizeForMatch(preview);
    if (low.find(L"@所有人") != std::wstring::npos ||
        low.find(L"@全体成员") != std::wstring::npos) {
        return true;
    }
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
    const std::wstring titleLow = normalizeForMatch(title);
    if (titleLow == L"折叠的聊天" || titleLow == L"折叠群聊" || titleLow == L"折叠置顶聊天" ||
        titleLow == L"folded chats" || titleLow == L"folded chat" || titleLow == L"folded group") {
        return true;
    }
    const std::wstring keyLow = normalizeForMatch(extractWeChatSessionKey(autoId, L""));
    const std::wstring idLow = normalizeForMatch(autoId);
    return keyLow.find(L"foldgroup") != std::wstring::npos || idLow.find(L"foldgroup") != std::wstring::npos ||
           keyLow.find(L"folded_chat") != std::wstring::npos || idLow.find(L"folded_chat") != std::wstring::npos;
}

inline bool isOfficialAccountSession(std::wstring_view title, std::wstring_view autoId) {
    const std::wstring keyLow = normalizeForMatch(extractWeChatSessionKey(autoId, L""));
    if (!keyLow.empty()) {
        if (keyLow.starts_with(L"gh_") ||
            keyLow.find(L"brandsessionholder") != std::wstring::npos ||
            keyLow.find(L"brandservicesessionholder") != std::wstring::npos ||
            keyLow.find(L"notifymessage") != std::wstring::npos ||
            keyLow.find(L"officialaccounts") != std::wstring::npos) {
            return true;
        }
    }

    const std::wstring idLow = normalizeForMatch(autoId);
    if (!idLow.empty()) {
        if (idLow.starts_with(L"gh_") ||
            idLow.find(L"brandsessionholder") != std::wstring::npos ||
            idLow.find(L"brandservicesessionholder") != std::wstring::npos ||
            idLow.find(L"notifymessage") != std::wstring::npos ||
            idLow.find(L"officialaccounts") != std::wstring::npos) {
            return true;
        }
    }

    const std::wstring trimmedTitle = normalizeUnicodeForMatching(title);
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
    std::wstring s = normalizeUnicodeForMatching(line);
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

inline bool isWeChatTimestamp(std::wstring_view raw) {
    const std::wstring s = normalizeUnicodeForMatching(raw);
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

inline bool isStaticSessionChromeLabel(std::wstring_view line) {
    const std::wstring low = normalizeForMatch(line);
    return low == L"已置顶" || low == L"置顶聊天" || low == L"有新消息" || low == L"以下为新消息" ||
           low == L"群聊" || low == L"服务号" || low == L"服务通知" || low == L"公众号" || low == L"订阅号" ||
           low == L"pinned";
}

inline void finalizeWeChatSessionPreview(ParsedWeChatSession& out, std::wstring preview) {
    // 仅在剥离后仍有非空聊天正文时，清理行首系统前缀（如 [有人@我] / [@所有人] / [2条]）；
    // 若整条正文就是 "[1]" 或 "[Muted]"，严禁吞掉正文或将其误判为元数据。
    while (!preview.empty() && (preview.front() == L'[' || preview.front() == 0xFF3B)) {
        const size_t close = preview.find_first_of(L"]\xFF3D");
        if (close == std::wstring::npos || close > 24) {
            break;
        }
        const std::wstring remainder = trimWs(std::wstring_view(preview).substr(close + 1));
        if (remainder.empty()) {
            break;
        }
        const std::wstring_view tag(preview.data(), close + 1);
        if (isPersonalMentionLine(tag)) {
            out.mention = true;
            preview = remainder;
            continue;
        }
        if (isAllMentionLine(tag)) {
            out.mentionAll = true;
            preview = remainder;
            continue;
        }
        const std::wstring tagLow = normalizeForMatch(tag);
        const bool hasExplicitUnreadUnit =
            tagLow.find(L"条") != std::wstring::npos || tagLow.find(L"未读") != std::wstring::npos ||
            tagLow.find(L"unread") != std::wstring::npos;
        if (hasExplicitUnreadUnit) {
            if (auto c = parseUnreadCount(tag)) {
                if (!out.hasUnread) {
                    out.unread = *c;
                    out.hasUnread = true;
                }
                preview = remainder;
                continue;
            }
        }
        break;
    }

    if (detectPersonalMentionInPreview(preview)) {
        out.mention = true;
    }
    if (detectAllMentionInPreview(preview)) {
        out.mentionAll = true;
    }

    const std::wstring normPreview = normalizeUnicodeForMatching(preview);
    if (normPreview.starts_with(L"我:") || normPreview.starts_with(L"You:")) {
        out.selfSent = true;
    }

    out.sender = out.title;
    out.body = std::move(preview);
}

// 按 UIA 控件角色/来源显式分离元数据与聊天正文的结构化输入
struct WeChatUiaChildElement {
    int controlType = 0; // UIA_ControlTypeId（如 50020=Text, 50006=Image, 50000=Button）
    std::wstring automationId;
    std::wstring className;
    std::wstring name;
};

struct WeChatSessionRowInput {
    std::wstring automationId;
    std::wstring title;
    std::wstring previewBody;
    std::vector<std::wstring> metadataLabels;
    bool isSelected = false;
};

inline std::optional<ParsedWeChatSession> parseWeChat4SessionRowStructured(const WeChatSessionRowInput& input) {
    const std::wstring cleanTitle = trimWs(input.title);
    if (cleanTitle.empty()) {
        return std::nullopt;
    }

    ParsedWeChatSession out;
    out.title = cleanTitle;
    out.automationId = input.automationId;
    out.key = extractWeChatSessionKey(input.automationId, out.title);
    out.folded = isFoldedChatSession(out.title, input.automationId);
    if (out.folded) {
        out.muted = true;
    }
    out.officialAccount = isOfficialAccountSession(out.title, input.automationId);
    out.isSelected = input.isSelected;

    // 仅从明确的元数据控件/标签提取未读数、免打扰、提及标记，绝不把聊天正文当元数据
    for (const auto& label : input.metadataLabels) {
        if (auto c = parseUnreadCount(label)) {
            out.unread = *c;
            out.hasUnread = true;
            continue;
        }
        if (isMutedMarkerLine(label)) {
            out.muted = true;
            continue;
        }
        if (isPersonalMentionLine(label)) {
            out.mention = true;
            continue;
        }
        if (isAllMentionLine(label)) {
            out.mentionAll = true;
            continue;
        }
    }

    finalizeWeChatSessionPreview(out, trimWs(input.previewBody));
    return out;
}

inline std::optional<WeChatSessionRowInput> buildWeChatSessionRowInputFromUia(
    std::wstring_view cellName,
    std::wstring_view cellAutoId,
    std::wstring_view cellHelpText,
    std::wstring_view cellItemStatus,
    bool isSelected,
    const std::vector<WeChatUiaChildElement>& children) {
    auto appendMetadataText = [](std::vector<std::wstring>& dst, std::wstring_view raw) {
        size_t start = 0;
        while (start <= raw.size()) {
            size_t nl = raw.find_first_of(L"\r\n,;|", start);
            std::wstring_view part = (nl == std::wstring_view::npos)
                                         ? raw.substr(start)
                                         : raw.substr(start, nl - start);
            std::wstring t = trimWs(part);
            if (!t.empty()) {
                dst.push_back(std::move(t));
            }
            if (nl == std::wstring_view::npos) {
                break;
            }
            start = nl + 1;
        }
    };

    // 路径 A：若 mmui::ChatSessionCell 暴露了子 UIA 控件，严格按控件角色/AutomationId/ClassName 隔离元数据与聊天正文
    if (!children.empty()) {
        constexpr int kUiaButtonControlType = 50000;
        constexpr int kUiaImageControlType = 50006;
        constexpr int kUiaTextControlType = 50020;

        WeChatSessionRowInput row;
        row.automationId = std::wstring(cellAutoId);
        row.isSelected = isSelected;
        appendMetadataText(row.metadataLabels, cellHelpText);
        appendMetadataText(row.metadataLabels, cellItemStatus);

        std::vector<std::wstring> genericTexts;
        std::vector<std::wstring> explicitBodyParts;
        for (const auto& ch : children) {
            const std::wstring name = trimWs(ch.name);
            const std::wstring aidLow = toLowerAsciiAndWide(ch.automationId);
            const std::wstring clsLow = toLowerAsciiAndWide(ch.className);
            const auto hasRoleToken = [&](std::wstring_view tok) {
                return aidLow.find(tok) != std::wstring::npos || clsLow.find(tok) != std::wstring::npos;
            };

            const bool isMuteRole =
                hasRoleToken(L"mute") || hasRoleToken(L"dnd") || hasRoleToken(L"disturb");
            const bool isUnreadRole =
                hasRoleToken(L"unread") || hasRoleToken(L"badge") || hasRoleToken(L"count");
            const bool isMetadataRole =
                (ch.controlType == kUiaImageControlType || ch.controlType == kUiaButtonControlType) ||
                isMuteRole || isUnreadRole ||
                hasRoleToken(L"time") || hasRoleToken(L"pin") || hasRoleToken(L"top") ||
                hasRoleToken(L"status") || hasRoleToken(L"icon") || hasRoleToken(L"mention") ||
                hasRoleToken(L"at_flag");
            if (isMetadataRole) {
                // 图标/徽章控件经常只暴露角色而 Name 为空，或未读徽章只暴露裸数字；
                // 角色已经明确时按语义归一化，避免把明确未读/静音控件当成不可识别元数据丢弃。
                if (isMuteRole) {
                    row.metadataLabels.emplace_back(L"消息免打扰");
                }
                if (!name.empty()) {
                    if (isUnreadRole && !parseUnreadCount(name).has_value() &&
                        parseUnreadCount(name + L"条未读").has_value()) {
                        row.metadataLabels.push_back(name + L"条未读");
                    } else {
                        row.metadataLabels.push_back(name);
                    }
                }
                continue;
            }
            if (name.empty()) {
                continue;
            }

            const bool isTitleRole =
                hasRoleToken(L"title") || hasRoleToken(L"nick") || hasRoleToken(L"sender") ||
                hasRoleToken(L"session_name") || hasRoleToken(L"display_name");
            if (isTitleRole && row.title.empty()) {
                row.title = name;
                continue;
            }

            const bool isPreviewRole =
                hasRoleToken(L"preview") || hasRoleToken(L"content") || hasRoleToken(L"message") ||
                hasRoleToken(L"msg") || hasRoleToken(L"body") || hasRoleToken(L"summary") ||
                hasRoleToken(L"desc") || hasRoleToken(L"brief");
            if (isPreviewRole) {
                explicitBodyParts.push_back(name);
                continue;
            }

            if (ch.controlType == kUiaTextControlType || ch.controlType == 0) {
                genericTexts.push_back(name);
            } else {
                row.metadataLabels.push_back(name);
            }
        }

        size_t genericIdx = 0;
        if (row.title.empty() && genericIdx < genericTexts.size()) {
            row.title = genericTexts[genericIdx++];
        }
        if (explicitBodyParts.empty()) {
            // 跳过位于标题与正文之间的时间戳文本，其余按正文保留（不把正文文本误消费为 muted）
            while (genericIdx < genericTexts.size() && isWeChatTimestamp(genericTexts[genericIdx])) {
                ++genericIdx;
            }
            for (; genericIdx < genericTexts.size(); ++genericIdx) {
                explicitBodyParts.push_back(genericTexts[genericIdx]);
            }
        }
        for (const auto& part : explicitBodyParts) {
            if (!row.previewBody.empty()) {
                row.previewBody += L' ';
            }
            row.previewBody += part;
        }
        if (!row.title.empty() && !row.previewBody.empty()) {
            return row;
        }
    }

    // 路径 B：叶子节点回退（ChatSessionCell 无子控件时），合并 HelpText/ItemStatus 元数据并严格按时间戳隔离正文区
    std::vector<std::wstring> lines;
    size_t start = 0;
    while (start <= cellName.size()) {
        size_t nl = cellName.find(L'\n', start);
        std::wstring_view part = (nl == std::wstring_view::npos) ? cellName.substr(start) : cellName.substr(start, nl - start);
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

    WeChatSessionRowInput row;
    row.automationId = std::wstring(cellAutoId);
    row.title = lines[0];
    row.isSelected = isSelected;
    appendMetadataText(row.metadataLabels, cellHelpText);
    appendMetadataText(row.metadataLabels, cellItemStatus);

    std::vector<std::wstring> bodyParts;
    auto isExplicitUnreadHeaderLine = [](std::wstring_view raw) -> bool {
        if (!parseUnreadCount(raw).has_value()) {
            return false;
        }
        const std::wstring low = normalizeForMatch(raw);
        return low.find(L"未读") != std::wstring::npos || low.find(L"unread") != std::wstring::npos;
    };
    // 识别独立时间戳行，或 "[4条] 15:03" 这类前置未读徽章 + 时间戳的复合边界行
    auto splitUnreadAndTimestamp = [](std::wstring_view raw, std::wstring& unreadPrefixOut) -> bool {
        if (isWeChatTimestamp(raw)) {
            unreadPrefixOut.clear();
            return true;
        }
        const std::wstring trimmed = trimWs(raw);
        if (!trimmed.empty() && (trimmed.front() == L'[' || trimmed.front() == 0xFF3B)) {
            const size_t close = trimmed.find_first_of(L"]\xFF3D");
            if (close != std::wstring::npos && close + 1 < trimmed.size()) {
                const std::wstring_view prefix(trimmed.data(), close + 1);
                const std::wstring rest = trimWs(std::wstring_view(trimmed).substr(close + 1));
                if (parseUnreadCount(prefix).has_value() && isWeChatTimestamp(rest)) {
                    unreadPrefixOut = std::wstring(prefix);
                    return true;
                }
            }
        }
        return false;
    };

    size_t timestampIdx = std::wstring::npos;
    std::wstring timestampUnreadPrefix;
    // 严格按自顶向下头部元数据顺序 [mute?] [mention?] [unread?] [timestamp] [body...] 扫描：
    // 1) 一旦出现未读计数行（如 "1条未读"），其后绝不再接受 mute/chrome 标记（避免好友正文 "静音\n16:01\n明天见"、"DND\n16:01\n明天见" 被误判为免打扰）；
    // 2) 仅当时间戳之后至少存在一行正文时才认定为边界；遇到任意非头部行立即停止扫描。
    bool seenMute = false;
    bool seenMention = false;
    bool seenUnread = false;
    for (size_t i = 1; i + 1 < lines.size(); ++i) {
        std::wstring prefix;
        if (splitUnreadAndTimestamp(lines[i], prefix)) {
            if (!prefix.empty() && seenUnread) {
                break;
            }
            timestampIdx = i;
            timestampUnreadPrefix = std::move(prefix);
            break;
        }
        const auto& ln = lines[i];
        if (!seenUnread && !seenMute && isMutedMarkerLine(ln)) {
            seenMute = true;
            continue;
        }
        if (!seenUnread && !seenMention && (isPersonalMentionLine(ln) || isAllMentionLine(ln))) {
            seenMention = true;
            continue;
        }
        if (!seenUnread && parseUnreadCount(ln).has_value()) {
            seenUnread = true;
            continue;
        }
        if (!seenUnread && isStaticSessionChromeLabel(ln)) {
            continue;
        }
        break;
    }

    if (timestampIdx != std::wstring::npos) {
        // 有明确时间戳边界：仅时间戳之前的行可作为头部元数据，时间戳之后的所有行一律视为聊天正文
        bool hasAllMentionHint = false;
        {
            for (size_t i = timestampIdx + 1; i < lines.size(); ++i) {
                if (detectAllMentionInPreview(lines[i])) {
                    hasAllMentionHint = true;
                    break;
                }
            }
        }
        bool demotedBodyBeforeTimestamp = false;
        for (size_t i = 1; i < timestampIdx; ++i) {
            const auto& ln = lines[i];
            if (isMutedMarkerLine(ln)) {
                // 叶子 Name 没有角色信息：明确的免打扰短语可直接信任；短词“静音/DND”
                // 即使后文出现个人 @我 也不能升级为元数据，否则普通好友正文会被吞。
                // 明确未读计数/复合徽章（含 HelpText/ItemStatus 来源）或全体提及头可作补充证据。
                const bool explicitBadgeMetadata = std::any_of(
                    row.metadataLabels.begin(), row.metadataLabels.end(),
                    [](const std::wstring& label) {
                        auto count = parseUnreadCount(label);
                        return count.has_value() && *count > 0;
                    });
                const bool ambiguousShort = isAmbiguousShortMuteMarker(ln);
                const bool trustedMuteMetadata =
                    (!ambiguousShort && (isMutedMarkerLine(ln) || explicitBadgeMetadata)) ||
                    (ambiguousShort &&
                     (seenUnread || !timestampUnreadPrefix.empty() || hasAllMentionHint));
                if (trustedMuteMetadata) {
                    row.metadataLabels.push_back(ln);
                } else {
                    bodyParts.push_back(ln);
                    demotedBodyBeforeTimestamp = true;
                }
                continue;
            }
            if (isPersonalMentionLine(ln) || isAllMentionLine(ln) ||
                parseUnreadCount(ln).has_value()) {
                row.metadataLabels.push_back(ln);
                continue;
            }
            if (isStaticSessionChromeLabel(ln)) {
                continue;
            }
            bodyParts.push_back(ln);
        }
        if (!timestampUnreadPrefix.empty()) {
            row.metadataLabels.push_back(timestampUnreadPrefix);
        }
        if (demotedBodyBeforeTimestamp) {
            bodyParts.push_back(lines[timestampIdx]);
        }
        for (size_t i = timestampIdx + 1; i < lines.size(); ++i) {
            bodyParts.push_back(lines[i]);
        }
    } else {
        // 无子控件且无时间戳边界：严禁从普通文本行推断 mute / chrome 元数据（免打扰仅可来自 HelpText/ItemStatus），
        // 仅在存在明确 "N条未读"/"N unread" 首行且后续仍有正文时提取未读数，其余所有行保守按聊天正文处理。
        size_t bodyStart = 1;
        if (lines.size() >= 3 && isExplicitUnreadHeaderLine(lines[1])) {
            row.metadataLabels.push_back(lines[1]);
            bodyStart = 2;
        }
        for (size_t i = bodyStart; i < lines.size(); ++i) {
            bodyParts.push_back(lines[i]);
        }
    }

    for (const auto& p : bodyParts) {
        if (!row.previewBody.empty()) {
            row.previewBody += L' ';
        }
        row.previewBody += p;
    }
    return row;
}

inline std::optional<ParsedWeChatSession> parseWeChat4SessionRow(std::wstring_view rawName, std::wstring_view autoId) {
    auto input = buildWeChatSessionRowInputFromUia(rawName, autoId, L"", L"", false, {});
    if (!input) {
        return std::nullopt;
    }
    return parseWeChat4SessionRowStructured(*input);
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

// 带明确 TTL 过期与容量上限清理规则的微信窗口基线缓存（供主动轮询建基线与闪烁交叉验证共用）
class WeChatBaselineCache {
public:
    static constexpr int64_t kDefaultTtlMs = 120000; // 2 分钟过期
    static constexpr size_t kMaxEntries = 16;

    void seed(uintptr_t windowHandle, WeChatSessionSnapshot snapshot, int64_t nowMs) {
        if (windowHandle == 0 || !snapshot.available) {
            return;
        }
        pruneExpired(nowMs, kDefaultTtlMs);
        if (entries_.size() >= kMaxEntries && entries_.find(windowHandle) == entries_.end()) {
            auto oldest = entries_.begin();
            for (auto it = entries_.begin(); it != entries_.end(); ++it) {
                if (it->second.updatedAtMs < oldest->second.updatedAtMs) {
                    oldest = it;
                }
            }
            if (oldest != entries_.end()) {
                entries_.erase(oldest);
            }
        }
        entries_[windowHandle] = Entry{std::move(snapshot), nowMs};
    }

    std::optional<WeChatSessionSnapshot> getValid(uintptr_t windowHandle, int64_t nowMs,
                                                  int64_t ttlMs = kDefaultTtlMs) {
        auto it = entries_.find(windowHandle);
        if (it == entries_.end()) {
            return std::nullopt;
        }
        if (ttlMs > 0 && nowMs > 0 && it->second.updatedAtMs > 0 &&
            (nowMs - it->second.updatedAtMs) > ttlMs) {
            entries_.erase(it);
            return std::nullopt;
        }
        return it->second.snapshot;
    }

    void pruneExpired(int64_t nowMs, int64_t ttlMs = kDefaultTtlMs) {
        if (ttlMs <= 0 || nowMs <= 0) {
            return;
        }
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (it->second.updatedAtMs > 0 && (nowMs - it->second.updatedAtMs) > ttlMs) {
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void erase(uintptr_t windowHandle) {
        entries_.erase(windowHandle);
    }

    void clear() {
        entries_.clear();
    }

    size_t size() const noexcept {
        return entries_.size();
    }

private:
    struct Entry {
        WeChatSessionSnapshot snapshot;
        int64_t updatedAtMs = 0;
    };
    std::unordered_map<uintptr_t, Entry> entries_;
};

// ---- 注册表 weixin:// 协议命令格式与可信安装路径校验（纯 C++23，Windows 端叠加 Authenticode 签名校验） ----

struct WeixinProtocolValidation {
    bool valid = false;
    std::wstring executablePath;
    std::wstring reason;
};

// 严格核对 Authenticode 叶子证书签发主体/组织名称，仅接受腾讯官方签名实体
inline bool isTrustedTencentSignerName(std::wstring_view subjectName, std::wstring_view organizationName = {}) {
    auto normalizeEntity = [](std::wstring_view raw) -> std::wstring {
        std::wstring s = normalizeForMatch(raw);
        std::wstring collapsed;
        collapsed.reserve(s.size());
        bool prevSpace = false;
        for (wchar_t ch : s) {
            if (ch == L' ') {
                if (!prevSpace) {
                    collapsed.push_back(L' ');
                    prevSpace = true;
                }
            } else {
                collapsed.push_back(ch);
                prevSpace = false;
            }
        }
        return collapsed;
    };
    auto matchesOfficialTencent = [&](std::wstring_view raw) -> bool {
        const std::wstring n = normalizeEntity(raw);
        if (n.empty()) {
            return false;
        }
        static constexpr std::wstring_view kOfficialTencentEntities[] = {
            L"tencent technology (shenzhen) company limited",
            L"tencent technology(shenzhen) company limited",
            L"tencent technology (shenzhen) co., ltd.",
            L"tencent technology (shenzhen) co., ltd",
            L"shenzhen tencent computer systems company limited",
            L"深圳市腾讯计算机系统有限公司",
            L"腾讯科技(深圳)有限公司",
        };
        for (auto entity : kOfficialTencentEntities) {
            if (n == entity) {
                return true;
            }
        }
        return false;
    };
    return matchesOfficialTencent(subjectName) || matchesOfficialTencent(organizationName);
}

// 校验 PE VersionInfo 产品标识，兼容真实官方安装包（Weixin.exe 的 OriginalFilename 为空、ProductName=Weixin、CompanyName=Tencent），
// 同时阻止同为腾讯签名的其他产品（如 QQ.exe / WeMeetApp.exe 改名为 weixin.exe）绕过校验
struct WeChatExecutableVersionInfo {
    std::wstring originalFilename;
    std::wstring productName;
    std::wstring companyName;
    std::wstring internalName;
    std::wstring fileDescription;
};

inline bool isTrustedWeChatVersionInfo(const WeChatExecutableVersionInfo& info) {
    const std::wstring orig = normalizeForMatch(info.originalFilename);
    const std::wstring prod = normalizeForMatch(info.productName);
    const std::wstring comp = normalizeForMatch(info.companyName);
    const std::wstring internal = normalizeForMatch(info.internalName);
    const std::wstring desc = normalizeForMatch(info.fileDescription);

    // 真实官方微信 4.x（Weixin.exe）的 PE OriginalFilename 为空，仅在非空时要求必须为 weixin.exe / wechat.exe
    const bool validOrig = orig.empty() || orig == L"weixin.exe" || orig == L"wechat.exe";
    const bool validProd = (prod == L"weixin" || prod == L"wechat" || prod == L"微信");
    const bool validInternal =
        internal.empty() || internal == L"weixin" || internal == L"wechat" || internal == L"weixin.exe" ||
        internal == L"wechat.exe";
    const bool validCompany =
        isTrustedTencentSignerName(info.companyName, info.companyName) ||
        comp == L"tencent" || comp == L"tencent technology(shenzhen) company limited" ||
        comp == L"tencent technology (shenzhen) company limited" || comp == L"腾讯科技(深圳)有限公司" ||
        comp == L"深圳市腾讯计算机系统有限公司";
    const bool forbiddenDesc =
        !desc.empty() &&
        (desc.find(L"wemeet") != std::wstring::npos || desc.find(L"腾讯会议") != std::wstring::npos ||
         desc.find(L"wecom") != std::wstring::npos || desc.find(L"企业微信") != std::wstring::npos ||
         desc == L"qq" || desc.find(L"tencent qq") != std::wstring::npos || desc.find(L"腾讯qq") != std::wstring::npos);

    return validOrig && validProd && validInternal && validCompany && !forbiddenDesc;
}

inline bool isValidSha256Hex(std::wstring_view hex) noexcept {
    if (hex.size() != 64) {
        return false;
    }
    bool anyNonZero = false;
    for (wchar_t ch : hex) {
        const bool isHex =
            (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') || (ch >= L'A' && ch <= L'F');
        if (!isHex) {
            return false;
        }
        if (ch != L'0') {
            anyNonZero = true;
        }
    }
    return anyNonZero;
}

struct WeChatCertPinPolicy {
    std::vector<std::wstring> pinnedSha256Thumbprints;
    bool requirePin = true;
    // 为 true 时仅允许叶子证书指纹匹配（如运行中微信进程证书绑定）；
    // 为 false 时允许匹配已验证签名链中的叶子或可信 CA/根证书指纹。
    bool matchLeafOnly = false;
};

// 内置官方微信（腾讯代码签名）可信证书链 SHA-256 指纹集合（默认启用、fail-closed）：
// 覆盖腾讯 Windows 代码签名实际使用的 DigiCert / GlobalSign 受信根证书指纹，
// 拒绝任何自签名、企业私签、未知 CA 或伪造指纹样本；同时支持通过 configureWeChatCertPinPolicy 叠加/收紧叶子指纹。
inline WeChatCertPinPolicy defaultProductionWeChatCertPinPolicy() {
    WeChatCertPinPolicy policy;
    policy.requirePin = true;
    policy.matchLeafOnly = false;
    policy.pinnedSha256Thumbprints = {
        // DigiCert Trusted Root G4 (DigiCert Trusted G4 Code Signing RSA4096 SHA384 2021 CA1 根证书)
        L"552f7bdcf1a7af9e6ce672017f4f12abf77240c78e761ac203d1d9d20ac89988",
        // DigiCert High Assurance EV Root CA
        L"7431e5f4c3c1ce4690774f0b61e05440883ba9a01ed00ba6abd7806ed3b118cf",
        // DigiCert Assured ID Root CA
        L"3e9099b5015e8f486c00bcea9d111ee721faba355a89bcf1df69561e3dc6325c",
        // DigiCert Assured ID Root G2
        L"7d05ebb682339f8c9451ee094eebfeFa7953a114edb2f44949452fab7d2fc185",
        // DigiCert Assured ID Root G3
        L"7e37cb8b4c47090cab36551ba6f45db840680fba166a952db100717f43053fc2",
        // DigiCert Global Root G2
        L"cb3ccbb76031e5e0138f8dd39a23f9de47ffc35e43c1144cea27d46a5ab1cb5f",
        // GlobalSign Code Signing Root R45
        L"7b9d553e1c92cb6e8803e137f4f287d4363757f5d44b37d52f9fca22fb97df86",
        // GlobalSign Root CA - R3
        L"cbb522d7b7f127ad6a0113865bdf1cd4102e7d0759af635a7cf4720dc963c53b",
        // GlobalSign Root R46
        L"4fa3126d8d3a11d1c4855a4f807cbad6cf919d3a5a88b03bea2c6372d93c40c9",
    };
    for (auto& pin : policy.pinnedSha256Thumbprints) {
        pin = toLowerAsciiAndWide(pin);
    }
    return policy;
}

namespace detail {
inline std::mutex& productionCertPinMutex() {
    static std::mutex mu;
    return mu;
}
inline WeChatCertPinPolicy& productionCertPinState() {
    static WeChatCertPinPolicy policy = defaultProductionWeChatCertPinPolicy();
    return policy;
}
} // namespace detail

// 受控证书 SHA-256 指纹固定名单管理（生产验签默认读取内置 fail-closed 名单，支持受控更新与运行中微信进程证书绑定）
inline void configureWeChatCertPinPolicy(const WeChatCertPinPolicy& policy) {
    std::lock_guard<std::mutex> lock(detail::productionCertPinMutex());
    WeChatCertPinPolicy sanitized;
    sanitized.requirePin = policy.requirePin;
    sanitized.matchLeafOnly = policy.matchLeafOnly;
    for (const auto& pin : policy.pinnedSha256Thumbprints) {
        if (isValidSha256Hex(pin)) {
            sanitized.pinnedSha256Thumbprints.push_back(toLowerAsciiAndWide(pin));
        }
    }
    detail::productionCertPinState() = std::move(sanitized);
}

inline WeChatCertPinPolicy getProductionWeChatCertPinPolicy() {
    std::lock_guard<std::mutex> lock(detail::productionCertPinMutex());
    return detail::productionCertPinState();
}

inline void resetWeChatCertPinPolicy() {
    std::lock_guard<std::mutex> lock(detail::productionCertPinMutex());
    detail::productionCertPinState() = defaultProductionWeChatCertPinPolicy();
}

struct WeChatSignerPolicyInput {
    std::wstring subjectName;
    std::wstring organizationName;
    std::wstring sha256Thumbprint;
    std::vector<std::wstring> chainSha256Thumbprints;
    bool hasCodeSigningEku = false;
    WeChatExecutableVersionInfo versionInfo;
};

inline bool isTrustedWeChatSignerPolicy(const WeChatSignerPolicyInput& input,
                                        const WeChatCertPinPolicy& pinPolicy) {
    if (!input.hasCodeSigningEku) {
        return false;
    }
    if (!isTrustedTencentSignerName(input.subjectName, input.organizationName)) {
        return false;
    }
    if (!isValidSha256Hex(input.sha256Thumbprint)) {
        return false;
    }
    if (pinPolicy.requirePin || !pinPolicy.pinnedSha256Thumbprints.empty()) {
        if (pinPolicy.pinnedSha256Thumbprints.empty()) {
            return false; // requirePin 下空名单 fail-closed
        }
        auto matchesAnyPin = [&](std::wstring_view candidate) -> bool {
            if (!isValidSha256Hex(candidate)) {
                return false;
            }
            const std::wstring low = toLowerAsciiAndWide(candidate);
            for (const auto& pin : pinPolicy.pinnedSha256Thumbprints) {
                if (isValidSha256Hex(pin) && toLowerAsciiAndWide(pin) == low) {
                    return true;
                }
            }
            return false;
        };
        bool matchedPin = matchesAnyPin(input.sha256Thumbprint);
        if (!matchedPin && !pinPolicy.matchLeafOnly) {
            for (const auto& chainThumb : input.chainSha256Thumbprints) {
                if (matchesAnyPin(chainThumb)) {
                    matchedPin = true;
                    break;
                }
            }
        }
        if (!matchedPin) {
            return false;
        }
    }
    return isTrustedWeChatVersionInfo(input.versionInfo);
}

inline bool isTrustedWeChatSignerPolicy(const WeChatSignerPolicyInput& input) {
    return isTrustedWeChatSignerPolicy(input, getProductionWeChatCertPinPolicy());
}

inline bool isTrustedWeChatSignerPolicy(const WeChatSignerPolicyInput& input,
                                        const std::vector<std::wstring>& pinnedThumbprints) {
    WeChatCertPinPolicy policy;
    policy.pinnedSha256Thumbprints = pinnedThumbprints;
    policy.requirePin = true;
    policy.matchLeafOnly = true;
    return isTrustedWeChatSignerPolicy(input, policy);
}

struct WeChatDirectorySecuritySnapshot {
    bool hasReparsePoint = false;
    bool ownerIsPrivileged = false;
    bool hasDacl = false;
    bool nonPrivilegedCanWrite = false;
};

// 目录/文件受保护性判定（用于阻止用户可写固定盘目录与 DLL 侧载）：
// 必须无重解析点（拒绝符号链接/联接点）、属主为 SYSTEM/Administrators/TrustedInstaller、存在显式 DACL 且拒绝普通用户写入/修改。
inline bool isProtectedInstallDirectorySecurity(const WeChatDirectorySecuritySnapshot& sec) noexcept {
    return !sec.hasReparsePoint && sec.ownerIsPrivileged && sec.hasDacl && !sec.nonPrivilegedCanWrite;
}

// 微信安装路径可信校验：
// 1) 系统盘（如 C:）严格白名单：仅接受 <SystemDrive>:\Program Files\Tencent\{Weixin,WeChat}\... 与 Program Files (x86)；
// 2) 非系统本地数据盘（如 D: / E:）支持合法自定义安装路径（如 D:\Program Files\Tencent\Weixin\Weixin.exe、D:\Software\Weixin\Weixin.exe、E:\WeChat\3.9.10.27\WeChat.exe），
//    但必须位于 Weixin/WeChat 目录（含可选版本号子目录）下；
// 3) 全盘统一拒绝尾点/尾空格别名（Users. / Program Files.）、8.3 短名（~）、ADS 冒号、UNC/设备路径，
//    以及用户可写/临时/系统/非微信腾讯产品目录段（users/appdata/temp/tmp/downloads/desktop/documents/programdata/windows/qq/wemeet 等）。
inline bool isTrustedWeChatInstallPath(std::wstring_view exePath, wchar_t protectedDrive = L'c') {
    // 若来自 GetFinalPathNameByHandleW 的 \\?\C:\... 规范化本地路径，先剥离 \\?\ 前缀；拒绝 \\?\UNC\ 与网络路径
    if (exePath.starts_with(L"\\\\?\\")) {
        exePath.remove_prefix(4);
    }
    if (exePath.size() < 6) {
        return false;
    }
    const bool hasDrivePrefix =
        ((exePath[0] >= L'A' && exePath[0] <= L'Z') || (exePath[0] >= L'a' && exePath[0] <= L'z')) &&
        exePath[1] == L':' && (exePath[2] == L'\\' || exePath[2] == L'/');
    if (!hasDrivePrefix) {
        return false;
    }
    // 拒绝驱动器号之后包含冒号（ADS 备用数据流）
    if (exePath.find(L':', 2) != std::wstring_view::npos) {
        return false;
    }
    const wchar_t driveLower =
        (exePath[0] >= L'A' && exePath[0] <= L'Z') ? static_cast<wchar_t>(exePath[0] - L'A' + L'a') : exePath[0];
    const wchar_t expectedDrive = (protectedDrive >= L'A' && protectedDrive <= L'Z')
                                      ? static_cast<wchar_t>(protectedDrive - L'A' + L'a')
                                      : protectedDrive;

    std::wstring norm;
    norm.reserve(exePath.size());
    bool prevSlash = false;
    for (wchar_t ch : exePath) {
        wchar_t c = (ch == L'/') ? L'\\' : ch;
        if (c == L'\\') {
            if (prevSlash) continue;
            prevSlash = true;
        } else {
            prevSlash = false;
        }
        norm.push_back(c);
    }
    norm = toLowerAsciiAndWide(norm);

    const size_t lastSlash = norm.find_last_of(L'\\');
    if (lastSlash == std::wstring::npos || lastSlash <= 2 || lastSlash + 1 >= norm.size()) {
        return false;
    }
    const std::wstring_view fileName = std::wstring_view(norm).substr(lastSlash + 1);
    if (fileName != L"weixin.exe" && fileName != L"wechat.exe") {
        return false;
    }

    // 拆解目录段并拒绝任何 "." / ".."、尾点/尾空格别名（如 Users.）、8.3 短名（~）
    std::vector<std::wstring_view> dirSegments;
    size_t pos = 3;
    while (pos < lastSlash) {
        size_t next = norm.find(L'\\', pos);
        if (next == std::wstring::npos || next > lastSlash) {
            next = lastSlash;
        }
        if (next > pos) {
            const std::wstring_view seg = std::wstring_view(norm).substr(pos, next - pos);
            if (seg == L"." || seg == L".." || seg.back() == L'.' || seg.back() == L' ' ||
                seg.find(L'~') != std::wstring_view::npos) {
                return false;
            }
            dirSegments.push_back(seg);
        }
        pos = next + 1;
    }

    const bool isSystemDrive = (expectedDrive != L'\0' && driveLower == expectedDrive);
    if (isSystemDrive) {
        // 系统盘严格白名单：
        //   [0] == "program files" 或 "program files (x86)"
        //   [1] == "tencent"
        //   [2] == "weixin" 或 "wechat"
        //   [3..] 可选版本号子目录（如 4.0.3.22，最多允许 2 层子目录）
        if (dirSegments.size() < 3 || dirSegments.size() > 5) {
            return false;
        }
        const bool isProtectedProgramFiles =
            (dirSegments[0] == L"program files" || dirSegments[0] == L"program files (x86)");
        if (!isProtectedProgramFiles) {
            return false;
        }
        if (dirSegments[1] != L"tencent") {
            return false;
        }
        if (dirSegments[2] != L"weixin" && dirSegments[2] != L"wechat") {
            return false;
        }
        return true;
    }

    // 非系统本地数据盘（如 D: / E:）仅允许标准受保护软件安装根目录下的微信安装路径，
    // 拒绝任意工作/游戏/临时目录（如 D:\Work\Weixin、D:\Games\wechat）；
    // Windows 实机路径还会进一步校验无重解析点以及目录/文件属主与 ACL（拒普通用户可写）。
    if (dirSegments.empty() || dirSegments.size() > 6) {
        return false;
    }
    static constexpr std::wstring_view kAllowedCustomRoots[] = {
        L"program files",
        L"program files (x86)",
        L"tencent",
        L"software",
        L"apps",
        L"applications",
        L"programs",
        L"weixin",
        L"wechat",
    };
    bool validCustomRoot = false;
    for (auto root : kAllowedCustomRoots) {
        if (dirSegments[0] == root) {
            validCustomRoot = true;
            break;
        }
    }
    if (!validCustomRoot) {
        return false;
    }
    static constexpr std::wstring_view kForbiddenCustomSegments[] = {
        L"users",       L"appdata",   L"temp",     L"tmp",      L"downloads", L"desktop",
        L"documents",   L"programdata", L"windows", L"system32", L"syswow64",  L"public",
        L"$recycle.bin", L"qq",       L"wemeet",   L"tim",      L"wecom",     L"wxwork",
    };
    for (auto seg : dirSegments) {
        for (auto bad : kForbiddenCustomSegments) {
            if (seg == bad) {
                return false;
            }
        }
    }
    auto isWeChatFolder = [](std::wstring_view seg) noexcept {
        return seg == L"weixin" || seg == L"wechat";
    };
    auto isVersionFolder = [](std::wstring_view seg) noexcept {
        if (seg.empty()) return false;
        bool hasDigit = false;
        for (wchar_t ch : seg) {
            if (ch >= L'0' && ch <= L'9') {
                hasDigit = true;
            } else if (ch != L'.' && ch != L'_' && ch != L'-') {
                return false;
            }
        }
        return hasDigit;
    };
    if (isWeChatFolder(dirSegments.back())) {
        return true;
    }
    if (dirSegments.size() >= 2 && isWeChatFolder(dirSegments[dirSegments.size() - 2]) &&
        isVersionFolder(dirSegments.back())) {
        return true;
    }
    return false;
}

// 构造直接拉起已验证微信可执行文件的受控命令行（单次解析后直接 CreateProcessW，消除 ShellExecuteW 二次解析 TOCTOU）
inline std::wstring buildDirectWeixinProtocolCommandLine(std::wstring_view canonicalExePath,
                                                         wchar_t protectedDrive = L'c') {
    if (canonicalExePath.empty() || !isTrustedWeChatInstallPath(canonicalExePath, protectedDrive)) {
        return {};
    }
    std::wstring cmd;
    cmd.reserve(canonicalExePath.size() + 16);
    cmd.push_back(L'"');
    cmd.append(canonicalExePath);
    cmd.append(L"\" \"weixin://\"");
    return cmd;
}

inline WeixinProtocolValidation validateWeixinProtocolCommand(std::wstring_view rawCommand,
                                                              wchar_t protectedDrive = L'c') {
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
    if (!isTrustedWeChatInstallPath(exePath, protectedDrive)) {
        out.reason = L"weixin:// 协议目标路径不在可信微信安装目录";
        return out;
    }

    out.valid = true;
    out.executablePath = std::move(exePath);
    out.reason = L"已通过 weixin:// 协议路径与格式校验";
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

// ---- 可取消无锁休眠等待控制器（供 AccessibilityGate 生产路径与跨平台单测共用） ----
// 等待期间通过 condition_variable::wait_for 释放互斥锁，pollFn 执行期间亦不持有锁；
// 任意线程调用 cancel() 后所有在途等待在亚毫秒级立即唤醒返回 false，绝不阻塞退出或配置更新。
class GateWaitController {
public:
    uint64_t beginWait() const noexcept {
        std::lock_guard<std::mutex> lk(mu_);
        return cancelEpoch_;
    }

    void cancel() noexcept {
        {
            std::lock_guard<std::mutex> lk(mu_);
            ++cancelEpoch_;
        }
        cv_.notify_all();
    }

    bool isCancelled(uint64_t epoch) const noexcept {
        std::lock_guard<std::mutex> lk(mu_);
        return cancelEpoch_ != epoch;
    }

    // 返回 true 表示完整等待了该时间片且未被取消；返回 false 表示已收到取消唤醒
    bool waitSlice(uint64_t epoch, std::chrono::milliseconds duration) const {
        if (duration.count() <= 0) {
            return !isCancelled(epoch);
        }
        std::unique_lock<std::mutex> lk(mu_);
        const bool cancelled = cv_.wait_for(lk, duration, [&]() { return cancelEpoch_ != epoch; });
        return !cancelled;
    }

    // 在 totalTimeout 预算内按 slice 间隔轮询 pollFn()，等待与 pollFn() 执行全程不持有外部共享锁。
    // pollFn() 返回 true 且期间未被取消时立即返回 true；超时或收到 cancel() 立即返回 false。
    template <typename PollFn>
    bool waitUntil(uint64_t epoch,
                   std::chrono::milliseconds totalTimeout,
                   std::chrono::milliseconds slice,
                   PollFn&& pollFn) const {
        const auto deadline = std::chrono::steady_clock::now() + totalTimeout;
        const auto step = (slice.count() > 0) ? slice : std::chrono::milliseconds(10);
        while (true) {
            if (isCancelled(epoch)) {
                return false;
            }
            if (pollFn()) {
                return !isCancelled(epoch);
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                return false;
            }
            const auto remain = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
            const auto waitDur = (remain < step) ? remain : step;
            if (waitDur.count() <= 0) {
                return false;
            }
            if (!waitSlice(epoch, waitDur)) {
                return false;
            }
        }
    }

private:
    mutable std::mutex mu_;
    mutable std::condition_variable cv_;
    uint64_t cancelEpoch_ = 0;
};

} // namespace island::im::wechat4
