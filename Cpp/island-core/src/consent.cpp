#include "consent.h"
#include "i18n.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include "text_scale.h"
#include "accessible_palette.h"
#include "tokens60.h"
#include <bcrypt.h>
#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <cwchar>

namespace island {
namespace {

constexpr UINT kMsgConsentTextScaleChanged = WM_APP + 41;

Text digest(std::string_view input) {
    std::array<BYTE, 32> bytes{};
    BCRYPT_ALG_HANDLE algorithm{};
    require(BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)),
            L"SHA-256 不可用");
    auto status = BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
                             static_cast<ULONG>(input.size()), bytes.data(), 32);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    require(BCRYPT_SUCCESS(status), L"SHA-256 计算失败");
    Text hash;
    for (auto byte : bytes)
        hash += std::format(L"{:02x}", byte);
    return hash;
}

bool isSystemLightTheme() {
    DWORD val = 1, sz = sizeof(val);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz);
    return val != 0;
}

void applyConsentDialogTheme(HWND hwnd) {
    const auto hc = accessible::queryHighContrast();
    BOOL dark = (!hc.active && !isSystemLightTheme()) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}

struct ConsentDialogState {
    const Text* text = nullptr;
    float dpiScale = 1.f;
    float textScale = 1.f;
    TextScaleSubscription textScaleSub;
    HFONT scaledFont = nullptr;
};

