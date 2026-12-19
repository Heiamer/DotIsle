#include "consent.h"
#include "i18n.h"
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

using namespace island;

namespace {

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

Text readControlText(HWND dlg, int id) {
    HWND ctrl = GetDlgItem(dlg, id);
    if (!ctrl) return {};
    int len = GetWindowTextLengthW(ctrl);
    if (len <= 0) return {};
    Text buf(static_cast<size_t>(len) + 1, L'\0');
    int copied = GetDlgItemTextW(dlg, id, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(copied));
    return buf;
}

HWND findConsentDialog(DWORD threadId, DWORD timeoutMs = 5000) {
    struct Search {
        HWND found = nullptr;
    };
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (GetTickCount64() < deadline) {
        Search search{};
        EnumThreadWindows(
            threadId,
            [](HWND hwnd, LPARAM lp) -> BOOL {
                auto* s = reinterpret_cast<Search*>(lp);
                if (IsWindowVisible(hwnd) && GetDlgItem(hwnd, kConsentSummaryId) != nullptr &&
                    GetDlgItem(hwnd, kConsentEditId) != nullptr && GetDlgItem(hwnd, kConsentStatusId) != nullptr &&
                    GetDlgItem(hwnd, IDOK) != nullptr && GetDlgItem(hwnd, IDCANCEL) != nullptr) {
                    s->found = hwnd;
                    return FALSE;
                }
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&search));
        if (search.found) return search.found;
        Sleep(15);
    }
    return nullptr;
}

template <typename Fn> std::thread spawnDialogDriver(DWORD mainThreadId, std::string& driverError, Fn&& fn) {
    return std::thread([mainThreadId, &driverError, action = std::forward<Fn>(fn)]() mutable {
        HWND dlg = findConsentDialog(mainThreadId);
        if (!dlg) {
            driverError = "timed out waiting for consent dialog";
            return;
        }
        try {
            action(dlg);
        } catch (const std::exception& err) {
            driverError = err.what();
            if (IsWindow(dlg)) PostMessageW(dlg, WM_CLOSE, 0, 0);
        } catch (...) {
            driverError = "unknown exception in consent dialog driver";
            if (IsWindow(dlg)) PostMessageW(dlg, WM_CLOSE, 0, 0);
        }
    });
}

void checkLineEndingNormalization() {
    expect(normalizeConsentLineEndings(L"a\nb\nc") == L"a\r\nb\r\nc", "LF to CRLF");
    expect(normalizeConsentLineEndings(L"a\r\nb\rc\n") == L"a\r\nb\r\nc\r\n", "mixed line endings without doubling");
    expect(normalizeConsentLineEndings(L"plain") == L"plain", "plain text unchanged");
}

HWND waitForFocus(DWORD threadId, HWND expected, DWORD timeoutMs = 2000) {
    const ULONGLONG start = GetTickCount64();
    const ULONGLONG deadline = start + timeoutMs;
    HWND lastFocus = nullptr;
    while (GetTickCount64() < deadline) {
        GUITHREADINFO gti{};
        gti.cbSize = sizeof(gti);
        if (!GetGUIThreadInfo(threadId, &gti)) {
            return nullptr;
        }
        lastFocus = gti.hwndFocus;
        if (lastFocus == expected) return lastFocus;
        if (lastFocus == nullptr && GetTickCount64() - start >= 50) {
            return nullptr;
        }
        Sleep(10);
    }
    return lastFocus;
}

void checkDialogTabOrderAndEnterAcceptance() {
    const DWORD mainThreadId = GetCurrentThreadId();
    std::string driverError;
    auto driver = spawnDialogDriver(mainThreadId, driverError, [mainThreadId](HWND dlg) {
        HWND edit = GetDlgItem(dlg, kConsentEditId);
        HWND cancel = GetDlgItem(dlg, IDCANCEL);
        HWND ok = GetDlgItem(dlg, IDOK);

        expect(IsWindowEnabled(ok) != FALSE, "IDOK should be enabled immediately on open");
        expect(readControlText(dlg, kConsentSummaryId) == kConsentSummaryText, "summary text displayed");
        expect(readControlText(dlg, kConsentStatusId) == kConsentStatusHint, "status hint displayed");
        expect(GetNextDlgTabItem(dlg, edit, FALSE) == cancel, "tab order: edit -> cancel");
        expect(GetNextDlgTabItem(dlg, cancel, FALSE) == ok, "tab order: cancel -> ok");
        expect(GetNextDlgTabItem(dlg, ok, FALSE) == edit, "tab order: ok -> edit");
        expect(GetNextDlgTabItem(dlg, edit, TRUE) == ok, "shift-tab order: edit -> ok");

        waitForFocus(mainThreadId, edit, 200);

        PostMessageW(edit, WM_KEYDOWN, VK_TAB, 1);
        if (HWND focused = waitForFocus(mainThreadId, cancel, 2000); focused != nullptr) {
            expect(focused == cancel, "first Tab should move focus to IDCANCEL");
        }

        PostMessageW(cancel, WM_KEYDOWN, VK_TAB, 1);
        if (HWND focused = waitForFocus(mainThreadId, ok, 2000); focused != nullptr) {
            expect(focused == ok, "second Tab should move focus to IDOK");
        }

        PostMessageW(ok, WM_KEYDOWN, VK_RETURN, 1);
    });

    Text shortText = normalizeConsentLineEndings(L"Short disclaimer line 1\nLine 2");
    INT_PTR result = showConsentDialog(GetModuleHandleW(nullptr), shortText);
    driver.join();
    expect(driverError.empty(), driverError.c_str());
    expect(result == IDOK, "Tab + Enter should accept consent dialog");
}

void checkLongDisclaimerScrollSpaceAcceptanceAndReceipt() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-consent-accept-");
    std::filesystem::create_directories(root);
    struct Cleanup {
        Path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};

