#include "im_uia_reader.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <set>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <ole2.h>
#include <oleauto.h>
#include <psapi.h>
#include <UIAutomation.h>
#include <wrl/client.h>
#include "utf8_util.h"
#endif

namespace island::im_aggregator {

namespace {

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string cleanText(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    bool prevSpace = false;
    for (unsigned char ch : sv) {
        if (ch < 0x20u || ch == 0x7Fu) {
            if (!out.empty() && !prevSpace) {
                out.push_back(' ');
                prevSpace = true;
            }
            continue;
        }
        if (ch == ' ') {
            if (!out.empty() && !prevSpace) {
                out.push_back(' ');
                prevSpace = true;
            }
        } else {
            out.push_back(static_cast<char>(ch));
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

std::string normalizeConversationKey(ImSource source, std::string_view conv) {
    std::string key(sourceToString(source));
    key.push_back(':');
    const std::string cleaned = cleanText(conv);
    for (unsigned char ch : cleaned) {
        key.push_back(ch < 128u ? static_cast<char>(std::tolower(ch)) : static_cast<char>(ch));
    }
    return key;
}

bool isAllDigits(std::string_view sv) noexcept {
    if (sv.empty()) return false;
    for (unsigned char ch : sv) {
        if (!std::isdigit(ch)) return false;
    }
    return true;
}

std::optional<uint32_t> parseBoundedUint(std::string_view digits) noexcept {
    if (!isAllDigits(digits) || digits.size() > 4) return std::nullopt;
    uint32_t val = 0;
    for (char ch : digits) {
        val = val * 10u + static_cast<uint32_t>(ch - '0');
    }
    if (val == 0 || val > 9999u) return std::nullopt;
    return val;
}

/// 识别并提取独立未读徽章文本（例如 "3"、"99+"、"3条新消息"、"2条未读"、"[5条]"、"(4)"、"2 unread"）。
std::optional<uint32_t> parseUnreadBadgeToken(std::string_view raw) {
    std::string s = cleanText(raw);
    if (s.empty()) return std::nullopt;

    // 去除成对括号包裹：[...], (...), （...）
    auto stripBrackets = [](std::string& text) {
        if (text.size() >= 2 &&
            ((text.front() == '[' && text.back() == ']') || (text.front() == '(' && text.back() == ')'))) {
            text = cleanText(std::string_view(text).substr(1, text.size() - 2));
        } else if (text.size() >= 6 && text.starts_with("（") && text.ends_with("）")) {
            text = cleanText(std::string_view(text).substr(3, text.size() - 6));
        }
    };
    stripBrackets(s);
    if (s.empty()) return std::nullopt;

    if (s == "99+" || s == "99+条" || s == "99+条未读" || s == "99+条新消息") {
        return 99u;
    }
    if (auto direct = parseBoundedUint(s)) {
        return direct;
    }

    // 处理前缀数字 + 常见未读后缀
    size_t numEnd = 0;
    while (numEnd < s.size() && std::isdigit(static_cast<unsigned char>(s[numEnd]))) {
        ++numEnd;
    }
    if (numEnd > 0) {
        std::string_view numPart(s.data(), numEnd);
        size_t restStart = numEnd;
        bool plusSuffix = false;
        if (restStart < s.size() && s[restStart] == '+') {
            plusSuffix = true;
            ++restStart;
        }
        std::string rest = toLowerAscii(cleanText(std::string_view(s).substr(restStart)));
        if (rest.empty() && plusSuffix) {
            return parseBoundedUint(numPart);
        }
        if (rest == "条" || rest == "条未读" || rest == "条新消息" || rest == "条消息" || rest == "unread" ||
            rest == "new" || rest == "new message" || rest == "new messages" || rest == "unread message" ||
            rest == "unread messages") {
            return parseBoundedUint(numPart);
        }
    }
    return std::nullopt;
}

bool isTimestampToken(std::string_view raw) {
    const std::string s = cleanText(raw);
    if (s.empty()) return false;
    // HH:MM
    if ((s.size() == 4 || s.size() == 5) && s.contains(':')) {
        const auto colon = s.find(':');
        if (colon >= 1 && colon <= 2 && s.size() - colon - 1 == 2 &&
            isAllDigits(std::string_view(s).substr(0, colon)) && isAllDigits(std::string_view(s).substr(colon + 1))) {
            return true;
        }
    }
    // MM/DD or YY/MM/DD or YYYY/MM/DD
    if (s.size() >= 3 && s.size() <= 10 && s.contains('/')) {
        bool allDateChars = true;
        for (unsigned char ch : s) {
            if (!std::isdigit(ch) && ch != '/') {
                allDateChars = false;
                break;
            }
        }
        if (allDateChars) return true;
    }
    const std::string low = toLowerAscii(s);
    return s == "昨天" || s == "前天" || s == "刚刚" || s == "星期一" || s == "星期二" || s == "星期三" ||
           s == "星期四" || s == "星期五" || s == "星期六" || s == "星期日" || s == "星期天" || low == "yesterday" ||
           low == "just now";
}

bool isNoiseTagToken(std::string_view raw) {
    const std::string s = cleanText(raw);
    return s == "已置顶" || s == "置顶" || s == "消息免打扰" || s == "[消息免打扰]" || s == "免打扰" || s == "静音" ||
           s == "已静音";
}

/// 从单行组合文本中提取内联未读标记并拆出前后段（如 "张三 3条新消息 晚上一起吃饭吗 14:20"）。
struct InlineUnreadMatch {
    size_t start = std::string::npos;
    size_t len = 0;
    uint32_t unreadCount = 0;
};

std::optional<InlineUnreadMatch> findInlineUnreadMarker(std::string_view text) {
    constexpr std::string_view kSuffixes[] = {"条新消息", "条未读", "条消息", "条", " unread", " new messages"};
    for (size_t i = 0; i < text.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(text[i]))) continue;
        size_t j = i;
        while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) {
            ++j;
        }
        auto parsed = parseBoundedUint(text.substr(i, j - i));
        if (!parsed) {
            i = j;
            continue;
        }
        size_t k = j;
        if (k < text.size() && text[k] == '+') ++k;
        // 跳过数字与后缀间可选空格
        size_t sfxPos = k;
        while (sfxPos < text.size() && text[sfxPos] == ' ')
            ++sfxPos;
        for (const auto sfx : kSuffixes) {
            const bool matchAtK =
                (text.size() - k >= sfx.size() && toLowerAscii(text.substr(k, sfx.size())) == toLowerAscii(sfx));
            const bool matchAtSfx = (text.size() - sfxPos >= sfx.size() &&
                                     toLowerAscii(text.substr(sfxPos, sfx.size())) == toLowerAscii(sfx));
            if (matchAtK || matchAtSfx) {
                size_t matchStart = i;
                size_t matchEnd = (matchAtK ? k : sfxPos) + sfx.size();
                if (matchStart > 0 && (text[matchStart - 1] == '[' || text[matchStart - 1] == '(')) {
                    if (matchEnd < text.size() && (text[matchEnd] == ']' || text[matchEnd] == ')')) {
                        --matchStart;
                        ++matchEnd;
                    }
                }
                return InlineUnreadMatch{matchStart, matchEnd - matchStart, *parsed};
            }
        }
        // 匹配括号未读数："(3)" 或 "[3]"（要求前缀有空格）
        if (i > 0 && (text[i - 1] == '(' || text[i - 1] == '[') && k < text.size() &&
            ((text[i - 1] == '(' && text[k] == ')') || (text[i - 1] == '[' && text[k] == ']'))) {
            return InlineUnreadMatch{i - 1, (k - i) + 2, *parsed};
        }
        i = j;
    }
    return std::nullopt;
}

std::string stripTrailingTimestamp(std::string text) {
    text = cleanText(text);
    const auto lastSpace = text.find_last_of(' ');
    if (lastSpace != std::string::npos) {
        std::string_view tail = std::string_view(text).substr(lastSpace + 1);
        if (isTimestampToken(tail)) {
            return cleanText(std::string_view(text).substr(0, lastSpace));
        }
    }
    return text;
}

std::string stripLeadingTimestampAndNoise(std::string text) {
    text = cleanText(text);
    for (int iter = 0; iter < 3; ++iter) {
        const auto sp = text.find(' ');
        if (sp == std::string::npos) {
            if (isTimestampToken(text) || isNoiseTagToken(text)) return {};
            break;
        }
        std::string_view head = std::string_view(text).substr(0, sp);
        if (isTimestampToken(head) || isNoiseTagToken(head)) {
            text = cleanText(std::string_view(text).substr(sp + 1));
            continue;
        }
        break;
    }
    return text;
}

std::vector<std::string> splitSegments(std::string_view raw) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start < raw.size()) {
        size_t pos = start;
        while (pos < raw.size() && raw[pos] != '\n' && raw[pos] != '\r' && raw[pos] != '\t') {
            ++pos;
        }
        std::string seg = cleanText(raw.substr(start, pos - start));
        if (!seg.empty()) {
            out.push_back(std::move(seg));
        }
        start = pos + 1;
    }
    return out;
}

} // namespace

