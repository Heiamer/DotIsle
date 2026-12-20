#pragma once

#include "cc/ipc_client.h"
#include "cc/json.h"
#include "cc/multi_monitor_plugin_model.h"
#include "cc/runtime_bridge.h"
#include "cc/settings_store.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dotisle::cc {

struct AsyncBridgeConfig {
    std::chrono::milliseconds debounceDelay{100};
    std::chrono::milliseconds pollInterval{1500};
    std::chrono::milliseconds minOfflineBackoff{1500};
    std::chrono::milliseconds maxOfflineBackoff{12000};
    bool autoStartPoll = false;
};

struct AsyncMutationStatus {
    bool connected = false;
    bool persistedOffline = false;
    bool persistFailed = false;
};

enum class AsyncCommandCategory {
    Setting,
    Action,
    Widget,
    Extension,
    System,
    PageSeen,
    ReloadSettings,
};

struct AsyncCommandRequest {
    AsyncCommandCategory category = AsyncCommandCategory::Action;
    std::string command;
    std::string settingKey;
    JsonValue payload = JsonValue::object();
    SettingsStore offlineSnapshot{};
    std::filesystem::path offlinePath{};
    std::filesystem::path dataDir{};
    bool needsOfflinePersist = false;
    bool refreshStateOnSuccess = false;
    bool refreshStateOnError = false;
    bool scanLocalPluginsOnOffline = false;
    bool writeAiDecisionOnOffline = false;
    bool writeOfflineDiagnostics = false;
    std::string aiWatchPath{};
    std::string onlineMessage{};
    std::string offlineMessage{};
    std::shared_ptr<const ControlCenterState> diagnosticsSnapshot{};
};

struct AsyncCommandResult {
    AsyncCommandCategory category = AsyncCommandCategory::Action;
    std::string command;
    std::string settingKey;
    JsonValue payload = JsonValue::object();
    IpcResponse response{};
    std::optional<IpcResponse> followUpStateResponse{};
    bool persistedOffline = false;
    bool persistFailed = false;
    bool offlinePluginsScanned = false;
    std::string pluginsDirectory{};
    std::vector<PluginCardManifestItem> pluginManifests{};
    bool offlineAiDecisionAttempted = false;
    bool offlineAiDecisionWritten = false;
    std::string offlineAiDecisionFile{};
    bool offlineDiagnosticsAttempted = false;
    std::optional<std::filesystem::path> offlineDiagnosticsPath{};
    std::string onlineMessage{};
    std::string offlineMessage{};
};

struct AsyncBridgeCallbacks {
    // Invoked from the background worker ONLY when a polled state response
    // represents an observable change (connectivity or payload diff).
    std::function<void()> onStateReady;
    // Invoked from the background worker when a mutation batch completes and
    // updates connectivity or offline persistence status.
    std::function<void()> onMutationStatus;
    // Invoked from the background worker when an ordered non-coalesced command
    // finishes and pushes its result into the completion mailbox.
    std::function<void()> onCommandResult;
};

struct AsyncBridgeStats {
    std::uint64_t pollAttempts = 0;
    std::uint64_t pollNotifications = 0;
    std::uint64_t mutationEnqueues = 0;
    std::uint64_t mutationDispatches = 0;
    std::uint64_t commandEnqueues = 0;
    std::uint64_t commandDispatches = 0;
    std::uint64_t offlinePersists = 0;
};

using OfflinePersistFn = std::function<bool(SettingsStore& snapshot, const std::filesystem::path& path)>;

// Cross-platform background worker that offloads blocking Named Pipe IPC polling,
// coalesced high-frequency config mutations, ordered non-coalesced commands, and
// atomic settings.json / plugin / diagnostics disk I/O off the Win32 UI thread.
class AsyncBridgeWorker {
public:
    AsyncBridgeWorker(IpcSendFn ipcSend, AsyncBridgeCallbacks callbacks = {}, AsyncBridgeConfig config = {},
                      OfflinePersistFn persistFn = {});
    ~AsyncBridgeWorker();

