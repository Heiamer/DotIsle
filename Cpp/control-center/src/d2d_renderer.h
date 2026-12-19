#pragma once
#include "center/theme.h"
#include "center/ui_primitives.h"
#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_3.h>
#include <wrl/client.h>
#include <cstdint>
#include <unordered_map>

namespace dotisle::center {

// DirectComposition + Direct2D 1.1 + DirectWrite renderer for ColorOS 17 UI primitives.
class D2DRenderer {
public:
    D2DRenderer() = default;
    ~D2DRenderer() = default;

    bool initialize(HWND hwnd, UINT widthPx, UINT heightPx, float dpi);
    bool resize(UINT widthPx, UINT heightPx, float dpi);
    bool render(const UiTree& tree, const Theme& theme);
    void discardDeviceResources();

private:
    bool createDeviceResources();
    bool createSwapChainTarget(UINT widthPx, UINT heightPx);
    IDWriteTextFormat* textFormat(float sizeDip, bool semibold, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);

    void drawWidget(const Widget& w, const UiTree& tree, const Theme& theme);
    void fillSquircle(const yoga::Rect& r, float radius, const Color& color);
    void strokeSquircle(const yoga::Rect& r, float radius, const Color& color, float strokeWidth = 1.f);
    void drawSoftShadow(const yoga::Rect& r, float radius, const Color& shadowColor);
    void drawText(
        std::string_view utf8,
        const yoga::Rect& rect,
        float sizeDip,
        bool semibold,
        const Color& color,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);

    HWND hwnd_ = nullptr;
    UINT widthPx_ = 1040;
    UINT heightPx_ = 700;
    float dpi_ = 96.f;

    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> targetBitmap_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDevice_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> dcompTarget_;
    Microsoft::WRL::ComPtr<IDCompositionVisual> dcompVisual_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<IDWriteTextFormat>> formatCache_;
};

} // namespace dotisle::center
