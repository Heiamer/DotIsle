#include "cc/controller.h"
#include "cc/ipc_client.h"
#include "cc/productivity_model.h"
#include "cc/runtime_bridge.h"
#include "cc/settings_store.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void require(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++gFailures;
    }
}

void testLosslessSettingsRoundTrip() {
    using namespace dotisle::cc;

    const std::string raw = R"({
        "IslandOpacity": 88,
        "ClipboardHistoryEnabled": true,
        "ClipboardHistoryLimit": 75,
        "ClipboardHotkey": "Alt+Shift+V",
        "ClipboardAutoPaste": true,
        "ClipboardIgnoreSensitive": false,
        "ClipboardExcludedApps": ["KeePassXC.exe", "1Password.exe"],
        "FileShelf": {
            "enabled": true,
            "autoExpandOnDrag": false,
            "mode": "move",
            "maxItems": 40,
            "ttlMinutes": 120,
            "clearOnExit": false,
            "customShelfFlag": "keep-me"
        },
        "UnreadInbox": {
            "enabled": true,
            "maxItems": 180,
            "includeIm": true,
            "includeSystem": false,
            "includeMail": true,
            "includePlugin": true,
            "collectDuringDnd": false,
            "mutedSources": ["system"],
            "futureInboxField": 42
        },
        "UnknownTopLevelKey": {"nested": true}
    })";

    SettingsStore store;
    require(store.loadFromJson(raw), "SettingsStore should parse Step 6 settings");
    const auto& s = store.settings();
    require(s.clipboard.enabled, "clipboard.enabled parsed");
    require(s.clipboard.historyLimit == 75, "clipboard.historyLimit parsed");
    require(s.clipboard.hotkey == "Alt+Shift+V", "clipboard.hotkey parsed");
    require(s.hotkeys.clipboard == "Alt+Shift+V", "hotkeys.clipboard synced");
    require(s.clipboard.autoPaste, "clipboard.autoPaste parsed");
    require(!s.clipboard.ignoreSensitive, "clipboard.ignoreSensitive parsed");
    require(s.clipboard.excludedApps.size() == 2, "clipboard.excludedApps parsed");

    require(s.fileShelf.enabled, "fileShelf.enabled parsed");
    require(!s.fileShelf.autoExpandOnDrag, "fileShelf.autoExpandOnDrag parsed");
    require(s.fileShelf.mode == "move", "fileShelf.mode parsed");
    require(s.fileShelf.maxItems == 40, "fileShelf.maxItems parsed");
    require(s.fileShelf.ttlMinutes == 120, "fileShelf.ttlMinutes parsed");
    require(!s.fileShelf.clearOnExit, "fileShelf.clearOnExit parsed");

    require(s.unreadInbox.enabled, "unreadInbox.enabled parsed");
    require(s.unreadInbox.maxItems == 180, "unreadInbox.maxItems parsed");
    require(s.unreadInbox.includeIm, "unreadInbox.includeIm parsed");
    require(!s.unreadInbox.includeSystem, "unreadInbox.includeSystem parsed");
    require(s.unreadInbox.includeMail, "unreadInbox.includeMail parsed");
    require(s.unreadInbox.includePlugin, "unreadInbox.includePlugin parsed");
    require(!s.unreadInbox.collectDuringDnd, "unreadInbox.collectDuringDnd parsed");
    require(s.unreadInbox.mutedSources.size() == 1 && s.unreadInbox.mutedSources[0] == "system",
            "unreadInbox.mutedSources parsed");

    // Mutate and save losslessly
    store.settings().clipboard.historyLimit = 999; // should clamp to 200
    store.settings().fileShelf.ttlMinutes = 5000;  // should clamp to 1440
    store.settings().unreadInbox.maxItems = 5;     // should clamp to 10
    const std::string dumped = store.toJsonString(true);
    const auto parsed = parseJson(dumped);
    require(parsed.has_value() && parsed->isObject(), "dumped JSON is valid object");
    require(parsed->find("UnknownTopLevelKey") != nullptr, "unknown top-level key preserved");
    require(static_cast<int>(parsed->find("ClipboardHistoryLimit")->asNumber()) == 200,
            "clipboard historyLimit clamped to 200");
    require(parsed->find("FileShelf")->find("customShelfFlag")->asString() == "keep-me",
            "unknown nested FileShelf key preserved");
    require(static_cast<int>(parsed->find("FileShelf")->find("ttlMinutes")->asNumber()) == 1440,
            "fileShelf ttlMinutes clamped");
    require(static_cast<int>(parsed->find("UnreadInbox")->find("futureInboxField")->asNumber()) == 42,
            "unknown nested UnreadInbox key preserved");
    require(static_cast<int>(parsed->find("UnreadInbox")->find("maxItems")->asNumber()) == 10,
            "unreadInbox maxItems clamped");
}

