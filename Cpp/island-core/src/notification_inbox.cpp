#include "notification_inbox.h"
#include "notification_lifecycle_core.h"
#include "activation.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace island {

bool writeVerificationCodeToOpenClipboard(View text) {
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
    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, hMem)) {
        GlobalFree(hMem);
        return false;
    }
    // 附加 Windows 剪贴板隐私标记，防止一次性验证码被系统历史或自身剪贴板历史捕获落盘
    auto attachZeroDwordFormat = [](const wchar_t* fmtName) {
        UINT fmt = RegisterClipboardFormatW(fmtName);
        if (!fmt) return;
        HGLOBAL hm = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
        if (!hm) return;
        if (auto* p = static_cast<DWORD*>(GlobalLock(hm))) {
            *p = 0;
            GlobalUnlock(hm);
            if (!SetClipboardData(fmt, hm)) GlobalFree(hm);
        } else {
            GlobalFree(hm);
        }
    };
    attachZeroDwordFormat(L"ExcludeClipboardContentFromMonitorProcessing");
    attachZeroDwordFormat(L"CanIncludeInClipboardHistory");
    return true;
}

unsigned NotificationInbox::clampMaxItems(double raw) {
    if (!std::isfinite(raw)) return kDefaultMaxItems;
    return static_cast<unsigned>(std::clamp(std::round(raw), static_cast<double>(kMinItems), static_cast<double>(kMaxItems)));
}

void NotificationInbox::load(const Path& directory, unsigned maxItems) {
    maxEntries = clampMaxItems(maxItems);
    entries.clear();
    readIds.clear();
    readOrder.clear();
    dismissedIds.clear();
    dismissedOrder.clear();
    hasSynced = false;
    storeError.clear();
    storagePath = directory.empty() ? Path{} : (directory / L"notification_inbox.json");
    if (storagePath.empty() || !std::filesystem::exists(storagePath)) {
        return;
    }
    try {
        auto root = Object::Parse(readJson(storagePath));
        if (auto ra = root.TryLookup(L"readIds"); ra && ra.ValueType() == JsonValueType::Array) {
            for (auto v : ra.GetArray()) {
                if (v.ValueType() != JsonValueType::String) continue;
                Text id(v.GetString());
                if (!id.empty() && validId(id) && readIds.insert(id).second) readOrder.push_back(std::move(id));
            }
        }
        if (auto da = root.TryLookup(L"dismissedIds"); da && da.ValueType() == JsonValueType::Array) {
            for (auto v : da.GetArray()) {
                if (v.ValueType() != JsonValueType::String) continue;
                Text id(v.GetString());
                if (!id.empty() && validId(id) && dismissedIds.insert(id).second) dismissedOrder.push_back(std::move(id));
            }
        }
    } catch (...) {
        storeError = L"notification_inbox.json 读取失败，原文件已保留";
    }
}

void NotificationInbox::setMaxItems(unsigned maxItems) {
    maxEntries = clampMaxItems(maxItems);
    hasSynced = false;
    enforceLimit();
}

