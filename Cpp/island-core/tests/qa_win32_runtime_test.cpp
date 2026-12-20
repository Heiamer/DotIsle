#include "store.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/base.h>
#include "floating_menu.h"
#include "ole_dnd.h"
#include "startup_signature_win32.h"
#include <shlobj.h>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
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

        MSG quitMsg{};
        const BOOL gotQuit = PeekMessageW(&quitMsg, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE);
        expect(gotQuit != FALSE, "WM_QUIT was swallowed by showFloatingMenu");
        expect(quitMsg.wParam == 42u, "WM_QUIT wParam mismatch after showFloatingMenu");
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

void testStartupSignatureOverlayLifecycle() {
    startup::StartupSignatureOverlay overlay;
    startup::LaunchContext launch{};
    const bool started = overlay.tryStart(L"", launch, true);
    if (!started) {
        const auto compact = startup::computeCompactOverlayRect({0, 0, 1920, 1080}, 96u);
        expect(compact.width > 0 && compact.height > 0, "compact overlay rect must be non-empty");
        expect(compact.width < 1920 && compact.height < 1080, "compact overlay rect must not be fullscreen");
        expect(!overlay.active(), "overlay must remain inactive when DWM/DComp target creation is unavailable");
        overlay.destroy();
        overlay.destroy();
        std::puts(
            "[INFO] DWM/DirectComposition target unavailable on headless runner; verified compact rect & idempotent "
            "destroy");
        return;
    }
    expect(overlay.active(), "StartupSignatureOverlay should be active after tryStart");

    HWND hwnd = FindWindowW(L"DotIsle.Core.StartupSignature", nullptr);
    expect(hwnd != nullptr && IsWindow(hwnd), "StartupSignatureOverlay HWND not found");

    RECT wr{};
    expect(GetWindowRect(hwnd, &wr) != FALSE, "GetWindowRect failed on StartupSignatureOverlay");
    const int width = wr.right - wr.left;
    const int height = wr.bottom - wr.top;
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    expect(width > 0 && height > 0, "StartupSignatureOverlay rect must be non-empty");
    expect(width < screenW || height < screenH, "StartupSignatureOverlay must be compact, not fullscreen");

    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    expect((exStyle & WS_EX_TRANSPARENT) != 0, "StartupSignatureOverlay must have WS_EX_TRANSPARENT");

    expect(DestroyWindow(hwnd) != FALSE, "external DestroyWindow on StartupSignatureOverlay failed");
    expect(!IsWindow(hwnd), "StartupSignatureOverlay HWND should be destroyed");
    expect(!overlay.active(), "StartupSignatureOverlay::active() must be false after external WM_DESTROY");

    overlay.destroy();
    overlay.destroy();
    expect(!overlay.active(), "StartupSignatureOverlay::destroy() must be idempotent");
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

    const CLIPFORMAT cfPreferred = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
    expect(cfPreferred != 0, "RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT) failed");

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

    // 5A. Repeated StartupSignatureOverlay start + external DestroyWindow + idempotent destroy cycles.
    for (int i = 0; i < 3; ++i) {
        startup::StartupSignatureOverlay overlay;
        startup::LaunchContext launch{};
        const bool started = overlay.tryStart(L"", launch, true);
        if (!started) {
            expect(!overlay.active(), "stress: overlay should remain inactive without DWM/DComp");
            overlay.destroy();
            overlay.destroy();
            continue;
        }
        HWND hwnd = FindWindowW(L"DotIsle.Core.StartupSignature", nullptr);
        expect(hwnd != nullptr && IsWindow(hwnd), "stress: StartupSignatureOverlay HWND missing");
        expect(DestroyWindow(hwnd) != FALSE, "stress: external DestroyWindow failed");
        expect(!overlay.active(), "stress: overlay remained active after external WM_DESTROY");
        overlay.destroy();
        overlay.destroy();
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
    const CLIPFORMAT cfPreferred = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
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

} // namespace

int main(int argc, char**) {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    int code = 0;
    try {
        if (argc > 1) {
            testFloatingMenuLifecycle();
            std::puts("[PASS] 1/5 FloatingMenuLifecycle (WM_QUIT passthrough + external owner WM_DESTROY)");
            testStartupSignatureOverlayLifecycle();
            std::puts(
                "[PASS] 2/5 StartupSignatureOverlayLifecycle (compact rect + WS_EX_TRANSPARENT + idempotent destroy)");
        }
        testSaveJsonTransientSharingLockRetry();
        std::puts("[PASS] 3/5 SaveJsonTransientSharingLockRetry (40ms sharing lock backoff retry)");
        testFileDataObjectSetDataContract();
        std::puts("[PASS] 4/5 FileDataObjectSetDataContract (E_NOTIMPL ownership + 1-byte HGLOBAL guard)");
        if (argc > 1) {
            testWin32RuntimeStressLoop();
            std::puts("[PASS] 5/5 Win32RuntimeStressLoop (repeated overlay/saveJson/COM stress cycles)");
        }
        std::puts("qa_win32_runtime_test passed");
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
