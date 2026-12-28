#pragma once
// 跨平台纯 C++23 开机自启注册表解析与状态对账核心逻辑。
// 不依赖 Win32 头文件，可在 Linux ASan/UBSan 与 Windows MSVC /W4 /WX 下直接单测。

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace island::autostart_sync {

struct AutoStartRegistrySnapshot {
    bool hasRunValue = false;
    std::string runCommand;
    bool hasStartupApproved = false;
    std::vector<uint8_t> startupApprovedBytes;
};

struct AutoStartReconcileResult {
    bool effectiveEnabled = false;
    bool drifted = false;
    bool pointsToDifferentExecutable = false;
    bool disabledByStartupApproved = false;
    bool shouldPersistConfig = false;
};

namespace detail {

inline bool isAsciiSpace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

inline char toAsciiLower(char ch) {
    const auto code = static_cast<uint32_t>(static_cast<unsigned char>(ch));
    if (code >= static_cast<uint32_t>('A') && code <= static_cast<uint32_t>('Z')) {
        return static_cast<char>(code + (static_cast<uint32_t>('a') - static_cast<uint32_t>('A')));
    }
    return ch;
}

inline std::string_view trimAscii(std::string_view text) {
    while (!text.empty() && isAsciiSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && isAsciiSpace(text.back())) text.remove_suffix(1);
    return text;
}

inline bool endsWithCaseInsensitive(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size()) return false;
    const size_t offset = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (toAsciiLower(text[offset + i]) != toAsciiLower(suffix[i])) return false;
    }
    return true;
}

} // namespace detail

/// 从 HKCU\...\Run 的命令字符串中提取可执行文件路径。
/// 支持带双引号路径（含空格与后续参数）、无引号无空格路径（含后续参数）以及无引号但含空格的 .exe 路径。
inline std::string extractExecutableFromRunCommand(std::string_view command) {
    const std::string_view trimmed = detail::trimAscii(command);
    if (trimmed.empty()) return {};

    if (trimmed.front() == '"') {
        const size_t closeQuote = trimmed.find('"', 1);
        if (closeQuote == std::string_view::npos || closeQuote <= 1) {
            return {};
        }
        return std::string(detail::trimAscii(trimmed.substr(1, closeQuote - 1)));
    }

    // 检查是否存在 ".exe" 后接空白或结尾（兼容含空格但未加引号的 Windows 路径）
    for (size_t i = 0; i + 4 <= trimmed.size(); ++i) {
        if (detail::endsWithCaseInsensitive(trimmed.substr(i, 4), ".exe")) {
            const size_t endPos = i + 4;
            if (endPos == trimmed.size() || detail::isAsciiSpace(trimmed[endPos])) {
                return std::string(detail::trimAscii(trimmed.substr(0, endPos)));
            }
        }
    }

    size_t firstSpace = 0;
    while (firstSpace < trimmed.size() && !detail::isAsciiSpace(trimmed[firstSpace])) {
        ++firstSpace;
    }
    return std::string(trimmed.substr(0, firstSpace));
}

/// 规范化 Windows 可执行文件路径用于大小写与分隔符无关的等值比较。
inline std::string normalizeWindowsPath(std::string_view path) {
    std::string_view trimmed = detail::trimAscii(path);
    if (trimmed.size() >= 2 && trimmed.front() == '"' && trimmed.back() == '"') {
        trimmed = detail::trimAscii(trimmed.substr(1, trimmed.size() - 2));
    }
    std::string out;
    out.reserve(trimmed.size());
    bool prevSlash = false;
    for (size_t i = 0; i < trimmed.size(); ++i) {
        char ch = trimmed[i];
        if (ch == '/' || ch == '\\') {
            // 保留 UNC 前缀 "\\"
            if (out.empty() && i + 1 < trimmed.size() && (trimmed[i + 1] == '/' || trimmed[i + 1] == '\\')) {
                out.push_back('\\');
                prevSlash = false;
                continue;
            }
            if (!prevSlash) {
                out.push_back('\\');
                prevSlash = true;
            }
        } else {
            out.push_back(detail::toAsciiLower(ch));
            prevSlash = false;
        }
    }
    while (out.size() > 3 && out.back() == '\\') {
        out.pop_back();
    }
    return out;
}

/// 解析 Windows Explorer\StartupApproved\Run 二进制标记。
/// 按 Windows 规范：无该项或空字节视作未禁用；若存在则首字节 bit 0 为 1（如 0x03/0x01）表示任务管理器已禁用，
/// bit 0 为 0（如 0x02/0x06）表示允许开机启动。
inline bool isStartupApprovedEnabled(const std::vector<uint8_t>& bytes) {
    if (bytes.empty()) return true;
    return (bytes[0] & 0x01u) == 0u;
}

/// 将配置文件中的 AutoStart 标记与系统注册表真实快照进行对账。
/// 若外部（如任务管理器或手动清理注册表）禁用/删除自启项，或路径指向不同可执行文件，
/// effectiveEnabled 将如实反映系统真实状态并标记 drifted，防止出现假开启漂移。
inline AutoStartReconcileResult reconcileAutoStartState(
    bool configuredAutoStart,
    const AutoStartRegistrySnapshot& snapshot,
    std::string_view expectedExecutablePath = {},
    bool configReadOnly = false) {
    AutoStartReconcileResult result{};

    if (!snapshot.hasRunValue) {
        result.effectiveEnabled = false;
    } else {
        const std::string extracted = extractExecutableFromRunCommand(snapshot.runCommand);
        if (extracted.empty()) {
            result.effectiveEnabled = false;
        } else if (!expectedExecutablePath.empty() &&
                   normalizeWindowsPath(extracted) != normalizeWindowsPath(expectedExecutablePath)) {
            result.pointsToDifferentExecutable = true;
            result.effectiveEnabled = false;
        } else if (snapshot.hasStartupApproved && !isStartupApprovedEnabled(snapshot.startupApprovedBytes)) {
            result.disabledByStartupApproved = true;
            result.effectiveEnabled = false;
        } else {
            result.effectiveEnabled = true;
        }
    }

    result.drifted = (result.effectiveEnabled != configuredAutoStart);
    result.shouldPersistConfig = result.drifted && !configReadOnly;
    return result;
}

} // namespace island::autostart_sync
