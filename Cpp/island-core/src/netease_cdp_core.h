#pragma once

// 纯 C++23 网易云音乐 CDP WebSocket 路径校验、曲目 ID 校验与响应帧解析核心
// （零 Win32/WinRT 依赖，供 netease_cdp.cpp 与跨平台 ASan/UBSan 模糊测试共享）。

#include "config_backup.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace island::netease_cdp_core {

inline constexpr std::size_t kMaxCdpFrameBytes = 65536u;

/// 严格校验本机 127.0.0.1:<port>/devtools/page/<id> WebSocket 调试地址。
inline bool validNeteaseWebSocketPath(std::string_view url, std::uint16_t port, std::string& outPath) {
    outPath.clear();
    if (port == 0 || url.size() > 256u) return false;
    const std::string prefix = "ws://127.0.0.1:" + std::to_string(port);
    if (!url.starts_with(prefix)) return false;
    const std::string_view path = url.substr(prefix.size());
    constexpr std::string_view kMarker = "/devtools/page/";
    if (!path.starts_with(kMarker)) return false;
    const std::string_view id = path.substr(kMarker.size());
    if (id.empty() || id.size() > 128u) return false;
    for (char c : id) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-') return false;
    }
    outPath = std::string(path);
    return true;
}

/// 严格校验网易云曲目数字 ID（1..32 位纯 ASCII 数字）。
inline bool validNeteaseSongId(std::wstring_view songId) noexcept {
    if (songId.empty() || songId.size() > 32u) return false;
    return std::ranges::all_of(songId, [](wchar_t c) noexcept { return c >= L'0' && c <= L'9'; });
}

/// 解析 CDP WebSocket 文本响应帧并提取 `result.result.value` 规范 JSON 字符串。
/// 拒绝超大帧、畸形 JSON、不匹配 id、包含 error/exceptionDetails 或非对象 value 的帧。
inline std::optional<std::string> extractCdpEvaluateValueJson(std::string_view wsMessage,
                                                              std::int64_t expectedId = 1) {
    if (wsMessage.empty() || wsMessage.size() > kMaxCdpFrameBytes) {
        return std::nullopt;
    }
    island::backup::JsonValue root;
    if (!island::backup::parseJsonStrict(wsMessage, root, nullptr) || !root.isObject()) {
        return std::nullopt;
    }
    const auto& rootObj = root.asObject();
    if (rootObj.contains("error")) {
        return std::nullopt;
    }
    auto idIt = rootObj.find("id");
    if (idIt == rootObj.end() || !idIt->second.isNumber() ||
        idIt->second.asNumber() != static_cast<double>(expectedId)) {
        return std::nullopt;
    }
    auto resIt = rootObj.find("result");
    if (resIt == rootObj.end() || !resIt->second.isObject()) {
        return std::nullopt;
    }
    const auto& resObj = resIt->second.asObject();
    if (resObj.contains("exceptionDetails")) {
        return std::nullopt;
    }
    auto innerIt = resObj.find("result");
    if (innerIt == resObj.end() || !innerIt->second.isObject()) {
        return std::nullopt;
    }
    const auto& innerObj = innerIt->second.asObject();
    auto valIt = innerObj.find("value");
    if (valIt == innerObj.end() || !valIt->second.isObject()) {
        return std::nullopt;
    }
    return island::backup::serializeCanonicalJson(valIt->second);
}

} // namespace island::netease_cdp_core