ImSource uiaSourceFromProcessName(std::string_view processName) noexcept {
    std::string s = toLowerAscii(cleanText(processName));
    const auto slash = s.find_last_of("\\/");
    if (slash != std::string::npos) s = s.substr(slash + 1);
    if (s.size() > 4 && s.ends_with(".exe")) s.resize(s.size() - 4);
    if (s == "wechat" || s == "weixin") return ImSource::WeChat;
    if (s == "dingtalk") return ImSource::DingTalk;
    if (s == "feishu" || s == "lark") return ImSource::Feishu;
    return ImSource::Unknown;
}

std::optional<UiaParsedConversation> parseUiaListItem(const UiaRawListItem& raw) {
    if (raw.source == ImSource::Unknown) return std::nullopt;

    std::vector<std::string> tokens;
    for (const auto& child : raw.childTexts) {
        auto segs = splitSegments(child);
        for (auto& seg : segs) {
            tokens.push_back(std::move(seg));
        }
    }
    if (tokens.empty() && !raw.name.empty()) {
        tokens = splitSegments(raw.name);
    }
    if (tokens.empty()) return std::nullopt;

    UiaParsedConversation out{};
    out.source = raw.source;
    out.pid = raw.pid;
    out.hwnd = raw.hwnd;

    // 情况 1：仅有单条组合文本（常见于微信 PC / Electron ListItem 的 Name）
    if (tokens.size() == 1) {
        std::string line = tokens.front();
        if (auto m = findInlineUnreadMarker(line)) {
            out.unreadCount = m->unreadCount;
            std::string before = stripTrailingTimestamp(line.substr(0, m->start));
            std::string after = stripTrailingTimestamp(stripLeadingTimestampAndNoise(line.substr(m->start + m->len)));
            out.conversation = stripLeadingTimestampAndNoise(before);
            out.bodyPreview = after;
        } else {
            // 无明确未读标记时，尝试按空格拆分（若仅有 1 段则视为会话名）
            line = stripTrailingTimestamp(line);
            const auto firstSpace = line.find(' ');
            if (firstSpace != std::string::npos) {
                out.conversation = cleanText(std::string_view(line).substr(0, firstSpace));
                out.bodyPreview = stripLeadingTimestampAndNoise(line.substr(firstSpace + 1));
            } else {
                out.conversation = line;
            }
        }
        if (out.conversation.empty()) return std::nullopt;
        return out;
    }

    // 情况 2：多段文本（子 Text 节点或换行分隔）
    std::vector<std::string> contentTokens;
    for (const auto& tok : tokens) {
        if (isTimestampToken(tok) || isNoiseTagToken(tok)) continue;
        if (auto badge = parseUnreadBadgeToken(tok)) {
            out.unreadCount = std::max(out.unreadCount, *badge);
            continue;
        }
        contentTokens.push_back(tok);
    }

    if (contentTokens.empty()) return std::nullopt;

    // 首段为会话名（若首段仍内嵌未读标记则剥离）
    std::string conv = contentTokens.front();
    if (auto m = findInlineUnreadMarker(conv)) {
        out.unreadCount = std::max(out.unreadCount, m->unreadCount);
        std::string before = cleanText(conv.substr(0, m->start));
        std::string after = stripLeadingTimestampAndNoise(conv.substr(m->start + m->len));
        conv = before.empty() ? conv : before;
        if (!after.empty() && contentTokens.size() == 1) {
            out.bodyPreview = after;
        }
    }
    out.conversation = stripTrailingTimestamp(conv);

    // 其余段拼接为消息正文（剥离尾部时间与内联未读标记）
    std::string body;
    for (size_t i = 1; i < contentTokens.size(); ++i) {
        std::string seg = contentTokens[i];
        if (auto m = findInlineUnreadMarker(seg)) {
            out.unreadCount = std::max(out.unreadCount, m->unreadCount);
            std::string before = cleanText(seg.substr(0, m->start));
            std::string after = cleanText(seg.substr(m->start + m->len));
            seg = before.empty() ? after : (after.empty() ? before : before + " " + after);
        }
        seg = stripTrailingTimestamp(stripLeadingTimestampAndNoise(seg));
        if (seg.empty()) continue;
        if (!body.empty()) body.push_back(' ');
        body += seg;
    }
    if (!body.empty()) {
        out.bodyPreview = std::move(body);
    }

    if (out.conversation.empty()) return std::nullopt;
    return out;
}

