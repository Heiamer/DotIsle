#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#if defined(_WIN32) && !defined(DOTISLE_D2D_LAYERED_PURE_ONLY)
#include "desktop_render_cache.h"
#include "handles.h"
#include <d2d1.h>
#include <wrl/client.h>
#endif

namespace island::d2d_util {

/// 纯 C++23 Squircle（超椭圆圆角矩形）几何参数计算结果。
struct SquircleMetrics {
    float left = 0.f;
    float top = 0.f;
    float right = 0.f;
    float bottom = 0.f;
    float extX = 0.f;
    float extY = 0.f;
    float ctrlX = 0.f;
    float ctrlY = 0.f;
};

/// 计算 Squircle 贝塞尔控制点几何参数（与既有 desktop_bridge=1.24f、updater_app=1.28f 严格等价）。
[[nodiscard]] constexpr SquircleMetrics computeSquircleMetrics(
    float left,
    float top,
    float right,
    float bottom,
    float radius,
    float extFactor = 1.24f) noexcept {
    const float w = (right - left) > 1.f ? (right - left) : 1.f;
    const float h = (bottom - top) > 1.f ? (bottom - top) : 1.f;
    const float halfMin = (w < h ? w : h) * 0.5f;
    const float r = radius < 0.f ? 0.f : (radius > halfMin ? halfMin : radius);
    const float extX = (w * 0.5f) < (r * extFactor) ? (w * 0.5f) : (r * extFactor);
    const float extY = (h * 0.5f) < (r * extFactor) ? (h * 0.5f) : (r * extFactor);
    return SquircleMetrics{
        .left = left,
        .top = top,
        .right = right,
        .bottom = bottom,
        .extX = extX,
        .extY = extY,
        .ctrlX = extX * 0.36f,
        .ctrlY = extY * 0.36f,
    };
}

/// 溢出安全地校验分层窗口 BGRA32 像素缓冲区尺寸是否满足 w * h * 4。
[[nodiscard]] constexpr bool isValidLayeredBuffer(uint32_t w, uint32_t h, size_t bgraBytes) noexcept {
    if (w == 0u || h == 0u) return false;
    const size_t sw = static_cast<size_t>(w);
    const size_t sh = static_cast<size_t>(h);
    if (sw > (std::numeric_limits<size_t>::max)() / 4u) return false;
    const size_t stride = sw * 4u;
    if (sh > (std::numeric_limits<size_t>::max)() / stride) return false;
    return bgraBytes >= stride * sh;
}

#if defined(_WIN32) && !defined(DOTISLE_D2D_LAYERED_PURE_ONLY)

/// 构建平滑 Squircle D2D 路径几何（保持既有 extFactor 参数与像素渲染严格一致）。
inline Microsoft::WRL::ComPtr<ID2D1PathGeometry> makeSquircle(
    ID2D1Factory* d2d,
    const D2D1_RECT_F& rect,
    float radius,
    float extFactor = 1.24f) {
    if (!d2d) return nullptr;
    const SquircleMetrics m = computeSquircleMetrics(
        rect.left, rect.top, rect.right, rect.bottom, radius, extFactor);
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) {
        return nullptr;
    }
    const float l = m.left;
    const float t = m.top;
    const float ri = m.right;
    const float b = m.bottom;
    const float extX = m.extX;
    const float extY = m.extY;
    const float cX = m.ctrlX;
    const float cY = m.ctrlY;
    sink->BeginFigure(D2D1::Point2F(l + extX, t), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(ri - extX, t));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(ri - cX, t), D2D1::Point2F(ri, t + cY), D2D1::Point2F(ri, t + extY)));
    sink->AddLine(D2D1::Point2F(ri, b - extY));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(ri, b - cY), D2D1::Point2F(ri - cX, b), D2D1::Point2F(ri - extX, b)));
    sink->AddLine(D2D1::Point2F(l + extX, b));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(l + cX, b), D2D1::Point2F(l, b - cY), D2D1::Point2F(l, b - extY)));
    sink->AddLine(D2D1::Point2F(l, t + extY));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(l, t + cY), D2D1::Point2F(l + cX, t), D2D1::Point2F(l + extX, t)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) {
        return nullptr;
    }
    return geo;
}

/// 共享分层窗口 GDI 离屏表面（基于 UniqueDc / UniqueGdiObj<HBITMAP> RAII 管理，支持尺寸不变复用）。
struct LayeredGdiSurface {
    UniqueDc memDc;
    UniqueGdiObj<HBITMAP> dib;
    HGDIOBJ oldBmp = nullptr;
    void* bits = nullptr;
    UINT w = 0;
    UINT h = 0;

    LayeredGdiSurface() noexcept = default;
    LayeredGdiSurface(const LayeredGdiSurface&) = delete;
    LayeredGdiSurface& operator=(const LayeredGdiSurface&) = delete;
    ~LayeredGdiSurface() noexcept { reset(); }

    void reset() noexcept {
        if (memDc && oldBmp) {
            SelectObject(memDc.get(), oldBmp);
            oldBmp = nullptr;
        }
        dib.reset();
        memDc.reset();
        bits = nullptr;
        w = 0;
        h = 0;
    }

    bool ensure(HDC screenDc, UINT reqW, UINT reqH) noexcept {
        if (!screenDc || reqW == 0 || reqH == 0) return false;
        const bool hasLive = (static_cast<bool>(memDc) && static_cast<bool>(dib) && bits != nullptr);
        if (desktop_cache::evaluateGdiSurfaceCache(w, h, reqW, reqH, hasLive) ==
            desktop_cache::CacheAction::Reuse) {
            return true;
        }
        reset();
        memDc.reset(CreateCompatibleDC(screenDc));
        if (!memDc) return false;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(reqW);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(reqH);
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        dib.reset(CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0));
        if (!dib || !bits) {
            reset();
            return false;
        }
        oldBmp = SelectObject(memDc.get(), dib.get());
        w = reqW;
        h = reqH;
        return true;
    }
};

/// 共享分层窗口提交辅助（可选复用 LayeredGdiSurface 缓存；桌面桥与独立更新器共用）。
inline void presentLayered(
    HWND hwnd,
    int x,
    int y,
    UINT w,
    UINT h,
    const std::vector<uint8_t>& bgra,
    LayeredGdiSurface* gdiCache = nullptr) noexcept {
    if (!hwnd || !isValidLayeredBuffer(w, h, bgra.size())) return;
    UniqueScreenDc screenDc(GetDC(nullptr));
    if (!screenDc) return;

    LayeredGdiSurface localSurface;
    LayeredGdiSurface& surface = gdiCache ? *gdiCache : localSurface;
    if (!surface.ensure(screenDc.get(), w, h)) return;

    std::memcpy(surface.bits, bgra.data(), static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    POINT ptDst{x, y};
    SIZE sz{static_cast<LONG>(w), static_cast<LONG>(h)};
    POINT ptSrc{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd, screenDc.get(), &ptDst, &sz, surface.memDc.get(), &ptSrc, 0, &bf, ULW_ALPHA);
}

#endif // _WIN32

} // namespace island::d2d_util