void testIpcEncodersAndSnapshot() {
    using namespace dotisle::cc;

    // Verify IPC encoders
    {
        ClipboardSettings cfg{};
        cfg.enabled = true;
        cfg.historyLimit = 60;
        cfg.ignoreSensitive = true;
        const std::string line = encodeSetClipboardConfigRequest(cfg);
        const auto obj = parseJson(line);
        require(obj.has_value() && obj->find("command") && obj->find("command")->asString() == "setClipboardConfig",
                "encodeSetClipboardConfigRequest command matches");
        require(obj->find("value") && obj->find("value")->find("historyLimit") &&
                    static_cast<int>(obj->find("value")->find("historyLimit")->asNumber()) == 60,
                "historyLimit encoded");
    }
    {
        FileShelfSettings cfg{};
        cfg.enabled = true;
        cfg.autoExpandOnDrag = false;
        cfg.clearOnExit = false;
        const std::string line = encodeSetShelfConfigRequest(cfg);
        const auto obj = parseJson(line);
        require(obj.has_value() && obj->find("command") && obj->find("command")->asString() == "setShelfConfig",
                "encodeSetShelfConfigRequest command matches");
        require(obj->find("value") && obj->find("value")->find("clearOnExit") &&
                    obj->find("value")->find("clearOnExit")->asBool() == false,
                "clearOnExit encoded");
    }
    {
        UnreadInboxSettings cfg{};
        cfg.enabled = true;
        cfg.includeMail = false;
        const std::string line = encodeSetUnreadInboxConfigRequest(cfg);
        const auto obj = parseJson(line);
        require(obj.has_value() && obj->find("command") && obj->find("command")->asString() == "setUnreadInboxConfig",
                "encodeSetUnreadInboxConfigRequest command matches");
        require(obj->find("value") && obj->find("value")->find("includeMail") &&
                    obj->find("value")->find("includeMail")->asBool() == false,
                "includeMail encoded");
    }
    {
        const auto pinObj = parseJson(encodePinClipboardItemRequest("cb-1", true));
        require(pinObj && pinObj->find("command") && pinObj->find("command")->asString() == "pinClipboardItem" &&
                    pinObj->find("value") && pinObj->find("value")->find("id") &&
                    pinObj->find("value")->find("id")->asString() == "cb-1",
                "encodePinClipboardItemRequest matches");
        const auto markObj = parseJson(encodeInboxMarkAllReadRequest());
        require(markObj && markObj->find("command") && markObj->find("command")->asString() == "inboxMarkAllRead",
                "encodeInboxMarkAllReadRequest matches");
    }

    // Verify applyStateSnapshot parses clipboard, shelf, unreadInbox
    JsonValue snap = JsonValue::object();
    snap.set("version", "5.6.3");
    JsonValue cb = JsonValue::object();
    cb.set("totalCount", 12);
    cb.set("pinnedCount", 2);
    cb.set("unpinnedCount", 10);
    cb.set("paused", false);
    JsonValue cbItems = JsonValue::array();
    JsonValue cb1 = JsonValue::object();
    cb1.set("id", "cb-1");
    cb1.set("kind", "text");
    cb1.set("preview", "hello world");
    cb1.set("pinned", true);
    cbItems.asArrayMut().push_back(std::move(cb1));
    cb.set("items", std::move(cbItems));
    snap.set("clipboard", std::move(cb));

    JsonValue sh = JsonValue::object();
    sh.set("count", 2);
    sh.set("totalSizeBytes", 2048.0);
    sh.set("totalSizeText", "2.0 KB");
    sh.set("oversizedWarning", false);
    snap.set("shelf", std::move(sh));

    JsonValue inbox = JsonValue::object();
    inbox.set("totalUnread", 7);
    inbox.set("imUnread", 4);
    inbox.set("systemUnread", 1);
    inbox.set("mailUnread", 1);
    inbox.set("pluginUnread", 1);
    snap.set("unreadInbox", std::move(inbox));

    IslandLiveSnapshot live{};
    SettingsStore store;
    applyStateSnapshot(snap, live, store);
    require(live.clipboard.totalCount == 12 && live.clipboard.pinnedCount == 2,
            "applyStateSnapshot parsed clipboard counts");
    require(live.clipboard.recentItems.size() == 1 && live.clipboard.recentItems[0].id == "cb-1",
            "applyStateSnapshot parsed clipboard recentItems");
    require(live.fileShelf.count == 2 && live.fileShelf.totalSizeBytes == 2048u,
            "applyStateSnapshot parsed shelf stats");
    require(live.unreadInbox.totalUnread == 7 && live.unreadInbox.imUnread == 4 && live.unreadInbox.pluginUnread == 1,
            "applyStateSnapshot parsed unreadInbox counts");
}

