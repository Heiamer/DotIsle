#pragma once
#include "center/json_util.h"
#include "center/settings_model.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dotisle::center {

inline constexpr std::string_view kDefaultPipeName = "LyricIsland.Native.Settings.v1";

struct IslandSnapshot {
    bool connected = false;
    std::string version;
    std::string renderer;
    uint32_t processId = 0;
    std::string dataDirectory;
    bool islandVisible = true;
    bool expanded = false;
    bool foregroundFullscreen = false;

    // Live media summary
    std::string mediaMode = "demo";
    bool isPlaying = false;
    std::string title;
    std::string artist;
    std::string currentLine;
    double positionSec = 0.0;
    double durationSec = 0.0;

    // Parsed core island settings from state.settings
    bool hasSettings = false;
    IslandSettings settings;
    json::Object rawSettings;

    std::string errorMessage;
};

struct IpcReply {
    bool ok = false;
    std::string message;
    json::Object payload;
};

// Builds a v1 newline-delimited JSON IPC request matching Cpp/island-core/src/settings.cpp
// and Go/settings-center/island/island.go.
[[nodiscard]] std::string encodeIpcRequest(std::string_view command, const json::Value& value = nullptr);
[[nodiscard]] std::string encodeSettingUpdateRequest(std::string_view key, const json::Value& value);

// Parses a v1 newline-delimited JSON IPC reply.
[[nodiscard]] IpcReply decodeIpcReply(std::string_view line);

// Parses a `state` command reply into a typed IslandSnapshot.
[[nodiscard]] IslandSnapshot parseStateSnapshot(std::string_view line);

} // namespace dotisle::center
