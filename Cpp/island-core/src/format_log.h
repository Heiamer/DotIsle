#pragma once

#include <cstdio>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace island {

/// 类型安全的 stderr 格式化输出（基于 C++23 std::format，消除 printf 格式符失配与固定栈缓冲截断）。
template <typename... Args>
inline void logStderr(std::format_string<Args...> fmt, Args&&... args) {
    const std::string msg = std::format(fmt, std::forward<Args>(args)...);
    if (!msg.empty()) {
        std::fwrite(msg.data(), 1, msg.size(), stderr);
    }
}

/// 类型安全的 stdout 格式化输出（基于 C++23 std::format）。
template <typename... Args>
inline void logStdout(std::format_string<Args...> fmt, Args&&... args) {
    const std::string msg = std::format(fmt, std::forward<Args>(args)...);
    if (!msg.empty()) {
        std::fwrite(msg.data(), 1, msg.size(), stdout);
    }
}

/// 写入已格式化字符串到 stderr（避免无格式参数场景额外分配）。
inline void writeStderr(std::string_view msg) noexcept {
    if (!msg.empty()) {
        std::fwrite(msg.data(), 1, msg.size(), stderr);
    }
}

} // namespace island
