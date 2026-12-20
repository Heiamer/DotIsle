#ifdef _WIN32

#include "cc/win_app.h"
#include "cc/appearance_model.h"
#include "cc/i18n.h"
#include "cc/uia_tree.h"
#include "utf8_util.h"

#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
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

std::string wideToUtf8Arg(std::wstring_view ws) {
    return island::wideToUtf8(ws);
}

ControlCenterLaunchOptions readCliLaunchOptions() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return {};
    std::vector<std::string> args;
    if (argc > 1) {
        args.reserve(static_cast<std::size_t>(argc - 1));
        for (int i = 1; i < argc; ++i) {
            args.push_back(wideToUtf8Arg(argv[i]));
        }
    }
    LocalFree(argv);
    return parseControlCenterArgs(args);
}

std::filesystem::path currentExeDir() {
    wchar_t exePath[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
    if (len == 0 || len >= ARRAYSIZE(exePath)) return {};
    return std::filesystem::path(std::wstring_view(exePath, len)).parent_path();
}

bool detectSystemHighContrast() {
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)) {
        return (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    }
    return false;
}

float detectSystemTextScaleFactor() {
    DWORD pct = 100;
    DWORD size = sizeof(pct);
    const LSTATUS st = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", L"TextScaleFactor",
                                    RRF_RT_REG_DWORD, nullptr, &pct, &size);
    if (st != ERROR_SUCCESS || pct < 100) {
        return 1.0f;
    }
    return std::clamp(static_cast<float>(pct) / 100.0f, 1.0f, 2.0f);
}

std::string readClipboardUtf8(HWND hwnd) {
    if (!OpenClipboard(hwnd)) return {};
    std::string out;
    if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* wText = static_cast<const wchar_t*>(GlobalLock(hData))) {
            out = wideToUtf8Arg(wText);
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return out;
}

bool writeClipboardUtf8(HWND hwnd, std::string_view utf8) {
    const std::wstring wide = island::utf8ToWide(utf8);
    if (!OpenClipboard(hwnd)) return false;
    if (!EmptyClipboard()) {
        CloseClipboard();
        return false;
    }
    const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) {
        CloseClipboard();
        return false;
    }
    void* dst = GlobalLock(hMem);
    if (!dst) {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    std::memcpy(dst, wide.c_str(), bytes);
    GlobalUnlock(hMem);
    if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

std::wstring utf8ToWideTitle(std::string_view utf8) {
    return island::utf8ToWide(utf8);
}

} // namespace