    const DWORD mainThreadId = GetCurrentThreadId();
    std::string driverError;
    auto driver = spawnDialogDriver(mainThreadId, driverError, [mainThreadId](HWND dlg) {
        HWND edit = GetDlgItem(dlg, kConsentEditId);
        HWND cancel = GetDlgItem(dlg, IDCANCEL);
        HWND ok = GetDlgItem(dlg, IDOK);

        Text editText = readControlText(dlg, kConsentEditId);
        expect(editText.find(L"\r\n") != Text::npos, "disclaimer text must use CRLF line endings");
        expect(IsWindowEnabled(ok) != FALSE, "IDOK must be enabled immediately for non-blocking consent");
        expect(readControlText(dlg, kConsentSummaryId) == kConsentSummaryText, "summary text on full disclaimer");
        expect(readControlText(dlg, kConsentStatusId) == kConsentStatusHint, "status hint on full disclaimer");
        expect(GetNextDlgTabItem(dlg, edit, FALSE) == cancel, "tab order: edit -> cancel");
        expect(GetNextDlgTabItem(dlg, cancel, FALSE) == ok, "tab order: cancel -> ok");

        // Scrolling remains available for reviewing full terms
        SendMessageW(edit, WM_VSCROLL, SB_BOTTOM, 0);
        expect(IsWindowEnabled(ok) != FALSE, "IDOK remains enabled after scrolling");

        // Navigate via Tab -> Tab -> Space
        waitForFocus(mainThreadId, edit, 200);
        PostMessageW(edit, WM_KEYDOWN, VK_TAB, 1);
        waitForFocus(mainThreadId, cancel, 2000);
        PostMessageW(cancel, WM_KEYDOWN, VK_TAB, 1);
        waitForFocus(mainThreadId, ok, 2000);
        PostMessageW(ok, WM_KEYDOWN, VK_SPACE, 1);
        Sleep(10);
        PostMessageW(ok, WM_KEYUP, VK_SPACE, static_cast<LPARAM>(0xC0000001u));
    });

    bool accepted = consent(root);
    driver.join();
    expect(driverError.empty(), driverError.c_str());
    expect(accepted, "consent() should return true after Space acceptance");

    auto receiptPath = root / L"consent.json";
    expect(std::filesystem::exists(receiptPath), "consent.json receipt must be written");
    auto receipt = Object::Parse(readJson(receiptPath));
    expect(receipt.GetNamedBoolean(L"accepted", false), "receipt accepted flag");
    expect(field(receipt, L"appVersion") == L"5.6.3", "receipt appVersion");
    expect(field(receipt, L"revision") == L"2026-11-17.1", "receipt revision");
    expect(field(receipt, L"sha256").size() == 64, "receipt sha256 length");
    expect(receipt.GetNamedNumber(L"acceptedAtUnix", 0) > 0, "receipt acceptedAtUnix");

    // Second call must return immediately from persisted receipt without opening dialog
    expect(consent(root), "consent() must persist acceptance across calls");
}

void checkEscapeCancelsWithoutReceipt() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-consent-cancel-");
    std::filesystem::create_directories(root);
    struct Cleanup {
        Path path;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};

    const DWORD mainThreadId = GetCurrentThreadId();
    std::string driverError;
    auto driver = spawnDialogDriver(mainThreadId, driverError, [](HWND dlg) {
        HWND edit = GetDlgItem(dlg, kConsentEditId);
        PostMessageW(edit, WM_KEYDOWN, VK_ESCAPE, 1);
    });

    bool accepted = consent(root);
    driver.join();
    expect(driverError.empty(), driverError.c_str());
    expect(!accepted, "Escape should cancel consent dialog");
    expect(!std::filesystem::exists(root / L"consent.json"), "cancelled consent must not write receipt");
}

} // namespace

int main() {
    winrt::init_apartment();
    island::i18n::setSystemLocaleOverrideForTest("zh-CN");
    try {
        checkLineEndingNormalization();
        checkDialogTabOrderAndEnterAcceptance();
        checkLongDisclaimerScrollSpaceAcceptanceAndReceipt();
        checkEscapeCancelsWithoutReceipt();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        winrt::uninit_apartment();
        return 1;
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "%s\n", winrt::to_string(error.message()).c_str());
        winrt::uninit_apartment();
        return 1;
    } catch (const wchar_t* error) {
        std::fwprintf(stderr, L"%ls\n", error);
        winrt::uninit_apartment();
        return 1;
    }
    winrt::uninit_apartment();
    return 0;
}
