#include "startup_signature_win32.h"

#ifdef _WIN32

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>

namespace island::startup {
namespace {

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

constexpr wchar_t kOverlayClassName[] = L"DotIsle.Core.StartupSignature";

D2D1_COLOR_F toD2DColor(const ColorRgba& c, float alphaScale = 1.0f) noexcept {
    return D2D1::ColorF(c.r, c.g, c.b, std::clamp(c.a * alphaScale, 0.0f, 1.0f));
}

bool querySystemDarkTheme() noexcept {
    DWORD light = 1;
    DWORD size = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) == ERROR_SUCCESS) {
        return light == 0;
    }
    return true;
}

std::string readSettingsJsonFile(const std::wstring& dataDir) {
    if (dataDir.empty()) return {};
    std::error_code ec;
    const fs::path path = fs::path(dataDir) / L"settings.json";
    if (!fs::is_regular_file(path, ec) || ec) return {};
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in), {});
}

std::wstring glyphToUtf16(char32_t cp) {
    std::wstring out;
    if (cp <= 0xFFFFu) {
        out.push_back(static_cast<wchar_t>(cp));
    } else {
        const char32_t v = cp - 0x10000u;
        out.push_back(static_cast<wchar_t>(0xD800u + (v >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00u + (v & 0x3FFu)));
    }
    return out;
}

ComPtr<IDWriteTextFormat> createMonospaceFormat(IDWriteFactory* factory, float fontSizeDip) {
    if (!factory) return nullptr;
    ComPtr<IDWriteFontCollection> sysFonts;
    factory->GetSystemFontCollection(&sysFonts, FALSE);

    static constexpr std::array<const wchar_t*, 3> kFontChain = {
        L"JetBrains Mono",
        L"Cascadia Mono",
        L"Consolas",
    };

    const wchar_t* chosen = L"Consolas";
    if (sysFonts) {
        for (const wchar_t* family : kFontChain) {
            UINT32 idx = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(sysFonts->FindFamilyName(family, &idx, &exists)) && exists) {
                chosen = family;
                break;
            }
        }
    }

    ComPtr<IDWriteTextFormat> format;
    if (FAILED(factory->CreateTextFormat(chosen, nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, fontSizeDip, L"en-us", &format))) {
        return nullptr;
    }
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    return format;
}

} // namespace

StartupSignatureOverlay::~StartupSignatureOverlay() {
    destroy();
}

bool StartupSignatureOverlay::tryStart(const std::wstring& dataDir, const LaunchContext& launch,
                                       bool appMotionAllowedHint) {
    if (controller_.triggeredOnce()) return false;

    const std::string rawJson = readSettingsJsonFile(dataDir);
    config_ = parseStartupConfigJson(rawJson);
    if (!appMotionAllowedHint) {
        config_.animationEnabled = false;
    }

    if (!controller_.shouldTrigger(launch, config_)) {
        return false;
    }

    const bool systemDark = querySystemDarkTheme();
    palette_ = resolvePalette(config_.themeMode, config_.accentPreset, systemDark);

    if (!createOverlayWindow() || !initDeviceAndTargets()) {
        destroy();
        return false;
    }

    const uint64_t nowMs = GetTickCount64();
    if (!controller_.start(nowMs, launch, config_)) {
        destroy();
        return false;
    }

    const TimelineState initial = controller_.tick(nowMs);
    if (!renderFrame(initial)) {
        destroy();
        return false;
    }

    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

bool StartupSignatureOverlay::tickAndRender() {
    if (!controller_.active()) {
        if (controller_.shouldDestroy()) destroy();
        return false;
    }

    if ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0) {
        skip();
        return false;
    }

    const TimelineState timeline = controller_.tick(GetTickCount64());
    if (controller_.shouldDestroy()) {
        destroy();
        return false;
    }

    if (!renderFrame(timeline)) {
        destroy();
        return false;
    }

    return controller_.active();
}

void StartupSignatureOverlay::skip() {
    controller_.skip();
    destroy();
}

