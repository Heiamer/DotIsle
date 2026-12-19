#include "cc/ipc_client.h"

#include "test_check.h"
#include <iostream>

int main() {
    using namespace dotisle::cc;

    // 1. Pipe name resolution & Windows path formatting
    CC_CHECK(resolvePipeName("LyricIsland.Settings.test.42") == "LyricIsland.Settings.test.42");
    CC_CHECK(buildWindowsPipePath("LyricIsland.Native.Settings.v1") == R"(\\.\pipe\LyricIsland.Native.Settings.v1)");

    // 2. v1 request encoding (newline-delimited JSON)
    const auto stateReq = encodeV1Request("state");
    CC_CHECK(!stateReq.empty() && stateReq.back() == '\n');
    auto parsedReq = parseJson(stateReq);
    CC_CHECK(parsedReq && parsedReq->isObject());
    CC_CHECK(parsedReq->find("version")->asNumber() == 1.0);
    CC_CHECK(parsedReq->find("command")->asString() == "state");

    const auto updateReq = encodeUpdateSettingRequest("IslandOpacity", 85);
    CC_CHECK(updateReq.back() == '\n');
    auto parsedUpd = parseJson(updateReq);
    CC_CHECK(parsedUpd && parsedUpd->find("command")->asString() == "update");
    CC_CHECK(parsedUpd->find("value")->find("key")->asString() == "IslandOpacity");
    CC_CHECK(parsedUpd->find("value")->find("value")->asNumber() == 85.0);

    // 3. v1 response decoding & state snapshot application
    const std::string stateRespLine = R"({
        "success": true,
        "version": "5.6.2",
        "islandVisible": true,
        "expanded": true,
        "foregroundFullscreen": false,
        "isPlaying": true,
        "title": "Afterglow",
        "artist": "DotIsle",
        "currentLine": "晚风经过海岸",
        "position": 42,
        "duration": 216,
        "settings": {
            "IslandOpacity": 90,
            "CompactWidth": 300,
            "dockMode": "Side",
            "IslandMaterial": "AcrylicClassic"
        }
    })" "\n";

    const auto decoded = decodeV1Response(stateRespLine);
    CC_CHECK(decoded.success);

    IslandLiveSnapshot live{};
    SettingsStore store{};
    applyStateSnapshot(decoded.payload, live, store);
    CC_CHECK(live.connected);
    CC_CHECK(live.expanded);
    CC_CHECK(live.title == "Afterglow");
    CC_CHECK(live.currentLine == "晚风经过海岸");
    CC_CHECK(store.settings().islandOpacity == 90);
    CC_CHECK(store.settings().compactWidth == 300);
    CC_CHECK(store.settings().dockMode == "Side");
    CC_CHECK(store.settings().islandMaterial == "AcrylicClassic");

    // 4. Error response decoding
    const auto errResp = decodeV1Response("{\"success\":false,\"message\":\"invalid v1 request\"}\n");
    CC_CHECK(!errResp.success);
    CC_CHECK(errResp.error == "invalid v1 request");

    // 5. Desktop Widget IPC encoding & state snapshot parsing (Phase 2)
    DesktopWidgetItem w{};
    w.id = "w-music-9";
    w.kind = "music";
    w.size = "medium";
    w.material = "solidDark";
    w.opacity = 0.90;
    w.scale = 1.25;
    w.x = 64;
    w.y = 96;
    w.displayId = "DISPLAY2";
    w.locked = true;

    const auto addLine = encodeWidgetAddRequest(w);
    auto addParsed = parseJson(addLine);
    CC_CHECK(addParsed && addParsed->find("command")->asString() == "widgetAdd");
    CC_CHECK(addParsed->find("value")->find("kind")->asString() == "music");
    CC_CHECK(addParsed->find("value")->find("displayPosition")->find("display")->asString() == "DISPLAY2");

    const auto updLine = encodeWidgetUpdateRequest(w);
    auto updParsed = parseJson(updLine);
    CC_CHECK(updParsed && updParsed->find("command")->asString() == "widgetUpdate");
    CC_CHECK(updParsed->find("value")->find("id")->asString() == "w-music-9");
    CC_CHECK(updParsed->find("value")->find("locked")->asBool() == true);

    const auto rmLine = encodeWidgetRemoveRequest("w-music-9");
    auto rmParsed = parseJson(rmLine);
    CC_CHECK(rmParsed && rmParsed->find("command")->asString() == "widgetRemove");
    CC_CHECK(rmParsed->find("value")->find("id")->asString() == "w-music-9");

    const std::string widgetSnap = R"({
        "success": true,
        "displays": [
            { "id": "DISPLAY1", "device": "\\\\.\\DISPLAY1", "label": "主显示器", "primary": true },
            { "id": "DISPLAY2", "device": "\\\\.\\DISPLAY2", "label": "扩展屏", "primary": false }
        ],
        "desktopWidgets": [
            { "id": "w-clock-1", "kind": "clock", "size": "small", "material": "solidLight", "opacity": 0.95, "scale": 1.1, "x": 40, "y": 40, "hidden": false }
        ],
        "settings": { "WidgetSystemEnabled": true }
    })" "\n";
    const auto wResp = decodeV1Response(widgetSnap);
    CC_CHECK(wResp.success);
    applyStateSnapshot(wResp.payload, live, store);
    CC_CHECK(live.displays.size() == 2);
    CC_CHECK(live.displays[1].label == "扩展屏");
    CC_CHECK(store.settings().desktopWidgets.size() == 1);
    CC_CHECK(store.settings().desktopWidgets[0].id == "w-clock-1");
    CC_CHECK(store.settings().desktopWidgets[0].material == "solidLight");

    // 6. Phase 3 Appearance IPC encoding & snapshot application
    const auto seedReq = encodeUpdateSettingRequest("IslandDynamicSeedColor", "#6366F1");
    auto seedParsed = parseJson(seedReq);
    CC_CHECK(seedParsed && seedParsed->find("command")->asString() == "update");
    CC_CHECK(seedParsed->find("value")->find("key")->asString() == "IslandDynamicSeedColor");
    CC_CHECK(seedParsed->find("value")->find("value")->asString() == "#6366F1");

    const auto radiusReq = encodeUpdateSettingRequest("MotionRadius", 36);
    auto radiusParsed = parseJson(radiusReq);
    CC_CHECK(radiusParsed && radiusParsed->find("value")->find("key")->asString() == "MotionRadius");
    CC_CHECK(radiusParsed->find("value")->find("value")->asNumber() == 36.0);

    const auto fontReq = encodeUpdateSettingRequest("IslandFontFamily", "Space Mono");
    auto fontParsed = parseJson(fontReq);
    CC_CHECK(fontParsed && fontParsed->find("value")->find("key")->asString() == "IslandFontFamily");
    CC_CHECK(fontParsed->find("value")->find("value")->asString() == "Space Mono");

    const auto resetReq = encodeV1Request("resetSettingsColors");
    auto resetParsed = parseJson(resetReq);
    CC_CHECK(resetParsed && resetParsed->find("command")->asString() == "resetSettingsColors");

    std::cout << "ipc_protocol_test PASSED\n";
    return 0;
}
