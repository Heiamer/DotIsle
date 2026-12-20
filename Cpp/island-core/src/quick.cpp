#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <shellscalingapi.h>
#include <wrl/client.h>

#include "squircle.h"
#include "quick.h"
#include "quick_bar_model.h"
#include "layered_window.h"
#include "store.h"
#include "uia_focus.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace island {

using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kQuickBarWindowClass[] = L"DotIsle.QuickReminder.Bar";
constexpr UINT_PTR kQuickBarAnimTimerId = 1u;

double quickMonotonicSeconds() noexcept {
    static const auto kStart = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - kStart).count();
}

D2D1_RECT_F toD2dRect(const quick_bar::RectF& r) noexcept {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}

a11y::DipRect toDipRect(const quick_bar::RectF& r) noexcept {
    return a11y::DipRect{r.left, r.top, r.width(), r.height()};
}

D2D1_COLOR_F rgbAlpha(uint32_t rgb, float alpha) noexcept {
    return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xFFu) / 255.f, static_cast<float>((rgb >> 8) & 0xFFu) / 255.f,
                        static_cast<float>(rgb & 0xFFu) / 255.f, std::clamp(alpha, 0.f, 1.f));
}

HMONITOR activeMonitor() noexcept {
    POINT cursor{};
    if (GetCursorPos(&cursor)) {
        if (HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST)) return mon;
    }
    if (HWND fg = GetForegroundWindow()) {
        if (HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST)) return mon;
    }
    return MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

UINT dpiForMonitor(HMONITOR mon) noexcept {
    if (mon) {
        UINT dx = 96, dy = 96;
        if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
            return dx;
        }
    }
    return 96u;
}

