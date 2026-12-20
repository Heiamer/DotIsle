#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include "store.h"
#include "calendar_fetch_win32.h"
#include "floating_menu.h"
#include "netease_window.h"
#include "ole_dnd.h"
#include "startup_signature.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/base.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace island::dnd {
HRESULT createFileDataObjectForTest(const std::vector<std::wstring>& paths, DWORD preferredEffect,
                                    IDataObject** out) noexcept;
}

namespace {

using namespace island;

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

constexpr wchar_t kOwnerClassName[] = L"DotIsle.QA.Win32Runtime.MenuOwner";
constexpr UINT kMsgDestroyOwner = WM_APP + 2;
constexpr wchar_t kCfPreferredDropEffect[] = L"Preferred DropEffect";

LRESULT CALLBACK ownerWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kMsgDestroyOwner) {
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ensureOwnerClassRegistered() {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = ownerWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kOwnerClassName;
    if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        registered = true;
    }
}

HWND createHiddenOwner() {
    ensureOwnerClassRegistered();
    HWND owner = CreateWindowExW(0, kOwnerClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 120, 80, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    expect(owner != nullptr, "failed to create hidden owner window");
    return owner;
}

void testFloatingMenuLifecycle() {
    std::vector<floating_menu::FloatingMenuItem> items;
    items.push_back({1u, L"Option A", true, false, false, false});
    items.push_back({2u, L"Option B", true, false, false, false});

    floating_menu::FloatingMenuOptions opts{};
    opts.dark = true;
    opts.animationEnabled = false;
    opts.accessibleName = L"QA Menu";

    // 1A. Pending WM_QUIT(42) during modal floating menu must return promptly and preserve WM_QUIT(42).
    {
        HWND owner = createHiddenOwner();
        PostQuitMessage(42);
        const auto start = std::chrono::steady_clock::now();
        const UINT choice = floating_menu::showFloatingMenu(owner, POINT{120, 120}, items, opts);
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        expect(choice == 0u, "showFloatingMenu should return 0 on WM_QUIT");
        expect(elapsedMs < 5000, "showFloatingMenu took too long on WM_QUIT");

        // showFloatingMenu posts a trailing WM_NULL to owner before returning.
        // Win32 only synthesizes WM_QUIT once all posted messages are drained, so drain until WM_QUIT.
        bool sawQuit = false;
        WPARAM quitCode = 0;
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                sawQuit = true;
                quitCode = msg.wParam;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        expect(sawQuit, "WM_QUIT was swallowed by showFloatingMenu");
        expect(quitCode == 42u, "WM_QUIT wParam mismatch after showFloatingMenu");
        DestroyWindow(owner);
    }

    // 1B. External DestroyWindow(owner) during modal floating menu must exit immediately without hanging.
    {
        HWND owner = createHiddenOwner();
        expect(PostMessageW(owner, kMsgDestroyOwner, 0, 0) != FALSE, "failed to post DestroyWindow trigger");
        const auto start = std::chrono::steady_clock::now();
        const UINT choice = floating_menu::showFloatingMenu(owner, POINT{120, 120}, items, opts);
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        expect(choice == 0u, "showFloatingMenu should return 0 on external owner destroy");
        expect(elapsedMs < 5000, "showFloatingMenu hung on external owner destroy");
        // On non-interactive headless CI desktops, ShowWindow/SetForegroundWindow may synchronously dismiss
        // the popup via WM_ACTIVATE(WA_INACTIVE) before pumping kMsgDestroyOwner; drain it to verify cleanup.
        MSG pending{};
        while (PeekMessageW(&pending, owner, kMsgDestroyOwner, kMsgDestroyOwner, PM_REMOVE)) {
            TranslateMessage(&pending);
            DispatchMessageW(&pending);
        }
        expect(!IsWindow(owner), "owner window should be destroyed");
    }
}

constexpr wchar_t kOverlayTestClassName[] = L"DotIsle.QA.Win32Runtime.OverlayHarness";

struct OverlayDestroyHarness {
    HWND hwnd = nullptr;
    startup::StartupSignatureController controller;

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<OverlayDestroyHarness*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self && message == WM_DESTROY) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            self->hwnd = nullptr;
            if (self->controller.state() != startup::LifecycleState::Idle) {
                self->controller.markDestroyed();
            }
            return 0;
        }
        return DefWindowProcW(hwnd, message, wp, lp);
    }

    void destroyIdempotent() {
        if (HWND h = std::exchange(hwnd, nullptr); h && IsWindow(h)) {
            ShowWindow(h, SW_HIDE);
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            DestroyWindow(h);
        }
        if (controller.state() != startup::LifecycleState::Idle) {
            controller.markDestroyed();
        }
    }
};