void testControllerAndLayoutSignature() {
    using namespace dotisle::cc;

    ControlCenterState state{};
    state.activePage = PageId::FocusClipboard;
    state.viewportWidth = 1200.0f;
    state.viewportHeight = 1600.0f;
    state.live.clipboard.totalCount = 5;
    state.live.clipboard.pinnedCount = 1;
    state.live.fileShelf.count = 2;
    state.live.fileShelf.totalSizeBytes = 4096u;

    std::vector<std::string> emittedCmds;
    ControllerCallbacks cbs{};
    cbs.onExtensionCommand = [&](std::string_view cmd, const JsonValue&) { emittedCmds.emplace_back(cmd); };
    Controller ctrl(state, cbs);

    const auto& tree1 = ctrl.cachedLayout();
    const auto builds1 = ctrl.layoutBuildCount();
    require(tree1.findById("card_clipboard_history") != nullptr, "IslandCore renders Clipboard History card");
    require(tree1.findById("card_file_shelf") != nullptr, "IslandCore renders File Shelf card");
    require(tree1.findById("sw_clipboard_enabled") != nullptr, "sw_clipboard_enabled present");
    require(tree1.findById("sw_shelf_auto_expand") != nullptr, "sw_shelf_auto_expand present");

    // Mutate live clipboard count -> LayoutSignature must invalidate cache automatically
    state.live.clipboard.totalCount = 6;
    (void)ctrl.cachedLayout();
    require(ctrl.layoutBuildCount() == builds1 + 1, "LayoutSignature invalidated on clipboard totalCount change");

    // Click sw_clipboard_enabled
    const auto* swCb = ctrl.cachedLayout().findById("sw_clipboard_enabled");
    require(swCb != nullptr, "sw_clipboard_enabled found");
    ctrl.onPointerDown(swCb->rect.x + 10.0f, swCb->rect.y + 10.0f);
    ctrl.onPointerUp(swCb->rect.x + 10.0f, swCb->rect.y + 10.0f);
    require(!state.store.settings().clipboard.enabled, "sw_clipboard_enabled toggled false");
    require(!emittedCmds.empty() && emittedCmds.back() == "setClipboardConfig",
            "sw_clipboard_enabled emitted setClipboardConfig");

    // Click btn_shelf_clear
    const auto* btnShelfClear = ctrl.cachedLayout().findById("btn_shelf_clear");
    require(btnShelfClear != nullptr, "btn_shelf_clear found");
    ctrl.onPointerDown(btnShelfClear->rect.x + 10.0f, btnShelfClear->rect.y + 10.0f);
    ctrl.onPointerUp(btnShelfClear->rect.x + 10.0f, btnShelfClear->rect.y + 10.0f);
    require(state.live.fileShelf.count == 0, "btn_shelf_clear zeroed count");
    require(emittedCmds.back() == "shelfClear", "btn_shelf_clear emitted shelfClear");

    // Switch to NotificationsDevices page and verify Unread Inbox card
    state.activePage = PageId::NotificationsDevices;
    state.viewportHeight = 3300.0f;
    state.live.unreadInbox.totalUnread = 4;
    state.live.unreadInbox.imUnread = 2;
    state.live.unreadInbox.mailUnread = 2;
    const auto& intTree = ctrl.cachedLayout();
    require(intTree.findById("card_unread_inbox") != nullptr, "Integrations renders Unread Inbox card");
    const auto* markAll = intTree.findById("btn_unread_inbox_mark_all_read");
    require(markAll != nullptr, "btn_unread_inbox_mark_all_read found");
    ctrl.onPointerDown(markAll->rect.x + 10.0f, markAll->rect.y + 10.0f);
    ctrl.onPointerUp(markAll->rect.x + 10.0f, markAll->rect.y + 10.0f);
    require(state.live.unreadInbox.totalUnread == 0, "btn_unread_inbox_mark_all_read zeroed totalUnread");
    require(emittedCmds.back() == "inboxMarkAllRead", "emitted inboxMarkAllRead");
}

