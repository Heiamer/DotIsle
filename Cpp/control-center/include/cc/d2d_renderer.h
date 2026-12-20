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
#include <dwrite_3.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "cc/layout.h"
#include "cc/m3e_primitives.h"
#include "cc/motion.h"
#include "cc/render_cache.h"
#include "cc/state.h"
#include "cc/theme.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

class D2DRenderer {
public:
    D2DRenderer() = default;
    ~D2DRenderer();

    bool initialize(HWND hwnd, UINT width, UINT height, float dpi);
    bool initializeOffscreen(UINT width, UINT height, float dpi);
    bool resize(UINT width, UINT height, float dpi);
    void render(const ControlCenterState& state, const LayoutTree& tree, const ThemeTokens& theme,
                const CouiMotionEngine* motion = nullptr);
    [[nodiscard]] bool readbackBgra(std::vector<std::uint8_t>& outPixels, UINT& outWidth, UINT& outHeight) const;

    // Reusable M3E Expressive primitive (12px round-cap circular progress ring with tabular numerals).
    void drawCircularProgressRing(const Rect& bounds, float progress, std::string_view valueText,
                                  std::string_view label, const ThemeTokens& theme, float strokeWidth = 12.0f);

    // DirectWrite hit-testing for click-to-caret placement and IME composition/candidate anchoring.
    [[nodiscard]] std::size_t hitTestTextInputCaret(const LayoutItem& item, float clickX, float textScaleFactor);
    [[nodiscard]] std::optional<Rect> activeCaretRect(const ControlCenterState& state, const LayoutTree& tree);

private:
    struct CachedIconPrimitive {
        enum class Kind {
            Path,
            Ellipse,
            RoundedRect,
        };
        Kind kind = Kind::Path;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> path;
        D2D1_ELLIPSE ellipse{};
        D2D1_ROUNDED_RECT roundedRect{};
        bool filled = false;
        float strokeWidth = 1.85f;
    };

    struct CachedIconGeometry {
        float viewBox = 24.0f;
        std::vector<CachedIconPrimitive> primitives;
    };

    Microsoft::WRL::ComPtr<ID3D11Device> d3dDevice_;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> offscreenTexture_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> targetBitmap_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IDWriteFontCollection1> bundledFonts_;
    Microsoft::WRL::ComPtr<IDWriteTypography> tabularTypography_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> solidBrush_;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wicFactory_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> wechatQrBitmap_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> alipayQrBitmap_;
    bool wechatQrLoadAttempted_ = false;
    bool alipayQrLoadAttempted_ = false;

    // Device-dependent brush cache (cleared on device loss / discardDeviceResources).
    BoundedLruCache<GradientBrushKey, Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush>, GradientBrushKeyHash>
        gradientBrushCache_{64};

    // Factory-level resource caches (bounded LRU, cleared when factories are released).
    BoundedLruCache<TextFormatKey, Microsoft::WRL::ComPtr<IDWriteTextFormat>, TextFormatKeyHash> textFormatCache_{64};
    BoundedLruCache<TextLayoutKey, Microsoft::WRL::ComPtr<IDWriteTextLayout>, TextLayoutKeyHash> textLayoutCache_{128};
    BoundedLruCache<SquircleKey, Microsoft::WRL::ComPtr<ID2D1PathGeometry>, SquircleKeyHash> squircleCache_{256};
    BoundedLruCache<AsymmetricRectKey, Microsoft::WRL::ComPtr<ID2D1PathGeometry>, AsymmetricRectKeyHash>
        asymmetricRectCache_{256};
    BoundedLruCache<ArcGaugeKey, Microsoft::WRL::ComPtr<ID2D1PathGeometry>, ArcGaugeKeyHash> arcGaugeCache_{128};
    BoundedLruCache<IconGeometryKey, CachedIconGeometry, IconGeometryKeyHash> iconCache_{64};