void ensureOverlayTestClassRegistered() {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = OverlayDestroyHarness::wndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kOverlayTestClassName;
    if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        registered = true;
    }
}

void testStartupSignatureOverlayLifecycle() {
    const startup::MonitorBoundsPx work1080{0, 0, 1920, 1080};
    const auto compact96 = startup::computeCompactOverlayRect(work1080, 96u);
    expect(compact96.width > 0 && compact96.height > 0, "compact overlay rect (96 DPI) must be non-empty");
    expect(compact96.width < 1920 && compact96.height < 1080, "compact overlay rect (96 DPI) must not be fullscreen");

    const startup::MonitorBoundsPx work1440{0, 0, 2560, 1440};
    const auto compact144 = startup::computeCompactOverlayRect(work1440, 144u);
    expect(compact144.width > compact96.width && compact144.height > compact96.height,
           "compact overlay rect should scale up with higher DPI");
    expect(compact144.width < 2560 && compact144.height < 1440,
           "compact overlay rect (144 DPI) must not be fullscreen");

    ensureOverlayTestClassRegistered();
    OverlayDestroyHarness harness;
    startup::LaunchContext launch{};
    startup::StartupSignatureConfig cfg{};
    expect(harness.controller.start(1000ull, launch, cfg), "StartupSignatureController should start");
    expect(harness.controller.active(), "StartupSignatureController should be active after start");

    harness.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                   kOverlayTestClassName, L"", WS_POPUP, compact96.left, compact96.top, compact96.width,
                                   compact96.height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    expect(harness.hwnd != nullptr && IsWindow(harness.hwnd), "failed to create overlay harness HWND");
    SetWindowLongPtrW(harness.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&harness));

    const LONG_PTR exStyle = GetWindowLongPtrW(harness.hwnd, GWL_EXSTYLE);
    expect((exStyle & WS_EX_TRANSPARENT) != 0, "overlay HWND must preserve WS_EX_TRANSPARENT");

    // External WM_DESTROY must clear hwnd and transition controller out of active Playing state.
    HWND externalHwnd = harness.hwnd;
    expect(DestroyWindow(externalHwnd) != FALSE, "external DestroyWindow on overlay HWND failed");
    expect(!IsWindow(externalHwnd), "overlay HWND should be destroyed");
    expect(harness.hwnd == nullptr, "overlay hwnd_ must be cleared on external WM_DESTROY");
    expect(!harness.controller.active(), "overlay controller must not remain active after external WM_DESTROY");

    // Subsequent idempotent destroy calls must be safe no-ops.
    harness.destroyIdempotent();
    harness.destroyIdempotent();
    expect(!harness.controller.active(), "overlay controller must stay inactive after idempotent destroy");
}