void StartupSignatureOverlay::destroy() {
    releaseGpuResources();
    cells_.clear();
    cells_.shrink_to_fit();

    if (HWND h = std::exchange(hwnd_, nullptr); h && IsWindow(h)) {
        ShowWindow(h, SW_HIDE);
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        DestroyWindow(h);
        UnregisterClassW(kOverlayClassName, GetModuleHandleW(nullptr));
    }

    if (controller_.state() != LifecycleState::Idle) {
        controller_.markDestroyed();
    }
}

void StartupSignatureOverlay::releaseGpuResources() {
    for (auto& geo : wordmarkGeos_) {
        geo.Reset();
    }
    bgGlyphAtlas_.Reset();
    logoGlyphAtlas_.Reset();
    scrambleGlyphAtlas_.Reset();
    pillClipGeo_.Reset();
    surfaceBrush_.Reset();
    logoBrush_.Reset();
    targetBitmap_.Reset();
    if (dc_) {
        dc_->SetTarget(nullptr);
    }
    dc_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dwriteFactory_.Reset();
    if (dcompVisual_) {
        dcompVisual_->SetContent(nullptr);
    }
    dcompVisual_.Reset();
    dcompTarget_.Reset();
    dcompDevice_.Reset();
    swapChain_.Reset();
    dxgiDevice_.Reset();
    d3dDevice_.Reset();
}

LRESULT CALLBACK StartupSignatureOverlay::wndProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<StartupSignatureOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        switch (message) {
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE || wp == VK_SPACE || wp == VK_RETURN) {
                self->skip();
                return 0;
            }
            break;
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_DPICHANGED: {
            const UINT newDpi = HIWORD(wp);
            const UINT effectiveDpi = newDpi >= 96u ? newDpi : 96u;
            HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (mon && GetMonitorInfoW(mon, &mi)) {
                const MonitorBoundsPx work{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
                const OverlayRectPx rect = computeCompactOverlayRect(work, effectiveDpi);
                SetWindowPos(hwnd, HWND_TOPMOST, rect.left, rect.top, rect.width, rect.height,
                             SWP_NOACTIVATE | SWP_NOOWNERZORDER);
                if (self->dc_ && !self->rebuildSizeDependentResources(static_cast<UINT>(rect.width),
                                                                      static_cast<UINT>(rect.height), effectiveDpi)) {
                    self->destroy();
                }
            }
            return 0;
        }
        case WM_SIZE: {
            const UINT newW = LOWORD(lp);
            const UINT newH = HIWORD(lp);
            if (newW > 0 && newH > 0 && (newW != self->pxWidth_ || newH != self->pxHeight_) && self->dc_) {
                const UINT newDpi = GetDpiForWindow(hwnd);
                if (!self->rebuildSizeDependentResources(newW, newH, newDpi > 0 ? newDpi : 96u)) {
                    self->destroy();
                }
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            self->hwnd_ = nullptr;
            if (self->controller_.state() != LifecycleState::Idle) {
                self->controller_.markDestroyed();
            }
            return 0;
        default:
            break;
        }
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

bool StartupSignatureOverlay::createOverlayWindow() {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = wndProc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kOverlayClassName;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    const POINT origin{0, 0};
    HMONITOR primary = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT workRect{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (primary && GetMonitorInfoW(primary, &mi)) {
        workRect = mi.rcWork;
    }

    const MonitorBoundsPx workArea{workRect.left, workRect.top, workRect.right, workRect.bottom};
    OverlayRectPx overlayRect = computeCompactOverlayRect(workArea, 96u);

    constexpr DWORD kExStyle =
        WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT;
    hwnd_ = CreateWindowExW(kExStyle, kOverlayClassName, L"点屿 · DotIsle", WS_POPUP, overlayRect.left, overlayRect.top,
                            overlayRect.width, overlayRect.height, nullptr, nullptr, instance, nullptr);
    if (!hwnd_) return false;

    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) dpi_ = 96;

    if (dpi_ != 96u) {
        overlayRect = computeCompactOverlayRect(workArea, dpi_);
        SetWindowPos(hwnd_, HWND_TOPMOST, overlayRect.left, overlayRect.top, overlayRect.width, overlayRect.height,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }

    pxWidth_ = static_cast<UINT>(std::max(1, overlayRect.width));
    pxHeight_ = static_cast<UINT>(std::max(1, overlayRect.height));
    return true;
}

bool StartupSignatureOverlay::initDeviceAndTargets() {
    auto createD3D = [&](D3D_DRIVER_TYPE driver) -> HRESULT {
        return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, d3dDevice_.ReleaseAndGetAddressOf(), nullptr, nullptr);
    };
    if (FAILED(createD3D(D3D_DRIVER_TYPE_HARDWARE)) && FAILED(createD3D(D3D_DRIVER_TYPE_WARP))) {
        return false;
    }

    if (FAILED(d3dDevice_.As(&dxgiDevice_))) return false;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr,
                                 reinterpret_cast<void**>(d2dFactory_.ReleaseAndGetAddressOf())))) {
        return false;
    }
    if (FAILED(d2dFactory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwriteFactory_.ReleaseAndGetAddressOf())))) {
        return false;
    }

    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> dxgiFactory;
    if (FAILED(dxgiDevice_->GetAdapter(&adapter))) return false;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) return false;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = pxWidth_;
    desc.Height = pxHeight_;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    desc.Scaling = DXGI_SCALING_STRETCH;
    if (FAILED(dxgiFactory->CreateSwapChainForComposition(dxgiDevice_.Get(), &desc, nullptr, &swapChain_))) {
        return false;
    }

    if (FAILED(DCompositionCreateDevice(dxgiDevice_.Get(), IID_PPV_ARGS(&dcompDevice_)))) return false;
    if (FAILED(dcompDevice_->CreateTargetForHwnd(hwnd_, TRUE, &dcompTarget_))) return false;
    if (FAILED(dcompDevice_->CreateVisual(&dcompVisual_))) return false;
    if (FAILED(dcompVisual_->SetContent(swapChain_.Get()))) return false;
    if (FAILED(dcompTarget_->SetRoot(dcompVisual_.Get()))) return false;
    if (FAILED(dcompDevice_->Commit())) return false;

    if (FAILED(dc_->CreateSolidColorBrush(toD2DColor(palette_.logo), &logoBrush_))) return false;
    if (FAILED(dc_->CreateSolidColorBrush(toD2DColor(palette_.bg), &surfaceBrush_))) return false;
    if (!buildWordmarkGeometries()) return false;

    return rebuildSizeDependentResources(pxWidth_, pxHeight_, dpi_);
}

