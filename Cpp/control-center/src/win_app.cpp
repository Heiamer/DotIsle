#include "center/app_controller.h"
#include "d2d_renderer.h"
#include "win_ipc_client.h"
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace {

using namespace dotisle::center;

constexpr UINT_PTR kAnimTimerId = 1;
constexpr UINT kAnimIntervalMs = 16;

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring getEnvWide(const wchar_t* key) {
    const DWORD len = GetEnvironmentVariableW(key, nullptr, 0);
    if (len == 0) return {};
    std::wstring val(len, L'\0');
    const DWORD copied = GetEnvironmentVariableW(key, val.data(), len);
    val.resize(copied);
    return val;
}

std::filesystem::path resolveDataDir(const std::wstring& cliDataDir) {
    if (!cliDataDir.empty()) return std::filesystem::path(cliDataDir);
    if (auto env = getEnvWide(L"LYRICISLAND_NATIVE_DATA"); !env.empty()) {
        return std::filesystem::path(env);
    }
    wchar_t exePath[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
    if (len > 0 && len < ARRAYSIZE(exePath)) {
        const auto base = std::filesystem::path(exePath).parent_path();
        if (std::filesystem::exists(base / L"Portable.json")) {
            return base / L"Data";
        }
    }
    if (auto appData = getEnvWide(L"APPDATA"); !appData.empty()) {
        return std::filesystem::path(appData) / L"DotIsle" / L"V3";
    }
    return std::filesystem::temp_directory_path() / L"DotIsle";
}

bool detectSystemDarkMode() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    return (st == ERROR_SUCCESS) ? (value == 0) : false;
}

void applyDwmWindowAttributes(HWND hwnd, bool dark) {
    const BOOL darkMode = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &darkMode, sizeof(darkMode));
    const DWORD cornerPref = 2 /* DWMWCP_ROUND */;
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &cornerPref, sizeof(cornerPref));
}

KeyCode mapVirtualKey(WPARAM vk) noexcept {
    switch (vk) {
    case VK_TAB: return KeyCode::Tab;
    case VK_RETURN: return KeyCode::Enter;
    case VK_SPACE: return KeyCode::Space;
    case VK_LEFT: return KeyCode::Left;
    case VK_RIGHT: return KeyCode::Right;
    case VK_UP: return KeyCode::Up;
    case VK_DOWN: return KeyCode::Down;
    case VK_ESCAPE: return KeyCode::Escape;
    default: return KeyCode::Unknown;
    }
}

struct WindowHost {
    HWND hwnd = nullptr;
    float dpi = 96.f;
    UINT widthPx = 1080;
    UINT heightPx = 720;
    bool animTimerRunning = false;
    bool trackingMouse = false;
    ULONGLONG lastTickMs = 0;

    AppController controller;
    D2DRenderer renderer;
    std::unique_ptr<WinIpcClient> ipc;

    float toDip(int px) const noexcept { return static_cast<float>(px) * 96.f / dpi; }

    void ensureAnimTimer() {
        if (!animTimerRunning && hwnd) {
            lastTickMs = GetTickCount64();
            SetTimer(hwnd, kAnimTimerId, kAnimIntervalMs, nullptr);
            animTimerRunning = true;
        }
    }

    void stopAnimTimer() {
        if (animTimerRunning && hwnd) {
            KillTimer(hwnd, kAnimTimerId);
            animTimerRunning = false;
        }
    }

    void relayoutAndPaint() {
        controller.rebuildAndLayout(toDip(static_cast<int>(widthPx)), toDip(static_cast<int>(heightPx)));
        applyDwmWindowAttributes(hwnd, controller.isDarkActive());
        renderer.render(controller.uiTree(), controller.theme());
    }