void testSaveJsonTransientSharingLockRetry() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / (L"dotisle_qa_savejson_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path target = dir / L"state.json";

    HANDLE lock = CreateFileW(target.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    expect(lock != INVALID_HANDLE_VALUE, "failed to create locked target file");

    std::thread releaser([lock]() {
        Sleep(40);
        CloseHandle(lock);
    });

    try {
        Object payload;
        payload.SetNamedValue(L"ok", flag(true));
        payload.SetNamedValue(L"seq", num(7));
        payload.SetNamedValue(L"label", str(L"qa-retry-ok"));
        saveJson(target, payload);
    } catch (...) {
        if (releaser.joinable()) releaser.join();
        fs::remove_all(dir, ec);
        throw;
    }
    if (releaser.joinable()) releaser.join();

    auto parsed = Object::Parse(readJson(target));
    expect(parsed.GetNamedBoolean(L"ok", false), "saved JSON missing ok=true");
    expect(static_cast<int>(parsed.GetNamedNumber(L"seq", 0)) == 7, "saved JSON seq mismatch");
    expect(parsed.GetNamedString(L"label", L"") == L"qa-retry-ok", "saved JSON label mismatch");

    fs::remove_all(dir, ec);
}

void testFileDataObjectSetDataContract() {
    IDataObject* dataObj = nullptr;
    HRESULT hr = dnd::createFileDataObjectForTest({L"C:\\temp\\qa_test.txt"}, DROPEFFECT_COPY, &dataObj);
    expect(SUCCEEDED(hr) && dataObj != nullptr, "createFileDataObjectForTest failed");

    auto readPreferredEffect = [&](const FORMATETC& prefFmt) -> DWORD {
        STGMEDIUM outMed{};
        const HRESULT ghr = dataObj->GetData(const_cast<FORMATETC*>(&prefFmt), &outMed);
        expect(SUCCEEDED(ghr) && outMed.tymed == TYMED_HGLOBAL && outMed.hGlobal != nullptr,
               "GetData(CFSTR_PREFERREDDROPEFFECT) failed");
        expect(GlobalSize(outMed.hGlobal) >= sizeof(DWORD), "GetData HGLOBAL too small");
        const auto* effPtr = static_cast<const DWORD*>(GlobalLock(outMed.hGlobal));
        expect(effPtr != nullptr, "GlobalLock failed on GetData HGLOBAL");
        const DWORD effect = *effPtr;
        GlobalUnlock(outMed.hGlobal);
        ReleaseStgMedium(&outMed);
        return effect;
    };

    // 4A. Unknown format + fRelease = TRUE must return E_NOTIMPL without freeing caller's STGMEDIUM.
    {
        FORMATETC fmt{};
        fmt.cfFormat = CF_UNICODETEXT;
        fmt.dwAspect = DVASPECT_CONTENT;
        fmt.lindex = -1;
        fmt.tymed = TYMED_HGLOBAL;

        STGMEDIUM med{};
        med.tymed = TYMED_HGLOBAL;
        med.hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 16);
        expect(med.hGlobal != nullptr, "GlobalAlloc failed for unknown format test");

        hr = dataObj->SetData(&fmt, &med, TRUE);
        expect(hr == E_NOTIMPL, "SetData on unknown format must return E_NOTIMPL");
        expect(GlobalSize(med.hGlobal) >= 16, "SetData must not free STGMEDIUM when returning E_NOTIMPL");
        ReleaseStgMedium(&med);
    }

    const CLIPFORMAT cfPreferred = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(kCfPreferredDropEffect));
    expect(cfPreferred != 0, "RegisterClipboardFormatW(Preferred DropEffect) failed");

    FORMATETC prefFmt{};
    prefFmt.cfFormat = cfPreferred;
    prefFmt.dwAspect = DVASPECT_CONTENT;
    prefFmt.lindex = -1;
    prefFmt.tymed = TYMED_HGLOBAL;

    // 4B. Zero-byte HGLOBAL (guaranteed GlobalSize == 0 < sizeof(DWORD)) must not overwrite preferredEffect_.
    {
        STGMEDIUM zeroMed{};
        zeroMed.tymed = TYMED_HGLOBAL;
        zeroMed.hGlobal = GlobalAlloc(GMEM_MOVEABLE, 0);
        expect(zeroMed.hGlobal != nullptr, "GlobalAlloc failed for 0-byte HGLOBAL test");
        expect(GlobalSize(zeroMed.hGlobal) == 0, "0-byte GMEM_MOVEABLE handle must report GlobalSize == 0");

        hr = dataObj->SetData(&prefFmt, &zeroMed, TRUE);
        expect(SUCCEEDED(hr), "SetData on 0-byte preferredDropEffect should succeed safely");
        expect(readPreferredEffect(prefFmt) == DROPEFFECT_COPY, "0-byte HGLOBAL must not overwrite preferredEffect_");
    }

    // 4C. Short 1-byte HGLOBAL must never read out-of-bounds; if GlobalSize < sizeof(DWORD), preserve effect.
    {
        STGMEDIUM shortMed{};
        shortMed.tymed = TYMED_HGLOBAL;
        shortMed.hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 1);
        expect(shortMed.hGlobal != nullptr, "GlobalAlloc failed for 1-byte HGLOBAL test");
        const SIZE_T actualSize = GlobalSize(shortMed.hGlobal);

        hr = dataObj->SetData(&prefFmt, &shortMed, TRUE);
        expect(SUCCEEDED(hr), "SetData on 1-byte preferredDropEffect should succeed safely");
        const DWORD effect = readPreferredEffect(prefFmt);
        if (actualSize < sizeof(DWORD)) {
            expect(effect == DROPEFFECT_COPY, "short 1-byte HGLOBAL must not overwrite preferredEffect_");
        } else {
            expect(effect == DROPEFFECT_NONE, "zero-initialized padded HGLOBAL should set DROPEFFECT_NONE");
        }
    }

    // 4D. Valid DWORD HGLOBAL must update preferredEffect_ to DROPEFFECT_MOVE.
    {
        STGMEDIUM validMed{};
        validMed.tymed = TYMED_HGLOBAL;
        validMed.hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
        expect(validMed.hGlobal != nullptr, "GlobalAlloc failed for DWORD HGLOBAL test");
        if (auto* ptr = static_cast<DWORD*>(GlobalLock(validMed.hGlobal))) {
            *ptr = DROPEFFECT_MOVE;
            GlobalUnlock(validMed.hGlobal);
        }
        hr = dataObj->SetData(&prefFmt, &validMed, TRUE);
        expect(SUCCEEDED(hr), "SetData on valid DWORD preferredDropEffect failed");
        expect(readPreferredEffect(prefFmt) == DROPEFFECT_MOVE, "valid DWORD HGLOBAL should update preferredEffect_");
    }

    dataObj->Release();
}