int measureWrappedTextHeight(HDC hdc, HFONT font, const wchar_t* text, int widthPx) {
    if (!hdc || !text || widthPx <= 0) return 24;
    HGDIOBJ prev = font ? SelectObject(hdc, font) : nullptr;
    RECT rc{0, 0, widthPx, 0};
    DrawTextW(hdc, text, -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    if (prev) SelectObject(hdc, prev);
    return std::max(18, static_cast<int>(rc.bottom - rc.top));
}

SIZE measureSingleLineText(HDC hdc, HFONT font, const wchar_t* text) {
    SIZE sz{80, 20};
    if (!hdc || !text) return sz;
    HGDIOBJ prev = font ? SelectObject(hdc, font) : nullptr;
    GetTextExtentPoint32W(hdc, text, static_cast<int>(wcslen(text)), &sz);
    if (prev) SelectObject(hdc, prev);
    return sz;
}

void applyConsentDialogScale(HWND hwnd, ConsentDialogState* state, const RECT* suggestedRect) {
    if (!hwnd || !state) return;
    const float dpi = std::max(1.f, state->dpiScale);
    const float ts = clampTextScale(state->textScale);

    LOGFONTW lf{};
    lf.lfHeight = -static_cast<LONG>(std::lround(dotisle::tokens60::clampFontSize(13.f) * dpi * ts));
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcsncpy_s(lf.lfFaceName, ARRAYSIZE(lf.lfFaceName), i18n::uiFontFamily(), _TRUNCATE);
    HFONT nextFont = CreateFontIndirectW(&lf);

    constexpr int kControlIds[] = {kConsentSummaryId, kConsentEditId, kConsentStatusId, IDCANCEL, IDOK};
    if (nextFont) {
        for (int id : kControlIds) {
            if (HWND ctrl = GetDlgItem(hwnd, id)) {
                SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(nextFont), TRUE);
            }
        }
        if (state->scaledFont) DeleteObject(state->scaledFont);
        state->scaledFont = nextFont;
    }

    const int pad = static_cast<int>(std::lround(14.f * dpi));
    const int gap = static_cast<int>(std::lround(10.f * dpi));
    const RECT wa = currentMonitorWorkArea(hwnd);
    const int maxWinW = std::max(420, static_cast<int>(wa.right - wa.left) - 32);
    const int maxWinH = std::max(360, static_cast<int>(wa.bottom - wa.top) - 32);

    const float baseClientW = 568.f * (1.f + (ts - 1.f) * 0.40f);
    const float baseClientH = 480.f * (1.f + (ts - 1.f) * 0.30f);
    RECT winRc{0, 0, static_cast<LONG>(std::lround(baseClientW * dpi)),
               static_cast<LONG>(std::lround(baseClientH * dpi))};
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
    AdjustWindowRectExForDpi(&winRc, style, FALSE, exStyle, static_cast<UINT>(std::lround(96.f * dpi)));

    int winW = std::clamp(static_cast<int>(winRc.right - winRc.left), 420, maxWinW);
    int winH = std::clamp(static_cast<int>(winRc.bottom - winRc.top), 360, maxWinH);
    int x = 0, y = 0;
    if (suggestedRect) {
        x = suggestedRect->left;
        y = suggestedRect->top;
    } else {
        RECT cur{};
        if (GetWindowRect(hwnd, &cur)) {
            x = cur.left + ((cur.right - cur.left) - winW) / 2;
            y = cur.top + ((cur.bottom - cur.top) - winH) / 2;
        } else {
            x = wa.left + ((wa.right - wa.left) - winW) / 2;
            y = wa.top + ((wa.bottom - wa.top) - winH) / 2;
        }
    }
    clampWindowToWorkArea(hwnd, x, y, winW, winH);
    SetWindowPos(hwnd, nullptr, x, y, winW, winH, SWP_NOZORDER | SWP_NOACTIVATE);

    RECT client{};
    if (!GetClientRect(hwnd, &client)) return;
    const int cw = std::max(240, static_cast<int>(client.right - client.left));
    const int ch = std::max(240, static_cast<int>(client.bottom - client.top));
    const int contentW = std::max(160, cw - pad * 2);

    HDC hdc = GetDC(hwnd);
    const std::wstring summaryText =
        i18n::isEnglish()
            ? i18n::tr("consent.summary",
                       L"Summary: DotIsle is free and open-source. Settings and records are stored locally; weather, "
                       L"lyrics, and updates connect on demand. Scroll below to read the full terms.")
            : std::wstring(kConsentSummaryText);
    const std::wstring declineText =
        i18n::isEnglish() ? i18n::tr("consent.decline", L"Decline & Exit") : std::wstring(L"不同意并退出");
    const std::wstring agreeText =
        i18n::isEnglish() ? i18n::tr("consent.agree", L"Agree & Continue") : std::wstring(L"同意并继续");
    const std::wstring statusHintText =
        i18n::isEnglish()
            ? i18n::tr("consent.status_hint", L"Scroll to read the full terms; acceptance is saved locally once.")
            : std::wstring(kConsentStatusHint);
    const int summaryH = measureWrappedTextHeight(hdc, state->scaledFont, summaryText.c_str(), contentW) +
                         static_cast<int>(std::lround(6.f * dpi));
    const SIZE noSz = measureSingleLineText(hdc, state->scaledFont, declineText.c_str());
    const SIZE yesSz = measureSingleLineText(hdc, state->scaledFont, agreeText.c_str());
    const int btnH = std::max(static_cast<int>(std::lround(32.f * dpi)), static_cast<int>(std::max(noSz.cy, yesSz.cy)) +
                                                                             static_cast<int>(std::lround(14.f * dpi)));
    const int reqBtnW = static_cast<int>(std::max(noSz.cx, yesSz.cx)) + static_cast<int>(std::lround(28.f * dpi));
    const int maxBtnW = std::max(100, (contentW - gap) / 2);
    const int btnW = std::clamp(std::max(static_cast<int>(std::lround(128.f * dpi)), reqBtnW), 100, maxBtnW);

    const int buttonsTotalW = btnW * 2 + gap;
    const bool stackFooter = (contentW - buttonsTotalW - gap) < static_cast<int>(std::lround(140.f * dpi));
    const int statusAvailW = stackFooter ? contentW : (contentW - buttonsTotalW - gap);
    const int statusH = measureWrappedTextHeight(hdc, state->scaledFont, statusHintText.c_str(), statusAvailW) +
                        static_cast<int>(std::lround(4.f * dpi));
    if (hdc) ReleaseDC(hwnd, hdc);

    const int footerH = stackFooter ? (statusH + gap + btnH) : std::max(btnH, statusH);
    const int footerTop =
        std::max(pad + summaryH + gap + static_cast<int>(std::lround(100.f * dpi)), ch - pad - footerH);
    const int editTop = pad + summaryH + gap;
    const int editH = std::max(static_cast<int>(std::lround(100.f * dpi)), footerTop - gap - editTop);

    auto place = [&](int id, int cx, int cy, int w, int h) {
        if (HWND ctrl = GetDlgItem(hwnd, id)) {
            SetWindowPos(ctrl, nullptr, cx, cy, std::max(1, w), std::max(1, h), SWP_NOZORDER | SWP_NOACTIVATE);
        }
    };
    place(kConsentSummaryId, pad, pad, contentW, summaryH);
    place(kConsentEditId, pad, editTop, contentW, editH);
    if (stackFooter) {
        place(kConsentStatusId, pad, footerTop, contentW, statusH);
        const int btnY = footerTop + statusH + gap;
        const int okX = cw - pad - btnW;
        const int cancelX = okX - gap - btnW;
        place(IDCANCEL, cancelX, btnY, btnW, btnH);
        place(IDOK, okX, btnY, btnW, btnH);
    } else {
        const int statusY = footerTop + (footerH - statusH) / 2;
        const int btnY = footerTop + (footerH - btnH) / 2;
        const int okX = cw - pad - btnW;
        const int cancelX = okX - gap - btnW;
        place(kConsentStatusId, pad, statusY, statusAvailW, statusH);
        place(IDCANCEL, cancelX, btnY, btnW, btnH);
        place(IDOK, okX, btnY, btnW, btnH);
    }
    InvalidateRect(hwnd, nullptr, TRUE);
}

