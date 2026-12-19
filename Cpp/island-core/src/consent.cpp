// 现代化 Direct2D + DirectWrite 自绘免责声明弹窗：
// 自适应系统深浅色、DWM 原生圆角、平滑滚动与分段排版，彻底取代传统 Win32 灰框文本框。
#include "store.h"
#include "uia_focus.h"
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

struct ConsentDialog {
    static constexpr float kWidth = 580.f;
    static constexpr float kHeight = 620.f;
    static constexpr float kHeaderH = 80.f;
    static constexpr float kSummaryH = 56.f;
    static constexpr float kSummaryGap = 12.f;
    static constexpr float kFooterH = 78.f;
    static constexpr float kPad = 24.f;

    HWND hwnd = nullptr;
    float dpiScale = 1.f;
    bool light = true;
    std::wstring content;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<IWICBitmap> wicBmp;
    ComPtr<ID2D1RenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    UINT bmpW = 0, bmpH = 0;
    std::vector<uint8_t> pixels;
    ComPtr<IDWriteTextFormat> titleFmt, subFmt, summaryFmt, bodyFmt, btnFmt, hintFmt;
    ComPtr<IDWriteTextLayout> bodyLayout;

    float contentHeight = 0.f;
    float scrollY = 0.f;
    float maxScroll = 0.f;
    bool draggingThumb = false;
    float dragStartY = 0.f;
    float dragStartScroll = 0.f;
    int hoverBtn = 0; // 1=close, 2=cancel, 3=accept
    int result = IDCANCEL;
    bool done = false;
    a11y::SurfaceUiaHost uia;

    static a11y::DipRect toDip(const D2D1_RECT_F& r) noexcept {
        return a11y::DipRect{r.left, r.top, r.right - r.left, r.bottom - r.top};
    }

    void syncAccessibility() {
        a11y::A11yTreeSnapshot snap{};
        snap.surface = a11y::SurfaceKind::ConsentDialog;
        snap.rootName = L"点屿 · 使用声明与免责条款";
        snap.rootRole = a11y::A11yRole::Window;
        snap.statusText = L"可滚动查阅完整条款，同意后仅本机记录一次";
        snap.interactive = true;
        snap.rootBounds = a11y::DipRect{0.f, 0.f, kWidth, kHeight};
        snap.dpiScale = dpiScale;

        a11y::A11yNode doc{};
        doc.id = L"disclaimer";
        doc.name = L"使用声明与免责条款正文";
        doc.helpText = L"使用上下方向键或翻页键滚动阅读条款";
        doc.value = content;
        doc.role = a11y::A11yRole::Document;
        doc.patterns = a11y::kPatternValue | a11y::kPatternInvoke;
        doc.bounds = toDip(bodyBox());
        doc.cornerRadius = 16.f;
        doc.enabled = true;
        doc.focusable = true;
        snap.nodes.push_back(std::move(doc));

        a11y::A11yNode cancelBtn{};
        cancelBtn.id = L"cancel";
        cancelBtn.name = L"不同意并退出";
        cancelBtn.role = a11y::A11yRole::Button;
        cancelBtn.patterns = a11y::kPatternInvoke;
        cancelBtn.bounds = toDip(cancelRect());
        cancelBtn.cornerRadius = 18.f;
        cancelBtn.enabled = true;
        cancelBtn.focusable = true;
        snap.nodes.push_back(std::move(cancelBtn));

        a11y::A11yNode acceptBtn{};
        acceptBtn.id = L"accept";
        acceptBtn.name = L"同意并继续";
        acceptBtn.helpText = L"同意条款并继续使用点屿";
        acceptBtn.role = a11y::A11yRole::Button;
        acceptBtn.patterns = a11y::kPatternInvoke;
        acceptBtn.bounds = toDip(acceptRect());
        acceptBtn.cornerRadius = 18.f;
        acceptBtn.enabled = true;
        acceptBtn.focusable = true;
        snap.nodes.push_back(std::move(acceptBtn));

        a11y::A11yNode closeBtn{};
        closeBtn.id = L"close";
        closeBtn.name = L"关闭";
        closeBtn.role = a11y::A11yRole::Button;
        closeBtn.patterns = a11y::kPatternInvoke;
        closeBtn.bounds = toDip(closeRect());
        closeBtn.cornerRadius = 8.f;
        closeBtn.enabled = true;
        closeBtn.focusable = true;
        snap.nodes.push_back(std::move(closeBtn));

        uia.syncSnapshot(std::move(snap));
    }

