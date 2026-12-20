#ifdef _WIN32

#include "cc/d2d_renderer.h"
#include "cc/appearance_model.h"
#include "cc/i18n.h"
#include "cc/text_input.h"
#include "squircle.h"
#include "utf8_util.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dotisle::cc {

namespace {

using Microsoft::WRL::ComPtr;

D2D1_COLOR_F toD2D(const Color& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

D2D1_RECT_F toD2DRect(const Rect& r) noexcept {
    return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h);
}

using island::utf8ToWide;

std::optional<std::filesystem::path> findBundledNotoSansSCPath() {
    auto probe = [](const std::filesystem::path& candidate) -> bool {
        std::error_code ec;
        return !candidate.empty() && std::filesystem::is_regular_file(candidate, ec);
    };

    // 1. Search relative to the executable directory (deployed bundle or build tree).
    wchar_t exeBuf[MAX_PATH * 4]{};
    const DWORD exeLen = GetModuleFileNameW(nullptr, exeBuf, ARRAYSIZE(exeBuf));
    if (exeLen > 0 && exeLen < ARRAYSIZE(exeBuf)) {
        std::filesystem::path dir = std::filesystem::path(exeBuf).parent_path();
        for (int depth = 0; depth < 4 && !dir.empty(); ++depth) {
            const auto candidate = dir / L"Assets" / L"Fonts" / L"NotoSansSC.ttf";
            if (probe(candidate)) return candidate;
            const auto parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }

    // 2. Search DOTISLE_REPO_ROOT environment variable (developer / test override).
    wchar_t envBuf[MAX_PATH * 4]{};
    const DWORD envLen = GetEnvironmentVariableW(L"DOTISLE_REPO_ROOT", envBuf, ARRAYSIZE(envBuf));
    if (envLen > 0 && envLen < ARRAYSIZE(envBuf)) {
        const auto candidate = std::filesystem::path(envBuf) / L"Assets" / L"Fonts" / L"NotoSansSC.ttf";
        if (probe(candidate)) return candidate;
    }

    // 3. Search compile-time DOTISLE_REPO_ROOT when configured by CMake.
#ifdef DOTISLE_REPO_ROOT
    {
        const auto candidate =
            std::filesystem::path(utf8ToWide(DOTISLE_REPO_ROOT)) / L"Assets" / L"Fonts" / L"NotoSansSC.ttf";
        if (probe(candidate)) return candidate;
    }
#endif

    // 4. Search current working directory.
    {
        const auto candidate = std::filesystem::path(L"Assets") / L"Fonts" / L"NotoSansSC.ttf";
        if (probe(candidate)) return candidate;
    }

    return std::nullopt;
}

std::optional<std::filesystem::path> findSponsorQrPath(const wchar_t* filename) {
    auto probe = [](const std::filesystem::path& candidate) -> bool {
        std::error_code ec;
        return !candidate.empty() && std::filesystem::is_regular_file(candidate, ec);
    };

    wchar_t exeBuf[MAX_PATH * 4]{};
    const DWORD exeLen = GetModuleFileNameW(nullptr, exeBuf, ARRAYSIZE(exeBuf));
    if (exeLen > 0 && exeLen < ARRAYSIZE(exeBuf)) {
        std::filesystem::path dir = std::filesystem::path(exeBuf).parent_path();
        for (int depth = 0; depth < 4 && !dir.empty(); ++depth) {
            const auto candidate = dir / L"Assets" / L"Sponsor" / filename;
            if (probe(candidate)) return candidate;
            const auto parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }

    wchar_t envBuf[MAX_PATH * 4]{};
    const DWORD envLen = GetEnvironmentVariableW(L"DOTISLE_REPO_ROOT", envBuf, ARRAYSIZE(envBuf));
    if (envLen > 0 && envLen < ARRAYSIZE(envBuf)) {
        const auto candidate = std::filesystem::path(envBuf) / L"Assets" / L"Sponsor" / filename;
        if (probe(candidate)) return candidate;
    }

#ifdef DOTISLE_REPO_ROOT
    {
        const auto candidate = std::filesystem::path(utf8ToWide(DOTISLE_REPO_ROOT)) / L"Assets" / L"Sponsor" / filename;
        if (probe(candidate)) return candidate;
    }
#endif

    {
        const auto candidate = std::filesystem::path(L"Assets") / L"Sponsor" / filename;
        if (probe(candidate)) return candidate;
    }

    return std::nullopt;
}

const wchar_t* pickSystemFallbackFontFamily(IDWriteFactory* dw) {
    if (dw) {
        ComPtr<IDWriteFontCollection> sysCol;
        if (SUCCEEDED(dw->GetSystemFontCollection(&sysCol)) && sysCol) {
            static constexpr const wchar_t* kFallbacks[] = {
                L"Noto Sans SC",
                L"Segoe UI Variable",
                L"Microsoft YaHei UI",
            };
            for (const wchar_t* family : kFallbacks) {
                UINT32 index = 0;
                BOOL exists = FALSE;
                if (SUCCEEDED(sysCol->FindFamilyName(family, &index, &exists)) && exists) {
                    return family;
                }
            }
        }
    }
    return L"Microsoft YaHei UI";
}

ComPtr<ID2D1PathGeometry> createAsymmetricRoundedRectGeometry(ID2D1Factory* factory, float width, float height,
                                                              const CornerRadii& rawCorners) {
    ComPtr<ID2D1PathGeometry> geo;
    if (!factory || width <= 0.5f || height <= 0.5f) return geo;
    const CornerRadii c = rawCorners.clamped(width, height);
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) {
        return {};
    }
    const float x0 = 0.0f;
    const float y0 = 0.0f;
    const float x1 = width;
    const float y1 = height;

    sink->BeginFigure(D2D1::Point2F(x0 + c.tl, y0), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(x1 - c.tr, y0));
    if (c.tr > 0.01f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x1, y0 + c.tr), D2D1::SizeF(c.tr, c.tr), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->AddLine(D2D1::Point2F(x1, y1 - c.br));
    if (c.br > 0.01f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x1 - c.br, y1), D2D1::SizeF(c.br, c.br), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->AddLine(D2D1::Point2F(x0 + c.bl, y1));
    if (c.bl > 0.01f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x0, y1 - c.bl), D2D1::SizeF(c.bl, c.bl), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->AddLine(D2D1::Point2F(x0, y0 + c.tl));
    if (c.tl > 0.01f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x0 + c.tl, y0), D2D1::SizeF(c.tl, c.tl), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) {
        return {};
    }
    return geo;
}

} // namespace

D2DRenderer::~D2DRenderer() {
    releaseDeviceResources();
}

void D2DRenderer::discardDeviceResources() {
    solidBrush_.Reset();
    wechatQrBitmap_.Reset();
    alipayQrBitmap_.Reset();
    wechatQrLoadAttempted_ = false;
    alipayQrLoadAttempted_ = false;
    gradientBrushCache_.clear();
    asymmetricRectCache_.clear();
    arcGaugeCache_.clear();
    if (dc_) {
        dc_->SetTarget(nullptr);
    }
    targetBitmap_.Reset();
    offscreenTexture_.Reset();
    dc_.Reset();
    d2dDevice_.Reset();
    swapChain_.Reset();
    dxgiDevice_.Reset();
    d3dDevice_.Reset();
}

void D2DRenderer::clearFactoryCaches() {
    roundStroke_.Reset();
    tabularTypography_.Reset();
    textFormatCache_.clear();
    textLayoutCache_.clear();
    squircleCache_.clear();
    asymmetricRectCache_.clear();
    arcGaugeCache_.clear();
    iconCache_.clear();
}

void D2DRenderer::releaseDeviceResources() {
    discardDeviceResources();
    clearFactoryCaches();
    wicFactory_.Reset();
    bundledFonts_.Reset();
    hasBundledNotoSC_ = false;
    d2dFactory_.Reset();
    dwrite_.Reset();
}

ID2D1Bitmap1* D2DRenderer::loadSponsorQrBitmap(bool alipay) {
    if (!dc_) return nullptr;
    auto& target = alipay ? alipayQrBitmap_ : wechatQrBitmap_;
    auto& attempted = alipay ? alipayQrLoadAttempted_ : wechatQrLoadAttempted_;
    if (target) return target.Get();
    if (attempted) return nullptr;
    attempted = true;

    const auto path = findSponsorQrPath(alipay ? L"alipay-qr.png" : L"wechat-qr.png");
    if (!path) return nullptr;

    if (!wicFactory_) {
        if (FAILED(
                CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wicFactory_))) ||
            !wicFactory_) {
            return nullptr;
        }
    }

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wicFactory_->CreateDecoderFromFilename(path->c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnLoad, &decoder)) ||
        !decoder) {
        return nullptr;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        return nullptr;
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wicFactory_->CreateFormatConverter(&converter)) || !converter) {
        return nullptr;
    }
    if (FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeMedianCut))) {
        return nullptr;
    }

    if (FAILED(dc_->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &target))) {
        target.Reset();
        return nullptr;
    }
    return target.Get();
}

void D2DRenderer::loadBundledFonts() {
    bundledFonts_.Reset();
    hasBundledNotoSC_ = false;
    if (!dwrite_) return;

    const auto fontPath = findBundledNotoSansSCPath();
    if (!fontPath) return;

    ComPtr<IDWriteFactory3> dw3;
    if (FAILED(dwrite_.As(&dw3)) || !dw3) return;

    ComPtr<IDWriteFontSetBuilder> baseBuilder;
    ComPtr<IDWriteFontSetBuilder1> builder;
    if (FAILED(dw3->CreateFontSetBuilder(&baseBuilder)) || FAILED(baseBuilder.As(&builder))) {
        return;
    }

    ComPtr<IDWriteFontFile> fontFile;
    if (FAILED(dw3->CreateFontFileReference(fontPath->c_str(), nullptr, &fontFile))) {
        return;
    }
    // AddFontFile registers all named instances / variable weight axes of NotoSansSC.ttf.
    if (FAILED(builder->AddFontFile(fontFile.Get()))) {
        return;
    }

    ComPtr<IDWriteFontSet> fontSet;
    ComPtr<IDWriteFontCollection1> collection;
    if (FAILED(builder->CreateFontSet(&fontSet)) ||
        FAILED(dw3->CreateFontCollectionFromFontSet(fontSet.Get(), &collection))) {
        return;
    }

    bundledFonts_ = std::move(collection);
    hasBundledNotoSC_ = true;
}

bool D2DRenderer::createFactories() {
    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                                 reinterpret_cast<void**>(d2dFactory_.GetAddressOf())))) {
        return false;
    }

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
        return false;
    }
    loadBundledFonts();
    if (SUCCEEDED(dwrite_->CreateTypography(&tabularTypography_)) && tabularTypography_) {
        const DWRITE_FONT_FEATURE tnumFeature{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
        tabularTypography_->AddFontFeature(tnumFeature);
    }

    const D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                        D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    d2dFactory_->CreateStrokeStyle(sp, nullptr, 0, &roundStroke_);
    return true;
}

bool D2DRenderer::initializeWithDriver(HWND hwnd, D3D_DRIVER_TYPE driverType) {
    discardDeviceResources();
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,  D3D_FEATURE_LEVEL_9_1,
    };
    if (FAILED(D3D11CreateDevice(nullptr, driverType, nullptr, flags, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                 &d3dDevice_, nullptr, nullptr))) {
        return false;
    }

    if (FAILED(d3dDevice_.As(&dxgiDevice_))) return false;

    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(dxgiDevice_->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) {
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = width_;
    scDesc.Height = height_;
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.Scaling = DXGI_SCALING_NONE;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    if (FAILED(dxgiFactory->CreateSwapChainForHwnd(d3dDevice_.Get(), hwnd, &scDesc, nullptr, nullptr, &swapChain_))) {
        scDesc.Scaling = DXGI_SCALING_STRETCH;
        scDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        if (FAILED(
                dxgiFactory->CreateSwapChainForHwnd(d3dDevice_.Get(), hwnd, &scDesc, nullptr, nullptr, &swapChain_))) {
            return false;
        }
    }
    (void)dxgiFactory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    if (FAILED(d2dFactory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_)) ||
        FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) {
        return false;
    }

    dc_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &solidBrush_);
    return bindSwapChainBitmap();
}

bool D2DRenderer::initializeOffscreenWithDriver(D3D_DRIVER_TYPE driverType) {
    discardDeviceResources();
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,  D3D_FEATURE_LEVEL_9_1,
    };
    if (FAILED(D3D11CreateDevice(nullptr, driverType, nullptr, flags, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                 &d3dDevice_, nullptr, nullptr))) {
        return false;
    }

    if (FAILED(d3dDevice_.As(&dxgiDevice_))) return false;

    if (FAILED(d2dFactory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_)) ||
        FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) {
        return false;
    }

    dc_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &solidBrush_);
    return bindOffscreenBitmap();
}

bool D2DRenderer::initialize(HWND hwnd, UINT width, UINT height, float dpi) {
    releaseDeviceResources();
    offscreenMode_ = false;
    hwnd_ = hwnd;
    width_ = std::max<UINT>(1, width);
    height_ = std::max<UINT>(1, height);
    dpi_ = std::max(96.0f, dpi);

    if (!createFactories()) {
        releaseDeviceResources();
        return false;
    }

    if (initializeWithDriver(hwnd, D3D_DRIVER_TYPE_HARDWARE)) {
        return true;
    }
    if (initializeWithDriver(hwnd, D3D_DRIVER_TYPE_WARP)) {
        return true;
    }
    releaseDeviceResources();
    return false;
}

bool D2DRenderer::initializeOffscreen(UINT width, UINT height, float dpi) {
    releaseDeviceResources();
    offscreenMode_ = true;
    hwnd_ = nullptr;
    width_ = std::max<UINT>(1, width);
    height_ = std::max<UINT>(1, height);
    dpi_ = std::max(96.0f, dpi);

    if (!createFactories()) {
        releaseDeviceResources();
        return false;
    }

    if (initializeOffscreenWithDriver(D3D_DRIVER_TYPE_HARDWARE)) {
        return true;
    }
    if (initializeOffscreenWithDriver(D3D_DRIVER_TYPE_WARP)) {
        return true;
    }
    releaseDeviceResources();
    return false;
}

ID2D1SolidColorBrush* D2DRenderer::useSolidBrush(const Color& color) {
    if (!dc_) return nullptr;
    if (!solidBrush_ && FAILED(dc_->CreateSolidColorBrush(toD2D(color), &solidBrush_))) {
        return nullptr;
    }
    solidBrush_->SetColor(toD2D(color));
    return solidBrush_.Get();
}

ID2D1LinearGradientBrush* D2DRenderer::cachedGradientBrush(const Gradient& grad, float width, float height) {
    if (!dc_ || width <= 0.0f || height <= 0.0f) return nullptr;
    const GradientBrushKey key = makeGradientBrushKey(grad, width, height);
    if (auto* cached = gradientBrushCache_.find(key)) {
        return cached->Get();
    }
    D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, toD2D(grad.start)},
        {1.0f, toD2D(grad.end)},
    };
    ComPtr<ID2D1GradientStopCollection> coll;
    ComPtr<ID2D1LinearGradientBrush> brush;
    if (FAILED(dc_->CreateGradientStopCollection(stops, 2, &coll)) ||
        FAILED(dc_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(width, height)), coll.Get(),
            &brush))) {
        return nullptr;
    }
    ID2D1LinearGradientBrush* ptr = brush.Get();
    gradientBrushCache_.put(key, std::move(brush));
    return ptr;
}

IDWriteTextFormat* D2DRenderer::cachedTextFormat(float fontSize, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align,
                                                 DWRITE_WORD_WRAPPING wrap) {
    if (!dwrite_) return nullptr;
    const std::string_view cacheFamily = hasBundledNotoSC_ ? "Noto Sans SC (Bundled)" : "Noto Sans SC (SystemFallback)";
    const std::string_view localeUtf8 =
        activeLocale_.empty() ? std::string_view("zh-CN") : std::string_view(activeLocale_);
    const TextFormatKey key = makeTextFormatKey(
        fontSize, static_cast<std::uint16_t>(weight), static_cast<std::uint8_t>(align), static_cast<std::uint8_t>(wrap),
        static_cast<std::uint8_t>(DWRITE_PARAGRAPH_ALIGNMENT_CENTER), cacheFamily, localeUtf8);
    if (auto* cached = textFormatCache_.find(key)) {
        return cached->Get();
    }

    const std::wstring localeW = utf8ToWide(localeUtf8);
    ComPtr<IDWriteTextFormat> fmt;

    // 1. Prefer bundled variable NotoSansSC.ttf (per FONT-NOTICE.md) so CJK, Latin, and numerals share one typeface.
    if (bundledFonts_ && hasBundledNotoSC_) {
        ComPtr<IDWriteFactory6> dw6;
        ComPtr<IDWriteTextFormat3> varFmt;
        const DWRITE_FONT_AXIS_VALUE weightAxis{DWRITE_FONT_AXIS_TAG_WEIGHT, static_cast<float>(weight)};
        if (SUCCEEDED(dwrite_.As(&dw6)) && dw6 &&
            SUCCEEDED(dw6->CreateTextFormat(L"Noto Sans SC", bundledFonts_.Get(), &weightAxis, 1, fontSize,
                                            localeW.c_str(), &varFmt)) &&
            varFmt) {
            fmt = varFmt;
        } else {
            dwrite_->CreateTextFormat(L"Noto Sans SC", bundledFonts_.Get(), weight, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, fontSize, localeW.c_str(), &fmt);
        }
    }

    // 2. Graceful system fallback: Noto Sans SC -> Segoe UI Variable -> Microsoft YaHei UI.
    if (!fmt) {
        const wchar_t* sysFamily = pickSystemFallbackFontFamily(dwrite_.Get());
        if (FAILED(dwrite_->CreateTextFormat(sysFamily, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                             DWRITE_FONT_STRETCH_NORMAL, fontSize, localeW.c_str(), &fmt))) {
            if (FAILED(dwrite_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                 DWRITE_FONT_STRETCH_NORMAL, fontSize, localeW.c_str(), &fmt))) {
                return nullptr;
            }
        }
    }

    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(wrap);
    IDWriteTextFormat* ptr = fmt.Get();
    textFormatCache_.put(key, std::move(fmt));
    return ptr;
}

