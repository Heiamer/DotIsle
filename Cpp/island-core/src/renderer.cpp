#include "renderer.h"
#include "render_recovery.h"
#include "apple_hig.h"
#include "a11y_policy.h"
#include "island_interaction.h"
#include "i18n.h"
#include "activity_pills.h"
#include "uia_focus.h"
#include "accessible_palette.h"
#include "quota_logos.h"
#include "handles.h"
#include "sidedock.h"
#include "text_scale.h"
#include <initguid.h>
#include "crystal.h"
#include "progress.h"
#include "transport.h"
#include "taskbar.h"
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <dwmapi.h>
#include <wrl/client.h>
#include "squircle.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <numbers>

namespace island {
using Microsoft::WRL::ComPtr;
using namespace D2D1;
namespace fs = std::filesystem;

struct Renderer::Device {
    ComPtr<ID3D11Device> gpu;
    ComPtr<IDCompositionDevice> composition;
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteFontCollection1> collection;
    bool warp = false;

    explicit Device(bool forceWarp = false) {
        auto create = [&](D3D_DRIVER_TYPE driver) {
            return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                     D3D11_SDK_VERSION, gpu.ReleaseAndGetAddressOf(), nullptr, nullptr);
        };
        if (forceWarp || FAILED(create(D3D_DRIVER_TYPE_HARDWARE))) {
            check(create(D3D_DRIVER_TYPE_WARP));
            warp = true;
        }
    }

    IDCompositionDevice* ensureComposition() {
        if (!composition) {
            ComPtr<IDXGIDevice> dxgi;
            check(gpu.As(&dxgi));
            check(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition)));
        }
        return composition.Get();
    }

    void trim() const noexcept {
        ComPtr<IDXGIDevice3> dxgi;
        if (SUCCEEDED(gpu.As(&dxgi))) dxgi->Trim();
    }

    void loadFonts(const fs::path& dir) {
        if (collection) return;
        check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5),
                                  reinterpret_cast<IUnknown**>(write.ReleaseAndGetAddressOf())));
        ComPtr<IDWriteFontSetBuilder1> builder;
        check(write->CreateFontSetBuilder(&builder));
        std::error_code ec;
        for (const auto& item : fs::directory_iterator(dir, ec)) {
            if (ec) break;
            const auto name = item.path().filename().wstring();
            if (!(name.starts_with(L"GoogleSansFlex-") && name.ends_with(L".ttf")) && name != L"NotoSansSC.ttf" &&
                name != L"NotoSansJP.ttf")
                continue;
            ComPtr<IDWriteFontFile> font;
            check(write->CreateFontFileReference(item.path().c_str(), nullptr, &font));
            check(builder->AddFontFile(font.Get()));
        }
        ComPtr<IDWriteFontSet> fonts;
        check(builder->CreateFontSet(&fonts));
        check(write->CreateFontCollectionFromFontSet(fonts.Get(), &collection));
    }
};

struct Renderer::Resources {
    ComPtr<ID3D11Device> gpu;
    ComPtr<ID2D1Factory1> factory;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<IDCompositionDevice> composition;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    ComPtr<IDCompositionEffectGroup> visualEffect;
    float lastOpacity = 1;
    accessible::HighContrastPalette hc{};
    accessible::IslandTokens pal{};
    uint32_t hcEpoch = 0xffffffffu;

    void syncHighContrast(const Frame& frame) {
        if (hcEpoch != frame.highContrastEpoch || hc.active != frame.highContrast) {
            hc = accessible::queryHighContrast();
            if (frame.highContrast && !hc.active) hc.active = true;
            pal = accessible::islandTokens(hc);
            hcEpoch = frame.highContrastEpoch;
        }
    }
    ComPtr<ID2D1Effect> crystal;
    ComPtr<ID2D1Bitmap1> cover, backdrop, deviceIcon, noticeIcon, sourceIcon, satellite;
    ComPtr<ID2D1Bitmap1> displayIconBitmap;
    std::wstring displayIconKey, displayIconFailed;
    struct ClipThumbSlot {
        std::wstring id;
        ComPtr<ID2D1Bitmap1> bitmap;
    };
    std::array<ClipThumbSlot, 3> clipThumbs;
    D2D1_SIZE_U backdropSize{};
    D2D1_BITMAP_PROPERTIES1 backdropProperties{};
    DeviceKind displayedDevice = DeviceKind::none;
    std::wstring displayedNoticeId, displayedSource;
    ComPtr<ID2D1BitmapBrush1> coverBrush;
    ComPtr<ID2D1SolidColorBrush> ink;
    ComPtr<ID2D1PathGeometry> triangle, heart, speaker;
    ComPtr<ID2D1RadialGradientBrush> mist;
    ComPtr<ID2D1RadialGradientBrush> cometOuterBrush, cometCoreBrush;
    unsigned cometAccentKey = 0xffffffffu;
    struct SquircleSlot {
        float l = 0, t = 0, r = 0, b = 0, rad = -1;
        ComPtr<ID2D1PathGeometry> geo;
    };
    std::array<SquircleSlot, 2> squircleCache;
    struct RoundedRectSlot {
        float l = 0, t = 0, r = 0, b = 0, rad = -1;
        ComPtr<ID2D1RoundedRectangleGeometry> geo;
        void reset() {
            l = t = r = b = 0;
            rad = -1;
            geo.Reset();
        }
    };
    RoundedRectSlot shellClipCache, badgeClipCache, coverWaveClipCache;
    ComPtr<ID2D1StrokeStyle> roundCapStroke;
    ComPtr<ID2D1StrokeStyle> coverDashStroke;
    int coverDashFilledKey = -1, coverDashGapKey = -1;
    struct ShellFillKey {
        uint8_t mode = 0xff; // 0 = LightField tall, 1 = LightField compact, 2 = SmokedCrystal
        unsigned c0 = 0, c1 = 0, c2 = 0, c3 = 0;
        bool operator==(const ShellFillKey&) const = default;
    };
    ComPtr<ID2D1LinearGradientBrush> shellFillBrush, lightFieldSheenBrush, coverOverlayGradBrush;
    ShellFillKey shellFillKey{};
    struct MonetAuraKey {
        unsigned color = 0xffffffffu;
        bool expanded = false;
        bool operator==(const MonetAuraKey&) const = default;
    };
    ComPtr<ID2D1RadialGradientBrush> monetAuraBrush, hoverZ2Brush, hoverZ6Brush;
    MonetAuraKey monetAuraKey{};
    uint64_t backdropRevision = 0;
    struct SatelliteCacheKey {
        std::wstring secondary;
        float scale = 0.f;
        bool hovered = false;
        bool pressed = false;
        std::wstring classicMaterial;
        unsigned accent = 0;
        bool useMonet = false;
        bool useCoverOverlay = false;
        float acrylicCapsuleOpacity = 0.f;
        bool timerGlowActive = false;
        bool updateGlow = false;
        const ID2D1Bitmap1* backdropPtr = nullptr;
        uint64_t backdropRevision = 0;
        bool musicPlayingAnimated = false;
        std::wstring satelliteLabel;
        int satellitePercent = -1;
        bool satellitePaused = false;
        std::wstring residentQuotaProvider;
        int residentQuotaPct = -1;
        int residentCpu = -1;
        int residentMem = -1;
        bool residentShowSystem = false;
        bool operator==(const SatelliteCacheKey&) const = default;
    };
    std::optional<SatelliteCacheKey> satelliteKey;
    // 侧边吸附方案一有界 COM 缓存（零每帧分配，随 Resources 析构或设备重置自动释放）
    ComPtr<ID2D1Layer> sideFeatherLayer;
    ComPtr<ID2D1Layer> shellLayer;
    ComPtr<ID2D1Layer> contentFadeLayer;
    ComPtr<ID2D1Layer> panelFadeLayer;
    ComPtr<ID2D1Layer> badgeClipLayer;
    ComPtr<ID2D1LinearGradientBrush> sideFeatherBrush;
    float sideFeatherHeight = 0.f;
    // 顶部/侧边常驻微件 DirectWrite 格式与布局热缓存（上限有界，消除每帧重复 COM 分配）
    struct CachedStripLayout {
        ComPtr<IDWriteTextLayout> layout;
        float textWidth = 0.f;
        float textHeight = 0.f;
    };
    ComPtr<IDWriteTypography> tabularTypo;
    std::unordered_map<uint64_t, ComPtr<IDWriteTextFormat>> uiFmtCache;
    std::unordered_map<uint64_t, CachedStripLayout> stripLayoutCache;
    ComPtr<ID2D1PathGeometry> sidePillGeo;
    float sidePillW = 0.f, sidePillH = 0.f;
    bool sidePillRight = false;
    ComPtr<IDWriteTextLayout> sideVertLayout;
    std::wstring sideVertText;
    bool sideVertLatin = false;
    float sideVertScrollH = 0.f;
    float sideVertLeft = 0.f, sideVertWidth = 0.f, sideVertHeight = 0.f;
    std::chrono::steady_clock::time_point sideLyricSince = std::chrono::steady_clock::now();
    // 侧边双栏竖排中文翻译缓存（零每帧分配）
    ComPtr<IDWriteTextLayout> sideTransLayout;
    std::wstring sideTransText;
    float sideTransLeft = 0.f, sideTransWidth = 0.f, sideTransHeight = 0.f;
    ComPtr<ID2D1LinearGradientBrush> fill, updateGradient;
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteFontCollection1> collection;
    ProgressPainter progress;
    TransportPainter transport;
    ComPtr<ID2D1DeviceContext5> svgContext;
    std::unordered_map<std::wstring, ComPtr<ID2D1SvgDocument>> builtinSvgCache;
    std::array<ComPtr<IDWriteTextLayout>, 96> labels;
    std::array<std::wstring, 96> cached;
    std::string cachedLocale;
    std::wstring cachedLocaleW;
    uint64_t cachedLocaleGen = 0;
    bool cachedIsEnglish = false;
    ComPtr<IDWriteTextLayout> prevCompactLine, prevCompactSub, prevExpandedLine;
    std::chrono::steady_clock::time_point lyricSwapAt{};
    bool lyricSwapping = false;
    std::chrono::steady_clock::time_point springOrigin = std::chrono::steady_clock::now();
    island_interaction::ButtonSpringBank buttonSprings;
    std::optional<PanelGeometry> cachedPanel;
    std::shared_ptr<const Artwork> lastArt;
    std::wstring primary, lastTitle, lastArtist, lastTranslation;
    float compactFont = 14, secondFont = 0, measuredLine = 0, miniFont = 0, measuredMini = 0;
    bool hasLyrics = false, liveLabels = false;
    float scale;
    float activeTextScale = 1.f;
    unsigned extractedAccent = 0xa9e6cd;
    float surfaceW = canvasWidth, surfaceH = canvasHeight;
    fs::path captureDir, demoCover;

    // 热路径复用的 D2D Layer，避免 120Hz 动画下每帧 CreateLayer
    ID2D1Layer* ensureShellLayer() {
        if (!shellLayer && dc) dc->CreateLayer(nullptr, &shellLayer);
        return shellLayer.Get();
    }
    ID2D1Layer* ensureContentFadeLayer() {
        if (!contentFadeLayer && dc) dc->CreateLayer(nullptr, &contentFadeLayer);
        return contentFadeLayer.Get();
    }
    ID2D1Layer* ensurePanelFadeLayer() {
        if (!panelFadeLayer && dc) dc->CreateLayer(nullptr, &panelFadeLayer);
        return panelFadeLayer.Get();
    }
    ID2D1Layer* ensureBadgeClipLayer() {
        if (!badgeClipLayer && dc) dc->CreateLayer(nullptr, &badgeClipLayer);
        return badgeClipLayer.Get();
    }
    ID2D1StrokeStyle* ensureRoundCapStroke() {
        if (!roundCapStroke && factory) {
            auto props = StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
            factory->CreateStrokeStyle(&props, nullptr, 0, &roundCapStroke);
        }
        return roundCapStroke.Get();
    }
    ComPtr<ID2D1RoundedRectangleGeometry> getRoundedRectGeo(RoundedRectSlot& slot, const D2D1_RECT_F& rect,
                                                            float radius) {
        if (slot.geo && std::abs(slot.l - rect.left) < 0.05f && std::abs(slot.t - rect.top) < 0.05f &&
            std::abs(slot.r - rect.right) < 0.05f && std::abs(slot.b - rect.bottom) < 0.05f &&
            std::abs(slot.rad - radius) < 0.05f) {
            return slot.geo;
        }
        ComPtr<ID2D1RoundedRectangleGeometry> rr;
        if (factory && SUCCEEDED(factory->CreateRoundedRectangleGeometry(RoundedRect(rect, radius, radius), &rr))) {
            slot = RoundedRectSlot{rect.left, rect.top, rect.right, rect.bottom, radius, rr};
        }
        return rr;
    }

    // 热路径缓存的等宽 UI 文本绘制（顶部常驻与侧边常驻共用，静止帧 0 次 COM 创建）
    void drawCachedUiText(std::wstring_view rawText, float x, float y, float w, float h, float sz,
                          DWRITE_FONT_WEIGHT wt, unsigned rgb, float alpha,
                          DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER, bool mono = false) {
        if (!write || !dc || rawText.empty() || w <= 0.f || h <= 0.f) return;
        invalidateLocaleCacheIfNeeded();
        std::wstring translated;
        std::wstring_view s = rawText;
        if (cachedIsEnglish) {
            translated = i18n::trText(rawText);
            s = translated;
        }
        const float ts = clampTextScale(activeTextScale);
        const float scaledSz = sz * ts;
        const uint64_t scaleKey = static_cast<uint64_t>(std::lround(ts * 100.f));
        const uint64_t fmtKey = (static_cast<uint64_t>(mono ? 1 : 0) << 57) |
                                (static_cast<uint64_t>(cachedIsEnglish ? 1 : 0) << 56) | (scaleKey << 40) |
                                (static_cast<uint64_t>(std::lround(scaledSz * 10.f)) << 20) |
                                (static_cast<uint64_t>(wt) << 8) | static_cast<uint64_t>(align);
        IDWriteTextFormat* fmtPtr = nullptr;
        if (auto it = uiFmtCache.find(fmtKey); it != uiFmtCache.end()) {
            fmtPtr = it->second.Get();
        } else {
            if (uiFmtCache.size() >= 32) uiFmtCache.clear();
            ComPtr<IDWriteTextFormat> fmt;
            const wchar_t* locW = cachedLocaleW.empty() ? L"zh-CN" : cachedLocaleW.c_str();
            if (FAILED(write->CreateTextFormat(mono ? L"Consolas" : i18n::uiFontFamily(), nullptr, wt,
                                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, scaledSz, locW,
                                               &fmt)))
                return;
            fmt->SetTextAlignment(align);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ComPtr<IDWriteInlineObject> ellipsis;
            if (SUCCEEDED(write->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsis)) && ellipsis) {
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmt->SetTrimming(&trim, ellipsis.Get());
            }
            fmtPtr = fmt.Get();
            uiFmtCache.emplace(fmtKey, std::move(fmt));
        }
        uint64_t hash = 14695981039346656037ULL ^ fmtKey;
        auto mix = [&](uint64_t v) {
            hash ^= v;
            hash *= 1099511628211ULL;
        };
        mix(static_cast<uint64_t>(std::lround(w * 2.f)));
        mix(static_cast<uint64_t>(std::lround(h * 2.f)));
        for (wchar_t ch : s)
            mix(static_cast<uint64_t>(ch));
        CachedStripLayout* cachedLayout = nullptr;
        if (auto it = stripLayoutCache.find(hash); it != stripLayoutCache.end()) {
            cachedLayout = &it->second;
        } else {
            if (stripLayoutCache.size() >= 96) stripLayoutCache.clear();
            ComPtr<IDWriteTextLayout> layout;
            if (FAILED(write->CreateTextLayout(s.data(), static_cast<UINT32>(s.size()), fmtPtr, w, h, &layout))) return;
            if (!tabularTypo && SUCCEEDED(write->CreateTypography(&tabularTypo))) {
                DWRITE_FONT_FEATURE feat{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
                tabularTypo->AddFontFeature(feat);
            }
            if (tabularTypo) {
                layout->SetTypography(tabularTypo.Get(), DWRITE_TEXT_RANGE{0, static_cast<UINT32>(s.size())});
            }
            DWRITE_TEXT_METRICS tm{};
            float measuredW = w;
            float measuredH = h;
            if (SUCCEEDED(layout->GetMetrics(&tm))) {
                measuredW = tm.widthIncludingTrailingWhitespace;
                measuredH = tm.height;
                if (measuredH > h) {
                    layout->SetMaxHeight(measuredH);
                }
            }
            auto [inserted, _] =
                stripLayoutCache.emplace(hash, CachedStripLayout{std::move(layout), measuredW, measuredH});
            cachedLayout = &inserted->second;
        }
        float drawY = y;
        if (cachedLayout->textHeight > h) {
            drawY = y - (cachedLayout->textHeight - h) * 0.5f;
        }
        ink->SetColor(ColorF(rgb));
        ink->SetOpacity(alpha);
        dc->DrawTextLayout(Point2F(x, drawY), cachedLayout->layout.Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void setup(HWND window, UINT dpi, const Renderer* anchor, bool layoutPreview, float widthDp, float heightDp,
               Device* retained) {
        surfaceW = widthDp;
        surfaceH = heightDp;
        const float resolution = static_cast<float>(dpi);
        scale = resolution / 96;
        auto shared = anchor ? anchor->resources.get() : nullptr;
        if (shared)
            gpu = shared->gpu;
        else
            gpu = retained->gpu;
        ComPtr<IDXGIDevice1> dxgi;
        check(gpu.As(&dxgi));
        check(dxgi->SetMaximumFrameLatency(1));
        ComPtr<IDXGIAdapter> adapter;
        check(dxgi->GetAdapter(&adapter));
        ComPtr<IDXGIFactory2> dxgiFactory;
        check(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)));
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = static_cast<UINT>(std::ceil(surfaceW * scale));
        desc.Height = static_cast<UINT>(std::ceil(surfaceH * scale));
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        if (window) check(dxgiFactory->CreateSwapChainForComposition(gpu.Get(), &desc, nullptr, &chain));
        check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()));
        ComPtr<ID2D1Device> device;
        check(factory->CreateDevice(dxgi.Get(), &device));
        check(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc));
        dc->SetDpi(resolution, resolution);
        if (!window && !layoutPreview) return;
        dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        ComPtr<IDXGISurface> surface;
        const auto format = PixelFormat(desc.Format, D2D1_ALPHA_MODE_PREMULTIPLIED);
        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format, resolution,
                                       resolution);
        ComPtr<ID2D1Bitmap1> buffer;
        if (window) {
            check(chain->GetBuffer(0, IID_PPV_ARGS(&surface)));
            check(dc->CreateBitmapFromDxgiSurface(surface.Get(), &props, &buffer));
            if (shared && shared->composition) {
                composition = shared->composition;
            } else if (retained) {
                composition = retained->ensureComposition();
            } else {
                ComPtr<IDXGIDevice> dxgiComp;
                check(gpu.As(&dxgiComp));
                check(DCompositionCreateDevice(dxgiComp.Get(), IID_PPV_ARGS(&composition)));
            }
            check(composition->CreateTargetForHwnd(window, TRUE, &target));
            check(composition->CreateVisual(&visual));
            check(composition->CreateEffectGroup(&visualEffect));
            check(visual->SetEffect(visualEffect.Get()));
            check(visual->SetContent(chain.Get()));
            if (anchor) {
                check(visual->SetOffsetX(-std::round(104 * scale)));
                check(visual->SetOffsetY(-std::round(2 * scale)));
            }
            check(target->SetRoot(visual.Get()));
            check(composition->Commit());
        }

        wchar_t path[32768]{};
        GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
        const auto assets = fs::path(path).parent_path() / L"Assets";
        if (GetEnvironmentVariableW(L"DOTISLE_POC_CAPTURE", nullptr, 0)) captureDir = assets.parent_path();
        if (shared) {
            write = shared->write;
            collection = shared->collection;
        } else {
            retained->loadFonts(assets / L"Fonts");
            write = retained->write;
            collection = retained->collection;
        }
        cachedLocaleGen = i18n::localeGeneration();
        cachedLocale = i18n::currentLocale();
        cachedLocaleW = i18n::currentLocaleW();
        cachedIsEnglish = i18n::isEnglish();
        seedLabels();
        demoCover = assets / L"DemoCover.png";
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        backdropSize = SizeU(desc.Width, desc.Height);
        backdropProperties = props;
        createBackdrop();
        dc->SetTarget(buffer.Get());
        createCrystal(factory.Get(), dc.Get(), &crystal);
        crystal->SetInput(0, backdrop.Get());
        check(dc->CreateSolidColorBrush(ColorF(ColorF::White), &ink));
        if (anchor) {
            dc->SetTarget(backdrop.Get());
            dc->BeginDraw();
            dc->Clear(ColorF(0x303030));
            check(dc->EndDraw());
            dc->SetTarget(buffer.Get());
            return;
        }
        check(factory->CreatePathGeometry(&triangle));
        ComPtr<ID2D1GeometrySink> sink;
        check(triangle->Open(&sink));
        sink->BeginFigure(Point2F(-5, -7), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(Point2F(6, 0));
        sink->AddLine(Point2F(-5, 7));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check(sink->Close());
        check(factory->CreatePathGeometry(&heart));
        check(heart->Open(sink.ReleaseAndGetAddressOf()));
        sink->BeginFigure(Point2F(0, 9), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddBezier(BezierSegment(Point2F(-2, 7), Point2F(-10, 2), Point2F(-10, -3)));
        sink->AddBezier(BezierSegment(Point2F(-10, -9), Point2F(-4, -11), Point2F(0, -6)));
        sink->AddBezier(BezierSegment(Point2F(4, -11), Point2F(10, -9), Point2F(10, -3)));
        sink->AddBezier(BezierSegment(Point2F(10, 2), Point2F(2, 7), Point2F(0, 9)));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check(sink->Close());
        check(factory->CreatePathGeometry(&speaker));
        check(speaker->Open(sink.ReleaseAndGetAddressOf()));
        sink->BeginFigure(Point2F(-10, -4), D2D1_FIGURE_BEGIN_FILLED);
        for (auto point : {Point2F(-6, -4), Point2F(0, -9), Point2F(0, 9), Point2F(-6, 4), Point2F(-10, 4)})
            sink->AddLine(point);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check(sink->Close());
        const D2D1_GRADIENT_STOP halo[]{{0, ColorF(ColorF::White, 0.46f)},
                                        {0.45f, ColorF(ColorF::White, 0.19f)},
                                        {0.78f, ColorF(ColorF::White, 0.038f)},
                                        {1, ColorF(ColorF::White, 0.f)}};
        ComPtr<ID2D1GradientStopCollection> gradient;
        check(dc->CreateGradientStopCollection(halo, ARRAYSIZE(halo), &gradient));
        check(dc->CreateRadialGradientBrush(RadialGradientBrushProperties(Point2F(), Point2F(), 40, 14), gradient.Get(),
                                            &mist));
        const D2D1_GRADIENT_STOP bar[]{
            {0, ColorF(0xb8d8ffu, 0.62f)}, {0.68f, ColorF(0xe4f1ffu, 0.92f)}, {1, ColorF(ColorF::White, 1.f)}};
        check(dc->CreateGradientStopCollection(bar, ARRAYSIZE(bar), gradient.ReleaseAndGetAddressOf()));
        check(dc->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(), Point2F(1, 0)), gradient.Get(),
                                            &fill));
    }

    ~Resources() {
        if (dc) dc->SetTarget(nullptr);
        if (visual) visual->SetContent(nullptr);
        if (target) target->SetRoot(nullptr);
        if (composition) composition->Commit();
    }

    ComPtr<ID2D1Bitmap1> loadBitmap(const fs::path& path, UINT size) {
        ComPtr<IWICImagingFactory> wic;
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
        ComPtr<IWICBitmapDecoder> decoder;
        check(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
                                             &decoder));
        ComPtr<IWICBitmapFrameDecode> image;
        check(decoder->GetFrame(0, &image));
        ComPtr<IWICBitmapScaler> scaler;
        check(wic->CreateBitmapScaler(&scaler));
        check(scaler->Initialize(image.Get(), size, size, WICBitmapInterpolationModeFant));
        ComPtr<IWICFormatConverter> converted;
        check(wic->CreateFormatConverter(&converted));
        check(converted->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                    WICBitmapPaletteTypeCustom));
        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                       PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        ComPtr<ID2D1Bitmap1> bitmap;
        check(dc->CreateBitmapFromWicBitmap(converted.Get(), &props, &bitmap));
        return bitmap;
    }

    static bool isBuiltinIconName(std::wstring_view name) {
        static constexpr std::wstring_view names[]{
            L"check",    L"success", L"info",    L"warning", L"error",   L"fail",     L"download", L"upload",
            L"music",    L"bell",    L"star",    L"heart",   L"folder",  L"file",     L"link",     L"play",
            L"pause",    L"stop",    L"refresh", L"sync",    L"loading", L"settings", L"weather",  L"battery",
            L"calendar", L"lock",    L"mail",    L"chat",    L"rocket",  L"code",     L"timer",    L"home"};
        return std::ranges::find(names, name) != std::end(names);
    }

    static std::wstring builtinIconName(const std::wstring& spec) {
        return spec.starts_with(L"builtin:") ? spec.substr(8) : spec;
    }

    static const wchar_t* builtinIconSvgFile(std::wstring_view name) {
        if (name == L"check" || name == L"success") return L"check.svg";
        if (name == L"info") return L"info.svg";
        if (name == L"warning") return L"warning.svg";
        if (name == L"error" || name == L"fail") return L"error.svg";
        if (name == L"download") return L"download.svg";
        if (name == L"upload") return L"upload.svg";
        if (name == L"music") return L"music_note.svg";
        if (name == L"bell") return L"notifications.svg";
        if (name == L"star") return L"star.svg";
        if (name == L"heart") return L"favorite.svg";
        if (name == L"folder") return L"folder.svg";
        if (name == L"file") return L"description.svg";
        if (name == L"link") return L"link.svg";
        if (name == L"play") return L"play_arrow.svg";
        if (name == L"pause") return L"pause.svg";
        if (name == L"stop") return L"stop.svg";
        if (name == L"refresh") return L"refresh.svg";
        if (name == L"sync") return L"sync.svg";
        if (name == L"loading") return L"progress_activity.svg";
        if (name == L"settings") return L"settings.svg";
        if (name == L"weather") return L"partly_cloudy_day.svg";
        if (name == L"battery") return L"battery_full.svg";
        if (name == L"calendar") return L"calendar_today.svg";
        if (name == L"lock") return L"lock.svg";
        if (name == L"mail") return L"mail.svg";
        if (name == L"chat") return L"chat_bubble.svg";
        if (name == L"rocket") return L"rocket_launch.svg";
        if (name == L"code") return L"code.svg";
        if (name == L"timer") return L"timer.svg";
        if (name == L"home") return L"home.svg";
        return nullptr;
    }

    ID2D1SvgDocument* ensureBuiltinIconSvg(std::wstring_view name) {
        const wchar_t* file = builtinIconSvgFile(name);
        if (!file) return nullptr;
        std::wstring key(file);
        if (auto it = builtinSvgCache.find(key); it != builtinSvgCache.end()) {
            return it->second.Get();
        }
        if (!svgContext && (!dc || FAILED(dc->QueryInterface(IID_PPV_ARGS(&svgContext))))) {
            return nullptr;
        }
        const fs::path path = demoCover.parent_path() / L"MaterialSymbols" / file;
        ComPtr<IStream> stream;
        ComPtr<ID2D1SvgDocument> document;
        if (SUCCEEDED(
                SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &stream)) &&
            SUCCEEDED(svgContext->CreateSvgDocument(stream.Get(), SizeF(24.f, 24.f), &document))) {
            ComPtr<ID2D1SvgElement> svg;
            document->GetRoot(&svg);
            auto attr = [&](const wchar_t* attrKey, const wchar_t* attrVal) {
                return svg && SUCCEEDED(svg->SetAttributeValue(attrKey, D2D1_SVG_ATTRIBUTE_STRING_TYPE_SVG, attrVal));
            };
            if (!attr(L"width", L"24") || !attr(L"height", L"24") || !attr(L"fill", L"#A9E6CD")) {
                document.Reset();
            }
        }
        auto* raw = document.Get();
        builtinSvgCache.emplace(std::move(key), std::move(document));
        return raw;
    }

    void drawBuiltinIcon(std::wstring_view name, float cx, float cy, float size, float opacity) {
        if (auto* svg = ensureBuiltinIconSvg(name)) {
            Matrix3x2F original{};
            svgContext->GetTransform(&original);
            if (opacity < 1.f) {
                svgContext->PushLayer(LayerParameters1(InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                       Matrix3x2F::Identity(), opacity),
                                      nullptr);
            }
            const float s = size / 24.f;
            svgContext->SetTransform(Matrix3x2F::Translation(-12.f, -12.f) * Matrix3x2F::Scale(s, s) *
                                     Matrix3x2F::Translation(cx, cy) * original);
            svgContext->DrawSvgDocument(svg);
            svgContext->SetTransform(original);
            if (opacity < 1.f) {
                svgContext->PopLayer();
            }
            return;
        }
        ink->SetColor(ColorF(0xa9e6cdu));
        ink->SetOpacity(opacity);
        dc->FillEllipse(Ellipse(Point2F(cx, cy), size * 0.24f, size * 0.24f), ink.Get());
    }

    ComPtr<ID2D1Bitmap1> iconBitmapFromFrame(IWICImagingFactory* wic, IWICBitmapSource* source) {
        ComPtr<IWICBitmapScaler> scaler;
        check(wic->CreateBitmapScaler(&scaler));
        check(scaler->Initialize(source, 96, 96, WICBitmapInterpolationModeFant));
        ComPtr<IWICFormatConverter> converted;
        check(wic->CreateFormatConverter(&converted));
        check(converted->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                    WICBitmapPaletteTypeCustom));
        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                       PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        ComPtr<ID2D1Bitmap1> bitmap;
        check(dc->CreateBitmapFromWicBitmap(converted.Get(), &props, &bitmap));
        return bitmap;
    }

    // 本地 API 展示条目的图标：支持 data:image/*;base64 与本地图片路径，失败时回退到内置图标。
    ID2D1Bitmap1* ensureDisplayIcon(const std::wstring& spec) {
        if (spec.empty()) return nullptr;
        if (spec == displayIconKey) return displayIconBitmap.Get();
        if (spec == displayIconFailed) return nullptr;
        displayIconKey = spec;
        displayIconBitmap.Reset();
        try {
            ComPtr<ID2D1Bitmap1> bitmap;
            if (spec.starts_with(L"data:image/")) {
                auto comma = spec.find(L',');
                if (comma == std::wstring::npos) throw E_FAIL;
                auto payload = spec.substr(comma + 1);
                DWORD bytes = 0;
                if (!CryptStringToBinaryW(payload.c_str(), static_cast<DWORD>(payload.size()), CRYPT_STRING_BASE64,
                                          nullptr, &bytes, nullptr, nullptr) ||
                    bytes == 0)
                    throw E_FAIL;
                std::vector<unsigned char> raw(bytes);
                if (!CryptStringToBinaryW(payload.c_str(), static_cast<DWORD>(payload.size()), CRYPT_STRING_BASE64,
                                          raw.data(), &bytes, nullptr, nullptr))
                    throw E_FAIL;
                ComPtr<IWICImagingFactory> wic;
                check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
                ComPtr<IWICStream> stream;
                check(wic->CreateStream(&stream));
                check(stream->InitializeFromMemory(raw.data(), bytes));
                ComPtr<IWICBitmapDecoder> decoder;
                check(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder));
                ComPtr<IWICBitmapFrameDecode> frame;
                check(decoder->GetFrame(0, &frame));
                bitmap = iconBitmapFromFrame(wic.Get(), frame.Get());
            } else if (!spec.starts_with(L"builtin:") && !isBuiltinIconName(spec)) {
                bitmap = loadBitmap(fs::path(spec), 96);
            }
            displayIconBitmap = std::move(bitmap);
            displayIconFailed.clear();
            return displayIconBitmap.Get();
        } catch (...) {
            displayIconBitmap.Reset();
            displayIconFailed = spec;
            return nullptr;
        }
    }

    void createBackdrop() {
        check(dc->CreateBitmap(backdropSize, nullptr, 0, backdropProperties, backdrop.ReleaseAndGetAddressOf()));
        ComPtr<ID2D1Image> previousTarget;
        dc->GetTarget(&previousTarget);
        dc->SetTarget(backdrop.Get());
        dc->BeginDraw();
        dc->Clear(ColorF(0, 0.f));
        const HRESULT hr = dc->EndDraw();
        dc->SetTarget(previousTarget.Get());
        check(hr);
        if (crystal) crystal->SetInput(0, backdrop.Get());
        ++backdropRevision;
    }

    void updateCover(const Frame& frame) {
        if (cover && (!frame.live || lastArt == frame.live->artwork)) return;
        if (frame.live) {
            lastArt = frame.live->artwork;
            const UINT side = lastArt ? Artwork::side : 1;
            const BYTE neutral[]{68, 68, 68, 255};
            auto props =
                BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                  PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
            check(dc->CreateBitmap(SizeU(side, side), lastArt ? lastArt->pixels.data() : neutral, side * 4, props,
                                   cover.ReleaseAndGetAddressOf()));
            if (lastArt) {
                // 按 12 色相桶从专辑封面提取鲜明主色，避免白底/黑底把饱和度洗灰
                struct HueBucket {
                    double r = 0, g = 0, b = 0, w = 0;
                };
                HueBucket buckets[12]{};
                double fallbackR = 0, fallbackG = 0, fallbackB = 0, fallbackW = 0;
                const auto& px = lastArt->pixels;
                for (unsigned y = 0; y < Artwork::side; y += 4) {
                    for (unsigned x = 0; x < Artwork::side; x += 4) {
                        size_t idx = (static_cast<size_t>(y) * Artwork::side + x) * 4;
                        double b = px[idx], g = px[idx + 1], r = px[idx + 2];
                        double mx = std::max({r, g, b}), mn = std::min({r, g, b});
                        double delta = mx - mn;
                        double sat = mx > 1.0 ? delta / mx : 0.0;
                        fallbackR += r;
                        fallbackG += g;
                        fallbackB += b;
                        fallbackW += 1.0;
                        if (mx < 36.0 || (mn > 224.0 && sat < 0.16)) continue;
                        if (sat < 0.12 || delta < 14.0) continue;
                        double hue = 0.0;
                        if (mx == r)
                            hue = std::fmod((g - b) / delta + 6.0, 6.0) * 60.0;
                        else if (mx == g)
                            hue = ((b - r) / delta + 2.0) * 60.0;
                        else
                            hue = ((r - g) / delta + 4.0) * 60.0;
                        int bin = std::clamp(static_cast<int>(hue / 30.0) % 12, 0, 11);
                        double luma = (0.299 * r + 0.587 * g + 0.114 * b) / 255.0;
                        double lumaWeight = 1.0 - std::abs(luma - 0.52) * 0.9;
                        double w = (0.25 + sat * sat * 3.5) * std::max(0.2, lumaWeight);
                        buckets[bin].r += r * w;
                        buckets[bin].g += g * w;
                        buckets[bin].b += b * w;
                        buckets[bin].w += w;
                    }
                }
                const HueBucket* best = nullptr;
                for (const auto& bk : buckets) {
                    if (bk.w > 0.0 && (!best || bk.w > best->w)) best = &bk;
                }
                double cr = 169.0, cg = 230.0, cb = 205.0;
                if (best && best->w > 0.0) {
                    cr = best->r / best->w;
                    cg = best->g / best->w;
                    cb = best->b / best->w;
                } else if (fallbackW > 0.0) {
                    cr = fallbackR / fallbackW;
                    cg = fallbackG / fallbackW;
                    cb = fallbackB / fallbackW;
                }
                // 适度提亮暗色主色，保证在深色胶囊上肉眼清晰可辨
                double mx = std::max({cr, cg, cb});
                if (mx > 1.0 && mx < 165.0) {
                    double boost = 165.0 / mx;
                    cr *= boost;
                    cg *= boost;
                    cb *= boost;
                }
                unsigned rr = static_cast<unsigned>(std::clamp(cr, 36.0, 248.0));
                unsigned gg = static_cast<unsigned>(std::clamp(cg, 36.0, 248.0));
                unsigned bb = static_cast<unsigned>(std::clamp(cb, 36.0, 248.0));
                extractedAccent = (rr << 16) | (gg << 8) | bb;
            } else {
                extractedAccent = 0xa9e6cd;
            }
        } else
            cover = loadBitmap(demoCover, 192);
        check(dc->CreateBitmapBrush(cover.Get(), BitmapBrushProperties1(), BrushProperties(),
                                    coverBrush.ReleaseAndGetAddressOf()));
        ComPtr<ID2D1Effect> blur;
        check(dc->CreateEffect(CLSID_D2D1GaussianBlur, &blur));
        blur->SetInput(0, cover.Get());
        const auto size = cover->GetSize();
        check(blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 20.f * size.width / canvasWidth));
        check(blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD));
        ComPtr<ID2D1Image> buffer;
        dc->GetTarget(&buffer);
        dc->SetTarget(backdrop.Get());
        dc->SetDpi(96, 96);
        dc->BeginDraw();
        dc->Clear(ColorF(0x101012));
        const auto pixels = backdrop->GetPixelSize();
        dc->SetTransform(Matrix3x2F::Scale(pixels.width / size.width, pixels.height / size.height));
        dc->DrawImage(blur.Get());
        dc->SetTransform(Matrix3x2F::Identity());
        check(dc->EndDraw());
        dc->SetDpi(96 * scale, 96 * scale);
        dc->SetTarget(buffer.Get());
        crystal->SetInput(0, backdrop.Get());
        ++backdropRevision;
    }

    void seedLabels() {
        label(0, L"晚风经过海岸", L"Noto Sans SC", 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(1, L"Afterglow - DotIsle", L"Google Sans Flex", 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        label(2, L"夜の向こう", L"Noto Sans JP", 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(3, L"Nightfall - DotIsle", L"Google Sans Flex", 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        label(4, L"晚风经过海岸", L"Noto Sans SC", 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(5, L"夜の向こう", L"Noto Sans JP", 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(26, L"译", L"Noto Sans SC", 16, DWRITE_FONT_WEIGHT_SEMI_BOLD, 20);
        for (size_t index = 0; index <= 10; ++index) {
            const wchar_t glyph[]{static_cast<wchar_t>(L'0' + index), 0};
            label(7 + index, glyph, L"Consolas", 12, DWRITE_FONT_WEIGHT_NORMAL);
            check(labels[7 + index]->SetMaxWidth(8));
            check(labels[7 + index]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
        }
    }

    void invalidateLocaleCacheIfNeeded() {
        const uint64_t gen = i18n::localeGeneration();
        if (cachedLocaleGen == gen) return;
        cachedLocaleGen = gen;
        cachedIsEnglish = i18n::isEnglish();
        std::string loc = i18n::currentLocale();
        if (cachedLocale == loc) return;
        cachedLocale = std::move(loc);
        cachedLocaleW = i18n::currentLocaleW();
        uiFmtCache.clear();
        stripLayoutCache.clear();
        for (auto& c : cached)
            c.clear();
        for (size_t i = 0; i < labels.size(); ++i) {
            if (i >= 7 && i <= 17) continue;
            labels[i].Reset();
        }
        primary.clear();
        lastTitle.clear();
        lastArtist.clear();
        lastTranslation.clear();
        liveLabels = false;
        cachedPanel.reset();
        seedLabels();
    }

    void label(size_t index, std::wstring_view rawText, const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight,
               float width = 230, bool tabularFigures = false) {
        std::wstring translated = i18n::trText(rawText);
        std::wstring_view text = translated;
        const wchar_t* resolvedFamily = (translated != rawText) ? familyOf(text) : family;
        ComPtr<IDWriteTextFormat> format;
        check(write->CreateTextFormat(
            resolvedFamily, std::wstring_view(resolvedFamily) == L"Consolas" ? nullptr : collection.Get(), weight,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, i18n::dwriteLocale(), &format));
        check(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
        if (index <= 6 || index >= 18) {
            ComPtr<IDWriteInlineObject> ellipsis;
            check(write->CreateEllipsisTrimmingSign(format.Get(), &ellipsis));
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            check(format->SetTrimming(&trim, ellipsis.Get()));
        }
        text = text.substr(0, text.find_first_of(L"\r\n"));
        check(write->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format.Get(), width,
                                      size > 22 ? 52.f : 30.f, labels[index].ReleaseAndGetAddressOf()));
        if (tabularFigures && !text.empty()) {
            if (!tabularTypo && SUCCEEDED(write->CreateTypography(&tabularTypo))) {
                DWRITE_FONT_FEATURE feat{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
                tabularTypo->AddFontFeature(feat);
            }
            if (tabularTypo) {
                (void)labels[index]->SetTypography(tabularTypo.Get(),
                                                   DWRITE_TEXT_RANGE{0, static_cast<UINT32>(text.size())});
            }
        }
        ComPtr<IDWriteTextLayout1> layout;
        check(labels[index].As(&layout));
        check(layout->SetCharacterSpacing(0, size <= 14 ? size * 0.008f : 0, 0, {0, UINT32_MAX}));
    }

    static const wchar_t* familyOf(std::wstring_view value) {
        for (auto point : value)
            if (point >= 0x3040 && point <= 0x30ff) return L"Noto Sans JP";
        for (auto point : value)
            if (point >= 0x2e80) return L"Noto Sans SC";
        return L"Google Sans Flex";
    }

    float measure(unsigned index) {
        DWRITE_TEXT_METRICS metrics{};
        check(labels[index]->GetMetrics(&metrics));
        return metrics.width;
    }

    float measureSingleLineWidthDip(std::wstring_view text, float fontSize = 11.5f) const {
        if (text.empty() || !write) return 0.f;
        const wchar_t* fam = familyOf(text);
        ComPtr<IDWriteTextFormat> fmt;
        if (FAILED(write->CreateTextFormat(fam, collection.Get(), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, fontSize, i18n::dwriteLocale(), &fmt))) {
            return 0.f;
        }
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        ComPtr<IDWriteTextLayout> tl;
        if (FAILED(
                write->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt.Get(), 4096.f, 30.f, &tl))) {
            return 0.f;
        }
        DWRITE_TEXT_METRICS tm{};
        if (FAILED(tl->GetMetrics(&tm))) return 0.f;
        return tm.widthIncludingTrailingWhitespace;
    }

    void updateText(const Frame& frame) {
        const auto& live = *frame.live;
        std::wstring_view line = live.line.empty() ? live.title : live.line;
        std::wstring fallbackLine;
        if (line.empty()) {
            fallbackLine = live.failed  ? i18n::tr("island.media.unavailable", L"音乐模块不可用")
                           : live.ready ? i18n::tr("island.media.idle", L"暂无播放")
                                        : i18n::tr("island.media.connecting", L"正在连接音乐模块");
            line = fallbackLine;
        }
        auto& card = *frame.activity;
        const auto subtitle =
            card.mini ? std::wstring_view{} : live.secondaryLyric(card.compactTranslation, card.chineseTwoLine);
        const float size = subtitle.empty() ? card.fontSize : std::min(card.fontSize, 16.f);
        const float smaller = std::clamp(size * 0.78f, 10.f, 12.f);
        if (primary != line || compactFont != size || subtitle != cached[6] || smaller != secondFont) {
            // 仅在真正切换歌词行时记录上一句用于平滑垂直滚动过渡（字号微调不触发）
            if (!primary.empty() && primary != line && card.animation && !card.persistent.reducedMotion) {
                prevCompactLine = labels[4];
                prevCompactSub = labels[6];
                prevExpandedLine = labels[0];
                lyricSwapAt = std::chrono::steady_clock::now();
                lyricSwapping = true;
            }
            primary = line;
            compactFont = size;
            secondFont = smaller;
            label(0, line, familyOf(line), 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 262);
            label(4, line, familyOf(line), compactFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1024);
            measuredLine = measure(4);
            cached[6] = subtitle;
            if (!subtitle.empty()) {
                label(6, subtitle, familyOf(subtitle), secondFont, DWRITE_FONT_WEIGHT_NORMAL, 1024);
                measuredLine = std::max(measuredLine, measure(6));
            } else
                labels[6].Reset();
        }
        const bool showLyrics = !live.line.empty();
        const auto translation = live.secondaryLyric(card.translation, card.chineseTwoLine);
        if (!liveLabels || lastTitle != live.title || lastArtist != live.artist || hasLyrics != showLyrics ||
            lastTranslation != translation) {
            liveLabels = true;
            lastTitle = live.title;
            lastArtist = live.artist;
            hasLyrics = showLyrics;
            lastTranslation = translation;
            std::wstring secondary = hasLyrics ? live.title : L"";
            if (!live.artist.empty()) {
                if (!secondary.empty()) secondary += L" - ";
                secondary += live.artist;
            }
            if (!translation.empty()) secondary = translation;
            if (secondary.empty()) secondary = L"DotIsle";
            label(1, secondary, familyOf(secondary), 13.5f, DWRITE_FONT_WEIGHT_NORMAL, 262);
        }
    }

    void prepareMini(const Frame& frame) {
        auto& card = *frame.activity;
        float size = std::clamp(card.fontSize * 0.8f, 9.f, 11.f);
        if (labels[25] && miniFont == size && card.card == Card::music && frame.live && cached[25] == primary) return;
        auto text = frame.live ? primary : frame.alternate ? L"夜の向こう" : L"晚风经过海岸";
        if (card.card != Card::music) {
            text = card.value;
            if (card.card == Card::extension && card.displayProgress >= 0 && !card.displayIndeterminate)
                text = formatQuotaPct(card.displayProgress * 100);
            if (!card.title.empty() && card.title != text) text += (text.empty() ? L"" : L"   ") + card.title;
        }
        if (labels[25] && miniFont == size && cached[25] == text) return;
        miniFont = size;
        label(25, text, familyOf(text), size, DWRITE_FONT_WEIGHT_SEMI_BOLD, 1024);
        measuredMini = measure(25);
        check(labels[25]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
        check(labels[25]->SetMaxHeight(14));
        check(labels[25]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
        cached[25] = std::move(text);
    }

    float compactWidth(const Frame& frame) {
        invalidateLocaleCacheIfNeeded();
        const auto& card = *frame.activity;
        float limit = frame.dual ? 376.f : 476.f;
        float baseWidth = std::min(limit, std::clamp(card.compactWidth, 140.f, 480.f));
        float maxWidth = std::min(limit, std::clamp(card.maxCompact, 140.f, 480.f));
        float nominal = frame.dual ? std::max(288.f, baseWidth) : baseWidth;
        if (card.card != Card::music) return nominal;
        if (!card.autoCompact) return baseWidth;
        if (!frame.live || frame.live->key.empty()) return std::clamp(nominal, 140.f, maxWidth);
        updateText(frame);
        if (card.mini) prepareMini(frame);
        // 自适应宽度完全跟随当前歌词实际长度双向伸缩（短歌词可自由缩窄至 140px，长歌词上限为 maxWidth）
        float extent = card.mini ? measuredMini + 48.f : measuredLine + 96.f;
        return std::clamp(std::ceil(extent * scale) / scale, 140.f, maxWidth);
    }

    void capture(const Frame& frame, unsigned& captured) {
        unsigned tier = frame.height == 42    ? (frame.dual ? 1 : 0)
                        : frame.height == 92  ? 2
                        : frame.height == 168 ? 3
                                              : 4;
        if (tier == 4 || (captured & (1u << tier))) return;
        if (frame.width != (tier == 0 ? 250.f : tier == 1 ? 288.f : 404.f)) return;
        captured |= 1u << tier;
        ComPtr<ID2D1Image> targetImage;
        dc->GetTarget(&targetImage);
        ComPtr<ID2D1Bitmap1> buffer;
        check(targetImage.As(&buffer));
        ComPtr<ID2D1Bitmap1> source;
        auto properties = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                            PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        check(dc->CreateBitmap(buffer->GetPixelSize(), nullptr, 0, properties, &source));
        check(source->CopyFromBitmap(nullptr, buffer.Get(), nullptr));
        ComPtr<IWICImagingFactory2> wic;
        check(CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
        ComPtr<IWICStream> stream;
        check(wic->CreateStream(&stream));
        auto output = captureDir / (L"tier" + std::to_wstring(tier) + L".png");
        check(stream->InitializeFromFilename(output.c_str(), GENERIC_WRITE));
        encode(wic.Get(), stream.Get(), source.Get());
    }

    void encode(IWICImagingFactory2* wic, IStream* stream, ID2D1Bitmap1* source) {
        ComPtr<IWICBitmapEncoder> encoder;
        check(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
        check(encoder->Initialize(stream, WICBitmapEncoderNoCache));
        ComPtr<IWICBitmapFrameEncode> dest;
        check(encoder->CreateNewFrame(&dest, nullptr));
        check(dest->Initialize(nullptr));
        ComPtr<ID2D1Device> device;
        dc->GetDevice(&device);
        ComPtr<IWICImageEncoder> image;
        check(wic->CreateImageEncoder(device.Get(), &image));
        check(image->WriteFrame(source, dest.Get(), nullptr));
        check(dest->Commit());
        check(encoder->Commit());
    }

    std::wstring preview(const Frame& frame, const std::optional<ProgressPreview>& options) {
        ComPtr<ID2D1Bitmap1> bitmap;
        auto format = PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format, 96 * scale, 96 * scale);
        auto size = options ? SizeU((options->width * 3 + 1) / 2, 42) : backdrop->GetPixelSize();
        if (options) {
            props.dpiX = props.dpiY = 144;
            progress.prepare(dc.Get(), options->style, options->ink);
        }
        check(dc->CreateBitmap(size, nullptr, 0, props, &bitmap));
        ComPtr<ID2D1Image> original;
        dc->GetTarget(&original);
        dc->SetTarget(bitmap.Get());
        try {
            if (options) {
                dc->SetDpi(144, 144);
                dc->BeginDraw();
                dc->Clear(ColorF(0, 0.f));
                progress.draw(dc.Get(), options->style, 8, 14, options->width - 16.f, 0.38f, 1, 0,
                              options->animate ? 16.f : 0.f, options->animate, &*options);
                check(dc->EndDraw());
                dc->SetDpi(96 * scale, 96 * scale);
            } else {
                render(frame);
                {
                    ComPtr<ID2D1Bitmap1> shifted;
                    const float width = frame.layoutPreview ? frame.width + 2 * layoutPadding : previewWidth;
                    const float height = frame.layoutPreview ? frame.height + 2 * layoutPadding : canvasHeight;
                    const float dy =
                        frame.layoutPreview ? layoutPadding - frame.posY : std::round(frame.previewGap * scale) / scale;
                    size = SizeU(static_cast<UINT>(std::ceil(width * scale)),
                                 static_cast<UINT>(std::ceil(height * scale)));
                    check(dc->CreateBitmap(size, nullptr, 0, props, &shifted));
                    dc->SetTarget(shifted.Get());
                    dc->BeginDraw();
                    dc->Clear(ColorF(0, 0.f));
                    dc->DrawImage(bitmap.Get(), Point2F((width - canvasWidth) * 0.5f, dy));
                    check(dc->EndDraw());
                    bitmap = std::move(shifted);
                }
            }
        } catch (...) {
            dc->SetDpi(96 * scale, 96 * scale);
            dc->SetTarget(original.Get());
            throw;
        }
        dc->SetTarget(original.Get());
        ComPtr<ID2D1Bitmap1> pixels;
        props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, bitmap->GetPixelFormat(), 96, 96);
        check(dc->CreateBitmap(bitmap->GetPixelSize(), nullptr, 0, props, &pixels));
        check(pixels->CopyFromBitmap(nullptr, bitmap.Get(), nullptr));
        ComPtr<IWICImagingFactory2> wic;
        check(CoCreateInstance(CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
        ComPtr<IStream> stream;
        check(CreateStreamOnHGlobal(nullptr, TRUE, &stream));
        encode(wic.Get(), stream.Get(), pixels.Get());
        STATSTG info{};
        check(stream->Stat(&info, STATFLAG_NONAME));
        if (info.cbSize.QuadPart > 4 * 1024 * 1024) throw E_FAIL;
        auto length = info.cbSize.LowPart;
        std::vector<BYTE> bytes(length);
        check(stream->Seek({}, STREAM_SEEK_SET, nullptr));
        ULONG read{};
        check(stream->Read(bytes.data(), length, &read));
        if (read != length) throw E_FAIL;
        DWORD count{};
        constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
        if (!CryptBinaryToStringW(bytes.data(), length, flags, nullptr, &count))
            throw HRESULT_FROM_WIN32(GetLastError());
        std::wstring result(count, L'\0');
        if (!CryptBinaryToStringW(bytes.data(), length, flags, result.data(), &count))
            throw HRESULT_FROM_WIN32(GetLastError());
        result.resize(count);
        return result;
    }

    void controls(const Frame& frame, float opacity, const Matrix3x2F& origin, const PanelGeometry* panel = nullptr) {
        MusicLayout layout(frame.width, scale);
        auto isNetease = [](std::wstring_view src) {
            std::wstring s(src);
            std::ranges::transform(s, s.begin(), towlower);
            return s.contains(L"netease") || s.contains(L"cloudmusic");
        };
        auto draw = [&](const Button& button, float row, float ratio) {
            if (button.control == Control::translation && !frame.activity->translationButton) return;
            bool disabled =
                frame.live && button.control != Control::settings && button.control != Control::translation &&
                ((button.control == Control::like && !isNetease(frame.live->source)) || frame.live->key.empty());
            bool pressed = frame.pressed == button.control, hot = frame.hover == button.control;
            float factor = (pressed ? 0.89f : 1.f) * ratio;
            dc->SetTransform(Matrix3x2F::Scale(factor, factor) * Matrix3x2F::Translation(button.center, row) * origin);
            if (!disabled && transport.draw(button, frame.playing, hot, pressed, opacity, ink.Get())) return;
            bool play = button.control == Control::play;
            if (play || hot || pressed) {
                float alpha = play ? (pressed ? 0.30f : hot ? 0.24f : 0.16f) : (pressed ? 0.16f : 0.10f);
                ink->SetOpacity(alpha * opacity);
                dc->FillEllipse(Ellipse(Point2F(), button.size / 2, button.size / 2), ink.Get());
            }
            ink->SetOpacity(disabled ? opacity * 0.32f : opacity);
            switch (button.control) {
            case Control::settings:
                for (int index = -1; index <= 1; ++index)
                    dc->FillEllipse(Ellipse(Point2F(index * 7.f, 0), 2, 2), ink.Get());
                break;
            case Control::translation:
                ink->SetOpacity(opacity * (frame.activity->translation ? 1.f : 0.45f));
                dc->DrawTextLayout(Point2F(-8, -11), labels[26].Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                break;
            case Control::like:
                ink->SetColor(ColorF(frame.liked ? 0xff3b5c : 0xffffff));
                if (frame.liked)
                    dc->FillGeometry(heart.Get(), ink.Get());
                else
                    dc->DrawGeometry(heart.Get(), ink.Get(), 1.8f);
                ink->SetColor(ColorF(ColorF::White));
                break;
            case Control::audio:
                dc->FillGeometry(speaker.Get(), ink.Get());
                if (frame.muted) {
                    dc->DrawLine(Point2F(4, -3), Point2F(10, 3), ink.Get(), 2);
                    dc->DrawLine(Point2F(4, 3), Point2F(10, -3), ink.Get(), 2);
                } else {
                    dc->PushAxisAlignedClip(RectF(3, -9, 12, 9), D2D1_ANTIALIAS_MODE_ALIASED);
                    for (float edge : {5.f, 9.f})
                        dc->DrawEllipse(Ellipse(Point2F(), edge, edge), ink.Get(), 1.8f);
                    dc->PopAxisAlignedClip();
                }
                break;
            case Control::play:
                if (frame.playing) {
                    for (float offset : {-7.f, 2.f})
                        dc->FillRoundedRectangle(RoundedRect(RectF(offset, -10, offset + 5, 10), 2, 2), ink.Get());
                } else {
                    dc->SetTransform(Matrix3x2F::Scale(1.54f * factor, 1.45f * factor) *
                                     Matrix3x2F::Translation(button.center + 1, row) * origin);
                    dc->FillGeometry(triangle.Get(), ink.Get());
                }
                break;
            case Control::previous:
            case Control::next: {
                float direction = button.control == Control::previous ? -1.f : 1.f;
                dc->SetTransform(Matrix3x2F::Scale(direction * factor, 1.2f * factor) *
                                 Matrix3x2F::Translation(button.center, row) * origin);
                dc->FillGeometry(triangle.Get(), ink.Get());
                dc->FillRoundedRectangle(RoundedRect(RectF(6, -7, 9, 7), 1.5f, 1.5f), ink.Get());
                break;
            }
            default:
                break;
            }
        };
        if (panel) {
            for (auto [id, control] : panelButtons) {
                const auto& box = panel->boxes[id];
                if (!box.width) continue;
                float size = control == Control::play ? 52.f : 38.f;
                draw({control, box.left + box.width / 2, size}, box.top + box.height / 2,
                     std::min(box.width, box.height) / size);
            }
        } else {
            for (const auto& button : layout.buttons)
                draw(button, layout.row, 1);
        }
        dc->SetTransform(origin);
    }

    void preparePanel(const Frame& frame) {
        const auto& panel = *frame.activity->panel;
        const auto& live = frame.live;
        bool changed = cachedPanel != panel;
        auto prepare = [&](unsigned id, std::wstring_view content, float size) {
            auto box = panel.boxes[id];
            auto index = 27 + id;
            if (!box.width || (!changed && labels[index] && cached[index] == content)) return;
            auto weight = id == 1 || id == 3 ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
            label(index, content, (id == 7 || id == 8) ? L"Consolas" : familyOf(content),
                  std::min(size, box.height * 0.79f), weight, box.width);
            auto alignment = id == 7 ? 0u : id == 8 ? 2u : panel.alignment;
            check(labels[index]->SetTextAlignment(alignment == 0   ? DWRITE_TEXT_ALIGNMENT_LEADING
                                                  : alignment == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER
                                                                   : DWRITE_TEXT_ALIGNMENT_TRAILING));
            check(labels[index]->SetMaxHeight(box.height));
            check(labels[index]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
            cached[index] = content;
        };
        std::wstring_view title = live ? std::wstring_view(live->title) : frame.alternate ? L"Nightfall" : L"Afterglow";
        std::wstring_view artist = live ? std::wstring_view(live->artist) : L"DotIsle";
        std::wstring_view line = live ? std::wstring_view(primary) : frame.alternate ? L"夜の向こう" : L"晚风经过海岸";
        auto secondary = artist;
        if (live && !live->nextLine.empty()) secondary = live->nextLine;
        if (live && frame.activity->translation && !live->translation.empty()) secondary = live->translation;
        prepare(1, title, 18);
        prepare(2, artist, 13);
        prepare(3, line, frame.activity->fontSize + 3.5f);
        prepare(4, secondary, 13.5f);
        prepare(5, frame.playing ? L"播放中" : L"已暂停", 12);
        auto timestamp = [&](unsigned id, int seconds) {
            std::wstring buffer;
            if (seconds < 0)
                buffer = L"--:--";
            else if (seconds >= 3600)
                buffer = std::format(L"{}:{:02}:{:02}", seconds / 3600, seconds / 60 % 60, seconds % 60);
            else
                buffer = std::format(L"{:02}:{:02}", seconds / 60, seconds % 60);
            prepare(id, buffer, 12);
        };
        const bool hasDur = frame.duration > 0.0;
        timestamp(7, hasDur ? static_cast<int>(live && frame.pressed != Control::seek ? live->position
                                                                                      : frame.progress * frame.duration)
                            : -1);
        timestamp(8, hasDur ? static_cast<int>(frame.duration) : -1);
        if (changed) cachedPanel = panel;
    }

    ComPtr<ID2D1Bitmap1> bitmapFromHBitmap(HBITMAP hbmp) {
        if (!hbmp) return {};
        ComPtr<ID2D1Bitmap1> out;
        try {
            ComPtr<IWICImagingFactory> wic;
            if (SUCCEEDED(
                    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
                ComPtr<IWICBitmap> wicBmp;
                ComPtr<IWICFormatConverter> conv;
                if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, &wicBmp)) &&
                    SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
                    SUCCEEDED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                               nullptr, 0, WICBitmapPaletteTypeCustom))) {
                    auto props = BitmapProperties1(
                        D2D1_BITMAP_OPTIONS_NONE,
                        PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
                    dc->CreateBitmapFromWicBitmap(conv.Get(), &props, &out);
                }
            }
        } catch (...) {}
        return out;
    }

    ComPtr<ID2D1Bitmap1> loadIconFromParsingName(const std::wstring& parseName) {
        ComPtr<IShellItemImageFactory> iconFactory;
        if (FAILED(SHCreateItemFromParsingName(parseName.c_str(), nullptr, IID_PPV_ARGS(&iconFactory)))) return {};
        HBITMAP rawBmp{};
        SIZE sz{96, 96};
        if (FAILED(iconFactory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &rawBmp)) || !rawBmp) return {};
        UniqueGdiObj<HBITMAP> hbmp(rawBmp);
        return bitmapFromHBitmap(hbmp.get());
    }

    ComPtr<ID2D1Bitmap1> loadIconFromExePath(const std::wstring& exePath) {
        std::error_code ec;
        if (exePath.empty() || !fs::is_regular_file(exePath, ec) || ec) return {};
        if (auto bmp = loadIconFromParsingName(exePath)) return bmp;
        HICON rawIcon{};
        if (ExtractIconExW(exePath.c_str(), 0, &rawIcon, nullptr, 1) > 0 && rawIcon) {
            UniqueIcon hIcon(rawIcon);
            ComPtr<ID2D1Bitmap1> out;
            try {
                ComPtr<IWICImagingFactory> wic;
                if (SUCCEEDED(
                        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
                    ComPtr<IWICBitmap> wicBmp;
                    ComPtr<IWICFormatConverter> conv;
                    if (SUCCEEDED(wic->CreateBitmapFromHICON(hIcon.get(), &wicBmp)) &&
                        SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
                        SUCCEEDED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                                   nullptr, 0, WICBitmapPaletteTypeCustom))) {
                        auto props = BitmapProperties1(
                            D2D1_BITMAP_OPTIONS_NONE,
                            PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
                        dc->CreateBitmapFromWicBitmap(conv.Get(), &props, &out);
                    }
                }
            } catch (...) {}
            return out;
        }
        return {};
    }

    static std::wstring findRunningExeForAppId(const std::wstring& appId) {
        auto toLower = [](std::wstring s) {
            std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            return s;
        };
        std::wstring low = toLower(appId);
        // 去掉 UWP AUMID 后缀（如 Foo!App）或路径前缀，提取候选进程名/关键字
        if (auto bang = low.find(L'!'); bang != std::wstring::npos) low = low.substr(0, bang);
        std::wstring file = toLower(fs::path(low).filename().wstring());
        std::wstring stem = toLower(fs::path(low).stem().wstring());
        std::vector<std::wstring> needles;
        if (!file.empty()) needles.push_back(file);
        if (!stem.empty() && stem != file) needles.push_back(stem);
        if (low.contains(L"netease") || low.contains(L"cloudmusic")) {
            needles.push_back(L"cloudmusic.exe");
        }
        if (low.contains(L"qqmusic")) needles.push_back(L"qqmusic.exe");
        if (low.contains(L"kugou")) needles.push_back(L"kugou.exe");
        if (low.contains(L"kuwo")) needles.push_back(L"kwmusic.exe");
        if (low.contains(L"spotify")) needles.push_back(L"spotify.exe");

        UniqueHandle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
        if (!snap) return {};
        std::wstring matchedPath;
        PROCESSENTRY32W pe{sizeof(pe)};
        if (Process32FirstW(snap.get(), &pe)) {
            do {
                std::wstring procFile = toLower(pe.szExeFile);
                std::wstring procStem = toLower(fs::path(procFile).stem().wstring());
                bool hit = false;
                for (const auto& n : needles) {
                    if (n.empty()) continue;
                    if (procFile == n || procStem == n || (n.size() >= 4 && procStem.contains(n))) {
                        hit = true;
                        break;
                    }
                }
                if (!hit) continue;
                UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID));
                if (!proc) continue;
                wchar_t buf[MAX_PATH * 2]{};
                DWORD len = ARRAYSIZE(buf);
                if (QueryFullProcessImageNameW(proc.get(), 0, buf, &len) && len > 0) {
                    matchedPath.assign(buf, len);
                }
                if (!matchedPath.empty()) break;
            } while (Process32NextW(snap.get(), &pe));
        }
        return matchedPath;
    }

    ComPtr<ID2D1Bitmap1> loadAppIcon(const std::wstring& appId) {
        if (appId.empty()) {
            auto brand = demoCover.parent_path() / L"LyricIsland-v3.png";
            std::error_code ec;
            if (fs::is_regular_file(brand, ec) && !ec) {
                try {
                    return loadBitmap(brand, 96);
                } catch (...) {}
            }
            return {};
        }
        // 1. 优先通过 shell:AppsFolder\<AUMID> 提取 UWP / MSIX / 已注册应用的高清图标
        if (auto bmp = loadIconFromParsingName(L"shell:AppsFolder\\" + appId)) return bmp;
        // 2. 若 appId 本身是本地可执行文件路径，直接提取图标
        if (appId.contains(L'\\') || appId.contains(L'/')) {
            if (auto bmp = loadIconFromExePath(appId)) return bmp;
        }
        // 3. 桌面版 Win32 应用（如网易云 cloudmusic.exe、QQ 音乐等）：匹配当前运行进程的可执行文件路径提取图标
        if (auto exePath = findRunningExeForAppId(appId); !exePath.empty()) {
            if (auto bmp = loadIconFromExePath(exePath)) return bmp;
        }
        return {};
    }

    void prepareActivity(const Frame& frame) {
        const auto& card = *frame.activity;
        if (card.card == Card::notice && card.device == DeviceKind::none && !frame.bottom) {
            std::wstring key = card.id.empty() ? L"__brand__" : card.id;
            if (displayedNoticeId != key) {
                displayedNoticeId = key;
                noticeIcon = loadAppIcon(card.id);
            }
        } else if (!displayedNoticeId.empty()) {
            displayedNoticeId.clear();
            noticeIcon.Reset();
        }
        if (displayedDevice != card.device) {
            deviceIcon.Reset();
            displayedDevice = card.device;
            if (card.device != DeviceKind::none) {
                constexpr const wchar_t* names[]{L"",         L"headphones", L"speaker",    L"gamepad",  L"mouse",
                                                 L"keyboard", L"phone",      L"hard-drive", L"usb-drive"};
                auto path = demoCover.parent_path() / L"DeviceIcons" /
                            (std::wstring(names[static_cast<unsigned>(card.device)]) + L"-128.png");
                std::error_code ec;
                if (fs::is_regular_file(path, ec) && !ec) {
                    try {
                        deviceIcon = loadBitmap(path, 128);
                    } catch (...) {}
                }
            }
        }
    }

    void paintNotice(const Frame& frame) {
        const auto& card = *frame.activity;
        const bool device = card.device != DeviceKind::none;
        const bool system =
            frame.bottom || (!device && (card.detail == L"系统状态" || card.detail == L"System Status" ||
                                         card.detail == i18n::tr("island.card.notice.systemStatus", L"System Status")));
        const bool otp = !device && !system && card.value.size() >= 4 && card.value.size() <= 8 &&
                         std::ranges::all_of(card.value, [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; });
        const float w = frame.bottom ? 240.f : device ? 276.f : system ? 220.f : 404.f;
        const float h = device ? 48.f : system ? 44.f : 92.f;
        const float fit = std::min({1.f, frame.width / w, frame.height / h});
        if (fit < 0.25f) return;
        Matrix3x2F origin{};
        dc->GetTransform(&origin);
        dc->SetTransform(Matrix3x2F::Scale(fit, fit) *
                         Matrix3x2F::Translation((frame.width - w * fit) / 2, (frame.height - h * fit) / 2) * origin);
        paintNoticeBody(frame, w, h, device, system, otp);
        dc->SetTransform(origin);
    }

    void paintNoticeBody(const Frame& frame, float w, float h, bool device, bool system, bool otp) {
        const auto& card = *frame.activity;
        const float cy = h / 2;
        if (device || system) {
            const unsigned tone = card.running ? pal.accentMint : pal.accentMuted;
            if (device && deviceIcon) {
                dc->DrawBitmap(deviceIcon.Get(), RectF(11, cy - 14, 39, cy + 14), 1.f,
                               D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            } else {
                const bool caps = card.title.contains(L"大写") || card.title.contains(L"Caps");
                const bool num = card.title.contains(L"数字") || card.title.contains(L"Num");
                drawQuotaArc(22, cy, 10, 2, card.running ? 100.f : 0.f, tone, 1.f);
                drawCachedText(44,
                               caps           ? L"A"
                               : num          ? L"1"
                               : card.running ? L"✓"
                                              : L"–",
                               13, DWRITE_FONT_WEIGHT_BOLD, 12, 0, 20, h, DWRITE_TEXT_ALIGNMENT_CENTER, tone, 1.f);
            }
            const float tx = device ? 48.f : 41.f;
            const float trailing = card.value.empty() ? 0.f : 70.f;
            const bool twoLines = device && !card.detail.empty() && card.detail != card.value;
            drawCachedText(19, card.title, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD, tx, twoLines ? 4.f : 0.f,
                           w - tx - trailing - 14, twoLines ? 21.f : h, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f);
            if (twoLines)
                drawCachedText(20, card.detail, 11, DWRITE_FONT_WEIGHT_MEDIUM, tx, 24, w - tx - trailing - 14, 19,
                               DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentMuted, 1.f);
            drawCachedText(21, card.value, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 84, 0, 68, h,
                           DWRITE_TEXT_ALIGNMENT_TRAILING, tone, 1.f);
            return;
        }
        if (otp) {
            drawCachedText(19, card.title, 13, DWRITE_FONT_WEIGHT_MEDIUM, 22, 13, w - 134, 23,
                           DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentMuted, 1.f);
            drawCachedText(22, card.value, 30, DWRITE_FONT_WEIGHT_SEMI_BOLD, 20, 35, w - 132, 40,
                           DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f, true);
            Matrix3x2F origin{};
            dc->GetTransform(&origin);
            drawPillButton({w - 102, cy - 19, 84, 38}, true, frame.hover == Control::surface,
                           frame.pressed == Control::surface,
                           i18n::tr("island.card.notice.btn.copy", i18n::isEnglish() ? L"Copy" : L"复制"), 45, 1.f,
                           origin, 14, pal.accentSky);
            return;
        }
        const float tileX = 17, tileSize = 42, tileY = cy - tileSize / 2;
        if (noticeIcon) {
            ComPtr<ID2D1BitmapBrush1> iconBrush;
            if (SUCCEEDED(dc->CreateBitmapBrush(noticeIcon.Get(), &iconBrush))) {
                auto sz = noticeIcon->GetSize();
                iconBrush->SetTransform(
                    Matrix3x2F::Scale(tileSize / std::max(1.f, sz.width), tileSize / std::max(1.f, sz.height)) *
                    Matrix3x2F::Translation(tileX, tileY));
                dc->FillRoundedRectangle(
                    RoundedRect(RectF(tileX, tileY, tileX + tileSize, tileY + tileSize), 14.f, 14.f), iconBrush.Get());
            }
        } else {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(0.16f);
            dc->FillRoundedRectangle(RoundedRect(RectF(tileX, tileY, tileX + tileSize, tileY + tileSize), 14.f, 14.f),
                                     ink.Get());
            std::wstring glyph = card.title.empty() ? L"•" : card.title.substr(0, 1);
            drawCachedText(44, glyph, 20.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tileX, tileY, tileSize, tileSize,
                           DWRITE_TEXT_ALIGNMENT_CENTER, 0xffffffu, 0.96f);
        }
        Matrix3x2F origin{};
        dc->GetTransform(&origin);
        const bool overClose = frame.hasCursor && frame.cursorX >= (canvasWidth + frame.width) / 2 - 54;
        drawCloseButton({w - 49, cy - 15, 30, 30}, overClose, frame.pressed == Control::surface && overClose, 1.f,
                        origin, 0);
        const float tx = tileX + tileSize + 13;
        const float body = w - tx - 62;
        const float timeW = card.value.empty() ? 0.f : 72.f;
        const float ty = card.detail.empty() ? cy - 12 : cy - 24;
        drawCachedText(19, card.title, 16, DWRITE_FONT_WEIGHT_SEMI_BOLD, tx, ty, body - timeW, 24,
                       DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f);
        drawCachedText(21, card.value, 12, DWRITE_FONT_WEIGHT_MEDIUM, tx + body - timeW, ty, timeW, 24,
                       DWRITE_TEXT_ALIGNMENT_TRAILING, pal.accentMuted, 1.f);
        drawCachedText(20, card.detail, 14, DWRITE_FONT_WEIGHT_NORMAL, tx, cy + 1, body, 24,
                       DWRITE_TEXT_ALIGNMENT_LEADING, 0xd1d1d6u, 1.f);
    }

    void drawCachedText(unsigned slot, std::wstring_view content, float size, DWRITE_FONT_WEIGHT weight, float x,
                        float y, float w, float h, DWRITE_TEXT_ALIGNMENT align, unsigned rgb, float alpha,
                        bool monoDigits = false) {
        if (content.empty() || alpha <= 0.01f) return;
        invalidateLocaleCacheIfNeeded();
        const bool useTabular = monoDigits || content.find_first_not_of(L"0123456789:.-/% ") == std::wstring_view::npos;
        std::wstring key = std::wstring(content) + L"|" + std::to_wstring(static_cast<int>(size * 10)) + L"|" +
                           std::to_wstring(static_cast<int>(w)) + L"|" + std::to_wstring(static_cast<int>(align)) +
                           L"|" + std::to_wstring(static_cast<int>(h * 10)) + L"|" + std::to_wstring(weight) +
                           (useTabular ? L"t|" : L"|") + (monoDigits ? L"m|" : L"|") + cachedLocaleW;
        if (!labels[slot] || cached[slot] != key) {
            cached[slot] = key;
            const wchar_t* fam = useTabular ? L"Google Sans Flex" : familyOf(content);
            label(slot, content, fam, size, weight, std::max(8.f, w), useTabular);
            check(labels[slot]->SetTextAlignment(align));
            check(labels[slot]->SetMaxHeight(std::max(10.f, h)));
            check(labels[slot]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
        }
        ink->SetColor(ColorF(rgb));
        ink->SetOpacity(alpha);
        dc->DrawTextLayout(Point2F(x, y), labels[slot].Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        ink->SetColor(ColorF(pal.textPrimary));
    }

    static constexpr uint64_t rowButtonSpringKey(uint64_t cardTag, int visibleRow, uint64_t actionSlot) noexcept {
        return 0x30000ull | ((cardTag & 0xFFull) << 8) |
               ((static_cast<uint64_t>(visibleRow < 0 ? 0 : visibleRow) & 0xFull) << 4) | (actionSlot & 0xFull);
    }

    void drawRowCapsuleButton(const Box& b, unsigned slot, std::wstring_view lbl, unsigned baseRgb, bool isHot,
                              bool isPressed, float opacity, const Matrix3x2F& origin, uint64_t springKey,
                              double pressedScale = island_interaction::ButtonPressSpring::kPillPressedScale,
                              float fontSize = 9.8f, float cornerRadius = -1.f,
                              DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_SEMI_BOLD, unsigned explicitLabelRgb = 0u,
                              bool useExplicitLabelRgb = false, float restFillAlpha = 0.88f, float hotFillAlpha = 1.0f,
                              float pressedFillAlpha = 0.78f) {
        if (b.width <= 0.f || b.height <= 0.f) return;
        const float cx = b.left + b.width * 0.5f;
        const float cy = b.top + b.height * 0.5f;
        const float sc = buttonSprings.sampleButton(springKey, isPressed, pressedScale);
        dc->SetTransform(Matrix3x2F::Scale(sc, sc, Point2F(cx, cy)) * origin);
        const float fillAlpha = isPressed ? pressedFillAlpha : (isHot ? hotFillAlpha : restFillAlpha);
        if (fillAlpha > 0.001f) {
            const float rad = cornerRadius >= 0.f ? cornerRadius : b.height * 0.5f;
            ink->SetColor(ColorF(baseRgb));
            ink->SetOpacity(fillAlpha * opacity);
            dc->FillRoundedRectangle(RoundedRect(RectF(b.left, b.top, b.left + b.width, b.top + b.height), rad, rad),
                                     ink.Get());
        }
        const unsigned labelRgb = useExplicitLabelRgb ? explicitLabelRgb : apple_hig::buttonLabelColor(baseRgb);
        drawCachedText(slot, lbl, fontSize, weight, b.left, b.top, b.width, b.height, DWRITE_TEXT_ALIGNMENT_CENTER,
                       labelRgb, opacity);
        dc->SetTransform(origin);
    }

    void drawRowCloseGlyphButton(const Box& b, bool isHot, bool isPressed, unsigned bgRgb, float hotBgAlpha,
                                 float pressedBgAlpha, float bgRadius, float restGlyphAlpha, float hotGlyphAlpha,
                                 float pressedGlyphAlpha, float arm, float strokeW, float opacity,
                                 const Matrix3x2F& origin, uint64_t springKey) {
        if (b.width <= 0.f || b.height <= 0.f) return;
        const float cx = b.left + b.width * 0.5f;
        const float cy = b.top + b.height * 0.5f;
        const float sc =
            buttonSprings.sampleButton(springKey, isPressed, island_interaction::ButtonPressSpring::kClosePressedScale);
        dc->SetTransform(Matrix3x2F::Scale(sc, sc, Point2F(cx, cy)) * origin);
        if (isPressed || isHot) {
            ink->SetColor(ColorF(bgRgb));
            ink->SetOpacity((isPressed ? pressedBgAlpha : hotBgAlpha) * opacity);
            dc->FillEllipse(Ellipse(Point2F(cx, cy), bgRadius, bgRadius), ink.Get());
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity((isPressed ? pressedGlyphAlpha : (isHot ? hotGlyphAlpha : restGlyphAlpha)) * opacity);
        dc->DrawLine(Point2F(cx - arm, cy - arm), Point2F(cx + arm, cy + arm), ink.Get(), strokeW);
        dc->DrawLine(Point2F(cx + arm, cy - arm), Point2F(cx - arm, cy + arm), ink.Get(), strokeW);
        dc->SetTransform(origin);
    }

    void drawCloseButton(const Box& r, bool hot, bool pressed, float opacity, const Matrix3x2F& origin,
                         uint64_t springKey = 0) {
        float cx = r.left + r.width * 0.5f, cy = r.top + r.height * 0.5f;
        float sc = buttonSprings.sampleButton(island_interaction::ButtonSpringBank::kCloseButtonKeyBase + springKey,
                                              pressed, island_interaction::ButtonPressSpring::kClosePressedScale);
        dc->SetTransform(Matrix3x2F::Scale(sc, sc, Point2F(cx, cy)) * origin);
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity((pressed ? 0.26f : hot ? 0.20f : 0.12f) * opacity);
        dc->FillEllipse(Ellipse(Point2F(cx, cy), r.width * 0.5f, r.height * 0.5f), ink.Get());
        ink->SetOpacity((hot ? 0.96f : 0.72f) * opacity);
        float arm = 3.8f;
        dc->DrawLine(Point2F(cx - arm, cy - arm), Point2F(cx + arm, cy + arm), ink.Get(), 1.5f);
        dc->DrawLine(Point2F(cx + arm, cy - arm), Point2F(cx - arm, cy + arm), ink.Get(), 1.5f);
        dc->SetTransform(origin);
    }

    void drawPillButton(const Box& r, bool isPrimary, bool hot, bool pressed, std::wstring_view text, unsigned slot,
                        float opacity, const Matrix3x2F& origin, float fontSize = 13.f, unsigned tint = 0u) {
        float cx = r.left + r.width * 0.5f, cy = r.top + r.height * 0.5f;
        float sc = buttonSprings.sampleButton(island_interaction::ButtonSpringBank::kPillButtonKeyBase + slot, pressed,
                                              island_interaction::ButtonPressSpring::kPillPressedScale);
        dc->SetTransform(Matrix3x2F::Scale(sc, sc, Point2F(cx, cy)) * origin);
        const auto rr =
            RoundedRect(RectF(r.left, r.top, r.left + r.width, r.top + r.height), r.height * 0.5f, r.height * 0.5f);
        unsigned fillColor = apple_hig::kSecondaryCapsuleBg;
        if (isPrimary) {
            fillColor = pal.highContrast ? pal.primaryBtnBg : (tint ? tint : apple_hig::kSystemBlue);
            ink->SetColor(ColorF(fillColor));
            ink->SetOpacity(pal.highContrast ? 1.f : (pressed ? 0.78f : hot ? 1.0f : 0.94f) * opacity);
        } else {
            fillColor = pal.highContrast ? pal.secondaryBtnBg
                        : pressed        ? apple_hig::kSecondaryCapsulePressedBg
                        : hot            ? apple_hig::kSecondaryCapsuleHoverBg
                                         : apple_hig::kSecondaryCapsuleBg;
            ink->SetColor(ColorF(fillColor));
            ink->SetOpacity(pal.highContrast ? 1.f : opacity);
        }
        dc->FillRoundedRectangle(rr, ink.Get());
        if (pal.highContrast) {
            ink->SetColor(ColorF(pal.surfaceBorder));
            ink->SetOpacity(1.f);
            dc->DrawRoundedRectangle(rr, ink.Get(), 1.5f);
        } else if (!isPrimary) {
            ink->SetColor(ColorF(apple_hig::kInnerStrokeRgb));
            ink->SetOpacity((hot ? 0.14f : 0.10f) * opacity);
            dc->DrawRoundedRectangle(rr, ink.Get(), apple_hig::innerStrokeWidthForScale(scale));
        }
        const unsigned labelColor =
            isPrimary ? (pal.highContrast ? pal.primaryBtnText : apple_hig::buttonLabelColor(fillColor))
                      : (pal.highContrast ? pal.secondaryBtnText : apple_hig::kTextPrimary);
        drawCachedText(slot, text, fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, r.left, r.top, r.width, r.height,
                       DWRITE_TEXT_ALIGNMENT_CENTER, labelColor, pal.highContrast ? 1.f : opacity);
        dc->SetTransform(origin);
    }

    void drawHeadphones(float x, float y, float s, float alpha) {
        ink->SetColor(ColorF(0xd8e0eeu));
        ink->SetOpacity(alpha);
        float cx = x + s * 0.5f, cy = y + s * 0.52f, r = s * 0.38f;
        ComPtr<ID2D1PathGeometry> arc;
        if (SUCCEEDED(factory->CreatePathGeometry(&arc))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(arc->Open(&sink))) {
                sink->BeginFigure(Point2F(cx - r, cy + r * 0.1f), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(ArcSegment(Point2F(cx + r, cy + r * 0.1f), SizeF(r, r), 0.f,
                                        D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                dc->DrawGeometry(arc.Get(), ink.Get(), 1.6f);
            }
        }
        dc->FillRoundedRectangle(RoundedRect(RectF(cx - r - 1.5f, cy, cx - r + 2.2f, cy + s * 0.34f), 1.5f, 1.5f),
                                 ink.Get());
        dc->FillRoundedRectangle(RoundedRect(RectF(cx + r - 2.2f, cy, cx + r + 1.5f, cy + s * 0.34f), 1.5f, 1.5f),
                                 ink.Get());
        ink->SetColor(ColorF(ColorF::White));
    }

    unsigned activityTint(const Activity& card, bool light = false) const noexcept {
        const auto t = light ? accessible::islandTokens(hc, true) : pal;
        switch (card.card) {
        case Card::timer:
            return card.primary == L"restart" ? t.accentMint : t.accentAmber;
        case Card::todo:
            return t.accentSky;
        case Card::quota:
            return t.accentLilac;
        case Card::clipboard:
            return card.clipboardPaused ? t.accentMuted : t.accentSky;
        case Card::shelf:
            return t.accentMint;
        default:
            return t.accentMint;
        }
    }

    static float revealBetween(float value, float low, float high) {
        const float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    static std::wstring timerState(const Activity& card) {
        const bool en = i18n::isEnglish();
        if (card.primary == L"restart") return i18n::tr("island.card.timer.done", en ? L"Done" : L"已完成");
        if (card.primary == L"next") return i18n::tr("island.card.timer.waiting", en ? L"Waiting" : L"等待继续");
        if (!card.running) return i18n::tr("island.card.timer.paused", en ? L"Paused" : L"已暂停");
        return card.timerIndefinite ? i18n::tr("island.card.timer.stopwatch", en ? L"Stopwatch" : L"秒表")
                                    : i18n::tr("island.card.timer.running", en ? L"Running" : L"计时中");
    }

    static std::wstring quotaSummary(const QuotaRow& row) {
        if (row.hourPct < 0 && row.weekPct < 0) return row.detail.empty() ? row.status : row.detail;
        return i18n::trFormat("island.card.quota.summary",
                              {{L"hour", formatQuotaPct(row.hourPct)}, {L"week", formatQuotaPct(row.weekPct)}},
                              i18n::isEnglish() ? L"5h {hour}   Wk {week}" : L"5h {hour}   周 {week}");
    }

    static float activityPercent(const Activity& card) {
        if (card.card == Card::todo && card.todoTotalCount) return 100.f * card.todoDoneCount / card.todoTotalCount;
        if (card.card == Card::extension) return card.displayIndeterminate ? -1.f : card.displayProgress * 100.f;
        if (card.card == Card::quota) {
            return card.quotaRows.empty() ? -1.f : card.quotaRows[card.quotaFocus].percent;
        }
        return card.progress * 100.f;
    }

    void drawQuotaArc(float cx, float cy, float radius, float strokeW, float pct, unsigned tone, float opacity,
                      bool light = false) {
        const auto t = light ? accessible::islandTokens(hc, true) : pal;
        ink->SetColor(ColorF(t.trackUnfilled));
        ink->SetOpacity((t.highContrast ? 1.f : t.trackUnfilledAlpha) * opacity);
        dc->DrawEllipse(Ellipse(Point2F(cx, cy), radius, radius), ink.Get(), strokeW);
        if (pct <= 0.f) return;
        ink->SetColor(ColorF(t.highContrast ? t.trackFilled : tone));
        ink->SetOpacity(t.highContrast ? 1.f : opacity);
        if (pct >= 99.5f) {
            dc->DrawEllipse(Ellipse(Point2F(cx, cy), radius, radius), ink.Get(), strokeW);
            return;
        }
        float sweep = (pct / 100.f) * 2.f * std::numbers::pi_v<float>;
        float startA = -std::numbers::pi_v<float> * 0.5f;
        float endA = startA + sweep;
        ComPtr<ID2D1PathGeometry> geo;
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
            sink->BeginFigure(Point2F(cx + std::cos(startA) * radius, cy + std::sin(startA) * radius),
                              D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(ArcSegment(Point2F(cx + std::cos(endA) * radius, cy + std::sin(endA) * radius),
                                    SizeF(radius, radius), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                    sweep > std::numbers::pi_v<float> ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                dc->DrawGeometry(geo.Get(), ink.Get(), strokeW, ensureRoundCapStroke());
            }
        }
    }

    QuotaLogos quotaLogos;

    void drawQuotaTileGlyph(const QuotaRow& row, float cx, float cy, float r, float opacity, bool light = false) {
        const auto t = light ? accessible::islandTokens(hc, true) : pal;
        float size = 2 * r;
        const float stroke = std::clamp(r * .105f, 1.25f, 2.5f);
        for (auto [pct, color] : {std::pair{row.hourPct, t.quotaHour}, std::pair{row.weekPct, t.quotaWeek}}) {
            if (pct < 0) continue;
            drawQuotaArc(cx, cy, size * .5f, stroke, pct, color, opacity, light);
            size -= 2 * (stroke + std::max(.85f, r * .07f));
        }
        size = std::max(size, 1.2f * r);
        if (!quotaLogos.draw(dc.Get(), row.provider, !light, cx, cy, size, opacity)) {
            drawCachedUiText(L"AI", cx - r, cy - r, 2 * r, 2 * r, std::min(14.f, r), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             t.quotaFallbackText, opacity);
        }
    }

    static std::wstring formatQuotaPct(float v) {
        if (v < 0.f) return L"—";
        return std::format(L"{:.0f}%", v);
    }

    void drawTimer(const Frame& frame, std::wstring_view value, size_t offset, float x, float y, float width,
                   float height, float size, DWRITE_TEXT_ALIGNMENT align, unsigned rgb, float alpha) {
        if (value.empty() || width <= 0 || alpha <= 0) return;
        const auto& card = *frame.activity;
        size = std::min(size, width / (value.size() * .58f));
        const float advance = size * .58f;
        const float spare = width - advance * value.size();
        const float left = x + (align == DWRITE_TEXT_ALIGNMENT_CENTER     ? spare * .5f
                                : align == DWRITE_TEXT_ALIGNMENT_TRAILING ? spare
                                                                          : 0);
        std::wstring_view previous = frame.previousClock;
        previous = previous.size() == card.value.size() && offset <= previous.size()
                       ? previous.substr(offset, value.size())
                       : std::wstring_view{};
        const float inset = std::max(0.f, (height - size * .92f) * .5f);
        dc->PushAxisAlignedClip(RectF(x, y + inset, x + width, y + height - inset), D2D1_ANTIALIAS_MODE_ALIASED);
        surface_layout::clockDigits(value, previous, frame.tickMix, left, advance, size * .78f,
                                    [&](std::wstring_view digit, float dx, float dy, float opacity) {
                                        drawCachedUiText(digit, dx, y + dy, advance, height, size,
                                                         DWRITE_FONT_WEIGHT_SEMI_BOLD, rgb, alpha * opacity,
                                                         DWRITE_TEXT_ALIGNMENT_CENTER, card.timerMonoDigits);
                                    });
        dc->PopAxisAlignedClip();
    }

    void paintCompactActivity(const Frame& frame, float w, float h, float alpha) {
        const auto& card = *frame.activity;
        const float cy = h * 0.5f;
        const unsigned tint = activityTint(card);
        if (card.card == Card::clock && card.residentPage == 1) {
            for (int i = 0; i < 2; ++i) {
                const int pct = i ? card.residentMem : card.residentCpu;
                const float x = w * (i ? 0.75f : 0.25f);
                const bool wide = w >= 210.f;
                const auto memCompact =
                    i18n::tr("island.card.clock.memCompact", i18n::isEnglish() ? L"MEM " : L"内存  ");
                const auto label =
                    std::wstring(wide ? (i ? memCompact : L"CPU  ") : L"") + formatQuotaPct(static_cast<float>(pct));
                const float left = x - (wide ? 45.f : 29.f);
                drawQuotaArc(left + 8, cy, 7, 2, static_cast<float>(pct), i ? pal.accentLilac : pal.accentSky, alpha);
                drawCachedText(40 + i, label, wide ? 13.f : 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, left + 21, 0,
                               wide ? 78.f : 39.f, h, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
            }
            return;
        }
        if (card.card == Card::quota && !card.quotaRows.empty()) {
            const unsigned count = w >= 280 && card.quotaRows.size() > 1 ? 2u : 1u;
            const float lane = w / count;
            for (unsigned i = 0; i < count; ++i) {
                const auto& row = card.quotaRows[i];
                const float x = i * lane;
                drawQuotaTileGlyph(row, x + 22, cy, 12, alpha);
                drawCachedText(63 + 2 * i, row.name, 12, DWRITE_FONT_WEIGHT_SEMI_BOLD, x + 42, cy - 16, lane - 50, 17,
                               DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
                drawCachedText(64 + 2 * i, quotaSummary(row), lane < 165 ? 9.5f : 11.f, DWRITE_FONT_WEIGHT_MEDIUM,
                               x + 42, cy + 1, lane - 50, 15, DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentLilac, alpha,
                               true);
            }
            return;
        }
        if (card.card == Card::inbox) {
            const bool hasUnread = card.unreadNotificationCount > 0;
            const auto slots = apple_hig::computeCompactSlots(w, 60.f, 14.f);
            ink->SetColor(ColorF(hasUnread ? apple_hig::kSystemBlue : 0xb8c2d0u));
            ink->SetOpacity(alpha);
            dc->DrawRoundedRectangle(RoundedRect(RectF(14.f, cy - 6.f, 24.f, cy + 4.f), 4.f, 4.f), ink.Get(), 1.6f);
            dc->DrawLine(Point2F(12.5f, cy + 4.f), Point2F(25.5f, cy + 4.f), ink.Get(), 1.5f);
            dc->FillEllipse(Ellipse(Point2F(19.f, cy + 6.5f), 1.6f, 1.6f), ink.Get());
            const std::wstring inboxFallback =
                i18n::tr("island.card.inbox.title", i18n::isEnglish() ? L"Notifications" : L"通知收件箱");
            std::wstring_view src = card.inboxRows.empty() ? std::wstring_view(inboxFallback)
                                                           : std::wstring_view(card.inboxRows.front().title.empty()
                                                                                   ? card.inboxRows.front().appName
                                                                                   : card.inboxRows.front().title);
            const float leadW = std::max(24.f, slots.leadingX + slots.leadingW - 33.f);
            drawCachedText(18, src, apple_hig::kCompactTitleFontDip, DWRITE_FONT_WEIGHT_MEDIUM, 33.f, 0.f, leadW, h,
                           DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
            if (slots.showTrailing) {
                const bool en = i18n::isEnglish();
                std::wstring badge =
                    hasUnread
                        ? i18n::trFormat("island.card.inbox.unreadCompact",
                                         {{L"count", persistent::formatUnreadBadge(card.unreadNotificationCount)}},
                                         en ? L"{count} new" : L"{count} 未读")
                        : i18n::tr("island.card.inbox.readCompact", en ? L"Read" : L"已读");
                drawCachedText(21, badge, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, slots.trailingX, 0.f, slots.trailingW, h,
                               DWRITE_TEXT_ALIGNMENT_TRAILING, hasUnread ? apple_hig::kSystemBlue : 0x8d97a6u, alpha,
                               true);
            }
            return;
        }
        if (card.card == Card::clipboard) {
            const unsigned accent = card.clipboardPaused ? apple_hig::kSystemOrange : apple_hig::kSystemBlue;
            const auto slots = apple_hig::computeCompactSlots(w, 62.f, 14.f);
            ink->SetColor(ColorF(accent));
            ink->SetOpacity(alpha);
            dc->DrawRoundedRectangle(RoundedRect(RectF(14.f, cy - 6.5f, 25.f, cy + 7.f), 2.f, 2.f), ink.Get(), 1.5f);
            dc->FillRoundedRectangle(RoundedRect(RectF(17.f, cy - 8.5f, 22.f, cy - 5.2f), 1.f, 1.f), ink.Get());
            std::wstring_view previewSrc = !card.clipboardRows.empty()
                                               ? std::wstring_view(card.clipboardRows.front().preview)
                                               : std::wstring_view(card.detail.empty() ? card.title : card.detail);
            const float leadW = std::max(24.f, slots.leadingX + slots.leadingW - 33.f);
            drawCachedText(18, previewSrc, apple_hig::kCompactTitleFontDip, DWRITE_FONT_WEIGHT_MEDIUM, 33.f, 0.f, leadW,
                           h, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
            if (slots.showTrailing) {
                std::wstring badge = card.clipboardStatus.empty()
                                         ? i18n::trFormat("island.card.clipboard.count",
                                                          {{L"count", std::to_wstring(card.clipboardTotalCount)}},
                                                          i18n::isEnglish() ? L"{count} items" : L"{count} 条")
                                         : card.clipboardStatus;
                drawCachedText(21, badge, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, slots.trailingX, 0.f, slots.trailingW, h,
                               DWRITE_TEXT_ALIGNMENT_TRAILING, accent, alpha, true);
            }
            return;
        }
        if (card.card == Card::shelf) {
            const bool hoverDrop = frame.shelfDragHover;
            const unsigned accent = hoverDrop ? apple_hig::kSystemBlue : apple_hig::kSystemGreen;
            const auto slots = apple_hig::computeCompactSlots(w, 54.f, 14.f);
            ink->SetColor(ColorF(accent));
            ink->SetOpacity(alpha);
            dc->DrawRoundedRectangle(RoundedRect(RectF(14.f, cy - 6.f, 26.f, cy + 6.f), 2.5f, 2.5f), ink.Get(), 1.6f);
            dc->DrawLine(Point2F(17.f, cy), Point2F(23.f, cy), ink.Get(), 1.4f);
            const bool en = i18n::isEnglish();
            std::wstring titleText =
                hoverDrop
                    ? i18n::tr("island.card.shelf.dropCompact", en ? L"Drop to stage files" : L"松开以暂存文件")
                    : (card.title.empty() ? i18n::tr("island.card.shelf.title", en ? L"File Shelf" : L"文件暂存台")
                                          : card.title);
            const float leadW = std::max(24.f, slots.leadingX + slots.leadingW - 34.f);
            drawCachedText(18, titleText, apple_hig::kCompactTitleFontDip, DWRITE_FONT_WEIGHT_MEDIUM, 34.f, 0.f, leadW,
                           h, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
            if (slots.showTrailing) {
                std::wstring countText = i18n::trFormat("island.card.shelf.countCompact",
                                                        {{L"count", std::to_wstring(card.shelfRows.size())}},
                                                        en ? L"{count} items" : L"{count} 项");
                drawCachedText(21, countText, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, slots.trailingX, 0.f,
                               slots.trailingW, h, DWRITE_TEXT_ALIGNMENT_TRAILING, accent, alpha, true);
            }
            return;
        }
        if (card.card == Card::aiSession) {
            const bool awaiting = card.aiSessionApprovalCount > 0 || card.aiSessionStatus == L"awaiting_approval";
            const unsigned dotColor = apple_hig::resolveKeyLineColor(resolveCardTone(card), resolveAccent(card));
            ink->SetColor(ColorF(dotColor));
            ink->SetOpacity(0.24f * alpha);
            dc->FillEllipse(Ellipse(Point2F(21.f, cy), 8.f, 8.f), ink.Get());
            ink->SetOpacity(alpha);
            dc->FillEllipse(Ellipse(Point2F(21.f, cy), 4.2f, 4.2f), ink.Get());
            const float quotaPct =
                (!card.aiSessionRows.empty() && card.aiSessionRows.front().remainingQuotaPct >= 0.f)
                    ? card.aiSessionRows.front().remainingQuotaPct
                    : (card.residentQuotaPct >= 0 ? static_cast<float>(card.residentQuotaPct) : -1.f);
            const bool showQuotaRing = !awaiting && quotaPct >= 0.f;
            const auto slots = apple_hig::computeCompactSlots(w, showQuotaRing ? 66.f : 72.f, 14.f);
            const bool en = i18n::isEnglish();
            const std::wstring aiFallback = i18n::tr("island.card.aiSession.title", en ? L"AI Sessions" : L"AI 会话");
            std::wstring_view titleSrc =
                card.title.empty() ? std::wstring_view(aiFallback) : std::wstring_view(card.title);
            const float leadW = std::max(24.f, slots.leadingX + slots.leadingW - 35.f);
            drawCachedText(18, titleSrc, apple_hig::kCompactTitleFontDip, DWRITE_FONT_WEIGHT_SEMI_BOLD, 35.f, 0.f,
                           leadW, h, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
            if (slots.showTrailing) {
                if (showQuotaRing) {
                    const unsigned ringCol = quotaPct <= 15.f   ? apple_hig::kSystemRed
                                             : quotaPct <= 35.f ? apple_hig::kSystemOrange
                                                                : apple_hig::kSystemGreen;
                    drawQuotaArc(w - 22.f, cy, 8.5f, 2.2f, quotaPct, ringCol, alpha);
                    drawCachedText(21, formatQuotaPct(quotaPct), 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, slots.trailingX,
                                   0.f, std::max(24.f, slots.trailingW - 22.f), h, DWRITE_TEXT_ALIGNMENT_TRAILING,
                                   ringCol, alpha, true);
                } else {
                    std::wstring approvalBadge =
                        awaiting
                            ? i18n::trFormat("island.card.aiSession.pendingCompact",
                                             {{L"count", std::to_wstring(std::max(1u, card.aiSessionApprovalCount))}},
                                             en ? L"{count} pending" : L"{count} 待批")
                            : (card.value.empty() ? i18n::tr("island.card.aiSession.standby", en ? L"Standby" : L"待命")
                                                  : card.value);
                    drawCachedText(21, approvalBadge, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, slots.trailingX, 0.f,
                                   slots.trailingW, h, DWRITE_TEXT_ALIGNMENT_TRAILING, dotColor, alpha, true);
                }
            }
            return;
        }
        if (card.card == Card::im) {
            const unsigned srcColor = apple_hig::resolveKeyLineColor(resolveCardTone(card), resolveAccent(card));
            const auto slots = apple_hig::computeCompactSlots(w, 68.f, 14.f);
            ink->SetColor(ColorF(srcColor));
            ink->SetOpacity(0.24f * alpha);
            dc->FillEllipse(Ellipse(Point2F(21.f, cy), 8.f, 8.f), ink.Get());
            ink->SetOpacity(alpha);
            dc->FillEllipse(Ellipse(Point2F(21.f, cy), 4.2f, 4.2f), ink.Get());
            const bool en = i18n::isEnglish();
            const std::wstring imFallback = i18n::tr("island.card.im.title", en ? L"IM Inbox" : L"IM 消息聚合");
            std::wstring_view titleSrc =
                card.title.empty() ? std::wstring_view(imFallback) : std::wstring_view(card.title);
            const float leadW = std::max(24.f, slots.leadingX + slots.leadingW - 35.f);
            drawCachedText(18, titleSrc, apple_hig::kCompactTitleFontDip, DWRITE_FONT_WEIGHT_SEMI_BOLD, 35.f, 0.f,
                           leadW, h, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
            if (slots.showTrailing) {
                const std::wstring zeroUnread = i18n::tr("island.card.im.zeroUnread", en ? L"0 unread" : L"0 未读");
                std::wstring_view badgeSrc =
                    card.value.empty() ? std::wstring_view(zeroUnread) : std::wstring_view(card.value);
                drawCachedText(21, badgeSrc, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, slots.trailingX, 0.f, slots.trailingW,
                               h, DWRITE_TEXT_ALIGNMENT_TRAILING, srcColor, alpha, true);
            }
            return;
        }
        std::wstring title = card.title, value = card.value;
        const bool isCalendarReminder = (card.card == Card::extension && card.id == L"calendar:reminder");
        if (card.card == Card::clock && card.residentPage == 0) {
            title = card.residentDate;
            value = card.residentClock;
            drawQuotaArc(21, cy, 9, 1.6f, 100, pal.accentMint, alpha);
            dc->DrawLine(Point2F(21, cy), Point2F(21, cy - 5), ink.Get(), 1.6f);
            dc->DrawLine(Point2F(21, cy), Point2F(25, cy + 2), ink.Get(), 1.6f);
        } else if (card.card == Card::clock) {
            drawHeadphones(11, cy - 10, 20, alpha);
        } else if (card.card == Card::extension) {
            if (!isCalendarReminder) {
                if (card.displayProgress >= 0)
                    value = formatQuotaPct(card.displayProgress * 100);
                else if (card.displayIndeterminate)
                    value = i18n::tr("island.card.extension.working", i18n::isEnglish() ? L"Working…" : L"处理中");
            }
            if (auto* icon = card.displayIcon.empty() ? nullptr : ensureDisplayIcon(card.displayIcon)) {
                dc->DrawBitmap(icon, RectF(11, cy - 10, 31, cy + 10), alpha, D2D1_INTERPOLATION_MODE_LINEAR);
            } else {
                drawBuiltinIcon(builtinIconName(card.displayIcon), 21.f, cy, 14.f, alpha);
            }
        } else {
            drawQuotaArc(21, cy, 9, 2.5f, activityPercent(card), tint, alpha);
            ink->SetColor(ColorF(tint));
            ink->SetOpacity(alpha);
            if (card.card == Card::timer && !card.running && card.primary != L"restart") {
                for (float x : {19.f, 23.f})
                    dc->DrawLine(Point2F(x, cy - 3), Point2F(x, cy + 3), ink.Get(), 2);
            } else
                dc->FillEllipse(Ellipse(Point2F(21, cy), 2.5f, 2.5f), ink.Get());
            if (card.card == Card::todo && value.empty())
                value =
                    i18n::trFormat("island.card.todo.compactCount", {{L"count", std::to_wstring(card.todoRows.size())}},
                                   i18n::isEnglish() ? L"{count} items" : L"{count} 项");
        }
        const bool longTime = card.card == Card::timer && value.size() > 5;
        const auto slots = apple_hig::computeCompactSlots(w, value.empty() ? 0.f : (longTime ? 96.f : 74.f), 14.f);
        const float leadW = std::max(0.f, slots.leadingX + slots.leadingW - 39.f);
        if (leadW >= 24.f)
            drawCachedText(18, title, apple_hig::kCompactTitleFontDip, DWRITE_FONT_WEIGHT_MEDIUM, 39.f, 0.f, leadW, h,
                           DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
        if (!slots.showTrailing && !value.empty() && card.card != Card::timer) {
            return;
        }
        const float valueX = slots.showTrailing ? slots.trailingX : 36.f;
        const float valueW = slots.showTrailing ? slots.trailingW : std::max(24.f, w - 51.f);
        if (card.card == Card::timer) {
            drawTimer(frame, value, 0, valueX, 0, valueW, h, 16, DWRITE_TEXT_ALIGNMENT_TRAILING, tint, alpha);
            return;
        }
        const unsigned valColor =
            isCalendarReminder ? (card.displayProgress >= 0.8f ? apple_hig::kSystemRed : apple_hig::kSystemBlue) : tint;
        drawCachedText(21, value,
                       (card.card == Card::clock || isCalendarReminder) ? 15.f : apple_hig::kCompactValueFontDip,
                       DWRITE_FONT_WEIGHT_SEMI_BOLD, valueX, 0, valueW, h, DWRITE_TEXT_ALIGNMENT_TRAILING, valColor,
                       alpha, isCalendarReminder || card.card == Card::clock || card.card == Card::todo);
    }

    void paintActivity(const Frame& frame, float visibility = 1.f) {
        const auto& card = *frame.activity;
        if (frame.bottom || card.card == Card::notice) {
            paintNotice(frame);
            return;
        }
        Matrix3x2F origin{};
        dc->GetTransform(&origin);
        // Layout the full card once in its own coordinate space. Never squeeze rows into a moving shell.
        const float cardH = ActivityLayout::expandedHeight(card);
        const float availableW = frame.sideDock ? frame.sideMorphBox.width : frame.width;
        const float availableH = frame.sideDock ? frame.sideMorphBox.height : frame.height;
        const float fit = ActivityLayout::fitScale(availableW, availableH, cardH);
        const float expanded = revealBetween(fit, 0.58f, 0.86f);
        const float compact = 1.f - revealBetween(fit, 0.54f, 0.74f);
        // Keep the summary in the header until there is room for the full card.
        if (!frame.sideDock && !frame.taskbar && compact > 0.f) {
            const float summaryH = std::lerp(availableH, 36.f, revealBetween(fit, 0.34f, 0.58f));
            if (card.card == Card::clock && !frame.stripTiles.empty()) {
                const auto& last = frame.stripTiles.back();
                const float stripW = last.x + last.width + frame.stripTiles.front().x;
                const float stripH = card.persistent.stripStyle == persistent::StripStyle::Inline ? 34.f : 42.f;
                const float zoom = std::min(1.f, availableW / std::max(1.f, stripW));
                dc->SetTransform(
                    Matrix3x2F::Scale(zoom, zoom) *
                    Matrix3x2F::Translation((availableW - stripW * zoom) / 2, (summaryH - stripH * zoom) / 2) * origin);
                paintInlineStrip(frame, compact);
                dc->SetTransform(origin);
            } else {
                paintCompactActivity(frame, frame.width, summaryH, compact);
            }
        }
        if (expanded <= 0.f) return;
        const float header = frame.sideDock ? 0.f : 18.f * (1.f - revealBetween(fit, 0.73f, 0.9f));
        const float zoom = ActivityLayout::fitScale(availableW, availableH - header, cardH);
        dc->SetTransform(Matrix3x2F::Scale(zoom, zoom) *
                         Matrix3x2F::Translation((availableW - ActivityLayout::width * zoom) / 2,
                                                 (availableH + header - cardH * zoom) / 2) *
                         origin);
        const float headerAlpha = frame.sideDock ? expanded : revealBetween(fit, 0.74f, 0.92f);
        paintExpandedActivity(frame, visibility * expanded, visibility * headerAlpha, cardH);
        dc->SetTransform(origin);
    }

    void paintExpandedActivity(const Frame& frame, float ea, float headerAlpha, float cardH = ActivityLayout::height) {
        const auto& card = *frame.activity;
        const auto pills = currentActivityPillMetrics(card.clipboardPaused);
        const float w = ActivityLayout::width, h = cardH;
        const float outerRad = apple_hig::expandedRadiusForHeight(h, card.radius);
        const float containerRad = apple_hig::concentricInnerRadius(outerRad, apple_hig::kExpandedPaddingDip);
        const float rowRad = apple_hig::concentricSubRadius(outerRad, 28.f, 29.f);
        Matrix3x2F origin{};
        dc->GetTransform(&origin);
        const auto tint = activityTint(card);
        drawCloseButton(ActivityLayout::closeBox(w), frame.hover == Control::close, frame.pressed == Control::close,
                        headerAlpha, origin, 1);
        if (card.card == Card::extension) {
            const bool isCalReminder = (card.id == L"calendar:reminder");
            const bool hasIcon = !card.displayIcon.empty();
            const bool hasLink = !card.displayLink.empty();
            const bool hasProgress = card.displayProgress >= 0.f || card.displayIndeterminate;
            const float titleX = hasIcon ? 46.f : 18.f;
            if (hasIcon) {
                // Apple HIG live-activities.md：无容器纯 Logo 标志，不套完整 App 方框/重色底圆
                if (auto* icon = ensureDisplayIcon(card.displayIcon)) {
                    dc->DrawBitmap(icon, RectF(18.f, 10.f, 38.f, 30.f), headerAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                } else {
                    const auto name = builtinIconName(card.displayIcon);
                    drawBuiltinIcon(name, 28.f, 20.f, 16.f, headerAlpha);
                }
            }
            constexpr float width = w - 36;
            const bool showCalCountdown = isCalReminder && !card.value.empty();
            drawCachedText(18, card.title, 16.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, titleX, 9,
                           w - titleX - ((hasLink || showCalCountdown) ? 126 : 50), 28, DWRITE_TEXT_ALIGNMENT_LEADING,
                           0xffffffu, headerAlpha);
            if (showCalCountdown) {
                const unsigned cdColor =
                    card.displayProgress >= 0.8f ? apple_hig::kSystemRed : apple_hig::kSystemOrange;
                drawCachedText(60, card.value, 15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 114, 10, 66, 24,
                               DWRITE_TEXT_ALIGNMENT_TRAILING, cdColor, headerAlpha, true);
            } else if (hasLink) {
                drawCachedText(60, i18n::tr("island.card.extension.openLink", L"打开 ↗"), 13, DWRITE_FONT_WEIGHT_MEDIUM,
                               w - 118, 10, 68, 24, DWRITE_TEXT_ALIGNMENT_TRAILING, apple_hig::kSystemBlue,
                               headerAlpha);
            }
            const float buttonsTop = card.buttons.empty() ? h - 14 : h - 53;
            const float bottom = buttonsTop - (hasProgress ? 22 : 0);
            if (hasProgress) {
                const float py = bottom + 8;
                constexpr float barW = width - 76;
                const unsigned barAccent = isCalReminder ? apple_hig::kSystemOrange : apple_hig::kSystemBlue;
                ink->SetColor(ColorF(barAccent));
                ink->SetOpacity(0.22f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(18, py, 18 + barW, py + 6), 3, 3), ink.Get());
                const float frac = card.displayIndeterminate ? 0.3f : std::clamp(card.displayProgress, 0.f, 1.f);
                const float offset = card.displayIndeterminate ? (1 - std::cos(frame.age * 4)) * 0.35f : 0.f;
                const float start = 18 + offset * barW;
                ink->SetOpacity(ea);
                if (frac > 0)
                    dc->FillRoundedRectangle(RoundedRect(RectF(start, py, start + frac * barW, py + 6), 3, 3),
                                             ink.Get());
                const std::wstring rightLabel =
                    isCalReminder && !card.value.empty()
                        ? card.value
                        : (card.displayIndeterminate ? i18n::tr("island.card.extension.working", L"处理中")
                                                     : formatQuotaPct(frac * 100));
                drawCachedText(59, rightLabel, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 92, bottom, 74, 22,
                               DWRITE_TEXT_ALIGNMENT_TRAILING, barAccent, ea, true);
            }
            const float feedbackSpace = card.extensionFeedback.empty() ? 0.f : 16.f;
            float y = 43.f;
            if (card.blocks.empty()) {
                drawCachedText(21, card.detail.empty() ? card.value : card.detail, 14.5f, DWRITE_FONT_WEIGHT_MEDIUM, 18,
                               y, width, bottom - y - feedbackSpace, DWRITE_TEXT_ALIGNMENT_LEADING,
                               apple_hig::kTextSecondary, ea * 0.85f);
            }
            float step = std::min(28.f, std::max(12.f, bottom - y - feedbackSpace) /
                                            std::max(1.f, static_cast<float>(card.blocks.size())));
            for (unsigned i = 0; i < card.blocks.size(); ++i, y += step) {
                const auto& block = card.blocks[i];
                if (y + step > bottom - feedbackSpace) break;
                if (block.kind == L"divider" || block.kind == L"progress") {
                    ink->SetColor(ColorF(apple_hig::kSystemBlue));
                    ink->SetOpacity(ea * 0.25f);
                    dc->FillRectangle(RectF(18.f, y + step - 3.f, w - 18.f, y + step - 1.f), ink.Get());
                    if (block.kind == L"divider") continue;
                    ink->SetOpacity(ea);
                    dc->FillRectangle(RectF(18.f, y + step - 3.f, 18.f + width * block.value, y + step - 1.f),
                                      ink.Get());
                }
                auto text = block.kind == L"progress" ? block.label
                            : block.label.empty()     ? block.text
                                                      : block.label + L"  " + block.text;
                drawCachedText(54 + i, text, std::min(13.f, step - 2.f), DWRITE_FONT_WEIGHT_MEDIUM, 18.f, y, width,
                               step - 2.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
            }
            if (!card.extensionFeedback.empty() && bottom > 57.f)
                drawCachedText(53, card.extensionFeedback, 11.f, DWRITE_FONT_WEIGHT_MEDIUM, 18.f, bottom - 15.f, width,
                               15.f, DWRITE_TEXT_ALIGNMENT_LEADING, apple_hig::kTextSecondary, ea * 0.8f);
            for (unsigned i = 0; i < card.buttons.size(); ++i) {
                const auto& button = card.buttons[i];
                auto ctrl = extensionButtonControl(i);
                auto box = extensionButtonBox(w, h, i, static_cast<unsigned>(card.buttons.size()));
                if (box.width > 0.f) {
                    const bool primaryBtn = button.enabled && i == 0;
                    drawPillButton(box, primaryBtn, button.enabled && frame.hover == ctrl,
                                   button.enabled && frame.pressed == ctrl, button.label, 62 + i,
                                   ea * (button.enabled ? 1.f : 0.45f), origin, 13.f, apple_hig::kSystemBlue);
                }
            }
            return;
        }

        if (card.card == Card::timer) {
            const bool longTime = card.value.size() > 5;
            drawCachedText(19, card.title, 16, DWRITE_FONT_WEIGHT_SEMI_BOLD, 21, 11, 230, 24,
                           DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha);
            drawCachedText(46, timerState(card), 13, DWRITE_FONT_WEIGHT_MEDIUM, w - 148, 11, 98, 24,
                           DWRITE_TEXT_ALIGNMENT_TRAILING, tint, headerAlpha);
            drawTimer(frame, card.value, 0, 18, 32, 252, 54, longTime ? 37.f : 47.f, DWRITE_TEXT_ALIGNMENT_LEADING,
                      tint, ea);
            if (card.primary != L"restart")
                drawCachedText(20, card.detail, 13, DWRITE_FONT_WEIGHT_NORMAL, 21, 86, 259, 21,
                               DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentMuted, ea);
            drawQuotaArc(w - 57, 75, 30, 5, activityPercent(card), tint, ea);
            const auto ringLabel = card.timerIndefinite
                                       ? card.value.substr(card.value.size() > 2 ? card.value.size() - 2 : 0)
                                       : formatQuotaPct(activityPercent(card));
            drawCachedText(47, ringLabel, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 83, 62, 52, 26,
                           DWRITE_TEXT_ALIGNMENT_CENTER, tint, ea, true);
            if (!card.primary.empty()) {
                auto btns = ActivityLayout::timerButtons(w, h);
                std::wstring primaryLabel =
                    card.primary == L"pause"     ? i18n::tr("island.card.timer.btn.pause", L"暂停")
                    : card.primary == L"next"    ? i18n::tr("island.card.timer.btn.next", L"下一阶段")
                    : card.primary == L"restart" ? i18n::tr("island.card.timer.btn.restart", L"重新开始")
                                                 : i18n::tr("island.card.timer.btn.resume", L"继续");
                std::wstring auxLabel = card.auxiliary == L"lap" ? i18n::tr("island.card.timer.btn.lap", L"计次")
                                        : card.auxiliary == L"extend5"
                                            ? i18n::tr("island.card.timer.btn.extend5", L"+5分")
                                            : i18n::tr("island.card.timer.btn.reset", L"重置");
                drawPillButton(btns[0].second, true, frame.hover == Control::primary, frame.pressed == Control::primary,
                               primaryLabel, 23, ea, origin, 14.f, tint);
                drawPillButton(btns[1].second, false, frame.hover == Control::auxiliary,
                               frame.pressed == Control::auxiliary, auxLabel, 24, ea, origin);
                drawPillButton(btns[2].second, false, frame.hover == Control::settings,
                               frame.pressed == Control::settings, i18n::tr("island.card.timer.btn.settings", L"设置"),
                               48, ea, origin);
            }
            return;
        }

        if (card.card == Card::todo) {
            drawQuotaArc(26, 23, 8, 2.5f, activityPercent(card), pal.accentSky, headerAlpha);
            const auto newBox = ActivityLayout::todoNewBox(w, pills);
            const auto summary = i18n::trFormat("island.card.todo.header", L"待办  {count}",
                                                {{L"count", std::to_wstring(card.todoRows.size())}});
            drawCachedText(49, summary, 16, DWRITE_FONT_WEIGHT_SEMI_BOLD, 43, 10, 114, 26,
                           DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentSky, headerAlpha);
            const float doneX = 159.f;
            const float doneW = std::max(40.f, newBox.left - doneX - 8.f);
            drawCachedText(50,
                           i18n::trFormat("island.card.todo.doneCount", L"已完成 {count} 项",
                                          {{L"count", std::to_wstring(card.todoDoneCount)}}),
                           12, DWRITE_FONT_WEIGHT_MEDIUM, doneX, 11, doneW, 24, DWRITE_TEXT_ALIGNMENT_TRAILING,
                           pal.accentMuted, headerAlpha);
            drawPillButton(newBox, true, frame.hover == Control::todoNew, frame.pressed == Control::todoNew,
                           i18n::tr("island.card.todo.btn.new", L"+ 新建"), 51, headerAlpha, origin, 11.f,
                           pal.accentSky);

            int total = static_cast<int>(card.todoRows.size());
            int maxScroll = std::max(0, total - 3);
            int start = std::clamp(frame.todoScroll, 0, maxScroll);
            int visible = std::min(3, total - start);
            for (int row = 0; row < visible; ++row) {
                const auto& item = card.todoRows[start + row];
                float ry = 40.f + row * 32.f;
                bool hot = frame.todoHoverRow == row;
                if (hot || row == 0) {
                    ink->SetColor(ColorF(pal.accentSky));
                    ink->SetOpacity((hot ? 0.19f : 0.10f) * ea);
                    dc->FillRoundedRectangle(RoundedRect(RectF(11, ry + 1, w - 11, ry + 31), 15, 15), ink.Get());
                }
                auto cc = Point2F(26.f, ry + 16.f);
                if (hot) {
                    ink->SetColor(ColorF(pal.accentSky));
                    ink->SetOpacity(ea);
                    dc->FillEllipse(Ellipse(cc, 8.f, 8.f), ink.Get());
                    ink->SetColor(ColorF(ColorF::White));
                    dc->DrawLine(Point2F(cc.x - 3.5f, cc.y), Point2F(cc.x - 0.8f, cc.y + 2.8f), ink.Get(), 1.6f);
                    dc->DrawLine(Point2F(cc.x - 0.8f, cc.y + 2.8f), Point2F(cc.x + 3.8f, cc.y - 2.8f), ink.Get(), 1.6f);
                } else {
                    ink->SetColor(ColorF(ColorF::White));
                    ink->SetOpacity(0.45f * ea);
                    dc->DrawEllipse(Ellipse(cc, 7.6f, 7.6f), ink.Get(), 1.5f);
                }
                size_t titleSlot = 40 + static_cast<size_t>(row) * 2;
                size_t clockSlot = titleSlot + 1;
                drawCachedText(static_cast<unsigned>(titleSlot), item.title, 14.f, DWRITE_FONT_WEIGHT_MEDIUM, 44.f, ry,
                               std::max(60.f, w - 144.f), 32.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
                drawCachedText(static_cast<unsigned>(clockSlot), item.clock, 13.f, DWRITE_FONT_WEIGHT_NORMAL, w - 96.f,
                               ry, 78.f, 32.f, DWRITE_TEXT_ALIGNMENT_TRAILING,
                               row == 0 ? pal.accentSky : pal.accentMuted, ea, true);
            }
            if (maxScroll > 0) {
                float trackH = 88.f;
                float thumbH = std::max(16.f, trackH * 3.f / total);
                float thumbY = 44.f + (trackH - thumbH) * (static_cast<float>(start) / maxScroll);
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.32f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(w - 8.f, thumbY, w - 5.5f, thumbY + thumbH), 1.25f, 1.25f),
                                         ink.Get());
                std::wstring moreTxt = std::to_wstring(start + 1) + L"–" + std::to_wstring(start + visible) + L" / " +
                                       std::to_wstring(total);
                drawCachedText(52, moreTxt, 11.f, DWRITE_FONT_WEIGHT_NORMAL, 18.f, h - 28.f, 200.f, 20.f,
                               DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentMuted, ea);
            }
            auto footer = ActivityLayout::todoFooterBox(w, h, pills);
            bool footHot = frame.hover == Control::todoManage || frame.pressed == Control::todoManage;
            if (footHot) {
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.12f * ea);
                dc->FillRoundedRectangle(
                    RoundedRect(RectF(footer.left, footer.top, footer.left + footer.width, footer.top + footer.height),
                                10.f, 10.f),
                    ink.Get());
            }
            drawCachedText(53, i18n::tr("island.card.todo.btn.manage", L"管理清单 ›"), 11.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                           footer.left, footer.top, footer.width, footer.height, DWRITE_TEXT_ALIGNMENT_TRAILING,
                           footHot ? 0xffffffu : 0xb0bac8u, ea);
            return;
        }

        // ---- 3b. 通知收件箱展开卡（ColorOS 17 Tier L：404×168，3 行滚轮可滚动清单）----
        if (card.card == Card::inbox) {
            const auto markAllBox = ActivityLayout::inboxMarkAllBox(w, pills);
            drawCachedText(49, i18n::tr("island.card.inbox.title", L"通知收件箱"), 11.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                           18.f, 12.f, 118.f, 22.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0x8d97a6u, ea);
            std::wstring unreadTxt =
                card.unreadNotificationCount > 0
                    ? i18n::trFormat("island.card.inbox.unreadExpanded", L"{count} 条未读",
                                     {{L"count", persistent::formatUnreadBadge(card.unreadNotificationCount)}})
                    : i18n::tr("island.card.inbox.allRead", L"全部已读");
            const float unreadX = 138.f;
            const float unreadW = std::max(40.f, markAllBox.left - unreadX - 8.f);
            drawCachedText(50, unreadTxt, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, unreadX, 12.f, unreadW, 22.f,
                           DWRITE_TEXT_ALIGNMENT_TRAILING, card.unreadNotificationCount > 0 ? 0x6cb8ffu : 0x9aa4b2u,
                           ea);
            drawPillButton(markAllBox, false, frame.hover == Control::inboxMarkAllRead,
                           frame.pressed == Control::inboxMarkAllRead,
                           i18n::tr("island.card.inbox.btn.markAllRead", L"全部已读"), 51,
                           ea * (card.unreadNotificationCount > 0 ? 1.f : 0.45f), origin, 11.f);
            drawCloseButton(ActivityLayout::closeBox(w), frame.hover == Control::close, frame.pressed == Control::close,
                            ea, origin, 2);

            int total = static_cast<int>(card.inboxRows.size());
            if (total == 0) {
                drawCachedText(52, i18n::tr("island.card.inbox.empty", L"暂无通知记录"), 13.f,
                               DWRITE_FONT_WEIGHT_NORMAL, 18.f, 72.f, w - 36.f, 24.f, DWRITE_TEXT_ALIGNMENT_CENTER,
                               0x8d97a6u, ea);
            } else {
                int maxScroll = std::max(0, total - 3);
                int start = std::clamp(frame.inboxScroll, 0, maxScroll);
                int visible = std::min(3, total - start);
                for (int row = 0; row < visible; ++row) {
                    const auto& item = card.inboxRows[start + row];
                    float ry = 40.f + row * 32.f;
                    bool hot = frame.inboxHoverRow == row;
                    if (row > 0) {
                        ink->SetColor(ColorF(ColorF::White));
                        ink->SetOpacity(0.08f * ea);
                        dc->DrawLine(Point2F(34.f, ry), Point2F(w - 18.f, ry), ink.Get(), 0.7f);
                    }
                    if (hot) {
                        ink->SetColor(ColorF(ColorF::White));
                        ink->SetOpacity(0.07f * ea);
                        dc->FillRoundedRectangle(RoundedRect(RectF(14.f, ry + 1.f, w - 14.f, ry + 31.f), 8.f, 8.f),
                                                 ink.Get());
                    }
                    if (item.unread) {
                        ink->SetColor(ColorF(0x1f6bffu));
                        ink->SetOpacity(ea);
                        dc->FillEllipse(Ellipse(Point2F(23.f, ry + 16.f), 3.4f, 3.4f), ink.Get());
                    } else {
                        ink->SetColor(ColorF(ColorF::White));
                        ink->SetOpacity(0.22f * ea);
                        dc->FillEllipse(Ellipse(Point2F(23.f, ry + 16.f), 2.4f, 2.4f), ink.Get());
                    }
                    std::wstring heading;
                    if (!item.appName.empty() && !item.title.empty() && item.appName != item.title) {
                        heading = item.appName + L" · " + item.title;
                    } else if (!item.title.empty()) {
                        heading = item.title;
                    } else {
                        heading =
                            item.appName.empty() ? i18n::tr("island.card.inbox.defaultTitle", L"通知") : item.appName;
                    }
                    const float textW = std::max(60.f, w - 128.f);
                    drawCachedUiText(heading, 34.f, ry + 1.f, textW, 16.f, 12.f,
                                     item.unread ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                                     item.unread ? 0xffffffu : 0xd0d7e2u, ea, DWRITE_TEXT_ALIGNMENT_LEADING);
                    if (!item.body.empty()) {
                        drawCachedUiText(item.body, 34.f, ry + 16.f, textW, 15.f, 10.5f, DWRITE_FONT_WEIGHT_NORMAL,
                                         0x9aa4b2u, ea * 0.92f, DWRITE_TEXT_ALIGNMENT_LEADING);
                    }
                    drawCachedUiText(item.clock, w - 92.f, ry, 46.f, 32.f, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, 0x8d97a6u,
                                     ea, DWRITE_TEXT_ALIGNMENT_TRAILING);

                    auto dbox = ActivityLayout::inboxRowDismissBox(w, row);
                    const bool dismissHot = hot && frame.inboxHoverDismiss;
                    const bool dismissPressed = dismissHot && frame.pressed == Control::inboxRowDismiss;
                    drawRowCloseGlyphButton(dbox, dismissHot, dismissPressed, 0xffffffu, 0.16f, 0.28f, 9.5f,
                                            hot ? 0.65f : 0.32f, 0.95f, 1.0f, 3.2f, 1.3f, ea, origin,
                                            rowButtonSpringKey(5, row, 0));
                }
                if (maxScroll > 0) {
                    float trackH = 88.f;
                    float thumbH = std::max(16.f, trackH * 3.f / total);
                    float thumbY = 44.f + (trackH - thumbH) * (static_cast<float>(start) / maxScroll);
                    ink->SetColor(ColorF(ColorF::White));
                    ink->SetOpacity(0.32f * ea);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(w - 8.f, thumbY, w - 5.5f, thumbY + thumbH), 1.25f, 1.25f), ink.Get());
                    std::wstring moreTxt =
                        i18n::trFormat("island.card.inbox.moreFooter", L"共 {count} 条 · 滚轮查看更多",
                                       {{L"count", std::to_wstring(total)}});
                    drawCachedText(52, moreTxt, 11.f, DWRITE_FONT_WEIGHT_NORMAL, 18.f, h - 28.f, 200.f, 20.f,
                                   DWRITE_TEXT_ALIGNMENT_LEADING, 0x8d97a6u, ea);
                }
            }
            auto footer = ActivityLayout::inboxFooterBox(w, h, pills);
            bool footHot = frame.hover == Control::inboxSettings || frame.pressed == Control::inboxSettings;
            if (footHot) {
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.12f * ea);
                dc->FillRoundedRectangle(
                    RoundedRect(RectF(footer.left, footer.top, footer.left + footer.width, footer.top + footer.height),
                                10.f, 10.f),
                    ink.Get());
            }
            drawCachedText(53, i18n::tr("island.card.inbox.btn.allNotifications", L"全部通知 ›"), 11.5f,
                           DWRITE_FONT_WEIGHT_MEDIUM, footer.left, footer.top, footer.width, footer.height,
                           DWRITE_TEXT_ALIGNMENT_TRAILING, footHot ? 0xffffffu : 0xb0bac8u, ea);
            return;
        }

        if (card.card == Card::clock) {
            drawCachedText(19, card.residentClock, 29, DWRITE_FONT_WEIGHT_SEMI_BOLD, 19, 8, 98, 36,
                           DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha, true);
            drawCachedText(20, card.residentDate, 13, DWRITE_FONT_WEIGHT_MEDIUM, 119, 12, w - 172, 24,
                           DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentMuted, headerAlpha);
            const int count = card.residentGpu >= 0 ? 3 : 2;
            const float lane = (w - 36) / count;
            const int metrics[]{card.residentCpu, card.residentMem, card.residentGpu};
            const unsigned colors[]{pal.accentSky, pal.accentLilac, pal.accentAmber};
            const std::wstring memName = i18n::tr("island.card.clock.mem", L"内存");
            const wchar_t* names[]{L"CPU", memName.c_str(), L"GPU"};
            for (int i = 0; i < count; ++i) {
                const float x = 18 + i * lane;
                const float value = static_cast<float>(metrics[i]);
                drawQuotaArc(x + 17, 67, 14, 3.5f, value, colors[i], ea);
                drawCachedText(54 + 2 * i, names[i], 11, DWRITE_FONT_WEIGHT_MEDIUM, x + 41, 47, lane - 44, 16,
                               DWRITE_TEXT_ALIGNMENT_LEADING, colors[i], ea);
                drawCachedText(55 + 2 * i, formatQuotaPct(value), 17, DWRITE_FONT_WEIGHT_SEMI_BOLD, x + 41, 61,
                               lane - 44, 24, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea, true);
            }
            const bool wireless = card.residentDeviceBattery >= 0 && !card.residentDeviceName.empty();
            const int battery = wireless ? card.residentDeviceBattery : card.residentHostBattery;
            if (battery >= 0) {
                const auto name =
                    wireless ? card.residentDeviceName
                             : (card.residentHostCharging ? i18n::tr("island.card.clock.hostCharging", L"电脑 · 充电中")
                                                          : i18n::tr("island.card.clock.hostBattery", L"电脑电量"));
                drawCachedText(65, name, 13, DWRITE_FONT_WEIGHT_MEDIUM, 20, 89, w - 110, 24,
                               DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentMuted, ea);
                drawCachedText(66, formatQuotaPct(static_cast<float>(battery)), 14, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                               w - 86, 89, 66, 24, DWRITE_TEXT_ALIGNMENT_TRAILING,
                               battery <= 20 ? pal.accentAmber : pal.accentMint, ea);
            } else if (card.residentNetRxKbps >= 0 && card.residentNetTxKbps >= 0) {
                const auto network = i18n::trFormat("island.card.clock.network", L"下载 {rx}    上传 {tx}",
                                                    {{L"rx", persistent::fmtBytesRate(card.residentNetRxKbps, false)},
                                                     {L"tx", persistent::fmtBytesRate(card.residentNetTxKbps, false)}});
                drawCachedText(65, network, 13, DWRITE_FONT_WEIGHT_MEDIUM, 20, 89, w - 40, 24,
                               DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentMuted, ea);
            }
            auto btns = ActivityLayout::residentButtons(w, h);
            drawPillButton(btns[0].second, true, frame.hover == Control::residentFocus,
                           frame.pressed == Control::residentFocus,
                           i18n::tr("island.card.clock.btn.focus", L"开始专注"), 60, ea, origin);
            drawPillButton(btns[1].second, false, frame.hover == Control::residentTodo,
                           frame.pressed == Control::residentTodo, i18n::tr("island.card.clock.btn.todo", L"记待办"),
                           61, ea, origin);
            drawPillButton(btns[2].second, false, frame.hover == Control::residentCenter,
                           frame.pressed == Control::residentCenter,
                           i18n::tr("island.card.clock.btn.center", L"控制中心"), 62, ea, origin);
            if (card.updateAvailable) {
                const auto& centerBtn = btns[2].second;
                const auto dotCenter = Point2F(centerBtn.left + centerBtn.width - 7.f, centerBtn.top + 7.f);
                ink->SetColor(ColorF(0x0d1117u));
                ink->SetOpacity(0.85f * ea);
                dc->FillEllipse(Ellipse(dotCenter, 4.5f, 4.5f), ink.Get());
                ink->SetColor(ColorF(pal.highContrast ? pal.primaryBtnBg : apple_hig::kSystemRed));
                ink->SetOpacity(pal.highContrast ? 1.f : 0.96f * ea);
                dc->FillEllipse(Ellipse(dotCenter, 3.2f, 3.2f), ink.Get());
            }
            return;
        }

        if (card.card == Card::quota) {
            drawCachedText(65, i18n::tr("island.card.quota.title", L"AI 剩余额度"), 16, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                           20, 9, w - 70, 25, DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentLilac, headerAlpha);
            const unsigned n = std::min(4u, static_cast<unsigned>(card.quotaRows.size()));
            if (!n)
                drawCachedText(67, card.value, 16, DWRITE_FONT_WEIGHT_MEDIUM, 20, 44, w - 40, 54,
                               DWRITE_TEXT_ALIGNMENT_CENTER, pal.accentMuted, ea);
            const float lane = n == 1 ? w - 36 : (w - 36) / 2;
            const float rowHeight = n > 2 ? 40.f : 80.f;
            for (unsigned i = 0; i < n; ++i) {
                const auto& row = card.quotaRows[i];
                const float x = 18 + (i % 2) * lane;
                const float cy = 35 + (i / 2 + 0.5f) * rowHeight;
                const float r = n > 2 ? 14.f : 23.f;
                drawQuotaTileGlyph(row, x + r + 2, cy, r, ea);
                const float tx = x + 2 * r + 12;
                const float tw = x + lane - tx - 4;
                drawCachedText(67 + 2 * i, row.name, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD, tx, cy - 18, tw, 19,
                               DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
                drawCachedText(68 + 2 * i, quotaSummary(row), 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, tx, cy + 1, tw, 17,
                               DWRITE_TEXT_ALIGNMENT_LEADING, pal.accentMuted, ea, true);
            }
            auto btns = ActivityLayout::quotaButtons(w, h);
            drawPillButton(btns[0], true, frame.hover == Control::primary, frame.pressed == Control::primary,
                           i18n::tr("island.card.quota.btn.refresh", L"刷新额度"), 82, ea, origin, 13, pal.accentLilac);
            drawPillButton(btns[1], false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary,
                           i18n::tr("island.card.quota.btn.center", L"控制中心"), 83, ea, origin);
            return;
        }

        // ============ 5B. 实时 AI 会话追踪展开卡（含交互式审批回写、一键回跳终端/IDE 与 28 家额度联动） ============
        if (card.card == Card::aiSession) {
            if (ea > 0.05f) {
                std::wstring hdr = i18n::trFormat("island.card.aiSession.header", L"AI 会话 · {count} 活跃",
                                                  {{L"count", std::to_wstring(card.aiSessionActiveCount)}});
                if (card.aiSessionApprovalCount > 0) {
                    hdr += L" · " + i18n::trFormat("island.card.aiSession.pendingApproval", L"{count} 待确认",
                                                   {{L"count", std::to_wstring(card.aiSessionApprovalCount)}});
                }
                if (!card.aiSessionFeedback.empty()) {
                    hdr += L" · " + card.aiSessionFeedback;
                } else if (!card.aiSessionTokenBadge.empty() && card.aiSessionTokenBadge != L"0 tok") {
                    hdr += L" · " + card.aiSessionTokenBadge;
                }
                const bool hasRightQuota = !card.aiSessionQuotaBadge.empty();
                drawCachedText(65, hdr, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.f, 12.f,
                               w - (hasRightQuota ? 138.f : 64.f), 20.f, DWRITE_TEXT_ALIGNMENT_LEADING,
                               apple_hig::kTextSecondary, headerAlpha * 0.88f);
                if (hasRightQuota) {
                    drawCachedText(66, card.aiSessionQuotaBadge, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 122.f, 12.f,
                                   74.f, 20.f, DWRITE_TEXT_ALIGNMENT_TRAILING, apple_hig::kSystemGreen, headerAlpha,
                                   true);
                }

                if (card.aiSessionRows.empty()) {
                    drawCachedText(67,
                                   i18n::tr("island.card.aiSession.empty",
                                            L"暂无活跃 AI 编码会话 · 支持 IPC / 状态目录 / CLI 自动接入"),
                                   12.5f, DWRITE_FONT_WEIGHT_NORMAL, 20.f, 64.f, w - 40.f, 24.f,
                                   DWRITE_TEXT_ALIGNMENT_CENTER, apple_hig::kTextSecondary, ea * 0.72f);
                } else {
                    int total = static_cast<int>(card.aiSessionRows.size());
                    int maxScroll = std::max(0, total - 3);
                    int start = std::clamp(frame.aiSessionScroll, 0, maxScroll);
                    int visible = std::min(3, total - start);
                    for (int row = 0; row < visible; ++row) {
                        const auto& item = card.aiSessionRows[static_cast<size_t>(start + row)];
                        const auto geom =
                            ActivityLayout::aiSessionRowGeometry(w, row, item.awaitingApproval, item.canFocus, pills);
                        const float ry = geom.rowBox.top;
                        const bool hot = frame.aiSessionHoverRow == row;
                        const auto hotAction =
                            hot ? frame.aiSessionHoverAction : ActivityLayout::AiSessionRowAction::none;

                        ink->SetColor(ColorF(hot ? apple_hig::kRowSurfaceHoverBg : apple_hig::kRowSurfaceBg));
                        ink->SetOpacity(ea);
                        dc->FillRoundedRectangle(
                            RoundedRect(RectF(geom.rowBox.left, geom.rowBox.top, geom.rowBox.left + geom.rowBox.width,
                                              geom.rowBox.top + geom.rowBox.height),
                                        rowRad, rowRad),
                            ink.Get());
                        if (item.awaitingApproval) {
                            ink->SetColor(ColorF(apple_hig::kSystemOrange));
                            ink->SetOpacity(0.42f * ea);
                            dc->DrawRoundedRectangle(RoundedRect(RectF(geom.rowBox.left + 0.5f, geom.rowBox.top + 0.5f,
                                                                       geom.rowBox.left + geom.rowBox.width - 0.5f,
                                                                       geom.rowBox.top + geom.rowBox.height - 0.5f),
                                                                 std::max(8.f, rowRad - 0.5f),
                                                                 std::max(8.f, rowRad - 0.5f)),
                                                     ink.Get(), 1.f);
                        }

                        unsigned stColor = apple_hig::kSystemBlue;
                        if (item.status == L"awaiting_approval")
                            stColor = apple_hig::kSystemOrange;
                        else if (item.status == L"completed")
                            stColor = apple_hig::kSystemGreen;
                        else if (item.status == L"failed")
                            stColor = apple_hig::kSystemRed;
                        else if (item.status == L"idle")
                            stColor = 0x8e8e93u;
                        ink->SetColor(ColorF(stColor));
                        ink->SetOpacity(ea);
                        dc->FillEllipse(Ellipse(Point2F(29.f, ry + 14.5f), 3.8f, 3.8f), ink.Get());

                        std::wstring leftTitle = item.title.empty() ? item.source : item.title;
                        if (!item.awaitingApproval && !item.stage.empty()) leftTitle += L" · " + item.stage;
                        drawCachedText(67u + static_cast<unsigned>(row) * 2u, leftTitle, 12.f,
                                       item.unread ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM, 40.f,
                                       ry + 1.5f, geom.textMaxWidth, 14.5f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu,
                                       ea);

                        std::wstring sub;
                        if (item.awaitingApproval) {
                            if (!item.approvalCommand.empty()) {
                                sub = i18n::trFormat("island.card.aiSession.approvalPrefix", L"待审批: {cmd}",
                                                     {{L"cmd", item.approvalCommand}});
                            } else if (!item.approvalPrompt.empty()) {
                                sub = item.approvalPrompt;
                            } else if (!item.stage.empty()) {
                                sub = item.stage;
                            } else {
                                sub = i18n::trFormat("island.card.aiSession.waitingConfirm", L"{source} · 等待确认",
                                                     {{L"source", item.source}});
                            }
                        } else {
                            sub = item.source;
                            if (!item.model.empty()) sub += L" · " + item.model;
                            if (!item.elapsedText.empty()) sub += L" · " + item.elapsedText;
                            if (!item.tokenSummary.empty() && item.tokenSummary != L"0 tok")
                                sub += L" · " + item.tokenSummary;
                            if (!item.quotaSummary.empty()) sub += L" · " + item.quotaSummary;
                        }
                        drawCachedText(68u + static_cast<unsigned>(row) * 2u, sub, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                                       40.f, ry + 15.5f, geom.textMaxWidth, 12.5f, DWRITE_TEXT_ALIGNMENT_LEADING,
                                       item.awaitingApproval ? apple_hig::kSystemOrange : apple_hig::kTextSecondary,
                                       ea * (item.awaitingApproval ? 0.95f : 0.78f), true);

                        auto drawRowBtn = [&](const Box& b, unsigned slot, const std::wstring& lbl, unsigned baseRgb,
                                              bool isHot, bool isPressed, uint64_t actionSlot,
                                              double pressedScale =
                                                  island_interaction::ButtonPressSpring::kPillPressedScale) {
                            drawRowCapsuleButton(b, slot, lbl, baseRgb, isHot, isPressed, ea, origin,
                                                 rowButtonSpringKey(1, row, actionSlot), pressedScale);
                        };

                        if (item.awaitingApproval) {
                            const bool approveHot = hotAction == ActivityLayout::AiSessionRowAction::approve;
                            const bool rejectHot = hotAction == ActivityLayout::AiSessionRowAction::reject;
                            drawRowBtn(geom.approveBox, 73u + static_cast<unsigned>(row),
                                       i18n::tr("island.card.aiSession.btn.approve", L"批准"), apple_hig::kSystemGreen,
                                       approveHot, approveHot && frame.pressed == Control::aiSessionRowApprove, 0);
                            drawRowBtn(geom.rejectBox, 76u + static_cast<unsigned>(row),
                                       i18n::tr("island.card.aiSession.btn.reject", L"拒绝"), apple_hig::kSystemRed,
                                       rejectHot, rejectHot && frame.pressed == Control::aiSessionRowReject, 1);
                        }
                        if (item.canFocus) {
                            const bool focusHot = hotAction == ActivityLayout::AiSessionRowAction::focus;
                            drawRowBtn(geom.focusBox, 84u + static_cast<unsigned>(row),
                                       i18n::tr("island.card.aiSession.btn.focus", L"跳转"), apple_hig::kSystemBlue,
                                       focusHot, focusHot && frame.pressed == Control::aiSessionRowFocus, 2);
                        }
                        if (geom.dismissBox.width > 0.f) {
                            const bool dismissHot = hotAction == ActivityLayout::AiSessionRowAction::dismiss;
                            drawRowBtn(geom.dismissBox, 87u + static_cast<unsigned>(row), L"×",
                                       dismissHot ? apple_hig::kSystemRed : apple_hig::kSecondaryCapsuleHoverBg,
                                       dismissHot, dismissHot && frame.pressed == Control::aiSessionRowDismiss, 3,
                                       island_interaction::ButtonPressSpring::kClosePressedScale);
                        }
                    }
                }

                // Apple HIG 交互克制：展开卡片底部精简为 2 个核心直达按钮（点击卡片主体或行直达终端/IDE）
                const auto btns = ActivityLayout::coreTwoButtons(w, h);
                const auto bottomTarget = resolveAiSessionBottomTarget(card);
                if (bottomTarget.mode == AiSessionBottomMode::approval) {
                    drawPillButton(btns[0], true, frame.hover == Control::primary, frame.pressed == Control::primary,
                                   i18n::tr("island.card.aiSession.btn.approve", L"批准"), 81, ea, origin,
                                   apple_hig::kExpandedButtonFontDip, apple_hig::kSystemGreen);
                    drawPillButton(btns[1], true, frame.hover == Control::auxiliary,
                                   frame.pressed == Control::auxiliary,
                                   i18n::tr("island.card.aiSession.btn.reject", L"拒绝"), 82, ea, origin,
                                   apple_hig::kExpandedButtonFontDip, apple_hig::kSystemRed);
                } else if (bottomTarget.mode == AiSessionBottomMode::focus) {
                    drawPillButton(btns[0], true, frame.hover == Control::primary, frame.pressed == Control::primary,
                                   i18n::tr("island.card.aiSession.btn.focusIde", L"跳转终端/IDE"), 81, ea, origin,
                                   13.f, apple_hig::kSystemBlue);
                    drawPillButton(
                        btns[1], false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary,
                        i18n::tr("island.card.aiSession.btn.markAllRead", L"全部已读"), 82, ea, origin, 13.f);
                } else {
                    drawPillButton(btns[0], true, frame.hover == Control::primary, frame.pressed == Control::primary,
                                   i18n::tr("island.card.aiSession.btn.markAllRead", L"全部已读"), 81, ea, origin, 13.f,
                                   apple_hig::kSystemBlue);
                    drawPillButton(btns[1], false, frame.hover == Control::auxiliary,
                                   frame.pressed == Control::auxiliary,
                                   i18n::tr("island.card.aiSession.btn.refresh", L"刷新会话"), 82, ea, origin, 13.f);
                }
            }
            return;
        }

        // ============ 5C. IM 消息聚合展开卡（微信 / QQ / 钉钉 / 飞书 / Discord / Telegram） ============
        if (card.card == Card::im) {
            if (ea > 0.05f) {
                std::wstring hdr = i18n::trFormat("island.card.im.header", L"IM 消息聚合 · {count} 未读",
                                                  {{L"count", std::to_wstring(card.imTotalUnread)}});
                if (card.imPrivacyMode) hdr += i18n::tr("island.card.im.privacyMode", L" · 隐私模式");
                if (!card.imFeedback.empty()) hdr += L" · " + card.imFeedback;
                drawCachedText(65, hdr, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.f, 12.f, w - 64.f, 20.f,
                               DWRITE_TEXT_ALIGNMENT_LEADING, apple_hig::kTextSecondary, headerAlpha * 0.88f);

                if (card.imRows.empty()) {
                    drawCachedText(67,
                                   i18n::tr("island.card.im.empty",
                                            L"暂无未读 IM 消息 · 支持微信 / QQ / 钉钉 / 飞书 / Discord / Telegram"),
                                   12.f, DWRITE_FONT_WEIGHT_NORMAL, 20.f, 64.f, w - 40.f, 24.f,
                                   DWRITE_TEXT_ALIGNMENT_CENTER, apple_hig::kTextSecondary, ea * 0.72f);
                } else {
                    int total = static_cast<int>(card.imRows.size());
                    int maxScroll = std::max(0, total - 3);
                    int start = std::clamp(frame.imScroll, 0, maxScroll);
                    int visible = std::min(3, total - start);
                    for (int row = 0; row < visible; ++row) {
                        const auto& item = card.imRows[static_cast<size_t>(start + row)];
                        const auto geom = ActivityLayout::imRowGeometry(w, row, item.unreadCount > 0, pills);
                        const float ry = geom.rowBox.top;
                        const bool hot = frame.imHoverRow == row;
                        const auto hotAction = hot ? frame.imHoverAction : ActivityLayout::ImRowAction::none;

                        unsigned srcColor = apple_hig::kImWechatRgb;
                        if (item.sourceKey == L"qq")
                            srcColor = apple_hig::kImQqRgb;
                        else if (item.sourceKey == L"dingtalk")
                            srcColor = apple_hig::kImDingtalkRgb;
                        else if (item.sourceKey == L"telegram")
                            srcColor = apple_hig::kImTelegramRgb;
                        else if (item.sourceKey == L"feishu")
                            srcColor = apple_hig::kImFeishuRgb;
                        else if (item.sourceKey == L"discord")
                            srcColor = apple_hig::kImDiscordRgb;

                        ink->SetColor(ColorF(hot ? apple_hig::kRowSurfaceHoverBg : apple_hig::kRowSurfaceBg));
                        ink->SetOpacity(ea);
                        dc->FillRoundedRectangle(
                            RoundedRect(RectF(geom.rowBox.left, geom.rowBox.top, geom.rowBox.left + geom.rowBox.width,
                                              geom.rowBox.top + geom.rowBox.height),
                                        rowRad, rowRad),
                            ink.Get());

                        ink->SetColor(ColorF(srcColor));
                        ink->SetOpacity(ea);
                        dc->FillEllipse(Ellipse(Point2F(29.f, ry + 14.5f), 3.8f, 3.8f), ink.Get());

                        std::wstring leftTitle = L"[" + item.sourceLabel + L"] " + item.conversation;
                        if (item.unreadCount > 0) {
                            leftTitle += L" (" + std::to_wstring(item.unreadCount) + L")";
                        }
                        drawCachedText(67u + static_cast<unsigned>(row) * 2u, leftTitle, 12.f,
                                       item.unreadCount > 0 ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                                       40.f, ry + 1.5f, geom.textMaxWidth, 14.5f, DWRITE_TEXT_ALIGNMENT_LEADING,
                                       0xffffffu, ea);

                        drawCachedText(68u + static_cast<unsigned>(row) * 2u, item.preview, 10.5f,
                                       DWRITE_FONT_WEIGHT_MEDIUM, 40.f, ry + 15.5f, geom.textMaxWidth, 12.5f,
                                       DWRITE_TEXT_ALIGNMENT_LEADING,
                                       item.privacyMasked ? apple_hig::kSystemOrange : apple_hig::kTextSecondary,
                                       ea * (item.privacyMasked ? 0.92f : 0.78f));

                        auto drawImBtn = [&](const Box& b, unsigned slot, const std::wstring& lbl, unsigned baseRgb,
                                             bool isHot, bool isPressed, uint64_t actionSlot) {
                            drawRowCapsuleButton(b, slot, lbl, baseRgb, isHot, isPressed, ea, origin,
                                                 rowButtonSpringKey(2, row, actionSlot));
                        };

                        const bool focusHot = hotAction == ActivityLayout::ImRowAction::focus;
                        drawImBtn(geom.focusBox, 84u + static_cast<unsigned>(row),
                                  i18n::tr("island.card.im.btn.focus", L"跳转"), apple_hig::kSystemBlue, focusHot,
                                  focusHot && frame.pressed == Control::imRowFocus, 0);
                        if (geom.readBox.width > 0.f) {
                            const bool readHot = hotAction == ActivityLayout::ImRowAction::markRead;
                            drawImBtn(geom.readBox, 87u + static_cast<unsigned>(row),
                                      i18n::tr("island.card.im.btn.read", L"已读"), apple_hig::kSystemGreen, readHot,
                                      readHot && frame.pressed == Control::imRowMarkRead, 1);
                        }
                    }
                }

                // Apple HIG 交互克制：精简为 2 个核心直达按钮（点击任意行或卡片主体直达聊天窗口）
                const auto btns = ActivityLayout::coreTwoButtons(w, h);
                drawPillButton(btns[0], true, frame.hover == Control::primary, frame.pressed == Control::primary,
                               i18n::tr("island.card.im.btn.markAllRead", L"全部已读"), 81, ea, origin,
                               apple_hig::kExpandedButtonFontDip, apple_hig::kSystemBlue);
                drawPillButton(btns[1], false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary,
                               i18n::tr("island.card.im.btn.clearRead", L"清理已读"), 82, ea, origin,
                               apple_hig::kExpandedButtonFontDip);
            }
            return;
        }

        // ============ 6. 文件暂存台展开卡（OLE 双向拖拽暂存） ============
        if (card.card == Card::shelf && ea > 0.05f) {
            const bool isMove = (card.shelfMode == L"move");
            const bool dragHover = frame.shelfDragHover;
            const unsigned totalShelf = static_cast<unsigned>(card.shelfRows.size());
            const int shelfMaxScroll = totalShelf > 4u ? static_cast<int>(totalShelf - 4u) : 0;
            const int shelfStart = std::clamp(frame.shelfScroll, 0, shelfMaxScroll);
            const unsigned shelfVisible =
                totalShelf > 0u ? std::min<unsigned>(totalShelf - static_cast<unsigned>(shelfStart), 4u) : 0u;
            std::wstring header = i18n::trFormat(
                "island.card.shelf.header", L"文件暂存台 · {count}/{max}",
                {{L"count", std::to_wstring(card.shelfRows.size())}, {L"max", std::to_wstring(card.shelfMaxItems)}});
            if (!card.shelfStatus.empty()) header += L" · " + card.shelfStatus;
            const float headerMaxW = (!dragHover && shelfMaxScroll > 0) ? (w - 134.f) : (w - 66.f);
            drawCachedText(65, header, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.f, 12.f, std::max(60.f, headerMaxW),
                           20.f, DWRITE_TEXT_ALIGNMENT_LEADING,
                           dragHover ? apple_hig::kSystemBlue : apple_hig::kTextSecondary, headerAlpha * 0.88f);
            if (!dragHover && shelfMaxScroll > 0) {
                std::wstring rangeTxt = std::to_wstring(shelfStart + 1) + L"–" +
                                        std::to_wstring(shelfStart + static_cast<int>(shelfVisible)) + L" / " +
                                        std::to_wstring(totalShelf);
                drawCachedText(66, rangeTxt, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM, w - 118.f, 12.f, 68.f, 20.f,
                               DWRITE_TEXT_ALIGNMENT_TRAILING, apple_hig::kTextSecondary, headerAlpha * 0.82f);
            }

            if (dragHover || card.shelfRows.empty()) {
                const auto dropRect = RectF(18.f, 40.f, w - 18.f, h - 54.f);
                const float dropRad = apple_hig::concentricSubRadius(outerRad, apple_hig::kExpandedPaddingDip,
                                                                     dropRect.bottom - dropRect.top);
                ink->SetColor(ColorF(dragHover ? apple_hig::kSystemBlue : apple_hig::kRowSurfaceBg));
                ink->SetOpacity((dragHover ? 0.16f : 1.0f) * ea);
                dc->FillRoundedRectangle(RoundedRect(dropRect, dropRad, dropRad), ink.Get());
                ink->SetColor(ColorF(dragHover ? apple_hig::kSystemBlue : apple_hig::kInnerStrokeRgb));
                ink->SetOpacity((dragHover ? 0.92f : 0.14f) * ea);
                dc->DrawRoundedRectangle(RoundedRect(dropRect, dropRad, dropRad), ink.Get(), dragHover ? 1.8f : 1.0f);
                std::wstring prompt =
                    dragHover
                        ? (isMove
                               ? i18n::tr("island.card.shelf.dropMovePrompt", L"松开鼠标以暂存文件（当前默认：移动）")
                               : i18n::tr("island.card.shelf.dropCopyPrompt", L"松开鼠标以暂存文件（当前默认：复制）"))
                        : i18n::tr("island.card.shelf.emptyPrompt", L"拖入任意文件到此暂存，支持安全打开与拖出");
                drawCachedText(67, prompt, 13.f, DWRITE_FONT_WEIGHT_MEDIUM, 26.f,
                               dropRect.top + (dropRect.bottom - dropRect.top) * 0.5f - 10.f, w - 52.f, 22.f,
                               DWRITE_TEXT_ALIGNMENT_CENTER, dragHover ? 0xffffffu : apple_hig::kTextSecondary,
                               ea * (dragHover ? 1.f : 0.82f));
            } else {
                for (unsigned i = 0; i < shelfVisible; ++i) {
                    const unsigned realIdx = static_cast<unsigned>(shelfStart) + i;
                    const auto& row = card.shelfRows[realIdx];
                    const Box chip = ActivityLayout::shelfChipBox(w, h, i, shelfVisible);
                    const float chipRad = apple_hig::concentricSubRadius(outerRad, 26.f, chip.height);
                    const bool hovered = (frame.shelfHoverChip == static_cast<int>(realIdx));
                    ink->SetColor(ColorF(row.missing
                                             ? apple_hig::kSystemRed
                                             : (hovered ? apple_hig::kRowSurfaceHoverBg : apple_hig::kRowSurfaceBg)));
                    ink->SetOpacity((row.missing ? 0.22f : 1.0f) * ea);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(chip.left, chip.top, chip.left + chip.width, chip.top + chip.height), chipRad,
                                    chipRad),
                        ink.Get());

                    const unsigned dotCol = row.missing       ? apple_hig::kSystemRed
                                            : row.isDirectory ? apple_hig::kSystemBlue
                                                              : apple_hig::kSystemGreen;
                    ink->SetColor(ColorF(dotCol));
                    ink->SetOpacity(0.95f * ea);
                    dc->FillEllipse(Ellipse(Point2F(chip.left + 12.f, chip.top + chip.height * 0.5f), 3.5f, 3.5f),
                                    ink.Get());

                    const float textW = std::max(24.f, chip.width - 48.f);
                    drawCachedText(68u + i * 2u, row.displayName, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, chip.left + 22.f,
                                   chip.top + 3.f, textW, 15.f, DWRITE_TEXT_ALIGNMENT_LEADING,
                                   row.missing ? apple_hig::kSystemRed : 0xffffffu, ea);
                    std::wstring sub =
                        row.missing ? i18n::tr("island.card.shelf.fileMissing", L"文件已缺失") : row.sizeText;
                    drawCachedText(69u + i * 2u, sub, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM, chip.left + 22.f,
                                   chip.top + 18.f, textW, 13.f, DWRITE_TEXT_ALIGNMENT_LEADING,
                                   row.missing ? apple_hig::kSystemRed : apple_hig::kTextSecondary, ea * 0.78f);

                    const Box rm = ActivityLayout::shelfChipRemoveBox(chip);
                    const bool rmHot = hovered && frame.hover == Control::shelfItemRemove;
                    const bool rmPressed = hovered && frame.pressed == Control::shelfItemRemove;
                    drawRowCloseGlyphButton(rm, rmHot, rmPressed, 0xffffffu, 0.16f, 0.28f, 9.f, hovered ? 0.76f : 0.38f,
                                            0.96f, 1.0f, 3.5f, 1.3f, ea, origin,
                                            rowButtonSpringKey(3, static_cast<int>(i), 0));
                }
                if (shelfMaxScroll > 0) {
                    const float trackTop = 40.f;
                    const float trackH = std::max(34.f, (h - 54.f) - trackTop);
                    const float thumbH = std::max(16.f, trackH * 4.f / static_cast<float>(totalShelf));
                    const float thumbY = trackTop + (trackH - thumbH) * (static_cast<float>(shelfStart) /
                                                                         static_cast<float>(shelfMaxScroll));
                    ink->SetColor(ColorF(ColorF::White));
                    ink->SetOpacity(0.32f * ea);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(w - 8.f, thumbY, w - 5.5f, thumbY + thumbH), 1.25f, 1.25f), ink.Get());
                }
            }

            // Apple HIG 交互克制：精简为 2 个核心直达按钮（拖出全部 + 清空）
            const auto btns = ActivityLayout::shelfButtons(w, h);
            drawPillButton(btns[0].second, !card.shelfRows.empty(), frame.hover == Control::shelfDragAll,
                           frame.pressed == Control::shelfDragAll,
                           card.shelfRows.size() > 4
                               ? i18n::trFormat("island.card.shelf.btn.dragAllCount", L"拖出全部({count})",
                                                {{L"count", std::to_wstring(card.shelfRows.size())}})
                               : i18n::tr("island.card.shelf.btn.dragAll", L"拖出全部"),
                           83, ea, origin, apple_hig::kExpandedButtonFontDip, apple_hig::kSystemBlue);
            drawPillButton(btns[1].second, false, frame.hover == Control::shelfClear,
                           frame.pressed == Control::shelfClear, i18n::tr("island.card.shelf.btn.clear", L"清空"), 84,
                           ea, origin, apple_hig::kExpandedButtonFontDip);
            (void)containerRad;
            return;
        }

        // ============ 7. 剪贴板历史活动岛展开卡（搜索、置顶、单条删除与一键清空） ============
        if (card.card == Card::clipboard && ea > 0.05f) {
            // Header row
            const auto pauseBox = ActivityLayout::clipboardPauseBox(w, pills);
            const auto clearBox = ActivityLayout::clipboardClearBox(w, pills);
            drawCachedText(49, i18n::tr("island.card.clipboard.title", L"剪贴板"), 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                           18.f, 12.f, 76.f, 22.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha);
            const bool hasClipError = !card.clipboardFeedback.empty();
            std::wstring statusTxt =
                hasClipError ? card.clipboardFeedback
                             : (card.clipboardPaused
                                    ? i18n::tr("island.card.clipboard.paused", L"已暂停")
                                    : (i18n::trFormat("island.card.clipboard.count", L"{count} 条",
                                                      {{L"count", std::to_wstring(card.clipboardTotalCount)}}) +
                                       (card.clipboardPinnedCount > 0
                                            ? i18n::trFormat("island.card.clipboard.pinnedSuffix", L" · 置顶 {count}",
                                                             {{L"count", std::to_wstring(card.clipboardPinnedCount)}})
                                            : L"")));
            const float statusX = 96.f;
            const float statusW = std::max(40.f, pauseBox.left - statusX - 6.f);
            drawCachedText(50, statusTxt, 11.f, hasClipError ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                           statusX, 12.f, statusW, 22.f, DWRITE_TEXT_ALIGNMENT_LEADING,
                           hasClipError ? apple_hig::kSystemRed : (card.clipboardPaused ? 0xf59e0bu : 0x9aa4b2u),
                           headerAlpha);
            drawPillButton(pauseBox, card.clipboardPaused, frame.hover == Control::clipboardPause,
                           frame.pressed == Control::clipboardPause,
                           card.clipboardPaused ? i18n::tr("island.card.clipboard.btn.resume", L"恢复")
                                                : i18n::tr("island.card.clipboard.btn.pause", L"暂停"),
                           51, headerAlpha, origin, 10.5f);
            drawPillButton(clearBox, false, frame.hover == Control::clipboardClear,
                           frame.pressed == Control::clipboardClear,
                           i18n::tr("island.card.clipboard.btn.clear", L"清空"), 52, headerAlpha, origin, 10.5f);

            // Search bar
            auto sb = ActivityLayout::clipboardSearchBox(w);
            const bool searchFocused = frame.clipboardSearchActive;
            const bool searchHot = frame.hover == Control::clipboardSearch || searchFocused;
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity((searchFocused ? 0.14f : (searchHot ? 0.11f : 0.08f)) * ea);
            dc->FillRoundedRectangle(
                RoundedRect(RectF(sb.left, sb.top, sb.left + sb.width, sb.top + sb.height), 9.f, 9.f), ink.Get());
            ink->SetColor(ColorF(searchFocused ? 0x38bdf8u : 0xffffffu));
            ink->SetOpacity((searchFocused ? 0.85f : 0.16f) * ea);
            dc->DrawRoundedRectangle(
                RoundedRect(RectF(sb.left + 0.5f, sb.top + 0.5f, sb.left + sb.width - 0.5f, sb.top + sb.height - 0.5f),
                            8.5f, 8.5f),
                ink.Get(), searchFocused ? 1.2f : 0.8f);
            // Magnifier glyph
            ink->SetColor(ColorF(searchFocused ? 0x38bdf8u : 0x9aa4b2u));
            ink->SetOpacity(0.9f * ea);
            dc->DrawEllipse(Ellipse(Point2F(sb.left + 13.f, sb.top + 12.f), 4.2f, 4.2f), ink.Get(), 1.3f);
            dc->DrawLine(Point2F(sb.left + 16.2f, sb.top + 15.2f), Point2F(sb.left + 19.2f, sb.top + 18.2f), ink.Get(),
                         1.3f);
            const D2D1_RECT_F textRc = RectF(sb.left + 25.f, sb.top, sb.left + sb.width - 9.f, sb.top + sb.height);
            const float availW = std::max(40.f, textRc.right - textRc.left);
            const size_t caretPos = std::min(frame.clipboardCaret, frame.clipboardQuery.size());
            std::wstring displayed;
            if (frame.clipboardComposition.empty()) {
                displayed = frame.clipboardQuery;
            } else {
                displayed.reserve(frame.clipboardQuery.size() + frame.clipboardComposition.size());
                displayed.append(frame.clipboardQuery, 0, caretPos);
                displayed.append(frame.clipboardComposition);
                displayed.append(frame.clipboardQuery, caretPos, std::wstring::npos);
            }
            if (displayed.empty()) {
                std::wstring searchPlaceholder;
                unsigned placeholderColor = 0x8d97a6u;
                if (searchFocused) {
                    searchPlaceholder =
                        i18n::tr("island.card.clipboard.searchActive", L"输入关键词过滤… (Enter 复制 · Esc 退出)");
                    placeholderColor = 0xb0bac8u;
                } else {
                    searchPlaceholder = i18n::tr("island.card.clipboard.searchPlaceholder", L"搜索剪贴板…");
                    if (!card.clipboardHotkey.empty()) searchPlaceholder += L" (" + card.clipboardHotkey + L")";
                }
                drawCachedText(53, searchPlaceholder, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, textRc.left, textRc.top, availW,
                               sb.height, DWRITE_TEXT_ALIGNMENT_LEADING, placeholderColor, ea);
                if (searchFocused) {
                    ink->SetColor(ColorF(0x38bdf8u));
                    ink->SetOpacity(ea);
                    dc->DrawLine(Point2F(textRc.left + 1.f, textRc.top + 5.f),
                                 Point2F(textRc.left + 1.f, textRc.bottom - 5.f), ink.Get(), 1.5f);
                }
            } else {
                const float prefixW =
                    measureSingleLineWidthDip(std::wstring_view(frame.clipboardQuery).substr(0, caretPos), 11.5f);
                const float compW = measureSingleLineWidthDip(frame.clipboardComposition, 11.5f);
                const float fullW = measureSingleLineWidthDip(displayed, 11.5f);
                const float caretOffset = prefixW + compW;
                const float scrollX = (caretOffset > availW - 4.f) ? (caretOffset - (availW - 4.f)) : 0.f;
                dc->PushAxisAlignedClip(textRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                if (searchFocused && frame.clipboardSelectAll && !frame.clipboardQuery.empty()) {
                    ink->SetColor(ColorF(0x38bdf8u));
                    ink->SetOpacity(0.30f * ea);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(textRc.left - scrollX, textRc.top + 4.f, textRc.left - scrollX + fullW + 2.f,
                                          textRc.bottom - 4.f),
                                    4.f, 4.f),
                        ink.Get());
                }
                ComPtr<IDWriteTextFormat> searchFmt;
                if (write &&
                    SUCCEEDED(write->CreateTextFormat(familyOf(displayed), collection.Get(), DWRITE_FONT_WEIGHT_NORMAL,
                                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f,
                                                      i18n::dwriteLocale(), &searchFmt))) {
                    searchFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    searchFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    searchFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    const D2D1_RECT_F scrolledRc =
                        RectF(textRc.left - scrollX, textRc.top, textRc.right + 4096.f, textRc.bottom);
                    ink->SetColor(ColorF(0xffffffu));
                    ink->SetOpacity(ea);
                    dc->DrawTextW(displayed.c_str(), static_cast<UINT32>(displayed.size()), searchFmt.Get(), scrolledRc,
                                  ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                }
                if (!frame.clipboardComposition.empty()) {
                    const float ux0 = textRc.left + prefixW - scrollX;
                    const float ux1 = ux0 + compW;
                    const float uy = textRc.bottom - 5.f;
                    ink->SetColor(ColorF(0x38bdf8u));
                    ink->SetOpacity(0.92f * ea);
                    dc->DrawLine(Point2F(ux0, uy), Point2F(ux1, uy), ink.Get(), 1.5f);
                }
                if (searchFocused && !frame.clipboardSelectAll) {
                    const float caretX = textRc.left + caretOffset - scrollX;
                    ink->SetColor(ColorF(0x38bdf8u));
                    ink->SetOpacity(ea);
                    dc->DrawLine(Point2F(caretX, textRc.top + 5.f), Point2F(caretX, textRc.bottom - 5.f), ink.Get(),
                                 1.5f);
                }
                dc->PopAxisAlignedClip();
            }

            // Live filter entries
            std::vector<size_t> filtered;
            filtered.reserve(card.clipboardRows.size());
            std::wstring_view q = frame.clipboardQuery;
            while (!q.empty() && (q.front() == L' ' || q.front() == L'\t'))
                q.remove_prefix(1);
            while (!q.empty() && (q.back() == L' ' || q.back() == L'\t'))
                q.remove_suffix(1);
            for (size_t i = 0; i < card.clipboardRows.size(); ++i) {
                const auto& r = card.clipboardRows[i];
                if (q.empty() || clipboardContainsInsensitive(r.preview, q) ||
                    clipboardContainsInsensitive(r.searchText, q) || clipboardContainsInsensitive(r.sourceApp, q) ||
                    clipboardContainsInsensitive(r.badge, q)) {
                    filtered.push_back(i);
                }
            }

            const int total = static_cast<int>(filtered.size());
            if (total == 0) {
                std::wstring emptyMsg =
                    card.clipboardRows.empty()
                        ? i18n::tr("island.card.clipboard.empty", L"暂无剪贴板记录，复制文本、图片或文件即可自动收纳")
                        : i18n::tr("island.card.clipboard.noMatch", L"没有匹配的剪贴板记录");
                drawCachedText(54, emptyMsg, 12.f, DWRITE_FONT_WEIGHT_NORMAL, 18.f,
                               ActivityLayout::clipboardListTop + 26.f, w - 36.f, 26.f, DWRITE_TEXT_ALIGNMENT_CENTER,
                               0x8d97a6u, ea);
                return;
            }

            const int maxScroll = std::max(0, total - ActivityLayout::clipboardVisibleRows);
            const int start = std::clamp(frame.clipboardScroll, 0, maxScroll);
            const int visible = std::min(ActivityLayout::clipboardVisibleRows, total - start);
            for (int row = 0; row < visible; ++row) {
                const auto& item = card.clipboardRows[filtered[static_cast<size_t>(start + row)]];
                const float ry = ActivityLayout::clipboardListTop + row * ActivityLayout::clipboardRowHeight;
                const bool hovered = (frame.clipboardHoverRow == row);
                const bool selectedRow = (frame.clipboardSearchActive && frame.clipboardSelectedRow == start + row);
                if (hovered || selectedRow) {
                    ink->SetColor(ColorF(selectedRow ? 0x38bdf8u : 0xffffffu));
                    ink->SetOpacity((selectedRow ? 0.16f : 0.09f) * ea);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(16.f, ry + 1.f, w - 16.f, ry + ActivityLayout::clipboardRowHeight - 1.f), 8.f,
                                    8.f),
                        ink.Get());
                } else if (row > 0) {
                    ink->SetColor(ColorF(ColorF::White));
                    ink->SetOpacity(0.07f * ea);
                    dc->DrawLine(Point2F(54.f, ry), Point2F(w - 18.f, ry), ink.Get(), 0.7f);
                }

                // Left format badge or image thumbnail
                const float rowAlpha = item.restorable ? ea : (ea * 0.52f);
                bool drewThumb = false;
                if (item.kind == ClipboardKind::image && item.thumbnailBgra && item.thumbnailWidth > 0 &&
                    item.thumbnailHeight > 0 &&
                    item.thumbnailBgra->size() >= static_cast<size_t>(item.thumbnailWidth) * item.thumbnailHeight * 4) {
                    auto& slot = clipThumbs[static_cast<size_t>(row)];
                    if (slot.id != item.id || !slot.bitmap) {
                        slot.bitmap.Reset();
                        slot.id = item.id;
                        D2D1_BITMAP_PROPERTIES1 props =
                            BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                              PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                        dc->CreateBitmap(SizeU(item.thumbnailWidth, item.thumbnailHeight), item.thumbnailBgra->data(),
                                         item.thumbnailWidth * 4, props, &slot.bitmap);
                    }
                    if (slot.bitmap) {
                        dc->DrawBitmap(slot.bitmap.Get(), RectF(22.f, ry + 5.f, 44.f, ry + 25.f), rowAlpha,
                                       D2D1_INTERPOLATION_MODE_LINEAR);
                        drewThumb = true;
                    }
                }
                if (!drewThumb) {
                    unsigned badgeCol =
                        !item.restorable ? 0x8d97a6u
                                         : (item.kind == ClipboardKind::image
                                                ? pal.accentLilac
                                                : (item.kind == ClipboardKind::files ? pal.accentMint : pal.accentSky));
                    ink->SetColor(ColorF(badgeCol));
                    ink->SetOpacity(0.18f * rowAlpha);
                    dc->FillRoundedRectangle(RoundedRect(RectF(20.f, ry + 6.f, 50.f, ry + 24.f), 6.f, 6.f), ink.Get());
                    drawCachedText(static_cast<unsigned>(40 + row * 3), item.badge, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                   20.f, ry + 6.f, 30.f, 18.f, DWRITE_TEXT_ALIGNMENT_CENTER, badgeCol, rowAlpha);
                }

                // Preview text + timestamp or unavailable badge
                const float textLeft = drewThumb ? 50.f : 56.f;
                const float rightBadgeW = item.restorable ? 36.f : 56.f;
                const float rightBadgeX = w - 68.f - rightBadgeW;
                drawCachedText(static_cast<unsigned>(41 + row * 3), item.preview, 12.f,
                               item.pinned ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, textLeft, ry,
                               std::max(40.f, rightBadgeX - textLeft - 4.f), ActivityLayout::clipboardRowHeight,
                               DWRITE_TEXT_ALIGNMENT_LEADING, item.restorable ? 0xffffffu : 0x9aa4b2u, rowAlpha);
                if (!item.restorable) {
                    ink->SetColor(ColorF(0xf59e0bu));
                    ink->SetOpacity(0.20f * ea);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(rightBadgeX, ry + 6.f, rightBadgeX + rightBadgeW, ry + 24.f), 6.f, 6.f),
                        ink.Get());
                    drawCachedText(static_cast<unsigned>(42 + row * 3),
                                   i18n::tr("island.card.clipboard.unavailable", L"不可用"), 9.5f,
                                   DWRITE_FONT_WEIGHT_SEMI_BOLD, rightBadgeX, ry + 6.f, rightBadgeW, 18.f,
                                   DWRITE_TEXT_ALIGNMENT_CENTER, 0xfbbf24u, ea);
                } else if (!item.timeLabel.empty()) {
                    drawCachedText(static_cast<unsigned>(42 + row * 3), item.timeLabel, 10.f, DWRITE_FONT_WEIGHT_NORMAL,
                                   rightBadgeX, ry, rightBadgeW, ActivityLayout::clipboardRowHeight,
                                   DWRITE_TEXT_ALIGNMENT_TRAILING, 0x8d97a6u, ea, true);
                }

                // Pin button
                auto pinBox = ActivityLayout::clipboardPinBox(w, row);
                const bool pinHot = hovered && frame.clipboardHoverAction == Control::clipboardPin;
                const bool pinPressed = pinHot && frame.pressed == Control::clipboardPin;
                drawRowCapsuleButton(
                    pinBox, static_cast<unsigned>(55 + row * 2), item.pinned ? L"★" : L"☆",
                    item.pinned ? 0xf59e0bu : 0xffffffu, pinHot, pinPressed, ea, origin, rowButtonSpringKey(4, row, 0),
                    island_interaction::ButtonPressSpring::kClosePressedScale, 11.5f, 6.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    item.pinned ? 0xfbbf24u : (pinHot || pinPressed ? 0xffffffu : 0x8d97a6u), true,
                    item.pinned ? 0.22f : 0.f, item.pinned ? 0.30f : 0.14f, item.pinned ? 0.36f : 0.24f);

                // Delete button
                auto delBox = ActivityLayout::clipboardDeleteBox(w, row);
                const bool delHot = hovered && frame.clipboardHoverAction == Control::clipboardDelete;
                const bool delPressed = delHot && frame.pressed == Control::clipboardDelete;
                drawRowCapsuleButton(
                    delBox, static_cast<unsigned>(56 + row * 2), L"×", 0xef4444u, delHot, delPressed, ea, origin,
                    rowButtonSpringKey(4, row, 1), island_interaction::ButtonPressSpring::kClosePressedScale, 13.f, 6.f,
                    DWRITE_FONT_WEIGHT_MEDIUM, delPressed ? 0xffffffu : (delHot ? 0xfca5a5u : 0x8d97a6u), true, 0.f,
                    0.24f, 0.38f);
            }

            // Thin scrollbar when filtered items exceed visible rows
            if (maxScroll > 0) {
                float trackH = ActivityLayout::clipboardVisibleRows * ActivityLayout::clipboardRowHeight - 8.f;
                float thumbH = std::max(16.f, trackH * static_cast<float>(ActivityLayout::clipboardVisibleRows) /
                                                  static_cast<float>(total));
                float thumbY = ActivityLayout::clipboardListTop + 4.f +
                               (trackH - thumbH) * (static_cast<float>(start) / static_cast<float>(maxScroll));
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.32f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(w - 8.f, thumbY, w - 5.5f, thumbY + thumbH), 1.25f, 1.25f),
                                         ink.Get());
            }
            return;
        }
    }

    bool paint(const Frame& frame, unsigned& captured) {
        syncHighContrast(frame);
        const float targetOpacity = pal.highContrast ? 1.f : frame.activity->opacity;
        if (lastOpacity != targetOpacity) {
            check(visualEffect->SetOpacity(targetOpacity));
            check(composition->Commit());
            lastOpacity = targetOpacity;
        }
        render(frame);
        if (!captureDir.empty()) capture(frame, captured);
        // Keep music and karaoke on the existing vsync cadence, including the music satellite.
        const bool music = frame.activity->card == Card::music || (frame.dual && frame.activity->secondary == L"music");
        const HRESULT result = chain->Present(1, music ? 0 : DXGI_PRESENT_DO_NOT_WAIT);
        if (result == DXGI_ERROR_WAS_STILL_DRAWING) return false;
        check(result);
        return true;
    }

    unsigned resolveAccent(const Activity& card) const {
        if (card.colorSource == L"Custom") return card.seedColor;
        if (card.colorSource == L"System") {
            DWORD color = 0;
            BOOL opaque = FALSE;
            if (SUCCEEDED(DwmGetColorizationColor(&color, &opaque))) return color & 0xffffffu;
        }
        return extractedAccent;
    }

    static apple_hig::ActivityToneKind resolveCardTone(const Activity& card) noexcept {
        switch (card.card) {
        case Card::music:
            return apple_hig::ActivityToneKind::Music;
        case Card::aiSession:
            if (card.aiSessionApprovalCount > 0 || card.aiSessionStatus == L"awaiting_approval")
                return apple_hig::ActivityToneKind::AiApproval;
            if (card.aiSessionStatus == L"completed") return apple_hig::ActivityToneKind::AiCompleted;
            if (card.aiSessionStatus == L"failed") return apple_hig::ActivityToneKind::AiFailed;
            return apple_hig::ActivityToneKind::AiRunning;
        case Card::extension:
            if (card.id == L"calendar:reminder") {
                return card.displayProgress >= 0.8f ? apple_hig::ActivityToneKind::CalendarUrgent
                                                    : apple_hig::ActivityToneKind::CalendarNormal;
            }
            return apple_hig::ActivityToneKind::Plugin;
        case Card::im:
            if (!card.imRows.empty()) {
                const auto& sk = card.imRows.front().sourceKey;
                if (sk == L"qq") return apple_hig::ActivityToneKind::ImQq;
                if (sk == L"discord") return apple_hig::ActivityToneKind::ImDiscord;
                if (sk == L"telegram") return apple_hig::ActivityToneKind::ImTelegram;
                if (sk == L"dingtalk") return apple_hig::ActivityToneKind::ImDingtalk;
                if (sk == L"feishu") return apple_hig::ActivityToneKind::ImFeishu;
            }
            return apple_hig::ActivityToneKind::ImWechat;
        case Card::timer:
            return apple_hig::ActivityToneKind::Timer;
        case Card::shelf:
            return apple_hig::ActivityToneKind::Shelf;
        case Card::clipboard:
            return apple_hig::ActivityToneKind::Clipboard;
        case Card::quota:
            return apple_hig::ActivityToneKind::Quota;
        default:
            return apple_hig::ActivityToneKind::Neutral;
        }
    }

    static apple_hig::ActivityToneKind resolveSecondaryTone(const Activity& card) noexcept {
        const auto& task = card.secondary;
        if (task == L"music") return apple_hig::ActivityToneKind::Music;
        if (task.starts_with(L"timer:")) return apple_hig::ActivityToneKind::Timer;
        if (task == L"calendar:reminder") return apple_hig::ActivityToneKind::CalendarUrgent;
        if (task == L"aiSession")
            return card.aiSessionApprovalCount > 0 ? apple_hig::ActivityToneKind::AiApproval
                                                   : apple_hig::ActivityToneKind::AiRunning;
        if (task == L"im") return apple_hig::ActivityToneKind::ImWechat;
        if (task == L"shelf") return apple_hig::ActivityToneKind::Shelf;
        if (task == L"clipboard") return apple_hig::ActivityToneKind::Clipboard;
        if (task == L"quota") return apple_hig::ActivityToneKind::Quota;
        if (task.starts_with(L"pcard:") || task.starts_with(L"plugin:") || task.starts_with(L"api:"))
            return apple_hig::ActivityToneKind::Plugin;
        return apple_hig::ActivityToneKind::Neutral;
    }

    // G2 连续自由曲率超椭圆路径生成器（带两槽几何缓存，避免每帧重复 COM 堆分配）
    ComPtr<ID2D1PathGeometry> createSquircleGeometry(const D2D1_RECT_F& rect, float radius) {
        const float l = rect.left, t = rect.top, ri = rect.right, b = rect.bottom;
        for (auto& slot : squircleCache) {
            if (slot.geo && std::abs(slot.l - l) < 0.05f && std::abs(slot.t - t) < 0.05f &&
                std::abs(slot.r - ri) < 0.05f && std::abs(slot.b - b) < 0.05f && std::abs(slot.rad - radius) < 0.05f) {
                return slot.geo;
            }
        }
        auto geo = dotisle::geometry::createD2DSquircle<ComPtr<ID2D1PathGeometry>>(factory.Get(), rect, radius);
        if (!geo) return nullptr;
        squircleCache[1] = std::move(squircleCache[0]);
        squircleCache[0] = SquircleSlot{l, t, ri, b, radius, geo};
        return geo;
    }

    void paintShell(const D2D1_RECT_F& rect, float radius, const Activity& card, bool isPopup, bool isExpanded,
                    float age = 0.f, bool playing = false, const CrystalParams* crystalParams = nullptr,
                    bool hasCursor = false, float cursorX = 0.f, float cursorY = 0.f,
                    ID2D1Geometry* customGeo = nullptr,
                    std::optional<apple_hig::ActivityToneKind> toneOverride = std::nullopt) {
        const bool preserveExpandedMusic = isExpanded && card.card == Card::music && !toneOverride.has_value();
        if (!preserveExpandedMusic) {
            (void)hasCursor;
            (void)cursorX;
            (void)cursorY;
        }
        const unsigned accent = resolveAccent(card);
        const bool useCoverOverlay = (isExpanded && card.expandedCoverOverlay) ||
                                     (!isExpanded && card.coverBackground && card.acrylicCapsuleOpacity > 1.f);
        // Apple HIG：展开态与弹窗统一采用 G2 连续超椭圆（40-44px 圆角）；收起态与 Minimal 卫星为完整胶囊
        const bool useSquircle = !customGeo && (isExpanded || isPopup || (rect.bottom - rect.top) > 56.f);
        auto shell = RoundedRect(rect, radius, radius);
        ComPtr<ID2D1PathGeometry> squircle = useSquircle ? createSquircleGeometry(rect, radius) : nullptr;
        auto fillShellShape = [&](ID2D1Brush* brush) {
            if (!brush) return;
            if (customGeo)
                dc->FillGeometry(customGeo, brush);
            else if (squircle)
                dc->FillGeometry(squircle.Get(), brush);
            else
                dc->FillRoundedRectangle(shell, brush);
        };
        auto drawShellBorder = [&](ID2D1Brush* brush, float strokeW, float inset = 0.f) {
            if (!brush) return;
            if (customGeo) {
                dc->DrawGeometry(customGeo, brush, strokeW);
            } else if (squircle) {
                if (inset > 0.f) {
                    auto inner = createSquircleGeometry(
                        RectF(rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset),
                        std::max(0.f, radius - inset));
                    if (inner) dc->DrawGeometry(inner.Get(), brush, strokeW);
                } else {
                    dc->DrawGeometry(squircle.Get(), brush, strokeW);
                }
            } else {
                auto rr =
                    RoundedRect(RectF(rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset),
                                std::max(0.f, radius - inset), std::max(0.f, radius - inset));
                dc->DrawRoundedRectangle(rr, brush, strokeW);
            }
        };
        auto makeClipGeometry = [&]() -> ComPtr<ID2D1Geometry> {
            if (customGeo) {
                ComPtr<ID2D1Geometry> g(customGeo);
                return g;
            }
            if (squircle) return squircle;
            return getRoundedRectGeo(shellClipCache, rect, radius);
        };
        auto monetDarkTone = [](unsigned rgb, float targetL, float satFloor, float satCeil) -> unsigned {
            float r = ((rgb >> 16) & 0xffu) / 255.f;
            float g = ((rgb >> 8) & 0xffu) / 255.f;
            float b = (rgb & 0xffu) / 255.f;
            float mx = std::max({r, g, b}), mn = std::min({r, g, b});
            float d = mx - mn;
            float l = (mx + mn) * 0.5f;
            float h = 0.f, s = 0.f;
            if (d > 1e-4f) {
                s = l > 0.5f ? d / (2.f - mx - mn) : d / (mx + mn);
                if (mx == r)
                    h = std::fmod((g - b) / d + (g < b ? 6.f : 0.f), 6.f) / 6.f;
                else if (mx == g)
                    h = ((b - r) / d + 2.f) / 6.f;
                else
                    h = ((r - g) / d + 4.f) / 6.f;
            }
            float ns = (d > 0.04f) ? std::clamp(s * 0.92f + 0.10f, satFloor, satCeil) : 0.06f;
            float nl = std::clamp(targetL, 0.04f, 0.85f);
            auto hue2rgb = [](float p, float q, float t) {
                if (t < 0.f) t += 1.f;
                if (t > 1.f) t -= 1.f;
                if (t < 1.f / 6.f) return p + (q - p) * 6.f * t;
                if (t < 0.5f) return q;
                if (t < 2.f / 3.f) return p + (q - p) * (2.f / 3.f - t) * 6.f;
                return p;
            };
            float q = nl < 0.5f ? nl * (1.f + ns) : nl + ns - nl * ns;
            float p = 2.f * nl - q;
            auto toU8 = [](float v) -> unsigned {
                return static_cast<unsigned>(std::clamp(std::lround(v * 255.f), 0l, 255l));
            };
            return (toU8(hue2rgb(p, q, h + 1.f / 3.f)) << 16) | (toU8(hue2rgb(p, q, h)) << 8) |
                   toU8(hue2rgb(p, q, h - 1.f / 3.f));
        };
        const unsigned monetGlow = monetDarkTone(accent, 0.58f, 0.52f, 0.82f);

        // 岛周围的克制外部光效（仅在显式开启音乐/计时/更新光效时显示）
        const bool classicIslandShell = !isPopup && (rect.bottom - rect.top) >= 36.f;
        auto glowStroke = [&](ID2D1Brush* brush, float expand, float stroke, float opacity) {
            if (squircle || customGeo) {
                brush->SetOpacity(opacity * 0.55f);
                drawShellBorder(brush, 2.f * expand + stroke);
            } else {
                brush->SetOpacity(opacity);
                drawShellBorder(brush, stroke, -expand);
            }
        };
        const bool motionAllowed = card.animation && !card.persistent.reducedMotion;
        const bool glowActive = classicIslandShell && ((card.card == Card::music && card.musicGlow && playing) ||
                                                       (card.card == Card::timer && card.timerGlow && card.running));
        if (glowActive) {
            float pulse = !motionAllowed
                              ? 0.65f
                              : ((card.card == Card::music && card.musicGlowMode == L"Rhythm")
                                     ? (0.28f + 0.72f * std::clamp(0.55f * std::abs(std::sin(age * 6.4f)) +
                                                                       0.45f * std::abs(std::sin(age * 10.7f + 0.9f)),
                                                                   0.f, 1.f))
                                     : (0.35f + 0.65f * (0.5f + 0.5f * std::sin(age * 2.0f))));
            ink->SetColor(ColorF(monetGlow));
            for (int step = 7; step >= 0; --step) {
                float t = step / 7.f;
                float expand = (0.6f + t * 8.4f) * (0.88f + 0.16f * pulse);
                float strokeW = 1.4f + t * 2.6f;
                float alpha = (0.42f * std::exp(-t * 2.5f)) * pulse;
                glowStroke(ink.Get(), expand, strokeW, alpha);
            }
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        }
        if (classicIslandShell && card.updateGlow) {
            float cx = (rect.left + rect.right) * 0.5f;
            float cy = (rect.top + rect.bottom) * 0.5f;
            float halfSpan = std::max(rect.right - rect.left, rect.bottom - rect.top) * 0.56f;
            constexpr double turn = 6.283185307179586;
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            float ang = card.animation && !card.persistent.reducedMotion
                            ? static_cast<float>(std::fmod(std::chrono::duration<double>(now).count() * 2.2, turn))
                            : 0.f;
            float dx = std::cos(ang) * halfSpan, dy = std::sin(ang) * halfSpan;
            if (!updateGradient) {
                ComPtr<ID2D1GradientStopCollection> rbStops;
                const D2D1_GRADIENT_STOP rbs[] = {
                    {0.00f, ColorF(0xff5f6du, 1.0f)}, {0.20f, ColorF(0xffc371u, 1.0f)},
                    {0.40f, ColorF(0x38ef7du, 1.0f)}, {0.60f, ColorF(0x36d1dcu, 1.0f)},
                    {0.80f, ColorF(0x5b86e5u, 1.0f)}, {1.00f, ColorF(0xc471f5u, 1.0f)},
                };
                if (SUCCEEDED(dc->CreateGradientStopCollection(rbs, ARRAYSIZE(rbs), &rbStops)))
                    dc->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(), Point2F(1.f, 0.f)),
                                                  rbStops.Get(), &updateGradient);
            }
            if (updateGradient) {
                updateGradient->SetStartPoint(Point2F(cx - dx, cy - dy));
                updateGradient->SetEndPoint(Point2F(cx + dx, cy + dy));
                for (int step = 5; step >= 0; --step) {
                    float t = step / 5.f;
                    glowStroke(updateGradient.Get(), 0.8f + t * 6.5f, 1.5f + t * 2.2f, 0.55f * std::exp(-t * 2.4f));
                }
            }
        }

        if (pal.highContrast) {
            // Windows High Contrast: disable translucency, gradients, sheen, and backdrop overlays.
            ink->SetColor(ColorF(pal.surfaceBg));
            ink->SetOpacity(1.f);
            fillShellShape(ink.Get());
            ink->SetColor(ColorF(pal.surfaceBorder));
            ink->SetOpacity(1.f);
            drawShellBorder(ink.Get(), 1.5f / scale, 0.f);
            ink->SetColor(ColorF(pal.textPrimary));
            ink->SetOpacity(1.f);
            return;
        }

        if (preserveExpandedMusic) {
            // 100% 保留基线 aa5c6e6 灵动岛展开态音乐卡片（Expanded Music Card）原有材质、莫奈、封面叠层、涟漪与悬停光学边
            const auto& activeMat = isPopup ? card.popupMaterial : card.islandMaterial;
            const bool isLightField = activeMat == L"LightField";
            const bool isAcrylic = activeMat == L"AcrylicClassic" || activeMat == L"LiquidGlass";
            const bool allowContentMonet = (card.colorSource != L"Content") || (lastArt != nullptr);
            const bool useMonet = allowContentMonet && card.expandedMonet;
            auto makeGrad = [&](std::initializer_list<D2D1_GRADIENT_STOP> stops) -> ComPtr<ID2D1LinearGradientBrush> {
                ComPtr<ID2D1GradientStopCollection> coll;
                ComPtr<ID2D1LinearGradientBrush> brush;
                if (SUCCEEDED(
                        dc->CreateGradientStopCollection(stops.begin(), static_cast<UINT32>(stops.size()), &coll))) {
                    dc->CreateLinearGradientBrush(
                        LinearGradientBrushProperties(Point2F(rect.left, rect.top), Point2F(rect.left, rect.bottom)),
                        coll.Get(), &brush);
                }
                return brush;
            };
            auto mixColor = [](unsigned baseRgb, unsigned tintRgb, float t) -> unsigned {
                auto ch = [&](int shift) -> unsigned {
                    float a = static_cast<float>((baseRgb >> shift) & 0xffu);
                    float b = static_cast<float>((tintRgb >> shift) & 0xffu);
                    return static_cast<unsigned>(std::clamp(std::lround(a + (b - a) * t), 0l, 255l));
                };
                return (ch(16) << 16) | (ch(8) << 8) | ch(0);
            };
            const unsigned monetTop = monetDarkTone(accent, 0.09f, 0.36f, 0.58f);
            const unsigned monetBot = monetDarkTone(accent, 0.14f, 0.40f, 0.64f);

            if (isLightField) {
                unsigned lfTop = useMonet ? mixColor(0x050609u, monetTop, 0.65f) : 0x050609u;
                unsigned lfMid = useMonet ? mixColor(0x0a0d16u, monetTop, 0.72f) : 0x0a0d16u;
                unsigned lfBot = useMonet ? mixColor(0x162036u, monetBot, 0.78f) : 0x162036u;
                const bool tall = (rect.bottom - rect.top) > 64.f;
                const ShellFillKey fillKey{static_cast<uint8_t>(tall ? 0 : 1), lfTop, lfMid, lfBot, 0u};
                if (!shellFillBrush || shellFillKey != fillKey) {
                    shellFillBrush = tall ? makeGrad({{0.00f, ColorF(lfTop, accessible::kLightFieldTallAlpha0)},
                                                      {0.42f, ColorF(lfMid, accessible::kLightFieldTallAlpha1)},
                                                      {0.76f, ColorF(lfBot, accessible::kLightFieldTallAlpha2)},
                                                      {1.00f, ColorF(lfBot, accessible::kLightFieldTallAlpha3)}})
                                          : makeGrad({{0.00f, ColorF(lfTop, accessible::kLightFieldCompactAlpha0)},
                                                      {0.55f, ColorF(lfMid, accessible::kLightFieldCompactAlpha1)},
                                                      {1.00f, ColorF(lfBot, accessible::kLightFieldCompactAlpha2)}});
                    shellFillKey = shellFillBrush ? fillKey : ShellFillKey{};
                }
                if (shellFillBrush) {
                    shellFillBrush->SetStartPoint(Point2F(rect.left, rect.top));
                    shellFillBrush->SetEndPoint(Point2F(rect.left, rect.bottom));
                    fillShellShape(shellFillBrush.Get());
                }
                if (!lightFieldSheenBrush) {
                    lightFieldSheenBrush = makeGrad({{0.00f, ColorF(0xffffffu, 0.10f)},
                                                     {0.36f, ColorF(0xffffffu, 0.03f)},
                                                     {1.00f, ColorF(0xffffffu, 0.0f)}});
                }
                if (lightFieldSheenBrush) {
                    lightFieldSheenBrush->SetStartPoint(Point2F(rect.left, rect.top));
                    lightFieldSheenBrush->SetEndPoint(Point2F(rect.left, rect.bottom));
                    fillShellShape(lightFieldSheenBrush.Get());
                }
            } else if (isAcrylic) {
                float alpha = std::clamp(accessible::kAcrylicExpandedMinAlpha + card.acrylicCardOpacity * 0.0006f,
                                         accessible::kAcrylicExpandedMinAlpha, 0.98f);
                unsigned base = useMonet ? monetBot : 0x14161cu;
                ink->SetColor(ColorF(base));
                ink->SetOpacity(alpha);
                fillShellShape(ink.Get());
            } else {
                const bool hasCoverBg = useCoverOverlay && backdrop;
                if (hasCoverBg) {
                    ink->SetColor(ColorF(0x040406u));
                    ink->SetOpacity(0.92f);
                    fillShellShape(ink.Get());
                    if (auto clipGeom = makeClipGeometry()) {
                        if (auto* layer = ensureShellLayer()) {
                            dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer);
                            float coverAlpha = std::clamp(card.acrylicCardOpacity / 100.f, 0.18f, 0.85f);
                            dc->DrawBitmap(backdrop.Get(), rect, coverAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                            dc->PopLayer();
                        }
                    }
                    if (!coverOverlayGradBrush) {
                        coverOverlayGradBrush = makeGrad({{0.00f, ColorF(0x000000u, 0.96f)},
                                                          {0.30f, ColorF(0x040406u, 0.82f)},
                                                          {0.60f, ColorF(0x0c0c0eu, 0.52f)},
                                                          {1.00f, ColorF(0x101012u, 0.42f)}});
                    }
                    if (coverOverlayGradBrush) {
                        coverOverlayGradBrush->SetStartPoint(Point2F(rect.left, rect.top));
                        coverOverlayGradBrush->SetEndPoint(Point2F(rect.left, rect.bottom));
                        fillShellShape(coverOverlayGradBrush.Get());
                    }
                } else {
                    unsigned s0 = useMonet ? mixColor(0x000000u, monetTop, 0.48f) : 0x000000u;
                    unsigned s30 = useMonet ? mixColor(0x040406u, monetTop, 0.62f) : 0x040406u;
                    unsigned s60 = useMonet ? mixColor(0x0c0c0eu, monetBot, 0.72f) : 0x0c0c0eu;
                    unsigned s100 = useMonet ? mixColor(0x2a2a2eu, monetBot, 0.82f) : 0x222226u;
                    const ShellFillKey fillKey{2u, s0, s30, s60, s100};
                    if (!shellFillBrush || shellFillKey != fillKey) {
                        shellFillBrush = makeGrad({{0.00f, ColorF(s0, 0.985f)},
                                                   {0.30f, ColorF(s30, 0.975f)},
                                                   {0.60f, ColorF(s60, 0.965f)},
                                                   {1.00f, ColorF(s100, 0.955f)}});
                        shellFillKey = shellFillBrush ? fillKey : ShellFillKey{};
                    }
                    if (shellFillBrush) {
                        shellFillBrush->SetStartPoint(Point2F(rect.left, rect.top));
                        shellFillBrush->SetEndPoint(Point2F(rect.left, rect.bottom));
                        fillShellShape(shellFillBrush.Get());
                    } else {
                        ink->SetColor(ColorF(s0));
                        ink->SetOpacity(0.98f);
                        fillShellShape(ink.Get());
                    }
                }
            }

            if ((isLightField || isAcrylic) && useCoverOverlay && backdrop) {
                if (auto clipGeom = makeClipGeometry()) {
                    if (auto* layer = ensureShellLayer()) {
                        dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer);
                        float coverAlpha = std::clamp(card.acrylicCardOpacity / 100.f * 0.55f, 0.18f, 0.55f);
                        dc->DrawBitmap(backdrop.Get(), rect, coverAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                        ink->SetColor(ColorF(0x050608u));
                        ink->SetOpacity(0.42f);
                        dc->FillRectangle(rect, ink.Get());
                        dc->PopLayer();
                    }
                }
            }

            if (useMonet) {
                const MonetAuraKey auraKey{monetGlow, true};
                if (!monetAuraBrush || monetAuraKey != auraKey) {
                    ComPtr<ID2D1GradientStopCollection> auraStops;
                    D2D1_GRADIENT_STOP stops[]{{0.0f, ColorF(monetGlow, 0.18f)},
                                               {0.62f, ColorF(monetGlow, 0.05f)},
                                               {1.0f, ColorF(monetGlow, 0.0f)}};
                    monetAuraBrush.Reset();
                    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 3, &auraStops)) &&
                        SUCCEEDED(
                            dc->CreateRadialGradientBrush(RadialGradientBrushProperties(Point2F(), Point2F(), 1.f, 1.f),
                                                          auraStops.Get(), &monetAuraBrush))) {
                        monetAuraKey = auraKey;
                    } else {
                        monetAuraKey = {};
                    }
                }
                if (monetAuraBrush) {
                    float rx = (rect.right - rect.left) * 0.55f;
                    float ry = (rect.bottom - rect.top) * 0.85f;
                    monetAuraBrush->SetCenter(Point2F(rect.left + (rect.right - rect.left) * 0.18f,
                                                      rect.top + (rect.bottom - rect.top) * 0.30f));
                    monetAuraBrush->SetRadiusX(rx);
                    monetAuraBrush->SetRadiusY(ry);
                    fillShellShape(monetAuraBrush.Get());
                }
            }

            if (crystalParams && crystalParams->rippleAge >= 0.f && crystalParams->rippleAge < 0.820f) {
                if (auto clipGeom = makeClipGeometry()) {
                    if (auto* layer = ensureShellLayer()) {
                        dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer);
                        const float rAge = crystalParams->rippleAge;
                        const float cx = rect.left + crystalParams->coverX;
                        const float cy = rect.top + crystalParams->coverY;
                        const float maxR = std::hypot(
                            std::max(crystalParams->coverX, (rect.right - rect.left) - crystalParams->coverX),
                            std::max(crystalParams->coverY, (rect.bottom - rect.top) - crystalParams->coverY));
                        auto drawWaveRing = [&](float sec, float weight) {
                            float phase = sec / 0.685f;
                            if (phase <= 0.f || phase >= 1.f) return;
                            float front = std::lerp(crystalParams->coverRadius, maxR, phase * (1.4f - 0.4f * phase));
                            float env = std::clamp(phase / 0.09f, 0.f, 1.f) * (1.f - phase * phase) * weight;
                            ink->SetColor(ColorF(0xffffffu));
                            ink->SetOpacity(0.16f * env);
                            dc->DrawEllipse(Ellipse(Point2F(cx, cy), front, front), ink.Get(), 16.f);
                            ink->SetOpacity(0.32f * env);
                            dc->DrawEllipse(Ellipse(Point2F(cx, cy), front, front), ink.Get(), 4.5f);
                        };
                        drawWaveRing(rAge, 1.0f);
                        drawWaveRing(rAge - 0.135f, 0.48f);
                        float attack = std::clamp(rAge / 0.125f, 0.f, 1.f);
                        float decay = std::clamp((rAge - 0.125f) / 0.695f, 0.f, 1.f);
                        float intensity =
                            (attack * attack * (3.f - 2.f * attack)) * (1.f - decay * decay * (3.f - 2.f * decay));
                        if (intensity > 0.01f) {
                            ComPtr<ID2D1GradientStopCollection> bStops;
                            D2D1_GRADIENT_STOP bs[] = {
                                {0.00f, ColorF(0xffffffu, 0.34f * intensity)},
                                {0.55f, ColorF(monetGlow, 0.16f * intensity)},
                                {1.00f, ColorF(0xffffffu, 0.0f)},
                            };
                            if (SUCCEEDED(dc->CreateGradientStopCollection(bs, ARRAYSIZE(bs), &bStops))) {
                                ComPtr<ID2D1RadialGradientBrush> bloom;
                                float br = 42.f + 56.f * attack + 44.f * decay;
                                if (SUCCEEDED(dc->CreateRadialGradientBrush(
                                        RadialGradientBrushProperties(Point2F(cx + 42.f * decay, cy + 12.f * decay),
                                                                      Point2F(), br, br),
                                        bStops.Get(), &bloom))) {
                                    fillShellShape(bloom.Get());
                                }
                            }
                        }
                        dc->PopLayer();
                    }
                }
            }

            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(isLightField ? 0.26f : 0.14f);
            drawShellBorder(ink.Get(), 1.0f / scale, 0.f);

            if (hasCursor && cursorX >= rect.left && cursorX <= rect.right && cursorY >= rect.top &&
                cursorY <= rect.bottom) {
                if (!hoverZ2Brush) {
                    ComPtr<ID2D1GradientStopCollection> z2Stops;
                    D2D1_GRADIENT_STOP s2[] = {
                        {0.00f, ColorF(0xffffffu, 0.09f)},
                        {0.50f, ColorF(0xffffffu, 0.035f)},
                        {1.00f, ColorF(0xffffffu, 0.0f)},
                    };
                    if (SUCCEEDED(dc->CreateGradientStopCollection(s2, ARRAYSIZE(s2), &z2Stops))) {
                        dc->CreateRadialGradientBrush(RadialGradientBrushProperties(Point2F(), Point2F(), 150.f, 150.f),
                                                      z2Stops.Get(), &hoverZ2Brush);
                    }
                }
                if (hoverZ2Brush) {
                    hoverZ2Brush->SetCenter(Point2F(cursorX, cursorY));
                    fillShellShape(hoverZ2Brush.Get());
                }
                if (!hoverZ6Brush) {
                    ComPtr<ID2D1GradientStopCollection> z6Stops;
                    D2D1_GRADIENT_STOP s6[] = {
                        {0.00f, ColorF(0xffffffu, 0.36f)},
                        {0.55f, ColorF(0xffffffu, 0.12f)},
                        {1.00f, ColorF(0xffffffu, 0.0f)},
                    };
                    if (SUCCEEDED(dc->CreateGradientStopCollection(s6, ARRAYSIZE(s6), &z6Stops))) {
                        dc->CreateRadialGradientBrush(RadialGradientBrushProperties(Point2F(), Point2F(), 120.f, 120.f),
                                                      z6Stops.Get(), &hoverZ6Brush);
                    }
                }
                if (hoverZ6Brush) {
                    hoverZ6Brush->SetCenter(Point2F(cursorX, cursorY));
                    drawShellBorder(hoverZ6Brush.Get(), 1.0f, 0.5f);
                }
            }
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
            return;
        }

        // Apple HIG Dynamic Island 纯黑 OLED 表面 (#000000)，适用于非音乐展开卡片、Compact/Minimal 胶囊态与卫星态
        ink->SetColor(ColorF(apple_hig::kOledSurfaceRgb));
        ink->SetOpacity(apple_hig::kOledSurfaceAlpha);
        fillShellShape(ink.Get());

        // 若用户显式开启音乐封面叠层，则在纯黑 OLED 基底上以克制暗幕叠合，严格保障高对比度可读性
        if (useCoverOverlay && backdrop) {
            if (auto clipGeom = makeClipGeometry()) {
                if (auto* layer = ensureShellLayer()) {
                    dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer);
                    const float coverAlpha = isExpanded
                                                 ? std::clamp(card.acrylicCardOpacity / 100.f * 0.28f, 0.08f, 0.28f)
                                                 : std::clamp(card.acrylicCapsuleOpacity / 100.f * 0.22f, 0.06f, 0.22f);
                    dc->DrawBitmap(backdrop.Get(), rect, coverAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                    ink->SetColor(ColorF(apple_hig::kOledSurfaceRgb));
                    ink->SetOpacity(0.72f);
                    dc->FillRectangle(rect, ink.Get());
                    dc->PopLayer();
                }
            }
        }

        // 切歌微弱涟漪光效（严格裁切在壳体超椭圆/胶囊轮廓内）
        if (crystalParams && card.card == Card::music && crystalParams->rippleAge >= 0.f &&
            crystalParams->rippleAge < 0.820f) {
            if (auto clipGeom = makeClipGeometry()) {
                if (auto* layer = ensureShellLayer()) {
                    dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer);
                    const float rAge = crystalParams->rippleAge;
                    const float cx = rect.left + crystalParams->coverX;
                    const float cy = rect.top + crystalParams->coverY;
                    const float maxR =
                        std::hypot(std::max(crystalParams->coverX, (rect.right - rect.left) - crystalParams->coverX),
                                   std::max(crystalParams->coverY, (rect.bottom - rect.top) - crystalParams->coverY));
                    auto drawWaveRing = [&](float sec, float weight) {
                        float phase = sec / 0.685f;
                        if (phase <= 0.f || phase >= 1.f) return;
                        float front = std::lerp(crystalParams->coverRadius, maxR, phase * (1.4f - 0.4f * phase));
                        float env = std::clamp(phase / 0.09f, 0.f, 1.f) * (1.f - phase * phase) * weight;
                        ink->SetColor(ColorF(0xffffffu));
                        ink->SetOpacity(0.12f * env);
                        dc->DrawEllipse(Ellipse(Point2F(cx, cy), front, front), ink.Get(), 12.f);
                        ink->SetOpacity(0.24f * env);
                        dc->DrawEllipse(Ellipse(Point2F(cx, cy), front, front), ink.Get(), 3.5f);
                    };
                    drawWaveRing(rAge, 1.0f);
                    drawWaveRing(rAge - 0.135f, 0.42f);
                    dc->PopLayer();
                }
            }
        }

        // Apple HIG live-activities.md：深色模式下按当前活动主色绘制微弱 Key Line 轮廓描边（0.22–0.35）
        const auto keyLine =
            apple_hig::resolveKeyLineStyle(toneOverride.value_or(resolveCardTone(card)), accent, scale, true);
        ink->SetColor(ColorF(keyLine.rgb));
        ink->SetOpacity(keyLine.alpha);
        drawShellBorder(ink.Get(), keyLine.strokeWidthDip, keyLine.strokeWidthDip * 0.5f);
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void satelliteMark(const Frame& frame, float x, float y, bool side, float alpha) {
        const auto& card = *frame.activity;
        const auto& task = card.secondary;
        if (task == L"resident" && (!card.residentShowSystem || card.residentCpu < 0)) {
            return;
        }
        const bool timer = task.starts_with(L"timer:");
        const bool calendar = task == L"calendar:reminder";
        const bool music = task == L"music";
        const unsigned tint = timer                            ? apple_hig::kSystemOrange
                              : calendar                       ? apple_hig::kSystemOrange
                              : task == L"todos"               ? apple_hig::kSystemBlue
                              : task == L"quota"               ? apple_hig::kSystemIndigo
                              : task == L"aiSession"           ? apple_hig::kSystemIndigo
                              : task == L"im"                  ? apple_hig::kSystemBlue
                              : task == L"shelf"               ? apple_hig::kSystemGreen
                              : task == L"clipboard"           ? apple_hig::kSystemBlue
                              : music                          ? 0xff7995u
                              : task.starts_with(L"pcard:")    ? apple_hig::kSystemBlue
                              : task.starts_with(L"plugin:")   ? 0xff98dbu
                              : task.starts_with(L"api:")      ? apple_hig::kSystemBlue
                              : task.starts_with(L"practice:") ? apple_hig::kSystemOrange
                                                               : apple_hig::kSystemGreen;
        const auto center = Point2F(x, y);
        const float radius = side ? 8.f : 16.f;
        const bool hover = !side && frame.hover == Control::cycle;
        ink->SetColor(ColorF(tint));
        ink->SetOpacity(alpha * (hover ? .27f : side ? .18f : .1f));
        dc->FillEllipse(Ellipse(center, radius + 1, radius + 1), ink.Get());
        if (music) {
            const bool moving = frame.playing && card.animation && !card.persistent.reducedMotion;
            constexpr float bars[]{.32f, .74f, .48f, .88f, .42f};
            const float step = radius * .25f, halfWidth = radius * .075f;
            ink->SetOpacity(alpha);
            for (int i = 0; i < 5; ++i) {
                const float peak =
                    moving ? .26f + .44f * std::abs(std::sin(frame.age * 5.f + i * 1.3f)) : bars[i] * .8f;
                const float cx = x + (i - 2) * step, height = radius * peak;
                dc->FillRoundedRectangle(
                    RoundedRect(RectF(cx - halfWidth, y - height, cx + halfWidth, y + height), halfWidth, halfWidth),
                    ink.Get());
            }
            return;
        }
        int percent = card.satellitePercent;
        std::wstring label = card.satelliteLabel;
        if (task == L"quota") {
            percent = card.residentQuotaPct;
            label = L"AI";
        } else if (task == L"resident") {
            percent = card.residentCpu;
            label = L"CPU";
        } else if (timer && side) {
            label.clear();
        } else if (task == L"todos" && label.empty())
            label = L"✓";
        if (percent >= 0) drawQuotaArc(x, y, radius, side ? 1.5f : 2.5f, float(percent), tint, alpha);
        if (task == L"quota" && quotaLogos.draw(dc.Get(), card.residentQuotaProvider, true, x, side ? y : y - 5,
                                                side ? 13.f : 15.f, alpha)) {
            if (!side)
                drawCachedUiText(std::to_wstring(percent), x - 14, y + 1, 28, 12, 10, DWRITE_FONT_WEIGHT_BOLD,
                                 0xffffffu, alpha);
            return;
        }
        if (!side && percent >= 0 &&
            (task == L"quota" || task == L"resident" || task.starts_with(L"plugin:") || task.starts_with(L"pcard:") ||
             task.starts_with(L"api:"))) {
            drawCachedUiText(label, x - 13, y - 12, 26, 10, 8, DWRITE_FONT_WEIGHT_SEMI_BOLD, tint, alpha);
            drawCachedUiText(std::to_wstring(percent), x - 14, y - 3, 28, 15, 12, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu,
                             alpha, DWRITE_TEXT_ALIGNMENT_CENTER, true);
            return;
        }
        if (timer && (card.satellitePaused || label.empty())) {
            ink->SetColor(ColorF(tint));
            ink->SetOpacity(alpha);
            if (card.satellitePaused) {
                for (float offset : {-.2f, .2f}) {
                    const float cx = x + offset * radius;
                    dc->DrawLine(Point2F(cx, y - radius * .34f), Point2F(cx, y + radius * .34f), ink.Get(),
                                 radius * .21f);
                }
            } else {
                dc->DrawLine(center, Point2F(x, y - radius * .54f), ink.Get(), 1.5f);
                dc->DrawLine(center, Point2F(x + radius * .43f, y + radius * .17f), ink.Get(), 1.5f);
            }
            return;
        }
        if (label.empty()) label = L"••";
        if (timer && label.size() > 5) label = label.substr(0, label.size() - 6) + L"h";
        const bool tabularSat = timer || calendar || task == L"im" || task == L"aiSession" || task == L"shelf";
        const float font = side                  ? (label.size() > 2 ? 7.f : 9.f)
                           : (timer || calendar) ? 9.f
                           : label.size() > 2    ? 12.f
                                                 : 15.f;
        drawCachedUiText(label, x - radius, y - radius, radius * 2, radius * 2, font, DWRITE_FONT_WEIGHT_BOLD, tint,
                         alpha, DWRITE_TEXT_ALIGNMENT_CENTER, tabularSat);
    }

    void prepareSatellite(const Frame& frame) {
        const auto& card = *frame.activity;
        const auto& secondary = card.secondary;
        const bool musicAnimating =
            (secondary == L"music") && frame.playing && card.animation && !card.persistent.reducedMotion;
        const bool updateGlowAnimating = card.updateGlow && card.animation && !card.persistent.reducedMotion;
        const bool allowContentMonet =
            (card.colorSource != L"Content") || (card.card == Card::music && lastArt != nullptr);
        SatelliteCacheKey key{
            secondary,
            scale,
            frame.hover == Control::cycle,
            frame.pressed == Control::cycle,
            card.classicMaterial,
            resolveAccent(card),
            allowContentMonet && card.coverBackground,
            card.coverBackground && card.acrylicCapsuleOpacity > 1.f,
            card.acrylicCapsuleOpacity,
            card.card == Card::timer && card.timerGlow && card.running,
            card.updateGlow,
            backdrop.Get(),
            backdropRevision,
            musicAnimating,
            card.satelliteLabel,
            card.satellitePercent,
            card.satellitePaused,
            card.residentQuotaProvider,
            card.residentQuotaPct,
            card.residentCpu,
            card.residentMem,
            card.residentShowSystem,
        };
        if (satellite && !musicAnimating && !updateGlowAnimating && satelliteKey && *satelliteKey == key) {
            return;
        }
        constexpr float satCx = 24.f;
        if (!satellite) {
            auto props =
                BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, backdrop->GetPixelFormat(), 96 * scale, 96 * scale);
            check(dc->CreateBitmap(
                SizeU(static_cast<UINT>(std::ceil(48 * scale)), static_cast<UINT>(std::ceil(48 * scale))), nullptr, 0,
                props, &satellite));
        }
        ComPtr<ID2D1Image> targetImage;
        dc->GetTarget(&targetImage);
        dc->SetTarget(satellite.Get());
        dc->BeginDraw();
        dc->Clear(ColorF(0, 0.f));
        dc->PushAxisAlignedClip(RectF(0, 0, 48, 48), D2D1_ANTIALIAS_MODE_ALIASED);
        paintShell(RectF(3, 3, 45, 45), Satellite::radius, card, false, false, 0.f, false, nullptr, false, 0.f, 0.f,
                   nullptr, resolveSecondaryTone(card));
        satelliteMark(frame, satCx, satCx, false, frame.pressed == Control::cycle ? .62f : 1.f);
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1);
        dc->PopAxisAlignedClip();
        auto result = dc->EndDraw();
        dc->SetTarget(targetImage.Get());
        check(result);
        satelliteKey = std::move(key);
    }

    // WCAG 对比度自适应校验：确保封面主色在深色/浅色背景下均清晰可读
    static unsigned adjustAccentForContrast(unsigned rgb, bool lightBg) noexcept {
        float r = static_cast<float>((rgb >> 16) & 0xff) / 255.f;
        float g = static_cast<float>((rgb >> 8) & 0xff) / 255.f;
        float b = static_cast<float>(rgb & 0xff) / 255.f;
        float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        if (lightBg && luma > 0.42f) {
            float k = 0.40f / std::max(luma, 0.01f);
            r *= k;
            g *= k;
            b *= k;
        } else if (!lightBg && luma < 0.48f) {
            float boost = (0.56f - luma) / std::max(1.f - luma, 0.01f);
            r = r + (1.f - r) * boost;
            g = g + (1.f - g) * boost;
            b = b + (1.f - b) * boost;
        }
        auto byte = [](float v) -> unsigned {
            return static_cast<unsigned>(std::clamp(std::lround(v * 255.f), 0l, 255l));
        };
        return (byte(r) << 16) | (byte(g) << 8) | byte(b);
    }

    // 无歌词态三态分离（searching / instrumental / notFound）
    static std::wstring resolveNoLyricText(const Frame& frame, const NoLyricDisplayConfig& cfg) {
        if (!frame.live) return {};
        const auto& live = *frame.live;
        if (!live.line.empty()) return live.line;
        // 判定三态：正在检索 / 纯音乐 / 未找到歌词
        std::wstring_view policy = cfg.notFound;
        bool isSearching = !live.ready;
        bool isInstrumental =
            live.title.contains(L"纯音乐") || live.title.contains(L"Instrumental") || live.title.contains(L"伴奏");
        if (isSearching) {
            if (cfg.hideSearchingHint) return live.title;
            policy = cfg.searching;
        } else if (isInstrumental) {
            policy = cfg.instrumental;
        }
        if (policy == L"Empty") return {};
        if (policy == L"Artist") return live.artist.empty() ? live.title : live.artist;
        if (policy == L"Custom" && !cfg.customText.empty()) return cfg.customText;
        return live.title;
    }

    // 封面圆角贴合细线描边进度 & 双层错相位注水波浪进度（100% 贴合圆角无直角外溢）
    void paintCoverProgress(const D2D1_RECT_F& r, float radius, float prog, unsigned accentRgb, std::wstring_view style,
                            float phase, bool animateWave) {
        if (style == L"Off") return;
        float p = std::clamp(prog, 0.f, 1.f);
        float w = r.right - r.left;
        float h = r.bottom - r.top;
        if (w <= 4.f || h <= 4.f) return;
        float cr = std::min(radius, std::min(w, h) * 0.5f);

        if (style == L"Wave") {
            if (auto clipGeo = getRoundedRectGeo(coverWaveClipCache, r, cr)) {
                if (!sideFeatherLayer) dc->CreateLayer(&sideFeatherLayer);
                dc->PushLayer(LayerParameters(r, clipGeo.Get()), sideFeatherLayer.Get());
                float fillH = std::max(2.f, h * p);
                float baseY = r.bottom - fillH;
                float t = animateWave ? phase * 3.0f : 0.f;
                constexpr int steps = 16;
                float dx = w / static_cast<float>(steps);
                for (int layer = 0; layer < 2; ++layer) {
                    float amp = layer == 0 ? 1.8f : 1.3f;
                    float shift = layer == 0 ? 0.f : 2.2f;
                    ComPtr<ID2D1PathGeometry> waveGeo;
                    if (SUCCEEDED(factory->CreatePathGeometry(&waveGeo))) {
                        ComPtr<ID2D1GeometrySink> sink;
                        if (SUCCEEDED(waveGeo->Open(&sink))) {
                            float y0 = std::clamp(baseY + std::sin(t + shift) * amp, r.top, r.bottom);
                            sink->BeginFigure(Point2F(r.left, y0), D2D1_FIGURE_BEGIN_FILLED);
                            for (int i = 1; i <= steps; ++i) {
                                float fx = static_cast<float>(i) / static_cast<float>(steps);
                                float wy =
                                    std::clamp(baseY + std::sin(fx * 6.28318f + t + shift) * amp, r.top, r.bottom);
                                sink->AddLine(Point2F(r.left + i * dx, wy));
                            }
                            sink->AddLine(Point2F(r.right, r.bottom));
                            sink->AddLine(Point2F(r.left, r.bottom));
                            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                            sink->Close();
                            ink->SetColor(ColorF(accentRgb));
                            ink->SetOpacity(layer == 0 ? 0.42f : 0.24f);
                            dc->FillGeometry(waveGeo.Get(), ink.Get());
                        }
                    }
                }
                // 水面微高光线
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity(0.55f);
                dc->DrawLine(Point2F(r.left, baseY), Point2F(r.right, baseY), ink.Get(), 0.75f);
                dc->PopLayer();
            }
        } else {
            // 默认 Stroke：使用圆角几何 + 精确自定义虚线，100% 沿封面圆角路径顺滑包边
            float inset = 0.85f;
            float strokeW = 1.7f;
            D2D1_RECT_F ir = RectF(r.left + inset, r.top + inset, r.right - inset, r.bottom - inset);
            float irad = std::max(1.f, cr - inset);
            float iw = ir.right - ir.left;
            float ih = ir.bottom - ir.top;
            float perim = 2.f * (iw + ih - 4.f * irad) + 2.f * 3.14159265f * irad;
            // 暗轨底环
            ink->SetColor(ColorF(0xffffffu));
            ink->SetOpacity(0.14f);
            dc->DrawRoundedRectangle(RoundedRect(ir, irad, irad), ink.Get(), strokeW);
            if (p > 0.005f) {
                float filled = std::max(strokeW, perim * p);
                float gap = std::max(0.01f, perim - filled + 4.f);
                const int qFilled = static_cast<int>(std::lround(filled * 4.f));
                const int qGap = static_cast<int>(std::lround(gap * 4.f));
                if (!coverDashStroke || coverDashFilledKey != qFilled || coverDashGapKey != qGap) {
                    float dashes[2]{std::max(1.f, (qFilled * 0.25f) / strokeW),
                                    std::max(0.01f / strokeW, (qGap * 0.25f) / strokeW)};
                    D2D1_STROKE_STYLE_PROPERTIES props =
                        StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                              D2D1_LINE_JOIN_ROUND, 10.f, D2D1_DASH_STYLE_CUSTOM, 0.f);
                    coverDashStroke.Reset();
                    if (SUCCEEDED(factory->CreateStrokeStyle(props, dashes, 2, &coverDashStroke))) {
                        coverDashFilledKey = qFilled;
                        coverDashGapKey = qGap;
                    } else {
                        coverDashFilledKey = -1;
                        coverDashGapKey = -1;
                    }
                }
                if (coverDashStroke) {
                    ink->SetColor(ColorF(accentRgb));
                    ink->SetOpacity(0.96f);
                    dc->DrawRoundedRectangle(RoundedRect(ir, irad, irad), ink.Get(), strokeW, coverDashStroke.Get());
                }
            }
        }
    }

    // 精密双环空闲图标（与顶部卫星岛 / 常驻长条完全一致的视觉质感，彻底替代简笔画）
    void drawIdleSourceGlyph(idle::Source src, float cx, float cy, float radius, const Frame& frame, bool lightBg) {
        const auto& card = *frame.activity;
        if (src == idle::Source::AiQuota) {
            QuotaRow row{L"",
                         L"AI",
                         L"",
                         L"",
                         static_cast<float>(std::clamp(card.idleState.percent, 0, 100)),
                         static_cast<float>(std::clamp(card.idleState.percent, 0, 100)),
                         static_cast<float>(std::clamp(card.idleState.percent, 0, 100))};
            row.provider = card.residentQuotaProvider;
            if (!card.quotaRows.empty()) row = card.quotaRows.front();
            drawQuotaTileGlyph(row, cx, cy, radius, 1.f, lightBg);
        } else if (src == idle::Source::WirelessBattery) {
            float pct = static_cast<float>(std::clamp(card.idleState.percent, 0, 100));
            unsigned tint = card.idleState.lowAlert ? 0xf59e0bu : 0x34d399u;
            tint = adjustAccentForContrast(tint, lightBg);
            // 外圈精密进度环 + 居中精雕电池液面
            drawQuotaArc(cx, cy, radius, 1.9f, pct, tint, 0.96f, lightBg);
            float bw = radius * 0.95f, bh = radius * 0.56f;
            float bx = cx - bw * 0.5f - 0.8f, by = cy - bh * 0.5f;
            ink->SetColor(ColorF(lightBg ? 0x0f172au : 0xffffffu));
            ink->SetOpacity(0.85f);
            dc->DrawRoundedRectangle(RoundedRect(RectF(bx, by, bx + bw, by + bh), 1.6f, 1.6f), ink.Get(), 1.15f);
            dc->FillRoundedRectangle(
                RoundedRect(RectF(bx + bw + 0.8f, cy - bh * 0.22f, bx + bw + 2.2f, cy + bh * 0.22f), 0.7f, 0.7f),
                ink.Get());
            float fillW = std::max(1.5f, (bw - 2.6f) * (pct / 100.f));
            ink->SetColor(ColorF(tint));
            ink->SetOpacity(0.98f);
            dc->FillRoundedRectangle(
                RoundedRect(RectF(bx + 1.3f, by + 1.3f, bx + 1.3f + fillW, by + bh - 1.3f), 0.8f, 0.8f), ink.Get());
        } else {
            // 系统性能：与顶部常驻卫星岛 1:1 同款青蓝双环精密仪表盘
            float cpuPct = card.residentCpu >= 0 ? static_cast<float>(std::clamp(card.residentCpu, 4, 100))
                                                 : static_cast<float>(std::clamp(card.idleState.percent, 4, 100));
            float memPct = card.residentMem >= 0 ? static_cast<float>(std::clamp(card.residentMem, 4, 100)) : 52.f;
            drawQuotaArc(cx, cy, radius, 2.0f, cpuPct, adjustAccentForContrast(0x22b8cfu, lightBg), 0.96f, lightBg);
            drawQuotaArc(cx, cy, radius * 0.64f, 1.8f, memPct, adjustAccentForContrast(0x3b82f6u, lightBg), 0.92f,
                         lightBg);
            ink->SetColor(ColorF(0x38bdf8u));
            ink->SetOpacity(0.32f);
            dc->FillEllipse(Ellipse(Point2F(cx, cy), radius * 0.28f, radius * 0.28f), ink.Get());
            ink->SetColor(ColorF(lightBg ? 0x0284c7u : 0xe0f2feu));
            ink->SetOpacity(0.96f);
            dc->FillEllipse(Ellipse(Point2F(cx, cy), radius * 0.14f, radius * 0.14f), ink.Get());
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    // 封面右下角播放器来源微角标（10dp 任务栏 / 8dp 侧边）
    void paintPlayerBadge(float cx, float cy, float size, std::wstring_view sourceApp) {
        if (sourceApp.empty()) return;
        float r = size * 0.5f;
        ink->SetColor(ColorF(0x0b0f17u));
        ink->SetOpacity(0.92f);
        dc->FillEllipse(Ellipse(Point2F(cx, cy), r + 1.f, r + 1.f), ink.Get());
        if (sourceIcon) {
            dc->DrawBitmap(sourceIcon.Get(), RectF(cx - r, cy - r, cx + r, cy + r), 1.f,
                           D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            return;
        }
        unsigned tint = 0x60a5fau;
        if (sourceApp.contains(L"cloudmusic") || sourceApp.contains(L"Netease"))
            tint = 0xe11d48u;
        else if (sourceApp.contains(L"QQMusic") || sourceApp.contains(L"qqmusic"))
            tint = 0x10b981u;
        else if (sourceApp.contains(L"Spotify") || sourceApp.contains(L"spotify"))
            tint = 0x22c55eu;
        ink->SetColor(ColorF(tint));
        ink->SetOpacity(1.f);
        dc->FillEllipse(Ellipse(Point2F(cx, cy), r - 0.8f, r - 0.8f), ink.Get());
    }

    // 构建/复用单侧圆角竖胶囊几何（靠屏边 r=0，朝内 r=18dp）
    ID2D1PathGeometry* getSidePillGeometry(float w, float h, bool rightEdge) {
        if (sidePillGeo && std::abs(sidePillW - w) < 0.25f && std::abs(sidePillH - h) < 0.25f &&
            sidePillRight == rightEdge) {
            return sidePillGeo.Get();
        }
        sidePillGeo.Reset();
        float r = std::min(sidedock::kInnerCornerRadius, std::min(w, h * 0.5f));
        ComPtr<ID2D1PathGeometry> geo;
        check(factory->CreatePathGeometry(&geo));
        ComPtr<ID2D1GeometrySink> sink;
        check(geo->Open(&sink));
        if (!rightEdge) {
            // 贴左屏边：左侧直角，右侧上下各 r=18dp 圆角
            sink->BeginFigure(Point2F(0.f, 0.f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(Point2F(w - r, 0.f));
            sink->AddArc(
                ArcSegment(Point2F(w, r), SizeF(r, r), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(Point2F(w, h - r));
            sink->AddArc(
                ArcSegment(Point2F(w - r, h), SizeF(r, r), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(Point2F(0.f, h));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        } else {
            // 贴右屏边：右侧直角，左侧上下各 r=18dp 圆角
            sink->BeginFigure(Point2F(r, 0.f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(Point2F(w, 0.f));
            sink->AddLine(Point2F(w, h));
            sink->AddLine(Point2F(r, h));
            sink->AddArc(
                ArcSegment(Point2F(0.f, h - r), SizeF(r, r), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(Point2F(0.f, r));
            sink->AddArc(
                ArcSegment(Point2F(r, 0.f), SizeF(r, r), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        }
        check(sink->Close());
        sidePillGeo = geo;
        sidePillW = w;
        sidePillH = h;
        sidePillRight = rightEdge;
        return sidePillGeo.Get();
    }

    // 展开卡右上角多 SMTC 会话切换胶囊（单会话可点击唤起播放器，多会话显示 1/N 循环切换）
    void paintSessionPill(const Frame& frame, float cardW) {
        if (!frame.live || frame.live->key.empty() || frame.live->sessionCount <= 1) return;
        const Box sb = MusicLayout::sessionBox(cardW);
        const bool hot = (frame.hover == Control::sessionSwitch);
        ink->SetColor(ColorF(pal.sessionPillBg));
        ink->SetOpacity(hot ? pal.sessionPillBgHoverAlpha : pal.sessionPillBgAlpha);
        dc->FillRoundedRectangle(
            RoundedRect(RectF(sb.left, sb.top, sb.left + sb.width, sb.top + sb.height), 10.f, 10.f), ink.Get());
        ink->SetColor(ColorF(pal.sessionPillBorder));
        ink->SetOpacity(hot ? pal.sessionPillBorderHoverAlpha : pal.sessionPillBorderAlpha);
        dc->DrawRoundedRectangle(
            RoundedRect(RectF(sb.left, sb.top, sb.left + sb.width, sb.top + sb.height), 10.f, 10.f), ink.Get(),
            pal.highContrast ? 1.25f : 1.f);
        std::wstring cap =
            L"会话 " + std::to_wstring(frame.live->sessionIndex + 1) + L"/" + std::to_wstring(frame.live->sessionCount);
        if (!labels[41] || cached[41] != cap) {
            cached[41] = cap;
            label(41, cap, L"Noto Sans SC", 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, sb.width - 8.f);
            labels[41]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        ink->SetColor(ColorF(pal.sessionPillText));
        text(41, sb.left + 4.f, sb.top + 2.5f, pal.highContrast ? 1.f : 0.95f);
        ink->SetColor(ColorF(pal.textPrimary));
    }

    // 侧边吸附方案一绘制（100% 复用顶部玄墨水晶/莫奈/随指光效 + 弹簧单壳体 Morph + 精确居中竖排逐字歌词）
    void paintSideDock(const Frame& frame) {
        const auto& card = *frame.activity;
        const Box c = frame.sideCapsule;
        const Box cardBox = frame.sideCard;
        const bool rightEdge = frame.sideRight;

        // 1. 磁吸预览态（拖动接近屏边 <24dp 时的半透明玄墨发光预览轮廓）
        if (frame.sidePreview) {
            auto* geo = getSidePillGeometry(c.width, c.height, rightEdge);
            dc->SetTransform(Matrix3x2F::Translation(c.left, c.top));
            ink->SetColor(ColorF(0x0b1220u));
            ink->SetOpacity(0.55f);
            dc->FillGeometry(geo, ink.Get());
            ink->SetColor(ColorF(0x7dd3fcu));
            ink->SetOpacity(0.85f);
            dc->DrawGeometry(geo, ink.Get(), 1.5f);
            dc->SetTransform(Matrix3x2F::Identity());
            return;
        }

        // 2. 四轴独立弹簧实时壳体（展开/收起 + 右键隐藏/还原均丝滑过冲形变，1:1 复刻顶部灵动岛动效）
        const float mix = std::clamp(frame.sideExpandMix, 0.f, 1.f);
        const float hideMix = std::clamp(frame.sideHideMix, 0.f, 1.f);
        const bool hasMorphBox = frame.sideMorphBox.width > 1.f && frame.sideMorphBox.height > 1.f;
        const float morphL = hasMorphBox ? frame.sideMorphBox.left : std::lerp(c.left, cardBox.left, mix);
        const float morphT = hasMorphBox ? frame.sideMorphBox.top : std::lerp(c.top, cardBox.top, mix);
        const float morphW = hasMorphBox ? frame.sideMorphBox.width : std::lerp(c.width, cardBox.width, mix);
        const float morphH = hasMorphBox ? frame.sideMorphBox.height : std::lerp(c.height, cardBox.height, mix);
        const float morphRad = hasMorphBox
                                   ? std::clamp(frame.sideMorphRadius, 2.f, std::min(morphW, morphH) * 0.5f)
                                   : std::lerp(sidedock::kInnerCornerRadius, std::min(morphH * 0.5f, card.radius), mix);
        const D2D1_RECT_F morphRect = RectF(morphL, morphT, morphL + morphW, morphT + morphH);

        // 右键隐藏态完全收敛为侧边蓝色竖条（6x72dp）或在过渡中平滑混色
        if (hideMix >= 0.96f) {
            ink->SetColor(ColorF(0x3b82f6u));
            ink->SetOpacity(0.92f);
            dc->FillRoundedRectangle(RoundedRect(morphRect, morphRad, morphRad), ink.Get());
            ink->SetColor(ColorF(0x93c5fdu));
            ink->SetOpacity(0.65f);
            dc->DrawRoundedRectangle(RoundedRect(morphRect, morphRad, morphRad), ink.Get(), 0.75f);
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
            return;
        }

        const bool sideMotionAllowed = card.animation && !card.persistent.reducedMotion;
        const auto sideCrystalTiming = a11y::clampCrystalTiming(frame.age, frame.rippleAge, sideMotionAllowed);
        CrystalParams cp{};
        cp.age = sideCrystalTiming.age;
        cp.rippleAge = sideCrystalTiming.rippleAge;
        cp.coverX = mix < 0.5f ? (morphW * 0.5f) : 43.f;
        cp.coverY = mix < 0.5f ? 18.f : 41.f;
        cp.coverRadius = mix < 0.5f ? 12.f : 25.f;

        if (card.card == Card::music && mix < 0.08f && hideMix < 0.08f) {
            // 纯收起态：贴边直角 + 朝内 18dp 连续圆角，完整走顶部灵动岛同款玄墨水晶 + 随指光学边
            auto* geo = getSidePillGeometry(morphW, morphH, rightEdge);
            ComPtr<ID2D1TransformedGeometry> placedGeo;
            factory->CreateTransformedGeometry(geo, Matrix3x2F::Translation(morphL, morphT), &placedGeo);
            paintShell(morphRect, sidedock::kInnerCornerRadius, card, false, false, sideCrystalTiming.age,
                       frame.playing, &cp, frame.hasCursor, frame.cursorX, frame.cursorY, placedGeo.Get());
        } else {
            // Morph 展开/收起 & 隐藏过渡态：自由曲率超椭圆玄墨水晶卡片 + 隐藏蓝条平滑混色
            paintShell(morphRect, morphRad, card, false, mix > 0.5f, sideCrystalTiming.age, frame.playing, &cp,
                       frame.hasCursor, frame.cursorX, frame.cursorY);
            if (hideMix > 0.02f) {
                ink->SetColor(ColorF(0x3b82f6u));
                ink->SetOpacity(0.92f * hideMix);
                dc->FillRoundedRectangle(RoundedRect(morphRect, morphRad, morphRad), ink.Get());
            }
        }

        const float fade =
            card.card == Card::music ? std::clamp(1.f - mix / 0.35f, 0.f, 1.f) : 1.f - revealBetween(mix, 0.36f, 0.76f);
        const float pillAlpha = fade * std::clamp(1.f - hideMix / 0.45f, 0.f, 1.f);
        if (pillAlpha > 0.01f) {
            const float w = c.width;
            const float h = c.height;
            const unsigned accent = adjustAccentForContrast(resolveAccent(card), false);
            const bool isIdle =
                (card.card == Card::clock) ||
                (card.card == Card::music && (!frame.stripTiles.empty() || card.idleState.phase == idle::Phase::Idle));

            if (card.card != Card::music && card.card != Card::clock) {
                const float cx = morphL + morphW / 2;
                const float cy = morphT + morphH / 2;
                const unsigned tint = activityTint(card);
                const float pct = activityPercent(card);
                const float head = morphT + 19;
                if (card.card == Card::quota && !card.quotaRows.empty()) {
                    drawQuotaTileGlyph(card.quotaRows[card.quotaFocus], cx, head, 11, pillAlpha);
                } else {
                    drawQuotaArc(cx, head, 10, 2.5f, pct, tint, pillAlpha);
                    const auto mark = card.card == Card::timer  ? (card.running ? L"Ⅱ" : L"▶")
                                      : card.card == Card::todo ? L"✓"
                                                                : L"↗";
                    drawCachedUiText(mark, cx - 10, head - 10, 20, 20, 10, DWRITE_FONT_WEIGHT_BOLD, tint, pillAlpha);
                }
                std::wstring value = card.value;
                if (card.card == Card::todo) value = std::to_wstring(card.todoRows.size());
                if (card.card == Card::quota || card.card == Card::extension)
                    value = pct < 0 ? L"—" : formatQuotaPct(pct);
                const auto split = value.find(L':');
                if (split != std::wstring::npos) {
                    const auto last = value.rfind(L':');
                    const bool hours = split != last;
                    const float y = cy - (hours ? 24 : 16);
                    if (card.card == Card::timer) {
                        drawTimer(frame, value.substr(0, split), 0, cx - 17, y, 34, 18, 15,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, tint, pillAlpha);
                        drawTimer(frame, value.substr(split + 1, 2), split + 1, cx - 17, y + 17, 34, 18, 15,
                                  DWRITE_TEXT_ALIGNMENT_CENTER, 0xffffffu, pillAlpha);
                        if (hours)
                            drawTimer(frame, value.substr(last + 1), last + 1, cx - 17, y + 34, 34, 16, 12,
                                      DWRITE_TEXT_ALIGNMENT_CENTER, pal.accentMuted, pillAlpha);
                    } else {
                        drawCachedUiText(value.substr(0, split), cx - 17, y, 34, 18, 15, DWRITE_FONT_WEIGHT_BOLD, tint,
                                         pillAlpha);
                        drawCachedUiText(value.substr(split + 1, 2), cx - 17, y + 17, 34, 18, 15,
                                         DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, pillAlpha);
                        if (hours)
                            drawCachedUiText(value.substr(last + 1), cx - 17, y + 34, 34, 16, 12,
                                             DWRITE_FONT_WEIGHT_MEDIUM, pal.accentMuted, pillAlpha);
                    }
                } else
                    drawCachedUiText(value, cx - 17, cy - 9, 34, 20, value.size() > 3 ? 11.f : 14.f,
                                     DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, pillAlpha);
                const auto label = card.card == Card::todo        ? L"待办"
                                   : card.card == Card::quota     ? L"AI"
                                   : card.card == Card::clipboard ? L"剪贴板"
                                   : card.card == Card::shelf     ? L"暂存"
                                   : card.card == Card::timer     ? (card.timerIndefinite ? L"秒表" : L"计时")
                                                                  : L"任务";
                if (card.hasSatellite())
                    satelliteMark(frame, cx, morphT + morphH - 12, true, pillAlpha);
                else
                    drawCachedUiText(label, cx - 16, morphT + morphH - 27, 32, 17, 10, DWRITE_FONT_WEIGHT_MEDIUM, tint,
                                     pillAlpha);
            } else if (isIdle) {
                // 侧边常驻完整视图（48dp 宽自适应高）：100% 复用顶部常驻用户启用的微件列表与排序（frame.stripTiles）
                const float cx = c.left + w * 0.5f;
                auto drawSideText = [&](std::wstring_view s, float x, float y, float tw, float th, float sz,
                                        DWRITE_FONT_WEIGHT wt, unsigned rgb, float alpha) {
                    drawCachedUiText(s, x, y, tw, th, sz, wt, rgb, alpha * pillAlpha, DWRITE_TEXT_ALIGNMENT_CENTER);
                };
                auto drawSideRing = [&](float topY, int pct, const wchar_t* tag, unsigned col) {
                    const bool valid = pct >= 0;
                    const float ringCy = topY + 13;
                    drawQuotaArc(cx, ringCy, 11.f, 2.4f, static_cast<float>(pct), col, pillAlpha);
                    const auto number = valid ? std::to_wstring(pct) : L"—";
                    drawSideText(number, cx - 12, ringCy - 8, 24, 16, 9, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, 1.f);
                    drawSideText(tag, c.left, topY + 25, w, 12, 9, DWRITE_FONT_WEIGHT_SEMI_BOLD, col, 1.f);
                };

                SYSTEMTIME st{};
                GetLocalTime(&st);
                if (frame.stripTiles.empty()) {
                    const auto hmBuf = std::format(L"{:02}:{:02}", st.wHour, st.wMinute);
                    const auto mdBuf = std::format(L"{:02}/{:02}", st.wMonth, st.wDay);
                    drawSideText(hmBuf, c.left + 1.f, c.top + 12.f, w - 2.f, 18.f, 11.5f, DWRITE_FONT_WEIGHT_BOLD,
                                 0xffffffu, 0.96f);
                    drawSideText(mdBuf, c.left + 1.f, c.top + 30.f, w - 2.f, 14.f, 8.5f, DWRITE_FONT_WEIGHT_NORMAL,
                                 0x94a3b8u, 0.85f);
                }
                for (size_t i = 0; i < frame.stripTiles.size(); ++i) {
                    const auto& tile = frame.stripTiles[i];
                    const float ty = c.top + tile.x;
                    const float th = tile.width;
                    if (i > 0) {
                        ink->SetColor(ColorF(0xffffffu));
                        ink->SetOpacity(0.24f * pillAlpha);
                        dc->FillEllipse(Ellipse(Point2F(cx, ty - 2), 1.2f, 1.2f), ink.Get());
                    }

                    if (tile.isOverflow) {
                        std::wstring badge = L"+" + std::to_wstring(std::max(1, frame.stripOverflowCount));
                        drawSideText(badge, c.left + 1.f, ty, w - 2.f, th, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                     0x94a3b8u, 0.90f);
                    } else if (tile.id == L"clock") {
                        const auto hmBuf = std::format(L"{:02}:{:02}", st.wHour, st.wMinute);
                        const auto mdBuf = std::format(L"{:02}/{:02}", st.wMonth, st.wDay);
                        drawSideText(hmBuf, c.left + 1.f, ty, w - 2.f, 17.f, 11.5f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu,
                                     0.96f);
                        drawSideText(mdBuf, c.left + 1.f, ty + 16.f, w - 2.f, 13.f, 8.5f, DWRITE_FONT_WEIGHT_NORMAL,
                                     0x94a3b8u, 0.85f);
                    } else if (tile.id == L"weather") {
                        const bool valid = card.residentWeatherTemp > -900;
                        ink->SetColor(ColorF(valid ? 0xf59e0bu : 0xffffffu));
                        ink->SetOpacity((valid ? 0.95f : 0.35f) * pillAlpha);
                        dc->FillEllipse(Ellipse(Point2F(cx, ty + 9.f), 5.f, 5.f), ink.Get());
                        std::wstring tempStr = valid ? (std::to_wstring(card.residentWeatherTemp) + L"°") : L"—";
                        drawSideText(tempStr, c.left + 1.f, ty + 17.f, w - 2.f, 15.f, 10.5f,
                                     DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, valid ? 0.95f : 0.4f);
                    } else if (tile.id == L"battery") {
                        const int pct = card.residentHostBattery;
                        const unsigned col =
                            pct < 0 ? 0xffffffu : (pct <= 10 ? 0xef4444u : (pct <= 20 ? 0xff9f0au : 0x30d158u));
                        drawSideRing(ty, pct, L"BAT", col);
                    } else if (tile.id == L"devices") {
                        const int pct = card.residentDeviceBattery;
                        const unsigned col =
                            pct < 0 ? 0xffffffu : (pct <= 10 ? 0xef4444u : (pct <= 20 ? 0xf59e0bu : 0x10b981u));
                        drawSideRing(ty, pct, L"设备", col);
                    } else if (tile.id == L"ai_quota") {
                        const int pct = card.residentQuotaPct;
                        const unsigned col =
                            pct < 0 ? 0xffffffu : (pct <= 5 ? 0xef4444u : (pct <= 15 ? 0xf59e0bu : 0x38bdf8u));
                        if (quotaLogos.draw(dc.Get(), card.residentQuotaProvider, true, cx, ty + 13, 17, pillAlpha)) {
                            drawQuotaArc(cx, ty + 13, 11, 2, float(pct), col, pillAlpha);
                            drawSideText(formatQuotaPct(float(pct)), c.left, ty + 25, w, 12, 9,
                                         DWRITE_FONT_WEIGHT_SEMI_BOLD, col, 1.f);
                        } else {
                            drawSideRing(ty, pct, L"AI", col);
                        }
                    } else if (tile.id == L"todo") {
                        const unsigned pending =
                            card.todoTotalCount >= card.todoDoneCount ? (card.todoTotalCount - card.todoDoneCount) : 0;
                        ink->SetColor(ColorF(0x1677ffu));
                        ink->SetOpacity(0.95f * pillAlpha);
                        dc->DrawEllipse(Ellipse(Point2F(cx, ty + 9.f), 5.2f, 5.2f), ink.Get(), 1.5f);
                        drawSideText(std::to_wstring(pending) + L"项", c.left + 1.f, ty + 17.f, w - 2.f, 15.f, 10.f,
                                     DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.94f);
                    } else if (tile.id == L"notifications") {
                        const bool hasUnread = card.unreadNotificationCount > 0;
                        ink->SetColor(ColorF(hasUnread ? 0xffffffu : 0x94a3b8u));
                        ink->SetOpacity((hasUnread ? 0.95f : 0.48f) * pillAlpha);
                        dc->DrawRoundedRectangle(
                            RoundedRect(RectF(cx - 4.5f, ty + 3.f, cx + 4.5f, ty + 12.f), 3.5f, 3.5f), ink.Get(), 1.4f);
                        dc->DrawLine(Point2F(cx - 6.f, ty + 12.f), Point2F(cx + 6.f, ty + 12.f), ink.Get(), 1.3f);
                        if (hasUnread) {
                            drawSideText(persistent::formatUnreadBadge(card.unreadNotificationCount), c.left + 1.f,
                                         ty + 16.f, w - 2.f, 15.f, 10.f, DWRITE_FONT_WEIGHT_BOLD, 0xef4444u, 0.96f);
                        } else {
                            drawSideText(L"0", c.left + 1.f, ty + 16.f, w - 2.f, 15.f, 9.5f, DWRITE_FONT_WEIGHT_NORMAL,
                                         0x94a3b8u, 0.45f);
                        }
                    } else if (tile.id == L"system_load") {
                        std::wstring cStr =
                            card.residentCpu >= 0 ? (L"C " + std::to_wstring(card.residentCpu) + L"%") : L"C —";
                        std::wstring mStr =
                            card.residentMem >= 0 ? (L"M " + std::to_wstring(card.residentMem) + L"%") : L"M —";
                        drawSideText(cStr, c.left + 1.f, ty + 1.f, w - 2.f, 15.f, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                     0x22b8cfu, 0.94f);
                        drawSideText(mStr, c.left + 1.f, ty + 17.f, w - 2.f, 15.f, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                     0x3b82f6u, 0.92f);
                    } else if (tile.id == L"cpu") {
                        drawSideRing(ty, card.residentCpu, L"CPU", pal.accentSky);
                    } else if (tile.id == L"gpu") {
                        drawSideRing(ty, card.residentGpu, L"GPU", pal.accentAmber);
                    } else if (tile.id == L"memory") {
                        drawSideRing(ty, card.residentMem, L"内存", pal.accentLilac);
                    } else if (tile.id == L"network") {
                        std::wstring up = L"↑" + persistent::fmtBytesRate(card.residentNetTxKbps, true);
                        std::wstring dn = L"↓" + persistent::fmtBytesRate(card.residentNetRxKbps, true);
                        drawSideText(up, c.left + 1.f, ty + 1.f, w - 2.f, 15.f, 8.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                     0x38bdf8u, 0.94f);
                        drawSideText(dn, c.left + 1.f, ty + 16.f, w - 2.f, 15.f, 8.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                     0x30d158u, 0.94f);
                    } else if (tile.id == L"disk") {
                        std::wstring r = L"R" + persistent::fmtBytesRate(card.residentDiskReadKbps, true);
                        std::wstring wr = L"W" + persistent::fmtBytesRate(card.residentDiskWriteKbps, true);
                        drawSideText(r, c.left + 1.f, ty + 1.f, w - 2.f, 15.f, 8.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                     0xffffffu, 0.90f);
                        drawSideText(wr, c.left + 1.f, ty + 16.f, w - 2.f, 15.f, 8.8f, DWRITE_FONT_WEIGHT_NORMAL,
                                     0x94a3b8u, 0.84f);
                    }
                }

                if (card.hasSatellite()) satelliteMark(frame, cx, c.top + h - 12, true, pillAlpha);
            } else {
                // 播歌态（36x168dp，纯音乐退化 36x88dp）
                float coverSize = 24.f;
                float coverX = c.left + (w - coverSize) * 0.5f;
                float coverY = c.top + 6.f;
                D2D1_RECT_F coverR = RectF(coverX, coverY, coverX + coverSize, coverY + coverSize);
                if (cover) {
                    coverBrush->SetTransform(
                        Matrix3x2F::Scale(coverSize / cover->GetSize().width, coverSize / cover->GetSize().height) *
                        Matrix3x2F::Translation(coverX, coverY));
                    coverBrush->SetOpacity(pillAlpha);
                    dc->FillRoundedRectangle(RoundedRect(coverR, 7.f, 7.f), coverBrush.Get());
                    coverBrush->SetOpacity(1.f);
                } else {
                    ink->SetColor(ColorF(0x1e293bu));
                    ink->SetOpacity(0.9f * pillAlpha);
                    dc->FillRoundedRectangle(RoundedRect(coverR, 7.f, 7.f), ink.Get());
                }
                paintCoverProgress(coverR, 7.f, frame.progress, accent, card.sideDock.coverProgressStyle, frame.age,
                                   sideMotionAllowed && frame.playing && !card.idleState.stopMediaAnimation);
                if (frame.live && !frame.live->source.empty()) {
                    paintPlayerBadge(coverR.right - 2.5f, coverR.bottom - 2.5f, 8.f, frame.live->source);
                }

                std::wstring lyric = frame.live ? frame.live->line : std::wstring(L"晚风经过海岸");
                if (lyric.empty() && h <= sidedock::kCapsuleHeightInstrumental + 4.f) {
                    // 纯音乐/无歌词退化：4 根精致横向微频谱条
                    float midY = coverR.bottom + 14.f;
                    for (int i = 0; i < 4; ++i) {
                        float wave =
                            (sideMotionAllowed && frame.playing && !card.idleState.stopMediaAnimation)
                                ? (0.35f + 0.65f * std::abs(std::sin(frame.age * 4.5f + static_cast<float>(i) * 1.15f)))
                                : 0.32f;
                        float bw = 4.f + 12.f * wave;
                        float bx = c.left + (w - bw) * 0.5f;
                        float by = midY + i * 6.5f;
                        ink->SetColor(ColorF(accent));
                        ink->SetOpacity(0.92f * pillAlpha);
                        dc->FillRoundedRectangle(RoundedRect(RectF(bx, by, bx + bw, by + 2.6f), 1.3f, 1.3f), ink.Get());
                    }
                } else {
                    if (lyric.empty() && frame.live) lyric = frame.live->title;
                    const float areaTop = coverR.bottom + 8.f;
                    const float areaH = std::max(40.f, h - (areaTop - c.top) - (card.hasSatellite() ? 24.f : 18.f));
                    const bool latin = card.sideDock.englishRotate90 && sidedock::isLatinDominant(lyric);
                    if (!sideVertLayout || sideVertText != lyric || sideVertLatin != latin) {
                        sideVertText = lyric;
                        sideVertLatin = latin;
                        sideLyricSince = std::chrono::steady_clock::now();
                        ComPtr<IDWriteTextFormat> fmt;
                        check(write->CreateTextFormat(familyOf(lyric), collection.Get(), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.f,
                                                      L"zh-CN", &fmt));
                        check(fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
                        if (!latin) {
                            check(fmt->SetReadingDirection(DWRITE_READING_DIRECTION_TOP_TO_BOTTOM));
                            check(fmt->SetFlowDirection(DWRITE_FLOW_DIRECTION_RIGHT_TO_LEFT));
                        }
                        check(write->CreateTextLayout(lyric.data(), static_cast<UINT32>(lyric.size()), fmt.Get(),
                                                      latin ? 512.f : 32.f, latin ? 26.f : 512.f,
                                                      sideVertLayout.ReleaseAndGetAddressOf()));
                        DWRITE_TEXT_METRICS tm{};
                        if (SUCCEEDED(sideVertLayout->GetMetrics(&tm))) {
                            sideVertLeft = tm.left;
                            sideVertWidth = tm.width;
                            sideVertHeight = tm.height;
                            sideVertScrollH = latin ? tm.width : tm.height;
                        }
                    }
                    if (!sideFeatherLayer) check(dc->CreateLayer(&sideFeatherLayer));
                    if (!sideFeatherBrush || std::abs(sideFeatherHeight - areaH) > 0.5f) {
                        sideFeatherHeight = areaH;
                        float fStop = std::clamp(10.f / std::max(areaH, 30.f), 0.04f, 0.22f);
                        D2D1_GRADIENT_STOP stops[]{
                            {0.f, ColorF(ColorF::White, 0.f)},
                            {fStop, ColorF(ColorF::White, 1.f)},
                            {1.f - fStop, ColorF(ColorF::White, 1.f)},
                            {1.f, ColorF(ColorF::White, 0.f)},
                        };
                        ComPtr<ID2D1GradientStopCollection> sc;
                        check(dc->CreateGradientStopCollection(stops, ARRAYSIZE(stops), &sc));
                        check(dc->CreateLinearGradientBrush(
                            LinearGradientBrushProperties(Point2F(0.f, areaTop), Point2F(0.f, areaTop + areaH)),
                            sc.Get(), sideFeatherBrush.ReleaseAndGetAddressOf()));
                    } else {
                        // 拖动到屏幕下方时 areaTop 发生变化，必须同步更新渐变起止点，否则羽化遮罩会把下方歌词擦除！
                        sideFeatherBrush->SetStartPoint(Point2F(0.f, areaTop));
                        sideFeatherBrush->SetEndPoint(Point2F(0.f, areaTop + areaH));
                    }

                    const auto trans = frame.live
                                           ? frame.live->secondaryLyric(card.compactTranslation, card.chineseTwoLine)
                                           : std::wstring_view{};
                    const bool hasTrans = !trans.empty() && w >= 30.f;
                    if (hasTrans && (!sideTransLayout || sideTransText != trans)) {
                        sideTransText = trans;
                        ComPtr<IDWriteTextFormat> tfmt;
                        check(write->CreateTextFormat(familyOf(trans), collection.Get(), DWRITE_FONT_WEIGHT_NORMAL,
                                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 10.f,
                                                      L"zh-CN", &tfmt));
                        check(tfmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
                        check(tfmt->SetReadingDirection(DWRITE_READING_DIRECTION_TOP_TO_BOTTOM));
                        check(tfmt->SetFlowDirection(DWRITE_FLOW_DIRECTION_RIGHT_TO_LEFT));
                        check(write->CreateTextLayout(trans.data(), static_cast<UINT32>(trans.size()), tfmt.Get(), 22.f,
                                                      512.f, sideTransLayout.ReleaseAndGetAddressOf()));
                        DWRITE_TEXT_METRICS ttm{};
                        if (SUCCEEDED(sideTransLayout->GetMetrics(&ttm))) {
                            sideTransLeft = ttm.left;
                            sideTransWidth = ttm.width;
                            sideTransHeight = ttm.height;
                        }
                    }

                    // 计算逐字进度与柔和单向平滑滚动（按当前歌词行停留时长计算，绝不跳帧乱滚）
                    const bool hasWordTiming = frame.live && frame.live->wordEnd > frame.live->wordStart &&
                                               frame.live->wordEnd <= frame.live->line.size();
                    float lyricFrac = 1.f;
                    if (hasWordTiming) {
                        float charProg = (static_cast<float>(frame.live->wordStart) +
                                          static_cast<float>(frame.live->wordEnd - frame.live->wordStart) *
                                              std::clamp(frame.wordFraction, 0.f, 1.f)) /
                                         static_cast<float>(std::max<size_t>(1, frame.live->line.size()));
                        lyricFrac = std::clamp(charProg, 0.f, 1.f);
                    }
                    const float lineAge = std::max(
                        0.f, std::chrono::duration<float>(std::chrono::steady_clock::now() - sideLyricSince).count());
                    const float innerPad = 10.f;
                    const float usableH = std::max(24.f, areaH - innerPad * 2.f);
                    auto calcMarqueeScroll = [&](float contentH) -> float {
                        if (contentH <= usableH || !card.animation || card.persistent.reducedMotion) return 0.f;
                        float overflow = contentH - usableH;
                        if (hasWordTiming) return std::clamp(contentH * lyricFrac - usableH * 0.55f, 0.f, overflow);
                        // 开头停顿 0.8s 让读者看清前几个字，然后 16dp/s 恒速单向滚到句尾并稳停，切行自动重置
                        constexpr float startPause = 0.8f;
                        constexpr float speed = 16.f;
                        if (lineAge <= startPause) return 0.f;
                        return std::min(overflow, (lineAge - startPause) * speed);
                    };
                    // 两列共用起点，短句整体居中，长句从上方留白处开始。
                    const float blockHeight = hasTrans ? std::max(sideVertScrollH, sideTransHeight) : sideVertScrollH;
                    const float blockTop = areaTop + std::max(innerPad, (areaH - blockHeight) * 0.5f);
                    const float baseTop = blockTop - calcMarqueeScroll(sideVertScrollH);
                    float sungCutY = baseTop + sideVertScrollH * lyricFrac;

                    const float mainLaneLeft = hasTrans ? c.left + w * 0.4f : c.left;
                    const float mainLaneW = hasTrans ? w * 0.6f : w;

                    D2D1_LAYER_PARAMETERS1 lp = LayerParameters1(RectF(c.left, areaTop, c.left + w, areaTop + areaH));
                    lp.opacityBrush = sideFeatherBrush.Get();
                    dc->PushLayer(lp, sideFeatherLayer.Get());

                    auto drawVertText = [&](unsigned rgb, float alpha) {
                        ink->SetColor(ColorF(rgb));
                        ink->SetOpacity(alpha * pillAlpha);
                        if (latin) {
                            // 顺时针 90° 后按真实行高严格居中于主栏轨道
                            float cx = mainLaneLeft + (mainLaneW + sideVertHeight) * 0.5f;
                            dc->SetTransform(Matrix3x2F::Rotation(90.f, Point2F(0.f, 0.f)) *
                                             Matrix3x2F::Translation(cx, baseTop));
                            dc->DrawTextLayout(Point2F(0.f, 0.f), sideVertLayout.Get(), ink.Get());
                            dc->SetTransform(Matrix3x2F::Identity());
                        } else {
                            // DirectWrite RTL-Vertical 度量精确居中于主栏轨道
                            float drawX = mainLaneLeft + (mainLaneW - sideVertWidth) * 0.5f - sideVertLeft;
                            dc->DrawTextLayout(Point2F(drawX, baseTop), sideVertLayout.Get(), ink.Get());
                        }
                    };

                    // 侧边逐字彩色涂色：与顶部灵动岛 100% 保持一致（封面主色或用户自定歌词高亮色）
                    const unsigned sungColor =
                        adjustAccentForContrast(card.lyricColorFromCover ? accent : card.lyricColor, false);
                    if (card.wordHighlight) {
                        drawVertText(0xffffffu, 0.72f);
                        if (sungCutY > areaTop) {
                            dc->PushAxisAlignedClip(
                                RectF(c.left, areaTop, c.left + w, std::min(areaTop + areaH, sungCutY)),
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                            drawVertText(sungColor, 1.0f);
                            dc->PopAxisAlignedClip();
                        }
                    } else {
                        drawVertText(sungColor, 0.96f);
                    }

                    // 副栏：中文翻译竖排展示（端正直立 + 柔和透明 + 长句平滑同步滚动）
                    if (hasTrans && sideTransLayout) {
                        // 下一句保留句首，只有当前句的译文跟随播放滚动。
                        const bool isTranslation = card.compactTranslation && trans == frame.live->translation;
                        const float transTop = blockTop - (isTranslation ? calcMarqueeScroll(sideTransHeight) : 0.f);
                        const float transX = c.left + w * 0.3f - sideTransWidth * 0.5f - sideTransLeft;
                        ink->SetColor(ColorF(0xe2e8f0u));
                        ink->SetOpacity(0.68f * pillAlpha);
                        dc->DrawTextLayout(Point2F(transX, transTop), sideTransLayout.Get(), ink.Get());
                    }
                    dc->PopLayer();
                }

                // 底部状态指示：若有其他运行中的灵动岛任务（hasSatellite），显示精致卫星微徽章提醒且支持点击切卡；否则显示 5x5dp 播放状态点
                float dotY = c.top + h - 10.f;
                float dotX = c.left + w * 0.5f;
                if (card.hasSatellite()) {
                    satelliteMark(frame, dotX, dotY - 2, true, pillAlpha);
                } else {
                    bool activePlay = frame.playing && !card.idleState.stopMediaAnimation;
                    if (activePlay) {
                        ink->SetColor(ColorF(0x34d399u));
                        ink->SetOpacity(0.28f * pillAlpha);
                        dc->FillEllipse(Ellipse(Point2F(dotX, dotY), 4.8f, 4.8f), ink.Get());
                    }
                    ink->SetColor(ColorF(activePlay ? 0x34d399u : 0x94a3b8u));
                    ink->SetOpacity(0.95f * pillAlpha);
                    dc->FillEllipse(Ellipse(Point2F(dotX, dotY), 2.5f, 2.5f), ink.Get());
                }
            }
        }

        // 4. 横向向内 Morph 展开标准 Tier M/L 卡片内容层（mix: 0.35 -> 1.0 丝滑淡入）
        const float cardAlpha = std::clamp((mix - 0.35f) / 0.65f, 0.f, 1.f);
        if (cardAlpha > 0.01f) {
            float side = 50.f, coverX = 18.f, coverY = 16.f, center = coverY + side / 2.f;
            bool panel = card.card == Card::music && card.panel;
            if (card.card == Card::music) {
                transport.prepare(dc.Get(), demoCover, card.transport);
                progress.prepare(dc.Get(), card.style, 0xffffff);
            }
            if (panel) {
                preparePanel(frame);
                const auto& box = card.panel->boxes[0];
                if (box.width) {
                    coverX = box.left;
                    coverY = box.top;
                    side = box.width;
                    center = coverY + side / 2.f;
                }
            }
            auto origin = Matrix3x2F::Translation(morphL, morphT);
            dc->SetTransform(origin);
            dc->PushAxisAlignedClip(RectF(0, 0, morphW, morphH), D2D1_ANTIALIAS_MODE_ALIASED);
            if (panel)
                paintPanel(frame, origin, cardAlpha, side, coverX, coverY, center);
            else if (card.card == Card::music) {
                paintMusic(frame, origin, cardAlpha, cardAlpha, side, coverX, coverY, center);
                paintSessionPill(frame, morphW);
            } else
                paintActivity(frame, cardAlpha);
            dc->PopAxisAlignedClip();
            dc->SetTransform(Matrix3x2F::Identity());
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void paintTaskbarStrip(const Frame& frame) {
        const auto& card = *frame.activity;
        const Box c = frame.taskbarCapsule;
        const bool light = frame.taskbarLight;
        const bool hovered = frame.taskbarHovered;
        const bool pressed = frame.pressed != Control::none;
        const float radius = 6.f;
        const auto rect = RectF(c.left, c.top, c.left + c.width, c.top + c.height);

        // 1. 背景底面（Transparent vs Pill）
        if (card.taskbar.transparent) {
            if (hovered || pressed) {
                ink->SetColor(ColorF(light ? 0xffffffu : 0xffffffu));
                ink->SetOpacity(light ? (pressed ? 0.51f : 0.38f) : (pressed ? 0.15f : 0.095f));
                dc->FillRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get());
                ink->SetColor(ColorF(light ? 0x0f172au : 0xffffffu));
                ink->SetOpacity(light ? 0.11f : 0.16f);
                dc->DrawRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get(), 0.75f);
            }
        } else {
            if (light) {
                ink->SetColor(ColorF(pressed ? 0xf6f9fcu : hovered ? 0xffffffu : 0xf2f6fau));
                ink->SetOpacity(pressed ? 0.98f : hovered ? 0.94f : 0.92f);
                dc->FillRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get());
                ink->SetColor(ColorF(0x0f172au));
                ink->SetOpacity(hovered ? 0.125f : 0.08f);
                dc->DrawRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get(), 1.f);
            } else {
                ink->SetColor(ColorF(pressed ? 0x181e2au : hovered ? 0x1e2432u : 0x10131cu));
                ink->SetOpacity(pressed ? 0.95f : hovered ? 0.90f : 0.90f);
                dc->FillRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get());
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity(hovered ? 0.20f : 0.13f);
                dc->DrawRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get(), 1.f);
            }
        }

        const unsigned textMain = light ? 0x0f172au : 0xffffffu;
        const unsigned textMuted = light ? 0x475569u : 0xb8c2d0u;
        const unsigned badgeBg = light ? 0x0f172au : 0xffffffu;
        const float badgeBgAlpha = light ? 0.07f : 0.08f;

        auto prepLabel = [&](size_t idx, std::wstring_view content, float size, DWRITE_FONT_WEIGHT weight, float maxW) {
            if (!labels[idx] || cached[idx] != content) {
                cached[idx] = content;
                label(idx, content, familyOf(content), size, weight, std::max(40.f, maxW));
            } else if (std::abs(labels[idx]->GetMaxWidth() - std::max(40.f, maxW)) > 1.f) {
                check(labels[idx]->SetMaxWidth(std::max(40.f, maxW)));
            }
        };

        const bool isIdleChain =
            (card.idleState.phase == idle::Phase::Idle && card.idleState.activeSource != idle::Source::None);
        const bool hasTrack = card.card == Card::music && !isIdleChain && (!frame.live || !frame.live->key.empty());
        const float badgeSize = std::clamp(c.height - 10.f, 22.f, 28.f);
        const float badgeX = c.left + 6.f;
        const float badgeY = c.top + (c.height - badgeSize) * 0.5f;

        if (isIdleChain) {
            // 任务栏空闲态三级瀑布回退链（时间 + 精密双环 + 完整主副指标，绝不缺信息）
            unsigned tint =
                card.idleState.lowAlert
                    ? 0xf59e0bu
                    : (card.idleState.activeSource == idle::Source::AiQuota
                           ? 0x0ea5e9u
                           : (card.idleState.activeSource == idle::Source::WirelessBattery ? 0x10b981u : 0x22b8cfu));
            tint = adjustAccentForContrast(tint, light);
            auto cc = Point2F(badgeX + badgeSize * 0.5f, badgeY + badgeSize * 0.5f);
            drawIdleSourceGlyph(card.idleState.activeSource, cc.x, cc.y, badgeSize * 0.44f, frame, light);
            SYSTEMTIME st{};
            GetLocalTime(&st);
            const auto fullTitle = std::format(L"{:02}:{:02} · {}", st.wHour, st.wMinute, card.idleState.title);
            float tx = badgeX + badgeSize + 9.f;
            float tw = std::max(60.f, c.left + c.width - tx - 10.f);
            prepLabel(36, fullTitle, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tw);
            prepLabel(37, card.idleState.subtitle, 11.f, DWRITE_FONT_WEIGHT_NORMAL, tw);
            ink->SetColor(ColorF(card.idleState.lowAlert ? tint : textMain));
            text(36, tx, c.top + 2.f, 1.f);
            ink->SetColor(ColorF(textMuted));
            text(37, tx, c.top + 18.f, 0.9f);
            ink->SetColor(ColorF(ColorF::White));
            return;
        }

        if (!hasTrack && (card.card == Card::music || card.card == Card::clock)) {
            // 常驻时间/日期条
            ink->SetColor(ColorF(badgeBg));
            ink->SetOpacity(badgeBgAlpha);
            dc->FillRoundedRectangle(RoundedRect(RectF(badgeX, badgeY, badgeX + badgeSize, badgeY + badgeSize), 8, 8),
                                     ink.Get());
            ink->SetColor(ColorF(textMain));
            ink->SetOpacity(0.9f);
            auto cc = Point2F(badgeX + badgeSize * 0.5f, badgeY + badgeSize * 0.5f);
            dc->DrawEllipse(Ellipse(cc, 7.f, 7.f), ink.Get(), 1.4f);
            dc->DrawLine(cc, Point2F(cc.x, cc.y - 4.2f), ink.Get(), 1.4f);
            dc->DrawLine(cc, Point2F(cc.x + 3.2f, cc.y + 1.5f), ink.Get(), 1.4f);

            SYSTEMTIME st{};
            GetLocalTime(&st);
            constexpr const wchar_t* weeks[]{L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"};
            const auto topBuf = std::format(L"{:02}:{:02} · {}月{}日 {}", st.wHour, st.wMinute, st.wMonth, st.wDay,
                                            weeks[st.wDayOfWeek % 7]);
            float tx = badgeX + badgeSize + 9.f;
            float tw = std::max(48.f, c.left + c.width - tx - 12.f);
            prepLabel(36, topBuf, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tw);
            prepLabel(37, L"点屿常驻 · 点击展开面板", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, tw);
            ink->SetColor(ColorF(textMain));
            text(36, tx, c.top + 2.5f, 1.f);
            ink->SetColor(ColorF(textMuted));
            text(37, tx, c.top + 19.5f, 0.9f);
            ink->SetColor(ColorF(ColorF::White));
            return;
        }

        if (card.card != Card::music) {
            const unsigned tone = activityTint(card, light);
            const float cx = badgeX + badgeSize / 2, cy = badgeY + badgeSize / 2;
            drawQuotaArc(cx, cy, badgeSize * 0.37f, 2.5f, activityPercent(card), tone, 1.f, light);
            const float tx = badgeX + badgeSize + 9;
            const float tw = std::max(40.f, c.left + c.width - tx - 12);
            const auto& detail = card.value;
            prepLabel(36, card.title, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tw);
            prepLabel(37, detail.empty() ? card.detail : detail, 12.f, DWRITE_FONT_WEIGHT_MEDIUM, tw);
            ink->SetColor(ColorF(textMain));
            text(36, tx, c.top + 1.5f, 1.f);
            ink->SetColor(ColorF(tone));
            if (card.card == Card::timer) {
                const float offset = tw >= 112 ? 52.f : 0.f;
                if (offset)
                    drawCachedUiText(timerState(card), tx, c.top + 18, offset, 19, 12, DWRITE_FONT_WEIGHT_MEDIUM, tone,
                                     1, DWRITE_TEXT_ALIGNMENT_LEADING);
                drawTimer(frame, card.value, 0, tx + offset, c.top + 18, tw - offset, 19, 13,
                          DWRITE_TEXT_ALIGNMENT_LEADING, tone, 1);
            } else
                text(37, tx, c.top + 18.5f, 1.f);
            ink->SetColor(ColorF(ColorF::White));
            return;
        }
        // 音乐逐字歌词微条（封面描边/注水波浪进度 + WCAG 主色 + 播放器角标）
        const unsigned tbAccent =
            adjustAccentForContrast(card.lyricColorFromCover ? extractedAccent : card.lyricColor, light);
        const D2D1_RECT_F badgeRect = RectF(badgeX, badgeY, badgeX + badgeSize, badgeY + badgeSize);
        if (cover) {
            coverBrush->SetTransform(
                Matrix3x2F::Scale(badgeSize / cover->GetSize().width, badgeSize / cover->GetSize().height) *
                Matrix3x2F::Translation(badgeX, badgeY));
            dc->FillRoundedRectangle(RoundedRect(badgeRect, 6, 6), coverBrush.Get());
        } else {
            ink->SetColor(ColorF(badgeBg));
            ink->SetOpacity(badgeBgAlpha);
            dc->FillRoundedRectangle(RoundedRect(badgeRect, 6, 6), ink.Get());
        }
        paintCoverProgress(badgeRect, 6.f, frame.progress, tbAccent, card.taskbar.coverProgressStyle, frame.age,
                           frame.playing && !card.idleState.stopMediaAnimation);
        if (card.taskbar.showPlayerBadge && frame.live && !frame.live->source.empty()) {
            paintPlayerBadge(badgeRect.right - 2.f, badgeRect.bottom - 2.f, 10.f, frame.live->source);
        }
        ink->SetColor(ColorF(light ? 0x0f172au : 0xffffffu));
        ink->SetOpacity(0.10f);
        dc->DrawRoundedRectangle(RoundedRect(badgeRect, 6, 6), ink.Get(), 0.75f);

        auto btns = taskbarWidgetButtons(c);
        float rightBound = c.left + c.width - 12.f;
        if (hovered && frame.taskbarShowControls) {
            rightBound = btns[0].second.left - 8.f;
            for (const auto& [ctrl, box] : btns) {
                bool hot = frame.hover == ctrl;
                bool down = frame.pressed == ctrl;
                auto cx = box.left + box.width * 0.5f;
                auto cy = box.top + box.height * 0.5f;
                if (ctrl == Control::play) {
                    ink->SetColor(ColorF(light ? 0x0f172au : 0xffffffu));
                    ink->SetOpacity(light ? (down  ? 0.15f
                                             : hot ? 0.11f
                                                   : 0.08f)
                                          : (down  ? 0.20f
                                             : hot ? 0.16f
                                                   : 0.12f));
                    dc->FillEllipse(Ellipse(Point2F(cx, cy), box.width * 0.5f, box.height * 0.5f), ink.Get());
                } else if (hot || down) {
                    ink->SetColor(ColorF(light ? 0x0f172au : 0xffffffu));
                    ink->SetOpacity(light ? (down ? 0.13f : 0.07f) : (down ? 0.19f : 0.11f));
                    dc->FillEllipse(Ellipse(Point2F(cx, cy), box.width * 0.5f, box.height * 0.5f), ink.Get());
                }
                ink->SetColor(ColorF(textMain));
                ink->SetOpacity(ctrl == Control::play || hot ? 1.f : 0.80f);
                if (ctrl == Control::play) {
                    if (frame.playing) {
                        dc->FillRoundedRectangle(
                            RoundedRect(RectF(cx - 4.5f, cy - 5.5f, cx - 1.5f, cy + 5.5f), 1.f, 1.f), ink.Get());
                        dc->FillRoundedRectangle(
                            RoundedRect(RectF(cx + 1.5f, cy - 5.5f, cx + 4.5f, cy + 5.5f), 1.f, 1.f), ink.Get());
                    } else {
                        dc->SetTransform(Matrix3x2F::Scale(0.75f, 0.75f) * Matrix3x2F::Translation(cx + 1.f, cy));
                        dc->FillGeometry(triangle.Get(), ink.Get());
                        dc->SetTransform(Matrix3x2F::Identity());
                    }
                } else {
                    float dir = ctrl == Control::next ? 1.f : -1.f;
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(cx + dir * 3.5f - 1.f, cy - 4.5f, cx + dir * 3.5f + 1.f, cy + 4.5f), 0.8f,
                                    0.8f),
                        ink.Get());
                    dc->SetTransform(Matrix3x2F::Scale(dir * 0.55f, 0.55f) *
                                     Matrix3x2F::Translation(cx - dir * 1.5f, cy));
                    dc->FillGeometry(triangle.Get(), ink.Get());
                    dc->SetTransform(Matrix3x2F::Identity());
                }
            }
        }

        float tx = badgeX + badgeSize + 9.f;
        float tw = std::max(40.f, rightBound - tx);
        std::wstring noLyricFallback =
            frame.live ? resolveNoLyricText(frame, card.taskbar.noLyricDisplay) : std::wstring{};
        std::wstring_view mainLine =
            frame.live ? (frame.live->line.empty() ? std::wstring_view(noLyricFallback) : std::wstring_view(primary))
                       : (frame.alternate ? L"夜の向こう" : L"晚风经过海岸");
        std::wstring subLine;
        if (frame.live) {
            const auto secondary = frame.live->secondaryLyric(card.compactTranslation, card.chineseTwoLine);
            if (!secondary.empty())
                subLine = secondary;
            else if (!frame.live->title.empty())
                subLine =
                    frame.live->artist.empty() ? frame.live->title : (frame.live->title + L" - " + frame.live->artist);
        } else {
            subLine = frame.alternate ? L"Nightfall - DotIsle" : L"Afterglow - DotIsle";
        }

        prepLabel(36, mainLine, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tw);
        prepLabel(37, subLine, 11.f, DWRITE_FONT_WEIGHT_NORMAL, tw);

        dc->PushAxisAlignedClip(RectF(tx - 1.f, c.top, rightBound, c.top + c.height), D2D1_ANTIALIAS_MODE_ALIASED);
        if (frame.live && card.wordHighlight && frame.live->wordEnd && frame.live->wordEnd <= frame.live->line.size()) {
            auto edge = [&](UINT32 offset) {
                float horizontal{}, vertical{};
                DWRITE_HIT_TEST_METRICS metrics{};
                labels[36]->HitTestTextPosition(offset ? offset - 1 : 0, offset != 0, &horizontal, &vertical, &metrics);
                return horizontal;
            };
            float cutoff = std::lerp(edge(frame.live->wordStart), edge(frame.live->wordEnd), frame.wordFraction);
            ink->SetColor(ColorF(textMain));
            text(36, tx, c.top + 2.f, 0.56f);
            if (cutoff > 0.f) {
                dc->PushAxisAlignedClip(RectF(tx - 1.f, c.top, tx + cutoff, c.top + c.height),
                                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                ink->SetColor(ColorF(tbAccent));
                text(36, tx, c.top + 2.f, 1.f);
                dc->PopAxisAlignedClip();
            }
        } else {
            ink->SetColor(ColorF(textMain));
            text(36, tx, c.top + 2.f, 1.f);
        }
        ink->SetColor(ColorF(textMuted));
        text(37, tx, c.top + 17.5f, 0.9f);
        dc->PopAxisAlignedClip();

        // 底部细进度丝
        float railEnd = hovered ? rightBound : (c.left + c.width - 16.f);
        float rw = std::max(20.f, railEnd - tx);
        float ry = c.top + c.height - 5.f;
        ink->SetColor(ColorF(light ? 0x0f172au : 0xffffffu));
        ink->SetOpacity(light ? 0.08f : 0.10f);
        dc->FillRoundedRectangle(RoundedRect(RectF(tx, ry, tx + rw, ry + 2.f), 1.f, 1.f), ink.Get());
        if (frame.progress > 0.002f) {
            ink->SetColor(ColorF(light ? 0x0f62feu : card.lyricColor));
            ink->SetOpacity(0.92f);
            dc->FillRoundedRectangle(
                RoundedRect(RectF(tx, ry, tx + std::max(2.f, rw * std::clamp(frame.progress, 0.f, 1.f)), ry + 2.f), 1.f,
                            1.f),
                ink.Get());
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void render(const Frame& frame) {
        invalidateLocaleCacheIfNeeded();
        activeTextScale = clampTextScale(frame.textScale);
        syncHighContrast(frame);
        const double springNowSec =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - springOrigin).count();
        const bool buttonMotionAllowed =
            frame.activity
                ? a11y::isAppMotionAllowed(frame.activity->animation, false, frame.activity->persistent.reducedMotion)
                : true;
        buttonSprings.beginFrame(springNowSec, buttonMotionAllowed);
        prepareActivity(frame);
        if (!frame.bottom) {
            updateCover(frame);
            if (frame.live && !frame.live->source.empty() && displayedSource != frame.live->source) {
                displayedSource = frame.live->source;
                sourceIcon = loadAppIcon(displayedSource);
            }
        }
        if (frame.live)
            updateText(frame);
        else if (!frame.bottom && compactFont != frame.activity->fontSize) {
            compactFont = frame.activity->fontSize;
            label(4, L"晚风经过海岸", L"Noto Sans SC", compactFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, 162);
            label(5, L"夜の向こう", L"Noto Sans JP", compactFont, DWRITE_FONT_WEIGHT_SEMI_BOLD, 162);
        }
        if (frame.topSnapPreview) {
            dc->BeginDraw();
            dc->Clear(ColorF(0, 0.f));
            const float pw = 250.f, ph = 42.f;
            const float pl = (canvasWidth - pw) * 0.5f;
            const float pt = top;
            ink->SetColor(ColorF(0x0b1220u));
            ink->SetOpacity(0.55f);
            dc->FillRoundedRectangle(RoundedRect(RectF(pl, pt, pl + pw, pt + ph), 21.f, 21.f), ink.Get());
            ink->SetColor(ColorF(0x7dd3fcu));
            ink->SetOpacity(0.88f);
            dc->DrawRoundedRectangle(RoundedRect(RectF(pl, pt, pl + pw, pt + ph), 21.f, 21.f), ink.Get(), 1.6f);
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
            check(dc->EndDraw());
            return;
        }
        if (frame.sideDock) {
            dc->BeginDraw();
            dc->Clear(ColorF(0, 0.f));
            paintSideDock(frame);
            if (frame.focusVisible && frame.focusRect.width > 0.f && frame.focusRect.height > 0.f) {
                a11y::drawFocusRing(dc.Get(), ink.Get(),
                                    a11y::DipRect{frame.focusRect.left, frame.focusRect.top, frame.focusRect.width,
                                                  frame.focusRect.height},
                                    frame.focusRadius, a11y::cachedSystemFocusRingStyle());
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(1.f);
            }
            check(dc->EndDraw());
            return;
        }
        if (frame.taskbar) {
            dc->BeginDraw();
            dc->Clear(ColorF(0, 0.f));
            paintTaskbarStrip(frame);
            if (frame.taskbarExpanded) {
                const Box cardBox = frame.taskbarCard;
                float side = 50.f, coverX = 18.f, coverY = 16.f, center = coverY + side / 2.f;
                bool panel = frame.activity->card == Card::music && frame.activity->panel;
                if (frame.activity->card == Card::music) {
                    transport.prepare(dc.Get(), demoCover, frame.activity->transport);
                    progress.prepare(dc.Get(), frame.activity->style, 0xffffff);
                }
                if (panel) {
                    preparePanel(frame);
                    const auto& box = frame.activity->panel->boxes[0];
                    if (box.width) {
                        coverX = box.left;
                        coverY = box.top;
                        side = box.width;
                        center = coverY + side / 2.f;
                    }
                }
                paintShell(RectF(cardBox.left, cardBox.top, cardBox.left + cardBox.width, cardBox.top + cardBox.height),
                           std::min(cardBox.height * 0.5f, frame.activity->radius), *frame.activity, false, true,
                           frame.age, frame.playing, nullptr, frame.hasCursor, frame.cursorX, frame.cursorY);
                auto origin = Matrix3x2F::Translation(cardBox.left, cardBox.top);
                dc->SetTransform(origin);
                dc->PushAxisAlignedClip(RectF(0, 0, cardBox.width, cardBox.height), D2D1_ANTIALIAS_MODE_ALIASED);
                if (panel)
                    paintPanel(frame, origin, 1.f, side, coverX, coverY, center);
                else if (frame.activity->card == Card::music) {
                    paintMusic(frame, origin, 1.f, 1.f, side, coverX, coverY, center);
                    paintSessionPill(frame, cardBox.width);
                } else
                    paintActivity(frame);
                dc->PopAxisAlignedClip();
                dc->SetTransform(Matrix3x2F::Identity());
            }
            if (frame.focusVisible && frame.focusRect.width > 0.f && frame.focusRect.height > 0.f) {
                a11y::drawFocusRing(dc.Get(), ink.Get(),
                                    a11y::DipRect{frame.focusRect.left, frame.focusRect.top, frame.focusRect.width,
                                                  frame.focusRect.height},
                                    frame.focusRadius, a11y::cachedSystemFocusRingStyle());
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(1.f);
            }
            check(dc->EndDraw());
            return;
        }
        if (frame.height < 42) {
            prepareMini(frame);
            if (labels[25]->GetMaxWidth() != frame.width - 36) check(labels[25]->SetMaxWidth(frame.width - 36));
        } else if (frame.height == 42 && frame.activity->card == Card::music) {
            // 保持单行最大宽度为 1024px（不截断不折行），交由 paintMusic 居中或跑马灯滚动显示
            for (unsigned index : {4u, 5u, 6u}) {
                if (labels[index] && labels[index]->GetMaxWidth() != 1024.f) check(labels[index]->SetMaxWidth(1024.f));
            }
        }
        // 常驻模式：EdgePeekTop (120x6 顶边微光条)
        if (frame.persistentShape == persistent::Shape::EdgePeekTop && !frame.hiddenStrip) {
            dc->BeginDraw();
            dc->Clear(ColorF(0, 0.f));
            float sx = (canvasWidth - frame.width) * 0.5f;
            float sy = 0.f;
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(frame.edgePeekHovered ? 0.85f : 0.38f);
            dc->FillRoundedRectangle(RoundedRect(RectF(sx, sy, sx + frame.width, sy + frame.height), 3.f, 3.f),
                                     ink.Get());
            ink->SetOpacity(1.f);
            check(dc->EndDraw());
            return;
        }
        // 右键隐藏成顶部蓝条时，使用弹簧动画四轴（宽/高/Y/圆角）平滑形变过渡（1:1 对照原版）
        const float stripBlend = frame.hiddenStrip
                                     ? std::clamp((22.f - frame.height) / 14.f, 0.f, 1.f)
                                     : (frame.height < 11.f ? std::clamp((11.f - frame.height) / 6.f, 0.f, 1.f) : 0.f);
        if (stripBlend >= 0.96f) {
            dc->BeginDraw();
            dc->Clear(ColorF(0, 0.f));
            float sx = (canvasWidth - frame.width) * 0.5f;
            float sy = frame.posY;
            float sr = std::max(2.f, frame.radius);
            ink->SetColor(ColorF(0x3b82f6u));
            ink->SetOpacity(0.92f);
            dc->FillRoundedRectangle(RoundedRect(RectF(sx, sy, sx + frame.width, sy + frame.height), sr, sr),
                                     ink.Get());
            ink->SetColor(ColorF(0x93c5fdu));
            ink->SetOpacity(0.60f);
            dc->DrawRoundedRectangle(RoundedRect(RectF(sx, sy, sx + frame.width, sy + frame.height), sr, sr), ink.Get(),
                                     0.75f);
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
            check(dc->EndDraw());
            return;
        }
        float left = (canvasWidth - frame.width) / 2;
        const float shellTop = frame.posY;
        float medium = std::clamp((frame.height - 42) / 50, 0.f, 1.f);
        float large = std::clamp((frame.height - 92) / 76, 0.f, 1.f);
        float side = 30 + 16 * medium + 4 * large;
        float coverX = 10 + 8 * medium, coverY = 6 + 12 * medium - 2 * large;
        float center = coverY + side / 2;
        bool panel = frame.activity->card == Card::music && frame.activity->panel && large > 0;
        if (frame.activity->card == Card::music && large > 0)
            transport.prepare(dc.Get(), demoCover, frame.activity->transport);
        if (panel) {
            preparePanel(frame);
            const auto& box = frame.activity->panel->boxes[0];
            if (box.width) {
                coverX = std::lerp(coverX, box.left, large);
                coverY = std::lerp(coverY, box.top, large);
                side = std::lerp(side, box.width, large);
                center = coverY + side / 2;
            }
        }
        if (medium > 0 && frame.activity->card == Card::music)
            progress.prepare(dc.Get(), frame.activity->style, 0xffffff);
        float reveal = frame.dual && frame.height >= 33.f && frame.width <= (canvasWidth - 60.f)
                           ? std::max(0.f, 1 - (std::max(0.f, frame.height - 42.f)) / 7.56f)
                           : 0.f;
        if (reveal > 0)
            prepareSatellite(frame);
        else {
            satellite.Reset();
            satelliteKey.reset();
        }
        dc->BeginDraw();
        dc->Clear(ColorF(0, 0.f));
        const bool mainMotionAllowed =
            frame.activity && frame.activity->animation && !frame.activity->persistent.reducedMotion;
        const auto mainCrystalTiming = a11y::clampCrystalTiming(frame.age, frame.rippleAge, mainMotionAllowed);
        CrystalParams crystalParams{frame.width,
                                    frame.height,
                                    frame.radius,
                                    scale,
                                    mainCrystalTiming.age,
                                    mainCrystalTiming.rippleAge,
                                    coverX + side * 0.5f,
                                    center,
                                    frame.alternate ? 1.f : 0.f,
                                    side * 0.5f,
                                    {}};
        paintShell(RectF(left, shellTop, left + frame.width, shellTop + frame.height), frame.radius, *frame.activity,
                   frame.activity->card == Card::notice, frame.height > 100.f, mainCrystalTiming.age, frame.playing,
                   &crystalParams, frame.hasCursor, frame.cursorX, frame.cursorY);
        const float effectiveStrip = frame.morphActive ? frame.stripMix : stripBlend;
        if (effectiveStrip > 0.015f) {
            // 1:1 复刻原版顶部蓝条材质平滑融合
            ink->SetColor(ColorF(0x3b82f6u));
            ink->SetOpacity(0.90f * effectiveStrip);
            dc->FillRoundedRectangle(RoundedRect(RectF(left, shellTop, left + frame.width, shellTop + frame.height),
                                                 frame.radius, frame.radius),
                                     ink.Get());
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        }
        if (reveal > 0) {
            const float halfCanvas = canvasWidth * 0.5f;
            const float targetOffset = std::round((Satellite::center(frame.width) - halfCanvas) * scale) / scale;
            const float elasticDetach = std::lerp(-Satellite::gap - Satellite::radius, 0.f, reveal);
            const float centerX = halfCanvas + targetOffset + elasticDetach;
            const float centerY = shellTop + frame.height * 0.5f;
            const float halfSize = 24.f * (.82f + .18f * reveal);
            dc->DrawBitmap(satellite.Get(),
                           RectF(centerX - halfSize, centerY - halfSize, centerX + halfSize, centerY + halfSize),
                           reveal, D2D1_INTERPOLATION_MODE_LINEAR, RectF(0, 0, 48, 48));
        }
        auto clipOrigin = Matrix3x2F::Translation(left, shellTop);
        dc->SetTransform(clipOrigin);
        dc->PushAxisAlignedClip(RectF(0, 0, frame.width, frame.height), D2D1_ANTIALIAS_MODE_ALIASED);
        auto origin = Matrix3x2F::Translation(left + frame.switchOffset, shellTop);
        dc->SetTransform(origin);
        const bool inlineStrip = frame.persistentShape == persistent::Shape::TierS_Strip &&
                                 (!frame.stripTiles.empty() || !frame.pillBarLayout.groups.empty());
        const bool mini = !inlineStrip && frame.height < 36.f;
        const float miniContentAlpha = frame.morphActive ? frame.miniAlpha : (mini ? 1.f - effectiveStrip : 0.f);
        const float morphAlpha = frame.activity->card == Card::music
                                     ? std::max(frame.classicAlpha, frame.cardAlpha)
                                     : std::clamp(1.f - effectiveStrip - miniContentAlpha, 0.f, 1.f);
        const float mainContentAlpha = frame.morphActive ? morphAlpha : (mini ? 0.f : 1.f - effectiveStrip);
        if (miniContentAlpha > 0.02f && labels[25]) {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(miniContentAlpha);
            if (frame.activity->card == Card::timer) {
                const auto& timer = *frame.activity;
                const float width = std::min(measuredMini + 4, frame.width - 36);
                const float start = (frame.width - width) / 2;
                const float digits = std::min(width, miniFont * .58f * timer.value.size());
                drawTimer(frame, timer.value, 0, start, (frame.height - 14) / 2, digits, 14, miniFont,
                          DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, miniContentAlpha);
                if (width > digits + 8)
                    drawCachedText(21, timer.title, miniFont, DWRITE_FONT_WEIGHT_MEDIUM, start + digits + 6,
                                   (frame.height - 14) / 2, width - digits - 6, 14, DWRITE_TEXT_ALIGNMENT_LEADING,
                                   0xffffffu, miniContentAlpha);
            } else
                dc->DrawTextLayout(Point2F(18, (frame.height - 14) / 2), labels[25].Get(), ink.Get(),
                                   D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            const unsigned miniTint =
                frame.activity->card != Card::music
                    ? activityTint(*frame.activity)
                    : (frame.activity->coverBackground ? resolveAccent(*frame.activity) : 0xa9e6cd);
            ink->SetColor(ColorF(miniTint));
            ink->SetOpacity(miniContentAlpha);
            dc->FillEllipse(Ellipse(Point2F(11, frame.height / 2), 2.5f, 2.5f), ink.Get());
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        }
        if (mainContentAlpha > 0.02f && frame.height >= 20.f) {
            bool pushFade = mainContentAlpha < 0.99f;
            if (pushFade) {
                dc->PushLayer(LayerParameters1(InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                               Matrix3x2F::Identity(), mainContentAlpha),
                              ensureContentFadeLayer());
            }
            if (inlineStrip && frame.activity->card != Card::clock) {
                paintInlineStrip(frame);
            } else if (panel)
                paintPanel(frame, origin, large, side, coverX, coverY, center);
            else if (frame.activity->card == Card::music)
                paintMusic(frame, origin, medium, large, side, coverX, coverY, center);
            else
                paintActivity(frame);
            if (pushFade) dc->PopLayer();
        }
        // compact_pager 底部 3px 页码圆点（当前页拉伸为 10x3px 胶囊，停滚 1200ms 后 300ms 淡出）
        if (frame.pagerDotsAlpha > 0.02f && frame.pagerTotal > 1 && frame.height >= 36.f && frame.height <= 48.f) {
            const float dotGap = 4.f;
            const float totalW = (frame.pagerTotal - 1) * (3.f + dotGap) + 10.f;
            float dx = (frame.width - totalW) * 0.5f;
            const float dy = frame.height - 5.5f;
            for (int i = 0; i < frame.pagerTotal; ++i) {
                const bool cur = (i == frame.pagerIndex);
                const float dw = cur ? 10.f : 3.f;
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity((cur ? 0.90f : 0.32f) * frame.pagerDotsAlpha);
                dc->FillRoundedRectangle(RoundedRect(RectF(dx, dy, dx + dw, dy + 3.f), 1.5f, 1.5f), ink.Get());
                dx += dw + dotGap;
            }
            ink->SetOpacity(1.f);
        }
        dc->PopAxisAlignedClip();
        dc->SetTransform(Matrix3x2F::Identity());
        if (frame.focusVisible && frame.focusRect.width > 0.f && frame.focusRect.height > 0.f) {
            a11y::drawFocusRing(
                dc.Get(), ink.Get(),
                a11y::DipRect{frame.focusRect.left, frame.focusRect.top, frame.focusRect.width, frame.focusRect.height},
                frame.focusRadius, a11y::cachedSystemFocusRingStyle());
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        }
        check(dc->EndDraw());
    }

    // 常驻模式状态条（Apple HIG 纯黑 OLED 胶囊风）：纯黑 #000000 表面 + 0.5-1px 微妙白边 + 紧凑左/中/右微距分组
    void paintPillGroupedStrip(const Frame& frame, float opacity = 1.f) {
        const auto& card = *frame.activity;
        const auto& layout = frame.pillBarLayout;
        const float ts = clampTextScale(activeTextScale);
        const float stripH = 42.f;
        const float cy = stripH * 0.5f;
        const float opMul = opacity * std::clamp(frame.stripOpacity, 0.2f, 1.f);

        const auto oled = apple_hig::persistentOledPalette();
        const unsigned textPrimary = oled.textPrimaryRgb;
        const unsigned textSecondary = oled.textSecondaryRgb;
        const float strokeWidth = apple_hig::innerStrokeWidthForScale(scale);

        // 外层 42px 纯黑 OLED 胶囊表面 + 0.5-1px 微妙白色内描边
        {
            const D2D1_RECT_F outerR = RectF(0.f, 0.f, frame.width, stripH);
            ink->SetColor(ColorF(pal.highContrast ? pal.surfaceBg : oled.outerBgRgb));
            ink->SetOpacity(opMul);
            dc->FillRoundedRectangle(RoundedRect(outerR, 21.f, 21.f), ink.Get());
            ink->SetColor(ColorF(pal.highContrast ? pal.surfaceBorder : oled.borderRgb));
            ink->SetOpacity((pal.highContrast ? 1.f : oled.borderAlpha) * opMul);
            const float inset = strokeWidth * 0.5f;
            dc->DrawRoundedRectangle(
                RoundedRect(RectF(inset, inset, frame.width - inset, stripH - inset), 21.f - inset, 21.f - inset),
                ink.Get(), strokeWidth);
        }

        auto drawFixedText = [&](std::wstring_view s, float x, float y, float w, float h, float sz,
                                 DWRITE_FONT_WEIGHT wt, unsigned rgb, float alpha,
                                 DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER, bool tabular = false) {
            drawCachedUiText(s, x, y, w, h, sz, wt, pal.highContrast ? pal.textPrimary : rgb, alpha * opMul, align,
                             tabular);
        };

        auto isZoneHovered = [&](std::wstring_view zoneId) -> bool {
            if (frame.pillHoverZone < 0 || static_cast<size_t>(frame.pillHoverZone) >= layout.hitZones.size())
                return false;
            return layout.hitZones[static_cast<size_t>(frame.pillHoverZone)].id == zoneId;
        };

        SYSTEMTIME st{};
        GetLocalTime(&st);

        for (size_t gi = 0; gi < layout.groups.size(); ++gi) {
            const auto& g = layout.groups[gi];
            const D2D1_RECT_F gRect = RectF(g.rect.left, g.rect.top, g.rect.right, g.rect.bottom);
            const float gW = g.rect.width();

            // 分组间使用极简 1px 微妙白线分隔，移除 M3E 厚重 Tonal 色块底
            if (gi > 0) {
                const float divX = (layout.groups[gi - 1].rect.right + g.rect.left) * 0.5f;
                ink->SetColor(ColorF(oled.dividerRgb));
                ink->SetOpacity(oled.dividerAlpha * opMul);
                dc->DrawLine(Point2F(divX, 11.f), Point2F(divX, stripH - 11.f), ink.Get(), strokeWidth);
            }

            if (g.kind == persistent::PillGroupKind::Media) {
                const unsigned waveColor = card.colorSource == L"Custom" ? card.seedColor : oled.accentBlueRgb;
                if (isZoneHovered(L"media")) {
                    ink->SetColor(ColorF(oled.hoverRgb));
                    ink->SetOpacity(oled.hoverAlpha * opMul);
                    dc->FillRoundedRectangle(RoundedRect(gRect, g.radius, g.radius), ink.Get());
                }

                // 24x24 专辑缩略封面（连续圆角 6px）
                const float coverSize = 24.f;
                const float coverX = g.rect.left + 10.f;
                const float coverY = g.rect.top + 5.f;
                const D2D1_RECT_F coverR = RectF(coverX, coverY, coverX + coverSize, coverY + coverSize);
                if (cover) {
                    coverBrush->SetTransform(
                        Matrix3x2F::Scale(coverSize / cover->GetSize().width, coverSize / cover->GetSize().height) *
                        Matrix3x2F::Translation(coverX, coverY));
                    coverBrush->SetOpacity(opMul);
                    dc->FillRoundedRectangle(RoundedRect(coverR, 6.f, 6.f), coverBrush.Get());
                    coverBrush->SetOpacity(1.f);
                } else {
                    ink->SetColor(ColorF(oled.quickBtnIdleRgb));
                    ink->SetOpacity(opMul);
                    dc->FillRoundedRectangle(RoundedRect(coverR, 6.f, 6.f), ink.Get());
                    ink->SetColor(ColorF(waveColor));
                    ink->SetOpacity(0.95f * opMul);
                    dc->FillEllipse(Ellipse(Point2F(coverX + 12.f, coverY + 12.f), 4.f, 4.f), ink.Get());
                }

                // 曲名 / 实时歌词
                std::wstring mediaLabel = L"DotIsle 待机中";
                if (frame.live && !frame.live->title.empty()) {
                    mediaLabel = !frame.live->line.empty()
                                     ? frame.live->line
                                     : (frame.live->artist.empty() ? frame.live->title
                                                                   : (frame.live->title + L" · " + frame.live->artist));
                } else if (!card.title.empty() && card.card == Card::music) {
                    mediaLabel = card.title;
                }
                const float textX = coverX + coverSize + 8.f;
                const float textW = std::max(28.f, gW - 76.f);
                drawFixedText(mediaLabel, textX, g.rect.top, textW, g.rect.height(), 12.f, DWRITE_FONT_WEIGHT_MEDIUM,
                              textPrimary, 0.96f, DWRITE_TEXT_ALIGNMENT_LEADING);

                // 4 根律动波形条
                const float eqX = g.rect.right - 28.f;
                const float eqBaseY = g.rect.bottom - 10.f;
                const bool animEq = frame.playing && card.animation && !card.persistent.reducedMotion;
                static constexpr float kPhase[4]{0.0f, 1.3f, 2.6f, 0.8f};
                static constexpr float kStaticH[4]{6.f, 12.f, 9.f, 7.f};
                ink->SetColor(ColorF(waveColor));
                ink->SetOpacity(0.94f * opMul);
                for (int b = 0; b < 4; ++b) {
                    const float bh =
                        animEq ? (4.5f + 9.5f * (0.5f + 0.5f * std::sin(frame.age * (5.2f + b * 1.1f) + kPhase[b])))
                               : kStaticH[b];
                    const float bx = eqX + static_cast<float>(b) * 4.5f;
                    dc->FillRoundedRectangle(RoundedRect(RectF(bx, eqBaseY - bh, bx + 2.5f, eqBaseY), 1.25f, 1.25f),
                                             ink.Get());
                }
            } else if (g.kind == persistent::PillGroupKind::Telemetry) {
                if (isZoneHovered(L"telemetry")) {
                    ink->SetColor(ColorF(oled.hoverRgb));
                    ink->SetOpacity(oled.hoverAlpha * opMul);
                    dc->FillRoundedRectangle(RoundedRect(gRect, g.radius, g.radius), ink.Get());
                }

                float cursor = g.rect.left + 12.f;
                bool drewRing = false;
                auto drawRingItem = [&](const wchar_t* prefix, int pct, const std::wstring& subText, unsigned ringCol) {
                    if (drewRing) cursor += 12.f;
                    const bool valid = pct >= 0;
                    const float pctVal = valid ? static_cast<float>(std::clamp(pct, 0, 100)) : 0.f;
                    drawQuotaArc(cursor + 9.f, cy, 7.5f, 2.2f, pctVal, ringCol, (valid ? 0.96f : 0.42f) * opMul, false);
                    const std::wstring mainStr =
                        std::wstring(prefix) + L" " + (valid ? (std::to_wstring(pct) + L"%") : L"—");
                    drawFixedText(mainStr, cursor + 22.f, g.rect.top, 42.f * ts, g.rect.height(), 11.5f,
                                  DWRITE_FONT_WEIGHT_SEMI_BOLD, textPrimary, valid ? 0.96f : 0.48f,
                                  DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    if (!subText.empty()) {
                        drawFixedText(subText, cursor + 63.f * ts, g.rect.top + 1.f, 34.f * ts, g.rect.height(), 10.f,
                                      DWRITE_FONT_WEIGHT_NORMAL, textSecondary, 0.90f, DWRITE_TEXT_ALIGNMENT_LEADING,
                                      true);
                    }
                    cursor += 96.f * ts;
                    drewRing = true;
                };

                if (g.hasCpu) {
                    drawRingItem(L"C", card.residentCpu, persistent::fmtGhz(card.residentCpuFreqGhz),
                                 apple_hig::kSystemBlue);
                }
                if (g.hasGpu) {
                    drawRingItem(L"G", card.residentGpu, persistent::fmtGib(card.residentGpuVramGib),
                                 apple_hig::kSystemIndigo);
                }
                if (g.hasMemory) {
                    drawRingItem(L"M", card.residentMem, persistent::fmtGib(card.residentMemUsedGib),
                                 apple_hig::kSystemGreen);
                }
                if (g.hasNetwork) {
                    if (drewRing) {
                        ink->SetColor(ColorF(oled.dividerRgb));
                        ink->SetOpacity(oled.dividerAlpha * opMul);
                        dc->DrawLine(Point2F(cursor + 2.f, g.rect.top + 7.f),
                                     Point2F(cursor + 2.f, g.rect.bottom - 7.f), ink.Get(), strokeWidth);
                        cursor += 10.f;
                    }
                    const std::wstring up = L"↑ " + persistent::fmtBytesRate(card.residentNetTxKbps, true);
                    const std::wstring dn = L"↓ " + persistent::fmtBytesRate(card.residentNetRxKbps, true);
                    drawFixedText(up, cursor, g.rect.top + 3.f, 60.f * ts, 14.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  apple_hig::kSystemGreen, 0.95f, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    drawFixedText(dn, cursor, g.rect.top + 17.f, 60.f * ts, 14.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  apple_hig::kSystemBlue, 0.95f, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                }
            } else if (g.kind == persistent::PillGroupKind::Environment) {
                if ((g.hasClock || g.hasWeather) && isZoneHovered(L"env_clock_weather")) {
                    const D2D1_RECT_F cwR = RectF(g.clockWeatherRect.left, g.clockWeatherRect.top,
                                                  g.clockWeatherRect.right, g.clockWeatherRect.bottom);
                    ink->SetColor(ColorF(oled.hoverRgb));
                    ink->SetOpacity(oled.hoverAlpha * opMul);
                    dc->FillRoundedRectangle(RoundedRect(cwR, g.radius, g.radius), ink.Get());
                }

                float cursor = g.rect.left + ((g.hasClock || g.hasWeather) ? 12.f : 6.f);
                if (g.hasClock) {
                    const std::wstring clockStr =
                        (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24)
                            ? std::format(L"{:02}:{:02}:{:02}", st.wHour, st.wMinute, st.wSecond)
                            : std::format(L"{:02}:{:02}", st.wHour, st.wMinute);
                    const float cw =
                        (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24 ? 60.f : 44.f) * ts;
                    drawFixedText(clockStr, cursor, g.rect.top, cw, g.rect.height(), 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  textPrimary, 0.96f, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    cursor += cw + 8.f;
                }
                if (g.hasWeather) {
                    const std::wstring weatherStr =
                        card.residentWeatherTemp > -900 ? (std::to_wstring(card.residentWeatherTemp) + L"°") : L"—°";
                    drawFixedText(weatherStr, cursor, g.rect.top, 48.f * ts, g.rect.height(), 12.f,
                                  DWRITE_FONT_WEIGHT_MEDIUM, textSecondary, 0.94f, DWRITE_TEXT_ALIGNMENT_LEADING, true);
                }

                // 麦克风一键静音按钮（24x24 Apple 语义色胶囊）
                if (g.hasMic) {
                    const float mcx = (g.micRect.left + g.micRect.right) * 0.5f;
                    const float mcy = (g.micRect.top + g.micRect.bottom) * 0.5f;
                    const bool micHot = isZoneHovered(L"env_mic");
                    const unsigned micBg = card.residentMicMuted
                                               ? oled.accentRedRgb
                                               : (micHot ? oled.quickBtnHoverRgb : oled.quickBtnIdleRgb);
                    ink->SetColor(ColorF(micBg));
                    ink->SetOpacity(opMul);
                    dc->FillEllipse(Ellipse(Point2F(mcx, mcy), 12.f, 12.f), ink.Get());
                    ink->SetColor(ColorF(0xFFFFFFu));
                    ink->SetOpacity(0.95f * opMul);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(mcx - 2.3f, mcy - 5.5f, mcx + 2.3f, mcy + 1.0f), 2.3f, 2.3f), ink.Get());
                    dc->DrawLine(Point2F(mcx, mcy + 2.5f), Point2F(mcx, mcy + 5.5f), ink.Get(), 1.4f);
                    dc->DrawLine(Point2F(mcx - 3.f, mcy + 5.5f), Point2F(mcx + 3.f, mcy + 5.5f), ink.Get(), 1.4f);
                    if (card.residentMicMuted) {
                        dc->DrawLine(Point2F(mcx - 5.f, mcy - 5.f), Point2F(mcx + 5.f, mcy + 5.f), ink.Get(), 1.6f);
                    }
                }

                // 置顶防降透明图钉按钮（24x24 Apple 语义蓝/中性深灰胶囊）
                if (g.hasPin) {
                    const float pcx = (g.pinRect.left + g.pinRect.right) * 0.5f;
                    const float pcy = (g.pinRect.top + g.pinRect.bottom) * 0.5f;
                    const bool pinHot = isZoneHovered(L"env_pin");
                    const unsigned pinBg = frame.stripPinned ? oled.accentBlueRgb
                                                             : (pinHot ? oled.quickBtnHoverRgb : oled.quickBtnIdleRgb);
                    ink->SetColor(ColorF(pinBg));
                    ink->SetOpacity(opMul);
                    dc->FillEllipse(Ellipse(Point2F(pcx, pcy), 12.f, 12.f), ink.Get());
                    ink->SetColor(ColorF(0xFFFFFFu));
                    ink->SetOpacity(0.95f * opMul);
                    dc->FillEllipse(Ellipse(Point2F(pcx, pcy - 2.2f), 3.0f, 3.0f), ink.Get());
                    dc->DrawLine(Point2F(pcx, pcy + 0.8f), Point2F(pcx, pcy + 5.6f), ink.Get(), 1.6f);
                }
            }
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    // 常驻自由拼接长条（TierS_Strip）渲染：支持 Stacked 双行精致风（高 42）与 Inline 单行极简风（高 34）
    void paintInlineStrip(const Frame& frame, float opacity = 1.f) {
        const auto& card = *frame.activity;
        if (card.persistent.stripStyle == persistent::StripStyle::PillGrouped && !frame.pillBarLayout.groups.empty()) {
            paintPillGroupedStrip(frame, opacity);
            return;
        }
        const bool inl = (card.persistent.stripStyle == persistent::StripStyle::Inline);
        const float ts = clampTextScale(activeTextScale);
        const float stripH = inl ? 34.f : 42.f;
        const float cy = stripH * 0.5f;
        const float opMul = opacity * std::clamp(frame.stripOpacity, 0.2f, 1.f);
        auto drawFixedText = [&](std::wstring_view s, float x, float y, float w, float h, float sz,
                                 DWRITE_FONT_WEIGHT wt, unsigned rgb, float alpha,
                                 DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER) {
            drawCachedUiText(s, x, y, w, h, sz, wt, pal.highContrast ? pal.textPrimary : rgb, alpha * opMul, align);
        };

        auto drawMetricRingTile = [&](float tx, float tw, const wchar_t* letter, const wchar_t* inlLabel, int pct,
                                      const std::wstring& subText, unsigned ringColor) {
            const bool valid = pct >= 0;
            const std::wstring pctStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
            const float intensity = valid ? 1.f : 0.48f;
            const float r = inl ? 6.f : 10.f;
            drawQuotaArc(tx + r + 1, cy, r, 2.3f, static_cast<float>(pct), ringColor, intensity * opMul);
            const float left = tx + 2 * r + 7;
            if (inl) {
                drawFixedText(inlLabel, left, 0, 24, stripH, 10, DWRITE_FONT_WEIGHT_SEMI_BOLD, ringColor, intensity,
                              DWRITE_TEXT_ALIGNMENT_LEADING);
                drawFixedText(pctStr, left + 23, 0, tw - 42, stripH, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu,
                              intensity);
            } else {
                drawFixedText(letter, tx + 1, cy - 9, 22, 18, 10, DWRITE_FONT_WEIGHT_BOLD, ringColor, intensity);
                drawFixedText(pctStr, left, 3, tw - 29, 20, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, intensity,
                              DWRITE_TEXT_ALIGNMENT_LEADING);
                drawFixedText(subText, left, 22, tw - 29, 15, 10, DWRITE_FONT_WEIGHT_NORMAL, pal.accentMuted, 1.f,
                              DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        };

        SYSTEMTIME st{};
        GetLocalTime(&st);
        static constexpr const wchar_t* kWeekdays[]{L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"};

        for (size_t i = 0; i < frame.stripTiles.size(); ++i) {
            const auto& tile = frame.stripTiles[i];
            if (i > 0) {
                const float sepX = tile.x - (inl ? 6.5f : 8.5f) * ts;
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.28f * opMul);
                dc->FillEllipse(Ellipse(Point2F(sepX, cy), 1.4f, 1.4f), ink.Get());
            }
            if (static_cast<int>(i) == frame.stripHoverTile) {
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.08f * opMul);
                dc->FillRoundedRectangle(
                    RoundedRect(RectF(tile.x - 4.f, 4.f, tile.x + tile.width + 4.f, stripH - 4.f), 12.f, 12.f),
                    ink.Get());
            }

            if (tile.isOverflow) {
                std::wstring badge = L"+" + std::to_wstring(std::max(1, frame.stripOverflowCount));
                drawFixedText(badge, tile.x, 0.f, tile.width, stripH, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu,
                              0.85f);
            } else if (tile.id == L"clock") {
                if (!inl && card.persistent.idleClockFormat == persistent::ClockFormat::DateHm) {
                    const auto buf = std::format(L"{:02}:{:02}", st.wHour, st.wMinute);
                    drawFixedText(buf, tile.x, 4.f, tile.width, 18.f, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu,
                                  0.96f);
                    const auto dbuf = std::format(L"{:02}/{:02} {}", st.wMonth, st.wDay,
                                                  kWeekdays[std::min<unsigned>(st.wDayOfWeek, 6)]);
                    drawFixedText(dbuf, tile.x, 22.f, tile.width, 15.f, 9.5f, DWRITE_FONT_WEIGHT_NORMAL,
                                  pal.textPrimary, pal.stripSecondaryAlpha);
                } else {
                    std::wstring buf;
                    if (card.persistent.idleClockFormat == persistent::ClockFormat::Hm24) {
                        buf = std::format(L"{:02}:{:02}", st.wHour, st.wMinute);
                    } else if (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24) {
                        buf = std::format(L"{:02}:{:02}:{:02}", st.wHour, st.wMinute, st.wSecond);
                    } else {
                        buf = std::format(L"{:02}/{:02} {:02}:{:02}", st.wMonth, st.wDay, st.wHour, st.wMinute);
                    }
                    drawFixedText(buf, tile.x, 0.f, tile.width, stripH, inl ? 12.f : 12.5f,
                                  DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.96f);
                }
            } else if (tile.id == L"cpu") {
                std::wstring sub = persistent::fmtGhz(card.residentCpuFreqGhz);
                if (sub.empty()) sub = L"CPU";
                drawMetricRingTile(tile.x, tile.width, L"C", L"CPU", card.residentCpu, sub, pal.accentSky);
            } else if (tile.id == L"gpu") {
                std::wstring sub = persistent::fmtGib(card.residentGpuVramGib);
                if (sub.empty()) sub = L"GPU";
                drawMetricRingTile(tile.x, tile.width, L"G", L"GPU", card.residentGpu, sub, pal.accentAmber);
            } else if (tile.id == L"memory") {
                std::wstring sub = persistent::fmtGib(card.residentMemUsedGib);
                if (sub.empty()) sub = L"内存";
                drawMetricRingTile(tile.x, tile.width, L"M", L"RAM", card.residentMem, sub, pal.accentLilac);
            } else if (tile.id == L"network") {
                if (inl) {
                    std::wstring s = L"↑" + persistent::fmtBytesRate(card.residentNetTxKbps, true) + L" ↓" +
                                     persistent::fmtBytesRate(card.residentNetRxKbps, true);
                    drawFixedText(s, tile.x, 0.f, tile.width, stripH, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu,
                                  0.90f);
                } else {
                    std::wstring up = L"↑ " + persistent::fmtBytesRate(card.residentNetTxKbps, false);
                    std::wstring dn = L"↓ " + persistent::fmtBytesRate(card.residentNetRxKbps, false);
                    drawFixedText(up, tile.x, 4.f, tile.width, 16.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x38bdf8u,
                                  0.92f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    drawFixedText(dn, tile.x, 21.f, tile.width, 16.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x30d158u,
                                  0.92f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
            } else if (tile.id == L"disk") {
                if (inl) {
                    std::wstring s = L"R " + persistent::fmtBytesRate(card.residentDiskReadKbps, true) + L" W " +
                                     persistent::fmtBytesRate(card.residentDiskWriteKbps, true);
                    drawFixedText(s, tile.x, 0.f, tile.width, stripH, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu,
                                  0.90f);
                } else {
                    std::wstring r = L"R " + persistent::fmtBytesRate(card.residentDiskReadKbps, false);
                    std::wstring w = L"W " + persistent::fmtBytesRate(card.residentDiskWriteKbps, false);
                    drawFixedText(r, tile.x, 4.f, tile.width, 16.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu,
                                  0.88f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    drawFixedText(w, tile.x, 21.f, tile.width, 16.f, 10.f, DWRITE_FONT_WEIGHT_NORMAL, 0xffffffu, 0.62f,
                                  DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
            } else if (tile.id == L"weather") {
                ink->SetColor(ColorF(card.residentWeatherTemp > -900 ? 0xf59e0bu : 0xffffffu));
                ink->SetOpacity((card.residentWeatherTemp > -900 ? 0.95f : 0.35f) * opMul);
                dc->FillEllipse(Ellipse(Point2F(tile.x + 10.f, cy), 5.5f, 5.5f), ink.Get());
                std::wstring tempStr =
                    card.residentWeatherTemp > -900 ? (std::to_wstring(card.residentWeatherTemp) + L"°") : L"—";
                drawFixedText(tempStr, tile.x + 18.f, 0.f, tile.width - 18.f, stripH, 12.f,
                              DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, card.residentWeatherTemp > -900 ? 0.95f : 0.35f,
                              DWRITE_TEXT_ALIGNMENT_LEADING);
            } else if (tile.id == L"battery") {
                const int pct = card.residentHostBattery;
                const bool valid = pct >= 0;
                const unsigned col = !valid ? 0xffffffu : (pct <= 10 ? 0xef4444u : (pct <= 20 ? 0xff9f0au : 0x30d158u));
                if (inl) {
                    ink->SetColor(ColorF(0xffffffu));
                    ink->SetOpacity(0.65f * opMul);
                    dc->DrawRoundedRectangle(RoundedRect(RectF(tile.x, cy - 5.f, tile.x + 18.f, cy + 5.f), 2.5f, 2.5f),
                                             ink.Get(), 1.2f);
                    dc->FillRectangle(RectF(tile.x + 19.f, cy - 2.f, tile.x + 20.5f, cy + 2.f), ink.Get());
                    if (valid) {
                        ink->SetColor(ColorF(col));
                        ink->SetOpacity(0.95f * opMul);
                        dc->FillRoundedRectangle(
                            RoundedRect(RectF(tile.x + 2.f, cy - 3.f, tile.x + 2.f + 14.f * (pct / 100.f), cy + 3.f),
                                        1.5f, 1.5f),
                            ink.Get());
                    }
                    std::wstring pStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
                    drawFixedText(pStr, tile.x + 23.f, 0.f, tile.width - 23.f, stripH, 11.f,
                                  DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, valid ? 0.94f : 0.35f,
                                  DWRITE_TEXT_ALIGNMENT_LEADING);
                } else {
                    drawQuotaArc(tile.x + 11.f, cy, 10.f, 2.2f, valid ? static_cast<float>(pct) : 0.f, col,
                                 (valid ? 0.96f : 0.35f) * opMul);
                    std::wstring pStr = valid ? std::to_wstring(pct) : L"—";
                    drawFixedText(pStr, tile.x + 1.f, cy - 9.f, 20.f, 18.f, 9.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  0xffffffu, valid ? 0.95f : 0.35f);
                }
            } else if (tile.id == L"devices") {
                const int pct = card.residentDeviceBattery;
                const bool valid = pct >= 0;
                const unsigned ringCol =
                    !valid ? 0xffffffu : (pct <= 10 ? 0xef4444u : (pct <= 20 ? 0xf59e0bu : 0x10b981u));
                drawQuotaArc(tile.x + 9.f, cy, 7.2f, 2.f, valid ? static_cast<float>(pct) : 0.f, ringCol,
                             (valid ? 1.f : 0.35f) * opMul);
                std::wstring pStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
                drawFixedText(pStr, tile.x + 19.f, 0.f, tile.width - 19.f, stripH, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              0xffffffu, valid ? 0.94f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else if (tile.id == L"ai_quota") {
                static constexpr unsigned kRingCols[]{0x22b8cfu, 0xa855f7u, 0x38bdf8u};
                if (!card.residentGauges.empty()) {
                    const size_t n = std::min<size_t>(card.residentGauges.size(), 3);
                    const float r = inl ? 7.f : 8.5f;
                    const float step = inl ? 18.f : 20.f;
                    for (size_t k = 0; k < n; ++k) {
                        const auto& gauge = card.residentGauges[k];
                        const int p = gauge.percent;
                        const unsigned c = p <= 5 ? 0xef4444u : (p <= 15 ? 0xf59e0bu : kRingCols[k % 3]);
                        const float cx = tile.x + r + 1.f + k * step;
                        drawQuotaArc(cx, cy, r, 1.6f, static_cast<float>(p), c, opMul);
                        quotaLogos.draw(dc.Get(), gauge.provider, true, cx, cy, 2 * r - 3, opMul);
                    }
                } else {
                    const int pct = card.residentQuotaPct;
                    const bool valid = pct >= 0;
                    const unsigned ringCol =
                        !valid ? 0xffffffu : (pct <= 5 ? 0xef4444u : (pct <= 10 ? 0xf59e0bu : 0x22b8cfu));
                    drawQuotaArc(tile.x + 9.f, cy, 7.5f, 2.f, valid ? static_cast<float>(pct) : 0.f, ringCol,
                                 (valid ? 1.f : 0.35f) * opMul);
                    std::wstring pStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
                    drawFixedText(pStr, tile.x + 20.f, 0.f, tile.width - 20.f, stripH, 11.5f,
                                  DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, valid ? 0.94f : 0.35f,
                                  DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            } else if (tile.id == L"todo") {
                const unsigned pending =
                    card.todoTotalCount >= card.todoDoneCount ? (card.todoTotalCount - card.todoDoneCount) : 0;
                ink->SetColor(ColorF(0x1677ffu));
                ink->SetOpacity(0.95f * opMul);
                dc->DrawEllipse(Ellipse(Point2F(tile.x + 9.f, cy), 5.5f, 5.5f), ink.Get(), 1.6f);
                std::wstring tStr = std::to_wstring(pending) + L" 项";
                drawFixedText(tStr, tile.x + 19.f, 0.f, tile.width - 19.f, stripH, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              0xffffffu, 0.94f, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else if (tile.id == L"notifications") {
                const bool hasUnread = card.unreadNotificationCount > 0;
                const float bx = hasUnread ? (tile.x + 9.f) : (tile.x + tile.width * 0.5f);
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity((hasUnread ? 0.94f : 0.46f) * opMul);
                dc->DrawRoundedRectangle(RoundedRect(RectF(bx - 4.5f, cy - 5.5f, bx + 4.5f, cy + 3.5f), 3.5f, 3.5f),
                                         ink.Get(), 1.5f);
                dc->DrawLine(Point2F(bx - 6.f, cy + 3.5f), Point2F(bx + 6.f, cy + 3.5f), ink.Get(), 1.4f);
                dc->FillEllipse(Ellipse(Point2F(bx, cy + 5.8f), 1.4f, 1.4f), ink.Get());
                if (hasUnread) {
                    const std::wstring badge = persistent::formatUnreadBadge(card.unreadNotificationCount);
                    const float pillX = tile.x + 20.f;
                    const float pillW = std::max(18.f, tile.width - 21.f);
                    const float pillH = inl ? 16.f : 18.f;
                    const float pillY = cy - pillH * 0.5f;
                    ink->SetColor(ColorF(0xef4444u));
                    ink->SetOpacity(0.95f * opMul);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(pillX, pillY, pillX + pillW, pillY + pillH), pillH * 0.5f, pillH * 0.5f),
                        ink.Get());
                    drawFixedText(badge, pillX, pillY, pillW, pillH, badge.size() >= 3 ? 9.5f : 10.5f,
                                  DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, 0.98f, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            } else if (tile.id == L"system_load") {
                std::wstring cpuStr =
                    card.residentCpu >= 0 ? (L"CPU " + std::to_wstring(card.residentCpu) + L"%") : L"CPU —";
                std::wstring memStr =
                    card.residentMem >= 0 ? (L"MEM " + std::to_wstring(card.residentMem) + L"%") : L"MEM —";
                drawFixedText(cpuStr, tile.x, inl ? 2.f : 5.f, tile.width, 15.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              0xffffffu, card.residentCpu >= 0 ? 0.92f : 0.35f);
                drawFixedText(memStr, tile.x, inl ? 17.f : 21.f, tile.width, 15.f, 10.f, DWRITE_FONT_WEIGHT_NORMAL,
                              0xffffffu, card.residentMem >= 0 ? 0.65f : 0.35f);
            }
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void paintCover(const Frame& frame, const Matrix3x2F& origin, float medium, float large, float side, float coverX,
                    float coverY, float center) {
        coverBrush->SetTransform(Matrix3x2F::Scale(side / cover->GetSize().width, side / cover->GetSize().height) *
                                 Matrix3x2F::Translation(coverX, coverY));
        float rounding = 15 - medium - 2 * large;
        float flip = std::min(frame.rippleAge / 0.280f, 1.f) * std::numbers::pi_v<float>;
        dc->SetTransform(Matrix3x2F::Scale(std::max(0.018f, std::abs(std::cos(flip))), 1 - 0.06f * std::sin(flip),
                                           Point2F(coverX + side / 2, center)) *
                         origin);
        dc->FillRoundedRectangle(RoundedRect(RectF(coverX, coverY, coverX + side, coverY + side), rounding, rounding),
                                 coverBrush.Get());
        if (frame.live && !lastArt) {
            ink->SetOpacity(0.75f);
            float stem = coverX + side * 0.5f;
            dc->FillEllipse(Ellipse(Point2F(stem - side * 0.08f, center + side * 0.16f), side * 0.11f, side * 0.085f),
                            ink.Get());
            dc->DrawLine(Point2F(stem, center + side * 0.16f), Point2F(stem, center - side * 0.2f), ink.Get(),
                         side * 0.055f);
            dc->DrawLine(Point2F(stem, center - side * 0.18f), Point2F(stem + side * 0.18f, center - side * 0.12f),
                         ink.Get(), side * 0.09f);
        }
        if (medium < 1) {
            const float compactAlpha = 1.f - medium;
            const auto& card = *frame.activity;
            const D2D1_RECT_F coverRect = RectF(coverX, coverY, coverX + side, coverY + side);
            const unsigned coverAccent = adjustAccentForContrast(resolveAccent(card), false);
            if (card.taskbar.coverProgressStyle != L"Off") {
                paintCoverProgress(coverRect, rounding, frame.progress, coverAccent, card.taskbar.coverProgressStyle,
                                   frame.age, frame.playing && !card.idleState.stopMediaAnimation);
            } else {
                ink->SetOpacity(0.22f * compactAlpha);
                dc->DrawRoundedRectangle(RoundedRect(coverRect, rounding, rounding), ink.Get(), 0.85f);
            }
            if (medium < 0.35f && card.taskbar.showPlayerBadge && frame.live && !frame.live->source.empty()) {
                paintPlayerBadge(coverRect.right - 2.5f, coverRect.bottom - 2.5f, 9.5f, frame.live->source);
            }
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        }
        dc->SetTransform(origin);
    }

    void text(size_t index, float xpos, float ypos, float opacity) {
        if (pal.highContrast) ink->SetColor(ColorF(pal.textPrimary));
        ink->SetOpacity(pal.highContrast ? 1.f : opacity);
        dc->DrawTextLayout(Point2F(xpos, ypos), labels[index].Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
    }

    float sungEdge(const Frame& frame, size_t index) {
        const auto& live = frame.live;
        if (!live || live->wordEnd <= live->wordStart || live->wordEnd > live->line.size()) return -1.f;
        auto edge = [&](UINT32 offset) {
            float horizontal{}, vertical{};
            DWRITE_HIT_TEST_METRICS metrics{};
            labels[index]->HitTestTextPosition(offset ? offset - 1 : 0, offset != 0, &horizontal, &vertical, &metrics);
            return horizontal;
        };
        return std::lerp(edge(live->wordStart), edge(live->wordEnd), std::clamp(frame.wordFraction, 0.f, 1.f));
    }

    void lyric(const Frame& frame, size_t index, float titleX, float ypos, float opacity) {
        const float cutoff = frame.activity->wordHighlight ? sungEdge(frame, index) : -1.f;
        if (cutoff < 0.f) {
            text(index, titleX, ypos, opacity);
            return;
        }
        text(index, titleX, ypos, opacity * 0.54f);
        if (cutoff > 0) {
            dc->PushAxisAlignedClip(RectF(titleX - 2, 0, titleX + cutoff, frame.height),
                                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            ink->SetColor(ColorF(frame.activity->lyricColor));
            text(index, titleX, ypos, opacity);
            ink->SetColor(ColorF(ColorF::White));
            dc->PopAxisAlignedClip();
        }
    }

    void paintPanel(const Frame& frame, const Matrix3x2F& origin, float large, float side, float coverX, float coverY,
                    float center) {
        const auto& panel = *frame.activity->panel;
        float amount = large * large * (3 - 2 * large);
        if (amount < 1) {
            auto* panelLayer = ensurePanelFadeLayer();
            dc->PushLayer(LayerParameters1(InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                           Matrix3x2F::Identity(), 1 - amount),
                          panelLayer);
            paintMusic(frame, origin, 1, 0, 46, 18, 18, 41);
            dc->PopLayer();
            dc->PushLayer(LayerParameters1(InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                           Matrix3x2F::Identity(), amount),
                          panelLayer);
        }
        if (panel.boxes[0].width) paintCover(frame, origin, 1, large, side, coverX, coverY, center);
        for (unsigned id : {1u, 2u, 3u, 4u, 5u, 7u, 8u}) {
            auto box = panel.boxes[id];
            if (!box.width) continue;
            if (id == 3)
                lyric(frame, 27 + id, box.left, box.top, 1);
            else
                text(27 + id, box.left, box.top, id == 1 ? 1.f : 0.68f);
        }
        auto rail = panel.boxes[6];
        if (rail.width > 8) {
            float start = rail.left + 4, centerY = rail.top + rail.height / 2, length = rail.width - 8;
            bool seeking = frame.pressed == Control::seek;
            bool hot = frame.hover == Control::seek || seeking;
            const auto& style = frame.activity->style;
            bool classic = style.bar == L"Normal" && !style.enabled;
            if (classic) {
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(hot ? 0.24f : 0.18f);
                dc->FillRoundedRectangle(
                    RoundedRect(RectF(start, centerY - 2.f, start + length, centerY + 2.f), 2.f, 2.f), ink.Get());
                float comet = length * std::clamp(frame.progress, 0.f, 1.f);
                if (comet > 0.8f) {
                    float half = std::min(hot ? 2.6f : 2.2f, comet / 2);
                    fill->SetStartPoint(Point2F(start, centerY));
                    fill->SetEndPoint(Point2F(start + comet, centerY));
                    fill->SetOpacity(1.f);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(start, centerY - half, start + comet, centerY + half), half, half),
                        fill.Get());
                }
            } else {
                progress.draw(dc.Get(), style, start, centerY, length, frame.progress, 1, frame.age * 4, frame.age * 36,
                              frame.playing && frame.activity->animation);
            }
            if (style.glow) drawCometGlow(frame, start, centerY, length, 1.f, hot, seeking);
        }
        controls(frame, 1, origin, &panel);
        if (amount < 1) dc->PopLayer();
    }

    void drawCometGlow(const Frame& frame, float start, float rail, float length, float opacity, bool hot,
                       bool seeking) {
        float comet = length * std::clamp(frame.progress, 0.f, 1.f);
        if (comet <= 0.8f || opacity <= 0.01f) return;
        float tip = start + comet;
        const bool cometMotionAllowed =
            frame.activity && frame.activity->animation && !frame.activity->persistent.reducedMotion;
        float pulse = ((frame.playing && cometMotionAllowed) ? 1.f + 0.06f * std::sin(frame.age * 4.3982f) : 0.92f) *
                      (seeking ? 1.32f
                       : hot   ? 1.16f
                               : 1.f);
        // 按封面莫奈主色缓存彗星辉光画刷，避免 120fps 每帧重建 COM 渐变资源
        const unsigned accentRgb = frame.activity ? resolveAccent(*frame.activity) : 0u;
        if (!cometOuterBrush || !cometCoreBrush || cometAccentKey != accentRgb) {
            D2D1_COLOR_F haloTint = ColorF(0x90c8ffu, 1.f);
            if (accentRgb != 0u) {
                float cr = ((accentRgb >> 16) & 0xff) / 255.f;
                float cg = ((accentRgb >> 8) & 0xff) / 255.f;
                float cb = (accentRgb & 0xff) / 255.f;
                haloTint = ColorF(0.45f + cr * 0.55f, 0.52f + cg * 0.48f, 0.62f + cb * 0.38f, 1.f);
            }
            D2D1_GRADIENT_STOP outerStops[] = {
                {0.00f, ColorF(haloTint.r, haloTint.g, haloTint.b, 0.44f)},
                {0.42f, ColorF(haloTint.r, haloTint.g, haloTint.b, 0.18f)},
                {0.76f, ColorF(haloTint.r, haloTint.g, haloTint.b, 0.04f)},
                {1.00f, ColorF(haloTint.r, haloTint.g, haloTint.b, 0.00f)},
            };
            D2D1_GRADIENT_STOP coreStops[] = {
                {0.00f, ColorF(1.f, 1.f, 1.f, 0.96f)},
                {0.48f, ColorF(0.92f, 0.97f, 1.f, 0.56f)},
                {0.82f, ColorF(haloTint.r, haloTint.g, haloTint.b, 0.12f)},
                {1.00f, ColorF(haloTint.r, haloTint.g, haloTint.b, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> ogsc, cgsc;
            cometOuterBrush.Reset();
            cometCoreBrush.Reset();
            if (SUCCEEDED(dc->CreateGradientStopCollection(outerStops, ARRAYSIZE(outerStops), &ogsc))) {
                dc->CreateRadialGradientBrush(RadialGradientBrushProperties(Point2F(), Point2F(), 40.f, 12.f),
                                              ogsc.Get(), &cometOuterBrush);
            }
            if (SUCCEEDED(dc->CreateGradientStopCollection(coreStops, ARRAYSIZE(coreStops), &cgsc))) {
                dc->CreateRadialGradientBrush(RadialGradientBrushProperties(Point2F(), Point2F(), 20.f, 5.f),
                                              cgsc.Get(), &cometCoreBrush);
            }
            cometAccentKey = accentRgb;
        }
        // 第一层：外层横向弥散光雾（向左侧拖尾）
        float outerRx = std::min(58.f * pulse, comet * 0.72f + 10.f);
        float outerRy = std::min(15.f * pulse, outerRx * 0.36f);
        auto outerSpot = Point2F(tip - outerRx * 0.34f, rail);
        if (cometOuterBrush) {
            cometOuterBrush->SetCenter(outerSpot);
            cometOuterBrush->SetRadiusX(outerRx);
            cometOuterBrush->SetRadiusY(outerRy);
            cometOuterBrush->SetOpacity(opacity);
            dc->FillEllipse(Ellipse(outerSpot, outerRx, outerRy), cometOuterBrush.Get());
        }
        // 第二层：内层彗星高光拖尾核（纯白耀眼扁椭圆）
        float coreRx = std::min(24.f * pulse, comet * 0.45f + 5.f);
        float coreRy = std::min(5.2f * pulse, coreRx * 0.32f);
        auto coreSpot = Point2F(tip - coreRx * 0.36f, rail);
        if (cometCoreBrush) {
            cometCoreBrush->SetCenter(coreSpot);
            cometCoreBrush->SetRadiusX(coreRx);
            cometCoreBrush->SetRadiusY(coreRy);
            cometCoreBrush->SetOpacity(opacity);
            dc->FillEllipse(Ellipse(coreSpot, coreRx, coreRy), cometCoreBrush.Get());
        }
        // 第三层：播放头尖端微亮光点
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(0.95f * opacity);
        dc->FillEllipse(Ellipse(Point2F(tip - 1.5f, rail), 2.8f, 2.2f), ink.Get());
    }

    void paintMusic(const Frame& frame, const Matrix3x2F& origin, float medium, float large, float side, float coverX,
                    float coverY, float center) {
        auto pill = [&](float xpos, float ypos, float width, float height, float opacity) {
            ink->SetOpacity(opacity);
            float corner = std::min(width, height) / 2;
            dc->FillRoundedRectangle(RoundedRect(RectF(xpos, ypos, xpos + width, ypos + height), corner, corner),
                                     ink.Get());
        };
        paintCover(frame, origin, medium, large, side, coverX, coverY, center);
        auto reveal = [](float value) {
            float amount = std::clamp((value - 0.24f) / 0.66f, 0.f, 1.f);
            return amount * amount * (3 - 2 * amount);
        };
        float content = reveal(medium), expanded = reveal(large);
        float titleX = coverX + side + 8 + 6 * medium - large;
        float reserve = 36.f + 24 * medium;
        dc->PushAxisAlignedClip(RectF(titleX - 2, 0, frame.width - reserve, frame.height), D2D1_ANTIALIAS_MODE_ALIASED);
        // 切行歌词垂直滚动过渡（280ms cubic ease-out，收起态胶囊与展开卡片同步生效）
        float swapEase = 1.f;
        if (lyricSwapping && frame.activity->animation && !frame.activity->persistent.reducedMotion) {
            float sec = std::chrono::duration<float>(std::chrono::steady_clock::now() - lyricSwapAt).count();
            if (sec >= 0.28f) {
                lyricSwapping = false;
                prevCompactLine.Reset();
                prevCompactSub.Reset();
                prevExpandedLine.Reset();
            } else {
                float u = std::clamp(sec / 0.28f, 0.f, 1.f);
                swapEase = 1.f - (1.f - u) * (1.f - u) * (1.f - u);
            }
        }
        const bool musicMotionAllowed =
            frame.activity && frame.activity->animation && !frame.activity->persistent.reducedMotion;
        if (!musicMotionAllowed) swapEase = 1.f;
        const float inDy = (1.f - swapEase) * 14.f;
        const float outDy = -swapEase * 14.f;
        const float inAlpha = swapEase;
        const float outAlpha = 1.f - swapEase;

        if (content < 1) {
            const unsigned mainIdx = frame.alternate ? 5u : 4u;
            const float availW = std::max(20.f, frame.width - reserve - titleX);
            const float edge = sungEdge(frame, mainIdx);
            const bool scrolling = frame.activity->animation && !frame.activity->persistent.reducedMotion;
            auto lineX = [&](float width, bool secondary) {
                if (width <= availW) return titleX + (availW - width) * 0.5f;
                if (!scrolling) return titleX;
                const float overflow = width - availW;
                if (edge >= 0 && !secondary) return titleX - std::clamp(edge - availW * 0.55f, 0.f, overflow);
                return titleX - std::min(overflow, std::max(0.f, frame.age - 0.65f) * 34.f);
            };
            // Center the measured pair as a unit, including when a translation arrives or drops out.
            auto drawLines = [&](IDWriteTextLayout* main, IDWriteTextLayout* sub, float dy, float alpha,
                                 bool outgoing) {
                DWRITE_TEXT_METRICS first{}, second{};
                check(main->GetMetrics(&first));
                if (sub) check(sub->GetMetrics(&second));
                const float gap = sub ? 0.5f : 0.f;
                const float y = center + dy - (first.height + gap + second.height) / 2;
                const float x = lineX(first.width, false);
                ink->SetColor(ColorF(ColorF::White));
                if (outgoing) {
                    ink->SetOpacity(alpha);
                    dc->DrawTextLayout(Point2F(x, y - first.top), main, ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                } else {
                    lyric(frame, mainIdx, x, y - first.top, alpha);
                }
                if (sub) {
                    ink->SetOpacity(alpha * 0.8f);
                    dc->DrawTextLayout(Point2F(lineX(second.width, true), y + first.height + gap - second.top), sub,
                                       ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                }
            };
            if (outAlpha > 0.02f && prevCompactLine)
                drawLines(prevCompactLine.Get(), prevCompactSub.Get(), outDy, (1 - content) * outAlpha * outAlpha,
                          true);
            drawLines(labels[mainIdx].Get(), labels[6].Get(), inDy, (1 - content) * inAlpha, false);
        }
        if (content > 0) {
            float expY = 18 + 6 * (1 - content);
            if (outAlpha > 0.02f && prevExpandedLine) {
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(content * outAlpha * 0.85f);
                dc->DrawTextLayout(Point2F(titleX, expY + outDy), prevExpandedLine.Get(), ink.Get(),
                                   D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            }
            lyric(frame, frame.alternate ? 2 : 0, titleX, expY + inDy, content * inAlpha);
            text(frame.alternate ? 3 : 1, titleX, 45 + 6 * (1 - content), pal.artistTextAlpha * content);
        }
        dc->PopAxisAlignedClip();
        if (expanded < 1) {
            constexpr float heights[]{8, 15, 20, 13, 7}, frequencies[]{175, 142, 128, 156, 188},
                phases[]{0, 1.15f, 2.35f, 3.6f, 4.8f};
            const bool animateEq = frame.playing && musicMotionAllowed;
            ink->SetColor(ColorF(0xf2c75c));
            for (int index = 0; index < 5; ++index) {
                float wave = animateEq
                                 ? (0.65f + 0.35f * std::sin(frame.age * 1000 / frequencies[index] + phases[index]))
                                 : 0.65f;
                float height = std::max(3.2f, heights[index] *
                                                  (animateEq ? 0.28f + 0.65f * wave : (frame.playing ? 0.52f : 0.34f)));
                pill(frame.width - 28 + index * 3.6f, center - height / 2, 2.2f, height, 1 - expanded);
            }
            ink->SetColor(ColorF(ColorF::White));
        }
        if (expanded > 0) {
            float badge = frame.width - 48;
            // 右上角显示播放来源应用的真实图标（按 source 缓存，无图标时回退红底音符）
            std::wstring srcId = frame.live ? frame.live->source : std::wstring{};
            if (srcId != displayedSource) {
                displayedSource = srcId;
                sourceIcon = srcId.empty() ? nullptr : loadAppIcon(srcId);
            }
            if (sourceIcon) {
                const auto badgeRect = RectF(badge, 18, badge + 30, 48);
                if (auto clipGeo = getRoundedRectGeo(badgeClipCache, badgeRect, 7.f)) {
                    dc->PushLayer(LayerParameters1(badgeRect, clipGeo.Get()), ensureBadgeClipLayer());
                    dc->DrawBitmap(sourceIcon.Get(), badgeRect, expanded, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                    dc->PopLayer();
                } else {
                    dc->DrawBitmap(sourceIcon.Get(), badgeRect, expanded, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                }
            } else {
                ink->SetOpacity(expanded);
                ink->SetColor(ColorF(0xe60026));
                dc->FillRoundedRectangle(RoundedRect(RectF(badge, 18, badge + 30, 48), 8, 8), ink.Get());
                ink->SetColor(ColorF(ColorF::White));
                dc->FillEllipse(Ellipse(Point2F(badge + 12, 38), 4, 3), ink.Get());
                pill(badge + 14, 25, 2, 13, expanded);
                dc->DrawLine(Point2F(badge + 15, 26), Point2F(badge + 22, 29), ink.Get(), 3);
            }
        }
        if (medium > 0) {
            float rail = 76 + 8 * large;
            float start = 24 + (MusicLayout::railLeft - 24) * large;
            float length = frame.width - 2 * start;
            float comet = length * frame.progress;
            bool seeking = frame.pressed == Control::seek;
            bool hot = frame.hover == Control::seek || seeking;
            const auto& style = frame.activity->style;
            bool classic = style.bar == L"Normal" && !style.enabled;
            if (classic) {
                ink->SetColor(ColorF(pal.trackUnfilled));
                pill(start, rail - 2.4f, length, 4.8f,
                     (hot ? pal.trackUnfilledHoverAlpha : pal.trackUnfilledAlpha) * medium);
                ink->SetColor(ColorF(pal.textPrimary));
            } else
                progress.draw(dc.Get(), style, start, rail, length, frame.progress, medium, frame.age * 4,
                              frame.age * 36, frame.playing && frame.activity->animation);
            if (classic && comet > 0.8f) {
                float half = std::min(hot ? 2.8f : 2.5f, comet / 2);
                if (pal.highContrast) {
                    ink->SetColor(ColorF(pal.trackFilled));
                    ink->SetOpacity(medium);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(start, rail - half, start + comet, rail + half), half, half), ink.Get());
                    ink->SetColor(ColorF(pal.textPrimary));
                } else {
                    fill->SetStartPoint(Point2F(start, rail));
                    fill->SetEndPoint(Point2F(start + comet, rail));
                    fill->SetOpacity(medium);
                    dc->FillRoundedRectangle(
                        RoundedRect(RectF(start, rail - half, start + comet, rail + half), half, half), fill.Get());
                }
            }
            if (style.glow && comet > 0.8f && !pal.highContrast) {
                drawCometGlow(frame, start, rail, length, medium, hot, seeking);
            }
            if (expanded > 0) {
                auto timestamp = [&](float xpos, int seconds) {
                    seconds = std::clamp(seconds, 0, 359999);
                    int digits[]{seconds / 36000,  seconds / 3600 % 10, 10, seconds / 600 % 6, seconds / 60 % 10, 10,
                                 seconds / 10 % 6, seconds % 10};
                    const int first = seconds < 3600 ? 3 : seconds < 36000 ? 1 : 0;
                    if (first < 3) dc->SetTransform(Matrix3x2F::Scale(0.82f, 1.f, Point2F(xpos + 18, rail)) * origin);
                    if (first < 3) xpos -= first ? 6.f : 10.f;
                    for (int index = first; index < 8; ++index) {
                        int digit = digits[index];
                        text(7 + digit, xpos - (digit == 10 ? 1.5f : 0.f), rail - 7, pal.timestampAlpha * expanded);
                        xpos += digit == 10 ? 5.f : 7.5f;
                    }
                    dc->SetTransform(origin);
                };
                if (frame.duration > 0.0) {
                    timestamp(18, static_cast<int>(frame.live && frame.pressed != Control::seek
                                                       ? frame.live->position
                                                       : frame.progress * frame.duration));
                    timestamp(frame.width - 54, static_cast<int>(frame.duration));
                }
                controls(frame, expanded, origin);
                if (frame.hover == Control::audio && frame.volume >= 0) {
                    pill(frame.width - 66, 152, 42, 3, 0.22f * expanded);
                    if (frame.volume) pill(frame.width - 66, 152, 42 * frame.volume / 100.f, 3, expanded);
                }
            }
        }
    }
};

Renderer::Renderer() = default;
Renderer::~Renderer() = default;
void Renderer::SuspendRenderer() {
    if (!resources) return;
    resources.reset();
    paused = false;
    if (retainedDevice) retainedDevice->trim();
}
void Renderer::PauseRenderer() {
    if (!resources || paused) return;
    paused = true;
    resources->stripLayoutCache.clear();
    resources->uiFmtCache.clear();
    resources->shellLayer.Reset();
    resources->sideFeatherLayer.Reset();
    resources->contentFadeLayer.Reset();
    resources->panelFadeLayer.Reset();
    resources->badgeClipLayer.Reset();
    resources->hoverZ2Brush.Reset();
    resources->hoverZ6Brush.Reset();
    resources->lightFieldSheenBrush.Reset();
    resources->coverOverlayGradBrush.Reset();
    resources->shellFillBrush.Reset();
    resources->shellFillKey = {};
    resources->monetAuraBrush.Reset();
    resources->monetAuraKey = {};
    resources->cometOuterBrush.Reset();
    resources->cometCoreBrush.Reset();
    resources->cometAccentKey = 0xffffffffu;
    resources->updateGradient.Reset();
    resources->sideFeatherBrush.Reset();
    resources->sideFeatherHeight = 0.f;
    resources->shellClipCache.reset();
    resources->badgeClipCache.reset();
    resources->coverWaveClipCache.reset();
    resources->coverDashStroke.Reset();
    resources->coverDashFilledKey = -1;
    resources->coverDashGapKey = -1;
    resources->satellite.Reset();
    resources->satelliteKey.reset();
    if (resources->crystal) resources->crystal->SetInput(0, nullptr);
    resources->backdrop.Reset();
    resources->coverBrush.Reset();
    resources->cover.Reset();
    resources->lastArt.reset();
    resources->buttonSprings.clear();
    if (retainedDevice) retainedDevice->trim();
}
void Renderer::ResetRenderer() {
    resources.reset();
    retainedDevice.reset();
    paused = false;
}
void Renderer::ResumeRenderer(HWND window, UINT dpi, const Renderer* anchor, float surfaceWidth, float surfaceHeight) {
    const bool ownsDevice = (!anchor || !anchor->resources);
    if (ownsDevice && !retainedDevice) retainedDevice = std::make_unique<Device>(false);
    auto next = std::make_unique<Resources>();
    try {
        next->setup(window, dpi, anchor, false, surfaceWidth, surfaceHeight, retainedDevice.get());
    } catch (HRESULT) {
        if (shouldRetryWarpFallback(ownsDevice, retainedDevice && retainedDevice->warp)) {
            retainedDevice.reset();
            retainedDevice = std::make_unique<Device>(true);
            next = std::make_unique<Resources>();
            next->setup(window, dpi, anchor, false, surfaceWidth, surfaceHeight, retainedDevice.get());
        } else {
            throw;
        }
    }
    resources = std::move(next);
    paused = false;
}
bool Renderer::draw(const Frame& frame) {
    if (!resources) return false;
    if (paused) {
        if (resources->backdropSize.width == 0 || resources->backdropSize.height == 0) return false;
        resources->createBackdrop();
        paused = false;
    }
    if (!resources->backdrop) return false;
    resources->activeTextScale = clampTextScale(frame.textScale);
    return resources->paint(frame, captured);
}
float Renderer::compactWidth(const Frame& frame) {
    if (!resources) return std::clamp(frame.activity ? frame.activity->compactWidth : frame.width, 140.f, 480.f);
    return resources->compactWidth(frame);
}
float Renderer::measureTextWidthDip(std::wstring_view text, float fontSize) const {
    if (!resources || paused) return 0.f;
    return resources->measureSingleLineWidthDip(text, fontSize);
}
std::wstring Renderer::preview(const Frame& frame, const std::optional<ProgressPreview>& progress) {
    if (resources && !paused && (progress || resources->backdrop)) return resources->preview(frame, progress);
    if (!progress && !frame.layoutPreview) return {};
    if (!retainedDevice) retainedDevice = std::make_unique<Device>();
    Resources offscreen;
    offscreen.setup(nullptr, 144, nullptr, frame.layoutPreview, canvasWidth, canvasHeight, retainedDevice.get());
    return offscreen.preview(frame, progress);
}
bool Renderer::hasActiveButtonSprings() const noexcept {
    return resources && !paused && resources->buttonSprings.hasActiveSprings();
}
} // namespace island