    bool activateControl(const std::wstring& id) {
        if (id == L"close" || id == L"cancel") {
            result = IDCANCEL;
            done = true;
            uia.disconnect();
            if (hwnd) DestroyWindow(hwnd);
            return true;
        }
        if (id == L"accept") {
            result = IDOK;
            done = true;
            uia.disconnect();
            if (hwnd) DestroyWindow(hwnd);
            return true;
        }
        if (id == L"disclaimer") {
            updateScroll(scrollY + 280.f);
            return true;
        }
        return false;
    }

    D2D1_RECT_F summaryBox() const {
        return D2D1::RectF(kPad, kHeaderH, kWidth - kPad, kHeaderH + kSummaryH);
    }
    D2D1_RECT_F bodyBox() const {
        return D2D1::RectF(kPad, kHeaderH + kSummaryH + kSummaryGap, kWidth - kPad, kHeight - kFooterH);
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
        scrollY = std::clamp(next, 0.f, maxScroll);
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
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 17.5f, L"zh-CN", &titleFmt);
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 12.f, L"zh-CN", &subFmt);
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 12.f, L"zh-CN", &summaryFmt);
            if (summaryFmt) {
                summaryFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                summaryFmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 18.f, 14.5f);
            }
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 13.f, L"zh-CN", &bodyFmt);
            if (bodyFmt) {
                bodyFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                bodyFmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 21.f, 16.5f);
            }
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 13.f, L"zh-CN", &btnFmt);
            if (btnFmt) {
                btnFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                btnFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"zh-CN", &hintFmt);
            if (hintFmt) hintFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        if (dw && bodyFmt && !bodyLayout) {
            auto box = bodyBox();
            float textW = (box.right - box.left) - 42.f;
            dw->CreateTextLayout(content.c_str(), static_cast<UINT32>(content.size()), bodyFmt.Get(), textW, 10000.f, &bodyLayout);
            if (bodyLayout) {
                // 对以“一、”“二、”等开头的章节标题行加粗突出显示
                size_t pos = 0;
                while (pos < content.size()) {
                    size_t nl = content.find(L'\n', pos);
                    size_t end = (nl == std::wstring::npos) ? content.size() : nl;
                    std::wstring_view line(content.data() + pos, end - pos);
                    if (pos == 0 || line.starts_with(L"一、") || line.starts_with(L"二、") || line.starts_with(L"三、") ||
                        line.starts_with(L"四、") || line.starts_with(L"五、") || line.starts_with(L"六、") || line.starts_with(L"七、")) {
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
            }
        }
    }

    void paint(HDC hdc) {
        initResources();
        if (!rt || !brush || !wicBmp) return;
        const uint32_t bg = light ? 0xf8f9fcu : 0x16181du;
        const uint32_t cardBg = light ? 0xffffffu : 0x1e2027u;
        const uint32_t borderCol = light ? 0xe2e6efu : 0x2f3340u;
        const uint32_t fg = light ? 0x18191cu : 0xf4f6fau;
        const uint32_t muted = light ? 0x6b7280u : 0x9aa4b2u;

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(bg, 1.f));

        // 顶部点屿胶囊微标
        brush->SetColor(D2D1::ColorF(0x007affu, 0.14f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(kPad, 22.f, kPad + 40.f, 62.f), 12.f, 12.f), brush.Get());
        brush->SetColor(D2D1::ColorF(0x007affu, 0.96f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(kPad + 8.f, 36.f, kPad + 32.f, 48.f), 6.f, 6.f), brush.Get());

        // 标题与副标题
        if (titleFmt) {
            brush->SetColor(D2D1::ColorF(fg, 0.98f));
            static constexpr std::wstring_view kTitle = L"点屿 · 使用声明与免责条款";
            rt->DrawText(kTitle.data(), static_cast<UINT32>(kTitle.size()), titleFmt.Get(),
                         D2D1::RectF(kPad + 52.f, 20.f, kWidth - 60.f, 44.f), brush.Get());
        }
        if (subFmt) {
            brush->SetColor(D2D1::ColorF(muted, 0.92f));
            static constexpr std::wstring_view kSub = L"阅读核心摘要与完整条款后，点击「同意并继续」即可启动";
            rt->DrawText(kSub.data(), static_cast<UINT32>(kSub.size()), subFmt.Get(),
                         D2D1::RectF(kPad + 52.f, 46.f, kWidth - 60.f, 66.f), brush.Get());
        }

        // 右上角关闭按钮
        auto cr = closeRect();
        if (hoverBtn == 1) {
            brush->SetColor(D2D1::ColorF(light ? 0x000000u : 0xffffffu, 0.08f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(cr, 8.f, 8.f), brush.Get());
        }
        brush->SetColor(D2D1::ColorF(muted, 0.9f));
        rt->DrawLine(D2D1::Point2F(cr.left + 10.f, cr.top + 10.f), D2D1::Point2F(cr.right - 10.f, cr.bottom - 10.f), brush.Get(), 1.6f);
        rt->DrawLine(D2D1::Point2F(cr.right - 10.f, cr.top + 10.f), D2D1::Point2F(cr.left + 10.f, cr.bottom - 10.f), brush.Get(), 1.6f);

        // 顶部精简摘要卡片
        auto sumBox = summaryBox();
        brush->SetColor(D2D1::ColorF(0x007affu, light ? 0.07f : 0.14f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(sumBox, 12.f, 12.f), brush.Get());
        brush->SetColor(D2D1::ColorF(0x007affu, light ? 0.22f : 0.30f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(sumBox, 12.f, 12.f), brush.Get(), 1.f);
        if (summaryFmt) {
            brush->SetColor(D2D1::ColorF(fg, 0.92f));
            static constexpr std::wstring_view kSummary = L"摘要：点屿免费开源，设置与记录仅保存在本机；天气、歌词与更新按需联网。下方可随时滚动查阅完整条款。";
            rt->DrawText(kSummary.data(), static_cast<UINT32>(kSummary.size()), summaryFmt.Get(),
                         D2D1::RectF(sumBox.left + 14.f, sumBox.top + 10.f, sumBox.right - 14.f, sumBox.bottom - 8.f), brush.Get());
        }

        // 中间圆角条款卡片
        auto box = bodyBox();
        brush->SetColor(D2D1::ColorF(cardBg, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(box, 16.f, 16.f), brush.Get());
        brush->SetColor(D2D1::ColorF(borderCol, 1.f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 16.f, 16.f), brush.Get(), 1.f);

        // 裁切渲染滚动正文
        rt->PushAxisAlignedClip(D2D1::RectF(box.left + 12.f, box.top + 12.f, box.right - 16.f, box.bottom - 12.f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (bodyLayout) {
            brush->SetColor(D2D1::ColorF(fg, 0.92f));
            rt->DrawTextLayout(D2D1::Point2F(box.left + 18.f, box.top + 16.f - scrollY), bodyLayout.Get(), brush.Get());
        }
        rt->PopAxisAlignedClip();

        // 细圆角滚动条
        auto tr = thumbRect();
        if (tr.bottom > tr.top) {
            brush->SetColor(D2D1::ColorF(muted, draggingThumb ? 0.65f : 0.36f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 3.f, 3.f), brush.Get());
        }

        // 底部阅读状态提示
        if (hintFmt) {
            static constexpr std::wstring_view tip = L"可滚动查阅完整条款，同意后仅本机记录一次";
            brush->SetColor(D2D1::ColorF(muted, 0.92f));
            rt->DrawText(tip.data(), static_cast<UINT32>(tip.size()), hintFmt.Get(),
                         D2D1::RectF(kPad, kHeight - 56.f, cancelRect().left - 12.f, kHeight - 20.f), brush.Get());
        }

        // 「不同意并退出」胶囊按钮
        auto canR = cancelRect();
        brush->SetColor(D2D1::ColorF(light ? 0xeef1f6u : 0x262934u, hoverBtn == 2 ? 1.f : 0.88f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(canR, 18.f, 18.f), brush.Get());
        brush->SetColor(D2D1::ColorF(borderCol, 1.f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(canR, 18.f, 18.f), brush.Get(), 1.f);
        if (btnFmt) {
            brush->SetColor(D2D1::ColorF(fg, 0.92f));
            static constexpr std::wstring_view kNo = L"不同意并退出";
            rt->DrawText(kNo.data(), static_cast<UINT32>(kNo.size()), btnFmt.Get(), canR, brush.Get());
        }

        // 「同意并继续」主胶囊按钮（打开即启用，仍须用户主动点击确认）
        auto accR = acceptRect();
        uint32_t accBg = hoverBtn == 3 ? 0x0066d6u : 0x007affu;
        brush->SetColor(D2D1::ColorF(accBg, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(accR, 18.f, 18.f), brush.Get());
        if (btnFmt) {
            brush->SetColor(D2D1::ColorF(0xffffffu, 1.f));
            static constexpr std::wstring_view kYes = L"同意并继续";
            rt->DrawText(kYes.data(), static_cast<UINT32>(kYes.size()), btnFmt.Get(), accR, brush.Get());
        }

        // 窗口外框微描边
        brush->SetColor(D2D1::ColorF(borderCol, 0.9f));
        rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, kWidth - 0.5f, kHeight - 0.5f), brush.Get(), 1.f);

        // 键盘焦点双色高对比度焦点环（WCAG 2.2 2.4.7）
        if (auto focused = uia.state().focusedNode()) {
            a11y::drawFocusRing(rt.Get(), brush.Get(), focused->bounds, focused->cornerRadius, a11y::querySystemFocusRingStyle());
        }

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
        case WM_GETOBJECT: {
            LRESULT uiaRes = 0;
            if (self->uia.handleGetObject(hwnd, wp, lp, uiaRes)) return uiaRes;
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        case WM_SETFOCUS:
            self->syncAccessibility();
            self->uia.state().enterFocusMode();
            self->uia.notifyFocusChanged();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_KILLFOCUS:
            self->uia.state().exitFocusMode();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_DESTROY:
            self->uia.disconnect();
            return 0;
        case WM_KEYDOWN: {
            if (wp == VK_ESCAPE) {
                self->result = IDCANCEL;
                self->done = true;
                self->uia.disconnect();
                DestroyWindow(hwnd);
                return 0;
            }
            if (wp == VK_DOWN) { self->updateScroll(self->scrollY + 48.f); return 0; }
            if (wp == VK_UP) { self->updateScroll(self->scrollY - 48.f); return 0; }
            if (wp == VK_NEXT) { self->updateScroll(self->scrollY + 280.f); return 0; }
            if (wp == VK_PRIOR) { self->updateScroll(self->scrollY - 280.f); return 0; }
            if (wp == VK_HOME) { self->updateScroll(0.f); return 0; }
            if (wp == VK_END) { self->updateScroll(self->maxScroll); return 0; }
            const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const auto action = a11y::translateWin32Key(wp, shiftDown, false);
            if (action == a11y::KeyAction::Tab || action == a11y::KeyAction::ShiftTab ||
                action == a11y::KeyAction::Next || action == a11y::KeyAction::Prev) {
                const auto res = self->uia.state().handleKey(action);
                if (res.focusChanged) {
                    self->uia.notifyFocusChanged();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (action == a11y::KeyAction::Activate) {
                if (auto focused = self->uia.state().focusedNode()) {
                    self->activateControl(focused->id);
                }
                return 0;
            }
            return 0;
        }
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
            else if (hit(self->acceptRect(), x, y)) nextHover = 3;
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
            if (hit(self->acceptRect(), x, y)) {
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

        hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"点屿 · 使用声明与免责条款",
                               WS_POPUP | WS_VISIBLE, x, y, pxW, pxH, nullptr, nullptr, inst, this);
        if (!hwnd) return -1;
        DWORD corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        BOOL dark = light ? FALSE : TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        uia.attach(hwnd);
        uia.setCallbacks({
            .onInvoke = [this](const std::wstring& id) { return activateControl(id); },
            .onToggle = [this](const std::wstring& id) { return activateControl(id); },
            .onSetRangeValue = {},
            .onSetFocus = [this](const std::wstring&) {
                if (hwnd) {
                    SetFocus(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                uia.notifyFocusChanged();
                return true;
            }
        });
        syncAccessibility();
        SetFocus(hwnd);
        uia.state().enterFocusMode(L"disclaimer");
        uia.notifyFocusChanged();
        UpdateWindow(hwnd);

        MSG msg{};
        while (!done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        uia.disconnect();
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
    auto resource = FindResourceW(module, MAKEINTRESOURCEW(102), RT_RCDATA);
    require(resource != nullptr, L"缺少使用声明");
    auto bytes = static_cast<const char*>(LockResource(LoadResource(module, resource)));
    require(bytes != nullptr, L"缺少使用声明");
    std::string raw(bytes, SizeofResource(module, resource));
    std::erase(raw, '\r');

    ConsentDialog dlg;
    dlg.content = std::wstring(winrt::to_hstring(raw));
    int decision = dlg.show(module);
    require(decision != -1, L"无法打开使用声明");
    if (decision != IDOK) return false;

    auto receipt = Object::Parse(LR"({"accepted":true,"appVersion":"5.6.2","revision":"2026-11-17.1"})");
    receipt.SetNamedValue(L"sha256", str(digest(raw)));
    receipt.SetNamedValue(L"acceptedAtUnix", num(static_cast<double>(std::time(nullptr))));
    saveJson(file, receipt);
    return true;
}

} // namespace island
