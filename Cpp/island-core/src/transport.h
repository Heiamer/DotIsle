#pragma once
#include "renderer.h"
#include <d2d1_3.h>
#include <filesystem>
#include <wrl/client.h>

namespace island {
class TransportPainter {
    Microsoft::WRL::ComPtr<ID2D1DeviceContext5> context;
    std::array<Microsoft::WRL::ComPtr<ID2D1SvgDocument>, 4> glyphs;
    std::wstring theme;

public:
    void prepare(ID2D1DeviceContext* dc, const std::filesystem::path& cover, const std::wstring& name);
    bool draw(const Button& button, bool playing, bool hot, bool pressed, float opacity, ID2D1SolidColorBrush* ink);
};
} // namespace island