WinApp::WinApp() {
    const auto exeDir = currentExeDir();
    const auto launchOpts = readCliLaunchOptions();
    warmStart_ = launchOpts.warm;
    initialPage_ = launchOpts.initialPage;
    const auto dataDir = resolveDataDirectory(exeDir, launchOpts.dataDir, readEnvPath(L"LYRICISLAND_NATIVE_DATA"),
                                              readEnvPath(L"APPDATA"));

    PlatformOps ops = makeNativePlatformOps(exeDir, nullptr);
    ops.openDirectory = [this](const std::filesystem::path& dir) {
        PlatformOps liveOps = makeNativePlatformOps(currentExeDir(), hwnd_);
        return liveOps.openDirectory ? liveOps.openDirectory(dir) : false;
    };
    ops.openUrl = [this](std::string_view url) {
        PlatformOps liveOps = makeNativePlatformOps(currentExeDir(), hwnd_);
        return liveOps.openUrl ? liveOps.openUrl(url) : false;
    };
    ops.pickBackupSavePath = [this](const std::filesystem::path& defaultDir,
                                    const std::string& suggestedFilename) -> std::optional<std::filesystem::path> {
        PlatformOps liveOps = makeNativePlatformOps(currentExeDir(), hwnd_);
        if (!liveOps.pickBackupSavePath) return std::nullopt;
        return liveOps.pickBackupSavePath(defaultDir, suggestedFilename);
    };
    ops.pickBackupOpenPath = [this](const std::filesystem::path& defaultDir) -> std::optional<std::filesystem::path> {
        PlatformOps liveOps = makeNativePlatformOps(currentExeDir(), hwnd_);
        if (!liveOps.pickBackupOpenPath) return std::nullopt;
        return liveOps.pickBackupOpenPath(defaultDir);
    };
    ops.showWindow = [this]() { showAndActivateWindow(); };
    ops.onThemeChanged = [this]() { applyDwmBackdrop(); };
    ops.onLanguageChanged = [this]() { updateWindowTitle(); };

    bridge_ = std::make_unique<RuntimeBridge>(
        state_, [this](std::string_view command, const JsonValue& value) { return ipc_.sendCommand(command, value); },
        dataDir, std::move(ops));

    AsyncBridgeConfig workerCfg{};
    workerCfg.debounceDelay = std::chrono::milliseconds{100};
    workerCfg.pollInterval = std::chrono::milliseconds{1500};
    workerCfg.minOfflineBackoff = std::chrono::milliseconds{1500};
    workerCfg.maxOfflineBackoff = std::chrono::milliseconds{12000};
    workerCfg.autoStartPoll = false;

    AsyncBridgeCallbacks workerCbs{};
    workerCbs.onStateReady = [this]() {
        HWND target = atomicHwnd_.load(std::memory_order_acquire);
        if (target && IsWindow(target)) {
            PostMessageW(target, kMsgStateReady, 0, 0);
        }
    };
    workerCbs.onMutationStatus = [this]() {
        HWND target = atomicHwnd_.load(std::memory_order_acquire);
        if (target && IsWindow(target)) {
            PostMessageW(target, kMsgMutationStatus, 0, 0);
        }
    };
    workerCbs.onCommandResult = [this]() {
        HWND target = atomicHwnd_.load(std::memory_order_acquire);
        if (target && IsWindow(target)) {
            PostMessageW(target, kMsgCommandResult, 0, 0);
        }
    };

    IpcClient bgIpc{};
    asyncWorker_ = std::make_unique<AsyncBridgeWorker>(
        [bgIpc = std::move(bgIpc)](std::string_view command, const JsonValue& value) {
            const int waitMs = (command == "state") ? 150 : 200;
            return bgIpc.sendCommandWithOptions(command, value, 2, waitMs);
        },
        std::move(workerCbs), workerCfg);

    bridge_->setAsyncWorker(asyncWorker_.get());
    controller_ = std::make_unique<Controller>(state_, bridge_->makeCallbacks());
    controller_->setTextCaretHitTest([this](const LayoutItem& item, float clickX, float textScaleFactor) {
        return renderer_.hitTestTextInputCaret(item, clickX, textScaleFactor);
    });
}

WinApp::~WinApp() {
    atomicHwnd_.store(nullptr, std::memory_order_release);
    if (bridge_) {
        bridge_->setAsyncWorker(nullptr);
    }
    if (asyncWorker_) {
        asyncWorker_->stop();
    }
    if (singleInstanceMutex_) {
        CloseHandle(singleInstanceMutex_);
        singleInstanceMutex_ = nullptr;
    }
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

void WinApp::updateWindowTitle() {
    if (!hwnd_) return;
    const std::string loc = i18n::resolveLocale(state_.store.settings().language);
    const std::string title = i18n::trFor(loc, "cc.window.title", "点屿 DotIsle · 控制中心");
    const std::wstring wTitle = utf8ToWideTitle(title);
    if (!wTitle.empty()) {
        SetWindowTextW(hwnd_, wTitle.c_str());
    }
}

void WinApp::showAndActivateWindow() {
    if (!hwnd_) return;
    warmStart_ = false;
    if (IsIconic(hwnd_)) {
        ShowWindow(hwnd_, SW_RESTORE);
    } else {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
    }
    BringWindowToTop(hwnd_);
    SetForegroundWindow(hwnd_);
    UpdateWindow(hwnd_);
    if (controller_) {
        controller_->markLayoutDirty();
    }
    redraw();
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
        if (state_.focusedId != item->id || !state_.focusVisible) {
            state_.focusedId = item->id;
            state_.focusVisible = true;
            syncCaretBlink(true);
            redraw();
        }
        return true;
    };
    uiaHost_.setCallbacks(std::move(cbs));
}

void WinApp::syncAccessibility(bool force) {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    if (!shouldSyncUiaSnapshot(force, uiaHost_.hasActiveClient())) return;
    const auto& tree = controller_->cachedLayout();
    const auto snapshot = buildUiaTreeSnapshot(tree, state_);
    uiaHost_.syncSnapshot(snapshot, dpi_);
}

bool WinApp::syncSystemAccessibility() {
    if (!controller_) return false;
    const bool hcChanged = controller_->setHighContrast(detectSystemHighContrast());
    const bool scaleChanged = controller_->setTextScaleFactor(detectSystemTextScaleFactor());
    return hcChanged || scaleChanged;
}

