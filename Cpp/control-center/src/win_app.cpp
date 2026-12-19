#ifdef _WIN32

#include "cc/win_app.h"
#include "cc/appearance_model.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

namespace dotisle::cc {

namespace {

constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaSystemBackdropType = 38;
constexpr DWORD kDwmwcpRound = 2;
constexpr DWORD kDwmsbtMainWindow = 2; // Windows 11 Mica

} // namespace

WinApp::WinApp()
    : controller_(state_, ControllerCallbacks{
          .onSettingChanged = [this](std::string_view key, const JsonValue& value) {
              ipc_.updateSetting(key, value);
              if (key == "SettingsTheme") {
                  applyDwmBackdrop();
              }
          },
          .onActionCommand = [this](std::string_view command) {
              if (command == "reloadWidgets" || command == "reloadState") {
                  ipc_.fetchState(state_.live, state_.store);
                  return;
              }
              if (command == "openDataDir") {
                  const std::string& dir = state_.live.dataDirectory;
                  std::wstring target = L"Data";
                  if (!dir.empty()) {
                      const int len = MultiByteToWideChar(
                          CP_UTF8, 0, dir.data(), static_cast<int>(dir.size()), nullptr, 0);
                      if (len > 0) {
                          target.assign(static_cast<std::size_t>(len), L'\0');
                          MultiByteToWideChar(
                              CP_UTF8, 0, dir.data(), static_cast<int>(dir.size()), target.data(), len);
                      }
                  }
                  ShellExecuteW(hwnd_, L"explore", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                  return;
              }
              const auto resp = ipc_.sendCommand(command, JsonValue(nullptr));
              if (resp.success && (command == "historyMarkAllRead" || command == "hydrationRecord" ||
                                   command == "notificationRecheck" || command == "aiQuotaRefresh")) {
                  applyStateSnapshot(resp.payload, state_.live, state_.store);
              }
          },
          .onWidgetCommand = [this](std::string_view command, const JsonValue& payload) {
              const auto resp = ipc_.sendCommand(command, payload);
              if (resp.success) {
                  if (const auto* widgets = resp.payload.find("desktopWidgets"); widgets && widgets->isArray()) {
                      applyStateSnapshot(resp.payload, state_.live, state_.store);
                  }
              }
          },
          .onExtensionCommand = [this](std::string_view command, const JsonValue& payload) {
              const auto resp = ipc_.sendCommand(command, payload);
              if (resp.success) {
                  applyStateSnapshot(resp.payload, state_.live, state_.store);
              }
          },
          .onSystemCommand = [this](std::string_view command, const JsonValue& payload) {
              const auto resp = ipc_.sendCommand(command, payload);
              if (resp.success) {
                  applyStateSnapshot(resp.payload, state_.live, state_.store);
              }
          },
      }) {}

void WinApp::applyDwmBackdrop() {
    if (!hwnd_) return;
    const BOOL darkMode = (state_.themeMode == ThemeMode::Dark) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, kDwmwaUseImmersiveDarkMode, &darkMode, sizeof(darkMode));
    const DWORD corner = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
    const DWORD backdrop = kDwmsbtMainWindow;
    DwmSetWindowAttribute(hwnd_, kDwmwaSystemBackdropType, &backdrop, sizeof(backdrop));
}

void WinApp::redraw() {
    const auto& s = state_.store.settings();
    const auto theme = (s.controlCenterMonetEnabled && s.islandColorSource == "Custom")
                           ? makeThemeWithAccent(state_.themeMode,
                                                 parseHexColor(s.islandDynamicSeedColor, 0x1668E8u),
                                                 s.dynamicColorHighContrast)
                           : makeTheme(state_.themeMode);
    const auto tree = computeLayout(state_, theme);
    renderer_.render(state_, tree, theme);
}

int WinApp::run(HINSTANCE instance, int showCmd) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ipc_.fetchState(state_.live, state_.store);
    if (state_.store.settings().settingsTheme == "Dark") {
        state_.themeMode = ThemeMode::Dark;
    }

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &WinApp::wndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DotIsleNativeControlCenterWindow";
    RegisterClassExW(&wc);

    const DWORD style = WS_OVERLAPPEDWINDOW;
    RECT rc{0, 0, 1200, 780};
    AdjustWindowRectEx(&rc, style, FALSE, WS_EX_NOREDIRECTIONBITMAP);

