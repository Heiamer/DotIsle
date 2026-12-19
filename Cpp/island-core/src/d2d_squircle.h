#pragma once
#include <d2d1.h>
#include <wrl/client.h>
#include <algorithm>

namespace island {

inline Microsoft::WRL::ComPtr<ID2D1PathGeometry> createSquirclePath(
    ID2D1Factory* d2d, const D2D1_RECT_F& rect, float radius, float extensionFactor) {
    if (!d2d) return nullptr;
    const float l = rect.left, t = rect.top, ri = rect.right, b = rect.bottom;
    const float w = std::max(1.f, ri - l);
    const float h = std::max(1.f, b - t);
    const float r = std::clamp(radius, 0.f, std::min(w, h) * 0.5f);
    const float extX = std::min(w * 0.5f, r * extensionFactor);
    const float extY = std::min(h * 0.5f, r * extensionFactor);
    const float cX = extX * 0.36f;
    const float cY = extY * 0.36f;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
    Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) return nullptr;
    sink->BeginFigure(D2D1::Point2F(l + extX, t), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(ri - extX, t));
    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(ri - cX, t), D2D1::Point2F(ri, t + cY), D2D1::Point2F(ri, t + extY)));
    sink->AddLine(D2D1::Point2F(ri, b - extY));
    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(ri, b - cY), D2D1::Point2F(ri - cX, b), D2D1::Point2F(ri - extX, b)));
    sink->AddLine(D2D1::Point2F(l + extX, b));
    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(l + cX, b), D2D1::Point2F(l, b - cY), D2D1::Point2F(l, b - extY)));
    sink->AddLine(D2D1::Point2F(l, t + extY));
    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(l, t + cY), D2D1::Point2F(l + cX, t), D2D1::Point2F(l + extX, t)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return nullptr;
    return geo;
}

} // namespace island
