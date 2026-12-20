#pragma once
#include "../include/json_util.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace island {

struct WordSpan {
    uint64_t at = 0;
    uint64_t until = 0;
    std::string text;
};

struct LyricLine {
    uint64_t at = 0;
    uint64_t until = 0;
    std::string text;
    std::string translation;
    std::string romanization;
    std::vector<WordSpan> words;
};

inline void finishLyricLines(std::vector<LyricLine>& lines) {
    std::stable_sort(lines.begin(), lines.end(), [](const LyricLine& a, const LyricLine& b) { return a.at < b.at; });
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const uint64_t nextOrDefault = (i + 1 < lines.size()) ? lines[i + 1].at : (lines[i].at + 6000);
        uint64_t end = lines[i].until > 0 ? lines[i].until : nextOrDefault;
        if (!lines[i].words.empty()) {
            const uint64_t wordEnd = lines[i].words.back().until;
            end = lines[i].until > 0 ? std::max(lines[i].until, wordEnd) : wordEnd;
        }
        lines[i].until = std::max(end, lines[i].at + 1);
    }
}

inline std::vector<LyricLine> decodeLyricDocumentLinesJson(std::string_view documentJson) {
    std::vector<LyricLine> lines;
    auto docOpt = json_util::parseJson(documentJson);
    if (!docOpt || !docOpt->isObject()) return lines;
    const auto* arrVal = docOpt->find("lines");
    if (!arrVal || !arrVal->isArray()) return lines;
    auto nonNegU64 = [](const json_util::JsonValue* v, uint64_t fallback = 0) -> uint64_t {
        if (!v || !v->isNumber()) return fallback;
        const double d = v->asNumber();
        if (!std::isfinite(d) || d <= 0.0) return fallback;
        return static_cast<uint64_t>(d);
    };
    for (const auto& item : arrVal->asArray()) {
        if (!item.isObject()) continue;
        LyricLine ln;
        ln.at = nonNegU64(item.find("at"), 0);
        ln.until = nonNegU64(item.find("until"), 0);
        if (const auto* t = item.find("text"); t && t->isString()) ln.text = t->asString();
        if (const auto* tr = item.find("translation"); tr && tr->isString()) ln.translation = tr->asString();
        if (const auto* rm = item.find("romanization"); rm && rm->isString()) ln.romanization = rm->asString();
        if (const auto* wordsVal = item.find("words"); wordsVal && wordsVal->isArray()) {
            for (const auto& wObj : wordsVal->asArray()) {
                if (!wObj.isObject()) continue;
                const auto* wt = wObj.find("text");
                if (!wt || !wt->isString() || wt->asString().empty()) continue;
                const uint64_t wAt = nonNegU64(wObj.find("at"), ln.at);
                uint64_t wUntil = nonNegU64(wObj.find("until"), 0);
                if (wUntil <= wAt) wUntil = wAt + 1;
                ln.words.push_back(WordSpan{wAt, wUntil, wt->asString()});
            }
        }
        if (!ln.text.empty()) lines.push_back(std::move(ln));
    }
    if (!lines.empty()) finishLyricLines(lines);
    return lines;
}

/// Abstract byte-stream transport for the NDJSON lyrics worker process.
/// Production Windows code uses anonymous pipes + blocking ReadFile; tests can use
/// OS pipes or in-memory mock transports.
class WorkerTransport {
public:
    virtual ~WorkerTransport() = default;

    /// Ensures the underlying worker process/pipes are running.
    virtual bool ensureStarted() = 0;

    /// Writes the entire buffer to worker stdin. Returns false on I/O failure.
    virtual bool writeAll(std::string_view data) = 0;

    /// Blocking read from worker stdout. Returns >0 bytes read, or <=0 on EOF/closed/error.
    virtual std::ptrdiff_t readSome(char* buf, std::size_t maxBytes) = 0;

    /// Unblocks any in-progress readSome() call so the reader thread exits promptly.
    /// Called before joining the reader thread.
    virtual void closeForShutdown() = 0;

    /// Releases remaining handles/resources after the reader thread has exited.
    virtual void terminate() = 0;
};

