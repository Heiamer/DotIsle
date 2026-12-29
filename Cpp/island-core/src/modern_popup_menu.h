#pragma once
// 现代 Direct2D + DirectWrite 自绘圆角弹出菜单（薄 Win32 外壳，取代老式系统弹出菜单）。
#ifdef _WIN32

#include "modern_ui_core.h"
#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

namespace island::modern_ui {

namespace detail {

inline std::atomic<HWND>& activePopupMenuWindow() noexcept {
    static std::atomic<HWND> s_hwnd{nullptr};
    return s_hwnd;
}

inline bool querySystemLightTheme() noexcept {
    DWORD val = 1;
    DWORD sz = sizeof(val);
    RegGetValueW(HKEY_CURRENT_USER,
                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme",
                 RRF_RT_REG_DWORD,
                 nullptr,
                 &val,
                 &sz);
    return val != 0;
}

inline void applyDwmRoundedAndTheme(HWND hwnd, bool light) noexcept {
    if (!hwnd) return;
    const BOOL dark = light ? FALSE : TRUE;
    constexpr DWORD kDarkAttr = 20;      // DWMWA_USE_IMMERSIVE_DARK_MODE
    constexpr DWORD kDarkAttrLegacy = 19;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDarkAttr, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, kDarkAttrLegacy, &dark, sizeof(dark));
    }
    constexpr DWORD kCornerAttr = 33;    // DWMWA_WINDOW_CORNER_PREFERENCE
    constexpr DWORD kCornerRound = 2;    // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, kCornerAttr, &kCornerRound, sizeof(kCornerRound));
}

struct PopupMenuWindow {
    std::vector<MenuItemSpec> items;
    MenuMetrics metrics{};
    PopupMenuLayout layout{};
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    float dpiScale = 1.f;
    bool light = true;
    int hoverIndex = -1;
    float scrollY = 0.f;
    uint32_t chosenId = 0;
    bool finished = false;

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
    Microsoft::WRL::ComPtr<IDWriteFactory> dw;
    Microsoft::WRL::ComPtr<IWICBitmap> wicBmp;
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textFmt;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> checkFmt;
    UINT bmpW = 0;
    UINT bmpH = 0;
    std::vector<uint8_t> pixels;

