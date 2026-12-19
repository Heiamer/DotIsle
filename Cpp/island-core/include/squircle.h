#pragma once
#include <algorithm>
#include <cmath>

#ifdef _WIN32
#include <d2d1.h>
#include <wrl/client.h>
#endif

namespace island {

// Portable G2-continuous free-curvature superellipse (squircle) control-point metrics
// shared between island-core, DotIsle.Updater, and the C++23 Control Center.
struct SquircleMetrics {
    float left = 0.f;
    float top = 0.f;
    float right = 0.f;
    float bottom = 0.f;
    float radius = 0.f;
    float extX = 0.f;
    float extY = 0.f;
    float ctrlX = 0.f;
    float ctrlY = 0.f;
};

[[nodiscard]] constexpr SquircleMetrics computeSquircleMetrics(
    float left, float top, float right, float bottom, float radius) noexcept {
    const float w = (right - left) > 1.f ? (right - left) : 1.f;
    const float h = (bottom - top) > 1.f ? (bottom - top) : 1.f;
    const float halfMin = (w < h ? w : h) * 0.5f;
    const float r = radius < 0.f ? 0.f : (radius > halfMin ? halfMin : radius);
    const float extX = (r * 1.28f) < (w * 0.5f) ? (r * 1.28f) : (w * 0.5f);
    const float extY = (r * 1.28f) < (h * 0.5f) ? (r * 1.28f) : (h * 0.5f);
    return SquircleMetrics{
        left,
        top,
        right,
        bottom,
        r,
        extX,
        extY,
        extX * 0.36f,
        extY * 0.36f,
    };
}

#ifdef _WIN32
[[nodiscard]] inline Microsoft::WRL::ComPtr<ID2D1PathGeometry> createSquirclePath(
    ID2D1Factory* d2d, const D2D1_RECT_F& rect, float radius) {
    if (!d2d) return nullptr;
    const auto m = computeSquircleMetrics(rect.left, rect.top, rect.right, rect.bottom, radius);
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) return nullptr;
    const float l = m.left, t = m.top, ri = m.right, b = m.bottom;
    sink->BeginFigure(D2D1::Point2F(l + m.extX, t), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(ri - m.extX, t));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(ri - m.ctrlX, t), D2D1::Point2F(ri, t + m.ctrlY), D2D1::Point2F(ri, t + m.extY)));
    sink->AddLine(D2D1::Point2F(ri, b - m.extY));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(ri, b - m.ctrlY), D2D1::Point2F(ri - m.ctrlX, b), D2D1::Point2F(ri - m.extX, b)));
    sink->AddLine(D2D1::Point2F(l + m.extX, b));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(l + m.ctrlX, b), D2D1::Point2F(l, b - m.ctrlY), D2D1::Point2F(l, b - m.extY)));
    sink->AddLine(D2D1::Point2F(l, t + m.extY));
    sink->AddBezier(D2D1::BezierSegment(
        D2D1::Point2F(l, t + m.ctrlY), D2D1::Point2F(l + m.ctrlX, t), D2D1::Point2F(l + m.extX, t)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return nullptr;
    return geo;
}
#endif

} // namespace island