std::vector<ImMessageInput> UiaConversationTracker::diffAndCollect(const std::vector<UiaParsedConversation>& observed,
                                                                   int64_t timestampSec) {
    std::vector<ImMessageInput> emitted;
    for (const auto& item : observed) {
        if (item.source == ImSource::Unknown || item.conversation.empty()) continue;
        const std::string key = normalizeConversationKey(item.source, item.conversation);
        auto it = watermarks_.find(key);

        bool shouldEmit = false;
        if (it == watermarks_.end()) {
            // 首次观测：仅在存在未读消息时投递
            if (item.unreadCount > 0) {
                shouldEmit = true;
            }
            if (watermarks_.size() >= kMaxTrackedConversations) {
                watermarks_.erase(watermarks_.begin());
            }
            watermarks_.emplace(key, Watermark{item.source, item.unreadCount, item.bodyPreview});
        } else {
            auto& prev = it->second;
            if (item.unreadCount == 0) {
                // 会话已读：重置水位，不投递
                prev.unreadCount = 0;
                prev.bodyPreview = item.bodyPreview;
            } else if (item.unreadCount > prev.unreadCount) {
                // 未读数严格递增：投递新消息事件
                shouldEmit = true;
                prev.unreadCount = item.unreadCount;
                prev.bodyPreview = item.bodyPreview;
            } else if (item.unreadCount == prev.unreadCount && !item.bodyPreview.empty() &&
                       item.bodyPreview != prev.bodyPreview) {
                // 未读数不变（例如 99+ 封顶或单条更新）但正文变化：投递刷新事件
                shouldEmit = true;
                prev.bodyPreview = item.bodyPreview;
            } else if (item.unreadCount < prev.unreadCount) {
                // 未读数减少（部分已读）：下调水位，不重复投递
                prev.unreadCount = item.unreadCount;
                prev.bodyPreview = item.bodyPreview;
            }
        }

        if (shouldEmit) {
            ImMessageInput msg{};
            msg.source = item.source;
            msg.appId = std::string(sourceToString(item.source));
            msg.appName = std::string(sourceDisplayName(item.source));
            msg.conversation = item.conversation;
            msg.title = item.conversation;
            msg.body = item.bodyPreview.empty() ? "收到一条新消息" : item.bodyPreview;
            msg.timestampSec = timestampSec;
            msg.pid = item.pid;
            msg.hwnd = item.hwnd;
            emitted.push_back(std::move(msg));
        }
    }
    return emitted;
}

