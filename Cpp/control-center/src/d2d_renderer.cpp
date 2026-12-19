#ifdef _WIN32

#include "cc/d2d_renderer.h"
#include "cc/appearance_model.h"
#include "cc/i18n.h"
#include "cc/text_input.h"
#include "squircle.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace dotisle::cc {

namespace {

using Microsoft::WRL::ComPtr;

D2D1_COLOR_F toD2D(const Color& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

D2D1_RECT_F toD2DRect(const Rect& r) noexcept {
    return D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h);
}

std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

} // namespace

D2DRenderer::~D2DRenderer() {
    releaseDeviceResources();
}

void D2DRenderer::discardDeviceResources() {
    solidBrush_.Reset();
    gradientBrushCache_.clear();
    if (dc_) {
        dc_->SetTarget(nullptr);
    }
    targetBitmap_.Reset();
    dc_.Reset();
    d2dDevice_.Reset();
    dcompVisual_.Reset();
    dcompTarget_.Reset();
    dcompDevice_.Reset();
    swapChain_.Reset();
    dxgiDevice_.Reset();
    d3dDevice_.Reset();
}

void D2DRenderer::clearFactoryCaches() {
    roundStroke_.Reset();
    textFormatCache_.clear();
    squircleCache_.clear();
    iconCache_.clear();
}

void D2DRenderer::releaseDeviceResources() {
    discardDeviceResources();
    clearFactoryCaches();
    d2dFactory_.Reset();
    dwrite_.Reset();
}

bool D2DRenderer::initialize(HWND hwnd, UINT width, UINT height, float dpi) {
    releaseDeviceResources();
    hwnd_ = hwnd;
    width_ = std::max<UINT>(1, width);
    height_ = std::max<UINT>(1, height);
    dpi_ = std::max(96.0f, dpi);

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, ARRAYSIZE(levels),
        D3D11_SDK_VERSION, &d3dDevice_, nullptr, nullptr);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, ARRAYSIZE(levels),
            D3D11_SDK_VERSION, &d3dDevice_, nullptr, nullptr);
    }
    if (FAILED(hr)) return false;

    if (FAILED(d3dDevice_.As(&dxgiDevice_))) return false;

    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(dxgiDevice_->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) {
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = width_;
    scDesc.Height = height_;
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.Scaling = DXGI_SCALING_STRETCH;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    if (FAILED(dxgiFactory->CreateSwapChainForComposition(d3dDevice_.Get(), &scDesc, nullptr, &swapChain_))) {
        return false;
    }

    if (FAILED(DCompositionCreateDevice(dxgiDevice_.Get(), IID_PPV_ARGS(&dcompDevice_))) ||
        FAILED(dcompDevice_->CreateTargetForHwnd(hwnd, TRUE, &dcompTarget_)) ||
        FAILED(dcompDevice_->CreateVisual(&dcompVisual_)) ||
        FAILED(dcompVisual_->SetContent(swapChain_.Get())) ||
        FAILED(dcompTarget_->SetRoot(dcompVisual_.Get())) ||
        FAILED(dcompDevice_->Commit())) {
        return false;
    }

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                                 reinterpret_cast<void**>(d2dFactory_.GetAddressOf()))) ||
        FAILED(d2dFactory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_)) ||
        FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) {
        return false;
    }

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
        return false;
    }

    const D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    d2dFactory_->CreateStrokeStyle(sp, nullptr, 0, &roundStroke_);
    dc_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &solidBrush_);

    return bindSwapChainBitmap();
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

IDWriteTextFormat* D2DRenderer::cachedTextFormat(float fontSize, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align) {
    if (!dwrite_) return nullptr;
    const TextFormatKey key =
        makeTextFormatKey(fontSize, static_cast<std::uint16_t>(weight), static_cast<std::uint8_t>(align),
                          static_cast<std::uint8_t>(DWRITE_WORD_WRAPPING_NO_WRAP),
                          static_cast<std::uint8_t>(DWRITE_PARAGRAPH_ALIGNMENT_CENTER), "Segoe UI Variable", "zh-CN");
    if (auto* cached = textFormatCache_.find(key)) {
        return cached->Get();
    }
    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(dwrite_->CreateTextFormat(
            L"Segoe UI Variable", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, fontSize, L"zh-CN", &fmt))) {
        if (FAILED(dwrite_->CreateTextFormat(
                L"Microsoft YaHei UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, fontSize, L"zh-CN", &fmt))) {
            return nullptr;
        }
    }
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteTextFormat* ptr = fmt.Get();
    textFormatCache_.put(key, std::move(fmt));
    return ptr;
}

bool D2DRenderer::bindSwapChainBitmap() {
    if (!dc_ || !swapChain_) return false;
    dc_->SetTarget(nullptr);
    targetBitmap_.Reset();

    ComPtr<IDXGISurface> surface;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;

    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi_, dpi_);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &targetBitmap_))) return false;
    dc_->SetTarget(targetBitmap_.Get());
    dc_->SetDpi(dpi_, dpi_);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

bool D2DRenderer::resize(UINT width, UINT height, float dpi) {
    if (!swapChain_ || !dc_) return false;
    width_ = std::max<UINT>(1, width);
    height_ = std::max<UINT>(1, height);
    dpi_ = std::max(96.0f, dpi);
    dc_->SetTarget(nullptr);
    targetBitmap_.Reset();
    if (FAILED(swapChain_->ResizeBuffers(0, width_, height_, DXGI_FORMAT_UNKNOWN, 0))) {
        return false;
    }
    return bindSwapChainBitmap();
}

