#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "cc/controller.h"
#include "cc/d2d_renderer.h"
#include "cc/ipc_client.h"
#include "cc/runtime_bridge.h"
#include "cc/state.h"
#include "cc/uia_provider.h"

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dotisle::cc {

class WinApp {
public:
    WinApp();
    ~WinApp();
    int run(HINSTANCE instance, int showCmd);

private:
    static constexpr UINT kMsgStateReady = WM_APP + 1;
    static constexpr UINT kMsgMutationStatus = WM_APP + 2;

    struct PendingMutation {
        std::string coalesceKey;
        std::string command;
        JsonValue payload;
        SettingsStore offlineSnapshot{};
        std::filesystem::path offlinePath{};
    };

    HWND hwnd_ = nullptr;
    float dpi_ = 96.0f;
    ControlCenterState state_{};
    IpcClient ipc_{};
    std::unique_ptr<RuntimeBridge> bridge_;
    std::unique_ptr<Controller> controller_;
    D2DRenderer renderer_{};
    ControlCenterUiaHost uiaHost_{};

    std::atomic<bool> refreshInFlight_{false};
    std::atomic<bool> shuttingDown_{false};
    std::mutex pendingMu_;
    std::thread refreshWorker_;
    bool hasPendingState_ = false;
    IpcResponse pendingResponse_{};

    std::mutex mutationMu_;
    std::condition_variable mutationCv_;
    std::thread mutationWorker_;
    std::vector<PendingMutation> pendingMutations_{};
    bool mutationStop_ = false;
    bool hasPendingConnected_ = false;
    bool pendingConnected_ = false;

    void startMutationWorker();
    void stopMutationWorker();
    void enqueueAsyncMutation(std::string coalesceKey, std::string command, JsonValue payload);
    void requestAsyncRefresh();
    void stopRefreshWorker();
    void applyDwmBackdrop();
    void wireAccessibilityCallbacks();
    void syncAccessibility();
    void redraw();
    LRESULT handleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
};

} // namespace dotisle::cc

#endif // _WIN32