void UiaConversationTracker::clear() {
    watermarks_.clear();
}

void UiaConversationTracker::clearSource(ImSource source) {
    for (auto it = watermarks_.begin(); it != watermarks_.end();) {
        if (it->second.source == source) {
            it = watermarks_.erase(it);
        } else {
            ++it;
        }
    }
}

#ifdef _WIN32

namespace {

using Microsoft::WRL::ComPtr;

struct ScopedBstr {
    BSTR value = nullptr;
    ScopedBstr() = default;
    ~ScopedBstr() {
        if (value) SysFreeString(value);
    }
    ScopedBstr(const ScopedBstr&) = delete;
    ScopedBstr& operator=(const ScopedBstr&) = delete;
    BSTR* put() noexcept {
        if (value) {
            SysFreeString(value);
            value = nullptr;
        }
        return &value;
    }
};

std::string wideToUtf8Win32(const wchar_t* wstr, int wlen = -1) {
    if (!wstr || wlen == 0) return {};
    const std::wstring_view view =
        (wlen < 0) ? std::wstring_view(wstr) : std::wstring_view(wstr, static_cast<size_t>(wlen));
    return ::island::wideToUtf8(view);
}

std::string bstrToUtf8(BSTR bstr) {
    if (!bstr) return {};
    const UINT len = SysStringLen(bstr);
    if (len == 0) return {};
    return wideToUtf8Win32(bstr, static_cast<int>(len));
}

bool isWindowCloaked(HWND hwnd) noexcept {
    BOOL cloaked = FALSE;
    const HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return SUCCEEDED(hr) && cloaked != FALSE;
}

std::string queryProcessBaseName(DWORD pid) {
    if (pid == 0) return {};
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};
    wchar_t path[1024]{};
    DWORD len = ARRAYSIZE(path);
    const BOOL ok = QueryFullProcessImageNameW(proc, 0, path, &len);
    CloseHandle(proc);
    if (!ok || len == 0) return {};
    return wideToUtf8Win32(path, static_cast<int>(len));
}