IDWriteTextLayout* D2DRenderer::cachedTextLayout(std::string_view utf8, float fontSize, DWRITE_FONT_WEIGHT weight,
                                                 DWRITE_TEXT_ALIGNMENT align, float maxWidth, float maxHeight,
                                                 bool tabularNumerals, DWRITE_WORD_WRAPPING wrap) {
    if (!dwrite_ || utf8.empty()) return nullptr;
    const std::string_view cacheFamily = hasBundledNotoSC_ ? "Noto Sans SC (Bundled)" : "Noto Sans SC (SystemFallback)";
    const std::string_view localeUtf8 =
        activeLocale_.empty() ? std::string_view("zh-CN") : std::string_view(activeLocale_);
    const TextFormatKey fmtKey = makeTextFormatKey(
        fontSize, static_cast<std::uint16_t>(weight), static_cast<std::uint8_t>(align), static_cast<std::uint8_t>(wrap),
        static_cast<std::uint8_t>(DWRITE_PARAGRAPH_ALIGNMENT_CENTER), cacheFamily, localeUtf8);
    const float clampedW = std::max(1.0f, maxWidth);
    const float clampedH = std::max(1.0f, maxHeight);
    const TextLayoutKey key = makeTextLayoutKey(utf8, fmtKey, clampedW, clampedH, tabularNumerals);
    if (auto* cached = textLayoutCache_.find(key)) {
        return cached->Get();
    }
    auto* fmt = cachedTextFormat(fontSize, weight, align, wrap);
    if (!fmt) return nullptr;
    const std::wstring wide = utf8ToWide(utf8);
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(wide.c_str(), static_cast<UINT32>(wide.size()), fmt, clampedW, clampedH,
                                         &layout)) ||
        !layout) {
        return nullptr;
    }
    if (tabularNumerals && tabularTypography_) {
        const DWRITE_TEXT_RANGE range{0, static_cast<UINT32>(wide.size())};
        layout->SetTypography(tabularTypography_.Get(), range);
    }
    IDWriteTextLayout* ptr = layout.Get();
    textLayoutCache_.put(key, std::move(layout));
    return ptr;
}

bool D2DRenderer::bindSwapChainBitmap() {
    if (!dc_ || !swapChain_) return false;
    dc_->SetTarget(nullptr);
    targetBitmap_.Reset();

    ComPtr<IDXGISurface> surface;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;

    const D2D1_BITMAP_PROPERTIES1 props =
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi_, dpi_);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &targetBitmap_))) return false;
    dc_->SetTarget(targetBitmap_.Get());
    dc_->SetDpi(dpi_, dpi_);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

bool D2DRenderer::bindOffscreenBitmap() {
    if (!dc_ || !d3dDevice_) return false;
    dc_->SetTarget(nullptr);
    targetBitmap_.Reset();
    offscreenTexture_.Reset();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width_;
    desc.Height = height_;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(d3dDevice_->CreateTexture2D(&desc, nullptr, &offscreenTexture_)) || !offscreenTexture_) {
        return false;
    }

    ComPtr<IDXGISurface> surface;
    if (FAILED(offscreenTexture_.As(&surface)) || !surface) return false;

    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi_, dpi_);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &targetBitmap_))) return false;
    dc_->SetTarget(targetBitmap_.Get());
    dc_->SetDpi(dpi_, dpi_);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

bool D2DRenderer::resize(UINT width, UINT height, float dpi) {
    width_ = std::max<UINT>(1, width);
    height_ = std::max<UINT>(1, height);
    const float nextDpi = std::max(96.0f, dpi);
    if (std::abs(nextDpi - dpi_) > 0.1f) {
        textLayoutCache_.clear();
    }
    dpi_ = nextDpi;
    if (offscreenMode_) {
        if (!d3dDevice_ || !dc_) {
            return initializeOffscreen(width_, height_, dpi_);
        }
        return bindOffscreenBitmap() ? true : initializeOffscreen(width_, height_, dpi_);
    }
    if (!swapChain_ || !dc_) {
        return hwnd_ ? initialize(hwnd_, width_, height_, dpi_) : false;
    }
    dc_->SetTarget(nullptr);
    targetBitmap_.Reset();
    if (FAILED(swapChain_->ResizeBuffers(0, width_, height_, DXGI_FORMAT_UNKNOWN, 0)) || !bindSwapChainBitmap()) {
        return hwnd_ ? initialize(hwnd_, width_, height_, dpi_) : false;
    }
    return true;
}

bool D2DRenderer::readbackBgra(std::vector<std::uint8_t>& outPixels, UINT& outWidth, UINT& outHeight) const {
    outPixels.clear();
    outWidth = 0;
    outHeight = 0;
    if (!d3dDevice_ || width_ == 0 || height_ == 0) return false;

    ComPtr<ID3D11Texture2D> srcTex = offscreenTexture_;
    if (!srcTex && swapChain_) {
        if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&srcTex))) || !srcTex) {
            return false;
        }
    }
    if (!srcTex) return false;

    D3D11_TEXTURE2D_DESC desc{};
    srcTex->GetDesc(&desc);
    D3D11_TEXTURE2D_DESC stagingDesc = desc;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(d3dDevice_->CreateTexture2D(&stagingDesc, nullptr, &staging)) || !staging) {
        return false;
    }

    ComPtr<ID3D11DeviceContext> d3dCtx;
    d3dDevice_->GetImmediateContext(&d3dCtx);
    if (!d3dCtx) return false;

    d3dCtx->CopyResource(staging.Get(), srcTex.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(d3dCtx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)) || !mapped.pData) {
        return false;
    }

    const std::size_t rowBytes = static_cast<std::size_t>(desc.Width) * 4u;
    outPixels.resize(rowBytes * static_cast<std::size_t>(desc.Height));
    const auto* srcBytes = static_cast<const std::uint8_t*>(mapped.pData);
    for (UINT y = 0; y < desc.Height; ++y) {
        std::memcpy(outPixels.data() + static_cast<std::size_t>(y) * rowBytes,
                    srcBytes + static_cast<std::size_t>(y) * mapped.RowPitch, rowBytes);
    }
    d3dCtx->Unmap(staging.Get(), 0);
    outWidth = desc.Width;
    outHeight = desc.Height;
    return true;
}

ID2D1PathGeometry* D2DRenderer::cachedSquircle(float width, float height, float radius) {
    if (!d2dFactory_ || width <= 0.0f || height <= 0.0f) return nullptr;
    const float effRadius = std::clamp(radius, 0.0f, std::min(width, height) * 0.5f);
    const SquircleKey key = makeSquircleKey(width, height, effRadius);
    if (auto* cached = squircleCache_.find(key)) {
        return cached->Get();
    }
    auto geo = dotisle::geometry::createD2DSquircle<ComPtr<ID2D1PathGeometry>>(
        d2dFactory_.Get(), D2D1::RectF(0.0f, 0.0f, width, height), effRadius);
    if (!geo) return nullptr;
    ID2D1PathGeometry* ptr = geo.Get();
    squircleCache_.put(key, std::move(geo));
    return ptr;
}

ID2D1PathGeometry* D2DRenderer::cachedAsymmetricRect(float width, float height, const CornerRadii& corners) {
    if (!d2dFactory_ || width <= 0.5f || height <= 0.5f) return nullptr;
    const CornerRadii c = corners.clamped(width, height);
    const AsymmetricRectKey key = makeAsymmetricRectKey(width, height, c.tl, c.tr, c.br, c.bl);
    if (auto* cached = asymmetricRectCache_.find(key)) {
        return cached->Get();
    }
    auto geo = createAsymmetricRoundedRectGeometry(d2dFactory_.Get(), width, height, c);
    if (!geo) return nullptr;
    ID2D1PathGeometry* ptr = geo.Get();
    asymmetricRectCache_.put(key, std::move(geo));
    return ptr;
}

ID2D1PathGeometry* D2DRenderer::cachedArcGauge(float radius, float sweepDeg) {
    if (!d2dFactory_ || radius <= 0.5f || sweepDeg <= 0.05f || sweepDeg >= 359.95f) return nullptr;
    const ArcGaugeKey key = makeArcGaugeKey(radius, sweepDeg);
    if (auto* cached = arcGaugeCache_.find(key)) {
        return cached->Get();
    }
    const float qRadius = static_cast<float>(key.radiusQuarterPx) * 0.25f;
    const float qSweepDeg = static_cast<float>(key.sweepTenthsDeg) * 0.1f;
    const float endAngle = -kM3EPi * 0.5f + qSweepDeg * (kM3EPi / 180.0f);
    const float endX = qRadius * std::cos(endAngle);
    const float endY = qRadius * std::sin(endAngle);
    const bool largeArc = (qSweepDeg > 180.0f);

    ComPtr<ID2D1PathGeometry> arcGeo;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2dFactory_->CreatePathGeometry(&arcGeo)) || FAILED(arcGeo->Open(&sink))) {
        return nullptr;
    }
    sink->BeginFigure(D2D1::Point2F(0.0f, -qRadius), D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(endX, endY), D2D1::SizeF(qRadius, qRadius), 0.0f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  largeArc ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) {
        return nullptr;
    }
    ID2D1PathGeometry* ptr = arcGeo.Get();
    arcGaugeCache_.put(key, std::move(arcGeo));
    return ptr;
}

const D2DRenderer::CachedIconGeometry* D2DRenderer::cachedIcon(IconId id) {
    if (!d2dFactory_) return nullptr;
    const IconGeometryKey key = makeIconGeometryKey(id);
    if (auto* cached = iconCache_.find(key)) {
        return cached;
    }

    const auto& def = getIcon(id);
    CachedIconGeometry compiled{};
    compiled.viewBox = def.viewBox;

    ComPtr<ID2D1PathGeometry> geo;
    ComPtr<ID2D1GeometrySink> sink;
    bool openFigure = false;
    bool currentFilled = false;
    float currentSw = 1.85f;

    auto flushGeo = [&]() {
        if (!geo) return;
        if (openFigure && sink) {
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            openFigure = false;
        }
        if (sink) {
            sink->Close();
            sink.Reset();
        }
        CachedIconPrimitive prim{};
        prim.kind = CachedIconPrimitive::Kind::Path;
        prim.path = std::move(geo);
        prim.filled = currentFilled;
        prim.strokeWidth = currentSw;
        compiled.primitives.push_back(std::move(prim));
    };

    for (const auto& cmd : def.commands) {
        switch (cmd.type) {
        case VectorCmdType::MoveTo:
            if (geo && (cmd.filled != currentFilled || std::abs(cmd.strokeWidth - currentSw) > 0.05f)) {
                flushGeo();
            }
            if (!geo) {
                if (FAILED(d2dFactory_->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) break;
                currentFilled = cmd.filled;
                currentSw = cmd.strokeWidth;
            } else if (openFigure) {
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
            }
            sink->BeginFigure(D2D1::Point2F(cmd.x1, cmd.y1),
                              cmd.filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
            openFigure = true;
            break;
        case VectorCmdType::LineTo:
            if (sink && openFigure) sink->AddLine(D2D1::Point2F(cmd.x1, cmd.y1));
            break;
        case VectorCmdType::CubicTo:
            if (sink && openFigure) {
                sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cmd.x1, cmd.y1), D2D1::Point2F(cmd.x2, cmd.y2),
                                                    D2D1::Point2F(cmd.x3, cmd.y3)));
            }
            break;
        case VectorCmdType::Close:
            if (sink && openFigure) {
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                openFigure = false;
            }
            flushGeo();
            break;
        case VectorCmdType::Circle: {
            flushGeo();
            CachedIconPrimitive prim{};
            prim.kind = CachedIconPrimitive::Kind::Ellipse;
            prim.ellipse = D2D1::Ellipse(D2D1::Point2F(cmd.x1, cmd.y1), cmd.x2, cmd.x2);
            prim.filled = cmd.filled;
            prim.strokeWidth = cmd.strokeWidth;
            compiled.primitives.push_back(std::move(prim));
            break;
        }
        case VectorCmdType::RoundedRect: {
            flushGeo();
            CachedIconPrimitive prim{};
            prim.kind = CachedIconPrimitive::Kind::RoundedRect;
            prim.roundedRect =
                D2D1::RoundedRect(D2D1::RectF(cmd.x1, cmd.y1, cmd.x1 + cmd.x2, cmd.y1 + cmd.y2), cmd.x3, cmd.x3);
            prim.filled = cmd.filled;
            prim.strokeWidth = cmd.strokeWidth;
            compiled.primitives.push_back(std::move(prim));
            break;
        }
        }
    }
    flushGeo();
    return iconCache_.put(key, std::move(compiled));
}

void D2DRenderer::drawSquircleFilled(const Rect& r, float radius, const Color& color) {
    auto* geo = cachedSquircle(r.w, r.h, radius);
    auto* brush = geo ? useSolidBrush(color) : nullptr;
    if (!geo || !brush) return;
    D2D1_MATRIX_3X2_F prevTransform{};
    dc_->GetTransform(&prevTransform);
    dc_->SetTransform(D2D1::Matrix3x2F::Translation(r.x, r.y) * prevTransform);
    dc_->FillGeometry(geo, brush);
    dc_->SetTransform(prevTransform);
}

void D2DRenderer::drawSquircleGradient(const Rect& r, float radius, const Gradient& grad) {
    auto* geo = cachedSquircle(r.w, r.h, radius);
    auto* brush = geo ? cachedGradientBrush(grad, r.w, r.h) : nullptr;
    if (!geo || !brush) return;
    D2D1_MATRIX_3X2_F prevTransform{};
    dc_->GetTransform(&prevTransform);
    dc_->SetTransform(D2D1::Matrix3x2F::Translation(r.x, r.y) * prevTransform);
    dc_->FillGeometry(geo, brush);
    dc_->SetTransform(prevTransform);
}

void D2DRenderer::drawSquircleStroke(const Rect& r, float radius, const Color& color, float width) {
    auto* geo = cachedSquircle(r.w, r.h, radius);
    auto* brush = geo ? useSolidBrush(color) : nullptr;
    if (!geo || !brush) return;
    D2D1_MATRIX_3X2_F prevTransform{};
    dc_->GetTransform(&prevTransform);
    dc_->SetTransform(D2D1::Matrix3x2F::Translation(r.x, r.y) * prevTransform);
    dc_->DrawGeometry(geo, brush, width);
    dc_->SetTransform(prevTransform);
}

void D2DRenderer::drawAsymmetricRoundedRectFilled(const Rect& r, const CornerRadii& corners, const Color& color) {
    if (corners.isUniform()) {
        drawSquircleFilled(r, corners.tl, color);
        return;
    }
    auto* geo = cachedAsymmetricRect(r.w, r.h, corners);
    auto* brush = geo ? useSolidBrush(color) : nullptr;
    if (!geo || !brush) return;
    D2D1_MATRIX_3X2_F prevTransform{};
    dc_->GetTransform(&prevTransform);
    dc_->SetTransform(D2D1::Matrix3x2F::Translation(r.x, r.y) * prevTransform);
    dc_->FillGeometry(geo, brush);
    dc_->SetTransform(prevTransform);
}

void D2DRenderer::drawAsymmetricRoundedRectStroke(const Rect& r, const CornerRadii& corners, const Color& color,
                                                  float width) {
    if (corners.isUniform()) {
        drawSquircleStroke(r, corners.tl, color, width);
        return;
    }
    auto* geo = cachedAsymmetricRect(r.w, r.h, corners);
    auto* brush = geo ? useSolidBrush(color) : nullptr;
    if (!geo || !brush) return;
    D2D1_MATRIX_3X2_F prevTransform{};
    dc_->GetTransform(&prevTransform);
    dc_->SetTransform(D2D1::Matrix3x2F::Translation(r.x, r.y) * prevTransform);
    dc_->DrawGeometry(geo, brush, width);
    dc_->SetTransform(prevTransform);
}

void D2DRenderer::drawCheckmarkSwitch(const Rect& rowRect, bool checked, bool hovered, const ThemeTokens& theme,
                                      const CouiSwitchMotion* swMotion) {
    // Native COUI 17 CouiSwitch: 44x24px capsule track + 18px pure white thumb with spring displacement,
    // 1.3x elastic mid-travel stretch, and smooth track background color interpolation.
    const float animProg = swMotion ? swMotion->progress.value : (checked ? 1.0f : 0.0f);
    const float stretch = swMotion ? swMotion->thumbWidthScale() : 1.0f;
    const CouiSwitchGeometry g = computeCouiSwitchGeometry(rowRect, checked, hovered, 16.0f, animProg, stretch);
    const Color onColor = theme.highContrast ? theme.accentSolid : theme.switchTrackOn;
    const Color trackBg = lerpColor(theme.switchTrackOff, onColor, std::clamp(animProg, 0.0f, 1.0f));
    drawSquircleFilled(g.track, g.trackRadius, trackBg);
    if (theme.highContrast) {
        drawSquircleStroke(g.track, g.trackRadius, theme.borderStrong, 1.5f);
    }
    if (auto* thumbBrush = useSolidBrush(theme.switchThumb)) {
        if (g.thumbWidthScale > 1.005f) {
            dc_->FillRoundedRectangle(D2D1::RoundedRect(toD2DRect(g.thumbRect), g.thumbRadius, g.thumbRadius),
                                      thumbBrush);
        } else {
            dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(g.thumbCenterX, g.thumbCenterY), g.thumbRadius, g.thumbRadius),
                             thumbBrush);
        }
    }
}

