#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace island::codex_pipe {

inline constexpr std::uint32_t kDefaultCodexTimeoutMs = 7000;
inline constexpr std::size_t kMaxCodexPipeBufferBytes = 4 * 1024 * 1024;
inline constexpr std::wstring_view kCodexPipePrefix = L"\\\\.\\pipe\\DotIsle.CodexStdout.";
inline constexpr std::size_t kMinCodexPipeRandomBytes = 16; // 至少 128-bit 加密随机熵
inline constexpr std::size_t kMaxCodexPipeRandomBytes = 64; // 上限 512-bit，确保完整管道名远低于 Win32 256 字符限制
inline constexpr std::size_t kMinCodexPipeHexChars = kMinCodexPipeRandomBytes * 2;
inline constexpr std::size_t kMaxCodexPipeHexChars = kMaxCodexPipeRandomBytes * 2;
inline constexpr std::size_t kMinCodexPipeDistinctBytes = 4;

/// 校验随机字节缓冲是否满足最小长度与非退化熵要求（拒绝过短、过长、全零、全常量或极低熵缓冲）。
inline bool hasSufficientPipeEntropy(std::span<const std::uint8_t> randomBytes) noexcept {
    if (randomBytes.size() < kMinCodexPipeRandomBytes ||
        randomBytes.size() > kMaxCodexPipeRandomBytes) {
        return false;
    }
    std::array<bool, 256> seen{};
    std::size_t distinct = 0;
    for (std::uint8_t b : randomBytes) {
        if (!seen[b]) {
            seen[b] = true;
            ++distinct;
        }
    }
    return distinct >= kMinCodexPipeDistinctBytes;
}

