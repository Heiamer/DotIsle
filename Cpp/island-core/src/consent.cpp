// 现代化 Direct2D + DirectWrite 自绘免责声明弹窗：
// 自适应系统深浅色、DWM 原生圆角、平滑滚动与分段排版，彻底取代传统 Win32 灰框文本框。
#include "i18n_catalog.h"
#include "consent_i18n.h"
#include "store.h"
#include "accessibility_core.h"
#include "accessibility_contrast_core.h"
#include "accessibility_uia.h"
#include "utf8_util.h"
#include <bcrypt.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace island {
using Microsoft::WRL::ComPtr;

namespace {

Text digest(std::string_view input) {
    std::array<BYTE, 32> bytes{};
    BCRYPT_ALG_HANDLE algorithm{};
    require(BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)), island::i18n::trWCStr(island::i18n::TextKey::ConsentErrShaUnavail));
    auto status = BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
                             static_cast<ULONG>(input.size()), bytes.data(), 32);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    require(BCRYPT_SUCCESS(status), island::i18n::trWCStr(island::i18n::TextKey::ConsentErrShaFail));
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

struct ConsentDialog {
    static constexpr float kWidth = 580.f;
    static constexpr float kHeight = 620.f;
    static constexpr float kHeaderH = 84.f;
    static constexpr float kFooterH = 78.f;
    static constexpr float kPad = 24.f;

    HWND hwnd = nullptr;
    float dpiScale = 1.f;
    bool light = true;
    std::wstring locale = L"zh-CN";
    std::wstring windowTitle;
    std::wstring headerTitle;
    std::wstring subtitle;
    std::wstring hintScroll;
    std::wstring hintReady;
    std::wstring declineButton;
    std::wstring acceptButton;
    std::wstring content;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<IWICBitmap> wicBmp;
    ComPtr<ID2D1RenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    UINT bmpW = 0, bmpH = 0;
    std::vector<uint8_t> pixels;
    ComPtr<IDWriteTextFormat> titleFmt, subFmt, bodyFmt, btnFmt, hintFmt;
    ComPtr<IDWriteTextLayout> bodyLayout;

    float contentHeight = 0.f;
    float scrollY = 0.f;
    float maxScroll = 0.f;
    bool reachedBottom = false;
    bool draggingThumb = false;
    float dragStartY = 0.f;
    float dragStartScroll = 0.f;
    int hoverBtn = 0; // 1=close, 2=cancel, 3=accept
    int result = IDCANCEL;
    bool done = false;
    accessibility::contrast::HighContrastPalette hc = accessibility::contrast::querySystemHighContrastPalette();
    accessibility::KeyboardNavigationState keyboardNav;
    std::unique_ptr<accessibility::IslandUiaHost> uiaHost;

    accessibility::RectD toScreen(D2D1_RECT_F r) const {
        if (!hwnd) return {};
        POINT origin{0, 0};
        ClientToScreen(hwnd, &origin);
        return {
            static_cast<double>(origin.x) + static_cast<double>(r.left) * dpiScale,
            static_cast<double>(origin.y) + static_cast<double>(r.top) * dpiScale,
            static_cast<double>(r.right - r.left) * dpiScale,
            static_cast<double>(r.bottom - r.top) * dpiScale,
        };
    }

    accessibility::SemanticTree buildSurfaceTree() const {
        accessibility::NativeSurfaceDescriptor desc{};
        desc.kind = accessibility::NativeSurfaceKind::ConsentDialog;
        desc.visible = hwnd && IsWindowVisible(hwnd) != FALSE;
        desc.title = island::i18n::trWCStr(island::i18n::TextKey::ConsentUiTitle);
        desc.summary = reachedBottom ? island::i18n::trWCStr(island::i18n::TextKey::ConsentUiReadyAgree) : island::i18n::trWCStr(island::i18n::TextKey::ConsentUiScrollHint);
        if (hwnd) {
            RECT wr{};
            if (GetWindowRect(hwnd, &wr)) {
                desc.windowBounds = {static_cast<double>(wr.left), static_cast<double>(wr.top),
                                     static_cast<double>(wr.right - wr.left), static_cast<double>(wr.bottom - wr.top)};
            }
        }
        desc.actions.push_back({L"dotisle.consent.accept", island::i18n::trWCStr(island::i18n::TextKey::ConsentUiAccept),
                                reachedBottom ? island::i18n::trWCStr(island::i18n::TextKey::ConsentUiAcceptDesc) : island::i18n::trWCStr(island::i18n::TextKey::ConsentUiScrollFirst),
                                accessibility::NodeActionKind::AcceptConsent, L"", toScreen(acceptRect()), reachedBottom});
        desc.actions.push_back({L"dotisle.consent.cancel", island::i18n::trWCStr(island::i18n::TextKey::ConsentUiDecline), island::i18n::trWCStr(island::i18n::TextKey::ConsentUiDeclineDesc),
                                accessibility::NodeActionKind::CancelConsent, L"", toScreen(cancelRect()), true});
        desc.actions.push_back({L"dotisle.consent.close", island::i18n::trWCStr(island::i18n::TextKey::CommonActionClose), island::i18n::trWCStr(island::i18n::TextKey::ConsentUiCloseDesc),
                                accessibility::NodeActionKind::DismissSurface, L"", toScreen(closeRect()), true});
        return accessibility::buildNativeSurfaceTree(desc);
    }

