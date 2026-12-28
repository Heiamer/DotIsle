#include "notification_inbox.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace island;

namespace {

void expect(bool condition, const char* label) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

Path makeTempDir(const wchar_t* tag) {
    auto base = std::filesystem::temp_directory_path() / (Text(L"dotisle-inbox-test-") + tag + L"-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base);
    return base;
}

} // namespace

int main() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    expect(SUCCEEDED(hr), "CoInitializeEx succeeds");
    {
    // 1. Bounds clamping
    expect(NotificationInbox::clampMaxItems(2) == NotificationInbox::kMinItems, "clamps min inbox items");
    expect(NotificationInbox::clampMaxItems(999) == NotificationInbox::kMaxItems, "clamps max inbox items");

    // 2. Clean inbox sync with real Notifications (zero fake items)
    Path dir = makeTempDir(L"main");
    Notifications notifications;
    notifications.load(dir, 7);

    NotificationInbox inbox;
    inbox.load(dir, 20);
    inbox.syncFromNotifications(notifications);
    expect(inbox.items().empty(), "clean inbox has zero fabricated notifications");
    expect(inbox.unreadCount() == 0, "clean inbox has 0 unread");
    expect(inbox.accessStatus() == L"off", "honest initial access status");
    Activity emptyCard;
    expect(!inbox.presentCard(emptyCard, true), "empty inbox does not spam unauthorized card when not denied");

    // 3. Ingest real items, verify unread tracking, verification code action, markRead, remove, clear
    InboxItem first;
    first.id = L"h-1001";
    first.kind = L"notice";
    first.appId = L"WeChat";
    first.appName = L"微信";
    first.title = L"登录验证";
    first.body = L"您的验证码 482910，5 分钟内有效";
    first.timestampEpoch = 1730000100;
    first.systemNotificationId = 4201;

    InboxItem second;
    second.id = L"h-1002";
    second.kind = L"notice";
    second.appId = L"Feishu";
    second.appName = L"飞书";
    second.title = L"会议提醒";
    second.body = L"10:00 产品评审";
    second.timestampEpoch = 1730000200;
    second.systemNotificationId = 4202;

    expect(inbox.ingestRealItem(first), "ingests first real item");
    expect(inbox.ingestRealItem(second), "ingests second real item");
    expect(inbox.items().size() == 2, "inbox holds 2 items");
    expect(inbox.unreadCount() == 2, "unread count is 2");
    expect(inbox.findSystemNotificationId(L"h-1001") == 4201, "tracks systemNotificationId for h-1001");
    expect(inbox.collectSystemNotificationIds().size() == 2, "collects all systemNotificationIds");
    {
        auto listed = inbox.listJson();
        expect(listed.Size() == 2, "listJson returns 2 items");
        auto topObj = listed.GetObjectAt(0);
        auto actions = topObj.GetNamedArray(L"actions");
        bool hasMuteApp = false;
        for (const auto& a : actions) {
            if (a.GetString() == L"muteApp") hasMuteApp = true;
        }
        expect(hasMuteApp, "listJson exposes muteApp action for app-attributed notifications");
    }

    // Verify verification code extraction on real item
    bool foundOtp = false;
    for (const auto& item : inbox.items()) {
        if (item.id == L"h-1001" && item.verificationCode == L"482910") foundOtp = true;
    }
    expect(foundOtp, "extracts real verification code from notification");

    // Mark read & openApp action (with allowExternalActivation=false in unit test)
    expect(inbox.markRead(L"h-1001", true), "marks h-1001 as read");
    expect(inbox.unreadCount() == 1, "unread count drops to 1");
    Text openMsg = inbox.invokeAction(L"h-1002", L"openApp", nullptr, false);
    expect(!openMsg.empty(), "openApp action returns status message");
    expect(inbox.unreadCount() == 0, "openApp marks notification read");

    // Single-item remove & clear
    expect(inbox.remove(L"h-1001"), "removes h-1001");
    expect(inbox.items().size() == 1, "1 item remains after remove");
    expect(!inbox.ingestRealItem(first), "dismissed item is not re-ingested");
    inbox.clear();
    expect(inbox.items().empty(), "clear empties inbox");

    // 4. Corrupted notification_inbox.json preserved byte-for-byte
    Path corruptDir = makeTempDir(L"corrupt");
    Path corruptFile = corruptDir / L"notification_inbox.json";
    const std::string corruptPayload = "{\"readIds\": [BROKEN";
    {
        std::ofstream(corruptFile, std::ios::binary) << corruptPayload;
    }
    NotificationInbox broken;
    broken.load(corruptDir, 20);
    expect(!broken.error().empty(), "corrupted notification_inbox.json sets error");
    bool blockedClear = false;
    try {
        broken.clear();
    } catch (const wchar_t*) {
        blockedClear = true;
    }
    expect(blockedClear, "corrupted inbox refuses overwrite");
    std::ifstream verifyCorrupt(corruptFile, std::ios::binary);
    std::string afterBytes((std::istreambuf_iterator<char>(verifyCorrupt)), std::istreambuf_iterator<char>());
    expect(afterBytes == corruptPayload, "corrupted notification_inbox.json preserved byte-for-byte");

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(corruptDir, ec);
    }
    CoUninitialize();
    std::printf("notification_inbox_test: ALL PASS\n");
    return 0;
}
