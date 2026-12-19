#pragma once
#include <d2d1.h>
#include <wrl/client.h>
#include <string_view>
#include <unordered_map>

namespace island {
// Bind to one render target. Device-dependent bitmaps expire with its resources.
class QuotaLogos {
    std::unordered_map<unsigned, Microsoft::WRL::ComPtr<ID2D1Bitmap>> bitmaps;

public:
    bool draw(ID2D1RenderTarget* target, std::wstring_view provider, bool dark, float cx, float cy, float size,
              float opacity = 1.f);
};
} // namespace island
