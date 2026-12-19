#include "consent.h"
#include <bcrypt.h>
#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <ctime>

namespace island {
namespace {

Text digest(std::string_view input) {
    std::array<BYTE, 32> bytes{};
    BCRYPT_ALG_HANDLE algorithm{};
    require(BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)), L"SHA-256 不可用");
    auto status = BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
                             static_cast<ULONG>(input.size()), bytes.data(), 32);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    require(BCRYPT_SUCCESS(status), L"SHA-256 计算失败");
    Text hash;
    for (auto byte : bytes) hash += std::format(L"{:02x}", byte);
    return hash;
}

bool isSystemLightTheme() {
    DWORD val = 1, sz = sizeof(val);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz);
    return val != 0;
}

struct ConsentDialogState {
    const Text* text = nullptr;
    HWND dialog = nullptr;
    WNDPROC prevEditProc = nullptr;
    bool reachedBottom = false;
};

bool isEditScrolledToBottom(HWND edit, bool tracking) {
    if (!edit) return false;
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS | (tracking ? SIF_TRACKPOS : 0u);
    if (!GetScrollInfo(edit, SB_VERT, &si)) return true;
    if (si.nMax <= si.nMin) return true;
    int pos = tracking ? si.nTrackPos : si.nPos;
    if (si.nPage == 0) return pos >= si.nMax;
    return pos + static_cast<int>(si.nPage) > si.nMax;
}

void updateScrollState(HWND hwnd, ConsentDialogState* state, bool tracking) {
    if (!state || state->reachedBottom) return;
    HWND edit = GetDlgItem(hwnd, kConsentEditId);
    if (!isEditScrolledToBottom(edit, tracking)) return;
    state->reachedBottom = true;
    EnableWindow(GetDlgItem(hwnd, IDOK), TRUE);
    SetDlgItemTextW(hwnd, kConsentStatusId, kConsentReadyHint);
}

LRESULT CALLBACK editSubclassProc(HWND edit, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<ConsentDialogState*>(GetWindowLongPtrW(edit, GWLP_USERDATA));
    WNDPROC prev = state ? state->prevEditProc : nullptr;
    if (!prev) return DefWindowProcW(edit, msg, wp, lp);

    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(prev));
        SetWindowLongPtrW(edit, GWLP_USERDATA, 0);
        state->prevEditProc = nullptr;
        return CallWindowProcW(prev, edit, msg, wp, lp);
    }

    LRESULT result = CallWindowProcW(prev, edit, msg, wp, lp);

    switch (msg) {
    case WM_VSCROLL:
        updateScrollState(state->dialog, state, LOWORD(wp) == SB_THUMBTRACK);
        break;
    case WM_MOUSEWHEEL:
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_LBUTTONUP:
    case EM_SCROLL:
    case EM_LINESCROLL:
    case EM_SCROLLCARET:
        updateScrollState(state->dialog, state, false);
        break;
    default:
        break;
    }
    return result;
}

INT_PTR CALLBACK consentDialogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto* state = reinterpret_cast<ConsentDialogState*>(lp);
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        DWORD corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        BOOL dark = isSystemLightTheme() ? FALSE : TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

        SetDlgItemTextW(hwnd, kConsentStatusId, kConsentScrollHint);
        HWND edit = GetDlgItem(hwnd, kConsentEditId);
        if (state) {
            state->dialog = hwnd;
            if (state->text) {
                SetDlgItemTextW(hwnd, kConsentEditId, state->text->c_str());
            }
            if (edit) {
                SetWindowLongPtrW(edit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
                state->prevEditProc = reinterpret_cast<WNDPROC>(
                    SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&editSubclassProc)));
            }
            updateScrollState(hwnd, state, false);
        }
        if (edit) {
            SendMessageW(edit, EM_SETSEL, 0, 0);
            SetFocus(edit);
            return FALSE;
        }
        return TRUE;
    }

    auto* state = reinterpret_cast<ConsentDialogState*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (msg == WM_COMMAND) {
        const WORD id = LOWORD(wp);
        const WORD code = HIWORD(wp);
        if (id == kConsentEditId && code == EN_VSCROLL) {
            updateScrollState(hwnd, state, false);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        if (id == IDOK && IsWindowEnabled(GetDlgItem(hwnd, IDOK))) {
            EndDialog(hwnd, IDOK);
            return TRUE;
        }
    } else if (msg == WM_CLOSE) {
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

} // namespace

Text normalizeConsentLineEndings(View input) {
    Text output;
    output.reserve(input.size() + input.size() / 16);
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == L'\r') {
            if (i + 1 < input.size() && input[i + 1] == L'\n') ++i;
            output += L"\r\n";
        } else if (input[i] == L'\n') {
            output += L"\r\n";
        } else {
            output += input[i];
        }
    }
    return output;
}

INT_PTR showConsentDialog(HMODULE module, const Text& text, HWND owner) {
    ConsentDialogState state{};
    state.text = &text;
    return DialogBoxParamW(module, MAKEINTRESOURCEW(kConsentDialogId), owner, consentDialogProc,
                           reinterpret_cast<LPARAM>(&state));
}

bool consent(const Path& data) {
    auto name = data.wstring();
    std::ranges::replace(name, L'/', L'\\');
    CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
    auto identity = L"Local.DotIsle.Consent." + digest(winrt::to_string(name));
    Handle mutex(CreateMutexW(nullptr, FALSE, identity.c_str()));
    require(mutex.value != nullptr, L"无法锁定本机协议记录");
    auto result = WaitForSingleObject(mutex.value, INFINITE);
    require(result == WAIT_OBJECT_0 || result == WAIT_ABANDONED, L"无法锁定本机协议记录");
    struct Unlock { HANDLE handle; ~Unlock() { ReleaseMutex(handle); } } guard{mutex.value};

    auto file = data / L"consent.json";
    auto isAccepted = [](const Path& p) -> bool {
        if (p.empty() || !std::filesystem::exists(p)) return false;
        try {
            auto previous = Object::Parse(readJson(p));
            return previous.GetNamedBoolean(L"accepted", false) && previous.GetNamedNumber(L"acceptedAtUnix", 0) > 0;
        } catch (...) {
            return false;
        }
    };
    // 严格以本应用数据目录 Data\consent.json 为准：同一安装同意一次后不再弹出，数据丢失或重装新目录自动重弹
    if (isAccepted(file)) {
        return true;
    }

    HMODULE module{};
    require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&isSystemLightTheme), &module) != FALSE, L"无法定位协议");
    auto resource = FindResourceW(module, MAKEINTRESOURCEW(kConsentResourceId), RT_RCDATA);
    require(resource != nullptr, L"缺少使用声明");
    auto bytes = static_cast<const char*>(LockResource(LoadResource(module, resource)));
    require(bytes != nullptr, L"缺少使用声明");
    std::string raw(bytes, SizeofResource(module, resource));
    std::erase(raw, '\r');

    Text formatted = normalizeConsentLineEndings(winrt::to_hstring(raw));
    INT_PTR decision = showConsentDialog(module, formatted);
    require(decision != -1, L"无法打开使用声明");
    if (decision != IDOK) return false;

    auto receipt = Object::Parse(LR"({"accepted":true,"appVersion":"5.6.2","revision":"2026-11-17.1"})");
    receipt.SetNamedValue(L"sha256", str(digest(raw)));
    receipt.SetNamedValue(L"acceptedAtUnix", num(static_cast<double>(std::time(nullptr))));
    saveJson(file, receipt);
    return true;
}

} // namespace island
