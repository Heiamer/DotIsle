#include "cc/calendar_sync_model.h"
#include "cc/controller.h"
#include "cc/ipc_client.h"
#include "cc/runtime_bridge.h"
#include "cc/settings_store.h"
#include "test_check.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace dotisle::cc;

namespace {

const LayoutItem* findItemById(const LayoutTree& tree, std::string_view id) {
    for (const auto& item : tree.items) {
        if (item.id == id) return &item;
    }
    return nullptr;
}

void clickItem(Controller& ctrl, std::string_view id) {
    const auto& tree = ctrl.cachedLayout();
    const auto* it = findItemById(tree, id);
    CC_CHECK(it != nullptr);
    const float cx = it->rect.x + it->rect.w * 0.5f;
    const float cy = it->rect.y + it->rect.h * 0.5f;
    ctrl.onPointerDown(cx, cy);
    ctrl.onPointerUp(cx, cy);
}

void testModelSerializationAndClamping() {
    CalendarSyncSettings cfg;
    cfg.enabled = true;
    cfg.reminderLeadMinutes = 999; // clamps to 120
    cfg.syncIntervalMinutes = 1;   // clamps to 5
    cfg.todayOnly = true;
    cfg.showTodos = false;
    cfg.oneClickJoinEnabled = true;

    CalendarSourceItem src;
    src.id = "cal-1";
    src.name = "Work ICS";
    src.type = "caldav";
    src.url = "https://caldav.example.com/u/cal/";
    src.colorHex = "not-a-color";
    src.refreshIntervalMinutes = 2;
    src.username = "alice";
    src.credentialRef = "${CALDAV_TOKEN}";
    cfg.sources.push_back(src);

    cfg.clamp();
    CC_CHECK(cfg.reminderLeadMinutes == 120);
    CC_CHECK(cfg.syncIntervalMinutes == 5);
    CC_CHECK(cfg.sources.size() == 1);
    CC_CHECK(cfg.sources[0].type == "CalDav");
    CC_CHECK(cfg.sources[0].colorHex == "#2563EB");
    CC_CHECK(cfg.sources[0].refreshIntervalMinutes == 5);

    const JsonValue j = cfg.toJson();
    const CalendarSyncSettings roundTrip = CalendarSyncSettings::fromJson(j);
    CC_CHECK(roundTrip == cfg);
}

void testSettingsStoreLosslessPersistence() {
    const auto tempDir = std::filesystem::temp_directory_path() / "dotisle_cc_calendar_store_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);
    const auto settingsPath = tempDir / "settings.json";

    JsonValue seed = JsonValue::object();
    seed.set("UnknownTopKey", "preserve-me");
    JsonValue calSeed = JsonValue::object();
    calSeed.set("enabled", true);
    calSeed.set("reminderLeadMinutes", 15);
    calSeed.set("unknownNestedKey", 42);
    seed.set("CalendarSync", calSeed);
    {
        std::ofstream ofs(settingsPath, std::ios::binary);
        ofs << stringifyJson(seed, true);
    }

    SettingsStore store;
    CC_CHECK(store.loadFromFile(settingsPath));
    CC_CHECK(store.settings().calendarSync.reminderLeadMinutes == 15);

    store.settings().calendarSync.syncIntervalMinutes = 60;
    CalendarSourceItem src;
    src.id = "local-1";
    src.name = "Local Plan";
    src.type = "LocalIcsFile";
    src.url = (tempDir / "plan.ics").string();
    store.settings().calendarSync.sources.push_back(src);
    CC_CHECK(store.saveToFile(settingsPath));

    SettingsStore reloaded;
    CC_CHECK(reloaded.loadFromFile(settingsPath));
    CC_CHECK(reloaded.settings().calendarSync.syncIntervalMinutes == 60);
    CC_CHECK(reloaded.settings().calendarSync.sources.size() == 1);
    CC_CHECK(reloaded.settings().calendarSync.sources[0].url == src.url);
    CC_CHECK(reloaded.raw().find("UnknownTopKey") != nullptr);
    CC_CHECK(reloaded.raw().find("UnknownTopKey")->asString() == "preserve-me");
    const auto* calObj = reloaded.raw().find("CalendarSync");
    CC_CHECK(calObj != nullptr && calObj->isObject());
    CC_CHECK(calObj->find("unknownNestedKey") != nullptr);
    CC_CHECK(static_cast<int>(calObj->find("unknownNestedKey")->asNumber()) == 42);

    std::filesystem::remove_all(tempDir, ec);
}

void testIpcEncodersAndSnapshotDecode() {
    CalendarSyncSettings cfg;
    cfg.reminderLeadMinutes = 15;
    cfg.syncIntervalMinutes = 60;
    const auto req1 = encodeSetCalendarConfigRequest(cfg);
    auto p1 = parseJson(req1);
    CC_CHECK(p1 && p1->find("command")->asString() == "setCalendarConfig");
    CC_CHECK(static_cast<int>(p1->find("value")->find("reminderLeadMinutes")->asNumber()) == 15);

    CalendarSourceItem src;
    src.id = "s1";
    src.name = "Team";
    src.type = "IcsUrl";
    src.url = "https://calendar.example.com/team.ics";
    auto p2 = parseJson(encodeAddCalendarSourceRequest(src));
    CC_CHECK(p2 && p2->find("command")->asString() == "addCalendarSource");
    CC_CHECK(p2->find("value")->find("id")->asString() == "s1");

    auto p3 = parseJson(encodeRemoveCalendarSourceRequest("s1"));
    CC_CHECK(p3 && p3->find("command")->asString() == "removeCalendarSource");

    auto p4 = parseJson(encodeSetCalendarSourceEnabledRequest("s1", false));
    CC_CHECK(p4 && p4->find("command")->asString() == "setCalendarSourceEnabled");
    CC_CHECK(p4->find("value")->find("enabled")->asBool() == false);

    auto p5 = parseJson(encodeSyncCalendarNowRequest());
    CC_CHECK(p5 && p5->find("command")->asString() == "syncCalendarNow");

    auto p6 = parseJson(encodeDismissCalendarReminderRequest("evt@100", 300));
    CC_CHECK(p6 && p6->find("command")->asString() == "dismissCalendarReminder");
    CC_CHECK(static_cast<int>(p6->find("value")->find("snoozeSeconds")->asNumber()) == 300);

    auto p7 = parseJson(encodeJoinCalendarMeetingRequest("evt@100", "https://meet.google.com/abc-defg-hij"));
    CC_CHECK(p7 && p7->find("command")->asString() == "joinCalendarMeeting");

    // Snapshot decode
    JsonValue state = JsonValue::object();
    JsonValue cal = cfg.toJson();
    cal.set("totalEventCount", 3);
    cal.set("pendingTodoCount", 2);
    JsonValue rem = JsonValue::object();
    rem.set("uid", "evt-1");
    rem.set("occurrenceId", "evt-1@100");
    rem.set("summary", "Design Sync");
    rem.set("countdownText", "04:30");
    rem.set("meetingPlatform", "Zoom");
    rem.set("meetingUrl", "https://us02web.zoom.us/j/123");
    cal.set("activeReminder", rem);
    state.set("calendarSync", cal);

    IslandLiveSnapshot live;
    SettingsStore store;
    applyStateSnapshot(state, live, store);
    CC_CHECK(live.calendarSync.totalEventCount == 3);
    CC_CHECK(live.calendarSync.pendingTodoCount == 2);
    CC_CHECK(live.calendarSync.activeReminder.has_value());
    CC_CHECK(live.calendarSync.activeReminder->countdownText == "04:30");
    CC_CHECK(store.settings().calendarSync.reminderLeadMinutes == 15);
}

void testRuntimeBridgeOnlineOfflineAndControllerLayoutSignature() {
    const auto tempDir = std::filesystem::temp_directory_path() / "dotisle_cc_calendar_bridge_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);

    ControlCenterState state;
    state.activePage = PageId::FocusClipboard;
    state.viewportWidth = 1200.0f;
    state.viewportHeight = 3820.0f;
    CalendarReminderSummary rem;
    rem.uid = "m1";
    rem.occurrenceId = "m1@999";
    rem.summary = "Weekly Review";
    rem.meetingUrl = "https://vc.feishu.cn/j/123456";
    rem.meetingPlatform = "飞书会议";
    rem.countdownText = "05:00";
    rem.timeRangeText = "10:00 - 10:30";
    state.live.calendarSync.activeReminder = rem;

    // 1. Offline mode test
    std::vector<std::string> sentCommands;
    RuntimeBridge offlineBridge(
        state,
        [&](std::string_view cmd, const JsonValue&) {
            sentCommands.emplace_back(cmd);
            return IpcResponse{false, "offline", JsonValue::object(), true};
        },
        tempDir);
    Controller ctrl(state, offlineBridge.makeCallbacks());

    const auto builds0 = ctrl.layoutBuildCount();
    (void)ctrl.cachedLayout();
    const auto builds1 = ctrl.layoutBuildCount();
    CC_CHECK(builds1 == builds0 + 1);

    // Click lead time chip -> updates setting, persists offline, invalidates LayoutSignature
    clickItem(ctrl, "cal_lead_15");
    CC_CHECK(state.store.settings().calendarSync.reminderLeadMinutes == 15);
    CC_CHECK(!sentCommands.empty() && sentCommands.back() == "setCalendarConfig");
    (void)ctrl.cachedLayout();
    CC_CHECK(ctrl.layoutBuildCount() > builds1);

    // Fill inline calendar form & click add source -> adds source and persists to settings.json
    const auto buildsBeforeAdd = ctrl.layoutBuildCount();
    state.calendarSourceTypeInput = "IcsUrl";
    state.calendarSourceNameInput.value = "Work Calendar";
    state.calendarSourceUrlInput.value = "https://calendar.example.com/work.ics";
    clickItem(ctrl, "btn_calendar_add_source");
    CC_CHECK(state.store.settings().calendarSync.sources.size() == 1);
    CC_CHECK(state.store.settings().calendarSync.sources[0].name == "Work Calendar");
    CC_CHECK(state.store.settings().calendarSync.sources[0].url == "https://calendar.example.com/work.ics");
    CC_CHECK(state.calendarSourceNameInput.value.empty());
    CC_CHECK(state.calendarSourceUrlInput.value.empty());
    CC_CHECK(sentCommands.back() == "addCalendarSource");
    (void)ctrl.cachedLayout();
    CC_CHECK(ctrl.layoutBuildCount() > buildsBeforeAdd);

    // Verify settings.json was saved offline with the new source
    SettingsStore diskCheck;
    CC_CHECK(diskCheck.loadFromFile(tempDir / "settings.json"));
    CC_CHECK(diskCheck.settings().calendarSync.reminderLeadMinutes == 15);
    CC_CHECK(diskCheck.settings().calendarSync.sources.size() == 1);

    // Click join meeting & dismiss reminder
    clickItem(ctrl, "btn_calendar_join_meeting");
    CC_CHECK(sentCommands.back() == "joinCalendarMeeting");
    clickItem(ctrl, "btn_calendar_dismiss_reminder");
    CC_CHECK(sentCommands.back() == "dismissCalendarReminder");
    CC_CHECK(!state.live.calendarSync.activeReminder.has_value());

    // Toggle source & remove source
    const std::string srcId = state.store.settings().calendarSync.sources[0].id;
    clickItem(ctrl, "cal_src_toggle:" + srcId);
    CC_CHECK(!state.store.settings().calendarSync.sources[0].enabled);
    CC_CHECK(sentCommands.back() == "setCalendarSourceEnabled");
    clickItem(ctrl, "cal_src_remove:" + srcId);
    CC_CHECK(state.store.settings().calendarSync.sources.empty());
    CC_CHECK(sentCommands.back() == "removeCalendarSource");

    // 2. Online mode test
    RuntimeBridge onlineBridge(
        state,
        [&](std::string_view cmd, const JsonValue&) {
            sentCommands.emplace_back(cmd);
            JsonValue payload = JsonValue::object();
            JsonValue cal = state.store.settings().calendarSync.toJson();
            cal.set("totalEventCount", 7);
            cal.set("pendingTodoCount", 4);
            payload.set("calendarSync", cal);
            return IpcResponse{true, {}, payload, false};
        },
        tempDir);
    Controller onlineCtrl(state, onlineBridge.makeCallbacks());
    (void)onlineCtrl.cachedLayout();
    clickItem(onlineCtrl, "btn_calendar_sync_now");
    CC_CHECK(sentCommands.back() == "syncCalendarNow");
    CC_CHECK(state.live.calendarSync.totalEventCount == 7);
    CC_CHECK(state.live.calendarSync.pendingTodoCount == 4);

    std::filesystem::remove_all(tempDir, ec);
}

void testCalendarSourceUrlValidation() {
    // IcsUrl: accepts https:// and public http://; rejects SSRF private IPs, webcal/ftp/javascript, whitespace, empty
    CC_CHECK(isValidCalendarSourceUrl("IcsUrl", "https://calendar.example.com/basic.ics"));
    CC_CHECK(isValidCalendarSourceUrl("IcsUrl", "http://calendar.example.com/cal.ics"));
    CC_CHECK(!isValidCalendarSourceUrl("IcsUrl", "http://192.168.1.10/cal.ics"));
    CC_CHECK(!isValidCalendarSourceUrl("IcsUrl", "http://127.0.0.1/cal.ics"));
    CC_CHECK(!isValidCalendarSourceUrl("IcsUrl", "webcal://example.com/feed.ics"));
    CC_CHECK(!isValidCalendarSourceUrl("IcsUrl", ""));
    CC_CHECK(!isValidCalendarSourceUrl("IcsUrl", "   "));
    CC_CHECK(!isValidCalendarSourceUrl("IcsUrl", "ftp://example.com/feed.ics"));
    CC_CHECK(!isValidCalendarSourceUrl("IcsUrl", "javascript:alert(1)"));
    CC_CHECK(!isValidCalendarSourceUrl("IcsUrl", "https://"));
    CC_CHECK(!isValidCalendarSourceUrl("IcsUrl", "https://example.com/my cal.ics"));

    // CalDav: accepts https:// only; rejects http://, webcal://
    CC_CHECK(isValidCalendarSourceUrl("CalDav", "https://caldav.icloud.com/12345/calendars/"));
    CC_CHECK(!isValidCalendarSourceUrl("CalDav", "http://caldav.example.com/dav/"));
    CC_CHECK(!isValidCalendarSourceUrl("CalDav", "webcal://caldav.example.com/dav/"));

    // LocalIcsFile: accepts .ics / .ICS; rejects non-.ics, path traversal, URLs
    CC_CHECK(isValidCalendarSourceUrl("LocalIcsFile", "C:\\Calendars\\work.ics"));
    CC_CHECK(isValidCalendarSourceUrl("LocalIcsFile", "/home/user/WORK.ICS"));
    CC_CHECK(!isValidCalendarSourceUrl("LocalIcsFile", "C:\\Calendars\\work.txt"));
    CC_CHECK(!isValidCalendarSourceUrl("LocalIcsFile", "C:\\Calendars\\..\\work.ics"));
    CC_CHECK(!isValidCalendarSourceUrl("LocalIcsFile", "https://example.com/work.ics"));
}

} // namespace

int main() {
    testModelSerializationAndClamping();
    testSettingsStoreLosslessPersistence();
    testIpcEncodersAndSnapshotDecode();
    testCalendarSourceUrlValidation();
    testRuntimeBridgeOnlineOfflineAndControllerLayoutSignature();
    std::cout << "calendar_sync_model_test: ALL PASSED\n";
    return 0;
}