INT_PTR CALLBACK consentDialogProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<ConsentDialogState*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        state = reinterpret_cast<ConsentDialogState*>(lp);
        SetWindowLongPtrW(hwnd, DWLP_USER, lp);
        DWORD corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        applyConsentDialogTheme(hwnd);

        if (i18n::isEnglish()) {
            SetWindowTextW(hwnd, i18n::tr("consent.title", L"DotIsle · Terms of Use & Disclaimer").c_str());
            SetDlgItemTextW(
                hwnd, kConsentSummaryId,
                i18n::tr("consent.summary",
                         L"Summary: DotIsle is free and open-source. Settings and records are stored locally; weather, "
                         L"lyrics, and updates connect on demand. Scroll below to read the full terms.")
                    .c_str());
            SetDlgItemTextW(
                hwnd, kConsentStatusId,
                i18n::tr("consent.status_hint", L"Scroll to read the full terms; acceptance is saved locally once.")
                    .c_str());
            SetDlgItemTextW(hwnd, IDOK, i18n::tr("consent.agree", L"Agree & Continue").c_str());
            SetDlgItemTextW(hwnd, IDCANCEL, i18n::tr("consent.decline", L"Decline & Exit").c_str());
        } else {
            SetDlgItemTextW(hwnd, kConsentSummaryId, kConsentSummaryText);
            SetDlgItemTextW(hwnd, kConsentStatusId, kConsentStatusHint);
        }
        HWND edit = GetDlgItem(hwnd, kConsentEditId);
        if (state && state->text) {
            SetDlgItemTextW(hwnd, kConsentEditId, state->text->c_str());
        }
        if (state) {
            UINT wdpi = GetDpiForWindow(hwnd);
            state->dpiScale = wdpi >= 96 ? static_cast<float>(wdpi) / 96.f : 1.f;
            state->textScale = state->textScaleSub.start(hwnd, kMsgConsentTextScaleChanged);
            if (state->textScale > 1.01f) {
                applyConsentDialogScale(hwnd, state, nullptr);
            }
        }
        if (edit) {
            SendMessageW(edit, EM_SETSEL, 0, 0);
            SetFocus(edit);
            return FALSE;
        }
        return TRUE;
    }

    if (msg == WM_DPICHANGED && state) {
        const UINT newDpi = HIWORD(wp);
        if (newDpi >= 96) {
            state->dpiScale = static_cast<float>(newDpi) / 96.f;
        }
        applyConsentDialogScale(hwnd, state, reinterpret_cast<const RECT*>(lp));
        return TRUE;
    }

    if (msg == kMsgConsentTextScaleChanged && state) {
        const float nextScale = state->textScaleSub.current();
        if (std::abs(nextScale - state->textScale) > 0.01f) {
            state->textScale = nextScale;
            applyConsentDialogScale(hwnd, state, nullptr);
        }
        return TRUE;
    }

    if (msg == WM_SETTINGCHANGE || msg == WM_SYSCOLORCHANGE) {
        applyConsentDialogTheme(hwnd);
        if (state) {
            const float nextScale = state->textScaleSub.current();
            if (std::abs(nextScale - state->textScale) > 0.01f) {
                state->textScale = nextScale;
                applyConsentDialogScale(hwnd, state, nullptr);
            }
        }
        InvalidateRect(hwnd, nullptr, TRUE);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        return FALSE;
    }

    if (msg == WM_DESTROY && state) {
        state->textScaleSub.stop();
        if (state->scaledFont) {
            DeleteObject(state->scaledFont);
            state->scaledFont = nullptr;
        }
        return FALSE;
    }

    if (msg == WM_COMMAND) {
        const WORD id = LOWORD(wp);
        if (id == IDCANCEL) {
            EndDialog(hwnd, IDCANCEL);
            return TRUE;
        }
        if (id == IDOK) {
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
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, identity.c_str()));
    require(static_cast<bool>(mutex), L"无法锁定本机协议记录");
    auto result = WaitForSingleObject(mutex.get(), INFINITE);
    require(result == WAIT_OBJECT_0 || result == WAIT_ABANDONED, L"无法锁定本机协议记录");
    struct Unlock {
        HANDLE handle;
        ~Unlock() { ReleaseMutex(handle); }
    } guard{mutex.get()};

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

    // Initialize i18n before showing consent dialog (respecting saved Language in settings.json if present).
    std::string langSetting = "auto";
    if (!data.empty()) {
        auto settingsPath = data / L"settings.json";
        if (std::filesystem::exists(settingsPath)) {
            try {
                auto stored = Object::Parse(readJson(settingsPath));
                auto savedLang = field(stored, L"Language");
                if (!savedLang.empty()) langSetting = i18n::wideToUtf8(savedLang);
            } catch (...) {}
        }
    }
    i18n::init({}, langSetting);

    HMODULE module{};
    require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&isSystemLightTheme), &module) != FALSE,
            L"无法定位协议");
    const WORD resId = i18n::isEnglish() ? 105 : static_cast<WORD>(kConsentResourceId);
    auto resource = FindResourceW(module, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!resource && resId != static_cast<WORD>(kConsentResourceId)) {
        resource = FindResourceW(module, MAKEINTRESOURCEW(kConsentResourceId), RT_RCDATA);
    }
    require(resource != nullptr, L"缺少使用声明");
    auto bytes = static_cast<const char*>(LockResource(LoadResource(module, resource)));
    require(bytes != nullptr, L"缺少使用声明");
    std::string raw(bytes, SizeofResource(module, resource));
    std::erase(raw, '\r');

    Text formatted = normalizeConsentLineEndings(winrt::to_hstring(raw));
    INT_PTR decision = showConsentDialog(module, formatted);
    require(decision != -1, L"无法打开使用声明");
    if (decision != IDOK) return false;

    auto receipt = Object::Parse(LR"({"accepted":true,"appVersion":"5.6.3","revision":"2026-11-17.1"})");
    receipt.SetNamedValue(L"sha256", str(digest(raw)));
    receipt.SetNamedValue(L"acceptedAtUnix", num(static_cast<double>(std::time(nullptr))));
    saveJson(file, receipt);
    return true;
}

} // namespace island
