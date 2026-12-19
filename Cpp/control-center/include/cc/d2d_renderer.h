#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include "cc/layout.h"
#include "cc/state.h"
#include "cc/theme.h"

#include <cstdint>
#include <string_view>
#include <unordered_map>

namespace dotisle::cc {

class D2DRenderer {
public:
    D2DRenderer() = default;
    ~D2DRenderer() = default;

    bool initialize(HWND hwnd, UINT width, UINT height, float dpi);
    bool resize(UINT width, UINT height, float dpi);
    void render(const ControlCenterState& state, const LayoutTree& tree, const ThemeTokens& theme);

private:
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDevice_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> dcompTarget_;
    Microsoft::WRL::ComPtr<IDCompositionVisual> dcompVisual_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> targetBitmap_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<IDWriteTextFormat>> textFormatCache_;
    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<ID2D1PathGeometry>> squircleCache_;

    HWND hwnd_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;
    float dpi_ = 96.0f;

    void clearCaches();
    void releaseDeviceResources();
    bool bindSwapChainBitmap();
    ID2D1SolidColorBrush* useSolidBrush(const Color& color);
    IDWriteTextFormat* cachedTextFormat(float fontSize, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align);
    ID2D1PathGeometry* cachedSquircle(float width, float height, float radius);
    void drawSquircleFilled(const Rect& r, float radius, const Color& color);
    void drawSquircleGradient(const Rect& r, float radius, const Gradient& grad);
    void drawSquircleStroke(const Rect& r, float radius, const Color& color, float width);
    void drawCardShell(const Rect& r, float radius, const ThemeTokens& theme, bool elevated);
    void drawIcon(IconId id, float x, float y, float size, const Color& color);
    void drawText(std::string_view utf8, const Rect& r, float fontSize, DWRITE_FONT_WEIGHT weight,
                  const Color& color, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);
    void drawLiveIsland(const Rect& stage, const ControlCenterState& state, const ThemeTokens& theme, bool compact);
};

} // namespace dotisle::cc

#endif // _WIN32