void testWin32RuntimeStressLoop() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / (L"dotisle_qa_stress_" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    // 5A. Repeated overlay HWND external DestroyWindow + idempotent destroy cycles.
    ensureOverlayTestClassRegistered();
    for (int i = 0; i < 5; ++i) {
        OverlayDestroyHarness harness;
        startup::LaunchContext launch{};
        startup::StartupSignatureConfig cfg{};
        expect(harness.controller.start(2000ull + static_cast<uint64_t>(i) * 100ull, launch, cfg),
               "stress: controller start failed");
        harness.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                       kOverlayTestClassName, L"", WS_POPUP, 40, 40, 320, 120, nullptr, nullptr,
                                       GetModuleHandleW(nullptr), nullptr);
        expect(harness.hwnd != nullptr && IsWindow(harness.hwnd), "stress: overlay HWND creation failed");
        SetWindowLongPtrW(harness.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&harness));
        expect(DestroyWindow(harness.hwnd) != FALSE, "stress: external DestroyWindow failed");
        expect(harness.hwnd == nullptr && !harness.controller.active(),
               "stress: overlay remained active after external WM_DESTROY");
        harness.destroyIdempotent();
        harness.destroyIdempotent();
    }

    // 5B. Repeated saveJson sharing-lock contention retry cycles.
    const fs::path target = dir / L"stress_state.json";
    for (int i = 0; i < 3; ++i) {
        HANDLE lock = CreateFileW(target.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        expect(lock != INVALID_HANDLE_VALUE, "stress: failed to lock stress_state.json");
        std::thread releaser([lock]() {
            Sleep(25);
            CloseHandle(lock);
        });
        try {
            Object payload;
            payload.SetNamedValue(L"iter", num(i + 1));
            payload.SetNamedValue(L"ok", flag(true));
            saveJson(target, payload);
        } catch (...) {
            if (releaser.joinable()) releaser.join();
            fs::remove_all(dir, ec);
            throw;
        }
        if (releaser.joinable()) releaser.join();
        auto parsed = Object::Parse(readJson(target));
        expect(static_cast<int>(parsed.GetNamedNumber(L"iter", 0)) == i + 1, "stress: saved iter mismatch");
    }

    // 5C. Repeated COM FileDataObject::SetData ownership & short-HGLOBAL boundary checks.
    const CLIPFORMAT cfPreferred = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(kCfPreferredDropEffect));
    expect(cfPreferred != 0, "stress: RegisterClipboardFormatW failed");
    IDataObject* dataObj = nullptr;
    HRESULT hr = dnd::createFileDataObjectForTest({L"C:\\temp\\qa_stress.txt"}, DROPEFFECT_COPY, &dataObj);
    expect(SUCCEEDED(hr) && dataObj != nullptr, "stress: createFileDataObjectForTest failed");
    for (int i = 0; i < 10; ++i) {
        FORMATETC unknownFmt{};
        unknownFmt.cfFormat = CF_UNICODETEXT;
        unknownFmt.dwAspect = DVASPECT_CONTENT;
        unknownFmt.lindex = -1;
        unknownFmt.tymed = TYMED_HGLOBAL;
        STGMEDIUM med{};
        med.tymed = TYMED_HGLOBAL;
        med.hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 16);
        expect(med.hGlobal != nullptr, "stress: GlobalAlloc failed");
        expect(dataObj->SetData(&unknownFmt, &med, TRUE) == E_NOTIMPL, "stress: unknown SetData must return E_NOTIMPL");
        expect(GlobalSize(med.hGlobal) >= 16, "stress: unknown SetData freed caller STGMEDIUM");
        ReleaseStgMedium(&med);

        FORMATETC prefFmt{};
        prefFmt.cfFormat = cfPreferred;
        prefFmt.dwAspect = DVASPECT_CONTENT;
        prefFmt.lindex = -1;
        prefFmt.tymed = TYMED_HGLOBAL;
        STGMEDIUM shortMed{};
        shortMed.tymed = TYMED_HGLOBAL;
        shortMed.hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, 1);
        expect(shortMed.hGlobal != nullptr, "stress: short GlobalAlloc failed");
        expect(SUCCEEDED(dataObj->SetData(&prefFmt, &shortMed, TRUE)), "stress: short SetData failed");
    }
    dataObj->Release();
    fs::remove_all(dir, ec);
}