UINT WinApp::queryRefreshIntervalMs() const {
    DWM_TIMING_INFO timing{};
    timing.cbSize = sizeof(timing);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.rateRefresh.uiDenominator > 0 &&
        timing.rateRefresh.uiNumerator > 0) {
        const double hz =
            static_cast<double>(timing.rateRefresh.uiNumerator) / static_cast<double>(timing.rateRefresh.uiDenominator);
        if (hz >= 30.0 && hz <= 480.0) {
            const double targetHz = std::clamp(hz, 60.0, 120.0);
            return static_cast<UINT>(std::clamp(static_cast<int>(std::lround(1000.0 / targetHz)), 8, 16));
        }
    }
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 30 &&
        dm.dmDisplayFrequency <= 480) {
        const double targetHz = std::clamp(static_cast<double>(dm.dmDisplayFrequency), 60.0, 120.0);
        return static_cast<UINT>(std::clamp(static_cast<int>(std::lround(1000.0 / targetHz)), 8, 16));
    }
    return 16;
}

void WinApp::syncAnimationLoop() {
    if (!hwnd_ || !IsWindow(hwnd_) || !controller_) return;
    const bool needAnim = controller_->hasActiveAnimations();
    if (needAnim && !animTimerActive_) {
        animIntervalMs_ = queryRefreshIntervalMs();
        lastAnimTick_ = std::chrono::steady_clock::now();
        SetTimer(hwnd_, kAnimTimerId, animIntervalMs_, nullptr);
        animTimerActive_ = true;
    } else if (!needAnim && animTimerActive_) {
        KillTimer(hwnd_, kAnimTimerId);
        animTimerActive_ = false;
    }
}

void WinApp::syncCaretBlink(bool resetVisible) {
    if (!hwnd_ || !IsWindow(hwnd_) || !controller_) return;
    const bool activeText = controller_->isTextInputFocused() && (GetFocus() == hwnd_);
    if (!activeText) {
        if (caretTimerActive_) {
            KillTimer(hwnd_, kCaretTimerId);
            caretTimerActive_ = false;
        }
        state_.caretVisible = true;
        return;
    }
    if (resetVisible) {
        state_.caretVisible = true;
    }
    const UINT blinkMs = GetCaretBlinkTime();
    if (blinkMs == INFINITE || blinkMs == 0) {
        if (caretTimerActive_) {
            KillTimer(hwnd_, kCaretTimerId);
            caretTimerActive_ = false;
        }
        state_.caretVisible = true;
        return;
    }
    if (resetVisible || !caretTimerActive_) {
        SetTimer(hwnd_, kCaretTimerId, std::clamp(blinkMs, 100u, 2000u), nullptr);
        caretTimerActive_ = true;
    }
}

void WinApp::redrawFrame(bool syncUia) {
    if (!rendererReady_) return;
    const auto& tree = controller_->cachedLayout();
    const auto& theme = controller_->cachedTheme();
    renderer_.render(state_, tree, theme, &controller_->motionEngine());
    if (syncUia) {
        syncAccessibility();
    }
}

void WinApp::redraw() {
    redrawFrame(true);
    syncAnimationLoop();
}