    hwnd_ = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP,
        wc.lpszClassName,
        L"点屿 DotIsle · 控制中心",
        style,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        rc.right - rc.left,
        rc.bottom - rc.top,
        nullptr,
        nullptr,
        instance,
        this);
    if (!hwnd_) return 1;

    dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
    RECT client{};
    GetClientRect(hwnd_, &client);
    const UINT cw = static_cast<UINT>(client.right - client.left);
    const UINT ch = static_cast<UINT>(client.bottom - client.top);
    controller_.setViewport(static_cast<float>(cw) * 96.0f / dpi_, static_cast<float>(ch) * 96.0f / dpi_);

    applyDwmBackdrop();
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
                controller_.setViewport(static_cast<float>(w) * dipScale, static_cast<float>(h) * dipScale);
                renderer_.resize(w, h, dpi_);
                redraw();
            }
            return 0;
        }
        case WM_DPICHANGED: {
            dpi_ = static_cast<float>(HIWORD(wParam));
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_MOUSEMOVE: {
            const float x = static_cast<float>(GET_X_LPARAM(lParam)) * dipScale;
            const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * dipScale;
            if (controller_.onPointerMove(x, y)) redraw();
            return 0;
        }
        case WM_LBUTTONDOWN: {
            SetCapture(hwnd_);
            const float x = static_cast<float>(GET_X_LPARAM(lParam)) * dipScale;
            const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * dipScale;
            if (controller_.onPointerDown(x, y)) redraw();
            return 0;
        }
        case WM_LBUTTONUP: {
            ReleaseCapture();
            const float x = static_cast<float>(GET_X_LPARAM(lParam)) * dipScale;
            const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * dipScale;
            if (controller_.onPointerUp(x, y)) redraw();
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const float delta = -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) * 0.4f;
            if (controller_.onWheel(delta)) redraw();
            return 0;
        }
        case WM_KEYDOWN: {
            if (!state_.recordingHotkeyKey.empty()) {
                if (wParam == VK_ESCAPE) {
                    if (controller_.onKeyDown(KeyCode::Escape)) redraw();
                    return 0;
                }
                if (wParam != VK_CONTROL && wParam != VK_SHIFT && wParam != VK_MENU &&
                    wParam != VK_LWIN && wParam != VK_RWIN) {
                    std::string combo;
                    auto appendMod = [&](const char* mod) {
                        if (!combo.empty()) combo += "+";
                        combo += mod;
                    };
                    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) appendMod("Ctrl");
                    if ((GetKeyState(VK_MENU) & 0x8000) != 0) appendMod("Alt");
                    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) appendMod("Shift");
                    if ((GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0) {
                        appendMod("Win");
                    }
                    std::string keyName;
                    if (wParam >= 'A' && wParam <= 'Z') {
                        keyName.push_back(static_cast<char>(wParam));
                    } else if (wParam >= '0' && wParam <= '9') {
                        keyName.push_back(static_cast<char>(wParam));
                    } else if (wParam >= VK_F1 && wParam <= VK_F24) {
                        keyName = "F" + std::to_string(static_cast<int>(wParam - VK_F1 + 1));
                    } else if (wParam == VK_SPACE) {
                        keyName = "Space";
                    } else if (wParam == VK_TAB) {
                        keyName = "Tab";
                    }
                    if (!keyName.empty()) {
                        if (!combo.empty()) combo += "+";
                        combo += keyName;
                        if (controller_.onHotkeyCaptured(combo)) redraw();
                        return 0;
                    }
                }
            }
            bool handled = false;
            switch (wParam) {
                case VK_TAB: handled = controller_.onKeyDown(KeyCode::Tab); break;
                case VK_UP: handled = controller_.onKeyDown(KeyCode::Up); break;
                case VK_DOWN: handled = controller_.onKeyDown(KeyCode::Down); break;
                case VK_LEFT: handled = controller_.onKeyDown(KeyCode::Left); break;
                case VK_RIGHT: handled = controller_.onKeyDown(KeyCode::Right); break;
                case VK_RETURN: handled = controller_.onKeyDown(KeyCode::Enter); break;
                case VK_SPACE: handled = controller_.onKeyDown(KeyCode::Space); break;
                case VK_PRIOR: handled = controller_.onKeyDown(KeyCode::PageUp); break;
                case VK_NEXT: handled = controller_.onKeyDown(KeyCode::PageDown); break;
                case VK_ESCAPE: handled = controller_.onKeyDown(KeyCode::Escape); break;
                default: break;
            }
            if (handled) redraw();
            return 0;
        }
        case WM_TIMER:
            if (wParam == 1) {
                ipc_.fetchState(state_.live, state_.store);
                redraw();
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            redraw();
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_DESTROY:
            KillTimer(hwnd_, 1);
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
