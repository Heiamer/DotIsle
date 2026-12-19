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

    std::cout << "ipc_protocol_test PASSED\n";
    return 0;
}
