#include "d2d_renderer.h"
#include "squircle.h"
#include <algorithm>
#include <cmath>

namespace dotisle::center {

namespace {

D2D1_COLOR_F toD2D(const Color& c) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

D2D1_RECT_F toD2D(const yoga::Rect& r) noexcept {
    return D2D1::RectF(r.x, r.y, r.x + r.width, r.y + r.height);
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

} // namespace

bool D2DRenderer::initialize(HWND hwnd, UINT widthPx, UINT heightPx, float dpi) {
    hwnd_ = hwnd;
    widthPx_ = std::max(1u, widthPx);
    heightPx_ = std::max(1u, heightPx);
    dpi_ = std::max(96.f, dpi);

    if (!d2dFactory_) {
        D2D1_FACTORY_OPTIONS opts{};
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts, &d2dFactory_))) {
            return false;
        }
    }
    if (!dwrite_) {
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dwrite_.ReleaseAndGetAddressOf())))) {
            return false;
        }
    }
    return createDeviceResources();
}

bool D2DRenderer::createDeviceResources() {
    discardDeviceResources();

    auto createD3D = [&](D3D_DRIVER_TYPE driver) {
        return D3D11CreateDevice(
            nullptr,
            driver,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,
            0,
            D3D11_SDK_VERSION,
            &d3dDevice_,
            nullptr,
            nullptr);
    };
    if (FAILED(createD3D(D3D_DRIVER_TYPE_HARDWARE))) {
        if (FAILED(createD3D(D3D_DRIVER_TYPE_WARP))) return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3dDevice_.As(&dxgiDevice))) return false;
    if (FAILED(d2dFactory_->CreateDevice(dxgiDevice.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;
    if (FAILED(dc_->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush_))) return false;

    if (FAILED(DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&dcompDevice_)))) return false;
    if (FAILED(dcompDevice_->CreateTargetForHwnd(hwnd_, TRUE, &dcompTarget_))) return false;
    if (FAILED(dcompDevice_->CreateVisual(&dcompVisual_))) return false;

    if (!createSwapChainTarget(widthPx_, heightPx_)) return false;

    if (FAILED(dcompVisual_->SetContent(swapChain_.Get()))) return false;
    if (FAILED(dcompTarget_->SetRoot(dcompVisual_.Get()))) return false;
    if (FAILED(dcompDevice_->Commit())) return false;

    dc_->SetDpi(dpi_, dpi_);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

bool D2DRenderer::createSwapChainTarget(UINT widthPx, UINT heightPx) {
    targetBitmap_.Reset();
    if (dc_) dc_->SetTarget(nullptr);

    if (!swapChain_) {
        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
        if (FAILED(d3dDevice_.As(&dxgiDevice))) return false;
        if (FAILED(dxgiDevice->GetAdapter(&adapter))) return false;
        if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = std::max(1u, widthPx);
        desc.Height = std::max(1u, heightPx);
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        if (FAILED(factory->CreateSwapChainForComposition(dxgiDevice.Get(), &desc, nullptr, &swapChain_))) {
            return false;
        }
    } else {
        if (FAILED(swapChain_->ResizeBuffers(0, std::max(1u, widthPx), std::max(1u, heightPx), DXGI_FORMAT_UNKNOWN, 0))) {
            return false;
        }
    }

    Microsoft::WRL::ComPtr<IDXGISurface> backBuffer;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) return false;

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi_,
        dpi_);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(backBuffer.Get(), &props, &targetBitmap_))) return false;
    dc_->SetTarget(targetBitmap_.Get());
    return true;
}

bool D2DRenderer::resize(UINT widthPx, UINT heightPx, float dpi) {
    widthPx_ = std::max(1u, widthPx);
    heightPx_ = std::max(1u, heightPx);
    dpi_ = std::max(96.f, dpi);
    if (!dc_) return createDeviceResources();
    if (!createSwapChainTarget(widthPx_, heightPx_)) return createDeviceResources();
    dc_->SetDpi(dpi_, dpi_);
    return true;
}

