#include "consent.h"
#include "i18n.h"
#include "a11y_policy.h"
#include "uia_focus.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include "text_scale.h"
#include "accessible_palette.h"
#include <bcrypt.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>
#include "tokens60.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <cwchar>
#include <vector>

namespace island {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kMsgConsentTextScaleChanged = WM_APP + 41;
constexpr float kBaseClientW = 588.f;
constexpr float kBaseClientH = 512.f;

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

void applyConsentDialogTheme(HWND hwnd, bool light, const accessible::HighContrastPalette& hc) {
    if (!hwnd) return;
    BOOL dark = (!hc.active && !light) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}

D2D1_COLOR_F colorOf(uint32_t rgb, float alpha = 1.f) noexcept {
    return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xFFu) / 255.f, static_cast<float>((rgb >> 8) & 0xFFu) / 255.f,
                        static_cast<float>(rgb & 0xFFu) / 255.f, alpha);
}

a11y::DipRect toDipRect(const D2D1_RECT_F& r) noexcept {
    return a11y::DipRect{r.left, r.top, std::max(0.f, r.right - r.left), std::max(0.f, r.bottom - r.top)};
}

bool rectContains(const D2D1_RECT_F& r, float x, float y) noexcept {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

struct ConsentLayout {
    float width = kBaseClientW;
    float height = kBaseClientH;
    D2D1_RECT_F badgeRect{};
    D2D1_RECT_F titleRect{};
    D2D1_RECT_F summaryRect{};
    D2D1_RECT_F cardRect{};
    D2D1_RECT_F docViewportRect{};
    D2D1_RECT_F scrollTrackRect{};
    D2D1_RECT_F scrollThumbRect{};
    D2D1_RECT_F statusRect{};
    D2D1_RECT_F declineRect{};
    D2D1_RECT_F agreeRect{};
    float contentHeight = 0.f;
    float maxScrollY = 0.f;
    bool hasScrollbar = false;
};

struct ConsentTextBundle {
    Text badge;
    Text title;
    Text summary;
    Text statusHint;
    Text decline;
    Text agree;
};

ConsentTextBundle resolveConsentTexts() {
    ConsentTextBundle b{};
    if (i18n::isEnglish()) {
        b.badge = L"DotIsle";
        b.title = i18n::tr("consent.title", L"DotIsle · Terms of Use & Disclaimer");
        b.summary =
            i18n::tr("consent.summary",
                     L"Summary: DotIsle is free and open-source. Settings and records are stored locally; weather, "
                     L"lyrics, and updates connect on demand. Scroll below to read the full terms.");
        b.statusHint =
            i18n::tr("consent.status_hint", L"Scroll to read the full terms; acceptance is saved locally once.");
        b.decline = i18n::tr("consent.decline", L"Decline & Exit");
        b.agree = i18n::tr("consent.agree", L"Agree & Continue");
    } else {
        b.badge = L"点屿";
        b.title = L"点屿 · 使用声明与免责条款";
        b.summary = kConsentSummaryText;
        b.statusHint = kConsentStatusHint;
        b.decline = L"不同意并退出";
        b.agree = L"同意并继续";
    }
    return b;
}

ComPtr<IDWriteTextFormat> createConsentFormat(IDWriteFactory* dw, const wchar_t* fontFamily, float sizeDip,
                                              DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align,
                                              DWRITE_PARAGRAPH_ALIGNMENT pAlign, bool wrap) {
    ComPtr<IDWriteTextFormat> fmt;
    if (!dw) return fmt;
    if (SUCCEEDED(dw->CreateTextFormat(fontFamily, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, dotisle::tokens60::clampFontSize(sizeDip),
                                       i18n::dwriteLocale(), &fmt)) &&
        fmt) {
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(pAlign);
        fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    return fmt;
}

ComPtr<IDWriteTextLayout> createMeasuredLayout(IDWriteFactory* dw, IDWriteTextFormat* fmt, std::wstring_view text,
                                               float maxW, float maxH, DWRITE_TEXT_METRICS& metrics) {
    metrics = {};
    ComPtr<IDWriteTextLayout> layout;
    if (!dw || !fmt || text.empty()) return layout;
    if (SUCCEEDED(dw->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, std::max(1.f, maxW),
                                       std::max(1.f, maxH), &layout)) &&
        layout) {
        layout->GetMetrics(&metrics);
    }
    return layout;
}

void paintConsentSurface(ID2D1RenderTarget* rt, IDWriteFactory* dw, const ConsentRenderConfig& cfg,
                         ConsentLayout* outLayout) {
    if (!rt || !dw) return;

    const float ts = clampTextScale(cfg.textScale);
    const float w = std::max(320.f, cfg.clientW);
    const float h = std::max(280.f, cfg.clientH);
    const auto tokens = accessible::consentTokens(cfg.light, cfg.hc);
    const wchar_t* fontFamily = i18n::isEnglish() ? i18n::uiFontFamily() : dotisle::tokens60::resolveFontFamily(dw);

    const std::wstring badgeText = i18n::isEnglish() ? L"DotIsle" : L"点屿";
    const std::wstring& titleText = cfg.title;
    const std::wstring& summaryText = cfg.summary;
    const std::wstring& bodyText = cfg.body;
    const std::wstring& statusText = cfg.statusHint;
    const std::wstring& declineText = cfg.declineLabel;
    const std::wstring& agreeText = cfg.agreeLabel;

    auto fBadge = createConsentFormat(dw, fontFamily, 12.f * ts, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
    auto fTitle = createConsentFormat(dw, fontFamily, 16.f * ts, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    auto fSummary = createConsentFormat(dw, fontFamily, 12.5f * ts, DWRITE_FONT_WEIGHT_NORMAL,
                                        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    auto fBody = createConsentFormat(dw, fontFamily, 12.5f * ts, DWRITE_FONT_WEIGHT_NORMAL,
                                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    auto fStatus = createConsentFormat(dw, fontFamily, 12.f * ts, DWRITE_FONT_WEIGHT_NORMAL,
                                       DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    auto fButton = createConsentFormat(dw, fontFamily, 13.f * ts, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                       DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);

    const float pad = 20.f;
    const float gap = 12.f;
    const float contentW = std::max(200.f, w - pad * 2.f);

    DWRITE_TEXT_METRICS mBadge{}, mTitle{}, mSummary{}, mDecline{}, mAgree{}, mStatus{}, mBody{};
    auto lBadge = createMeasuredLayout(dw, fBadge.Get(), badgeText, 120.f * ts, 36.f * ts, mBadge);
    const float badgeW = std::max(54.f, std::ceil(mBadge.widthIncludingTrailingWhitespace) + 20.f);
    const float badgeH = std::max(24.f, std::ceil(mBadge.height) + 8.f);

    const float titleX = pad + badgeW + 10.f;
    const float titleW = std::max(120.f, w - pad - titleX);
    auto lTitle = createMeasuredLayout(dw, fTitle.Get(), titleText, titleW, 80.f * ts, mTitle);
    const float headerRowH = std::max(badgeH, std::ceil(mTitle.height));

    auto lSummary = createMeasuredLayout(dw, fSummary.Get(), summaryText, contentW, 140.f * ts, mSummary);
    const float summaryH = std::max(20.f, std::ceil(mSummary.height));

    auto lDecline = createMeasuredLayout(dw, fButton.Get(), declineText, contentW * 0.5f, 48.f * ts, mDecline);
    auto lAgree = createMeasuredLayout(dw, fButton.Get(), agreeText, contentW * 0.5f, 48.f * ts, mAgree);
    const float btnH = std::max(36.f, std::ceil(std::max(mDecline.height, mAgree.height)) + 16.f);
    const float reqBtnW =
        std::ceil(std::max(mDecline.widthIncludingTrailingWhitespace, mAgree.widthIncludingTrailingWhitespace)) + 32.f;
    const float maxBtnW = std::max(110.f, (contentW - gap) * 0.5f);
    const float btnW = std::clamp(std::max(128.f, reqBtnW), 110.f, maxBtnW);

    const float buttonsTotalW = btnW * 2.f + gap;
    const bool stackFooter = (contentW - buttonsTotalW - gap) < 130.f;
    const float statusAvailW = stackFooter ? contentW : (contentW - buttonsTotalW - gap);
    auto lStatus = createMeasuredLayout(dw, fStatus.Get(), statusText, statusAvailW, 80.f * ts, mStatus);
    const float statusH = std::max(18.f, std::ceil(mStatus.height));

    const float footerH = stackFooter ? (statusH + 10.f + btnH) : std::max(btnH, statusH);
    const float cardTop = pad + headerRowH + 10.f + summaryH + gap;
    const float footerTop = std::max(cardTop + 100.f, h - pad - footerH);
    const float cardBottom = std::max(cardTop + 96.f, footerTop - gap);

    ConsentLayout lay{};
    lay.width = w;
    lay.height = h;
    lay.badgeRect =
        D2D1::RectF(pad, pad + (headerRowH - badgeH) * 0.5f, pad + badgeW, pad + (headerRowH + badgeH) * 0.5f);
    lay.titleRect =
        D2D1::RectF(titleX, pad + (headerRowH - std::ceil(mTitle.height)) * 0.5f, w - pad, pad + headerRowH);
    lay.summaryRect = D2D1::RectF(pad, pad + headerRowH + 10.f, w - pad, pad + headerRowH + 10.f + summaryH);
    lay.cardRect = D2D1::RectF(pad, cardTop, w - pad, cardBottom);

    const float cardPad = 14.f;
    const float scrollReserve = 12.f;
    lay.docViewportRect = D2D1::RectF(lay.cardRect.left + cardPad, lay.cardRect.top + cardPad,
                                      lay.cardRect.right - cardPad - scrollReserve, lay.cardRect.bottom - cardPad);

    const float viewportW = std::max(120.f, lay.docViewportRect.right - lay.docViewportRect.left);
    const float viewportH = std::max(60.f, lay.docViewportRect.bottom - lay.docViewportRect.top);
    auto lBody = createMeasuredLayout(dw, fBody.Get(), bodyText, viewportW, 100000.f, mBody);
    lay.contentHeight = std::max(viewportH, std::ceil(mBody.height) + 8.f);
    lay.maxScrollY = std::max(0.f, lay.contentHeight - viewportH);
    lay.hasScrollbar = lay.maxScrollY > 0.5f;

    const float clampedScrollY = std::clamp(cfg.scrollY, 0.f, lay.maxScrollY);
    if (lay.hasScrollbar) {
        const float trackX = lay.cardRect.right - 10.f;
        lay.scrollTrackRect = D2D1::RectF(trackX, lay.cardRect.top + 10.f, trackX + 5.f, lay.cardRect.bottom - 10.f);
        const float trackH = std::max(24.f, lay.scrollTrackRect.bottom - lay.scrollTrackRect.top);
        const float thumbH = std::clamp(trackH * (viewportH / lay.contentHeight), 28.f, trackH);
        const float ratio = lay.maxScrollY > 0.f ? (clampedScrollY / lay.maxScrollY) : 0.f;
        const float thumbTop = lay.scrollTrackRect.top + (trackH - thumbH) * ratio;
        lay.scrollThumbRect =
            D2D1::RectF(lay.scrollTrackRect.left, thumbTop, lay.scrollTrackRect.right, thumbTop + thumbH);
    }

    if (stackFooter) {
        lay.statusRect = D2D1::RectF(pad, footerTop, w - pad, footerTop + statusH);
        const float btnY = footerTop + statusH + 10.f;
        const float agreeX = w - pad - btnW;
        const float declineX = agreeX - gap - btnW;
        lay.declineRect = D2D1::RectF(declineX, btnY, declineX + btnW, btnY + btnH);
        lay.agreeRect = D2D1::RectF(agreeX, btnY, agreeX + btnW, btnY + btnH);
    } else {
        const float statusY = footerTop + (footerH - statusH) * 0.5f;
        const float btnY = footerTop + (footerH - btnH) * 0.5f;
        const float agreeX = w - pad - btnW;
        const float declineX = agreeX - gap - btnW;
        lay.statusRect = D2D1::RectF(pad, statusY, pad + statusAvailW, statusY + statusH);
        lay.declineRect = D2D1::RectF(declineX, btnY, declineX + btnW, btnY + btnH);
        lay.agreeRect = D2D1::RectF(agreeX, btnY, agreeX + btnW, btnY + btnH);
    }

    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(colorOf(tokens.fg), &brush)) || !brush) return;

    rt->Clear(colorOf(tokens.bg));

    // Badge pill
    brush->SetColor(colorOf(tokens.badgeBg, tokens.badgeBgAlpha));
    rt->FillRoundedRectangle(D2D1::RoundedRect(lay.badgeRect, 8.f, 8.f), brush.Get());
    if (lBadge) {
        brush->SetColor(colorOf(tokens.badgeFg));
        rt->DrawTextLayout(D2D1::Point2F(lay.badgeRect.left, lay.badgeRect.top), lBadge.Get(), brush.Get());
    }

    // Title
    if (lTitle) {
        brush->SetColor(colorOf(tokens.fg));
        rt->DrawTextLayout(D2D1::Point2F(lay.titleRect.left, lay.titleRect.top), lTitle.Get(), brush.Get());
    }

    // Summary
    if (lSummary) {
        brush->SetColor(colorOf(tokens.muted, tokens.mutedAlpha));
        rt->DrawTextLayout(D2D1::Point2F(lay.summaryRect.left, lay.summaryRect.top), lSummary.Get(), brush.Get());
    }

    // Document card
    const float cardRadius = 14.f;
    brush->SetColor(colorOf(tokens.cardBg));
    rt->FillRoundedRectangle(D2D1::RoundedRect(lay.cardRect, cardRadius, cardRadius), brush.Get());
    brush->SetColor(colorOf(tokens.border, tokens.highContrast ? 1.f : 0.45f));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(lay.cardRect, cardRadius, cardRadius), brush.Get(),
                             tokens.highContrast ? 1.5f : 1.f);

    // Clipped scrollable disclaimer text
    rt->PushAxisAlignedClip(lay.docViewportRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (lBody) {
        brush->SetColor(colorOf(tokens.fg));
        rt->DrawTextLayout(D2D1::Point2F(lay.docViewportRect.left, lay.docViewportRect.top - clampedScrollY),
                           lBody.Get(), brush.Get());
    }
    rt->PopAxisAlignedClip();

    // Scrollbar
    if (lay.hasScrollbar) {
        brush->SetColor(colorOf(tokens.border, tokens.highContrast ? 0.55f : 0.22f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(lay.scrollTrackRect, 2.5f, 2.5f), brush.Get());
        brush->SetColor(colorOf(tokens.muted, tokens.highContrast ? 1.f : 0.72f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(lay.scrollThumbRect, 2.5f, 2.5f), brush.Get());
    }

    // Status hint
    if (lStatus) {
        brush->SetColor(colorOf(tokens.statusReady));
        rt->DrawTextLayout(D2D1::Point2F(lay.statusRect.left, lay.statusRect.top), lStatus.Get(), brush.Get());
    }

    // Decline button (secondary)
    const float btnRadius = 10.f;
    const bool declineActive = (cfg.hovered == ConsentControlId::decline || cfg.pressed == ConsentControlId::decline);
    brush->SetColor(colorOf(declineActive ? tokens.cancelHoverBg : tokens.cancelBg));
    rt->FillRoundedRectangle(D2D1::RoundedRect(lay.declineRect, btnRadius, btnRadius), brush.Get());
    brush->SetColor(colorOf(tokens.border, tokens.highContrast ? 1.f : 0.55f));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(lay.declineRect, btnRadius, btnRadius), brush.Get(),
                             tokens.highContrast ? 1.5f : 1.f);
    if (lDecline) {
        brush->SetColor(colorOf(tokens.cancelText));
        const float tx =
            lay.declineRect.left +
            (lay.declineRect.right - lay.declineRect.left - mDecline.widthIncludingTrailingWhitespace) * 0.5f;
        const float ty = lay.declineRect.top + (lay.declineRect.bottom - lay.declineRect.top - mDecline.height) * 0.5f;
        rt->DrawTextLayout(D2D1::Point2F(tx, ty), lDecline.Get(), brush.Get());
    }

    // Agree button (primary)
    const bool agreeActive = (cfg.hovered == ConsentControlId::agree || cfg.pressed == ConsentControlId::agree);
    brush->SetColor(colorOf(agreeActive ? tokens.acceptHoverBg : tokens.acceptBg));
    rt->FillRoundedRectangle(D2D1::RoundedRect(lay.agreeRect, btnRadius, btnRadius), brush.Get());
    if (tokens.highContrast) {
        brush->SetColor(colorOf(tokens.border));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(lay.agreeRect, btnRadius, btnRadius), brush.Get(), 1.5f);
    }
    if (lAgree) {
        brush->SetColor(colorOf(tokens.acceptText));
        const float tx = lay.agreeRect.left +
                         (lay.agreeRect.right - lay.agreeRect.left - mAgree.widthIncludingTrailingWhitespace) * 0.5f;
        const float ty = lay.agreeRect.top + (lay.agreeRect.bottom - lay.agreeRect.top - mAgree.height) * 0.5f;
        rt->DrawTextLayout(D2D1::Point2F(tx, ty), lAgree.Get(), brush.Get());
    }

    // WCAG 2.2 focus ring
    if (cfg.focusVisible && cfg.focused != ConsentControlId::none) {
        const auto ringStyle = a11y::resolveFocusRingStyle(cfg.hc.active, true, cfg.hc.highlightBg, cfg.hc.windowBg);
        if (cfg.focused == ConsentControlId::document) {
            a11y::drawFocusRing(rt, brush.Get(), toDipRect(lay.cardRect), cardRadius, ringStyle);
        } else if (cfg.focused == ConsentControlId::decline) {
            a11y::drawFocusRing(rt, brush.Get(), toDipRect(lay.declineRect), btnRadius, ringStyle);
        } else if (cfg.focused == ConsentControlId::agree) {
            a11y::drawFocusRing(rt, brush.Get(), toDipRect(lay.agreeRect), btnRadius, ringStyle);
        }
    }

    if (outLayout) *outLayout = lay;
}

std::wstring controlIdToUiaId(ConsentControlId id) {
    switch (id) {
    case ConsentControlId::document:
        return L"consent.document";
    case ConsentControlId::decline:
        return L"consent.decline";
    case ConsentControlId::agree:
        return L"consent.agree";
    case ConsentControlId::none:
    default:
        return {};
    }
}

struct ConsentWindowState {
    HWND hwnd = nullptr;
    ConsentRenderConfig cfg{};
    ConsentLayout layout{};
    TextScaleSubscription textScaleSub;
    ComPtr<ID2D1Factory> d2dFactory;
    ComPtr<IDWriteFactory> dwriteFactory;
    ComPtr<ID2D1HwndRenderTarget> renderTarget;
    a11y::SurfaceUiaHost uia;
    bool done = false;
    INT_PTR result = IDCANCEL;
    bool trackingMouse = false;
    bool draggingThumb = false;
    float dragStartYDip = 0.f;
    float dragStartScrollY = 0.f;

    void finish(INT_PTR code) {
        if (done) return;
        result = code;
        done = true;
        if (hwnd) {
            PostMessageW(hwnd, WM_NULL, 0, 0);
        }
    }

    void scrollTo(float nextY) {
        const float clamped = std::clamp(nextY, 0.f, layout.maxScrollY);
        if (std::abs(clamped - cfg.scrollY) > 0.25f) {
            cfg.scrollY = clamped;
            if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void scrollBy(float delta) { scrollTo(cfg.scrollY + delta); }

    void syncUiaSnapshot() {
        if (!hwnd) return;
        POINT origin{0, 0};
        ClientToScreen(hwnd, &origin);
        a11y::A11yTreeSnapshot snap{};
        snap.surface = a11y::SurfaceKind::ConsentDialog;
        snap.rootName = cfg.title;
        snap.rootRole = a11y::A11yRole::Window;
        snap.statusText = cfg.statusHint;
        snap.interactive = true;
        snap.rootBounds = a11y::DipRect{0.f, 0.f, layout.width, layout.height};
        snap.dpiScale = cfg.dpiScale;
        snap.screenOriginX = origin.x;
        snap.screenOriginY = origin.y;

        a11y::A11yNode summaryNode{};
        summaryNode.id = L"consent.summary";
        summaryNode.name = cfg.summary;
        summaryNode.role = a11y::A11yRole::Text;
        summaryNode.patterns = a11y::kPatternNone;
        summaryNode.bounds = toDipRect(layout.summaryRect);
        summaryNode.focusable = false;
        snap.nodes.push_back(std::move(summaryNode));

        a11y::A11yNode docNode{};
        docNode.id = L"consent.document";
        docNode.name = cfg.title;
        docNode.value = cfg.body;
        docNode.role = a11y::A11yRole::Document;
        docNode.patterns = a11y::kPatternValue;
        docNode.bounds = toDipRect(layout.cardRect);
        docNode.cornerRadius = 14.f;
        docNode.focusable = true;
        docNode.valueReadOnly = true;
        snap.nodes.push_back(std::move(docNode));

        a11y::A11yNode statusNode{};
        statusNode.id = L"consent.status";
        statusNode.name = cfg.statusHint;
        statusNode.role = a11y::A11yRole::StatusBar;
        statusNode.patterns = a11y::kPatternNone;
        statusNode.bounds = toDipRect(layout.statusRect);
        statusNode.focusable = false;
        snap.nodes.push_back(std::move(statusNode));

        a11y::A11yNode declineNode{};
        declineNode.id = L"consent.decline";
        declineNode.name = cfg.declineLabel;
        declineNode.role = a11y::A11yRole::Button;
        declineNode.patterns = a11y::kPatternInvoke;
        declineNode.bounds = toDipRect(layout.declineRect);
        declineNode.cornerRadius = 10.f;
        declineNode.focusable = true;
        snap.nodes.push_back(std::move(declineNode));

        a11y::A11yNode agreeNode{};
        agreeNode.id = L"consent.agree";
        agreeNode.name = cfg.agreeLabel;
        agreeNode.role = a11y::A11yRole::Button;
        agreeNode.patterns = a11y::kPatternInvoke;
        agreeNode.bounds = toDipRect(layout.agreeRect);
        agreeNode.cornerRadius = 10.f;
        agreeNode.focusable = true;
        snap.nodes.push_back(std::move(agreeNode));

        uia.syncSnapshot(std::move(snap));
        const auto focusId = controlIdToUiaId(cfg.focused);
        if (!focusId.empty()) {
            uia.state().enterFocusMode(focusId);
        }
    }

    void ensureRenderTarget() {
        if (renderTarget || !hwnd || !d2dFactory) return;
        RECT rc{};
        if (!GetClientRect(hwnd, &rc)) return;
        const UINT pxW = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
        const UINT pxH = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        const auto hwndProps = D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(pxW, pxH));
        auto rtProps = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.f * cfg.dpiScale, 96.f * cfg.dpiScale);
        HRESULT hr = d2dFactory->CreateHwndRenderTarget(rtProps, hwndProps, &renderTarget);
        if (FAILED(hr)) {
            rtProps.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
            d2dFactory->CreateHwndRenderTarget(rtProps, hwndProps, &renderTarget);
        }
    }

    void applyWindowScale(const RECT* suggestedRect) {
        if (!hwnd) return;
        const float dpi = std::max(1.f, cfg.dpiScale);
        const float ts = clampTextScale(cfg.textScale);
        const RECT wa = currentMonitorWorkArea(hwnd);
        const int maxWinW = std::max(420, static_cast<int>(wa.right - wa.left) - 32);
        const int maxWinH = std::max(360, static_cast<int>(wa.bottom - wa.top) - 32);

        const float desiredClientW = kBaseClientW * (1.f + (ts - 1.f) * 0.35f);
        const float desiredClientH = kBaseClientH * (1.f + (ts - 1.f) * 0.28f);
        RECT winRc{0, 0, static_cast<LONG>(std::lround(desiredClientW * dpi)),
                   static_cast<LONG>(std::lround(desiredClientH * dpi))};
        const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
        const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
        AdjustWindowRectExForDpi(&winRc, style, FALSE, exStyle, static_cast<UINT>(std::lround(96.f * dpi)));

        int winW = std::clamp(static_cast<int>(winRc.right - winRc.left), 420, maxWinW);
        int winH = std::clamp(static_cast<int>(winRc.bottom - winRc.top), 360, maxWinH);
        int x = 0;
        int y = 0;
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
    }

    void paint() {
        ensureRenderTarget();
        RECT rc{};
        if (!GetClientRect(hwnd, &rc)) return;
        const UINT pxW = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
        const UINT pxH = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
        cfg.clientW = static_cast<float>(pxW) / std::max(1.f, cfg.dpiScale);
        cfg.clientH = static_cast<float>(pxH) / std::max(1.f, cfg.dpiScale);

        if (!renderTarget) return;
        renderTarget->SetDpi(96.f * cfg.dpiScale, 96.f * cfg.dpiScale);
        renderTarget->Resize(D2D1::SizeU(pxW, pxH));

        renderTarget->BeginDraw();
        paintConsentSurface(renderTarget.Get(), dwriteFactory.Get(), cfg, &layout);
        const HRESULT hr = renderTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) {
            renderTarget.Reset();
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        cfg.scrollY = std::clamp(cfg.scrollY, 0.f, layout.maxScrollY);
        syncUiaSnapshot();
    }

    ConsentControlId hitTestDip(float xDip, float yDip) const noexcept {
        if (rectContains(layout.agreeRect, xDip, yDip)) return ConsentControlId::agree;
        if (rectContains(layout.declineRect, xDip, yDip)) return ConsentControlId::decline;
        if (rectContains(layout.cardRect, xDip, yDip)) return ConsentControlId::document;
        return ConsentControlId::none;
    }

    void cycleFocus(bool reverse) {
        constexpr std::array<ConsentControlId, 3> order = {ConsentControlId::document, ConsentControlId::decline,
                                                           ConsentControlId::agree};
        size_t idx = 0;
        for (size_t i = 0; i < order.size(); ++i) {
            if (order[i] == cfg.focused) {
                idx = i;
                break;
            }
        }
        if (reverse) {
            idx = (idx + order.size() - 1) % order.size();
        } else {
            idx = (idx + 1) % order.size();
        }
        cfg.focused = order[idx];
        cfg.focusVisible = true;
        syncUiaSnapshot();
        uia.notifyFocusChanged();
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }
};

LRESULT CALLBACK consentWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<ConsentWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        state = reinterpret_cast<ConsentWindowState*>(cs->lpCreateParams);
        if (state) {
            state->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (!state) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_CREATE: {
        DWORD corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        state->cfg.hc = accessible::queryHighContrast();
        state->cfg.light = isSystemLightTheme();
        applyConsentDialogTheme(hwnd, state->cfg.light, state->cfg.hc);

        UINT wdpi = GetDpiForWindow(hwnd);
        state->cfg.dpiScale = wdpi >= 96 ? static_cast<float>(wdpi) / 96.f : 1.f;
        state->cfg.textScale = state->textScaleSub.start(hwnd, kMsgConsentTextScaleChanged);

        state->uia.attach(hwnd);
        state->uia.setCallbacks(a11y::SurfaceAccessibilityState::Callbacks{
            .onInvoke =
                [state](const std::wstring& id) {
                    if (id == L"consent.agree") {
                        state->finish(IDOK);
                        return true;
                    }
                    if (id == L"consent.decline") {
                        state->finish(IDCANCEL);
                        return true;
                    }
                    return false;
                },
            .onToggle = nullptr,
            .onSetRangeValue = nullptr,
            .onSetFocus =
                [state](const std::wstring& id) {
                    if (id == L"consent.document") {
                        state->cfg.focused = ConsentControlId::document;
                    } else if (id == L"consent.decline") {
                        state->cfg.focused = ConsentControlId::decline;
                    } else if (id == L"consent.agree") {
                        state->cfg.focused = ConsentControlId::agree;
                    } else {
                        return false;
                    }
                    state->cfg.focusVisible = true;
                    if (state->hwnd) InvalidateRect(state->hwnd, nullptr, FALSE);
                    return true;
                },
        });
        return 0;
    }
    case WM_GETOBJECT: {
        LRESULT res = 0;
        if (state->uia.handleGetObject(hwnd, wp, lp, res)) return res;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        state->paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED: {
        const UINT newDpi = HIWORD(wp);
        if (newDpi >= 96) {
            state->cfg.dpiScale = static_cast<float>(newDpi) / 96.f;
        }
        state->applyWindowScale(reinterpret_cast<const RECT*>(lp));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case kMsgConsentTextScaleChanged: {
        const float nextScale = state->textScaleSub.current();
        if (std::abs(nextScale - state->cfg.textScale) > 0.01f) {
            state->cfg.textScale = nextScale;
            state->applyWindowScale(nullptr);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE: {
        state->cfg.hc = accessible::queryHighContrast();
        state->cfg.light = isSystemLightTheme();
        applyConsentDialogTheme(hwnd, state->cfg.light, state->cfg.hc);
        const float nextScale = state->textScaleSub.current();
        if (std::abs(nextScale - state->cfg.textScale) > 0.01f) {
            state->cfg.textScale = nextScale;
            state->applyWindowScale(nullptr);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const short delta = GET_WHEEL_DELTA_WPARAM(wp);
        state->scrollBy(-static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA) * 48.f);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const float xDip = static_cast<float>(GET_X_LPARAM(lp)) / std::max(1.f, state->cfg.dpiScale);
        const float yDip = static_cast<float>(GET_Y_LPARAM(lp)) / std::max(1.f, state->cfg.dpiScale);
        if (!state->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            state->trackingMouse = true;
        }
        if (state->draggingThumb && state->layout.hasScrollbar) {
            const float trackH = state->layout.scrollTrackRect.bottom - state->layout.scrollTrackRect.top;
            const float thumbH = state->layout.scrollThumbRect.bottom - state->layout.scrollThumbRect.top;
            const float travel = std::max(1.f, trackH - thumbH);
            const float dy = yDip - state->dragStartYDip;
            state->scrollTo(state->dragStartScrollY + (dy / travel) * state->layout.maxScrollY);
            return 0;
        }
        const auto hit = state->hitTestDip(xDip, yDip);
        if (hit != state->cfg.hovered) {
            state->cfg.hovered = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        state->trackingMouse = false;
        if (state->cfg.hovered != ConsentControlId::none) {
            state->cfg.hovered = ConsentControlId::none;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        const float xDip = static_cast<float>(GET_X_LPARAM(lp)) / std::max(1.f, state->cfg.dpiScale);
        const float yDip = static_cast<float>(GET_Y_LPARAM(lp)) / std::max(1.f, state->cfg.dpiScale);
        if (state->layout.hasScrollbar && rectContains(state->layout.scrollThumbRect, xDip, yDip)) {
            state->draggingThumb = true;
            state->dragStartYDip = yDip;
            state->dragStartScrollY = state->cfg.scrollY;
            SetCapture(hwnd);
            return 0;
        }
        if (state->layout.hasScrollbar && rectContains(state->layout.scrollTrackRect, xDip, yDip)) {
            const float pageH =
                std::max(60.f, state->layout.docViewportRect.bottom - state->layout.docViewportRect.top);
            if (yDip < state->layout.scrollThumbRect.top) {
                state->scrollBy(-pageH * 0.85f);
            } else if (yDip > state->layout.scrollThumbRect.bottom) {
                state->scrollBy(pageH * 0.85f);
            }
            return 0;
        }
        const auto hit = state->hitTestDip(xDip, yDip);
        state->cfg.pressed = hit;
        if (hit != ConsentControlId::none) {
            state->cfg.focused = hit;
            state->cfg.focusVisible = false;
            SetCapture(hwnd);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (GetCapture() == hwnd) ReleaseCapture();
        if (state->draggingThumb) {
            state->draggingThumb = false;
            return 0;
        }
        const float xDip = static_cast<float>(GET_X_LPARAM(lp)) / std::max(1.f, state->cfg.dpiScale);
        const float yDip = static_cast<float>(GET_Y_LPARAM(lp)) / std::max(1.f, state->cfg.dpiScale);
        const auto pressed = state->cfg.pressed;
        const auto hit = state->hitTestDip(xDip, yDip);
        state->cfg.pressed = ConsentControlId::none;
        InvalidateRect(hwnd, nullptr, FALSE);
        if (pressed == ConsentControlId::agree && hit == ConsentControlId::agree) {
            state->finish(IDOK);
        } else if (pressed == ConsentControlId::decline && hit == ConsentControlId::decline) {
            state->finish(IDCANCEL);
        }
        return 0;
    }
    case WM_KEYDOWN: {
        const float pageH = std::max(60.f, state->layout.docViewportRect.bottom - state->layout.docViewportRect.top);
        switch (wp) {
        case VK_ESCAPE:
            state->finish(IDCANCEL);
            return 0;
        case VK_TAB:
            state->cycleFocus((GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        case VK_RETURN:
            if (state->cfg.focused == ConsentControlId::agree) {
                state->finish(IDOK);
            } else if (state->cfg.focused == ConsentControlId::decline) {
                state->finish(IDCANCEL);
            }
            return 0;
        case VK_SPACE:
            if (state->cfg.focused == ConsentControlId::agree) {
                state->finish(IDOK);
            } else if (state->cfg.focused == ConsentControlId::decline) {
                state->finish(IDCANCEL);
            } else if (state->cfg.focused == ConsentControlId::document) {
                state->scrollBy(pageH * 0.85f);
            }
            return 0;
        case VK_DOWN:
            state->scrollBy(36.f);
            return 0;
        case VK_UP:
            state->scrollBy(-36.f);
            return 0;
        case VK_NEXT:
            state->scrollBy(pageH * 0.85f);
            return 0;
        case VK_PRIOR:
            state->scrollBy(-pageH * 0.85f);
            return 0;
        case VK_HOME:
            state->scrollTo(0.f);
            return 0;
        case VK_END:
            state->scrollTo(state->layout.maxScrollY);
            return 0;
        default:
            break;
        }
        break;
    }
    case WM_CLOSE:
        state->finish(IDCANCEL);
        return 0;
    case WM_DESTROY:
        state->textScaleSub.stop();
        state->uia.disconnect();
        state->renderTarget.Reset();
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool ensureConsentWindowClass(HMODULE module) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = consentWndProc;
    wc.hInstance = module ? module : GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = kConsentWindowClassName;
    if (RegisterClassExW(&wc) != 0) return true;
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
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

ConsentRenderBuffer renderConsentSurfaceForTest(const ConsentRenderConfig& cfg) {
    ConsentRenderBuffer out{};
    const float dpi = std::max(1.f, cfg.dpiScale);
    const UINT pxW = static_cast<UINT>(std::max(1L, std::lround(std::max(320.f, cfg.clientW) * dpi)));
    const UINT pxH = static_cast<UINT>(std::max(1L, std::lround(std::max(280.f, cfg.clientH) * dpi)));

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool coOwned = (coHr == S_OK || coHr == S_FALSE);
    struct CoGuard {
        bool owned;
        ~CoGuard() {
            if (owned) CoUninitialize();
        }
    } coGuard{coOwned};

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return out;
    }
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(wic->CreateBitmap(pxW, pxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap)) || !bitmap) {
        return out;
    }
    ComPtr<ID2D1Factory> d2d;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2d))) || !d2d) {
        return out;
    }
    ComPtr<IDWriteFactory> dw;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dw.GetAddressOf()))) ||
        !dw) {
        return out;
    }
    const auto rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f * dpi, 96.f * dpi);
    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(d2d->CreateWicBitmapRenderTarget(bitmap.Get(), rtProps, &rt)) || !rt) {
        return out;
    }

    ConsentLayout layout{};
    rt->BeginDraw();
    paintConsentSurface(rt.Get(), dw.Get(), cfg, &layout);
    if (FAILED(rt->EndDraw())) {
        return out;
    }

    out.width = pxW;
    out.height = pxH;
    out.maxScrollY = layout.maxScrollY;
    out.pixels.resize(static_cast<size_t>(pxW) * static_cast<size_t>(pxH) * 4u);
    WICRect lockRect{0, 0, static_cast<INT>(pxW), static_cast<INT>(pxH)};
    if (FAILED(bitmap->CopyPixels(&lockRect, pxW * 4u, static_cast<UINT>(out.pixels.size()), out.pixels.data()))) {
        out.pixels.clear();
        out.width = 0;
        out.height = 0;
    }
    return out;
}

INT_PTR showConsentDialog(HMODULE module, const Text& text, HWND owner) {
    HMODULE instance = module ? module : GetModuleHandleW(nullptr);
    if (!ensureConsentWindowClass(instance)) {
        return -1;
    }

    ConsentWindowState state{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&state.d2dFactory)))) {
        return -1;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(state.dwriteFactory.GetAddressOf())))) {
        return -1;
    }

    const auto texts = resolveConsentTexts();
    state.cfg.title = texts.title;
    state.cfg.summary = texts.summary;
    state.cfg.body = text;
    state.cfg.statusHint = texts.statusHint;
    state.cfg.declineLabel = texts.decline;
    state.cfg.agreeLabel = texts.agree;
    state.cfg.focused = ConsentControlId::document;
    state.cfg.focusVisible = true;

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;
    const RECT wa = currentMonitorWorkArea(owner);
    UINT initDpi = owner ? GetDpiForWindow(owner) : 96u;
    if (initDpi < 96u) initDpi = 96u;
    const float dpi = static_cast<float>(initDpi) / 96.f;
    RECT winRc{0, 0, static_cast<LONG>(std::lround(kBaseClientW * dpi)),
               static_cast<LONG>(std::lround(kBaseClientH * dpi))};
    AdjustWindowRectExForDpi(&winRc, style, FALSE, exStyle, initDpi);
    int winW = static_cast<int>(winRc.right - winRc.left);
    int winH = static_cast<int>(winRc.bottom - winRc.top);
    int x = wa.left + ((wa.right - wa.left) - winW) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - winH) / 2;
    clampWindowToWorkArea(owner, x, y, winW, winH);

    const bool ownerWasEnabled = owner && IsWindowEnabled(owner) != FALSE;
    if (ownerWasEnabled) EnableWindow(owner, FALSE);

    HWND hwnd = CreateWindowExW(exStyle, kConsentWindowClassName, state.cfg.title.c_str(), style, x, y, winW, winH,
                                owner, nullptr, instance, &state);
    if (!hwnd) {
        if (ownerWasEnabled) EnableWindow(owner, TRUE);
        return -1;
    }

    if (state.cfg.textScale > 1.01f) {
        state.applyWindowScale(nullptr);
    }
    ShowWindow(hwnd, SW_SHOWNORMAL);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);

    MSG msg{};
    bool receivedQuit = false;
    WPARAM quitCode = 0;
    while (!state.done && IsWindow(hwnd)) {
        const BOOL ret = GetMessageW(&msg, nullptr, 0, 0);
        if (ret == 0) {
            receivedQuit = true;
            quitCode = msg.wParam;
            state.finish(IDCANCEL);
            break;
        }
        if (ret == -1) {
            state.finish(IDCANCEL);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (ownerWasEnabled && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    if (IsWindow(hwnd)) {
        DestroyWindow(hwnd);
    }
    if (receivedQuit) {
        PostQuitMessage(static_cast<int>(quitCode));
    }
    return state.result;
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