    void syncAccessibility(bool emitEvents = false) {
        if (!uiaHost || !hwnd) return;
        const auto tree = buildSurfaceTree();
        keyboardNav.syncTree(tree);
        uiaHost->syncTree(tree, keyboardNav.focusedAutomationId(), emitEvents);
    }

    D2D1_RECT_F bodyBox() const {
        return D2D1::RectF(kPad, kHeaderH, kWidth - kPad, kHeight - kFooterH);
    }
    D2D1_RECT_F closeRect() const {
        return D2D1::RectF(kWidth - 48.f, 18.f, kWidth - 18.f, 48.f);
    }
    D2D1_RECT_F cancelRect() const {
        return D2D1::RectF(kWidth - kPad - 134.f - 12.f - 134.f, kHeight - 56.f, kWidth - kPad - 134.f - 12.f, kHeight - 20.f);
    }
    D2D1_RECT_F acceptRect() const {
        return D2D1::RectF(kWidth - kPad - 134.f, kHeight - 56.f, kWidth - kPad, kHeight - 20.f);
    }
    D2D1_RECT_F thumbRect() const {
        auto box = bodyBox();
        float trackH = (box.bottom - box.top) - 20.f;
        float viewH = (box.bottom - box.top) - 32.f;
        if (maxScroll <= 1.f || contentHeight <= viewH) return D2D1::RectF(0, 0, 0, 0);
        float thumbH = std::max(34.f, trackH * (viewH / contentHeight));
        float ratio = std::clamp(scrollY / maxScroll, 0.f, 1.f);
        float y0 = box.top + 10.f + (trackH - thumbH) * ratio;
        return D2D1::RectF(box.right - 10.f, y0, box.right - 4.f, y0 + thumbH);
    }

    static bool hit(D2D1_RECT_F r, float x, float y) {
        return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
    }

