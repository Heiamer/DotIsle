#pragma once
#include "renderer.h"
#include <d2d1_1.h>
#include <wrl/client.h>

namespace island {
struct ProgressPainter {
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> gradient;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> shape;
    std::wstring cached;
    unsigned tint = UINT_MAX;
    void prepare(ID2D1DeviceContext* context, const ProgressStyle& style, unsigned color);
    void draw(ID2D1DeviceContext* context, const ProgressStyle& style, float start, float center, float length,
              float fraction, float opacity, float phase, float spin, bool playing,
              const ProgressPreview* preview = nullptr);
};
} // namespace island
