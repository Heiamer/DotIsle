#pragma once
#include "store.h"
#include "notifications.h"
#include <set>
#include <vector>

namespace island {

// Caller owns the open clipboard. Only a successful SetClipboardData transfers the allocation.
bool writeVerificationCodeToOpenClipboard(View text);

struct InboxItem {
    Text id;
    Text kind;
    Text appId;
    Text appName;
    Text title;
    Text body;
    Text date;
    Text clock;
    Text verificationCode;
    int64_t timestampEpoch = 0;
    uint32_t systemNotificationId = 0;
    bool read = false;
};

class NotificationInbox {
public:
    static constexpr unsigned kMinItems = 10;
    static constexpr unsigned kMaxItems = 200;
    static constexpr unsigned kDefaultMaxItems = 80;

    static unsigned clampMaxItems(double raw);

    void load(const Path& directory, unsigned maxItems = kDefaultMaxItems);
    void setMaxItems(unsigned maxItems);

    // Synchronizes real items from Notifications (history.json + UserNotificationListener access status).
    // Never fabricates notifications or timestamps.
    void syncFromNotifications(const Notifications& source);

    // Direct ingestion helper for real delivered notification records and unit tests.
    bool ingestRealItem(const InboxItem& item);

    bool markRead(View id, bool read = true);
    unsigned markAllRead();
    bool remove(View id);
    void clear();
    bool selectCardIndex(size_t index);
    bool selectCardEntry(View id);
    const Text& selectedEntryId() const { return selectedCardEntryId; }

    uint32_t findSystemNotificationId(View id) const;
    std::vector<uint32_t> collectSystemNotificationIds() const;
    std::optional<InboxItem> findItem(View id) const;

    // Executes an available action ("markRead", "copyCode", "openApp") on an existing item.
    // Returns a user-facing status message, or throws wchar_t* if invalid/unavailable.
    Text invokeAction(View id, View actionId, HWND owner = nullptr, bool allowExternalActivation = true);

    unsigned unreadCount() const;
    Array listJson() const;
    Object snapshot() const;
    bool presentCard(Activity& card, bool enabled) const;

    const std::vector<InboxItem>& items() const { return entries; }
    const Text& accessStatus() const { return access; }
    const Text& accessMessage() const { return accessDetail; }
    const Text& error() const { return storeError; }

private:
    Path storagePath;
    Text storeError;
    unsigned maxEntries = kDefaultMaxItems;
    Text access = L"off";
    Text accessDetail = L"Windows 通知访问尚未初始化";
    bool listenerActive = false;
    std::set<Text> readIds;
    std::deque<Text> readOrder;
    std::set<Text> dismissedIds;
    std::deque<Text> dismissedOrder;
    std::vector<InboxItem> entries;
    Text selectedCardEntryId;
    unsigned lastSyncCount = 0;
    Text lastSyncTopId;
    Text lastSyncAccess;
    bool lastSyncListener = false;
    bool hasSynced = false;

    void enforceLimit();
    void persist();
};

} // namespace island