void D2DRenderer::discardDeviceResources() {
    targetBitmap_.Reset();
    brush_.Reset();
    dcompVisual_.Reset();
    dcompTarget_.Reset();
    dcompDevice_.Reset();
    swapChain_.Reset();
    dc_.Reset();
    d2dDevice_.Reset();
    d3dDevice_.Reset();
}

IDWriteTextFormat* D2DRenderer::textFormat(float sizeDip, bool semibold, DWRITE_TEXT_ALIGNMENT align) {
    const uint64_t key = (static_cast<uint64_t>(std::lround(sizeDip * 10.f)) << 8)
        | (semibold ? 0x10ull : 0ull)
        | static_cast<uint64_t>(align);
    if (auto it = formatCache_.find(key); it != formatCache_.end()) {
        return it->second.Get();
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    const DWRITE_FONT_WEIGHT weight = semibold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_REGULAR;
    // Segoe UI Variable Text gracefully falls back to Microsoft YaHei UI for CJK via DirectWrite system fallback.
    if (FAILED(dwrite_->CreateTextFormat(
            L"Segoe UI Variable Text",
            nullptr,
            weight,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            sizeDip,
            L"zh-CN",
            &fmt))) {
        if (FAILED(dwrite_->CreateTextFormat(
                L"Microsoft YaHei UI",
                nullptr,
                weight,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                sizeDip,
                L"zh-CN",
                &fmt))) {
            return nullptr;
        }
    }
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsis))) {
        fmt->SetTrimming(&trim, ellipsis.Get());
    }
    IDWriteTextFormat* raw = fmt.Get();
    formatCache_.emplace(key, std::move(fmt));
    return raw;
}

void D2DRenderer::fillSquircle(const yoga::Rect& r, float radius, const Color& color) {
    if (r.width <= 0.f || r.height <= 0.f || color.a <= 0.001f) return;
    brush_->SetColor(toD2D(color));
    auto geo = island::createSquirclePath(d2dFactory_.Get(), toD2D(r), radius);
    if (geo) {
        dc_->FillGeometry(geo.Get(), brush_.Get());
    } else {
        dc_->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush_.Get());
    }
}

void D2DRenderer::strokeSquircle(const yoga::Rect& r, float radius, const Color& color, float strokeWidth) {
    if (r.width <= 0.f || r.height <= 0.f || color.a <= 0.001f) return;
    brush_->SetColor(toD2D(color));
    const yoga::Rect inset{r.x + 0.5f, r.y + 0.5f, std::max(0.f, r.width - 1.f), std::max(0.f, r.height - 1.f)};
    auto geo = island::createSquirclePath(d2dFactory_.Get(), toD2D(inset), radius);
    if (geo) {
        dc_->DrawGeometry(geo.Get(), brush_.Get(), strokeWidth);
    } else {
        dc_->DrawRoundedRectangle(D2D1::RoundedRect(toD2D(inset), radius, radius), brush_.Get(), strokeWidth);
    }
}

void D2DRenderer::drawSoftShadow(const yoga::Rect& r, float radius, const Color& shadowColor) {
    // Layered soft elevation halo (zero per-frame blur graph allocation)
    for (int i = 3; i >= 1; --i) {
        const float expand = static_cast<float>(i) * 2.2f;
        const float offsetY = static_cast<float>(i) * 1.6f;
        const yoga::Rect halo{r.x - expand * 0.5f, r.y + offsetY, r.width + expand, r.height + expand * 0.6f};
        fillSquircle(halo, radius + expand * 0.35f, shadowColor.withAlpha(shadowColor.a * (0.45f / static_cast<float>(i))));
    }
}