void NotificationInbox::syncFromNotifications(const Notifications& source) {
    auto st = source.status();
    Text curAccess = field(st, L"access", L"off");
    Text curDetail = field(st, L"message", L"Windows 通知未连接");
    auto listenVal = st.TryLookup(L"listening");
    bool curListener = (listenVal && listenVal.ValueType() == JsonValueType::Boolean) ? listenVal.GetBoolean() : false;

    auto rawList = source.list();
    const unsigned curCount = rawList.Size();
    Text curTopId;
    if (curCount > 0 && rawList.GetAt(0).ValueType() == JsonValueType::Object) {
        curTopId = field(rawList.GetObjectAt(0), L"id");
    }
    // 增量早退：通知来源状态与顶部条目未变化时跳过每帧正则提取与重建
    if (hasSynced && curCount == lastSyncCount && curTopId == lastSyncTopId &&
        curAccess == lastSyncAccess && curListener == lastSyncListener) {
        return;
    }
    hasSynced = true;
    lastSyncCount = curCount;
    lastSyncTopId = curTopId;
    lastSyncAccess = curAccess;
    lastSyncListener = curListener;

    access = std::move(curAccess);
    accessDetail = std::move(curDetail);
    listenerActive = curListener;

    std::vector<InboxItem> next;
    for (unsigned i = 0; i < curCount; ++i) {
        if (rawList.GetAt(i).ValueType() != JsonValueType::Object) continue;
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
        auto tv = obj.TryLookup(L"t");
        double tNum = (tv && tv.ValueType() == JsonValueType::Number && std::isfinite(tv.GetNumber())) ? tv.GetNumber() : 0.0;
        item.timestampEpoch = static_cast<int64_t>(std::max(0.0, tNum));
        if (auto snv = obj.TryLookup(L"systemNotificationId");
            snv && snv.ValueType() == JsonValueType::Number && std::isfinite(snv.GetNumber()) && snv.GetNumber() > 0.0) {
            item.systemNotificationId = static_cast<uint32_t>(snv.GetNumber());
        }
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
    if (read) {
        if (readIds.insert(it->id).second) readOrder.push_back(it->id);
    } else {
        readIds.erase(it->id);
    }
    enforceLimit();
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
        if (readIds.insert(item.id).second) readOrder.push_back(item.id);
    }
    enforceLimit();
    if (changed > 0) persist();
    return changed;
}

bool NotificationInbox::remove(View id) {
    require(storeError.empty(), L"通知收件箱数据异常，原文件已保留");
    auto it = std::ranges::find_if(entries, [&](const InboxItem& e) { return e.id == id; });
    if (it == entries.end()) return false;
    if (dismissedIds.insert(it->id).second) dismissedOrder.push_back(it->id);
    readIds.erase(it->id);
    entries.erase(it);
    if (selectedCardEntryId == id) {
        selectedCardEntryId = entries.empty() ? Text{} : entries.front().id;
    }
    enforceLimit();
    persist();
    return true;
}

void NotificationInbox::clear() {
    require(storeError.empty(), L"通知收件箱数据异常，原文件已保留");
    for (const auto& item : entries) {
        if (dismissedIds.insert(item.id).second) dismissedOrder.push_back(item.id);
    }
    entries.clear();
    selectedCardEntryId.clear();
    enforceLimit();
    persist();
}

bool NotificationInbox::selectCardIndex(size_t index) {
    if (index >= entries.size()) return false;
    selectedCardEntryId = entries[index].id;
    return true;
}

bool NotificationInbox::selectCardEntry(View id) {
    auto it = std::ranges::find_if(entries, [&](const InboxItem& e) { return e.id == id; });
    if (it == entries.end()) return false;
    selectedCardEntryId = it->id;
    return true;
}

uint32_t NotificationInbox::findSystemNotificationId(View id) const {
    auto it = std::ranges::find_if(entries, [&](const InboxItem& e) { return e.id == id; });
    return (it != entries.end()) ? it->systemNotificationId : 0u;
}

std::vector<uint32_t> NotificationInbox::collectSystemNotificationIds() const {
    std::vector<uint32_t> ids;
    ids.reserve(entries.size());
    for (const auto& item : entries) {
        if (item.systemNotificationId != 0) ids.push_back(item.systemNotificationId);
    }
    return ids;
}

