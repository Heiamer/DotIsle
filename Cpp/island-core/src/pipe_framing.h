#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace island::pipe_framing {

inline constexpr std::size_t kMaxPipeRequestBytes = 65536;
inline constexpr std::size_t kMaxPipeDrainBytes = 262144;
inline constexpr std::size_t kPipeWriteChunkBytes = 32768;
inline constexpr uint32_t kMaxPipeInstances = 4;
inline constexpr uint32_t kKeepAliveIdleMs = 5000;
inline constexpr uint32_t kFirstRequestTimeoutMs = 4000;
inline constexpr uint32_t kFrameBodyTimeoutMs = 2000;

inline bool isPipeDeadlineExpired(uint64_t nowMs, uint64_t deadlineMs) noexcept {
  return deadlineMs != 0 && nowMs >= deadlineMs;
}

// Computes the next wait timeout for a single-threaded multi-slot Named Pipe
// event loop: the minimum of modelDelayMs and the remaining time until the
// earliest active slot deadline (0 if any slot deadline has already expired).
inline uint32_t computePipeWaitTimeoutMs(uint32_t modelDelayMs,
                                         uint64_t nowMs,
                                         const uint64_t* activeDeadlinesMs,
                                         std::size_t count) noexcept {
  uint32_t waitMs = modelDelayMs;
  if (!activeDeadlinesMs) {
    return waitMs;
  }
  for (std::size_t i = 0; i < count; ++i) {
    const uint64_t deadline = activeDeadlinesMs[i];
    if (deadline == 0) {
      continue;
    }
    if (nowMs >= deadline) {
      return 0;
    }
    const uint64_t remaining = deadline - nowMs;
    if (remaining < static_cast<uint64_t>(waitMs)) {
      waitMs = static_cast<uint32_t>(remaining);
    }
  }
  return waitMs;
}

struct FrameReadPolicy {
  uint32_t timeoutMs = kFrameBodyTimeoutMs;
  bool expired = false;
};

// Computes the next ReadFile timeout for a Named Pipe frame loop:
// - Waiting for the first byte of a reused keep-alive connection uses
//   kKeepAliveIdleMs (5000ms) so 600ms/2s polling never hits premature idle
//   disconnects.
// - First request on a new connection uses kFirstRequestTimeoutMs (4000ms).
// - Once any partial bytes of a frame have arrived, remaining reads are
//   bounded by frameDeadlineMs (kFrameBodyTimeoutMs = 2000ms) to prevent
//   half-frame stalls.
inline FrameReadPolicy computeFrameReadPolicy(bool isFirstRequest,
                                              bool hasPartialBytes,
                                              uint64_t nowMs,
                                              uint64_t frameDeadlineMs,
                                              uint32_t keepAliveIdleMs = kKeepAliveIdleMs) noexcept {
  if (!isFirstRequest && !hasPartialBytes) {
    return FrameReadPolicy{keepAliveIdleMs, false};
  }
  if (nowMs >= frameDeadlineMs) {
    return FrameReadPolicy{0, true};
  }
  const uint64_t remaining = frameDeadlineMs - nowMs;
  const uint32_t cap = isFirstRequest ? kFirstRequestTimeoutMs : kFrameBodyTimeoutMs;
  const uint32_t timeout = static_cast<uint32_t>(std::min<uint64_t>(remaining, cap));
  return FrameReadPolicy{timeout == 0 ? 1u : timeout, false};
}

// Returns true when the command name requests a graceful keep-alive connection
// close without shutting down the host process.
inline bool isGracefulCloseCommand(std::string_view command) noexcept {
  return command == "close";
}

inline bool isGracefulCloseCommand(std::wstring_view command) noexcept {
  return command == L"close";
}

enum class FrameStatus {
  Incomplete,
  Complete,
  TooLarge,
};

// Incremental newline-delimited Named Pipe request frame accumulator with
// strict 64 KiB boundary enforcement.
class PipeRequestFrameReader {
public:
  explicit PipeRequestFrameReader(
      std::size_t maxBytes = kMaxPipeRequestBytes) noexcept
      : maxBytes_(maxBytes) {}

  FrameStatus append(std::string_view chunk) {
    if (status_ != FrameStatus::Incomplete) {
      return status_;
    }
    const std::size_t nlPos = chunk.find('\n');
    if (nlPos != std::string_view::npos) {
      if (buffer_.size() + nlPos > maxBytes_) {
        status_ = FrameStatus::TooLarge;
        sawNewlineWhileOversized_ = true;
        return status_;
      }
      buffer_.append(chunk.data(), nlPos);
      if (!buffer_.empty() && buffer_.back() == '\r') {
        buffer_.pop_back();
      }
      status_ = FrameStatus::Complete;
      return status_;
    }

    if (buffer_.size() + chunk.size() > maxBytes_) {
      status_ = FrameStatus::TooLarge;
      return status_;
    }
    buffer_.append(chunk.data(), chunk.size());
    return status_;
  }

  FrameStatus status() const noexcept { return status_; }
  bool sawNewlineWhileOversized() const noexcept {
    return sawNewlineWhileOversized_;
  }
  const std::string &line() const noexcept { return buffer_; }

private:
  std::size_t maxBytes_;
  std::string buffer_;
  FrameStatus status_ = FrameStatus::Incomplete;
  bool sawNewlineWhileOversized_ = false;
};