    void updateScroll(float next) {
        const bool wasReached = reachedBottom;
        scrollY = std::clamp(next, 0.f, maxScroll);
        if (maxScroll <= 1.f || scrollY >= maxScroll - 6.f) reachedBottom = true;
        if (!wasReached && reachedBottom && uiaHost) {
            syncAccessibility(true);
            uiaHost->announceLiveRegion(island::i18n::trWCStr(island::i18n::TextKey::ConsentUiReadyClick));
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void initResources() {
        if (!wic) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        if (!d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
        if (!dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw.GetAddressOf()));
        if (!rt && wic && d2d && hwnd) {
            UINT wdpi = GetDpiForWindow(hwnd);
            if (wdpi >= 96) dpiScale = static_cast<float>(wdpi) / 96.f;
            bmpW = static_cast<UINT>(std::lround(kWidth * dpiScale));
            bmpH = static_cast<UINT>(std::lround(kHeight * dpiScale));
            if (SUCCEEDED(wic->CreateBitmap(bmpW, bmpH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &wicBmp))) {
                auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f * dpiScale, 96.f * dpiScale);
                if (SUCCEEDED(d2d->CreateWicBitmapRenderTarget(wicBmp.Get(), props, &rt))) {
                    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
                    rt->CreateSolidColorBrush(D2D1::ColorF(0xffffffu, 1.f), &brush);
                }
            }
        }
        if (dw && !titleFmt) {
            const wchar_t* dwriteLocale = locale.empty() ? L"zh-CN" : locale.c_str();
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 17.5f, dwriteLocale, &titleFmt);
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 12.f, dwriteLocale, &subFmt);
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 13.f, dwriteLocale, &bodyFmt);
            if (bodyFmt) {
                bodyFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                bodyFmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 21.f, 16.5f);
            }
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 13.f, dwriteLocale, &btnFmt);
            if (btnFmt) {
                btnFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                btnFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 11.5f, dwriteLocale, &hintFmt);
            if (hintFmt) hintFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (dw && bodyFmt && !bodyLayout) {
            auto box = bodyBox();
            float textW = (box.right - box.left) - 42.f;
            dw->CreateTextLayout(content.c_str(), static_cast<UINT32>(content.size()), bodyFmt.Get(), textW, 10000.f, &bodyLayout);
            if (bodyLayout) {
                // 对中文章节“一、..七、”及英文章节“1. ..7. ”标题行加粗突出显示
                size_t pos = 0;
                while (pos < content.size()) {
                    size_t nl = content.find(L'\n', pos);
                    size_t end = (nl == std::wstring::npos) ? content.size() : nl;
                    std::wstring_view line(content.data() + pos, end - pos);
                    if (pos == 0 || consent_i18n::isSectionHeadingLine(utf8::wideToUtf8(line))) {
                        DWRITE_TEXT_RANGE rng{static_cast<UINT32>(pos), static_cast<UINT32>(end - pos)};
                        bodyLayout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, rng);
                        if (pos == 0) bodyLayout->SetFontSize(15.f, rng);
                    }
                    if (nl == std::wstring::npos) break;
                    pos = nl + 1;
                }
                DWRITE_TEXT_METRICS tm{};
                bodyLayout->GetMetrics(&tm);
                contentHeight = tm.height + 16.f;
                float viewH = (box.bottom - box.top) - 32.f;
                maxScroll = std::max(0.f, contentHeight - viewH);
                if (maxScroll <= 1.f) reachedBottom = true;
            }
        }
    }

    void paint(HDC hdc) {
        initResources();
        if (!rt || !brush || !wicBmp) return;
        namespace ct = accessibility::contrast::tokens;
        const bool highContrast = hc.enabled;
        const uint32_t bg = highContrast ? hc.windowBg : (light ? ct::kConsentLightBg : ct::kConsentDarkBg);
        const uint32_t cardBg = highContrast ? hc.windowBg : (light ? ct::kConsentLightCardBg : ct::kConsentDarkCardBg);
        const uint32_t borderCol = highContrast ? hc.border : (light ? 0xd0d6e2u : 0x3b4152u);
        const uint32_t fg = highContrast ? hc.windowText : (light ? ct::kConsentLightTextPri : ct::kConsentDarkTextPri);
        const uint32_t muted = highContrast ? hc.windowText : (light ? ct::kConsentLightMuted : ct::kConsentDarkMuted);
        const uint32_t reachedCol = highContrast ? hc.highlight : (light ? ct::kConsentLightReached : 0x4ade80u);
        const uint32_t focusRingCol = highContrast ? hc.highlight : 0x0060d1u;

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(bg, 1.f));

        // 顶部点屿胶囊微标
        brush->SetColor(D2D1::ColorF(highContrast ? hc.buttonFace : 0x0060d1u, highContrast ? 1.f : 0.14f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(kPad, 22.f, kPad + 40.f, 62.f), 12.f, 12.f), brush.Get());
        brush->SetColor(D2D1::ColorF(highContrast ? hc.highlight : 0x0060d1u, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(kPad + 8.f, 36.f, kPad + 32.f, 48.f), 6.f, 6.f), brush.Get());

        // 标题与副标题
        if (titleFmt) {
            brush->SetColor(D2D1::ColorF(fg, 1.f));
            rt->DrawText(headerTitle.c_str(), static_cast<UINT32>(headerTitle.size()), titleFmt.Get(),
                         D2D1::RectF(kPad + 52.f, 20.f, kWidth - 60.f, 44.f), brush.Get());
        }
        if (subFmt) {
            brush->SetColor(D2D1::ColorF(muted, 1.f));
            rt->DrawText(subtitle.c_str(), static_cast<UINT32>(subtitle.size()), subFmt.Get(),
                         D2D1::RectF(kPad + 52.f, 46.f, kWidth - 60.f, 66.f), brush.Get());
        }

        // 右上角关闭按钮
        auto cr = closeRect();
        if (hoverBtn == 1) {
            brush->SetColor(D2D1::ColorF(highContrast ? hc.highlight : (light ? 0x000000u : 0xffffffu), highContrast ? 1.f : 0.08f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(cr, 8.f, 8.f), brush.Get());
        }
        brush->SetColor(D2D1::ColorF(highContrast ? (hoverBtn == 1 ? hc.highlightText : hc.windowText) : muted, 1.f));
        rt->DrawLine(D2D1::Point2F(cr.left + 10.f, cr.top + 10.f), D2D1::Point2F(cr.right - 10.f, cr.bottom - 10.f), brush.Get(), 1.6f);
        rt->DrawLine(D2D1::Point2F(cr.right - 10.f, cr.top + 10.f), D2D1::Point2F(cr.left + 10.f, cr.bottom - 10.f), brush.Get(), 1.6f);

        // 中间圆角条款卡片
        auto box = bodyBox();
        brush->SetColor(D2D1::ColorF(cardBg, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(box, 16.f, 16.f), brush.Get());
        brush->SetColor(D2D1::ColorF(borderCol, 1.f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 16.f, 16.f), brush.Get(), highContrast ? 2.f : 1.f);

        // 裁切渲染滚动正文
        rt->PushAxisAlignedClip(D2D1::RectF(box.left + 12.f, box.top + 12.f, box.right - 16.f, box.bottom - 12.f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (bodyLayout) {
            brush->SetColor(D2D1::ColorF(fg, 1.f));
            rt->DrawTextLayout(D2D1::Point2F(box.left + 18.f, box.top + 16.f - scrollY), bodyLayout.Get(), brush.Get());
        }
        rt->PopAxisAlignedClip();

        // 细圆角滚动条
        auto tr = thumbRect();
        if (tr.bottom > tr.top) {
            const float thumbAlpha = highContrast ? 1.f : (draggingThumb ? 0.85f : ct::kConsentDarkThumbAlpha);
            brush->SetColor(D2D1::ColorF(highContrast ? hc.highlight : muted, thumbAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 3.f, 3.f), brush.Get());
        }

        // 底部阅读状态提示
        if (hintFmt) {
            const std::wstring& tip = reachedBottom ? hintReady : hintScroll;
            brush->SetColor(D2D1::ColorF(reachedBottom ? reachedCol : muted, 1.f));
            rt->DrawText(tip.c_str(), static_cast<UINT32>(tip.size()), hintFmt.Get(),
                         D2D1::RectF(kPad, kHeight - 56.f, cancelRect().left - 12.f, kHeight - 20.f), brush.Get());
        }

        // 「不同意并退出」胶囊按钮
        auto canR = cancelRect();
        const uint32_t canBg = highContrast ? hc.buttonFace : (light ? 0xeef1f6u : 0x262934u);
        brush->SetColor(D2D1::ColorF(canBg, highContrast ? 1.f : (hoverBtn == 2 ? 1.f : 0.92f)));
        rt->FillRoundedRectangle(D2D1::RoundedRect(canR, 18.f, 18.f), brush.Get());
        brush->SetColor(D2D1::ColorF(borderCol, 1.f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(canR, 18.f, 18.f), brush.Get(), highContrast ? 2.f : 1.f);
        if (btnFmt) {
            brush->SetColor(D2D1::ColorF(highContrast ? hc.buttonText : fg, 1.f));
            rt->DrawText(declineButton.c_str(), static_cast<UINT32>(declineButton.size()), btnFmt.Get(), canR, brush.Get());
        }

        // 「同意并继续」主胶囊按钮
        auto accR = acceptRect();
        uint32_t accBg = highContrast
            ? (reachedBottom ? hc.highlight : hc.buttonFace)
            : (reachedBottom ? (hoverBtn == 3 ? ct::kConsentLightAcceptHoverBg : ct::kConsentLightAcceptBg)
                             : (light ? ct::kConsentLightDisabledBg : 0x2b303cu));
        brush->SetColor(D2D1::ColorF(accBg, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(accR, 18.f, 18.f), brush.Get());
        if (highContrast) {
            brush->SetColor(D2D1::ColorF(hc.border, 1.f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(accR, 18.f, 18.f), brush.Get(), 2.f);
        }
        if (btnFmt) {
            const uint32_t accText = highContrast
                ? (reachedBottom ? hc.highlightText : hc.disabledText)
                : (reachedBottom ? 0xffffffu : (light ? ct::kConsentLightDisabledText : ct::kConsentDarkMuted));
            brush->SetColor(D2D1::ColorF(accText, 1.f));
            rt->DrawText(acceptButton.c_str(), static_cast<UINT32>(acceptButton.size()), btnFmt.Get(), accR, brush.Get());
        }

        // 键盘焦点可见焦点环
        if (keyboardNav.isFocusActive()) {
            const auto& fid = keyboardNav.focusedAutomationId();
            D2D1_RECT_F fr{};
            float rad = 18.f;
            if (fid == L"dotisle.consent.accept") { fr = accR; rad = 18.f; }
            else if (fid == L"dotisle.consent.cancel") { fr = canR; rad = 18.f; }
            else if (fid == L"dotisle.consent.close") { fr = cr; rad = 8.f; }
            if (fr.right > fr.left && fr.bottom > fr.top) {
                brush->SetColor(D2D1::ColorF(focusRingCol, 1.f));
                rt->DrawRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(fr.left - 2.5f, fr.top - 2.5f, fr.right + 2.5f, fr.bottom + 2.5f), rad + 2.5f, rad + 2.5f),
                    brush.Get(), 2.2f);
            }
        }

        // 窗口外框微描边
        brush->SetColor(D2D1::ColorF(borderCol, highContrast ? 1.f : 0.9f));
        rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, kWidth - 0.5f, kHeight - 0.5f), brush.Get(), highContrast ? 2.f : 1.f);

        if (SUCCEEDED(rt->EndDraw())) {
            pixels.resize(static_cast<size_t>(bmpW) * bmpH * 4);
            WICRect wrc{0, 0, static_cast<INT>(bmpW), static_cast<INT>(bmpH)};
            if (SUCCEEDED(wicBmp->CopyPixels(&wrc, bmpW * 4, static_cast<UINT>(pixels.size()), pixels.data()))) {
                BITMAPINFO bmi{};
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = static_cast<LONG>(bmpW);
                bmi.bmiHeader.biHeight = -static_cast<LONG>(bmpH);
                bmi.bmiHeader.biPlanes = 1;
                bmi.bmiHeader.biBitCount = 32;
                bmi.bmiHeader.biCompression = BI_RGB;
                RECT rc{};
                GetClientRect(hwnd, &rc);
                int dstW = std::max<int>(1, rc.right - rc.left);
                int dstH = std::max<int>(1, rc.bottom - rc.top);
                SetStretchBltMode(hdc, HALFTONE);
                StretchDIBits(hdc, 0, 0, dstW, dstH, 0, 0, static_cast<int>(bmpW), static_cast<int>(bmpH),
                              pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
            }
        }
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<ConsentDialog*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            auto* dlg = reinterpret_cast<ConsentDialog*>(cs->lpCreateParams);
            if (dlg) dlg->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(dlg));
            return TRUE;
        }
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
        switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            self->paint(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            self->updateScroll(self->scrollY - static_cast<float>(delta) * 0.42f);
            return 0;
        }
        case WM_GETOBJECT:
            if (self->uiaHost) {
                self->syncAccessibility(false);
                if (auto res = self->uiaHost->handleGetObject(wp, lp)) return *res;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case accessibility::IslandUiaHost::kDefaultAsyncDispatchMessage:
            if (self->uiaHost) self->uiaHost->drainPendingActions();
            return 0;
        case WM_SYSCOLORCHANGE:
        case WM_THEMECHANGED:
        case WM_SETTINGCHANGE:
            self->light = isSystemLightTheme();
            self->hc = accessibility::contrast::querySystemHighContrastPalette();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) { self->result = IDCANCEL; self->done = true; DestroyWindow(hwnd); return 0; }
            if (wp == VK_DOWN) { self->updateScroll(self->scrollY + 48.f); return 0; }
            if (wp == VK_UP) { self->updateScroll(self->scrollY - 48.f); return 0; }
            if (wp == VK_NEXT) { self->updateScroll(self->scrollY + 280.f); return 0; }
            if (wp == VK_PRIOR) { self->updateScroll(self->scrollY - 280.f); return 0; }
            if (wp == VK_HOME) { self->updateScroll(0.f); return 0; }
            if (wp == VK_END) { self->updateScroll(self->maxScroll); return 0; }
            if (wp == VK_TAB || wp == VK_RETURN || wp == VK_SPACE) {
                const auto key = accessibility::keyboardKeyFromWin32Vk(static_cast<uint32_t>(wp));
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                const auto tree = self->buildSurfaceTree();
                const auto outcome = self->keyboardNav.handleKeyDown(key, shift, false, tree);
                if (outcome.handled) {
                    if (outcome.activateNode) {
                        if (outcome.activateNode->actionKind == accessibility::NodeActionKind::AcceptConsent && self->reachedBottom) {
                            self->result = IDOK;
                            self->done = true;
                            DestroyWindow(hwnd);
                            return 0;
                        }
                        if (outcome.activateNode->actionKind == accessibility::NodeActionKind::CancelConsent ||
                            outcome.activateNode->actionKind == accessibility::NodeActionKind::DismissSurface) {
                            self->result = IDCANCEL;
                            self->done = true;
                            DestroyWindow(hwnd);
                            return 0;
                        }
                    }
                    self->syncAccessibility(true);
                    if (outcome.focusChanged && self->uiaHost) self->uiaHost->notifyFocusChanged();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            return 0;
        case WM_NCDESTROY:
            if (self->uiaHost) self->uiaHost->disconnect();
            return 0;
        case WM_MOUSEMOVE: {
            float x = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            float y = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            if (self->draggingThumb) {
                auto box = self->bodyBox();
                auto tr = self->thumbRect();
                float trackH = std::max(1.f, (box.bottom - box.top) - 20.f - (tr.bottom - tr.top));
                self->updateScroll(self->dragStartScroll + (y - self->dragStartY) * (self->maxScroll / trackH));
                return 0;
            }
            int nextHover = 0;
            if (hit(self->closeRect(), x, y)) nextHover = 1;
            else if (hit(self->cancelRect(), x, y)) nextHover = 2;
            else if (self->reachedBottom && hit(self->acceptRect(), x, y)) nextHover = 3;
            if (nextHover != self->hoverBtn) {
                self->hoverBtn = nextHover;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, nextHover != 0 ? IDC_HAND : IDC_ARROW));
            return 0;
        }
        case WM_LBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            float y = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            if (hit(self->closeRect(), x, y) || hit(self->cancelRect(), x, y)) {
                self->result = IDCANCEL;
                self->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (self->reachedBottom && hit(self->acceptRect(), x, y)) {
                self->result = IDOK;
                self->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            auto tr = self->thumbRect();
            if (tr.bottom > tr.top && x >= tr.left - 6.f && x <= tr.right + 6.f && y >= tr.top && y <= tr.bottom) {
                self->draggingThumb = true;
                self->dragStartY = y;
                self->dragStartScroll = self->scrollY;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (y < kHeaderH) {
                ReleaseCapture();
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                return 0;
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (self->draggingThumb) {
                self->draggingThumb = false;
                ReleaseCapture();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_CLOSE:
            self->result = IDCANCEL;
            self->done = true;
            DestroyWindow(hwnd);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    int show(HINSTANCE inst) {
        light = isSystemLightTheme();
        UINT dpi = GetDpiForSystem();
        dpiScale = std::max(1.f, static_cast<float>(dpi) / 96.f);
        WNDCLASSW wc{};
        wc.lpfnWndProc = wndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"DotIsle.ConsentDialog.v2";
        RegisterClassW(&wc);

        int pxW = static_cast<int>(std::lround(kWidth * dpiScale));
        int pxH = static_cast<int>(std::lround(kHeight * dpiScale));
        RECT wa{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        int x = wa.left + ((wa.right - wa.left) - pxW) / 2;
        int y = wa.top + ((wa.bottom - wa.top) - pxH) / 2;

        hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, windowTitle.c_str(),
                               WS_POPUP | WS_VISIBLE, x, y, pxW, pxH, nullptr, nullptr, inst, this);
        if (!hwnd) return -1;
        uiaHost = std::make_unique<accessibility::IslandUiaHost>(
            hwnd,
            [this](const accessibility::SemanticNode& node) {
                if (node.actionKind == accessibility::NodeActionKind::AcceptConsent && reachedBottom) {
                    result = IDOK;
                    done = true;
                    if (hwnd) DestroyWindow(hwnd);
                } else if (node.actionKind == accessibility::NodeActionKind::CancelConsent ||
                           node.actionKind == accessibility::NodeActionKind::DismissSurface) {
                    result = IDCANCEL;
                    done = true;
                    if (hwnd) DestroyWindow(hwnd);
                }
            });
        syncAccessibility(false);
        DWORD corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        BOOL dark = light ? FALSE : TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        UpdateWindow(hwnd);

        MSG msg{};
        while (!done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (uiaHost) {
            uiaHost->disconnect();
            uiaHost.reset();
        }
        // 退出前主动释放离屏位图与像素缓冲，避免主进程残留数 MB 一次性冷内存
        pixels.clear();
        pixels.shrink_to_fit();
        bodyLayout.Reset();
        brush.Reset();
        rt.Reset();
        wicBmp.Reset();
        return result;
    }
};

} // namespace

bool consent(const Path& data) {
    auto name = data.wstring();
    std::ranges::replace(name, L'/', L'\\');
    CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
    auto identity = L"Local.DotIsle.Consent." + digest(winrt::to_string(name));
    Handle mutex(CreateMutexW(nullptr, FALSE, identity.c_str()));
    require(mutex.value != nullptr, island::i18n::trWCStr(island::i18n::TextKey::ConsentErrLockRecord));
    auto result = WaitForSingleObject(mutex.value, INFINITE);
    require(result == WAIT_OBJECT_0 || result == WAIT_ABANDONED, island::i18n::trWCStr(island::i18n::TextKey::ConsentErrLockRecord));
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

    std::string configuredLang;
    try {
        auto settingsPath = data / L"settings.json";
        if (std::filesystem::exists(settingsPath)) {
            auto settingsObj = Object::Parse(readJson(settingsPath));
            if (auto lv = settingsObj.TryLookup(L"Language"); lv && lv.ValueType() == JsonValueType::String) {
                configuredLang = utf8::wideToUtf8(lv.GetString());
            }
        }
    } catch (...) {}
    const LANGID uiLang = GetUserDefaultUILanguage();
    const std::string systemLang = (PRIMARYLANGID(uiLang) == LANG_ENGLISH) ? "en-US" : "zh-CN";
    const auto copy = consent_i18n::copyForLocale(consent_i18n::resolveConsentLocale(configuredLang, systemLang));

    HMODULE module{};
    require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&isSystemLightTheme), &module) != FALSE, island::i18n::trWCStr(island::i18n::TextKey::ConsentErrLocateRes));
    auto resource = FindResourceW(module, MAKEINTRESOURCEW(copy.disclaimerResourceId), RT_RCDATA);
    if (!resource) {
        resource = FindResourceW(module, MAKEINTRESOURCEW(102), RT_RCDATA);
    }
    require(resource != nullptr, island::i18n::trWCStr(island::i18n::TextKey::ConsentErrMissingRes));
    auto bytes = static_cast<const char*>(LockResource(LoadResource(module, resource)));
    require(bytes != nullptr, island::i18n::trWCStr(island::i18n::TextKey::ConsentErrMissingRes));
    std::string raw(bytes, SizeofResource(module, resource));
    std::erase(raw, '\r');

    ConsentDialog dlg;
    dlg.locale = utf8::utf8ToWide(copy.locale);
    dlg.windowTitle = utf8::utf8ToWide(copy.windowTitle);
    dlg.headerTitle = utf8::utf8ToWide(copy.headerTitle);
    dlg.subtitle = utf8::utf8ToWide(copy.subtitle);
    dlg.hintScroll = utf8::utf8ToWide(copy.hintScroll);
    dlg.hintReady = utf8::utf8ToWide(copy.hintReady);
    dlg.declineButton = utf8::utf8ToWide(copy.declineButton);
    dlg.acceptButton = utf8::utf8ToWide(copy.acceptButton);
    dlg.content = std::wstring(winrt::to_hstring(raw));
    int decision = dlg.show(module);
    require(decision != -1, island::i18n::trWCStr(island::i18n::TextKey::ConsentErrOpenDlg));
    if (decision != IDOK) return false;

    auto receipt = Object::Parse(LR"({"accepted":true,"appVersion":"6.0.0","revision":"2026-11-17.1"})");
    receipt.SetNamedValue(L"sha256", str(digest(raw)));
    receipt.SetNamedValue(L"acceptedAtUnix", num(static_cast<double>(std::time(nullptr))));
    saveJson(file, receipt);
    return true;
}

} // namespace island
