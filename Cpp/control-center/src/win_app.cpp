#ifdef _WIN32

#include "cc/win_app.h"
#include "cc/appearance_model.h"
#include "cc/uia_tree.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace dotisle::cc {

namespace {

constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaSystemBackdropType = 38;
constexpr DWORD kDwmwcpRound = 2;
constexpr DWORD kDwmsbtMainWindow = 2; // Windows 11 Mica

std::filesystem::path readEnvPath(const wchar_t* name) {
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) return {};
    std::wstring buf(needed, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, buf.data(), needed);
    if (written == 0) return {};
    buf.resize(written);
    return std::filesystem::path(buf);
}

std::filesystem::path readCliDataDir() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return {};
    std::filesystem::path result;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::wstring_view(argv[i]) == L"--data-dir") {
            result = std::filesystem::path(argv[i + 1]);
            break;
        }
    }
    LocalFree(argv);
    return result;
}

std::filesystem::path currentExeDir() {
    wchar_t exePath[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
    if (len == 0 || len >= ARRAYSIZE(exePath)) return {};
    return std::filesystem::path(std::wstring_view(exePath, len)).parent_path();
}

} // namespace

WinApp::WinApp() {
    const auto exeDir = currentExeDir();
    const auto dataDir = resolveDataDirectory(exeDir, readCliDataDir(), readEnvPath(L"LYRICISLAND_NATIVE_DATA"),
                                              readEnvPath(L"APPDATA"));

    PlatformOps ops = makeNativePlatformOps(exeDir, nullptr);
    ops.openDirectory = [this](const std::filesystem::path& dir) {
        PlatformOps liveOps = makeNativePlatformOps(currentExeDir(), hwnd_);
        return liveOps.openDirectory ? liveOps.openDirectory(dir) : false;
    };
    ops.onThemeChanged = [this]() { applyDwmBackdrop(); };

    bridge_ = std::make_unique<RuntimeBridge>(
        state_, [this](std::string_view command, const JsonValue& value) { return ipc_.sendCommand(command, value); },
        dataDir, std::move(ops));

    auto callbacks = bridge_->makeCallbacks();
    auto origSettingChanged = std::move(callbacks.onSettingChanged);
    auto origWidgetCmd = std::move(callbacks.onWidgetCommand);
    auto origExtCmd = std::move(callbacks.onExtensionCommand);

    callbacks.onSettingChanged = [this, orig = std::move(origSettingChanged)](std::string_view key,
                                                                              const JsonValue& value) {
        const bool needsSync = (key == "AutoStart" || key == "QuickReminderHotkey" || key == "IslandExpandHotkey" ||
                                key == "IslandToggleVisibleHotkey" || key == "IslandCycleHotkey" ||
                                key == "ClipboardHotkey");
        if (needsSync) {
            if (orig) orig(key, value);
            return;
        }
        if (key == "SettingsTheme") {
            const auto& themeName = state_.store.settings().settingsTheme;
            if (themeName == "Dark") state_.themeMode = ThemeMode::Dark;
            else if (themeName == "Light") state_.themeMode = ThemeMode::Light;
            applyDwmBackdrop();
        }
        JsonValue payload = JsonValue::object();
        payload.set("key", std::string(key));
        payload.set("value", value);
        enqueueAsyncMutation("setting:" + std::string(key), "update", std::move(payload));
    };

    callbacks.onWidgetCommand = [this, orig = std::move(origWidgetCmd)](std::string_view command,
                                                                        const JsonValue& payload) {
        if (command == "widgetUpdate") {
            enqueueAsyncMutation("widget:update", std::string(command), payload);
            return;
        }
        if (orig) orig(command, payload);
    };

    callbacks.onExtensionCommand = [this, orig = std::move(origExtCmd)](std::string_view command,
                                                                        const JsonValue& payload) {
        if (command == "aiQuotaConfigure") {
            enqueueAsyncMutation("ext:aiQuotaConfigure", std::string(command), payload);
            return;
        }
        if (orig) orig(command, payload);
    };

    controller_ = std::make_unique<Controller>(state_, std::move(callbacks));
    startMutationWorker();
}

WinApp::~WinApp() {
    stopRefreshWorker();
    stopMutationWorker();
}

