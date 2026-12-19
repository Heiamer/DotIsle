#include "transport.h"
#include <shlwapi.h>

namespace island {
using namespace D2D1;
using Microsoft::WRL::ComPtr;

void TransportPainter::prepare(ID2D1DeviceContext* dc, const std::filesystem::path& cover, const std::wstring& name) {
    if (theme == name) return;
    theme = name;
    glyphs = {};
    if (!context && FAILED(dc->QueryInterface(IID_PPV_ARGS(&context)))) return;
    constexpr const wchar_t* symbols[]{L"play_arrow.svg", L"pause.svg", L"skip_previous.svg", L"skip_next.svg"};
    constexpr const wchar_t* icons[]{L"play.svg", L"pause.svg", L"prev.svg", L"next.svg"};
    bool reef = theme == L"Reef";
    auto root = cover.parent_path();
    for (size_t index = 0; index < glyphs.size(); ++index) {
        auto path = reef ? root / L"MaterialSymbols" / symbols[index] : root / L"TransportIcons" / theme / icons[index];
        ComPtr<IStream> stream;
        if (FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &stream)))
            continue;
        ComPtr<ID2D1SvgDocument> document;
        if (FAILED(context->CreateSvgDocument(stream.Get(), SizeF(24, 24), &document))) continue;
        ComPtr<ID2D1SvgElement> svg;
        document->GetRoot(&svg);
        auto attr = [&](const wchar_t* key, const wchar_t* value) {
            return SUCCEEDED(svg->SetAttributeValue(key, D2D1_SVG_ATTRIBUTE_STRING_TYPE_SVG, value));
        };
        bool dark = index < 2 && (reef || theme == L"Tide" || theme == L"InkIsle");
        if (svg && attr(L"width", L"24") && attr(L"height", L"24") &&
            attr(theme == L"Whitespace" ? L"stroke" : L"fill", dark ? L"#17201D" : L"#FFFFFF"))
            glyphs[index] = std::move(document);
    }
}

bool TransportPainter::draw(const Button& button, bool playing, bool hot, bool pressed, float opacity,
                            ID2D1SolidColorBrush* ink) {
    bool play = button.control == Control::play;
    if (!play && button.control != Control::previous && button.control != Control::next) return false;
    auto& glyph = glyphs[play ? (playing ? 1 : 0) : button.control == Control::previous ? 2 : 3];
    if (!glyph) return false;
    float half = button.size / 2;
    auto bounds = RectF(-half, -half, half, half);
    auto background = [&](float radius, float alpha, float stroke = 0.f, unsigned color = 0xffffff) {
        auto rect = RoundedRect(bounds, radius, radius);
        ink->SetColor(ColorF(color));
        ink->SetOpacity(alpha * opacity);
        if (stroke)
            context->DrawRoundedRectangle(rect, ink, stroke);
        else
            context->FillRoundedRectangle(rect, ink);
    };
    if (play) {
        if (theme == L"Reef")
            background(playing ? half * 0.56f : half, 1, 0, 0xa9e6cd);
        else if (theme == L"Sand")
            background(12, 0.72f, 1.1f);
        else if (theme == L"Mist") {
            background(12, 0.2f);
            background(12, 0.38f, 1);
        } else if (theme == L"InkIsle")
            background(12, 1, 0, 0xe1e5e3);
        else if (theme == L"Tide")
            background(12, 1, 0, 0xa9e6cd);
        else if (theme == L"Halo") {
            ink->SetOpacity(opacity);
            context->DrawEllipse(Ellipse(Point2F(), half - 2, half - 2), ink, 2.2f);
        } else if (theme == L"Layered")
            background(half, 0.16f);
    } else if (theme == L"Tide")
        background(half, 0.17f);
    if (hot || pressed) background(half, pressed ? 0.16f : 0.10f);
    ink->SetColor(ColorF(ColorF::White));
    Matrix3x2F original;
    context->GetTransform(&original);
    if (opacity < 1)
        context->PushLayer(LayerParameters1(InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                            Matrix3x2F::Identity(), opacity),
                           nullptr);
    context->SetTransform(Matrix3x2F::Translation(-12, -12) * original);
    context->DrawSvgDocument(glyph.Get());
    context->SetTransform(original);
    if (opacity < 1) context->PopLayer();
    return true;
}
} // namespace island
