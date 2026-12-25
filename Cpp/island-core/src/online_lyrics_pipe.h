#pragma once
// 在线歌词子进程管道行缓冲与超时计算核心（纯 C++23，无 Win32 依赖，供跨平台单测与重叠 I/O 复用）。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace island::lyrics_pipe {

inline constexpr size_t kMaxPipeBufferBytes = 12 * 1024 * 1024;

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
