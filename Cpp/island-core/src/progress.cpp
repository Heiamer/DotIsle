#include "progress.h"
#include <numbers>

namespace island {
using namespace D2D1;
using Microsoft::WRL::ComPtr;
constexpr float turn = 2*std::numbers::pi_v<float>;

static D2D1_POINT_2F polar(float angle,float radius) {
    return Point2F(std::sin(angle)*radius,-std::cos(angle)*radius);
}

static void makeThumb(ID2D1GeometrySink* sink,std::wstring_view thumb) {
    auto begin = [&](D2D1_POINT_2F point){sink->BeginFigure(point,D2D1_FIGURE_BEGIN_FILLED);};
    if (thumb==L"Heart") {
        begin(Point2F(0,0.95f));
        sink->AddBezier(BezierSegment(Point2F(-0.18f,0.62f),Point2F(-0.98f,0.3f),Point2F(-0.95f,-0.22f)));
        sink->AddBezier(BezierSegment(Point2F(-0.92f,-0.78f),Point2F(-0.3f,-0.95f),Point2F(0,-0.5f)));
        sink->AddBezier(BezierSegment(Point2F(0.3f,-0.95f),Point2F(0.92f,-0.78f),Point2F(0.95f,-0.22f)));
        sink->AddBezier(BezierSegment(Point2F(0.98f,0.3f),Point2F(0.18f,0.62f),Point2F(0,0.95f)));
    } else if (thumb==L"Gem") {
        begin(Point2F(1,0));
        sink->AddBezier(BezierSegment(Point2F(0.15f,-0.78f),Point2F(-0.95f,-0.62f),Point2F(-0.95f,0.05f)));
        sink->AddBezier(BezierSegment(Point2F(-0.95f,0.72f),Point2F(0.15f,0.78f),Point2F(1,0)));
    } else if (thumb==L"Cookie" || thumb==L"Cookie12") {
        float lobes = thumb==L"Cookie" ? 8.f : 12.f;
        float depth = lobes==8 ? 0.09f : 0.07f;
        begin(Point2F(0,-1));
        for (int index=1; index<144; ++index) {
            float angle = turn*index/144;
            sink->AddLine(polar(angle,1-depth+depth*std::cos(lobes*angle)));
        }
    } else if (thumb==L"Clam") {
        begin(Point2F(0,0.85f));
        for (int index=-5; index<=5; ++index) sink->AddLine(polar(index*turn/20,index%2 ? 1.f : 0.87f));
        sink->AddBezier(BezierSegment(Point2F(0.5f,0.35f),Point2F(0.3f,0.7f),Point2F(0,0.85f)));
    } else if (thumb==L"Diamond" || thumb==L"Triangle" || thumb==L"Pentagon") {
        int sides = thumb==L"Diamond" ? 4 : thumb==L"Triangle" ? 3 : 5;
        float cut = sides==4 ? 0.18f : sides==3 ? 0.26f : 0.24f;
        for (int index=0; index<sides; ++index) {
            auto vertex = polar(index*turn/sides,1);
            auto towards = [&](int next) {
                auto other = polar(next*turn/sides,1);
                float amount = cut/std::hypot(other.x-vertex.x,other.y-vertex.y);
                return Point2F(std::lerp(vertex.x,other.x,amount),std::lerp(vertex.y,other.y,amount));
            };
            if (index) sink->AddLine(towards(index-1)); else begin(towards(index-1));
            sink->AddQuadraticBezier(QuadraticBezierSegment(vertex,towards(index+1)));
        }
    } else return;
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

void ProgressPainter::prepare(ID2D1DeviceContext* context,const ProgressStyle& style,unsigned color) {
    if (!brush) check(context->CreateSolidColorBrush(ColorF(color),&brush));
    const unsigned effectiveColor = color && color != 0xffffffu ? color : 0x7dd3fcu;
    if (style.bar==L"Gradient" && (!gradient || tint!=effectiveColor)) {
        ColorF base(effectiveColor);
        // 莫奈强调色 -> 柔和提亮 -> 末端高光白，适配 6.0 暗黑烟熏毛玻璃与新双栏布局
        D2D1_GRADIENT_STOP stops[]{
            {0.00f, ColorF(0.25f + base.r*0.65f, 0.25f + base.g*0.65f, 0.25f + base.b*0.65f)},
            {0.62f, ColorF(0.42f + base.r*0.58f, 0.42f + base.g*0.58f, 0.42f + base.b*0.58f)},
            {1.00f, ColorF(0.92f + base.r*0.08f, 0.92f + base.g*0.08f, 0.92f + base.b*0.08f)}
        };
        ComPtr<ID2D1GradientStopCollection> collection;
        check(context->CreateGradientStopCollection(stops,3,&collection));
        check(context->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(),Point2F(1,0)),collection.Get(),gradient.ReleaseAndGetAddressOf()));
        tint = effectiveColor;
    }
    if (style.enabled && cached!=style.thumb) {
        ComPtr<ID2D1Factory> factory;
        context->GetFactory(&factory);
        check(factory->CreatePathGeometry(shape.ReleaseAndGetAddressOf()));
        ComPtr<ID2D1GeometrySink> sink;
        check(shape->Open(&sink));
        makeThumb(sink.Get(),style.thumb);
        check(sink->Close());
        cached = style.thumb;
    }
}

