#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <shellscalingapi.h>
#include <wrl/client.h>

#include "a11y_policy.h"
#include "i18n.h"
#include "overlay_geometry.h"
#include "uia_focus.h"

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace island::d2d_overlay {

inline double monotonicSeconds() noexcept {
    static const auto kStart = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - kStart).count();
}

inline D2D1_RECT_F toD2dRect(const overlay::RectF& r) noexcept {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}

inline a11y::DipRect toDipRect(const overlay::RectF& r) noexcept {
    return a11y::DipRect{r.left, r.top, r.width(), r.height()};
}

inline D2D1_COLOR_F rgbAlpha(uint32_t rgb, float alpha) noexcept {
    return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xFFu) / 255.f, static_cast<float>((rgb >> 8) & 0xFFu) / 255.f,
                        static_cast<float>(rgb & 0xFFu) / 255.f, std::clamp(alpha, 0.f, 1.f));
}

inline HMONITOR activeMonitor() noexcept {
    POINT cursor{};
    if (GetCursorPos(&cursor)) {
        if (HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST)) return mon;
    }
    if (HWND fg = GetForegroundWindow()) {
        if (HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST)) return mon;
    }
    return MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

inline UINT dpiForMonitor(HMONITOR mon) noexcept {
    if (mon) {
        UINT dx = 96, dy = 96;
        if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
            return dx;
        }
    }
    return 96u;
}

inline UINT dpiForMonitorAt(POINT pt) noexcept {
    return dpiForMonitor(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST));
}

inline overlay::WorkAreaI workAreaForMonitor(HMONITOR mon) noexcept {
    MONITORINFO mi{sizeof(mi)};
    if (mon && GetMonitorInfoW(mon, &mi)) {
        return {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
    }
    return {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
}

inline overlay::WorkAreaI workAreaAt(POINT pt) noexcept {
    return workAreaForMonitor(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST));
}

inline bool ensureOverlayFactories(Microsoft::WRL::ComPtr<ID2D1Factory1>& d2d,
                                   Microsoft::WRL::ComPtr<IDWriteFactory>& dw,
                                   Microsoft::WRL::ComPtr<IWICImagingFactory>& wic) {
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

inline Microsoft::WRL::ComPtr<IDWriteTextFormat>
makeEllipsisTextFormat(IDWriteFactory* dw, float sizeDip, DWRITE_FONT_WEIGHT weight,
                       DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, bool wrap = false) {
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    if (!dw) return fmt;
    if (FAILED(dw->CreateTextFormat(i18n::uiFontFamily(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                    DWRITE_FONT_STRETCH_NORMAL, sizeDip, i18n::dwriteLocale(), &fmt))) {
        return {};
    }
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!wrap) {
        Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsis)) && ellipsis) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            fmt->SetTrimming(&trim, ellipsis.Get());
        }
    }
    return fmt;
}

struct WicRenderTargetSurface {
    Microsoft::WRL::ComPtr<IWICBitmap> bmp;
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;

    bool valid() const noexcept { return bmp && rt && brush; }
};

inline WicRenderTargetSurface createWicRenderTarget(ID2D1Factory* d2d, IWICImagingFactory* wic, UINT widthPx,
                                                    UINT heightPx, float dpiScale) {
    WicRenderTargetSurface out{};
    if (!d2d || !wic || widthPx == 0 || heightPx == 0) return out;
    if (FAILED(wic->CreateBitmap(widthPx, heightPx, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &out.bmp))) {
        return {};
    }
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f * dpiScale, 96.f * dpiScale);
    if (FAILED(d2d->CreateWicBitmapRenderTarget(out.bmp.Get(), props, &out.rt))) {
        return {};
    }
    out.rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    out.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (FAILED(out.rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &out.brush))) {
        return {};
    }
    return out;
}

} // namespace island::d2d_overlay

#endif // _WIN32