void D2DRenderer::drawExpressiveSlider(const LayoutItem& item, bool hovered, bool focused, const ThemeTokens& theme,
                                       const CouiSeekBarMotion* sbMotion) {
    // Native COUI 17 COUISeekBar: 18px thick capsule track + continuous fill + embedded 13.6px pure white thumb
    // with spring-damped settle and drag/focus halo feedback.
    const Rect& r = item.rect;
    const float span = std::max(1.0f, item.maxValue - item.minValue);
    const float displayVal =
        sbMotion ? (item.minValue + std::clamp(sbMotion->visualNorm.value, 0.0f, 1.0f) * span) : item.value;
    const CouiSeekBarGeometry g = computeCouiSeekBarGeometry(r, displayVal, item.minValue, item.maxValue);
    const Color activeColor = theme.highContrast ? theme.accentSolid : theme.sliderFillBg;
    const Color trackColor = theme.sliderTrackBg;

    // Text-first header row: clean left-aligned title + borderless right-aligned tabular value
    drawText(item.title,
             Rect{g.headerRow.x + 2.0f, g.headerRow.y, std::max(40.0f, g.valueBadge.x - g.headerRow.x - 10.0f),
                  g.headerRow.h},
             13.5f, DWRITE_FONT_WEIGHT_MEDIUM, theme.inkPrimary);
    drawText(item.valueText, g.valueBadge, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
             (hovered || focused) ? theme.accentSolid : theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING, true);

    // 18px thick capsule background track
    drawSquircleFilled(g.trackRect, g.trackRadius, trackColor);
    if (theme.highContrast) {
        drawSquircleStroke(g.trackRect, g.trackRadius, theme.borderStrong, 1.2f);
    }

    // Continuous active capsule fill
    if (g.hasActiveFill) {
        drawSquircleFilled(g.activeFillRect, g.trackRadius, activeColor);
    }

    // Subtle drag / focus glow halo around thumb
    const float glow =
        sbMotion ? std::clamp(sbMotion->glowAlpha.value, 0.0f, 1.0f) : ((hovered || focused) ? 1.0f : 0.0f);
    const float thumbScale = sbMotion ? std::clamp(sbMotion->thumbScale.value, 0.9f, 1.25f) : 1.0f;
    const float effThumbR = g.thumbRadius * thumbScale;
    if (glow > 0.01f) {
        if (auto* glowBrush = useSolidBrush(activeColor.withAlpha(0.20f * glow))) {
            const float haloR = effThumbR + 3.8f * glow;
            dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(g.thumbCenterX, g.thumbCenterY), haloR, haloR), glowBrush);
        }
    }

    // Embedded 13.6px pure white circular thumb
    if (auto* thumbBrush = useSolidBrush(theme.switchThumb)) {
        dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(g.thumbCenterX, g.thumbCenterY), effThumbR, effThumbR),
                         thumbBrush);
    }
}

void D2DRenderer::drawConnectedButtonGroup(const LayoutItem& item, bool hovered, bool pressed, float pressOverlayAlpha,
                                           float animatedIndex, const ThemeTokens& theme) {
    const Rect& r = item.rect;
    const bool hasTopLabel = (item.kind == LayoutItemKind::SegmentedControl && r.h >= 54.0f && !item.title.empty());
    const Rect segRect = hasTopLabel ? Rect{r.x, r.y + 20.0f, r.w, r.h - 20.0f} : r;
    if (hasTopLabel) {
        drawText(item.title, Rect{r.x + 2.0f, r.y, r.w - 4.0f, 18.0f}, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                 theme.inkSecondary);
    }

    // COUI 17 soft pill track holding crisp segments
    drawSquircleFilled(segRect, segRect.h * 0.5f, theme.segmentedBg);
    if (theme.highContrast) {
        drawSquircleStroke(segRect, segRect.h * 0.5f, theme.borderStrong, 1.2f);
    }

    const std::size_t count = std::max<std::size_t>(1, item.options.size());
    const float inset = 2.0f;
    const Rect innerRect{segRect.x + inset, segRect.y + inset, std::max(8.0f, segRect.w - inset * 2.0f),
                         std::max(8.0f, segRect.h - inset * 2.0f)};
    const float gap = 2.0f;
    const bool isThemeSeg = (item.kind == LayoutItemKind::ThemeSegment);

    // Draw spring-sliding active pill behind segment labels
    const float totalGap = gap * static_cast<float>(count - 1);
    const float segW = std::max(4.0f, (innerRect.w - totalGap) / static_cast<float>(count));
    const float clampedIdx = std::clamp(animatedIndex, 0.0f, static_cast<float>(count - 1));
    const Rect activePill{innerRect.x + clampedIdx * (segW + gap), innerRect.y, segW, innerRect.h};
    Color selBg =
        isThemeSeg ? theme.segmentedThumbBg : (theme.highContrast ? theme.accentSolid : theme.primaryContainer);
    if (pressOverlayAlpha > 0.005f || pressed) {
        const float effA = std::max(pressOverlayAlpha, pressed ? 1.0f : 0.0f);
        selBg = compositeOver(theme.pressOverlay.withAlpha(theme.pressOverlay.a * effA), selBg);
    }
    drawSquircleFilled(activePill, activePill.h * 0.5f, selBg);
    if (theme.highContrast) {
        drawSquircleStroke(activePill, activePill.h * 0.5f, theme.accentBorder, 1.5f);
    }

    for (std::size_t i = 0; i < count; ++i) {
        const ConnectedSegmentMetrics seg =
            computeConnectedSegmentMetrics(innerRect, i, count, gap, innerRect.h * 0.5f);
        const bool sel = (static_cast<int>(i) == item.selectedIndex);

        if (sel) {
            const Color selFg =
                isThemeSeg ? theme.inkPrimary : (theme.highContrast ? theme.inkOnAccent : theme.onPrimaryContainer);
            if (i < item.options.size()) {
                drawText(item.options[i], seg.rect, isThemeSeg ? 11.5f : 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, selFg,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        } else {
            if (hovered && !pressed) {
                drawSquircleFilled(seg.rect, seg.rect.h * 0.5f, theme.tileOffHoverBg.withAlpha(0.45f));
            }
            if (i < item.options.size()) {
                drawText(item.options[i], seg.rect, isThemeSeg ? 11.5f : 12.0f, DWRITE_FONT_WEIGHT_MEDIUM,
                         theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
    }
}

void D2DRenderer::drawSplitButton(const LayoutItem& item, bool hovered, bool pressed, const ThemeTokens& theme) {
    const SplitButtonGeometry g =
        computeSplitButtonGeometry(item.rect, theme.radii.segmentedGap, theme.radii.segmentedInnerCorner);
    Color primaryBg = item.danger ? theme.danger
                                  : (item.active ? (theme.highContrast ? theme.accentSolid : theme.primaryContainer)
                                                 : (hovered ? theme.tileOffHoverBg : theme.tileOffBg));
    Color secondaryBg = item.danger ? theme.danger.withAlpha(0.88f)
                                    : (item.active ? (theme.highContrast ? theme.accentSolid : theme.primaryContainer)
                                                   : (hovered ? theme.tileOffHoverBg : theme.tileOffBg));
    if (pressed) {
        primaryBg = compositeOver(theme.pressOverlay, primaryBg);
        secondaryBg = compositeOver(theme.pressOverlay, secondaryBg);
    }
    const Color fg = item.danger ? theme.onDanger
                                 : (item.active ? (theme.highContrast ? theme.inkOnAccent : theme.onPrimaryContainer)
                                                : theme.accentSolid);

    drawAsymmetricRoundedRectFilled(g.primaryRect, g.primaryCorners, primaryBg);
    drawAsymmetricRoundedRectFilled(g.secondaryRect, g.secondaryCorners, secondaryBg);
    if (theme.highContrast) {
        drawAsymmetricRoundedRectStroke(g.primaryRect, g.primaryCorners, theme.borderStrong, 1.5f);
        drawAsymmetricRoundedRectStroke(g.secondaryRect, g.secondaryCorners, theme.borderStrong, 1.5f);
    }

    drawIcon(item.icon, g.primaryRect.x + 14.0f, g.primaryRect.y + (g.primaryRect.h - 15.0f) * 0.5f, 15.0f, fg);
    drawText(item.title,
             Rect{g.primaryRect.x + 34.0f, g.primaryRect.y, std::max(24.0f, g.primaryRect.w - 42.0f), g.primaryRect.h},
             12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fg);
    drawIcon(item.splitSecondaryIcon, g.secondaryRect.x + (g.secondaryRect.w - 15.0f) * 0.5f,
             g.secondaryRect.y + (g.secondaryRect.h - 15.0f) * 0.5f, 15.0f, fg);
}

void D2DRenderer::drawCouiRowDivider(const Rect& r, SegmentPosition pos, const ThemeTokens& theme) {
    const CouiRowDividerGeometry div = computeCouiRowDivider(r, pos, theme.radii.dividerInset);
    if (!div.visible) return;
    if (auto* brush = useSolidBrush(theme.divider)) {
        dc_->DrawLine(D2D1::Point2F(div.x1, div.y), D2D1::Point2F(div.x2, div.y), brush, div.thickness);
    }
}

void D2DRenderer::drawSegmentedListTileBg(const Rect& r, SegmentPosition pos, bool active, bool hovered, bool pressed,
                                          float pressOverlayAlpha, bool danger, const ThemeTokens& theme) {
    (void)active;
    const CornerRadii corners = segmentedTileCorners(pos, theme.radii.innerTile, 4.0f);
    Color bg = danger ? theme.dangerSoftBg : (hovered ? theme.tileOffBg : theme.cardBg);
    const float effOverlay = std::max(pressOverlayAlpha, pressed ? 1.0f : 0.0f);
    if (effOverlay > 0.005f) {
        bg = compositeOver(theme.pressOverlay.withAlpha(theme.pressOverlay.a * effOverlay), bg);
    }
    if (danger || hovered || effOverlay > 0.005f || theme.highContrast) {
        drawAsymmetricRoundedRectFilled(r, corners, bg);
    }
    if (theme.highContrast) {
        drawAsymmetricRoundedRectStroke(r, corners, danger ? theme.danger : theme.borderStrong, 1.4f);
    } else if (danger) {
        drawAsymmetricRoundedRectStroke(r, corners, theme.danger.withAlpha(0.45f), 1.0f);
    }
    drawCouiRowDivider(r, pos, theme);
}

void D2DRenderer::drawCircularProgressRing(const Rect& bounds, float progress, std::string_view valueText,
                                           std::string_view label, const ThemeTokens& theme, float strokeWidth) {
    if (!dc_ || !d2dFactory_ || bounds.w <= 8.0f || bounds.h <= 8.0f) return;
    const CircularProgressRingGeometry g = computeCircularProgressRingGeometry(bounds, progress, strokeWidth);

    // Background track ring
    const Color trackCol = theme.highContrast ? theme.sliderTrackBg : theme.surfaceContainerHigh;
    if (auto* trackBrush = useSolidBrush(trackCol)) {
        dc_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(g.cx, g.cy), g.radius, g.radius), trackBrush, g.strokeWidth);
    }

    // Active progress arc (12px thick round cap)
    const Color arcCol = theme.highContrast ? theme.accentSolid : theme.primaryContainer;
    if (g.isFullCircle) {
        if (auto* arcBrush = useSolidBrush(arcCol)) {
            dc_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(g.cx, g.cy), g.radius, g.radius), arcBrush, g.strokeWidth);
        }
    } else if (g.hasProgressArc) {
        if (auto* arcGeo = cachedArcGauge(g.radius, g.progress * 360.0f)) {
            if (auto* arcBrush = useSolidBrush(arcCol)) {
                D2D1_MATRIX_3X2_F prevTransform{};
                dc_->GetTransform(&prevTransform);
                dc_->SetTransform(D2D1::Matrix3x2F::Translation(g.cx, g.cy) * prevTransform);
                dc_->DrawGeometry(arcGeo, arcBrush, g.strokeWidth, roundStroke_.Get());
                dc_->SetTransform(prevTransform);
            }
        }
    }

    // Centered tabular-numeral value + secondary label
    const float innerW = std::max(32.0f, g.radius * 1.65f);
    const float valueFont = std::clamp(g.radius * 0.42f, 14.0f, 32.0f);
    const float labelFont = std::clamp(g.radius * 0.19f, 10.0f, 14.0f);
    if (!valueText.empty()) {
        const float valH = valueFont * 1.3f;
        const float valY = label.empty() ? (g.cy - valH * 0.5f) : (g.cy - valH * 0.68f);
        drawText(valueText, Rect{g.cx - innerW * 0.5f, valY, innerW, valH}, valueFont, DWRITE_FONT_WEIGHT_BOLD,
                 theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_CENTER, true);
    }
    if (!label.empty()) {
        const float lblH = labelFont * 1.4f;
        drawText(label, Rect{g.cx - innerW * 0.5f, g.cy + valueFont * 0.35f, innerW, lblH}, labelFont,
                 DWRITE_FONT_WEIGHT_MEDIUM, theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_CENTER, false);
    }
}

void D2DRenderer::drawFocusRing(const Rect& r, float radius, const ThemeTokens& theme) {
    if (r.w <= 1.0f || r.h <= 1.0f) return;
    const float baseRadius = (radius > 0.0f) ? radius : 8.0f;
    const float outset = theme.highContrast ? 3.0f : 2.0f;
    const float strokeW = theme.highContrast ? 3.0f : 2.2f;
    if (theme.highContrast) {
        drawSquircleStroke(Rect{r.x - 1.0f, r.y - 1.0f, r.w + 2.0f, r.h + 2.0f}, baseRadius + 1.0f, theme.canvasBg,
                           1.5f);
    }
    drawSquircleStroke(Rect{r.x - outset, r.y - outset, r.w + outset * 2.0f, r.h + outset * 2.0f}, baseRadius + outset,
                       theme.focusRing, strokeW);
}

void D2DRenderer::drawCardShell(const Rect& r, float radius, const ThemeTokens& theme, bool elevated) {
    // ColorOS 17 (COUI) Inverted Surface Hierarchy:
    // Light: pure #FFFFFF card on #F0F1F3 canvas, 20px superellipse, zero shadow, zero specular highlight.
    // Dark AMOLED: #1C1C1E matte card on #000000 canvas with subtle 1px #22FFFFFF border, zero specular highlight.
    const Color fill = elevated ? theme.cardElevatedBg : theme.cardBg;
    drawSquircleFilled(r, radius, fill);
    if (theme.highContrast) {
        drawSquircleStroke(r, radius, theme.borderStrong, 1.5f);
    } else if (theme.mode == ThemeMode::Dark && theme.cardBorder.a > 0.001f) {
        drawSquircleStroke(r, radius, theme.cardBorder, 1.0f);
    }
}

void D2DRenderer::drawIcon(IconId id, float x, float y, float size, const Color& color) {
    const auto* icon = cachedIcon(id);
    auto* brush = icon ? useSolidBrush(color) : nullptr;
    if (!icon || !brush || icon->viewBox <= 0.0f) return;

    const float scale = size / icon->viewBox;
    D2D1_MATRIX_3X2_F prevTransform{};
    dc_->GetTransform(&prevTransform);
    dc_->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(x, y) * prevTransform);

    for (const auto& prim : icon->primitives) {
        switch (prim.kind) {
        case CachedIconPrimitive::Kind::Path:
            if (!prim.path) break;
            if (prim.filled)
                dc_->FillGeometry(prim.path.Get(), brush);
            else
                dc_->DrawGeometry(prim.path.Get(), brush, prim.strokeWidth, roundStroke_.Get());
            break;
        case CachedIconPrimitive::Kind::Ellipse:
            if (prim.filled)
                dc_->FillEllipse(prim.ellipse, brush);
            else
                dc_->DrawEllipse(prim.ellipse, brush, prim.strokeWidth, roundStroke_.Get());
            break;
        case CachedIconPrimitive::Kind::RoundedRect:
            if (prim.filled)
                dc_->FillRoundedRectangle(prim.roundedRect, brush);
            else
                dc_->DrawRoundedRectangle(prim.roundedRect, brush, prim.strokeWidth, roundStroke_.Get());
            break;
        }
    }
    dc_->SetTransform(prevTransform);
}