bool StartupSignatureOverlay::rebuildSizeDependentResources(UINT pxW, UINT pxH, UINT dpi) {
    if (!dc_ || !swapChain_ || pxW == 0 || pxH == 0) return false;
    pxWidth_ = pxW;
    pxHeight_ = pxH;
    dpi_ = dpi > 0 ? dpi : 96u;

    targetBitmap_.Reset();
    dc_->SetTarget(nullptr);

    DXGI_SWAP_CHAIN_DESC1 curDesc{};
    if (SUCCEEDED(swapChain_->GetDesc1(&curDesc)) && (curDesc.Width != pxW || curDesc.Height != pxH)) {
        if (FAILED(swapChain_->ResizeBuffers(0, pxW, pxH, DXGI_FORMAT_UNKNOWN, 0))) {
            return false;
        }
    }

    ComPtr<IDXGISurface> surface;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface)))) return false;

    const float fDpi = static_cast<float>(dpi_);
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), fDpi, fDpi);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surface.Get(), &props, &targetBitmap_))) return false;
    dc_->SetTarget(targetBitmap_.Get());
    dc_->SetDpi(fDpi, fDpi);
    dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    const float scale = fDpi / 96.0f;
    dipWidth_ = static_cast<float>(pxWidth_) / scale;
    dipHeight_ = static_cast<float>(pxHeight_) / scale;
    targetRect_ = computeTargetRect(dipWidth_, dipHeight_);
    grid_ = computeGridMetrics(dipWidth_, dipHeight_);

    pillClipGeo_.Reset();
    if (d2dFactory_) {
        const float inset = 2.0f;
        const float radius = std::min(24.0f, std::min(dipWidth_, dipHeight_) * 0.35f);
        const D2D1_ROUNDED_RECT pillRect =
            D2D1::RoundedRect(D2D1::RectF(inset, inset, std::max(inset + 1.0f, dipWidth_ - inset),
                                          std::max(inset + 1.0f, dipHeight_ - inset)),
                              radius, radius);
        if (FAILED(d2dFactory_->CreateRoundedRectangleGeometry(pillRect, &pillClipGeo_))) {
            return false;
        }
    }

    if (!bakeGlyphAtlases()) return false;
    if (!buildGridMask()) return false;
    return true;
}