void ProgressPainter::draw(ID2D1DeviceContext* context,const ProgressStyle& style,float start,float center,float length,float fraction,
        float opacity,float phase,float spin,bool playing,const ProgressPreview* preview) {
    if (length <= 4.f) return;
    const auto& bar = style.bar;
    const float unit = preview ? 1.f : 0.72f;
    const auto foreground = ColorF(preview ? preview->ink : 0xffffffu);
    const auto background = preview ? ColorF(preview->rail) : ColorF(0xffffffu, 0.16f);
    const float clamped = std::clamp(fraction, 0.f, 1.f);
    const float end = start + length * clamped;
    auto fill = [&](float left,float width,float height,float radius,ID2D1Brush* paint) {
        if (width <= 0.2f || height <= 0.2f) return;
        const float r = std::min(radius, std::min(width, height) * 0.5f);
        context->FillRoundedRectangle(RoundedRect(RectF(left,center-height*0.5f,left+width,center+height*0.5f),r,r),paint);
    };
    brush->SetOpacity(opacity);
    if (preview && style.glow && end>start) {
        for (int index=1; index<=4; ++index) {
            brush->SetColor(ColorF(preview->ink,0.030f));
            fill(start-index,end-start+2*index,6.f+index*2.f,3.f+index,brush.Get());
        }
    }
    if (bar==L"Dots" || bar==L"Segmented") {
        // 按实际轨道宽度自适应均分刻度/星点，彻底适配窄双栏与宽单栏布局，首尾严格对齐
        const bool dots = (bar==L"Dots");
        const float elemW = (dots ? 4.4f : 2.6f) * unit;
        const float elemH = (dots ? 4.4f : 9.5f) * unit;
        const float targetStep = (dots ? 10.5f : 7.8f) * unit;
        const int count = std::clamp(static_cast<int>(std::lround(length / std::max(4.f, targetStep))), 8, dots ? 28 : 38);
        const float step = (count > 1) ? ((length - elemW) / static_cast<float>(count - 1)) : 0.f;
        for (int i = 0; i < count; ++i) {
            const float left = start + step * static_cast<float>(i);
            const bool active = (left + elemW * 0.5f) <= end + 0.5f;
            brush->SetColor(active ? foreground : background);
            brush->SetOpacity((active ? 0.94f : 1.f) * opacity);
            fill(left, elemW, elemH, elemW * 0.5f, brush.Get());
        }
        brush->SetOpacity(opacity);
    } else {
        // 统一精致胶囊高度比例（Thin=2.0 / Wavy=2.4 / Normal&Rounded&Gradient=4.4 / Thick=6.2），杜绝粗糙硬方角
        const float height = unit * (bar==L"Thin" ? 2.4f : bar==L"Wavy" ? 2.6f : bar==L"Thick" ? 7.8f : 5.4f);
        const float radius = bar == L"Normal" ? 0.8f : height * 0.5f;
        brush->SetColor(background);
        fill(start,length,height,radius,brush.Get());
        brush->SetColor(foreground);
        if (bar==L"Wavy") {
            if (end > start + 1.f) {
                const float strokeW = 2.8f * unit;
                const float amp = 3.6f * unit;
                if (!playing) phase = 0.f;
                auto previous = Point2F(start,center);
                const int segments = std::max(8, static_cast<int>(std::ceil((end-start)/1.8f)));
                for (int index=1; index<=segments; ++index) {
                    const float pos = start+(end-start)*static_cast<float>(index)/static_cast<float>(segments);
                    const float env = std::clamp(std::min(pos-start,end-pos)/(10.f*unit),0.f,1.f);
                    const auto point = Point2F(pos,center + env * amp * std::sin((pos-start)*turn/(22.f*unit)-phase));
                    context->DrawLine(previous,point,brush.Get(),strokeW);
                    previous = point;
                }
                context->FillEllipse(Ellipse(Point2F(start, center), strokeW * 0.5f, strokeW * 0.5f), brush.Get());
                context->FillEllipse(Ellipse(previous, strokeW * 0.5f, strokeW * 0.5f), brush.Get());
            }
        } else if (end>start+0.5f) {
            if (bar==L"Gradient" && gradient) {
                gradient->SetOpacity(opacity);
                gradient->SetStartPoint(Point2F(start,center));
                gradient->SetEndPoint(Point2F(end,center));
                fill(start,end-start,height,radius,gradient.Get());
            } else {
                const float fgH = (bar==L"Thin") ? (3.2f * unit) : height;
                fill(start,end-start,fgH,bar == L"Normal" ? radius : fgH*0.5f,brush.Get());
            }
        }
    }
    if (!style.enabled) return;
    Matrix3x2F previous;
    context->GetTransform(&previous);
    const float size = preview ? 6.2f : 7.f;
    // 柔暗轮廓微托底，确保浅色/深色磨砂玻璃上滑块同样清晰锐利
    context->SetTransform(Matrix3x2F::Scale(size + 1.1f, size + 1.1f)*Matrix3x2F::Rotation(style.spin ? spin : 0)*Matrix3x2F::Translation(end,center)*previous);
    brush->SetColor(ColorF(0x050608u));
    brush->SetOpacity(0.32f * opacity);
    const auto& thumb = style.thumb;
    auto drawThumbShape = [&]() {
        auto dot = [&](D2D1_POINT_2F point,float radius){context->FillEllipse(Ellipse(point,radius,radius),brush.Get());};
        if (thumb==L"Default" || thumb==L"Circle") dot(Point2F(),thumb==L"Circle" ? 0.84f : 1.f);
        else if (thumb==L"Pill") context->FillRoundedRectangle(RoundedRect(RectF(-0.28f,-1,0.28f,1),0.28f,0.28f),brush.Get());
        else if (thumb==L"Square") context->FillRoundedRectangle(RoundedRect(RectF(-0.82f,-0.82f,0.82f,0.82f),0.42f,0.42f),brush.Get());
        else if (thumb==L"Puffy" || thumb==L"Flower" || thumb==L"Clover" || thumb==L"Clover8") {
            int count = thumb==L"Flower" || thumb==L"Clover8" ? 8 : 4;
            float ring = thumb==L"Puffy" ? 0.33f : thumb==L"Clover" ? 0.42f : thumb==L"Flower" ? 0.5f : 0.52f;
            float radius = thumb==L"Puffy" ? 0.55f : thumb==L"Clover" ? 0.52f : thumb==L"Flower" ? 0.4f : 0.36f;
            dot(Point2F(),radius*0.9f);
            for (int index=0; index<count; ++index) dot(polar(index*turn/count,ring),radius);
        } else context->FillGeometry(shape.Get(),brush.Get());
    };
    drawThumbShape();
    context->SetTransform(Matrix3x2F::Scale(size,size)*Matrix3x2F::Rotation(style.spin ? spin : 0)*Matrix3x2F::Translation(end,center)*previous);
    brush->SetOpacity(opacity);
    brush->SetColor(foreground);
    drawThumbShape();
    context->SetTransform(previous);
}
}
