#include "consent.h"
#include "accessible_palette.h"
#include "i18n.h"
#include <algorithm>
#include <array>
#include <cmath>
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

double relativeLuminance(uint32_t rgb) {
    auto chan = [](uint32_t v) {
        const double s = static_cast<double>(v & 0xFFu) / 255.0;
        return s <= 0.03928 ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * chan(rgb >> 16) + 0.7152 * chan(rgb >> 8) + 0.0722 * chan(rgb);
}

double contrastRatio(uint32_t a, uint32_t b) {
    const double l1 = relativeLuminance(a);
    const double l2 = relativeLuminance(b);
    const double hi = std::max(l1, l2);
    const double lo = std::min(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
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
                wchar_t cls[128]{};
                if (IsWindowVisible(hwnd) && GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) > 0 &&
                    std::wstring_view(cls) == kConsentWindowClassName) {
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
            driverError = "timed out waiting for D2D consent dialog";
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

void checkConsentTokensWcagContrast() {
    accessible::HighContrastPalette noHc{};
    accessible::HighContrastPalette hc{};
    hc.active = true;
    hc.windowBg = 0x000000u;
    hc.windowText = 0xFFFFFFu;
    hc.highlightBg = 0xFFFF00u;
    hc.highlightText = 0x000000u;
    hc.buttonBg = 0x000000u;
    hc.buttonText = 0xFFFFFFu;
    hc.border = 0xFFFFFFu;
    hc.disabledText = 0x00FF00u;

    for (const auto& [name, tok] : std::array<std::pair<const char*, accessible::ConsentTokens>, 3>{
             std::pair{"light", accessible::consentTokens(true, noHc)},
             std::pair{"dark", accessible::consentTokens(false, noHc)},
             std::pair{"high-contrast", accessible::consentTokens(false, hc)},
         }) {
        (void)name;
        expect(contrastRatio(tok.fg, tok.bg) >= 4.5, "consent fg/bg must meet WCAG AA 4.5:1");
        expect(contrastRatio(tok.fg, tok.cardBg) >= 4.5, "consent fg/cardBg must meet WCAG AA 4.5:1");
        expect(contrastRatio(tok.muted, tok.bg) >= 4.5, "consent muted/bg must meet WCAG AA 4.5:1");
        expect(contrastRatio(tok.cancelText, tok.cancelBg) >= 4.5, "consent cancel button contrast >= 4.5:1");
        expect(contrastRatio(tok.acceptText, tok.acceptBg) >= 4.5, "consent accept button contrast >= 4.5:1");
        expect(contrastRatio(tok.acceptText, tok.acceptHoverBg) >= 4.5,
               "consent accept hover button contrast >= 4.5:1");
        expect(contrastRatio(tok.statusReady, tok.bg) >= 4.5, "consent statusReady contrast >= 4.5:1");
    }
}

void checkD2DWarpDpiAndThemes() {
    Text longBody;
    for (int i = 1; i <= 40; ++i) {
        longBody += L"第 " + std::to_wstring(i) +
                    L" 条：点屿免费开源，设置与记录仅保存在本机；天气、歌词与更新按需联网，用户可随时关闭。\r\n";
    }

    accessible::HighContrastPalette noHc{};
    accessible::HighContrastPalette hc{};
    hc.active = true;
    hc.windowBg = 0x000000u;
    hc.windowText = 0xFFFFFFu;
    hc.highlightBg = 0xFFFF00u;
    hc.highlightText = 0x000000u;
    hc.buttonBg = 0x000000u;
    hc.buttonText = 0xFFFFFFu;
    hc.border = 0xFFFFFFu;
    hc.disabledText = 0x00FF00u;

    struct ThemeCase {
        bool light;
        accessible::HighContrastPalette hc;
    };
    const std::array<ThemeCase, 3> themes = {
        ThemeCase{true, noHc},
        ThemeCase{false, noHc},
        ThemeCase{false, hc},
    };
    const std::array<float, 3> dpis = {1.0f, 1.5f, 2.0f};

    for (float dpi : dpis) {
        for (const auto& theme : themes) {
            ConsentRenderConfig cfg{};
            cfg.title = L"点屿 · 使用声明与免责条款";
            cfg.summary = kConsentSummaryText;
            cfg.body = longBody;
            cfg.statusHint = kConsentStatusHint;
            cfg.declineLabel = L"不同意并退出";
            cfg.agreeLabel = L"同意并继续";
            cfg.dpiScale = dpi;
            cfg.textScale = 1.0f;
            cfg.clientW = 588.f;
            cfg.clientH = 512.f;
            cfg.scrollY = 0.f;
            cfg.light = theme.light;
            cfg.hc = theme.hc;
            cfg.focused = ConsentControlId::agree;
            cfg.focusVisible = true;

            const ConsentRenderBuffer buf = renderConsentSurfaceForTest(cfg);
            const UINT wantW = static_cast<UINT>(std::lround(cfg.clientW * dpi));
            const UINT wantH = static_cast<UINT>(std::lround(cfg.clientH * dpi));
            expect(buf.width == wantW && buf.height == wantH, "D2D/WARP consent render dimensions must match DPI");
            expect(buf.pixels.size() == static_cast<size_t>(wantW) * static_cast<size_t>(wantH) * 4u,
                   "D2D/WARP consent pixel buffer size mismatch");
            expect(buf.maxScrollY > 20.f, "long disclaimer must require vertical scrolling");

            // Check corner background pixel luminance matches theme
            const uint8_t bgB = buf.pixels[0];
            const uint8_t bgG = buf.pixels[1];
            const uint8_t bgR = buf.pixels[2];
            const double cornerLuma = 0.2126 * bgR + 0.7152 * bgG + 0.0722 * bgB;
            if (theme.hc.active) {
                expect(cornerLuma < 10.0, "high-contrast corner background should match black windowBg");
            } else if (theme.light) {
                expect(cornerLuma > 220.0, "light theme corner background should be bright");
            } else {
                expect(cornerLuma < 45.0, "dark theme corner background should be dark");
            }

            // Verify rendered frame has meaningful visual diversity (card, text, buttons, focus ring)
            size_t distinctFromBg = 0;
            for (size_t i = 0; i + 3 < buf.pixels.size(); i += 16) {
                const int dr = std::abs(static_cast<int>(buf.pixels[i + 2]) - static_cast<int>(bgR));
                const int dg = std::abs(static_cast<int>(buf.pixels[i + 1]) - static_cast<int>(bgG));
                const int db = std::abs(static_cast<int>(buf.pixels[i]) - static_cast<int>(bgB));
                if (dr + dg + db > 18) ++distinctFromBg;
            }
            expect(distinctFromBg > 500, "D2D/WARP consent frame must render distinct card, text, and button pixels");
        }
    }

    // Verify vertical scrolling updates pixels inside the document viewport
    ConsentRenderConfig topCfg{};
    topCfg.title = L"点屿 · 使用声明与免责条款";
    topCfg.summary = kConsentSummaryText;
    topCfg.body = longBody;
    topCfg.statusHint = kConsentStatusHint;
    topCfg.declineLabel = L"不同意并退出";
    topCfg.agreeLabel = L"同意并继续";
    topCfg.dpiScale = 1.0f;
    topCfg.light = false;
    topCfg.scrollY = 0.f;
    const auto topBuf = renderConsentSurfaceForTest(topCfg);
    expect(topBuf.maxScrollY > 40.f, "scroll test requires scrollable body");

    ConsentRenderConfig scrolledCfg = topCfg;
    scrolledCfg.scrollY = topBuf.maxScrollY * 0.6f;
    const auto scrolledBuf = renderConsentSurfaceForTest(scrolledCfg);
    expect(scrolledBuf.pixels.size() == topBuf.pixels.size(), "scrolled buffer size must match");
    size_t diffPixels = 0;
    for (size_t i = 0; i + 3 < topBuf.pixels.size(); i += 4) {
        if (topBuf.pixels[i] != scrolledBuf.pixels[i] || topBuf.pixels[i + 1] != scrolledBuf.pixels[i + 1] ||
            topBuf.pixels[i + 2] != scrolledBuf.pixels[i + 2]) {
            ++diffPixels;
        }
    }
    expect(diffPixels > 200, "scrolling must visibly update document viewport pixels");
}

void checkDialogTabOrderAndEnterAcceptance() {
    const DWORD mainThreadId = GetCurrentThreadId();
    std::string driverError;
    auto driver = spawnDialogDriver(mainThreadId, driverError, [](HWND dlg) {
        // Confirm legacy GDI dialog controls are gone
        expect(GetDlgItem(dlg, kConsentEditId) == nullptr, "legacy EDITTEXT control must not exist");
        expect(GetDlgItem(dlg, IDOK) == nullptr, "legacy PUSHBUTTON IDOK control must not exist");

        // Tab: document -> decline -> agree, then Enter accepts
        PostMessageW(dlg, WM_KEYDOWN, VK_TAB, 1);
        Sleep(20);
        PostMessageW(dlg, WM_KEYDOWN, VK_TAB, 1);
        Sleep(20);
        PostMessageW(dlg, WM_KEYDOWN, VK_RETURN, 1);
    });

    Text shortText = normalizeConsentLineEndings(L"Short disclaimer line 1\nLine 2");
    INT_PTR result = showConsentDialog(GetModuleHandleW(nullptr), shortText);
    driver.join();
    expect(driverError.empty(), driverError.c_str());
    expect(result == IDOK, "Tab + Tab + Enter should accept D2D consent dialog");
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
    auto driver = spawnDialogDriver(mainThreadId, driverError, [](HWND dlg) {
        // Scroll document via PageDown + End, then Tab -> Tab -> Space to accept
        PostMessageW(dlg, WM_KEYDOWN, VK_NEXT, 1);
        Sleep(15);
        PostMessageW(dlg, WM_KEYDOWN, VK_END, 1);
        Sleep(15);
        PostMessageW(dlg, WM_KEYDOWN, VK_TAB, 1);
        Sleep(20);
        PostMessageW(dlg, WM_KEYDOWN, VK_TAB, 1);
        Sleep(20);
        PostMessageW(dlg, WM_KEYDOWN, VK_SPACE, 1);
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
    auto driver =
        spawnDialogDriver(mainThreadId, driverError, [](HWND dlg) { PostMessageW(dlg, WM_KEYDOWN, VK_ESCAPE, 1); });

    bool accepted = consent(root);
    driver.join();
    expect(driverError.empty(), driverError.c_str());
    expect(!accepted, "Escape should cancel consent dialog");
    expect(!std::filesystem::exists(root / L"consent.json"), "cancelled consent must not write receipt");
}

void checkCloseButtonCancelsWithoutReceipt() {
    auto root = std::filesystem::temp_directory_path() / uniqueId(L"dotisle-consent-close-");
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
    auto driver = spawnDialogDriver(mainThreadId, driverError, [](HWND dlg) { PostMessageW(dlg, WM_CLOSE, 0, 0); });

    bool accepted = consent(root);
    driver.join();
    expect(driverError.empty(), driverError.c_str());
    expect(!accepted, "WM_CLOSE should cancel consent dialog");
    expect(!std::filesystem::exists(root / L"consent.json"), "WM_CLOSE must not write receipt");
}

} // namespace

int main() {
    winrt::init_apartment();
    island::i18n::setSystemLocaleOverrideForTest("zh-CN");
    try {
        checkLineEndingNormalization();
        checkConsentTokensWcagContrast();
        checkD2DWarpDpiAndThemes();
        checkDialogTabOrderAndEnterAcceptance();
        checkLongDisclaimerScrollSpaceAcceptanceAndReceipt();
        checkEscapeCancelsWithoutReceipt();
        checkCloseButtonCancelsWithoutReceipt();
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
