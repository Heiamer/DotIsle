#include "cc/async_bridge_worker.h"

#include <algorithm>
#include <utility>

namespace dotisle::cc {

AsyncBridgeWorker::AsyncBridgeWorker(IpcSendFn ipcSend, AsyncBridgeCallbacks callbacks, AsyncBridgeConfig config,
                                     OfflinePersistFn persistFn)
    : ipcSend_(std::move(ipcSend)), callbacks_(std::move(callbacks)), config_(config),
      persistFn_(std::move(persistFn)) {
    if (config_.debounceDelay.count() < 0) {
        config_.debounceDelay = std::chrono::milliseconds{0};
    }
    if (config_.pollInterval.count() < 1) {
        config_.pollInterval = std::chrono::milliseconds{1};
    }
    if (config_.minOfflineBackoff.count() < 1) {
        config_.minOfflineBackoff = std::chrono::milliseconds{1};
    }
    if (config_.maxOfflineBackoff < config_.minOfflineBackoff) {
        config_.maxOfflineBackoff = config_.minOfflineBackoff;
    }
    if (!persistFn_) {
        persistFn_ = [](SettingsStore& snapshot, const std::filesystem::path& path) {
            return snapshot.saveToFile(path);
        };
    }
    if (config_.autoStartPoll) {
        nextAllowedPollAt_ = Clock::now() + config_.pollInterval;
    }
    worker_ = std::jthread([this]() { workerLoop(); });
}

AsyncBridgeWorker::~AsyncBridgeWorker() {
    stop();
}

void AsyncBridgeWorker::enqueueMutation(std::string coalesceKey, std::string command, JsonValue payload,
                                        SettingsStore offlineSnapshot, std::filesystem::path offlinePath) {
    {
        std::scoped_lock lock(mu_);
        if (stopRequested_) return;

        bool replaced = false;
        for (auto& existing : pendingMutations_) {
            if (existing.coalesceKey == coalesceKey) {
                existing.command = std::move(command);
                existing.payload = std::move(payload);
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            pendingMutations_.push_back(PendingMutation{
                std::move(coalesceKey),
                std::move(command),
                std::move(payload),
            });
        }
        latestOfflineSnapshot_ = std::move(offlineSnapshot);
        latestOfflinePath_ = std::move(offlinePath);
        mutationDueAt_ = Clock::now() + config_.debounceDelay;
        flushRequested_ = false;
        ++stats_.mutationEnqueues;
    }
    cv_.notify_one();
}

void AsyncBridgeWorker::enqueueCommand(AsyncCommandRequest req) {
    {
        std::scoped_lock lock(mu_);
        if (stopRequested_) return;
        pendingCommands_.push_back(std::move(req));
        ++stats_.commandEnqueues;
    }
    cv_.notify_one();
}

void AsyncBridgeWorker::flushAsync() {
    {
        std::scoped_lock lock(mu_);
        if (stopRequested_ || pendingMutations_.empty()) return;
        flushRequested_ = true;
        mutationDueAt_ = Clock::time_point::min();
    }
    cv_.notify_one();
}

void AsyncBridgeWorker::flush() {
    std::unique_lock lock(mu_);
    if (stopRequested_) return;
    if (!pendingMutations_.empty()) {
        flushRequested_ = true;
        mutationDueAt_ = Clock::time_point::min();
        cv_.notify_one();
    }
    flushCv_.wait(lock, [this]() {
        return stopRequested_ ||
               (pendingMutations_.empty() && pendingCommands_.empty() && !processingBatch_ && !processingCommand_);
    });
}

bool AsyncBridgeWorker::requestPoll(bool force) {
    {
        std::scoped_lock lock(mu_);
        if (stopRequested_) return false;
        if (!force) {
            if (pollRequested_ || pollInFlight_) return false;
            if (nextAllowedPollAt_ != Clock::time_point{} && Clock::now() < nextAllowedPollAt_) {
                return false;
            }
        }
        pollRequested_ = true;
    }
    cv_.notify_one();
    return true;
}

std::optional<IpcResponse> AsyncBridgeWorker::takeLatestStateResponse() {
    std::scoped_lock lock(resultMu_);
    auto out = std::move(latestStateResponse_);
    latestStateResponse_.reset();
    return out;
}

std::optional<AsyncMutationStatus> AsyncBridgeWorker::takeLatestMutationStatus() {
    std::scoped_lock lock(resultMu_);
    auto out = std::move(latestMutationStatus_);
    latestMutationStatus_.reset();
    return out;
}

std::vector<AsyncCommandResult> AsyncBridgeWorker::takeCompletedCommands() {
    std::scoped_lock lock(resultMu_);
    std::vector<AsyncCommandResult> out;
    out.swap(completedCommands_);
    return out;
}

void AsyncBridgeWorker::stop() {
    {
        std::scoped_lock lock(mu_);
        if (stopRequested_) {
            // Already stopping or stopped; still join if joinable.
        } else {
            stopRequested_ = true;
            if (!pendingMutations_.empty()) {
                flushRequested_ = true;
                mutationDueAt_ = Clock::time_point::min();
            }
        }
    }
    cv_.notify_all();
    flushCv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

std::uint32_t AsyncBridgeWorker::consecutiveOfflineCount() const {
    std::scoped_lock lock(mu_);
    return consecutiveOfflineCount_;
}

std::chrono::milliseconds AsyncBridgeWorker::currentPollBackoff() const {
    std::scoped_lock lock(mu_);
    if (consecutiveOfflineCount_ == 0) {
        return config_.pollInterval;
    }
    return computeOfflineBackoffLocked(consecutiveOfflineCount_);
}

AsyncBridgeStats AsyncBridgeWorker::stats() const {
    std::scoped_lock lock(mu_);
    return stats_;
}

std::chrono::milliseconds AsyncBridgeWorker::computeOfflineBackoffLocked(std::uint32_t failures) const noexcept {
    if (failures == 0) return config_.pollInterval;
    const std::uint32_t shift = std::min<std::uint32_t>(failures - 1u, 10u);
    const auto baseMs = static_cast<std::int64_t>(config_.minOfflineBackoff.count());
    const auto maxMs = static_cast<std::int64_t>(config_.maxOfflineBackoff.count());
    const std::int64_t scaled = baseMs << shift;
    return std::chrono::milliseconds{std::clamp(scaled, baseMs, maxMs)};
}

void AsyncBridgeWorker::workerLoop() {
    for (;;) {
        std::vector<PendingMutation> batch;
        SettingsStore offlineSnapshot;
        std::filesystem::path offlinePath;
        std::optional<AsyncCommandRequest> nextCommand;
        bool doMutations = false;
        bool doCommand = false;
        bool doPoll = false;

        {
            std::unique_lock lock(mu_);
            for (;;) {
                const auto now = Clock::now();
                const bool mutationsReady =
                    !pendingMutations_.empty() &&
                    (stopRequested_ || flushRequested_ || !pendingCommands_.empty() || now >= mutationDueAt_);
                const bool commandReady = !pendingCommands_.empty();
                const bool autoPollReady = !stopRequested_ && config_.autoStartPoll &&
                                           (nextAllowedPollAt_ == Clock::time_point{} || now >= nextAllowedPollAt_);
                const bool pollReady = !stopRequested_ && (pollRequested_ || autoPollReady);

                if (mutationsReady) {
                    batch.swap(pendingMutations_);
                    offlineSnapshot = latestOfflineSnapshot_;
                    offlinePath = latestOfflinePath_;
                    flushRequested_ = false;
                    processingBatch_ = true;
                    doMutations = true;
                    break;
                }
                if (commandReady) {
                    nextCommand = std::move(pendingCommands_.front());
                    pendingCommands_.pop_front();
                    processingCommand_ = true;
                    doCommand = true;
                    break;
                }
                if (pollReady) {
                    pollRequested_ = false;
                    pollInFlight_ = true;
                    doPoll = true;
                    break;
                }
                if (stopRequested_) {
                    return;
                }

                // Compute earliest wake-up deadline (if any).
                std::optional<Clock::time_point> wakeAt;
                if (!pendingMutations_.empty()) {
                    wakeAt = mutationDueAt_;
                }
                if (config_.autoStartPoll && nextAllowedPollAt_ != Clock::time_point{}) {
                    if (!wakeAt || nextAllowedPollAt_ < *wakeAt) {
                        wakeAt = nextAllowedPollAt_;
                    }
                }

                if (wakeAt) {
                    cv_.wait_until(lock, *wakeAt);
                } else {
                    cv_.wait(lock);
                }
            }
        }

        if (doMutations) {
            processMutations(std::move(batch), std::move(offlineSnapshot), std::move(offlinePath));
            {
                std::scoped_lock lock(mu_);
                processingBatch_ = false;
            }
            flushCv_.notify_all();
        } else if (doCommand && nextCommand.has_value()) {
            processCommand(std::move(*nextCommand));
            {
                std::scoped_lock lock(mu_);
                processingCommand_ = false;
            }
            flushCv_.notify_all();
        } else if (doPoll) {
            processPoll();
            {
                std::scoped_lock lock(mu_);
                pollInFlight_ = false;
            }
        }
    }
}

void AsyncBridgeWorker::processMutations(std::vector<PendingMutation> batch, SettingsStore offlineSnapshot,
                                         std::filesystem::path offlinePath) {
    bool anyOnline = false;
    bool anyOffline = false;
    for (const auto& item : batch) {
        const IpcResponse resp = ipcSend_ ? ipcSend_(item.command, item.payload)
                                          : IpcResponse{false, "IPC unavailable", JsonValue::object(), true};
        if (resp.success) {
            anyOnline = true;
        } else if (resp.offline) {
            anyOffline = true;
        }
    }

    bool persistedOffline = false;
    bool persistFailed = false;
    if (anyOffline && !offlinePath.empty()) {
        if (persistFn_ && persistFn_(offlineSnapshot, offlinePath)) {
            persistedOffline = true;
        } else {
            persistFailed = true;
        }
    }

    bool notify = false;
    bool stopping = false;
    {
        std::scoped_lock lock(mu_);
        stats_.mutationDispatches += batch.size();
        if (persistedOffline) {
            ++stats_.offlinePersists;
        }
        if (anyOnline && !anyOffline) {
            consecutiveOfflineCount_ = 0;
            nextAllowedPollAt_ = Clock::now() + config_.pollInterval;
        } else if (anyOffline) {
            ++consecutiveOfflineCount_;
            nextAllowedPollAt_ = Clock::now() + computeOfflineBackoffLocked(consecutiveOfflineCount_);
        }
        stopping = stopRequested_;
    }

    if (!stopping && (anyOnline || anyOffline)) {
        const bool connected = anyOnline && !anyOffline;
        {
            std::scoped_lock rlock(resultMu_);
            if (!hasLastMutationConnected_ || lastMutationConnected_ != connected || persistFailed) {
                hasLastMutationConnected_ = true;
                lastMutationConnected_ = connected;
                latestMutationStatus_ = AsyncMutationStatus{connected, persistedOffline, persistFailed};
                notify = true;
            }
        }
        if (notify && callbacks_.onMutationStatus) {
            callbacks_.onMutationStatus();
        }
    }
}

void AsyncBridgeWorker::processCommand(AsyncCommandRequest req) {
    if (req.category == AsyncCommandCategory::PageSeen) {
        if (ipcSend_) {
            (void)ipcSend_("pageSeen", req.payload);
        }
        std::scoped_lock lock(mu_);
        ++stats_.commandDispatches;
        return;
    }

    IpcResponse resp{false, "IPC unavailable", JsonValue::object(), true};
    if (ipcSend_) {
        if (req.category == AsyncCommandCategory::Setting) {
            JsonValue wire = JsonValue::object();
            wire.set("key", req.settingKey);
            wire.set("value", req.payload);
            resp = ipcSend_("update", wire);
        } else if (req.category == AsyncCommandCategory::ReloadSettings) {
            resp = ipcSend_("reloadSettings", JsonValue(nullptr));
        } else if (req.category == AsyncCommandCategory::Action &&
                   (req.command == "reconnect" || req.command == "reloadWidgets" || req.command == "reloadState")) {
            resp = ipcSend_("state", JsonValue(nullptr));
        } else {
            resp = ipcSend_(req.command, req.payload);
        }
    }

    AsyncCommandResult result{};
    result.category = req.category;
    result.command = std::move(req.command);
    result.settingKey = std::move(req.settingKey);
    result.payload = std::move(req.payload);
    result.onlineMessage = std::move(req.onlineMessage);
    result.offlineMessage = std::move(req.offlineMessage);
    result.response = std::move(resp);

    if (result.response.success && req.refreshStateOnSuccess && ipcSend_) {
        result.followUpStateResponse = ipcSend_("state", JsonValue(nullptr));
    } else if (!result.response.success && !result.response.offline && req.refreshStateOnError && ipcSend_) {
        result.followUpStateResponse = ipcSend_("state", JsonValue(nullptr));
    }

    if (result.response.offline) {
        if (req.needsOfflinePersist && !req.offlinePath.empty()) {
            if (persistFn_ && persistFn_(req.offlineSnapshot, req.offlinePath)) {
                result.persistedOffline = true;
            } else {
                result.persistFailed = true;
            }
        }
        if (req.scanLocalPluginsOnOffline && !req.dataDir.empty()) {
            result.offlinePluginsScanned = true;
            result.pluginsDirectory = (req.dataDir / "plugins").string();
            result.pluginManifests = discoverLocalPlugins(req.dataDir, req.offlineSnapshot.settings().plugins);
        }
        if (req.writeAiDecisionOnOffline) {
            result.offlineAiDecisionAttempted = true;
            const std::filesystem::path baseDir =
                !req.aiWatchPath.empty() ? std::filesystem::path(req.aiWatchPath) : (req.dataDir / "ai-sessions");
            if (const auto outPath = writeOfflineAiApprovalDecisionFile(result.payload, baseDir)) {
                result.offlineAiDecisionWritten = true;
                result.offlineAiDecisionFile = outPath->filename().string();
            }
        }
        if (req.writeOfflineDiagnostics && req.diagnosticsSnapshot && !req.dataDir.empty()) {
            result.offlineDiagnosticsAttempted = true;
            result.offlineDiagnosticsPath = writeOfflineDiagnosticsFile(*req.diagnosticsSnapshot, req.dataDir);
        }
    }

    bool stopping = false;
    {
        std::scoped_lock lock(mu_);
        ++stats_.commandDispatches;
        if (result.persistedOffline) {
            ++stats_.offlinePersists;
        }
        if (result.response.success) {
            consecutiveOfflineCount_ = 0;
            nextAllowedPollAt_ = Clock::now() + config_.pollInterval;
        } else if (result.response.offline) {
            ++consecutiveOfflineCount_;
            nextAllowedPollAt_ = Clock::now() + computeOfflineBackoffLocked(consecutiveOfflineCount_);
        }
        stopping = stopRequested_;
    }

    {
        std::scoped_lock rlock(resultMu_);
        completedCommands_.push_back(std::move(result));
    }
    if (!stopping && callbacks_.onCommandResult) {
        callbacks_.onCommandResult();
    }
}

void AsyncBridgeWorker::processPoll() {
    IpcResponse resp = ipcSend_ ? ipcSend_("state", JsonValue(nullptr))
                                : IpcResponse{false, "IPC unavailable", JsonValue::object(), true};

    const auto now = Clock::now();
    bool stopping = false;
    {
        std::scoped_lock lock(mu_);
        ++stats_.pollAttempts;
        if (resp.success) {
            consecutiveOfflineCount_ = 0;
            nextAllowedPollAt_ = now + config_.pollInterval;
        } else if (resp.offline) {
            ++consecutiveOfflineCount_;
            nextAllowedPollAt_ = now + computeOfflineBackoffLocked(consecutiveOfflineCount_);
        } else {
            nextAllowedPollAt_ = now + config_.pollInterval;
        }
        stopping = stopRequested_;
    }

    if (stopping) return;

    bool changed = false;
    if (resp.success) {
        const std::string dump = stringifyJson(resp.payload);
        changed = (!hasDeliveredPoll_ || !lastDeliveredConnected_ || dump != lastDeliveredPayloadDump_);
        hasDeliveredPoll_ = true;
        lastDeliveredConnected_ = true;
        lastDeliveredPayloadDump_ = dump;
        lastDeliveredError_.clear();
    } else if (resp.offline) {
        changed = (!hasDeliveredPoll_ || lastDeliveredConnected_);
        hasDeliveredPoll_ = true;
        lastDeliveredConnected_ = false;
        lastDeliveredError_.clear();
    } else {
        changed = (!hasDeliveredPoll_ || lastDeliveredConnected_ || resp.error != lastDeliveredError_);
        hasDeliveredPoll_ = true;
        lastDeliveredConnected_ = false;
        lastDeliveredError_ = resp.error;
    }

    if (!changed) return;

    {
        std::scoped_lock rlock(resultMu_);
        latestStateResponse_ = std::move(resp);
    }
    {
        std::scoped_lock lock(mu_);
        ++stats_.pollNotifications;
        stopping = stopRequested_;
    }
    if (!stopping && callbacks_.onStateReady) {
        callbacks_.onStateReady();
    }
}

} // namespace dotisle::cc