struct TargetImWindow {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    ImSource source = ImSource::Unknown;
};

struct EnumTargetContext {
    ImAggregatorConfig cfg{};
    std::vector<TargetImWindow> targets;
    std::set<std::pair<int, DWORD>> seenSourcePid;
};

BOOL CALLBACK enumImWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumTargetContext*>(lParam);
    if (!ctx || !hwnd) return TRUE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || isWindowCloaked(hwnd)) return TRUE;

    RECT rc{};
    if (!GetWindowRect(hwnd, &rc) || (rc.right - rc.left) < 160 || (rc.bottom - rc.top) < 120) {
        return TRUE;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return TRUE;

    const std::string procPath = queryProcessBaseName(pid);
    const ImSource src = uiaSourceFromProcessName(procPath);
    if (src == ImSource::Unknown || !ctx->cfg.isSourceEnabled(src)) return TRUE;

    const auto key = std::pair<int, DWORD>{static_cast<int>(src), pid};
    if (ctx->seenSourcePid.contains(key)) return TRUE;
    ctx->seenSourcePid.insert(key);
    ctx->targets.push_back(TargetImWindow{hwnd, pid, src});
    return ctx->targets.size() < 8 ? TRUE : FALSE;
}

void collectListItemChildTexts(IUIAutomationTreeWalker* walker, IUIAutomationCacheRequest* cacheReq,
                               IUIAutomationElement* listItem, int depth, int& visitedNodes,
                               std::vector<std::string>& outTexts) {
    if (!walker || !cacheReq || !listItem || depth > ImUiaBodyCapturer::kMaxTreeDepth ||
        visitedNodes >= ImUiaBodyCapturer::kMaxNodesPerWindow || outTexts.size() >= 6) {
        return;
    }

    ComPtr<IUIAutomationElement> child;
    if (FAILED(walker->GetFirstChildElementBuildCache(listItem, cacheReq, &child)) || !child) {
        return;
    }
    while (child && visitedNodes < ImUiaBodyCapturer::kMaxNodesPerWindow && outTexts.size() < 6) {
        ++visitedNodes;
        BOOL offscreen = FALSE;
        (void)child->get_CachedIsOffscreen(&offscreen);
        CONTROLTYPEID ctrlType = 0;
        (void)child->get_CachedControlType(&ctrlType);
        if (!offscreen) {
            if (ctrlType == UIA_TextControlTypeId || ctrlType == UIA_EditControlTypeId) {
                ScopedBstr name;
                if (SUCCEEDED(child->get_CachedName(name.put()))) {
                    std::string text = cleanText(bstrToUtf8(name.value));
                    if (!text.empty()) {
                        outTexts.push_back(std::move(text));
                    }
                }
            } else if (depth + 1 <= ImUiaBodyCapturer::kMaxTreeDepth &&
                       (ctrlType == UIA_PaneControlTypeId || ctrlType == UIA_GroupControlTypeId ||
                        ctrlType == UIA_CustomControlTypeId)) {
                collectListItemChildTexts(walker, cacheReq, child.Get(), depth + 1, visitedNodes, outTexts);
            }
        }
        ComPtr<IUIAutomationElement> next;
        if (FAILED(walker->GetNextSiblingElementBuildCache(child.Get(), cacheReq, &next))) {
            break;
        }
        child = std::move(next);
    }
}

