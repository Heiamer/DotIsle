#include "progress.h"
#include "accessible_palette.h"
#include <numbers>

namespace island {
using namespace D2D1;
using Microsoft::WRL::ComPtr;
constexpr float turn = 2 * std::numbers::pi_v<float>;

static D2D1_POINT_2F polar(float angle, float radius) {
    return Point2F(std::sin(angle) * radius, -std::cos(angle) * radius);
}

static void makeThumb(ID2D1GeometrySink* sink, std::wstring_view thumb) {
    auto begin = [&](D2D1_POINT_2F point) { sink->BeginFigure(point, D2D1_FIGURE_BEGIN_FILLED); };
    if (thumb == L"Heart") {
        begin(Point2F(0, 0.95f));
        sink->AddBezier(BezierSegment(Point2F(-0.18f, 0.62f), Point2F(-0.98f, 0.3f), Point2F(-0.95f, -0.22f)));
        sink->AddBezier(BezierSegment(Point2F(-0.92f, -0.78f), Point2F(-0.3f, -0.95f), Point2F(0, -0.5f)));
        sink->AddBezier(BezierSegment(Point2F(0.3f, -0.95f), Point2F(0.92f, -0.78f), Point2F(0.95f, -0.22f)));
        sink->AddBezier(BezierSegment(Point2F(0.98f, 0.3f), Point2F(0.18f, 0.62f), Point2F(0, 0.95f)));
    } else if (thumb == L"Gem") {
        begin(Point2F(1, 0));
        sink->AddBezier(BezierSegment(Point2F(0.15f, -0.78f), Point2F(-0.95f, -0.62f), Point2F(-0.95f, 0.05f)));
        sink->AddBezier(BezierSegment(Point2F(-0.95f, 0.72f), Point2F(0.15f, 0.78f), Point2F(1, 0)));
    } else if (thumb == L"Cookie" || thumb == L"Cookie12") {
        float lobes = thumb == L"Cookie" ? 8.f : 12.f;
        float depth = lobes == 8 ? 0.09f : 0.07f;
        begin(Point2F(0, -1));
        for (int index = 1; index < 144; ++index) {
            float angle = turn * index / 144;
            sink->AddLine(polar(angle, 1 - depth + depth * std::cos(lobes * angle)));
        }
    } else if (thumb == L"Clam") {
        begin(Point2F(0, 0.85f));
        for (int index = -5; index <= 5; ++index)
            sink->AddLine(polar(index * turn / 20, index % 2 ? 1.f : 0.87f));
        sink->AddBezier(BezierSegment(Point2F(0.5f, 0.35f), Point2F(0.3f, 0.7f), Point2F(0, 0.85f)));
    } else if (thumb == L"Diamond" || thumb == L"Triangle" || thumb == L"Pentagon") {
        int sides = thumb == L"Diamond" ? 4 : thumb == L"Triangle" ? 3 : 5;
        float cut = sides == 4 ? 0.18f : sides == 3 ? 0.26f : 0.24f;
        for (int index = 0; index < sides; ++index) {
            auto vertex = polar(index * turn / sides, 1);
            auto towards = [&](int next) {
                auto other = polar(next * turn / sides, 1);
                float amount = cut / std::hypot(other.x - vertex.x, other.y - vertex.y);
                return Point2F(std::lerp(vertex.x, other.x, amount), std::lerp(vertex.y, other.y, amount));
            };
            if (index)
                sink->AddLine(towards(index - 1));
            else
                begin(towards(index - 1));
            sink->AddQuadraticBezier(QuadraticBezierSegment(vertex, towards(index + 1)));
        }
    } else
        return;
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

void ProgressPainter::prepare(ID2D1DeviceContext* context, const ProgressStyle& style, unsigned color) {
    if (!brush) check(context->CreateSolidColorBrush(ColorF(color), &brush));
    if (style.bar == L"Gradient" && tint != color) {
        ColorF base(color);
        D2D1_GRADIENT_STOP stops[]{{0, ColorF(base.r * 0.7f, base.g * 0.7f, base.b * 0.7f)},
                                   {0.5f, base},
                                   {1, ColorF(0.45f + base.r * 0.55f, 0.45f + base.g * 0.55f, 0.45f + base.b * 0.55f)}};
        ComPtr<ID2D1GradientStopCollection> collection;
        check(context->CreateGradientStopCollection(stops, 3, &collection));
        check(context->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(), Point2F(1, 0)),
                                                 collection.Get(), gradient.ReleaseAndGetAddressOf()));
        tint = color;
    }
    if (style.enabled && cached != style.thumb) {
        ComPtr<ID2D1Factory> factory;
        context->GetFactory(&factory);
        check(factory->CreatePathGeometry(shape.ReleaseAndGetAddressOf()));
        ComPtr<ID2D1GeometrySink> sink;
        check(shape->Open(&sink));
        makeThumb(sink.Get(), style.thumb);
        check(sink->Close());
        cached = style.thumb;
    }
}