quick_bar::WorkAreaI workAreaForMonitor(HMONITOR mon) noexcept {
    MONITORINFO mi{sizeof(mi)};
    if (mon && GetMonitorInfoW(mon, &mi)) {
        return {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
    }
    return {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
}

} // namespace

Shortcut Shortcut::parse(View text) {
    Shortcut result;
    if (text.empty()) return result;
    const auto invalid = [] {
        return i18n::trError("shortcut.errInvalid", i18n::isEnglish()
                                                        ? L"Use a modifier + letter, digit, or F1–F24 (e.g. Ctrl+Alt+R)"
                                                        : L"请输入修饰键加字母、数字或 F1–F24，例如 Ctrl+Alt+R");
    };
    if (text.size() > 64) throw invalid();
    Text letter;
    for (;;) {
        auto separator = text.find(L'+');
        auto part = clean(Text(text.substr(0, separator)), 64);
        if (part.empty()) throw invalid();
        for (auto& unit : part)
            if (unit >= L'a' && unit <= L'z') unit -= 32;
        if (part == L"CTRL" || part == L"CONTROL")
            result.modifiers |= MOD_CONTROL;
        else if (part == L"ALT")
            result.modifiers |= MOD_ALT;
        else if (part == L"SHIFT")
            result.modifiers |= MOD_SHIFT;
        else if (part == L"WIN" || part == L"WINDOWS" || part == L"SUPER" || part == L"META")
            result.modifiers |= MOD_WIN;
        else {
            if (result.key) throw invalid();
            if (part.size() == 1 && ((part[0] >= L'A' && part[0] <= L'Z') || (part[0] >= L'0' && part[0] <= L'9'))) {
                result.key = part.front();
                letter = part;
            } else {
                if (!part.starts_with(L'F') || part.find_first_not_of(L"0123456789", 1) != Text::npos) throw invalid();
                auto number = std::wcstoul(part.c_str() + 1, nullptr, 10);
                if (number < 1 || number > 24) throw invalid();
                result.key = VK_F1 + number - 1;
                letter = L"F" + std::to_wstring(number);
            }
        }
        if (separator == View::npos) break;
        text.remove_prefix(separator + 1);
    }
    if (!result.modifiers || !result.key) throw invalid();
    if (result.modifiers & MOD_CONTROL) result.label += L"Ctrl+";
    if (result.modifiers & MOD_ALT) result.label += L"Alt+";
    if (result.modifiers & MOD_SHIFT) result.label += L"Shift+";
    if (result.modifiers & MOD_WIN) result.label += L"Win+";
    result.label += letter;
    return result;
}

QuickBinding::~QuickBinding() {
    for (auto& entry : slots) {
        if (entry.registered) {
            UnregisterHotKey(nullptr, entry.registered);
            entry.registered = 0;
        }
    }
}

void QuickBinding::change(HotkeySlot slot, Shortcut next) {
    auto index = static_cast<size_t>(slot);
    if (index >= slots.size()) return;
    auto& entry = slots[index];
    if (entry.shortcut.label == next.label) return;
    if (next.key) {
        for (size_t i = 0; i < slots.size(); ++i) {
            if (i != index && slots[i].registered && slots[i].shortcut.label == next.label) {
                throw i18n::trError("shortcut.errOccupied", i18n::isEnglish()
                                                                ? L"This shortcut is already used by another action"
                                                                : L"该快捷键已被其他功能占用，请更换组合");
            }
        }
    }
    int base = 80 + static_cast<int>(index) * 2;
    int nextId = next.key ? (entry.registered == base ? base + 1 : base) : 0;
    if (nextId) {
        requireTr(RegisterHotKey(nullptr, nextId, next.modifiers | MOD_NOREPEAT, next.key) != FALSE,
                  "shortcut.errUnavailable",
                  i18n::isEnglish() ? L"Global shortcut is already in use or unavailable"
                                    : L"全局快捷键已占用或不可用");
    }
    if (entry.registered) UnregisterHotKey(nullptr, entry.registered);
    entry.registered = nextId;
    entry.shortcut = std::move(next);
}

unsigned QuickBinding::poll() {
    MSG message{};
    unsigned hits = 0;
    while (PeekMessageW(&message, HWND(-1), WM_HOTKEY, WM_HOTKEY, PM_REMOVE)) {
        UINT mods = static_cast<UINT>(LOWORD(message.lParam)) & ~static_cast<UINT>(MOD_NOREPEAT);
        UINT vk = static_cast<UINT>(HIWORD(message.lParam));
        for (size_t i = 0; i < slots.size(); ++i) {
            const auto& entry = slots[i];
            if (entry.registered && message.wParam == static_cast<WPARAM>(entry.registered) &&
                vk == entry.shortcut.key && mods == entry.shortcut.modifiers) {
                hits |= (1u << static_cast<unsigned>(i));
            }
        }
    }
    return hits;
}

bool QuickBinding::pressed() {
    return (poll() & bit(HotkeySlot::quickReminder)) != 0;
}

bool QuickBinding::active(HotkeySlot slot) const {
    auto index = static_cast<size_t>(slot);
    return index < slots.size() && slots[index].registered != 0;
}

int QuickBinding::id(HotkeySlot slot) const {
    auto index = static_cast<size_t>(slot);
    return index < slots.size() ? slots[index].registered : 0;
}

struct QuickDialog::Impl {
    Settings& settings;
    HWND hwnd = nullptr;
    HWND priorForeground = nullptr;
    quick_bar::QuickBarState state{};
    quick_bar::QuickBarLayout layout{};
    quick_bar::QuickBarOpenAnim openAnim{};
    a11y::SurfaceUiaHost uia{};

    ComPtr<ID2D1Factory1> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<IWICImagingFactory> wic;
    std::vector<uint8_t> pixels;

    HMONITOR monitor = nullptr;
    float dpiScale = 1.f;
    int winX = 0;
    int winY = 0;
    UINT winPxW = 0;
    UINT winPxH = 0;
    bool darkTheme = true;
    bool imeComposing = false;
    bool trackingMouse = false;
    quick_bar::HitTarget hovered = quick_bar::HitTarget::None;
    quick_bar::HitTarget pressed = quick_bar::HitTarget::None;
    quick_bar::HitTarget focusedControl = quick_bar::HitTarget::Input;

    explicit Impl(Settings& owner) : settings(owner) {}

    bool ensureGraphics() {
        if (!d2d) {
            D2D1_FACTORY_OPTIONS opts{};
            if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                                         reinterpret_cast<void**>(d2d.ReleaseAndGetAddressOf())))) {
                return false;
            }
        }
        if (!dw) {
            if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                           reinterpret_cast<IUnknown**>(dw.ReleaseAndGetAddressOf())))) {
                return false;
            }
        }
        if (!wic) {
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(wic.ReleaseAndGetAddressOf())))) {
                return false;
            }
        }
        return true;
    }

    ComPtr<IDWriteTextFormat> makeFormat(float sizeDip, DWRITE_FONT_WEIGHT weight,
                                         DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                                         bool wrap = false) const {
        ComPtr<IDWriteTextFormat> fmt;
        if (!dw) return fmt;
        if (FAILED(dw->CreateTextFormat(i18n::uiFontFamily(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, sizeDip, i18n::dwriteLocale(), &fmt))) {
            return {};
        }
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            ComPtr<IDWriteInlineObject> ellipsis;
            if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsis)) && ellipsis) {
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, ellipsis.Get());
            }
        }
        return fmt;
    }

    float measurePrefixWidthDip(std::wstring_view text, size_t count) const {
        if (!dw || count == 0 || text.empty()) return 0.f;
        const size_t n = std::min(count, text.size());
        auto fmt = makeFormat(13.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, false);
        if (!fmt) return 0.f;
        ComPtr<IDWriteTextLayout> tl;
        if (FAILED(dw->CreateTextLayout(text.data(), static_cast<UINT32>(n), fmt.Get(), 4096.f, 36.f, &tl))) {
            return 0.f;
        }
        DWRITE_TEXT_METRICS tm{};
        if (FAILED(tl->GetMetrics(&tm))) return 0.f;
        return tm.widthIncludingTrailingWhitespace;
    }

    void updateLayoutAndPosition() {
        layout = quick_bar::QuickBarLayout::build(!state.statusMessage.empty());
        winPxW = std::max<UINT>(1u, static_cast<UINT>(std::ceil(layout.widthDip * dpiScale)));
        winPxH = std::max<UINT>(1u, static_cast<UINT>(std::ceil(layout.heightDip * dpiScale)));
        const auto pos = quick_bar::centerInWorkArea(static_cast<long>(winPxW), static_cast<long>(winPxH),
                                                     workAreaForMonitor(monitor));
        winX = static_cast<int>(pos.x);
        winY = static_cast<int>(pos.y);
    }

    void updateImePosition() {
        if (!hwnd) return;
        HIMC imc = ImmGetContext(hwnd);
        if (!imc) return;
        const float textW = measurePrefixWidthDip(state.inputText, state.caret);
        const float caretDipX = std::clamp(layout.inputRect.left + 12.f + textW, layout.inputRect.left + 10.f,
                                           layout.inputRect.right - 10.f);
        COMPOSITIONFORM cf{};
        cf.dwStyle = CFS_POINT;
        cf.ptCurrentPos.x = static_cast<LONG>(std::lround(caretDipX * dpiScale));
        cf.ptCurrentPos.y = static_cast<LONG>(std::lround((layout.inputRect.bottom + 2.f) * dpiScale));
        ImmSetCompositionWindow(imc, &cf);
        ImmReleaseContext(hwnd, imc);
    }

    void syncUia() {
        if (!hwnd) return;
        uia.attach(hwnd);
        const auto s = quick_bar::QuickBarStrings::current();
        a11y::A11yTreeSnapshot snap{};
        snap.surface = a11y::SurfaceKind::MainIsland;
        snap.rootName = s.title;
        snap.rootRole = a11y::A11yRole::Pane;
        snap.statusText = state.statusMessage;
        snap.interactive = true;
        snap.liveStatus = !state.statusMessage.empty();
        snap.dpiScale = dpiScale;
        snap.screenOriginX = winX;
        snap.screenOriginY = winY;
        snap.rootBounds = a11y::DipRect{0.f, 0.f, layout.widthDip, layout.heightDip};

        {
            a11y::A11yNode input{};
            input.id = L"quick_input";
            input.name = s.inputName;
            input.value = state.inputText;
            input.helpText = state.statusMessage.empty() ? s.placeholder : state.statusMessage;
            input.role = a11y::A11yRole::Document;
            input.patterns = a11y::kPatternValue;
            input.valueReadOnly = state.busy;
            input.bounds = toDipRect(layout.inputRect);
            input.cornerRadius = 10.f;
            input.enabled = !state.busy;
            input.focusable = !state.busy;
            snap.nodes.push_back(std::move(input));
        }
        {
            a11y::A11yNode cancelBtn{};
            cancelBtn.id = L"quick_cancel";
            cancelBtn.name = s.cancel;
            cancelBtn.role = a11y::A11yRole::Button;
            cancelBtn.patterns = a11y::kPatternInvoke;
            cancelBtn.bounds = toDipRect(layout.cancelBtnRect);
            cancelBtn.cornerRadius = 8.f;
            cancelBtn.enabled = true;
            cancelBtn.focusable = true;
            snap.nodes.push_back(std::move(cancelBtn));
        }
        {
            a11y::A11yNode submitBtn{};
            submitBtn.id = L"quick_submit";
            submitBtn.name = state.primaryButtonLabel();
            submitBtn.role = a11y::A11yRole::Button;
            submitBtn.patterns = a11y::kPatternInvoke;
            submitBtn.bounds = toDipRect(layout.submitBtnRect);
            submitBtn.cornerRadius = 8.f;
            submitBtn.enabled = !state.busy;
            submitBtn.focusable = !state.busy;
            snap.nodes.push_back(std::move(submitBtn));
        }

        uia.syncSnapshot(std::move(snap));
        uia.setCallbacks({.onInvoke =
                              [this](const std::wstring& id) {
                                  if (id == L"quick_cancel") {
                                      close(true);
                                      return true;
                                  }
                                  if (id == L"quick_submit") {
                                      submit();
                                      return true;
                                  }
                                  return false;
                              },
                          .onSetFocus =
                              [this](const std::wstring& id) {
                                  if (id == L"quick_input")
                                      focusedControl = quick_bar::HitTarget::Input;
                                  else if (id == L"quick_cancel")
                                      focusedControl = quick_bar::HitTarget::CancelButton;
                                  else if (id == L"quick_submit")
                                      focusedControl = quick_bar::HitTarget::SubmitButton;
                                  uia.state().setFocusById(id);
                                  uia.notifyFocusChanged();
                                  render();
                                  return true;
                              }});
    }

    void render() {
        if (!hwnd || !ensureGraphics() || winPxW == 0 || winPxH == 0) return;
        ComPtr<IWICBitmap> bmp;
        if (FAILED(wic->CreateBitmap(winPxW, winPxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp))) {
            return;
        }
        const D2D1_RENDER_TARGET_PROPERTIES props =
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                         96.f * dpiScale, 96.f * dpiScale);
        ComPtr<ID2D1RenderTarget> rt;
        if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) return;
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush))) return;

        const double nowSec = quickMonotonicSeconds();
        const float animAlpha = std::clamp(openAnim.alpha(nowSec), 0.f, 1.f);
        const float animScale = openAnim.scale(nowSec);
        const auto& pal = dotisle::tokens60::palette(darkTheme);
        const auto strings = quick_bar::QuickBarStrings::current();

        const float w = layout.widthDip;
        const float h = layout.heightDip;
        const D2D1_RECT_F shellRc = D2D1::RectF(1.f, 1.f, w - 1.f, h - 1.f);
        const float outerRadius = dotisle::tokens60::kRadiusCard;
        auto shell = dotisle::geometry::createD2DSquircle<ComPtr<ID2D1PathGeometry>>(d2d.Get(), shellRc, outerRadius);

        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        if (std::abs(animScale - 1.f) > 1e-4f) {
            rt->SetTransform(D2D1::Matrix3x2F::Scale(animScale, animScale, D2D1::Point2F(w * 0.5f, h * 0.5f)));
        }

        // Shell background & border
        const auto shellBorder = quick_bar::quickBarSurfaceBorder(pal);
        if (shell) {
            brush->SetColor(rgbAlpha(pal.bgSurface, 0.98f * animAlpha));
            rt->FillGeometry(shell.Get(), brush.Get());
            brush->SetColor(rgbAlpha(shellBorder.rgb, shellBorder.alpha * animAlpha));
            rt->DrawGeometry(shell.Get(), brush.Get(), 1.f);
        } else {
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(shellRc, outerRadius, outerRadius);
            brush->SetColor(rgbAlpha(pal.bgSurface, 0.98f * animAlpha));
            rt->FillRoundedRectangle(rr, brush.Get());
            brush->SetColor(rgbAlpha(shellBorder.rgb, shellBorder.alpha * animAlpha));
            rt->DrawRoundedRectangle(rr, brush.Get(), 1.f);
        }

        auto fmtTitle = makeFormat(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto fmtInput = makeFormat(13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        auto fmtStatus = makeFormat(12.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        auto fmtHint = makeFormat(11.f, DWRITE_FONT_WEIGHT_NORMAL);
        auto fmtBtn = makeFormat(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto fmtGlyph = makeFormat(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);

        // Header title & close button
        if (fmtTitle) {
            brush->SetColor(rgbAlpha(pal.textPrimary, animAlpha));
            rt->DrawTextW(strings.title.c_str(), static_cast<UINT32>(strings.title.size()), fmtTitle.Get(),
                          toD2dRect(layout.headerRect), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        {
            const D2D1_RECT_F cb = toD2dRect(layout.closeBtnRect);
            if (hovered == quick_bar::HitTarget::CloseButton || pressed == quick_bar::HitTarget::CloseButton) {
                brush->SetColor(rgbAlpha(pal.bgRowHover.rgb,
                                         (pressed == quick_bar::HitTarget::CloseButton ? 0.16f : 0.09f) * animAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(cb, 11.f, 11.f), brush.Get());
            }
            if (fmtGlyph) {
                brush->SetColor(rgbAlpha(pal.textSecondary, animAlpha));
                rt->DrawTextW(L"\u00D7", 1, fmtGlyph.Get(), cb, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        // Input box
        {
            const D2D1_RECT_F inRc = toD2dRect(layout.inputRect);
            brush->SetColor(rgbAlpha(pal.bgInset, animAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(inRc, 10.f, 10.f), brush.Get());

            const bool inputFocused = (focusedControl == quick_bar::HitTarget::Input) && !state.busy;
            const auto unfocusedBorder = quick_bar::quickBarUnfocusedInputBorder(pal);
            const uint32_t borderRgb =
                state.hasError ? pal.semCritical : (inputFocused ? pal.accent : unfocusedBorder.rgb);
            const float borderA = (state.hasError || inputFocused ? 0.92f : unfocusedBorder.alpha) * animAlpha;
            brush->SetColor(rgbAlpha(borderRgb, borderA));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(inRc, 10.f, 10.f), brush.Get(), inputFocused ? 1.5f : 1.f);

            const D2D1_RECT_F textRc = D2D1::RectF(inRc.left + 12.f, inRc.top, inRc.right - 12.f, inRc.bottom);
            const std::wstring displayed = state.displayInputText();
            const float textAvailW = std::max(16.f, textRc.right - textRc.left);
            const float prefixW = measurePrefixWidthDip(state.inputText, state.caret);
            const float compW = state.compositionText.empty()
                                    ? 0.f
                                    : measurePrefixWidthDip(state.compositionText, state.compositionText.size());
            const float scrollX = std::max(0.f, prefixW + compW - textAvailW + 10.f);

            rt->PushAxisAlignedClip(textRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            if (displayed.empty()) {
                if (fmtInput) {
                    const auto placeholderCol = quick_bar::quickBarPlaceholderColor(pal);
                    brush->SetColor(rgbAlpha(placeholderCol.rgb, placeholderCol.alpha * animAlpha));
                    rt->DrawTextW(strings.placeholder.c_str(), static_cast<UINT32>(strings.placeholder.size()),
                                  fmtInput.Get(), textRc, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            } else {
                if (state.selectAll) {
                    const float fullW = std::min(textAvailW, measurePrefixWidthDip(displayed, displayed.size()));
                    brush->SetColor(rgbAlpha(pal.accent, 0.28f * animAlpha));
                    rt->FillRoundedRectangle(
                        D2D1::RoundedRect(
                            D2D1::RectF(textRc.left, textRc.top + 6.f, textRc.left + fullW + 2.f, textRc.bottom - 6.f),
                            4.f, 4.f),
                        brush.Get());
                }
                if (fmtInput) {
                    const D2D1_RECT_F scrolledRc =
                        D2D1::RectF(textRc.left - scrollX, textRc.top, textRc.right + 4096.f, textRc.bottom);
                    brush->SetColor(rgbAlpha(state.busy ? pal.textTertiary : pal.textPrimary, animAlpha));
                    rt->DrawTextW(displayed.c_str(), static_cast<UINT32>(displayed.size()), fmtInput.Get(), scrolledRc,
                                  brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
                }
                if (!state.compositionText.empty()) {
                    const float ux0 = textRc.left + prefixW - scrollX;
                    const float ux1 = ux0 + compW;
                    const float uy = textRc.bottom - 7.f;
                    brush->SetColor(rgbAlpha(pal.accent, 0.9f * animAlpha));
                    rt->DrawLine(D2D1::Point2F(ux0, uy), D2D1::Point2F(ux1, uy), brush.Get(), 1.5f);
                }
            }
            if (inputFocused && !state.selectAll) {
                const float caretX = textRc.left + prefixW + compW - scrollX;
                brush->SetColor(rgbAlpha(pal.accent, animAlpha));
                rt->DrawLine(D2D1::Point2F(caretX, textRc.top + 8.f), D2D1::Point2F(caretX, textRc.bottom - 8.f),
                             brush.Get(), 1.5f);
            }
            rt->PopAxisAlignedClip();
        }

        // Status / parsed preview / error message
        if (!state.statusMessage.empty() && !layout.statusRect.empty() && fmtStatus) {
            const uint32_t msgColor = state.hasError         ? pal.semCritical
                                      : !state.token.empty() ? pal.semHealth
                                                             : pal.textSecondary;
            brush->SetColor(rgbAlpha(msgColor, animAlpha));
            rt->DrawTextW(state.statusMessage.c_str(), static_cast<UINT32>(state.statusMessage.size()), fmtStatus.Get(),
                          toD2dRect(layout.statusRect), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        // Footer hint
        if (fmtHint && !layout.hintRect.empty()) {
            brush->SetColor(rgbAlpha(pal.textTertiary, 0.9f * animAlpha));
            rt->DrawTextW(strings.hintKeys.c_str(), static_cast<UINT32>(strings.hintKeys.size()), fmtHint.Get(),
                          toD2dRect(layout.hintRect), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        // Cancel button
        {
            const D2D1_RECT_F rc = toD2dRect(layout.cancelBtnRect);
            const bool isHov = hovered == quick_bar::HitTarget::CancelButton;
            const bool isPrs = pressed == quick_bar::HitTarget::CancelButton;
            brush->SetColor(rgbAlpha(pal.bgInset, animAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.f, 8.f), brush.Get());
            if (isHov || isPrs) {
                brush->SetColor(rgbAlpha(pal.bgRowHover.rgb, (isPrs ? 0.16f : 0.09f) * animAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.f, 8.f), brush.Get());
            }
            const auto cancelBorder = quick_bar::quickBarCancelBorder(pal);
            brush->SetColor(rgbAlpha(cancelBorder.rgb, cancelBorder.alpha * animAlpha));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(rc, 8.f, 8.f), brush.Get(), 1.f);
            if (fmtBtn) {
                brush->SetColor(rgbAlpha(pal.textPrimary, animAlpha));
                rt->DrawTextW(strings.cancel.c_str(), static_cast<UINT32>(strings.cancel.size()), fmtBtn.Get(), rc,
                              brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        // Submit (Parse / Confirm) button
        {
            const D2D1_RECT_F rc = toD2dRect(layout.submitBtnRect);
            const bool isHov = !state.busy && hovered == quick_bar::HitTarget::SubmitButton;
            const bool isPrs = !state.busy && pressed == quick_bar::HitTarget::SubmitButton;
            const uint32_t bgRgb = !state.token.empty() ? pal.semHealth : pal.accent;
            const float bgAlpha = (state.busy ? 0.45f : (isPrs ? 0.84f : (isHov ? 0.94f : 1.0f))) * animAlpha;
            brush->SetColor(rgbAlpha(bgRgb, bgAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.f, 8.f), brush.Get());
            const std::wstring btnLabel = state.primaryButtonLabel();
            if (fmtBtn) {
                brush->SetColor(rgbAlpha(pal.accentTextOn, animAlpha));
                rt->DrawTextW(btnLabel.c_str(), static_cast<UINT32>(btnLabel.size()), fmtBtn.Get(), rc, brush.Get(),
                              D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        if (focusedControl == quick_bar::HitTarget::CancelButton ||
            focusedControl == quick_bar::HitTarget::SubmitButton) {
            const auto& r =
                (focusedControl == quick_bar::HitTarget::CancelButton) ? layout.cancelBtnRect : layout.submitBtnRect;
            a11y::drawFocusRing(rt.Get(), brush.Get(), toDipRect(r), 8.f, a11y::cachedSystemFocusRingStyle());
        }

        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        if (FAILED(rt->EndDraw())) return;

        pixels.resize(static_cast<size_t>(winPxW) * winPxH * 4);
        if (SUCCEEDED(bmp->CopyPixels(nullptr, winPxW * 4, static_cast<UINT>(pixels.size()), pixels.data()))) {
            presentLayered(hwnd, winX, winY, winPxW, winPxH, pixels);
        }
    }

    void submit() {
        if (state.busy || !hwnd) return;
        const auto strings = quick_bar::QuickBarStrings::current();
        try {
            const bool isParse = state.token.empty();
            if (!settings.send(isParse ? L"quickParse" : L"quickSave", isParse ? state.inputText : state.token,
                               ++state.request)) {
                state.statusMessage = strings.busy;
                state.hasError = true;
                updateLayoutAndPosition();
                syncUia();
                render();
                return;
            }
            state.busy = true;
            state.hasError = false;
            syncUia();
            render();
        } catch (...) {
            state.busy = false;
            state.statusMessage = strings.submitFailed;
            state.hasError = true;
            updateLayoutAndPosition();
            syncUia();
            render();
        }
    }

    void receive() {
        auto reply = settings.quickReply.exchange(nullptr);
        if (!reply || !hwnd || reply->request != state.request) return;
        state.busy = false;
        if (reply->saved) {
            close(true);
            return;
        }
        state.token = reply->token;
        state.statusMessage = reply->message;
        state.hasError = state.token.empty() && !state.statusMessage.empty();
        focusedControl = state.token.empty() ? quick_bar::HitTarget::Input : quick_bar::HitTarget::SubmitButton;
        updateLayoutAndPosition();
        syncUia();
        if (IsWindowVisible(hwnd)) {
            uia.state().setFocusById(state.token.empty() ? L"quick_input" : L"quick_submit");
            uia.notifyFocusChanged();
            if (!state.statusMessage.empty()) {
                uia.announce(state.statusMessage, state.hasError, L"DotIsleQuickReminder");
            }
            render();
        }
    }

    void close(bool restoreFocus) {
        if (!hwnd) return;
        KillTimer(hwnd, kQuickBarAnimTimerId);
        uia.state().exitFocusMode();
        uia.disconnect();
        HWND toDestroy = std::exchange(hwnd, nullptr);
        DestroyWindow(toDestroy);
        state.reset();
        ++state.request;
        HWND prev = std::exchange(priorForeground, nullptr);
        if (restoreFocus && prev && IsWindow(prev)) {
            SetForegroundWindow(prev);
        }
    }

    void handleKeyDown(WPARAM wp) {
        if (wp == VK_ESCAPE) {
            close(true);
            return;
        }
        if (const auto action =
                quick_bar::resolveButtonActivationKey(focusedControl, static_cast<uint32_t>(wp), imeComposing);
            action != quick_bar::KeyAction::None) {
            if (action == quick_bar::KeyAction::Close) {
                close(true);
            } else if (action == quick_bar::KeyAction::Submit) {
                submit();
            }
            return;
        }
        if (wp == VK_TAB) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (focusedControl == quick_bar::HitTarget::Input) {
                focusedControl = shift ? quick_bar::HitTarget::SubmitButton : quick_bar::HitTarget::CancelButton;
            } else if (focusedControl == quick_bar::HitTarget::CancelButton) {
                focusedControl = shift ? quick_bar::HitTarget::Input : quick_bar::HitTarget::SubmitButton;
            } else {
                focusedControl = shift ? quick_bar::HitTarget::CancelButton : quick_bar::HitTarget::Input;
            }
            const wchar_t* focusId = focusedControl == quick_bar::HitTarget::Input          ? L"quick_input"
                                     : focusedControl == quick_bar::HitTarget::CancelButton ? L"quick_cancel"
                                                                                            : L"quick_submit";
            uia.state().setFocusById(focusId);
            uia.notifyFocusChanged();
            render();
            return;
        }
        if (focusedControl != quick_bar::HitTarget::Input || state.busy) return;

        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (ctrl && (wp == 'A' || wp == 'a')) {
            state.selectAll = !state.inputText.empty();
            state.caret = state.inputText.size();
            render();
            return;
        }
        if (ctrl && (wp == 'C' || wp == 'c' || wp == 'X' || wp == 'x')) {
            if (!state.inputText.empty() && OpenClipboard(hwnd)) {
                EmptyClipboard();
                const size_t bytes = (state.inputText.size() + 1) * sizeof(wchar_t);
                if (HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                    if (void* p = GlobalLock(hMem)) {
                        std::memcpy(p, state.inputText.c_str(), bytes);
                        GlobalUnlock(hMem);
                        if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
                            GlobalFree(hMem);
                        }
                    } else {
                        GlobalFree(hMem);
                    }
                }
                CloseClipboard();
                if (wp == 'X' || wp == 'x') {
                    state.setInputText(L"");
                    updateLayoutAndPosition();
                    syncUia();
                    render();
                }
            }
            return;
        }
        if (ctrl && (wp == 'V' || wp == 'v')) {
            if (OpenClipboard(hwnd)) {
                if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
                    if (const auto* raw = static_cast<const wchar_t*>(GlobalLock(hData))) {
                        std::wstring pasted(raw);
                        GlobalUnlock(hData);
                        state.insertText(pasted);
                        updateLayoutAndPosition();
                        syncUia();
                        updateImePosition();
                        render();
                    }
                }
                CloseClipboard();
            }
            return;
        }

        if (wp == VK_BACK) {
            if (ctrl) {
                state.deleteWordBackward();
            } else {
                state.backspace();
            }
            updateLayoutAndPosition();
            syncUia();
            updateImePosition();
            render();
        } else if (wp == VK_DELETE) {
            state.delForward();
            updateLayoutAndPosition();
            syncUia();
            updateImePosition();
            render();
        } else if (wp == VK_LEFT) {
            state.moveCaretLeft();
            updateImePosition();
            render();
        } else if (wp == VK_RIGHT) {
            state.moveCaretRight();
            updateImePosition();
            render();
        } else if (wp == VK_HOME) {
            state.moveCaretHome();
            updateImePosition();
            render();
        } else if (wp == VK_END) {
            state.moveCaretEnd();
            updateImePosition();
            render();
        }
    }

    void handleChar(WPARAM wp) {
        const wchar_t ch = static_cast<wchar_t>(wp);
        if (quick_bar::shouldIgnoreCharInput(focusedControl, ch, state.busy)) return;
        if (focusedControl != quick_bar::HitTarget::Input) {
            focusedControl = quick_bar::HitTarget::Input;
        }
        state.insertText(std::wstring_view(&ch, 1));
        updateLayoutAndPosition();
        syncUia();
        updateImePosition();
        render();
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        if (msg == WM_GETOBJECT) {
            LRESULT out = 0;
            if (self->uia.handleGetObject(hwnd, wp, lp, out)) return out;
        }

        switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                if (self->hovered == quick_bar::HitTarget::Input) {
                    SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                } else if (self->hovered != quick_bar::HitTarget::None) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                } else {
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                }
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE: {
            if (!self->trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->trackingMouse = true;
            }
            const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            const auto hit = self->layout.hitTest(dipX, dipY);
            if (hit != self->hovered) {
                self->hovered = hit;
                self->render();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->trackingMouse = false;
            self->hovered = quick_bar::HitTarget::None;
            self->pressed = quick_bar::HitTarget::None;
            self->render();
            return 0;
        case WM_LBUTTONDOWN: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            self->pressed = self->layout.hitTest(dipX, dipY);
            if (self->pressed == quick_bar::HitTarget::Input) {
                self->focusedControl = quick_bar::HitTarget::Input;
                self->state.selectAll = false;
                self->state.caret = self->state.inputText.size();
                self->updateImePosition();
            }
            self->render();
            return 0;
        }
        case WM_LBUTTONUP: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            const auto hit = self->layout.hitTest(dipX, dipY);
            const auto prev = self->pressed;
            self->pressed = quick_bar::HitTarget::None;
            if (hit == prev) {
                if (hit == quick_bar::HitTarget::CloseButton || hit == quick_bar::HitTarget::CancelButton) {
                    self->close(true);
                    return 0;
                }
                if (hit == quick_bar::HitTarget::SubmitButton) {
                    self->submit();
                    return 0;
                }
            }
            self->render();
            return 0;
        }
        case WM_KEYDOWN:
            self->handleKeyDown(wp);
            return 0;
        case WM_CHAR:
            self->handleChar(wp);
            return 0;
        case WM_IME_STARTCOMPOSITION:
            self->imeComposing = true;
            self->focusedControl = quick_bar::HitTarget::Input;
            self->updateImePosition();
            return 0;
        case WM_IME_COMPOSITION: {
            HIMC imc = ImmGetContext(hwnd);
            if (imc) {
                if (lp & GCS_RESULTSTR) {
                    const LONG bytes = ImmGetCompositionStringW(imc, GCS_RESULTSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring committed(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                        ImmGetCompositionStringW(imc, GCS_RESULTSTR, committed.data(), static_cast<DWORD>(bytes));
                        self->state.commitComposition(committed);
                        self->updateLayoutAndPosition();
                        self->syncUia();
                    }
                }
                if (lp & GCS_COMPSTR) {
                    const LONG bytes = ImmGetCompositionStringW(imc, GCS_COMPSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring comp(static_cast<size_t>(bytes) / sizeof(wchar_t), L'\0');
                        ImmGetCompositionStringW(imc, GCS_COMPSTR, comp.data(), static_cast<DWORD>(bytes));
                        self->state.setComposition(comp);
                    } else {
                        self->state.setComposition(L"");
                    }
                }
                ImmReleaseContext(hwnd, imc);
                self->updateImePosition();
                self->render();
            }
            return 0;
        }
        case WM_IME_ENDCOMPOSITION:
            self->imeComposing = false;
            self->state.setComposition(L"");
            self->render();
            return 0;
        case WM_TIMER:
            if (wp == kQuickBarAnimTimerId) {
                const double nowSec = quickMonotonicSeconds();
                self->openAnim.settleIfDone(nowSec);
                self->render();
                if (!self->openAnim.active(nowSec)) {
                    KillTimer(hwnd, kQuickBarAnimTimerId);
                }
                return 0;
            }
            break;
        case WM_DPICHANGED: {
            const UINT newDpi = HIWORD(wp);
            if (newDpi > 0) {
                self->dpiScale = static_cast<float>(newDpi) / 96.f;
                self->updateLayoutAndPosition();
                self->syncUia();
                self->render();
            }
            return 0;
        }
        case WM_CLOSE:
            self->close(true);
            return 0;
        case WM_NCDESTROY:
            KillTimer(hwnd, kQuickBarAnimTimerId);
            self->hwnd = nullptr;
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static void ensureClassRegistered() {
        static bool registered = false;
        if (registered) return;
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = wndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kQuickBarWindowClass;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            registered = true;
        }
    }
};

QuickDialog::QuickDialog(Settings& owner) : impl(std::make_unique<Impl>(owner)) {}

QuickDialog::~QuickDialog() {
    close(false);
}

HWND QuickDialog::open(bool show, bool darkTheme, bool animationEnabled, bool reduceMotionEnabled,
                       bool persistentReducedMotion) {
    impl->darkTheme = darkTheme;
    if (!impl->hwnd) {
        Impl::ensureClassRegistered();
        impl->priorForeground = GetForegroundWindow();
        impl->monitor = activeMonitor();
        impl->dpiScale = static_cast<float>(dpiForMonitor(impl->monitor)) / 96.f;
        impl->state.reset();
        impl->focusedControl = quick_bar::HitTarget::Input;
        impl->updateLayoutAndPosition();

        const DWORD exStyle = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
        impl->hwnd =
            CreateWindowExW(exStyle, kQuickBarWindowClass, quick_bar::QuickBarStrings::current().title.c_str(),
                            WS_POPUP, impl->winX, impl->winY, static_cast<int>(impl->winPxW),
                            static_cast<int>(impl->winPxH), nullptr, nullptr, GetModuleHandleW(nullptr), impl.get());
        if (!impl->hwnd) return nullptr;
    }

    const double nowSec = quickMonotonicSeconds();
    impl->openAnim.startOpen(nowSec, animationEnabled, reduceMotionEnabled, persistentReducedMotion);
    impl->syncUia();
    impl->uia.state().enterFocusMode(L"quick_input");

    if (show) {
        impl->render();
        ShowWindow(impl->hwnd, SW_SHOWNORMAL);
        SetForegroundWindow(impl->hwnd);
        SetFocus(impl->hwnd);
        impl->updateImePosition();
        impl->uia.notifyFocusChanged();
        if (impl->openAnim.active(nowSec)) {
            SetTimer(impl->hwnd, kQuickBarAnimTimerId, 16u, nullptr);
        }
    }
    return impl->hwnd;
}

void QuickDialog::close(bool restoreFocus) {
    impl->close(restoreFocus);
}

void QuickDialog::receive() {
    impl->receive();
}

bool QuickDialog::translate(MSG& message) noexcept {
    (void)message;
    return false;
}

void QuickDialog::setInputTextForTest(std::wstring_view text) {
    impl->state.setInputText(text);
    impl->updateLayoutAndPosition();
    if (impl->hwnd && IsWindowVisible(impl->hwnd)) {
        impl->syncUia();
        impl->render();
    }
}

void QuickDialog::submitForTest() {
    impl->submit();
}

std::wstring QuickDialog::statusTextForTest() const {
    return impl->state.statusMessage;
}

std::wstring QuickDialog::buttonTextForTest() const {
    return impl->state.primaryButtonLabel();
}

bool QuickDialog::isOpen() const noexcept {
    return impl->hwnd != nullptr && IsWindow(impl->hwnd);
}

} // namespace island