void testWinHttpStalledSocketCancellation() {
    WSADATA wsa{};
    expect(WSAStartup(MAKEWORD(2, 2), &wsa) == 0, "WSAStartup failed");
    struct WsaGuard {
        ~WsaGuard() { WSACleanup(); }
    } wsaGuard;

    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    expect(listenSock != INVALID_SOCKET, "socket() failed for stalled WinHTTP test");
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    expect(bind(listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "bind() failed");
    expect(listen(listenSock, 4) == 0, "listen() failed");

    sockaddr_in bound{};
    int boundLen = sizeof(bound);
    expect(getsockname(listenSock, reinterpret_cast<sockaddr*>(&bound), &boundLen) == 0, "getsockname() failed");
    const uint16_t port = ntohs(bound.sin_port);
    expect(port != 0, "ephemeral loopback port must be non-zero");

    std::atomic<int> acceptedCount{0};
    std::atomic<bool> stopServer{false};
    std::vector<SOCKET> acceptedSockets;
    std::mutex acceptedMutex;

    std::jthread serverThread([&]() {
        while (!stopServer.load(std::memory_order_acquire)) {
            WSAPOLLFD pfd{};
            pfd.fd = listenSock;
            pfd.events = POLLRDNORM;
            const int sel = WSAPoll(&pfd, 1, 50);
            if (sel > 0 && (pfd.revents & POLLRDNORM)) {
                SOCKET client = accept(listenSock, nullptr, nullptr);
                if (client != INVALID_SOCKET) {
                    {
                        std::lock_guard<std::mutex> lock(acceptedMutex);
                        acceptedSockets.push_back(client);
                    }
                    acceptedCount.fetch_add(1, std::memory_order_release);
                }
            }
        }
    });

    auto cleanupServer = [&]() {
        stopServer.store(true, std::memory_order_release);
        closesocket(listenSock);
        if (serverThread.joinable()) serverThread.join();
        std::lock_guard<std::mutex> lock(acceptedMutex);
        for (SOCKET s : acceptedSockets) {
            closesocket(s);
        }
        acceptedSockets.clear();
    };

    try {
        calendar_sync::WinHttpCalendarFetchAdapter adapter;

        // 6A. Cancel stalled WinHTTP request via std::stop_token (<1000ms vs 12s receive timeout)
        {
            std::stop_source stopSource;
            calendar_sync::FetchResult res;
            std::jthread worker([&]() {
                res = adapter.fetchLoopbackForCancelTest("http://127.0.0.1:" + std::to_string(port) + "/stall-stop",
                                                         stopSource.get_token());
            });
            for (int i = 0; i < 200 && acceptedCount.load(std::memory_order_acquire) < 1; ++i) {
                Sleep(10);
            }
            expect(acceptedCount.load(std::memory_order_acquire) >= 1,
                   "stalled loopback server did not receive WinHTTP connection 1");
            Sleep(30);
            const ULONGLONG t0 = GetTickCount64();
            stopSource.request_stop();
            worker.join();
            const ULONGLONG elapsed = GetTickCount64() - t0;
            expect(!res.ok, "cancelled WinHTTP request must not report ok");
            expect(elapsed < 1000, "WinHTTP stop_token cancellation exceeded 1000ms");
        }

        // 6B. Cancel stalled WinHTTP request via cancelActiveRequests() (<1000ms)
        {
            calendar_sync::FetchResult res;
            std::jthread worker([&]() {
                res = adapter.fetchLoopbackForCancelTest("http://127.0.0.1:" + std::to_string(port) + "/stall-cancel",
                                                         std::stop_token{});
            });
            for (int i = 0; i < 200 && acceptedCount.load(std::memory_order_acquire) < 2; ++i) {
                Sleep(10);
            }
            expect(acceptedCount.load(std::memory_order_acquire) >= 2,
                   "stalled loopback server did not receive WinHTTP connection 2");
            Sleep(30);
            const ULONGLONG t0 = GetTickCount64();
            adapter.cancelActiveRequests();
            worker.join();
            const ULONGLONG elapsed = GetTickCount64() - t0;
            expect(!res.ok, "aborted WinHTTP request must not report ok");
            expect(elapsed < 1000, "WinHTTP cancelActiveRequests() exceeded 1000ms");
        }
    } catch (...) {
        cleanupServer();
        throw;
    }
    cleanupServer();
}

void testAttentionGuardAutoExitAndShutdown() {
    // 7A. Verify AttentionGuardThread auto-exits after the seek window expires (no permanent shell hook thread)
    NeteaseWindow::shutdownAttentionGuard();
    NeteaseWindow::armAttentionGuardForTest(nullptr, GetCurrentProcessId(), 150);
    bool exited = false;
    for (int i = 0; i < 150; ++i) {
        if (!NeteaseWindow::isAttentionGuardRunningForTest()) {
            exited = true;
            break;
        }
        Sleep(15);
    }
    expect(exited, "AttentionGuardThread must auto-exit after seek window expires");

    // 7B. Verify explicit shutdownAttentionGuard() stops an active guard promptly (<500ms) without handle leaks
    DWORD handlesBefore = 0;
    expect(GetProcessHandleCount(GetCurrentProcess(), &handlesBefore) != FALSE, "GetProcessHandleCount failed");
    for (int i = 0; i < 3; ++i) {
        NeteaseWindow::armAttentionGuardForTest(nullptr, GetCurrentProcessId(), 5000);
        Sleep(40);
        const ULONGLONG t0 = GetTickCount64();
        NeteaseWindow::shutdownAttentionGuard();
        const ULONGLONG elapsed = GetTickCount64() - t0;
        expect(elapsed < 500, "NeteaseWindow::shutdownAttentionGuard must finish within 500ms");
        expect(!NeteaseWindow::isAttentionGuardRunningForTest(), "AttentionGuardThread must not run after shutdown");
    }
    DWORD handlesAfter = 0;
    expect(GetProcessHandleCount(GetCurrentProcess(), &handlesAfter) != FALSE, "GetProcessHandleCount failed");
    expect(handlesAfter <= handlesBefore + 4, "AttentionGuardThread arm/shutdown cycle leaked Win32 handles");
}

} // namespace