bool StartupSignatureOverlay::buildWordmarkGeometries() {
    const auto parsed = parseWordmarkGeometry();
    if (parsed.size() != kWordmarkPathCount) return false;

    for (size_t i = 0; i < kWordmarkPathCount; ++i) {
        ComPtr<ID2D1PathGeometry> geo;
        if (FAILED(d2dFactory_->CreatePathGeometry(&geo))) return false;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geo->Open(&sink))) return false;
        sink->SetFillMode(D2D1_FILL_MODE_WINDING);

        for (const auto& sp : parsed[i].subpaths) {
            sink->BeginFigure(D2D1::Point2F(sp.startX, sp.startY), D2D1_FIGURE_BEGIN_FILLED);
            for (const auto& seg : sp.segments) {
                if (seg.kind == PathSegment::Kind::Line) {
                    sink->AddLine(D2D1::Point2F(seg.x3, seg.y3));
                } else {
                    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(seg.x1, seg.y1), D2D1::Point2F(seg.x2, seg.y2),
                                                        D2D1::Point2F(seg.x3, seg.y3)));
                }
            }
            sink->EndFigure(sp.closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        }

        if (FAILED(sink->Close())) return false;
        wordmarkGeos_[i] = std::move(geo);
    }
    return true;
}

bool StartupSignatureOverlay::bakeSingleAtlas(const ColorRgba& color, ComPtr<ID2D1Bitmap1>& outAtlas) {
    outAtlas.Reset();
    const float dpiScale = static_cast<float>(dpi_) / 96.0f;
    const UINT slotPx = std::max<UINT>(8u, static_cast<UINT>(std::ceil(grid_.cell * dpiScale)));
    const UINT atlasW = slotPx * static_cast<UINT>(kAtlasGlyphCount);
    const UINT atlasH = slotPx;
    slotPx_ = static_cast<float>(slotPx);
    slotDip_ = slotPx_ / dpiScale;

    const float fDpi = static_cast<float>(dpi_);
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), fDpi,
        fDpi);
    ComPtr<ID2D1Bitmap1> atlas;
    if (FAILED(dc_->CreateBitmap(D2D1::SizeU(atlasW, atlasH), nullptr, 0, &props, &atlas))) {
        return false;
    }

    ComPtr<IDWriteTextFormat> format = createMonospaceFormat(dwriteFactory_.Get(), grid_.fontSize);
    if (!format) return false;

    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(dc_->CreateSolidColorBrush(toD2DColor(color), &brush))) return false;

    ComPtr<ID2D1Image> prevTarget;
    dc_->GetTarget(&prevTarget);
    dc_->SetTarget(atlas.Get());
    dc_->BeginDraw();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    dc_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    for (size_t i = 0; i < kAtlasGlyphCount; ++i) {
        const std::wstring text = glyphToUtf16(kAtlasGlyphs[i]);
        const float left = static_cast<float>(i) * slotDip_;
        const D2D1_RECT_F box = D2D1::RectF(left, 0.0f, left + slotDip_, slotDip_);
        dc_->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), box, brush.Get(),
                       D2D1_DRAW_TEXT_OPTIONS_NONE);
    }

    const HRESULT hr = dc_->EndDraw();
    dc_->SetTarget(prevTarget.Get());
    if (FAILED(hr)) return false;

    outAtlas = std::move(atlas);
    return true;
}

bool StartupSignatureOverlay::bakeGlyphAtlases() {
    return bakeSingleAtlas(palette_.bgGlyph, bgGlyphAtlas_) && bakeSingleAtlas(palette_.logo, logoGlyphAtlas_) &&
           bakeSingleAtlas(palette_.scrambleHighlight, scrambleGlyphAtlas_);
}

