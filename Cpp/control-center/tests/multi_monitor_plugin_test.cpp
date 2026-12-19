#include "cc/controller.h"
#include "cc/ipc_client.h"
#include "cc/json.h"
#include "cc/multi_monitor_plugin_model.h"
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

void testSettingsStoreLosslessPersistence() {
    SettingsStore store;
    const std::string initialJson = R"({
        "AlwaysOnTop": true,
        "UnknownFutureFlag": "keep-me",
        "multiMonitor": {
            "mode": "IndependentPerMonitor",
            "monitors": [
                {
                    "monitorId": "DISPLAY1",
                    "enabled": true,
                    "anchor": "TopCenter",
                    "offsetX": 10,
                    "offsetY": -4,
                    "visibility": "HideOnFullscreen",
                    "syncMode": "MirrorPrimary",
                    "cardWhitelist": ["music"]
                }
            ],
            "extraNestedKey": 42
        },
        "plugins": {
            "enabled": {
                "ci.watch": true,
                "pomodoro.lite": false
            },
            "extraPluginKey": "preserved"
        }
    })";
    CC_CHECK(store.loadFromJson(initialJson));
    CC_CHECK(store.settings().multiMonitor.mode == "IndependentPerMonitor");
    CC_CHECK(store.settings().multiMonitor.monitors.size() == 1);
    CC_CHECK(store.settings().multiMonitor.monitors[0].offsetX == 10);
    CC_CHECK(store.settings().plugins.isEnabled("ci.watch", false));
    CC_CHECK(!store.settings().plugins.isEnabled("pomodoro.lite", true));

    // Mutate and save to temp file, verify lossless preservation
    store.settings().multiMonitor.upsertPolicy(
        MonitorIslandPolicyItem{"DISPLAY2", true, "TopRight", -20, 6, "AlwaysShow", "Independent", {"timer"}});
    store.settings().plugins.setEnabled("pomodoro.lite", true);

    const auto tmpDir = std::filesystem::temp_directory_path() / "dotisle_cc_mm_plugin_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    const auto settingsPath = tmpDir / "settings.json";
    CC_CHECK(store.saveToFile(settingsPath));

    SettingsStore reloaded;
    CC_CHECK(reloaded.loadFromFile(settingsPath));
    CC_CHECK(reloaded.settings().multiMonitor.mode == "IndependentPerMonitor");
    CC_CHECK(reloaded.settings().multiMonitor.monitors.size() == 2);
    CC_CHECK(reloaded.settings().plugins.isEnabled("pomodoro.lite", false));
    CC_CHECK(reloaded.raw().find("UnknownFutureFlag") != nullptr);
    CC_CHECK(reloaded.raw().find("UnknownFutureFlag")->asString() == "keep-me");
    CC_CHECK(reloaded.raw().find("multiMonitor")->find("extraNestedKey") != nullptr);
    CC_CHECK(reloaded.raw().find("plugins")->find("extraPluginKey") != nullptr);

    std::filesystem::remove_all(tmpDir, ec);
}

