#pragma once
#include "center/ipc_protocol.h"
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace dotisle::center {

inline constexpr UINT kWmSnapshotReady = WM_APP + 101;

class WinIpcClient {
public:
    WinIpcClient(std::string pipeName, HWND notifyWindow);
    ~WinIpcClient();

    void start();
    void stop();

    void enqueueCommand(std::string command, json::Value value);
    void requestImmediateRefresh();

    [[nodiscard]] IslandSnapshot latestSnapshot() const;

private:
    struct PendingCommand {
        std::string command;
        json::Value value;
    };

    void workerLoop(std::stop_token stopToken);
    IpcReply sendRoundTrip(std::string_view command, const json::Value& value, bool readonly);
    bool tryPipeOnce(std::string_view requestLine, std::string& replyLine, bool& delivered, std::string& errorOut);

    std::string pipeName_;
    HWND notifyWindow_ = nullptr;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<PendingCommand> queue_;
    bool refreshRequested_ = true;
    IslandSnapshot latest_;

    std::jthread worker_;
};

} // namespace dotisle::center