bool StartupSignatureOverlay::buildGridMask() {
    const int maskW = std::max(1, static_cast<int>(std::ceil(dipWidth_)));
    const int maskH = std::max(1, static_cast<int>(std::ceil(dipHeight_)));

    // One-time GPU rasterization of the 7 Rossela paths into a temporary 96-DPI mask bitmap,
    // copied to a CPU-readable staging bitmap, sampled via 5-point supersampling, and immediately freed.
    const D2D1_BITMAP_PROPERTIES1 gpuProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f,
        96.0f);
    const D2D1_BITMAP_PROPERTIES1 cpuProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);

    ComPtr<ID2D1Bitmap1> gpuMask;
    ComPtr<ID2D1Bitmap1> cpuMask;
    ComPtr<ID2D1SolidColorBrush> whiteBrush;
    bool gpuSampled = false;

    if (SUCCEEDED(dc_->CreateBitmap(D2D1::SizeU(static_cast<UINT>(maskW), static_cast<UINT>(maskH)), nullptr, 0,
                                    &gpuProps, &gpuMask)) &&
        SUCCEEDED(dc_->CreateBitmap(D2D1::SizeU(static_cast<UINT>(maskW), static_cast<UINT>(maskH)), nullptr, 0,
                                    &cpuProps, &cpuMask)) &&
        SUCCEEDED(dc_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &whiteBrush))) {
        ComPtr<ID2D1Image> prevTarget;
        dc_->GetTarget(&prevTarget);
        float prevDpiX = 96.0f, prevDpiY = 96.0f;
        dc_->GetDpi(&prevDpiX, &prevDpiY);

        dc_->SetTarget(gpuMask.Get());
        dc_->SetDpi(96.0f, 96.0f);
        dc_->BeginDraw();
        dc_->SetTransform(D2D1::Matrix3x2F::Identity());
        dc_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        dc_->SetTransform(D2D1::Matrix3x2F::Scale(targetRect_.scale, targetRect_.scale) *
                          D2D1::Matrix3x2F::Translation(targetRect_.tx, targetRect_.ty));
        for (const auto& geo : wordmarkGeos_) {
            if (geo) dc_->FillGeometry(geo.Get(), whiteBrush.Get());
        }
        dc_->SetTransform(D2D1::Matrix3x2F::Identity());
        const HRESULT drawHr = dc_->EndDraw();

        dc_->SetTarget(prevTarget.Get());
        dc_->SetDpi(prevDpiX, prevDpiY);

        if (SUCCEEDED(drawHr) && SUCCEEDED(cpuMask->CopyFromBitmap(nullptr, gpuMask.Get(), nullptr))) {
            D2D1_MAPPED_RECT mapped{};
            if (SUCCEEDED(cpuMask->Map(D2D1_MAP_OPTIONS_READ, &mapped))) {
                cells_ = buildCellGridFromBgraMask(grid_, mapped.bits, maskW, maskH, static_cast<int>(mapped.pitch));
                cpuMask->Unmap();
                gpuSampled = !cells_.empty();
            }
        }
    }

    if (!gpuSampled) {
        const auto alphaMask = rasterizeWordmarkMask(maskW, maskH, targetRect_);
        cells_ = buildCellGridFromAlphaMask(grid_, alphaMask.data(), maskW, maskH);
    }

    return !cells_.empty();
}

