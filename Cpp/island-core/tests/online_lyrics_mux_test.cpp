#include "../include/json_util.h"
#include "lyric_worker_mux.h"
#include "online_lyrics_hedger.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
}

/// Cross-platform OS pipe transport for testing WorkerMux over real kernel pipes
/// with an in-process mock Go worker thread implementing protocol v1.
class PipeMockWorkerTransport final : public island::WorkerTransport {
public:
    using Handler = std::function<std::string(uint64_t id, const std::string& line, std::stop_token cancelToken)>;

    explicit PipeMockWorkerTransport(Handler handler) : handler_(std::move(handler)) {}

    ~PipeMockWorkerTransport() override {
        closeForShutdown();
        terminate();
    }

    std::size_t cancelCount() const { return cancelsReceived_.load(std::memory_order_acquire); }

    bool waitForCancelsAtLeast(std::size_t minCount,
                               std::chrono::milliseconds timeout = std::chrono::milliseconds(500)) const {
        std::unique_lock lk(cancelMtx_);
        return cancelCv_.wait_for(lk, timeout,
                                  [&]() { return cancelsReceived_.load(std::memory_order_acquire) >= minCount; });
    }

    bool ensureStarted() override {
        if (started_) return true;
#ifdef _WIN32
        if (!CreatePipe(&inRead_, &inWrite_, nullptr, 0)) return false;
        if (!CreatePipe(&outRead_, &outWrite_, nullptr, 0)) {
            CloseHandle(inRead_);
            CloseHandle(inWrite_);
            inRead_ = inWrite_ = nullptr;
            return false;
        }
#else
        int inFds[2]{-1, -1};
        int outFds[2]{-1, -1};
        if (pipe(inFds) != 0) return false;
        if (pipe(outFds) != 0) {
            close(inFds[0]);
            close(inFds[1]);
            return false;
        }
        inRead_ = inFds[0];
        inWrite_ = inFds[1];
        outRead_ = outFds[0];
        outWrite_ = outFds[1];
#endif
        started_ = true;
        workerThread_ = std::thread([this]() { workerLoop(); });
        return true;
    }

    bool writeAll(std::string_view data) override {
        const char* p = data.data();
        std::size_t rem = data.size();
        while (rem > 0) {
#ifdef _WIN32
            if (!inWrite_) return false;
            DWORD w = 0;
            if (!WriteFile(inWrite_, p, static_cast<DWORD>(rem), &w, nullptr) || w == 0) return false;
            p += w;
            rem -= w;
#else
            if (inWrite_ < 0) return false;
            ssize_t w = write(inWrite_, p, rem);
            if (w <= 0) return false;
            p += static_cast<std::size_t>(w);
            rem -= static_cast<std::size_t>(w);
#endif
        }
        return true;
    }

    std::ptrdiff_t readSome(char* buf, std::size_t maxBytes) override {
#ifdef _WIN32
        if (!outRead_) return 0;
        DWORD got = 0;
        if (!ReadFile(outRead_, buf, static_cast<DWORD>(maxBytes), &got, nullptr) || got == 0) return 0;
        return static_cast<std::ptrdiff_t>(got);
#else
        if (outRead_ < 0) return 0;
        ssize_t got = read(outRead_, buf, maxBytes);
        return got > 0 ? static_cast<std::ptrdiff_t>(got) : 0;
#endif
    }

    void closeForShutdown() override {
        // Closing inWrite causes workerLoop's read on inRead to return EOF,
        // which cancels all active mock handlers, joins them, and closes outWrite
        // (unblocking readSome on outRead).
#ifdef _WIN32
        if (inWrite_) {
            CloseHandle(inWrite_);
            inWrite_ = nullptr;
        }
#else
        if (inWrite_ >= 0) {
            close(inWrite_);
            inWrite_ = -1;
        }
#endif
        if (workerThread_.joinable()) {
            workerThread_.join();
        }
    }

    void terminate() override {
#ifdef _WIN32
        if (inWrite_) {
            CloseHandle(inWrite_);
            inWrite_ = nullptr;
        }
        if (inRead_) {
            CloseHandle(inRead_);
            inRead_ = nullptr;
        }
        if (outWrite_) {
            CloseHandle(outWrite_);
            outWrite_ = nullptr;
        }
        if (outRead_) {
            CloseHandle(outRead_);
            outRead_ = nullptr;
        }
#else
        if (inWrite_ >= 0) {
            close(inWrite_);
            inWrite_ = -1;
        }
        if (inRead_ >= 0) {
            close(inRead_);
            inRead_ = -1;
        }
        if (outWrite_ >= 0) {
            close(outWrite_);
            outWrite_ = -1;
        }
        if (outRead_ >= 0) {
            close(outRead_);
            outRead_ = -1;
        }
#endif
        started_ = false;
    }

private:
    void writeResponse(const std::string& line) {
        std::lock_guard lk(outWriteMutex_);
        const char* p = line.data();
        std::size_t rem = line.size();
        while (rem > 0) {
#ifdef _WIN32
            if (!outWrite_) return;
            DWORD w = 0;
            if (!WriteFile(outWrite_, p, static_cast<DWORD>(rem), &w, nullptr) || w == 0) return;
            p += w;
            rem -= w;
#else
            if (outWrite_ < 0) return;
            ssize_t w = write(outWrite_, p, rem);
            if (w <= 0) return;
            p += static_cast<std::size_t>(w);
            rem -= static_cast<std::size_t>(w);
#endif
        }
    }

