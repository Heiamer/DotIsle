#pragma once

#ifdef _WIN32

#include "cc/controller.h"
#include "cc/d2d_renderer.h"
#include "cc/ipc_client.h"
#include "cc/runtime_bridge.h"
#include "cc/state.h"

#include <memory>
#include <windows.h>

namespace dotisle::cc {

class WinApp {
public:
    WinApp();
    int run(HINSTANCE instance, int showCmd);

private:
    HWND hwnd_ = nullptr;
    float dpi_ = 96.0f;
    ControlCenterState state_{};
    IpcClient ipc_{};
    std::unique_ptr<RuntimeBridge> bridge_;
    std::unique_ptr<Controller> controller_;
    D2DRenderer renderer_{};

    void applyDwmBackdrop();
    void redraw();
    LRESULT handleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
};

} // namespace dotisle::cc

#endif // _WIN32
