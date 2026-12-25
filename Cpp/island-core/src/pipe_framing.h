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
  std::string id;
  std::string sourceId;
  std::string appId;
};

inline std::string_view trimAsciiWhitespace(std::string_view sv) noexcept {
  size_t start = 0;
  size_t end = sv.size();
  while (start < end) {
    const unsigned char c = static_cast<unsigned char>(sv[start]);
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '\f' &&
        c != '\v') {
      break;
    }
    ++start;
  }
  while (end > start) {
    const unsigned char c = static_cast<unsigned char>(sv[end - 1]);
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '\f' &&
        c != '\v') {
      break;
    }
    --end;
  }
  return sv.substr(start, end - start);
}

// Pure C++23 resolver for `historyOpen`: supports structured object payload
// (`id`, `sourceId`, `appId`) as well as backward-compatible bare string ID.
// Trims ASCII whitespace and rejects empty/whitespace-only values.
// If `sourceId`/`appId` is missing, falls back to looking up the history entry by `id`.
template <typename HistoryLookup>
std::string resolveHistoryOpenSource(const HistoryOpenRequest &req,
                                     std::string_view legacyStringId,
                                     HistoryLookup &&lookupSourceById) {
  if (const auto src = trimAsciiWhitespace(req.sourceId); !src.empty()) {
    return std::string(src);
  }
  if (const auto app = trimAsciiWhitespace(req.appId); !app.empty()) {
    return std::string(app);
  }
  const std::string_view trimmedReqId = trimAsciiWhitespace(req.id);
  const std::string_view effectiveId =
      !trimmedReqId.empty() ? trimmedReqId : trimAsciiWhitespace(legacyStringId);
  if (!effectiveId.empty()) {
    const std::string lookedUp = lookupSourceById(effectiveId);
    if (const auto trimmedLookedUp = trimAsciiWhitespace(lookedUp);
        !trimmedLookedUp.empty()) {
      return std::string(trimmedLookedUp);
    }
  }
  return {};
}

} // namespace island::pipe_framing