void scanWindowUiaBounded(IUIAutomation* uia, IUIAutomationTreeWalker* walker, IUIAutomationCacheRequest* cacheReq,
                          const TargetImWindow& target, std::vector<UiaParsedConversation>& outParsed) {
    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandleBuildCache(target.hwnd, cacheReq, &root)) || !root) {
        return;
    }

    struct StackNode {
        ComPtr<IUIAutomationElement> elem;
        int depth = 0;
    };
    std::deque<StackNode> bfs;
    bfs.push_back(StackNode{root, 0});

    int visitedNodes = 0;
    int collectedItems = 0;
    constexpr int kMaxItemsPerWindow = 24;

    while (!bfs.empty() && visitedNodes < ImUiaBodyCapturer::kMaxNodesPerWindow &&
           collectedItems < kMaxItemsPerWindow) {
        auto current = std::move(bfs.front());
        bfs.pop_front();
        if (!current.elem || current.depth >= ImUiaBodyCapturer::kMaxTreeDepth) continue;

        ComPtr<IUIAutomationElement> child;
        if (FAILED(walker->GetFirstChildElementBuildCache(current.elem.Get(), cacheReq, &child)) || !child) {
            continue;
        }

        while (child && visitedNodes < ImUiaBodyCapturer::kMaxNodesPerWindow && collectedItems < kMaxItemsPerWindow) {
            ++visitedNodes;
            BOOL offscreen = FALSE;
            (void)child->get_CachedIsOffscreen(&offscreen);
            CONTROLTYPEID ctrlType = 0;
            (void)child->get_CachedControlType(&ctrlType);

            if (!offscreen) {
                if (ctrlType == UIA_ListItemControlTypeId) {
                    UiaRawListItem raw{};
                    raw.source = target.source;
                    raw.pid = static_cast<uint32_t>(target.pid);
                    raw.hwnd = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(target.hwnd));
                    ScopedBstr itemName;
                    if (SUCCEEDED(child->get_CachedName(itemName.put()))) {
                        raw.name = bstrToUtf8(itemName.value);
                    }
                    collectListItemChildTexts(walker, cacheReq, child.Get(), current.depth + 1, visitedNodes,
                                              raw.childTexts);
                    if (auto parsed = parseUiaListItem(raw)) {
                        outParsed.push_back(std::move(*parsed));
                        ++collectedItems;
                    }
                } else if (current.depth + 1 < ImUiaBodyCapturer::kMaxTreeDepth &&
                           (ctrlType == UIA_ListControlTypeId || ctrlType == UIA_PaneControlTypeId ||
                            ctrlType == UIA_GroupControlTypeId || ctrlType == UIA_WindowControlTypeId ||
                            ctrlType == UIA_CustomControlTypeId || ctrlType == UIA_DocumentControlTypeId)) {
                    bfs.push_back(StackNode{child, current.depth + 1});
                }
            }

            ComPtr<IUIAutomationElement> next;
            if (FAILED(walker->GetNextSiblingElementBuildCache(child.Get(), cacheReq, &next))) {
                break;
            }
            child = std::move(next);
        }
    }
}

} // namespace

#endif // _WIN32

ImUiaBodyCapturer::~ImUiaBodyCapturer() {
    stop();
}