void D2DRenderer::drawText(std::string_view utf8, const Rect& r, float fontSize, DWRITE_FONT_WEIGHT weight,
                           const Color& color, DWRITE_TEXT_ALIGNMENT align, bool tabularNumerals, bool wrap) {
    if (!dwrite_ || utf8.empty()) return;
    const float scaledFontSize = fontSize * std::clamp(currentTextScale_, 1.0f, 2.0f);
    const DWRITE_WORD_WRAPPING wrapMode = wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP;
    auto* brush = useSolidBrush(color);
    if (!brush) return;
    if (tabularNumerals && tabularTypography_) {
        if (auto* layout = cachedTextLayout(utf8, scaledFontSize, weight, align, std::max(1.0f, r.w),
                                            std::max(1.0f, r.h), true, wrapMode)) {
            dc_->DrawTextLayout(D2D1::Point2F(r.x, r.y), layout, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            return;
        }
    }
    auto* fmt = cachedTextFormat(scaledFontSize, weight, align, wrapMode);
    if (!fmt) return;
    const std::wstring wide = utf8ToWide(utf8);
    dc_->DrawText(wide.c_str(), static_cast<UINT32>(wide.size()), fmt, toD2DRect(r), brush,
                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void D2DRenderer::drawLiveIsland(const Rect& stage, const ControlCenterState& state, const ThemeTokens& theme,
                                 bool compact) {
    const auto& s = state.store.settings();
    const bool isLightMat = (s.islandMaterial == "LightField");
    const bool isAcrylic = (s.islandMaterial == "AcrylicClassic");
    const float opacity =
        state.live.islandVisible ? std::clamp(static_cast<float>(s.islandOpacity) / 100.0f, 0.30f, 1.0f) : 0.28f;
    const Gradient islandGrad =
        isLightMat  ? Gradient{Color::fromHex(0xFFFFFF, opacity), Color::fromHex(0xEAF1FC, opacity)}
        : isAcrylic ? Gradient{Color::fromHex(0x2B3548, opacity), Color::fromHex(0x1E2636, opacity)}
                    : Gradient{Color::fromHex(0x151923, opacity), Color::fromHex(0x0E121A, opacity)};
    const Color fgPrimary = isLightMat ? Color::fromHex(0x111827, opacity) : Color::fromHex(0xF8FAFC, opacity);
    const Color fgSecondary = isLightMat ? Color::fromHex(0x4B5563, opacity) : Color::fromHex(0xA6B5CB, opacity);
    const Color border =
        isLightMat ? Color::fromHex(0x0F172A, 0.12f * opacity) : Color::fromHex(0xFFFFFF, 0.16f * opacity);

    const std::string locale = i18n::resolveLocale(state.store.settings().language);
    const std::string displayTitle =
        !state.live.connected
            ? i18n::trFor(locale, "cc.island.preview.not_running", "灵动岛未运行")
            : (state.live.title.empty() ? i18n::trFor(locale, "cc.island.preview.idle", "灵动岛待机中")
                                        : state.live.title);
    const std::string displayArtist = !state.live.connected
                                          ? i18n::trFor(locale, "cc.island.preview.offline_mode", "离线配置模式")
                                          : (state.live.artist.empty() ? "DotIsle" : state.live.artist);
    const std::string displayLine =
        !state.live.connected
            ? i18n::trFor(locale, "cc.island.preview.launch_hint", "点击「启动灵动岛」恢复实时联动")
            : (state.live.currentLine.empty() ? i18n::trFor(locale, "cc.island.preview.no_media", "暂无媒体播放")
                                              : state.live.currentLine);

    if (compact) {
        const float w = std::clamp(static_cast<float>(s.compactWidth) * 0.78f, 172.0f, 240.0f);
        const float h = 44.0f;
        const Rect ir{stage.x, stage.y + (stage.h - h) * 0.5f, w, h};
        const float rad = std::clamp(static_cast<float>(s.capsuleCornerRadius), 10.0f, h * 0.5f);
        drawSquircleGradient(ir, rad, islandGrad);
        drawSquircleStroke(ir, rad, border, 1.0f);
        drawSquircleGradient(Rect{ir.x + 8.0f, ir.y + 8.0f, 28.0f, 28.0f}, 8.0f, theme.accentGradient);
        drawText(displayTitle, Rect{ir.x + 44.0f, ir.y + 4.0f, w - 64.0f, 20.0f}, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                 fgPrimary);
        drawText(displayArtist, Rect{ir.x + 44.0f, ir.y + 21.0f, w - 64.0f, 18.0f}, 10.0f, DWRITE_FONT_WEIGHT_REGULAR,
                 fgSecondary);
        return;
    }

    drawSquircleGradient(stage, dotisle::geometry::concentricInnerRadius(theme.radii.heroCard, 8.0f),
                         Gradient{theme.heroStageTop, theme.heroStageBottom});
    drawSquircleStroke(stage, dotisle::geometry::concentricInnerRadius(theme.radii.heroCard, 8.0f),
                       theme.heroStageBorder, 1.0f);

    if (state.live.expanded) {
        const float iw = std::min(stage.w - 64.0f, 432.0f);
        const float ih = 122.0f;
        const Rect ir{stage.x + (stage.w - iw) * 0.5f, stage.y + (stage.h - ih) * 0.5f, iw, ih};
        const float rad = std::clamp(static_cast<float>(s.capsuleCornerRadius) + 8.0f, 18.0f, 34.0f);
        drawSquircleGradient(ir, rad, islandGrad);
        drawSquircleStroke(ir, rad, border, 1.1f);
        drawSquircleGradient(Rect{ir.x + 16.0f, ir.y + 16.0f, 62.0f, 62.0f}, 15.0f, theme.accentGradient);
        drawText(displayTitle, Rect{ir.x + 92.0f, ir.y + 16.0f, iw - 120.0f, 24.0f}, 15.5f,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD, fgPrimary);
        drawText(displayArtist, Rect{ir.x + 92.0f, ir.y + 39.0f, iw - 120.0f, 18.0f}, 12.0f, DWRITE_FONT_WEIGHT_REGULAR,
                 fgSecondary);
        drawText(displayLine, Rect{ir.x + 92.0f, ir.y + 58.0f, iw - 120.0f, 20.0f}, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                 Color::fromHex(0x7CC2FF, opacity));
    } else if (s.persistent.enabled && s.persistent.stripStyle == "pill_grouped") {
        // Stage 2: Persistent Mode Plan A — 42px M3E Pill-Capsule Grouped Bar live preview
        const auto& pb = s.persistent;
        const bool pillDark =
            (pb.pillTheme == "dark")
                ? true
                : ((pb.pillTheme == "light") ? false : (theme.mode == ThemeMode::Dark || !isLightMat));
        const Color outerFill =
            pillDark ? Color::fromHex(0x1B1D24, 0.92f * opacity) : Color::fromHex(0xFFFFFF, 0.90f * opacity);
        const Color outerStroke =
            pillDark ? Color::fromHex(0xFFFFFF, 0.14f * opacity) : Color::fromHex(0x0F172A, 0.11f * opacity);
        const Color subFill =
            pillDark ? Color::fromHex(0xFFFFFF, 0.068f * opacity) : Color::fromHex(0x0F172A, 0.048f * opacity);
        const Color subStroke =
            pillDark ? Color::fromHex(0xFFFFFF, 0.08f * opacity) : Color::fromHex(0x0F172A, 0.07f * opacity);
        const Color mediaFill = pb.monetTint ? (pillDark ? Color::fromHex(0x2E3A59, 0.78f * opacity)
                                                         : Color::fromHex(0xE8EEFF, 0.94f * opacity))
                                             : subFill;
        const Color pillFg = pillDark ? Color::fromHex(0xF3F4F6, opacity) : Color::fromHex(0x111827, opacity);
        const Color pillSec = pillDark ? Color::fromHex(0x9CA3AF, opacity) : Color::fromHex(0x4B5563, opacity);
        const Color cCol = pillDark ? Color::fromHex(0x22D3EE, opacity) : Color::fromHex(0x0891B2, opacity);
        const Color gCol = pillDark ? Color::fromHex(0x818CF8, opacity) : Color::fromHex(0x4F46E5, opacity);
        const Color mCol = pillDark ? Color::fromHex(0x60A5FA, opacity) : Color::fromHex(0x3B5BA9, opacity);

        const bool hasTelemetry = (pb.showCpu || pb.showGpu || pb.showMemory || pb.showNetwork);
        const bool hasEnv = (pb.showClock || pb.showWeather || pb.showMic || pb.showPin);

        struct PillGrp {
            std::string kind;
            float w = 0.0f;
        };
        std::vector<PillGrp> groups;
        for (const auto& g : pb.groupOrder) {
            if (g == "media" && pb.showMedia) {
                groups.push_back({"media", 184.0f});
            } else if (g == "telemetry" && hasTelemetry) {
                float tw = 14.0f;
                int cnt = 0;
                if (pb.showCpu) {
                    tw += 54.0f;
                    ++cnt;
                }
                if (pb.showGpu) {
                    tw += 54.0f;
                    ++cnt;
                }
                if (pb.showMemory) {
                    tw += 54.0f;
                    ++cnt;
                }
                if (pb.showNetwork) {
                    tw += 52.0f;
                    ++cnt;
                }
                if (cnt > 1) tw += static_cast<float>(cnt - 1) * 6.0f;
                groups.push_back({"telemetry", tw});
            } else if (g == "env" && hasEnv) {
                float ew = 14.0f;
                int cnt = 0;
                if (pb.showClock) {
                    ew += 38.0f;
                    ++cnt;
                }
                if (pb.showWeather) {
                    ew += 28.0f;
                    ++cnt;
                }
                if (pb.showMic) {
                    ew += 24.0f;
                    ++cnt;
                }
                if (pb.showPin) {
                    ew += 24.0f;
                    ++cnt;
                }
                if (cnt > 1) ew += static_cast<float>(cnt - 1) * 5.0f;
                groups.push_back({"env", ew});
            }
        }
        if (groups.empty()) {
            groups.push_back({"env", 96.0f});
        }

        const float outerH = 42.0f;
        const float subH = 34.0f;
        const float gap = 6.0f;
        const float padX = 5.0f;
        float totalW = padX * 2.0f;
        for (std::size_t i = 0; i < groups.size(); ++i) {
            totalW += groups[i].w;
            if (i + 1 < groups.size()) totalW += gap;
        }
        const float maxW = std::max(240.0f, stage.w - 28.0f);
        const float fitScale = (totalW > maxW) ? (maxW / totalW) : 1.0f;
        const float barW = totalW * fitScale;
        const Rect outerRect{stage.x + (stage.w - barW) * 0.5f, stage.y + (stage.h - outerH) * 0.5f, barW, outerH};
        drawSquircleFilled(outerRect, 21.0f, outerFill);
        drawSquircleStroke(outerRect, 21.0f, outerStroke, 1.0f);

        float gx = outerRect.x + padX * fitScale;
        const float gy = outerRect.y + 4.0f;
        for (const auto& grp : groups) {
            const float gw = grp.w * fitScale;
            const Rect subRect{gx, gy, gw, subH};
            if (grp.kind == "media") {
                drawSquircleFilled(subRect, 15.0f, mediaFill);
                drawSquircleStroke(subRect, 15.0f, subStroke, 0.9f);
                drawSquircleGradient(Rect{gx + 5.0f, gy + 5.0f, 24.0f, 24.0f}, 8.0f, theme.accentGradient);
                const std::string mediaTxt = !state.live.title.empty()
                                                 ? state.live.title
                                                 : i18n::trFor(locale, "cc.island.preview.sample_track", "Afterglow");
                drawText(mediaTxt, Rect{gx + 34.0f, gy + 6.0f, std::max(24.0f, gw - 42.0f), 22.0f}, 11.0f,
                         DWRITE_FONT_WEIGHT_SEMI_BOLD, pillFg);
            } else if (grp.kind == "telemetry") {
                drawSquircleFilled(subRect, 15.0f, subFill);
                drawSquircleStroke(subRect, 15.0f, subStroke, 0.9f);
                float cx = gx + 7.0f;
                auto drawMetric = [&](const std::string& lbl, const Color& col) {
                    if (cx + 44.0f > gx + gw) return;
                    if (auto* b = useSolidBrush(col)) {
                        dc_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 8.0f, gy + 17.0f), 6.5f, 6.5f), b, 2.0f);
                    }
                    drawText(lbl, Rect{cx + 17.0f, gy + 7.0f, 34.0f, 20.0f}, 9.5f, DWRITE_FONT_WEIGHT_BOLD, pillFg,
                             DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    cx += 54.0f * fitScale;
                };
                if (pb.showCpu)
                    drawMetric(std::to_string(static_cast<int>(std::lround(state.live.residentCpu))) + "%", cCol);
                if (pb.showGpu)
                    drawMetric(std::to_string(static_cast<int>(std::lround(state.live.residentGpu))) + "%", gCol);
                if (pb.showMemory)
                    drawMetric(std::to_string(static_cast<int>(std::lround(state.live.residentMem))) + "%", mCol);
                if (pb.showNetwork && cx + 38.0f <= gx + gw) {
                    drawText("↑128K", Rect{cx, gy + 4.0f, 44.0f, 13.0f}, 8.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, cCol,
                             DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    drawText("↓1.4M", Rect{cx, gy + 16.0f, 44.0f, 13.0f}, 8.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, gCol,
                             DWRITE_TEXT_ALIGNMENT_LEADING, true);
                }
            } else if (grp.kind == "env") {
                drawSquircleFilled(subRect, 15.0f, subFill);
                drawSquircleStroke(subRect, 15.0f, subStroke, 0.9f);
                float ex = gx + 8.0f;
                if (pb.showClock && ex + 34.0f <= gx + gw) {
                    drawText("21:08", Rect{ex, gy + 7.0f, 38.0f, 20.0f}, 11.0f, DWRITE_FONT_WEIGHT_BOLD, pillFg,
                             DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    ex += 40.0f * fitScale;
                }
                if (pb.showWeather && ex + 24.0f <= gx + gw) {
                    drawText(std::to_string(static_cast<int>(std::lround(state.live.residentWeatherTemp))) + "°",
                             Rect{ex, gy + 7.0f, 28.0f, 20.0f}, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, pillSec,
                             DWRITE_TEXT_ALIGNMENT_LEADING, true);
                    ex += 28.0f * fitScale;
                }
                if (pb.showMic && ex + 22.0f <= gx + gw) {
                    const Color micBg = state.live.residentMicMuted ? Color::fromHex(0xEF4444, 0.25f)
                                                                    : (pillDark ? Color::fromHex(0xFFFFFF, 0.10f)
                                                                                : Color::fromHex(0x0F172A, 0.08f));
                    if (auto* b = useSolidBrush(micBg)) {
                        dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex + 11.0f, gy + 17.0f), 11.0f, 11.0f), b);
                    }
                    ex += 26.0f * fitScale;
                }
                if (pb.showPin && ex + 22.0f <= gx + gw) {
                    const Color pinBg = pillDark ? Color::fromHex(0xA8C7FA, 0.22f) : Color::fromHex(0x2563EB, 0.14f);
                    if (auto* b = useSolidBrush(pinBg)) {
                        dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex + 11.0f, gy + 17.0f), 11.0f, 11.0f), b);
                    }
                }
            }
            gx += gw + gap * fitScale;
        }
    } else {
        const float iw =
            std::clamp(static_cast<float>(s.compactWidth) * 1.18f, 240.0f, std::min(stage.w - 64.0f, 440.0f));
        const float ih = 56.0f;
        const Rect ir{stage.x + (stage.w - iw) * 0.5f, stage.y + (stage.h - ih) * 0.5f, iw, ih};
        const float rad = std::clamp(static_cast<float>(s.capsuleCornerRadius), 8.0f, ih * 0.5f);
        drawSquircleGradient(ir, rad, islandGrad);
        drawSquircleStroke(ir, rad, border, 1.1f);
        drawSquircleGradient(Rect{ir.x + 10.0f, ir.y + 10.0f, 36.0f, 36.0f}, 11.0f, theme.accentGradient);
        drawText(displayTitle, Rect{ir.x + 56.0f, ir.y + 8.0f, iw - 92.0f, 22.0f}, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                 fgPrimary);
        drawText(displayLine, Rect{ir.x + 56.0f, ir.y + 28.0f, iw - 92.0f, 18.0f}, 11.0f, DWRITE_FONT_WEIGHT_REGULAR,
                 fgSecondary);
    }
}

