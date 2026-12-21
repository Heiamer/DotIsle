#include "notification_inbox.h"
#include "activation.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace island {

namespace {

bool writePlainTextToClipboard(View text, HWND owner) {
    if (text.empty()) return false;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) return false;
    auto* dst = static_cast<wchar_t*>(GlobalLock(hMem));
    if (!dst) {
        GlobalFree(hMem);
        return false;
    }
    std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
    dst[text.size()] = L'\0';
    GlobalUnlock(hMem);
    if (!OpenClipboard(owner)) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
        CloseClipboard();
        GlobalFree(hMem);
        return false;
    }
    CloseClipboard();
    return true;
}

} // namespace

unsigned NotificationInbox::clampMaxItems(double raw) {
    if (!std::isfinite(raw)) return kDefaultMaxItems;
    return static_cast<unsigned>(std::clamp(std::round(raw), static_cast<double>(kMinItems), static_cast<double>(kMaxItems)));
}

void NotificationInbox::load(const Path& directory, unsigned maxItems) {
    maxEntries = clampMaxItems(maxItems);
    entries.clear();
    readIds.clear();
    dismissedIds.clear();
    storeError.clear();
    storagePath = directory.empty() ? Path{} : (directory / L"notification_inbox.json");
    if (storagePath.empty() || !std::filesystem::exists(storagePath)) {
        return;
    }
    try {
        auto root = Object::Parse(readJson(storagePath));
        if (root.HasKey(L"readIds")) {
            for (auto v : root.GetNamedArray(L"readIds")) {
                Text id(v.GetString());
                if (!id.empty() && validId(id)) readIds.insert(std::move(id));
            }
        }
        if (root.HasKey(L"dismissedIds")) {
            for (auto v : root.GetNamedArray(L"dismissedIds")) {
                Text id(v.GetString());
                if (!id.empty() && validId(id)) dismissedIds.insert(std::move(id));
            }
        }
    } catch (...) {
        storeError = L"notification_inbox.json 读取失败，原文件已保留";
    }
}

void NotificationInbox::setMaxItems(unsigned maxItems) {
    maxEntries = clampMaxItems(maxItems);
    enforceLimit();
}

void NotificationInbox::syncFromNotifications(const Notifications& source) {
    auto st = source.status();
    access = field(st, L"access", L"off");
    accessDetail = field(st, L"message", L"Windows 通知未连接");
    listenerActive = st.GetNamedBoolean(L"listening", false);

    std::vector<InboxItem> next;
    auto rawList = source.list();
    for (unsigned i = 0; i < rawList.Size(); ++i) {
        auto obj = rawList.GetObjectAt(i);
        Text id = field(obj, L"id");
        if (id.empty() || dismissedIds.contains(id)) continue;

        InboxItem item;
        item.id = id;
        item.kind = field(obj, L"kind", L"notice");
        item.appId = field(obj, L"appId");
        item.appName = field(obj, L"appName");
        item.title = field(obj, L"title");
        item.body = field(obj, L"body");
        item.date = field(obj, L"date");
        item.clock = field(obj, L"clock");
        item.timestampEpoch = static_cast<int64_t>(std::max(0.0, obj.GetNamedNumber(L"t", 0.0)));
        item.verificationCode = Notifications::extractVerificationCode(item.title + L" " + item.body);
        item.read = readIds.contains(item.id);
        next.push_back(std::move(item));
        if (next.size() >= maxEntries) break;
    }
    entries.swap(next);
}

bool NotificationInbox::ingestRealItem(const InboxItem& item) {
    if (item.id.empty() || !validId(item.id) || dismissedIds.contains(item.id)) return false;
    auto it = std::ranges::find_if(entries, [&](const InboxItem& e) { return e.id == item.id; });
    if (it != entries.end()) return false;
    InboxItem copy = item;
    copy.read = copy.read || readIds.contains(copy.id);
    if (copy.verificationCode.empty()) {
        copy.verificationCode = Notifications::extractVerificationCode(copy.title + L" " + copy.body);
    }
    entries.insert(entries.begin(), std::move(copy));
    enforceLimit();
    return true;
}

bool NotificationInbox::markRead(View id, bool read) {
    require(storeError.empty(), L"通知收件箱数据异常，原文件已保留");
    auto it = std::ranges::find_if(entries, [&](const InboxItem& e) { return e.id == id; });
    if (it == entries.end()) return false;
    it->read = read;
    if (read) readIds.insert(it->id);
    else readIds.erase(it->id);
    persist();
    return true;
}

unsigned NotificationInbox::markAllRead() {
    require(storeError.empty(), L"通知收件箱数据异常，原文件已保留");
    unsigned changed = 0;
    for (auto& item : entries) {
        if (!item.read) {
            item.read = true;
            ++changed;
        }
        readIds.insert(item.id);
    }
    if (changed > 0) persist();
    return changed;
}

bool NotificationInbox::remove(View id) {
    require(storeError.empty(), L"通知收件箱数据异常，原文件已保留");
    auto it = std::ranges::find_if(entries, [&](const InboxItem& e) { return e.id == id; });
    if (it == entries.end()) return false;
    dismissedIds.insert(it->id);
    readIds.erase(it->id);
    entries.erase(it);
    persist();
    return true;
}

void NotificationInbox::clear() {
    require(storeError.empty(), L"通知收件箱数据异常，原文件已保留");
    for (const auto& item : entries) {
        dismissedIds.insert(item.id);
    }
    entries.clear();
    persist();
}

