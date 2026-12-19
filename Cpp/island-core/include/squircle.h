#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace dotisle::geometry {

struct SquirclePoint {
    float x = 0.0f;
    float y = 0.0f;
};

struct SquircleCubic {
    SquirclePoint c1;
    SquirclePoint c2;
    SquirclePoint end;
};

// G2-continuous superellipse (Squircle) contour represented as four straight
// edge segments joined by four smooth cubic Bezier corner transitions.
struct SquirclePath {
    SquirclePoint start;
    std::array<SquirclePoint, 4> lineEnds{};
    std::array<SquircleCubic, 4> corners{};
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    float radius = 0.0f;
    float extX = 0.0f;
    float extY = 0.0f;
};

inline constexpr float kDefaultSquircleExtension = 1.28f;
inline constexpr float kDefaultSquircleControlRatio = 0.36f;

[[nodiscard]] inline float concentricInnerRadius(float outerRadius, float padding) noexcept {
    return std::max(0.0f, outerRadius - std::max(0.0f, padding));
}

[[nodiscard]] inline float concentricOuterRadius(float innerRadius, float padding) noexcept {
    return std::max(0.0f, innerRadius) + std::max(0.0f, padding);
}

[[nodiscard]] inline SquirclePath buildSquirclePath(float left, float top, float right, float bottom, float radius,
                                                    float extension = kDefaultSquircleExtension,
                                                    float controlRatio = kDefaultSquircleControlRatio) noexcept {
    const float w = std::max(1.0f, right - left);
    const float h = std::max(1.0f, bottom - top);
    const float r = std::clamp(radius, 0.0f, std::min(w, h) * 0.5f);
    const float ext = std::max(1.0f, extension);
    const float ctrl = std::clamp(controlRatio, 0.05f, 0.95f);

    const float extX = std::min(w * 0.5f, r * ext);
    const float extY = std::min(h * 0.5f, r * ext);
    const float cX = extX * ctrl;
    const float cY = extY * ctrl;

    SquirclePath path{};
    path.left = left;
    path.top = top;
    path.right = right;
    path.bottom = bottom;
    path.radius = r;
    path.extX = extX;
    path.extY = extY;

    // Top edge start -> Top-right corner
    path.start = {left + extX, top};
    path.lineEnds[0] = {right - extX, top};
    path.corners[0] = {{right - cX, top}, {right, top + cY}, {right, top + extY}};

    // Right edge -> Bottom-right corner
    path.lineEnds[1] = {right, bottom - extY};
    path.corners[1] = {{right, bottom - cY}, {right - cX, bottom}, {right - extX, bottom}};

    // Bottom edge -> Bottom-left corner
    path.lineEnds[2] = {left + extX, bottom};
    path.corners[2] = {{left + cX, bottom}, {left, bottom - cY}, {left, bottom - extY}};

    // Left edge -> Top-left corner
    path.lineEnds[3] = {left, top + extY};
    path.corners[3] = {{left, top + cY}, {left + cX, top}, {left + extX, top}};

    return path;
}

#if defined(_WIN32) && defined(D2D1_INVALID_TAG)
template <typename ComPtrT>
inline ComPtrT createD2DSquircle(ID2D1Factory* d2d, const D2D1_RECT_F& rect, float radius,
                                 float extension = kDefaultSquircleExtension,
                                 float controlRatio = kDefaultSquircleControlRatio) {
    ComPtrT geo;
    if (!d2d) return geo;
    const auto path = buildSquirclePath(rect.left, rect.top, rect.right, rect.bottom, radius, extension, controlRatio);
    ID2D1GeometrySink* rawSink = nullptr;
    if (FAILED(d2d->CreatePathGeometry(&geo)) || FAILED(geo->Open(&rawSink)) || !rawSink) {
        return ComPtrT{};
    }
    rawSink->BeginFigure(D2D1::Point2F(path.start.x, path.start.y), D2D1_FIGURE_BEGIN_FILLED);
    for (std::size_t i = 0; i < 4; ++i) {
        rawSink->AddLine(D2D1::Point2F(path.lineEnds[i].x, path.lineEnds[i].y));
        const auto& c = path.corners[i];
        rawSink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(c.c1.x, c.c1.y), D2D1::Point2F(c.c2.x, c.c2.y),
                                               D2D1::Point2F(c.end.x, c.end.y)));
    }
    rawSink->EndFigure(D2D1_FIGURE_END_CLOSED);
    const HRESULT hr = rawSink->Close();
    rawSink->Release();
    if (FAILED(hr)) return ComPtrT{};
    return geo;
}
#endif

} // namespace dotisle::geometry