    void initFactories() {
        if (!wic) {
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        }
        if (!d2d) {
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
        }
        if (!dw) {
            DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                reinterpret_cast<IUnknown**>(dw.GetAddressOf()));
        }
        if (dw && !textFmt) {
            dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 13.f, L"zh-CN", &textFmt);
            if (textFmt) {
                textFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                textFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
                if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(textFmt.Get(), &ellipsis))) {
                    textFmt->SetTrimming(&trim, ellipsis.Get());
                }
            }
            dw->CreateTextFormat(L"Segoe UI Symbol", nullptr, DWRITE_FONT_WEIGHT_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                 12.f, L"zh-CN", &checkFmt);
            if (checkFmt) {
                checkFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                checkFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
    }

    std::vector<float> measureWidths() {
        initFactories();
        std::vector<float> widths(items.size(), 0.f);
        if (!dw || !textFmt) return widths;
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].separator || items[i].label.empty()) continue;
            Microsoft::WRL::ComPtr<IDWriteTextLayout> tl;
            if (SUCCEEDED(dw->CreateTextLayout(items[i].label.c_str(),
                                               static_cast<UINT32>(items[i].label.size()),
                                               textFmt.Get(), 600.f, 40.f, &tl)) && tl) {
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(tl->GetMetrics(&tm))) {
                    widths[i] = tm.widthIncludingTrailingWhitespace;
                }
            }
        }
        return widths;
    }

    void ensureRenderTarget() {
        initFactories();
        if (rt || !wic || !d2d || !hwnd) return;
        bmpW = static_cast<UINT>(std::max(1l, std::lround(layout.width * dpiScale)));
        bmpH = static_cast<UINT>(std::max(1l, std::lround(layout.height * dpiScale)));
        if (SUCCEEDED(wic->CreateBitmap(bmpW, bmpH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &wicBmp))) {
            auto props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                96.f * dpiScale, 96.f * dpiScale);
            if (SUCCEEDED(d2d->CreateWicBitmapRenderTarget(wicBmp.Get(), props, &rt))) {
                rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
                rt->CreateSolidColorBrush(D2D1::ColorF(0xffffffu, 1.f), &brush);
            }
        }
    }

    void paint(HDC hdc) {
        ensureRenderTarget();
        if (!rt || !brush || !wicBmp) return;

        const uint32_t bg = light ? 0xfbfcfeu : 0x1c202au;
        const uint32_t borderCol = light ? 0xd4dae6u : 0x353c4du;
        const uint32_t hoverBg = light ? 0xebeff7u : 0x2b3242u;
        const uint32_t fg = light ? 0x151a24u : 0xf1f5f9u;
        const uint32_t muted = light ? 0x8590a3u : 0x768298u;
        const uint32_t sepCol = light ? 0xe3e7f0u : 0x2e3545u;
        const uint32_t accent = light ? 0x2563ebu : 0x60a5fau;
        const uint32_t danger = light ? 0xdc2626u : 0xf87171u;

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(bg, 1.f));

        // 绘制菜单项与分割线
        const D2D1_RECT_F clipRect = D2D1::RectF(0.f, metrics.outerPaddingY * 0.5f,
                                                 layout.width, layout.height - metrics.outerPaddingY * 0.5f);
        rt->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_ALIASED);

        for (size_t i = 0; i < layout.items.size() && i < items.size(); ++i) {
            const auto& row = layout.items[i];
            const auto& spec = items[i];
            const float rowTop = row.rect.top - scrollY;
            const float rowBottom = row.rect.bottom - scrollY;
            if (rowBottom < 0.f || rowTop > layout.height) continue;

            if (row.separator) {
                const float midY = std::floor((rowTop + rowBottom) * 0.5f) + 0.5f;
                brush->SetColor(D2D1::ColorF(sepCol, 1.f));
                rt->DrawLine(D2D1::Point2F(row.rect.left + 8.f, midY),
                             D2D1::Point2F(row.rect.right - 8.f, midY), brush.Get(), 1.f);
                continue;
            }

            const bool isHover = (static_cast<int>(i) == hoverIndex) && row.enabled;
            if (isHover) {
                brush->SetColor(D2D1::ColorF(hoverBg, 1.f));
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(row.rect.left, rowTop + 1.f, row.rect.right, rowBottom - 1.f),
                                      metrics.itemCornerRadius, metrics.itemCornerRadius),
                    brush.Get());
            }

            if (row.checked && checkFmt) {
                brush->SetColor(D2D1::ColorF(accent, 1.f));
                const D2D1_RECT_F chkRect = D2D1::RectF(row.rect.left + 4.f, rowTop,
                                                        row.rect.left + metrics.checkColumnWidth, rowBottom);
                rt->DrawTextW(L"\u2713", 1, checkFmt.Get(), chkRect, brush.Get());
            }

            if (textFmt && !spec.label.empty()) {
                const uint32_t textCol = !row.enabled ? muted : (row.destructive ? danger : fg);
                brush->SetColor(D2D1::ColorF(textCol, 1.f));
                const D2D1_RECT_F txtRect = D2D1::RectF(row.rect.left + metrics.checkColumnWidth,
                                                        rowTop, row.rect.right - 10.f, rowBottom);
                rt->DrawTextW(spec.label.c_str(), static_cast<UINT32>(spec.label.size()),
                              textFmt.Get(), txtRect, brush.Get());
            }
        }

        // 若存在纵向滚动则绘制极简滚动条指示器
        if (layout.scrollable && layout.maxScrollY > 1.f && layout.contentHeight > 1.f) {
            const float trackTop = 8.f;
            const float trackH = std::max(24.f, layout.height - 16.f);
            const float thumbH = std::max(28.f, trackH * (layout.height / layout.contentHeight));
            const float ratio = std::clamp(scrollY / layout.maxScrollY, 0.f, 1.f);
            const float y0 = trackTop + (trackH - thumbH) * ratio;
            brush->SetColor(D2D1::ColorF(muted, 0.45f));
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(layout.width - 5.f, y0, layout.width - 2.f, y0 + thumbH), 1.5f, 1.5f),
                brush.Get());
        }

        rt->PopAxisAlignedClip();

        // 外框细描边
        brush->SetColor(D2D1::ColorF(borderCol, 1.f));
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, layout.width - 0.5f, layout.height - 0.5f),
                              metrics.cornerRadius, metrics.cornerRadius),
            brush.Get(), 1.f);

        rt->EndDraw();

        const UINT stride = bmpW * 4;
        pixels.resize(static_cast<size_t>(stride) * bmpH);
        WICRect rc{0, 0, static_cast<INT>(bmpW), static_cast<INT>(bmpH)};
        if (SUCCEEDED(wicBmp->CopyPixels(&rc, stride, static_cast<UINT>(pixels.size()), pixels.data()))) {
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = static_cast<LONG>(bmpW);
            bmi.bmiHeader.biHeight = -static_cast<LONG>(bmpH);
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, 0, 0, static_cast<int>(bmpW), static_cast<int>(bmpH),
                          0, 0, static_cast<int>(bmpW), static_cast<int>(bmpH),
                          pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }
    }

    void ensureRowVisible(int index) {
        if (!layout.scrollable || index < 0 || static_cast<size_t>(index) >= layout.items.size()) return;
        const auto& row = layout.items[static_cast<size_t>(index)];
        if (row.rect.top - metrics.outerPaddingY < scrollY) {
            scrollY = clampScrollOffset(row.rect.top - metrics.outerPaddingY, layout.maxScrollY);
        } else if (row.rect.bottom + metrics.outerPaddingY > scrollY + layout.height) {
            scrollY = clampScrollOffset(row.rect.bottom + metrics.outerPaddingY - layout.height, layout.maxScrollY);
        }
    }

    void dismiss(uint32_t selectedId) {
        if (finished) return;
        chosenId = selectedId;
        finished = true;
        if (hwnd) {
            DestroyWindow(hwnd);
        }
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<PopupMenuWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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
        case WM_MOUSEMOVE: {
            const float x = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            const float y = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            const int hit = hitTestMenuItem(self->layout, self->scrollY, x, y);
            if (hit != self->hoverIndex) {
                self->hoverIndex = hit;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->hoverIndex != -1) {
                self->hoverIndex = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL: {
            if (self->layout.scrollable) {
                const short delta = GET_WHEEL_DELTA_WPARAM(wp);
                const float step = -static_cast<float>(delta) / 120.f * self->metrics.itemHeight * 2.f;
                const float next = clampScrollOffset(self->scrollY + step, self->layout.maxScrollY);
                if (std::abs(next - self->scrollY) > 0.25f) {
                    self->scrollY = next;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: {
            const float x = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            const float y = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            const int hit = hitTestMenuItem(self->layout, self->scrollY, x, y);
            if (hit >= 0 && static_cast<size_t>(hit) < self->layout.items.size()) {
                self->dismiss(self->layout.items[static_cast<size_t>(hit)].id);
            } else {
                self->dismiss(0);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                self->dismiss(0);
                return 0;
            }
            if (wp == VK_DOWN || wp == VK_UP) {
                const int next = navigateMenuSelection(self->items, self->hoverIndex, wp == VK_DOWN ? 1 : -1);
                if (next >= 0) {
                    self->hoverIndex = next;
                    self->ensureRowVisible(next);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (wp == VK_RETURN) {
                if (self->hoverIndex >= 0 && static_cast<size_t>(self->hoverIndex) < self->layout.items.size()) {
                    self->dismiss(self->layout.items[static_cast<size_t>(self->hoverIndex)].id);
                }
                return 0;
            }
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                self->dismiss(0);
            }
            return 0;
        case WM_CANCELMODE:
        case WM_CLOSE:
            self->dismiss(0);
            return 0;
        case WM_NCDESTROY:
            self->hwnd = nullptr;
            self->finished = true;
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

} // namespace detail

// 外部退出（如 WM_CLOSE / WM_ENDSESSION / stop()）时主动关闭当前活跃自绘菜单，防止阻塞退出。
inline void cancelActivePopupMenu() noexcept {
    if (HWND menuHwnd = detail::activePopupMenuWindow().load(std::memory_order_acquire)) {
        PostMessageW(menuHwnd, WM_CANCELMODE, 0, 0);
    }
}

// 弹出自绘圆角上下文菜单并返回选中项 ID；取消或外部中断返回 0。
inline uint32_t showPopupMenu(HWND owner, POINT anchor, std::vector<MenuItemSpec> items) {
    if (items.empty()) return 0;

    detail::PopupMenuWindow state;
    state.items = std::move(items);
    state.owner = owner;
    state.light = detail::querySystemLightTheme();

    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (mon && GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    }

    UINT dpi = 96;
    if (owner) {
        const UINT ownerDpi = GetDpiForWindow(owner);
        if (ownerDpi >= 96) dpi = ownerDpi;
    }
    state.dpiScale = static_cast<float>(dpi) / 96.f;

    const float workHeightDip = std::max(160.f, static_cast<float>(work.bottom - work.top) / state.dpiScale - 24.f);
    const auto widths = state.measureWidths();
    state.layout = computeMenuLayout(state.items, widths, state.metrics, workHeightDip);

    const int pxW = static_cast<int>(std::lround(state.layout.width * state.dpiScale));
    const int pxH = static_cast<int>(std::lround(state.layout.height * state.dpiScale));
    const PointI pos = clampPopupToWorkArea(anchor.x, anchor.y, pxW, pxH,
                                            work.left, work.top, work.right, work.bottom);

    static constexpr wchar_t kClassName[] = L"DotIsleModernPopupMenu";
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    if (!GetClassInfoExW(hInst, kClassName, &wc)) {
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = &detail::PopupMenuWindow::wndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
    }

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kClassName,
        L"",
        WS_POPUP | WS_CLIPCHILDREN,
        pos.x, pos.y, pxW, pxH,
        owner,
        nullptr,
        hInst,
        &state);
    if (!hwnd) return 0;

    state.hwnd = hwnd;
    detail::activePopupMenuWindow().store(hwnd, std::memory_order_release);
    struct ActiveGuard {
        HWND target;
        ~ActiveGuard() noexcept {
            HWND expected = target;
            detail::activePopupMenuWindow().compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
        }
    } activeGuard{hwnd};

    detail::applyDwmRoundedAndTheme(hwnd, state.light);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    UpdateWindow(hwnd);

    MSG msg{};
    while (!state.finished && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (msg.message == WM_QUIT) {
        PostQuitMessage(static_cast<int>(msg.wParam));
    }
    return state.chosenId;
}

} // namespace island::modern_ui

#endif // _WIN32