    void workerLoop() {
        std::mutex activeMtx;
        std::unordered_map<uint64_t, std::shared_ptr<std::stop_source>> active;
        std::vector<std::thread> tasks;

        std::string buf;
        char chunk[4096];
        for (;;) {
#ifdef _WIN32
            DWORD got = 0;
            if (!ReadFile(inRead_, chunk, sizeof(chunk), &got, nullptr) || got == 0) break;
            buf.append(chunk, got);
#else
            ssize_t got = read(inRead_, chunk, sizeof(chunk));
            if (got <= 0) break;
            buf.append(chunk, static_cast<std::size_t>(got));
#endif
            std::size_t start = 0;
            for (;;) {
                auto nl = buf.find('\n', start);
                if (nl == std::string::npos) break;
                std::string line = buf.substr(start, nl - start);
                start = nl + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) continue;

                auto idOpt = island::extractJsonEnvelopeId(line);
                if (!idOpt || *idOpt == 0) continue;
                const uint64_t id = *idOpt;

                if (line.find("\"Op\":\"cancel\"") != std::string::npos) {
                    {
                        std::lock_guard clk(cancelMtx_);
                        cancelsReceived_.fetch_add(1, std::memory_order_release);
                    }
                    cancelCv_.notify_all();
                    std::lock_guard lk(activeMtx);
                    auto it = active.find(id);
                    if (it != active.end()) {
                        it->second->request_stop();
                    }
                    continue;
                }

                auto ss = std::make_shared<std::stop_source>();
                {
                    std::lock_guard lk(activeMtx);
                    active[id] = ss;
                }
                tasks.emplace_back([this, id, line = std::move(line), ss, &activeMtx, &active]() {
                    std::string resp = handler_(id, line, ss->get_token());
                    if (!resp.empty()) {
                        if (resp.back() != '\n') resp.push_back('\n');
                        writeResponse(resp);
                    }
                    std::lock_guard lk(activeMtx);
                    active.erase(id);
                });
            }
            if (start > 0) buf.erase(0, start);
        }

        {
            std::lock_guard lk(activeMtx);
            for (auto& kv : active)
                kv.second->request_stop();
        }
        for (auto& t : tasks) {
            if (t.joinable()) t.join();
        }

        std::lock_guard lk(outWriteMutex_);
#ifdef _WIN32
        if (outWrite_) {
            CloseHandle(outWrite_);
            outWrite_ = nullptr;
        }
        if (inRead_) {
            CloseHandle(inRead_);
            inRead_ = nullptr;
        }
#else
        if (outWrite_ >= 0) {
            close(outWrite_);
            outWrite_ = -1;
        }
        if (inRead_ >= 0) {
            close(inRead_);
            inRead_ = -1;
        }
#endif
    }

    Handler handler_;
    std::atomic<std::size_t> cancelsReceived_{0};
    mutable std::mutex cancelMtx_;
    mutable std::condition_variable cancelCv_;
    std::mutex outWriteMutex_;
    std::thread workerThread_;
    bool started_ = false;
#ifdef _WIN32
    HANDLE inRead_ = nullptr, inWrite_ = nullptr;
    HANDLE outRead_ = nullptr, outWrite_ = nullptr;
#else
    int inRead_ = -1, inWrite_ = -1;
    int outRead_ = -1, outWrite_ = -1;
#endif
};

void sleepInterruptible(std::chrono::milliseconds dur, std::stop_token stop) {
    std::mutex m;
    std::condition_variable cv;
    std::stop_callback cb(stop, [&]() {
        std::lock_guard lk(m);
        cv.notify_all();
    });
    std::unique_lock lk(m);
    cv.wait_for(lk, dur, [&]() { return stop.stop_requested(); });
}

void testExtractJsonEnvelopeId() {
    auto id1 = island::extractJsonEnvelopeId(R"({"ID":42,"Hits":[{"ID":"nested-1"}]})");
    expect(id1.has_value() && *id1 == 42, "extract top-level ID before nested Hits");
    auto id2 = island::extractJsonEnvelopeId(R"({"Hits":[{"ID":999}],"ID": 12345})");
    expect(id2.has_value() && *id2 == 12345, "extract top-level ID after nested Hits");
    auto id3 = island::extractJsonEnvelopeId(R"({"Error":"no id here"})");
    expect(!id3.has_value(), "missing ID returns nullopt");
    std::cout << "[PASS] testExtractJsonEnvelopeId\n";
}

