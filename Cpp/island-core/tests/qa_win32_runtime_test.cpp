#include "store.h"
#include "ole_dnd.h"
#include <shlobj.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/base.h>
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

} // namespace

int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    int code = 0;
    try {
        testSaveJsonTransientSharingLockRetry();
        std::puts("[PASS] SaveJsonTransientSharingLockRetry");
        testFileDataObjectSetDataContract();
        std::puts("[PASS] FileDataObjectSetDataContract");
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
