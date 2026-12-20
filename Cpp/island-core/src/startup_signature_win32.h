#pragma once

#include "startup_signature.h"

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
#include <dwrite_3.h>
#include <dxgi1_3.h>
#include <wrl/client.h>
#endif

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace island::startup {

class StartupSignatureOverlay {
public:
    StartupSignatureOverlay() = default;
    ~StartupSignatureOverlay();

    StartupSignatureOverlay(const StartupSignatureOverlay&) = delete;
    StartupSignatureOverlay& operator=(const StartupSignatureOverlay&) = delete;

    // Reads settings.json from dataDir, evaluates LaunchContext & a11y::isAppMotionAllowed,
    // and starts the compact, transparent, click-through floating Direct2D overlay if eligible.
    bool tryStart(const std::wstring& dataDir, const LaunchContext& launch, bool appMotionAllowedHint);

    // Advances timeline and renders one frame. Immediately destroys window & releases all
    // GPU/CPU resources upon completion (t >= 1.0) or user skip (Esc).
    // Returns true while the overlay remains active.
    bool tickAndRender();

    void skip();
    void destroy();

    bool active() const noexcept { return controller_.active(); }
    bool triggeredOnce() const noexcept { return controller_.triggeredOnce(); }

private:
#ifdef _WIN32
    static LRESULT CALLBACK wndProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp);
    bool createOverlayWindow();
    bool initDeviceAndTargets();
    bool rebuildSizeDependentResources(UINT pxW, UINT pxH, UINT dpi);
    bool buildWordmarkGeometries();
    bool bakeGlyphAtlases();
    bool bakeSingleAtlas(const ColorRgba& color, Microsoft::WRL::ComPtr<ID2D1Bitmap1>& outAtlas);
    bool buildGridMask();
    bool renderFrame(const TimelineState& timeline);
    void releaseGpuResources();

    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    UINT pxWidth_ = 0;
    UINT pxHeight_ = 0;
    float dipWidth_ = 0.0f;
    float dipHeight_ = 0.0f;
    float slotPx_ = 0.0f;
    float slotDip_ = 0.0f;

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
    Microsoft::WRL::ComPtr<IDWriteFactory> dwriteFactory_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> logoBrush_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> surfaceBrush_;
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> pillClipGeo_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bgGlyphAtlas_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> logoGlyphAtlas_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> scrambleGlyphAtlas_;
    std::array<Microsoft::WRL::ComPtr<ID2D1PathGeometry>, kWordmarkPathCount> wordmarkGeos_;
#endif

    StartupSignatureController controller_;
    StartupSignatureConfig config_{};
    PaletteTokens palette_{};
    TargetRect targetRect_{};
    GridMetrics grid_{};
    std::vector<CellMeta> cells_;
};

} // namespace island::startup