    HWND hwnd_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;
    float dpi_ = 96.0f;
    float currentTextScale_ = 1.0f;
    bool hasBundledNotoSC_ = false;
    std::string activeLocale_ = "zh-CN";
    ThemeMode lastThemeMode_ = ThemeMode::Light;
    bool lastHighContrast_ = false;
    bool hasRenderedTheme_ = false;
    bool isRecovering_ = false;
    bool offscreenMode_ = false;

    bool createFactories();
    bool initializeWithDriver(HWND hwnd, D3D_DRIVER_TYPE driverType);
    bool initializeOffscreenWithDriver(D3D_DRIVER_TYPE driverType);
    void discardDeviceResources();
    void clearFactoryCaches();
    void releaseDeviceResources();
    void loadBundledFonts();
    bool bindSwapChainBitmap();
    bool bindOffscreenBitmap();
    ID2D1SolidColorBrush* useSolidBrush(const Color& color);
    ID2D1LinearGradientBrush* cachedGradientBrush(const Gradient& grad, float width, float height);
    IDWriteTextFormat* cachedTextFormat(float fontSize, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align,
                                        DWRITE_WORD_WRAPPING wrap = DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteTextLayout* cachedTextLayout(std::string_view utf8, float fontSize, DWRITE_FONT_WEIGHT weight,
                                        DWRITE_TEXT_ALIGNMENT align, float maxWidth, float maxHeight,
                                        bool tabularNumerals = false,
                                        DWRITE_WORD_WRAPPING wrap = DWRITE_WORD_WRAPPING_NO_WRAP);
    ID2D1PathGeometry* cachedSquircle(float width, float height, float radius);
    ID2D1PathGeometry* cachedAsymmetricRect(float width, float height, const CornerRadii& corners);
    ID2D1PathGeometry* cachedArcGauge(float radius, float sweepDeg);
    const CachedIconGeometry* cachedIcon(IconId id);
    void drawSquircleFilled(const Rect& r, float radius, const Color& color);
    void drawSquircleGradient(const Rect& r, float radius, const Gradient& grad);
    void drawSquircleStroke(const Rect& r, float radius, const Color& color, float width);
    void drawAsymmetricRoundedRectFilled(const Rect& r, const CornerRadii& corners, const Color& color);
    void drawAsymmetricRoundedRectStroke(const Rect& r, const CornerRadii& corners, const Color& color, float width);
    void drawCheckmarkSwitch(const Rect& rowRect, bool checked, bool hovered, const ThemeTokens& theme,
                             const CouiSwitchMotion* swMotion = nullptr);
    void drawExpressiveSlider(const LayoutItem& item, bool hovered, bool focused, const ThemeTokens& theme,
                              const CouiSeekBarMotion* sbMotion = nullptr);
    void drawConnectedButtonGroup(const LayoutItem& item, bool hovered, bool pressed, float pressOverlayAlpha,
                                  float animatedIndex, const ThemeTokens& theme);
    void drawSplitButton(const LayoutItem& item, bool hovered, bool pressed, const ThemeTokens& theme);
    void drawSegmentedListTileBg(const Rect& r, SegmentPosition pos, bool active, bool hovered, bool pressed,
                                 float pressOverlayAlpha, bool danger, const ThemeTokens& theme);
    void drawCouiRowDivider(const Rect& r, SegmentPosition pos, const ThemeTokens& theme);
    void drawFocusRing(const Rect& r, float radius, const ThemeTokens& theme);
    void drawCardShell(const Rect& r, float radius, const ThemeTokens& theme, bool elevated);
    void drawIcon(IconId id, float x, float y, float size, const Color& color);
    void drawText(std::string_view utf8, const Rect& r, float fontSize, DWRITE_FONT_WEIGHT weight, const Color& color,
                  DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, bool tabularNumerals = false,
                  bool wrap = false);
    ID2D1Bitmap1* loadSponsorQrBitmap(bool alipay);
    void drawLiveIsland(const Rect& stage, const ControlCenterState& state, const ThemeTokens& theme, bool compact);
};

} // namespace dotisle::cc

#endif // _WIN32