    AsyncBridgeWorker(const AsyncBridgeWorker&) = delete;
    AsyncBridgeWorker& operator=(const AsyncBridgeWorker&) = delete;
    AsyncBridgeWorker(AsyncBridgeWorker&&) = delete;
    AsyncBridgeWorker& operator=(AsyncBridgeWorker&&) = delete;

    // Non-blocking: enqueues or coalesces a mutation for debounced background dispatch.
    void enqueueMutation(std::string coalesceKey, std::string command, JsonValue payload, SettingsStore offlineSnapshot,
                         std::filesystem::path offlinePath);

    // Non-blocking: enqueues an ordered, non-coalesced command for immediate serialized
    // background execution on the same worker thread.
    void enqueueCommand(AsyncCommandRequest req);

    // Non-blocking: triggers immediate background dispatch of any debounced mutations
    // (e.g. on WM_LBUTTONUP after slider drag ends).
    void flushAsync();

    // Blocking: triggers immediate dispatch and waits until all currently queued
    // mutations and ordered commands have been sent/persisted by the worker thread.
    void flush();

    // Non-blocking: requests a background "state" poll. When force=false, respects
    // the current offline exponential backoff window and returns false if skipped.
    bool requestPoll(bool force = false);

    // Non-blocking: consumes the latest changed state poll response (if any).
    [[nodiscard]] std::optional<IpcResponse> takeLatestStateResponse();

    // Non-blocking: consumes the latest mutation connectivity/persist status (if any).
    [[nodiscard]] std::optional<AsyncMutationStatus> takeLatestMutationStatus();

    // Non-blocking: consumes all completed ordered command results in FIFO order.
    [[nodiscard]] std::vector<AsyncCommandResult> takeCompletedCommands();

    // Gracefully cancels pending poll waits, flushes all queued mutations and commands
    // to IPC/disk, and joins the worker thread. Idempotent.
    void stop();

    [[nodiscard]] std::uint32_t consecutiveOfflineCount() const;
    [[nodiscard]] std::chrono::milliseconds currentPollBackoff() const;
    [[nodiscard]] AsyncBridgeStats stats() const;

private:
    using Clock = std::chrono::steady_clock;

    struct PendingMutation {
        std::string coalesceKey;
        std::string command;
        JsonValue payload;
    };

    void workerLoop();
    void processMutations(std::vector<PendingMutation> batch, SettingsStore offlineSnapshot,
                          std::filesystem::path offlinePath);
    void processCommand(AsyncCommandRequest req);
    void processPoll();
    [[nodiscard]] std::chrono::milliseconds computeOfflineBackoffLocked(std::uint32_t failures) const noexcept;

    IpcSendFn ipcSend_;
    AsyncBridgeCallbacks callbacks_;
    AsyncBridgeConfig config_;
    OfflinePersistFn persistFn_;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::condition_variable flushCv_;

    bool stopRequested_ = false;
    bool flushRequested_ = false;
    bool processingBatch_ = false;
    bool processingCommand_ = false;
    bool pollRequested_ = false;
    bool pollInFlight_ = false;

    std::vector<PendingMutation> pendingMutations_{};
    std::deque<AsyncCommandRequest> pendingCommands_{};
    SettingsStore latestOfflineSnapshot_{};
    std::filesystem::path latestOfflinePath_{};
    Clock::time_point mutationDueAt_{};

    std::uint32_t consecutiveOfflineCount_ = 0;
    Clock::time_point nextAllowedPollAt_{};

    // Snapshot change-detection state (owned exclusively by worker thread)
    bool hasDeliveredPoll_ = false;
    bool lastDeliveredConnected_ = false;
    std::string lastDeliveredPayloadDump_{};
    std::string lastDeliveredError_{};

    // Result mailboxes (UI thread consumes via short lock)
    mutable std::mutex resultMu_;
    std::optional<IpcResponse> latestStateResponse_{};
    std::optional<AsyncMutationStatus> latestMutationStatus_{};
    std::vector<AsyncCommandResult> completedCommands_{};
    bool hasLastMutationConnected_ = false;
    bool lastMutationConnected_ = false;

    AsyncBridgeStats stats_{};
    std::jthread worker_;
};

} // namespace dotisle::cc