/// 严格校验 Codex 命名管道路径格式：`\\.\pipe\DotIsle.CodexStdout.<pid>.<lowercase-hex>`
/// - 拒绝旧版可预测递增序号、零 PID、前导零/溢出 PID、非法路径字符、大写或奇数位十六进制、以及低熵/全零随机后缀。
inline bool isValidCodexPipeName(std::wstring_view name) noexcept {
    if (!name.starts_with(kCodexPipePrefix)) {
        return false;
    }
    const std::wstring_view rest = name.substr(kCodexPipePrefix.size());
    const std::size_t dot = rest.find(L'.');
    if (dot == std::wstring_view::npos || dot == 0 || dot > 10) {
        return false;
    }
    if (rest[0] == L'0') {
        return false;
    }
    std::uint64_t pidVal = 0;
    for (std::size_t i = 0; i < dot; ++i) {
        const wchar_t ch = rest[i];
        if (ch < L'0' || ch > L'9') {
            return false;
        }
        pidVal = pidVal * 10u + static_cast<std::uint64_t>(ch - L'0');
    }
    if (pidVal == 0 || pidVal > 0xFFFFFFFFULL) {
        return false;
    }

    const std::wstring_view hexPart = rest.substr(dot + 1);
    if (hexPart.size() < kMinCodexPipeHexChars ||
        hexPart.size() > kMaxCodexPipeHexChars ||
        (hexPart.size() % 2u) != 0) {
        return false;
    }

    std::array<std::uint8_t, kMaxCodexPipeRandomBytes> decoded{};
    const std::size_t byteCount = hexPart.size() / 2u;
    auto hexNibble = [](wchar_t ch) noexcept -> int {
        if (ch >= L'0' && ch <= L'9') return static_cast<int>(ch - L'0');
        if (ch >= L'a' && ch <= L'f') return static_cast<int>(ch - L'a') + 10;
        return -1;
    };
    for (std::size_t i = 0; i < byteCount; ++i) {
        const int hi = hexNibble(hexPart[i * 2u]);
        const int lo = hexNibble(hexPart[i * 2u + 1u]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        decoded[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return hasSufficientPipeEntropy(std::span<const std::uint8_t>(decoded.data(), byteCount));
}

/// 使用操作系统加密随机字节（至少 128-bit）为每次 Codex app-server 会话生成高熵命名管道名称。
/// 若 PID 无效或随机字节未通过最小长度/熵校验，严格 fail-closed 返回 std::nullopt。
inline std::optional<std::wstring> makeCodexPipeName(
    std::uint32_t processId,
    std::span<const std::uint8_t> randomBytes) {
    if (processId == 0 || !hasSufficientPipeEntropy(randomBytes)) {
        return std::nullopt;
    }
    static constexpr wchar_t kHex[] = L"0123456789abcdef";
    std::wstring name(kCodexPipePrefix);
    name.append(std::to_wstring(processId));
    name.push_back(L'.');
    name.reserve(name.size() + randomBytes.size() * 2u);
    for (std::uint8_t b : randomBytes) {
        name.push_back(kHex[(b >> 4) & 0x0Fu]);
        name.push_back(kHex[b & 0x0Fu]);
    }
    if (!isValidCodexPipeName(name)) {
        return std::nullopt;
    }
    return name;
}

/// 校验 Codex 重叠命名管道已连接客户端的 PID 与同会话受信任身份状态：
/// - 正常启动流中由本进程以可继承句柄打开管道写端并移交给刚拉起的 Codex 子进程，
///   故 clientPid 必须与 expectedParentPid 或 spawnedChildPid 一致，且必须已通过同用户/同会话/完整性校验；
/// - 任何未通过身份校验、PID 为 0 或 PID 不匹配均严格 fail-closed 返回 false。
inline bool isAuthorizedCodexPipePeer(
    std::uint32_t clientPid,
    std::uint32_t expectedParentPid,
    std::uint32_t spawnedChildPid,
    bool trustedSessionIdentityVerified) noexcept {
    if (clientPid == 0 || !trustedSessionIdentityVerified) {
        return false;
    }
    if (expectedParentPid != 0 && clientPid == expectedParentPid) {
        return true;
    }
    if (spawnedChildPid != 0 && clientPid == spawnedChildPid) {
        return true;
    }
    return false;
}

/// 计算距离截止时间戳的剩余毫秒数（单调、防下溢与 32 位截断）。
constexpr std::uint32_t computeRemainingTimeoutMs(
    std::uint64_t nowMs,
    std::uint64_t deadlineMs) noexcept {
    if (nowMs >= deadlineMs) return 0;
    const std::uint64_t diff = deadlineMs - nowMs;
    return diff > 0x7FFFFFFFULL ? 0x7FFFFFFFu : static_cast<std::uint32_t>(diff);
}

/// Codex 重叠管道事件驱动状态机生命周期状态。
enum class PipeState : std::uint8_t {
    Idle = 0,
    WaitingRead,    ///< ReadFile 返回 ERROR_IO_PENDING，等待 WaitForMultipleObjects
    ReadyToProcess, ///< 已收到数据块，待消费完整 JSON-RPC 行
    HalfClosed,     ///< 对端关闭写端（ERROR_BROKEN_PIPE / 0 字节 EOF），先排空完整行后退出
    Cancelled,      ///< 收到取消/停止事件（stop_token / cancelEvent）
    TimedOut,       ///< 超过截止时间
    ProcessExited,  ///< 子进程提前退出（process handle 触发）
    Error,          ///< 缓冲区溢出或不可恢复 I/O 错误
    Completed,      ///< 已完成目标 RPC 交互，正常结束
};

/// WaitForMultipleObjects 返回值到可移植枚举的 1:1 映射。
enum class WaitEvent : std::uint8_t {
    ReadSignaled = 0, ///< WAIT_OBJECT_0: 重叠读完成事件触发
    CancelSignaled,   ///< WAIT_OBJECT_0 + 1: 取消/停止事件触发
    ProcessSignaled,  ///< WAIT_OBJECT_0 + 2: 子进程退出句柄触发
    Timeout,          ///< WAIT_TIMEOUT
    WaitFailed,       ///< WAIT_FAILED
};

/// 状态机向 Win32 重叠 I/O 驱动层发出的下一步动作指令（彻底消除 Sleep 轮询）。
enum class PipeAction : std::uint8_t {
    IssueRead = 0,        ///< 发起下一次异步 ReadFile(..., &ov)
    WaitEvents,           ///< 调用 WaitForMultipleObjects(readEvent, cancelEvent, procHandle, remMs)
    CompleteRead,         ///< 调用 GetOverlappedResult(pipe, &ov, &got, FALSE) 获取本次读取字节
    CancelPendingAndExit, ///< 调用 CancelIoEx + GetOverlappedResult(..., TRUE) 排空挂起 I/O 后安全退出
    DrainLinesThenExit,   ///< 对端半关闭：消费缓冲区内已有完整行后退出（拒收截断尾行）
    ExitSuccess,          ///< 目标响应已完成，优雅退出
    ExitFailure,          ///< 错误/取消/超时退出
};

/// 纯 C++23 Codex 重叠命名管道事件状态机与有界行缓冲。
/// - 严格追踪 pendingIo_，确保任何取消/超时/进程退出路径在释放 OVERLAPPED 前完成 CancelIoEx 排空；
/// - 严格区分完整换行帧与半关闭截断尾数据，绝不把截断片段伪造为有效状态；
/// - 缓冲区受 maxBytes 严格限制，溢出即转入 Error 状态。
class CodexPipeStateMachine {
public:
    explicit CodexPipeStateMachine(std::size_t maxBytes = kMaxCodexPipeBufferBytes) noexcept
        : maxBytes_(maxBytes == 0 ? 1 : maxBytes) {}

    /// 发起 ReadFile 前检查取消与超时；返回 IssueRead 或终态退出指令。
    PipeAction beginReadStep(bool stopRequested, std::uint32_t remainingTimeoutMs) noexcept {
        if (isTerminal()) {
            return state_ == PipeState::Completed ? PipeAction::ExitSuccess : PipeAction::ExitFailure;
        }
        if (stopRequested) {
            state_ = PipeState::Cancelled;
            return pendingIo_ ? PipeAction::CancelPendingAndExit : PipeAction::ExitFailure;
        }
        if (remainingTimeoutMs == 0) {
            state_ = PipeState::TimedOut;
            return pendingIo_ ? PipeAction::CancelPendingAndExit : PipeAction::ExitFailure;
        }
        return PipeAction::IssueRead;
    }

    /// ReadFile 返回 FALSE 且 GetLastError() == ERROR_IO_PENDING 时调用。
    PipeAction onReadPending() noexcept {
        if (isTerminal()) {
            return pendingIo_ ? PipeAction::CancelPendingAndExit : PipeAction::ExitFailure;
        }
        pendingIo_ = true;
        state_ = PipeState::WaitingRead;
        return PipeAction::WaitEvents;
    }

    /// WaitForMultipleObjects 返回后调用，决定获取读结果还是取消挂起 I/O 并退出。
    PipeAction onWaitResult(WaitEvent ev) noexcept {
        switch (ev) {
        case WaitEvent::ReadSignaled:
            return PipeAction::CompleteRead;
        case WaitEvent::CancelSignaled:
            state_ = PipeState::Cancelled;
            return pendingIo_ ? PipeAction::CancelPendingAndExit : PipeAction::ExitFailure;
        case WaitEvent::ProcessSignaled:
            state_ = PipeState::ProcessExited;
            return pendingIo_ ? PipeAction::CancelPendingAndExit : PipeAction::DrainLinesThenExit;
        case WaitEvent::Timeout:
            state_ = PipeState::TimedOut;
            return pendingIo_ ? PipeAction::CancelPendingAndExit : PipeAction::ExitFailure;
        case WaitEvent::WaitFailed:
            state_ = PipeState::Error;
            return pendingIo_ ? PipeAction::CancelPendingAndExit : PipeAction::ExitFailure;
        }
        state_ = PipeState::Error;
        return pendingIo_ ? PipeAction::CancelPendingAndExit : PipeAction::ExitFailure;
    }

    /// ReadFile 同步返回成功，或 GetOverlappedResult 返回完成后调用。
    /// 若 eofOrBrokenPipe == true（如 ERROR_BROKEN_PIPE / ERROR_HANDLE_EOF / got == 0），
    /// 状态机进入 HalfClosed 并返回 DrainLinesThenExit。
    PipeAction onReadCompleted(std::string_view chunk, bool eofOrBrokenPipe) {
        pendingIo_ = false;
        if (!chunk.empty()) {
            if (!appendChunk(chunk)) {
                state_ = PipeState::Error;
                return PipeAction::ExitFailure;
            }
        }
        if (eofOrBrokenPipe || chunk.empty()) {
            state_ = PipeState::HalfClosed;
            return PipeAction::DrainLinesThenExit;
        }
        state_ = PipeState::ReadyToProcess;
        return PipeAction::IssueRead;
    }

    /// 执行 CancelIoEx + GetOverlappedResult(..., TRUE) 后调用，清除 pendingIo_ 标记。
    /// 若因 ProcessExited 退出且排空期间收到尾字节，追加到缓冲区以防丢失最后一行完整响应；
    /// 若因 Cancelled 退出，立即丢弃后续数据，实现即时取消。
    void onPendingCancelled(std::string_view trailingBytes = {}) {
        pendingIo_ = false;
        if (state_ == PipeState::ProcessExited && !trailingBytes.empty()) {
            if (!appendChunk(trailingBytes)) {
                state_ = PipeState::Error;
            }
        }
    }

    /// 显式标记不可恢复 I/O 错误（如 WriteFile 失败或非 EOF ReadFile 错误）。
    void markError() noexcept {
        pendingIo_ = false;
        state_ = PipeState::Error;
    }

    /// 显式标记取消（非挂起态提前取消）。
    void markCancelled() noexcept {
        if (!pendingIo_) {
            state_ = PipeState::Cancelled;
        }
    }

    /// 已解析到目标 RPC 响应（id=2），优雅结束。
    void markCompleted() noexcept {
        state_ = PipeState::Completed;
    }

    /// 从有界行缓冲取出下一条完整行（以 '\n' 分隔，自动去除尾部 '\r'）。
    /// 未遇到换行符的截断数据不会被取出，防止半关闭场景下伪造不完整响应。
    std::optional<std::string> takeLine() {
        const auto nl = buffer_.find('\n');
        if (nl == std::string::npos) return std::nullopt;
        std::string line = buffer_.substr(0, nl);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        buffer_.erase(0, nl + 1);
        return line;
    }

    void reset() noexcept {
        state_ = PipeState::Idle;
        pendingIo_ = false;
        overflowed_ = false;
        buffer_.clear();
    }

    PipeState state() const noexcept { return state_; }
    bool pendingIo() const noexcept { return pendingIo_; }
    bool overflowed() const noexcept { return overflowed_; }
    std::size_t bufferedBytes() const noexcept { return buffer_.size(); }
    bool hasIncompleteTrailingData() const noexcept {
        return !buffer_.empty() && buffer_.find('\n') == std::string::npos;
    }

    bool isTerminal() const noexcept {
        return state_ == PipeState::HalfClosed ||
               state_ == PipeState::Cancelled ||
               state_ == PipeState::TimedOut ||
               state_ == PipeState::ProcessExited ||
               state_ == PipeState::Error ||
               state_ == PipeState::Completed;
    }

private:
    bool appendChunk(std::string_view chunk) {
        if (overflowed_) return false;
        if (chunk.size() > maxBytes_ || buffer_.size() > maxBytes_ - chunk.size()) {
            overflowed_ = true;
            buffer_.clear();
            return false;
        }
        buffer_.append(chunk.data(), chunk.size());
        return true;
    }

    std::size_t maxBytes_;
    PipeState state_ = PipeState::Idle;
    bool pendingIo_ = false;
    bool overflowed_ = false;
    std::string buffer_;
};

} // namespace island::codex_pipe