void testIpcEncodersAndSnapshotDecoding() {
    MultiMonitorSettings mm{};
    mm.mode = "FollowCursor";
    mm.upsertPolicy(
        MonitorIslandPolicyItem{"DISPLAY1", true, "TopCenter", 0, 0, "HideOnFullscreen", "MirrorPrimary", {}});

    const std::string mmReq = encodeSetMultiMonitorConfigRequest(mm);
    auto mmDoc = parseJson(mmReq);
    CC_CHECK(mmDoc && mmDoc->isObject());
    CC_CHECK(mmDoc->find("command")->asString() == "setMultiMonitorConfig");
    CC_CHECK(mmDoc->find("value")->find("mode")->asString() == "FollowCursor");

    const std::string plEnReq = encodeSetPluginEnabledRequest("ci.watch", false);
    auto plEnDoc = parseJson(plEnReq);
    CC_CHECK(plEnDoc && plEnDoc->isObject());
    CC_CHECK(plEnDoc->find("command")->asString() == "setPluginEnabled");
    CC_CHECK(plEnDoc->find("value")->find("pluginId")->asString() == "ci.watch");
    CC_CHECK(!plEnDoc->find("value")->find("enabled")->asBool());

    PluginCardRuntimeItem card{};
    card.pluginId = "ci.watch";
    card.cardId = "build-1";
    card.title = "CI Build";
    card.subtitle = "Running";
    card.badge = "70%";
    card.progress = 0.7;
    card.actions = {{"open", "查看", "primary", true}};
    const std::string pushReq = encodePushPluginCardRequest(card, 45);
    auto pushDoc = parseJson(pushReq);
    CC_CHECK(pushDoc && pushDoc->isObject());
    CC_CHECK(pushDoc->find("command")->asString() == "pushPluginCard");
    CC_CHECK(pushDoc->find("value")->find("ttlSeconds")->asNumber() == 45.0);

    // Apply state snapshot containing multiMonitor + pluginCards
    JsonValue snap = JsonValue::object();
    snap.set("success", true);
    JsonValue mmSnap = mm.toJson();
    mmSnap.set("primaryMonitorId", "DISPLAY1");
    mmSnap.set("activeMonitorId", "DISPLAY2");
    JsonArray insts;
    JsonValue i1 = JsonValue::object();
    i1.set("monitorId", "DISPLAY1");
    i1.set("visible", true);
    insts.push_back(std::move(i1));
    mmSnap.set("instances", JsonValue(std::move(insts)));
    snap.set("multiMonitor", std::move(mmSnap));

    JsonValue pcSnap = JsonValue::object();
    pcSnap.set("pluginsDir", "Data/plugins");
    JsonArray pluginsArr;
    JsonValue p1 = JsonValue::object();
    p1.set("id", "ci.watch");
    p1.set("name", "CI Watch");
    p1.set("version", "1.0.0");
    p1.set("enabled", true);
    p1.set("activeCardCount", 1);
    pluginsArr.push_back(std::move(p1));
    pcSnap.set("plugins", JsonValue(std::move(pluginsArr)));

    JsonArray cardsArr;
    JsonValue c1 = JsonValue::object();
    c1.set("pluginId", "ci.watch");
    c1.set("cardId", "build-1");
    c1.set("title", "CI Build");
    c1.set("subtitle", "Running");
    c1.set("badge", "70%");
    c1.set("progress", 0.7);
    cardsArr.push_back(std::move(c1));
    pcSnap.set("cards", JsonValue(std::move(cardsArr)));
    snap.set("pluginCards", std::move(pcSnap));

    IslandLiveSnapshot live{};
    SettingsStore store;
    applyStateSnapshot(snap, live, store);
    CC_CHECK(store.settings().multiMonitor.mode == "FollowCursor");
    CC_CHECK(live.multiMonitorActiveId == "DISPLAY2");
    CC_CHECK(live.multiMonitorActiveInstanceCount == 1);
    CC_CHECK(live.pluginManifests.size() == 1);
    CC_CHECK(live.pluginManifests[0].id == "ci.watch");
    CC_CHECK(live.activePluginCards.size() == 1);
    CC_CHECK(live.activePluginCards[0].cardId == "build-1");
}