/// Extracts the top-level unsigned integer "ID" field from a JSON object line.
/// Ignores nested objects/arrays and escaped quotes so inner hit IDs are never matched.
inline std::optional<uint64_t> extractJsonEnvelopeId(std::string_view line) {
    int depth = 0;
    bool inString = false;
    bool escaped = false;
    const std::size_t n = line.size();

    for (std::size_t i = 0; i < n; ++i) {
        const char ch = line[i];
        if (inString) {
            if (escaped) {
                escaped = false;
            } else if (ch == '\\') {
                escaped = true;
            } else if (ch == '"') {
                inString = false;
            }
            continue;
        }
        if (ch == '"') {
            if (depth == 1) {
                // Parse string key at top-level object depth
                const std::size_t keyStart = i + 1;
                std::size_t j = keyStart;
                bool keyEsc = false;
                while (j < n) {
                    if (keyEsc) {
                        keyEsc = false;
                    } else if (line[j] == '\\') {
                        keyEsc = true;
                    } else if (line[j] == '"') {
                        break;
                    }
                    ++j;
                }
                if (j >= n) return std::nullopt;
                const std::string_view key = line.substr(keyStart, j - keyStart);
                i = j;
                if (key == "ID") {
                    std::size_t k = j + 1;
                    while (k < n && (line[k] == ' ' || line[k] == '\t' || line[k] == '\r' || line[k] == '\n'))
                        ++k;
                    if (k < n && line[k] == ':') {
                        ++k;
                        while (k < n && (line[k] == ' ' || line[k] == '\t' || line[k] == '\r' || line[k] == '\n'))
                            ++k;
                        if (k < n && line[k] >= '0' && line[k] <= '9') {
                            uint64_t id = 0;
                            while (k < n && line[k] >= '0' && line[k] <= '9') {
                                const uint64_t digit = static_cast<uint64_t>(line[k] - '0');
                                if (id > (UINT64_MAX - digit) / 10) return std::nullopt;
                                id = id * 10 + digit;
                                ++k;
                            }
                            return id;
                        }
                    }
                }
            } else {
                inString = true;
            }
        } else if (ch == '{' || ch == '[') {
            ++depth;
        } else if (ch == '}' || ch == ']') {
            --depth;
        }
    }
    return std::nullopt;
}

/// Multiplexed NDJSON RPC client over a single worker process.
/// - Holds writeMutex only around short stdin writes (never across RPC round trips).
/// - Runs a dedicated blocking reader thread on stdout (no polling or Sleep).
/// - Routes responses by top-level "ID" and sends protocol v1 "cancel" messages on stop/timeout.
class WorkerMux {
public:
    static constexpr std::size_t kMaxReadBufferBytes = 12 * 1024 * 1024;

    explicit WorkerMux(std::unique_ptr<WorkerTransport> transport) : transport_(std::move(transport)) {}

    ~WorkerMux() { shutdown(); }

    WorkerMux(const WorkerMux&) = delete;
    WorkerMux& operator=(const WorkerMux&) = delete;

    uint64_t allocateId() noexcept { return nextId_.fetch_add(1, std::memory_order_relaxed) + 1; }

    /// Sends a serialized NDJSON request line (with or without trailing '\n') for `id`
    /// and waits for the matching response line until `timeoutMs` or `stop` is triggered.
    std::optional<std::string> call(uint64_t id, std::string_view requestLine, std::stop_token stop,
                                    int timeoutMs = 12000) {
        if (id == 0 || stop.stop_requested()) return std::nullopt;

        std::string payload(requestLine);
        if (payload.empty() || payload.back() != '\n') payload.push_back('\n');

        auto pending = std::make_shared<PendingCall>();
        {
            std::lock_guard writeGuard(writeMutex_);
            if (shuttingDown_ || !transport_) return std::nullopt;
            if (!ensureRunningLocked()) return std::nullopt;
            {
                std::lock_guard pendGuard(pendingMutex_);
                pending_[id] = pending;
            }
            if (!transport_->writeAll(payload)) {
                {
                    std::lock_guard pendGuard(pendingMutex_);
                    pending_.erase(id);
                }
                resetWorkerLocked();
                return std::nullopt;
            }
        }

        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 1) +
                              std::chrono::milliseconds(2000);

        std::stop_callback stopCb(stop, [pending]() {
            std::lock_guard lk(pending->mtx);
            pending->cv.notify_all();
        });