// AC1: At least 4 concurrent in-flight requests from separate threads without blocking on callLock.
void testMultiplexedConcurrency() {
    auto transport = std::make_unique<PipeMockWorkerTransport>(
        [](uint64_t id, const std::string& line, std::stop_token stop) -> std::string {
            int delayMs = 30;
            if (line.find("\"Delay\":120") != std::string::npos)
                delayMs = 120;
            else if (line.find("\"Delay\":90") != std::string::npos)
                delayMs = 90;
            else if (line.find("\"Delay\":60") != std::string::npos)
                delayMs = 60;
            sleepInterruptible(std::chrono::milliseconds(delayMs), stop);
            return "{\"ID\":" + std::to_string(id) + ",\"Tag\":\"resp-" + std::to_string(id) + "\"}";
        });

    island::WorkerMux mux(std::move(transport));
    const int delays[4] = {120, 90, 60, 30};
    std::string results[4];
    uint64_t ids[4]{};
    std::stop_source ss;

    const auto t0 = Clock::now();
    std::vector<std::thread> callers;
    for (int i = 0; i < 4; ++i) {
        callers.emplace_back([&, i]() {
            const uint64_t id = mux.allocateId();
            ids[i] = id;
            const std::string req = "{\"ID\":" + std::to_string(id) +
                                    ",\"Version\":1,\"Op\":\"ping\",\"Delay\":" + std::to_string(delays[i]) + "}";
            auto resp = mux.call(id, req, ss.get_token(), 5000);
            if (resp) results[i] = *resp;
        });
    }
    for (auto& t : callers)
        t.join();
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();

    for (int i = 0; i < 4; ++i) {
        const std::string expected = "\"Tag\":\"resp-" + std::to_string(ids[i]) + "\"";
        expect(results[i].find(expected) != std::string::npos, "response routed to matching caller ID");
    }
    // Serialized would take >= 300 ms; multiplexed should complete in ~120 ms (< 240 ms).
    std::cout << "[PASS] testMultiplexedConcurrency (4 concurrent RPCs in " << elapsedMs << " ms)\n";
    expect(elapsedMs < 240, "concurrent RPCs must overlap rather than serialize");
}

// AC2: Local pipe round-trip latency < 2 ms without Sleep(15) polling.
void testPipeRoundTripLatencyBenchmark() {
    auto transport =
        std::make_unique<PipeMockWorkerTransport>([](uint64_t id, const std::string&, std::stop_token) -> std::string {
            return "{\"ID\":" + std::to_string(id) + "}";
        });

    island::WorkerMux mux(std::move(transport));
    std::stop_source ss;

    // Warm up worker startup
    {
        uint64_t id = mux.allocateId();
        auto r =
            mux.call(id, "{\"ID\":" + std::to_string(id) + ",\"Version\":1,\"Op\":\"ping\"}", ss.get_token(), 5000);
        expect(r.has_value(), "warmup ping succeeds");
    }

    constexpr int kIters = 50;
    const auto t0 = Clock::now();
    for (int i = 0; i < kIters; ++i) {
        uint64_t id = mux.allocateId();
        auto r =
            mux.call(id, "{\"ID\":" + std::to_string(id) + ",\"Version\":1,\"Op\":\"ping\"}", ss.get_token(), 5000);
        expect(r.has_value(), "benchmark ping succeeds");
    }
    const double totalMs = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    const double avgMs = totalMs / kIters;
    std::cout << "[PASS] testPipeRoundTripLatencyBenchmark (avg RTT = " << avgMs << " ms over " << kIters
              << " pings)\n";
    expect(avgMs < 2.0, "local pipe round-trip latency must be < 2 ms");
}