int WinApp::run(HINSTANCE instance, int showCmd) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Per-pipe single-instance guard: if a warm or visible instance is already running for this pipe,
    // wake and focus it on non-warm launches instead of spawning a duplicate process.
    const std::wstring mutexName = L"Local\\DotIsle.ControlCenter.Native." + island::utf8ToWide(ipc_.pipeName());
    singleInstanceMutex_ = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    if (singleInstanceMutex_ && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (warmStart_) {
            return 0;
        }
        HWND existing = FindWindowW(L"DotIsleNativeControlCenterWindow", nullptr);
        if (existing && IsWindow(existing)) {
            DWORD existingPid = 0;
            GetWindowThreadProcessId(existing, &existingPid);
            if (existingPid != 0) {
                AllowSetForegroundWindow(existingPid);
            }
            PostMessageW(existing, kMsgWakePoll, 0, 0);
            return 0;
        }
    }

    // Load local settings.json without blocking startup on synchronous Named Pipe IPC.
    bridge_->bootstrap(false, initialPage_);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &WinApp::wndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DotIsleNativeControlCenterWindow";
    RegisterClassExW(&wc);

    const DWORD style = WS_OVERLAPPEDWINDOW;
    const UINT initialDpi = std::max<UINT>(96u, GetDpiForSystem());
    int workW = 0;
    int workH = 0;
    if (HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY)) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            workW = mi.rcWork.right - mi.rcWork.left;
            workH = mi.rcWork.bottom - mi.rcWork.top;
        }
    }
    const InitialWindowSizePx clientSize =
        computeInitialWindowClientSizePx(static_cast<float>(initialDpi), workW, workH);
    RECT rc{0, 0, clientSize.width, clientSize.height};
    AdjustWindowRectExForDpi(&rc, style, FALSE, WS_EX_NOREDIRECTIONBITMAP, initialDpi);

    hwnd_ =
        CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"点屿 DotIsle · 控制中心", style, CW_USEDEFAULT,
                        CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, instance, this);
    if (!hwnd_) return 1;

    dpi_ = static_cast<float>(GetDpiForWindow(hwnd_));
    RECT client{};
    GetClientRect(hwnd_, &client);
    const UINT cw = static_cast<UINT>(std::max<LONG>(1, client.right - client.left));
    const UINT ch = static_cast<UINT>(std::max<LONG>(1, client.bottom - client.top));
    controller_->setViewport(static_cast<float>(cw) * 96.0f / dpi_, static_cast<float>(ch) * 96.0f / dpi_);
    syncSystemAccessibility();

    applyDwmBackdrop();
    updateWindowTitle();
    uiaHost_.attach(hwnd_);
    wireAccessibilityCallbacks();
    if (!renderer_.initialize(hwnd_, cw, ch, dpi_)) return 2;
    rendererReady_ = true;

    if (!warmStart_) {
        ShowWindow(hwnd_, showCmd);
        UpdateWindow(hwnd_);
        redraw();
    }

    if (asyncWorker_) {
        asyncWorker_->requestPoll(true);
    }
    SetTimer(hwnd_, kPollTimerId, 1500, nullptr);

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
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        if (mmi) {
            const float curDpi = (hwnd_ && IsWindow(hwnd_)) ? static_cast<float>(GetDpiForWindow(hwnd_)) : dpi_;
            const float effectiveDpi = std::max(96.0f, curDpi);
            const float scale = effectiveDpi / 96.0f;
            RECT rc{0, 0, static_cast<LONG>(std::lround(680.0f * scale)),
                    static_cast<LONG>(std::lround(500.0f * scale))};
            const DWORD style = (hwnd_ && IsWindow(hwnd_)) ? static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE))
                                                           : WS_OVERLAPPEDWINDOW;
            const DWORD exStyle = (hwnd_ && IsWindow(hwnd_)) ? static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE))
                                                             : WS_EX_NOREDIRECTIONBITMAP;
            AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, static_cast<UINT>(std::lround(effectiveDpi)));
            mmi->ptMinTrackSize.x = rc.right - rc.left;
            mmi->ptMinTrackSize.y = rc.bottom - rc.top;
        }
        return 0;
    }
    case WM_SETCURSOR: {
        if (LOWORD(lParam) == HTCLIENT && controller_) {
            POINT pt{};
            if (GetCursorPos(&pt) && ScreenToClient(hwnd_, &pt)) {
                const float x = static_cast<float>(pt.x) * dipScale;
                const float y = static_cast<float>(pt.y) * dipScale;
                const CursorKind kind = controller_->cursorKindAt(x, y);
                LPCWSTR cursorId = IDC_ARROW;
                if (kind == CursorKind::IBeam) {
                    cursorId = IDC_IBEAM;
                } else if (kind == CursorKind::Hand) {
                    cursorId = IDC_HAND;
                }
                SetCursor(LoadCursorW(nullptr, cursorId));
                return TRUE;
            }
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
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
        if (!trackingMouseLeave_) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd_;
            if (TrackMouseEvent(&tme)) {
                trackingMouseLeave_ = true;
            }
        }
        const float x = static_cast<float>(GET_X_LPARAM(lParam)) * dipScale;
        const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * dipScale;
        if (controller_->onPointerMove(x, y)) redraw();
        return 0;
    }
    case WM_MOUSELEAVE: {
        trackingMouseLeave_ = false;
        if (state_.draggingSliderId.empty() && !state_.draggingScrollbar && controller_->onPointerLeave()) {
            redraw();
        }
        return 0;
    }
    case WM_CAPTURECHANGED: {
        if (reinterpret_cast<HWND>(lParam) != hwnd_) {
            const bool wasDraggingSlider = !state_.draggingSliderId.empty();
            if ((!state_.pressedId.empty() || wasDraggingSlider || state_.draggingScrollbar) &&
                controller_->onPointerLeave()) {
                redraw();
            }
            if (wasDraggingSlider && asyncWorker_) {
                asyncWorker_->flushAsync();
            }
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd_);
        SetCapture(hwnd_);
        const float x = static_cast<float>(GET_X_LPARAM(lParam)) * dipScale;
        const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * dipScale;
        const bool changed = controller_->onPointerDown(x, y);
        syncCaretBlink(true);
        if (changed) redraw();
        return 0;
    }
    case WM_LBUTTONUP: {
        ReleaseCapture();
        const float x = static_cast<float>(GET_X_LPARAM(lParam)) * dipScale;
        const float y = static_cast<float>(GET_Y_LPARAM(lParam)) * dipScale;
        const bool wasDraggingSlider = !state_.draggingSliderId.empty();
        const bool changed = controller_->onPointerUp(x, y);
        syncCaretBlink(true);
        if (changed) redraw();
        if (wasDraggingSlider && asyncWorker_) {
            asyncWorker_->flushAsync();
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const float delta = -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) * 0.4f;
        if (controller_->onWheel(delta)) redraw();
        return 0;
    }
    case WM_CHAR: {
        if (!state_.recordingHotkeyKey.empty()) {
            charDecoder_.reset();
            return 0;
        }
        const auto codeUnit = static_cast<std::uint16_t>(wParam);
        const std::string utf8 = charDecoder_.feedCodeUnit(codeUnit);
        if (!utf8.empty() && controller_->onTextInput(utf8)) {
            syncCaretBlink(true);
            redraw();
        }
        return 0;
    }
    case WM_IME_STARTCOMPOSITION: {
        if (controller_ && controller_->isTextInputFocused()) {
            if (const auto caretDip = renderer_.activeCaretRect(state_, controller_->cachedLayout())) {
                const float pxScale = std::max(96.0f, dpi_) / 96.0f;
                const LONG px = static_cast<LONG>(std::lround(caretDip->x * pxScale));
                const LONG py = static_cast<LONG>(std::lround(caretDip->y * pxScale));
                const LONG ph = static_cast<LONG>(std::lround(caretDip->h * pxScale));
                if (HIMC himc = ImmGetContext(hwnd_)) {
                    COMPOSITIONFORM cf{};
                    cf.dwStyle = CFS_POINT;
                    cf.ptCurrentPos = POINT{px, py};
                    ImmSetCompositionWindow(himc, &cf);

                    CANDIDATEFORM cand{};
                    cand.dwIndex = 0;
                    cand.dwStyle = CFS_EXCLUDE;
                    cand.ptCurrentPos = POINT{px, py + ph};
                    cand.rcArea = RECT{px, py, px + 2, py + ph};
                    ImmSetCandidateWindow(himc, &cand);

                    ImmReleaseContext(hwnd_, himc);
                }
            }
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
    case WM_SETFOCUS: {
        syncCaretBlink(true);
        if (controller_ && controller_->isTextInputFocused()) {
            redrawFrame(false);
        }
        return 0;
    }
    case WM_KILLFOCUS: {
        syncCaretBlink(false);
        if (controller_ && controller_->isTextInputFocused()) {
            redrawFrame(false);
        }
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
        const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;
        const bool textFocused = controller_->isTextInputFocused();
        if (ctrlDown && !altDown && wParam == 'K') {
            handled = controller_->onKeyDown(KeyCode::SearchFocus);
        } else if (textFocused && ctrlDown && !altDown && wParam == 'A') {
            handled = controller_->onKeyDown(KeyCode::SelectAll);
        } else if (textFocused && ctrlDown && !altDown && wParam == 'C') {
            const std::string copied = controller_->copyFocusedTextInput();
            if (!copied.empty()) {
                writeClipboardUtf8(hwnd_, copied);
                handled = true;
            }
        } else if (textFocused && ctrlDown && !altDown && wParam == 'X') {
            const std::string cut = controller_->cutFocusedTextInput();
            if (!cut.empty()) {
                writeClipboardUtf8(hwnd_, cut);
                handled = true;
            }
        } else if (textFocused && ctrlDown && !altDown && wParam == 'V') {
            const std::string pasted = readClipboardUtf8(hwnd_);
            if (!pasted.empty()) {
                handled = controller_->onTextInput(pasted);
            }
        } else {
            switch (wParam) {
            case VK_TAB: {
                const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                handled = controller_->onKeyDown(KeyCode::Tab, shiftDown);
                break;
            }
            case VK_BACK:
                handled = controller_->onKeyDown(KeyCode::Backspace);
                break;
            case VK_DELETE:
                handled = controller_->onKeyDown(KeyCode::Delete);
                break;
            case VK_HOME:
                handled = controller_->onKeyDown(KeyCode::Home);
                break;
            case VK_END:
                handled = controller_->onKeyDown(KeyCode::End);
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
                if (!textFocused) {
                    handled = controller_->onKeyDown(KeyCode::Space);
                }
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
        }
        if (handled) {
            syncCaretBlink(true);
            redraw();
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == kPollTimerId && asyncWorker_) {
            asyncWorker_->requestPoll(false);
        } else if (wParam == kAnimTimerId && controller_) {
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::clamp(std::chrono::duration<float>(now - lastAnimTick_).count(), 0.001f, 0.05f);
            lastAnimTick_ = now;
            (void)controller_->tickAnimations(dt);
            redrawFrame(false);
            syncAnimationLoop();
        } else if (wParam == kCaretTimerId && controller_) {
            if (controller_->isTextInputFocused() && GetFocus() == hwnd_) {
                state_.caretVisible = !state_.caretVisible;
                redrawFrame(false);
            } else {
                syncCaretBlink(false);
            }
        }
        return 0;
    case kMsgStateReady: {
        if (asyncWorker_) {
            if (auto resp = asyncWorker_->takeLatestStateResponse()) {
                bool changed = false;
                bridge_->applyPolledResponse(*resp, &changed);
                if (changed) {
                    controller_->markLayoutDirty();
                    redraw();
                }
            }
        }
        return 0;
    }
    case kMsgMutationStatus: {
        if (asyncWorker_) {
            if (auto status = asyncWorker_->takeLatestMutationStatus()) {
                bool dirty = false;
                if (state_.live.connected != status->connected) {
                    state_.live.connected = status->connected;
                    dirty = true;
                }
                if (status->persistFailed) {
                    state_.setStatusBanner(
                        i18n::tr("cc.sys.save_failed", "离线保存 settings.json 失败，请检查目录写入权限"),
                        StatusBannerSeverity::Error);
                    dirty = true;
                }
                if (dirty) {
                    controller_->markLayoutDirty();
                    redraw();
                }
            }
        }
        return 0;
    }
    case kMsgCommandResult: {
        if (asyncWorker_ && bridge_) {
            const auto results = asyncWorker_->takeCompletedCommands();
            bool dirty = false;
            for (const auto& res : results) {
                if (bridge_->applyCommandResult(res)) {
                    dirty = true;
                }
            }
            if (dirty && controller_) {
                controller_->markLayoutDirty();
                redraw();
            }
        }
        return 0;
    }
    case kMsgWakePoll: {
        showAndActivateWindow();
        if (asyncWorker_) {
            asyncWorker_->requestPoll(true);
        }
        return 0;
    }
    case WM_GETOBJECT: {
        if (ControlCenterUiaHost::isRootObjectRequest(lParam)) {
            syncAccessibility(true);
        }
        LRESULT uiaResult = 0;
        if (uiaHost_.handleGetObject(hwnd_, wParam, lParam, uiaResult)) {
            return uiaResult;
        }
        return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE: {
        if (syncSystemAccessibility()) {
            applyDwmBackdrop();
            redraw();
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd_, &ps);
        redraw();
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd_, kPollTimerId);
        if (animTimerActive_) {
            KillTimer(hwnd_, kAnimTimerId);
            animTimerActive_ = false;
        }
        if (caretTimerActive_) {
            KillTimer(hwnd_, kCaretTimerId);
            caretTimerActive_ = false;
        }
        uiaHost_.disconnect();
        atomicHwnd_.store(nullptr, std::memory_order_release);
        if (bridge_) {
            bridge_->setAsyncWorker(nullptr);
        }
        if (asyncWorker_) {
            asyncWorker_->stop();
        }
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
        app->atomicHwnd_.store(hwnd, std::memory_order_release);
    }
    if (app) return app->handleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace dotisle::cc

#endif // _WIN32