        bool completed = false;
        bool failed = false;
        std::string response;
        {
            std::unique_lock lk(pending->mtx);
            pending->cv.wait_until(lk, deadline, [&]() { return pending->done || stop.stop_requested(); });
            completed = pending->done;
            failed = pending->failed;
            if (completed && !failed) {
                response = std::move(pending->responseLine);
            }
        }

        {
            std::lock_guard pendGuard(pendingMutex_);
            pending_.erase(id);
        }

        if (completed && !failed) {
            return response;
        }

        if (!completed) {
            sendCancel(id);
        }
        return std::nullopt;
    }

    /// Sends a protocol v1 cancel message for `id` without blocking on any response.
    void sendCancel(uint64_t id) {
        if (id == 0) return;
        const std::string line = "{\"ID\":" + std::to_string(id) + ",\"Version\":1,\"Op\":\"cancel\"}\n";
        std::lock_guard writeGuard(writeMutex_);
        if (shuttingDown_ || !running_.load(std::memory_order_acquire) || !transport_) return;
        (void)transport_->writeAll(line);
    }

    void shutdown() {
        std::lock_guard writeGuard(writeMutex_);
        shuttingDown_ = true;
        resetWorkerLocked();
    }

private:
    struct PendingCall {
        std::mutex mtx;
        std::condition_variable cv;
        bool done = false;
        bool failed = false;
        std::string responseLine;
    };

    bool ensureRunningLocked() {
        if (running_.load(std::memory_order_acquire)) return true;
        if (readerThread_.joinable()) {
            readerThread_.join();
            transport_->terminate();
        }
        if (!transport_->ensureStarted()) return false;
        running_.store(true, std::memory_order_release);
        readerThread_ = std::thread([this]() { readerLoop(); });
        return true;
    }

    void resetWorkerLocked() {
        if (transport_) {
            transport_->closeForShutdown();
        }
        if (readerThread_.joinable()) {
            readerThread_.join();
        }
        running_.store(false, std::memory_order_release);
        if (transport_) {
            transport_->terminate();
        }
        failAllPending();
    }

    void failAllPending() {
        std::vector<std::shared_ptr<PendingCall>> all;
        {
            std::lock_guard pendGuard(pendingMutex_);
            all.reserve(pending_.size());
            for (auto& kv : pending_)
                all.push_back(std::move(kv.second));
            pending_.clear();
        }
        for (auto& p : all) {
            std::lock_guard lk(p->mtx);
            p->failed = true;
            p->done = true;
            p->cv.notify_all();
        }
    }

    void dispatchLine(std::string&& line) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) return;
        auto idOpt = extractJsonEnvelopeId(line);
        if (!idOpt || *idOpt == 0) return;
        std::shared_ptr<PendingCall> target;
        {
            std::lock_guard pendGuard(pendingMutex_);
            auto it = pending_.find(*idOpt);
            if (it != pending_.end()) {
                target = std::move(it->second);
                pending_.erase(it);
            }
        }
        if (target) {
            std::lock_guard lk(target->mtx);
            target->responseLine = std::move(line);
            target->done = true;
            target->cv.notify_all();
        }
    }

    void readerLoop() {
        std::string readBuf;
        readBuf.reserve(16384);
        char chunk[16384];
        bool overflowed = false;
        for (;;) {
            const std::ptrdiff_t got = transport_->readSome(chunk, sizeof(chunk));
            if (got <= 0) break;
            readBuf.append(chunk, static_cast<std::size_t>(got));
            if (readBuf.size() > kMaxReadBufferBytes) {
                overflowed = true;
                break;
            }

            std::size_t start = 0;
            for (;;) {
                const std::size_t nl = readBuf.find('\n', start);
                if (nl == std::string::npos) break;
                dispatchLine(readBuf.substr(start, nl - start));
                start = nl + 1;
            }
            if (start > 0) {
                readBuf.erase(0, start);
            }
        }
        if (overflowed && transport_) {
            transport_->closeForShutdown();
        }
        running_.store(false, std::memory_order_release);
        failAllPending();
    }

    std::unique_ptr<WorkerTransport> transport_;
    std::mutex writeMutex_;
    std::mutex pendingMutex_;
    std::unordered_map<uint64_t, std::shared_ptr<PendingCall>> pending_;
    std::atomic<uint64_t> nextId_{0};
    std::atomic<bool> running_{false};
    bool shuttingDown_ = false;
    std::thread readerThread_;
};

} // namespace island
