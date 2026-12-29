#pragma once

// 本地 AI Agent Hook 配置原子写入器（纯 C++23 跨平台，复用 config_backup 严格 JSON 与原子写）。
// 安全契约：
// 1. 已有配置文件存在但 JSON 损坏 / 非法根类型 / hooks 字段类型冲突时，严格拒写并逐字节保留原文件；
// 2. 写入通过同目录临时文件 + 刷盘 + MoveFileExW/rename 原子替换；
// 3. Hook curl 命令使用 `--connect-timeout 5 -m 310`，避免 `-m 5` 截断 300s 审批长轮询，并自动修复旧版 `-m 5` 条目。

#include "config_backup.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace island::ai_hook_install {

inline bool isSupportedHookTool(std::string_view tool) noexcept {
    return tool == "claude" || tool == "cursor" || tool == "gemini" ||
           tool == "antigravity" || tool == "all";
}

inline bool isSupportedHookTool(std::wstring_view tool) noexcept {
    return tool == L"claude" || tool == L"cursor" || tool == L"gemini" ||
           tool == L"antigravity" || tool == L"all";
}

inline constexpr std::string_view kHookEndpointNeedle = "127.0.0.1:19876/hook";
inline constexpr std::string_view kHookCommand =
    "curl -sS --connect-timeout 5 -m 310 -X POST -H \"Content-Type: application/json\" "
    "--data-binary @- http://127.0.0.1:19876/hook";

struct HookInstallResult {
    bool ok = false;
    bool modified = false;
    std::string errorZh;
};

namespace detail {

inline bool containsEndpoint(const island::backup::JsonValue& value) {
    if (value.isString()) {
        return value.asString().find(kHookEndpointNeedle) != std::string::npos;
    }
    if (value.isArray()) {
        for (const auto& item : value.asArray()) {
            if (containsEndpoint(item)) return true;
        }
        return false;
    }
    if (value.isObject()) {
        for (const auto& [k, v] : value.asObject()) {
            (void)k;
            if (containsEndpoint(v)) return true;
        }
        return false;
    }
    return false;
}

// 若已有 DotIsle Hook 命令仍使用旧版 `-m 5` 或未升级到目标认证命令，就地升级为目标命令
inline bool upgradeLegacyTimeoutInEntry(island::backup::JsonValue& entry, std::string_view targetCmd = kHookCommand) {
    if (!entry.isObject()) return false;
    auto& obj = entry.asObject();
    auto hooksIt = obj.find("hooks");
    if (hooksIt == obj.end() || !hooksIt->second.isArray()) return false;
    bool changed = false;
    for (auto& item : hooksIt->second.asArray()) {
        if (!item.isObject()) continue;
        auto& itemObj = item.asObject();
        auto cmdIt = itemObj.find("command");
        if (cmdIt == itemObj.end() || !cmdIt->second.isString()) continue;
        const std::string& cmd = cmdIt->second.asString();
        if (cmd.find(kHookEndpointNeedle) != std::string::npos &&
            (cmd.find(" -m 5 ") != std::string::npos ||
             (targetCmd != kHookCommand && cmd != targetCmd))) {
            cmdIt->second = island::backup::JsonValue(std::string(targetCmd));
            changed = true;
        }
    }
    return changed;
}

} // namespace detail

inline HookInstallResult installAgentHookConfig(
    const std::filesystem::path& targetPath,
    const std::vector<std::string>& events,
    std::string_view hookCommand = kHookCommand) {
    if (hookCommand.empty()) hookCommand = kHookCommand;
    HookInstallResult result{};
    if (targetPath.empty()) {
        result.errorZh = "目标 Hook 配置文件路径为空";
        return result;
    }

    std::error_code ec;
    const auto st = std::filesystem::symlink_status(targetPath, ec);
    const bool exists = !ec && std::filesystem::exists(st);
    if (exists) {
        if (std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st)) {
            result.errorZh = "目标 Hook 配置文件不是常规文件或为符号链接，已拒绝写入并保留原路径";
            return result;
        }
    }

    island::backup::JsonValue root(island::backup::JsonValue::Object{});
    if (exists) {
        std::ifstream in(targetPath, std::ios::binary);
        if (!in) {
            result.errorZh = "无法读取现有 Hook 配置文件，已拒绝覆盖并保留原文件";
            return result;
        }
        std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (in.bad()) {
            result.errorZh = "读取现有 Hook 配置文件失败，已拒绝覆盖并保留原文件";
            return result;
        }
        std::string parseErr;
        island::backup::JsonValue parsed;
        if (!island::backup::parseJsonStrict(raw, parsed, &parseErr) || !parsed.isObject()) {
            result.errorZh = "现有 Hook 配置文件 JSON 解析失败，已拒绝写入并保留原文件";
            return result;
        }
        root = std::move(parsed);
    }

    auto& rootObj = root.asObject();
    auto hooksIt = rootObj.find("hooks");
    if (hooksIt == rootObj.end()) {
        auto [inserted, _] = rootObj.emplace("hooks", island::backup::JsonValue(island::backup::JsonValue::Object{}));
        hooksIt = inserted;
    } else if (!hooksIt->second.isObject()) {
        result.errorZh = "现有 Hook 配置文件的 hooks 字段不是 JSON 对象，已拒绝写入并保留原文件";
        return result;
    }

    auto& hooksObj = hooksIt->second.asObject();
    bool changed = !exists;

    for (const auto& evName : events) {
        auto evIt = hooksObj.find(evName);
        if (evIt == hooksObj.end()) {
            auto [inserted, _] = hooksObj.emplace(evName, island::backup::JsonValue(island::backup::JsonValue::Array{}));
            evIt = inserted;
            changed = true;
        } else if (!evIt->second.isArray()) {
            result.errorZh = "现有 Hook 配置文件的事件字段 " + evName + " 不是数组，已拒绝写入并保留原文件";
            return result;
        }

        auto& evArr = evIt->second.asArray();
        bool already = false;
        for (auto& item : evArr) {
            if (detail::containsEndpoint(item)) {
                already = true;
                if (detail::upgradeLegacyTimeoutInEntry(item, hookCommand)) {
                    changed = true;
                }
            }
        }
        if (!already) {
            island::backup::JsonValue::Object hItem;
            hItem.emplace("type", island::backup::JsonValue("command"));
            hItem.emplace("command", island::backup::JsonValue(std::string(hookCommand)));

            island::backup::JsonValue::Array innerHooks;
            innerHooks.emplace_back(std::move(hItem));

            island::backup::JsonValue::Object entry;
            entry.emplace("matcher", island::backup::JsonValue("*"));
            entry.emplace("hooks", island::backup::JsonValue(std::move(innerHooks)));

            evArr.emplace_back(std::move(entry));
            changed = true;
        }
    }

    if (!changed) {
        result.ok = true;
        result.modified = false;
        return result;
    }

    const std::string serialized = island::backup::serializePrettyJson(root) + "\n";
    island::backup::BackupError writeErr;
    if (!island::backup::atomicWriteFile(targetPath, serialized, writeErr)) {
        result.errorZh = writeErr.messageZh.empty()
                             ? "原子写入 Hook 配置文件失败，原文件已保留"
                             : writeErr.messageZh;
        return result;
    }

    result.ok = true;
    result.modified = changed;
    return result;
}

} // namespace island::ai_hook_install