// Structured JSON error line returned when a client request exceeds 64 KiB,
// replacing silent Named Pipe disconnection.
inline std::string oversizedRequestErrorJson() {
  return "{\"success\":false,\"error\":\"request_too_large\","
         "\"errorCode\":\"REQUEST_TOO_LARGE\","
         "\"message\":\"request exceeds maximum size limit (65536 bytes)\"}\n";
}

// Writes the entire payload using a retry/offset loop so partial WriteFile
// completions on >64 KiB responses never truncate the JSON frame.
// `chunkWriter(ptr, len, outWritten)` must return true on I/O success and set
// `outWritten` to the number of bytes written in that call.
template <typename ChunkWriter>
bool writeAllChunks(std::string_view payload, ChunkWriter &&chunkWriter,
                    std::size_t maxChunkBytes = kPipeWriteChunkBytes) {
  if (maxChunkBytes == 0) {
    maxChunkBytes = kPipeWriteChunkBytes;
  }
  std::size_t offset = 0;
  while (offset < payload.size()) {
    const std::size_t remaining = payload.size() - offset;
    const std::size_t toWrite = std::min(remaining, maxChunkBytes);
    std::size_t written = 0;
    if (!chunkWriter(payload.data() + offset, toWrite, written) ||
        written == 0 || written > toWrite) {
      return false;
    }
    offset += written;
  }
  return true;
}

struct HistoryOpenRequest {
  std::string id{};
  std::string sourceId{};
  std::string appId{};
};

inline std::string_view trimAsciiWhitespace(std::string_view sv) noexcept {
  auto isAsciiWs = [](unsigned char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' ||
           ch == '\f';
  };
  while (!sv.empty() && isAsciiWs(static_cast<unsigned char>(sv.front()))) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && isAsciiWs(static_cast<unsigned char>(sv.back()))) {
    sv.remove_suffix(1);
  }
  return sv;
}

// Pure C++23 resolver for `historyOpen`: supports structured object payload
// (`id`, `sourceId`, `appId`) as well as backward-compatible bare string ID.
// Trims ASCII whitespace on all inputs and rejects whitespace-only payloads.
// Priority: `sourceId` > `appId` > lookup by `id` (or `legacyStringId`).
template <typename HistoryLookup>
std::string resolveHistoryOpenSource(const HistoryOpenRequest &req,
                                     std::string_view legacyStringId,
                                     HistoryLookup &&lookupSourceById) {
  if (const std::string_view src = trimAsciiWhitespace(req.sourceId);
      !src.empty()) {
    return std::string(src);
  }
  if (const std::string_view app = trimAsciiWhitespace(req.appId);
      !app.empty()) {
    return std::string(app);
  }
  const std::string_view trimmedId = trimAsciiWhitespace(req.id);
  const std::string_view effectiveId =
      !trimmedId.empty() ? trimmedId : trimAsciiWhitespace(legacyStringId);
  if (!effectiveId.empty()) {
    const std::string lookedUp = lookupSourceById(effectiveId);
    const std::string_view trimmedLookedUp = trimAsciiWhitespace(lookedUp);
    if (!trimmedLookedUp.empty()) {
      return std::string(trimmedLookedUp);
    }
  }
  return {};
}

// Pure C++23 coordinator guaranteeing Model::shutdown() runs exactly once
// across every IPC exit path (exit, prepareUpdateExit, restart, moduleApply)
// and stop-event fallback, preventing unpersisted state loss on hot updates.
struct ShutdownCoordinator {
  bool exitRequested = false;
  bool shutdownExecuted = false;

  void requestExit() noexcept { exitRequested = true; }

  template <typename ShutdownFn>
  bool runOnce(ShutdownFn &&fn) {
    if (shutdownExecuted) {
      return false;
    }
    shutdownExecuted = true;
    fn();
    return true;
  }

  template <typename ShutdownFn>
  bool requestExitAndShutdown(ShutdownFn &&fn) {
    exitRequested = true;
    return runOnce(std::forward<ShutdownFn>(fn));
  }

  template <typename TickFn, typename ShutdownFn>
  bool finalizeOnLoopExit(TickFn &&tickFn, ShutdownFn &&shutdownFn) {
    if (shutdownExecuted) {
      return false;
    }
    tickFn();
    shutdownExecuted = true;
    shutdownFn();
    return true;
  }
};

// Exponential backoff for repeated ConnectNamedPipe failures so a broken pipe
// slot never busy-spins the single-threaded IPC loop.
struct PipeConnectBackoff {
  static constexpr uint32_t kInitialMs = 50;
  static constexpr uint32_t kMaxMs = 1000;

  uint32_t currentMs = 0;
  uint64_t retryAtMs = 0;

  void recordFailure(uint64_t nowMs) noexcept {
    currentMs =
        (currentMs == 0) ? kInitialMs : std::min(currentMs * 2u, kMaxMs);
    retryAtMs = nowMs + currentMs;
  }

  void reset() noexcept {
    currentMs = 0;
    retryAtMs = 0;
  }

  bool isDue(uint64_t nowMs) const noexcept {
    return retryAtMs == 0 || nowMs >= retryAtMs;
  }
};

} // namespace island::pipe_framing