ID2D1PathGeometry* D2DRenderer::cachedSquircle(float width, float height, float radius) {
    if (!d2dFactory_ || width <= 0.0f || height <= 0.0f) return nullptr;
    const SquircleKey key = makeSquircleKey(width, height, radius);
    if (auto* cached = squircleCache_.find(key)) {
        return cached->Get();
    }
    auto geo = dotisle::geometry::createD2DSquircle<ComPtr<ID2D1PathGeometry>>(
        d2dFactory_.Get(), D2D1::RectF(0.0f, 0.0f, width, height), radius);
    if (!geo) return nullptr;
    ID2D1PathGeometry* ptr = geo.Get();
    squircleCache_.put(key, std::move(geo));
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
                    sink->AddBezier(D2D1::BezierSegment(
                        D2D1::Point2F(cmd.x1, cmd.y1),
                        D2D1::Point2F(cmd.x2, cmd.y2),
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
    // Soft multi-pass ambient shadow (disabled in High Contrast mode for crisp edges)
    if (!theme.highContrast) {
        for (int pass = 0; pass < 3; ++pass) {
            const float expand = static_cast<float>(pass + 1) * 3.0f;
            const float dy = 2.0f + static_cast<float>(pass) * 3.0f;
            const float alpha = theme.cardShadowFar.a * (0.45f - static_cast<float>(pass) * 0.12f);
            drawSquircleFilled(Rect{r.x - expand * 0.4f, r.y + dy, r.w + expand * 0.8f, r.h + expand * 0.4f},
                               radius + expand * 0.35f, theme.cardShadowFar.withAlpha(std::max(0.01f, alpha)));
        }
    }
    drawSquircleFilled(r, radius, elevated ? theme.cardElevatedBg : theme.cardBg);
    drawSquircleStroke(r, radius, theme.highContrast ? theme.borderStrong : theme.cardBorder,
                       theme.highContrast ? 1.5f : 1.0f);
    if (!theme.highContrast) {
        drawSquircleStroke(Rect{r.x + 0.75f, r.y + 0.75f, r.w - 1.5f, r.h - 1.5f}, std::max(0.0f, radius - 0.75f),
                           theme.cardSpecularTop.withAlpha(theme.cardSpecularTop.a * 0.35f), 1.0f);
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

void D2DRenderer::drawText(
    std::string_view utf8,
    const Rect& r,
    float fontSize,
    DWRITE_FONT_WEIGHT weight,
    const Color& color,
    DWRITE_TEXT_ALIGNMENT align) {
    if (!dwrite_ || utf8.empty()) return;
    const float scaledFontSize = fontSize * std::clamp(currentTextScale_, 1.0f, 2.0f);
    auto* fmt = cachedTextFormat(scaledFontSize, weight, align);
    auto* brush = fmt ? useSolidBrush(color) : nullptr;
    if (!fmt || !brush) return;
    const std::wstring wide = utf8ToWide(utf8);
    dc_->DrawText(wide.c_str(), static_cast<UINT32>(wide.size()), fmt, toD2DRect(r), brush,
                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void D2DRenderer::drawLiveIsland(
    const Rect& stage,
    const ControlCenterState& state,
    const ThemeTokens& theme,
    bool compact) {
    const auto& s = state.store.settings();
    const bool isLightMat = (s.islandMaterial == "LightField");
    const bool isAcrylic = (s.islandMaterial == "AcrylicClassic");
    const float opacity = state.live.islandVisible
                              ? std::clamp(static_cast<float>(s.islandOpacity) / 100.0f, 0.30f, 1.0f)
                              : 0.28f;
    const Gradient islandGrad = isLightMat
                                    ? Gradient{Color::fromHex(0xFFFFFF, opacity), Color::fromHex(0xEAF1FC, opacity)}
                                : isAcrylic
                                    ? Gradient{Color::fromHex(0x2B3548, opacity), Color::fromHex(0x1E2636, opacity)}
                                    : Gradient{Color::fromHex(0x151923, opacity), Color::fromHex(0x0E121A, opacity)};
    const Color fgPrimary = isLightMat ? Color::fromHex(0x111827, opacity) : Color::fromHex(0xF8FAFC, opacity);
    const Color fgSecondary = isLightMat ? Color::fromHex(0x4B5563, opacity) : Color::fromHex(0xA6B5CB, opacity);
    const Color border = isLightMat ? Color::fromHex(0x0F172A, 0.12f * opacity)
                                    : Color::fromHex(0xFFFFFF, 0.16f * opacity);

    const std::string displayTitle = !state.live.connected
                                         ? "灵动岛未运行"
                                         : (state.live.title.empty() ? "灵动岛待机中" : state.live.title);
    const std::string displayArtist = !state.live.connected
                                          ? "离线配置模式"
                                          : (state.live.artist.empty() ? "DotIsle" : state.live.artist);
    const std::string displayLine = !state.live.connected
                                        ? "点击「启动灵动岛」恢复实时联动"
                                        : (state.live.currentLine.empty() ? "暂无媒体播放" : state.live.currentLine);

    if (compact) {
        const float w = std::clamp(static_cast<float>(s.compactWidth) * 0.78f, 172.0f, 240.0f);
        const float h = 44.0f;
        const Rect ir{stage.x, stage.y + (stage.h - h) * 0.5f, w, h};
        const float rad = std::clamp(static_cast<float>(s.capsuleCornerRadius), 10.0f, h * 0.5f);
        drawSquircleGradient(ir, rad, islandGrad);
        drawSquircleStroke(ir, rad, border, 1.0f);
        drawSquircleGradient(Rect{ir.x + 8.0f, ir.y + 8.0f, 28.0f, 28.0f}, 8.0f, theme.accentGradient);
        drawText(displayTitle, Rect{ir.x + 44.0f, ir.y + 4.0f, w - 64.0f, 20.0f}, 11.5f,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD, fgPrimary);
        drawText(displayArtist, Rect{ir.x + 44.0f, ir.y + 21.0f, w - 64.0f, 18.0f}, 10.0f,
                 DWRITE_FONT_WEIGHT_REGULAR, fgSecondary);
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
        drawText(displayArtist, Rect{ir.x + 92.0f, ir.y + 39.0f, iw - 120.0f, 18.0f}, 12.0f,
                 DWRITE_FONT_WEIGHT_REGULAR, fgSecondary);
        drawText(displayLine, Rect{ir.x + 92.0f, ir.y + 58.0f, iw - 120.0f, 20.0f}, 12.5f,
                 DWRITE_FONT_WEIGHT_MEDIUM, Color::fromHex(0x7CC2FF, opacity));
    } else {
        const float iw = std::clamp(static_cast<float>(s.compactWidth) * 1.18f, 240.0f, std::min(stage.w - 64.0f, 440.0f));
        const float ih = 56.0f;
        const Rect ir{stage.x + (stage.w - iw) * 0.5f, stage.y + (stage.h - ih) * 0.5f, iw, ih};
        const float rad = std::clamp(static_cast<float>(s.capsuleCornerRadius), 8.0f, ih * 0.5f);
        drawSquircleGradient(ir, rad, islandGrad);
        drawSquircleStroke(ir, rad, border, 1.1f);
        drawSquircleGradient(Rect{ir.x + 10.0f, ir.y + 10.0f, 36.0f, 36.0f}, 11.0f, theme.accentGradient);
        drawText(displayTitle, Rect{ir.x + 56.0f, ir.y + 8.0f, iw - 92.0f, 22.0f}, 13.5f,
                 DWRITE_FONT_WEIGHT_SEMI_BOLD, fgPrimary);
        drawText(displayLine, Rect{ir.x + 56.0f, ir.y + 28.0f, iw - 92.0f, 18.0f}, 11.0f,
                 DWRITE_FONT_WEIGHT_REGULAR, fgSecondary);
    }
}

void D2DRenderer::render(const ControlCenterState& state, const LayoutTree& tree, const ThemeTokens& theme) {
    if (!dc_ || !swapChain_) return;

    currentTextScale_ = std::clamp(state.textScaleFactor, 1.0f, 2.0f);

    dc_->BeginDraw();
    dc_->Clear(toD2D(theme.highContrast ? theme.canvasBg : theme.canvasBg.withAlpha(0.94f)));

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

    auto renderItem = [&](const LayoutItem& item) {
        const Rect& r = item.rect;
        const bool hovered = (state.hoveredId == item.id);
        const bool focused = (!state.focusedId.empty() && state.focusedId == item.id);
        const float ts = currentTextScale_;

        switch (item.kind) {
            case LayoutItemKind::BrandHeader: {
                const Rect badge{r.x + 2.0f, r.y + (r.h - 38.0f) * 0.5f, 38.0f, 38.0f};
                drawSquircleGradient(badge, 12.0f, theme.accentGradient);
                drawIcon(item.icon, badge.x + 8.0f, badge.y + 8.0f, 22.0f, theme.inkOnAccent);
                drawText(item.title, Rect{badge.right() + 12.0f, badge.y, r.w - 54.0f, 20.0f},
                         15.5f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{badge.right() + 12.0f, badge.y + 19.0f, r.w - 54.0f, 16.0f},
                         11.0f, DWRITE_FONT_WEIGHT_MEDIUM, theme.inkTertiary);
                break;
            }
            case LayoutItemKind::NavSectionLabel:
                drawText(item.title, Rect{r.x + 10.0f, r.y, r.w - 10.0f, r.h},
                         11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkTertiary);
                break;
            case LayoutItemKind::NavItem: {
                const bool compactPill = (r.w < 140.0f);
                if (item.active) {
                    drawSquircleFilled(r, item.radius, theme.navPillActiveBg);
                    if (!compactPill) {
                        drawSquircleGradient(Rect{r.x + 4.0f, r.y + (r.h - 20.0f) * 0.5f, 3.2f, 20.0f}, 1.6f,
                                             theme.accentGradient);
                    }
                    if (theme.highContrast) {
                        drawSquircleStroke(r, item.radius, theme.accentBorder, 1.5f);
                    }
                } else if (hovered) {
                    drawSquircleFilled(r, item.radius, theme.navPillHoverBg);
                }
                if (compactPill) {
                    drawIcon(item.icon, r.x + 8.0f, r.y + (r.h - 15.0f) * 0.5f, 15.0f,
                             item.active ? theme.accentSolid : theme.inkSecondary);
                    drawText(item.title, Rect{r.x + 26.0f, r.y, std::max(24.0f, r.w - 30.0f), r.h}, 12.0f,
                             item.active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                             item.active ? theme.navPillActiveText : theme.inkPrimary);
                } else {
                    drawIcon(item.icon, r.x + 15.0f, r.y + (r.h - 18.0f) * 0.5f, 18.0f,
                             item.active ? theme.accentSolid : theme.inkSecondary);
                    drawText(item.title, Rect{r.x + 42.0f, r.y, std::max(30.0f, r.w - 76.0f), r.h}, 13.5f,
                             item.active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                             item.active ? theme.navPillActiveText : theme.inkPrimary);
                }
                break;
            }
            case LayoutItemKind::FooterCard: {
                drawCardShell(r, item.radius, theme, true);
                drawText(item.title, Rect{r.x + 28.0f, r.y + 12.0f, r.w - 36.0f, 20.0f},
                         12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{r.x + 8.0f, r.bottom() - 24.0f, r.w - 16.0f, 16.0f},
                         10.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary, DWRITE_TEXT_ALIGNMENT_CENTER);
                break;
            }
            case LayoutItemKind::ThemeSegment: {
                drawSquircleFilled(r, item.radius, theme.segmentedBg);
                const float pad = 3.0f;
                const float halfW = (r.w - pad * 2.0f) * 0.5f;
                const float thumbX = r.x + pad + (item.selectedIndex == 1 ? halfW : 0.0f);
                drawSquircleFilled(Rect{thumbX, r.y + pad, halfW, r.h - pad * 2.0f},
                                   dotisle::geometry::concentricInnerRadius(item.radius, pad),
                                   theme.segmentedThumbBg);
                for (int i = 0; i < 2; ++i) {
                    drawText(item.options[i], Rect{r.x + pad + halfW * static_cast<float>(i), r.y, halfW, r.h},
                             11.5f, item.selectedIndex == i ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                             item.selectedIndex == i ? theme.inkPrimary : theme.inkSecondary,
                             DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                break;
            }
            case LayoutItemKind::PageHeader: {
                const float titleH = std::max(28.0f, r.h * 0.58f);
                const float subH = std::max(18.0f, r.h - titleH);
                const float textW = std::max(120.0f, r.w - (r.w >= 520.0f ? 150.0f : 0.0f));
                drawText(item.title, Rect{r.x, r.y, textW, titleH}, 23.0f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{r.x, r.y + titleH, textW, subH}, 12.5f, DWRITE_FONT_WEIGHT_REGULAR,
                         theme.inkSecondary);
                break;
            }
            case LayoutItemKind::GlobalStatusBanner: {
                const Color bg =
                    item.danger ? theme.dangerSoftBg : (item.active ? theme.accentSoftBg : theme.warningSoftBg);
                const Color tone = item.danger ? theme.danger : (item.active ? theme.accentSolid : theme.warning);
                const Color borderCol =
                    theme.highContrast ? tone : (item.danger ? theme.danger.withAlpha(0.45f)
                                                             : (item.active ? theme.accentBorder
                                                                            : theme.warning.withAlpha(0.48f)));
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
                drawText(item.title, Rect{textX, r.y + 10.0f, textW, titleH}, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                         theme.inkPrimary);
                drawText(item.subtitle, Rect{textX, r.y + 10.0f + titleH, textW, subH}, 11.5f,
                         DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                break;
            }
            case LayoutItemKind::HeroPreviewCard: {
                drawCardShell(r, item.radius, theme, false);
                drawLiveIsland(Rect{r.x + 14.0f, r.y + 14.0f, r.w - 28.0f, r.h - 74.0f}, state, theme, false);
                drawText(item.badge, Rect{r.x + 24.0f, r.bottom() - 48.0f, r.w - 270.0f, 36.0f},
                         12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary);
                break;
            }
            case LayoutItemKind::HeroActionButton: {
                if (item.danger && item.active)
                    drawSquircleFilled(r, item.radius, theme.danger);
                else if (item.active)
                    drawSquircleGradient(r, item.radius, theme.accentGradient);
                else {
                    drawSquircleFilled(r, item.radius, hovered ? theme.tileOffHoverBg : theme.tileOffBg);
                    drawSquircleStroke(r, item.radius, item.danger ? theme.danger : theme.tileOffBorder, 1.0f);
                }
                const Color fg = item.active
                                     ? theme.inkOnAccent
                                     : (item.danger ? theme.danger
                                                    : (item.interactive ? theme.inkPrimary : theme.inkTertiary));
                drawIcon(item.icon, r.x + 14.0f, r.y + (r.h - 15.0f) * 0.5f, 15.0f, fg);
                drawText(item.title, Rect{r.x + 34.0f, r.y, std::max(24.0f, r.w - 40.0f), r.h}, 12.5f,
                         DWRITE_FONT_WEIGHT_SEMI_BOLD, fg);
                break;
            }
            case LayoutItemKind::BentoCard: {
                drawCardShell(r, item.radius, theme, false);
                const float titleH = 22.0f * ts;
                const float subH = 16.0f * ts;
                drawText(item.title, Rect{r.x + 18.0f, r.y + 10.0f, std::max(40.0f, r.w - 36.0f), titleH}, 15.0f,
                         DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{r.x + 18.0f, r.y + 10.0f + titleH, std::max(40.0f, r.w - 36.0f), subH},
                         11.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
                break;
            }
            case LayoutItemKind::QuickToggleTile: {
                if (item.active) drawSquircleGradient(r, item.radius, theme.accentGradient);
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
                drawText(item.title, Rect{badge.right() + 12.0f, r.y + topOff, std::max(40.0f, r.w - 72.0f), titleH},
                         13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, item.active ? theme.inkOnAccent : theme.inkPrimary);
                drawText(item.subtitle,
                         Rect{badge.right() + 12.0f, r.y + topOff + titleH, std::max(40.0f, r.w - 72.0f), subH}, 11.5f,
                         DWRITE_FONT_WEIGHT_REGULAR,
                         item.active ? theme.inkOnAccent.withAlpha(0.88f) : theme.inkSecondary);
                break;
            }
            case LayoutItemKind::StatusMiniCard: {
                drawCardShell(r, item.radius, theme, false);
                drawSquircleFilled(Rect{r.x + 14.0f, r.y + 13.0f, 30.0f, 30.0f}, 9.0f, theme.accentSoftBg);
                drawIcon(item.icon, r.x + 21.0f, r.y + 20.0f, 16.0f, theme.accentSolid);
                drawText(item.title, Rect{r.x + 14.0f, r.y + 46.0f, r.w - 28.0f, 16.0f}, 11.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
                drawText(item.valueText, Rect{r.x + 14.0f, r.y + 62.0f, r.w - 28.0f, 20.0f}, 14.0f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                break;
            }
            case LayoutItemKind::ThickSlider: {
                const float norm = std::clamp((item.value - item.minValue) / std::max(1.0f, item.maxValue - item.minValue), 0.0f, 1.0f);
                const float fillW = std::max(r.h * 0.9f, r.w * norm);
                drawSquircleFilled(r, item.radius, theme.sliderTrackBg);
                drawSquircleGradient(Rect{r.x, r.y, fillW, r.h}, item.radius, theme.accentGradient);
                drawSquircleStroke(r, item.radius, theme.cardBorder, 1.0f);
                drawIcon(item.icon, r.x + 14.0f, r.y + (r.h - 17.0f) * 0.5f, 17.0f,
                         (fillW >= 34.0f) ? theme.inkOnAccent : theme.inkSecondary);
                drawText(item.title, Rect{r.x + 43.0f, r.y, r.w - 114.0f, r.h}, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                         (fillW >= 120.0f) ? theme.inkOnAccent : theme.inkPrimary);
                drawText(item.valueText, Rect{r.x + 12.0f, r.y, r.w - 28.0f, r.h}, 13.0f, DWRITE_FONT_WEIGHT_BOLD,
                         (fillW >= r.w - 14.0f) ? theme.inkOnAccent : theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                break;
            }
            case LayoutItemKind::JumpCard: {
                drawCardShell(r, item.radius, theme, false);
                const Rect badge{r.x + 16.0f, r.y + (r.h - 42.0f) * 0.5f, 42.0f, 42.0f};
                drawSquircleFilled(badge, 13.0f, theme.accentSoftBg);
                drawIcon(item.icon, badge.x + 11.0f, badge.y + 11.0f, 20.0f, theme.accentSolid);
                drawText(item.title, Rect{badge.right() + 14.0f, r.y + 20.0f, r.w - 110.0f, 22.0f}, 14.5f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{badge.right() + 14.0f, r.y + 44.0f, r.w - 110.0f, 18.0f}, 12.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                drawIcon(IconId::ChevronRight, r.right() - 34.0f, r.y + (r.h - 18.0f) * 0.5f, 18.0f, theme.inkTertiary);
                break;
            }
            case LayoutItemKind::CompactPreviewStrip:
                drawCardShell(r, item.radius, theme, false);
                drawLiveIsland(Rect{r.x + 16.0f, r.y + 12.0f, 240.0f, r.h - 24.0f}, state, theme, true);
                drawText("实时胶囊形态预览", Rect{r.x + 258.0f, r.y + 18.0f, r.w - 390.0f, 22.0f}, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{r.x + 258.0f, r.y + 42.0f, r.w - 390.0f, 20.0f}, 12.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                break;
            case LayoutItemKind::SegmentedControl: {
                const bool hasTopLabel = (r.h >= 54.0f && !item.title.empty());
                const Rect segRect = hasTopLabel ? Rect{r.x, r.y + 20.0f, r.w, r.h - 20.0f} : r;
                if (hasTopLabel) {
                    drawText(item.title, Rect{r.x + 2.0f, r.y, r.w - 4.0f, 18.0f}, 11.5f,
                             DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkSecondary);
                }
                drawSquircleFilled(segRect, item.radius, theme.segmentedBg);
                const std::size_t count = std::max<std::size_t>(1, item.options.size());
                const float pad = 4.0f;
                const float segW = (segRect.w - pad * 2.0f) / static_cast<float>(count);
                const float thumbX = segRect.x + pad + segW * static_cast<float>(std::clamp(item.selectedIndex, 0, static_cast<int>(count) - 1));
                drawSquircleFilled(Rect{thumbX, segRect.y + pad, segW, segRect.h - pad * 2.0f},
                                   dotisle::geometry::concentricInnerRadius(item.radius, pad),
                                   theme.segmentedThumbBg);
                for (std::size_t i = 0; i < count; ++i) {
                    const bool sel = (static_cast<int>(i) == item.selectedIndex);
                    drawText(item.options[i], Rect{segRect.x + pad + segW * static_cast<float>(i), segRect.y, segW, segRect.h},
                             12.0f, sel ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                             sel ? theme.navPillActiveText : theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                break;
            }
            case LayoutItemKind::SwitchRow: {
                const float titleH = std::max(20.0f, r.h * 0.52f);
                const float subH = std::max(16.0f, r.h - titleH);
                drawText(item.title, Rect{r.x + 2.0f, r.y, std::max(40.0f, r.w - 64.0f), titleH}, 13.5f,
                         DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{r.x + 2.0f, r.y + titleH, std::max(40.0f, r.w - 64.0f), subH}, 11.5f,
                         DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
                const Rect sw{r.right() - 46.0f, r.y + (r.h - 26.0f) * 0.5f, 46.0f, 26.0f};
                if (item.active) drawSquircleGradient(sw, 13.0f, theme.accentGradient);
                else drawSquircleFilled(sw, 13.0f, theme.switchTrackOff);
                if (theme.highContrast) {
                    drawSquircleStroke(sw, 13.0f, theme.borderStrong, 1.2f);
                }
                if (auto* thumbBrush = useSolidBrush(theme.switchThumb)) {
                    const float cx = item.active ? (sw.right() - 13.0f) : (sw.x + 13.0f);
                    dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, sw.y + 13.0f), 10.0f, 10.0f), thumbBrush);
                }
                break;
            }
            case LayoutItemKind::MaterialCard: {
                drawSquircleFilled(r, item.radius, item.active ? theme.accentSoftBg : theme.tileOffBg);
                drawSquircleStroke(r, item.radius, item.active ? theme.accentSolid : theme.tileOffBorder,
                                   item.active ? 1.8f : 1.0f);
                drawText(item.title, Rect{r.x + 14.0f, r.y + 46.0f, r.w - 28.0f, 20.0f}, 13.5f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{r.x + 14.0f, r.y + 65.0f, r.w - 28.0f, 16.0f}, 11.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                break;
            }
            case LayoutItemKind::RoadmapCard: {
                drawCardShell(r, item.radius, theme, false);
                drawSquircleFilled(Rect{r.x + 20.0f, r.y + 20.0f, 44.0f, 44.0f}, 13.0f, theme.accentSoftBg);
                drawIcon(item.icon, r.x + 31.0f, r.y + 31.0f, 22.0f, theme.accentSolid);
                drawText(item.title, Rect{r.x + 20.0f, r.y + 82.0f, r.w - 40.0f, 24.0f}, 16.0f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{r.x + 20.0f, r.y + 110.0f, r.w - 40.0f, 22.0f}, 12.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                break;
            }
            case LayoutItemKind::ActiveWidgetCard: {
                drawSquircleFilled(r, item.radius,
                                   item.active ? theme.accentSoftBg : (hovered ? theme.tileOffHoverBg : theme.tileOffBg));
                drawSquircleStroke(r, item.radius, item.active ? theme.accentSolid : theme.tileOffBorder,
                                   item.active ? 1.8f : 1.0f);
                const Rect thumb{r.x + 12.0f, r.y + (r.h - 48.0f) * 0.5f, 48.0f, 48.0f};
                if (item.active) drawSquircleGradient(thumb, 12.0f, theme.accentGradient);
                else drawSquircleFilled(thumb, 12.0f, theme.accentSoftBg);
                drawIcon(item.icon, thumb.x + 14.0f, thumb.y + 14.0f, 20.0f,
                         item.active ? theme.inkOnAccent : theme.accentSolid);
                const float tx = thumb.right() + 12.0f;
                drawText(item.title, Rect{tx, r.y + 14.0f, r.w - 220.0f, 22.0f}, 14.0f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{tx, r.y + 38.0f, r.w - 170.0f, 20.0f}, 11.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                if (!item.badge.empty()) {
                    const bool hidden = (item.badge == "已隐藏");
                    const Rect pill{r.right() - 146.0f, r.y + 14.0f, 50.0f, 22.0f};
                    drawSquircleFilled(pill, 11.0f, hidden ? theme.warningSoftBg : theme.successSoftBg);
                    drawText(item.badge, pill, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             hidden ? theme.warning : theme.success, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                break;
            }
            case LayoutItemKind::WidgetIconButton: {
                const Color bg = item.danger ? theme.dangerSoftBg : (item.active ? theme.accentSoftBg : theme.cardElevatedBg);
                const Color fg = item.danger ? theme.danger : (item.active ? theme.accentSolid : theme.inkSecondary);
                drawSquircleFilled(r, item.radius, bg);
                if (theme.highContrast) {
                    drawSquircleStroke(r, item.radius, item.danger ? theme.danger : theme.borderStrong, 1.2f);
                }
                drawIcon(item.icon, r.x + (r.w - 16.0f) * 0.5f, r.y + (r.h - 16.0f) * 0.5f, 16.0f, fg);
                break;
            }
            case LayoutItemKind::FilterChip: {
                if (item.active) drawSquircleGradient(r, item.radius, theme.accentGradient);
                else {
                    drawSquircleFilled(r, item.radius, hovered ? theme.tileOffHoverBg : theme.tileOffBg);
                    drawSquircleStroke(r, item.radius, theme.tileOffBorder, 1.0f);
                }
                drawText(item.title, r, 12.0f,
                         item.active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                         item.active ? theme.inkOnAccent : theme.inkPrimary,
                         DWRITE_TEXT_ALIGNMENT_CENTER);
                break;
            }
            case LayoutItemKind::WidgetGalleryCard: {
                drawSquircleFilled(r, item.radius, hovered ? theme.tileOffHoverBg : theme.tileOffBg);
                drawSquircleStroke(r, item.radius, item.active ? theme.accentBorder : theme.tileOffBorder,
                                   item.active ? 1.3f : 1.0f);
                const Rect thumb{r.x + 12.0f, r.y + 14.0f, 44.0f, 44.0f};
                if (item.active) drawSquircleGradient(thumb, 12.0f, theme.accentGradient);
                else drawSquircleFilled(thumb, 12.0f, theme.accentSoftBg);
                drawIcon(item.icon, thumb.x + 12.0f, thumb.y + 12.0f, 20.0f,
                         item.active ? theme.inkOnAccent : theme.accentSolid);
                if (!item.badge.empty()) {
                    const Rect bRect{r.right() - 50.0f, r.y + 14.0f, 38.0f, 20.0f};
                    drawSquircleFilled(bRect, 8.0f, theme.cardElevatedBg);
                    drawSquircleStroke(bRect, 8.0f, theme.cardBorder, 0.8f);
                    drawText(item.badge, bRect, 10.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                drawText(item.title, Rect{thumb.right() + 10.0f, r.y + 16.0f, r.w - 122.0f, 20.0f},
                         13.5f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                const std::string_view catLabel = item.options.empty() ? std::string_view("桌面组件") : std::string_view(item.options[0]);
                drawText(catLabel, Rect{thumb.right() + 10.0f, r.y + 36.0f, r.w - 122.0f, 16.0f},
                         10.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
                drawText(item.subtitle, Rect{r.x + 12.0f, r.y + 62.0f, r.w - 24.0f, 20.0f},
                         11.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                const float pw = item.active ? 76.0f : 64.0f;
                const Rect pill{r.right() - pw - 12.0f, r.bottom() - 34.0f, pw, 24.0f};
                if (!item.interactive) {
                    drawSquircleFilled(pill, 12.0f, theme.segmentedBg);
                    drawText(item.valueText, pill, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             theme.inkTertiary, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else if (item.active) {
                    drawSquircleFilled(pill, 12.0f, theme.accentSoftBg);
                    drawSquircleStroke(pill, 12.0f, theme.accentBorder, 0.9f);
                    drawText(item.valueText, pill, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             theme.accentSolid, DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    drawSquircleGradient(pill, 12.0f, theme.accentGradient);
                    drawIcon(IconId::Plus, pill.x + 10.0f, pill.y + 6.0f, 12.0f, theme.inkOnAccent);
                    drawText(item.valueText, Rect{pill.x + 24.0f, pill.y, pill.w - 26.0f, pill.h},
                             11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkOnAccent);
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
                        dc_->FillEllipse(
                            D2D1::Ellipse(D2D1::Point2F(strip.x + 18.0f + static_cast<float>(i) * 20.0f,
                                                        strip.y + strip.h * 0.5f),
                                          6.0f, 6.0f),
                            dotBrush);
                    }
                }
                drawText("Monet · " + s.islandDynamicSeedColor,
                         Rect{strip.x + 118.0f, strip.y, strip.w - 130.0f, strip.h},
                         11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary);
                drawText(item.badge, Rect{r.x + 24.0f, r.bottom() - 48.0f, r.w - 270.0f, 36.0f},
                         12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary);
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
                    const Color chkCol = (relativeLuminance(swCol) > 0.52f) ? Color::fromHex(0x111827u) : Color::fromHex(0xFFFFFFu);
                    drawIcon(IconId::Check, cx - 6.0f, cy - 6.0f, 12.0f, chkCol);
                }
                drawText(item.title, Rect{r.x + 4.0f, r.y + 35.0f, r.w - 8.0f, 18.0f},
                         10.5f, item.active ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_MEDIUM,
                         item.active ? theme.accentSolid : theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                break;
            }
            case LayoutItemKind::FontOptionCard: {
                drawSquircleFilled(r, item.radius,
                                   item.active ? theme.accentSoftBg : (hovered ? theme.tileOffHoverBg : theme.tileOffBg));
                drawSquircleStroke(r, item.radius, item.active ? theme.accentSolid : theme.tileOffBorder,
                                   item.active ? 1.8f : 1.0f);
                const Rect specBox{r.x + 11.0f, r.y + (r.h - 46.0f) * 0.5f, 54.0f, 46.0f};
                if (item.active) drawSquircleGradient(specBox, 11.0f, theme.accentGradient);
                else drawSquircleFilled(specBox, 11.0f, theme.cardBg);
                drawText(item.badge, specBox, 13.5f, DWRITE_FONT_WEIGHT_BOLD,
                         item.active ? theme.inkOnAccent : theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
                const float tx = specBox.right() + 11.0f;
                drawText(item.title, Rect{tx, r.y + 14.0f, r.right() - tx - 28.0f, 22.0f},
                         13.0f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{tx, r.y + 37.0f, r.right() - tx - 14.0f, 18.0f},
                         10.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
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
                drawText(item.title, Rect{tx, r.y + 14.0f, r.w - 220.0f, 28.0f},
                         mainSize, DWRITE_FONT_WEIGHT_BOLD, item.active ? theme.navPillActiveText : theme.inkPrimary);
                drawText(item.subtitle, Rect{tx, r.y + 46.0f, r.w - 220.0f, 22.0f},
                         12.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                drawText(item.badge, Rect{r.right() - 180.0f, r.y + 16.0f, 164.0f, 22.0f},
                         11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                drawText(item.valueText, Rect{r.right() - 180.0f, r.y + 42.0f, 164.0f, 20.0f},
                         11.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                break;
            }
            case LayoutItemKind::QuotaSourceRow: {
                drawSquircleFilled(r, item.radius, theme.tileOffBg);
                drawSquircleStroke(r, item.radius,
                                   item.danger ? Color::fromHex(0xEF4444u, 0.45f) : theme.tileOffBorder, 1.0f);
                const Rect ib{r.x + 10.0f, r.y + (r.h - 32.0f) * 0.5f, 32.0f, 32.0f};
                const Color ibBg = item.danger ? Color::fromHex(0xEF4444u, 0.14f)
                                               : (item.active ? theme.accentSoftBg : theme.cardElevatedBg);
                const Color ibFg = item.danger ? Color::fromHex(0xDC2626u, 1.0f)
                                               : (item.active ? theme.accentSolid : theme.inkSecondary);
                drawSquircleFilled(ib, 9.0f, ibBg);
                drawIcon(item.icon, ib.x + 7.5f, ib.y + 7.5f, 17.0f, ibFg);

                const float badgeW = 58.0f;
                const float badgeH = 22.0f;
                const float bx = r.right() - badgeW - 12.0f;
                const float by = r.y + 9.0f;
                const Color bBg = item.danger ? Color::fromHex(0xEF4444u, 0.14f)
                                              : (item.active ? theme.successSoftBg : theme.warningSoftBg);
                const Color bFg = item.danger ? Color::fromHex(0xDC2626u, 1.0f)
                                              : (item.active ? theme.success : theme.warning);
                drawSquircleFilled(Rect{bx, by, badgeW, badgeH}, 11.0f, bBg);
                drawText(item.badge, Rect{bx, by, badgeW, badgeH}, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                         bFg, DWRITE_TEXT_ALIGNMENT_CENTER);

                const float barY = by + badgeH + 6.0f;
                const float pct = std::clamp(item.value / 100.0f, 0.0f, 1.0f);
                drawSquircleFilled(Rect{bx, barY, badgeW, 4.0f}, 2.0f, theme.sliderTrackBg);
                if (pct > 0.01f) {
                    drawSquircleFilled(Rect{bx, barY, badgeW * pct, 4.0f}, 2.0f, bFg);
                }

                const float tx = ib.right() + 10.0f;
                const float maxTextW = std::max(60.0f, bx - tx - 10.0f);
                drawText(item.title, Rect{tx, r.y + 7.0f, maxTextW, 20.0f},
                         12.5f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{tx, r.y + 27.0f, maxTextW, 18.0f},
                         10.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                break;
            }
            case LayoutItemKind::InboxMessageRow: {
                const Color bg = item.active
                                     ? theme.accentSolid.withAlpha(theme.mode == ThemeMode::Light ? 0.07f : 0.14f)
                                     : theme.tileOffBg;
                drawSquircleFilled(r, item.radius, bg);
                drawSquircleStroke(r, item.radius, item.active ? theme.accentBorder : theme.tileOffBorder,
                                   item.active ? 1.2f : 1.0f);
                if (item.active) {
                    if (auto* dotBrush = useSolidBrush(theme.accentSolid)) {
                        dc_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.x + 12.0f, r.y + r.h * 0.5f), 3.5f, 3.5f),
                                         dotBrush);
                    }
                }
                const Rect ib{r.x + 22.0f, r.y + (r.h - 38.0f) * 0.5f, 38.0f, 38.0f};
                drawSquircleFilled(ib, 11.0f, item.active ? theme.accentSoftBg : theme.cardElevatedBg);
                drawIcon(item.icon, ib.x + 10.0f, ib.y + 10.0f, 18.0f,
                         item.active ? theme.accentSolid : theme.inkSecondary);

                const float rightReserve = item.widgetId.empty() ? 86.0f : (item.active ? 160.0f : 120.0f);
                const float tx = ib.right() + 12.0f;
                const float maxTextW = std::max(100.0f, r.right() - rightReserve - tx);
                drawText(item.title, Rect{tx, r.y + 8.0f, maxTextW, 20.0f},
                         13.0f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{tx, r.y + 28.0f, maxTextW, 18.0f},
                         11.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                if (!item.valueText.empty()) {
                    drawText(item.valueText, Rect{tx, r.y + 46.0f, maxTextW, 16.0f},
                             10.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
                }
                if (!item.badge.empty()) {
                    const float bw = 56.0f;
                    const float bh = 22.0f;
                    const float bx = r.right() - (item.widgetId.empty() ? 14.0f : (item.active ? 92.0f : 52.0f)) - bw;
                    const float by = r.y + (r.h - bh) * 0.5f;
                    drawSquircleFilled(Rect{bx, by, bw, bh}, 11.0f,
                                       item.active ? theme.accentSoftBg : theme.cardElevatedBg);
                    drawText(item.badge, Rect{bx, by, bw, bh}, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             item.active ? theme.accentSolid : theme.inkSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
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
                    drawText(item.badge, Rect{px + 8.0f, py, pw - 16.0f, ph}, 11.0f,
                             DWRITE_FONT_WEIGHT_SEMI_BOLD, pFg, DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                const float tx = ib.right() + 16.0f;
                const float maxW = std::max(140.0f, r.right() - 24.0f - tx);
                drawText(item.title, Rect{tx, r.y + 20.0f, std::max(120.0f, r.right() - 200.0f - tx), 24.0f},
                         18.0f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{tx, r.y + 46.0f, maxW, 18.0f},
                         12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, theme.inkSecondary);
                drawText(item.valueText, Rect{tx, r.y + 66.0f, maxW, 18.0f},
                         11.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
                break;
            }
            case LayoutItemKind::UpdateStatusCard: {
                const Color bg = item.danger
                                     ? Color::fromHex(0xEF4444u, 0.08f)
                                     : (item.active
                                            ? theme.accentSolid.withAlpha(theme.mode == ThemeMode::Light ? 0.07f : 0.14f)
                                            : theme.tileOffBg);
                const Color border = item.danger ? Color::fromHex(0xEF4444u, 0.45f)
                                                 : (item.active ? theme.accentBorder : theme.tileOffBorder);
                drawSquircleFilled(r, item.radius, bg);
                drawSquircleStroke(r, item.radius, border, 1.0f);

                if (!item.badge.empty()) {
                    const float bw = 54.0f;
                    const float bh = 22.0f;
                    const float bx = r.right() - bw - 14.0f;
                    const float by = r.y + 12.0f;
                    drawSquircleFilled(Rect{bx, by, bw, bh}, 11.0f, theme.accentSoftBg);
                    drawText(item.badge, Rect{bx, by, bw, bh}, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             theme.accentSolid, DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                const float tx = r.x + 14.0f;
                const float maxTextW = std::max(100.0f, r.w - 86.0f);
                drawText(item.title, Rect{tx, r.y + 12.0f, maxTextW, 20.0f}, 13.5f, DWRITE_FONT_WEIGHT_BOLD,
                         item.danger ? Color::fromHex(0xDC2626u, 1.0f) : theme.inkPrimary);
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
                    drawText(item.badge, Rect{bx, by, bw, bh}, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             theme.accentSolid, DWRITE_TEXT_ALIGNMENT_CENTER);
                }

                const float tx = ib.right() + 12.0f;
                const float maxTextW = std::max(100.0f, r.right() - 20.0f - tx);
                drawText(item.title, Rect{tx, r.y + 20.0f, std::max(80.0f, maxTextW - 64.0f), 22.0f},
                         14.5f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{tx, r.y + 48.0f, maxTextW, 18.0f},
                         11.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                drawText(item.valueText, Rect{tx, r.y + 70.0f, maxTextW, 18.0f},
                         10.5f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkTertiary);
                break;
            }
            case LayoutItemKind::HotkeyRow: {
                const bool isRecording = (state.recordingHotkeyKey == item.widgetId);
                const Color bg = isRecording
                                     ? theme.accentSolid.withAlpha(theme.mode == ThemeMode::Light ? 0.10f : 0.18f)
                                     : (item.danger ? Color::fromHex(0xEF4444u, 0.08f)
                                                    : (hovered ? theme.navPillHoverBg : theme.tileOffBg));
                const Color stroke = isRecording
                                         ? theme.accentSolid
                                         : (item.danger ? Color::fromHex(0xEF4444u, 0.45f) : theme.tileOffBorder);
                drawSquircleFilled(r, item.radius, bg);
                drawSquircleStroke(r, item.radius, stroke, isRecording ? 1.6f : 1.0f);

                const Rect ib{r.x + 12.0f, r.y + (r.h - 36.0f) * 0.5f, 36.0f, 36.0f};
                drawSquircleFilled(ib, 10.0f, isRecording ? theme.accentSolid : theme.accentSoftBg);
                drawIcon(item.icon, ib.x + 9.0f, ib.y + 9.0f, 18.0f,
                         isRecording ? theme.inkOnAccent : theme.accentSolid);

                const bool hasClear = (item.valueText != "尚未设置" && item.valueText != "Not set" && !isRecording);
                const float clearReserve = hasClear ? 44.0f : 12.0f;
                const float statusW = 54.0f;
                const float statusH = 22.0f;
                const float statusX = r.right() - clearReserve - statusW - 8.0f;
                const float statusY = r.y + (r.h - statusH) * 0.5f;

                const float capW = 122.0f;
                const float capH = 28.0f;
                const float capX = statusX - capW - 10.0f;
                const float capY = r.y + (r.h - capH) * 0.5f;

                drawSquircleFilled(Rect{capX, capY, capW, capH}, 9.0f,
                                   isRecording ? theme.accentSoftBg : theme.cardElevatedBg);
                drawSquircleStroke(Rect{capX, capY, capW, capH}, 9.0f,
                                   isRecording ? theme.accentSolid : theme.cardBorder, 1.0f);
                drawText(item.valueText, Rect{capX, capY, capW, capH}, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                         isRecording ? theme.accentSolid : theme.inkPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);

                const Color bBg = item.danger ? Color::fromHex(0xEF4444u, 0.14f)
                                              : (isRecording ? theme.accentSoftBg
                                                             : (item.active ? theme.successSoftBg : theme.cardElevatedBg));
                const Color bFg = item.danger ? Color::fromHex(0xDC2626u, 1.0f)
                                              : (isRecording ? theme.accentSolid
                                                             : (item.active ? theme.success : theme.inkTertiary));
                drawSquircleFilled(Rect{statusX, statusY, statusW, statusH}, 11.0f, bBg);
                drawText(item.badge, Rect{statusX, statusY, statusW, statusH}, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                         bFg, DWRITE_TEXT_ALIGNMENT_CENTER);

                const float tx = ib.right() + 12.0f;
                const float maxTextW = std::max(80.0f, capX - tx - 12.0f);
                drawText(item.title, Rect{tx, r.y + 10.0f, maxTextW, 20.0f},
                         13.0f, DWRITE_FONT_WEIGHT_BOLD, theme.inkPrimary);
                drawText(item.subtitle, Rect{tx, r.y + 31.0f, maxTextW, 18.0f},
                         11.0f, DWRITE_FONT_WEIGHT_REGULAR, theme.inkSecondary);
                break;
            }
            case LayoutItemKind::TextInput: {
                const Color bg = theme.highContrast
                                     ? theme.cardBg
                                     : (focused ? theme.cardElevatedBg
                                                : (hovered ? theme.tileOffHoverBg : theme.tileOffBg));
                const Color border = focused
                                         ? theme.accentSolid
                                         : (theme.highContrast ? theme.borderStrong : theme.tileOffBorder);
                drawSquircleFilled(r, item.radius, bg);
                drawSquircleStroke(r, item.radius, border,
                                   focused ? 1.8f : (theme.highContrast ? 1.5f : 1.0f));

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
                    for (std::size_t k = 0; k < cpCount; ++k) displayText += "\xE2\x80\xA2";
                } else {
                    displayText = item.title;
                }

                const float scaledFontSize = 12.5f * std::clamp(currentTextScale_, 1.0f, 2.0f);
                if (focused && item.textSelected && !isEmpty) {
                    drawSquircleFilled(Rect{textX, r.y + 6.0f, textW, std::max(12.0f, r.h - 12.0f)},
                                       4.0f, theme.accentSoftBg);
                }
                const Color textColor = isEmpty ? (theme.highContrast ? theme.inkSecondary : theme.inkTertiary)
                                                : theme.inkPrimary;
                drawText(displayText, Rect{textX, r.y, textW, r.h}, 12.5f,
                         DWRITE_FONT_WEIGHT_REGULAR, textColor, DWRITE_TEXT_ALIGNMENT_LEADING);

                if (focused && dwrite_) {
                    float caretOffset = 0.0f;
                    const std::size_t prefixBytes = std::min(item.cursorByte, item.title.size());
                    if (prefixBytes > 0) {
                        std::string prefixDisplay;
                        if (item.password) {
                            const std::size_t cpCount =
                                utf8CodePointCount(std::string_view(item.title).substr(0, prefixBytes));
                            prefixDisplay.reserve(cpCount * 3);
                            for (std::size_t k = 0; k < cpCount; ++k) prefixDisplay += "\xE2\x80\xA2";
                        } else {
                            prefixDisplay = item.title.substr(0, prefixBytes);
                        }
                        if (auto* fmt = cachedTextFormat(scaledFontSize, DWRITE_FONT_WEIGHT_REGULAR,
                                                         DWRITE_TEXT_ALIGNMENT_LEADING)) {
                            const std::wstring wPrefix = utf8ToWide(prefixDisplay);
                            ComPtr<IDWriteTextLayout> layout;
                            if (SUCCEEDED(dwrite_->CreateTextLayout(wPrefix.c_str(),
                                                                    static_cast<UINT32>(wPrefix.size()),
                                                                    fmt, 4096.0f, r.h, &layout)) &&
                                layout) {
                                DWRITE_TEXT_METRICS metrics{};
                                if (SUCCEEDED(layout->GetMetrics(&metrics))) {
                                    caretOffset = metrics.widthIncludingTrailingWhitespace;
                                }
                            }
                        }
                    }
                    const float caretX = std::clamp(textX + caretOffset, textX, textX + textW - 2.0f);
                    if (auto* caretBrush = useSolidBrush(theme.accentSolid)) {
                        dc_->FillRoundedRectangle(
                            D2D1::RoundedRect(
                                D2D1::RectF(caretX, r.y + 7.0f, caretX + 1.6f, r.bottom() - 7.0f),
                                0.8f, 0.8f),
                            caretBrush);
                    }
                }
                break;
            }
        }

        if (focused && item.interactive) {
            drawFocusRing(r, item.radius, theme);
        }
    };

    for (const auto& item : tree.items) {
        if (!item.scrollable) renderItem(item);
    }

    dc_->PushAxisAlignedClip(toD2DRect(tree.contentViewportRect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (const auto& item : tree.items) {
        if (item.scrollable) renderItem(item);
    }
    dc_->PopAxisAlignedClip();

    const HRESULT endHr = dc_->EndDraw();
    const HRESULT presentHr = swapChain_->Present(1, 0);
    if (endHr == D2DERR_RECREATE_TARGET || presentHr == DXGI_ERROR_DEVICE_REMOVED ||
        presentHr == DXGI_ERROR_DEVICE_RESET) {
        if (hwnd_) {
            initialize(hwnd_, width_, height_, dpi_);
        } else {
            releaseDeviceResources();
        }
    }
}

} // namespace dotisle::cc

#endif // _WIN32