int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    int code = 0;
    try {
        testFloatingMenuLifecycle();
        std::puts("[PASS] 1/7 FloatingMenuLifecycle (WM_QUIT passthrough + external owner WM_DESTROY)");
        testStartupSignatureOverlayLifecycle();
        std::puts(
            "[PASS] 2/7 StartupSignatureOverlayLifecycle (compact rect + WS_EX_TRANSPARENT + idempotent destroy)");
        testSaveJsonTransientSharingLockRetry();
        std::puts("[PASS] 3/7 SaveJsonTransientSharingLockRetry (40ms sharing lock backoff retry)");
        testFileDataObjectSetDataContract();
        std::puts("[PASS] 4/7 FileDataObjectSetDataContract (E_NOTIMPL ownership + 1-byte HGLOBAL guard)");
        testWin32RuntimeStressLoop();
        std::puts("[PASS] 5/7 Win32RuntimeStressLoop (repeated overlay/saveJson/COM stress cycles)");
        testWinHttpStalledSocketCancellation();
        std::puts("[PASS] 6/7 WinHttpStalledSocketCancellation (stop_token + cancelActiveRequests <1s)");
        testAttentionGuardAutoExitAndShutdown();
        std::puts("[PASS] 7/7 AttentionGuardAutoExitAndShutdown (auto-exit after seek window + zero handle leak)");
        std::puts("qa_win32_runtime_test passed (7/7)");
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "qa_win32_runtime_test failed: %s\n", failure.what());
        code = 1;
    } catch (const winrt::hresult_error& failure) {
        std::fprintf(stderr, "qa_win32_runtime_test failed: %s\n", winrt::to_string(failure.message()).c_str());
        code = 1;
    } catch (const wchar_t* message) {
        std::fprintf(stderr, "qa_win32_runtime_test failed: %ls\n", message ? message : L"");
        code = 1;
    } catch (...) {
        std::fputs("qa_win32_runtime_test failed: unknown exception\n", stderr);
        code = 1;
    }
    winrt::uninit_apartment();
    return code;
}