void testRuntimeBridgeOfflinePersistence() {
    using namespace dotisle::cc;

    const auto tmpDir = std::filesystem::temp_directory_path() / "dotisle_step6_bridge_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);

    ControlCenterState state{};
    auto offlineIpc = [](std::string_view, const JsonValue&) -> IpcResponse {
        return IpcResponse{false, "offline", JsonValue::object(), true};
    };
    RuntimeBridge bridge(state, offlineIpc, tmpDir);
    state.store.settings().clipboard.historyLimit = 88;
    state.store.settings().fileShelf.clearOnExit = false;
    state.store.settings().unreadInbox.includePlugin = false;
    state.store.syncToRaw();

    const auto cbs = bridge.makeCallbacks();
    cbs.onExtensionCommand("setClipboardConfig", state.store.settings().clipboard.toConfigPayload());
    cbs.onExtensionCommand("setShelfConfig", state.store.settings().fileShelf.toJson());
    cbs.onExtensionCommand("setUnreadInboxConfig", state.store.settings().unreadInbox.toJson());

    SettingsStore reloaded;
    require(reloaded.loadFromFile(tmpDir / "settings.json"), "offline bridge persisted settings.json");
    require(reloaded.settings().clipboard.historyLimit == 88, "persisted clipboard.historyLimit");
    require(!reloaded.settings().fileShelf.clearOnExit, "persisted fileShelf.clearOnExit");
    require(!reloaded.settings().unreadInbox.includePlugin, "persisted unreadInbox.includePlugin");

    std::filesystem::remove_all(tmpDir, ec);
}

} // namespace

int main() {
    testLosslessSettingsRoundTrip();
    testIpcEncodersAndSnapshot();
    testControllerAndLayoutSignature();
    testRuntimeBridgeOfflinePersistence();

    if (gFailures > 0) {
        std::cerr << "productivity_model_test FAILED with " << gFailures << " error(s)\n";
        return 1;
    }
    std::cout << "productivity_model_test: ALL PASSED\n";
    return 0;
}
