#include "cc/async_bridge_worker.h"

#include "test_check.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::string readFileText(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

template <typename Predicate>
bool waitUntil(Predicate&& pred, std::chrono::milliseconds timeout = std::chrono::milliseconds{2000}) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    return pred();
}

} // namespace

int main() {
    using namespace dotisle::cc;
    namespace fs = std::filesystem;
    using namespace std::chrono_literals;

    const fs::path root = fs::temp_directory_path() / "dotisle_async_bridge_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);

    // 1. High-frequency slider drag coalescing + debouncing + lossless settings.json persistence
    {
        const fs::path settingsPath = root / "coalesce_settings.json";
        {
            std::ofstream ofs(settingsPath, std::ios::binary);
            ofs << R"({"IslandOpacity": 80, "PreserveUnknownKey": "keep-intact"})";
        }

        std::atomic<int> ipcCalls{0};
        std::atomic<int> persistCalls{0};
        std::atomic<int> mutationNotifs{0};

        AsyncBridgeConfig cfg{};
        cfg.debounceDelay = 80ms;
        cfg.pollInterval = 1500ms;
        cfg.minOfflineBackoff = 100ms;
        cfg.maxOfflineBackoff = 800ms;
        cfg.autoStartPoll = false;

        AsyncBridgeCallbacks cbs{};
        cbs.onMutationStatus = [&]() { mutationNotifs.fetch_add(1, std::memory_order_relaxed); };

        AsyncBridgeWorker worker(
            [&](std::string_view cmd, const JsonValue&) -> IpcResponse {
                if (cmd == "update") {
                    ipcCalls.fetch_add(1, std::memory_order_relaxed);
                }
                return IpcResponse{false, "offline", JsonValue::object(), true};
            },
            cbs, cfg,
            [&](SettingsStore& snapshot, const fs::path& path) {
                persistCalls.fetch_add(1, std::memory_order_relaxed);
                return snapshot.saveToFile(path);
            });

        SettingsStore store{};
        CC_CHECK(store.loadFromFile(settingsPath));

        // Simulate 50 rapid slider drag updates on the UI thread; submission must be non-blocking.
        const auto submitStart = std::chrono::steady_clock::now();
        for (int i = 0; i < 50; ++i) {
            const int opacity = 35 + i; // final value = 84
            store.settings().islandOpacity = opacity;
            store.syncToRaw();
            JsonValue payload = JsonValue::object();
            payload.set("key", "IslandOpacity");
            payload.set("value", opacity);
            worker.enqueueMutation("setting:IslandOpacity", "update", std::move(payload), store, settingsPath);
        }
        const auto submitElapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - submitStart)
                .count();
        CC_CHECK(submitElapsedMs < 50);

        // Immediately after enqueueing within the 80ms debounce window, nothing has been dispatched yet.
        CC_CHECK(ipcCalls.load() == 0);
        CC_CHECK(persistCalls.load() == 0);

        // Wait for debounce window to elapse and background worker to finish.
        CC_CHECK(waitUntil([&]() { return persistCalls.load() >= 1; }));
        worker.flush();

        // All 50 rapid updates must have coalesced into 1 IPC attempt and 1 atomic disk write.
        CC_CHECK(ipcCalls.load() == 1);
        CC_CHECK(persistCalls.load() == 1);
        CC_CHECK(mutationNotifs.load() == 1);

        const auto parsed = parseJson(readFileText(settingsPath));
        CC_CHECK(parsed.has_value() && parsed->isObject());
        CC_CHECK(parsed->find("IslandOpacity") && parsed->find("IslandOpacity")->asNumber() == 84.0);
        CC_CHECK(parsed->find("PreserveUnknownKey") && parsed->find("PreserveUnknownKey")->asString() == "keep-intact");

        const auto st = worker.stats();
        CC_CHECK(st.mutationEnqueues == 50);
        CC_CHECK(st.mutationDispatches == 1);
        CC_CHECK(st.offlinePersists == 1);
    }

    // 2. flush() and destructor flush guarantee no lost configuration on immediate close
    {
        const fs::path settingsPath = root / "destructor_flush_settings.json";
        std::atomic<int> persistCalls{0};

        AsyncBridgeConfig cfg{};
        cfg.debounceDelay = 5000ms; // Very long debounce so only destructor/flush can trigger write
        cfg.autoStartPoll = false;

        {
            AsyncBridgeWorker worker(
                [](std::string_view, const JsonValue&) {
                    return IpcResponse{false, "offline", JsonValue::object(), true};
                },
                {}, cfg,
                [&](SettingsStore& snapshot, const fs::path& path) {
                    persistCalls.fetch_add(1, std::memory_order_relaxed);
                    return snapshot.saveToFile(path);
                });

            SettingsStore store{};
            store.settings().compactWidth = 340;
            store.syncToRaw();
            JsonValue payload = JsonValue::object();
            payload.set("key", "CompactWidth");
            payload.set("value", 340);
            worker.enqueueMutation("setting:CompactWidth", "update", std::move(payload), store, settingsPath);

            // Explicit flush() must immediately persist despite 5000ms debounce.
            worker.flush();
            CC_CHECK(persistCalls.load() == 1);

            // Enqueue another change and immediately let destructor run without calling flush().
            store.settings().compactWidth = 388;
            store.syncToRaw();
            JsonValue payload2 = JsonValue::object();
            payload2.set("key", "CompactWidth");
            payload2.set("value", 388);
            worker.enqueueMutation("setting:CompactWidth", "update", std::move(payload2), store, settingsPath);
        } // ~AsyncBridgeWorker() must flush and join cleanly

        CC_CHECK(persistCalls.load() == 2);
        const auto parsed = parseJson(readFileText(settingsPath));
        CC_CHECK(parsed.has_value() && parsed->isObject());
        CC_CHECK(parsed->find("CompactWidth") && parsed->find("CompactWidth")->asNumber() == 388.0);
    }

    // 3. Snapshot change detection: unchanged poll responses must NOT trigger redundant redraw notifications
    {
        std::mutex stateMu;
        std::string currentVersion = "5.6.3";
        bool serverOnline = true;

        std::atomic<int> stateReadyCalls{0};
        std::atomic<int> pollCalls{0};

        AsyncBridgeConfig cfg{};
        cfg.debounceDelay = 20ms;
        cfg.pollInterval = 20ms;
        cfg.minOfflineBackoff = 20ms;
        cfg.maxOfflineBackoff = 160ms;
        cfg.autoStartPoll = false;

        AsyncBridgeCallbacks cbs{};
        cbs.onStateReady = [&]() { stateReadyCalls.fetch_add(1, std::memory_order_relaxed); };

        AsyncBridgeWorker worker(
            [&](std::string_view cmd, const JsonValue&) -> IpcResponse {
                if (cmd == "state") {
                    pollCalls.fetch_add(1, std::memory_order_relaxed);
                    std::scoped_lock lock(stateMu);
                    if (!serverOnline) {
                        return IpcResponse{false, "offline", JsonValue::object(), true};
                    }
                    JsonValue payload = JsonValue::object();
                    payload.set("success", true);
                    payload.set("version", currentVersion);
                    return IpcResponse{true, {}, std::move(payload), false};
                }
                return IpcResponse{true, {}, JsonValue::object(), false};
            },
            cbs, cfg);

        // First online poll -> triggers notification
        CC_CHECK(worker.requestPoll(true));
        CC_CHECK(waitUntil([&]() { return stateReadyCalls.load() == 1; }));
        auto firstResp = worker.takeLatestStateResponse();
        CC_CHECK(firstResp.has_value() && firstResp->success);

        // Second identical online poll -> must NOT trigger redundant onStateReady
        CC_CHECK(worker.requestPoll(true));
        CC_CHECK(waitUntil([&]() { return worker.stats().pollAttempts == 2; }));
        CC_CHECK(pollCalls.load() == 2);
        std::this_thread::sleep_for(30ms);
        CC_CHECK(stateReadyCalls.load() == 1);
        CC_CHECK(!worker.takeLatestStateResponse().has_value());

        // Mutate payload version -> triggers notification
        {
            std::scoped_lock lock(stateMu);
            currentVersion = "5.6.4";
        }
        CC_CHECK(worker.requestPoll(true));
        CC_CHECK(waitUntil([&]() { return stateReadyCalls.load() == 2; }));
        auto secondResp = worker.takeLatestStateResponse();
        CC_CHECK(secondResp.has_value() && secondResp->payload.find("version")->asString() == "5.6.4");

        // Transition to offline -> triggers notification once; repeated offline poll does NOT re-notify
        {
            std::scoped_lock lock(stateMu);
            serverOnline = false;
        }
        CC_CHECK(worker.requestPoll(true));
        CC_CHECK(waitUntil([&]() { return stateReadyCalls.load() == 3; }));
        auto offlineResp = worker.takeLatestStateResponse();
        CC_CHECK(offlineResp.has_value() && offlineResp->offline);

        CC_CHECK(worker.requestPoll(true));
        CC_CHECK(waitUntil([&]() { return worker.stats().pollAttempts == 5; }));
        CC_CHECK(pollCalls.load() == 5);
        std::this_thread::sleep_for(30ms);
        CC_CHECK(stateReadyCalls.load() == 3);
        CC_CHECK(!worker.takeLatestStateResponse().has_value());
    }

    // 4. Offline exponential backoff, premature poll suppression, recovery reset, and non-blocking submission
    {
        std::atomic<bool> online{false};
        std::atomic<int> pollCalls{0};

        AsyncBridgeConfig cfg{};
        cfg.debounceDelay = 20ms;
        cfg.pollInterval = 40ms;
        cfg.minOfflineBackoff = 60ms;
        cfg.maxOfflineBackoff = 240ms;
        cfg.autoStartPoll = false;

        AsyncBridgeWorker worker(
            [&](std::string_view cmd, const JsonValue&) -> IpcResponse {
                if (cmd == "state") {
                    // Simulate slow pipe wait on background thread
                    std::this_thread::sleep_for(25ms);
                    pollCalls.fetch_add(1, std::memory_order_relaxed);
                    if (!online.load(std::memory_order_acquire)) {
                        return IpcResponse{false, "offline", JsonValue::object(), true};
                    }
                    JsonValue payload = JsonValue::object();
                    payload.set("success", true);
                    return IpcResponse{true, {}, std::move(payload), false};
                }
                return IpcResponse{true, {}, JsonValue::object(), false};
            },
            {}, cfg);

        // Requesting poll must return immediately even though the background IPC sleeps 25ms.
        const auto t0 = std::chrono::steady_clock::now();
        CC_CHECK(worker.requestPoll(true));
        const auto reqMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CC_CHECK(reqMs < 15);

        CC_CHECK(waitUntil([&]() { return worker.stats().pollAttempts == 1; }));
        CC_CHECK(pollCalls.load() == 1);
        CC_CHECK(worker.consecutiveOfflineCount() == 1);
        CC_CHECK(worker.currentPollBackoff() == 60ms);

        // Immediately requesting non-forced poll during backoff window must be skipped (returns false).
        CC_CHECK(!worker.requestPoll(false));

        // Second offline failure doubles backoff to 120ms.
        CC_CHECK(worker.requestPoll(true));
        CC_CHECK(waitUntil([&]() { return worker.stats().pollAttempts == 2; }));
        CC_CHECK(pollCalls.load() == 2);
        CC_CHECK(worker.consecutiveOfflineCount() == 2);
        CC_CHECK(worker.currentPollBackoff() == 120ms);

        // Third offline failure doubles backoff to 240ms (cap).
        CC_CHECK(worker.requestPoll(true));
        CC_CHECK(waitUntil([&]() { return worker.stats().pollAttempts == 3; }));
        CC_CHECK(pollCalls.load() == 3);
        CC_CHECK(worker.consecutiveOfflineCount() == 3);
        CC_CHECK(worker.currentPollBackoff() == 240ms);

        // Fourth offline failure stays capped at 240ms.
        CC_CHECK(worker.requestPoll(true));
        CC_CHECK(waitUntil([&]() { return worker.stats().pollAttempts == 4; }));
        CC_CHECK(pollCalls.load() == 4);
        CC_CHECK(worker.consecutiveOfflineCount() == 4);
        CC_CHECK(worker.currentPollBackoff() == 240ms);

        // Server comes back online -> backoff resets immediately to pollInterval (40ms).
        online.store(true, std::memory_order_release);
        CC_CHECK(worker.requestPoll(true));
        CC_CHECK(waitUntil([&]() { return worker.stats().pollAttempts == 5; }));
        CC_CHECK(pollCalls.load() == 5);
        CC_CHECK(worker.consecutiveOfflineCount() == 0);
        CC_CHECK(worker.currentPollBackoff() == 40ms);
    }

    // 4. Ordered non-coalesced command queue + completion mailbox + mixed mutation/command shutdown flush
    {
        std::mutex logMu;
        std::vector<std::string> executedOrder;
        std::atomic<int> resultCallbacks{0};

        AsyncBridgeConfig cfg{};
        cfg.debounceDelay = 25ms;
        cfg.autoStartPoll = false;

        AsyncBridgeCallbacks cbs{};
        cbs.onCommandResult = [&]() { resultCallbacks.fetch_add(1, std::memory_order_relaxed); };

        AsyncBridgeWorker worker(
            [&](std::string_view cmd, const JsonValue&) -> IpcResponse {
                // Simulate slow IPC (30ms) to verify caller thread never blocks
                std::this_thread::sleep_for(30ms);
                {
                    std::lock_guard<std::mutex> lock(logMu);
                    executedOrder.emplace_back(cmd);
                }
                JsonValue payload = JsonValue::object();
                payload.set("echoCmd", std::string(cmd));
                return IpcResponse{true, {}, std::move(payload), false};
            },
            std::move(cbs), cfg);

        // Enqueue 3 distinct ordered commands + 1 coalesced mutation; submission must return immediately
        const auto t0 = std::chrono::steady_clock::now();
        AsyncCommandRequest req1{};
        req1.category = AsyncCommandCategory::Action;
        req1.command = "cmd_alpha";
        worker.enqueueCommand(std::move(req1));

        AsyncCommandRequest req2{};
        req2.category = AsyncCommandCategory::Extension;
        req2.command = "cmd_beta";
        worker.enqueueCommand(std::move(req2));

        AsyncCommandRequest req3{};
        req3.category = AsyncCommandCategory::System;
        req3.command = "cmd_gamma";
        worker.enqueueCommand(std::move(req3));

        SettingsStore store{};
        worker.enqueueMutation("ext:setPomodoroConfig", "setPomodoroConfig", JsonValue::object(), store,
                               root / "mixed_settings.json");

        const auto submitMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CC_CHECK(submitMs < 15);

        // Flush waits for all ordered commands & mutations and fires onCommandResult callbacks
        worker.flush();
        worker.stop();

        const auto results = worker.takeCompletedCommands();
        CC_CHECK(results.size() == 3);
        CC_CHECK(results[0].command == "cmd_alpha" && results[0].response.success);
        CC_CHECK(results[1].command == "cmd_beta" && results[1].response.success);
        CC_CHECK(results[2].command == "cmd_gamma" && results[2].response.success);
        CC_CHECK(resultCallbacks.load() >= 3);

        // Subsequent takeCompletedCommands is drained
        CC_CHECK(worker.takeCompletedCommands().empty());

        std::lock_guard<std::mutex> lock(logMu);
        CC_CHECK(executedOrder.size() == 4);
        // Mutations flush ahead of or alongside commands on flush(); all 3 commands preserve strict FIFO order
        std::vector<std::string> cmdOrder;
        for (const auto& entry : executedOrder) {
            if (entry.rfind("cmd_", 0) == 0) cmdOrder.push_back(entry);
        }
        CC_CHECK(cmdOrder.size() == 3);
        CC_CHECK(cmdOrder[0] == "cmd_alpha");
        CC_CHECK(cmdOrder[1] == "cmd_beta");
        CC_CHECK(cmdOrder[2] == "cmd_gamma");
    }

    fs::remove_all(root, ec);
    std::cout << "async_bridge_test PASSED\n";
    return 0;
}
