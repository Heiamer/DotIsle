#pragma once
#include <cstdint>
#include <d2d1.h>
#include <wrl/client.h>
#include <string_view>
#include <unordered_map>

namespace island {
struct QuotaLogoPixels {
    const std::uint8_t* data = nullptr;
    std::uint32_t cell = 0;
    std::uint32_t stride = 0;
};

// Bind to one render target. Device-dependent bitmaps expire with its resources.
class QuotaLogos {
    std::unordered_map<unsigned,Microsoft::WRL::ComPtr<ID2D1Bitmap>> bitmaps;
public:
    bool draw(ID2D1RenderTarget* target, std::wstring_view provider, bool dark,
              float cx, float cy, float size, float opacity = 1.f);

    /// 返回指定品牌在深/浅色背景下的 32bpp 预乘 BGRA 图标像素视图（供 Skia 等渲染器直接复用）
    static bool lookupPixels(std::wstring_view provider, bool dark, QuotaLogoPixels& out) noexcept;

    /// 从 AI 会话卡片 ID 或标题推断对应的品牌标识（如 antigravity / claude / codex / cursor / gemini）
    static std::wstring_view inferAgentProvider(std::wstring_view cardId, std::wstring_view title = {}) noexcept;
};
}