void D2DRenderer::drawText(
    std::string_view utf8,
    const yoga::Rect& rect,
    float sizeDip,
    bool semibold,
    const Color& color,
    DWRITE_TEXT_ALIGNMENT align) {
    if (utf8.empty()) return;
    auto* fmt = textFormat(sizeDip, semibold, align);
    if (!fmt) return;
    const std::wstring wide = utf8ToWide(utf8);
    brush_->SetColor(toD2D(color));
    dc_->DrawTextW(wide.c_str(), static_cast<UINT32>(wide.size()), fmt, toD2D(rect), brush_.Get());
}

void D2DRenderer::drawWidget(const Widget& w, const UiTree& tree, const Theme& theme) {
    const auto animIt = tree.anims.find(w.id);
    const ControlAnimState anim = (animIt != tree.anims.end()) ? animIt->second : ControlAnimState{};
    const bool isFocused = (!w.id.empty() && tree.focusedId == w.id);

    switch (w.kind) {
    case WidgetKind::Sidebar: {
        brush_->SetColor(toD2D(theme.colors.sidebarSurface));
        dc_->FillRectangle(toD2D(w.bounds), brush_.Get());
        brush_->SetColor(toD2D(theme.colors.sidebarBorder));
        dc_->DrawLine(
            D2D1::Point2F(w.bounds.right() - 0.5f, w.bounds.y),
            D2D1::Point2F(w.bounds.right() - 0.5f, w.bounds.bottom()),
            brush_.Get(),
            1.f);
        for (const auto& child : w.children) drawWidget(*child, tree, theme);
        break;
    }

    case WidgetKind::ScrollViewport: {
        dc_->PushAxisAlignedClip(toD2D(w.bounds), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        for (const auto& child : w.children) drawWidget(*child, tree, theme);
        // Subtle ColorOS scrollbar thumb when content overflows
        if (tree.maxScrollY > 1.f && w.contentHeight > 1.f) {
            const float trackH = std::max(24.f, w.bounds.height - 16.f);
            const float thumbH = std::clamp((w.bounds.height / w.contentHeight) * trackH, 32.f, trackH);
            const float ratio = tree.scrollY / tree.maxScrollY;
            const float thumbY = w.bounds.y + 8.f + (trackH - thumbH) * ratio;
            const yoga::Rect thumbRect{w.bounds.right() - 9.f, thumbY, 4.f, thumbH};
            fillSquircle(thumbRect, 2.f, theme.colors.scrollbarThumb);
        }
        dc_->PopAxisAlignedClip();
        break;
    }

    case WidgetKind::NavItem: {
        Color bg = Color{0.f, 0.f, 0.f, 0.f};
        if (w.active) {
            bg = theme.colors.accentSoft;
        } else if (anim.hover > 0.01f) {
            bg = theme.colors.subtleSurface.withAlpha(0.7f * anim.hover);
        }
        if (bg.a > 0.001f) {
            fillSquircle(w.bounds, theme.radii.navPill, bg);
        }
        if (w.active) {
            strokeSquircle(w.bounds, theme.radii.navPill, theme.colors.accentSoftBorder, 1.f);
        }
        if (isFocused) {
            strokeSquircle(w.bounds, theme.radii.navPill, theme.colors.focusRing, 1.5f);
        }
        const Color ink = w.active ? theme.colors.accent : theme.colors.textPrimary;
        drawText(w.iconGlyph, yoga::Rect{w.bounds.x + 12.f, w.bounds.y, 20.f, w.bounds.height}, 14.f, false, ink, DWRITE_TEXT_ALIGNMENT_CENTER);
        drawText(w.title, yoga::Rect{w.bounds.x + 38.f, w.bounds.y, w.bounds.width - 74.f, w.bounds.height}, 14.f, w.active, ink);
        if (!w.badgeText.empty()) {
            const yoga::Rect badgeRect{w.bounds.right() - 34.f, w.bounds.y + 11.f, 26.f, 20.f};
            fillSquircle(badgeRect, 10.f, theme.colors.subtleSurface);
            drawText(w.badgeText, badgeRect, 10.5f, true, theme.colors.textTertiary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        break;
    }

    case WidgetKind::SectionHeader: {
        drawText(w.title, yoga::Rect{w.bounds.x + 4.f, w.bounds.y, w.bounds.width - 8.f, 22.f}, theme.typography.sectionTitle, true, theme.colors.textSecondary);
        if (!w.subtitle.empty()) {
            drawText(w.subtitle, yoga::Rect{w.bounds.x + 4.f, w.bounds.y + 22.f, w.bounds.width - 8.f, 18.f}, theme.typography.caption, false, theme.colors.textTertiary);
        }
        break;
    }

    case WidgetKind::Card:
    case WidgetKind::HeroCard: {
        const float rad = (w.kind == WidgetKind::HeroCard) ? theme.radii.heroCard : theme.radii.card;
        drawSoftShadow(w.bounds, rad, theme.colors.cardShadow);
        fillSquircle(w.bounds, rad, theme.colors.cardSurface);
        strokeSquircle(w.bounds, rad, (w.kind == WidgetKind::HeroCard) ? theme.colors.accentSoftBorder : theme.colors.cardBorder, 1.f);
        for (const auto& child : w.children) drawWidget(*child, tree, theme);
        break;
    }

    case WidgetKind::MetricCard: {
        drawSoftShadow(w.bounds, theme.radii.card, theme.colors.cardShadow);
        fillSquircle(w.bounds, theme.radii.card, theme.colors.cardSurface);
        strokeSquircle(w.bounds, theme.radii.card, theme.colors.cardBorder, 1.f);
        drawText(w.title, yoga::Rect{w.bounds.x + 16.f, w.bounds.y + 12.f, w.bounds.width - 32.f, 18.f}, 12.f, false, theme.colors.textTertiary);
        drawText(w.valueText, yoga::Rect{w.bounds.x + 16.f, w.bounds.y + 34.f, w.bounds.width - 32.f, 26.f}, 18.f, true, theme.colors.textPrimary);
        drawText(w.subtitle, yoga::Rect{w.bounds.x + 16.f, w.bounds.y + 64.f, w.bounds.width - 32.f, 18.f}, 11.5f, false, theme.colors.textSecondary);
        break;
    }

    case WidgetKind::Button: {
        Color bg = theme.colors.subtleSurface;
        Color fg = theme.colors.textPrimary;
        if (w.buttonVariant == ButtonVariant::Primary) {
            bg = Color::lerp(theme.colors.accent, theme.colors.accentHover, anim.hover);
            bg = Color::lerp(bg, theme.colors.accentPressed, anim.press);
            fg = theme.colors.textOnAccent;
        } else if (w.buttonVariant == ButtonVariant::Secondary) {
            bg = Color::lerp(theme.colors.subtleSurface, theme.colors.subtleHoverSurface, std::max(anim.hover, anim.press));
        } else {
            bg = theme.colors.subtleSurface.withAlpha(0.65f * std::max(anim.hover, anim.press));
            fg = theme.colors.accent;
        }
        const float rad = w.bounds.height * 0.5f;
        fillSquircle(w.bounds, rad, bg);
        if (w.buttonVariant != ButtonVariant::Primary) {
            strokeSquircle(w.bounds, rad, theme.colors.cardBorder, 1.f);
        }
        if (isFocused) {
            strokeSquircle(w.bounds, rad, theme.colors.focusRing, 1.8f);
        }
        drawText(w.title, w.bounds, 13.5f, true, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
        break;
    }

    case WidgetKind::SwitchRow: {
        if (anim.hover > 0.01f) {
            fillSquircle(w.bounds, 12.f, theme.colors.subtleSurface.withAlpha(0.45f * anim.hover));
        }
        if (isFocused) {
            strokeSquircle(w.bounds, 12.f, theme.colors.focusRing, 1.5f);
        }
        const float textW = std::max(40.f, w.bounds.width - 72.f);
        if (w.subtitle.empty()) {
            drawText(w.title, yoga::Rect{w.bounds.x + 6.f, w.bounds.y, textW, w.bounds.height}, 14.f, true, theme.colors.textPrimary);
        } else {
            drawText(w.title, yoga::Rect{w.bounds.x + 6.f, w.bounds.y + 8.f, textW, 22.f}, 14.f, true, theme.colors.textPrimary);
            drawText(w.subtitle, yoga::Rect{w.bounds.x + 6.f, w.bounds.y + 32.f, textW, 20.f}, 12.f, false, theme.colors.textSecondary);
        }
        // ColorOS 17 pill toggle switch (46 x 26)
        const float swW = 46.f, swH = 26.f;
        const yoga::Rect track{w.bounds.right() - swW - 6.f, w.bounds.y + (w.bounds.height - swH) * 0.5f, swW, swH};
        const float t = anim.initialized ? anim.togglePos : (w.checked ? 1.f : 0.f);
        const Color trackColor = Color::lerp(
            Color::lerp(theme.colors.switchTrackOff, theme.colors.switchTrackOffHover, anim.hover),
            theme.colors.accent,
            t);
        fillSquircle(track, swH * 0.5f, trackColor);
        const float knobD = 20.f;
        const float knobX = track.x + 3.f + (swW - knobD - 6.f) * t;
        const float knobY = track.y + 3.f;
        fillSquircle(yoga::Rect{knobX, knobY, knobD, knobD}, knobD * 0.5f, theme.colors.switchThumb);
        break;
    }

    case WidgetKind::SegmentedControl: {
        float trackY = w.bounds.y;
        if (!w.title.empty()) {
            drawText(w.title, yoga::Rect{w.bounds.x + 4.f, w.bounds.y + 2.f, w.bounds.width - 8.f, 22.f}, 14.f, true, theme.colors.textPrimary);
            trackY = w.bounds.y + 30.f;
        }
        const yoga::Rect track{w.bounds.x, trackY, w.bounds.width, 38.f};
        fillSquircle(track, theme.radii.segmentedTrack, theme.colors.subtleSurface);
        if (isFocused) {
            strokeSquircle(track, theme.radii.segmentedTrack, theme.colors.focusRing, 1.5f);
        }
        if (!w.options.empty()) {
            const float countF = static_cast<float>(w.options.size());
            const float segW = (track.width - 6.f) / countF;
            const float pos = anim.initialized ? anim.segmentPos : static_cast<float>(w.selectedIndex);
            const yoga::Rect thumb{track.x + 3.f + pos * segW, track.y + 3.f, segW, track.height - 6.f};
            fillSquircle(thumb, theme.radii.segmentedThumb, theme.colors.segmentedThumb);
            strokeSquircle(thumb, theme.radii.segmentedThumb, theme.colors.cardBorder, 1.f);
            for (size_t i = 0; i < w.options.size(); ++i) {
                const yoga::Rect cell{track.x + 3.f + static_cast<float>(i) * segW, track.y, segW, track.height};
                const bool sel = (static_cast<int>(i) == w.selectedIndex);
                drawText(w.options[i], cell, 13.f, sel, sel ? theme.colors.accent : theme.colors.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }
        break;
    }

    case WidgetKind::SliderRow: {
        if (isFocused) {
            strokeSquircle(w.bounds, 12.f, theme.colors.focusRing, 1.5f);
        }
        drawText(w.title, yoga::Rect{w.bounds.x + 4.f, w.bounds.y + 6.f, w.bounds.width - 96.f, 22.f}, 14.f, true, theme.colors.textPrimary);
        drawText(w.valueText, yoga::Rect{w.bounds.right() - 92.f, w.bounds.y + 6.f, 88.f, 22.f}, 13.f, true, theme.colors.accent, DWRITE_TEXT_ALIGNMENT_TRAILING);
        const float trackY = w.bounds.y + 40.f;
        const yoga::Rect track{w.bounds.x + 4.f, trackY, std::max(1.f, w.bounds.width - 8.f), 6.f};
        fillSquircle(track, 3.f, theme.colors.subtleSurface);
        const double span = w.sliderMax - w.sliderMin;
        const float ratio = span > 0.0 ? static_cast<float>(std::clamp((w.sliderValue - w.sliderMin) / span, 0.0, 1.0)) : 0.f;
        const yoga::Rect filled{track.x, track.y, std::max(6.f, track.width * ratio), track.height};
        fillSquircle(filled, 3.f, theme.colors.sliderFill);
        const float knobD = 18.f;
        const float knobX = track.x + track.width * ratio - knobD * 0.5f;
        const yoga::Rect knob{knobX, track.y + 3.f - knobD * 0.5f, knobD, knobD};
        fillSquircle(knob, knobD * 0.5f, theme.colors.switchThumb);
        strokeSquircle(knob, knobD * 0.5f, theme.colors.sliderKnobBorder, 1.5f);
        break;
    }

    case WidgetKind::StatusChip: {
        Color bg = theme.colors.subtleSurface;
        Color fg = theme.colors.textSecondary;
        switch (w.chipTone) {
        case ChipTone::Accent: bg = theme.colors.accentSoft; fg = theme.colors.accent; break;
        case ChipTone::Success: bg = theme.colors.successSoft; fg = theme.colors.success; break;
        case ChipTone::Warning: bg = theme.colors.warningSoft; fg = theme.colors.warning; break;
        case ChipTone::Danger: bg = theme.colors.dangerSoft; fg = theme.colors.danger; break;
        case ChipTone::Neutral:
        default: break;
        }
        fillSquircle(w.bounds, w.bounds.height * 0.5f, bg);
        fillSquircle(yoga::Rect{w.bounds.x + 10.f, w.bounds.y + (w.bounds.height - 6.f) * 0.5f, 6.f, 6.f}, 3.f, fg);
        drawText(w.title, yoga::Rect{w.bounds.x + 21.f, w.bounds.y, w.bounds.width - 28.f, w.bounds.height}, theme.typography.badge, true, fg);
        break;
    }

    case WidgetKind::TextBlock: {
        const Color col = w.fontSemibold ? theme.colors.textPrimary : theme.colors.textSecondary;
        drawText(w.title, w.bounds, w.fontSize, w.fontSemibold, col);
        break;
    }

    case WidgetKind::Divider: {
        brush_->SetColor(toD2D(theme.colors.divider));
        dc_->DrawLine(
            D2D1::Point2F(w.bounds.x + 4.f, w.bounds.y + 0.5f),
            D2D1::Point2F(w.bounds.right() - 4.f, w.bounds.y + 0.5f),
            brush_.Get(),
            1.f);
        break;
    }

    case WidgetKind::Container:
    default:
        for (const auto& child : w.children) drawWidget(*child, tree, theme);
        break;
    }
}

bool D2DRenderer::render(const UiTree& tree, const Theme& theme) {
    if (!dc_ || !swapChain_) {
        if (!createDeviceResources()) return false;
    }

    dc_->BeginDraw();
    dc_->Clear(toD2D(theme.colors.windowBackdrop));

    if (tree.root) {
        drawWidget(*tree.root, tree, theme);
    }

    const HRESULT hr = dc_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discardDeviceResources();
        return false;
    }
    if (FAILED(hr)) return false;

    const HRESULT presentHr = swapChain_->Present(1, 0);
    if (presentHr == DXGI_ERROR_DEVICE_REMOVED || presentHr == DXGI_ERROR_DEVICE_RESET) {
        discardDeviceResources();
        return false;
    }
    return SUCCEEDED(presentHr);
}

} // namespace dotisle::center