void WinApp::startMutationWorker() {
    mutationWorker_ = std::thread([this]() {
        IpcClient bgIpc{};
        for (;;) {
            std::vector<PendingMutation> batch;
            {
                std::unique_lock lock(mutationMu_);
                mutationCv_.wait(lock, [this]() { return mutationStop_ || !pendingMutations_.empty(); });
                if (pendingMutations_.empty() && mutationStop_) {
                    break;
                }
                batch.swap(pendingMutations_);
            }

            bool anyOffline = false;
            bool anyOnline = false;
            std::optional<PendingMutation> lastOfflineSave;
            for (auto& item : batch) {
                const auto resp = bgIpc.sendCommand(item.command, item.payload);
                if (resp.success) {
                    anyOnline = true;
                } else if (resp.offline) {
                    anyOffline = true;
                    lastOfflineSave = std::move(item);
                }
            }

            if (anyOffline && lastOfflineSave && !lastOfflineSave->offlinePath.empty()) {
                lastOfflineSave->offlineSnapshot.saveToFile(lastOfflineSave->offlinePath);
            }

            if ((anyOnline || anyOffline) && !shuttingDown_.load(std::memory_order_acquire)) {
                {
                    std::scoped_lock lock(pendingMu_);
                    pendingConnected_ = anyOnline && !anyOffline;
                    hasPendingConnected_ = true;
                }
                if (hwnd_ && IsWindow(hwnd_)) {
                    PostMessageW(hwnd_, kMsgMutationStatus, 0, 0);
                }
            }
        }
    });
}

void WinApp::stopMutationWorker() {
    {
        std::scoped_lock lock(mutationMu_);
        mutationStop_ = true;
    }
    mutationCv_.notify_all();
    if (mutationWorker_.joinable()) {
        mutationWorker_.join();
    }
}

