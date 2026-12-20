#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "cc/async_bridge_worker.h"
#include "cc/controller.h"
#include "cc/d2d_renderer.h"
#include "cc/ipc_client.h"
#include "cc/runtime_bridge.h"
#include "cc/state.h"
#include "cc/text_input.h"
#include "cc/uia_provider.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>

namespace dotisle::cc {

class WinApp {
public:
    WinApp();
    ~WinApp();
    int run(HINSTANCE instance, int showCmd);

private:
    static constexpr UINT kMsgStateReady = WM_APP + 1;
    static constexpr UINT kMsgMutationStatus = WM_APP + 2;
    static constexpr UINT kMsgCommandResult = WM_APP + 3;
    static constexpr UINT kMsgWakePoll = WM_APP + 4;
    static constexpr UINT_PTR kPollTimerId = 1;
    static constexpr UINT_PTR kAnimTimerId = 2;
    static constexpr UINT_PTR kCaretTimerId = 3;

    HWND hwnd_ = nullptr;
    HANDLE singleInstanceMutex_ = nullptr;
    std::atomic<HWND> atomicHwnd_{nullptr};
    float dpi_ = 96.0f;
    bool warmStart_ = false;
    bool rendererReady_ = false;
    std::string initialPage_;
    bool animTimerActive_ = false;
    bool caretTimerActive_ = false;
    bool trackingMouseLeave_ = false;
    UINT animIntervalMs_ = 8;
    std::chrono::steady_clock::time_point lastAnimTick_{};
    ControlCenterState state_{};
    IpcClient ipc_{};
    std::unique_ptr<RuntimeBridge> bridge_;
    std::unique_ptr<AsyncBridgeWorker> asyncWorker_;
    std::unique_ptr<Controller> controller_;
    D2DRenderer renderer_{};
    Utf16SurrogateDecoder charDecoder_{};
    ControlCenterUiaHost uiaHost_{};

    void applyDwmBackdrop();
    void updateWindowTitle();
    void showAndActivateWindow();
    void wireAccessibilityCallbacks();
    void syncAccessibility(bool force = false);
    bool syncSystemAccessibility();
    UINT queryRefreshIntervalMs() const;
    void syncAnimationLoop();
    void syncCaretBlink(bool resetVisible);
    void redrawFrame(bool syncUia);
    void redraw();
    LRESULT handleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
};

} // namespace dotisle::cc

#endif // _WIN32
