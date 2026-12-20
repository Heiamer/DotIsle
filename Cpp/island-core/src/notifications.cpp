#include "notifications.h"
#include "i18n.h"
#include <map>
#include <regex>
#include <set>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>

namespace island {
using namespace winrt::Windows::UI::Notifications;
using namespace winrt::Windows::UI::Notifications::Management;
using namespace winrt::Windows::Foundation;

static double epoch() {
    return static_cast<double>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

static bool known(View kind) {
    return kind == L"timer" || kind == L"todo" || kind == L"automation" || kind == L"notice" || kind == L"device";
}

void Notifications::load(const Path& directory, unsigned days) {
    if (directory.empty()) return;
    history.load(directory / L"history.json", 16384, [](const Object& event) {
        require(known(field(event, L"kind")) && event.GetNamedNumber(L"t") >= 0,
                i18n::trError("island.notice.err.invalidHistory", L"历史记录格式无效"));
        for (auto key : {L"appId", L"appName", L"title", L"body", L"date", L"clock"})
            event.GetNamedString(key);
    });
    invalidate();
    prune(days);
}

void Notifications::prune(unsigned days) {
    if (!history.error.empty()) return;
    auto cutoff = epoch() - 86400. * std::clamp(days, 1u, 30u);
    Array next;
    for (auto event : history.items)
        if (event.GetObject().GetNamedNumber(L"t") >= cutoff) next.Append(event);
    while (next.Size() > 200)
        next.RemoveAt(0);
    if (next.Size() == history.items.Size()) return;
    try {
        history.commit(next);
        invalidate();
    } catch (...) {
        failure = i18n::tr("island.notice.err.clearFailed", L"历史记录清理失败");
    }
}

void Notifications::clear(View kind) {
    require(kind.empty() || known(kind), i18n::trError("island.notice.err.unknownKind", L"未知的通知分类"));
    Array next;
    if (!kind.empty())
        for (auto event : history.items)
            if (field(event.GetObject(), L"kind") != kind) next.Append(event);
    history.commit(next);
    invalidate();
    failure.clear();
}

Array Notifications::list() const {
    if (cachedList_ && cachedRevision_ == revision_) return cachedList_;
    Array events;
    for (unsigned index = history.items.Size(); index > 0; --index)
        events.Append(history.items.GetAt(index - 1));
    cachedList_ = events;
    cachedRevision_ = revision_;
    ++listRebuilds_;
    return cachedList_;
}

Text Notifications::record(View kind, const Activity& card, const Tasks& clock, bool unread) {
    if (!history.error.empty() || !known(kind)) return {};
    Text app = kind == L"timer"    ? i18n::tr("island.notice.app.timer", L"计时")
               : kind == L"todo"   ? i18n::tr("island.notice.app.todo", L"待办")
               : kind == L"device" ? i18n::tr("island.notice.app.device", L"设备")
                                   : card.title;
    auto id = kind == L"timer"        ? L"LyricIsland.Timer"
              : kind == L"todo"       ? L"LyricIsland.Todo"
              : kind == L"device"     ? L"LyricIsland.Device"
              : kind == L"automation" ? L"LyricIsland.AppRule"
                                      : card.id.c_str();
    auto recordId = uniqueId(L"h-");
    Object event;
    event.SetNamedValue(L"id", str(recordId));
    event.SetNamedValue(L"kind", str(kind));
    event.SetNamedValue(L"appId", str(id));
    event.SetNamedValue(L"appName", str(app));
    event.SetNamedValue(L"title", str(card.title));
    event.SetNamedValue(L"body", str(kind == L"device" ? card.value : card.detail));
    event.SetNamedValue(L"date", str(clock.today));
    event.SetNamedValue(L"clock", str(clock.now));
    event.SetNamedValue(L"t", num(epoch()));
    event.SetNamedValue(L"todoId", kind == L"todo" || kind == L"automation" ? str(card.id) : nil());
    event.SetNamedValue(L"unread", flag(unread));
    if (kind == L"notice") event.SetNamedValue(L"sourceId", str(card.id));
    Array next;
    for (unsigned index = history.items.Size() >= 200 ? history.items.Size() - 199 : 0; index < history.items.Size();
         ++index)
        next.Append(history.items.GetAt(index));
    next.Append(event);
    try {
        history.commit(next);
        invalidate();
        failure.clear();
        return recordId;
    } catch (...) {
        failure = i18n::tr("island.notice.err.saveFailed", L"通知历史保存失败");
        return {};
    }
}

unsigned Notifications::unreadCount() const {
    if (!history.error.empty()) return 0;
    unsigned count = 0;
    for (auto entry : history.items) {
        auto obj = entry.GetObject();
        if (obj.HasKey(L"unread") && obj.Lookup(L"unread").ValueType() == JsonValueType::Boolean &&
            obj.GetNamedBoolean(L"unread")) {
            ++count;
        }
    }
    return count;
}

bool Notifications::markRead(View id) {
    if (!history.error.empty() || id.empty()) return false;
    auto next = Array::Parse(history.items.Stringify());
    bool changed = false;
    for (auto entry : next) {
        auto obj = entry.GetObject();
        if (field(obj, L"id") == id) {
            if (obj.HasKey(L"unread") && obj.Lookup(L"unread").ValueType() == JsonValueType::Boolean &&
                obj.GetNamedBoolean(L"unread")) {
                obj.SetNamedValue(L"unread", flag(false));
                changed = true;
            }
            break;
        }
    }
    if (!changed) return false;
    try {
        history.commit(next);
        invalidate();
        failure.clear();
        return true;
    } catch (...) {
        failure = i18n::tr("island.notice.err.saveFailed", L"通知历史保存失败");
        return false;
    }
}

bool Notifications::markAllRead() {
    if (!history.error.empty()) return false;
    auto next = Array::Parse(history.items.Stringify());
    bool changed = false;
    for (auto entry : next) {
        auto obj = entry.GetObject();
        if (obj.HasKey(L"unread") && obj.Lookup(L"unread").ValueType() == JsonValueType::Boolean &&
            obj.GetNamedBoolean(L"unread")) {
            obj.SetNamedValue(L"unread", flag(false));
            changed = true;
        }
    }
    if (!changed) return false;
    try {
        history.commit(next);
        invalidate();
        failure.clear();
        return true;
    } catch (...) {
        failure = i18n::tr("island.notice.err.saveFailed", L"通知历史保存失败");
        return false;
    }
}

bool Notifications::dismiss(View id) {
    if (!history.error.empty() || id.empty()) return false;
    Array next;
    bool removed = false;
    for (auto entry : history.items) {
        if (field(entry.GetObject(), L"id") == id) {
            removed = true;
            continue;
        }
        next.Append(entry);
    }
    if (!removed) return false;
    try {
        history.commit(next);
        invalidate();
        failure.clear();
        return true;
    } catch (...) {
        failure = i18n::tr("island.notice.err.saveFailed", L"通知历史保存失败");
        return false;
    }
}

struct Notifications::Listener {
    UserNotificationListener source{nullptr};
    IAsyncOperation<Collections::IVectorView<UserNotification>> pending{nullptr};
    IAsyncOperation<UserNotificationListenerAccessStatus> requesting{nullptr};
    HWND shellWindow{};
    UINT shellMessage{};
    std::map<std::wstring, ULONGLONG> lastImEmit;
    ULONGLONG started{};
    std::set<std::pair<unsigned, int64_t>> seen;
    bool seeded = false, requested = false;

    Listener() {
        shellWindow = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"DotIsle.MessageSignal",
                                      WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (shellWindow) {
            shellMessage = RegisterWindowMessageW(L"SHELLHOOK");
            if (!shellMessage || !RegisterShellHookWindow(shellWindow)) {
                DestroyWindow(shellWindow);
                shellWindow = nullptr;
            }
        }
    }
    ~Listener() {
        if (pending) try {
                pending.Cancel();
            } catch (...) {}
        if (requesting) try {
                requesting.Cancel();
            } catch (...) {}
        if (shellWindow) {
            DeregisterShellHookWindow(shellWindow);
            DestroyWindow(shellWindow);
        }
    }
};

static bool identifyImExe(HWND hwnd, std::wstring& appId, std::wstring& appName, std::wstring& settingKey) {
    if (!hwnd) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return false;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;
    wchar_t path[1024]{};
    DWORD len = ARRAYSIZE(path);
    bool ok = QueryFullProcessImageNameW(proc, 0, path, &len) != 0;
    CloseHandle(proc);
    if (!ok || len == 0) return false;
    std::wstring full(path, len);
    auto slash = full.find_last_of(L"\\/");
    std::wstring file = slash == std::wstring::npos ? full : full.substr(slash + 1);
    std::ranges::transform(file, file.begin(), towlower);
    if (file == L"wechat.exe" || file == L"weixin.exe") {
        appId = L"WeChat";
        appName = i18n::tr("island.notice.im.wechat", L"微信");
        settingKey = L"WeChatMessageHintsEnabled";
        return true;
    }
    if (file == L"qq.exe" || file == L"qqnt.exe" || file == L"tim.exe") {
        appId = L"QQNT";
        appName = L"QQ";
        settingKey.clear();
        return true;
    }
    if (file == L"discord.exe" || file == L"discordptb.exe" || file == L"discordcanary.exe") {
        appId = L"Discord";
        appName = L"Discord";
        settingKey.clear();
        return true;
    }
    if (file == L"telegram.exe" || file == L"telegramdesktop.exe") {
        appId = L"Telegram";
        appName = L"Telegram";
        settingKey.clear();
        return true;
    }
    if (file == L"wxwork.exe") {
        appId = L"WXWork";
        appName = i18n::tr("island.notice.im.wxwork", L"企业微信");
        settingKey = L"WeComMessageHintsEnabled";
        return true;
    }
    if (file == L"feishu.exe" || file == L"lark.exe") {
        appId = L"Feishu";
        appName = i18n::tr("island.notice.im.feishu", L"飞书");
        settingKey = L"FeishuMessageHintsEnabled";
        return true;
    }
    if (file == L"dingtalk.exe") {
        appId = L"DingTalk";
        appName = i18n::tr("island.notice.im.dingtalk", L"钉钉");
        settingKey = L"DingTalkMessageHintsEnabled";
        return true;
    }
    return false;
}

Notifications::Notifications() = default;
Notifications::~Notifications() = default;

void Notifications::stop() {
    if (!listener && !retry && queue.empty() && access == L"off") return;
    listener.reset();
    queue.clear();
    access = L"off";
    message = i18n::tr("island.notice.status.paused", L"应用通知已暂停");
    retry = 0;
}

void Notifications::recheck() {
    retry = 0;
    if (listener) {
        if (listener->pending) {
            try {
                listener->pending.Cancel();
            } catch (...) {}
            listener->pending = nullptr;
        }
        if (listener->requesting) {
            try {
                listener->requesting.Cancel();
            } catch (...) {}
            listener->requesting = nullptr;
        }
        listener->source = nullptr;
        listener->requested = false;
    }
}

DWORD Notifications::delay() const {
    return listener && listener->pending ? 50 : 1000;
}

bool Notifications::allows(const Object& config, View id, View name) {
    auto containsCI = [](View hay, View needle) {
        if (hay.empty() || needle.empty() || hay.size() < needle.size()) return false;
        std::wstring h(hay), n(needle);
        std::ranges::transform(h, h.begin(), towlower);
        std::ranges::transform(n, n.begin(), towlower);
        return h.contains(n);
    };
    struct ImToggle {
        View key;
        View tokenA;
        View tokenB;
    };
    constexpr ImToggle imToggles[]{
        {L"WeChatMessageHintsEnabled", L"wechat", L"微信"},
        {L"WeComMessageHintsEnabled", L"wxwork", L"企业微信"},
        {L"FeishuMessageHintsEnabled", L"feishu", L"飞书"},
        {L"DingTalkMessageHintsEnabled", L"dingtalk", L"钉钉"},
    };
    for (const auto& rule : imToggles) {
        if (config.HasKey(rule.key) && !config.GetNamedBoolean(rule.key)) {
            if (containsCI(id, rule.tokenA) || containsCI(name, rule.tokenA) || containsCI(id, rule.tokenB) ||
                containsCI(name, rule.tokenB)) {
                return false;
            }
        }
    }
    auto match = [&](View key) {
        for (auto item : config.GetNamedArray(key)) {
            auto token = item.GetString();
            auto equal = [&](View candidate) {
                return !candidate.empty() && CompareStringOrdinal(candidate.data(), static_cast<int>(candidate.size()),
                                                                  token.c_str(), -1, TRUE) == CSTR_EQUAL;
            };
            if (equal(id) || equal(name)) return true;
        }
        return false;
    };
    return (!config.GetNamedBoolean(L"NotificationWhitelistEnabled") || match(L"NotificationAllowedApps")) &&
           (!config.GetNamedBoolean(L"NotificationBlacklistEnabled") || !match(L"NotificationBlockedApps"));
}

Text sanitizeToastText(View input, size_t maxCodePoints) {
    Text out;
    out.reserve(std::min(input.size(), maxCodePoints));
    size_t codePoints = 0;
    bool pendingSpace = false;
    for (size_t i = 0; i < input.size() && codePoints < maxCodePoints; ++i) {
        const wchar_t ch = input[i];
        if (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n') {
            if (!out.empty()) pendingSpace = true;
            continue;
        }
        if (iswcntrl(ch)) continue;
        if (pendingSpace) {
            if (codePoints + 1 >= maxCodePoints) break;
            out.push_back(L' ');
            ++codePoints;
            pendingSpace = false;
        }
        if (ch >= 0xd800 && ch <= 0xdbff) {
            if (i + 1 < input.size() && input[i + 1] >= 0xdc00 && input[i + 1] <= 0xdfff) {
                out.push_back(ch);
                out.push_back(input[++i]);
                ++codePoints;
            }
            continue;
        }
        if (ch >= 0xdc00 && ch <= 0xdfff) continue;
        out.push_back(ch);
        ++codePoints;
    }
    return out;
}

void formatToastNotification(const std::vector<Text>& elements, bool extractOtp, Text& detailOut, Text& otpOut) {
    Text summary;
    Text fullText;
    const size_t limit = std::min<size_t>(3, elements.size());
    for (size_t i = 0; i < limit; ++i) {
        auto piece = sanitizeToastText(elements[i], 120);
        if (!piece.empty()) {
            if (!summary.empty()) summary += L" · ";
            summary += piece;
        }
        auto fullPiece = sanitizeToastText(elements[i], 2048);
        if (!fullPiece.empty()) {
            if (!fullText.empty()) fullText += L" · ";
            fullText += fullPiece;
        }
    }
    if (!summary.empty()) {
        detailOut = sanitizeToastText(summary, 160);
        if (extractOtp) {
            auto code = Notifications::extractVerificationCode(detailOut);
            if (code.empty() && fullText != detailOut) {
                code = Notifications::extractVerificationCode(fullText);
            }
            if (!code.empty()) otpOut = std::move(code);
        }
    }
}

Text Notifications::extractVerificationCode(View text) {
    if (text.empty()) return {};
    static const std::wregex hintPattern(L"(?:验证码|校验码|动态码|确认码|code|otp|pin)", std::regex_constants::icase);
    std::wstring input(text);
    if (!std::regex_search(input, hintPattern)) return {};
    static const std::wregex codePattern(L"(?:^|[^0-9])([0-9]{4,8})(?:$|[^0-9])");
    std::wsmatch match;
    if (std::regex_search(input, match, codePattern) && match.size() >= 2) {
        return match[1].str();
    }
    return {};
}

Object Notifications::status() const {
    Object status;
    status.SetNamedValue(L"access", str(access));
    status.SetNamedValue(L"message", str(message));
    status.SetNamedValue(L"listening", flag(listener && listener->seeded));
    return status;
}

void Notifications::poll(const Object& config, ULONGLONG now) {
    if (!listener) {
        try {
            listener = std::make_unique<Listener>();
        } catch (...) {}
    }
    // 1. 优先消费 Windows 任务栏闪烁信号（HSHELL_FLASH = 0x8006），支持微信 / 企业微信 / 飞书 / 钉钉免 MSIX 消息提醒
    if (listener && listener->shellWindow) {
        MSG msg{};
        for (int i = 0; i < 64 && PeekMessageW(&msg, listener->shellWindow, 0, 0, PM_REMOVE); ++i) {
            if (msg.message == listener->shellMessage && msg.wParam == 0x8006) {
                HWND target = reinterpret_cast<HWND>(msg.lParam);
                std::wstring imId, imName, imKey;
                if (identifyImExe(target, imId, imName, imKey)) {
                    bool enabled = imKey.empty() || (config.HasKey(imKey) && config.GetNamedBoolean(imKey));
                    bool fg = (GetForegroundWindow() == target);
                    auto it = listener->lastImEmit.find(imId);
                    bool cooled = (it == listener->lastImEmit.end() || now - it->second >= 8000);
                    if (enabled && !fg && cooled && queue.size() < 8 && allows(config, imId, imName)) {
                        if (listener->lastImEmit.size() > 128) {
                            for (auto mit = listener->lastImEmit.begin(); mit != listener->lastImEmit.end();) {
                                if (now - mit->second > 600000)
                                    mit = listener->lastImEmit.erase(mit);
                                else
                                    ++mit;
                            }
                        }
                        listener->lastImEmit[imId] = now;
                        Activity card;
                        card.card = Card::notice;
                        card.id = imId;
                        card.title = imName;
                        card.detail = i18n::tr("island.notice.newMessage", L"有新消息");
                        queue.push_back(std::move(card));
                    }
                }
            }
            DispatchMessageW(&msg);
        }
    }

    if (now < retry) return;
    try {
        if (!listener) listener = std::make_unique<Listener>();
        if (!listener->source) listener->source = UserNotificationListener::Current();
        if (listener->requesting) {
            if (listener->requesting.Status() == AsyncStatus::Started) return;
            listener->requesting = nullptr;
        }
        if (!listener->pending) {
            auto st = listener->source.GetAccessStatus();
            if (st == UserNotificationListenerAccessStatus::Unspecified && !listener->requested) {
                listener->requested = true;
                listener->requesting = listener->source.RequestAccessAsync();
                return;
            }
            if (st != UserNotificationListenerAccessStatus::Allowed) {
                access = L"denied";
                message = i18n::tr("island.notice.status.denied", L"仅启用任务栏消息提醒（Windows 通知未授权）");
                retry = now + 30000;
                return;
            }
            listener->started = now;
            listener->pending = listener->source.GetNotificationsAsync(NotificationKinds::Toast);
            return;
        }
        auto state = listener->pending.Status();
        if (state == AsyncStatus::Started && now - listener->started < 400) return;
        if (state != AsyncStatus::Completed)
            throw i18n::trError("island.notice.err.readFailed", L"读取 Windows 通知失败");
        auto items = listener->pending.GetResults();
        listener->pending = nullptr;
        std::set<std::pair<unsigned, int64_t>> current;
        for (unsigned index = 0; index < std::min(256u, items.Size()); ++index) {
            try {
                auto item = items.GetAt(index);
                auto key = std::pair{item.Id(), item.CreationTime().time_since_epoch().count()};
                current.insert(key);
                if (!listener->seeded || listener->seen.contains(key) || queue.size() >= 8) continue;
                auto age = winrt::clock::now() - item.CreationTime();
                if (age < std::chrono::seconds(0) || age > std::chrono::seconds(10)) continue;
                auto info = item.AppInfo();
                if (!info) continue;
                auto source = sanitizeToastText(Text(info.AppUserModelId()), 300);
                auto label = sanitizeToastText(Text(info.DisplayInfo().DisplayName()), 80);
                if (source.empty() || label.empty() || !allows(config, source, label)) continue;
                Activity card;
                card.card = Card::notice;
                card.id = source;
                card.title = label;
                card.detail = i18n::tr("island.notice.newNotification", L"收到一条新通知");
                try {
                    if (auto visual = item.Notification().Visual()) {
                        if (auto binding = visual.GetBinding(KnownNotificationBindings::ToastGeneric())) {
                            auto texts = binding.GetTextElements();
                            std::vector<Text> rawTexts;
                            const unsigned count = std::min(3u, texts.Size());
                            rawTexts.reserve(count);
                            for (unsigned t = 0; t < count; ++t) {
                                rawTexts.emplace_back(texts.GetAt(t).Text());
                            }
                            formatToastNotification(rawTexts, config.GetNamedBoolean(L"VerificationCodeEnabled"),
                                                    card.detail, card.value);
                        }
                    }
                } catch (...) {}
                queue.push_back(std::move(card));
            } catch (const winrt::hresult_error&) {
            } catch (const wchar_t*) {}
        }
        listener->seen.swap(current);
        listener->seeded = true;
        access = L"allowed";
        message = i18n::tr("island.notice.status.allowed", L"已连接 Windows 通知，仅显示来源应用");
        retry = now + 1000;
    } catch (...) {
        if (listener) {
            listener->pending = nullptr;
            listener->requesting = nullptr;
            listener->source = nullptr;
        }
        access = L"unavailable";
        message = i18n::tr("island.notice.status.unavailable", L"仅启用任务栏消息提醒（Windows 通知接口不可用）");
        retry = now + 30000;
    }
}
} // namespace island
