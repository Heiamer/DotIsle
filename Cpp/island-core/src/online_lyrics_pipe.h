#pragma once
// 在线歌词子进程管道行缓冲与超时计算核心（纯 C++23，无 Win32 依赖，供跨平台单测与重叠 I/O 复用）。

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace island::lyrics_pipe {

inline constexpr size_t kMaxPipeBufferBytes = 12 * 1024 * 1024;
inline constexpr std::wstring_view kLyricPipePrefix = L"\\\\.\\pipe\\DotIsle.LyricStdout.";

/// 使用 128-bit 加密随机字节构造不可预测的在线歌词子进程命名管道名，防止同机进程按序号抢注。
inline std::wstring formatRandomPipeName(uint32_t pid, std::span<const uint8_t, 16> randomBytes) {
    static constexpr wchar_t kHex[] = L"0123456789abcdef";
    std::wstring name(kLyricPipePrefix);
    name.append(std::to_wstring(pid));
    name.push_back(L'.');
    name.reserve(name.size() + 32);
    for (uint8_t b : randomBytes) {
        name.push_back(kHex[(b >> 4) & 0x0Fu]);
        name.push_back(kHex[b & 0x0Fu]);
    }
    return name;
}

/// 校验管道名是否符合 `\\.\pipe\DotIsle.LyricStdout.<pid>.<32-hex>` 随机后缀规范。
inline bool isRandomLyricPipeName(std::wstring_view name) noexcept {
    if (!name.starts_with(kLyricPipePrefix)) return false;
    const std::wstring_view rest = name.substr(kLyricPipePrefix.size());
    const size_t dot = rest.find(L'.');
    if (dot == std::wstring_view::npos || dot == 0 || dot > 10) return false;
    for (size_t i = 0; i < dot; ++i) {
        if (rest[i] < L'0' || rest[i] > L'9') return false;
    }
    const std::wstring_view hexPart = rest.substr(dot + 1);
    if (hexPart.size() != 32) return false;
    for (wchar_t ch : hexPart) {
        const bool isHex = (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f');
        if (!isHex) return false;
    }
    return true;
}

inline uint32_t remainingTimeoutMs(uint64_t nowMs, uint64_t deadlineMs) noexcept {
    if (nowMs >= deadlineMs) return 0;
    const uint64_t diff = deadlineMs - nowMs;
    return diff > 0x7FFFFFFFULL ? 0x7FFFFFFFu : static_cast<uint32_t>(diff);
}

class PipeLineBuffer {
public:
    explicit PipeLineBuffer(size_t maxBytes = kMaxPipeBufferBytes) noexcept
        : maxBytes_(maxBytes == 0 ? 1 : maxBytes) {}

    bool append(std::string_view chunk) {
        if (overflowed_) return false;
        if (chunk.size() > maxBytes_ || buf_.size() > maxBytes_ - chunk.size()) {
            overflowed_ = true;
            buf_.clear();
            return false;
        }
        buf_.append(chunk.data(), chunk.size());
        return true;
    }

    std::optional<std::string> takeLine() {
        const auto nl = buf_.find('\n');
        if (nl == std::string::npos) return std::nullopt;
        std::string line = buf_.substr(0, nl);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        buf_.erase(0, nl + 1);
        return line;
    }

    void clear() noexcept {
        buf_.clear();
        overflowed_ = false;
    }

    size_t size() const noexcept { return buf_.size(); }
    bool overflowed() const noexcept { return overflowed_; }

private:
    size_t maxBytes_;
    std::string buf_;
    bool overflowed_ = false;
};

} // namespace island::lyrics_pipe