void D2DRenderer::render(const ControlCenterState& state, const LayoutTree& tree, const ThemeTokens& theme,
                         const CouiMotionEngine* motion) {
    if (offscreenMode_) {
        if (!dc_ || !d3dDevice_) {
            if (isRecovering_ || !initializeOffscreen(width_, height_, dpi_)) {
                return;
            }
        }
        if (!targetBitmap_ && !bindOffscreenBitmap()) {
            if (isRecovering_ || !initializeOffscreen(width_, height_, dpi_)) {
                return;
            }
        }
    } else {
        if (!dc_ || !swapChain_) {
            if (!hwnd_ || isRecovering_ || !initialize(hwnd_, width_, height_, dpi_)) {
                return;
            }
        }
        if (!targetBitmap_ && !bindSwapChainBitmap()) {
            if (!hwnd_ || isRecovering_ || !initialize(hwnd_, width_, height_, dpi_)) {
                return;
            }
        }
    }

    const float nextTextScale = std::clamp(state.textScaleFactor, 1.0f, 2.0f);
    const std::string nextLocale = i18n::resolveLocale(state.store.settings().language);
    if (std::abs(nextTextScale - currentTextScale_) > 0.005f || nextLocale != activeLocale_ ||
        (hasRenderedTheme_ && (theme.mode != lastThemeMode_ || theme.highContrast != lastHighContrast_))) {
        textLayoutCache_.clear();
    }
    currentTextScale_ = nextTextScale;
    activeLocale_ = nextLocale;
    lastThemeMode_ = theme.mode;
    lastHighContrast_ = theme.highContrast;
    hasRenderedTheme_ = true;

    dc_->BeginDraw();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    dc_->Clear(toD2D(theme.canvasBg));

    // Frosted left navigation rail or compact top navigation bar
    if (auto* railBrush = useSolidBrush(theme.navRailBg)) {
        dc_->FillRectangle(toD2DRect(tree.navRailRect), railBrush);
    }
    if (auto* railBorderBrush = useSolidBrush(theme.navRailBorder)) {
        const bool isTopNav = (tree.navRailRect.w > tree.navRailRect.h);
        if (isTopNav) {
            dc_->DrawLine(D2D1::Point2F(tree.navRailRect.x, tree.navRailRect.bottom() - 0.5f),
                          D2D1::Point2F(tree.navRailRect.right(), tree.navRailRect.bottom() - 0.5f), railBorderBrush,
                          theme.highContrast ? 1.5f : 1.0f);
        } else {
            dc_->DrawLine(D2D1::Point2F(tree.navRailRect.right() - 0.5f, tree.navRailRect.y),
                          D2D1::Point2F(tree.navRailRect.right() - 0.5f, tree.navRailRect.bottom()), railBorderBrush,
                          theme.highContrast ? 1.5f : 1.0f);
        }
    }

    // Floating ColorOS 17 spring-tracked active sidebar pill (glides smoothly across all 9 nav items)
    const std::optional<Rect> floatingNavPill = motion ? motion->navPillRect() : std::nullopt;
    if (floatingNavPill && floatingNavPill->w > 1.0f && floatingNavPill->h > 1.0f) {
        drawSquircleFilled(*floatingNavPill, theme.radii.navPill, theme.navPillActiveBg);
        if (theme.highContrast) {
            drawSquircleStroke(*floatingNavPill, theme.radii.navPill, theme.accentBorder, 1.5f);
        } else if (theme.mode == ThemeMode::Dark && theme.cardBorder.a > 0.001f) {
            drawSquircleStroke(*floatingNavPill, theme.radii.navPill, theme.cardBorder, 1.0f);
        }
    }

    auto renderItem = [&](const LayoutItem& item, float extraOffsetY) {
        const Rect& r = item.rect;
        const bool hovered = (state.hoveredId == item.id);
        const bool pressed = (!state.pressedId.empty() && state.pressedId == item.id);
        const bool focused = (!state.focusedId.empty() && state.focusedId == item.id);
        const float ts = currentTextScale_;
        const float pressScale = motion ? motion->pressScaleFor(item.id) : 1.0f;
        const float pressOverlay = motion ? motion->pressOverlayProgressFor(item.id) : (pressed ? 1.0f : 0.0f);
        const CouiScaleVisibility* popup = motion ? motion->popupMotionFor(item.id) : nullptr;
        const CouiScaleVisibility* searchFocusPop =
            (motion && item.id == "input_settings_search") ? motion->popupMotionFor("__search_focus") : nullptr;

        D2D1_MATRIX_3X2_F itemPrevTransform{};
        bool pushedItemTransform = false;
        float effScale = pressScale;
        float effOffsetY = extraOffsetY;
        if (popup) {
            effScale *= std::clamp(popup->scale.value, 0.75f, 1.15f);
            effOffsetY += popup->offsetY.value;
        }
        if (searchFocusPop && searchFocusPop->opacity.value > 0.01f) {
            effScale *= (1.0f + 0.012f * std::clamp(searchFocusPop->opacity.value, 0.0f, 1.0f));
        }
        if (std::abs(effScale - 1.0f) > 0.0005f || std::abs(effOffsetY) > 0.05f) {
            dc_->GetTransform(&itemPrevTransform);
            const D2D1_POINT_2F center = D2D1::Point2F(r.x + r.w * 0.5f, r.y + r.h * 0.5f);
            dc_->SetTransform(D2D1::Matrix3x2F::Scale(effScale, effScale, center) *
                              D2D1::Matrix3x2F::Translation(0.0f, effOffsetY) * itemPrevTransform);
            pushedItemTransform = true;
        }

        bool pushedPopupLayer = false;
        if (popup && popup->opacity.value < 0.995f) {
            const float popAlpha = std::clamp(popup->opacity.value, 0.0f, 1.0f);
            const D2D1_LAYER_PARAMETERS1 popLayerParams = D2D1::LayerParameters1(
                toD2DRect(r), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), popAlpha);
            dc_->PushLayer(&popLayerParams, nullptr);
            pushedPopupLayer = true;
        }

        switch (item.kind) {
        case LayoutItemKind::BrandHeader: {
            drawSquircleFilled(r, item.radius, theme.cardBg);
            if (theme.highContrast) {
                drawSquircleStroke(r, item.radius, theme.accentBorder, 1.5f);
            } else if (theme.mode == ThemeMode::Dark && theme.cardBorder.a > 0.001f) {
                drawSquircleStroke(r, item.radius, theme.cardBorder, 1.0f);
            }
            const bool compact = (r.h < 46.0f);
            const float padX = compact ? 8.0f : 12.0f;
            const float badgeSize = compact ? 28.0f : 34.0f;
            const Rect badge{r.x + padX, r.y + (r.h - badgeSize) * 0.5f, badgeSize, badgeSize};
            drawSquircleGradient(badge, compact ? 9.0f : 11.0f, theme.accentGradient);
            const float iconSz = compact ? 16.0f : 19.0f;
            drawIcon(item.icon, badge.x + (badgeSize - iconSz) * 0.5f, badge.y + (badgeSize - iconSz) * 0.5f, iconSz,
                     theme.inkOnAccent);
            const float tx = badge.right() + (compact ? 8.0f : 10.0f);
            const float tw = std::max(40.0f, r.right() - tx - 8.0f);
            if (compact) {
                drawText(item.title, Rect{tx, r.y, tw, r.h}, 13.5f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
            } else {
                drawText(item.title, Rect{tx, badge.y - 2.0f, tw, 19.0f}, 14.5f, DWRITE_FONT_WEIGHT_BOLD,
                         theme.inkPrimary);
                drawText(item.subtitle, Rect{tx, badge.y + 19.0f, tw, 15.0f}, 10.5f, DWRITE_FONT_WEIGHT_REGULAR,
                         theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            }
            break;
        }
        case LayoutItemKind::NavSectionLabel:
            drawText(item.title, Rect{r.x + 12.0f, r.y, r.w - 12.0f, r.h}, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                     theme.inkTertiary);
            break;
        case LayoutItemKind::NavItem: {
            const bool compactPill = (r.w < 140.0f);
            if (item.active && !floatingNavPill) {
                drawSquircleFilled(r, item.radius, theme.navPillActiveBg);
                if (theme.highContrast) {
                    drawSquircleStroke(r, item.radius, theme.accentBorder, 1.5f);
                } else if (theme.mode == ThemeMode::Dark && theme.cardBorder.a > 0.001f) {
                    drawSquircleStroke(r, item.radius, theme.cardBorder, 1.0f);
                }
            } else if (!item.active && hovered) {
                drawSquircleFilled(r, item.radius, theme.navPillHoverBg);
            }
            if (pressOverlay > 0.005f) {
                drawSquircleFilled(r, item.radius, theme.pressOverlay.withAlpha(theme.pressOverlay.a * pressOverlay));
            }
            if (compactPill) {
                drawIcon(item.icon, r.x + 8.0f, r.y + (r.h - 14.0f) * 0.5f, 14.0f,
                         item.active ? theme.navPillActiveText : theme.inkSecondary);
                drawText(item.title, Rect{r.x + 25.0f, r.y, std::max(24.0f, r.w - 29.0f), r.h}, 11.5f,
                         item.active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_REGULAR,
                         item.active ? theme.navPillActiveText : theme.inkPrimary);
            } else {
                drawIcon(item.icon, r.x + 14.0f, r.y + (r.h - 16.0f) * 0.5f, 16.0f,
                         item.active ? theme.navPillActiveText : theme.inkSecondary);
                drawText(item.title, Rect{r.x + 38.0f, r.y, std::max(30.0f, r.w - 50.0f), r.h}, 13.0f,
                         item.active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_REGULAR,
                         item.active ? theme.navPillActiveText : theme.inkPrimary);
            }
            break;
        }
        case LayoutItemKind::FooterCard: {
            const bool isReconnecting = (item.value > 0.5f);
            const Color pillBg = hovered && item.interactive ? theme.tileOffHoverBg : theme.cardBg;
            drawSquircleFilled(r, item.radius, pillBg);
            const Color dotCol = isReconnecting ? theme.accentSolid : (item.active ? theme.success : theme.warning);
            const Color borderCol =
                theme.highContrast
                    ? dotCol
                    : (hovered ? theme.accentBorder
                               : (theme.mode == ThemeMode::Dark ? theme.cardBorder : theme.outlineVariant));
            drawSquircleStroke(r, item.radius, borderCol, theme.highContrast ? 1.5f : 1.0f);
            const float dotCx = r.x + 16.0f;
            const float dotCy = r.y + r.h * 0.5f;
            if (auto* haloBrush = useSolidBrush(dotCol.withAlpha(0.22f))) {
                dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), 7.0f, 7.0f), haloBrush);
            }
            if (auto* dotBrush = useSolidBrush(dotCol)) {
                dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), 3.8f, 3.8f), dotBrush);
            }
            drawText(item.title, Rect{r.x + 28.0f, r.y + 4.0f, std::max(40.0f, r.w - 38.0f), 17.0f}, 11.5f,
                     DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary);
            drawText(item.subtitle, Rect{r.x + 28.0f, r.y + 20.0f, std::max(40.0f, r.w - 38.0f), 14.0f}, 10.0f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
            break;
        }
        case LayoutItemKind::ThemeSegment:
            drawConnectedButtonGroup(item, hovered, pressed, pressOverlay,
                                     motion ? motion->segmentedIndexFor(item.id, item.selectedIndex)
                                            : static_cast<float>(item.selectedIndex),
                                     theme);
            break;
        case LayoutItemKind::PageHeader: {
            const float titleH = std::max(34.0f, r.h * 0.58f);
            const float subGap = 3.0f;
            const float subH = std::max(18.0f, r.h - titleH - subGap);
            const float textW = std::max(120.0f, r.w - (r.w >= 520.0f ? 150.0f : 0.0f));
            drawText(item.title, Rect{r.x, r.y - 1.0f, textW, titleH}, 28.0f, DWRITE_FONT_WEIGHT_BOLD,
                     theme.inkPrimary);
            drawText(item.subtitle, Rect{r.x, r.y + titleH + subGap, textW, subH}, 13.0f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkSecondary);
            break;
        }
        case LayoutItemKind::GlobalStatusBanner: {
            const Color bg =
                item.danger ? theme.dangerSoftBg : (item.active ? theme.accentSoftBg : theme.warningSoftBg);
            const Color tone = item.danger ? theme.danger : (item.active ? theme.accentSolid : theme.warning);
            const Color borderCol =
                theme.highContrast
                    ? tone
                    : (item.danger ? theme.danger.withAlpha(0.45f)
                                   : (item.active ? theme.accentBorder : theme.warning.withAlpha(0.48f)));
            drawSquircleFilled(r, item.radius, bg);
            drawSquircleStroke(r, item.radius, borderCol, theme.highContrast ? 2.0f : 1.0f);

            const float badgeSize = 28.0f;
            const float badgeY = r.y + 14.0f;
            drawSquircleFilled(Rect{r.x + 14.0f, badgeY, badgeSize, badgeSize}, 9.0f,
                               theme.highContrast ? theme.cardBg : tone.withAlpha(0.16f));
            drawIcon(item.icon, r.x + 20.5f, badgeY + 6.5f, 15.0f, tone);

            const bool stacked = (r.h >= 90.0f * ts);
            const float textX = r.x + 52.0f;
            const float textW = std::max(120.0f, r.w - (stacked ? 68.0f : 196.0f));
            const float titleH = 19.0f * ts;
            const float subH = 17.0f * ts;
            drawText(item.title, Rect{textX, r.y + 9.0f, textW, titleH}, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                     theme.inkPrimary);
            drawText(item.subtitle, Rect{textX, r.y + 11.0f + titleH, textW, subH}, 11.5f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkSecondary);
            break;
        }
        case LayoutItemKind::HeroPreviewCard: {
            drawCardShell(r, item.radius, theme, false);
            const bool hasCaption = !item.badge.empty();
            drawLiveIsland(Rect{r.x + 16.0f, r.y + 16.0f, r.w - 32.0f, r.h - (hasCaption ? 56.0f : 32.0f)}, state,
                           theme, false);
            if (hasCaption) {
                drawText(item.badge, Rect{r.x + 16.0f, r.bottom() - 36.0f, r.w - 32.0f, 24.0f}, 12.0f,
                         DWRITE_FONT_WEIGHT_MEDIUM, theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            break;
        }
        case LayoutItemKind::HeroActionButton: {
            const float effPress = std::max(pressOverlay, pressed ? 1.0f : 0.0f);
            const Color effOverlayCol = theme.pressOverlay.withAlpha(theme.pressOverlay.a * effPress);
            if (item.badge == "link") {
                if (hovered || effPress > 0.005f) {
                    Color linkBg = theme.accentSoftBg;
                    if (effPress > 0.005f) {
                        linkBg = compositeOver(effOverlayCol, linkBg);
                    }
                    drawSquircleFilled(r, item.radius, linkBg);
                }
                const Color fg = item.danger ? theme.danger : theme.accentSolid;
                drawText(item.title, Rect{r.x + 4.0f, r.y, std::max(24.0f, r.w - 12.0f), r.h}, 14.0f,
                         DWRITE_FONT_WEIGHT_SEMI_BOLD, fg, DWRITE_TEXT_ALIGNMENT_TRAILING);
                break;
            }
            if (item.danger && item.active) {
                const Color bg = effPress > 0.005f ? compositeOver(effOverlayCol, theme.danger) : theme.danger;
                drawSquircleFilled(r, item.radius, bg);
            } else if (item.active) {
                drawSquircleGradient(r, item.radius, theme.accentGradient);
                if (effPress > 0.005f) {
                    drawSquircleFilled(r, item.radius, effOverlayCol);
                }
            } else {
                // COUI 17 clean inline text / tonal action button
                const Color baseBg = hovered ? theme.tileOffHoverBg : theme.tileOffBg;
                const Color bg = effPress > 0.005f ? compositeOver(effOverlayCol, baseBg) : baseBg;
                drawSquircleFilled(r, item.radius, bg);
                if (theme.highContrast || item.danger) {
                    drawSquircleStroke(r, item.radius, item.danger ? theme.danger : theme.borderStrong, 1.0f);
                }
            }
            const Color fg =
                (item.danger && item.active)
                    ? theme.onDanger
                    : (item.active
                           ? theme.inkOnAccent
                           : (item.danger ? theme.danger : (item.interactive ? theme.accentSolid : theme.inkTertiary)));
            drawIcon(item.icon, r.x + 14.0f, r.y + (r.h - 15.0f) * 0.5f, 15.0f, fg);
            drawText(item.title, Rect{r.x + 34.0f, r.y, std::max(24.0f, r.w - 40.0f), r.h}, 12.5f,
                     DWRITE_FONT_WEIGHT_SEMI_BOLD, fg);
            break;
        }
        case LayoutItemKind::BentoCard: {
            drawCardShell(r, item.radius, theme, false);
            const float titleH = 22.0f * ts;
            const float subH = 16.0f * ts;
            drawText(item.title, Rect{r.x + 18.0f, r.y + 9.0f, std::max(40.0f, r.w - 36.0f), titleH}, 15.5f,
                     DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
            drawText(item.subtitle, Rect{r.x + 18.0f, r.y + 11.5f + titleH, std::max(40.0f, r.w - 36.0f), subH}, 11.5f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
            break;
        }
        case LayoutItemKind::QuickToggleTile: {
            if (item.active)
                drawSquircleGradient(r, item.radius, theme.accentGradient);
            else {
                drawSquircleFilled(r, item.radius, hovered ? theme.tileOffHoverBg : theme.tileOffBg);
                drawSquircleStroke(r, item.radius, theme.tileOffBorder, 1.0f);
            }
            const Rect badge{r.x + 14.0f, r.y + (r.h - 36.0f) * 0.5f, 36.0f, 36.0f};
            drawSquircleFilled(badge, 11.0f,
                               item.active ? theme.inkOnAccent.withAlpha(0.18f) : theme.tileIconBadgeOffBg);
            drawIcon(item.icon, badge.x + 9.0f, badge.y + 9.0f, 18.0f,
                     item.active ? theme.inkOnAccent : theme.accentSolid);
            const float titleH = std::max(22.0f, r.h * 0.42f);
            const float subH = std::max(18.0f, r.h * 0.34f);
            const float topOff = std::max(8.0f, (r.h - titleH - subH) * 0.5f);
            drawText(item.title, Rect{badge.right() + 12.0f, r.y + topOff, std::max(40.0f, r.w - 72.0f), titleH}, 13.5f,
                     DWRITE_FONT_WEIGHT_SEMI_BOLD, item.active ? theme.inkOnAccent : theme.inkPrimary);
            drawText(item.subtitle,
                     Rect{badge.right() + 12.0f, r.y + topOff + titleH, std::max(40.0f, r.w - 72.0f), subH}, 11.5f,
                     DWRITE_FONT_WEIGHT_REGULAR, item.active ? theme.inkOnAccent.withAlpha(0.88f) : theme.inkSecondary);
            break;
        }
        case LayoutItemKind::StatusMiniCard: {
            drawCardShell(r, item.radius, theme, true);
            drawSquircleFilled(Rect{r.x + 14.0f, r.y + 13.0f, 30.0f, 30.0f}, 10.0f, theme.accentSoftBg);
            drawIcon(item.icon, r.x + 21.0f, r.y + 20.0f, 16.0f, theme.navPillActiveText);
            drawText(item.title, Rect{r.x + 14.0f, r.y + 46.0f, r.w - 28.0f, 16.0f}, 11.0f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkTertiary);
            drawText(item.valueText, Rect{r.x + 14.0f, r.y + 62.0f, r.w - 28.0f, 20.0f}, 14.0f, DWRITE_FONT_WEIGHT_BOLD,
                     theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            break;
        }
        case LayoutItemKind::ThickSlider:
            drawExpressiveSlider(item, hovered, focused, theme, motion ? motion->seekBarMotionFor(item.id) : nullptr);
            break;
        case LayoutItemKind::JumpCard: {
            drawCardShell(r, item.radius, theme, false);
            const Rect badge{r.x + 16.0f, r.y + (r.h - 42.0f) * 0.5f, 42.0f, 42.0f};
            drawSquircleFilled(badge, 13.0f, theme.accentSoftBg);
            drawIcon(item.icon, badge.x + 11.0f, badge.y + 11.0f, 20.0f, theme.accentSolid);
            drawText(item.title, Rect{badge.right() + 14.0f, r.y + 20.0f, r.w - 110.0f, 22.0f}, 14.5f,
                     DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
            drawText(item.subtitle, Rect{badge.right() + 14.0f, r.y + 44.0f, r.w - 110.0f, 18.0f}, 12.0f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
            drawIcon(IconId::ChevronRight, r.right() - 34.0f, r.y + (r.h - 18.0f) * 0.5f, 18.0f, theme.inkTertiary);
            break;
        }
        case LayoutItemKind::CompactPreviewStrip:
            drawCardShell(r, item.radius, theme, false);
            drawLiveIsland(Rect{r.x + 16.0f, r.y + 12.0f, 240.0f, r.h - 24.0f}, state, theme, true);
            drawText(i18n::trFor(activeLocale_, "cc.island.live_preview", "实时胶囊形态预览"),
                     Rect{r.x + 258.0f, r.y + 16.0f, r.w - 390.0f, 22.0f}, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                     theme.inkPrimary);
            drawText(item.subtitle, Rect{r.x + 258.0f, r.y + 42.0f, r.w - 390.0f, 20.0f}, 12.0f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
            break;
        case LayoutItemKind::SegmentedControl:
            drawConnectedButtonGroup(item, hovered, pressed, pressOverlay,
                                     motion ? motion->segmentedIndexFor(item.id, item.selectedIndex)
                                            : static_cast<float>(item.selectedIndex),
                                     theme);
            break;
        case LayoutItemKind::SwitchRow: {
            drawSegmentedListTileBg(r, item.segmentPosition, item.active, hovered, pressed, pressOverlay, item.danger,
                                    theme);
            // COUI 17 Compact Text-First Row: no redundant left icon box, clean left-aligned title + concise subtitle
            const float textX = r.x + 16.0f;
            const float textW = std::max(40.0f, r.right() - 72.0f - textX);
            const bool hasSub = !item.subtitle.empty();
            if (hasSub) {
                const float gap = (r.h >= 44.0f) ? 2.5f : 1.0f;
                const float titleH = std::max(18.0f, r.h * 0.44f);
                const float subH = std::max(15.0f, r.h * 0.34f);
                const float topOff = std::max(4.0f, (r.h - titleH - subH - gap) * 0.5f);
                drawText(item.title, Rect{textX, r.y + topOff, textW, titleH}, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                         theme.inkPrimary);
                drawText(item.subtitle, Rect{textX, r.y + topOff + titleH + gap, textW, subH}, 11.5f,
                         DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
            } else {
                drawText(item.title, Rect{textX, r.y, textW, r.h}, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM, theme.inkPrimary);
            }
            drawCheckmarkSwitch(r, item.active, hovered, theme, motion ? motion->switchMotionFor(item.id) : nullptr);
            break;
        }
        case LayoutItemKind::MaterialCard: {
            drawSquircleFilled(r, item.radius, item.active ? theme.accentSoftBg : theme.tileOffBg);
            drawSquircleStroke(r, item.radius, item.active ? theme.accentSolid : theme.tileOffBorder,
                               item.active ? 1.8f : 1.0f);

            // Miniature optical material swatch preview (aligned with preview_svg.cpp)
            const bool isLightMat = (item.materialId == "LightField");
            const bool isAcrylic = (item.materialId == "AcrylicClassic");
            const Gradient swatchGrad =
                isLightMat  ? Gradient{Color::fromHex(0xFFFFFF, 1.0f), Color::fromHex(0xEAF1FC, 1.0f)}
                : isAcrylic ? Gradient{Color::fromHex(0x2B3548, 1.0f), Color::fromHex(0x1E2636, 1.0f)}
                            : Gradient{Color::fromHex(0x151923, 1.0f), Color::fromHex(0x0E121A, 1.0f)};
            const Color swatchBorder = isLightMat ? Color::fromHex(0x0F172A, 0.12f) : Color::fromHex(0xFFFFFF, 0.16f);
            const Rect swatchRect{r.x + 14.0f, r.y + 14.0f, 54.0f, 30.0f};
            drawSquircleGradient(swatchRect, 10.0f, swatchGrad);
            drawSquircleStroke(swatchRect, 10.0f, swatchBorder, 1.0f);
            if (auto* dotBrush = useSolidBrush(theme.accentSolid)) {
                dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(swatchRect.x + 14.0f, swatchRect.y + 15.0f), 5.0f, 5.0f),
                                 dotBrush);
            }
            const Color barColor = isLightMat ? Color::fromHex(0x334155, 0.75f) : Color::fromHex(0xE2E8F0, 0.75f);
            drawSquircleFilled(Rect{swatchRect.x + 24.0f, swatchRect.y + 13.0f, 20.0f, 4.0f}, 2.0f, barColor);

            if (item.active) {
                const float cx = r.right() - 22.0f;
                const float cy = r.y + 22.0f;
                if (auto* badgeBrush = useSolidBrush(theme.accentSolid)) {
                    dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 10.0f, 10.0f), badgeBrush);
                }
                drawIcon(IconId::Check, cx - 6.5f, cy - 6.5f, 13.0f, theme.inkOnAccent);
            }

            drawText(item.title, Rect{r.x + 14.0f, r.y + 50.0f, std::max(40.0f, r.w - 28.0f), 18.0f}, 13.5f,
                     DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
            drawText(item.subtitle, Rect{r.x + 14.0f, r.y + 68.0f, std::max(40.0f, r.w - 28.0f), 16.0f}, 11.0f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
            break;
        }
        case LayoutItemKind::RoadmapCard: {
            drawCardShell(r, item.radius, theme, false);
            drawSquircleFilled(Rect{r.x + 20.0f, r.y + 20.0f, 44.0f, 44.0f}, 13.0f, theme.accentSoftBg);
            drawIcon(item.icon, r.x + 31.0f, r.y + 31.0f, 22.0f, theme.accentSolid);
            drawText(item.title, Rect{r.x + 20.0f, r.y + 82.0f, r.w - 40.0f, 24.0f}, 16.0f, DWRITE_FONT_WEIGHT_BOLD,
                     theme.inkPrimary);
            drawText(item.subtitle, Rect{r.x + 20.0f, r.y + 110.0f, r.w - 40.0f, 22.0f}, 12.5f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
            break;
        }
        case LayoutItemKind::ActiveWidgetCard: {
            drawSquircleFilled(r, item.radius,
                               item.active ? theme.accentSoftBg : (hovered ? theme.tileOffHoverBg : theme.tileOffBg));
            drawSquircleStroke(r, item.radius, item.active ? theme.accentSolid : theme.tileOffBorder,
                               item.active ? 1.8f : 1.0f);
            const Rect thumb{r.x + 12.0f, r.y + (r.h - 48.0f) * 0.5f, 48.0f, 48.0f};
            if (item.materialId == "couiLight" || item.materialId == "m3eLight") {
                drawSquircleFilled(thumb, 12.0f, Color::fromHex(0xFFFFFF, 1.0f));
                drawSquircleStroke(thumb, 12.0f, Color::fromHex(0x000000, 20.0f / 255.0f), 1.0f);
                drawSquircleFilled(Rect{thumb.x + 6.0f, thumb.y + 6.0f, 36.0f, 36.0f}, 9.0f,
                                   Color::fromHex(0xF0F1F3, 1.0f));
                drawIcon(item.icon, thumb.x + 14.0f, thumb.y + 14.0f, 20.0f, Color::fromHex(0x007AFF, 1.0f));
            } else if (item.materialId == "couiDark" || item.materialId == "m3eDark") {
                drawSquircleFilled(thumb, 12.0f, Color::fromHex(0x1C1C1E, 1.0f));
                drawSquircleStroke(thumb, 12.0f, Color::fromHex(0xFFFFFF, 34.0f / 255.0f), 1.0f);
                drawSquircleFilled(Rect{thumb.x + 6.0f, thumb.y + 6.0f, 36.0f, 36.0f}, 9.0f,
                                   Color::fromHex(0x242426, 1.0f));
                drawIcon(item.icon, thumb.x + 14.0f, thumb.y + 14.0f, 20.0f, Color::fromHex(0x1A8CFF, 1.0f));
            } else {
                if (item.active)
                    drawSquircleGradient(thumb, 12.0f, theme.accentGradient);
                else
                    drawSquircleFilled(thumb, 12.0f, theme.accentSoftBg);
                drawIcon(item.icon, thumb.x + 14.0f, thumb.y + 14.0f, 20.0f,
                         item.active ? theme.inkOnAccent : theme.accentSolid);
            }
            const float tx = thumb.right() + 12.0f;
            drawText(item.title, Rect{tx, r.y + 14.0f, r.w - 220.0f, 22.0f}, 14.0f, DWRITE_FONT_WEIGHT_BOLD,
                     theme.inkPrimary);
            drawText(item.subtitle, Rect{tx, r.y + 38.0f, r.w - 170.0f, 20.0f}, 11.5f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkSecondary);
            if (!item.badge.empty()) {
                const bool hidden = (item.badge == "已隐藏" || item.badge == "Hidden");
                const Rect valRect{r.right() - 152.0f, r.y + 14.0f, 56.0f, 22.0f};
                drawText(item.badge, valRect, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                         hidden ? theme.inkTertiary : theme.accentSolid, DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            break;
        }
        case LayoutItemKind::WidgetIconButton: {
            const Color bg =
                item.danger ? theme.dangerSoftBg : (item.active ? theme.accentSoftBg : theme.cardElevatedBg);
            const Color fg = item.danger ? theme.danger : (item.active ? theme.accentSolid : theme.inkSecondary);
            drawSquircleFilled(r, item.radius, bg);
            if (theme.highContrast) {
                drawSquircleStroke(r, item.radius, item.danger ? theme.danger : theme.borderStrong, 1.2f);
            }
            drawIcon(item.icon, r.x + (r.w - 16.0f) * 0.5f, r.y + (r.h - 16.0f) * 0.5f, 16.0f, fg);
            break;
        }
        case LayoutItemKind::FilterChip: {
            if (item.active)
                drawSquircleGradient(r, item.radius, theme.accentGradient);
            else {
                drawSquircleFilled(r, item.radius, hovered ? theme.tileOffHoverBg : theme.tileOffBg);
                drawSquircleStroke(r, item.radius, theme.tileOffBorder, 1.0f);
            }
            drawText(item.title, r, 12.0f, item.active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                     item.active ? theme.inkOnAccent : theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        }
        case LayoutItemKind::WidgetGalleryCard: {
            drawSquircleFilled(r, item.radius, hovered ? theme.tileOffHoverBg : theme.tileOffBg);
            drawSquircleStroke(r, item.radius, item.active ? theme.accentBorder : theme.tileOffBorder,
                               item.active ? 1.3f : 1.0f);
            const Rect thumb{r.x + 12.0f, r.y + 14.0f, 44.0f, 44.0f};
            if (item.active)
                drawSquircleGradient(thumb, 12.0f, theme.accentGradient);
            else
                drawSquircleFilled(thumb, 12.0f, theme.accentSoftBg);
            drawIcon(item.icon, thumb.x + 12.0f, thumb.y + 12.0f, 20.0f,
                     item.active ? theme.inkOnAccent : theme.accentSolid);
            if (!item.badge.empty()) {
                const Rect bRect{r.right() - 50.0f, r.y + 14.0f, 38.0f, 20.0f};
                drawSquircleFilled(bRect, 8.0f, theme.cardElevatedBg);
                drawSquircleStroke(bRect, 8.0f, theme.cardBorder, 0.8f);
                drawText(item.badge, bRect, 10.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkSecondary,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            drawText(item.title, Rect{thumb.right() + 10.0f, r.y + 16.0f, r.w - 122.0f, 20.0f}, 13.5f,
                     DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
            const std::string locale = i18n::resolveLocale(state.store.settings().language);
            const std::string catLabel =
                item.options.empty() ? i18n::trFor(locale, "cc.nav.widgets", "桌面组件") : item.options[0];
            drawText(catLabel, Rect{thumb.right() + 10.0f, r.y + 36.0f, r.w - 122.0f, 16.0f}, 10.5f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
            drawText(item.subtitle, Rect{r.x + 12.0f, r.y + 62.0f, r.w - 24.0f, 20.0f}, 11.0f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
            const float pw = item.active ? 76.0f : 64.0f;
            const Rect pill{r.right() - pw - 12.0f, r.bottom() - 34.0f, pw, 24.0f};
            if (!item.interactive) {
                drawSquircleFilled(pill, 12.0f, theme.segmentedBg);
                drawText(item.valueText, pill, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkTertiary,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
            } else if (item.active) {
                drawSquircleFilled(pill, 12.0f, theme.accentSoftBg);
                drawSquircleStroke(pill, 12.0f, theme.accentBorder, 0.9f);
                drawText(item.valueText, pill, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.accentSolid,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                drawSquircleGradient(pill, 12.0f, theme.accentGradient);
                drawIcon(IconId::Plus, pill.x + 10.0f, pill.y + 6.0f, 12.0f, theme.inkOnAccent);
                drawText(item.valueText, Rect{pill.x + 24.0f, pill.y, pill.w - 26.0f, pill.h}, 11.0f,
                         DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkOnAccent);
            }
            break;
        }
        case LayoutItemKind::AppearanceHeroCard: {
            drawCardShell(r, item.radius, theme, false);
            const auto& s = state.store.settings();
            const uint32_t seedRgb = parseHexColor(s.islandDynamicSeedColor, 0xA9E6CDu);
            const MonetPalette pal = deriveMonetPalette(seedRgb, theme.mode, s.dynamicColorHighContrast);

            const Rect stage{r.x + 14.0f, r.y + 14.0f, r.w - 28.0f, r.h - 74.0f};
            const float stageRad = dotisle::geometry::concentricInnerRadius(item.radius, 10.0f);
            drawSquircleGradient(stage, stageRad, Gradient{theme.heroStageTop, theme.heroStageBottom});
            drawSquircleStroke(stage, stageRad, theme.heroStageBorder, 1.0f);

            // Live Island inside stage
            drawLiveIsland(Rect{stage.x, stage.y + 4.0f, stage.w, stage.h - 42.0f}, state, theme, false);

            // Monet 5-tone palette strip at bottom of stage
            const float stripW = std::min(stage.w - 36.0f, 380.0f);
            const float stripH = 30.0f;
            const Rect strip{stage.x + (stage.w - stripW) * 0.5f, stage.bottom() - stripH - 8.0f, stripW, stripH};
            drawSquircleFilled(strip, 15.0f, theme.cardBg.withAlpha(0.88f));
            drawSquircleStroke(strip, 15.0f, theme.cardBorder, 1.0f);

            const Color tones[5] = {pal.seed, pal.primary, pal.primaryEnd, pal.secondary, pal.tertiary};
            for (int i = 0; i < 5; ++i) {
                if (auto* dotBrush = useSolidBrush(tones[i])) {
                    dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(strip.x + 18.0f + static_cast<float>(i) * 20.0f,
                                                                 strip.y + strip.h * 0.5f),
                                                   6.0f, 6.0f),
                                     dotBrush);
                }
            }
            drawText("Monet · " + s.islandDynamicSeedColor, Rect{strip.x + 118.0f, strip.y, strip.w - 130.0f, strip.h},
                     11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary);
            drawText(item.badge, Rect{r.x + 24.0f, r.bottom() - 48.0f, r.w - 270.0f, 36.0f}, 12.5f,
                     DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary);
            break;
        }
        case LayoutItemKind::ColorSwatch: {
            const uint32_t swRgb = parseHexColor(item.colorHex, 0x2563EBu);
            const Color swCol = Color::fromHex(swRgb);
            drawSquircleFilled(r, item.radius,
                               item.active ? theme.accentSoftBg : (hovered ? theme.tileOffHoverBg : theme.tileOffBg));
            drawSquircleStroke(r, item.radius, item.active ? theme.accentSolid : theme.tileOffBorder,
                               item.active ? 1.8f : 1.0f);
            const float cx = r.x + r.w * 0.5f;
            const float cy = r.y + 21.0f;
            if (auto* swBrush = useSolidBrush(swCol)) {
                dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 11.5f, 11.5f), swBrush);
            }
            if (item.active) {
                const Color chkCol =
                    (relativeLuminance(swCol) > 0.52f) ? Color::fromHex(0x111827u) : Color::fromHex(0xFFFFFFu);
                drawIcon(IconId::Check, cx - 6.0f, cy - 6.0f, 12.0f, chkCol);
            }
            drawText(item.title, Rect{r.x + 4.0f, r.y + 35.0f, r.w - 8.0f, 18.0f}, 10.5f,
                     item.active ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                     item.active ? theme.accentSolid : theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        }
        case LayoutItemKind::FontOptionCard: {
            drawSquircleFilled(r, item.radius,
                               item.active ? theme.accentSoftBg : (hovered ? theme.tileOffHoverBg : theme.tileOffBg));
            drawSquircleStroke(r, item.radius, item.active ? theme.accentSolid : theme.tileOffBorder,
                               item.active ? 1.8f : 1.0f);
            const Rect specBox{r.x + 11.0f, r.y + (r.h - 46.0f) * 0.5f, 54.0f, 46.0f};
            if (item.active)
                drawSquircleGradient(specBox, 11.0f, theme.accentGradient);
            else
                drawSquircleFilled(specBox, 11.0f, theme.cardBg);
            drawText(item.badge, specBox, 13.5f, DWRITE_FONT_WEIGHT_BOLD,
                     item.active ? theme.inkOnAccent : theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            const float tx = specBox.right() + 11.0f;
            drawText(item.title, Rect{tx, r.y + 14.0f, r.right() - tx - 28.0f, 22.0f}, 13.0f, DWRITE_FONT_WEIGHT_BOLD,
                     theme.inkPrimary);
            drawText(item.subtitle, Rect{tx, r.y + 37.0f, r.right() - tx - 14.0f, 18.0f}, 10.5f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
            if (item.active) {
                const float cx = r.right() - 18.0f;
                const float cy = r.y + 18.0f;
                drawSquircleGradient(Rect{cx - 8.5f, cy - 8.5f, 17.0f, 17.0f}, 8.5f, theme.accentGradient);
                drawIcon(IconId::Check, cx - 5.2f, cy - 5.2f, 10.4f, theme.inkOnAccent);
            }
            break;
        }
        case LayoutItemKind::TypographyPreviewCard: {
            drawSquircleFilled(r, item.radius, theme.cardElevatedBg);
            drawSquircleStroke(r, item.radius, theme.cardBorder, 1.0f);
            const Rect ib{r.x + 14.0f, r.y + (r.h - 40.0f) * 0.5f, 40.0f, 40.0f};
            drawSquircleFilled(ib, 11.0f, theme.accentSoftBg);
            drawIcon(IconId::TypeFont, ib.x + 10.0f, ib.y + 10.0f, 20.0f, theme.navPillActiveText);
            const float tx = ib.right() + 14.0f;
            const float mainSize = std::clamp(item.value, 11.0f, 20.0f);
            drawText(item.title, Rect{tx, r.y + 14.0f, r.w - 220.0f, 28.0f}, mainSize, DWRITE_FONT_WEIGHT_BOLD,
                     item.active ? theme.navPillActiveText : theme.inkPrimary);
            drawText(item.subtitle, Rect{tx, r.y + 46.0f, r.w - 220.0f, 22.0f}, 12.0f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkSecondary);
            drawText(item.badge, Rect{r.right() - 180.0f, r.y + 16.0f, 164.0f, 22.0f}, 11.5f,
                     DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
            drawText(item.valueText, Rect{r.right() - 180.0f, r.y + 42.0f, 164.0f, 20.0f}, 11.0f,
                     DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary, DWRITE_TEXT_ALIGNMENT_TRAILING);
            break;
        }
        case LayoutItemKind::QuotaSourceRow: {
            drawSegmentedListTileBg(r, item.segmentPosition, item.active, hovered, pressed, pressOverlay, item.danger,
                                    theme);
            // Compact Text-First Row: borderless right-aligned semantic status text + progress bar (no colored pill)
            const float statusW = 72.0f;
            const float statusH = 20.0f;
            const float bx = r.right() - statusW - 16.0f;
            const float by = r.y + 10.0f;
            const Color bFg = item.danger ? theme.danger : (item.active ? theme.success : theme.warning);
            drawText(item.badge, Rect{bx, by, statusW, statusH}, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, bFg,
                     DWRITE_TEXT_ALIGNMENT_TRAILING, true);

            const float barY = by + statusH + 6.0f;
            const float pct = std::clamp(item.value / 100.0f, 0.0f, 1.0f);
            drawSquircleFilled(Rect{bx, barY, statusW, 4.0f}, 2.0f, theme.sliderTrackBg);
            if (pct > 0.01f) {
                drawSquircleFilled(Rect{bx, barY, statusW * pct, 4.0f}, 2.0f, bFg);
            }

            const float tx = r.x + 16.0f;
            const float maxTextW = std::max(60.0f, bx - tx - 12.0f);
            drawText(item.title, Rect{tx, r.y + 6.0f, maxTextW, 20.0f}, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                     theme.inkPrimary);
            drawText(item.subtitle, Rect{tx, r.y + 28.0f, maxTextW, 18.0f}, 11.5f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkSecondary);
            break;
        }
        case LayoutItemKind::InboxMessageRow: {
            drawSegmentedListTileBg(r, item.segmentPosition, item.active, hovered, pressed, pressOverlay, item.danger,
                                    theme);
            if (item.active) {
                if (auto* dotBrush = useSolidBrush(theme.accentSolid)) {
                    dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.x + 12.0f, r.y + r.h * 0.5f), 3.0f, 3.0f), dotBrush);
                }
            }
            const float rightReserve = item.widgetId.empty() ? 86.0f : (item.active ? 160.0f : 120.0f);
            const float tx = r.x + (item.active ? 24.0f : 16.0f);
            const float maxTextW = std::max(100.0f, r.right() - rightReserve - tx);
            drawText(item.title, Rect{tx, r.y + 7.0f, maxTextW, 20.0f}, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                     theme.inkPrimary);
            drawText(item.subtitle, Rect{tx, r.y + 28.5f, maxTextW, 18.0f}, 11.5f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkSecondary);
            if (!item.valueText.empty()) {
                drawText(item.valueText, Rect{tx, r.y + 46.0f, maxTextW, 16.0f}, 10.5f, DWRITE_FONT_WEIGHT_REGULAR,
                         theme.inkTertiary);
            }
            if (!item.badge.empty()) {
                const float bw = 64.0f;
                const float bh = 22.0f;
                const float bx = r.right() - (item.widgetId.empty() ? 16.0f : (item.active ? 92.0f : 52.0f)) - bw;
                const float by = r.y + (r.h - bh) * 0.5f;
                drawText(item.badge, Rect{bx, by, bw, bh}, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                         item.active ? theme.accentSolid : theme.inkTertiary, DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            break;
        }
        case LayoutItemKind::SystemHeroCard: {
            drawSquircleFilled(r, item.radius, theme.cardBg);
            drawSquircleStroke(r, item.radius, theme.cardBorder, 1.0f);
            const Rect ib{r.x + 22.0f, r.y + 20.0f, 46.0f, 46.0f};
            drawSquircleFilled(ib, 14.0f, theme.accentSolid);
            drawIcon(item.icon, ib.x + 11.0f, ib.y + 11.0f, 24.0f, theme.inkOnAccent);

            if (!item.badge.empty()) {
                const float pw = 166.0f;
                const float ph = 24.0f;
                const float px = r.right() - pw - 22.0f;
                const float py = r.y + 22.0f;
                const Color pBg = item.active ? theme.successSoftBg : theme.warningSoftBg;
                const Color pFg = item.active ? theme.success : theme.warning;
                drawSquircleFilled(Rect{px, py, pw, ph}, 12.0f, pBg);
                drawText(item.badge, Rect{px + 8.0f, py, pw - 16.0f, ph}, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, pFg,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            const float tx = ib.right() + 16.0f;
            const float maxW = std::max(140.0f, r.right() - 24.0f - tx);
            drawText(item.title, Rect{tx, r.y + 20.0f, std::max(120.0f, r.right() - 200.0f - tx), 24.0f}, 18.0f,
                     DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
            drawText(item.subtitle, Rect{tx, r.y + 46.0f, maxW, 18.0f}, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                     theme.inkSecondary);
            drawText(item.valueText, Rect{tx, r.y + 66.0f, maxW, 18.0f}, 11.0f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkTertiary);
            break;
        }
        case LayoutItemKind::UpdateStatusCard: {
            const Color bg =
                item.danger ? theme.dangerSoftBg
                            : (item.active ? theme.accentSolid.withAlpha(theme.mode == ThemeMode::Light ? 0.07f : 0.14f)
                                           : theme.tileOffBg);
            const Color border = item.danger ? theme.danger : (item.active ? theme.accentBorder : theme.tileOffBorder);
            drawSquircleFilled(r, item.radius, bg);
            drawSquircleStroke(r, item.radius, border, 1.0f);

            if (!item.badge.empty()) {
                const float bw = 54.0f;
                const float bh = 22.0f;
                const float bx = r.right() - bw - 14.0f;
                const float by = r.y + 12.0f;
                drawSquircleFilled(Rect{bx, by, bw, bh}, 11.0f, theme.accentSoftBg);
                drawText(item.badge, Rect{bx, by, bw, bh}, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.accentSolid,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            const float tx = r.x + 14.0f;
            const float maxTextW = std::max(100.0f, r.w - 86.0f);
            drawText(item.title, Rect{tx, r.y + 12.0f, maxTextW, 20.0f}, 13.5f, DWRITE_FONT_WEIGHT_BOLD,
                     item.danger ? theme.danger : theme.inkPrimary);
            drawText(item.subtitle, Rect{tx, r.y + 33.0f, maxTextW, 18.0f}, 11.0f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkSecondary);

            const float barX = r.x + 14.0f;
            const float barY = r.y + 62.0f;
            const float barW = std::max(40.0f, r.w - 28.0f);
            const float pct = std::clamp(item.value, 0.0f, 1.0f);
            drawSquircleFilled(Rect{barX, barY, barW, 5.0f}, 2.5f, theme.sliderTrackBg);
            if (pct > 0.01f) {
                drawSquircleFilled(Rect{barX, barY, barW * pct, 5.0f}, 2.5f, theme.accentSolid);
            }
            break;
        }
        case LayoutItemKind::AboutCard: {
            drawSquircleFilled(r, item.radius, theme.cardBg);
            drawSquircleStroke(r, item.radius, theme.cardBorder, 1.0f);
            const Rect ib{r.x + 18.0f, r.y + 20.0f, 38.0f, 38.0f};
            drawSquircleFilled(ib, 11.0f, theme.accentSoftBg);
            drawIcon(item.icon, ib.x + 10.0f, ib.y + 10.0f, 18.0f, theme.accentSolid);

            if (!item.badge.empty()) {
                const float bw = 58.0f;
                const float bh = 22.0f;
                const float bx = r.right() - bw - 18.0f;
                const float by = r.y + 20.0f;
                drawSquircleFilled(Rect{bx, by, bw, bh}, 11.0f, theme.accentSoftBg);
                drawText(item.badge, Rect{bx, by, bw, bh}, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.accentSolid,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            const float tx = ib.right() + 12.0f;
            const float maxTextW = std::max(100.0f, r.right() - 20.0f - tx);
            drawText(item.title, Rect{tx, r.y + 20.0f, std::max(80.0f, maxTextW - 64.0f), 22.0f}, 14.5f,
                     DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
            drawText(item.subtitle, Rect{tx, r.y + 48.0f, maxTextW, 18.0f}, 11.5f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkSecondary);
            drawText(item.valueText, Rect{tx, r.y + 70.0f, maxTextW, 18.0f}, 10.5f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkTertiary);
            break;
        }
        case LayoutItemKind::SponsorCard: {
            drawCardShell(r, item.radius, theme, false);

            const bool isDark = (theme.mode == ThemeMode::Dark);
            const Color roseAccent = theme.sponsorRose;
            const Color roseSoft = theme.sponsorRoseSoftBg;
            const Color wechatBrand = theme.success;
            const Color wechatSoft = theme.successSoftBg;
            const Color alipayBrand = theme.sponsorAlipay;
            const Color alipaySoft = theme.sponsorAlipaySoftBg;
            const Color roseBorder =
                theme.highContrast ? theme.borderStrong : roseAccent.withAlpha(isDark ? 0.36f : 0.24f);

            // Header: Heart icon badge + Title + Subtitle + Pill badge
            const Rect ib{r.x + 18.0f, r.y + 18.0f, 38.0f, 38.0f};
            drawSquircleFilled(ib, 11.0f, roseSoft);
            if (theme.highContrast) {
                drawSquircleStroke(ib, 11.0f, theme.borderStrong, 1.0f);
            }
            drawIcon(item.icon, ib.x + 10.0f, ib.y + 10.0f, 18.0f, roseAccent);

            const float bw = std::min(r.w * 0.36f, std::ceil(78.0f * ts));
            const float bh = std::max(24.0f, std::ceil(24.0f * ts));
            if (!item.badge.empty()) {
                const float bx = r.right() - bw - 18.0f;
                const float by = r.y + 18.0f;
                drawSquircleFilled(Rect{bx, by, bw, bh}, bh * 0.5f, roseSoft);
                if (theme.highContrast) {
                    drawSquircleStroke(Rect{bx, by, bw, bh}, bh * 0.5f, theme.borderStrong, 1.0f);
                }
                drawText(item.badge, Rect{bx + 6.0f, by, std::max(16.0f, bw - 12.0f), bh}, 10.5f,
                         DWRITE_FONT_WEIGHT_SEMI_BOLD, roseAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
            }

            const float tx = ib.right() + 12.0f;
            const float headerH = std::max(46.0f, std::ceil(46.0f * ts));
            const float titleH = std::ceil(22.0f * ts);
            const float subH = std::max(18.0f, headerH - titleH);
            const float maxHeaderW = std::max(100.0f, r.right() - (item.badge.empty() ? 20.0f : (bw + 30.0f)) - tx);
            drawText(item.title, Rect{tx, r.y + 17.0f, maxHeaderW, titleH}, 15.0f, DWRITE_FONT_WEIGHT_BOLD,
                     theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawText(item.subtitle, Rect{tx, r.y + 17.0f + titleH, std::max(100.0f, r.right() - 20.0f - tx), subH},
                     11.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);

            // Prominent transfer-note highlight banner
            const float innerX = r.x + 18.0f;
            const float innerW = std::max(180.0f, r.w - 36.0f);
            const float noteY = r.y + 18.0f + headerH + 10.0f;
            const float noteH = std::max(38.0f, std::ceil(38.0f * ts * (ts > 1.35f ? 1.35f : 1.0f)));
            const Rect noteRect{innerX, noteY, innerW, noteH};
            drawSquircleFilled(noteRect, 12.0f, roseSoft);
            drawSquircleStroke(noteRect, 12.0f, roseBorder, theme.highContrast ? 1.5f : 1.0f);
            drawText(item.valueText, Rect{noteRect.x + 14.0f, noteRect.y + 4.0f, noteRect.w - 28.0f, noteRect.h - 8.0f},
                     12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, roseAccent, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);

            auto optAt = [&](std::size_t idx, std::string_view fallback) -> std::string_view {
                return (idx < item.options.size() && !item.options[idx].empty()) ? std::string_view(item.options[idx])
                                                                                 : fallback;
            };

            const bool stacked = (r.w < 500.0f) || (ts >= 1.5f && r.w < 680.0f);
            const float qrStartY = noteRect.bottom() + 12.0f;
            const float qrGap = 14.0f;
            const float qrHeaderH = std::max(54.0f, std::ceil(54.0f * ts));
            const float qrCardH = qrHeaderH + (stacked ? 178.0f : 192.0f);
            const float qrCardW = stacked ? innerW : (innerW - qrGap) * 0.5f;

            auto drawQrSubCard = [&](const Rect& cr, std::string_view title, std::string_view subtitle,
                                     const Color& brandColor, const Color& brandSoft, bool alipay) {
                const Color subBg = isDark ? theme.cardElevatedBg : theme.surfaceContainerLow;
                const Color brandBorder =
                    theme.highContrast ? theme.borderStrong : brandColor.withAlpha(isDark ? 0.36f : 0.22f);
                drawSquircleFilled(cr, 16.0f, subBg);
                drawSquircleStroke(cr, 16.0f, brandBorder, theme.highContrast ? 1.5f : 1.0f);

                // Top-right subtle brand chip (scaled with ts)
                const float chipW = std::min(cr.w * 0.36f, std::ceil(52.0f * ts));
                const float chipH = std::max(20.0f, std::ceil(20.0f * ts));
                const Rect chip{cr.right() - chipW - 14.0f, cr.y + 12.0f, chipW, chipH};
                drawSquircleFilled(chip, chipH * 0.5f, brandSoft);
                if (theme.highContrast) {
                    drawSquircleStroke(chip, chipH * 0.5f, theme.borderStrong, 1.0f);
                }
                drawText(alipay ? "Alipay" : "WeChat", chip, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, brandColor,
                         DWRITE_TEXT_ALIGNMENT_CENTER);

                // Brand accent pill dot + header text
                const Rect dotRect{cr.x + 14.0f, cr.y + 16.0f, 10.0f, 10.0f};
                drawSquircleFilled(dotRect, 5.0f, brandColor);
                const float qrTitleH = std::ceil(20.0f * ts);
                const float qrSubH = std::max(16.0f, qrHeaderH - qrTitleH - 12.0f);
                const float qrTitleW = std::max(64.0f, chip.x - (cr.x + 30.0f) - 8.0f);
                drawText(title, Rect{cr.x + 30.0f, cr.y + 10.0f, qrTitleW, qrTitleH}, 13.0f, DWRITE_FONT_WEIGHT_BOLD,
                         theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
                drawText(subtitle, Rect{cr.x + 30.0f, cr.y + 10.0f + qrTitleH, std::max(64.0f, cr.w - 44.0f), qrSubH},
                         10.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_LEADING, false,
                         true);

                // Pure white QR backing frame (always #FFFFFF in both light & dark modes)
                const float frameY = cr.y + qrHeaderH;
                const float frameH = std::max(80.0f, cr.bottom() - frameY - 14.0f);
                const Rect qrFrame{cr.x + 14.0f, frameY, cr.w - 28.0f, frameH};
                drawSquircleFilled(qrFrame, 14.0f, Color::fromHex(0xFFFFFFu));
                drawSquircleStroke(qrFrame, 14.0f,
                                   theme.highContrast
                                       ? theme.borderStrong
                                       : (isDark ? Color::fromHex(0xFFFFFFu, 0.90f) : Color::fromHex(0xE2E8F0u)),
                                   1.0f);

                if (ID2D1Bitmap1* bmp = loadSponsorQrBitmap(alipay); bmp != nullptr) {
                    const D2D1_SIZE_F sz = bmp->GetSize();
                    if (sz.width > 0.5f && sz.height > 0.5f) {
                        const float pad = 10.0f;
                        const float availW = std::max(24.0f, qrFrame.w - pad * 2.0f);
                        const float availH = std::max(24.0f, qrFrame.h - pad * 2.0f);
                        const float scale = std::min(availW / sz.width, availH / sz.height);
                        const float drawW = sz.width * scale;
                        const float drawH = sz.height * scale;
                        const float dx = qrFrame.x + (qrFrame.w - drawW) * 0.5f;
                        const float dy = qrFrame.y + (qrFrame.h - drawH) * 0.5f;
                        dc_->DrawBitmap(bmp, D2D1::RectF(dx, dy, dx + drawW, dy + drawH), 1.0f,
                                        D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                    }
                }
            };

            const Rect wechatRect{innerX, qrStartY, qrCardW, qrCardH};
            const Rect alipayRect = stacked ? Rect{innerX, wechatRect.bottom() + 12.0f, qrCardW, qrCardH}
                                            : Rect{wechatRect.right() + qrGap, qrStartY, qrCardW, qrCardH};

            drawQrSubCard(wechatRect, optAt(0, "微信赞赏码"), optAt(1, "打开微信扫一扫"), wechatBrand, wechatSoft,
                          false);
            drawQrSubCard(alipayRect, optAt(2, "支付宝收款码"), optAt(3, "打开支付宝扫一扫"), alipayBrand, alipaySoft,
                          true);

            // Donor Wall / 捐赠名单 · 致谢墙 (stack header title & subtitle when scaled or narrow to prevent overlap)
            const float wallY = alipayRect.bottom() + 12.0f;
            const float wallH = std::max(78.0f, r.bottom() - wallY - 16.0f);
            const Rect wallRect{innerX, wallY, innerW, wallH};
            drawSquircleFilled(wallRect, 14.0f, isDark ? theme.cardElevatedBg : theme.surfaceContainerLow);
            drawSquircleStroke(wallRect, 14.0f, theme.highContrast ? theme.borderStrong : theme.cardBorder,
                               theme.highContrast ? 1.5f : 1.0f);

            const bool stackWallHeader = stacked || ts > 1.15f || wallRect.w < 640.0f;
            const float wallTitleH = std::ceil(20.0f * ts);
            float chipY = wallRect.y + 10.0f + wallTitleH + 8.0f;
            if (stackWallHeader) {
                const float wallSubH = std::ceil(28.0f * ts);
                drawText(optAt(4, "捐赠名单 · 致谢墙"),
                         Rect{wallRect.x + 14.0f, wallRect.y + 10.0f, std::max(80.0f, wallRect.w - 28.0f), wallTitleH},
                         12.5f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
                drawText(optAt(5, "感谢以下朋友的赞助支持，你们的鼓励是点屿持续更新的最大动力"),
                         Rect{wallRect.x + 14.0f, wallRect.y + 10.0f + wallTitleH + 2.0f,
                              std::max(80.0f, wallRect.w - 28.0f), wallSubH},
                         10.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_LEADING, false,
                         true);
                chipY = wallRect.y + 10.0f + wallTitleH + wallSubH + 8.0f;
            } else {
                drawText(optAt(4, "捐赠名单 · 致谢墙"),
                         Rect{wallRect.x + 14.0f, wallRect.y + 10.0f, 200.0f, wallTitleH}, 12.5f,
                         DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(
                    optAt(5, "感谢以下朋友的赞助支持，你们的鼓励是点屿持续更新的最大动力"),
                    Rect{wallRect.x + 176.0f, wallRect.y + 10.0f, std::max(80.0f, wallRect.w - 190.0f), wallTitleH},
                    10.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
            }

            float chipX = wallRect.x + 14.0f;
            const float chipH = std::max(28.0f, std::ceil(28.0f * ts));
            const float chipBaseW = std::min(wallRect.w - 28.0f, std::ceil(196.0f * ts));
            for (const auto& sponsorName : item.sponsorNames) {
                if (chipX + chipBaseW > wallRect.right() - 12.0f && chipX > wallRect.x + 14.5f) {
                    chipX = wallRect.x + 14.0f;
                    chipY += chipH + 8.0f;
                }
                if (chipY + chipH > wallRect.bottom() - 8.0f) break;
                const Rect chipRect{chipX, chipY, chipBaseW, chipH};
                drawSquircleFilled(chipRect, chipH * 0.5f, roseSoft);
                drawSquircleStroke(chipRect, chipH * 0.5f, roseBorder, 1.0f);
                drawText(sponsorName, Rect{chipRect.x + 10.0f, chipRect.y, chipRect.w - 20.0f, chipRect.h}, 11.5f,
                         DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
                chipX += chipBaseW + 8.0f;
            }
            break;
        }
        case LayoutItemKind::HotkeyRow: {
            const bool isRecording = (state.recordingHotkeyKey == item.widgetId);
            drawSegmentedListTileBg(r, item.segmentPosition, isRecording, hovered, pressed, pressOverlay, item.danger,
                                    theme);
            if (isRecording) {
                const CornerRadii corners = segmentedTileCorners(item.segmentPosition, theme.radii.innerTile, 4.0f);
                drawAsymmetricRoundedRectFilled(r, corners, theme.primaryFixed);
                drawAsymmetricRoundedRectStroke(r, corners, theme.primaryContainer, 1.5f);
            }

            // Compact Text-First Hotkey Row: right-aligned borderless value + semantic status text (no colored pill)
            const bool hasClear = (item.valueText != "尚未设置" && item.valueText != "Not set" && !isRecording);
            const float clearReserve = hasClear ? 44.0f : 16.0f;
            const float statusW = 54.0f;
            const float statusH = 22.0f;
            const float statusX = r.right() - clearReserve - statusW - 8.0f;
            const float statusY = r.y + (r.h - statusH) * 0.5f;

            const float capW = 122.0f;
            const float capH = 28.0f;
            const float capX = statusX - capW - 8.0f;
            const float capY = r.y + (r.h - capH) * 0.5f;

            drawText(item.valueText, Rect{capX, capY, capW, capH}, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                     isRecording ? theme.accentSolid : theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);

            const Color bFg =
                item.danger ? theme.danger
                            : (isRecording ? theme.accentSolid : (item.active ? theme.success : theme.inkTertiary));
            drawText(item.badge, Rect{statusX, statusY, statusW, statusH}, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, bFg,
                     DWRITE_TEXT_ALIGNMENT_TRAILING);

            const float tx = r.x + 16.0f;
            const float maxTextW = std::max(80.0f, capX - tx - 12.0f);
            drawText(item.title, Rect{tx, r.y + 9.0f, maxTextW, 20.0f}, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                     theme.inkPrimary);
            drawText(item.subtitle, Rect{tx, r.y + 31.5f, maxTextW, 18.0f}, 11.5f, DWRITE_FONT_WEIGHT_REGULAR,
                     theme.inkSecondary);
            break;
        }
        case LayoutItemKind::TextInput: {
            const bool isSearchCapsule = (item.id == "input_settings_search");
            const Color bg =
                theme.highContrast
                    ? theme.cardBg
                    : (isSearchCapsule ? (hovered ? theme.tileOffHoverBg : theme.cardBg)
                                       : (focused ? theme.cardBg : (hovered ? theme.tileOffHoverBg : theme.tileOffBg)));
            drawSquircleFilled(r, item.radius, bg);
            const Color border =
                focused ? theme.focusRing
                        : (theme.highContrast
                               ? theme.borderStrong
                               : (isSearchCapsule
                                      ? (theme.mode == ThemeMode::Dark ? theme.cardBorder : theme.outlineVariant)
                                      : theme.outlineVariant));
            if (border.a > 0.001f) {
                drawSquircleStroke(r, item.radius, border, focused ? 1.8f : (theme.highContrast ? 1.5f : 1.0f));
            }

            const float textX = r.x + 32.0f;
            const float textW = std::max(24.0f, r.right() - 12.0f - textX);
            drawIcon(item.icon, r.x + 10.0f, r.y + (r.h - 15.0f) * 0.5f, 15.0f,
                     focused ? theme.accentSolid : theme.inkSecondary);

            const bool isEmpty = item.title.empty();
            std::string displayText;
            if (isEmpty) {
                displayText = item.placeholder;
            } else if (item.password) {
                const std::size_t cpCount = utf8CodePointCount(item.title);
                displayText.reserve(cpCount * 3);
                for (std::size_t k = 0; k < cpCount; ++k)
                    displayText += "\xE2\x80\xA2";
            } else {
                displayText = item.title;
            }

            const float scaledFontSize = 12.5f * std::clamp(currentTextScale_, 1.0f, 2.0f);
            if (focused && item.textSelected && !isEmpty) {
                drawSquircleFilled(Rect{textX, r.y + 6.0f, textW, std::max(12.0f, r.h - 12.0f)}, 4.0f,
                                   theme.accentSoftBg);
            }
            const Color textColor =
                isEmpty ? (theme.highContrast ? theme.inkSecondary : theme.inkTertiary) : theme.inkPrimary;
            drawText(displayText, Rect{textX, r.y, textW, r.h}, 12.5f, DWRITE_FONT_WEIGHT_REGULAR, textColor,
                     DWRITE_TEXT_ALIGNMENT_LEADING);

            if (focused && state.caretVisible && dwrite_) {
                float caretOffset = 0.0f;
                const std::size_t prefixBytes = std::min(item.cursorByte, item.title.size());
                if (prefixBytes > 0) {
                    std::string prefixDisplay;
                    if (item.password) {
                        const std::size_t cpCount =
                            utf8CodePointCount(std::string_view(item.title).substr(0, prefixBytes));
                        prefixDisplay.reserve(cpCount * 3);
                        for (std::size_t k = 0; k < cpCount; ++k)
                            prefixDisplay += "\xE2\x80\xA2";
                    } else {
                        prefixDisplay = item.title.substr(0, prefixBytes);
                    }
                    if (auto* layout =
                            cachedTextLayout(prefixDisplay, scaledFontSize, DWRITE_FONT_WEIGHT_REGULAR,
                                             DWRITE_TEXT_ALIGNMENT_LEADING, 4096.0f, std::max(16.0f, r.h), false)) {
                        DWRITE_TEXT_METRICS metrics{};
                        if (SUCCEEDED(layout->GetMetrics(&metrics))) {
                            caretOffset = metrics.widthIncludingTrailingWhitespace;
                        }
                    }
                }
                const float caretX = std::clamp(textX + caretOffset, textX, textX + textW - 2.0f);
                if (auto* caretBrush = useSolidBrush(theme.focusRing)) {
                    dc_->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(caretX, r.y + 7.0f, caretX + 1.6f, r.bottom() - 7.0f), 0.8f,
                                          0.8f),
                        caretBrush);
                }
            }
            break;
        }
        case LayoutItemKind::SplitButton:
            drawSplitButton(item, hovered, pressed, theme);
            break;
        case LayoutItemKind::CircularProgressRing: {
            const float norm =
                std::clamp((item.value - item.minValue) / std::max(1.0f, item.maxValue - item.minValue), 0.0f, 1.0f);
            drawCircularProgressRing(r, norm, item.valueText, item.subtitle, theme, 12.0f);
            break;
        }
        }

        if (focused && state.focusVisible && item.interactive) {
            drawFocusRing(r, item.radius, theme);
        }

        if (pushedPopupLayer) {
            dc_->PopLayer();
        }
        if (pushedItemTransform) {
            dc_->SetTransform(itemPrevTransform);
        }
    };

    for (const auto& item : tree.items) {
        if (!item.scrollable) renderItem(item, 0.0f);
    }

    dc_->PushAxisAlignedClip(toD2DRect(tree.contentViewportRect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Apply ColorOS 17 list rubber-band overscroll & 340ms interruptible page slide/fade transition
    const float overscrollY = motion ? -motion->overscrollOffset() : 0.0f;
    const float pageOffX = motion ? motion->pageTransition().currentOffsetX : 0.0f;
    const float pageOffY = motion ? motion->pageTransition().currentOffsetY : 0.0f;
    const float pageAlpha = motion ? std::clamp(motion->pageTransition().currentOpacity, 0.0f, 1.0f) : 1.0f;

    D2D1_MATRIX_3X2_F contentPrevTransform{};
    const bool pushedContentTransform = (std::abs(pageOffX) > 0.05f || std::abs(pageOffY + overscrollY) > 0.05f);
    if (pushedContentTransform) {
        dc_->GetTransform(&contentPrevTransform);
        dc_->SetTransform(D2D1::Matrix3x2F::Translation(pageOffX, pageOffY + overscrollY) * contentPrevTransform);
    }
    const bool pushedPageLayer = (pageAlpha < 0.995f);
    if (pushedPageLayer) {
        const D2D1_LAYER_PARAMETERS1 pageLayerParams =
            D2D1::LayerParameters1(toD2DRect(tree.contentViewportRect), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                   D2D1::IdentityMatrix(), pageAlpha);
        dc_->PushLayer(&pageLayerParams, nullptr);
    }

    int cardOrder = 0;
    for (const auto& item : tree.items) {
        if (!item.scrollable) continue;
        if (item.kind == LayoutItemKind::BentoCard || item.kind == LayoutItemKind::HeroPreviewCard ||
            item.kind == LayoutItemKind::AppearanceHeroCard || item.kind == LayoutItemKind::SystemHeroCard) {
            ++cardOrder;
        }
        const float parallaxY = motion ? motion->pageTransition().parallaxOffsetY(cardOrder) : 0.0f;
        const CouiScaleVisibility* popup = motion ? motion->popupMotionFor(item.id) : nullptr;
        const float popupOffsetY = popup ? popup->offsetY.value : 0.0f;
        if (!isItemVisibleInViewport(item.rect, tree.contentViewportRect, pageOffX,
                                     pageOffY + overscrollY + parallaxY + popupOffsetY, 12.0f)) {
            continue;
        }
        renderItem(item, parallaxY);
    }

    if (pushedPageLayer) {
        dc_->PopLayer();
    }
    if (pushedContentTransform) {
        dc_->SetTransform(contentPrevTransform);
    }
    dc_->PopAxisAlignedClip();

    // Auto-hiding COUI overlay scrollbar (coordinated with CouiOverscroll)
    if (state.maxScrollY > 0.5f) {
        const float sbAlpha = motion ? motion->scrollbarOpacity() : (state.scrollbarHovered ? 1.0f : 0.0f);
        if (sbAlpha > 0.01f) {
            const float sbWidth =
                motion ? motion->scrollbarWidth() : ((state.scrollbarHovered || state.draggingScrollbar) ? 7.0f : 4.0f);
            const float over = motion ? motion->overscrollOffset() : 0.0f;
            const ScrollbarGeometry sb = computeScrollbarGeometry(tree, state, over, sbWidth);
            if (sb.visible) {
                if (state.scrollbarHovered || state.draggingScrollbar) {
                    const Color trackCol = (theme.mode == ThemeMode::Dark) ? Color::fromHex(0xFFFFFFu, 0.06f * sbAlpha)
                                                                           : Color::fromHex(0x0F172Au, 0.05f * sbAlpha);
                    drawSquircleFilled(sb.trackRect, sb.trackRect.w * 0.5f, trackCol);
                }
                const float thumbBaseAlpha = state.draggingScrollbar ? 0.56f : (state.scrollbarHovered ? 0.42f : 0.28f);
                const Color thumbCol = theme.highContrast ? theme.focusRing.withAlpha(sbAlpha)
                                                          : ((theme.mode == ThemeMode::Dark)
                                                                 ? Color::fromHex(0xE2E8F0u, thumbBaseAlpha * sbAlpha)
                                                                 : Color::fromHex(0x334155u, thumbBaseAlpha * sbAlpha));
                drawSquircleFilled(sb.thumbRect, sb.thumbRect.w * 0.5f, thumbCol);
            }
        }
    }

    const HRESULT endHr = dc_->EndDraw();
    if (offscreenMode_) {
        if (FAILED(endHr)) {
            if (!isRecovering_) {
                isRecovering_ = true;
                if (initializeOffscreen(width_, height_, dpi_)) {
                    render(state, tree, theme, motion);
                }
                isRecovering_ = false;
            } else {
                releaseDeviceResources();
            }
        }
        return;
    }
    const HRESULT presentHr = SUCCEEDED(endHr) ? swapChain_->Present(1, 0) : endHr;
    const bool needsRecovery = FAILED(endHr) || presentHr == DXGI_ERROR_DEVICE_REMOVED ||
                               presentHr == DXGI_ERROR_DEVICE_RESET || presentHr == DXGI_ERROR_INVALID_CALL;
    if (needsRecovery) {
        if (hwnd_ && !isRecovering_) {
            isRecovering_ = true;
            if (initialize(hwnd_, width_, height_, dpi_)) {
                render(state, tree, theme, motion);
            }
            isRecovering_ = false;
        } else {
            releaseDeviceResources();
        }
    }
}

std::size_t D2DRenderer::hitTestTextInputCaret(const LayoutItem& item, float clickX, float textScaleFactor) {
    if (item.title.empty()) return 0;
    const float textX = item.rect.x + 32.0f;
    const float relX = clickX - textX;
    if (relX <= 0.0f) return 0;

    if (!dwrite_) {
        return item.title.size();
    }

    std::string displayText;
    if (item.password) {
        const std::size_t cpCount = utf8CodePointCount(item.title);
        displayText.reserve(cpCount * 3);
        for (std::size_t k = 0; k < cpCount; ++k) {
            displayText += "\xE2\x80\xA2";
        }
    } else {
        displayText = item.title;
    }

    const float scaledFontSize = 12.5f * std::clamp(textScaleFactor, 1.0f, 2.0f);
    auto* layout = cachedTextLayout(displayText, scaledFontSize, DWRITE_FONT_WEIGHT_REGULAR,
                                    DWRITE_TEXT_ALIGNMENT_LEADING, 4096.0f, std::max(16.0f, item.rect.h), false);
    if (!layout) {
        return item.title.size();
    }

    BOOL isTrailingHit = FALSE;
    BOOL isInside = FALSE;
    DWRITE_HIT_TEST_METRICS metrics{};
    if (FAILED(layout->HitTestPoint(relX, item.rect.h * 0.5f, &isTrailingHit, &isInside, &metrics))) {
        return item.title.size();
    }

    const UINT32 targetUtf16 = metrics.textPosition + (isTrailingHit ? metrics.length : 0u);
    if (item.password) {
        std::size_t pos = 0;
        UINT32 cpIdx = 0;
        while (pos < item.title.size() && cpIdx < targetUtf16) {
            pos = utf8NextCharEnd(item.title, pos);
            ++cpIdx;
        }
        return pos;
    }

    std::size_t bytePos = 0;
    UINT32 u16Pos = 0;
    while (bytePos < item.title.size() && u16Pos < targetUtf16) {
        const std::size_t next = utf8NextCharEnd(item.title, bytePos);
        const std::size_t byteLen = next - bytePos;
        u16Pos += (byteLen == 4) ? 2u : 1u;
        bytePos = next;
    }
    return bytePos;
}

std::optional<Rect> D2DRenderer::activeCaretRect(const ControlCenterState& state, const LayoutTree& tree) {
    if (state.focusedId.empty()) return std::nullopt;
    const auto* item = tree.findById(state.focusedId);
    if (!item || item->kind != LayoutItemKind::TextInput) return std::nullopt;

    const Rect& r = item->rect;
    const float textX = r.x + 32.0f;
    const float textW = std::max(24.0f, r.right() - 12.0f - textX);
    float caretOffset = 0.0f;

    const std::size_t prefixBytes = std::min(item->cursorByte, item->title.size());
    if (prefixBytes > 0 && dwrite_) {
        std::string prefixDisplay;
        if (item->password) {
            const std::size_t cpCount = utf8CodePointCount(std::string_view(item->title).substr(0, prefixBytes));
            prefixDisplay.reserve(cpCount * 3);
            for (std::size_t k = 0; k < cpCount; ++k) {
                prefixDisplay += "\xE2\x80\xA2";
            }
        } else {
            prefixDisplay = item->title.substr(0, prefixBytes);
        }
        const float scaledFontSize = 12.5f * std::clamp(state.textScaleFactor, 1.0f, 2.0f);
        if (auto* layout = cachedTextLayout(prefixDisplay, scaledFontSize, DWRITE_FONT_WEIGHT_REGULAR,
                                            DWRITE_TEXT_ALIGNMENT_LEADING, 4096.0f, std::max(16.0f, r.h), false)) {
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(layout->GetMetrics(&metrics))) {
                caretOffset = metrics.widthIncludingTrailingWhitespace;
            }
        }
    }

    const float caretX = std::clamp(textX + caretOffset, textX, textX + textW - 2.0f);
    return Rect{caretX, r.y + 7.0f, 2.0f, std::max(12.0f, r.h - 14.0f)};
}

} // namespace dotisle::cc

#endif // _WIN32