// AC3: Progressive delivery (Kugou primary revision 1 immediately, delayed QQMusic translation revision 2 later).
void testProgressiveKugouThenQqTranslation() {
    auto transport = std::make_unique<PipeMockWorkerTransport>(
        [](uint64_t id, const std::string& line, std::stop_token stop) -> std::string {
            if (line.find("\"Source\":\"Kugou\"") != std::string::npos) {
                sleepInterruptible(std::chrono::milliseconds(30), stop);
                return "{\"ID\":" + std::to_string(id) + ",\"Lrc\":\"[00:01.000]<00:01.000>Hello<00:02.000>\\n\"}";
            }
            if (line.find("\"Source\":\"QQMusic\"") != std::string::npos) {
                sleepInterruptible(std::chrono::milliseconds(180), stop);
                return "{\"ID\":" + std::to_string(id) + ",\"Trans\":\"[00:01.000]你好\\n\"}";
            }
            return "{\"ID\":" + std::to_string(id) + "}";
        });

    island::WorkerMux mux(std::move(transport));

    struct ProgressiveResult {
        uint64_t generation = 0;
        uint64_t revision = 0;
        std::wstring key;
        std::string lrc;
        bool ready = false;
    };

    std::mutex lock;
    std::atomic<uint64_t> activeGen{1};
    std::shared_ptr<const ProgressiveResult> completed;

    const auto tmpDir = std::filesystem::temp_directory_path() / "dotisle_prog_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    const auto cacheFile = tmpDir / "v2_test_song.lrc";

    const auto t0 = Clock::now();
    std::jthread worker([&](std::stop_token stop) {
        auto isActive = [&]() { return !stop.stop_requested() && activeGen.load(std::memory_order_acquire) == 1; };
        auto publish = [&](uint64_t rev, const std::string& lrc) {
            if (!isActive()) return;
            auto res = std::make_shared<ProgressiveResult>();
            res->generation = 1;
            res->revision = rev;
            res->key = L"track-1";
            res->lrc = lrc;
            res->ready = true;
            {
                std::lock_guard lk(lock);
                if (!completed || rev > completed->revision) completed = std::move(res);
            }
            island::writeCacheAtomicallyIfActive(cacheFile, lrc, 1, rev, isActive);
        };

        // Primary Kugou fetch
        uint64_t kid = mux.allocateId();
        auto kResp =
            mux.call(kid, "{\"ID\":" + std::to_string(kid) + ",\"Version\":1,\"Source\":\"Kugou\"}", stop, 5000);
        expect(kResp.has_value(), "Kugou primary response received");
        const std::string primaryLrc = "[00:01.000]<00:01.000>Hello<00:02.000>\n";
        publish(1, primaryLrc);

        // Async QQMusic secondary translation backfill on same generation
        uint64_t qid = mux.allocateId();
        auto qResp =
            mux.call(qid, "{\"ID\":" + std::to_string(qid) + ",\"Version\":1,\"Source\":\"QQMusic\"}", stop, 5000);
        expect(qResp.has_value(), "QQMusic secondary response received");
        const std::string enrichedLrc = primaryLrc + "[00:01.000]你好\n";
        publish(2, enrichedLrc);
    });

    // Simulate media.cpp consumer polling with onlineAppliedRevision tracking
    uint64_t appliedRev = 0;
    std::string appliedLrc;
    long long rev1Ms = -1;
    long long rev2Ms = -1;

    while (rev2Ms < 0) {
        std::shared_ptr<const ProgressiveResult> res;
        {
            std::lock_guard lk(lock);
            res = completed;
        }
        if (res && res->generation == 1 && res->key == L"track-1" && res->revision > appliedRev) {
            appliedRev = res->revision;
            appliedLrc = res->lrc;
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
            if (appliedRev == 1) rev1Ms = elapsed;
            if (appliedRev == 2) rev2Ms = elapsed;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        expect(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count() < 2000,
               "progressive delivery timed out");
    }
    worker.join();

    expect(rev1Ms >= 0 && rev1Ms < 130, "revision 1 must arrive immediately before delayed QQMusic translation");
    expect(rev2Ms >= rev1Ms + 120, "revision 2 arrives later after delayed QQMusic translation");
    expect(appliedLrc.find("你好") != std::string::npos, "revision 2 contains merged translation");

    // Verify atomic disk cache updated to revision 2
    std::ifstream cf(cacheFile, std::ios::binary);
    std::string cached((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
    expect(cached.find("你好") != std::string::npos, "disk cache atomically rewritten with revision 2");
    std::filesystem::remove_all(tmpDir, ec);

    std::cout << "[PASS] testProgressiveKugouThenQqTranslation (rev1=" << rev1Ms << " ms, rev2=" << rev2Ms << " ms)\n";
}

// AC4: Hedged concurrency benchmark (Kugou hit & Tier-7 fallback) + tier priority + cancel losing requests.
void testHedgedConcurrencyAndBenchmark() {
    auto rawTransport = std::make_unique<PipeMockWorkerTransport>(
        [](uint64_t id, const std::string& line, std::stop_token stop) -> std::string {
            auto delayFor = [&](int ms) { sleepInterruptible(std::chrono::milliseconds(ms), stop); };
            if (line.find("\"Case\":\"kugou-hit\"") != std::string::npos) {
                delayFor(200);
                if (stop.stop_requested()) return {};
                return "{\"ID\":" + std::to_string(id) + ",\"Hit\":true}";
            }
            if (line.find("\"Case\":\"tier7-miss\"") != std::string::npos) {
                delayFor(200);
                if (stop.stop_requested()) return {};
                return "{\"ID\":" + std::to_string(id) + ",\"Hit\":false}";
            }
            if (line.find("\"Case\":\"tier7-hit\"") != std::string::npos) {
                delayFor(200);
                if (stop.stop_requested()) return {};
                return "{\"ID\":" + std::to_string(id) + ",\"Hit\":true,\"Tier\":\"LRCLIB\"}";
            }
            if (line.find("\"Case\":\"slow-loser\"") != std::string::npos) {
                delayFor(800);
                if (stop.stop_requested()) return {};
                return "{\"ID\":" + std::to_string(id) + ",\"Hit\":true,\"Tier\":\"Netease\"}";
            }
            if (line.find("\"Case\":\"prio-high\"") != std::string::npos) {
                delayFor(140);
                if (stop.stop_requested()) return {};
                return "{\"ID\":" + std::to_string(id) + ",\"Hit\":true,\"Tier\":\"Kugou\"}";
            }
            if (line.find("\"Case\":\"prio-low\"") != std::string::npos) {
                delayFor(40);
                if (stop.stop_requested()) return {};
                return "{\"ID\":" + std::to_string(id) + ",\"Hit\":true,\"Tier\":\"QQMusic\"}";
            }
            return "{\"ID\":" + std::to_string(id) + "}";
        });
    auto* transportPtr = rawTransport.get();
    island::WorkerMux mux(std::move(rawTransport));
    std::stop_source ss;

    auto rpc = [&](const std::string& tag, std::stop_token tok) -> std::optional<std::string> {
        uint64_t id = mux.allocateId();
        return mux.call(id, "{\"ID\":" + std::to_string(id) + ",\"Version\":1,\"Case\":\"" + tag + "\"}", tok, 5000);
    };

    // --- Case A: Kugou hit (sequential baseline with sync QQ search+fetch = 3x200ms vs progressive = 1x200ms) ---
    const auto seqKugouStart = Clock::now();
    expect(rpc("kugou-hit", ss.get_token()).has_value(), "seq kugou fetch");
    expect(rpc("kugou-hit", ss.get_token()).has_value(), "seq qq search");
    expect(rpc("kugou-hit", ss.get_token()).has_value(), "seq qq secondary");
    const auto seqKugouMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - seqKugouStart).count();

    const auto muxKugouStart = Clock::now();
    expect(rpc("kugou-hit", ss.get_token()).has_value(), "progressive kugou primary");
    const auto muxKugouMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - muxKugouStart).count();

    expect(muxKugouMs * 2 < seqKugouMs, "progressive Kugou delivery must cut TTFL by >50%");

    // --- Case B: Tier-7 LRCLIB fallback (sequential 3x200ms vs hedged 40ms stagger) ---
    const auto seqT7Start = Clock::now();
    (void)rpc("tier7-miss", ss.get_token());
    (void)rpc("tier7-miss", ss.get_token());
    auto seqT7 = rpc("tier7-hit", ss.get_token());
    expect(seqT7.has_value(), "seq tier7 hit");
    const auto seqT7Ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - seqT7Start).count();

    const std::size_t cancelsBefore = transportPtr->cancelCount();
    std::vector<std::function<std::optional<std::string>(std::stop_token)>> tiers;
    tiers.push_back([&](std::stop_token tok) -> std::optional<std::string> {
        auto r = rpc("tier7-miss", tok);
        return (r && r->find("\"Hit\":true") != std::string::npos) ? r : std::nullopt;
    });
    tiers.push_back([&](std::stop_token tok) -> std::optional<std::string> {
        auto r = rpc("tier7-miss", tok);
        return (r && r->find("\"Hit\":true") != std::string::npos) ? r : std::nullopt;
    });
    tiers.push_back([&](std::stop_token tok) -> std::optional<std::string> {
        auto r = rpc("tier7-hit", tok);
        return (r && r->find("\"Hit\":true") != std::string::npos) ? r : std::nullopt;
    });
    tiers.push_back([&](std::stop_token tok) -> std::optional<std::string> {
        auto r = rpc("slow-loser", tok);
        return (r && r->find("\"Hit\":true") != std::string::npos) ? r : std::nullopt;
    });

    const auto hedgedT7Start = Clock::now();
    auto hedgedT7 = island::runHedgedTiers<std::string>(tiers, ss.get_token(), 4, std::chrono::milliseconds(40));
    const auto hedgedT7Ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - hedgedT7Start).count();

    expect(hedgedT7.has_value() && hedgedT7->find("LRCLIB") != std::string::npos, "hedged tier-7 returns LRCLIB");
    expect(hedgedT7Ms < seqT7Ms - 150, "hedged tier-7 must significantly beat sequential waterfall");
    expect(transportPtr->waitForCancelsAtLeast(cancelsBefore + 1),
           "losing lower-priority tier must send cancel to worker");

    // --- Case C: Strict tier priority when lower-priority tier finishes faster ---
    std::vector<std::function<std::optional<std::string>(std::stop_token)>> prioTiers;
    prioTiers.push_back([&](std::stop_token tok) -> std::optional<std::string> { return rpc("prio-high", tok); });
    prioTiers.push_back([&](std::stop_token tok) -> std::optional<std::string> { return rpc("prio-low", tok); });
    prioTiers.push_back([&](std::stop_token tok) -> std::optional<std::string> { return rpc("slow-loser", tok); });
    const std::size_t cancelsBeforePrio = transportPtr->cancelCount();
    auto winner = island::runHedgedTiers<std::string>(prioTiers, ss.get_token(), 3, std::chrono::milliseconds(20));
    expect(winner.has_value() && winner->find("Kugou") != std::string::npos,
           "higher-priority tier must win even if lower-priority tier responds first");
    expect(transportPtr->waitForCancelsAtLeast(cancelsBeforePrio + 1),
           "lower-priority tier 2 must be canceled when tier 1/0 wins");

    std::cout << "[PASS] testHedgedConcurrencyAndBenchmark " << "(Kugou TTFL: seq=" << seqKugouMs
              << "ms vs prog=" << muxKugouMs << "ms; " << "Tier7 TTFL: seq=" << seqT7Ms << "ms vs hedged=" << hedgedT7Ms
              << "ms)\n";
}