std::optional<InboxItem> NotificationInbox::findItem(View id) const {
    auto it = std::ranges::find_if(entries, [&](const InboxItem& e) { return e.id == id; });
    if (it == entries.end()) return std::nullopt;
    return *it;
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
        require(OpenClipboard(owner) != FALSE, L"验证码复制失败");
        const bool copied = writeVerificationCodeToOpenClipboard(it->verificationCode);
        CloseClipboard();
        require(copied, L"验证码复制失败");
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
    // 按 FIFO 插入顺序淘汰，绝不按字典序误删刚清除的条目导致通知复活
    while (readIds.size() > 512 && !readOrder.empty()) {
        readIds.erase(readOrder.front());
        readOrder.pop_front();
    }
    while (dismissedIds.size() > 512 && !dismissedOrder.empty()) {
        dismissedIds.erase(dismissedOrder.front());
        dismissedOrder.pop_front();
    }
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
        if (item.systemNotificationId != 0) {
            obj.SetNamedValue(L"systemNotificationId", num(static_cast<double>(item.systemNotificationId)));
        }
        obj.SetNamedValue(L"read", flag(item.read));
        if (!item.verificationCode.empty()) {
            obj.SetNamedValue(L"verificationCode", str(item.verificationCode));
        }
        Array actions;
        if (!item.read) actions.Append(str(L"markRead"));
        if (!item.verificationCode.empty()) actions.Append(str(L"copyCode"));
        if (!item.appId.empty()) actions.Append(str(L"openApp"));
        if (!item.appId.empty() || !item.appName.empty()) actions.Append(str(L"muteApp"));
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
    // 仅在存在真实通知条目，或 MSIX 环境下用户确实拒绝了系统通知权限（denied）时上岛；
    // 便携免安装版（unavailable）已自动降级为任务栏/IM 监听，空收件箱时不弹出“未授权”误导卡片。
    if (entries.empty() && access != L"denied") return false;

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
        if (access == L"denied") {
            card.buttons.push_back({L"openSettings", L"前往系统通知设置", true});
        }
        card.buttons.push_back({L"refresh", L"刷新状态", true});
        return true;
    }

    const size_t shown = std::min<size_t>(entries.size(), 3);
    std::vector<std::wstring> visibleIds;
    visibleIds.reserve(shown);
    for (size_t i = 0; i < shown; ++i) visibleIds.push_back(entries[i].id);
    const int selIdxRaw = notification_lifecycle::resolveInboxSelectedIndex(visibleIds, selectedCardEntryId);
    const size_t selIdx = selIdxRaw >= 0 ? static_cast<size_t>(selIdxRaw) : 0u;

    for (size_t i = 0; i < shown; ++i) {
        const auto& item = entries[i];
        ExtensionBlock block;
        block.kind = L"text";
        const auto& source = item.appName.empty() ? item.title : item.appName;
        const std::wstring prefix = (i == selIdx ? L"▸ " : L"") + std::wstring(item.read ? L"" : L"● ");
        block.label = prefix + source;
        if (item.title != source) block.text = item.title;
        if (!item.body.empty() && item.body != item.title && item.body != source) {
            if (!block.text.empty()) block.text += L" · ";
            block.text += item.body;
        }
        if (block.text.empty()) block.label.swap(block.text);
        card.blocks.push_back(std::move(block));
    }
    const auto& active = entries[selIdx];
    card.detail = active.title.empty() ? active.body : active.title;
    if (!active.verificationCode.empty()) {
        card.buttons.push_back({L"copyCode:" + active.id, L"复制验证码", true});
    } else if (!active.read) {
        card.buttons.push_back({L"markRead:" + active.id, L"标为已读", true});
    } else {
        card.buttons.push_back({L"markAllRead", L"全部已读", unread > 0});
    }
    if (!active.appId.empty()) {
        card.buttons.push_back({L"openApp:" + active.id, L"打开应用", true});
    }
    if (!active.appId.empty() || !active.appName.empty()) {
        card.buttons.push_back({L"muteApp:" + active.id, L"静音应用", true});
    }
    card.buttons.push_back({L"remove:" + active.id, L"清除", true});
    if (shown > 1) {
        const size_t nextIdx = notification_lifecycle::nextInboxSelectionIndex(selIdx, shown);
        card.buttons.push_back({L"select:" + std::to_wstring(nextIdx), L"下一条", true});
    } else {
        card.buttons.push_back({L"clear", L"全部清空", true});
    }
    return true;
}

} // namespace island