bool StartupSignatureOverlay::renderFrame(const TimelineState& timeline) {
    if (!dc_ || !swapChain_ || !logoBrush_ || !surfaceBrush_) return false;

    dc_->BeginDraw();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());

    // Always clear to fully transparent premultiplied alpha so the desktop stays unobstructed.
    dc_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const float alpha = std::clamp(timeline.globalAlpha, 0.0f, 1.0f);
    if (alpha > 0.002f) {
        const float inset = 2.0f;
        const float radius = std::min(24.0f, std::min(dipWidth_, dipHeight_) * 0.35f);
        const D2D1_ROUNDED_RECT pillRect =
            D2D1::RoundedRect(D2D1::RectF(inset, inset, std::max(inset + 1.0f, dipWidth_ - inset),
                                          std::max(inset + 1.0f, dipHeight_ - inset)),
                              radius, radius);

        // Compact floating pill surface with translucent theme-aware tint (never fullscreen).
        const float surfaceOpacity = (palette_.resolvedTheme == ThemeMode::Light ? 0.84f : 0.78f) * alpha;
        surfaceBrush_->SetColor(toD2DColor(palette_.bg, surfaceOpacity));
        dc_->FillRoundedRectangle(pillRect, surfaceBrush_.Get());

        const bool clipped = static_cast<bool>(pillClipGeo_);
        if (clipped) {
            dc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), pillClipGeo_.Get()), nullptr);
        }

        // Layer 1: Compact character field + glyph-assembled Rossela wordmark inside the floating pill
        if (timeline.glyphAlpha > 0.002f) {
            logoBrush_->SetColor(toD2DColor(palette_.logo));
            logoBrush_->SetOpacity(timeline.glyphAlpha);
            const float halfSlot = slotDip_ * 0.5f;
            const float halfCell = grid_.cell * 0.5f;
            const float blockSide = std::max(1.0f, grid_.cell - grid_.blockPad * 2.0f);

            for (const auto& cell : cells_) {
                const CellRenderOp op = evaluateCell(cell, timeline, config_.lockStyle);
                if (op.drawBlock) {
                    const float left = cell.cx - halfCell + grid_.blockPad;
                    const float top = cell.cy - halfCell + grid_.blockPad;
                    dc_->FillRectangle(D2D1::RectF(left, top, left + blockSide, top + blockSide), logoBrush_.Get());
                } else {
                    ID2D1Bitmap1* atlas = bgGlyphAtlas_.Get();
                    if (op.color == CellColorSlot::Logo) {
                        atlas = logoGlyphAtlas_.Get();
                    } else if (op.color == CellColorSlot::ScrambleHighlight) {
                        atlas = scrambleGlyphAtlas_.Get();
                    }
                    if (!atlas) continue;
                    const float srcLeft = static_cast<float>(op.glyphIdx) * slotDip_;
                    const D2D1_RECT_F srcRect = D2D1::RectF(srcLeft, 0.0f, srcLeft + slotDip_, slotDip_);
                    const D2D1_RECT_F dstRect = D2D1::RectF(cell.cx - halfSlot, cell.cy - halfSlot + 0.4f,
                                                            cell.cx + halfSlot, cell.cy + halfSlot + 0.4f);
                    dc_->DrawBitmap(atlas, dstRect, timeline.glyphAlpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
                                    srcRect);
                }
            }
        }

        // Layer 2: Crisp verbatim vector Rossela Dotisle wordmark morphing 1:1 on identical targetRect
        if (timeline.vectorAlpha > 0.002f) {
            logoBrush_->SetColor(toD2DColor(palette_.logo));
            logoBrush_->SetOpacity(timeline.vectorAlpha);
            dc_->SetTransform(D2D1::Matrix3x2F::Scale(targetRect_.scale, targetRect_.scale) *
                              D2D1::Matrix3x2F::Translation(targetRect_.tx, targetRect_.ty));
            for (const auto& geo : wordmarkGeos_) {
                if (geo) dc_->FillGeometry(geo.Get(), logoBrush_.Get());
            }
            dc_->SetTransform(D2D1::Matrix3x2F::Identity());
        }

        if (clipped) {
            dc_->PopLayer();
        }

        // Subtle crisp pill border
        surfaceBrush_->SetColor(toD2DColor(palette_.logo, 0.16f * alpha));
        dc_->DrawRoundedRectangle(pillRect, surfaceBrush_.Get(), 1.0f);
    }

    const HRESULT endHr = dc_->EndDraw();
    if (FAILED(endHr)) return false;

    const HRESULT presentHr = swapChain_->Present(0, 0);
    if (FAILED(presentHr)) return false;

    if (dcompDevice_) {
        dcompDevice_->Commit();
    }
    return true;
}

} // namespace island::startup

#else

namespace island::startup {

StartupSignatureOverlay::~StartupSignatureOverlay() {
    destroy();
}

bool StartupSignatureOverlay::tryStart(const std::wstring&, const LaunchContext&, bool) {
    return false;
}

bool StartupSignatureOverlay::tickAndRender() {
    return false;
}

void StartupSignatureOverlay::skip() {
    controller_.skip();
    destroy();
}

void StartupSignatureOverlay::destroy() {
    cells_.clear();
    if (controller_.state() != LifecycleState::Idle) {
        controller_.markDestroyed();
    }
}

} // namespace island::startup

#endif