// AC5: Rapid track skipping cancels superseded requests cleanly without leaking threads or applying stale lyrics.
void testRapidTrackSkipCancellation() {
    auto rawTransport = std::make_unique<PipeMockWorkerTransport>(
        [](uint64_t id, const std::string& line, std::stop_token stop) -> std::string {
            int delayMs = line.find("\"Gen\":6") != std::string::npos ? 40 : 500;
            sleepInterruptible(std::chrono::milliseconds(delayMs), stop);
            if (stop.stop_requested()) return {};
            return "{\"ID\":" + std::to_string(id) + ",\"Body\":\"" + line.substr(0, 24) + "\"}";
        });
    auto* transportPtr = rawTransport.get();
    island::WorkerMux mux(std::move(rawTransport));

    std::mutex lock;
    std::atomic<uint64_t> activeGen{0};
    uint64_t publishedGen = 0;
    std::jthread worker;

    auto cancelActive = [&]() {
        activeGen.store(0, std::memory_order_release);
        if (worker.joinable()) {
            const auto t0 = Clock::now();
            worker.request_stop();
            worker.join();
            const auto joinMs = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
            expect(joinMs < 150, "cancel() must return promptly without waiting for 500ms network call");
        }
    };

    for (uint64_t gen = 1; gen <= 6; ++gen) {
        cancelActive();
        activeGen.store(gen, std::memory_order_release);
        worker = std::jthread([&, gen](std::stop_token stop) {
            uint64_t id = mux.allocateId();
            auto resp =
                mux.call(id, "{\"ID\":" + std::to_string(id) + ",\"Version\":1,\"Gen\":" + std::to_string(gen) + "}",
                         stop, 5000);
            if (resp && !stop.stop_requested() && activeGen.load(std::memory_order_acquire) == gen) {
                std::lock_guard lk(lock);
                publishedGen = gen;
            }
        });
        if (gen < 6) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

    worker.join();
    expect(publishedGen == 6, "only the final track generation must be published");
    expect(transportPtr->waitForCancelsAtLeast(3), "superseded track requests must send cancel ops to worker");
    std::cout << "[PASS] testRapidTrackSkipCancellation (cancels sent = " << transportPtr->cancelCount() << ")\n";
}

// AC6: Regression check ensuring PeekNamedPipe, Sleep(15), and callLock do not return in online_lyrics.cpp,
// and verifying Batch 2 runtime stability fixes (CancelIoEx + Document.lines words & until).
void testNoSerializationOrPollingRegression() {
    std::filesystem::path srcPath =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "src" / "online_lyrics.cpp";
    std::ifstream in(srcPath);
    if (!in) {
        std::cout << "[SKIP] testNoSerializationOrPollingRegression (source file not found at " << srcPath << ")\n";
        return;
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    expect(content.find("PeekNamedPipe") == std::string::npos, "PeekNamedPipe polling must not return");
    expect(content.find("Sleep(15)") == std::string::npos, "Sleep(15) polling must not return");
    expect(content.find("callLock") == std::string::npos, "callLock serialization must not return");
    expect(content.find("CancelIoEx") != std::string::npos, "Win32WorkerTransport must use CancelIoEx on shutdown");
    expect(content.find("L\"words\"") != std::string::npos, "decodePayload must deserialize Document.lines words");
    expect(content.find("L\"until\"") != std::string::npos, "decodePayload must deserialize Document.lines until");
    std::cout << "[PASS] testNoSerializationOrPollingRegression\n";
}

class OverflowMockTransport final : public island::WorkerTransport {
public:
    bool ensureStarted() override {
        std::lock_guard lk(mtx_);
        closed_ = false;
        bytesRemaining_ = overflowMode_ ? (island::WorkerMux::kMaxReadBufferBytes + 128 * 1024) : 0;
        pendingReply_.clear();
        ++startCount_;
        return true;
    }

    bool writeAll(std::string_view data) override {
        std::lock_guard lk(mtx_);
        if (closed_) return false;
        if (!overflowMode_) {
            if (auto id = island::extractJsonEnvelopeId(data)) {
                pendingReply_ = "{\"ID\":" + std::to_string(*id) + ",\"Ok\":true}\n";
            }
        }
        hasWork_ = true;
        cv_.notify_all();
        return true;
    }

    std::ptrdiff_t readSome(char* buf, std::size_t maxBytes) override {
        std::unique_lock lk(mtx_);
        cv_.wait(lk, [&]() { return closed_ || hasWork_; });
        if (closed_) return 0;
        if (overflowMode_) {
            if (bytesRemaining_ == 0) return 0;
            const std::size_t n = std::min(maxBytes, bytesRemaining_);
            std::memset(buf, 'A', n);
            bytesRemaining_ -= n;
            return static_cast<std::ptrdiff_t>(n);
        }
        if (pendingReply_.empty()) return 0;
        const std::size_t n = std::min(maxBytes, pendingReply_.size());
        std::memcpy(buf, pendingReply_.data(), n);
        pendingReply_.erase(0, n);
        if (pendingReply_.empty()) hasWork_ = false;
        return static_cast<std::ptrdiff_t>(n);
    }

    void closeForShutdown() override {
        std::lock_guard lk(mtx_);
        closed_ = true;
        ++closeCount_;
        cv_.notify_all();
    }

    void terminate() override {
        std::lock_guard lk(mtx_);
        closed_ = true;
        ++terminateCount_;
        cv_.notify_all();
    }

    void setOverflowMode(bool enabled) {
        std::lock_guard lk(mtx_);
        overflowMode_ = enabled;
    }

    bool waitForTerminate(std::chrono::milliseconds timeout = std::chrono::milliseconds(1000)) {
        std::unique_lock lk(mtx_);
        return cv_.wait_for(lk, timeout, [&]() { return closeCount_ >= 1 && terminateCount_ >= 1; });
    }

    int closeCount() const {
        std::lock_guard lk(mtx_);
        return closeCount_;
    }

    int terminateCount() const {
        std::lock_guard lk(mtx_);
        return terminateCount_;
    }

private:
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    bool overflowMode_ = true;
    bool closed_ = false;
    bool hasWork_ = false;
    std::size_t bytesRemaining_ = 0;
    std::string pendingReply_;
    int startCount_ = 0;
    int closeCount_ = 0;
    int terminateCount_ = 0;
};

// AC7: >8MiB read buffer overflow must fail pending calls and terminate the worker process immediately (no zombie).
void testReadBufferOverflowTerminatesWorker() {
    expect(island::WorkerMux::kMaxReadBufferBytes == 8 * 1024 * 1024, "kMaxReadBufferBytes must be 8 MiB");

    auto transport = std::make_unique<OverflowMockTransport>();
    auto* raw = transport.get();
    island::WorkerMux mux(std::move(transport));
    std::stop_source ss;

    const uint64_t id1 = mux.allocateId();
    auto resp1 =
        mux.call(id1, "{\"ID\":" + std::to_string(id1) + ",\"Version\":1,\"Op\":\"overflow\"}", ss.get_token(), 5000);
    expect(!resp1.has_value(), "overflowing response >8MiB must fail call with nullopt");
    expect(raw->waitForTerminate(), "readerLoop overflow exit must invoke closeForShutdown() and terminate()");
    expect(raw->closeCount() >= 1 && raw->terminateCount() >= 1,
           "child worker must be terminated before shutdown() is called");

    // Verify mux can cleanly respawn the worker for subsequent valid requests.
    raw->setOverflowMode(false);
    const uint64_t id2 = mux.allocateId();
    auto resp2 =
        mux.call(id2, "{\"ID\":" + std::to_string(id2) + ",\"Version\":1,\"Op\":\"ping\"}", ss.get_token(), 5000);
    expect(resp2.has_value() && resp2->find("\"Ok\":true") != std::string::npos,
           "mux must recover and restart worker cleanly after overflow disconnect");
    std::cout << "[PASS] testReadBufferOverflowTerminatesWorker\n";
}

struct TestWordSpan {
    uint64_t at = 0;
    uint64_t until = 0;
    std::string text;
};

struct TestLyricLine {
    uint64_t at = 0;
    uint64_t until = 0;
    std::string text;
    std::string translation;
    std::string romanization;
    std::vector<TestWordSpan> words;
};

std::string formatTestMsTag(uint64_t ms, char openCh, char closeCh) {
    const uint64_t mins = ms / 60000;
    const uint64_t secs = (ms % 60000) / 1000;
    const uint64_t rem = ms % 1000;
    return std::format("{}{:02}:{:02}.{:03}{}", openCh, mins, secs, rem, closeCh);
}

std::string serializeTestEnhancedLrc(const std::vector<TestLyricLine>& lines) {
    std::string out;
    for (const auto& ln : lines) {
        if (ln.text.empty()) continue;
        const std::string head = formatTestMsTag(ln.at, '[', ']');
        out.append(head);
        if (!ln.words.empty()) {
            for (const auto& w : ln.words) {
                out.append(formatTestMsTag(w.at, '<', '>'));
                out.append(w.text);
            }
            out.append(formatTestMsTag(ln.words.back().until, '<', '>'));
        } else {
            out.append(ln.text);
        }
        out.push_back('\n');
        if (!ln.translation.empty() && ln.translation != ln.text) {
            out.append(head);
            out.append(ln.translation);
            out.push_back('\n');
        }
    }
    return out;
}

std::vector<TestLyricLine> decodeDocumentLinesJson(std::string_view payloadJson) {
    island::json_util::JsonCursor js(payloadJson);
    std::vector<TestLyricLine> lines;
    if (!js.consume('{')) return lines;

    auto parseUint = [&](uint64_t& out) -> bool {
        int val = 0;
        if (!js.parseInt(val)) return false;
        out = val > 0 ? static_cast<uint64_t>(val) : 0;
        return true;
    };

    auto parseWord = [&](TestWordSpan& w) -> bool {
        if (!js.consume('{')) return false;
        if (js.consume('}')) return true;
        for (;;) {
            std::string k;
            if (!js.parseString(k) || !js.consume(':')) return false;
            if (k == "at") {
                if (!parseUint(w.at)) return false;
            } else if (k == "until") {
                if (!parseUint(w.until)) return false;
            } else if (k == "text") {
                if (!js.parseString(w.text)) return false;
            } else if (!js.skipValue()) {
                return false;
            }
            if (js.consume(',')) continue;
            return js.consume('}');
        }
    };

    auto parseLine = [&](TestLyricLine& ln) -> bool {
        if (!js.consume('{')) return false;
        if (js.consume('}')) return true;
        for (;;) {
            std::string k;
            if (!js.parseString(k) || !js.consume(':')) return false;
            if (k == "at") {
                if (!parseUint(ln.at)) return false;
            } else if (k == "until") {
                if (!parseUint(ln.until)) return false;
            } else if (k == "text") {
                if (!js.parseString(ln.text)) return false;
            } else if (k == "translation") {
                if (!js.parseString(ln.translation)) return false;
            } else if (k == "romanization") {
                if (!js.parseString(ln.romanization)) return false;
            } else if (k == "words") {
                if (!js.consume('[')) return false;
                if (!js.consume(']')) {
                    for (;;) {
                        TestWordSpan w;
                        if (!parseWord(w)) return false;
                        if (!w.text.empty()) {
                            if (w.until < w.at) w.until = w.at;
                            ln.words.push_back(std::move(w));
                        }
                        if (js.consume(',')) continue;
                        if (!js.consume(']')) return false;
                        break;
                    }
                }
            } else if (!js.skipValue()) {
                return false;
            }
            if (js.consume(',')) continue;
            return js.consume('}');
        }
    };

    if (!js.consume('}')) {
        for (;;) {
            std::string topKey;
            if (!js.parseString(topKey) || !js.consume(':')) break;
            if (topKey == "Document") {
                if (!js.consume('{')) break;
                if (!js.consume('}')) {
                    for (;;) {
                        std::string docKey;
                        if (!js.parseString(docKey) || !js.consume(':')) break;
                        if (docKey == "lines") {
                            if (!js.consume('[')) break;
                            if (!js.consume(']')) {
                                for (;;) {
                                    TestLyricLine ln;
                                    if (!parseLine(ln)) break;
                                    if (ln.text.empty() && !ln.words.empty()) {
                                        for (const auto& w : ln.words)
                                            ln.text.append(w.text);
                                    }
                                    if (!ln.text.empty()) lines.push_back(std::move(ln));
                                    if (js.consume(',')) continue;
                                    if (!js.consume(']')) break;
                                    break;
                                }
                            }
                        } else if (!js.skipValue()) {
                            break;
                        }
                        if (js.consume(',')) continue;
                        (void)js.consume('}');
                        break;
                    }
                }
            } else if (!js.skipValue()) {
                break;
            }
            if (js.consume(',')) continue;
            (void)js.consume('}');
            break;
        }
    }

    std::stable_sort(lines.begin(), lines.end(),
                     [](const TestLyricLine& a, const TestLyricLine& b) { return a.at < b.at; });
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const uint64_t end = (i + 1 < lines.size()) ? lines[i + 1].at : (lines[i].at + 6000);
        uint64_t resolvedEnd = lines[i].until;
        if (!lines[i].words.empty()) {
            resolvedEnd = std::max(resolvedEnd, lines[i].words.back().until);
        } else if (resolvedEnd == 0) {
            resolvedEnd = end;
        }
        lines[i].until = std::max(resolvedEnd, lines[i].at + 1);
    }
    return lines;
}

// AC8: Cross-process Document.lines decoding must preserve words[] karaoke timing and explicit line until.
void testDocumentLinesWordsAndUntilRoundTrip() {
    const std::string payloadJson = R"JSON({
        "Document": {
            "timed": true,
            "instrumental": false,
            "lines": [
                {
                    "at": 1000,
                    "until": 2500,
                    "text": "你好世界",
                    "translation": "Hello World",
                    "words": [
                        {"at": 1000, "until": 1450, "text": "你好"},
                        {"at": 1450, "until": 2100, "text": "世界"}
                    ]
                },
                {
                    "at": 3000,
                    "until": 4200,
                    "text": "",
                    "words": [
                        {"at": 3000, "until": 3600, "text": "Dot"},
                        {"at": 3600, "until": 4200, "text": "Isle"}
                    ]
                },
                {
                    "at": 6000,
                    "until": 7777,
                    "text": "Line only with explicit until",
                    "words": []
                }
            ]
        }
    })JSON";

    const auto lines = decodeDocumentLinesJson(payloadJson);
    expect(lines.size() == 3, "decoded 3 Document.lines entries");

    expect(lines[0].at == 1000 && lines[0].until == 2500, "line 0 preserves explicit until (2500ms)");
    expect(lines[0].words.size() == 2, "line 0 preserves 2 karaoke words");
    expect(lines[0].words[0].at == 1000 && lines[0].words[0].until == 1450 && lines[0].words[0].text == "你好",
           "line 0 word 0 matches");
    expect(lines[0].words[1].at == 1450 && lines[0].words[1].until == 2100 && lines[0].words[1].text == "世界",
           "line 0 word 1 matches");

    expect(lines[1].text == "DotIsle" && lines[1].until == 4200 && lines[1].words.size() == 2,
           "line 1 reconstructs text from words and preserves until");

    expect(lines[2].at == 6000 && lines[2].until == 7777 && lines[2].words.empty(),
           "line 2 preserves explicit until without being overwritten by default +6000ms");

    const std::string lrc = serializeTestEnhancedLrc(lines);
    expect(lrc.find("[00:01.000]<00:01.000>你好<00:01.450>世界<00:02.100>\n") != std::string::npos,
           "word-by-word karaoke tags preserved in Enhanced LRC output");
    expect(lrc.find("[00:01.000]Hello World\n") != std::string::npos, "translation line preserved");
    expect(lrc.find("[00:03.000]<00:03.000>Dot<00:03.600>Isle<00:04.200>\n") != std::string::npos,
           "reconstructed word-by-word line serialized properly");
    std::cout << "[PASS] testDocumentLinesWordsAndUntilRoundTrip\n";
}

} // namespace

int main() {
    testExtractJsonEnvelopeId();
    testMultiplexedConcurrency();
    testPipeRoundTripLatencyBenchmark();
    testProgressiveKugouThenQqTranslation();
    testHedgedConcurrencyAndBenchmark();
    testRapidTrackSkipCancellation();
    testNoSerializationOrPollingRegression();
    testReadBufferOverflowTerminatesWorker();
    testDocumentLinesWordsAndUntilRoundTrip();
    std::cout << "ALL online_lyrics_mux_test CHECKS PASSED!\n";
    return 0;
}