void WinApp::enqueueAsyncMutation(std::string coalesceKey, std::string command, JsonValue payload) {
    PendingMutation next{
        std::move(coalesceKey),
        std::move(command),
        std::move(payload),
        state_.store,
        bridge_->settingsFilePath(),
    };
    {
        std::scoped_lock lock(mutationMu_);
        bool replaced = false;
        for (auto& existing : pendingMutations_) {
            if (existing.coalesceKey == next.coalesceKey) {
                existing = std::move(next);
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            pendingMutations_.push_back(std::move(next));
        }
    }
    mutationCv_.notify_one();
}

void WinApp::stopRefreshWorker() {
    shuttingDown_.store(true, std::memory_order_release);
    if (refreshWorker_.joinable()) {
        refreshWorker_.join();
    }
}

void WinApp::requestAsyncRefresh() {
    if (shuttingDown_.load(std::memory_order_acquire)) return;
    bool expected = false;
    if (!refreshInFlight_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    if (refreshWorker_.joinable()) {
        refreshWorker_.join();
    }
    HWND targetHwnd = hwnd_;
    refreshWorker_ = std::thread([this, targetHwnd]() {
        IpcClient bgIpc{};
        auto resp = bgIpc.sendCommand("state", JsonValue(nullptr));
        if (!shuttingDown_.load(std::memory_order_acquire)) {
            {
                std::scoped_lock lock(pendingMu_);
                pendingResponse_ = std::move(resp);
                hasPendingState_ = true;
            }
            if (targetHwnd && IsWindow(targetHwnd)) {
                PostMessageW(targetHwnd, kMsgStateReady, 0, 0);
            }
        }
        refreshInFlight_.store(false, std::memory_order_release);
    });
}

void WinApp::applyDwmBackdrop() {
    if (!hwnd_) return;
    const BOOL darkMode = (state_.themeMode == ThemeMode::Dark) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, kDwmwaUseImmersiveDarkMode, &darkMode, sizeof(darkMode));
    const DWORD corner = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
    const DWORD backdrop = kDwmsbtMainWindow;
    DwmSetWindowAttribute(hwnd_, kDwmwaSystemBackdropType, &backdrop, sizeof(backdrop));
}

void WinApp::wireAccessibilityCallbacks() {
    ControlCenterUiaCallbacks cbs{};
    auto activateById = [this](const std::string& id) -> bool {
        const auto& tree = controller_->cachedLayout();
        const auto* item = tree.findById(id);
        if (!item || !item->interactive) return false;
        const float cx = item->rect.x + item->rect.w * 0.5f;
        const float cy = item->rect.y + item->rect.h * 0.5f;
        bool changed = controller_->onPointerDown(cx, cy);
        changed = controller_->onPointerUp(cx, cy) || changed;
        if (changed) redraw();
        return true;
    };
    cbs.onInvoke = activateById;
    cbs.onToggle = activateById;
    cbs.onSetRangeValue = [this](const std::string& id, double value) -> bool {
        const auto& tree = controller_->cachedLayout();
        const auto* item = tree.findById(id);
        if (!item || !item->interactive || item->kind != LayoutItemKind::ThickSlider || item->rect.w <= 1.0f) {
            return false;
        }
        const double span = static_cast<double>(item->maxValue - item->minValue);
        const double t = span > 0.0 ? std::clamp((value - static_cast<double>(item->minValue)) / span, 0.0, 1.0) : 0.0;
        const float x = item->rect.x + static_cast<float>(t) * item->rect.w;
        const float y = item->rect.y + item->rect.h * 0.5f;
        bool changed = controller_->onPointerDown(x, y);
        changed = controller_->onPointerUp(x, y) || changed;
        if (changed) redraw();
        return true;
    };
    cbs.onSetFocus = [this](const std::string& id) -> bool {
        const auto& tree = controller_->cachedLayout();
        const auto* item = tree.findById(id);
        if (!item || !item->interactive) return false;
        if (hwnd_ && IsWindow(hwnd_)) {
            SetFocus(hwnd_);
        }
        if (state_.focusedId != item->id) {
            state_.focusedId = item->id;
            redraw();
        }
        return true;
    };
    uiaHost_.setCallbacks(std::move(cbs));
}

void WinApp::syncAccessibility() {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    const auto& tree = controller_->cachedLayout();
    const auto snapshot = buildUiaTreeSnapshot(tree, state_);
    uiaHost_.syncSnapshot(snapshot, dpi_);
}

void WinApp::redraw() {
    const auto& tree = controller_->cachedLayout();
    const auto& theme = controller_->cachedTheme();
    renderer_.render(state_, tree, theme);
    syncAccessibility();
}

int WinApp::run(HINSTANCE instance, int showCmd) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bridge_->bootstrap();

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &WinApp::wndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DotIsleNativeControlCenterWindow";
    RegisterClassExW(&wc);

    const DWORD style = WS_OVERLAPPEDWINDOW;
    RECT rc{0, 0, 1200, 780};
    AdjustWindowRectEx(&rc, style, FALSE, WS_EX_NOREDIRECTIONBITMAP);

    hwnd_ =
        CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"点屿 DotIsle · 控制中心", style, CW_USEDEFAULT,
                        CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, instance, this);
    if (!hwnd_) return 1;

    dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
    RECT client{};
    GetClientRect(hwnd_, &client);
    const UINT cw = static_cast<UINT>(client.right - client.left);
    const UINT ch = static_cast<UINT>(client.bottom - client.top);
    controller_->setViewport(static_cast<float>(cw) * 96.0f / dpi_, static_cast<float>(ch) * 96.0f / dpi_);

    applyDwmBackdrop();
    uiaHost_.attach(hwnd_);
    wireAccessibilityCallbacks();
    if (!renderer_.initialize(hwnd_, cw, ch, dpi_)) return 2;

    ShowWindow(hwnd_, showCmd);
    UpdateWindow(hwnd_);
    redraw();

    SetTimer(hwnd_, 1, 1500, nullptr);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT WinApp::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    const float dipScale = 96.0f / std::max(96.0f, dpi_);
    switch (msg) {
    case WM_SIZE: {
        const UINT w = LOWORD(lParam);
        const UINT h = HIWORD(lParam);
        if (w > 0 && h > 0) {
            controller_->setViewport(static_cast<float>(w) * dipScale, static_cast<float>(h) * dipScale);
            renderer_.resize(w, h, dpi_);
            redraw();
        }
        return 0;
    }
    case WM_DPICHANGED: {
        dpi_ = static_cast<float>(HIWORD(wParam));
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const float x = static_cast<float>(GET_X_LPARAM(lParam)) * dipScale;
        const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * dipScale;
        if (controller_->onPointerMove(x, y)) redraw();
        return 0;
    }
    case WM_LBUTTONDOWN: {
        SetCapture(hwnd_);
        const float x = static_cast<float>(GET_X_LPARAM(lParam)) * dipScale;
        const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * dipScale;
        if (controller_->onPointerDown(x, y)) redraw();
        return 0;
    }
    case WM_LBUTTONUP: {
        ReleaseCapture();
        const float x = static_cast<float>(GET_X_LPARAM(lParam)) * dipScale;
        const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * dipScale;
        if (controller_->onPointerUp(x, y)) redraw();
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const float delta = -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) * 0.4f;
        if (controller_->onWheel(delta)) redraw();
        return 0;
    }
    case WM_SYSCHAR: {
        // Suppress Windows system beep when capturing Alt+<Key> hotkey combinations.
        if (!state_.recordingHotkeyKey.empty()) {
            return 0;
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN: {
        if (!state_.recordingHotkeyKey.empty()) {
            if (wParam == VK_ESCAPE) {
                if (controller_->onKeyDown(KeyCode::Escape)) redraw();
                return 0;
            }
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0 || (msg == WM_SYSKEYDOWN);
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool win = (GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0;
            if (const auto combo = formatWin32HotkeyCombo(static_cast<std::uint32_t>(wParam), ctrl, alt, shift, win)) {
                if (controller_->onHotkeyCaptured(*combo)) redraw();
            }
            return 0;
        }
        if (msg == WM_SYSKEYDOWN) {
            return DefWindowProcW(hwnd_, msg, wParam, lParam);
        }
        bool handled = false;
        switch (wParam) {
        case VK_TAB:
            handled = controller_->onKeyDown(KeyCode::Tab);
            break;
        case VK_UP:
            handled = controller_->onKeyDown(KeyCode::Up);
            break;
        case VK_DOWN:
            handled = controller_->onKeyDown(KeyCode::Down);
            break;
        case VK_LEFT:
            handled = controller_->onKeyDown(KeyCode::Left);
            break;
        case VK_RIGHT:
            handled = controller_->onKeyDown(KeyCode::Right);
            break;
        case VK_RETURN:
            handled = controller_->onKeyDown(KeyCode::Enter);
            break;
        case VK_SPACE:
            handled = controller_->onKeyDown(KeyCode::Space);
            break;
        case VK_PRIOR:
            handled = controller_->onKeyDown(KeyCode::PageUp);
            break;
        case VK_NEXT:
            handled = controller_->onKeyDown(KeyCode::PageDown);
            break;
        case VK_ESCAPE:
            handled = controller_->onKeyDown(KeyCode::Escape);
            break;
        default:
            break;
        }
        if (handled) redraw();
        return 0;
    }
    case WM_TIMER:
        if (wParam == 1) {
            requestAsyncRefresh();
        }
        return 0;
    case kMsgStateReady: {
        bool hasResp = false;
        IpcResponse resp{};
        {
            std::scoped_lock lock(pendingMu_);
            if (hasPendingState_) {
                resp = std::move(pendingResponse_);
                hasPendingState_ = false;
                hasResp = true;
            }
        }
        if (hasResp) {
            bool changed = false;
            bridge_->applyPolledResponse(resp, &changed);
            if (changed) {
                controller_->markLayoutDirty();
                redraw();
            }
        }
        return 0;
    }
    case kMsgMutationStatus: {
        bool hasStatus = false;
        bool connected = false;
        {
            std::scoped_lock lock(pendingMu_);
            if (hasPendingConnected_) {
                connected = pendingConnected_;
                hasPendingConnected_ = false;
                hasStatus = true;
            }
        }
        if (hasStatus && state_.live.connected != connected) {
            state_.live.connected = connected;
            controller_->markLayoutDirty();
            redraw();
        }
        return 0;
    }
    case WM_GETOBJECT: {
        LRESULT uiaResult = 0;
        if (uiaHost_.handleGetObject(hwnd_, wParam, lParam, uiaResult)) {
            return uiaResult;
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd_, &ps);
        redraw();
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd_, 1);
        uiaHost_.disconnect();
        stopRefreshWorker();
        stopMutationWorker();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
}

LRESULT CALLBACK WinApp::wndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    WinApp* app = reinterpret_cast<WinApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<WinApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        app->hwnd_ = hwnd;
    }
    if (app) return app->handleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace dotisle::cc

#endif // _WIN32