void ImUiaBodyCapturer::start(const ImAggregatorConfig& initialConfig) {
    {
        std::scoped_lock lock(configMutex_);
        config_ = initialConfig;
        ++configGeneration_;
    }
#ifdef _WIN32
    if (worker_.joinable()) {
        wakeCv_.notify_all();
        return;
    }
    wakeupCount_.store(0, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    worker_ = std::jthread([this](std::stop_token st) { workerLoop(st); });
#else
    running_.store(false, std::memory_order_release);
#endif
}

void ImUiaBodyCapturer::stop() {
    if (worker_.joinable()) {
        worker_.request_stop();
        wakeCv_.notify_all();
        worker_.join();
    }
    running_.store(false, std::memory_order_release);
}

void ImUiaBodyCapturer::updateConfig(const ImAggregatorConfig& config) {
    {
        std::scoped_lock lock(configMutex_);
        config_ = config;
        ++configGeneration_;
    }
    wakeCv_.notify_all();
}

std::vector<ImMessageInput> ImUiaBodyCapturer::drainMessages() {
    std::scoped_lock lock(queueMutex_);
    std::vector<ImMessageInput> out;
    out.reserve(pendingMessages_.size());
    while (!pendingMessages_.empty()) {
        out.push_back(std::move(pendingMessages_.front()));
        pendingMessages_.pop_front();
    }
    return out;
}

bool ImUiaBodyCapturer::running() const noexcept {
    return running_.load(std::memory_order_acquire);
}

uint64_t ImUiaBodyCapturer::wakeupCountForTest() const noexcept {
    return wakeupCount_.load(std::memory_order_acquire);
}

void ImUiaBodyCapturer::workerLoop(std::stop_token stopToken) {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comOwned = SUCCEEDED(comHr);

    ComPtr<IUIAutomation> uia;
    ComPtr<IUIAutomationTreeWalker> walker;
    ComPtr<IUIAutomationCacheRequest> cacheReq;

    auto ensureUiaReady = [&]() -> bool {
        if (uia && walker && cacheReq) return true;
        if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia) {
            return false;
        }
        ComPtr<IUIAutomation2> uia2;
        if (SUCCEEDED(uia.As(&uia2)) && uia2) {
            (void)uia2->put_ConnectionTimeout(1500);
            (void)uia2->put_TransactionTimeout(2500);
        }
        if (FAILED(uia->get_ControlViewWalker(&walker)) || !walker) {
            uia.Reset();
            return false;
        }
        if (FAILED(uia->CreateCacheRequest(&cacheReq)) || !cacheReq) {
            walker.Reset();
            uia.Reset();
            return false;
        }
        (void)cacheReq->AddProperty(UIA_NamePropertyId);
        (void)cacheReq->AddProperty(UIA_ControlTypePropertyId);
        (void)cacheReq->AddProperty(UIA_IsOffscreenPropertyId);
        (void)cacheReq->put_TreeScope(TreeScope_Element);
        return true;
    };

    auto isUiaTargetEnabled = [](const ImAggregatorConfig& c) noexcept {
        return c.enabled && c.uiaBodyCapture && (c.wechat || c.dingTalkEnabled || c.feishuEnabled);
    };

    UiaConversationTracker tracker;
    uint64_t observedGen = 0;

    while (!stopToken.stop_requested()) {
        ImAggregatorConfig cfg{};
        {
            std::unique_lock lock(configMutex_);
            if (!isUiaTargetEnabled(config_)) {
                wakeCv_.wait(lock, stopToken,
                             [&] { return configGeneration_ != observedGen && isUiaTargetEnabled(config_); });
                if (stopToken.stop_requested()) break;
                observedGen = configGeneration_;
                cfg = config_;
            } else {
                if (observedGen == configGeneration_) {
                    wakeCv_.wait_for(lock, stopToken, std::chrono::milliseconds(kDefaultPollIntervalMs),
                                     [&] { return configGeneration_ != observedGen; });
                    if (stopToken.stop_requested()) break;
                }
                observedGen = configGeneration_;
                cfg = config_;
                if (!isUiaTargetEnabled(cfg)) {
                    continue;
                }
            }
        }

        wakeupCount_.fetch_add(1, std::memory_order_relaxed);
        if (!ensureUiaReady()) {
            continue;
        }

        EnumTargetContext enumCtx{};
        enumCtx.cfg = cfg;
        EnumWindows(enumImWindowsProc, reinterpret_cast<LPARAM>(&enumCtx));
        if (enumCtx.targets.empty()) {
            continue;
        }

        std::vector<UiaParsedConversation> observed;
        observed.reserve(enumCtx.targets.size() * 8);
        for (const auto& target : enumCtx.targets) {
            if (stopToken.stop_requested()) break;
            try {
                scanWindowUiaBounded(uia.Get(), walker.Get(), cacheReq.Get(), target, observed);
            } catch (...) {
                // 目标窗口关闭或无障碍树临时不可用时优雅跳过
            }
        }

        if (observed.empty()) continue;

        const auto nowUnixSec =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        auto delta = tracker.diffAndCollect(observed, nowUnixSec);
        if (!delta.empty()) {
            std::scoped_lock lock(queueMutex_);
            for (auto& msg : delta) {
                if (pendingMessages_.size() >= kMaxQueuedMessages) {
                    pendingMessages_.pop_front();
                }
                pendingMessages_.push_back(std::move(msg));
            }
        }
    }

    cacheReq.Reset();
    walker.Reset();
    uia.Reset();
    if (comOwned) {
        CoUninitialize();
    }
#else
    (void)stopToken;
#endif
    running_.store(false, std::memory_order_release);
}

} // namespace island::im_aggregator