    void paint() {
        renderer.render(controller.uiTree(), controller.theme());
    }
};

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* host = reinterpret_cast<WindowHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        host = static_cast<WindowHost*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(host));
        host->hwnd = hwnd;
        return TRUE;
    }

    if (!host) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_SIZE: {
        const UINT w = LOWORD(lParam);
        const UINT h = HIWORD(lParam);
        if (w > 0 && h > 0) {
            host->widthPx = w;
            host->heightPx = h;
            host->renderer.resize(w, h, host->dpi);
            host->relayoutAndPaint();
        }
        return 0;
    }

    case WM_DPICHANGED: {
        host->dpi = static_cast<float>(HIWORD(wParam));
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(
            hwnd,
            nullptr,
            suggested->left,
            suggested->top,
            suggested->right - suggested->left,
            suggested->bottom - suggested->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        host->renderer.resize(host->widthPx, host->heightPx, host->dpi);
        host->relayoutAndPaint();
        return 0;
    }

    case WM_PAINT: {
        ValidateRect(hwnd, nullptr);
        host->paint();
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!host->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            host->trackingMouse = true;
        }
        const float x = host->toDip(GET_X_LPARAM(lParam));
        const float y = host->toDip(GET_Y_LPARAM(lParam));
        if (host->controller.uiTree().onPointerMove(x, y)) {
            host->ensureAnimTimer();
            host->paint();
        }
        return 0;
    }

    case WM_MOUSELEAVE: {
        host->trackingMouse = false;
        if (host->controller.uiTree().onPointerLeave()) {
            host->ensureAnimTimer();
            host->paint();
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        SetCapture(hwnd);
        const float x = host->toDip(GET_X_LPARAM(lParam));
        const float y = host->toDip(GET_Y_LPARAM(lParam));
        if (host->controller.uiTree().onPointerDown(x, y)) {
            host->ensureAnimTimer();
            host->paint();
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (GetCapture() == hwnd) ReleaseCapture();
        const float x = host->toDip(GET_X_LPARAM(lParam));
        const float y = host->toDip(GET_Y_LPARAM(lParam));
        if (host->controller.uiTree().onPointerUp(x, y)) {
            applyDwmWindowAttributes(hwnd, host->controller.isDarkActive());
            host->ensureAnimTimer();
            host->paint();
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / 120.f * 56.f;
        if (host->controller.uiTree().onWheel(host->toDip(pt.x), host->toDip(pt.y), delta)) {
            host->ensureAnimTimer();
            host->paint();
        }
        return 0;
    }

    case WM_KEYDOWN: {
        const KeyCode code = mapVirtualKey(wParam);
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (code != KeyCode::Unknown && host->controller.uiTree().onKeyDown(code, shift)) {
            applyDwmWindowAttributes(hwnd, host->controller.isDarkActive());
            host->ensureAnimTimer();
            host->paint();
            return 0;
        }
        break;
    }

    case WM_TIMER: {
        if (wParam == kAnimTimerId) {
            const ULONGLONG now = GetTickCount64();
            const float dt = static_cast<float>(now - host->lastTickMs) * 0.001f;
            host->lastTickMs = now;
            if (host->controller.uiTree().tickAnimations(dt, host->controller.theme())) {
                host->paint();
            } else {
                host->stopAnimTimer();
            }
            return 0;
        }
        break;
    }

    case WM_SETTINGCHANGE: {
        host->controller.setSystemDark(detectSystemDarkMode());
        host->relayoutAndPaint();
        return 0;
    }

    case kWmSnapshotReady: {
        if (host->ipc) {
            host->controller.applySnapshot(host->ipc->latestSnapshot());
            applyDwmWindowAttributes(hwnd, host->controller.isDarkActive());
            host->paint();
        }
        return 0;
    }

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        const float scale = host->dpi / 96.f;
        mmi->ptMinTrackSize.x = static_cast<LONG>(760.f * scale);
        mmi->ptMinTrackSize.y = static_cast<LONG>(520.f * scale);
        return 0;
    }

    case WM_DESTROY: {
        host->stopAnimTimer();
        if (host->ipc) host->ipc->stop();
        PostQuitMessage(0);
        return 0;
    }
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCmd) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    std::wstring cliDataDir;
    std::string cliPipe = wideToUtf8(getEnvWide(L"LYRICISLAND_TEST_PIPE"));
    std::string cliTheme;
    std::string cliPage;
    bool warmStart = false;
    bool selfTest = false;

    int argc = 0;
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> argv(CommandLineToArgvW(GetCommandLineW(), &argc), LocalFree);
    for (int i = 1; argv && i < argc; ++i) {
        const std::wstring_view arg(argv.get()[i]);
        if (arg == L"--data-dir" && i + 1 < argc) {
            cliDataDir = argv.get()[++i];
        } else if (arg == L"--pipe" && i + 1 < argc) {
            cliPipe = wideToUtf8(argv.get()[++i]);
        } else if (arg == L"--theme" && i + 1 < argc) {
            cliTheme = wideToUtf8(argv.get()[++i]);
        } else if (arg == L"--page" && i + 1 < argc) {
            cliPage = wideToUtf8(argv.get()[++i]);
        } else if (arg == L"--warm") {
            warmStart = true;
        } else if (arg == L"--self-test") {
            selfTest = true;
        }
    }

    if (selfTest) {
        AppController probe;
        probe.setDataDirectory(resolveDataDir(cliDataDir));
        probe.rebuildAndLayout(1080.f, 720.f);
        return probe.uiTree().root ? 0 : 1;
    }

    WindowHost host;
    host.controller.setSystemDark(detectSystemDarkMode());
    host.controller.setDataDirectory(resolveDataDir(cliDataDir));
    if (!cliTheme.empty()) {
        host.controller.setThemeMode(parseThemeMode(cliTheme));
    }
    if (!cliPage.empty()) {
        host.controller.navigate(parseNavPage(cliPage));
    }

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DotIsle.Center.Native.Window";
    RegisterClassExW(&wc);

    const HWND hwnd = CreateWindowExW(
        WS_EX_NOREDIRECTIONBITMAP,
        wc.lpszClassName,
        L"点屿 · DotIsle 控制中心 (C++23)",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        static_cast<int>(host.widthPx),
        static_cast<int>(host.heightPx),
        nullptr,
        nullptr,
        instance,
        &host);
    if (!hwnd) return 1;

    host.dpi = static_cast<float>(GetDpiForWindow(hwnd));
    RECT rc{};
    GetClientRect(hwnd, &rc);
    host.widthPx = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    host.heightPx = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));

    if (!host.renderer.initialize(hwnd, host.widthPx, host.heightPx, host.dpi)) {
        DestroyWindow(hwnd);
        return 1;
    }

    host.ipc = std::make_unique<WinIpcClient>(cliPipe, hwnd);
    host.controller.setCommandSink(CommandSink{
        .sendCommand = [&host](std::string_view command, const json::Value& value) {
            if (host.ipc) host.ipc->enqueueCommand(std::string(command), value);
        },
        .requestRefresh = [&host]() {
            if (host.ipc) host.ipc->requestImmediateRefresh();
        },
    });
    host.ipc->start();

    host.relayoutAndPaint();
    if (!warmStart) {
        ShowWindow(hwnd, showCmd);
        UpdateWindow(hwnd);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