Text NotificationInbox::invokeAction(View id, View actionId, HWND owner, bool allowExternalActivation) {
    auto it = std::ranges::find_if(entries, [&](const InboxItem& e) { return e.id == id; });
    require(it != entries.end(), L"未找到对应的通知条目");

    if (actionId == L"markRead") {
        markRead(id, true);
        return L"已标记为已读";
    }
    if (actionId == L"copyCode") {
        require(!it->verificationCode.empty(), L"该通知不包含可复制的验证码");
        require(writePlainTextToClipboard(it->verificationCode, owner), L"验证码复制失败");
        markRead(id, true);
        return L"验证码已复制";
    }
    if (actionId == L"openApp") {
        require(!it->appId.empty(), L"该通知没有关联来源应用");
        if (allowExternalActivation) {
            activateApplication(it->appId);
        }
        markRead(id, true);
        return L"已尝试打开来源应用";
    }
    throw L"不支持的通知动作";
}

unsigned NotificationInbox::unreadCount() const {
    unsigned count = 0;
    for (const auto& item : entries) {
        if (!item.read) ++count;
    }
    return count;
}

void NotificationInbox::enforceLimit() {
    if (entries.size() > maxEntries) {
        entries.resize(maxEntries);
    }
    while (readIds.size() > 512) readIds.erase(readIds.begin());
    while (dismissedIds.size() > 512) dismissedIds.erase(dismissedIds.begin());
}

void NotificationInbox::persist() {
    if (storagePath.empty()) return;
    require(storeError.empty(), L"通知收件箱数据异常，原文件已保留");
    Object root;
    Array reads;
    for (const auto& id : readIds) reads.Append(str(id));
    Array dismissed;
    for (const auto& id : dismissedIds) dismissed.Append(str(id));
    root.SetNamedValue(L"readIds", reads);
    root.SetNamedValue(L"dismissedIds", dismissed);
    saveJson(storagePath, root);
}

Array NotificationInbox::listJson() const {
    Array arr;
    for (const auto& item : entries) {
        Object obj;
        obj.SetNamedValue(L"id", str(item.id));
        obj.SetNamedValue(L"kind", str(item.kind));
        obj.SetNamedValue(L"appId", str(item.appId));
        obj.SetNamedValue(L"appName", str(item.appName));
        obj.SetNamedValue(L"title", str(item.title));
        obj.SetNamedValue(L"body", str(item.body));
        obj.SetNamedValue(L"date", str(item.date));
        obj.SetNamedValue(L"clock", str(item.clock));
        obj.SetNamedValue(L"t", num(static_cast<double>(item.timestampEpoch)));
        obj.SetNamedValue(L"read", flag(item.read));
        if (!item.verificationCode.empty()) {
            obj.SetNamedValue(L"verificationCode", str(item.verificationCode));
        }
        Array actions;
        if (!item.read) actions.Append(str(L"markRead"));
        if (!item.verificationCode.empty()) actions.Append(str(L"copyCode"));
        if (!item.appId.empty()) actions.Append(str(L"openApp"));
        obj.SetNamedValue(L"actions", actions);
        arr.Append(obj);
    }
    return arr;
}

Object NotificationInbox::snapshot() const {
    Object out;
    out.SetNamedValue(L"items", listJson());
    out.SetNamedValue(L"count", num(static_cast<double>(entries.size())));
    out.SetNamedValue(L"unreadCount", num(static_cast<double>(unreadCount())));
    out.SetNamedValue(L"maxItems", num(static_cast<double>(maxEntries)));
    out.SetNamedValue(L"access", str(access));
    out.SetNamedValue(L"message", str(accessDetail));
    out.SetNamedValue(L"listening", flag(listenerActive));
    out.SetNamedValue(L"error", storeError.empty() ? nil() : str(storeError));
    return out;
}

bool NotificationInbox::presentCard(Activity& card, bool enabled) const {
    if (!enabled) return false;
    // Show card when there are real notifications OR when listener is denied/unavailable so user sees honest guidance
    if (entries.empty() && access == L"allowed") return false;
    if (entries.empty() && access == L"off") return false;

    card.card = Card::extension;
    card.id = L"inbox:main";
    card.title = L"通知收件箱";
    const unsigned unread = unreadCount();
    card.value = entries.empty() ? L"未授权" : (unread > 0 ? (std::to_wstring(unread) + L" 未读") : (std::to_wstring(entries.size()) + L" 条"));
    card.blocks.clear();
    card.buttons.clear();

    if (entries.empty()) {
        ExtensionBlock guide;
        guide.kind = L"text";
        guide.label = access == L"denied" ? L"权限未授予" : L"系统通知状态";
        guide.text = accessDetail.empty() ? L"请在 Windows 设置 → 隐私与安全 → 通知中授予权限" : accessDetail;
        card.blocks.push_back(std::move(guide));
        card.detail = card.blocks.front().text;
        card.buttons.push_back({L"refresh", L"刷新状态", true});
        return true;
    }

    const size_t shown = std::min<size_t>(entries.size(), 3);
    for (size_t i = 0; i < shown; ++i) {
        const auto& item = entries[i];
        ExtensionBlock block;
        block.kind = L"text";
        block.label = (item.read ? L"" : L"● ") + (item.appName.empty() ? item.title : item.appName);
        block.text = item.body.empty() ? item.title : (item.title + L" · " + item.body);
        card.blocks.push_back(std::move(block));
    }
    const auto& top = entries.front();
    card.detail = top.title.empty() ? top.body : top.title;
    if (!top.verificationCode.empty()) {
        card.buttons.push_back({L"copyCode:" + top.id, L"复制验证码", true});
    } else if (!top.read) {
        card.buttons.push_back({L"markRead:" + top.id, L"标为已读", true});
    } else {
        card.buttons.push_back({L"markAllRead", L"全部已读", unread > 0});
    }
    card.buttons.push_back({L"remove:" + top.id, L"清除", true});
    card.buttons.push_back({L"clear", L"全部清空", true});
    return true;
}

} // namespace island