void ProgressPainter::draw(ID2D1DeviceContext* context, const ProgressStyle& style, float start, float center,
                           float length, float fraction, float opacity, float phase, float spin, bool playing,
                           const ProgressPreview* preview) {
    const auto& bar = style.bar;
    float unit = preview ? 1.f : 0.62f;
    const auto hc = preview ? accessible::HighContrastPalette{} : accessible::cachedHighContrast();
    const auto pal = accessible::islandTokens(hc);
    auto foreground = preview ? ColorF(preview->ink) : ColorF(pal.trackFilled, 1.f);
    auto background = preview ? ColorF(preview->rail) : ColorF(pal.trackUnfilled, pal.trackUnfilledAlpha);
    float end = start + length * std::clamp(fraction, 0.f, 1.f);
    auto fill = [&](float left, float width, float height, float radius, ID2D1Brush* paint) {
        context->FillRoundedRectangle(
            RoundedRect(RectF(left, center - height / 2, left + width, center + height / 2), radius, radius), paint);
    };
    brush->SetOpacity(opacity);
    if (preview && style.glow && end > start) {
        for (int index = 1; index <= 5; ++index) {
            brush->SetColor(ColorF(preview->ink, 0.032f));
            fill(start - index, end - start + 2 * index, 8.f + index * 2, 4.f + index, brush.Get());
        }
    }
    if (bar == L"Dots" || bar == L"Segmented") {
        bool dots = bar == L"Dots";
        float width = (dots ? 9.f : 3.5f) * unit;
        for (float left = start; left + width <= start + length + 0.01f; left += (dots ? 24.f : 22.f) * unit) {
            brush->SetColor(left + width / 2 <= end ? foreground : background);
            fill(left, width, dots ? width : 12 * unit, width / 2, brush.Get());
        }
    } else {
        float height = unit * (bar == L"Thin" ? 1.6f : bar == L"Wavy" ? 2.f : bar == L"Thick" ? 12.f : 8.f);
        float radius = bar == L"Normal" ? 2 * unit : height / 2;
        brush->SetColor(background);
        fill(start, length, height, radius, brush.Get());
        brush->SetColor(foreground);
        if (bar == L"Wavy") {
            auto previous = Point2F(start, center);
            int segments = static_cast<int>(std::ceil((end - start) / 1.5f));
            for (int index = 1; index <= segments; ++index) {
                float pos = start + (end - start) * index / segments;
                float amount = std::clamp(std::min(pos - start, end - pos) / (10 * unit), 0.f, 1.f);
                auto point = Point2F(
                    pos, center + (playing ? amount * 2.5f * unit * std::sin((pos - start) * turn / (26 * unit) - phase)
                                           : 0.f));
                context->DrawLine(previous, point, brush.Get(), 4 * unit);
                context->FillEllipse(Ellipse(point, 2 * unit, 2 * unit), brush.Get());
                previous = point;
            }
        } else if (end > start + 0.5f) {
            if (bar == L"Gradient") {
                gradient->SetOpacity(opacity);
                gradient->SetStartPoint(Point2F(start, center));
                gradient->SetEndPoint(Point2F(end, center));
                fill(start, end - start, height, radius, gradient.Get());
            } else
                fill(start, end - start, bar == L"Thin" ? 3 * unit : height, radius, brush.Get());
        }
        if (fraction < 0.985f) {
            brush->SetOpacity(0.54f * opacity);
            context->FillEllipse(Ellipse(Point2F(start + length - 2.5f * unit, center), 2 * unit, 2 * unit),
                                 brush.Get());
        }
    }
    if (!style.enabled) return;
    brush->SetOpacity(opacity);
    brush->SetColor(foreground);
    Matrix3x2F previous;
    context->GetTransform(&previous);
    float size = preview ? 7.f : 6.f;
    context->SetTransform(Matrix3x2F::Scale(size, size) * Matrix3x2F::Rotation(style.spin ? spin : 0) *
                          Matrix3x2F::Translation(end, center) * previous);
    const auto& thumb = style.thumb;
    auto dot = [&](D2D1_POINT_2F point, float radius) {
        context->FillEllipse(Ellipse(point, radius, radius), brush.Get());
    };
    if (thumb == L"Default" || thumb == L"Circle")
        dot(Point2F(), thumb == L"Circle" ? 0.82f : 1.f);
    else if (thumb == L"Pill")
        context->FillRoundedRectangle(RoundedRect(RectF(-0.24f, -1, 0.24f, 1), 0.24f, 0.24f), brush.Get());
    else if (thumb == L"Square")
        context->FillRoundedRectangle(RoundedRect(RectF(-0.8f, -0.8f, 0.8f, 0.8f), 0.4f, 0.4f), brush.Get());
    else if (thumb == L"Puffy" || thumb == L"Flower" || thumb == L"Clover" || thumb == L"Clover8") {
        int count = thumb == L"Flower" || thumb == L"Clover8" ? 8 : 4;
        float ring = thumb == L"Puffy" ? 0.33f : thumb == L"Clover" ? 0.42f : thumb == L"Flower" ? 0.5f : 0.52f;
        float radius = thumb == L"Puffy" ? 0.55f : thumb == L"Clover" ? 0.52f : thumb == L"Flower" ? 0.4f : 0.36f;
        dot(Point2F(), radius * 0.9f);
        for (int index = 0; index < count; ++index)
            dot(polar(index * turn / count, ring), radius);
    } else
        context->FillGeometry(shape.Get(), brush.Get());
    context->SetTransform(previous);
}
} // namespace island
