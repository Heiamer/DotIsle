#include "transport.h"
#include <shlwapi.h>

namespace island {
using namespace D2D1;
using Microsoft::WRL::ComPtr;

void TransportPainter::prepare(ID2D1DeviceContext* dc,const std::filesystem::path& cover,const std::wstring& name) {
    if (theme==name) return;
    theme = name;
    glyphs = {};
    if (!context && FAILED(dc->QueryInterface(IID_PPV_ARGS(&context)))) return;
    constexpr const wchar_t* symbols[]{L"play_arrow.svg",L"pause.svg",L"skip_previous.svg",L"skip_next.svg"};
    constexpr const wchar_t* icons[]{L"play.svg",L"pause.svg",L"prev.svg",L"next.svg"};
    bool reef = theme==L"Reef";
    auto root = cover.parent_path();
    for (size_t index=0; index<glyphs.size(); ++index) {
        auto path = reef ? root/L"MaterialSymbols"/symbols[index] : root/L"TransportIcons"/theme/icons[index];
        ComPtr<IStream> stream;
        if (FAILED(SHCreateStreamOnFileEx(path.c_str(),STGM_READ|STGM_SHARE_DENY_WRITE,0,FALSE,nullptr,&stream))) continue;
        ComPtr<ID2D1SvgDocument> document;
        if (FAILED(context->CreateSvgDocument(stream.Get(),SizeF(24,24),&document))) continue;
        ComPtr<ID2D1SvgElement> svg;
        document->GetRoot(&svg);
        auto attr = [&](const wchar_t* key,const wchar_t* value) {
            return SUCCEEDED(svg->SetAttributeValue(key,D2D1_SVG_ATTRIBUTE_STRING_TYPE_SVG,value));
        };
        bool dark = index<2 && theme==L"Reef";
        if (svg && attr(L"width",L"24") && attr(L"height",L"24") &&
            attr(theme==L"Whitespace" ? L"stroke" : L"fill",dark ? L"#101218" : L"#FFFFFF")) glyphs[index] = std::move(document);
    }
}

bool TransportPainter::draw(const Button& button,bool playing,bool hot,bool pressed,float opacity,ID2D1SolidColorBrush* ink) {
    bool play = button.control==Control::play;
    if (!play && button.control!=Control::previous && button.control!=Control::next) return false;
    auto& glyph = glyphs[play ? (playing ? 1 : 0) : button.control==Control::previous ? 2 : 3];
    if (!glyph) return false;
    const float half = button.size * 0.5f;
    const auto bounds = RectF(-half,-half,half,half);
    auto background = [&](float radius,float alpha,float stroke = 0.f,unsigned color = 0xffffffu) {
        const auto rect = RoundedRect(bounds,radius,radius);
        ink->SetColor(ColorF(color));
        ink->SetOpacity(alpha*opacity);
        if (stroke > 0.f) context->DrawRoundedRectangle(rect,ink,stroke);
        else context->FillRoundedRectangle(rect,ink);
    };
    // 6.0 高定暗夜玻璃播控套组（保留默认 Layered 极简柔圆风格不变，彻底替换其余 7 套老旧实心绿/白方块）
    if (play) {
        if (theme==L"Reef") {
            // 白玉柔圆实心键（纯白磨砂 + 深墨图标）
            background(half, 0.94f, 0.f, 0xf4f6fau);
        } else if (theme==L"Sand") {
            // 极细轻盈冷白圆环 + 微透雾底
            background(half, 0.06f, 0.f, 0xffffffu);
            background(half, 0.34f, 1.0f, 0xffffffu);
        } else if (theme==L"Mist") {
            // 超椭圆冰雾玻璃键（与烟熏毛玻璃浑然一体）
            background(13.f, 0.14f, 0.f, 0xffffffu);
            background(13.f, 0.28f, 1.0f, 0xffffffu);
        } else if (theme==L"InkIsle") {
            // 曜黑精雕内嵌键（深炭黑底 + 银白高光倒角边）
            background(half, 0.88f, 0.f, 0x151820u);
            background(half, 0.24f, 1.0f, 0xffffffu);
        } else if (theme==L"Tide") {
            // 冰白半透圆键 + 细腻外光边
            background(half, 0.22f, 0.f, 0xffffffu);
            background(half, 0.18f, 0.9f, 0xffffffu);
        } else if (theme==L"Halo") {
            // 精致双层星环（1.4dp 纤细圆环 + 8% 内柔光）
            background(half, 0.08f, 0.f, 0xffffffu);
            ink->SetColor(ColorF(0xffffffu));
            ink->SetOpacity(0.72f * opacity);
            context->DrawEllipse(Ellipse(Point2F(),half-1.5f,half-1.5f),ink,1.4f);
        } else if (theme==L"Layered") {
            background(half, 0.16f);
        }
    } else if (theme==L"Tide") {
        background(half, 0.10f);
    } else if (theme==L"Mist") {
        background(10.f, 0.08f);
    } else if (theme==L"InkIsle") {
        background(half, 0.52f, 0.f, 0x151820u);
        background(half, 0.14f, 0.8f, 0xffffffu);
    }
    if (hot || pressed) {
        const float hoverR = (theme==L"Mist") ? (play ? 13.f : 10.f) : half;
        background(hoverR, pressed ? 0.20f : 0.12f);
    }
    ink->SetColor(ColorF(ColorF::White));
    Matrix3x2F original;
    context->GetTransform(&original);
    if (opacity<1) context->PushLayer(LayerParameters1(InfiniteRect(),nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,Matrix3x2F::Identity(),opacity),nullptr);
    context->SetTransform(Matrix3x2F::Translation(-12,-12)*original);
    context->DrawSvgDocument(glyph.Get());
    context->SetTransform(original);
    if (opacity<1) context->PopLayer();
    return true;
}
}