void testControllerAndLayoutSignatureInvalidation() {
    ControlCenterState state{};
    state.activePage = PageId::Island;
    state.islandSubTab = 2;
    state.viewportWidth = 1200.0f;
    state.viewportHeight = 1400.0f;
    state.live.displays = {
        {"DISPLAY1", R"(\\.\DISPLAY1)", "主屏", true},
        {"DISPLAY2", R"(\\.\DISPLAY2)", "副屏", false},
    };

    std::vector<std::string> emittedSystemCmds;
    std::vector<std::string> emittedExtCmds;
    ControllerCallbacks cbs{};
    cbs.onSystemCommand = [&](std::string_view cmd, const JsonValue&) { emittedSystemCmds.emplace_back(cmd); };
    cbs.onExtensionCommand = [&](std::string_view cmd, const JsonValue&) { emittedExtCmds.emplace_back(cmd); };

    Controller ctrl(state, cbs);
    const auto& tree1 = ctrl.cachedLayout();
    const auto builds1 = ctrl.layoutBuildCount();
    CC_CHECK(tree1.findById("card_multi_monitor") != nullptr);
    CC_CHECK(tree1.findById("seg_multi_monitor_mode") != nullptr);
    CC_CHECK(tree1.findById("mm_mon_toggle_DISPLAY2") != nullptr);
    CC_CHECK(tree1.findById("mm_mon_fs_DISPLAY2") != nullptr);
    CC_CHECK(tree1.findById("mm_mon_sync_DISPLAY2") != nullptr);

    // Click right-most segment ("多屏独立岛") — scroll into view on unified single-column Island page
    const auto* seg = tree1.findById("seg_multi_monitor_mode");
    state.scrollOffsetY = std::max(0.0f, seg->rect.y - 80.0f);
    const auto& tree1Scrolled = ctrl.cachedLayout();
    const auto* segScrolled = tree1Scrolled.findById("seg_multi_monitor_mode");
    const float clickX = segScrolled->rect.x + segScrolled->rect.w * 0.85f;
    const float clickY = segScrolled->rect.y + segScrolled->rect.h * 0.5f;
    ctrl.onPointerDown(clickX, clickY);
    ctrl.onPointerUp(clickX, clickY);
    CC_CHECK(state.store.settings().multiMonitor.mode == "IndependentPerMonitor");
    CC_CHECK(!emittedSystemCmds.empty() && emittedSystemCmds.back() == "setMultiMonitorConfig");

    // Adding a display invalidates LayoutSignature automatically
    state.live.displays.push_back({"DISPLAY3", R"(\\.\DISPLAY3)", "副屏 3", false});
    const auto& tree2 = ctrl.cachedLayout();
    CC_CHECK(ctrl.layoutBuildCount() > builds1);
    CC_CHECK(tree2.findById("mm_mon_toggle_DISPLAY3") != nullptr);

    // Test plugin cards grouped UI + LayoutSignature on unified Island page
    state.activePage = PageId::Island;
    state.viewportHeight = 3200.0f;
    state.live.pluginManifests = {
        {"ci.watch", "CI Watch", "1.0.0", "DotIsle", "desc", {"card.push"}, "ipc", 3000, true, true, "", 1},
    };
    const auto& intTree = ctrl.cachedLayout();
    const auto buildsInt = ctrl.layoutBuildCount();
    CC_CHECK(intTree.findById("card_plugin_cards") != nullptr);
    CC_CHECK(intTree.findById("btn_plugins_reload") != nullptr);
    const auto* sw = intTree.findById("sw_plugin_card_ci.watch");
    CC_CHECK(sw != nullptr);

    state.scrollOffsetY = std::max(0.0f, state.scrollOffsetY + sw->rect.y - 80.0f);
    const auto& intTreeScrolled = ctrl.cachedLayout();
    const auto* swScrolled = intTreeScrolled.findById("sw_plugin_card_ci.watch");
    ctrl.onPointerDown(swScrolled->rect.x + swScrolled->rect.w * 0.5f, swScrolled->rect.y + swScrolled->rect.h * 0.5f);
    ctrl.onPointerUp(swScrolled->rect.x + swScrolled->rect.w * 0.5f, swScrolled->rect.y + swScrolled->rect.h * 0.5f);
    CC_CHECK(!state.store.settings().plugins.isEnabled("ci.watch", true));
    CC_CHECK(!emittedExtCmds.empty() && emittedExtCmds.back() == "setPluginEnabled");

    // Adding an active plugin card invalidates LayoutSignature
    state.live.activePluginCards.push_back({"c1", "ci.watch", "Build", "ok", "OK", 1.0, "#10B981", "OK", {}, 10000});
    const auto& intTree2 = ctrl.cachedLayout();
    CC_CHECK(ctrl.layoutBuildCount() > buildsInt);
    CC_CHECK(intTree2.findById("plugin_card_row_ci.watch_c1") != nullptr);
}

void testRuntimeBridgeOfflineDiscoveryAndPersistence() {
    const auto tmpDir = std::filesystem::temp_directory_path() / "dotisle_cc_bridge_mm_plugin_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir / "plugins" / "weather.card", ec);
    {
        std::ofstream ofs(tmpDir / "plugins" / "weather.card" / "manifest.json", std::ios::binary);
        ofs << R"({"id":"weather.card","name":"轻量天气","version":"0.2.0","author":"DotIsle","permissions":["card.push"]})";
    }

    ControlCenterState state{};
    auto offlineIpc = [](std::string_view, const JsonValue&) -> IpcResponse {
        return IpcResponse{false, "offline", JsonValue::object(), true};
    };
    RuntimeBridge bridge(state, offlineIpc, tmpDir);
    bridge.bootstrap();

    // Offline bootstrap discovered local plugin
    CC_CHECK(state.live.pluginManifests.size() == 1);
    CC_CHECK(state.live.pluginManifests[0].id == "weather.card");
    CC_CHECK(state.live.pluginManifests[0].enabled);

    // Offline toggle persists to Data/settings.json
    auto cbs = bridge.makeCallbacks();
    state.store.settings().plugins.setEnabled("weather.card", false);
    JsonValue plPayload = JsonValue::object();
    plPayload.set("pluginId", "weather.card");
    plPayload.set("enabled", false);
    cbs.onExtensionCommand("setPluginEnabled", plPayload);

    state.store.settings().multiMonitor.mode = "IndependentPerMonitor";
    cbs.onSystemCommand("setMultiMonitorConfig", state.store.settings().multiMonitor.toJson());

    SettingsStore verifyStore;
    CC_CHECK(verifyStore.loadFromFile(tmpDir / "settings.json"));
    CC_CHECK(verifyStore.settings().multiMonitor.mode == "IndependentPerMonitor");
    CC_CHECK(!verifyStore.settings().plugins.isEnabled("weather.card", true));

    std::filesystem::remove_all(tmpDir, ec);
}

} // namespace

int main() {
    testSettingsStoreLosslessPersistence();
    testIpcEncodersAndSnapshotDecoding();
    testControllerAndLayoutSignatureInvalidation();
    testRuntimeBridgeOfflineDiscoveryAndPersistence();
    std::cout << "multi_monitor_plugin_test PASSED\n";
    return 0;
}
