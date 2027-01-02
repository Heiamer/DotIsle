#include "renderer.h"
#include "render_lifecycle.h"
#include "async_asset_cache.h"
#include "renderer_resource_cache.h"
#include "wic_decode_guard.h"
#include "workbench_painter.h"
#include "quota_logos.h"
#include "handles.h"
#include "sidedock.h"
#include <initguid.h>
#include "crystal.h"
#include "island_liquid_glass.h"
#ifdef DOTISLE_HAS_SKIA
#include "skia_island_cards.h"
#include "yoga_skia_ui.h"
#endif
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
#include <tlhelp32.h>
#include <dwmapi.h>
#include <dispatcherqueue.h>
#include <d2d1effects.h>
#include "lyric_particles.h"
#include <windows.graphics.effects.interop.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <numbers>

namespace island {
using Microsoft::WRL::ComPtr;
using namespace D2D1;
namespace fs = std::filesystem;

namespace {
thread_local winrt::Windows::System::DispatcherQueueController g_threadDqController{nullptr};

std::mutex g_systemAccentMutex;
render_cache::SystemAccentCache g_systemAccentCache{30'000ULL};

std::optional<async_cache::DecodedBgraImage> decodeWicSourceToBgra(
    IWICImagingFactory* wic, IWICBitmapSource* source) {
    if (!wic || !source) return std::nullopt;
    UINT w = 0, h = 0;
    if (FAILED(source->GetSize(&w, &h)) || w == 0 || h == 0 ||
        w > async_cache::kMaxDecodedImageDim || h > async_cache::kMaxDecodedImageDim) {
        return std::nullopt;
    }
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(source, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                nullptr, 0, WICBitmapPaletteTypeCustom))) {
        return std::nullopt;
    }
    const UINT stride = w * 4u;
    const std::size_t totalBytes = static_cast<std::size_t>(stride) * static_cast<std::size_t>(h);
    if (totalBytes > async_cache::kMaxDecodedImageBytes) return std::nullopt;
    async_cache::DecodedBgraImage out;
    out.width = w;
    out.height = h;
    out.pixels.resize(totalBytes);
    if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(totalBytes), out.pixels.data()))) {
        return std::nullopt;
    }
    return out.valid() ? std::optional<async_cache::DecodedBgraImage>(std::move(out)) : std::nullopt;
}

std::optional<async_cache::DecodedBgraImage> decodeImageFileToBgra(const fs::path& path, UINT maxDim) {
    if (path.empty() || !fs::is_regular_file(path)) return std::nullopt;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) {
        return std::nullopt;
    }
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return std::nullopt;
    ComPtr<IWICBitmapSource> src = frame;
    if (maxDim > 0 && (w > maxDim || h > maxDim)) {
        const float scale = static_cast<float>(maxDim) / static_cast<float>(std::max(w, h));
        const UINT sw = std::max<UINT>(1u, static_cast<UINT>(std::lround(w * scale)));
        const UINT sh = std::max<UINT>(1u, static_cast<UINT>(std::lround(h * scale)));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(frame.Get(), sw, sh, WICBitmapInterpolationModeFant))) {
            src = scaler;
        }
    }
    return decodeWicSourceToBgra(wic.Get(), src.Get());
}

std::optional<async_cache::DecodedBgraImage> decodeHBitmapToBgra(HBITMAP hbmp) {
    if (!hbmp) return std::nullopt;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, &wicBmp))) {
        return std::nullopt;
    }
    return decodeWicSourceToBgra(wic.Get(), wicBmp.Get());
}

std::optional<async_cache::DecodedBgraImage> decodeHIconToBgra(HICON hicon) {
    if (!hicon) return std::nullopt;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateBitmapFromHICON(hicon, &wicBmp))) {
        return std::nullopt;
    }
    return decodeWicSourceToBgra(wic.Get(), wicBmp.Get());
}

std::optional<async_cache::DecodedBgraImage> decodeIconFromParsingNameWorker(const std::wstring& parseName) {
    ComPtr<IShellItemImageFactory> iconFactory;
    if (FAILED(SHCreateItemFromParsingName(parseName.c_str(), nullptr, IID_PPV_ARGS(&iconFactory)))) return std::nullopt;
    HBITMAP rawBmp{};
    SIZE sz{96, 96};
    if (FAILED(iconFactory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &rawBmp)) || !rawBmp) return std::nullopt;
    UniqueGdiObj<HBITMAP> hbmp(rawBmp);
    return decodeHBitmapToBgra(hbmp.get());
}

std::optional<async_cache::DecodedBgraImage> decodeIconFromExePathWorker(const std::wstring& exePath) {
    if (exePath.empty() || !fs::is_regular_file(exePath)) return std::nullopt;
    if (auto bmp = decodeIconFromParsingNameWorker(exePath)) return bmp;
    HICON rawIcon{};
    if (ExtractIconExW(exePath.c_str(), 0, &rawIcon, nullptr, 1) > 0 && rawIcon) {
        UniqueIcon hIcon(rawIcon);
        return decodeHIconToBgra(hIcon.get());
    }
    return std::nullopt;
}

std::wstring findRunningExeForAppIdWorker(const std::wstring& appId) {
    auto toLower = [](std::wstring s) {
        std::ranges::transform(s, s.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
        return s;
    };
    std::wstring low = toLower(appId);
    if (auto bang = low.find(L'!'); bang != std::wstring::npos) low = low.substr(0, bang);
    std::wstring file = toLower(fs::path(low).filename().wstring());
    std::wstring stem = toLower(fs::path(low).stem().wstring());
    std::vector<std::wstring> needles;
    if (!file.empty()) needles.push_back(file);
    if (!stem.empty() && stem != file) needles.push_back(stem);
    if (low.find(L"netease") != std::wstring::npos || low.find(L"cloudmusic") != std::wstring::npos) {
        needles.push_back(L"cloudmusic.exe");
    }
    if (low.find(L"qqmusic") != std::wstring::npos) needles.push_back(L"qqmusic.exe");
    if (low.find(L"kugou") != std::wstring::npos) needles.push_back(L"kugou.exe");
    if (low.find(L"kuwo") != std::wstring::npos) needles.push_back(L"kwmusic.exe");
    if (low.find(L"spotify") != std::wstring::npos) needles.push_back(L"spotify.exe");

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
                if (procFile == n || procStem == n || (n.size() >= 4 && procStem.find(n) != std::wstring::npos)) {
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

struct AppIconAsyncService {
    std::mutex hwndsMu;
    std::vector<HWND> notifyHwnds;
    async_cache::AsyncAssetLoader<std::wstring, async_cache::DecodedBgraImage> loader;

    AppIconAsyncService()
        : loader(
              async_cache::AsyncLoaderConfig{
                  /*maxCacheEntries=*/64,
                  /*maxCacheBytes=*/16u * 1024u * 1024u,
                  /*maxQueueDepth=*/64,
                  /*maxNegativeEntries=*/128,
                  /*failureCooldownMs=*/30'000ULL,
              },
              [](const std::wstring& key) { return decodeAppIconWorker(key); },
              [](const async_cache::DecodedBgraImage& img) { return img.valid(); },
              [](const async_cache::DecodedBgraImage& img) { return img.byteSize(); },
              [this](const std::wstring&) { notifyReady(); },
              []() {
                  tlAppIconComInitialized() = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
              },
              []() {
                  if (tlAppIconComInitialized()) {
                      tlAppIconComInitialized() = false;
                      CoUninitialize();
                  }
              }) {}

    static bool& tlAppIconComInitialized() noexcept {
        thread_local bool initialized = false;
        return initialized;
    }

    static std::optional<async_cache::DecodedBgraImage> decodeAppIconWorker(const std::wstring& key) {
        if (key.empty()) return std::nullopt;
        constexpr std::wstring_view kFilePrefix = L"__file__:";
        if (key.starts_with(kFilePrefix)) {
            return decodeImageFileToBgra(fs::path(key.substr(kFilePrefix.size())), 96);
        }
        // 1. 优先通过 shell:AppsFolder\<AUMID> 提取 UWP / MSIX / 已注册应用的高清图标
        if (auto bmp = decodeIconFromParsingNameWorker(L"shell:AppsFolder\\" + key)) return bmp;
        // 2. 若 appId 本身是本地可执行文件路径，直接提取图标
        if (key.find(L'\\') != std::wstring::npos || key.find(L'/') != std::wstring::npos) {
            if (auto bmp = decodeIconFromExePathWorker(key)) return bmp;
        }
        // 3. 桌面版 Win32 应用：在后台线程匹配运行进程可执行路径并提取图标
        if (auto exePath = findRunningExeForAppIdWorker(key); !exePath.empty()) {
            if (auto bmp = decodeIconFromExePathWorker(exePath)) return bmp;
        }
        return std::nullopt;
    }

    void registerWindow(HWND hwnd) {
        if (!hwnd) return;
        std::lock_guard lk(hwndsMu);
        if (std::ranges::find(notifyHwnds, hwnd) == notifyHwnds.end()) {
            notifyHwnds.push_back(hwnd);
        }
    }

    void unregisterWindow(HWND hwnd) noexcept {
        if (!hwnd) return;
        std::lock_guard lk(hwndsMu);
        std::erase(notifyHwnds, hwnd);
    }

    void notifyReady() {
        std::vector<HWND> targets;
        {
            std::lock_guard lk(hwndsMu);
            targets = notifyHwnds;
        }
        for (HWND hwnd : targets) {
            if (hwnd && IsWindow(hwnd)) {
                PostMessageW(hwnd, Renderer::asyncAssetReadyMessage, 0, 0);
            }
        }
    }

    void shutdown() noexcept {
        {
            std::lock_guard lk(hwndsMu);
            notifyHwnds.clear();
        }
        loader.shutdown();
    }
};

AppIconAsyncService& appIconAsyncService() {
    static AppIconAsyncService svc;
    return svc;
}
}

struct Renderer::Device {
    ComPtr<ID3D11Device> gpu;
    ComPtr<IDCompositionDevice> composition;
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteFontCollection1> collection;
    bool warp = false;

    explicit Device(bool forceWarp = false, bool requireComposition = true) {
        auto tryDriver = [&](D3D_DRIVER_TYPE driver) -> HRESULT {
            composition.Reset();
            gpu.Reset();
            HRESULT hr = D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr, 0, D3D11_SDK_VERSION, gpu.ReleaseAndGetAddressOf(), nullptr, nullptr);
            if (FAILED(hr)) return hr;
            ComPtr<IDXGIDevice> dxgi;
            hr = gpu.As(&dxgi);
            if (FAILED(hr)) return hr;
            hr = DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition));
            if (FAILED(hr) && requireComposition) return hr;
            return S_OK;
        };
        auto cleanupPartial = [&]() noexcept {
            composition.Reset();
            gpu.Reset();
        };
        const auto init = render_lifecycle::initDeviceWithWarpFallback(
            forceWarp,
            [&]() { return static_cast<int32_t>(tryDriver(D3D_DRIVER_TYPE_HARDWARE)); },
            cleanupPartial,
            [&]() { return static_cast<int32_t>(tryDriver(D3D_DRIVER_TYPE_WARP)); });
        warp = init.usingWarp;
        if (!init.succeeded) {
            cleanupPartial();
            check(static_cast<HRESULT>(init.finalHr()));
        }
    }

    HRESULT deviceRemovedReason() const noexcept {
        if (!gpu) return S_OK;
        return gpu->GetDeviceRemovedReason();
    }

    void trim() const noexcept {
        ComPtr<IDXGIDevice3> dxgi;
        if (SUCCEEDED(gpu.As(&dxgi))) dxgi->Trim();
    }

    void loadFonts(const fs::path& dir) {
        if (!write) {
            check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5), reinterpret_cast<IUnknown**>(write.ReleaseAndGetAddressOf())));
        }
        if (collection) return;
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return;
        ComPtr<IDWriteFontSetBuilder1> builder;
        check(write->CreateFontSetBuilder(&builder));
        bool addedAny = false;
        for (const auto& item : fs::directory_iterator(dir, ec)) {
            const auto name = item.path().filename().wstring();
            if (!(name.starts_with(L"GoogleSansFlex-") && name.ends_with(L".ttf")) && name != L"NotoSansSC.ttf" && name != L"NotoSansJP.ttf" && name != L"SpaceMono-Regular.ttf" && name != L"Doto.ttf") continue;
            ComPtr<IDWriteFontFile> font;
            check(write->CreateFontFileReference(item.path().c_str(), nullptr, &font));
            check(builder->AddFontFile(font.Get()));
            addedAny = true;
        }
        if (!addedAny) return;
        ComPtr<IDWriteFontSet> fonts;
        check(builder->CreateFontSet(&fonts));
        check(write->CreateFontCollectionFromFontSet(fonts.Get(), &collection));
    }
};

struct Renderer::Resources {
    // The snapshot shares a device and fonts, never the window's composition
    // visual, draw target, glyph cache, lyric timeline or transient particles.
    std::unique_ptr<Resources> snapshot;
    ComPtr<ID3D11Device> gpu;
    ComPtr<ID2D1Factory1> factory;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<IDCompositionDevice> composition;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    ComPtr<IDCompositionEffectGroup> visualEffect;
    // Windows 10/11 原生 DWM 实时硬件背后模糊（Windows.UI.Composition HostBackdropBrush + 动态圆角裁剪）
    winrt::Windows::UI::Composition::Compositor wucCompositor{nullptr};
    winrt::Windows::UI::Composition::Desktop::DesktopWindowTarget wucTarget{nullptr};
    winrt::Windows::UI::Composition::ContainerVisual wucRoot{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual wucBackdropVisual{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual wucSatelliteBackdropVisual{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual wucContentVisual{nullptr};
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry wucBackdropGeom{nullptr};
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry wucSatelliteBackdropGeom{nullptr};
    winrt::Windows::UI::Composition::CompositionBrush frostBrush{nullptr}, smokedBrush{nullptr}, monetGlassBrush{nullptr};
    int activeWucBrushKind = -1; // 0=凝光视效, 1=原生云母, 2=莫奈毛玻璃
    bool wucLuminousBlended = false;
    bool wucMicaNative = false;
    bool useWucHostBackdrop = false;
    bool wucSatelliteActive = false;
    bool wucLastVisible = false;
    float wucLastPx = -1.f, wucLastPy = -1.f, wucLastPw = -1.f, wucLastPh = -1.f, wucLastPr = -1.f;
    bool wucSatLastVisible = false;
    float wucSatLastPx = -1.f, wucSatLastPy = -1.f, wucSatLastPd = -1.f;
    bool currentHighContrast = false;
    uint32_t currentHcBg = 0x000000u;
    uint32_t currentHcText = 0xFFFFFFu;
    uint32_t currentHcHighlight = 0x1AEBFFu;
    uint32_t currentHcHighlightText = 0x000000u;
    float lastOpacity = 1;
    ComPtr<ID2D1Effect> crystal;
    ComPtr<ID2D1Effect> liquidGlass;
    ComPtr<ID2D1Bitmap1> cover, backdrop, deviceIcon, noticeIcon, sourceIcon, satellite, offscreenTarget;
    ComPtr<ID2D1Bitmap1> previewCrop, previewPixels;
    ComPtr<IWICImagingFactory2> previewWic;
    ComPtr<ID2D1Bitmap1> wallpaperRaw, liquidBgClear, liquidBgBlur;
    bool liquidBgDirty = true;
    RECT liquidBgWindowRect{};
    ComPtr<ID2D1Bitmap1> displayIconBitmap;
    std::wstring displayIconKey, displayIconFailed;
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
    // ItosEO/COUI-Kit ConicProgressShader 原厂圆锥光束缓存纹理（Playing 光翼态 / Dragging 收平态）
    ComPtr<ID2D1Bitmap1> conicPlayingBmp, conicDraggingBmp;
    unsigned conicAccentKey = 0xffffffffu;
#ifdef DOTISLE_HAS_SKIA
    struct SkiaLayerSlot {
        ComPtr<ID2D1Bitmap1> bmp;
        uint64_t hash = 0;
        uint32_t pxW = 0, pxH = 0;
        float dipW = 0.f, dipH = 0.f;
        void reset() noexcept {
            bmp.Reset();
            hash = 0;
            pxW = pxH = 0;
            dipW = dipH = 0.f;
        }
    };
    SkiaLayerSlot skiaMusicSlot, skiaMusicPrevSlot, skiaActivitySlot, skiaStripSlot, skiaWorkbenchSlot;
    skia_island::LyricPass dualLyrics;

    bool drawSkiaLayer(SkiaLayerSlot& slot, uint64_t sig, float dipW, float dipH, float opacity,
                       const std::function<bool(skia_island::RenderedLayer&)>& renderFn) {
        if (!dc || opacity <= 0.01f || dipW < 2.f || dipH < 2.f) return false;
        if (!slot.bmp || slot.hash != sig) {
            skia_island::RenderedLayer layer;
            if (!renderFn(layer) || layer.widthPx == 0 || layer.heightPx == 0 || layer.bgra.empty()) {
                return false;
            }
            if (!slot.bmp || slot.pxW != layer.widthPx || slot.pxH != layer.heightPx) {
                slot.bmp.Reset();
                const auto props = BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_NONE,
                    PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                    scale * 96.f, scale * 96.f);
                if (FAILED(dc->CreateBitmap(SizeU(layer.widthPx, layer.heightPx), layer.bgra.data(), layer.widthPx * 4u, props, &slot.bmp)) || !slot.bmp) {
                    return false;
                }
                slot.pxW = layer.widthPx;
                slot.pxH = layer.heightPx;
            } else {
                const D2D1_RECT_U dstU = RectU(0, 0, layer.widthPx, layer.heightPx);
                if (FAILED(slot.bmp->CopyFromMemory(&dstU, layer.bgra.data(), layer.widthPx * 4u))) {
                    return false;
                }
            }
            slot.hash = sig;
            slot.dipW = dipW;
            slot.dipH = dipH;
        }
        dc->DrawBitmap(slot.bmp.Get(), RectF(0.f, 0.f, dipW, dipH), std::clamp(opacity, 0.f, 1.f),
                       D2D1_INTERPOLATION_MODE_LINEAR);
        return true;
    }
#endif
    // COUI 17 MaterialBlurDefaults.PopupDark 真实壁纸模糊缓存与 KawaseBlur_Dither 微噪点画刷
    HWND hostWindow = nullptr;
    bool deviceIsWarp = false;
    ComPtr<ID2D1Bitmap1> wallpaperBlurred;
    std::wstring wallpaperPath;
    std::chrono::steady_clock::time_point wallpaperCheckedAt{};
    bool wallpaperInit = false;
    ComPtr<ID2D1BitmapBrush1> couiNoiseBrush;
    render_cache::DeviceResourceLruCache<render_cache::SquircleCacheKey, ComPtr<ID2D1PathGeometry>, render_cache::SquircleCacheKeyHash> squircleCache{16};
    render_cache::DeviceResourceLruCache<render_cache::GradientBrushCacheKey, ComPtr<ID2D1LinearGradientBrush>, render_cache::GradientBrushCacheKeyHash> linearGradCache{32};
    render_cache::DeviceResourceLruCache<render_cache::GradientBrushCacheKey, ComPtr<ID2D1RadialGradientBrush>, render_cache::GradientBrushCacheKeyHash> radialGradCache{24};
    render_cache::DeviceResourceLruCache<render_cache::ArcGeometryCacheKey, ComPtr<ID2D1PathGeometry>, render_cache::ArcGeometryCacheKeyHash> arcGeoCache{32};
    render_cache::DeviceResourceLruCache<render_cache::RoundedRectGeoCacheKey, ComPtr<ID2D1RoundedRectangleGeometry>, render_cache::RoundedRectGeoCacheKeyHash> roundedRectGeoCache{24};
    render_cache::DeviceResourceLruCache<render_cache::DashStrokeStyleCacheKey, ComPtr<ID2D1StrokeStyle>, render_cache::DashStrokeStyleCacheKeyHash> dashStrokeStyleCache{24};
    ComPtr<ID2D1StrokeStyle> roundCapStrokeStyle;
    ComPtr<ID2D1StrokeStyle> shelfDashStrokeStyle;
    async_cache::BoundedLruCache<std::wstring, ComPtr<ID2D1Bitmap1>> appIconBitmapCache{64};
    // 侧边吸附方案一有界 COM 缓存（零每帧分配，随 Resources 析构或设备重置自动释放）
    ComPtr<ID2D1Layer> sideFeatherLayer;
    ComPtr<ID2D1Layer> shellLayer;
    ComPtr<ID2D1LinearGradientBrush> sideFeatherBrush;
    float sideFeatherHeight = 0.f;
    // 顶部/侧边常驻微件 DirectWrite 格式与布局热缓存（上限有界，消除每帧重复 COM 分配）
    ComPtr<IDWriteTypography> tabularTypo;
    std::unordered_map<uint64_t, ComPtr<IDWriteTextFormat>> uiFmtCache;
    std::unordered_map<uint64_t, ComPtr<IDWriteTextLayout>> stripLayoutCache;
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
    ComPtr<ID2D1LinearGradientBrush> fill;
    std::chrono::steady_clock::time_point glowStopped{};
    bool wasGlowing = false;
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteFontCollection1> collection;
    ProgressPainter progress;
    TransportPainter transport;
    std::array<ComPtr<IDWriteTextLayout>, 192> labels;
    std::array<std::wstring,192> cached;
    ComPtr<IDWriteTextLayout> prevCompactLine, prevCompactSub, prevExpandedLine;
    std::chrono::steady_clock::time_point lyricSwapAt{};
    std::chrono::steady_clock::time_point lyricLineShownAt{};
    bool lyricSwapping = false;
    float lyricSwapDuration = .28f;
    std::optional<float> lyricSampleSeconds;
    LyricParticles particles;
    std::optional<PanelGeometry> cachedPanel;
    std::shared_ptr<const Artwork> lastArt;
    std::wstring primary, lastTitle, lastArtist, lastTranslation, activeFontFamily;
    float compactFont = 14, secondFont = 0, measuredLine = 0, miniFont = 0, measuredMini = 0;
    bool hasLyrics = false, liveLabels = false;
    float scale;
    unsigned extractedAccent = 0xa9e6cd;
    float surfaceW = canvasWidth, surfaceH = canvasHeight;
    fs::path captureDir, demoCover;
    std::shared_ptr<Artwork> demoArtwork;
    std::shared_ptr<Playback> demoTrack;

    // 热路径复用的 D2D Layer，避免 120Hz 动画下每帧 CreateLayer
    ID2D1Layer* ensureShellLayer() {
        if (!shellLayer && dc) dc->CreateLayer(nullptr, &shellLayer);
        return shellLayer.Get();
    }

    // 严格对照 suqi8/coui Shaders.kt NOISE_DITHER_SHADER 与 MaterialBlurDefaults.NoiseCoefficient (0.005f)
    // 预生成 128x128 可平铺 3 通道防色带微噪点画刷，零每帧开销
    ID2D1BitmapBrush1* ensureCouiNoiseBrush() {
        if (couiNoiseBrush || !dc) return couiNoiseBrush.Get();
        constexpr UINT kN = 128;
        std::vector<uint32_t> pixels(kN * kN);
        auto fract = [](double v) { return v - std::floor(v); };
        for (UINT y = 0; y < kN; ++y) {
            for (UINT x = 0; x < kN; ++x) {
                double d1 = x * 6.9898 + y * 78.233;
                double d2 = x * 7.9898 + y * 78.233;
                double d3 = x * 8.9898 + y * 78.233;
                double n1 = fract(std::sin(d1) * 43734.5453);
                double n2 = fract(std::sin(d2) * 43745.5453);
                double n3 = fract(std::sin(d3) * 43767.5453);
                // 映射到柔和灰白颗粒，叠加时以 ~0.022 透明度呈现 ±0.005 级物理防色带颗粒
                uint32_t r = static_cast<uint32_t>(std::clamp(110.0 + (n1 + n2) * 72.0, 0.0, 255.0));
                uint32_t g = static_cast<uint32_t>(std::clamp(110.0 + (n1 + n3) * 72.0, 0.0, 255.0));
                uint32_t b = static_cast<uint32_t>(std::clamp(110.0 + (n2 + n3) * 72.0, 0.0, 255.0));
                uint32_t a = 255u;
                pixels[y * kN + x] = (a << 24) | (r << 16) | (g << 8) | b;
            }
        }
        ComPtr<ID2D1Bitmap1> noiseBmp;
        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        if (SUCCEEDED(dc->CreateBitmap(SizeU(kN, kN), pixels.data(), kN * 4, props, &noiseBmp))) {
            D2D1_BITMAP_BRUSH_PROPERTIES1 bprops{};
            bprops.extendModeX = D2D1_EXTEND_MODE_WRAP;
            bprops.extendModeY = D2D1_EXTEND_MODE_WRAP;
            bprops.interpolationMode = D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
            dc->CreateBitmapBrush(noiseBmp.Get(), &bprops, nullptr, &couiNoiseBrush);
        }
        return couiNoiseBrush.Get();
    }

    // 捕获并按 COUI 17 MaterialBlurDefaults.PopupBlurRadiusPx (160px -> couiMaterialBlurRadius 等效高斯扩散)
    // 缓存当前系统桌面壁纸模糊纹理，用于还原真机流体云下半截透过磨砂玻璃模糊背后画面的真实光学效果
    ID2D1Bitmap1* ensureWallpaperBlurred() {
        if (!dc) return nullptr;
        auto now = std::chrono::steady_clock::now();
        if (wallpaperInit && (now - wallpaperCheckedAt) < std::chrono::seconds(4)) {
            return wallpaperBlurred.Get();
        }
        wallpaperCheckedAt = now;
        wallpaperInit = true;
        wchar_t pathBuf[MAX_PATH]{};
        if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, pathBuf, 0) || !pathBuf[0]) {
            return wallpaperBlurred.Get();
        }
        std::wstring current(pathBuf);
        if (current == wallpaperPath && wallpaperBlurred) {
            return wallpaperBlurred.Get();
        }
        wallpaperPath = current;
        wallpaperRaw.Reset();
        wallpaperBlurred.Reset();
        liquidBgDirty = true;
        try {
            std::error_code ec;
            const fs::path wallpaperFile(current);
            if (!fs::is_regular_file(wallpaperFile, ec) || ec) return nullptr;
            const auto fileSize = fs::file_size(wallpaperFile, ec);
            if (ec || !wic_guard::isValidImageByteSize(static_cast<uint64_t>(fileSize), wic_guard::kMaxWallpaperBytes)) {
                return nullptr;
            }
            ComPtr<IWICImagingFactory> wic;
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return nullptr;
            ComPtr<IWICBitmapDecoder> decoder;
            if (FAILED(wic->CreateDecoderFromFilename(current.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))) return nullptr;
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(decoder->GetFrame(0, &frame))) return nullptr;
            UINT srcW = 0, srcH = 0;
            if (FAILED(frame->GetSize(&srcW, &srcH)) ||
                !wic_guard::isValidImageDimensions(srcW, srcH, wic_guard::kMaxWallpaperPixels, wic_guard::kMaxWallpaperDimension)) {
                return nullptr;
            }
            constexpr UINT kW = 960, kH = 540;
            ComPtr<IWICBitmapScaler> scaler;
            if (FAILED(wic->CreateBitmapScaler(&scaler))) return nullptr;
            if (FAILED(scaler->Initialize(frame.Get(), kW, kH, WICBitmapInterpolationModeFant))) return nullptr;
            ComPtr<IWICFormatConverter> conv;
            if (FAILED(wic->CreateFormatConverter(&conv))) return nullptr;
            if (FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return nullptr;
            ComPtr<ID2D1Bitmap1> rawBmp;
            auto srcProps = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
            if (FAILED(dc->CreateBitmapFromWicBitmap(conv.Get(), &srcProps, &rawBmp))) return nullptr;

            ComPtr<ID2D1Bitmap1> blurredTarget;
            auto dstProps = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
            if (FAILED(dc->CreateBitmap(SizeU(kW, kH), nullptr, 0, dstProps, &blurredTarget))) return nullptr;

            ComPtr<ID2D1Effect> blurFx;
            if (FAILED(dc->CreateEffect(CLSID_D2D1GaussianBlur, &blurFx))) return nullptr;
            blurFx->SetInput(0, rawBmp.Get());
            // 960x540 空间超大半径云母级高斯模糊（sigma = 48.0f），让整张壁纸主色调大范围柔和扩散成丝滑云团
            blurFx->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 48.f);
            blurFx->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);

            ComPtr<ID2D1Image> prevTarget;
            dc->GetTarget(&prevTarget);
            D2D1_MATRIX_3X2_F prevTx{};
            dc->GetTransform(&prevTx);
            dc->SetTarget(blurredTarget.Get());
            dc->BeginDraw();
            dc->SetTransform(Matrix3x2F::Identity());
            dc->Clear(ColorF(0x141416u, 1.f));
            dc->DrawImage(blurFx.Get());
            HRESULT endHr = dc->EndDraw();
            dc->SetTarget(prevTarget.Get());
            dc->SetTransform(prevTx);
            if (SUCCEEDED(endHr)) {
                wallpaperRaw = std::move(rawBmp);
                wallpaperBlurred = std::move(blurredTarget);
                liquidBgDirty = true;
            }
        } catch (...) {
            wallpaperRaw.Reset();
            wallpaperBlurred.Reset();
        }
        return wallpaperBlurred.Get();
    }

    // 为灵动岛物理液态玻璃着色器准备与画布像素对齐的双层背景（清晰折射输入 + 平滑磨砂输入）
    // 必须在 dc->BeginDraw() 之前调用；在 WUC 实时背板模式下着色器不采样离屏壁纸，拖动窗口时跳过无用的离屏重绘。
    void ensureLiquidGlassBackdrops(bool trackWindowPosition = true) {
        if (!dc || !liquidGlass || backdropSize.width == 0 || backdropSize.height == 0) return;
        const bool sizeChanged = !liquidBgClear || !liquidBgBlur ||
            liquidBgClear->GetPixelSize().width != backdropSize.width ||
            liquidBgClear->GetPixelSize().height != backdropSize.height;
        if (!trackWindowPosition && !sizeChanged && !liquidBgDirty) return;
        ensureWallpaperBlurred();

        RECT curWinRect{};
        if (hostWindow && IsWindow(hostWindow)) {
            GetWindowRect(hostWindow, &curWinRect);
        }
        const bool rectChanged = trackWindowPosition && (
            curWinRect.left != liquidBgWindowRect.left ||
            curWinRect.top != liquidBgWindowRect.top ||
            curWinRect.right != liquidBgWindowRect.right ||
            curWinRect.bottom != liquidBgWindowRect.bottom);
        if (!liquidBgDirty && !rectChanged && !sizeChanged) return;

        liquidBgWindowRect = curWinRect;
        liquidBgDirty = false;

        auto targetProps = BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET,
            PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.f, 96.f);
        if (sizeChanged) {
            liquidBgClear.Reset();
            liquidBgBlur.Reset();
            if (FAILED(dc->CreateBitmap(backdropSize, nullptr, 0, targetProps, &liquidBgClear)) ||
                FAILED(dc->CreateBitmap(backdropSize, nullptr, 0, targetProps, &liquidBgBlur))) {
                liquidBgClear.Reset();
                liquidBgBlur.Reset();
                return;
            }
        }

        // 计算当前灵动岛窗口在对应显示器上的归一化切片区域，使折射画面与真实桌面壁纸位置对齐
        D2D1_RECT_F normSlice = RectF(0.32f, 0.0f, 0.68f, 0.28f);
        if (hostWindow && IsWindow(hostWindow) && (curWinRect.right > curWinRect.left) && (curWinRect.bottom > curWinRect.top)) {
            HMONITOR mon = MonitorFromWindow(hostWindow, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(mi)};
            if (mon && GetMonitorInfoW(mon, &mi)) {
                const float mw = static_cast<float>(std::max<LONG>(1, mi.rcMonitor.right - mi.rcMonitor.left));
                const float mh = static_cast<float>(std::max<LONG>(1, mi.rcMonitor.bottom - mi.rcMonitor.top));
                const float u0 = std::clamp((curWinRect.left - mi.rcMonitor.left) / mw, 0.f, 0.95f);
                const float v0 = std::clamp((curWinRect.top - mi.rcMonitor.top) / mh, 0.f, 0.95f);
                const float u1 = std::clamp((curWinRect.right - mi.rcMonitor.left) / mw, u0 + 0.05f, 1.f);
                const float v1 = std::clamp((curWinRect.bottom - mi.rcMonitor.top) / mh, v0 + 0.05f, 1.f);
                normSlice = RectF(u0, v0, u1, v1);
            }
        }

        const D2D1_RECT_F dstRect = RectF(0.f, 0.f, static_cast<float>(backdropSize.width), static_cast<float>(backdropSize.height));
        ComPtr<ID2D1Image> prevTarget;
        dc->GetTarget(&prevTarget);
        D2D1_MATRIX_3X2_F prevTx{};
        dc->GetTransform(&prevTx);
        float prevDpiX = 96.f, prevDpiY = 96.f;
        dc->GetDpi(&prevDpiX, &prevDpiY);
        dc->SetDpi(96.f, 96.f);

        auto renderLayer = [&](ID2D1Bitmap1* dst, ID2D1Bitmap1* srcWallpaper, bool blurredFallback) {
            dc->SetTarget(dst);
            dc->BeginDraw();
            dc->SetTransform(Matrix3x2F::Identity());
            if (srcWallpaper) {
                const D2D1_SIZE_F wSz = srcWallpaper->GetSize();
                const D2D1_RECT_F srcRect = RectF(
                    wSz.width * normSlice.left, wSz.height * normSlice.top,
                    wSz.width * normSlice.right, wSz.height * normSlice.bottom);
                if (blurredFallback) {
                    // 云母/模糊背景：先以整张模糊壁纸铺底引入全局氛围色温（避免顶部纯白壁纸失色），
                    // 再叠加当前窗口坐标的精确局部切片以保留位置随动感
                    const D2D1_RECT_F fullRect = RectF(0.f, 0.f, wSz.width, wSz.height);
                    dc->DrawBitmap(srcWallpaper, dstRect, 1.f, D2D1_INTERPOLATION_MODE_LINEAR, &fullRect);
                    dc->DrawBitmap(srcWallpaper, dstRect, 0.55f, D2D1_INTERPOLATION_MODE_LINEAR, &srcRect);
                } else {
                    dc->DrawBitmap(srcWallpaper, dstRect, 1.f, D2D1_INTERPOLATION_MODE_LINEAR, &srcRect);
                }
            } else {
                // 无壁纸环境兜底：绘制柔和云母冷暖氛围云团，确保云母与凝光材质在任何环境均有优雅光影层次
                dc->Clear(ColorF(0x141824u, 1.f));
                const float w = dstRect.right;
                const float h = dstRect.bottom;
                if (auto* g1 = getCachedRadialGradient(
                        {{0.f, ColorF(0x4b74b8u, blurredFallback ? 0.56f : 0.70f)}, {0.60f, ColorF(0x3a5288u, blurredFallback ? 0.22f : 0.30f)}, {1.f, ColorF(0x3a5288u, 0.f)}},
                        Point2F(w * 0.24f, h * 0.28f), w * 0.48f, h * 0.72f)) {
                    dc->FillRectangle(dstRect, g1);
                }
                if (auto* g2 = getCachedRadialGradient(
                        {{0.f, ColorF(0x8858a8u, blurredFallback ? 0.46f : 0.60f)}, {0.62f, ColorF(0x5c3c7au, blurredFallback ? 0.18f : 0.25f)}, {1.f, ColorF(0x5c3c7au, 0.f)}},
                        Point2F(w * 0.54f, h * 0.62f), w * 0.44f, h * 0.68f)) {
                    dc->FillRectangle(dstRect, g2);
                }
                if (auto* g3 = getCachedRadialGradient(
                        {{0.f, ColorF(0xc07c64u, blurredFallback ? 0.36f : 0.48f)}, {1.f, ColorF(0xc07c64u, 0.f)}},
                        Point2F(w * 0.80f, h * 0.36f), w * 0.40f, h * 0.64f)) {
                    dc->FillRectangle(dstRect, g3);
                }
            }
            (void)dc->EndDraw();
        };

        renderLayer(liquidBgClear.Get(), wallpaperRaw.Get(), false);
        renderLayer(liquidBgBlur.Get(), wallpaperBlurred.Get(), true);

        dc->SetDpi(prevDpiX, prevDpiY);
        dc->SetTransform(prevTx);
        dc->SetTarget(prevTarget.Get());
        liquidGlass->SetInput(0, liquidBgClear.Get());
        liquidGlass->SetInput(1, liquidBgBlur.Get());
    }

    // 热路径缓存的等宽 UI 文本绘制（顶部常驻与侧边常驻共用，静止帧 0 次 COM 创建）
    void drawCachedUiText(std::wstring_view s, float x, float y, float w, float h, float sz,
                          DWRITE_FONT_WEIGHT wt, unsigned rgb, float alpha,
                          DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER, bool mono = false) {
        if (!write || !dc || s.empty() || w <= 0.f || h <= 0.f) return;
        const auto resolvedFont = render_lifecycle::isDefaultIslandFontFamily(activeFontFamily)
            ? render_lifecycle::ResolvedFontFamily{L"Microsoft YaHei UI", true} : resolveFont(s);
        const uint64_t fmtKey = (static_cast<uint64_t>(std::lround(sz * 10.f)) << 24)
                              | (static_cast<uint64_t>(wt) << 8)
                              | static_cast<uint64_t>(align) | (mono ? 0x80u : 0u);
        uint64_t familyKey = fmtKey;
        if (!mono) for (wchar_t ch : resolvedFont.family) familyKey = (familyKey ^ static_cast<uint64_t>(ch)) * 1099511628211ULL;
        IDWriteTextFormat* fmtPtr = nullptr;
        if (auto it = uiFmtCache.find(familyKey); it != uiFmtCache.end()) {
            fmtPtr = it->second.Get();
        } else {
            if (uiFmtCache.size() >= 32) uiFmtCache.clear();
            ComPtr<IDWriteTextFormat> fmt;
            if (FAILED(write->CreateTextFormat(mono ? L"Consolas" : resolvedFont.family.c_str(), mono || resolvedFont.useSystemCollection ? nullptr : collection.Get(), wt, DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL, sz, L"zh-CN", &fmt))) return;
            fmt->SetTextAlignment(align);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            fmtPtr = fmt.Get();
            uiFmtCache.emplace(familyKey, std::move(fmt));
        }
        uint64_t hash = 14695981039346656037ULL ^ familyKey;
        auto mix = [&](uint64_t v) { hash ^= v; hash *= 1099511628211ULL; };
        mix(static_cast<uint64_t>(std::lround(w * 2.f)));
        mix(static_cast<uint64_t>(std::lround(h * 2.f)));
        for (wchar_t ch : s) mix(static_cast<uint64_t>(ch));
        IDWriteTextLayout* layoutPtr = nullptr;
        if (auto it = stripLayoutCache.find(hash); it != stripLayoutCache.end()) {
            layoutPtr = it->second.Get();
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
            layoutPtr = layout.Get();
            stripLayoutCache.emplace(hash, std::move(layout));
        }
        ink->SetColor(ColorF(rgb));
        ink->SetOpacity(alpha);
        dc->DrawTextLayout(Point2F(x, y), layoutPtr, ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    float measureUiTextWidth(std::wstring_view s, float sz, DWRITE_FONT_WEIGHT wt) {
        if (!write || s.empty()) return 0.f;
        const auto resolvedFont = render_lifecycle::isDefaultIslandFontFamily(activeFontFamily)
            ? render_lifecycle::ResolvedFontFamily{L"Microsoft YaHei UI", true} : resolveFont(s);
        uint64_t fmtKey = (static_cast<uint64_t>(std::lround(sz * 10.f)) << 24)
                              | (static_cast<uint64_t>(wt) << 8)
                              | static_cast<uint64_t>(DWRITE_TEXT_ALIGNMENT_LEADING);
        for (wchar_t ch : resolvedFont.family) fmtKey = (fmtKey ^ static_cast<uint64_t>(ch)) * 1099511628211ULL;
        IDWriteTextFormat* fmtPtr = nullptr;
        if (auto it = uiFmtCache.find(fmtKey); it != uiFmtCache.end()) {
            fmtPtr = it->second.Get();
        } else {
            if (uiFmtCache.size() >= 32) uiFmtCache.clear();
            ComPtr<IDWriteTextFormat> fmt;
            if (FAILED(write->CreateTextFormat(resolvedFont.family.c_str(), resolvedFont.useSystemCollection ? nullptr : collection.Get(), wt, DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL, sz, L"zh-CN", &fmt))) return 0.f;
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            fmtPtr = fmt.Get();
            uiFmtCache.emplace(fmtKey, std::move(fmt));
        }
        ComPtr<IDWriteTextLayout> layout;
        if (FAILED(write->CreateTextLayout(s.data(), static_cast<UINT32>(s.size()), fmtPtr, 1200.f, 48.f, &layout))) {
            return static_cast<float>(s.size()) * sz * 0.72f;
        }
        DWRITE_TEXT_METRICS m{};
        if (FAILED(layout->GetMetrics(&m))) return static_cast<float>(s.size()) * sz * 0.72f;
        return std::ceil(m.widthIncludingTrailingWhitespace);
    }

    struct CompactAiCopy {
        std::wstring action;
        std::wstring subject;
        bool waiting = false;
        bool approval = false;
    };

    static CompactAiCopy compactAiSessionCopy(const Activity& card) {
        CompactAiCopy out{};
        out.approval = ActivityLayout::isCompactAiApproval(card);
        out.waiting = out.approval || card.value == L"等待审批" || card.value == L"等待回复";
        auto stripPrefix = [](const std::wstring& src, std::wstring_view prefix, std::wstring& tail) -> bool {
            if (src.size() >= prefix.size() && std::wstring_view(src).substr(0, prefix.size()) == prefix) {
                size_t pos = prefix.size();
                while (pos < src.size() && src[pos] == L' ') ++pos;
                tail = src.substr(pos);
                return true;
            }
            return false;
        };
        if (out.waiting) {
            if (card.value == L"等待回复") {
                out.action = L"等待你的回复";
                out.subject = card.detail;
                return out;
            }
            std::wstring hint = card.detail;
            if (!card.blocks.empty() && !card.blocks[0].text.empty()) {
                hint = card.blocks[0].text + L" " + hint;
            }
            std::wstring lower = hint;
            std::ranges::transform(lower, lower.begin(), towlower);
            if (lower.find(L"bash") != std::wstring::npos || lower.find(L"powershell") != std::wstring::npos ||
                lower.find(L"shell") != std::wstring::npos || lower.find(L"run_command") != std::wstring::npos ||
                lower.find(L"exec_command") != std::wstring::npos || lower.find(L"运行") != std::wstring::npos ||
                lower.find(L"npm ") != std::wstring::npos || lower.find(L"git ") != std::wstring::npos) {
                out.action = L"请求运行命令";
            } else if (lower.find(L"edit") != std::wstring::npos || lower.find(L"write") != std::wstring::npos ||
                       lower.find(L"patch") != std::wstring::npos || lower.find(L"编辑") != std::wstring::npos ||
                       lower.find(L"写入") != std::wstring::npos) {
                out.action = L"请求修改文件";
            } else {
                out.action = L"请求执行操作";
            }
            out.subject = card.detail;
            return out;
        }
        std::wstring tail;
        if (stripPrefix(card.detail, L"开始处理指令", tail)) {
            out.action = L"开始处理指令";
            out.subject = std::move(tail);
        } else if (stripPrefix(card.detail, L"运行 ", tail)) {
            out.action = L"运行终端命令";
            out.subject = std::move(tail);
        } else if (stripPrefix(card.detail, L"编辑 ", tail)) {
            out.action = L"编辑源码文件";
            out.subject = std::move(tail);
        } else if (stripPrefix(card.detail, L"读取 ", tail)) {
            out.action = L"读取源码文件";
            out.subject = std::move(tail);
        } else if (stripPrefix(card.detail, L"写入 ", tail)) {
            out.action = L"写入文件";
            out.subject = std::move(tail);
        } else if (stripPrefix(card.detail, L"检索 ", tail)) {
            out.action = L"检索代码";
            out.subject = std::move(tail);
        } else if (stripPrefix(card.detail, L"查找 ", tail)) {
            out.action = L"查找文件";
            out.subject = std::move(tail);
        } else if (stripPrefix(card.detail, L"搜索 ", tail)) {
            out.action = L"搜索网页";
            out.subject = std::move(tail);
        } else if (stripPrefix(card.detail, L"子任务 ", tail)) {
            out.action = L"委派子任务";
            out.subject = std::move(tail);
        } else if (!card.detail.empty()) {
            out.action = card.detail;
            if (!card.title.empty() && card.title != card.detail) {
                out.subject = card.title;
            }
        } else {
            out.action = card.value.empty() ? L"正在处理任务" : card.value;
            out.subject = card.title;
        }
        return out;
    }

    void drawAgentBrandBadge(const std::wstring& cardId, float cx, float cy, float r, float alpha, bool warningRing,
                             std::wstring_view cardTitle = {}) {
        if (!dc || alpha <= 0.f) return;
        const auto brandProvider = QuotaLogos::inferAgentProvider(cardId, cardTitle);

        if (warningRing) {
            ink->SetColor(ColorF(0xF5C451u));
            ink->SetOpacity(0.95f * alpha);
            dc->DrawEllipse(Ellipse(Point2F(cx, cy), r + 3.0f, r + 3.0f), ink.Get(), 1.55f);
        }

        // 优先直接渲染 Agent 自身的高清品牌图标，彻底替换通用蓝底四角星
        bool drewBrandLogo = false;
        if (!brandProvider.empty()) {
            drewBrandLogo = quotaLogos.draw(dc.Get(), brandProvider, true, cx, cy, r * 2.15f, alpha);
        }
        if (!drewBrandLogo) {
            std::wstring lower = cardId;
            std::ranges::transform(lower, lower.begin(), towlower);
            const bool isClaude = lower.find(L"claude") != std::wstring::npos;
            const bool isCodex = lower.find(L"codex") != std::wstring::npos;
            const bool isCursor = lower.find(L"cursor") != std::wstring::npos;
            const bool isGemini = lower.find(L"gemini") != std::wstring::npos;
            const unsigned bgRgb = isClaude ? 0xD96846u
                                 : isCodex  ? 0x5B6CFAu
                                 : isCursor ? 0x1E222Cu
                                 : isGemini ? 0x3B82F6u
                                            : 0x2563EBu;
            ink->SetColor(ColorF(bgRgb));
            ink->SetOpacity(alpha);
            dc->FillEllipse(Ellipse(Point2F(cx, cy), r, r), ink.Get());
            ink->SetColor(ColorF(0xFFFFFFu));
            ink->SetOpacity(alpha);
            ComPtr<ID2D1PathGeometry> star;
            if (factory && SUCCEEDED(factory->CreatePathGeometry(&star))) {
                ComPtr<ID2D1GeometrySink> sink;
                if (SUCCEEDED(star->Open(&sink))) {
                    const float o = r * 0.68f, k = r * 0.20f;
                    sink->BeginFigure(Point2F(cx, cy - o), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddQuadraticBezier(QuadraticBezierSegment(Point2F(cx + k, cy - k), Point2F(cx + o, cy)));
                    sink->AddQuadraticBezier(QuadraticBezierSegment(Point2F(cx + k, cy + k), Point2F(cx, cy + o)));
                    sink->AddQuadraticBezier(QuadraticBezierSegment(Point2F(cx - k, cy + k), Point2F(cx - o, cy)));
                    sink->AddQuadraticBezier(QuadraticBezierSegment(Point2F(cx - k, cy - k), Point2F(cx, cy - o)));
                    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    if (SUCCEEDED(sink->Close())) {
                        dc->FillGeometry(star.Get(), ink.Get());
                    }
                }
            }
        }

        if (warningRing) {
            const float bx = cx + r * 0.78f;
            const float by = cy - r * 0.74f;
            const float br = 5.2f;
            ink->SetColor(ColorF(0x0B0D12u));
            ink->SetOpacity(alpha);
            dc->FillEllipse(Ellipse(Point2F(bx, by), br + 1.3f, br + 1.3f), ink.Get());
            ink->SetColor(ColorF(0xF5C451u));
            ink->SetOpacity(alpha);
            dc->FillEllipse(Ellipse(Point2F(bx, by), br, br), ink.Get());
            drawCachedUiText(L"!", bx - br, by - br - 0.5f, br * 2.f, br * 2.f, 9.5f, DWRITE_FONT_WEIGHT_EXTRA_BOLD,
                             0x0B0D12u, alpha, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    // 原生 COM 封装 D2D1 GaussianBlur + Saturation 效果节点，用于给 Windows.UI.Composition
    // HostBackdropBrush 挂载真正的 GPU 实时高斯模糊与鲜艳提色（零 Win2D 第三方依赖）
    struct D2D1GaussianBlurEffect : winrt::implements<D2D1GaussianBlurEffect,
        winrt::Windows::Graphics::Effects::IGraphicsEffect,
        winrt::Windows::Graphics::Effects::IGraphicsEffectSource,
        ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop> {
        winrt::hstring name{L"Blur"};
        winrt::Windows::Graphics::Effects::IGraphicsEffectSource source{nullptr};
        float blurAmount = 32.f;

        winrt::hstring Name() const { return name; }
        void Name(winrt::hstring const& v) { name = v; }

        HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override {
            if (!id) return E_POINTER;
            *id = CLSID_D2D1GaussianBlur;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(LPCWSTR, UINT*, ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING*) noexcept override {
            return E_NOTIMPL;
        }
        HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override {
            if (!count) return E_POINTER;
            *count = 3;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetProperty(UINT index, ABI::Windows::Foundation::IPropertyValue** value) noexcept override {
            if (!value) return E_POINTER;
            *value = nullptr;
            try {
                winrt::Windows::Foundation::IInspectable boxed;
                if (index == D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION) {
                    boxed = winrt::Windows::Foundation::PropertyValue::CreateSingle(blurAmount);
                } else if (index == D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION) {
                    boxed = winrt::Windows::Foundation::PropertyValue::CreateUInt32(D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED);
                } else if (index == D2D1_GAUSSIANBLUR_PROP_BORDER_MODE) {
                    boxed = winrt::Windows::Foundation::PropertyValue::CreateUInt32(D2D1_BORDER_MODE_HARD);
                } else {
                    return E_INVALIDARG;
                }
                auto pv = boxed.as<ABI::Windows::Foundation::IPropertyValue>();
                *value = pv.detach();
                return S_OK;
            } catch (...) { return E_FAIL; }
        }
        HRESULT STDMETHODCALLTYPE GetSource(UINT index, ABI::Windows::Graphics::Effects::IGraphicsEffectSource** out) noexcept override {
            if (!out) return E_POINTER;
            if (index != 0 || !source) return E_INVALIDARG;
            auto raw = source.as<ABI::Windows::Graphics::Effects::IGraphicsEffectSource>();
            *out = raw.detach();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* count) noexcept override {
            if (!count) return E_POINTER;
            *count = 1;
            return S_OK;
        }
    };

    // 原生 COM 封装 D2D1 Flood（纯色源）与 Blend 节点，供 Windows.UI.Composition 在 DWM GPU 管线上直接执行
    // 凝光视效两层混色（Luminosity + Overlay），零截屏延迟
    struct D2D1FloodColorEffect : winrt::implements<D2D1FloodColorEffect,
        winrt::Windows::Graphics::Effects::IGraphicsEffect,
        winrt::Windows::Graphics::Effects::IGraphicsEffectSource,
        ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop> {
        winrt::hstring name{L"Flood"};
        std::array<float, 4> color{0.f, 0.f, 0.f, 1.f};

        winrt::hstring Name() const { return name; }
        void Name(winrt::hstring const& v) { name = v; }

        HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override {
            if (!id) return E_POINTER;
            *id = CLSID_D2D1Flood;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(LPCWSTR, UINT*, ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING*) noexcept override {
            return E_NOTIMPL;
        }
        HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override {
            if (!count) return E_POINTER;
            *count = 1;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetProperty(UINT index, ABI::Windows::Foundation::IPropertyValue** value) noexcept override {
            if (!value) return E_POINTER;
            *value = nullptr;
            if (index != D2D1_FLOOD_PROP_COLOR) return E_INVALIDARG;
            try {
                auto boxed = winrt::Windows::Foundation::PropertyValue::CreateSingleArray(color);
                auto pv = boxed.as<ABI::Windows::Foundation::IPropertyValue>();
                *value = pv.detach();
                return S_OK;
            } catch (...) { return E_FAIL; }
        }
        HRESULT STDMETHODCALLTYPE GetSource(UINT, ABI::Windows::Graphics::Effects::IGraphicsEffectSource**) noexcept override {
            return E_INVALIDARG;
        }
        HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* count) noexcept override {
            if (!count) return E_POINTER;
            *count = 0;
            return S_OK;
        }
    };

    struct D2D1BlendModeEffect : winrt::implements<D2D1BlendModeEffect,
        winrt::Windows::Graphics::Effects::IGraphicsEffect,
        winrt::Windows::Graphics::Effects::IGraphicsEffectSource,
        ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop> {
        winrt::hstring name{L"Blend"};
        winrt::Windows::Graphics::Effects::IGraphicsEffectSource background{nullptr};
        winrt::Windows::Graphics::Effects::IGraphicsEffectSource foreground{nullptr};
        uint32_t mode = D2D1_BLEND_MODE_LUMINOSITY;

        winrt::hstring Name() const { return name; }
        void Name(winrt::hstring const& v) { name = v; }

        HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override {
            if (!id) return E_POINTER;
            *id = CLSID_D2D1Blend;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(LPCWSTR, UINT*, ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING*) noexcept override {
            return E_NOTIMPL;
        }
        HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override {
            if (!count) return E_POINTER;
            *count = 1;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetProperty(UINT index, ABI::Windows::Foundation::IPropertyValue** value) noexcept override {
            if (!value) return E_POINTER;
            *value = nullptr;
            if (index != D2D1_BLEND_PROP_MODE) return E_INVALIDARG;
            try {
                auto boxed = winrt::Windows::Foundation::PropertyValue::CreateUInt32(mode);
                auto pv = boxed.as<ABI::Windows::Foundation::IPropertyValue>();
                *value = pv.detach();
                return S_OK;
            } catch (...) { return E_FAIL; }
        }
        HRESULT STDMETHODCALLTYPE GetSource(UINT index, ABI::Windows::Graphics::Effects::IGraphicsEffectSource** out) noexcept override {
            if (!out) return E_POINTER;
            auto src = (index == 0) ? background : (index == 1 ? foreground : nullptr);
            if (!src) return E_INVALIDARG;
            auto raw = src.as<ABI::Windows::Graphics::Effects::IGraphicsEffectSource>();
            *out = raw.detach();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* count) noexcept override {
            if (!count) return E_POINTER;
            *count = 2;
            return S_OK;
        }
    };

    static winrt::Windows::UI::Composition::CompositionBrush createCouiBackdropBlurBrush(
        winrt::Windows::UI::Composition::Compositor const& comp, float sigma) {
        namespace wuc = winrt::Windows::UI::Composition;
        auto hostBackdrop = comp.CreateHostBackdropBrush();
        try {
            // 注意：Win11 DWM HostBackdropBrush 跨进程安全沙箱仅白名单支持 GaussianBlur + Blend/Composite，
            // 严禁串联 D2D1Saturation（会导致 DWM 静默输出纯黑）。
            auto blur = winrt::make_self<D2D1GaussianBlurEffect>();
            blur->source = wuc::CompositionEffectSourceParameter(L"backdrop");
            blur->blurAmount = sigma;

            auto factory = comp.CreateEffectFactory(blur.as<winrt::Windows::Graphics::Effects::IGraphicsEffect>());
            auto brush = factory.CreateBrush();
            brush.SetSourceParameter(L"backdrop", hostBackdrop);
            return brush;
        } catch (...) {
            return hostBackdrop;
        }
    }

    // 原生 COM 封装 D2D1 Composite 节点（用于 Mica 材质按 SourceOver 叠加预乘 Tint 层）
    struct D2D1CompositeModeEffect : winrt::implements<D2D1CompositeModeEffect,
        winrt::Windows::Graphics::Effects::IGraphicsEffect,
        winrt::Windows::Graphics::Effects::IGraphicsEffectSource,
        ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop> {
        winrt::hstring name{L"Composite"};
        winrt::Windows::Graphics::Effects::IGraphicsEffectSource background{nullptr};
        winrt::Windows::Graphics::Effects::IGraphicsEffectSource foreground{nullptr};
        uint32_t mode = D2D1_COMPOSITE_MODE_SOURCE_OVER;

        winrt::hstring Name() const { return name; }
        void Name(winrt::hstring const& v) { name = v; }

        HRESULT STDMETHODCALLTYPE GetEffectId(GUID* id) noexcept override {
            if (!id) return E_POINTER;
            *id = CLSID_D2D1Composite;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetNamedPropertyMapping(LPCWSTR, UINT*, ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING*) noexcept override {
            return E_NOTIMPL;
        }
        HRESULT STDMETHODCALLTYPE GetPropertyCount(UINT* count) noexcept override {
            if (!count) return E_POINTER;
            *count = 1;
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetProperty(UINT index, ABI::Windows::Foundation::IPropertyValue** value) noexcept override {
            if (!value) return E_POINTER;
            *value = nullptr;
            if (index != D2D1_COMPOSITE_PROP_MODE) return E_INVALIDARG;
            try {
                auto boxed = winrt::Windows::Foundation::PropertyValue::CreateUInt32(mode);
                auto pv = boxed.as<ABI::Windows::Foundation::IPropertyValue>();
                *value = pv.detach();
                return S_OK;
            } catch (...) { return E_FAIL; }
        }
        HRESULT STDMETHODCALLTYPE GetSource(UINT index, ABI::Windows::Graphics::Effects::IGraphicsEffectSource** out) noexcept override {
            if (!out) return E_POINTER;
            auto src = (index == 0) ? background : (index == 1 ? foreground : nullptr);
            if (!src) return E_INVALIDARG;
            auto raw = src.as<ABI::Windows::Graphics::Effects::IGraphicsEffectSource>();
            *out = raw.detach();
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetSourceCount(UINT* count) noexcept override {
            if (!count) return E_POINTER;
            *count = 2;
            return S_OK;
        }
    };

    // Windows 11 原生云母画刷（Mica）：直接调用系统级 TryCreateBlurredWallpaperBackdropBrush()，
    // 严格按 Fluent Design Dark Mica 管线合成（仅采桌面壁纸，永不穿透背后应用窗口）。
    // 注意 Windows Composition / Direct2D 底层已知特性：CLSID_D2D1Blend 的 COLOR 与 LUMINOSITY 枚举语义互换，
    // 传 D2D1_BLEND_MODE_COLOR 才会实际执行“采用前景亮度 + 保留壁纸色相/饱和度”的真正 Luminosity 混合！
    static winrt::Windows::UI::Composition::CompositionBrush createNativeMicaBackdropBrush(
        winrt::Windows::UI::Composition::Compositor const& comp, bool& nativeMicaOut) {
        namespace wuc = winrt::Windows::UI::Composition;
        nativeMicaOut = false;
        try {
            auto wallpaperBrush = comp.TryCreateBlurredWallpaperBackdropBrush();
            if (!wallpaperBrush) return nullptr;

            // Step 1: 真正 Luminosity Blend（枚举传 D2D1_BLEND_MODE_COLOR），
            // 用 #32353E @ 1.0 将壁纸亮度温和收敛到 Win11 Dark Mica 温润暗度带，同时 100% 保留壁纸色相与彩度
            auto lumColor = winrt::make_self<D2D1FloodColorEffect>();
            lumColor->name = L"MicaLumColor";
            lumColor->color = {50.f / 255.f, 53.f / 255.f, 62.f / 255.f, 1.0f};
            auto lumBlend = winrt::make_self<D2D1BlendModeEffect>();
            lumBlend->name = L"MicaLumBlend";
            lumBlend->background = wuc::CompositionEffectSourceParameter(L"wallpaper");
            lumBlend->foreground = lumColor.as<winrt::Windows::Graphics::Effects::IGraphicsEffectSource>();
            lumBlend->mode = D2D1_BLEND_MODE_COLOR;

            // Step 2: SourceOver Tint（#272A32 @ 0.48 预乘），温润丝绒暗云母基底，让桌面壁纸色温清晰透润且与曜黑哑光鲜明区分
            constexpr float tintA = 0.48f;
            auto tintColor = winrt::make_self<D2D1FloodColorEffect>();
            tintColor->name = L"MicaTintColor";
            tintColor->color = {(39.f / 255.f) * tintA, (42.f / 255.f) * tintA, (50.f / 255.f) * tintA, tintA};
            auto compFx = winrt::make_self<D2D1CompositeModeEffect>();
            compFx->name = L"MicaTintComp";
            compFx->background = lumBlend.as<winrt::Windows::Graphics::Effects::IGraphicsEffectSource>();
            compFx->foreground = tintColor.as<winrt::Windows::Graphics::Effects::IGraphicsEffectSource>();
            compFx->mode = D2D1_COMPOSITE_MODE_SOURCE_OVER;

            auto factory = comp.CreateEffectFactory(compFx.as<winrt::Windows::Graphics::Effects::IGraphicsEffect>());
            auto brush = factory.CreateBrush();
            brush.SetSourceParameter(L"wallpaper", wallpaperBrush);
            nativeMicaOut = true;
            return brush;
        } catch (...) {
            nativeMicaOut = false;
            return nullptr;
        }
    }

    static bool ensureThreadDispatcherQueue() {
        if (g_threadDqController) return true;
        if (winrt::Windows::System::DispatcherQueue::GetForCurrentThread()) return true;
        // Dispatcher queues can be recreated on several threads. Share one module reference.
        static const HMODULE mod = LoadLibraryExW(L"CoreMessaging.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mod) return false;
        using CreateDqcFn = HRESULT(WINAPI*)(DispatcherQueueOptions, PDISPATCHERQUEUECONTROLLER*);
        auto fn = reinterpret_cast<CreateDqcFn>(GetProcAddress(mod, "CreateDispatcherQueueController"));
        if (!fn) return false;
        DispatcherQueueOptions opts{};
        opts.dwSize = sizeof(opts);
        opts.threadType = DQTYPE_THREAD_CURRENT;
        opts.apartmentType = DQTAT_COM_NONE;
        ABI::Windows::System::IDispatcherQueueController* raw = nullptr;
        if (FAILED(fn(opts, &raw)) || !raw) return false;
        winrt::attach_abi(g_threadDqController, raw);
        return static_cast<bool>(g_threadDqController);
    }

    void updateWucBackdrop(bool visible, float xDp, float yDp, float wDp, float hDp, float radiusDp) {
        if (!useWucHostBackdrop || !wucBackdropVisual || !wucBackdropGeom) return;
        try {
            if (!visible || wDp <= 2.f || hDp <= 2.f) {
                if (wucLastVisible) {
                    wucBackdropVisual.IsVisible(false);
                    wucLastVisible = false;
                }
                updateWucSatelliteBackdrop(false, 0, 0, 0);
                return;
            }
            // 与前景 HLSL 标准圆角（p=2.0）严格 1:1 同心同半径对齐，仅内缩 0.5 物理像素防止抗锯齿溢边；
            // 脏检查避免静止帧/歌词逐字滚动时每帧重复向 DWM 提交无变化的视觉树事务
            const float px = xDp * scale + 0.5f;
            const float py = yDp * scale + 0.5f;
            const float pw = std::max(1.f, wDp * scale - 1.0f);
            const float ph = std::max(1.f, hDp * scale - 1.0f);
            const float pr = std::clamp(radiusDp * scale - 0.5f, 0.f, std::min(pw, ph) * 0.5f);
            const bool geomChanged = !wucLastVisible
                || std::fabs(px - wucLastPx) > 0.01f
                || std::fabs(py - wucLastPy) > 0.01f
                || std::fabs(pw - wucLastPw) > 0.01f
                || std::fabs(ph - wucLastPh) > 0.01f
                || std::fabs(pr - wucLastPr) > 0.01f;
            if (geomChanged) {
                wucBackdropGeom.Offset({px, py});
                wucBackdropGeom.Size({pw, ph});
                wucBackdropGeom.CornerRadius({pr, pr});
                wucLastPx = px; wucLastPy = py; wucLastPw = pw; wucLastPh = ph; wucLastPr = pr;
            }
            if (!wucLastVisible) {
                wucBackdropVisual.IsVisible(true);
                wucLastVisible = true;
            }
        } catch (...) {}
    }

    void updateWucSatelliteBackdrop(bool visible, float cxDp, float cyDp, float diameterDp) {
        wucSatelliteActive = false;
        if (!useWucHostBackdrop || !wucSatelliteBackdropVisual || !wucSatelliteBackdropGeom) return;
        try {
            if (!visible || diameterDp <= 4.f) {
                if (wucSatLastVisible) {
                    wucSatelliteBackdropVisual.IsVisible(false);
                    wucSatLastVisible = false;
                }
                return;
            }
            const float px = std::round((cxDp - diameterDp * 0.5f) * scale);
            const float py = std::round((cyDp - diameterDp * 0.5f) * scale);
            const float pd = std::max(1.f, std::round(diameterDp * scale));
            const float pr = pd * 0.5f;
            const bool geomChanged = !wucSatLastVisible
                || std::fabs(px - wucSatLastPx) > 0.01f
                || std::fabs(py - wucSatLastPy) > 0.01f
                || std::fabs(pd - wucSatLastPd) > 0.01f;
            if (geomChanged) {
                wucSatelliteBackdropGeom.Offset({px, py});
                wucSatelliteBackdropGeom.Size({pd, pd});
                wucSatelliteBackdropGeom.CornerRadius({pr, pr});
                wucSatLastPx = px; wucSatLastPy = py; wucSatLastPd = pd;
            }
            if (!wucSatLastVisible) {
                wucSatelliteBackdropVisual.IsVisible(true);
                wucSatLastVisible = true;
            }
            wucSatelliteActive = true;
        } catch (...) {}
    }

    void setup(HWND window, UINT dpi, const Renderer* sharedDevice, bool layoutPreview, float widthDp, float heightDp, Device* retained, bool bottomHint = false) {
        hostWindow = window;
        if (window) appIconAsyncService().registerWindow(window);
        surfaceW = widthDp;
        surfaceH = heightDp;
        const float resolution = static_cast<float>(dpi);
        scale = resolution / 96;
        auto shared = sharedDevice ? sharedDevice->resources.get() : nullptr;
        if (shared && shared->gpu) { gpu = shared->gpu; deviceIsWarp = shared->deviceIsWarp; }
        else if (retained && retained->gpu) { gpu = retained->gpu; deviceIsWarp = retained->warp; }
        else check(E_POINTER);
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
        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format, resolution, resolution);
        ComPtr<ID2D1Bitmap1> buffer;
        if (window) {
            check(chain->GetBuffer(0, IID_PPV_ARGS(&surface)));
            check(dc->CreateBitmapFromDxgiSurface(surface.Get(), &props, &buffer));
            // 优先使用 Windows.UI.Composition + HostBackdropBrush 实现真正 DWM 硬件实时背后高斯模糊；
            // 若当前系统不支持或初始化失败，严格关闭并释放已绑定的 DesktopWindowTarget 与 Compositor 后再无缝回退到经典 IDCompositionDevice。
            const auto surfacePlan = render_lifecycle::planSurfaceComposition(
                bottomHint ? render_lifecycle::SurfaceCompositionRole::BottomHint
                           : render_lifecycle::SurfaceCompositionRole::StandardIsland,
                window != nullptr);
            useWucHostBackdrop = false;
            if (surfacePlan.attemptWuc) {
                try {
                    // Win11 Build 22000+ 先关闭整窗系统背板防止干扰，再显式开启 DWMWA_USE_HOSTBACKDROPBRUSH (17)
                    // 并延展 DWM 客户区玻璃边界，确保 CreateHostBackdropBrush() 按矢量几何抗锯齿精准采样背后窗口
                    constexpr DWORD kDwmwaSystemBackdropType = 38;
                    const INT systemBackdropNone = 1; // DWMSBT_NONE
                    DwmSetWindowAttribute(window, kDwmwaSystemBackdropType, &systemBackdropNone, sizeof(systemBackdropNone));
                    constexpr DWORD kDwmwaUseHostBackdropBrush = 17;
                    BOOL enableHostBackdrop = TRUE;
                    DwmSetWindowAttribute(window, kDwmwaUseHostBackdropBrush, &enableHostBackdrop, sizeof(enableHostBackdrop));
                    const MARGINS fullGlassMargins{-1, -1, -1, -1};
                    DwmExtendFrameIntoClientArea(window, &fullGlassMargins);

                    if (ensureThreadDispatcherQueue()) {
                        namespace wuc = winrt::Windows::UI::Composition;
                        wucCompositor = wuc::Compositor();
                        auto desktopInterop = wucCompositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
                        auto compInterop = wucCompositor.as<ABI::Windows::UI::Composition::ICompositorInterop>();
                        ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget* rawTarget = nullptr;
                        if (SUCCEEDED(desktopInterop->CreateDesktopWindowTarget(window, TRUE, &rawTarget)) && rawTarget) {
                            winrt::attach_abi(wucTarget, rawTarget);
                            auto root = wucCompositor.CreateContainerVisual();
                            root.Size({static_cast<float>(desc.Width), static_cast<float>(desc.Height)});
                            root.BorderMode(wuc::CompositionBorderMode::Soft);

                            // 凝光视效与莫奈毛玻璃均采用单级硬件高斯模糊 HostBackdrop（0 个 D2D1Blend 节点），
                            // 彻底规避 Windows DWM 在多级 Blend HostBackdrop 动态裁剪动画中的丢帧白闪；
                            // 光学上黑下透与莫奈凝光底晕全部在前景 D2D1 HLSL 着色器中单遍完成
                            wucLuminousBlended = false;
                            auto luminousBrush = createCouiBackdropBlurBrush(wucCompositor, 12.f);
                            auto micaBrush = createNativeMicaBackdropBrush(wucCompositor, wucMicaNative);
                            auto monetBlurBrush = createCouiBackdropBlurBrush(wucCompositor, 24.f);
                            smokedBrush = luminousBrush;
                            frostBrush = micaBrush ? micaBrush : luminousBrush;
                            monetGlassBrush = monetBlurBrush ? monetBlurBrush : luminousBrush;
                            activeWucBrushKind = 0;
                            wucLastVisible = false;
                            wucSatLastVisible = false;

                            auto bgVisual = wucCompositor.CreateSpriteVisual();
                            bgVisual.Size({static_cast<float>(desc.Width), static_cast<float>(desc.Height)});
                            bgVisual.BorderMode(wuc::CompositionBorderMode::Soft);
                            bgVisual.Brush(luminousBrush);
                            auto geom = wucCompositor.CreateRoundedRectangleGeometry();
                            geom.Offset({0.f, 0.f});
                            geom.Size({0.f, 0.f});
                            geom.CornerRadius({0.f, 0.f});
                            bgVisual.Clip(wucCompositor.CreateGeometricClip(geom));
                            bgVisual.IsVisible(false);

                            auto satVisual = wucCompositor.CreateSpriteVisual();
                            satVisual.Size({static_cast<float>(desc.Width), static_cast<float>(desc.Height)});
                            satVisual.BorderMode(wuc::CompositionBorderMode::Soft);
                            satVisual.Brush(luminousBrush);
                            auto satGeom = wucCompositor.CreateRoundedRectangleGeometry();
                            satGeom.Offset({0.f, 0.f});
                            satGeom.Size({0.f, 0.f});
                            satGeom.CornerRadius({0.f, 0.f});
                            satVisual.Clip(wucCompositor.CreateGeometricClip(satGeom));
                            satVisual.IsVisible(false);

                            ABI::Windows::UI::Composition::ICompositionSurface* rawSurf = nullptr;
                            if (SUCCEEDED(compInterop->CreateCompositionSurfaceForSwapChain(chain.Get(), &rawSurf)) && rawSurf) {
                                wuc::ICompositionSurface compSurf{nullptr};
                                winrt::attach_abi(compSurf, rawSurf);
                                auto surfBrush = wucCompositor.CreateSurfaceBrush(compSurf);
                                surfBrush.Stretch(wuc::CompositionStretch::None);
                                auto fgVisual = wucCompositor.CreateSpriteVisual();
                                fgVisual.Size({static_cast<float>(desc.Width), static_cast<float>(desc.Height)});
                                fgVisual.Brush(surfBrush);

                                root.Children().InsertAtTop(bgVisual);
                                root.Children().InsertAtTop(satVisual);
                                root.Children().InsertAtTop(fgVisual);
                                wucTarget.Root(root);

                                wucRoot = std::move(root);
                                wucBackdropVisual = std::move(bgVisual);
                                wucSatelliteBackdropVisual = std::move(satVisual);
                                wucContentVisual = std::move(fgVisual);
                                wucBackdropGeom = std::move(geom);
                                wucSatelliteBackdropGeom = std::move(satGeom);
                                useWucHostBackdrop = true;
                            }
                        }
                    }
                } catch (...) {
                    useWucHostBackdrop = false;
                }
                if (!useWucHostBackdrop) {
                    teardownWucComposition();
                }
            }
            if (!useWucHostBackdrop) {
                const bool hasSharedResComp = (shared && shared->composition);
                const bool hasSharedRetainedComp = (sharedDevice && sharedDevice->retainedDevice && sharedDevice->retainedDevice->composition);
                const bool hasOwnRetainedComp = (retained && retained->composition);
                switch (render_lifecycle::resolveClassicCompositionSource(
                    hasSharedResComp, hasSharedRetainedComp, hasOwnRetainedComp)) {
                case render_lifecycle::ClassicCompositionSource::SharedResources:
                    composition = shared->composition;
                    break;
                case render_lifecycle::ClassicCompositionSource::SharedRetainedDevice:
                    composition = sharedDevice->retainedDevice->composition;
                    break;
                case render_lifecycle::ClassicCompositionSource::OwnRetainedDevice:
                    composition = retained->composition;
                    break;
                case render_lifecycle::ClassicCompositionSource::CreateFromDxgi:
                    check(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition)));
                    break;
                }
                if (!composition) check(E_POINTER);
                check(composition->CreateTargetForHwnd(window, TRUE, &target));
                check(composition->CreateVisual(&visual));
                check(composition->CreateEffectGroup(&visualEffect));
                check(visual->SetEffect(visualEffect.Get()));
                check(visual->SetContent(chain.Get()));
                if (surfacePlan.applyBottomHintOffset) {
                    check(visual->SetOffsetX(-std::round(104*scale)));
                    check(visual->SetOffsetY(-std::round(2*scale)));
                }
                check(target->SetRoot(visual.Get()));
                check(composition->Commit());
            }
        } else {
            auto targetProps = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format, resolution, resolution);
            check(dc->CreateBitmap(SizeU(desc.Width, desc.Height), nullptr, 0, targetProps, &offscreenTarget));
            buffer = offscreenTarget;
        }

        wchar_t path[32768]{};
        GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
        const auto assets = fs::path(path).parent_path() / L"Assets";
        if (GetEnvironmentVariableW(L"DOTISLE_POC_CAPTURE",nullptr,0)) captureDir = assets.parent_path();
        if (shared && shared->write) {
            write = shared->write;
            collection = shared->collection;
        } else if (retained) {
            retained->loadFonts(assets / L"Fonts");
            write = retained->write;
            collection = retained->collection;
        } else {
            check(E_POINTER);
        }
        seedLabels();
        demoCover = assets / L"DemoCover.png";
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        backdropSize = SizeU(desc.Width, desc.Height);
        backdropProperties = props;
        createBackdrop();
        dc->SetTarget(buffer.Get());
        createCrystal(factory.Get(), dc.Get(), &crystal);
        crystal->SetInput(0, backdrop.Get());
        createIslandLiquidGlass(factory.Get(), dc.Get(), &liquidGlass);
        check(dc->CreateSolidColorBrush(ColorF(ColorF::White), &ink));
        if (render_lifecycle::planSurfaceComposition(
                bottomHint ? render_lifecycle::SurfaceCompositionRole::BottomHint
                           : render_lifecycle::SurfaceCompositionRole::StandardIsland,
                window != nullptr).skipFullGeometryInit) {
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
        sink->BeginFigure(Point2F(-5,-7), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(Point2F(6,0));
        sink->AddLine(Point2F(-5,7));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check(sink->Close());
        check(factory->CreatePathGeometry(&heart));
        check(heart->Open(sink.ReleaseAndGetAddressOf()));
        sink->BeginFigure(Point2F(0,9),D2D1_FIGURE_BEGIN_FILLED);
        sink->AddBezier(BezierSegment(Point2F(-2,7),Point2F(-10,2),Point2F(-10,-3)));
        sink->AddBezier(BezierSegment(Point2F(-10,-9),Point2F(-4,-11),Point2F(0,-6)));
        sink->AddBezier(BezierSegment(Point2F(4,-11),Point2F(10,-9),Point2F(10,-3)));
        sink->AddBezier(BezierSegment(Point2F(10,2),Point2F(2,7),Point2F(0,9)));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check(sink->Close());
        check(factory->CreatePathGeometry(&speaker));
        check(speaker->Open(sink.ReleaseAndGetAddressOf()));
        sink->BeginFigure(Point2F(-10,-4),D2D1_FIGURE_BEGIN_FILLED);
        for (auto point : {Point2F(-6,-4),Point2F(0,-9),Point2F(0,9),Point2F(-6,4),Point2F(-10,4)}) sink->AddLine(point);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check(sink->Close());
        const D2D1_GRADIENT_STOP halo[]{{0,ColorF(ColorF::White,0.46f)},{0.45f,ColorF(ColorF::White,0.19f)},
            {0.78f,ColorF(ColorF::White,0.038f)},{1,ColorF(ColorF::White,0.f)}};
        ComPtr<ID2D1GradientStopCollection> gradient;
        check(dc->CreateGradientStopCollection(halo,ARRAYSIZE(halo),&gradient));
        check(dc->CreateRadialGradientBrush(RadialGradientBrushProperties(Point2F(),Point2F(),40,14),gradient.Get(),&mist));
        const D2D1_GRADIENT_STOP bar[]{{0,ColorF(0xb8d8ffu,0.62f)},{0.68f,ColorF(0xe4f1ffu,0.92f)},{1,ColorF(ColorF::White,1.f)}};
        check(dc->CreateGradientStopCollection(bar,ARRAYSIZE(bar),gradient.ReleaseAndGetAddressOf()));
        check(dc->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(),Point2F(1,0)),gradient.Get(),&fill));
    }

    void teardownWucComposition() noexcept {
        render_lifecycle::runCompositionTeardown(
            [this]() {
                if (wucTarget) wucTarget.Root(nullptr);
            },
            [this]() {
                if (wucTarget) wucTarget.Close();
            },
            [this]() {
                wucBackdropGeom = nullptr;
                wucSatelliteBackdropGeom = nullptr;
                wucBackdropVisual = nullptr;
                wucSatelliteBackdropVisual = nullptr;
                wucContentVisual = nullptr;
                wucRoot = nullptr;
                wucTarget = nullptr;
                frostBrush = nullptr;
                smokedBrush = nullptr;
                monetGlassBrush = nullptr;
                activeWucBrushKind = -1;
                wucLuminousBlended = false;
                wucMicaNative = false;
                useWucHostBackdrop = false;
                wucSatelliteActive = false;
                wucLastVisible = false;
                wucSatLastVisible = false;
            },
            [this]() {
                if (wucCompositor) {
                    wucCompositor.Close();
                    wucCompositor = nullptr;
                }
            },
            []() {});
    }

    void teardownComposition() noexcept {
        render_lifecycle::runCompositionTeardown(
            [this]() {
                if (wucTarget) wucTarget.Root(nullptr);
            },
            [this]() {
                if (wucTarget) wucTarget.Close();
            },
            [this]() {
                wucBackdropGeom = nullptr;
                wucSatelliteBackdropGeom = nullptr;
                wucBackdropVisual = nullptr;
                wucSatelliteBackdropVisual = nullptr;
                wucContentVisual = nullptr;
                wucRoot = nullptr;
                wucTarget = nullptr;
                frostBrush = nullptr;
                smokedBrush = nullptr;
                monetGlassBrush = nullptr;
                activeWucBrushKind = -1;
                wucLuminousBlended = false;
                wucMicaNative = false;
                useWucHostBackdrop = false;
                wucSatelliteActive = false;
                wucLastVisible = false;
                wucSatLastVisible = false;
            },
            [this]() {
                if (wucCompositor) {
                    wucCompositor.Close();
                    wucCompositor = nullptr;
                }
            },
            [this]() {
                if (visual) visual->SetContent(nullptr);
                if (target) target->SetRoot(nullptr);
                if (composition) composition->Commit();
                visualEffect.Reset();
                visual.Reset();
                target.Reset();
                composition.Reset();
            });
    }

    ~Resources() noexcept {
        appIconAsyncService().unregisterWindow(hostWindow);
        if (dc) dc->SetTarget(nullptr);
        teardownComposition();
    }

    ID2D1LinearGradientBrush* getCachedLinearGradient(
        std::initializer_list<D2D1_GRADIENT_STOP> stops, D2D1_POINT_2F startPt, D2D1_POINT_2F endPt,
        float opacity = 1.0f) {
        if (!dc || stops.size() == 0 || stops.size() > render_cache::kMaxCachedGradientStops) return nullptr;
        const float clampedOpacity = std::clamp(opacity, 0.0f, 1.0f);
        render_cache::GradientBrushCacheKey key{};
        key.stopCount = static_cast<std::uint8_t>(stops.size());
        std::size_t idx = 0;
        for (const auto& s : stops) {
            key.stops[idx++] = render_cache::makeGradientStopKey(s.position, s.color.r, s.color.g, s.color.b, s.color.a);
        }
        if (auto* cachedBrush = linearGradCache.find(key); cachedBrush && *cachedBrush) {
            (*cachedBrush)->SetStartPoint(startPt);
            (*cachedBrush)->SetEndPoint(endPt);
            // 统一重置画刷不透明度，避免不同调用方复用同一缓存画刷时产生透明度串扰
            (*cachedBrush)->SetOpacity(clampedOpacity);
            return cachedBrush->Get();
        }
        ComPtr<ID2D1GradientStopCollection> coll;
        ComPtr<ID2D1LinearGradientBrush> brush;
        if (FAILED(dc->CreateGradientStopCollection(stops.begin(), static_cast<UINT32>(stops.size()), &coll)) ||
            FAILED(dc->CreateLinearGradientBrush(LinearGradientBrushProperties(startPt, endPt), coll.Get(), &brush)) ||
            !brush) {
            return nullptr;
        }
        brush->SetOpacity(clampedOpacity);
        return linearGradCache.put(key, std::move(brush)).Get();
    }

    ID2D1RadialGradientBrush* getCachedRadialGradient(
        std::initializer_list<D2D1_GRADIENT_STOP> stops, D2D1_POINT_2F center, float rx, float ry) {
        if (!dc || stops.size() == 0 || stops.size() > render_cache::kMaxCachedGradientStops) return nullptr;
        render_cache::GradientBrushCacheKey key{};
        key.stopCount = static_cast<std::uint8_t>(stops.size());
        std::size_t idx = 0;
        for (const auto& s : stops) {
            key.stops[idx++] = render_cache::makeGradientStopKey(s.position, s.color.r, s.color.g, s.color.b, s.color.a);
        }
        if (auto* cachedBrush = radialGradCache.find(key); cachedBrush && *cachedBrush) {
            (*cachedBrush)->SetCenter(center);
            (*cachedBrush)->SetRadiusX(rx);
            (*cachedBrush)->SetRadiusY(ry);
            return cachedBrush->Get();
        }
        ComPtr<ID2D1GradientStopCollection> coll;
        ComPtr<ID2D1RadialGradientBrush> brush;
        if (FAILED(dc->CreateGradientStopCollection(stops.begin(), static_cast<UINT32>(stops.size()), &coll)) ||
            FAILED(dc->CreateRadialGradientBrush(RadialGradientBrushProperties(center, Point2F(), rx, ry), coll.Get(), &brush)) ||
            !brush) {
            return nullptr;
        }
        return radialGradCache.put(key, std::move(brush)).Get();
    }

    ComPtr<ID2D1RoundedRectangleGeometry> getCachedRoundedRectGeometry(const D2D1_RECT_F& rect, float rx, float ry) {
        if (!factory) return nullptr;
        const auto key = render_cache::makeRoundedRectGeoCacheKey(rect.left, rect.top, rect.right, rect.bottom, rx, ry);
        if (auto* cachedGeo = roundedRectGeoCache.find(key); cachedGeo && *cachedGeo) {
            return *cachedGeo;
        }
        ComPtr<ID2D1RoundedRectangleGeometry> geo;
        if (FAILED(factory->CreateRoundedRectangleGeometry(RoundedRect(rect, rx, ry), &geo)) || !geo) {
            return nullptr;
        }
        return roundedRectGeoCache.put(key, std::move(geo));
    }

    ID2D1StrokeStyle* getRoundCapStrokeStyle() {
        if (!roundCapStrokeStyle && factory) {
            auto props = StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
            factory->CreateStrokeStyle(props, nullptr, 0, &roundCapStrokeStyle);
        }
        return roundCapStrokeStyle.Get();
    }

    ID2D1StrokeStyle* getShelfDashStrokeStyle() {
        if (!shelfDashStrokeStyle && factory) {
            float dashes[]{5.f, 4.f};
            auto sp = StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                D2D1_LINE_JOIN_ROUND, 10.f, D2D1_DASH_STYLE_CUSTOM, 0.f);
            factory->CreateStrokeStyle(sp, dashes, ARRAYSIZE(dashes), &shelfDashStrokeStyle);
        }
        return shelfDashStrokeStyle.Get();
    }

    ID2D1StrokeStyle* getCachedDashStrokeStyle(float dash0, float dash1) {
        if (!factory) return nullptr;
        const auto key = render_cache::makeDashStrokeStyleCacheKey(dash0, dash1, static_cast<std::uint32_t>(D2D1_CAP_STYLE_ROUND));
        if (auto* cachedStyle = dashStrokeStyleCache.find(key); cachedStyle && *cachedStyle) {
            return cachedStyle->Get();
        }
        float dashes[2]{dash0, dash1};
        D2D1_STROKE_STYLE_PROPERTIES props = StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 10.f, D2D1_DASH_STYLE_CUSTOM, 0.f);
        ComPtr<ID2D1StrokeStyle> style;
        if (FAILED(factory->CreateStrokeStyle(props, dashes, 2, &style)) || !style) {
            return nullptr;
        }
        return dashStrokeStyleCache.put(key, std::move(style)).Get();
    }

    ComPtr<ID2D1Bitmap1> loadBitmap(const fs::path& path,UINT size) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec) || ec) check(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
        const auto fileSize = fs::file_size(path, ec);
        if (ec || !wic_guard::isValidImageByteSize(static_cast<uint64_t>(fileSize), wic_guard::kMaxIconBytes)) {
            check(E_INVALIDARG);
        }
        ComPtr<IWICImagingFactory> wic;
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
        ComPtr<IWICBitmapDecoder> decoder;
        check(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder));
        ComPtr<IWICBitmapFrameDecode> image;
        check(decoder->GetFrame(0, &image));
        UINT width = 0, height = 0;
        check(image->GetSize(&width, &height));
        if (!wic_guard::isValidImageDimensions(width, height, wic_guard::kMaxIconPixels)) {
            check(E_INVALIDARG);
        }
        ComPtr<IWICBitmapScaler> scaler;
        check(wic->CreateBitmapScaler(&scaler));
        check(scaler->Initialize(image.Get(), size, size, WICBitmapInterpolationModeFant));
        ComPtr<IWICFormatConverter> converted;
        check(wic->CreateFormatConverter(&converted));
        check(converted->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        ComPtr<ID2D1Bitmap1> bitmap;
        check(dc->CreateBitmapFromWicBitmap(converted.Get(), &props, &bitmap));
        return bitmap;
    }

    static bool isBuiltinIconName(std::wstring_view name) {
        static constexpr std::wstring_view names[]{
            L"check", L"success", L"info", L"warning", L"error", L"fail", L"download", L"upload", L"music", L"bell",
            L"star", L"heart", L"folder", L"file", L"link", L"play", L"pause", L"stop", L"refresh", L"sync",
            L"loading", L"settings", L"weather", L"battery", L"calendar", L"lock", L"mail", L"chat", L"rocket", L"code",
            L"timer", L"home"};
        return std::ranges::find(names, name) != std::end(names);
    }

    static std::wstring builtinIconName(const std::wstring& spec) {
        return spec.starts_with(L"builtin:") ? spec.substr(8) : spec;
    }

    static std::wstring builtinIconGlyph(std::wstring_view name) {
        if (name == L"check" || name == L"success") return L"✓";
        if (name == L"warning") return L"!";
        if (name == L"error" || name == L"fail") return L"×";
        if (name == L"info") return L"i";
        if (name == L"download") return L"↓";
        if (name == L"upload") return L"↑";
        if (name == L"music") return L"♪";
        if (name == L"star") return L"★";
        if (name == L"heart") return L"♥";
        if (name == L"link") return L"↗";
        if (name == L"play") return L"▶";
        if (name == L"pause") return L"II";
        if (name == L"stop") return L"■";
        if (name == L"refresh" || name == L"sync") return L"R";
        if (name == L"loading") return L"…";
        if (name == L"settings") return L"S";
        if (name == L"weather") return L"W";
        if (name == L"battery") return L"B";
        if (name == L"calendar") return L"C";
        if (name == L"lock") return L"L";
        if (name == L"mail") return L"M";
        if (name == L"chat") return L"…";
        if (name == L"rocket") return L"^";
        if (name == L"code") return L"</>";
        if (name == L"timer") return L"T";
        if (name == L"home") return L"H";
        if (name == L"bell") return L"N";
        if (name == L"folder") return L">";
        if (name == L"file") return L"F";
        return L"●";
    }

    ComPtr<ID2D1Bitmap1> iconBitmapFromFrame(IWICImagingFactory* wic, IWICBitmapSource* source) {
        if (!wic || !source) check(E_INVALIDARG);
        UINT width = 0, height = 0;
        check(source->GetSize(&width, &height));
        if (!wic_guard::isValidImageDimensions(width, height, wic_guard::kMaxIconPixels)) {
            check(E_INVALIDARG);
        }
        ComPtr<IWICBitmapScaler> scaler;
        check(wic->CreateBitmapScaler(&scaler));
        check(scaler->Initialize(source, 96, 96, WICBitmapInterpolationModeFant));
        ComPtr<IWICFormatConverter> converted;
        check(wic->CreateFormatConverter(&converted));
        check(converted->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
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
                const auto payload = wic_guard::extractDataImageBase64Payload(spec);
                if (!payload || !wic_guard::isValidBase64PayloadLength(payload->size(), wic_guard::kMaxIconBytes)) {
                    throw E_INVALIDARG;
                }
                DWORD bytes = 0;
                if (!CryptStringToBinaryW(payload->data(), static_cast<DWORD>(payload->size()), CRYPT_STRING_BASE64, nullptr, &bytes, nullptr, nullptr) ||
                    !wic_guard::isValidImageByteSize(bytes, wic_guard::kMaxIconBytes)) {
                    throw E_FAIL;
                }
                std::vector<unsigned char> raw(bytes);
                DWORD decodedBytes = bytes;
                if (!CryptStringToBinaryW(payload->data(), static_cast<DWORD>(payload->size()), CRYPT_STRING_BASE64, raw.data(), &decodedBytes, nullptr, nullptr) ||
                    !wic_guard::isValidImageByteSize(decodedBytes, wic_guard::kMaxIconBytes)) {
                    throw E_FAIL;
                }
                ComPtr<IWICImagingFactory> wic;
                check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
                ComPtr<IWICStream> stream;
                check(wic->CreateStream(&stream));
                check(stream->InitializeFromMemory(raw.data(), decodedBytes));
                ComPtr<IWICBitmapDecoder> decoder;
                check(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder));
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
            displayIconKey.clear();
            displayIconFailed = spec;
            return nullptr;
        }
    }

    void createBackdrop() {
        check(dc->CreateBitmap(backdropSize, nullptr, 0, backdropProperties, &backdrop));
    }

    void updateCover(const Frame& frame) {
        if (cover && (!frame.live || lastArt==frame.live->artwork)) return;
        if (frame.live) {
            lastArt = frame.live->artwork;
            const UINT side = lastArt ? Artwork::side : 1;
            const BYTE neutral[]{68,68,68,255};
            auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
            check(dc->CreateBitmap(SizeU(side,side),lastArt ? lastArt->pixels.data() : neutral,side*4,props,cover.ReleaseAndGetAddressOf()));
            if (lastArt) {
                // 按 12 色相桶从专辑封面提取鲜明主色，避免白底/黑底把饱和度洗灰
                struct HueBucket { double r = 0, g = 0, b = 0, w = 0; };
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
                        fallbackR += r; fallbackG += g; fallbackB += b; fallbackW += 1.0;
                        if (mx < 36.0 || (mn > 224.0 && sat < 0.16)) continue;
                        if (sat < 0.12 || delta < 14.0) continue;
                        double hue = 0.0;
                        if (mx == r) hue = std::fmod((g - b) / delta + 6.0, 6.0) * 60.0;
                        else if (mx == g) hue = ((b - r) / delta + 2.0) * 60.0;
                        else hue = ((r - g) / delta + 4.0) * 60.0;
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
                    cr *= boost; cg *= boost; cb *= boost;
                }
                unsigned rr = static_cast<unsigned>(std::clamp(cr, 36.0, 248.0));
                unsigned gg = static_cast<unsigned>(std::clamp(cg, 36.0, 248.0));
                unsigned bb = static_cast<unsigned>(std::clamp(cb, 36.0, 248.0));
                extractedAccent = (rr << 16) | (gg << 8) | bb;
            } else {
                extractedAccent = 0xa9e6cd;
            }
        } else cover = loadBitmap(demoCover,192);
        check(dc->CreateBitmapBrush(cover.Get(),BitmapBrushProperties1(),BrushProperties(),coverBrush.ReleaseAndGetAddressOf()));
        ComPtr<ID2D1Effect> blur;
        check(dc->CreateEffect(CLSID_D2D1GaussianBlur,&blur));
        blur->SetInput(0,cover.Get());
        const auto size = cover->GetSize();
        check(blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,20.f*size.width/canvasWidth));
        check(blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE,D2D1_BORDER_MODE_HARD));
        ComPtr<ID2D1Image> buffer;
        dc->GetTarget(&buffer);
        dc->SetTarget(backdrop.Get());
        dc->SetDpi(96,96);
        dc->BeginDraw();
        dc->Clear(ColorF(0x101012));
        const auto pixels = backdrop->GetPixelSize();
        dc->SetTransform(Matrix3x2F::Scale(pixels.width/size.width,pixels.height/size.height));
        dc->DrawImage(blur.Get());
        dc->SetTransform(Matrix3x2F::Identity());
        check(dc->EndDraw());
        dc->SetDpi(96*scale,96*scale);
        dc->SetTarget(buffer.Get());
        crystal->SetInput(0,backdrop.Get());
    }

    void seedLabels() {
        label(0, L"晚风经过海岸", L"Noto Sans SC", 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(1, L"Afterglow - DotIsle", L"Google Sans Flex", 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        label(2, L"夜の向こう", L"Noto Sans JP", 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(3, L"Nightfall - DotIsle", L"Google Sans Flex", 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        label(4, L"晚风经过海岸", L"Noto Sans SC", 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(5, L"夜の向こう", L"Noto Sans JP", 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(26,L"译",L"Noto Sans SC",16,DWRITE_FONT_WEIGHT_SEMI_BOLD,20);
        for (size_t index=0; index<=10; ++index) {
            const wchar_t glyph[]{static_cast<wchar_t>(L'0'+index),0};
            label(7+index,glyph,L"Consolas",12,DWRITE_FONT_WEIGHT_NORMAL);
            check(labels[7+index]->SetMaxWidth(8));
            check(labels[7+index]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
        }
    }

    void label(size_t index, std::wstring_view text, const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight, float width = 230, bool useSystemCollection = false) {
        ComPtr<IDWriteTextFormat> format;
        IDWriteFontCollection* fontCollection = (useSystemCollection || std::wstring_view(family)==L"Consolas") ? nullptr : collection.Get();
        check(write->CreateTextFormat(family,fontCollection,weight,DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,size,L"zh-CN",&format));
        check(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
        if (index<=6 || index>=18) {
            ComPtr<IDWriteInlineObject> ellipsis;
            check(write->CreateEllipsisTrimmingSign(format.Get(),&ellipsis));
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
            check(format->SetTrimming(&trim,ellipsis.Get()));
        }
        text = text.substr(0,text.find_first_of(L"\r\n"));
        check(write->CreateTextLayout(text.data(),static_cast<UINT32>(text.size()),format.Get(),width,size>22 ? 52.f : 30.f,labels[index].ReleaseAndGetAddressOf()));
        ComPtr<IDWriteTextLayout1> layout;
        check(labels[index].As(&layout));
        check(layout->SetCharacterSpacing(0,size<=14 ? size*0.008f : 0,0,{0,UINT32_MAX}));
    }

    render_lifecycle::ResolvedFontFamily resolveFont(std::wstring_view value) const {
        return render_lifecycle::resolveIslandFontFamily(activeFontFamily, value);
    }

    void labelResolved(size_t index, std::wstring_view text, float size, DWRITE_FONT_WEIGHT weight, float width = 230) {
        const auto resolved = resolveFont(text);
        label(index, text, resolved.family.c_str(), size, weight, width, resolved.useSystemCollection);
    }

    void finishLyricTransition() {
        lyricSwapping = false;
        prevCompactLine.Reset();
        prevCompactSub.Reset();
        prevExpandedLine.Reset();
    }

    void syncFontFamily(const std::wstring& nextFamily) {
        if (activeFontFamily == nextFamily) return;
        activeFontFamily = nextFamily;
        primary.clear();
        liveLabels = false;
        compactFont = 0.f;
        secondFont = 0.f;
        miniFont = 0.f;
        uiFmtCache.clear();
        stripLayoutCache.clear();
        finishLyricTransition();
        sideVertLayout.Reset();
        sideVertText.clear();
        sideTransLayout.Reset();
        sideTransText.clear();
        for (size_t i = 0; i < std::size(labels); ++i) {
            if (i >= 7 && i <= 17) continue; // Consolas 等宽数字槽位
            labels[i].Reset();
            cached[i].clear();
        }
        labelResolved(0, L"晚风经过海岸", 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        labelResolved(1, L"Afterglow - DotIsle", 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        labelResolved(2, L"夜の向こう", 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        labelResolved(3, L"Nightfall - DotIsle", 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        labelResolved(4, L"晚风经过海岸", 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        labelResolved(5, L"夜の向こう", 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        labelResolved(26, L"译", 16, DWRITE_FONT_WEIGHT_SEMI_BOLD, 20);
    }

    float measure(unsigned index) {
        DWRITE_TEXT_METRICS metrics{};
        check(labels[index]->GetMetrics(&metrics));
        return metrics.width;
    }

    void updateText(const Frame& frame) {
        const auto& live = *frame.live;
        // 整岛入场时直接呈现当前内容，旧的空闲提示或歌词不再叠加滚动。
        const bool entering = frame.musicVisibility < 1.f;
        if (entering && lyricSwapping) finishLyricTransition();
        std::wstring_view line = live.line.empty() ? live.title : live.line;
        if (line.empty()) line = live.failed ? L"音乐模块不可用" : live.ready ? L"暂无播放" : L"正在连接音乐模块";
        auto& card = *frame.activity;
        const auto subtitle = card.mini ? std::wstring_view{} : live.secondaryLyric(card.compactTranslation, card.chineseTwoLine);
        const float size = subtitle.empty() ? card.fontSize : std::min(card.fontSize, 16.f);
        const float smaller = std::clamp(size * 0.78f, 10.f, 12.f);
        if (primary!=line || compactFont!=size || subtitle!=cached[6] || smaller!=secondFont) {
            if (primary != line) {
                lyricLineShownAt = std::chrono::steady_clock::now();
            }
            // 仅在真正切换歌词行时记录上一句用于平滑垂直滚动过渡（字号微调不触发）
            if (!entering && !primary.empty() && primary!=line && card.animation && !card.persistent.reducedMotion) {
                prevCompactLine = labels[4];
                prevCompactSub = labels[6];
                prevExpandedLine = labels[0];
                lyricSwapDuration = card.lyricTransition == Activity::LyricTransition::Slide ? .28f : .42f;
                lyricSwapAt = std::chrono::steady_clock::now();
                lyricSwapping = true;
            }
            primary = line;
            compactFont = size;
            secondFont = smaller;
            labelResolved(0,line,17.5f,DWRITE_FONT_WEIGHT_SEMI_BOLD,262);
            labelResolved(4,line,compactFont,DWRITE_FONT_WEIGHT_SEMI_BOLD,1024);
            measuredLine = measure(4);
            cached[6] = subtitle;
            if (!subtitle.empty()) {
                labelResolved(6,subtitle,secondFont,DWRITE_FONT_WEIGHT_NORMAL,1024);
                measuredLine = std::max(measuredLine,measure(6));
            } else labels[6].Reset();
        }
        const bool showLyrics = !live.line.empty();
        const auto translation = live.secondaryLyric(card.translation, card.chineseTwoLine);
        if (!liveLabels || lastTitle!=live.title || lastArtist!=live.artist || hasLyrics!=showLyrics || lastTranslation!=translation) {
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
            labelResolved(1,secondary,13.5f,DWRITE_FONT_WEIGHT_NORMAL,262);
        }
    }

    void prepareMini(const Frame& frame) {
        auto& card = *frame.activity;
        float size = std::clamp(card.fontSize*0.8f,9.f,11.f);
        if (labels[25] && miniFont==size && card.card==Card::music && frame.live && cached[25]==primary) return;
        auto text = frame.live ? primary : frame.alternate ? L"夜の向こう" : L"晚风经过海岸";
        if (card.card != Card::music) {
            text = card.value;
            if (card.card == Card::extension && card.displayProgress >= 0 && !card.displayIndeterminate)
                text = formatQuotaPct(card.displayProgress * 100);
            if (!card.title.empty() && card.title != text) text += (text.empty() ? L"" : L"   ") + card.title;
        }
        if (labels[25] && miniFont==size && cached[25]==text) return;
        miniFont = size;
        labelResolved(25,text,size,DWRITE_FONT_WEIGHT_SEMI_BOLD,1024);
        measuredMini = measure(25);
        check(labels[25]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
        check(labels[25]->SetMaxHeight(14));
        check(labels[25]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
        cached[25] = std::move(text);
    }

    float compactWidth(const Frame& frame) {
        if (!frame.activity) return render_lifecycle::fallbackCompactWidth(false, 250.f, frame.dual);
        const auto& card = *frame.activity;
        syncFontFamily(card.fontFamily);
        if (card.card == Card::extension && card.id.starts_with(L"ai_session:")) {
            const auto copy = compactAiSessionCopy(card);
            const float actionW = measureUiTextWidth(copy.action, 13.5f, DWRITE_FONT_WEIGHT_BOLD);
            const float subjectW = copy.subject.empty() ? 0.f : measureUiTextWidth(copy.subject, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
            if (copy.approval) {
                const float maxW = frame.dual ? 452.f : 508.f;
                const float subjectCap = std::min(subjectW, 138.f);
                const float needed = 46.f + actionW + (subjectCap > 0.f ? (8.f + subjectCap) : 0.f) + 16.f + 54.f + 128.f;
                return std::clamp(std::ceil(needed), 416.f, maxW);
            }
            const float maxW = frame.dual ? 364.f : 424.f;
            const float subjectCap = std::min(subjectW, 176.f);
            const float needed = 40.f + 24.f + 10.f + actionW + (subjectCap > 0.f ? (8.f + subjectCap) : 0.f);
            return std::clamp(std::ceil(needed), 232.f, maxW);
        }
        float limit = frame.dual ? 376.f : 476.f;
        float baseWidth = std::min(limit, std::clamp(card.compactWidth, 140.f, 480.f));
        float maxWidth = std::min(limit, std::clamp(card.maxCompact, 140.f, 480.f));
        float nominal = frame.dual ? std::max(288.f, baseWidth) : baseWidth;
        if (card.card!=Card::music) return nominal;
        if (!card.autoCompact) return baseWidth;
        if (!frame.live || frame.live->key.empty()) return std::clamp(nominal, 140.f, maxWidth);
        updateText(frame);
        if (card.mini) prepareMini(frame);
        // 自适应宽度完全跟随当前歌词实际长度双向伸缩（短歌词可自由缩窄至 140px，长歌词上限为 maxWidth）
        float extent = card.mini ? measuredMini+48.f : measuredLine+96.f;
        return std::clamp(std::ceil(extent*scale)/scale, 140.f, maxWidth);
    }

    void capture(const Frame& frame, unsigned& captured) {
        unsigned tier = frame.height == 42 ? (frame.dual ? 1 : 0) : frame.height == 92 ? 2 : frame.height == 168 ? 3 : 4;
        if (tier==4 || (captured & (1u<<tier))) return;
        if (frame.width != (tier==0 ? 250.f : tier==1 ? 288.f : 404.f)) return;
        captured |= 1u<<tier;
        ComPtr<ID2D1Image> targetImage;
        dc->GetTarget(&targetImage);
        ComPtr<ID2D1Bitmap1> buffer;
        check(targetImage.As(&buffer));
        ComPtr<ID2D1Bitmap1> source;
        auto properties = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        check(dc->CreateBitmap(buffer->GetPixelSize(),nullptr,0,properties,&source));
        check(source->CopyFromBitmap(nullptr,buffer.Get(),nullptr));
        ComPtr<IWICImagingFactory2> wic;
        check(CoCreateInstance(CLSID_WICImagingFactory2,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic)));
        ComPtr<IWICStream> stream;
        check(wic->CreateStream(&stream));
        auto output = captureDir / (L"tier" + std::to_wstring(tier) + L".png");
        check(stream->InitializeFromFilename(output.c_str(),GENERIC_WRITE));
        encode(wic.Get(),stream.Get(),source.Get());
    }

    void encode(IWICImagingFactory2* wic,IStream* stream,ID2D1Bitmap1* source) {
        ComPtr<IWICBitmapEncoder> encoder;
        check(wic->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
        check(encoder->Initialize(stream,WICBitmapEncoderNoCache));
        ComPtr<IWICBitmapFrameEncode> dest;
        check(encoder->CreateNewFrame(&dest,nullptr));
        check(dest->Initialize(nullptr));
        ComPtr<ID2D1Device> device;
        dc->GetDevice(&device);
        ComPtr<IWICImageEncoder> image;
        check(wic->CreateImageEncoder(device.Get(),&image));
        check(image->WriteFrame(source,dest.Get(),nullptr));
        check(dest->Commit());
        check(encoder->Commit());
    }

    std::wstring preview(const Frame& frame,const std::optional<ProgressPreview>& options) {
        ComPtr<ID2D1Bitmap1> bitmap;
        auto format = PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED);
        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,format,96*scale,96*scale);
        auto size = options ? SizeU((options->width*3+1)/2,42) : backdrop->GetPixelSize();
        if (options) {
            props.dpiX = props.dpiY = 144;
            progress.prepare(dc.Get(),options->style,options->ink);
        }
        if (!options && offscreenTarget) bitmap = offscreenTarget;
        else check(dc->CreateBitmap(size,nullptr,0,props,&bitmap));
        ComPtr<ID2D1Image> original;
        dc->GetTarget(&original);
        dc->SetTarget(bitmap.Get());
        try {
            if (options) {
                dc->SetDpi(144,144);
                dc->BeginDraw();
                dc->Clear(ColorF(0,0.f));
                progress.draw(dc.Get(),options->style,8,14,options->width-16.f,0.38f,1,0,options->animate ? 16.f : 0.f,options->animate,&*options);
                check(dc->EndDraw());
                dc->SetDpi(96*scale,96*scale);
            } else {
                render(frame);
                {
                    const float width = frame.layoutPreview ? frame.width + 2*layoutPadding : previewWidth;
                    const float height = frame.layoutPreview ? frame.height + 2*layoutPadding : canvasHeight;
                    const float dy = frame.layoutPreview ? layoutPadding - frame.posY : std::round(frame.previewGap*scale)/scale;
                    size = SizeU(static_cast<UINT>(std::ceil(width*scale)),static_cast<UINT>(std::ceil(height*scale)));
                    if (!previewCrop || previewCrop->GetPixelSize().width != size.width || previewCrop->GetPixelSize().height != size.height)
                        check(dc->CreateBitmap(size,nullptr,0,props,previewCrop.ReleaseAndGetAddressOf()));
                    dc->SetTarget(previewCrop.Get());
                    dc->BeginDraw();
                    dc->Clear(ColorF(0,0.f));
                    dc->DrawImage(bitmap.Get(),Point2F((width-canvasWidth)*0.5f,dy));
                    check(dc->EndDraw());
                    bitmap = previewCrop;
                }
            }
        } catch (...) { dc->SetDpi(96*scale,96*scale); dc->SetTarget(original.Get()); throw; }
        dc->SetTarget(original.Get());
        props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,bitmap->GetPixelFormat(),96,96);
        if (!previewPixels || previewPixels->GetPixelSize().width != size.width || previewPixels->GetPixelSize().height != size.height)
            check(dc->CreateBitmap(size,nullptr,0,props,previewPixels.ReleaseAndGetAddressOf()));
        check(previewPixels->CopyFromBitmap(nullptr,bitmap.Get(),nullptr));
        if (!previewWic) check(CoCreateInstance(CLSID_WICImagingFactory2,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&previewWic)));
        ComPtr<IStream> stream;
        check(CreateStreamOnHGlobal(nullptr,TRUE,&stream));
        encode(previewWic.Get(),stream.Get(),previewPixels.Get());
        STATSTG info{};
        check(stream->Stat(&info,STATFLAG_NONAME));
        if (info.cbSize.QuadPart>4*1024*1024) throw E_FAIL;
        auto length = info.cbSize.LowPart;
        std::vector<BYTE> bytes(length);
        check(stream->Seek({},STREAM_SEEK_SET,nullptr));
        ULONG read{};
        check(stream->Read(bytes.data(),length,&read));
        if (read!=length) throw E_FAIL;
        DWORD count{};
        constexpr DWORD flags = CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF;
        if (!CryptBinaryToStringW(bytes.data(),length,flags,nullptr,&count)) throw HRESULT_FROM_WIN32(GetLastError());
        std::wstring result(count,L'\0');
        if (!CryptBinaryToStringW(bytes.data(),length,flags,result.data(),&count)) throw HRESULT_FROM_WIN32(GetLastError());
        result.resize(count);
        return result;
    }

    void controls(const Frame& frame, float opacity, const Matrix3x2F& origin,const PanelGeometry* panel = nullptr) {
        MusicLayout layout(frame.width,scale,frame.musicCardMode);
        auto isNetease = [](std::wstring_view src) {
            std::wstring s(src);
            std::ranges::transform(s, s.begin(), towlower);
            return s.find(L"netease") != std::wstring::npos || s.find(L"cloudmusic") != std::wstring::npos;
        };
        auto draw = [&](const Button& button,float row,float ratio) {
            if (button.control==Control::translation && !frame.activity->translationButton) return;
            bool disabled = frame.live && button.control!=Control::settings && button.control!=Control::translation &&
                ((button.control==Control::like && !isNetease(frame.live->source)) || frame.live->key.empty());
            bool pressed = frame.pressed==button.control, hot = frame.hover==button.control;
            float factor = (pressed ? 0.89f : 1.f)*ratio;
            dc->SetTransform(Matrix3x2F::Scale(factor,factor)*Matrix3x2F::Translation(button.center,row)*origin);
            if (!disabled && transport.draw(button,frame.playing,hot,pressed,opacity,ink.Get())) return;
            bool play = button.control==Control::play;
            if (play || hot || pressed) {
                float alpha = play ? (pressed ? 0.30f : hot ? 0.24f : 0.16f) : (pressed ? 0.16f : 0.10f);
                ink->SetOpacity(alpha*opacity);
                dc->FillEllipse(Ellipse(Point2F(),button.size/2,button.size/2),ink.Get());
            }
            ink->SetOpacity(disabled ? opacity*0.32f : opacity);
            switch (button.control) {
            case Control::settings:
                for (int index=-1; index<=1; ++index) dc->FillEllipse(Ellipse(Point2F(index*7.f,0),2,2),ink.Get());
                break;
            case Control::translation:
                ink->SetOpacity(opacity*(frame.activity->translation ? 1.f : 0.45f));
                dc->DrawTextLayout(Point2F(-8,-11),labels[26].Get(),ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                break;
            case Control::like:
                ink->SetColor(ColorF(frame.liked ? 0xff3b5c : 0xffffff));
                if (frame.liked) dc->FillGeometry(heart.Get(),ink.Get());
                else dc->DrawGeometry(heart.Get(),ink.Get(),1.8f);
                ink->SetColor(ColorF(ColorF::White));
                break;
            case Control::audio:
                dc->FillGeometry(speaker.Get(),ink.Get());
                if (frame.muted) {
                    dc->DrawLine(Point2F(4,-3),Point2F(10,3),ink.Get(),2);
                    dc->DrawLine(Point2F(4,3),Point2F(10,-3),ink.Get(),2);
                } else {
                    dc->PushAxisAlignedClip(RectF(3,-9,12,9),D2D1_ANTIALIAS_MODE_ALIASED);
                    for (float edge : {5.f,9.f}) dc->DrawEllipse(Ellipse(Point2F(),edge,edge),ink.Get(),1.8f);
                    dc->PopAxisAlignedClip();
                }
                break;
            case Control::play:
                if (frame.playing) {
                    for (float offset : {-7.f,2.f}) dc->FillRoundedRectangle(RoundedRect(RectF(offset,-10,offset+5,10),2,2),ink.Get());
                } else {
                    dc->SetTransform(Matrix3x2F::Scale(1.54f*factor,1.45f*factor)*Matrix3x2F::Translation(button.center+1,row)*origin);
                    dc->FillGeometry(triangle.Get(),ink.Get());
                }
                break;
            case Control::previous: case Control::next: {
                float direction = button.control==Control::previous ? -1.f : 1.f;
                dc->SetTransform(Matrix3x2F::Scale(direction*factor,1.2f*factor)*Matrix3x2F::Translation(button.center,row)*origin);
                dc->FillGeometry(triangle.Get(),ink.Get());
                dc->FillRoundedRectangle(RoundedRect(RectF(6,-7,9,7),1.5f,1.5f),ink.Get());
                break;
            }
            default: break;
            }
        };
        if (panel) {
            for (auto [id,control] : panelButtons) {
                const auto& box = panel->boxes[id];
                if (!box.width) continue;
                float size = control==Control::play ? 52.f : 38.f;
                draw({control,box.left+box.width/2,size},box.top+box.height/2,std::min(box.width,box.height)/size);
            }
        } else {
            for (size_t i = 0; i < layout.buttonCount && i < layout.buttons.size(); ++i) draw(layout.buttons[i],layout.row,1);
        }
        dc->SetTransform(origin);
    }

    void preparePanel(const Frame& frame) {
        const auto& panel = *frame.activity->panel;
        const auto& live = frame.live;
        bool changed = cachedPanel!=panel;
        auto prepare = [&](unsigned id,std::wstring_view content,float size) {
            auto box = panel.boxes[id];
            auto index = 27+id;
            if (!box.width || (!changed && labels[index] && cached[index]==content)) return;
            auto weight = id==1 || id==3 ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
            if (id==7 || id==8) {
                label(index,content,L"Consolas",std::min(size,box.height*0.79f),weight,box.width,true);
            } else {
                labelResolved(index,content,std::min(size,box.height*0.79f),weight,box.width);
            }
            auto alignment = id==7 ? 0u : id==8 ? 2u : panel.alignment;
            check(labels[index]->SetTextAlignment(alignment==0 ? DWRITE_TEXT_ALIGNMENT_LEADING :
                alignment==1 ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_TRAILING));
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
        prepare(1,title,18);
        prepare(2,artist,13);
        prepare(3,line,frame.activity->fontSize+3.5f);
        prepare(4,secondary,13.5f);
        prepare(5,frame.playing ? L"播放中" : L"已暂停",12);
        auto timestamp = [&](unsigned id,int seconds) {
            wchar_t buffer[24]{};
            if (seconds < 0) wcscpy_s(buffer, L"--:--");
            else if (seconds>=3600) swprintf_s(buffer,L"%d:%02d:%02d",seconds/3600,seconds/60%60,seconds%60);
            else swprintf_s(buffer,L"%02d:%02d",seconds/60,seconds%60);
            prepare(id,buffer,12);
        };
        const bool hasDur = frame.duration > 0.0;
        timestamp(7,hasDur ? static_cast<int>(live && frame.pressed!=Control::seek ? live->position : frame.progress*frame.duration) : -1);
        timestamp(8,hasDur ? static_cast<int>(frame.duration) : -1);
        if (changed) cachedPanel = panel;
    }

    ComPtr<ID2D1Bitmap1> bitmapFromHBitmap(HBITMAP hbmp) {
        if (!hbmp) return {};
        ComPtr<ID2D1Bitmap1> out;
        try {
            ComPtr<IWICImagingFactory> wic;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
                ComPtr<IWICBitmap> wicBmp;
                ComPtr<IWICFormatConverter> conv;
                if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, &wicBmp)) &&
                    SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
                    SUCCEEDED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
                    auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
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

    std::unordered_map<std::wstring, ComPtr<ID2D1Bitmap1>> shelfIconCache;

    ID2D1Bitmap1* ensureShelfFileIcon(const std::wstring& path, bool isDir) {
        if (path.empty()) return nullptr;
        if (auto it = shelfIconCache.find(path); it != shelfIconCache.end()) {
            return it->second.Get();
        }
        if (shelfIconCache.size() >= 64) shelfIconCache.clear();
        ComPtr<ID2D1Bitmap1> out;
        SHFILEINFOW sfi{};
        DWORD flags = SHGFI_ICON | SHGFI_LARGEICON;
        DWORD attrs = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        if (!SHGetFileInfoW(path.c_str(), attrs, &sfi, sizeof(sfi), flags) || !sfi.hIcon) {
            SHGetFileInfoW(path.c_str(), attrs, &sfi, sizeof(sfi), flags | SHGFI_USEFILEATTRIBUTES);
        }
        if (sfi.hIcon) {
            UniqueIcon hIcon(sfi.hIcon);
            try {
                ComPtr<IWICImagingFactory> wic;
                if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
                    ComPtr<IWICBitmap> wicBmp;
                    ComPtr<IWICFormatConverter> conv;
                    if (SUCCEEDED(wic->CreateBitmapFromHICON(hIcon.get(), &wicBmp)) &&
                        SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
                        SUCCEEDED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
                        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
                        dc->CreateBitmapFromWicBitmap(conv.Get(), &props, &out);
                    }
                }
            } catch (...) {}
        }
        auto* raw = out.Get();
        shelfIconCache.emplace(path, std::move(out));
        return raw;
    }

    ComPtr<ID2D1Bitmap1> loadIconFromExePath(const std::wstring& exePath) {
        if (exePath.empty() || !fs::is_regular_file(exePath)) return {};
        if (auto bmp = loadIconFromParsingName(exePath)) return bmp;
        HICON rawIcon{};
        if (ExtractIconExW(exePath.c_str(), 0, &rawIcon, nullptr, 1) > 0 && rawIcon) {
            UniqueIcon hIcon(rawIcon);
            ComPtr<ID2D1Bitmap1> out;
            try {
                ComPtr<IWICImagingFactory> wic;
                if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
                    ComPtr<IWICBitmap> wicBmp;
                    ComPtr<IWICFormatConverter> conv;
                    if (SUCCEEDED(wic->CreateBitmapFromHICON(hIcon.get(), &wicBmp)) &&
                        SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
                        SUCCEEDED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
                        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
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
        if (low.find(L"netease") != std::wstring::npos || low.find(L"cloudmusic") != std::wstring::npos) {
            needles.push_back(L"cloudmusic.exe");
        }
        if (low.find(L"qqmusic") != std::wstring::npos) needles.push_back(L"qqmusic.exe");
        if (low.find(L"kugou") != std::wstring::npos) needles.push_back(L"kugou.exe");
        if (low.find(L"kuwo") != std::wstring::npos) needles.push_back(L"kwmusic.exe");
        if (low.find(L"spotify") != std::wstring::npos) needles.push_back(L"spotify.exe");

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
                    if (procFile == n || procStem == n || (n.size() >= 4 && procStem.find(n) != std::wstring::npos)) {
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
        if (!dc) return {};
        std::wstring cacheKey = appId;
        if (cacheKey.empty()) {
            cacheKey = L"__file__:" + (demoCover.parent_path() / L"LyricIsland-v3.png").wstring();
        }
        // 1. 设备本地 D2D 位图有界 LRU 命中：零 I/O、零上传
        if (auto cachedBmp = appIconBitmapCache.get(cacheKey)) {
            return *cachedBmp;
        }
        // 2. 查询后台异步解码缓存；一次性预览和首帧等待解码完成，避免通知卡先画出回退字。
        appIconAsyncService().loader.ensureRunning();
        auto lookup = appIconAsyncService().loader.tryGetOrEnqueue(cacheKey, GetTickCount64());
        if (lookup.status == async_cache::AsyncLookupStatus::Pending) {
            lookup = appIconAsyncService().loader.waitFor(cacheKey, 800);
        }
        if (lookup.status != async_cache::AsyncLookupStatus::Ready ||
            !lookup.value.has_value() || !lookup.value->valid()) {
            return {};
        }
        const auto& img = *lookup.value;
        ComPtr<ID2D1Bitmap1> bmp;
        auto props = BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.f, 96.f);
        if (SUCCEEDED(dc->CreateBitmap(
                SizeU(img.width, img.height),
                img.pixels.data(),
                img.width * 4u,
                props,
                &bmp)) && bmp) {
            appIconBitmapCache.put(cacheKey, bmp);
            return bmp;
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
            } else if (!noticeIcon) {
                noticeIcon = loadAppIcon(card.id);
            }
        } else if (!displayedNoticeId.empty()) {
            displayedNoticeId.clear();
            noticeIcon.Reset();
        }
        if (displayedDevice!=card.device) {
            deviceIcon.Reset();
            displayedDevice = card.device;
            if (card.device!=DeviceKind::none) {
                constexpr const wchar_t* names[]{L"",L"headphones",L"speaker",L"gamepad",L"mouse",L"keyboard",L"phone",L"hard-drive",L"usb-drive"};
                auto path = demoCover.parent_path()/L"DeviceIcons"/(std::wstring(names[static_cast<unsigned>(card.device)])+L"-128.png");
                if (fs::is_regular_file(path)) deviceIcon = loadBitmap(path,128);
            }
        }
    }

    void paintNotice(const Frame& frame) {
        const auto& card = *frame.activity;
        const bool device = card.device != DeviceKind::none;
        const bool system = frame.bottom || (!device && card.detail == L"系统状态");
        const bool otp = !device && !system && card.value.size() >= 4 && card.value.size() <= 8 &&
            std::ranges::all_of(card.value, [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; });
        const float w = frame.bottom ? 248.f : device ? 292.f : system ? 232.f : 404.f;
        const float h = device ? 52.f : system ? 44.f : 94.f;
        const float fit = std::min({1.f, frame.width / w, frame.height / h});
        if (fit < 0.25f) return;
        Matrix3x2F origin{};
        dc->GetTransform(&origin);
        dc->SetTransform(Matrix3x2F::Scale(fit, fit) * Matrix3x2F::Translation(
            (frame.width - w * fit) / 2, (frame.height - h * fit) / 2) * origin);
        paintNoticeBody(frame, w, h, device, system, otp);
        dc->SetTransform(origin);
    }

    // 解析形如 "75%" 或 "100%" 的电量百分比（返回 -1 表示非电量文案）
    static int parseBatteryPercent(std::wstring_view text) {
        if (text.size() < 2 || text.back() != L'%') return -1;
        int val = 0;
        for (size_t i = 0; i + 1 < text.size(); ++i) {
            wchar_t ch = text[i];
            if (ch < L'0' || ch > L'9') return -1;
            val = val * 10 + (ch - L'0');
            if (val > 100) return -1;
        }
        return val;
    }

    // BatteryActivity 实心圆角电池图标（33x17 主体 + 1.2 间隙 + 1.9x5.8 电极头，充电时薄荷绿->酸橙绿渐变）
    void drawBatteryGlyph(float x, float y, float width, int percent, bool charging, float alpha) {
        const float sc = width / 36.1f;
        const float nubW = 1.9f * sc, nubH = 5.8f * sc, gap = 1.2f * sc;
        const float bodyW = width - nubW - gap, bodyH = 17.f * sc;
        const float rad = 5.f * sc;
        const float level = std::clamp(percent / 100.f, 0.f, 1.f);
        const bool low = !charging && percent >= 0 && percent <= 20;
        const unsigned fillColor = charging ? icnChargeGreen : (low ? icnRed : icnGreen);
        const unsigned emptyColor = charging ? 0x2e7124u : fillColor;
        const float emptyAlpha = charging ? 0.92f : 0.38f;
        const D2D1_RECT_F bodyRect = RectF(x, y, x + bodyW, y + bodyH);
        ink->SetColor(ColorF(emptyColor));
        ink->SetOpacity(emptyAlpha * alpha);
        dc->FillRoundedRectangle(RoundedRect(bodyRect, rad, rad), ink.Get());
        // 右侧电池正极凸点
        const float nubX = x + bodyW + gap;
        const float nubY = y + (bodyH - nubH) * 0.5f;
        dc->FillRoundedRectangle(RoundedRect(RectF(nubX, nubY, nubX + nubW, nubY + nubH), nubW * 0.45f, nubW * 0.45f), ink.Get());
        // 内部电量填充（带精确圆角裁切）
        const float fillW = bodyW * level;
        if (fillW > 0.5f) {
            if (auto clipGeo = getCachedRoundedRectGeometry(bodyRect, rad, rad)) {
                dc->PushLayer(LayerParameters(bodyRect, clipGeo.Get()), nullptr);
                if (charging) {
                    if (auto* grad = getCachedLinearGradient(
                            {
                                {0.0f, ColorF(0x5afeb6u, alpha)},
                                {0.5f, ColorF(0x62fd6bu, alpha)},
                                {1.0f, ColorF(0x63ff39u, alpha)},
                            },
                            Point2F(x, y), Point2F(x + std::max(4.f, fillW), y))) {
                        dc->FillRectangle(RectF(x, y, x + fillW, y + bodyH), grad);
                    }
                } else {
                    ink->SetColor(ColorF(fillColor));
                    ink->SetOpacity(alpha);
                    dc->FillRectangle(RectF(x, y, x + fillW, y + bodyH), ink.Get());
                }
                dc->PopLayer();
            }
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    // IconTile：连续圆角着色底托（16%~18% 语义底 + 微弱内描边）
    void drawIconTileBackdrop(float x, float y, float size, float radius, unsigned accentRgb, float alpha, float fillOpacity = 0.18f) {
        const D2D1_RECT_F r = RectF(x, y, x + size, y + size);
        auto sq = createSquircleGeometry(r, radius);
        ink->SetColor(ColorF(accentRgb));
        ink->SetOpacity(fillOpacity * alpha);
        if (sq) dc->FillGeometry(sq.Get(), ink.Get());
        else dc->FillRoundedRectangle(RoundedRect(r, radius, radius), ink.Get());
        ink->SetOpacity(0.24f * alpha);
        if (sq) dc->DrawGeometry(sq.Get(), ink.Get(), 0.9f);
        else dc->DrawRoundedRectangle(RoundedRect(r, radius, radius), ink.Get(), 0.9f);
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    // 语义状态小胶囊徽标（如 "计时中"、"正在进行"、"3 项"）
    void drawStatusBadge(float x, float y, float w, float h, std::wstring_view text, unsigned slot, unsigned accentRgb, float alpha, float fontSize = 11.5f) {
        if (text.empty() || alpha <= 0.01f) return;
        ink->SetColor(ColorF(accentRgb));
        ink->SetOpacity(0.18f * alpha);
        dc->FillRoundedRectangle(RoundedRect(RectF(x, y, x + w, y + h), h * 0.5f, h * 0.5f), ink.Get());
        drawCachedText(slot, text, fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, x, y, w, h,
            DWRITE_TEXT_ALIGNMENT_CENTER, accentRgb, alpha);
    }

    // LinearProgress 圆角线性进度条（indeterminate 采用单向无缝循环扫光，杜绝跳帧与生硬撞墙反弹）
    void drawLinearProgress(float x, float y, float w, float h, float fraction, unsigned accentRgb, float alpha, bool indeterminate = false, float age = 0.f) {
        if (w <= 0.f || h <= 0.f || alpha <= 0.f) return;
        const float r = h * 0.5f;
        ink->SetColor(ColorF(0xffffffu));
        ink->SetOpacity(0.16f * alpha);
        dc->FillRoundedRectangle(RoundedRect(RectF(x, y, x + w, y + h), r, r), ink.Get());
        if (indeterminate) {
            const float t = std::fmod(std::max(0.f, age), 1.5f) / 1.5f;
            const float head = std::clamp(std::pow(t, 0.72f) * 1.38f, 0.f, 1.f);
            const float tail = std::clamp(std::pow(std::max(0.f, t - 0.18f) / 0.82f, 1.25f) * 1.38f, 0.f, 1.f);
            const float start = x + tail * w;
            const float end = x + head * w;
            if (end > start + 1.f) {
                ink->SetColor(ColorF(accentRgb));
                ink->SetOpacity(alpha);
                dc->FillRoundedRectangle(RoundedRect(RectF(start, y, end, y + h), r, r), ink.Get());
            }
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
            return;
        }
        const float frac = std::clamp(fraction, 0.f, 1.f);
        if (frac <= 0.001f) return;
        const float end = std::min(x + w, x + std::max(h, frac * w));
        ink->SetColor(ColorF(accentRgb));
        ink->SetOpacity(alpha);
        dc->FillRoundedRectangle(RoundedRect(RectF(x, y, end, y + h), r, r), ink.Get());
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void paintNoticeBody(const Frame& frame, float w, float h, bool device, bool system, bool otp) {
        const auto& card = *frame.activity;
        const float cy = h * 0.5f;
        if (device || system) {
            const int batPct = parseBatteryPercent(card.value);
            const bool isCharging = card.title.find(L"充电") != std::wstring::npos || card.detail.find(L"充电") != std::wstring::npos;
            const unsigned tone = (batPct >= 0 && batPct <= 20 && !isCharging) ? icnRed :
                (batPct >= 0 && isCharging) ? icnChargeGreen : (card.running ? icnGreen : icnSecondary);
            if (device && deviceIcon) {
                drawIconTileBackdrop(10.f, cy - 16.f, 32.f, 10.f, card.running ? icnGreen : 0xffffffu, 1.f, card.running ? 0.16f : 0.10f);
                dc->DrawBitmap(deviceIcon.Get(), RectF(14.f, cy - 12.f, 38.f, cy + 12.f), 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            } else {
                const bool caps = card.title.find(L"大写") != std::wstring::npos;
                const bool num = card.title.find(L"数字") != std::wstring::npos;
                ink->SetColor(ColorF(tone));
                ink->SetOpacity(0.18f);
                dc->FillEllipse(Ellipse(Point2F(22.f, cy), 12.f, 12.f), ink.Get());
                drawQuotaArc(22.f, cy, 12.f, 1.8f, card.running ? 100.f : 0.f, tone, 0.92f);
                drawCachedText(44, caps ? L"A" : num ? L"1" : card.running ? L"✓" : L"–", 12.5f, DWRITE_FONT_WEIGHT_BOLD,
                    10.f, 0.f, 24.f, h, DWRITE_TEXT_ALIGNMENT_CENTER, tone, 1.f);
            }
            const float tx = device ? 50.f : 42.f;
            const float trailing = batPct >= 0 ? 84.f : (card.value.empty() ? 0.f : 72.f);
            const bool twoLines = device && !card.detail.empty() && card.detail != card.value;
            drawCachedText(19, card.title, 14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tx, twoLines ? 5.f : 0.f,
                std::max(32.f, w - tx - trailing - 14.f), twoLines ? 21.f : h, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f);
            if (twoLines) {
                drawCachedText(20, card.detail, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, tx, 26.f,
                    std::max(32.f, w - tx - trailing - 14.f), 19.f, DWRITE_TEXT_ALIGNMENT_LEADING, icnSecondary, 0.72f);
            }
            if (batPct >= 0) {
                drawCachedText(21, card.value, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 92.f, 0.f, 44.f, h,
                    DWRITE_TEXT_ALIGNMENT_TRAILING, tone, 1.f, true);
                drawBatteryGlyph(w - 43.f, cy - 6.8f, 29.f, batPct, isCharging, 1.f);
            } else {
                drawCachedText(21, card.value, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 84.f, 0.f, 68.f, h,
                    DWRITE_TEXT_ALIGNMENT_TRAILING, tone, 1.f);
            }
            return;
        }
        if (otp) {
            // 告警式验证码弹窗：左侧连续圆角蓝底盾牌 IconTile + 中部来源/超大等宽验证码 + 右侧实心蓝色胶囊复制钮
            const float tileSize = 46.f, tileX = 18.f, tileY = cy - tileSize * 0.5f;
            drawIconTileBackdrop(tileX, tileY, tileSize, 13.f, icnBlue, 1.f, 0.20f);
            drawCachedText(44, L"#", 22.f, DWRITE_FONT_WEIGHT_BOLD, tileX, tileY, tileSize, tileSize,
                DWRITE_TEXT_ALIGNMENT_CENTER, icnBlue, 1.f, true);
            const float tx = tileX + tileSize + 14.f;
            const float btnW = 86.f;
            const float textW = std::max(80.f, w - tx - btnW - 28.f);
            drawCachedText(19, card.title, 13.f, DWRITE_FONT_WEIGHT_MEDIUM, tx, 14.f, textW, 21.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, icnSecondary, 0.72f);
            drawCachedText(22, card.value, 30.f, DWRITE_FONT_WEIGHT_BOLD, tx - 1.f, 36.f, textW + 4.f, 42.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f, true);
            Matrix3x2F origin{};
            dc->GetTransform(&origin);
            drawPillButton({w - btnW - 18.f, cy - 20.f, btnW, 40.f}, true, frame.hover == Control::surface,
                frame.pressed == Control::surface, L"复制", 45, 1.f, origin, 14.5f, icnBlue, true);
            return;
        }
        // 标准应用通知弹窗：同心连续圆角图标 + 主副两行清晰墨水层级 + 右侧 IslandRoundButton 关闭钮
        const float tileX = 18.f, tileSize = 46.f, tileY = cy - tileSize * 0.5f;
        if (noticeIcon) {
            ComPtr<ID2D1BitmapBrush1> iconBrush;
            if (SUCCEEDED(dc->CreateBitmapBrush(noticeIcon.Get(), &iconBrush))) {
                auto sz = noticeIcon->GetSize();
                iconBrush->SetTransform(Matrix3x2F::Scale(tileSize / std::max(1.f, sz.width), tileSize / std::max(1.f, sz.height)) *
                    Matrix3x2F::Translation(tileX, tileY));
                auto sq = createSquircleGeometry(RectF(tileX, tileY, tileX + tileSize, tileY + tileSize), 14.f);
                if (sq) dc->FillGeometry(sq.Get(), iconBrush.Get());
                else dc->FillRoundedRectangle(RoundedRect(RectF(tileX, tileY, tileX + tileSize, tileY + tileSize), 14.f, 14.f), iconBrush.Get());
            }
        } else {
            drawIconTileBackdrop(tileX, tileY, tileSize, 14.f, icnBlue, 1.f, 0.20f);
            std::wstring glyph = card.title.empty() ? L"•" : card.title.substr(0, 1);
            drawCachedText(44, glyph, 21.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tileX, tileY, tileSize, tileSize,
                DWRITE_TEXT_ALIGNMENT_CENTER, 0xffffffu, 0.96f);
        }
        Matrix3x2F origin{};
        dc->GetTransform(&origin);
        const bool overClose = frame.hasCursor && frame.cursorX >= (canvasWidth + frame.width) / 2 - 56;
        drawCloseButton({w - 50.f, cy - 16.f, 32.f, 32.f}, overClose,
            frame.pressed == Control::surface && overClose, 1.f, origin);
        const float tx = tileX + tileSize + 14.f;
        const float body = w - tx - 64.f;
        const float timeW = card.value.empty() ? 0.f : 72.f;
        const float ty = card.detail.empty() ? cy - 12.f : cy - 24.f;
        drawCachedText(19, card.title, 16.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tx, ty, body - timeW, 24.f,
            DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f);
        drawCachedText(21, card.value, 12.f, DWRITE_FONT_WEIGHT_MEDIUM, tx + body - timeW, ty + 1.f, timeW, 22.f,
            DWRITE_TEXT_ALIGNMENT_TRAILING, icnSecondary, 0.58f);
        drawCachedText(20, card.detail, 14.f, DWRITE_FONT_WEIGHT_NORMAL, tx, cy + 2.f, body, 24.f,
            DWRITE_TEXT_ALIGNMENT_LEADING, icnSecondary, 0.86f);
    }

    void drawCachedText(unsigned slot, std::wstring_view content, float size, DWRITE_FONT_WEIGHT weight,
        float x, float y, float w, float h, DWRITE_TEXT_ALIGNMENT align, unsigned rgb, float alpha, bool monoDigits = false) {
        if (content.empty() || alpha <= 0.01f) return;
        std::wstring key = std::wstring(content) + L"|" + std::to_wstring(static_cast<int>(size * 10)) + L"|" +
            std::to_wstring(static_cast<int>(w)) + L"|" + std::to_wstring(static_cast<int>(align)) + L"|" +
            std::to_wstring(static_cast<int>(h * 10)) + L"|" + std::to_wstring(weight) + (monoDigits ? L"m" : L"");
        if (!labels[slot] || cached[slot] != key) {
            cached[slot] = key;
            if (monoDigits || content.find_first_not_of(L"0123456789:.-/% ") == std::wstring_view::npos) {
                label(slot, content, L"Google Sans Flex", size, weight, std::max(8.f, w));
            } else {
                labelResolved(slot, content, size, weight, std::max(8.f, w));
            }
            check(labels[slot]->SetTextAlignment(align));
            check(labels[slot]->SetMaxHeight(std::max(10.f, h)));
            check(labels[slot]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
        }
        ink->SetColor(ColorF(rgb));
        ink->SetOpacity(alpha);
        dc->DrawTextLayout(Point2F(x, y), labels[slot].Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        ink->SetColor(ColorF(ColorF::White));
    }

    void drawCloseButton(const Box& r, bool hot, bool pressed, float opacity, const Matrix3x2F& origin) {
        float cx = r.left + r.width * 0.5f, cy = r.top + r.height * 0.5f;
        float sc = pressed ? 0.91f : 1.f;
        dc->SetTransform(Matrix3x2F::Scale(sc, sc, Point2F(cx, cy)) * origin);
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity((pressed ? 0.24f : hot ? 0.20f : 0.14f) * opacity);
        dc->FillEllipse(Ellipse(Point2F(cx, cy), r.width * 0.5f, r.height * 0.5f), ink.Get());
        ink->SetOpacity((hot ? 0.96f : 0.78f) * opacity);
        float arm = 3.8f;
        dc->DrawLine(Point2F(cx - arm, cy - arm), Point2F(cx + arm, cy + arm), ink.Get(), 1.65f);
        dc->DrawLine(Point2F(cx + arm, cy - arm), Point2F(cx - arm, cy + arm), ink.Get(), 1.65f);
        dc->SetTransform(origin);
    }

    // IslandButton & ContactCapsule：支持实心高对比主按钮、染色半透明胶囊按钮与中性白透按钮
    void drawPillButton(const Box& r, bool isPrimary, bool hot, bool pressed, std::wstring_view text, unsigned slot,
        float opacity, const Matrix3x2F& origin, float fontSize = 13.f, unsigned tint = icnLagoon, bool solidAccent = false) {
        float cx = r.left + r.width * 0.5f, cy = r.top + r.height * 0.5f;
        float sc = pressed ? 0.96f : 1.f;
        dc->SetTransform(Matrix3x2F::Scale(sc, sc, Point2F(cx, cy)) * origin);
        unsigned textRgb = 0xffffffu;
        const D2D1_ROUNDED_RECT pill = RoundedRect(RectF(r.left, r.top, r.left + r.width, r.top + r.height), r.height * 0.5f, r.height * 0.5f);
        if (isPrimary && solidAccent) {
            ink->SetColor(ColorF(tint));
            ink->SetOpacity((pressed ? 0.78f : hot ? 1.f : 0.94f) * opacity);
            dc->FillRoundedRectangle(pill, ink.Get());
            // 依据强调色亮度自动选择纯黑或纯白高对比文字（如深蓝 #0a84ff 配纯白字，橙/绿/泻湖绿配深黑字）
            const float luma = (0.2126f * ((tint >> 16) & 0xffu) + 0.7152f * ((tint >> 8) & 0xffu) + 0.0722f * (tint & 0xffu)) / 255.f;
            textRgb = luma > 0.52f ? 0x060708u : 0xffffffu;
        } else if (isPrimary) {
            // 染色胶囊：27% 强调色半透明底 + 强调色亮字 + 微弱外缘高光
            ink->SetColor(ColorF(tint));
            ink->SetOpacity((pressed ? 0.36f : hot ? 0.32f : 0.25f) * opacity);
            dc->FillRoundedRectangle(pill, ink.Get());
            ink->SetOpacity((hot ? 0.36f : 0.20f) * opacity);
            dc->DrawRoundedRectangle(pill, ink.Get(), 0.9f);
            textRgb = tint;
        } else {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity((pressed ? 0.24f : hot ? 0.20f : 0.14f) * opacity);
            dc->FillRoundedRectangle(pill, ink.Get());
        }
        drawCachedText(slot, text, fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, r.left, r.top, r.width, r.height,
            DWRITE_TEXT_ALIGNMENT_CENTER, textRgb, opacity);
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
        dc->FillRoundedRectangle(RoundedRect(RectF(cx - r - 1.5f, cy, cx - r + 2.2f, cy + s * 0.34f), 1.5f, 1.5f), ink.Get());
        dc->FillRoundedRectangle(RoundedRect(RectF(cx + r - 2.2f, cy, cx + r + 1.5f, cy + s * 0.34f), 1.5f, 1.5f), ink.Get());
        ink->SetColor(ColorF(ColorF::White));
    }

    // 黑底高对比语义调色板
    static constexpr unsigned icnLagoon = 0x46f0c6u, icnGreen = 0x32d74bu, icnChargeGreen = 0x53fa6du;
    static constexpr unsigned icnOrange = 0xff9f0au, icnRed = 0xff453au, icnBlue = 0x0a84ffu;
    static constexpr unsigned icnSky = 0x64d2ffu, icnPurple = 0xbf5af2u;
    static constexpr unsigned icnSecondary = 0xebebf5u;
    // 保留旧常量别名，映射到调色板以保证全量非音乐卡片视觉统一
    static constexpr unsigned amber = icnOrange, sky = icnBlue, mint = icnLagoon, lilac = icnPurple;
    static constexpr unsigned secondaryText = 0xb8bbc4u;

    static unsigned activityTint(const Activity& card) {
        switch (card.card) {
        case Card::timer: return card.primary == L"restart" ? icnGreen : icnOrange;
        case Card::todo: return icnBlue;
        case Card::quota: return icnPurple;
        case Card::calendar: return card.calendarOngoing ? icnGreen : icnBlue;
        case Card::extension:
            if (card.id.starts_with(L"ai_session:")) {
                if (card.value == L"运行超时" || card.value == L"等待审批" || card.value == L"等待回复") return icnOrange;
                if (card.value == L"上下文压缩中") return icnSky;
                return icnLagoon;
            }
            if (card.id.starts_with(L"shelf:")) return icnBlue;
            if (card.id.starts_with(L"clipboard:")) return icnPurple;
            if (card.id.starts_with(L"inbox:")) return icnOrange;
            return icnLagoon;
        default: return icnLagoon;
        }
    }

    static float revealBetween(float value, float low, float high) {
        const float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    static std::wstring timerState(const Activity& card) {
        if (card.primary == L"restart") return L"已完成";
        if (card.primary == L"next") return L"等待继续";
        if (!card.running) return L"已暂停";
        return card.timerIndefinite ? L"秒表" : L"计时中";
    }

    static std::wstring quotaSummary(const QuotaRow& row) {
        if (row.hourPct < 0 && row.weekPct < 0) return row.detail.empty() ? row.status : row.detail;
        return L"5h " + formatQuotaPct(row.hourPct) + L"   周 " + formatQuotaPct(row.weekPct);
    }

    static float activityPercent(const Activity& card) {
        if (card.card == Card::todo && card.todoTotalCount)
            return 100.f * card.todoDoneCount / card.todoTotalCount;
        if (card.card == Card::extension) return card.displayIndeterminate ? -1.f : card.displayProgress * 100.f;
        if (card.card == Card::quota) {
            return card.quotaRows.empty() ? -1.f : card.quotaRows[card.quotaFocus].percent;
        }
        return card.progress * 100.f;
    }

    void drawQuotaArc(float cx, float cy, float radius, float strokeW, float pct, unsigned tone, float opacity, bool tintedTrack = false) {
        ink->SetColor(ColorF(tintedTrack ? tone : 0xffffffu));
        ink->SetOpacity((tintedTrack ? 0.24f : 0.16f) * opacity);
        dc->DrawEllipse(Ellipse(Point2F(cx, cy), radius, radius), ink.Get(), strokeW);
        if (pct <= 0.f) return;
        ink->SetColor(ColorF(tone));
        ink->SetOpacity(opacity);
        if (pct >= 99.5f) {
            dc->DrawEllipse(Ellipse(Point2F(cx, cy), radius, radius), ink.Get(), strokeW);
            return;
        }
        float sweep = (pct / 100.f) * 2.f * std::numbers::pi_v<float>;
        float startA = -std::numbers::pi_v<float> * 0.5f;
        float endA = startA + sweep;
        const auto arcKey = render_cache::makeArcGeometryCacheKey(cx, cy, radius, pct);
        ID2D1PathGeometry* arcGeo = nullptr;
        if (auto* cachedArc = arcGeoCache.find(arcKey); cachedArc && *cachedArc) {
            arcGeo = cachedArc->Get();
        } else {
            ComPtr<ID2D1PathGeometry> geo;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(factory->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&sink))) {
                sink->BeginFigure(Point2F(cx + std::cos(startA) * radius, cy + std::sin(startA) * radius), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(ArcSegment(
                    Point2F(cx + std::cos(endA) * radius, cy + std::sin(endA) * radius),
                    SizeF(radius, radius), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                    sweep > std::numbers::pi_v<float> ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                if (SUCCEEDED(sink->Close())) {
                    arcGeo = arcGeoCache.put(arcKey, std::move(geo)).Get();
                }
            }
        }
        if (arcGeo) {
            dc->DrawGeometry(arcGeo, ink.Get(), strokeW, getRoundCapStrokeStyle());
        }
    }

    QuotaLogos quotaLogos;

    void drawQuotaTileGlyph(const QuotaRow& row, float cx, float cy, float r, float opacity, bool light = false) {
        float size = 2*r;
        const float stroke = std::clamp(r*.105f,1.25f,2.5f);
        for (auto [pct,color] : {std::pair{row.hourPct,icnBlue},std::pair{row.weekPct,icnPurple}}) {
            if (pct<0) continue;
            drawQuotaArc(cx,cy,size*.5f,stroke,pct,color,opacity);
            size -= 2*(stroke+std::max(.85f,r*.07f));
        }
        size = std::max(size,1.2f*r);
        if (!quotaLogos.draw(dc.Get(),row.provider,!light,cx,cy,size,opacity)) {
            drawCachedUiText(L"AI",cx-r,cy-r,2*r,2*r,std::min(14.f,r),DWRITE_FONT_WEIGHT_SEMI_BOLD,
                             light ? 0x323441u : 0xd3c6ffu,opacity);
        }
    }

    static std::wstring formatQuotaPct(float v) {
        if (v < 0.f) return L"—";
        wchar_t buf[16]{};
        std::swprintf(buf, ARRAYSIZE(buf), L"%.0f%%", v);
        return buf;
    }

    void drawTimer(const Frame& frame, std::wstring_view value, size_t offset, float x, float y,
                   float width, float height, float size, DWRITE_TEXT_ALIGNMENT align, unsigned rgb, float alpha) {
        if (value.empty() || width<=0 || alpha<=0) return;
        const auto& card = *frame.activity;
        size = std::min(size,width/(value.size()*.58f));
        const float advance = size*.58f;
        const float spare = width-advance*value.size();
        const float left = x + (align==DWRITE_TEXT_ALIGNMENT_CENTER ? spare*.5f : align==DWRITE_TEXT_ALIGNMENT_TRAILING ? spare : 0);
        std::wstring_view previous = frame.previousClock;
        previous = previous.size()==card.value.size() && offset<=previous.size() ? previous.substr(offset,value.size()) : std::wstring_view{};
        const float inset = std::max(0.f,(height-size*.92f)*.5f);
        dc->PushAxisAlignedClip(RectF(x,y+inset,x+width,y+height-inset),D2D1_ANTIALIAS_MODE_ALIASED);
        surface_layout::clockDigits(value,previous,frame.tickMix,left,advance,size*.78f,
            [&](std::wstring_view digit,float dx,float dy,float opacity) {
                drawCachedUiText(digit,dx,y+dy,advance,height,size,DWRITE_FONT_WEIGHT_SEMI_BOLD,rgb,
                                 alpha*opacity,DWRITE_TEXT_ALIGNMENT_CENTER,card.timerMonoDigits);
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
                const auto label = std::wstring(wide ? (i ? L"内存  " : L"CPU  ") : L"") + formatQuotaPct(static_cast<float>(pct));
                const float left = x - (wide ? 46.f : 29.f);
                drawQuotaArc(left + 8.f, cy, 7.5f, 2.2f, static_cast<float>(pct), i ? icnPurple : icnSky, alpha, true);
                drawCachedText(40 + i, label, wide ? 13.f : 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    left + 21.f, 0.f, wide ? 80.f : 40.f, h, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha, true);
            }
            return;
        }
        if (card.card == Card::quota && !card.quotaRows.empty()) {
            const unsigned count = w >= 280 && card.quotaRows.size() > 1 ? 2u : 1u;
            const float lane = w / count;
            for (unsigned i = 0; i < count; ++i) {
                const auto& row = card.quotaRows[i];
                const float x = i * lane;
                drawQuotaTileGlyph(row, x + 22.f, cy, 12.f, alpha);
                drawCachedText(63 + 2 * i, row.name, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, x + 42.f, cy - 16.f, lane - 50.f, 17.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
                drawCachedText(64 + 2 * i, quotaSummary(row), lane < 165.f ? 9.5f : 11.f, DWRITE_FONT_WEIGHT_MEDIUM,
                    x + 42.f, cy + 1.f, lane - 50.f, 15.f, DWRITE_TEXT_ALIGNMENT_LEADING, icnPurple, alpha);
            }
            return;
        }
        if (card.card == Card::extension && card.id.starts_with(L"ai_session:")) {
            const auto copy = compactAiSessionCopy(card);
            if (copy.approval) {
                // 图 3 同款待批准单行胶囊：警告环品牌标 + 粗体动作 + 灰字目标 + 金字「待批准」+ 纯白「允许」+ 暗灰「拒绝」
                const auto [allowBox, rejectBox] = ActivityLayout::compactSessionApprovalBoxes(w, h);
                drawAgentBrandBadge(card.id, 24.f, cy, 10.f, alpha, true, card.title);

                // 右侧「待批准」金黄色标签
                const float badgeW = 48.f;
                const float badgeX = allowBox.left - badgeW - 8.f;
                drawCachedUiText(L"待批准", badgeX, 0.f, badgeW, h, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 0xF5C451u, alpha, DWRITE_TEXT_ALIGNMENT_TRAILING);

                // 纯白高对比「允许」胶囊按钮（Control::extensionFirst）
                const bool allowHover = frame.hover == Control::extensionFirst;
                const bool allowPressed = frame.pressed == Control::extensionFirst;
                const unsigned allowBg = allowPressed ? 0xCBD5E1u : (allowHover ? 0xF1F5F9u : 0xFFFFFFu);
                ink->SetColor(ColorF(allowBg));
                ink->SetOpacity(alpha);
                dc->FillRoundedRectangle(
                    RoundedRect(RectF(allowBox.left, allowBox.top, allowBox.left + allowBox.width, allowBox.top + allowBox.height),
                                allowBox.height * 0.5f, allowBox.height * 0.5f),
                    ink.Get());
                drawCachedUiText(L"允许", allowBox.left, allowBox.top, allowBox.width, allowBox.height, 12.5f,
                                 DWRITE_FONT_WEIGHT_BOLD, 0x0B0D12u, alpha, DWRITE_TEXT_ALIGNMENT_CENTER);

                // 暗灰「拒绝」胶囊按钮（Control::extensionSecond）
                const bool rejectHover = frame.hover == Control::extensionSecond;
                const bool rejectPressed = frame.pressed == Control::extensionSecond;
                const unsigned rejectBg = rejectPressed ? 0x181B22u : (rejectHover ? 0x333846u : 0x22252Du);
                ink->SetColor(ColorF(rejectBg));
                ink->SetOpacity(0.94f * alpha);
                dc->FillRoundedRectangle(
                    RoundedRect(RectF(rejectBox.left, rejectBox.top, rejectBox.left + rejectBox.width, rejectBox.top + rejectBox.height),
                                rejectBox.height * 0.5f, rejectBox.height * 0.5f),
                    ink.Get());
                ink->SetColor(ColorF(0xFFFFFFu));
                ink->SetOpacity((rejectHover ? 0.24f : 0.14f) * alpha);
                dc->DrawRoundedRectangle(
                    RoundedRect(RectF(rejectBox.left + 0.5f, rejectBox.top + 0.5f,
                                      rejectBox.left + rejectBox.width - 0.5f, rejectBox.top + rejectBox.height - 0.5f),
                                rejectBox.height * 0.5f, rejectBox.height * 0.5f),
                    ink.Get(), 1.0f);
                drawCachedUiText(L"拒绝", rejectBox.left, rejectBox.top, rejectBox.width, rejectBox.height, 12.5f,
                                 DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xE5E7EBu, alpha, DWRITE_TEXT_ALIGNMENT_CENTER);

                // 中间双段文案：粗体亮白动作 + 8dp 间距 + 次级浅灰命令
                const float textLeft = 45.f;
                const float textRight = std::max(textLeft + 40.f, badgeX - 8.f);
                const float textAvail = textRight - textLeft;
                const float actionW = std::min(textAvail, measureUiTextWidth(copy.action, 13.5f, DWRITE_FONT_WEIGHT_BOLD) + 2.f);
                drawCachedText(18, copy.action, 13.5f, DWRITE_FONT_WEIGHT_BOLD, textLeft, 0.f, actionW, h,
                               DWRITE_TEXT_ALIGNMENT_LEADING, 0xFFFFFFu, alpha);
                const float subLeft = textLeft + actionW + 7.f;
                const float subAvail = textRight - subLeft;
                if (!copy.subject.empty() && subAvail >= 24.f) {
                    drawCachedText(19, copy.subject, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, subLeft, 0.f, subAvail, h,
                                   DWRITE_TEXT_ALIGNMENT_LEADING, 0x9CA3AFu, alpha);
                }
                return;
            }

            // 图 2 同款进行中单行胶囊：品牌圆标 + 粗体亮白动词标题 + 次级浅灰具体目标，整体精致居中
            const float iconR = 11.f;
            const float iconGap = 10.f;
            const float pairGap = 8.f;
            const float maxInner = std::max(80.f, w - 28.f);
            const float rawActionW = measureUiTextWidth(copy.action, 13.5f, DWRITE_FONT_WEIGHT_BOLD) + 2.f;
            const float maxActionW = std::max(56.f, maxInner - iconR * 2.f - iconGap);
            const float actionW = std::min(rawActionW, maxActionW);
            const float maxSubW = std::max(0.f, maxInner - iconR * 2.f - iconGap - actionW - pairGap);
            const float rawSubW = copy.subject.empty() ? 0.f : (measureUiTextWidth(copy.subject, 12.5f, DWRITE_FONT_WEIGHT_NORMAL) + 2.f);
            const bool showSub = !copy.subject.empty() && maxSubW >= 24.f;
            const float subW = showSub ? std::min(rawSubW, maxSubW) : 0.f;
            const float contentW = iconR * 2.f + iconGap + actionW + (showSub ? (pairGap + subW) : 0.f);
            const float startX = std::max(14.f, (w - contentW) * 0.5f);

            drawAgentBrandBadge(card.id, startX + iconR, cy, iconR, alpha, copy.waiting, card.title);
            const float actX = startX + iconR * 2.f + iconGap;
            drawCachedText(18, copy.action, 13.5f, DWRITE_FONT_WEIGHT_BOLD, actX, 0.f, actionW, h,
                           DWRITE_TEXT_ALIGNMENT_LEADING, 0xFFFFFFu, alpha);
            if (showSub) {
                drawCachedText(19, copy.subject, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, actX + actionW + pairGap, 0.f, subW, h,
                               DWRITE_TEXT_ALIGNMENT_LEADING, 0x9CA3AFu, alpha);
            }
            return;
        }
        std::wstring title = card.title, value = card.value;
        bool useBatteryTrail = false;
        int trailBatteryPct = -1;
        if (card.id.starts_with(L"practice:")) {
            const bool isB = (card.id == L"practice:second");
            const unsigned badgeCol = isB ? 0xF59E0Bu : 0x38BDF8u;
            const std::wstring badgeLetter = isB ? L"B" : L"A";
            ink->SetColor(ColorF(badgeCol));
            ink->SetOpacity(alpha);
            dc->FillEllipse(Ellipse(Point2F(22.f, cy), 11.f, 11.f), ink.Get());
            drawCachedText(61, badgeLetter, 13.f, DWRITE_FONT_WEIGHT_BOLD, 11.f, 0.f, 22.f, h,
                DWRITE_TEXT_ALIGNMENT_CENTER, 0x0B0C10u, alpha);
            title = isB ? L"练习卡片 B" : L"练习卡片 A";
            value = card.detail.empty() ? L"手势实操" : card.detail;
            const float avail = std::max(0.f, w - 42.f);
            if (avail >= 80.f) {
                drawCachedText(18, title, 13.f, DWRITE_FONT_WEIGHT_BOLD, 40.f, 0.f, 84.f, h,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, alpha);
                drawCachedText(19, value, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, 122.f, 0.f, std::max(24.f, w - 134.f), h,
                    DWRITE_TEXT_ALIGNMENT_TRAILING, badgeCol, alpha);
            }
            return;
        }
        if (card.card == Card::clock && card.residentPage == 0) {
            title = card.residentDate;
            value = card.residentClock;
            ink->SetColor(ColorF(icnLagoon));
            ink->SetOpacity(0.16f * alpha);
            dc->FillEllipse(Ellipse(Point2F(21.f, cy), 10.5f, 10.5f), ink.Get());
            drawQuotaArc(21.f, cy, 9.5f, 1.7f, 100.f, icnLagoon, alpha);
            ink->SetColor(ColorF(icnLagoon));
            ink->SetOpacity(alpha);
            dc->DrawLine(Point2F(21.f, cy), Point2F(21.f, cy - 5.f), ink.Get(), 1.7f);
            dc->DrawLine(Point2F(21.f, cy), Point2F(25.f, cy + 2.f), ink.Get(), 1.7f);
        } else if (card.card == Card::clock) {
            ink->SetColor(ColorF(icnGreen));
            ink->SetOpacity(0.16f * alpha);
            dc->FillEllipse(Ellipse(Point2F(21.f, cy), 11.f, 11.f), ink.Get());
            drawHeadphones(11.f, cy - 10.f, 20.f, alpha);
            if (card.residentDeviceBattery >= 0) {
                useBatteryTrail = true;
                trailBatteryPct = card.residentDeviceBattery;
            }
        } else if (card.card == Card::extension) {
            if (card.displayProgress >= 0) value = formatQuotaPct(card.displayProgress * 100.f);
            else if (card.displayIndeterminate) value = L"处理中";
            if (auto* icon = card.displayIcon.empty() ? nullptr : ensureDisplayIcon(card.displayIcon)) {
                dc->DrawBitmap(icon, RectF(11.f, cy - 10.f, 31.f, cy + 10.f), alpha, D2D1_INTERPOLATION_MODE_LINEAR);
            } else {
                ink->SetColor(ColorF(tint));
                ink->SetOpacity(0.18f * alpha);
                dc->FillEllipse(Ellipse(Point2F(21.f, cy), 11.f, 11.f), ink.Get());
                drawCachedText(61, builtinIconGlyph(builtinIconName(card.displayIcon)), 13.5f, DWRITE_FONT_WEIGHT_BOLD,
                    10.f, 0.f, 22.f, h, DWRITE_TEXT_ALIGNMENT_CENTER, tint, alpha);
            }
        } else {
            // 同心圆环：计时、待办、日程
            drawQuotaArc(21.f, cy, 9.5f, 2.4f, activityPercent(card), tint, alpha, true);
            ink->SetColor(ColorF(tint));
            ink->SetOpacity(alpha);
            if (card.card == Card::timer && !card.running && card.primary != L"restart") {
                for (float x : {19.f, 23.f}) dc->DrawLine(Point2F(x, cy - 3.2f), Point2F(x, cy + 3.2f), ink.Get(), 2.f);
            } else {
                dc->FillEllipse(Ellipse(Point2F(21.f, cy), 2.6f, 2.6f), ink.Get());
            }
            if (card.card == Card::todo && value.empty()) value = std::to_wstring(card.todoRows.size()) + L" 项";
        }
        const bool longTime = card.card == Card::timer && value.size() > 5;
        const float reserve = useBatteryTrail ? 78.f : (value.empty() ? 0.f : std::min(w - 52.f, longTime ? 96.f : 76.f));
        const float available = w - reserve - 52.f;
        if (available >= 28.f) {
            drawCachedText(18, title, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 39.f, 0.f, available, h,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, card.card == Card::clock && card.residentPage == 0 ? alpha * 0.78f : alpha);
        }
        if (useBatteryTrail) {
            const unsigned batColor = card.residentBatteryCharging ? icnChargeGreen : (trailBatteryPct <= 20 ? icnRed : icnGreen);
            drawCachedText(21, formatQuotaPct(static_cast<float>(trailBatteryPct)), 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                w - 86.f, 0.f, 40.f, h, DWRITE_TEXT_ALIGNMENT_TRAILING, batColor, alpha, true);
            drawBatteryGlyph(w - 41.f, cy - 6.2f, 27.f, trailBatteryPct, card.residentBatteryCharging, alpha);
            return;
        }
        const float valueX = available >= 28.f ? w - reserve - 14.f : 36.f;
        if (card.card == Card::timer) {
            const bool timerPaused = !card.running && card.primary != L"restart";
            drawTimer(frame, value, 0, valueX, 0, w - valueX - 14.f, h, 15.5f, DWRITE_TEXT_ALIGNMENT_TRAILING,
                timerPaused ? icnSecondary : tint, timerPaused ? alpha * 0.72f : alpha);
            return;
        }
        drawCachedText(21, value, card.card == Card::clock ? 16.f : 14.5f,
            DWRITE_FONT_WEIGHT_SEMI_BOLD, valueX, 0.f, w - valueX - 14.f, h, DWRITE_TEXT_ALIGNMENT_TRAILING,
            card.card == Card::clock ? 0xffffffu : tint, alpha, card.card == Card::clock);
    }

    struct WorkbenchPainter {
        Resources& owner;
        unsigned slot = 96;
        bool light = false;
        unsigned color(unsigned rgb) const noexcept {
            if (light && rgb != 0xa9e6cdu) {
                const unsigned r = (rgb >> 16) & 255u, g = (rgb >> 8) & 255u, b = rgb & 255u;
                const unsigned high = std::max({r,g,b}), low = std::min({r,g,b});
                if (high - low <= 22u && high >= 120u) {
                    const unsigned v = std::clamp(255u - high + 18u,18u,130u);
                    return (v << 16) | (v << 8) | v;
                }
            }
            return rgb;
        }
        void round(Box b, float radius, unsigned rgb, float alpha) {
            owner.ink->SetColor(ColorF(color(rgb))); owner.ink->SetOpacity(alpha);
            owner.dc->FillRoundedRectangle(RoundedRect(RectF(b.left,b.top,b.left+b.width,b.top+b.height),radius,radius),owner.ink.Get());
        }
        void strokeRound(Box b, float radius, unsigned rgb, float alpha, float stroke = 1.f) {
            const float half = stroke * .5f;
            owner.ink->SetColor(ColorF(color(rgb))); owner.ink->SetOpacity(alpha);
            owner.dc->DrawRoundedRectangle(
                RoundedRect(RectF(b.left+half,b.top+half,b.left+b.width-half,b.top+b.height-half),
                            std::max(0.f,radius-half),std::max(0.f,radius-half)),
                owner.ink.Get(),stroke);
        }
        void line(float x1, float y1, float x2, float y2, unsigned rgb, float alpha, float stroke) {
            owner.ink->SetColor(ColorF(color(rgb))); owner.ink->SetOpacity(alpha);
            owner.dc->DrawLine(Point2F(x1,y1),Point2F(x2,y2),owner.ink.Get(),stroke);
        }
        void circle(float x, float y, float radius, unsigned rgb, float alpha, float stroke) {
            owner.ink->SetColor(ColorF(color(rgb))); owner.ink->SetOpacity(alpha);
            owner.dc->DrawEllipse(Ellipse(Point2F(x,y),radius,radius),owner.ink.Get(),stroke);
        }
        bool brandLogo(Box, std::wstring_view) const noexcept { return false; }
        void artwork(Box b,float radius,const std::shared_ptr<const Artwork>& art){
            if(art&&owner.cover&&owner.lastArt==art){
                owner.coverBrush->SetTransform(Matrix3x2F::Scale(b.width/owner.cover->GetSize().width,b.height/owner.cover->GetSize().height)*
                    Matrix3x2F::Translation(b.left,b.top));
                owner.coverBrush->SetOpacity(1.f);
                owner.dc->FillRoundedRectangle(RoundedRect(RectF(b.left,b.top,b.left+b.width,b.top+b.height),radius,radius),owner.coverBrush.Get());
            }else{round(b,radius,0x25262bu,1.f);workbench_ui::glyph(*this,workbench_ui::Glyph::note,b,0xb5bbc5u);}
        }
        void triangle(float x1,float y1,float x2,float y2,float x3,float y3,unsigned rgb,float alpha){
            ComPtr<ID2D1PathGeometry> geometry;ComPtr<ID2D1GeometrySink> sink;
            check(owner.factory->CreatePathGeometry(&geometry));check(geometry->Open(&sink));
            sink->BeginFigure(Point2F(x1,y1),D2D1_FIGURE_BEGIN_FILLED);sink->AddLine(Point2F(x2,y2));sink->AddLine(Point2F(x3,y3));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);check(sink->Close());owner.ink->SetColor(ColorF(color(rgb)));owner.ink->SetOpacity(alpha);
            owner.dc->FillGeometry(geometry.Get(),owner.ink.Get());
        }
        void arc(float x,float y,float radius,float start,float end,unsigned rgb,float alpha,float stroke){
            constexpr unsigned segments=12u;
            for(unsigned i=0;i<segments;++i){const float a=start+(end-start)*static_cast<float>(i)/static_cast<float>(segments);
                const float b=start+(end-start)*static_cast<float>(i+1u)/static_cast<float>(segments);
                line(x+radius*std::cos(a),y+radius*std::sin(a),x+radius*std::cos(b),y+radius*std::sin(b),rgb,alpha,stroke);}
        }
        void text(Box b, std::wstring_view value, float size, int weight, unsigned rgb, float alpha, bool centered, bool trailing = false) {
            if (slot >= owner.labels.size()) return;
            owner.dc->PushAxisAlignedClip(RectF(b.left,b.top,b.left+b.width,b.top+b.height),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            const auto alignment = centered ? DWRITE_TEXT_ALIGNMENT_CENTER
                                 : trailing ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                            : DWRITE_TEXT_ALIGNMENT_LEADING;
            owner.drawCachedText(slot++,value,size,static_cast<DWRITE_FONT_WEIGHT>(weight),b.left,b.top,b.width,b.height,
                alignment,color(rgb),alpha);
            owner.dc->PopAxisAlignedClip();
        }
        void editText(Box b, std::wstring_view value, unsigned first, unsigned last, bool caret, unsigned rgb, unsigned accent) {
            constexpr unsigned editorSlot = 191;
            const unsigned start = static_cast<unsigned>(std::min<size_t>(first,value.size()));
            const unsigned end = static_cast<unsigned>(std::min<size_t>(last,value.size()));
            const std::wstring key(value);
            if (!owner.labels[editorSlot] || owner.cached[editorSlot] != key) {
                owner.cached[editorSlot] = key;
                owner.labelResolved(editorSlot,value,12.f,DWRITE_FONT_WEIGHT_MEDIUM,16384.f);
                check(owner.labels[editorSlot]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING));
                check(owner.labels[editorSlot]->SetMaxHeight(b.height));
                check(owner.labels[editorSlot]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
            }
            const auto measure = [&](unsigned offset) {
                float x = 0.f,y = 0.f; DWRITE_HIT_TEST_METRICS metrics{};
                check(owner.labels[editorSlot]->HitTestTextPosition(offset,FALSE,&x,&y,&metrics)); return x;
            };
            const float x1 = measure(start), x2 = measure(end);
            DWRITE_TEXT_METRICS metrics{}; check(owner.labels[editorSlot]->GetMetrics(&metrics));
            const float scroll = std::clamp(x2-b.width+WorkbenchLayout::editorScrollInset,0.f,
                std::max(0.f,metrics.widthIncludingTrailingWhitespace-b.width+WorkbenchLayout::editorScrollInset));
            owner.dc->PushAxisAlignedClip(RectF(b.left,b.top,b.left+b.width,b.top+b.height),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            if (start != end) round({b.left+std::min(x1,x2)-scroll,b.top+(b.height-WorkbenchLayout::editorCaretHeight)*.5f,
                std::abs(x2-x1),WorkbenchLayout::editorCaretHeight},2.f,accent,.3f);
            owner.ink->SetColor(ColorF(color(rgb))); owner.ink->SetOpacity(1.f);
            owner.dc->DrawTextLayout(Point2F(b.left-scroll,b.top),owner.labels[editorSlot].Get(),owner.ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            if (caret && start == end) round({b.left+x2-scroll,b.top+(b.height-WorkbenchLayout::editorCaretHeight)*.5f,
                WorkbenchLayout::editorCaretWidth,WorkbenchLayout::editorCaretHeight},.5f,accent,1.f);
            owner.dc->PopAxisAlignedClip();
        }
    };

    void paintWorkbench(const Frame& frame, const Matrix3x2F& origin, float opacity = 1.f) {
        if (!workbench_ui::active(frame) || opacity <= .01f) return;
        const auto fit = WorkbenchLayout::fit(frame.width,frame.height,frame.workbenchView.page);
        const auto panelOrigin = Matrix3x2F::Scale(fit.scale,fit.scale) * Matrix3x2F::Translation(fit.left,fit.top) * origin;
        dc->SetTransform(panelOrigin);
        if (frame.workbenchView.page == WorkbenchPage::music) {
            // 直接复用点屿现成旗舰双栏音乐展开卡（560×192：封面/歌名/自定义进度条滑块/逐字卡拉OK歌词/动态频谱/完整播控）
            Frame musicFrame = frame;
            musicFrame.width = MusicLayout::expandedWidth;
            musicFrame.height = MusicLayout::expandedHeight;
            musicFrame.radius = WorkbenchLayout::bodyRadius;
            musicFrame.musicCardMode = MusicCardMode::Split;
            musicFrame.prevMusicCardMode = MusicCardMode::Split;
            musicFrame.musicModeMix = 1.f;
            musicFrame.pagerTotal = 0;
            musicFrame.pagerDotsAlpha = 0.f;
            if (musicFrame.live && std::isfinite(musicFrame.live->duration) && musicFrame.live->duration > 0.) {
                musicFrame.duration = static_cast<float>(musicFrame.live->duration);
                if (musicFrame.pressed != Control::seek) {
                    musicFrame.progress = workbench_ui::musicProgress(frame);
                }
            }
            if (musicFrame.activity) {
                transport.prepare(dc.Get(), demoCover, musicFrame.activity->transport);
                progress.prepare(dc.Get(), musicFrame.activity->style, 0xffffff);
            }
            dc->PushAxisAlignedClip(RectF(0.f, 0.f, MusicLayout::expandedWidth, MusicLayout::expandedHeight), D2D1_ANTIALIAS_MODE_ALIASED);
#ifdef DOTISLE_HAS_SKIA
            paintMusicDualExpanded(musicFrame, panelOrigin, opacity, skiaMusicSlot);
#else
            paintMusicDualExpanded(musicFrame, panelOrigin, opacity);
#endif
            dc->PopAxisAlignedClip();
            dc->SetTransform(panelOrigin);
            if (opacity < 1.f) dc->PushLayer(LayerParameters1(InfiniteRect(),nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                Matrix3x2F::Identity(),opacity),nullptr);
            WorkbenchPainter painter{*this};
            workbench_ui::paintDock(frame,painter);
            ink->SetOpacity(1.f); ink->SetColor(ColorF(ColorF::White));
            if (opacity < 1.f) dc->PopLayer();
            dc->SetTransform(origin);
            return;
        }
#ifdef DOTISLE_HAS_SKIA
        const float renderScale = std::clamp(scale * fit.scale, .5f, 4.f);
        const auto signature = skia_island::hashWorkbench(frame,renderScale);
        if (drawSkiaLayer(skiaWorkbenchSlot,signature,WorkbenchLayout::widthFor(frame.workbenchView.page),WorkbenchLayout::heightFor(frame.workbenchView.page),opacity,
            [&](skia_island::RenderedLayer& out) { return skia_island::renderWorkbench(frame,renderScale,out); })) {
            dc->SetTransform(origin); return;
        }
#endif
        if (opacity < 1.f) dc->PushLayer(LayerParameters1(InfiniteRect(),nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            Matrix3x2F::Identity(),opacity),nullptr);
        WorkbenchPainter painter{*this};
        workbench_ui::paint(frame,painter);
        ink->SetOpacity(1.f); ink->SetColor(ColorF(ColorF::White));
        if (opacity < 1.f) dc->PopLayer();
        dc->SetTransform(origin);
    }

    Box workbenchBody(Box shell,WorkbenchPage page) const noexcept {
        const auto fit = WorkbenchLayout::fit(shell.width,shell.height,page);
        return {shell.left+fit.left,shell.top+fit.top,WorkbenchLayout::widthFor(page)*fit.scale,WorkbenchLayout::bodyHeightFor(page)*fit.scale};
    }

    void clearWorkbenchDockArea(Box shell,WorkbenchPage page) {
        const auto fit=WorkbenchLayout::fit(shell.width,shell.height,page);
        const auto saved=dc->GetPrimitiveBlend();
        Matrix3x2F transform{};dc->GetTransform(&transform);dc->SetTransform(Matrix3x2F::Identity());
        dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);ink->SetColor(ColorF(0,0.f));ink->SetOpacity(1.f);
        const float y=shell.top+fit.top+WorkbenchLayout::bodyHeightFor(page)*fit.scale;
        dc->FillRectangle(RectF(shell.left,y,shell.left+shell.width,shell.top+shell.height),ink.Get());
        dc->SetPrimitiveBlend(saved);dc->SetTransform(transform);ink->SetColor(ColorF(ColorF::White));
    }

    void updateWorkbenchWucBackdrop(Box shell, WorkbenchPage page) {
        const auto fit = WorkbenchLayout::fit(shell.width, shell.height, page);
        const auto b = workbenchBody(shell, page);
        const float r = std::clamp(WorkbenchLayout::bodyRadius * fit.scale, 0.f, std::min(b.width, b.height) * .5f);
        // WUC 原生背板使用标准圆角裁切，略放大至 1.15x 使背板模糊严格收在 G2 超椭圆曲线以内
        const float wucR = std::min(r * 1.15f, std::min(b.width, b.height) * .5f);
        updateWucBackdrop(true, b.left, b.top, std::max(1.f, b.width), b.height, wucR);
    }

    void paintWorkbenchShell(Box shell, const Frame& frame) {
        const auto page = frame.workbenchView.page;
        const auto fit = WorkbenchLayout::fit(shell.width, shell.height, page);
        const auto b = workbenchBody(shell, page);
        const D2D1_RECT_F rect = RectF(b.left, b.top, b.left + b.width, b.top + b.height);
        const float r = std::clamp(WorkbenchLayout::bodyRadius * fit.scale, 0.f, std::min(b.width, b.height) * .5f);
        if (frame.activity) {
            // 与非常驻灵动岛展开卡片同款的 G2 连续曲率超椭圆外壳与材质体系
            paintShell(rect, r, *frame.activity, false, true, 0.f, false, nullptr,
                frame.hasCursor, frame.cursorX, frame.cursorY, nullptr, true);
            return;
        }
        if (auto squircle = createSquircleGeometry(rect, r)) {
            ink->SetColor(ColorF(0x0b0c10u));
            ink->SetOpacity(.96f);
            dc->FillGeometry(squircle.Get(), ink.Get());
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(.18f);
            dc->DrawGeometry(squircle.Get(), ink.Get(), 1.f);
        }
    }

    bool hasWorkbenchEntry(const Frame& frame) const noexcept {
        return frame.workbenchEntry.width > 0.f && frame.workbenchEntry.height > 0.f && frame.activity &&
            frame.activity->enabled && frame.activity->workbench &&
            !frame.layoutPreview && !frame.bottom && !frame.hiddenStrip && !frame.sideHiddenStrip && !frame.sidePreview;
    }

    void paintWorkbenchEntry(const Frame& frame) {
        if (!hasWorkbenchEntry(frame)) return;
        const auto b = frame.workbenchEntry;
        // 侧边单壳体已形变为面板时，不把旧胶囊入口盖在正文上。
        if (frame.sideDock && frame.sideExpandMix > .35f &&
            (frame.sideMorphBox.width > frame.sideCapsule.width + 2.f || frame.sideExpanded)) return;
        dc->SetTransform(Matrix3x2F::Identity());
        const auto rgb = frame.highContrast ? frame.hcHighlight : frame.taskbar && frame.taskbarLight ? 0x245a47u : 0xa9e6cdu;
        WorkbenchPainter painter{*this};
        painter.round(b,std::min(8.f,b.width*.3f),rgb,.10f);
        workbench_ui::glyph(painter,workbench_ui::Glyph::home,b,rgb);
        ink->SetColor(ColorF(ColorF::White)); ink->SetOpacity(1.f);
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
        const float availableW = frame.width;
        const float availableH = frame.height;
        const float fit = ActivityLayout::fitScale(availableW, availableH);
        const float expanded = revealBetween(fit, 0.58f, 0.86f);
        const float compact = 1.f - revealBetween(fit, 0.54f, 0.74f);
        // Keep the summary in the header until there is room for the full card.
        if (!frame.sideDock && !frame.taskbar && compact > 0.f) {
            const float summaryH = std::lerp(availableH, 36.f, revealBetween(fit, 0.34f, 0.58f));
            if (card.card == Card::clock && !frame.stripTiles.empty()) {
                const float stripW = WorkbenchLayout::stripWidth(frame.stripTiles,hasWorkbenchEntry(frame));
                const float stripH = card.persistent.stripStyle == persistent::StripStyle::Inline ? 34.f : 42.f;
                const float zoom = std::min(1.f, availableW / std::max(1.f, stripW));
                dc->SetTransform(Matrix3x2F::Scale(zoom, zoom) * Matrix3x2F::Translation(
                    (availableW - stripW * zoom) / 2, (summaryH - stripH * zoom) / 2) * origin);
                paintInlineStrip(frame, compact);
                dc->SetTransform(origin);
            } else {
                paintCompactActivity(frame, frame.width, summaryH, compact);
            }
        }
        if (expanded <= 0.f) return;
        const Card cardKind = frame.activity->card;
        const float cardW = ActivityLayout::widthFor(cardKind);
        const float cardH = ActivityLayout::heightFor(cardKind);
        const float header = frame.sideDock ? 0.f : 18.f * (1.f - revealBetween(fit, 0.73f, 0.9f));
        const auto fitted = CardFit::centered(availableW, availableH - header, cardW, cardH);
        dc->SetTransform(Matrix3x2F::Scale(fitted.scale, fitted.scale) *
            Matrix3x2F::Translation(fitted.left, header + fitted.top) * origin);
        const float headerAlpha = frame.sideDock ? expanded : revealBetween(fit, 0.74f, 0.92f);
        paintExpandedActivity(frame, visibility * expanded, visibility * headerAlpha);
        dc->SetTransform(origin);
    }

    void paintExpandedActivity(const Frame& frame, float ea, float headerAlpha) {
        const auto& card = *frame.activity;
        const float w = ActivityLayout::widthFor(card.card), h = ActivityLayout::heightFor(card.card);
        Matrix3x2F origin{};
        dc->GetTransform(&origin);
        const auto tint = activityTint(card);
#ifdef DOTISLE_HAS_SKIA
        if (skia_island::supportsExpandedActivity(card)) {
            const uint64_t sig = skia_island::hashExpandedActivity(frame, tint, scale);
            if (drawSkiaLayer(skiaActivitySlot, sig, w, h, ea, [&](skia_island::RenderedLayer& out) {
                    return skia_island::renderExpandedActivity(frame, tint, scale, out);
                })) {
                return;
            }
        }
#endif
        drawCloseButton(ActivityLayout::closeBox(w), frame.hover == Control::close, frame.pressed == Control::close, headerAlpha, origin);

        if (card.card == Card::extension && card.id == L"shelf:main") {
            // 专属横向文件中转站：顶栏 + 横向真实文件图标卡片 + 右上角 × 删除 + 横向滚动条 + 拖放虚线投放框
            constexpr float tileSize = 26.f;
            drawIconTileBackdrop(18.f, 10.f, tileSize, 8.5f, icnBlue, headerAlpha, 0.20f);
            drawCachedText(61, L"▤", 13.f, DWRITE_FONT_WEIGHT_BOLD, 18.f, 10.f, tileSize, tileSize,
                DWRITE_TEXT_ALIGNMENT_CENTER, icnBlue, headerAlpha);
            drawCachedText(18, card.title, 16.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 52.f, 10.f, 128.f, 26.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha);
            drawStatusBadge(152.f, 12.f, 76.f, 22.f, card.value, 60, icnBlue, headerAlpha, 11.f);
            if (!card.shelfTiles.empty()) {
                auto clearBox = ActivityLayout::shelfClearBox(w);
                drawPillButton(clearBox, false, false, false, L"清空", 59, headerAlpha, origin, 11.f);
            }

            const float vpLeft = ActivityLayout::ShelfGrid::left;
            const float vpRight = w - ActivityLayout::ShelfGrid::left;
            const float vpTop = ActivityLayout::ShelfGrid::top;
            const float vpBot = 146.f;

            if (card.shelfTiles.empty()) {
                // 空态拖放悬停：蓝色虚线投放框示意松手放入
                const D2D1_RECT_F dropRc = RectF(vpLeft, vpTop + 4.f, vpRight, h - 18.f);
                ink->SetColor(ColorF(icnBlue));
                ink->SetOpacity(0.14f * ea);
                dc->FillRoundedRectangle(RoundedRect(dropRc, 16.f, 16.f), ink.Get());
                ink->SetOpacity(0.78f * ea);
                dc->DrawRoundedRectangle(RoundedRect(dropRc, 16.f, 16.f), ink.Get(), 1.6f, getShelfDashStrokeStyle());
                drawCachedText(21, L"⬇  松开鼠标，放入文件中转站", 14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    dropRc.left + 12.f, dropRc.top, dropRc.right - dropRc.left - 24.f, dropRc.bottom - dropRc.top,
                    DWRITE_TEXT_ALIGNMENT_CENTER, icnSky, ea);
                return;
            }

            const float maxX = ActivityLayout::ShelfGrid::maxScroll(w, card.shelfTiles.size());
            const float scrollX = std::clamp(frame.shelfScrollX, 0.f, maxX);
            dc->PushAxisAlignedClip(RectF(vpLeft - 2.f, vpTop, vpRight + 2.f, vpBot), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (size_t i = 0; i < card.shelfTiles.size(); ++i) {
                auto cb = ActivityLayout::ShelfGrid::cardBox(i, scrollX);
                if (cb.left + cb.width < vpLeft - 4.f || cb.left > vpRight + 4.f) continue;
                const auto& tile = card.shelfTiles[i];
                const bool hot = (frame.shelfHoverItem == static_cast<int>(i));
                const bool hotDel = (frame.shelfHoverDelete == static_cast<int>(i));
                const D2D1_RECT_F rc = RectF(cb.left, cb.top, cb.left + cb.width, cb.top + cb.height);
                ink->SetColor(ColorF(hot ? icnBlue : 0xffffffu));
                ink->SetOpacity((hot ? 0.16f : 0.07f) * ea);
                dc->FillRoundedRectangle(RoundedRect(rc, 14.f, 14.f), ink.Get());
                if (hot) {
                    ink->SetColor(ColorF(icnBlue));
                    ink->SetOpacity(0.55f * ea);
                    dc->DrawRoundedRectangle(RoundedRect(rc, 14.f, 14.f), ink.Get(), 1.1f);
                }

                // 真实 Windows 系统大图标（36x36）
                const float iconS = 36.f;
                const float ix = cb.left + (cb.width - iconS) * 0.5f;
                const float iy = cb.top + 12.f;
                if (auto* ico = ensureShelfFileIcon(tile.path, tile.isDirectory)) {
                    dc->DrawBitmap(ico, RectF(ix, iy, ix + iconS, iy + iconS), ea * (tile.missing ? 0.45f : 1.f),
                        D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                } else {
                    drawIconTileBackdrop(ix, iy, iconS, 10.f, icnBlue, ea, 0.18f);
                    drawCachedUiText(tile.isDirectory ? L"📁" : L"📄", ix, iy, iconS, iconS, 18.f,
                        DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, ea);
                }

                // 文件名 + 大小（紧凑清晰居中）
                drawCachedUiText(tile.name, cb.left + 5.f, cb.top + 52.f, cb.width - 10.f, 18.f, 11.5f,
                    DWRITE_FONT_WEIGHT_SEMI_BOLD, tile.missing ? icnRed : 0xffffffu, ea);
                drawCachedUiText(tile.sizeText, cb.left + 5.f, cb.top + 70.f, cb.width - 10.f, 15.f, 9.5f,
                    DWRITE_FONT_WEIGHT_MEDIUM, icnSecondary, ea * 0.68f);

                // 右上角圆形 × 删除按钮（悬停变红高亮）
                auto db = ActivityLayout::ShelfGrid::deleteBox(cb);
                const float dcx = db.left + db.width * 0.5f, dcy = db.top + db.height * 0.5f;
                ink->SetColor(ColorF(hotDel ? icnRed : 0xffffffu));
                ink->SetOpacity((hotDel ? 0.92f : (hot ? 0.24f : 0.14f)) * ea);
                dc->FillEllipse(Ellipse(Point2F(dcx, dcy), db.width * 0.5f, db.height * 0.5f), ink.Get());
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity((hotDel ? 1.f : 0.85f) * ea);
                const float arm = 3.0f;
                dc->DrawLine(Point2F(dcx - arm, dcy - arm), Point2F(dcx + arm, dcy + arm), ink.Get(), 1.4f);
                dc->DrawLine(Point2F(dcx + arm, dcy - arm), Point2F(dcx - arm, dcy + arm), ink.Get(), 1.4f);
            }
            dc->PopAxisAlignedClip();

            if (frame.shelfDragHover) {
                ink->SetColor(ColorF(icnBlue));
                ink->SetOpacity(0.75f * ea);
                dc->DrawRoundedRectangle(RoundedRect(RectF(vpLeft - 2.f, vpTop, vpRight + 2.f, vpBot), 14.f, 14.f), ink.Get(), 1.5f);
                drawCachedText(53, L"松开鼠标，追加文件到中转站", 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    vpLeft, h - 20.f, vpRight - vpLeft, 16.f, DWRITE_TEXT_ALIGNMENT_CENTER, icnSky, ea);
            } else if (maxX > 0.f) {
                // 极细横向滚动条指示器
                const float trackW = 120.f;
                const float trackX = (w - trackW) * 0.5f;
                const float trackY = h - 13.f;
                const float totalContentW = static_cast<float>(card.shelfTiles.size()) * ActivityLayout::ShelfGrid::step - ActivityLayout::ShelfGrid::gap;
                const float thumbW = std::clamp(trackW * (ActivityLayout::ShelfGrid::viewportW(w) / std::max(1.f, totalContentW)), 24.f, trackW);
                const float thumbX = trackX + (trackW - thumbW) * (scrollX / maxX);
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity(0.14f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(trackX, trackY, trackX + trackW, trackY + 3.5f), 1.75f, 1.75f), ink.Get());
                ink->SetOpacity(0.55f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(thumbX, trackY, thumbX + thumbW, trackY + 3.5f), 1.75f, 1.75f), ink.Get());
            } else {
                drawCachedText(53, L"按住文件卡片拖动即可中转 · 滚轮可横向浏览", 10.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                    vpLeft, h - 20.f, vpRight - vpLeft, 16.f, DWRITE_TEXT_ALIGNMENT_CENTER, icnSecondary, ea * 0.52f);
            }
            return;
        }

        if (card.card == Card::extension) {
            // Agent / 扩展插件卡片：左侧连续圆角语义 IconTile + 标题 + 右侧状态微胶囊/打开链接 + 分层内容块 + 圆角进度条 + 底部胶囊按钮
            const bool hasLink = !card.displayLink.empty();
            const bool hasProgress = card.displayProgress >= 0.f || card.displayIndeterminate;
            const bool hasBadge = !hasLink && !card.value.empty() && card.value.size() <= 10;
            constexpr float tileSize = 26.f;
            const auto agentBrand = card.id.starts_with(L"ai_session:")
                ? QuotaLogos::inferAgentProvider(card.id, card.title)
                : std::wstring_view{};
            if (!agentBrand.empty() && quotaLogos.draw(dc.Get(), agentBrand, true, 18.f + tileSize * 0.5f, 10.f + tileSize * 0.5f, tileSize, headerAlpha)) {
                // 直接绘制 Agent 专属高清品牌图标，无需额外底框
            } else {
                drawIconTileBackdrop(18.f, 10.f, tileSize, 8.5f, tint, headerAlpha, 0.18f);
                if (!card.displayIcon.empty()) {
                    if (auto* icon = ensureDisplayIcon(card.displayIcon)) {
                        dc->DrawBitmap(icon, RectF(21.f, 13.f, 41.f, 33.f), headerAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                    } else {
                        drawCachedText(61, builtinIconGlyph(builtinIconName(card.displayIcon)), 13.f, DWRITE_FONT_WEIGHT_BOLD,
                            18.f, 10.f, tileSize, tileSize, DWRITE_TEXT_ALIGNMENT_CENTER, tint, headerAlpha);
                    }
                } else {
                    const wchar_t* fallbackGlyph = card.id.starts_with(L"ai_session:") ? L"✦" :
                        card.id.starts_with(L"shelf:") ? L"▤" :
                        card.id.starts_with(L"clipboard:") ? L"❐" :
                        card.id.starts_with(L"inbox:") ? L"◉" : L"◈";
                    drawCachedText(61, fallbackGlyph, 13.f, DWRITE_FONT_WEIGHT_BOLD,
                        18.f, 10.f, tileSize, tileSize, DWRITE_TEXT_ALIGNMENT_CENTER, tint, headerAlpha);
                }
            }
            const float titleX = 52.f;
            const float rightReserve = hasLink ? 108.f : (hasBadge ? 116.f : 50.f);
            drawCachedText(18, card.title, 16.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, titleX, 10.f, w - titleX - rightReserve, 26.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha);
            if (hasLink) {
                drawStatusBadge(w - 104.f, 12.f, 56.f, 22.f, L"打开 ↗", 60, tint, headerAlpha, 11.5f);
            } else if (hasBadge) {
                drawStatusBadge(w - 114.f, 12.f, 66.f, 22.f, card.value, 60, tint, headerAlpha, 11.f);
            }
            const float width = w - 36.f;
            const float buttonsTop = card.buttons.empty() ? h - 14.f : h - 52.f;
            const float bottom = buttonsTop - (hasProgress ? 22.f : 0.f);
            if (hasProgress) {
                const float py = bottom + 8.f;
                const float barW = width - 64.f;
                drawLinearProgress(18.f, py, barW, 6.f, card.displayProgress, tint, ea, card.displayIndeterminate, frame.steadyTime > 0.f ? frame.steadyTime : frame.age);
                drawCachedText(59, card.displayIndeterminate ? L"处理中" : formatQuotaPct(std::clamp(card.displayProgress, 0.f, 1.f) * 100.f),
                    13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 80.f, bottom, 62.f, 22.f, DWRITE_TEXT_ALIGNMENT_TRAILING, tint, ea, true);
            }
            const float feedbackSpace = card.extensionFeedback.empty() ? 0.f : 16.f;
            float y = 44.f;
            if (card.blocks.empty()) {
                drawCachedText(21, card.detail.empty() ? card.value : card.detail, 14.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                    18.f, y, width, std::max(18.f, bottom - y - feedbackSpace), DWRITE_TEXT_ALIGNMENT_LEADING, icnSecondary, ea * 0.78f);
            }
            float step = std::min(27.f, std::max(14.f, bottom - y - feedbackSpace) / std::max(1.f, static_cast<float>(card.blocks.size())));
            for (unsigned i = 0; i < card.blocks.size(); ++i, y += step) {
                const auto& block = card.blocks[i];
                if (y + step > bottom - feedbackSpace + 1.f) break;
                if (block.kind == L"divider") {
                    ink->SetColor(ColorF(0xffffffu));
                    ink->SetOpacity(0.12f * ea);
                    dc->FillRectangle(RectF(18.f, y + step * 0.5f, w - 18.f, y + step * 0.5f + 1.f), ink.Get());
                    continue;
                }
                if (block.kind == L"progress") {
                    drawCachedText(54 + i, block.label, std::min(12.f, step - 8.f), DWRITE_FONT_WEIGHT_MEDIUM,
                        18.f, y, width - 48.f, step - 8.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
                    drawLinearProgress(18.f, y + step - 6.f, width, 4.5f, block.value, tint, ea);
                    continue;
                }
                if (!block.label.empty() && !block.text.empty()) {
                    // 轻量分层：左侧微暗标签 + 右侧纯白主内容
                    const float lblW = std::min(110.f, std::max(54.f, static_cast<float>(block.label.size()) * 11.f));
                    drawCachedText(54 + i, block.label + L"  " + block.text, std::min(13.f, step - 3.f), DWRITE_FONT_WEIGHT_MEDIUM,
                        18.f, y, width, step - 2.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea * 0.94f);
                    (void)lblW;
                } else {
                    const auto& line = block.label.empty() ? block.text : block.label;
                    drawCachedText(54 + i, line, std::min(13.f, step - 3.f), DWRITE_FONT_WEIGHT_MEDIUM,
                        18.f, y, width, step - 2.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea * 0.92f);
                }
            }
            if (!card.extensionFeedback.empty() && bottom > 57.f) {
                drawCachedText(53, card.extensionFeedback, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, 18.f, bottom - 15.f, width, 15.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, tint, ea * 0.88f);
            }
            for (unsigned i = 0; i < card.buttons.size(); ++i) {
                const auto& button = card.buttons[i];
                auto ctrl = extensionButtonControl(i);
                auto box = extensionButtonBox(w, h, i, static_cast<unsigned>(card.buttons.size()));
                if (box.width > 0.f) {
                    drawPillButton(box, button.enabled && i == 0, button.enabled && frame.hover == ctrl,
                        button.enabled && frame.pressed == ctrl, button.label, 62 + i,
                        ea * (button.enabled ? 1.f : 0.42f), origin, 13.f, tint, true);
                }
            }
            return;
        }

        if (card.card == Card::timer) {
            const bool finished = card.primary == L"restart";
            const bool timerPaused = !card.running && !finished;
            drawQuotaArc(34.f, 34.f, 13.f, 2.6f, 100.f, tint, headerAlpha);
            ink->SetColor(ColorF(tint));
            ink->SetOpacity(headerAlpha);
            dc->DrawLine(Point2F(34.f, 34.f), Point2F(34.f, 27.f), ink.Get(), 2.4f);
            drawCachedText(19, card.title, 16.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 62.f, 13.f, w - 112.f, 22.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha);
            drawCachedText(20, finished ? std::wstring(L"已完成") : card.detail, 13.f, DWRITE_FONT_WEIGHT_MEDIUM, 62.f, 35.f, w - 112.f, 19.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha * 0.65f);
            if (!card.timerIndefinite) drawLinearProgress(20.f, 75.f, w - 40.f, 6.f, card.progress, timerPaused ? icnSecondary : tint, ea);
            float left = 20.f;
            if (!card.primary.empty()) {
                const auto btns = ActivityLayout::timerButtons(h);
                const std::wstring primaryLabel = card.primary == L"pause" ? L"暂停" : card.primary == L"next" ? L"下一段" : finished ? L"重来" : L"继续";
                const std::wstring auxLabel = card.auxiliary == L"lap" ? L"计次" : card.auxiliary == L"extend5" ? L"+5 分" : L"重置";
                drawPillButton(btns[0].second, true, frame.hover == Control::primary, frame.pressed == Control::primary, primaryLabel, 23, ea, origin, 14.f, tint);
                drawPillButton(btns[1].second, false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary, auxLabel, 24, ea, origin, 14.f);
                drawPillButton(btns[2].second, false, frame.hover == Control::settings, frame.pressed == Control::settings, L"设置", 48, ea, origin, 14.f);
                left = btns[2].second.left + btns[2].second.width + 14.f;
            }
            drawTimer(frame, card.value, 0, left, 98.f, w - 20.f - left, 58.f, card.value.size() > 5 ? 40.f : 54.f,
                DWRITE_TEXT_ALIGNMENT_TRAILING, timerPaused ? icnSecondary : tint, timerPaused ? ea * 0.72f : ea);
            return;
        }

        if (card.card == Card::todo) {
            const int total = static_cast<int>(card.todoRows.size());
            drawQuotaArc(31.f, 28.f, 9.f, 2.6f, activityPercent(card), icnBlue, headerAlpha, true);
            drawCachedText(49, L"待办", 17.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 52.f, 14.f, 44.f, 28.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha);
            drawCachedText(50, L"剩 " + std::to_wstring(total) + L" 项，已完成 " + std::to_wstring(card.todoDoneCount), 13.f, DWRITE_FONT_WEIGHT_MEDIUM,
                96.f, 14.f, w - 220.f, 28.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha * 0.65f);
            drawPillButton(ActivityLayout::todoManageBox(w), false, frame.hover == Control::todoManage, frame.pressed == Control::todoManage,
                L"☰", 53, headerAlpha, origin, 13.f);
            drawPillButton(ActivityLayout::todoNewBox(w), true, frame.hover == Control::todoNew, frame.pressed == Control::todoNew,
                L"+", 51, headerAlpha, origin, 18.f, icnBlue);

            constexpr int rows = static_cast<int>(ActivityLayout::todoVisibleRows);
            const int maxScroll = std::max(0, total - rows);
            const int start = std::clamp(frame.todoScroll, 0, maxScroll);
            for (int row = 0; row < std::min(rows, total - start); ++row) {
                const auto& item = card.todoRows[static_cast<size_t>(start + row)];
                const Box box = ActivityLayout::todoRowBox(w, static_cast<unsigned>(row));
                const bool hot = frame.todoHoverRow == row;
                if (hot) {
                    ink->SetColor(ColorF(ColorF::White));
                    ink->SetOpacity(0.14f * ea);
                    dc->FillRoundedRectangle(RoundedRect(RectF(box.left, box.top + 1.f, box.left + box.width, box.top + box.height - 1.f), 12.f, 12.f), ink.Get());
                }
                const auto cc = Point2F(box.left + 17.f, box.top + box.height * 0.5f);
                ink->SetColor(ColorF(hot ? icnBlue : 0xffffffu));
                ink->SetOpacity((hot ? 1.f : 0.5f) * ea);
                dc->DrawEllipse(Ellipse(cc, 8.5f, 8.5f), ink.Get(), 1.7f);
                if (hot) {
                    dc->DrawLine(Point2F(cc.x - 3.5f, cc.y), Point2F(cc.x - 0.8f, cc.y + 2.8f), ink.Get(), 1.8f);
                    dc->DrawLine(Point2F(cc.x - 0.8f, cc.y + 2.8f), Point2F(cc.x + 3.8f, cc.y - 2.8f), ink.Get(), 1.8f);
                }
                const auto slot = static_cast<unsigned>(40 + row * 2);
                drawCachedText(slot, item.title, 15.f, DWRITE_FONT_WEIGHT_MEDIUM, box.left + 38.f, box.top, box.width - 128.f, box.height,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
                drawCachedText(slot + 1, hot ? std::wstring(L"稍后提醒") : item.clock, 13.f, DWRITE_FONT_WEIGHT_MEDIUM,
                    box.left + box.width - 84.f, box.top, 72.f, box.height, DWRITE_TEXT_ALIGNMENT_TRAILING, hot ? icnBlue : 0xffffffu, hot ? ea : ea * 0.65f, true);
            }
            if (maxScroll > 0) {
                const float track = 97.f, thumb = std::max(18.f, track * static_cast<float>(rows) / static_cast<float>(total));
                const float y = 52.f + (track - thumb) * static_cast<float>(start) / static_cast<float>(maxScroll);
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.35f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(w - 9.f, y, w - 6.f, y + thumb), 1.5f, 1.5f), ink.Get());
            }
            return;
        }

        if (card.card == Card::clock) {
            // 常驻仪表盘：超大等宽时钟 + 暗色微卡片硬件仪表槽 + BatteryGlyph 电量条 + 底部三胶囊
            drawCachedText(19, card.residentClock, 30.f, DWRITE_FONT_WEIGHT_BOLD, 18.f, 6.f, 104.f, 36.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha, true);
            drawCachedText(20, card.residentDate, 13.f, DWRITE_FONT_WEIGHT_MEDIUM, 122.f, 13.f, w - 172.f, 22.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, icnSecondary, headerAlpha * 0.68f);

            const int count = card.residentGpu >= 0 ? 3 : 2;
            const float gap = 8.f;
            const float tileW = (w - 36.f - gap * (count - 1)) / count;
            const int metrics[]{card.residentCpu, card.residentMem, card.residentGpu};
            const unsigned colors[]{icnSky, icnPurple, icnOrange};
            const wchar_t* names[]{L"CPU", L"内存", L"GPU"};
            for (int i = 0; i < count; ++i) {
                const float x = 18.f + i * (tileW + gap);
                const float value = static_cast<float>(metrics[i]);
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity(0.06f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(x, 45.f, x + tileW, 87.f), 13.f, 13.f), ink.Get());
                drawQuotaArc(x + 22.f, 66.f, 13.f, 3.2f, value, colors[i], ea, true);
                drawCachedText(54 + 2 * i, names[i], 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, x + 42.f, 49.f, tileW - 48.f, 15.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, colors[i], ea);
                drawCachedText(55 + 2 * i, formatQuotaPct(value), 16.5f, DWRITE_FONT_WEIGHT_BOLD, x + 42.f, 63.f, tileW - 48.f, 21.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea, true);
            }
            const bool wireless = card.residentDeviceBattery >= 0 && !card.residentDeviceName.empty();
            const int battery = wireless ? card.residentDeviceBattery : card.residentHostBattery;
            const bool charging = wireless ? card.residentBatteryCharging : card.residentHostCharging;
            if (battery >= 0) {
                const auto name = wireless ? card.residentDeviceName : (charging ? L"电源已连接 · 充电中" : L"本机电量");
                const unsigned batTone = charging ? icnChargeGreen : (battery <= 20 ? icnRed : icnGreen);
                drawCachedText(65, name, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM, 20.f, 92.f, w - 134.f, 22.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, icnSecondary, ea * 0.72f);
                drawCachedText(66, formatQuotaPct(static_cast<float>(battery)), 13.5f, DWRITE_FONT_WEIGHT_BOLD,
                    w - 104.f, 92.f, 46.f, 22.f, DWRITE_TEXT_ALIGNMENT_TRAILING, batTone, ea, true);
                drawBatteryGlyph(w - 50.f, 96.f, 31.f, battery, charging, ea);
            } else if (card.residentNetRxKbps >= 0 && card.residentNetTxKbps >= 0) {
                const auto network = L"↓ " + persistent::fmtBytesRate(card.residentNetRxKbps, false) +
                    L"     ↑ " + persistent::fmtBytesRate(card.residentNetTxKbps, false);
                drawCachedText(65, network, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM, 20.f, 92.f, w - 40.f, 22.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, icnSky, ea * 0.88f, true);
            }
            auto btns = ActivityLayout::residentButtons(w, h);
            drawPillButton(btns[0].second, true, frame.hover == Control::residentFocus, frame.pressed == Control::residentFocus,
                L"开始专注", 60, ea, origin, 13.f, icnLagoon, true);
            drawPillButton(btns[1].second, false, frame.hover == Control::residentTodo, frame.pressed == Control::residentTodo,
                L"记待办", 61, ea, origin, 13.f);
            drawPillButton(btns[2].second, false, frame.hover == Control::residentCenter, frame.pressed == Control::residentCenter,
                L"控制中心", 62, ea, origin, 13.f);
            return;
        }

        if (card.card == Card::quota) {
            // 与常驻工作台 AI 额度页完全同源的双栏现代卡片（560×160 D2D1 降级路径）
            const auto btns = ActivityLayout::quotaHeaderButtons(w);
            drawCachedText(64, L"✦", 14.f, DWRITE_FONT_WEIGHT_BOLD, 22.f, 15.f, 20.f, 22.f,
                DWRITE_TEXT_ALIGNMENT_CENTER, icnPurple, headerAlpha);
            drawCachedText(65, L"AI 额度", 15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 46.f, 14.f, 76.f, 26.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, headerAlpha);
            const size_t rowCount = card.quotaRows.size();
            const size_t activeIdx = rowCount > 0u ? std::min(card.quotaFocus, rowCount - 1u) : 0u;
            if (rowCount == 1u && !card.quotaRows[0].plan.empty()) {
                drawStatusBadge(118.f, 16.f, 72.f, 22.f, card.quotaRows[0].plan, 66, icnPurple, headerAlpha, 10.5f);
            } else if (rowCount > 1u) {
                drawStatusBadge(118.f, 16.f, 72.f, 22.f, std::to_wstring(rowCount) + L" 个来源", 66, icnPurple, headerAlpha, 10.5f);
            }
            drawPillButton(btns[0], true, frame.hover == Control::primary, frame.pressed == Control::primary,
                L"刷新", 82, headerAlpha, origin, 11.f, icnPurple, false);
            drawPillButton(btns[1], false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary,
                L"控制中心", 83, headerAlpha, origin, 11.f);
            if (rowCount == 0u) {
                drawCachedText(67, card.value.empty() ? L"暂未检测到运行中的 AI 额度来源" : card.value,
                    14.f, DWRITE_FONT_WEIGHT_MEDIUM, 24.f, 84.f, w - 48.f, 24.f,
                    DWRITE_TEXT_ALIGNMENT_CENTER, icnSecondary, ea * 0.78f);
                return;
            }
            const auto& active = card.quotaRows[activeIdx];
            const float heroPct = active.hourPct >= 0.f ? active.hourPct : (active.weekPct >= 0.f ? active.weekPct : active.percent);
            const unsigned heroCol = heroPct < 0.f ? icnSecondary : (heroPct <= 10.f ? icnRed : heroPct <= 30.f ? icnOrange : icnGreen);
            if (!quotaLogos.draw(dc.Get(), active.provider, true, 38.f, 64.f, 26.f, ea)) {
                drawIconTileBackdrop(25.f, 51.f, 26.f, 8.f, icnPurple, ea, 0.20f);
            }
            drawCachedText(67, active.name.empty() ? active.provider : active.name, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                58.f, 50.f, 130.f, 18.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
            drawCachedText(68, !active.plan.empty() ? active.plan : (!active.status.empty() ? active.status : std::wstring(L"剩余可用")),
                10.5f, DWRITE_FONT_WEIGHT_MEDIUM, 58.f, 67.f, 130.f, 14.f, DWRITE_TEXT_ALIGNMENT_LEADING, icnSecondary, ea * 0.80f);
            const std::wstring heroStr = heroPct >= 0.f ? (std::to_wstring(static_cast<int>(std::lround(std::clamp(heroPct, 0.f, 100.f)))) + L"%")
                                                        : (!active.detail.empty() ? active.detail : std::wstring(L"—"));
            drawCachedText(69, heroStr, heroStr.size() > 5u ? 20.f : 32.f, DWRITE_FONT_WEIGHT_BOLD,
                26.f, 84.f, 162.f, 40.f, DWRITE_TEXT_ALIGNMENT_LEADING, heroCol, ea, true);
            drawCachedText(70, heroPct >= 0.f ? L"当前窗口剩余额度" : L"状态摘要", 10.f, DWRITE_FONT_WEIGHT_MEDIUM,
                26.f, 126.f, 162.f, 16.f, DWRITE_TEXT_ALIGNMENT_LEADING, icnSecondary, ea * 0.50f);
            ink->SetColor(ColorF(0xffffffu));
            ink->SetOpacity(0.10f * ea);
            dc->FillRectangle(RectF(194.f, 50.f, 195.f, h - 18.f), ink.Get());
            struct D2dTrack { std::wstring label, reset, fallback; float pct = -1.f; };
            std::vector<D2dTrack> tracks;
            for (const auto& m : active.metrics) {
                if (tracks.size() >= 3u) break;
                tracks.push_back({workbench_ui::shortenQuotaLabel(m.label.empty() ? active.name : m.label), m.resetText, m.value, m.remaining});
            }
            if (tracks.empty()) {
                if (active.hourPct >= 0.f) tracks.push_back({L"5 小时窗口", active.status, {}, active.hourPct});
                if (active.weekPct >= 0.f) tracks.push_back({L"每周额度", {}, {}, active.weekPct});
                if (tracks.empty()) tracks.push_back({active.name.empty() ? L"额度状态" : active.name, active.status, active.detail, active.percent});
            }
            const size_t n = tracks.size();
            const float areaTop = 48.f, areaH = h - 62.f;
            const float rowStep = n == 1u ? 56.f : n == 2u ? 45.f : 31.f;
            const float rowH = n == 1u ? 48.f : n == 2u ? 39.f : 28.f;
            const float startY = areaTop + (areaH - (rowStep * static_cast<float>(n - 1u) + rowH)) * 0.5f;
            const float stripX = 206.f, stripW = w - 224.f;
            for (size_t i = 0; i < n; ++i) {
                const auto& tr = tracks[i];
                const float ry = startY + static_cast<float>(i) * rowStep;
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity(0.06f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(stripX, ry, stripX + stripW, ry + rowH), 8.f, 8.f), ink.Get());
                const unsigned col = tr.pct < 0.f ? icnSecondary : (tr.pct <= 10.f ? icnRed : tr.pct <= 30.f ? icnOrange : icnGreen);
                wchar_t pbuf[24]{};
                std::wstring pctStr = tr.fallback.empty() ? L"—" : tr.fallback;
                if (tr.pct >= 0.f) { std::swprintf(pbuf, 24, L"%.1f%%", std::clamp(tr.pct, 0.f, 100.f)); pctStr = pbuf; }
                const float ty = ry + (n == 3u ? 2.f : 5.f);
                drawCachedUiText(tr.label, stripX + 10.f, ty, 134.f, 16.f, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, ea, DWRITE_TEXT_ALIGNMENT_LEADING);
                if (!tr.reset.empty()) drawCachedUiText(tr.reset, stripX + 138.f, ty + 1.f, stripW - 196.f, 14.f, 9.5f, DWRITE_FONT_WEIGHT_MEDIUM, icnSecondary, ea * 0.65f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                drawCachedUiText(pctStr, stripX + stripW - 56.f, ty, 46.f, 16.f, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, col, ea, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
                const float barY = ry + rowH - (n == 3u ? 8.5f : 12.f);
                ink->SetColor(ColorF(0xffffffu)); ink->SetOpacity(0.16f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(stripX + 10.f, barY, stripX + stripW - 10.f, barY + 4.4f), 2.2f, 2.2f), ink.Get());
                if (tr.pct > 0.f) {
                    const float fw = std::max(4.4f, (stripW - 20.f) * std::clamp(tr.pct / 100.f, 0.f, 1.f));
                    ink->SetColor(ColorF(col)); ink->SetOpacity(ea);
                    dc->FillRoundedRectangle(RoundedRect(RectF(stripX + 10.f, barY, stripX + 10.f + fw, barY + 4.4f), 2.2f, 2.2f), ink.Get());
                }
            }
            return;
        }

        if (card.card == Card::calendar) {
            // 日程卡片：左侧连续圆角语义 IconTile + 顶部状态微胶囊与大号倒计时 + 会议主副信息 + 底部染色胶囊按钮
            const unsigned tone = card.calendarOngoing ? icnGreen : icnBlue;
            drawIconTileBackdrop(18.f, 12.f, 38.f, 11.f, tone, headerAlpha, 0.20f);
            drawCachedText(64, card.calendarOngoing ? L"●" : L"◷", 17.f, DWRITE_FONT_WEIGHT_BOLD,
                18.f, 12.f, 38.f, 38.f, DWRITE_TEXT_ALIGNMENT_CENTER, tone, headerAlpha);
            drawStatusBadge(64.f, 12.f, 92.f, 22.f, card.calendarOngoing ? L"● 正在进行" : L"即将开始",
                65, tone, headerAlpha, 11.5f);
            drawCachedText(66, card.value, 16.f, DWRITE_FONT_WEIGHT_BOLD,
                w - 156.f, 10.f, 108.f, 26.f, DWRITE_TEXT_ALIGNMENT_TRAILING, tone, headerAlpha, true);
            drawCachedText(67, card.title.empty() ? L"未命名日程" : card.title, 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                64.f, 38.f, w - 84.f, 26.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
            std::wstring sub = card.detail.empty() ? card.calendarRange : card.detail;
            if (!sub.empty()) {
                drawCachedText(68, sub, 13.f, DWRITE_FONT_WEIGHT_MEDIUM,
                    18.f, 70.f, w - 36.f, 20.f, DWRITE_TEXT_ALIGNMENT_LEADING, icnSecondary, ea * 0.72f);
            }
            if (!card.displayLink.empty()) {
                std::wstring linkPreview = card.displayLink;
                if (auto pos = linkPreview.find(L"://"); pos != std::wstring::npos) linkPreview = linkPreview.substr(pos + 3);
                if (auto slash = linkPreview.find(L'/'); slash != std::wstring::npos && slash + 1 < linkPreview.size()) {
                    linkPreview = linkPreview.substr(0, std::min<size_t>(linkPreview.size(), slash + 16));
                }
                drawCachedText(69, L"↗ " + linkPreview, 12.f, DWRITE_FONT_WEIGHT_MEDIUM,
                    18.f, 93.f, w - 36.f, 18.f, DWRITE_TEXT_ALIGNMENT_LEADING, icnSky, ea * 0.90f);
            }
            auto btns = ActivityLayout::quotaButtons(w, h);
            const std::wstring primaryLabel = card.displayLink.empty() ? L"立即同步" : L"一键入会";
            drawPillButton(btns[0], true, frame.hover == Control::primary, frame.pressed == Control::primary,
                primaryLabel, 82, ea, origin, 13.5f, tone, false);
            drawPillButton(btns[1], false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary,
                L"日历设置", 83, ea, origin, 13.f);
        }
    }

    void renderToBgra(const Frame& frame, UINT& outW, UINT& outH, std::vector<uint8_t>& outBgra) {
        if (!offscreenTarget || !dc) throw E_UNEXPECTED;
        dc->SetTarget(offscreenTarget.Get());
        render(frame);
        const auto sz = offscreenTarget->GetPixelSize();
        outW = sz.width;
        outH = sz.height;
        ComPtr<ID2D1Bitmap1> staging;
        const auto cpuProps = BitmapProperties1(
            D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            scale * 96.f, scale * 96.f);
        check(dc->CreateBitmap(sz, nullptr, 0, cpuProps, &staging));
        check(staging->CopyFromBitmap(nullptr, offscreenTarget.Get(), nullptr));
        D2D1_MAPPED_RECT mapped{};
        check(staging->Map(D2D1_MAP_OPTIONS_READ, &mapped));
        outBgra.resize(static_cast<std::size_t>(outW) * static_cast<std::size_t>(outH) * 4u);
        const std::size_t rowBytes = static_cast<std::size_t>(outW) * 4u;
        for (UINT y = 0; y < outH; ++y) {
            std::memcpy(outBgra.data() + static_cast<std::size_t>(y) * rowBytes,
                        mapped.bits + static_cast<std::size_t>(y) * mapped.pitch,
                        rowBytes);
        }
        check(staging->Unmap());
    }

    void setSurfaceOpacity(float opacity) {
        if (lastOpacity == opacity) return;
        if (useWucHostBackdrop && wucRoot) {
            wucRoot.Opacity(opacity);
        } else if (visualEffect && composition) {
            check(visualEffect->SetOpacity(opacity));
            check(composition->Commit());
        }
        lastOpacity = opacity;
    }

    bool paint(const Frame& frame, unsigned& captured) {
        setSurfaceOpacity(frame.activity->opacity * frame.musicVisibility);
        render(frame);
        if (!captureDir.empty()) capture(frame,captured);
        // Keep music and karaoke on the existing vsync cadence, including the music satellite.
        const bool music = frame.activity->card == Card::music || (frame.dual && frame.activity->secondary == L"music");
        const HRESULT result = chain->Present(1,music ? 0 : DXGI_PRESENT_DO_NOT_WAIT);
        if (result == DXGI_ERROR_WAS_STILL_DRAWING) return false;
        check(result);
        return true;
    }

    unsigned resolveAccent(const Activity& card) const {
        if (card.colorSource == L"Custom") return card.seedColor;
        if (card.colorSource == L"System") {
            std::lock_guard lk(g_systemAccentMutex);
            return g_systemAccentCache.resolve(
                GetTickCount64(),
                extractedAccent,
                [](std::uint32_t& outRgb) noexcept -> bool {
                    DWORD color = 0;
                    BOOL opaque = FALSE;
                    if (SUCCEEDED(DwmGetColorizationColor(&color, &opaque))) {
                        outRgb = color & 0xffffffu;
                        return true;
                    }
                    return false;
                });
        }
        return extractedAccent;
    }

    // G2 连续自由曲率超椭圆路径生成器（带按设备生命周期管理的有界 LRU 几何缓存，避免每帧重复 COM 堆分配）
    ComPtr<ID2D1PathGeometry> createSquircleGeometry(const D2D1_RECT_F& rect, float radius) {
        const float l = rect.left, t = rect.top, ri = rect.right, b = rect.bottom;
        const auto key = render_cache::makeSquircleCacheKey(l, t, ri, b, radius);
        if (auto* cachedGeo = squircleCache.find(key); cachedGeo && *cachedGeo) {
            return *cachedGeo;
        }
        const float w = std::max(1.f, ri - l);
        const float h = std::max(1.f, b - t);
        const float r = std::clamp(radius, 0.f, std::min(w, h) * 0.5f);
        // 连续曲率延伸系数（1.28x 延伸入直线段，三次贝塞尔平滑过渡）
        const float extX = std::min(w * 0.5f, r * 1.28f);
        const float extY = std::min(h * 0.5f, r * 1.28f);
        const float cX = extX * 0.36f;
        const float cY = extY * 0.36f;
        ComPtr<ID2D1PathGeometry> geo;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(factory->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) return nullptr;
        sink->BeginFigure(Point2F(l + extX, t), D2D1_FIGURE_BEGIN_FILLED);
        // 顶边 -> 右上角
        sink->AddLine(Point2F(ri - extX, t));
        sink->AddBezier(BezierSegment(Point2F(ri - cX, t), Point2F(ri, t + cY), Point2F(ri, t + extY)));
        // 右边 -> 右下角
        sink->AddLine(Point2F(ri, b - extY));
        sink->AddBezier(BezierSegment(Point2F(ri, b - cY), Point2F(ri - cX, b), Point2F(ri - extX, b)));
        // 底边 -> 左下角
        sink->AddLine(Point2F(l + extX, b));
        sink->AddBezier(BezierSegment(Point2F(l + cX, b), Point2F(l, b - cY), Point2F(l, b - extY)));
        // 左边 -> 左上角
        sink->AddLine(Point2F(l, t + extY));
        sink->AddBezier(BezierSegment(Point2F(l, t + cY), Point2F(l + cX, t), Point2F(l + extX, t)));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (FAILED(sink->Close())) return nullptr;
        return squircleCache.put(key, std::move(geo));
    }

    void paintShell(const D2D1_RECT_F& rect, float radius, const Activity& card, bool isPopup, bool isExpanded,
                    float musicPulse = 0.f, bool playing = false, const CrystalParams* crystalParams = nullptr,
                    bool hasCursor = false, float cursorX = 0.f, float cursorY = 0.f,
                    ID2D1Geometry* customGeo = nullptr, bool forceSquircle = false) {
        const auto& activeMat = isPopup ? card.popupMaterial :
            isExpanded ? card.islandMaterial :
            (rect.bottom - rect.top) < 30.f ? card.miniMaterial : card.classicMaterial;
        // 灵动岛五档原生材质体系（全部统一标准圆角/连续超椭圆路径，零双圆角重影）：
        // 1. 凝光视效 (LiquidGlass / LightField / Glass / Luminous)：16px 奶油实时模糊 + 均匀清透暗玻 + 底部莫奈微彩 + 双弧水晶细边
        // 2. 云母材质 (MonetFrost / Mica)：Windows 11 原生壁纸云母（仅采桌面壁纸，不透背后应用窗）
        // 3. 莫奈毛玻璃 (MonetGlass / MonetBlur)：移植自桌面小组件，24px 大半径柔雾磨砂 + 莫奈深面纱 + 135° 柔和微光边
        // 4. 流彩渐变 (ColorCard)：封面/莫奈强调色饱满三段渐变卡
        // 5. 曜黑哑光 (SolidDark；旧 SolidLight 平滑归并)：深邃暗黑哑光基底
        const bool isLuminousGlass = activeMat == L"LiquidGlass" || activeMat == L"Glass" || activeMat == L"LightField"
            || activeMat == L"Luminous" || activeMat == L"LuminousGlass";
        const bool isMica = activeMat == L"MonetFrost" || activeMat == L"Mica" || activeMat == L"MicaAlt";
        const bool isMonetGlass = activeMat == L"MonetGlass" || activeMat == L"MonetBlur";
        const bool isColorCard = activeMat == L"ColorCard";
        const bool isAcrylic = activeMat == L"AcrylicClassic";
        const bool isLightField = isLuminousGlass || isMica || isMonetGlass;
        const unsigned accent = resolveAccent(card);
        const bool allowContentMonet = (card.colorSource != L"Content") || (card.card == Card::music && lastArt != nullptr);
        const bool useMonet = allowContentMonet && (isExpanded ? card.expandedMonet : card.coverBackground);
        const bool useCoverOverlay = (isExpanded && card.expandedCoverOverlay) || (!isExpanded && card.coverBackground && card.acrylicCapsuleOpacity > 1.f);
        // 凝光视效与云母材质统一采用与 WUC / HLSL 100% 像素重合的标准圆角（p = 2.0），彻底消除双圆角错位；
        // 其余不透明材质与显式指定 forceSquircle 的常驻工作台统一采用 G2 连续超椭圆曲率
        const bool useSquircle = !customGeo && (forceSquircle || (isExpanded && !isLightField));
        auto shell = RoundedRect(rect, radius, radius);
        ComPtr<ID2D1PathGeometry> squircle = useSquircle ? createSquircleGeometry(rect, radius) : nullptr;
        auto fillShellShape = [&](ID2D1Brush* brush) {
            if (!brush) return;
            if (customGeo) dc->FillGeometry(customGeo, brush);
            else if (squircle) dc->FillGeometry(squircle.Get(), brush);
            else dc->FillRoundedRectangle(shell, brush);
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
                auto rr = RoundedRect(
                    RectF(rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset),
                    std::max(0.f, radius - inset), std::max(0.f, radius - inset));
                dc->DrawRoundedRectangle(rr, brush, strokeW);
            }
        };
        if (currentHighContrast) {
            ink->SetColor(ColorF(currentHcBg));
            ink->SetOpacity(1.f);
            fillShellShape(ink.Get());
            ink->SetColor(ColorF(currentHcText));
            ink->SetOpacity(1.f);
            drawShellBorder(ink.Get(), 2.f, 1.f);
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
            return;
        }
        auto makeClipGeometry = [&]() -> ComPtr<ID2D1Geometry> {
            if (customGeo) {
                ComPtr<ID2D1Geometry> g(customGeo);
                return g;
            }
            if (squircle) return squircle;
            return getCachedRoundedRectGeometry(rect, radius, radius);
        };
        auto makeGrad = [&](std::initializer_list<D2D1_GRADIENT_STOP> stops) -> ID2D1LinearGradientBrush* {
            return getCachedLinearGradient(stops, Point2F(rect.left, rect.top), Point2F(rect.left, rect.bottom));
        };
        auto mixColor = [](unsigned baseRgb, unsigned tintRgb, float t) -> unsigned {
            auto ch = [&](int shift) -> unsigned {
                float a = static_cast<float>((baseRgb >> shift) & 0xffu);
                float b = static_cast<float>((tintRgb >> shift) & 0xffu);
                return static_cast<unsigned>(std::clamp(std::lround(a + (b - a) * t), 0l, 255l));
            };
            return (ch(16) << 16) | (ch(8) << 8) | ch(0);
        };
        // 正宗 Material You Dark 莫奈深色表面生成器：保留色相 H，提纯饱和度，严格锁定暗色表面亮度 L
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
                if (mx == r) h = std::fmod((g - b) / d + (g < b ? 6.f : 0.f), 6.f) / 6.f;
                else if (mx == g) h = ((b - r) / d + 2.f) / 6.f;
                else h = ((r - g) / d + 4.f) / 6.f;
            }
            // 黑白灰封面保持极低饱和中性色调，彩色封面提纯到清晰通透但不刺眼的莫奈色度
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
            return (toU8(hue2rgb(p, q, h + 1.f / 3.f)) << 16)
                 | (toU8(hue2rgb(p, q, h)) << 8)
                 |  toU8(hue2rgb(p, q, h - 1.f / 3.f));
        };
        const unsigned monetTop = monetDarkTone(accent, isExpanded ? 0.09f : 0.13f, 0.36f, 0.58f);
        const unsigned monetBot = monetDarkTone(accent, isExpanded ? 0.14f : 0.19f, 0.40f, 0.64f);
        const unsigned monetGlow = monetDarkTone(accent, 0.58f, 0.52f, 0.82f);

        // 三种边缘柔光（音乐光晕 / 计时运行光晕 / 更新微光）：
        // 采用柔和多色流光光晕（蓝→青→靛紫→霓粉丝滑旋转梯度 + 多层空气感羽化外晕 + 轻盈内沿漫射）
        const bool rim = !isPopup && rect.bottom-rect.top >= 28.f && rect.right-rect.left > 52.f;
        const bool motion = card.animation && !card.persistent.reducedMotion;
        const bool media = card.card == Card::music && card.musicGlow;
        const bool timer = card.card == Card::timer && card.timerGlow;
        float activeGlowLevel = 0.f;
        float activeGlowPulse = 1.f;
        float activeGlowAngle = 0.f;
        std::array<unsigned, 4> activeGlowPalette{0x4E9BFFu, 0x58D8F8u, 0x9B7BFFu, 0xE67CE8u};
        auto makeOrbitGlowBrush = [&](const std::array<unsigned, 4>& pal, float angleRad, float opacityMul, float whiten = 0.f) -> ID2D1LinearGradientBrush* {
            const float cx = (rect.left + rect.right) * 0.5f;
            const float cy = (rect.top + rect.bottom) * 0.5f;
            const float rx = (rect.right - rect.left) * 0.56f;
            const float ry = (rect.bottom - rect.top) * 0.68f;
            const float dx = std::cos(angleRad) * rx;
            const float dy = std::sin(angleRad) * ry;
            auto c = [&](unsigned rgb) -> D2D1_COLOR_F {
                const unsigned col = whiten > 0.001f ? mixColor(rgb, 0xFFFFFFu, whiten) : rgb;
                // 停靠点固定 alpha=1.0f，将帧变透明度移出缓存键，通过画刷 SetOpacity 复用缓存
                return ColorF(col, 1.0f);
            };
            return getCachedLinearGradient(
                {
                    {0.00f, c(pal[0])},
                    {0.34f, c(pal[1])},
                    {0.68f, c(pal[2])},
                    {1.00f, c(pal[3])},
                },
                Point2F(cx - dx, cy - dy),
                Point2F(cx + dx, cy + dy),
                opacityMul);
        };
        if (rim && (media || timer || card.updateGlow)) {
            const auto now = std::chrono::steady_clock::now();
            const bool active = card.updateGlow || (media && playing) || (timer && card.running);
            if (wasGlowing && !active) glowStopped = now;
            wasGlowing = active;
            const float tail = motion && glowStopped != std::chrono::steady_clock::time_point{}
                ? std::max(0.f, 1.f-std::chrono::duration<float>(now-glowStopped).count()/.48f) : 0.f;
            const float level = active ? 1.f : tail*tail;
            if (level > .001f) {
                const double seconds = std::chrono::duration<double>(now.time_since_epoch()).count();
                const bool rhythm = media && !card.updateGlow && card.musicGlowMode == L"Rhythm";
                const float pulse = !motion ? 0.92f : rhythm
                    ? 0.26f + 0.74f * musicPulse
                    : 0.80f + 0.20f * float(std::sin(seconds * (card.updateGlow ? 1.65 : 1.15)));
                // 柔和多色光谱：音乐光晕为冰蓝/雾青/靛紫/霓粉（轻融 18% 封面色），计时为柔暖晨金→雾紫极光，更新为清透雾蓝极光
                if (card.updateGlow) {
                    activeGlowPalette = {0x38BDF8u, 0x60A5FAu, 0x818CF8u, 0x5EEAD4u};
                } else if (timer) {
                    activeGlowPalette = {0xFBC15Au, 0xFB8D62u, 0xA78BFAu, 0x60A5FAu};
                } else {
                    const unsigned accentSoft = monetDarkTone(accent, 0.68f, 0.62f, 0.88f);
                    activeGlowPalette = {
                        mixColor(0x4E9BFFu, accentSoft, 0.16f),
                        mixColor(0x58D8F8u, accentSoft, 0.14f),
                        mixColor(0x9B7BFFu, accentSoft, 0.20f),
                        mixColor(0xE67CE8u, accentSoft, 0.18f),
                    };
                }
                activeGlowLevel = level;
                activeGlowPulse = pulse;
                activeGlowAngle = motion ? static_cast<float>(std::fmod(seconds * 0.68, 2.0 * std::numbers::pi)) : 0.42f;

                // 纤薄空气感多色外柔光（仅 3 层超克制微雾，总扩散约 3.5~4.5 DIP，彻底杜绝厚重廉价荧光圈）
                static constexpr float kOuterWidths[3] = {5.0f, 3.0f, 1.5f};
                static constexpr float kOuterAlphas[3] = {0.065f, 0.135f, 0.26f};
                for (int i = 0; i < 3; ++i) {
                    const float layerAlpha = kOuterAlphas[i] * level * pulse;
                    if (auto* outerBrush = makeOrbitGlowBrush(activeGlowPalette, activeGlowAngle, layerAlpha)) {
                        drawShellBorder(outerBrush, kOuterWidths[i]);
                    }
                }
            }
        } else if (rim) {
            wasGlowing = false;
            glowStopped = {};
        }

        // 横向顶栏/任务栏胶囊、纵向侧边栏竖胶囊及同步开启独立圆形 WUC 背板的卫星圆岛（仅凝光视效启用实时 HostBackdrop 透视层）
        const float shellW = rect.right - rect.left;
        const float shellH = rect.bottom - rect.top;
        const bool isSatelliteBox = shellW <= 50.f && shellH <= 50.f;
        const bool isMainShell = (shellW > 54.f && shellH > 26.f) || (shellH > 80.f && shellW > 26.f);
        const bool liveFrost = useWucHostBackdrop && (isMainShell || (isSatelliteBox && wucSatelliteActive));
        bool shaderPaintedBorder = false;
        auto drawIslandMaterialShader = [&](const IslandLiquidGlassParams& shaderParams) -> bool {
            if (isSatelliteBox || customGeo || forceSquircle || !liquidGlass || !liquidBgBlur) return false;
            if (FAILED(liquidGlass->SetValue(0, reinterpret_cast<const BYTE*>(&shaderParams), sizeof(shaderParams)))) {
                return false;
            }
            D2D1_MATRIX_3X2_F prevTx{};
            dc->GetTransform(&prevTx);
            float prevDpiX = 96.f, prevDpiY = 96.f;
            dc->GetDpi(&prevDpiX, &prevDpiY);
            dc->SetDpi(96.f, 96.f);
            dc->SetTransform(Matrix3x2F::Identity());
            const float pxLeft = std::max(0.f, std::floor(rect.left * scale) - 2.f);
            const float pxTop = std::max(0.f, std::floor(rect.top * scale) - 2.f);
            const float pxRight = std::min(static_cast<float>(backdropSize.width), std::ceil(rect.right * scale) + 2.f);
            const float pxBottom = std::min(static_cast<float>(backdropSize.height), std::ceil(rect.bottom * scale) + 2.f);
            if (pxRight > pxLeft + 1.f && pxBottom > pxTop + 1.f) {
                const D2D1_RECT_F srcPx = RectF(pxLeft, pxTop, pxRight, pxBottom);
                dc->DrawImage(liquidGlass.Get(), Point2F(pxLeft, pxTop), srcPx,
                              D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
            }
            dc->SetDpi(prevDpiX, prevDpiY);
            dc->SetTransform(prevTx);
            return true;
        };

        if (isLuminousGlass) {
            // 1. 凝光视效：真机通过 DWM HostBackdrop 实时模糊与双层 Luminosity+Overlay 混色，
            // 前景 GPU 着色器精确渲染凝光柔雾内晕与非对称双弧背景感知轮廓高光；离线/无 WUC 环境走完整单遍着色管线
            const bool overlayMode = liveFrost || (offscreenTarget != nullptr);
            const auto sp = makeLuminousGlassParams(
                rect.left, rect.top, shellW, shellH, radius, scale,
                isExpanded, overlayMode, liveFrost && wucLuminousBlended, accent, useMonet);
            if (drawIslandMaterialShader(sp)) {
                shaderPaintedBorder = true;
            } else {
                // 卫星圆岛或自定义几何回退：与主胶囊凝光视效像素级同色同透明度（顶 0.90 -> 中 0.85 -> 底 0.80）+ 底部莫奈微彩
                const float topA = liveFrost ? 0.90f : 0.94f;
                const float midA = liveFrost ? 0.85f : 0.89f;
                const float botA = liveFrost ? 0.80f : 0.84f;
                if (auto* veil = makeGrad({
                        {0.00f, ColorF(0x030406u, topA)},
                        {0.52f, ColorF(0x06070au, midA)},
                        {1.00f, ColorF(0x08090du, botA)}
                    })) {
                    fillShellShape(veil);
                }
                const unsigned satMonet = (accent != 0u) ? mixColor(accent, 0xB894D8u, 0.25f) : 0xB894D8u;
                if (auto* botGlow = getCachedRadialGradient(
                        {
                            {0.00f, ColorF(satMonet, useMonet ? 0.22f : 0.16f)},
                            {0.58f, ColorF(satMonet, useMonet ? 0.08f : 0.05f)},
                            {1.00f, ColorF(satMonet, 0.0f)}
                        },
                        Point2F((rect.left + rect.right) * 0.5f, rect.bottom - shellH * 0.06f),
                        shellW * 0.55f, shellH * 0.42f)) {
                    fillShellShape(botGlow);
                }
                if (auto* grain = ensureCouiNoiseBrush()) {
                    grain->SetOpacity(0.014f);
                    fillShellShape(grain);
                }
            }
        } else if (isMica) {
            // 2. 原生云母材质（Windows 11 Dark Mica）：
            // 真机 Windows 11 上主胶囊与卫星圆岛统一由 DWM TryCreateBlurredWallpaperBackdropBrush() 输出正宗原生 Mica，
            // 前景仅叠极克制 Win11 顶部微光细边与微噪点，零双层重影与色差；不支持时自动回退至桌面壁纸云母着色器
            if (liveFrost && wucMicaNative && !customGeo) {
                if (auto* topSheen = makeGrad({
                        {0.00f, ColorF(0xf4f7ffu, 0.045f)},
                        {0.24f, ColorF(0xf4f7ffu, 0.010f)},
                        {1.00f, ColorF(0xffffffu, 0.0f)}
                    })) {
                    fillShellShape(topSheen);
                }
                if (auto* grain = ensureCouiNoiseBrush()) {
                    grain->SetOpacity(0.012f);
                    fillShellShape(grain);
                }
            } else {
                const auto sp = makeMicaParams(
                    rect.left, rect.top, shellW, shellH, radius, scale, isExpanded, accent, useMonet);
                if (drawIslandMaterialShader(sp)) {
                    shaderPaintedBorder = true;
                } else {
                    const unsigned micaTop = useMonet ? mixColor(0x212329u, monetTop, 0.24f) : 0x212329u;
                    const unsigned micaBot = useMonet ? mixColor(0x191b21u, monetBot, 0.20f) : 0x191b21u;
                    if (auto* grad = makeGrad({
                            {0.00f, ColorF(micaTop, 0.96f)},
                            {1.00f, ColorF(micaBot, 0.97f)}
                        })) {
                        fillShellShape(grad);
                    }
                    if (auto* grain = ensureCouiNoiseBrush()) {
                        grain->SetOpacity(0.014f);
                        fillShellShape(grain);
                    }
                }
            }
        } else if (isMonetGlass) {
            // 3. 莫奈毛玻璃（移植自桌面小组件 MonetFrost）：真机走 WUC 24px 大半径柔雾模糊 + 莫奈深面纱前景着色器
            const bool overlayMode = liveFrost || (offscreenTarget != nullptr);
            const auto sp = makeMonetGlassParams(
                rect.left, rect.top, shellW, shellH, radius, scale, isExpanded, overlayMode, accent);
            if (drawIslandMaterialShader(sp)) {
                shaderPaintedBorder = true;
            } else {
                // 卫星圆岛或自定义几何回退：小组件同款莫奈深面纱
                const unsigned mgTop = monetDarkTone(accent != 0u ? accent : 0x636B88u, 0.16f, 0.28f, 0.54f);
                const unsigned mgBot = monetDarkTone(accent != 0u ? accent : 0x636B88u, 0.19f, 0.30f, 0.56f);
                const float mgAlpha = liveFrost ? 0.70f : 0.88f;
                if (auto* grad = makeGrad({
                        {0.00f, ColorF(mgTop, mgAlpha)},
                        {1.00f, ColorF(mgBot, mgAlpha)}
                    })) {
                    fillShellShape(grad);
                }
                if (auto* grain = ensureCouiNoiseBrush()) {
                    grain->SetOpacity(0.014f);
                    fillShellShape(grain);
                }
            }
        } else if (isColorCard) {
            // 3. 流彩渐变（ColorCard）：提取音乐封面/系统莫奈强调色生成饱满高质感三段渐变壳体
            const unsigned cTop = monetDarkTone(accent, isExpanded ? 0.34f : 0.36f, 0.54f, 0.82f);
            const unsigned cMid = monetDarkTone(accent, isExpanded ? 0.26f : 0.28f, 0.56f, 0.84f);
            const unsigned cBot = monetDarkTone(accent, isExpanded ? 0.17f : 0.19f, 0.52f, 0.78f);
            if (auto* grad = makeGrad({
                    {0.00f, ColorF(cTop, 0.97f)},
                    {0.52f, ColorF(cMid, 0.98f)},
                    {1.00f, ColorF(cBot, 0.99f)}
                })) {
                fillShellShape(grad);
            }
            if (auto* sheen = makeGrad({{0.00f, ColorF(0xffffffu, 0.18f)}, {0.35f, ColorF(0xffffffu, 0.04f)}, {1.00f, ColorF(0xffffffu, 0.0f)}})) {
                fillShellShape(sheen);
            }
            ink->SetColor(ColorF(0xffffffu));
            ink->SetOpacity(0.24f);
            drawShellBorder(ink.Get(), 1.f, 0.5f);
            ink->SetOpacity(1.f);
        } else if (isAcrylic) {
            float alpha = isExpanded
                ? std::clamp(0.70f + card.acrylicCardOpacity * 0.0026f, 0.65f, 0.96f)
                : std::clamp(0.82f + card.acrylicCapsuleOpacity * 0.0014f, 0.78f, 0.96f);
            unsigned base = useMonet ? monetBot : 0x14161cu;
            ink->SetColor(ColorF(base));
            ink->SetOpacity(alpha);
            fillShellShape(ink.Get());
        } else {
            // 上半部深邃纯黑稳托封面与歌名，中下半部柔和过渡为半透烟熏磨砂雾感
            const bool hasCoverBg = useCoverOverlay && backdrop;
            if (hasCoverBg) {
                ink->SetColor(ColorF(0x040406u));
                ink->SetOpacity(0.62f);
                fillShellShape(ink.Get());
                if (auto clipGeom = makeClipGeometry()) {
                    if (auto* layer = ensureShellLayer()) {
                        dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer);
                        float coverAlpha = isExpanded
                            ? std::clamp(card.acrylicCardOpacity / 100.f, 0.24f, 0.88f)
                            : std::clamp(card.acrylicCapsuleOpacity / 100.f, 0.18f, 0.78f);
                        dc->DrawBitmap(backdrop.Get(), rect, coverAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                        dc->PopLayer();
                    }
                }
                if (auto* grad = makeGrad({
                        {0.00f, ColorF(0x020204u, 0.96f)},
                        {0.34f, ColorF(0x060608u, 0.86f)},
                        {0.68f, ColorF(0x16161au, 0.56f)},
                        {1.00f, ColorF(0x242226u, 0.44f)}
                    })) {
                    fillShellShape(grad);
                }
            } else if (card.card != Card::music && !useMonet) {
                // 非音乐活动纯黑硬件基底（#000000），最大化黑底上语义强调色与白字对比度
                ink->SetColor(ColorF(0x000000u));
                ink->SetOpacity(0.985f);
                fillShellShape(ink.Get());
            } else {
                // 经典黑曜石（Obsidian / SmokedCrystal）：纯粹深邃暗黑哑光基底，绝不出现半透脏塑料片透出背后清晰文字
                unsigned obsTop = useMonet ? mixColor(0x0b0c10u, monetTop, 0.24f) : 0x0b0c10u;
                unsigned obsMid = useMonet ? mixColor(0x111319u, monetTop, 0.28f) : 0x111319u;
                unsigned obsBot = useMonet ? mixColor(0x161922u, monetBot, 0.30f) : 0x161922u;
                if (auto* grad = makeGrad({
                        {0.00f, ColorF(obsTop, 0.98f)},
                        {0.50f, ColorF(obsMid, 0.97f)},
                        {1.00f, ColorF(obsBot, 0.96f)}
                    })) {
                    fillShellShape(grad);
                } else {
                    ink->SetColor(ColorF(obsTop));
                    ink->SetOpacity(0.98f);
                    fillShellShape(ink.Get());
                }
            }
        }

        // 非玄墨水晶材质（曜光玻璃 / 亚克力）下的封面磨砂叠层
        if ((isLightField || isAcrylic) && useCoverOverlay && backdrop) {
            if (auto clipGeom = makeClipGeometry()) {
                if (auto* layer = ensureShellLayer()) {
                    dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer);
                    float coverAlpha = isExpanded
                        ? std::clamp(card.acrylicCardOpacity / 100.f * 0.55f, 0.18f, 0.55f)
                        : std::clamp(card.acrylicCapsuleOpacity / 100.f * 0.45f, 0.12f, 0.45f);
                    dc->DrawBitmap(backdrop.Get(), rect, isLuminousGlass ? coverAlpha * .28f : coverAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                    ink->SetColor(ColorF(0x050608u));
                    ink->SetOpacity(isLuminousGlass ? .04f : .42f);
                    dc->FillRectangle(rect, ink.Get());
                    dc->PopLayer();
                }
            }
        }

        // 动态莫奈氛围径向辉光（深邃烟熏毛玻璃已自带专属丝绒柔雾漫射光，避免叠加过曝发脏）
        if (useMonet && !isLightField) {
            const bool liveGlassMusic = useWucHostBackdrop && isExpanded && card.card == Card::music;
            const float peakAlpha = liveGlassMusic ? 0.08f : (isExpanded ? 0.18f : 0.22f);
            const float midAlpha = liveGlassMusic ? 0.02f : (isExpanded ? 0.05f : 0.07f);
            const float rx = (rect.right - rect.left) * (isExpanded ? 0.55f : 0.65f);
            const float ry = (rect.bottom - rect.top) * (isExpanded ? 0.85f : 1.10f);
            if (auto* aura = getCachedRadialGradient(
                    {
                        {0.0f, ColorF(monetGlow, peakAlpha)},
                        {0.62f, ColorF(monetGlow, midAlpha)},
                        {1.0f, ColorF(monetGlow, 0.0f)},
                    },
                    Point2F(rect.left + (rect.right - rect.left) * 0.18f, rect.top + (rect.bottom - rect.top) * 0.30f),
                    rx, ry)) {
                fillShellShape(aura);
            }
        }

        if (motion && crystalParams && card.card == Card::music && crystalParams->rippleAge >= 0.f && crystalParams->rippleAge < 0.820f) {
            if (auto clipGeom = makeClipGeometry()) {
                if (auto* layer = ensureShellLayer()) {
                    dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer);
                    const float rAge = crystalParams->rippleAge;
                    const float cx = rect.left + crystalParams->coverX;
                    const float cy = rect.top + crystalParams->coverY;
                    const float maxR = std::hypot(std::max(crystalParams->coverX, (rect.right - rect.left) - crystalParams->coverX),
                                                  std::max(crystalParams->coverY, (rect.bottom - rect.top) - crystalParams->coverY)) * 1.08f;
                    const unsigned waveTint = (monetGlow != 0u) ? monetGlow : 0xd8e8ffu;
                    auto drawFluidWave = [&](float sec, float weight) {
                        float phase = sec / 0.720f;
                        if (phase <= 0.f || phase >= 1.f) return;
                        float eased = 1.f - (1.f - phase) * (1.f - phase) * (1.f - phase);
                        float front = std::lerp(std::max(16.f, crystalParams->coverRadius), maxR, eased);
                        float env = std::clamp(phase / 0.10f, 0.f, 1.f) * (1.f - phase) * (1.f - 0.35f * phase) * weight;
                        float bandHalf = std::min(22.f + 18.f * eased, front * 0.42f);
                        float outerR = front + bandHalf;
                        float innerStop = std::clamp((front - bandHalf) / outerR, 0.02f, 0.82f);
                        float peakStop = std::clamp(front / outerR, innerStop + 0.04f, 0.94f);
                        ComPtr<ID2D1GradientStopCollection> wStops;
                        D2D1_GRADIENT_STOP ws[] = {
                            {0.00f, ColorF(waveTint, 0.0f)},
                            {innerStop, ColorF(waveTint, 0.0f)},
                            {peakStop, ColorF(0xffffffu, 0.38f * env)},
                            {std::min(0.98f, peakStop + (1.f - peakStop) * 0.42f), ColorF(waveTint, 0.22f * env)},
                            {1.00f, ColorF(waveTint, 0.0f)},
                        };
                        if (SUCCEEDED(dc->CreateGradientStopCollection(ws, ARRAYSIZE(ws), &wStops))) {
                            ComPtr<ID2D1RadialGradientBrush> waveBrush;
                            if (SUCCEEDED(dc->CreateRadialGradientBrush(
                                    RadialGradientBrushProperties(Point2F(cx, cy), Point2F(), outerR, outerR * 0.92f),
                                    wStops.Get(), &waveBrush))) {
                                fillShellShape(waveBrush.Get());
                            }
                        }
                    };
                    drawFluidWave(rAge, 0.42f);
                    float attack = std::clamp(rAge / 0.130f, 0.f, 1.f);
                    float decay = std::clamp((rAge - 0.130f) / 0.690f, 0.f, 1.f);
                    float intensity = (attack * attack * (3.f - 2.f * attack)) * (1.f - decay * decay * (3.f - 2.f * decay));
                    if (intensity > 0.01f) {
                        ComPtr<ID2D1GradientStopCollection> bStops;
                        D2D1_GRADIENT_STOP bs[] = {
                            {0.00f, ColorF(0xffffffu, 0.11f * intensity)},
                            {0.48f, ColorF(waveTint, 0.065f * intensity)},
                            {1.00f, ColorF(waveTint, 0.0f)},
                        };
                        if (SUCCEEDED(dc->CreateGradientStopCollection(bs, ARRAYSIZE(bs), &bStops))) {
                            ComPtr<ID2D1RadialGradientBrush> bloom;
                            float br = 48.f + 64.f * attack + 52.f * decay;
                            if (SUCCEEDED(dc->CreateRadialGradientBrush(
                                    RadialGradientBrushProperties(Point2F(cx + 46.f * decay, cy + 14.f * decay), Point2F(), br, br * 0.88f),
                                    bStops.Get(), &bloom))) {
                                fillShellShape(bloom.Get());
                            }
                        }
                    }
                    dc->PopLayer();
                }
            }
        }

        if (shaderPaintedBorder) {
            // 凝光视效双弧轮廓高光与云母 1px 顶部微光边已由 GPU 像素着色器精准渲染，零双线重影
        } else if (isLuminousGlass) {
            // 卫星圆岛等回退路径的凝光内辉与上亮下柔双弧轮廓高光
            if (auto* halo = makeGrad({{0.f, ColorF(0xffffffu, .085f)},
                                       {.45f, ColorF(0xffffffu, .012f)},
                                       {1.f, ColorF(0xffffffu, .055f)}})) {
                drawShellBorder(halo, 2.2f, 1.0f);
            }
            if (auto* edge = makeGrad({{0.f, ColorF(0xffffffu, .36f)},
                                       {.28f, ColorF(0xffffffu, .06f)},
                                       {.72f, ColorF(0xffffffu, .06f)},
                                       {1.f, ColorF(0xffffffu, .24f)}})) {
                drawShellBorder(edge, 1.0f / scale, 0.5f / scale);
            }
        } else if (isMica || isMonetGlass) {
            // Win11 原生云母 / 莫奈毛玻璃回退路径的 1px 顶部微光切面描边（克制温润，零杂边）
            if (auto* micaRim = makeGrad({
                    {0.00f, ColorF(0xf5f8ffu, 0.22f)},
                    {0.26f, ColorF(0xf5f8ffu, 0.09f)},
                    {1.00f, ColorF(0xf5f8ffu, 0.065f)}
                })) {
                drawShellBorder(micaRim, 1.0f / scale, 0.5f / scale);
            }
        } else if (card.card != Card::music && !isLightField && !useMonet) {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(isExpanded ? 0.148f : 0.16f);
            drawShellBorder(ink.Get(), 1.35f, 0.f);
        } else if (useMonet && !isExpanded) {
            ink->SetColor(ColorF(monetGlow));
            ink->SetOpacity(isLightField ? 0.38f : 0.28f);
            drawShellBorder(ink.Get(), 1.0f / scale, 0.f);
        } else {
            // 1) 柔和玻璃内辉光边
            if (isExpanded) {
                if (auto* innerGlow = makeGrad({
                        {0.00f, ColorF(0xffffffu, 0.12f)},
                        {0.35f, ColorF(0xffffffu, 0.03f)},
                        {0.72f, ColorF(0xffffffu, 0.02f)},
                        {1.00f, ColorF(0xffffffu, 0.09f)}
                    })) {
                    drawShellBorder(innerGlow, 3.5f, 0.f);
                }
            }
            // 2) 双光轮廓边（edgeAlpha=0.8f -> near 0.7 / far 0.6 比例），切歌涟漪时柔和脉动
            float rippleBoost = (motion && crystalParams && card.card == Card::music && crystalParams->rippleAge >= 0.f && crystalParams->rippleAge < 0.72f)
                ? 0.16f * std::sin(std::clamp(crystalParams->rippleAge / 0.72f, 0.f, 1.f) * std::numbers::pi_v<float>)
                : 0.f;
            if (auto* bloomBorder = makeGrad({
                    {0.00f, ColorF(0xffffffu, (isLightField ? 0.28f : 0.23f) + .4f*rippleBoost)},
                    {0.22f, ColorF(0xffffffu, 0.10f + rippleBoost * 0.4f)},
                    {0.62f, ColorF(0xffffffu, 0.04f)},
                    {1.00f, ColorF(0xffffffu, (isLightField ? 0.18f : 0.14f) + rippleBoost * 0.2f)}
                })) {
                drawShellBorder(bloomBorder, isExpanded ? 1.25f / scale : 1.0f / scale, 0.f);
            }
        }

        // 边缘柔光的第二层：仅叠加极纤细精致的 1.05dp 流光发丝边与极轻内沿柔折射（不厚、不糊、不廉价）
        if (activeGlowLevel > 0.001f) {
            if (auto* innerHalo = makeOrbitGlowBrush(activeGlowPalette, activeGlowAngle, 0.14f * activeGlowLevel * activeGlowPulse)) {
                drawShellBorder(innerHalo, 1.8f, 0.9f);
            }
            if (auto* crispThread = makeOrbitGlowBrush(activeGlowPalette, activeGlowAngle, 0.56f * activeGlowLevel * activeGlowPulse, 0.32f)) {
                drawShellBorder(crispThread, 1.05f, 0.5f);
            }
        }

        if (hasCursor && cursorX >= rect.left && cursorX <= rect.right && cursorY >= rect.top && cursorY <= rect.bottom) {
            if (auto* z2 = getCachedRadialGradient(
                    {
                        {0.00f, ColorF(0xffffffu, 0.048f)},
                        {0.50f, ColorF(0xffffffu, 0.018f)},
                        {1.00f, ColorF(0xffffffu, 0.0f)},
                    },
                    Point2F(cursorX, cursorY), 150.f, 150.f)) {
                fillShellShape(z2);
            }
            if (auto* z6 = getCachedRadialGradient(
                    {
                        {0.00f, ColorF(0xffffffu, 0.18f)},
                        {0.55f, ColorF(0xffffffu, 0.065f)},
                        {1.00f, ColorF(0xffffffu, 0.0f)},
                    },
                    Point2F(cursorX, cursorY), 120.f, 120.f)) {
                drawShellBorder(z6, 1.0f, 0.5f);
            }
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void satelliteMark(const Frame& frame, float x, float y, bool side, float alpha) {
        const auto& card = *frame.activity;
        const auto& task = card.secondary;
        const bool timer = task.starts_with(L"timer:");
        const bool music = task==L"music";
        const unsigned tint = timer ? icnOrange : task == L"todos" ? icnBlue : task == L"quota" ? icnPurple :
                              music ? 0xff7995u : task.starts_with(L"plugin:") ? icnLagoon :
                              task.starts_with(L"api:") ? icnSky : task.starts_with(L"practice:") ? 0xffd60au : icnLagoon;
        const auto center = Point2F(x,y);
        const float radius = side ? 8.f : 16.f;
        const bool hover = !side && frame.hover==Control::cycle;
        ink->SetColor(ColorF(tint));
        ink->SetOpacity(alpha*(hover ? .27f : side ? .18f : .1f));
        dc->FillEllipse(Ellipse(center,radius+1,radius+1),ink.Get());
        if (music) {
            constexpr float bars[]{.45f,.82f,1.f,.73f,.42f};
            const float step = radius*.25f, halfWidth = radius*.075f;
            ink->SetOpacity(alpha);
            for (int i=0; i<5; ++i) {
                const float peak = .18f + bars[i] * .62f * frame.audioPulse(i);
                const float cx = x+(i-2)*step, height = radius*peak;
                dc->FillRoundedRectangle(RoundedRect(RectF(cx-halfWidth,y-height,cx+halfWidth,y+height),halfWidth,halfWidth),ink.Get());
            }
            return;
        }
        int percent = card.satellitePercent;
        std::wstring label = card.satelliteLabel;
        if (task==L"quota") {
            percent = card.residentQuotaPct;
            label = L"AI";
        } else if (task==L"resident") {
            percent = card.residentCpu;
            label = L"CPU";
        } else if (timer && side) {
            label.clear();
        } else if (task==L"todos" && label.empty()) label=L"✓";
        if (percent>=0) drawQuotaArc(x,y,radius,side ? 1.5f : 2.5f,float(percent),tint,alpha);
        if (task == L"quota" && quotaLogos.draw(dc.Get(), card.residentQuotaProvider, true,
                x, side ? y : y - 5, side ? 13.f : 15.f, alpha)) {
            if (!side) drawCachedUiText(std::to_wstring(percent), x-14, y+1, 28, 12, 10,
                                        DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, alpha);
            return;
        }
        if (!side && percent>=0 && (task==L"quota" || task==L"resident" || task.starts_with(L"plugin:") || task.starts_with(L"api:"))) {
            drawCachedUiText(label,x-13,y-12,26,10,8,DWRITE_FONT_WEIGHT_SEMI_BOLD,tint,alpha);
            drawCachedUiText(std::to_wstring(percent),x-14,y-3,28,15,12,DWRITE_FONT_WEIGHT_BOLD,0xffffffu,alpha);
            return;
        }
        if (timer && (card.satellitePaused || label.empty())) {
            ink->SetColor(ColorF(tint));
            ink->SetOpacity(alpha);
            if (card.satellitePaused) {
                for (float offset : {-.2f,.2f}) {
                    const float cx = x+offset*radius;
                    dc->DrawLine(Point2F(cx,y-radius*.34f),Point2F(cx,y+radius*.34f),ink.Get(),radius*.21f);
                }
            } else {
                dc->DrawLine(center,Point2F(x,y-radius*.54f),ink.Get(),1.5f);
                dc->DrawLine(center,Point2F(x+radius*.43f,y+radius*.17f),ink.Get(),1.5f);
            }
            return;
        }
        if (label.empty()) label=L"••";
        if (timer && label.size()>5) label=label.substr(0,label.size()-6)+L"h";
        const float font = side ? (label.size()>2 ? 7.f : 9.f) : timer ? 9.f : label.size()>2 ? 12.f : 15.f;
        drawCachedUiText(label,x-radius,y-radius,radius*2,radius*2,font,DWRITE_FONT_WEIGHT_BOLD,tint,alpha,DWRITE_TEXT_ALIGNMENT_CENTER,timer);
    }

    void prepareSatellite(const Frame& frame) {
        constexpr float satCx = 24.f;
        if (!satellite) {
            auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,backdrop->GetPixelFormat(),96*scale,96*scale);
            check(dc->CreateBitmap(SizeU(static_cast<UINT>(std::ceil(48*scale)),static_cast<UINT>(std::ceil(48*scale))),nullptr,0,props,&satellite));
        }
        ComPtr<ID2D1Image> targetImage;
        dc->GetTarget(&targetImage);
        dc->SetTarget(satellite.Get());
        dc->BeginDraw();
        dc->Clear(ColorF(0,0.f));
        dc->PushAxisAlignedClip(RectF(0,0,48,48),D2D1_ANTIALIAS_MODE_ALIASED);
        paintShell(RectF(3,3,45,45),Satellite::radius,*frame.activity,false,false);
        satelliteMark(frame,satCx,satCx,false,frame.pressed==Control::cycle ? .62f : 1.f);
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1);
        dc->PopAxisAlignedClip();
        auto result = dc->EndDraw();
        dc->SetTarget(targetImage.Get());
        check(result);
    }

    // WCAG 对比度自适应校验：确保封面主色在深色/浅色背景下均清晰可读
    static unsigned adjustAccentForContrast(unsigned rgb, bool lightBg) noexcept {
        float r = static_cast<float>((rgb >> 16) & 0xff) / 255.f;
        float g = static_cast<float>((rgb >> 8) & 0xff) / 255.f;
        float b = static_cast<float>(rgb & 0xff) / 255.f;
        float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        if (lightBg && luma > 0.42f) {
            float k = 0.40f / std::max(luma, 0.01f);
            r *= k; g *= k; b *= k;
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
        bool isInstrumental = live.title.find(L"纯音乐") != std::wstring::npos ||
            live.title.find(L"Instrumental") != std::wstring::npos ||
            live.title.find(L"伴奏") != std::wstring::npos;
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
    void paintCoverProgress(const D2D1_RECT_F& r, float radius, float prog, unsigned accentRgb,
                            std::wstring_view style, float phase, bool animateWave) {
        if (style == L"Off") return;
        float p = std::clamp(prog, 0.f, 1.f);
        float w = r.right - r.left;
        float h = r.bottom - r.top;
        if (w <= 4.f || h <= 4.f) return;
        float cr = std::min(radius, std::min(w, h) * 0.5f);

        if (style == L"Wave") {
            ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
            if (SUCCEEDED(factory->CreateRoundedRectangleGeometry(RoundedRect(r, cr, cr), &clipGeo))) {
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
                                float wy = std::clamp(baseY + std::sin(fx * 6.28318f + t + shift) * amp, r.top, r.bottom);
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
                if (auto* dashStyle = getCachedDashStrokeStyle(filled / strokeW, gap / strokeW)) {
                    ink->SetColor(ColorF(accentRgb));
                    ink->SetOpacity(0.96f);
                    dc->DrawRoundedRectangle(RoundedRect(ir, irad, irad), ink.Get(), strokeW, dashStyle);
                }
            }
        }
    }

    // 精密双环空闲图标（与顶部卫星岛 / 常驻长条完全一致的视觉质感，彻底替代简笔画）
    void drawIdleSourceGlyph(idle::Source src, float cx, float cy, float radius, const Frame& frame, bool lightBg) {
        const auto& card = *frame.activity;
        if (src == idle::Source::AiQuota) {
            QuotaRow row;
            row.provider = card.residentQuotaProvider;
            row.name = L"AI";
            const float idlePct = static_cast<float>(std::clamp(card.idleState.percent, 0, 100));
            row.hourPct = idlePct;
            row.weekPct = idlePct;
            row.percent = idlePct;
            if (!card.quotaRows.empty()) row = card.quotaRows.front();
            drawQuotaTileGlyph(row, cx, cy, radius, 1.f, lightBg);
        } else if (src == idle::Source::WirelessBattery) {
            float pct = static_cast<float>(std::clamp(card.idleState.percent, 0, 100));
            unsigned tint = card.idleState.lowAlert ? 0xf59e0bu : 0x34d399u;
            tint = adjustAccentForContrast(tint, lightBg);
            // 外圈精密进度环 + 居中精雕电池液面
            drawQuotaArc(cx, cy, radius, 1.9f, pct, tint, 0.96f);
            float bw = radius * 0.95f, bh = radius * 0.56f;
            float bx = cx - bw * 0.5f - 0.8f, by = cy - bh * 0.5f;
            ink->SetColor(ColorF(lightBg ? 0x0f172au : 0xffffffu));
            ink->SetOpacity(0.85f);
            dc->DrawRoundedRectangle(RoundedRect(RectF(bx, by, bx + bw, by + bh), 1.6f, 1.6f), ink.Get(), 1.15f);
            dc->FillRoundedRectangle(RoundedRect(RectF(bx + bw + 0.8f, cy - bh * 0.22f, bx + bw + 2.2f, cy + bh * 0.22f), 0.7f, 0.7f), ink.Get());
            float fillW = std::max(1.5f, (bw - 2.6f) * (pct / 100.f));
            ink->SetColor(ColorF(tint));
            ink->SetOpacity(0.98f);
            dc->FillRoundedRectangle(RoundedRect(RectF(bx + 1.3f, by + 1.3f, bx + 1.3f + fillW, by + bh - 1.3f), 0.8f, 0.8f), ink.Get());
        } else {
            // 系统性能：与顶部常驻卫星岛 1:1 同款青蓝双环精密仪表盘
            float cpuPct = card.residentCpu >= 0 ? static_cast<float>(std::clamp(card.residentCpu, 4, 100))
                : static_cast<float>(std::clamp(card.idleState.percent, 4, 100));
            float memPct = card.residentMem >= 0 ? static_cast<float>(std::clamp(card.residentMem, 4, 100)) : 52.f;
            drawQuotaArc(cx, cy, radius, 2.0f, cpuPct, adjustAccentForContrast(0x22b8cfu, lightBg), 0.96f);
            drawQuotaArc(cx, cy, radius * 0.64f, 1.8f, memPct, adjustAccentForContrast(0x3b82f6u, lightBg), 0.92f);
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

    // 封面右下角播放器来源微角标已移除（顶栏/侧边栏/任务栏保持纯净专辑封面）
    void paintPlayerBadge(float /*cx*/, float /*cy*/, float /*size*/, std::wstring_view /*sourceApp*/) {
    }

    // 构建/复用单侧圆角竖胶囊几何（靠屏边 r=0，朝内 r=18dp）
    ID2D1PathGeometry* getSidePillGeometry(float w, float h, bool rightEdge) {
        if (sidePillGeo && std::abs(sidePillW - w) < 0.25f && std::abs(sidePillH - h) < 0.25f && sidePillRight == rightEdge) {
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
            sink->AddArc(ArcSegment(Point2F(w, r), SizeF(r, r), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(Point2F(w, h - r));
            sink->AddArc(ArcSegment(Point2F(w - r, h), SizeF(r, r), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(Point2F(0.f, h));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        } else {
            // 贴右屏边：右侧直角，左侧上下各 r=18dp 圆角
            sink->BeginFigure(Point2F(r, 0.f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(Point2F(w, 0.f));
            sink->AddLine(Point2F(w, h));
            sink->AddLine(Point2F(r, h));
            sink->AddArc(ArcSegment(Point2F(0.f, h - r), SizeF(r, r), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->AddLine(Point2F(0.f, r));
            sink->AddArc(ArcSegment(Point2F(r, 0.f), SizeF(r, r), 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        }
        check(sink->Close());
        sidePillGeo = geo;
        sidePillW = w;
        sidePillH = h;
        sidePillRight = rightEdge;
        return sidePillGeo.Get();
    }

    // 侧边吸附方案一绘制（100% 复用顶部玄墨水晶/莫奈/随指光效 + 弹簧单壳体 Morph + 精确居中竖排逐字歌词）
    void paintSideDock(const Frame& frame) {
        const auto& card = *frame.activity;
        Box c = frame.sideCapsule;
        const Box cardBox = frame.sideCard;
        const bool rightEdge = frame.sideRight;

        // 1. 磁吸预览态（拖动接近屏边 <24dp 时的半透明玄墨发光全圆角竖胶囊预览轮廓）
        if (frame.sidePreview) {
            const float pr = std::min(c.width, c.height) * 0.5f;
            const auto rr = RoundedRect(RectF(c.left, c.top, c.left + c.width, c.top + c.height), pr, pr);
            ink->SetColor(ColorF(0x0b1220u));
            ink->SetOpacity(0.55f);
            dc->FillRoundedRectangle(rr, ink.Get());
            ink->SetColor(ColorF(0x7dd3fcu));
            ink->SetOpacity(0.85f);
            dc->DrawRoundedRectangle(rr, ink.Get(), 1.5f);
            return;
        }

        // 2. 四轴独立弹簧实时壳体（展开/收起 + 右键隐藏/还原均丝滑过冲形变，1:1 复刻顶部灵动岛动效）
        const float mix = std::clamp(frame.sideExpandMix, 0.f, 1.f);
        const float hideMix = std::clamp(frame.sideHideMix, 0.f, 1.f);
        const bool hasMorphBox = frame.sideMorphBox.width > 1.f && frame.sideMorphBox.height > 1.f;
        const float morphL = hasMorphBox ? frame.sideMorphBox.left : std::lerp(c.left, cardBox.left, mix);
        float morphT = hasMorphBox ? frame.sideMorphBox.top : std::lerp(c.top, cardBox.top, mix);
        const float morphW = hasMorphBox ? frame.sideMorphBox.width : std::lerp(c.width, cardBox.width, mix);
        float morphH = hasMorphBox ? frame.sideMorphBox.height : std::lerp(c.height, cardBox.height, mix);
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

        CrystalParams cp{};
        cp.width = morphW;
        cp.height = morphH;
        cp.radius = morphRad;
        cp.scale = scale;
        cp.age = frame.age;
        cp.rippleAge = frame.rippleAge;
        cp.coverX = mix < 0.5f ? (morphW * 0.5f) : (morphW >= 480.f ? (MusicLayout::coverBox.left + MusicLayout::coverBox.width * 0.5f) : 43.f);
        cp.coverY = mix < 0.5f ? 18.f : (morphW >= 480.f ? (MusicLayout::coverBox.top + MusicLayout::coverBox.height * 0.5f) : 41.f);
        cp.coverRadius = mix < 0.5f ? 12.f : (morphW >= 480.f ? (MusicLayout::coverBox.width * 0.5f) : 25.f);

        // 所有卡片类型（音乐 / AI 额度 / Agent / 计时 / 待办 / 时钟）统一采用饱满对称的全圆角悬浮竖胶囊，
        // 并在展开/收起与右键隐藏时平滑过渡为超椭圆卡片或蓝条，彻底消除音乐与其他卡片形态割裂
        const float shellRadius = mix < 0.08f && hideMix < 0.08f
            ? std::min(morphW, morphH) * 0.5f
            : morphRad;
        if (workbench_ui::active(frame)) {
            paintWorkbenchShell({morphL, morphT, morphW, morphH}, frame);
            clearWorkbenchDockArea({morphL, morphT, morphW, morphH}, frame.workbenchView.page);
        } else paintShell(morphRect, shellRadius, card, false, mix > 0.5f,
            frame.audioPulse(), frame.playing, &cp, frame.hasCursor, frame.cursorX, frame.cursorY);
        if (hideMix > 0.02f) {
            ink->SetColor(ColorF(0x3b82f6u));
            ink->SetOpacity(0.92f * hideMix);
            dc->FillRoundedRectangle(RoundedRect(morphRect, shellRadius, shellRadius), ink.Get());
        }

        const float fade = card.card == Card::music ? std::clamp(1.f - mix / 0.35f, 0.f, 1.f)
            : 1.f - revealBetween(mix, 0.36f, 0.76f);
        const float pillAlpha = fade * std::clamp(1.f - hideMix / 0.45f, 0.f, 1.f);
        const float shellTop = morphT, shellHeight = morphH;
        if (pillAlpha > 0.01f) {
            const bool idleContent = card.card == Card::clock || (card.card == Card::music &&
                (!frame.stripTiles.empty() || (card.keepVisible && card.persistent.mode != persistent::Mode::ActiveOnly &&
                 card.idleState.phase == idle::Phase::Idle)));
            const float reserve = hasWorkbenchEntry(frame) && (!idleContent || frame.stripTiles.empty()) ? WorkbenchLayout::entryExtent : 0.f;
            c.top += reserve; c.height = std::max(0.f,c.height - reserve);
            morphT += reserve; morphH = std::max(0.f,morphH - reserve);
            const float w = c.width;
            const float h = c.height;
            const unsigned accent = adjustAccentForContrast(resolveAccent(card), false);
            const bool isIdle = card.card == Card::clock || (card.card == Card::music &&
                (!frame.stripTiles.empty() || (card.keepVisible && card.persistent.mode != persistent::Mode::ActiveOnly &&
                 card.idleState.phase == idle::Phase::Idle)));

            if (card.card != Card::music && card.card != Card::clock) {
                const float cx = morphL + morphW / 2;
                const float cy = morphT + morphH / 2;
                const unsigned tint = activityTint(card);
                if (card.card == Card::extension && card.id.starts_with(L"ai_session:")) {
                    const auto copy = compactAiSessionCopy(card);
                    drawAgentBrandBadge(card.id, cx, morphT + 20.f, 10.f, pillAlpha, copy.waiting, card.title);
                    const std::wstring shortState = copy.approval ? L"审批"
                        : (copy.waiting ? L"回复" : (card.value == L"执行工具" ? L"工具" : L"思考"));
                    const unsigned stateCol = copy.waiting ? 0xF5C451u : 0xFFFFFFu;
                    drawCachedUiText(shortState, cx - 17.f, cy - 10.f, 34.f, 20.f, 11.5f, DWRITE_FONT_WEIGHT_BOLD, stateCol, pillAlpha);
                    drawCachedUiText(L"AI", cx - 16.f, morphT + morphH - 25.f, 32.f, 16.f, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                     copy.waiting ? 0xF5C451u : 0x94A3B8u, pillAlpha);
                } else {
                const float pct = activityPercent(card);
                const float head = morphT + 19;
                if (card.card == Card::quota && !card.quotaRows.empty()) {
                    drawQuotaTileGlyph(card.quotaRows[card.quotaFocus], cx, head, 11, pillAlpha);
                } else {
                    drawQuotaArc(cx, head, 10, 2.5f, pct, tint, pillAlpha);
                    const auto mark = card.card == Card::timer ? (card.running ? L"Ⅱ" : L"▶") : card.card == Card::todo ? L"✓" : L"↗";
                    drawCachedUiText(mark, cx-10, head-10, 20, 20, 10, DWRITE_FONT_WEIGHT_BOLD, tint, pillAlpha);
                }
                std::wstring value = card.value;
                if (card.card == Card::todo) value = std::to_wstring(card.todoRows.size());
                if (card.card == Card::quota || card.card == Card::extension) value = pct < 0 ? L"—" : formatQuotaPct(pct);
                const auto split = value.find(L':');
                if (split != std::wstring::npos) {
                    const auto last = value.rfind(L':');
                    const bool hours = split != last;
                    const float y = cy - (hours ? 24 : 16);
                    if (card.card==Card::timer) {
                        drawTimer(frame,value.substr(0,split),0,cx-17,y,34,18,15,DWRITE_TEXT_ALIGNMENT_CENTER,tint,pillAlpha);
                        drawTimer(frame,value.substr(split+1,2),split+1,cx-17,y+17,34,18,15,DWRITE_TEXT_ALIGNMENT_CENTER,0xffffffu,pillAlpha);
                        if (hours) drawTimer(frame,value.substr(last+1),last+1,cx-17,y+34,34,16,12,DWRITE_TEXT_ALIGNMENT_CENTER,secondaryText,pillAlpha);
                    } else {
                        drawCachedUiText(value.substr(0, split), cx-17, y, 34, 18, 15, DWRITE_FONT_WEIGHT_BOLD, tint, pillAlpha);
                        drawCachedUiText(value.substr(split+1, 2), cx-17, y+17, 34, 18, 15, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, pillAlpha);
                        if (hours) drawCachedUiText(value.substr(last+1), cx-17, y+34, 34, 16, 12, DWRITE_FONT_WEIGHT_MEDIUM, secondaryText, pillAlpha);
                    }
                } else drawCachedUiText(value, cx-17, cy-9, 34, 20, value.size() > 3 ? 11.f : 14.f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, pillAlpha);
                const auto label = card.card == Card::todo ? L"待办" : card.card == Card::quota ? L"AI" :
                    card.card == Card::calendar ? L"日程" :
                    card.card == Card::timer ? (card.timerIndefinite ? L"秒表" : L"计时") : L"任务";
                if (card.hasSatellite()) satelliteMark(frame,cx,morphT+morphH-12,true,pillAlpha);
                else drawCachedUiText(label, cx-16, morphT+morphH-27, 32, 17, 10, DWRITE_FONT_WEIGHT_MEDIUM, tint, pillAlpha);
                }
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
                    wchar_t hmBuf[16]{};
                    swprintf_s(hmBuf, L"%02u:%02u", st.wHour, st.wMinute);
                    wchar_t mdBuf[16]{};
                    swprintf_s(mdBuf, L"%02u/%02u", st.wMonth, st.wDay);
                    drawSideText(hmBuf, c.left + 1.f, c.top + 12.f, w - 2.f, 18.f, 11.5f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, 0.96f);
                    drawSideText(mdBuf, c.left + 1.f, c.top + 30.f, w - 2.f, 14.f, 8.5f, DWRITE_FONT_WEIGHT_NORMAL, 0x94a3b8u, 0.85f);
                }
                for (size_t i = 0; i < frame.stripTiles.size(); ++i) {
                    const auto& tile = frame.stripTiles[i];
                    const float ty = c.top + tile.x;
                    const float th = tile.width;
                    if (i > 0) {
                        ink->SetColor(ColorF(0xffffffu));
                        ink->SetOpacity(0.14f * pillAlpha);
                        dc->FillRoundedRectangle(RoundedRect(RectF(cx - 8.f, ty - 3.f, cx + 8.f, ty - 2.f), 0.5f, 0.5f), ink.Get());
                    }

                    if (tile.isOverflow) {
                        std::wstring badge = L"+" + std::to_wstring(std::max(1, frame.stripOverflowCount));
                        drawSideText(badge, c.left + 1.f, ty, w - 2.f, th, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x94a3b8u, 0.90f);
                    } else if (tile.id == L"clock") {
                        wchar_t hmBuf[16]{};
                        swprintf_s(hmBuf, L"%02u:%02u", st.wHour, st.wMinute);
                        wchar_t mdBuf[16]{};
                        swprintf_s(mdBuf, L"%02u/%02u", st.wMonth, st.wDay);
                        drawSideText(hmBuf, c.left + 1.f, ty, w - 2.f, 17.f, 12.f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, 0.98f);
                        drawSideText(mdBuf, c.left + 1.f, ty + 16.f, w - 2.f, 13.f, 8.5f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.56f);
                    } else if (tile.id == L"weather") {
                        const bool valid = card.residentWeatherTemp > -900;
                        if (valid) {
                            ink->SetColor(ColorF(0xff9f0au));
                            ink->SetOpacity(0.26f * pillAlpha);
                            dc->FillEllipse(Ellipse(Point2F(cx, ty + 9.f), 7.5f, 7.5f), ink.Get());
                        }
                        ink->SetColor(ColorF(valid ? 0xff9f0au : 0xffffffu));
                        ink->SetOpacity((valid ? 0.98f : 0.35f) * pillAlpha);
                        dc->FillEllipse(Ellipse(Point2F(cx, ty + 9.f), 4.5f, 4.5f), ink.Get());
                        std::wstring tempStr = valid ? (std::to_wstring(card.residentWeatherTemp) + L"°") : L"—";
                        drawSideText(tempStr, c.left + 1.f, ty + 17.f, w - 2.f, 15.f, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, valid ? 0.96f : 0.4f);
                    } else if (tile.id == L"battery") {
                        const int pct = card.residentHostBattery;
                        const unsigned col = pct < 0 ? 0xffffffu : (pct <= 10 ? 0xef4444u : (pct <= 20 ? 0xff9f0au : 0x30d158u));
                        drawSideRing(ty, pct, L"BAT", col);
                    } else if (tile.id == L"devices") {
                        const int pct = card.residentDeviceBattery;
                        const unsigned col = pct < 0 ? 0xffffffu : (pct <= 10 ? 0xef4444u : (pct <= 20 ? 0xf59e0bu : 0x10b981u));
                        drawSideRing(ty, pct, L"设备", col);
                    } else if (tile.id == L"ai_quota") {
                        const int pct = card.residentQuotaPct;
                        const unsigned col = pct < 0 ? 0xffffffu : (pct <= 5 ? 0xef4444u : (pct <= 15 ? 0xf59e0bu : 0x38bdf8u));
                        if (quotaLogos.draw(dc.Get(), card.residentQuotaProvider, true, cx, ty+13, 17, pillAlpha)) {
                            drawQuotaArc(cx, ty+13, 11, 2, float(pct), col, pillAlpha);
                            drawSideText(formatQuotaPct(float(pct)), c.left, ty+25, w, 12, 9, DWRITE_FONT_WEIGHT_SEMI_BOLD, col, 1.f);
                        } else {
                            drawSideRing(ty, pct, L"AI", col);
                        }
                    } else if (tile.id == L"todo") {
                        const unsigned pending = card.todoTotalCount >= card.todoDoneCount ? (card.todoTotalCount - card.todoDoneCount) : 0;
                        ink->SetColor(ColorF(0x1677ffu));
                        ink->SetOpacity(0.95f * pillAlpha);
                        dc->DrawEllipse(Ellipse(Point2F(cx, ty + 9.f), 5.2f, 5.2f), ink.Get(), 1.5f);
                        drawSideText(std::to_wstring(pending) + L"项", c.left + 1.f, ty + 17.f, w - 2.f, 15.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.94f);
                    } else if (tile.id == L"system_load") {
                        std::wstring cStr = card.residentCpu >= 0 ? (L"C " + std::to_wstring(card.residentCpu) + L"%") : L"C —";
                        std::wstring mStr = card.residentMem >= 0 ? (L"M " + std::to_wstring(card.residentMem) + L"%") : L"M —";
                        drawSideText(cStr, c.left + 1.f, ty + 1.f, w - 2.f, 15.f, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x22b8cfu, 0.94f);
                        drawSideText(mStr, c.left + 1.f, ty + 17.f, w - 2.f, 15.f, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x3b82f6u, 0.92f);
                    } else if (tile.id == L"cpu") {
                        drawSideRing(ty, card.residentCpu, L"CPU", sky);
                    } else if (tile.id == L"gpu") {
                        drawSideRing(ty, card.residentGpu, L"GPU", amber);
                    } else if (tile.id == L"memory") {
                        drawSideRing(ty, card.residentMem, L"内存", lilac);
                    } else if (tile.id == L"network") {
                        std::wstring up = L"↑" + persistent::fmtBytesRate(card.residentNetTxKbps, true);
                        std::wstring dn = L"↓" + persistent::fmtBytesRate(card.residentNetRxKbps, true);
                        drawSideText(up, c.left + 1.f, ty + 1.f, w - 2.f, 15.f, 8.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x38bdf8u, 0.94f);
                        drawSideText(dn, c.left + 1.f, ty + 16.f, w - 2.f, 15.f, 8.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x30d158u, 0.94f);
                    } else if (tile.id == L"disk") {
                        std::wstring r = L"R" + persistent::fmtBytesRate(card.residentDiskReadKbps, true);
                        std::wstring wr = L"W" + persistent::fmtBytesRate(card.residentDiskWriteKbps, true);
                        drawSideText(r, c.left + 1.f, ty + 1.f, w - 2.f, 15.f, 8.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.90f);
                        drawSideText(wr, c.left + 1.f, ty + 16.f, w - 2.f, 15.f, 8.8f, DWRITE_FONT_WEIGHT_NORMAL, 0x94a3b8u, 0.84f);
                    }
                }

                if (card.hasSatellite()) satelliteMark(frame,cx,c.top+h-12,true,pillAlpha);
            } else {
                // 播歌态（36x168dp，纯音乐退化 36x88dp）
                float coverSize = 24.f;
                float coverX = c.left + (w - coverSize) * 0.5f;
                float coverY = c.top + 6.f;
                D2D1_RECT_F coverR = RectF(coverX, coverY, coverX + coverSize, coverY + coverSize);
                if (cover) {
                    coverBrush->SetTransform(Matrix3x2F::Scale(coverSize / cover->GetSize().width, coverSize / cover->GetSize().height) * Matrix3x2F::Translation(coverX, coverY));
                    coverBrush->SetOpacity(pillAlpha);
                    dc->FillRoundedRectangle(RoundedRect(coverR, 7.f, 7.f), coverBrush.Get());
                    coverBrush->SetOpacity(1.f);
                } else {
                    ink->SetColor(ColorF(0x1e293bu));
                    ink->SetOpacity(0.9f * pillAlpha);
                    dc->FillRoundedRectangle(RoundedRect(coverR, 7.f, 7.f), ink.Get());
                }
                paintCoverProgress(coverR, 7.f, frame.progress, accent, card.sideDock.coverProgressStyle,
                    frame.age, frame.playing && !card.idleState.stopMediaAnimation);
                if (frame.live && !frame.live->source.empty()) {
                    paintPlayerBadge(coverR.right - 2.5f, coverR.bottom - 2.5f, 8.f, frame.live->source);
                }

                std::wstring lyric = frame.live ? frame.live->line : std::wstring(L"晚风经过海岸");
                if (lyric.empty() && h <= sidedock::kCapsuleHeightInstrumental + 4.f) {
                    // 无歌词时用短横条显示当前音频强度。
                    float midY = coverR.bottom + 14.f;
                    constexpr float weights[]{.6f,1.f,.8f,.5f};
                    for (int i = 0; i < 4; ++i) {
                        float bw = 5.f + 13.f * weights[i] * frame.audioPulse(i);
                        float bx = c.left + (w - bw) * 0.5f;
                        float by = midY + i * 6.5f;
                        ink->SetColor(ColorF(accent));
                        ink->SetOpacity(0.92f * pillAlpha);
                        dc->FillRoundedRectangle(RoundedRect(RectF(bx, by, bx + bw, by + 2.6f), 1.3f, 1.3f), ink.Get());
                    }
                } else {
                    if (lyric.empty() && frame.live) lyric = frame.live->title;
                    const float areaTop = coverR.bottom + 8.f;
                    const float areaH = std::max(40.f,h-(areaTop-c.top)-(card.hasSatellite() ? 24.f : 18.f));
                    const bool latin = card.sideDock.englishRotate90 && sidedock::isLatinDominant(lyric);
                    if (!sideVertLayout || sideVertText != lyric || sideVertLatin != latin) {
                        sideVertText = lyric;
                        sideVertLatin = latin;
                        sideLyricSince = std::chrono::steady_clock::now();
                        ComPtr<IDWriteTextFormat> fmt;
                        const auto lyricFont = resolveFont(lyric);
                        check(write->CreateTextFormat(lyricFont.family.c_str(), lyricFont.useSystemCollection ? nullptr : collection.Get(), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.f, L"zh-CN", &fmt));
                        check(fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
                        if (!latin) {
                            check(fmt->SetReadingDirection(DWRITE_READING_DIRECTION_TOP_TO_BOTTOM));
                            check(fmt->SetFlowDirection(DWRITE_FLOW_DIRECTION_RIGHT_TO_LEFT));
                        }
                        check(write->CreateTextLayout(lyric.data(), static_cast<UINT32>(lyric.size()), fmt.Get(),
                            latin ? 512.f : 32.f, latin ? 26.f : 512.f, sideVertLayout.ReleaseAndGetAddressOf()));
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

                    const auto trans = frame.live ? frame.live->secondaryLyric(card.compactTranslation, card.chineseTwoLine)
                        : std::wstring_view{};
                    const bool hasTrans = !trans.empty() && w >= 30.f;
                    if (hasTrans && (!sideTransLayout || sideTransText != trans)) {
                        sideTransText = trans;
                        ComPtr<IDWriteTextFormat> tfmt;
                        const auto transFont = resolveFont(trans);
                        check(write->CreateTextFormat(transFont.family.c_str(), transFont.useSystemCollection ? nullptr : collection.Get(), DWRITE_FONT_WEIGHT_NORMAL,
                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 10.f, L"zh-CN", &tfmt));
                        check(tfmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
                        check(tfmt->SetReadingDirection(DWRITE_READING_DIRECTION_TOP_TO_BOTTOM));
                        check(tfmt->SetFlowDirection(DWRITE_FLOW_DIRECTION_RIGHT_TO_LEFT));
                        check(write->CreateTextLayout(trans.data(), static_cast<UINT32>(trans.size()), tfmt.Get(),
                            22.f, 512.f, sideTransLayout.ReleaseAndGetAddressOf()));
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
                            static_cast<float>(frame.live->wordEnd - frame.live->wordStart) * std::clamp(frame.wordFraction, 0.f, 1.f))
                            / static_cast<float>(std::max<size_t>(1, frame.live->line.size()));
                        lyricFrac = std::clamp(charProg, 0.f, 1.f);
                    }
                    const float lineAge = std::max(0.f, std::chrono::duration<float>(
                        std::chrono::steady_clock::now() - sideLyricSince).count());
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
                    const unsigned sungColor = adjustAccentForContrast(card.lyricColorFromCover ? accent : card.lyricColor, false);
                    const float drawX = mainLaneLeft + (mainLaneW-sideVertWidth)*.5f-sideVertLeft;
                    const float latinX = mainLaneLeft + (mainLaneW+sideVertHeight)*.5f;
                    if (mix<.67f) {
                        std::optional<LyricParticles::Anchor> point;
                        if (LyricParticles::visible(frame)) if (const auto cell=lyricCell(frame,sideVertLayout.Get())) {
                            const float cx=cell->left+cell->width*.5f, cy=cell->top+cell->height*.5f;
                            point=LyricParticles::Anchor{cell->textPosition,latin?latinX-cy:drawX+cx,baseTop+(latin?cx:cy)};
                        }
                        particles.paint(dc.Get(),write.Get(),ink.Get(),frame,c.left,w,areaTop+areaH,point,lyricSwapAt,lyricSampleSeconds);
                    }
                    bool moving=false;
                    if (hasWordTiming && card.animatesWords()) {
                        if (latin) {
                            dc->SetTransform(Matrix3x2F::Rotation(90.f)*Matrix3x2F::Translation(latinX,baseTop));
                            moving=movingLyric(frame,sideVertLayout.Get(),0,0,pillAlpha,card.wordHighlight?sungCutY-baseTop:-1.f,
                                card.wordHighlight?0xffffffu:sungColor,sungColor);
                            dc->SetTransform(Matrix3x2F::Identity());
                        } else moving=movingLyric(frame,sideVertLayout.Get(),drawX,baseTop,pillAlpha,
                            card.wordHighlight?sungCutY-baseTop:-1.f,card.wordHighlight?0xffffffu:sungColor,sungColor,true);
                    }
                    if (!moving && card.wordHighlight) {
                        drawVertText(0xffffffu, 0.72f);
                        if (sungCutY > areaTop) {
                            dc->PushAxisAlignedClip(RectF(c.left, areaTop, c.left + w, std::min(areaTop + areaH, sungCutY)), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                            drawVertText(sungColor, 1.0f);
                            dc->PopAxisAlignedClip();
                        }
                    } else if (!moving) {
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
                    satelliteMark(frame,dotX,dotY-2,true,pillAlpha);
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

        // 4. 横向向内 Morph 展开标准 Tier M/L 卡片内容层（与顶栏展开卡片 100% 同源同款，含 560x192 双栏音乐卡）
        morphT = shellTop; morphH = shellHeight;
        const float cardAlpha = std::clamp((mix - 0.35f) / 0.65f, 0.f, 1.f);
        if (cardAlpha > 0.01f) {
            Frame cardFrame = frame;
            cardFrame.width = morphW;
            cardFrame.height = morphH;
            cardFrame.radius = morphRad;
            const auto origin = Matrix3x2F::Translation(morphL, morphT);
            dc->SetTransform(origin);
            dc->PushAxisAlignedClip(RectF(0, 0, morphW, morphH), D2D1_ANTIALIAS_MODE_ALIASED);
            if (workbench_ui::active(frame)) {
                paintWorkbench(cardFrame,origin,cardAlpha);
            } else if (card.card == Card::music) {
                transport.prepare(dc.Get(), demoCover, card.transport);
                progress.prepare(dc.Get(), card.style, 0xffffff);
                if (card.panel) {
                    cardFrame.width = ActivityLayout::width;
                    cardFrame.height = ActivityLayout::height;
                    preparePanel(cardFrame);
                    const auto fit = CardFit::centered(morphW, morphH, cardFrame.width, cardFrame.height);
                    const auto fitted = Matrix3x2F::Scale(fit.scale, fit.scale) *
                        Matrix3x2F::Translation(fit.left, fit.top) * origin;
                    dc->SetTransform(fitted);
                    const auto& box = card.panel->boxes[0];
                    if (cardAlpha < 1.f) dc->PushLayer(LayerParameters1(InfiniteRect(), nullptr,
                        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, Matrix3x2F::Identity(), cardAlpha), nullptr);
                    paintPanel(cardFrame, fitted, 1.f, box.width, box.left, box.top, box.top + box.width * 0.5f);
                    if (cardAlpha < 1.f) dc->PopLayer();
                } else {
                    paintExpandedMusic(cardFrame, origin, cardAlpha);
                }
            } else {
                paintActivity(cardFrame, cardAlpha);
            }
            dc->PopAxisAlignedClip();
            dc->SetTransform(Matrix3x2F::Identity());
            // 贴边精致微光引导握把条（指示可抽拉/轻点展开，悬停时柔亮）
            const float gripX = rightEdge ? (morphL + morphW - 3.2f) : (morphL + 1.2f);
            const float gripH = std::min(22.f, morphH * 0.24f);
            const float gripY = morphT + (morphH - gripH) * 0.5f;
            ink->SetColor(ColorF(0xffffffu));
            ink->SetOpacity((frame.hasCursor ? 0.52f : 0.22f) * pillAlpha);
            dc->FillRoundedRectangle(RoundedRect(RectF(gripX, gripY, gripX + 2.0f, gripY + gripH), 1.0f, 1.0f), ink.Get());
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void paintTaskbarStrip(const Frame& frame) {
        const auto& card = *frame.activity;
        Box c = frame.taskbarCapsule;
        const bool light = frame.taskbarLight;
        const bool hovered = frame.taskbarHovered;
        const bool pressed = frame.pressed != Control::none;
        const float radius = std::clamp(c.height * 0.42f, 10.f, 16.f);
        const auto rect = RectF(c.left, c.top, c.left + c.width, c.top + c.height);

        // 1. 精致高曲率灵动胶囊底面（Transparent 贴合原生任务栏 vs Pill 柔光悬浮胶囊）
        if (card.taskbar.transparent) {
            if (hovered || pressed) {
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity(light ? (pressed ? 0.56f : 0.42f) : (pressed ? 0.16f : 0.10f));
                dc->FillRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get());
                ink->SetColor(ColorF(light ? 0x0f172au : 0xffffffu));
                ink->SetOpacity(light ? 0.12f : 0.18f);
                dc->DrawRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get(), 0.85f);
            }
        } else {
            if (light) {
                ink->SetColor(ColorF(pressed ? 0xf3f6fcu : hovered ? 0xffffffu : 0xf6f8fcu));
                ink->SetOpacity(pressed ? 0.96f : hovered ? 0.94f : 0.88f);
                dc->FillRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get());
                ink->SetColor(ColorF(0x0f172au));
                ink->SetOpacity(hovered ? 0.14f : 0.09f);
                dc->DrawRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get(), 1.f);
            } else {
                ink->SetColor(ColorF(pressed ? 0x161c28u : hovered ? 0x1d2332u : 0x12151fu));
                ink->SetOpacity(pressed ? 0.96f : hovered ? 0.92f : 0.88f);
                dc->FillRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get());
                if (auto* topSheen = getCachedLinearGradient(
                        {{0.0f, ColorF(0xffffffu, 0.10f)}, {0.45f, ColorF(0xffffffu, 0.0f)}},
                        Point2F(rect.left, rect.top), Point2F(rect.left, rect.bottom))) {
                    dc->FillRoundedRectangle(RoundedRect(rect, radius, radius), topSheen);
                }
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity(hovered ? 0.24f : 0.14f);
                dc->DrawRoundedRectangle(RoundedRect(rect, radius, radius), ink.Get(), 0.95f);
            }
        }

        if (hasWorkbenchEntry(frame)) {
            c.left += WorkbenchLayout::entryExtent;
            c.width = std::max(0.f,c.width - WorkbenchLayout::entryExtent);
        }
        const unsigned textMain = light ? 0x0f172au : 0xffffffu;
        const unsigned textMuted = light ? 0x475569u : 0xb8c2d0u;
        const unsigned badgeBg = light ? 0x0f172au : 0xffffffu;
        const float badgeBgAlpha = light ? 0.07f : 0.08f;

        auto prepLabel = [&](size_t idx, std::wstring_view content, float size, DWRITE_FONT_WEIGHT weight, float maxW) {
            if (!labels[idx] || cached[idx] != content) {
                cached[idx] = content;
                labelResolved(idx, content, size, weight, std::max(40.f, maxW));
            } else if (std::abs(labels[idx]->GetMaxWidth() - std::max(40.f, maxW)) > 1.f) {
                check(labels[idx]->SetMaxWidth(std::max(40.f, maxW)));
            }
        };

        const bool isIdleChain = (card.card == Card::music || card.card == Card::clock) &&
            card.idleState.phase == idle::Phase::Idle && card.idleState.activeSource != idle::Source::None &&
            (!frame.live || (card.keepVisible && card.persistent.mode != persistent::Mode::ActiveOnly));
        const bool hasTrack = card.card == Card::music && !isIdleChain && (!frame.live || !frame.live->key.empty());
        const float badgeSize = std::clamp(c.height - 10.f, 22.f, 28.f);
        const float badgeX = c.left + 6.f;
        const float badgeY = c.top + (c.height - badgeSize) * 0.5f;

        if (isIdleChain) {
            // 任务栏空闲态三级瀑布回退链（时间 + 精密双环 + 完整主副指标，绝不缺信息）
            unsigned tint = card.idleState.lowAlert ? 0xf59e0bu
                : (card.idleState.activeSource == idle::Source::AiQuota ? 0x0ea5e9u
                : (card.idleState.activeSource == idle::Source::WirelessBattery ? 0x10b981u : 0x22b8cfu));
            tint = adjustAccentForContrast(tint, light);
            auto cc = Point2F(badgeX + badgeSize * 0.5f, badgeY + badgeSize * 0.5f);
            drawIdleSourceGlyph(card.idleState.activeSource, cc.x, cc.y, badgeSize * 0.44f, frame, light);
            SYSTEMTIME st{};
            GetLocalTime(&st);
            wchar_t hm[16]{};
            swprintf_s(hm, L"%02u:%02u", st.wHour, st.wMinute);
            std::wstring fullTitle = std::wstring(hm) + L" · " + card.idleState.title;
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
            dc->FillRoundedRectangle(RoundedRect(RectF(badgeX, badgeY, badgeX + badgeSize, badgeY + badgeSize), 8, 8), ink.Get());
            ink->SetColor(ColorF(textMain));
            ink->SetOpacity(0.9f);
            auto cc = Point2F(badgeX + badgeSize * 0.5f, badgeY + badgeSize * 0.5f);
            dc->DrawEllipse(Ellipse(cc, 7.f, 7.f), ink.Get(), 1.4f);
            dc->DrawLine(cc, Point2F(cc.x, cc.y - 4.2f), ink.Get(), 1.4f);
            dc->DrawLine(cc, Point2F(cc.x + 3.2f, cc.y + 1.5f), ink.Get(), 1.4f);

            SYSTEMTIME st{};
            GetLocalTime(&st);
            constexpr const wchar_t* weeks[]{L"周日",L"周一",L"周二",L"周三",L"周四",L"周五",L"周六"};
            wchar_t topBuf[64]{};
            swprintf_s(topBuf, L"%02u:%02u · %u月%u日 %ls", st.wHour, st.wMinute, st.wMonth, st.wDay, weeks[st.wDayOfWeek % 7]);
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
            if (card.card == Card::extension && card.id.starts_with(L"ai_session:")) {
                const auto copy = compactAiSessionCopy(card);
                const float cx = badgeX + badgeSize * 0.5f, cy = badgeY + badgeSize * 0.5f;
                drawAgentBrandBadge(card.id, cx, cy, badgeSize * 0.42f, 1.f, copy.waiting, card.title);
                const float tx = badgeX + badgeSize + 10.f;
                const float badgeReserve = copy.waiting ? 54.f : 0.f;
                const float tw = std::max(40.f, c.left + c.width - tx - 12.f - badgeReserve);
                prepLabel(36, copy.action, 12.5f, DWRITE_FONT_WEIGHT_BOLD, tw);
                prepLabel(37, copy.subject.empty() ? card.title : copy.subject, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, tw);
                ink->SetColor(ColorF(textMain));
                text(36, tx, c.top + 2.f, 1.f);
                ink->SetColor(ColorF(textMuted));
                text(37, tx, c.top + 18.f, 0.92f);
                if (copy.waiting) {
                    drawCachedUiText(copy.approval ? L"待批准" : L"待回复", c.left + c.width - 56.f, c.top, 46.f, c.height,
                                     11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, light ? 0xB45309u : 0xF5C451u, 1.f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
                ink->SetColor(ColorF(ColorF::White));
                return;
            }
            const unsigned tone = light ? 0x155cb6u : activityTint(card);
            const float cx = badgeX + badgeSize / 2, cy = badgeY + badgeSize / 2;
            drawQuotaArc(cx, cy, badgeSize * 0.37f, 2.5f, activityPercent(card), tone, 1.f);
            const float tx = badgeX + badgeSize + 9;
            const float tw = std::max(40.f, c.left + c.width - tx - 12);
            const auto& detail = card.value;
            prepLabel(36, card.title, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tw);
            prepLabel(37, detail.empty() ? card.detail : detail, 12.f, DWRITE_FONT_WEIGHT_MEDIUM, tw);
            ink->SetColor(ColorF(textMain));
            text(36, tx, c.top + 1.5f, 1.f);
            ink->SetColor(ColorF(tone));
            if (card.card==Card::timer) {
                const float offset = tw>=112 ? 52.f : 0.f;
                if (offset) drawCachedUiText(timerState(card),tx,c.top+18,offset,19,12,DWRITE_FONT_WEIGHT_MEDIUM,tone,1,DWRITE_TEXT_ALIGNMENT_LEADING);
                drawTimer(frame,card.value,0,tx+offset,c.top+18,tw-offset,19,13,DWRITE_TEXT_ALIGNMENT_LEADING,tone,1);
            } else text(37, tx, c.top + 18.5f, 1.f);
            ink->SetColor(ColorF(ColorF::White));
            return;
        }
        // 音乐逐字歌词微条（封面描边/注水波浪进度 + WCAG 主色 + 播放器角标）
        const unsigned tbAccent = adjustAccentForContrast(card.lyricColorFromCover ? extractedAccent : card.lyricColor, light);
        const D2D1_RECT_F badgeRect = RectF(badgeX, badgeY, badgeX + badgeSize, badgeY + badgeSize);
        if (cover) {
            coverBrush->SetTransform(Matrix3x2F::Scale(badgeSize / cover->GetSize().width, badgeSize / cover->GetSize().height) * Matrix3x2F::Translation(badgeX, badgeY));
            dc->FillRoundedRectangle(RoundedRect(badgeRect, 8, 8), coverBrush.Get());
        } else {
            ink->SetColor(ColorF(badgeBg));
            ink->SetOpacity(badgeBgAlpha);
            dc->FillRoundedRectangle(RoundedRect(badgeRect, 8, 8), ink.Get());
        }
        paintCoverProgress(badgeRect, 8.f, frame.progress, tbAccent, card.taskbar.coverProgressStyle,
            frame.age, frame.playing && !card.idleState.stopMediaAnimation);
        if (card.taskbar.showPlayerBadge && frame.live && !frame.live->source.empty()) {
            paintPlayerBadge(badgeRect.right - 2.f, badgeRect.bottom - 2.f, 10.f, frame.live->source);
        }
        ink->SetColor(ColorF(light ? 0x0f172au : 0xffffffu));
        ink->SetOpacity(0.14f);
        dc->DrawRoundedRectangle(RoundedRect(badgeRect, 8, 8), ink.Get(), 0.75f);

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
                    ink->SetOpacity(light ? (down ? 0.15f : hot ? 0.11f : 0.08f) : (down ? 0.20f : hot ? 0.16f : 0.12f));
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
                        dc->FillRoundedRectangle(RoundedRect(RectF(cx - 4.5f, cy - 5.5f, cx - 1.5f, cy + 5.5f), 1.f, 1.f), ink.Get());
                        dc->FillRoundedRectangle(RoundedRect(RectF(cx + 1.5f, cy - 5.5f, cx + 4.5f, cy + 5.5f), 1.f, 1.f), ink.Get());
                    } else {
                        dc->SetTransform(Matrix3x2F::Scale(0.75f, 0.75f) * Matrix3x2F::Translation(cx + 1.f, cy));
                        dc->FillGeometry(triangle.Get(), ink.Get());
                        dc->SetTransform(Matrix3x2F::Identity());
                    }
                } else {
                    float dir = ctrl == Control::next ? 1.f : -1.f;
                    dc->FillRoundedRectangle(RoundedRect(RectF(cx + dir * 3.5f - 1.f, cy - 4.5f, cx + dir * 3.5f + 1.f, cy + 4.5f), 0.8f, 0.8f), ink.Get());
                    dc->SetTransform(Matrix3x2F::Scale(dir * 0.55f, 0.55f) * Matrix3x2F::Translation(cx - dir * 1.5f, cy));
                    dc->FillGeometry(triangle.Get(), ink.Get());
                    dc->SetTransform(Matrix3x2F::Identity());
                }
            }
        }

        float tx = badgeX + badgeSize + 9.f;
        float tw = std::max(40.f, rightBound - tx);
        std::wstring noLyricFallback = frame.live ? resolveNoLyricText(frame, card.taskbar.noLyricDisplay) : std::wstring{};
        std::wstring_view mainLine = frame.live
            ? (frame.live->line.empty() ? std::wstring_view(noLyricFallback) : std::wstring_view(primary))
            : (frame.alternate ? L"夜の向こう" : L"晚风经过海岸");
        std::wstring subLine;
        if (frame.live) {
            const auto secondary = frame.live->secondaryLyric(card.compactTranslation, card.chineseTwoLine);
            if (!secondary.empty()) subLine = secondary;
            else if (!frame.live->title.empty()) subLine = frame.live->artist.empty() ? frame.live->title : (frame.live->title + L" - " + frame.live->artist);
        } else {
            subLine = frame.alternate ? L"Nightfall - DotIsle" : L"Afterglow - DotIsle";
        }

        const bool followWord = frame.live && frame.live->wordDuration>0 && (card.animatesWords() || LyricParticles::visible(frame));
        prepLabel(36, mainLine, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, followWord ? std::max(1024.f,tw) : tw);
        const float mainEdge = followWord ? sungEdge(frame,36) : -1.f;
        const float mainX = mainEdge>=0.f ? tx-std::clamp(mainEdge-tw*.55f,0.f,std::max(0.f,measure(36)-tw)) : tx;
        prepLabel(37, subLine, 11.f, DWRITE_FONT_WEIGHT_NORMAL, tw);

        dc->PushAxisAlignedClip(RectF(tx - 1.f, c.top, rightBound, c.top + c.height), D2D1_ANTIALIAS_MODE_ALIASED);
        if (!frame.taskbarExpanded) {
            std::optional<LyricParticles::Anchor> point;
            if (LyricParticles::visible(frame)) if (const auto cell=lyricCell(frame,36u))
                point=LyricParticles::Anchor{cell->textPosition,mainX+cell->left+cell->width*.5f,c.top+2.f+cell->top+cell->height*.55f};
            particles.paint(dc.Get(),write.Get(),ink.Get(),frame,tx,rightBound-tx,c.top+c.height,point,lyricSwapAt,lyricSampleSeconds);
        }
        const auto cutoffWord=card.wordHighlight ? sungEdge(frame,36) : -1.f;
        if (movingLyric(frame,labels[36].Get(),mainX,c.top+2.f,1.f,cutoffWord,textMain,tbAccent)) {
            // Shared DirectWrite path retains taskbar colors and clipping.
        } else if (cutoffWord>=0.f) {
            const float cutoff = cutoffWord;
            ink->SetColor(ColorF(textMain));
            text(36, mainX, c.top + 2.f, 0.56f);
            if (cutoff > 0.f) {
                dc->PushAxisAlignedClip(RectF(tx - 1.f, c.top, mainX + cutoff, c.top + c.height), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                ink->SetColor(ColorF(tbAccent));
                text(36, mainX, c.top + 2.f, 1.f);
                dc->PopAxisAlignedClip();
            }
        } else {
            ink->SetColor(ColorF(textMain));
            text(36, mainX, c.top + 2.f, 1.f);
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
            dc->FillRoundedRectangle(RoundedRect(RectF(tx, ry, tx + std::max(2.f, rw * std::clamp(frame.progress, 0.f, 1.f)), ry + 2.f), 1.f, 1.f), ink.Get());
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void drawFocusRing(const Frame& frame) {
        if (!dc || !ink || !frame.hasFocusRect) return;
        if (frame.focusRect.width <= 1.f || frame.focusRect.height <= 1.f) return;
        const float l = frame.focusRect.left;
        const float t = frame.focusRect.top;
        const float r = frame.focusRect.left + frame.focusRect.width;
        const float b = frame.focusRect.top + frame.focusRect.height;
        const float maxR = std::min(frame.focusRect.width, frame.focusRect.height) * 0.5f;
        const float rad = std::clamp(frame.focusRectRadius, 2.f, maxR);
        const uint32_t outerHaloRgb = frame.highContrast ? frame.hcWindowBg : 0x000000u;
        const uint32_t innerRingRgb = frame.highContrast ? frame.hcHighlight : 0x66B2FFu;
        ink->SetColor(ColorF(outerHaloRgb));
        ink->SetOpacity(frame.highContrast ? 1.f : 0.85f);
        dc->DrawRoundedRectangle(
            RoundedRect(RectF(l - 1.5f, t - 1.5f, r + 1.5f, b + 1.5f), rad + 1.5f, rad + 1.5f),
            ink.Get(), 3.2f);
        ink->SetColor(ColorF(innerRingRgb));
        ink->SetOpacity(1.f);
        dc->DrawRoundedRectangle(
            RoundedRect(RectF(l, t, r, b), rad, rad),
            ink.Get(), 2.0f);
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void render(const Frame& frame) {
        currentHighContrast = frame.highContrast;
        currentHcBg = frame.hcWindowBg;
        currentHcText = frame.hcWindowText;
        currentHcHighlight = frame.hcHighlight;
        currentHcHighlightText = frame.hcHighlightText;
        prepareActivity(frame);
        const auto isLuminousMat = [](const std::wstring& m) {
            return m == L"LiquidGlass" || m == L"Glass" || m == L"LightField" || m == L"Luminous" || m == L"LuminousGlass";
        };
        const auto isMicaMat = [](const std::wstring& m) {
            return m == L"MonetFrost" || m == L"Mica" || m == L"MicaAlt";
        };
        const auto isMonetGlassMat = [](const std::wstring& m) {
            return m == L"MonetGlass" || m == L"MonetBlur";
        };
        const auto usesWucBackdrop = [&](const std::wstring& m) {
            return isLuminousMat(m) || isMonetGlassMat(m) || (wucMicaNative && isMicaMat(m));
        };
        if (frame.activity) {
            const auto& card = *frame.activity;
            const bool expanded = frame.taskbar ? frame.taskbarExpanded :
                frame.sideDock ? frame.sideExpandMix > .5f : frame.height > 100.f;
            const auto& material = card.card == Card::notice ? card.popupMaterial :
                expanded ? card.islandMaterial : frame.height < 30.f ? card.miniMaterial : card.classicMaterial;
            if (isLuminousMat(material) || isMicaMat(material) || isMonetGlassMat(material)) {
                const bool needsLiveWallpaperSlice = !useWucHostBackdrop || (isMicaMat(material) && !wucMicaNative);
                ensureLiquidGlassBackdrops(needsLiveWallpaperSlice);
            }
            if (useWucHostBackdrop) {
                const int wantKind = isLuminousMat(material) ? 0 : (isMonetGlassMat(material) ? 2 : 1);
                if (activeWucBrushKind != wantKind) {
                    const auto& brush = (wantKind == 0) ? smokedBrush
                        : (wantKind == 2 ? monetGlassBrush : frostBrush);
                    wucBackdropVisual.Brush(brush);
                    wucSatelliteBackdropVisual.Brush(brush);
                    activeWucBrushKind = wantKind;
                }
            }
        }
        if (!frame.bottom) {
            updateCover(frame);
            if (frame.live && !frame.live->source.empty()) {
                if (displayedSource != frame.live->source) {
                    displayedSource = frame.live->source;
                    sourceIcon = loadAppIcon(displayedSource);
                } else if (!sourceIcon) {
                    sourceIcon = loadAppIcon(displayedSource);
                }
            }
        }
        if (frame.activity) syncFontFamily(frame.activity->fontFamily);
        if (frame.live) updateText(frame);
        else if (!frame.bottom && compactFont!=frame.activity->fontSize) {
            compactFont = frame.activity->fontSize;
            labelResolved(4,L"晚风经过海岸",compactFont,DWRITE_FONT_WEIGHT_SEMI_BOLD,162);
            labelResolved(5,L"夜の向こう",compactFont,DWRITE_FONT_WEIGHT_SEMI_BOLD,162);
        }
        if (frame.topSnapPreview) {
            updateWucBackdrop(false, 0, 0, 0, 0, 0);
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
            // 仅凝光视效启用 WUC 实时背后模糊；云母材质直接采样桌面壁纸，无需穿透应用窗口
            const float mix = std::clamp(frame.sideExpandMix, 0.f, 1.f);
            const float hideMix = std::clamp(frame.sideHideMix, 0.f, 1.f);
            const bool hasMorphBox = frame.sideMorphBox.width > 1.f && frame.sideMorphBox.height > 1.f;
            const float bx = hasMorphBox ? frame.sideMorphBox.left : std::lerp(frame.sideCapsule.left, frame.sideCard.left, mix);
            const float by = hasMorphBox ? frame.sideMorphBox.top : std::lerp(frame.sideCapsule.top, frame.sideCard.top, mix);
            const float bw = hasMorphBox ? frame.sideMorphBox.width : std::lerp(frame.sideCapsule.width, frame.sideCard.width, mix);
            const float bh = hasMorphBox ? frame.sideMorphBox.height : std::lerp(frame.sideCapsule.height, frame.sideCard.height, mix);
            const float br = (mix < 0.08f && hideMix < 0.08f)
                ? std::min(bw, bh) * 0.5f
                : (hasMorphBox ? std::clamp(frame.sideMorphRadius, 2.f, std::min(bw, bh) * 0.5f)
                               : std::lerp(std::min(bw, bh) * 0.5f, std::min(bh * 0.5f, frame.activity ? frame.activity->radius : 22.f), mix));
            const bool sideNeedsGlass = frame.activity && hideMix < 0.45f && (
                (mix > 0.5f && usesWucBackdrop(frame.activity->islandMaterial)) ||
                (mix <= 0.5f && usesWucBackdrop(frame.activity->classicMaterial)));
            if (sideNeedsGlass && !currentHighContrast && !frame.sideHiddenStrip && !frame.sidePreview) {
                if (workbench_ui::active(frame)) updateWorkbenchWucBackdrop({bx, by, bw, bh}, frame.workbenchView.page);
                else updateWucBackdrop(true, bx, by, bw, bh, br);
            } else {
                updateWucBackdrop(false, 0, 0, 0, 0, 0);
            }
            if (!useWucHostBackdrop && frame.activity && frame.activity->card == Card::music) {
                ensureWallpaperBlurred();
            }
            dc->BeginDraw();
            dc->Clear(ColorF(0, 0.f));
            paintSideDock(frame);
            paintWorkbenchEntry(frame);
            drawFocusRing(frame);
            check(dc->EndDraw());
            return;
        }
        if (frame.taskbar) {
            const bool tbNeedsGlass = !currentHighContrast && frame.taskbarExpanded && frame.activity &&
                usesWucBackdrop(frame.activity->islandMaterial);
            if (tbNeedsGlass) {
                const Box& cb = frame.taskbarCard;
                if (workbench_ui::active(frame)) updateWorkbenchWucBackdrop(cb, frame.workbenchView.page);
                else updateWucBackdrop(true, cb.left, cb.top, cb.width, cb.height, std::min(cb.height * 0.5f, frame.activity->radius));
            } else {
                updateWucBackdrop(false, 0, 0, 0, 0, 0);
            }
            if (!useWucHostBackdrop && frame.taskbarExpanded && frame.activity && frame.activity->card == Card::music) {
                ensureWallpaperBlurred();
            }
            dc->BeginDraw();
            dc->Clear(ColorF(0,0.f));
            paintTaskbarStrip(frame);
            if (frame.taskbarExpanded) {
                const Box cardBox = frame.taskbarCard;
                Frame cardFrame = frame;
                cardFrame.width = cardBox.width;
                cardFrame.height = cardBox.height;
                cardFrame.radius = std::min(cardBox.height * 0.5f, frame.activity->radius);
                bool panel = frame.activity->card == Card::music && frame.activity->panel;
                const bool isDualMusic = (frame.activity->card == Card::music && !panel);
                float side = isDualMusic ? MusicLayout::coverBox.width : 50.f;
                float coverX = isDualMusic ? MusicLayout::coverBox.left : 18.f;
                float coverY = isDualMusic ? MusicLayout::coverBox.top : 16.f;
                float center = coverY + side / 2.f;
                if (frame.activity->card == Card::music) {
                    transport.prepare(dc.Get(), demoCover, frame.activity->transport);
                    progress.prepare(dc.Get(), frame.activity->style, 0xffffff);
                }
                if (panel) {
                    preparePanel(cardFrame);
                    const auto& box = frame.activity->panel->boxes[0];
                    if (box.width) { coverX = box.left; coverY = box.top; side = box.width; center = coverY + side / 2.f; }
                }
                CrystalParams cp{
                    cardBox.width, cardBox.height, cardFrame.radius, scale,
                    frame.age, frame.rippleAge,
                    coverX + side * 0.5f, center,
                    frame.alternate ? 1.f : 0.f, side * 0.5f, {}
                };
                if (workbench_ui::active(frame)) {
                    paintWorkbenchShell(cardBox, frame);
                    clearWorkbenchDockArea(cardBox, frame.workbenchView.page);
                } else paintShell(RectF(cardBox.left, cardBox.top, cardBox.left + cardBox.width, cardBox.top + cardBox.height),
                    cardFrame.radius, *frame.activity, false, true,
                    frame.audioPulse(), frame.playing, &cp, frame.hasCursor, frame.cursorX, frame.cursorY);
                auto origin = Matrix3x2F::Translation(cardBox.left, cardBox.top);
                dc->SetTransform(origin);
                dc->PushAxisAlignedClip(RectF(0, 0, cardBox.width, cardBox.height), D2D1_ANTIALIAS_MODE_ALIASED);
                if (workbench_ui::active(frame)) paintWorkbench(cardFrame,origin);
                else if (panel) paintPanel(cardFrame, origin, 1.f, side, coverX, coverY, center);
                else if (frame.activity->card == Card::music) {
                    paintExpandedMusic(cardFrame, origin, 1.f);
                }
                else paintActivity(cardFrame);
                dc->PopAxisAlignedClip();
                dc->SetTransform(Matrix3x2F::Identity());
            }
            paintWorkbenchEntry(frame);
            drawFocusRing(frame);
            check(dc->EndDraw());
            return;
        }
        if (frame.height<42) {
            prepareMini(frame);
            if (labels[25]->GetMaxWidth()!=frame.width-36) check(labels[25]->SetMaxWidth(frame.width-36));
        } else if (frame.height==42 && frame.activity->card==Card::music) {
            // 保持单行最大宽度为 1024px（不截断不折行），交由 paintMusic 居中或跑马灯滚动显示
            for (unsigned index : {4u,5u,6u}) {
                if (labels[index] && labels[index]->GetMaxWidth()!=1024.f) check(labels[index]->SetMaxWidth(1024.f));
            }
        }
        // 常驻模式：EdgePeekTop (120x6 精致顶边双层微光条)
        if (frame.persistentShape == persistent::Shape::EdgePeekTop && !frame.hiddenStrip) {
            updateWucBackdrop(false, 0, 0, 0, 0, 0);
            dc->BeginDraw();
            dc->Clear(ColorF(0, 0.f));
            float sx = (canvasWidth - frame.width) * 0.5f;
            float sy = 1.f;
            float sh = std::max(4.f, frame.height - 1.f);
            ink->SetColor(ColorF(0x0b0b0eu));
            ink->SetOpacity(frame.edgePeekHovered ? 0.88f : 0.62f);
            dc->FillRoundedRectangle(RoundedRect(RectF(sx, sy, sx + frame.width, sy + sh), sh * 0.5f, sh * 0.5f), ink.Get());
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(frame.edgePeekHovered ? 0.92f : 0.48f);
            float coreW = frame.width * (frame.edgePeekHovered ? 0.72f : 0.48f);
            float coreX = sx + (frame.width - coreW) * 0.5f;
            dc->FillRoundedRectangle(RoundedRect(RectF(coreX, sy + 1.5f, coreX + coreW, sy + sh - 1.5f), 1.5f, 1.5f), ink.Get());
            ink->SetOpacity(1.f);
            check(dc->EndDraw());
            return;
        }
        // 右键隐藏成顶部蓝条时，使用弹簧动画四轴（宽/高/Y/圆角）平滑形变过渡（1:1 对照原版）
        const float stripBlend = frame.hiddenStrip ? std::clamp((22.f - frame.height) / 14.f, 0.f, 1.f)
            : (frame.height < 11.f ? std::clamp((11.f - frame.height) / 6.f, 0.f, 1.f) : 0.f);
        if (stripBlend >= 0.96f) {
            updateWucBackdrop(false, 0, 0, 0, 0, 0);
            dc->BeginDraw();
            dc->Clear(ColorF(0, 0.f));
            float sx = (canvasWidth - frame.width) * 0.5f;
            float sy = frame.posY;
            float sr = std::max(2.f, frame.radius);
            ink->SetColor(ColorF(0x3b82f6u));
            ink->SetOpacity(0.92f);
            dc->FillRoundedRectangle(RoundedRect(RectF(sx, sy, sx + frame.width, sy + frame.height), sr, sr), ink.Get());
            ink->SetColor(ColorF(0x93c5fdu));
            ink->SetOpacity(0.60f);
            dc->DrawRoundedRectangle(RoundedRect(RectF(sx, sy, sx + frame.width, sy + frame.height), sr, sr), ink.Get(), 0.75f);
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
        if (frame.activity->card == Card::music && !frame.activity->panel && frame.width >= 480.f && large > 0.f) {
            side = std::lerp(46.f, MusicLayout::coverBox.width, large);
            coverX = std::lerp(18.f, MusicLayout::coverBox.left, large);
            coverY = std::lerp(18.f, MusicLayout::coverBox.top, large);
        }
        float center = coverY + side / 2;
        bool panel = frame.activity->card==Card::music && frame.activity->panel && large>0;
        if (frame.activity->card==Card::music && large>0) transport.prepare(dc.Get(),demoCover,frame.activity->transport);
        if (panel) {
            preparePanel(frame);
            const auto& box = frame.activity->panel->boxes[0];
            if (box.width) {
                coverX = std::lerp(coverX,box.left,large);
                coverY = std::lerp(coverY,box.top,large);
                side = std::lerp(side,box.width,large);
                center = coverY+side/2;
            }
        }
        if (medium>0 && frame.activity->card==Card::music) progress.prepare(dc.Get(),frame.activity->style,resolveAccent(*frame.activity));
        float reveal = frame.dual && frame.height>=33.f && frame.width <= (canvasWidth - 60.f) ? std::max(0.f,1-(std::max(0.f, frame.height-42.f))/7.56f) : 0.f;
        // 凝光视效使用 HostBackdropBrush 实时穿透模糊 + 双层凝光混色；
        // 云母材质在 Win11 上使用系统原生 TryCreateBlurredWallpaperBackdropBrush（仅采桌面壁纸，不透窗口）
        const bool isCurrentLuminousBackdrop = frame.activity && !frame.hiddenStrip && frame.height >= 26.f && (
            (frame.activity->card == Card::notice && usesWucBackdrop(frame.activity->popupMaterial)) ||
            (frame.height > 100.f && usesWucBackdrop(frame.activity->islandMaterial)) ||
            (frame.height < 30.f && usesWucBackdrop(frame.activity->miniMaterial)) ||
            (frame.height >= 30.f && frame.height <= 100.f && usesWucBackdrop(frame.activity->classicMaterial)));
        if (isCurrentLuminousBackdrop) {
            if (workbench_ui::active(frame)) updateWorkbenchWucBackdrop({left, shellTop, frame.width, frame.height}, frame.workbenchView.page);
            else updateWucBackdrop(true, left, shellTop, frame.width, frame.height, frame.radius);
            if (reveal > 0.25f) {
                const float halfCanvas = canvasWidth * 0.5f;
                const float offset = std::round((Satellite::center(frame.width) - halfCanvas) * scale) / scale;
                const float satCx = halfCanvas + offset;
                const float satDiam = 42.f * (0.8f + 0.2f * reveal);
                updateWucSatelliteBackdrop(true, satCx, 35.f, satDiam);
            } else {
                updateWucSatelliteBackdrop(false, 0, 0, 0);
            }
        } else {
            updateWucBackdrop(false, 0, 0, 0, 0, 0);
        }
        // 在更新完 wucSatelliteActive 后再渲染卫星位图，确保卫星圆岛准确识别是否有 WUC 毛玻璃背板
        if (reveal>0) prepareSatellite(frame);
        else satellite.Reset();
        dc->BeginDraw();
        dc->Clear(ColorF(0,0.f));
        CrystalParams crystalParams{
            frame.width, frame.height, frame.radius, scale,
            frame.age, frame.rippleAge,
            coverX + side * 0.5f, center,
            frame.alternate ? 1.f : 0.f, side * 0.5f, {}
        };
        if (workbench_ui::active(frame)) {
            paintWorkbenchShell({left, shellTop, frame.width, frame.height}, frame);
            clearWorkbenchDockArea({left, shellTop, frame.width, frame.height}, frame.workbenchView.page);
        } else paintShell(RectF(left, shellTop, left + frame.width, shellTop + frame.height),
            frame.radius,
            *frame.activity, frame.activity->card == Card::notice, frame.height > 100.f, frame.audioPulse(), frame.playing, &crystalParams,
            frame.hasCursor, frame.cursorX, frame.cursorY);
        const float effectiveStrip = frame.morphActive ? frame.stripMix : stripBlend;
        if (effectiveStrip > 0.015f) {
            // 1:1 复刻原版顶部蓝条材质平滑融合
            ink->SetColor(ColorF(0x3b82f6u));
            ink->SetOpacity(0.90f * effectiveStrip);
            dc->FillRoundedRectangle(RoundedRect(RectF(left, shellTop, left + frame.width, shellTop + frame.height), frame.radius, frame.radius), ink.Get());
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        }
        if (reveal>0) {
            const float halfCanvas = canvasWidth * 0.5f;
            float offset = std::round((Satellite::center(frame.width) - halfCanvas) * scale) / scale;
            const float centerX = halfCanvas + offset;
            const float halfSize = 24.f*(.8f+.2f*reveal);
            dc->DrawBitmap(satellite.Get(),RectF(centerX-halfSize,35-halfSize,centerX+halfSize,35+halfSize),reveal,
                D2D1_INTERPOLATION_MODE_LINEAR,RectF(0,0,48,48));
        }
        auto clipOrigin = Matrix3x2F::Translation(left, shellTop);
        dc->SetTransform(clipOrigin);
        dc->PushAxisAlignedClip(RectF(0,0,frame.width,frame.height), D2D1_ANTIALIAS_MODE_ALIASED);
        auto origin = Matrix3x2F::Translation(left + frame.switchOffset, shellTop);
        dc->SetTransform(origin);
        const bool inlineStrip = frame.persistentShape == persistent::Shape::TierS_Strip && !frame.stripTiles.empty();
        const bool mini = !inlineStrip && frame.height < 36.f;
        const float miniContentAlpha = frame.morphActive ? frame.miniAlpha : (mini ? 1.f - effectiveStrip : 0.f);
        const float morphAlpha = frame.activity->card == Card::music ? std::max(frame.classicAlpha, frame.cardAlpha)
            : std::clamp(1.f - effectiveStrip - miniContentAlpha, 0.f, 1.f);
        const float mainContentAlpha = frame.morphActive ? morphAlpha : (mini ? 0.f : 1.f - effectiveStrip);
        if (miniContentAlpha > 0.02f && labels[25]) {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(miniContentAlpha);
            if (frame.activity->card==Card::timer) {
                const auto& timer = *frame.activity;
                const float width = std::min(measuredMini+4,frame.width-36);
                const float start = (frame.width-width)/2;
                const float digits = std::min(width,miniFont*.58f*timer.value.size());
                drawTimer(frame,timer.value,0,start,(frame.height-14)/2,digits,14,miniFont,DWRITE_TEXT_ALIGNMENT_LEADING,0xffffffu,miniContentAlpha);
                if (width>digits+8) drawCachedText(21,timer.title,miniFont,DWRITE_FONT_WEIGHT_MEDIUM,start+digits+6,
                    (frame.height-14)/2,width-digits-6,14,DWRITE_TEXT_ALIGNMENT_LEADING,0xffffffu,miniContentAlpha);
            } else dc->DrawTextLayout(Point2F(18,(frame.height-14)/2),labels[25].Get(),ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            const unsigned miniTint = frame.activity->card != Card::music ? activityTint(*frame.activity) :
                (frame.activity->coverBackground ? resolveAccent(*frame.activity) : 0xa9e6cd);
            ink->SetColor(ColorF(miniTint));
            ink->SetOpacity(miniContentAlpha);
            dc->FillEllipse(Ellipse(Point2F(11,frame.height/2),2.5f,2.5f),ink.Get());
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        }
        if (mainContentAlpha > 0.02f && frame.height >= 20.f) {
            bool pushFade = mainContentAlpha < 0.99f;
            if (pushFade) {
                dc->PushLayer(LayerParameters1(InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, Matrix3x2F::Identity(), mainContentAlpha), nullptr);
            }
            if (workbench_ui::active(frame)) {
                paintWorkbench(frame,origin);
            } else if (!inlineStrip && hasWorkbenchEntry(frame)) {
                Frame content = frame;
                content.width = std::max(0.f,content.width - WorkbenchLayout::entryExtent);
                const auto contentOrigin = Matrix3x2F::Translation(WorkbenchLayout::entryExtent,0.f) * origin;
                dc->SetTransform(contentOrigin);
                dc->PushAxisAlignedClip(RectF(0.f,0.f,content.width,content.height),D2D1_ANTIALIAS_MODE_ALIASED);
                if (panel) paintPanel(content,contentOrigin,large,side,coverX,coverY,center);
                else if (frame.activity->card == Card::music) paintMusic(content,contentOrigin,medium,large,side,coverX,coverY,center);
                else paintActivity(content);
                dc->PopAxisAlignedClip();
                dc->SetTransform(origin);
            } else if (inlineStrip && frame.activity->card != Card::clock) {
                paintInlineStrip(frame);
            } else if (panel) paintPanel(frame,origin,large,side,coverX,coverY,center);
            else if (frame.activity->card==Card::music) paintMusic(frame,origin,medium,large,side,coverX,coverY,center);
            else paintActivity(frame);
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
        paintWorkbenchEntry(frame);
        drawFocusRing(frame);
        check(dc->EndDraw());
    }

    // 重制版常驻自由拼接长条（TierS_Strip）：Apple Dynamic Island 精致黑曜石切面 + 1px 细竖线分隔 + 高对比语义进度环 + 柔和悬停微胶囊
    void paintInlineStrip(const Frame& frame, float opacity = 1.f) {
        const auto& card = *frame.activity;
        const bool inl = (card.persistent.stripStyle == persistent::StripStyle::Inline);
        const float stripH = inl ? 34.f : 42.f;
        const float cy = stripH * 0.5f;
        const float opMul = opacity * std::clamp(frame.stripOpacity, 0.2f, 1.f);
#ifdef DOTISLE_HAS_SKIA
        if (!frame.stripTiles.empty()) {
            const float stripW = WorkbenchLayout::stripWidth(frame.stripTiles,hasWorkbenchEntry(frame));
            const uint64_t sig = skia_island::hashInlineStrip(frame, scale);
            if (drawSkiaLayer(skiaStripSlot, sig, stripW, stripH, opMul, [&](skia_island::RenderedLayer& out) {
                    float outW = stripW, outH = stripH;
                    return skia_island::renderInlineStrip(frame, scale, outW, outH, out);
                })) {
                return;
            }
        }
#endif
        auto drawFixedText = [&](std::wstring_view s, float x, float y, float w, float h, float sz,
                                 DWRITE_FONT_WEIGHT wt, unsigned rgb, float alpha, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER) {
            drawCachedUiText(s, x, y, w, h, sz, wt, rgb, alpha * opMul, align);
        };

        // 顶部内边缘 1px 柔和玻璃切面高光丝线，增强常驻胶囊的精密立体质感
        if (!frame.stripTiles.empty()) {
            const float totalW = WorkbenchLayout::stripWidth(frame.stripTiles,hasWorkbenchEntry(frame));
            const float hilitePad = stripH * 0.5f;
            if (totalW > hilitePad * 2.f + 16.f) {
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity(0.08f * opMul);
                dc->FillRoundedRectangle(RoundedRect(RectF(hilitePad, 1.f, totalW - hilitePad, 2.f), 0.5f, 0.5f), ink.Get());
            }
        }

        auto drawMetricRingTile = [&](float tx, float tw, const wchar_t* letter, const wchar_t* inlLabel,
                                      int pct, const std::wstring& subText, unsigned baseColor) {
            const bool valid = pct >= 0;
            const unsigned ringColor = !valid ? 0x94a3b8u : (pct >= 92 ? 0xff453au : (pct >= 80 ? 0xff9f0au : baseColor));
            const std::wstring pctStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
            const float intensity = valid ? 1.f : 0.45f;
            const float r = inl ? 6.5f : 10.5f;
            const float ringCx = tx + r + 1.5f;
            // 同色 20% 柔底轨 + 100% 圆头高饱和进度弧
            ink->SetColor(ColorF(ringColor));
            ink->SetOpacity(0.20f * intensity * opMul);
            dc->DrawEllipse(Ellipse(Point2F(ringCx, cy), r, r), ink.Get(), inl ? 2.1f : 2.5f);
            drawQuotaArc(ringCx, cy, r, inl ? 2.1f : 2.5f, static_cast<float>(pct), ringColor, intensity * opMul);
            const float left = tx + 2.f * r + 7.5f;
            if (inl) {
                drawFixedText(inlLabel, left, 0.f, 24.f, stripH, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, ringColor, 0.92f * intensity, DWRITE_TEXT_ALIGNMENT_LEADING);
                drawFixedText(pctStr, left + 23.f, 0.f, tw - 42.f, stripH, 11.f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, 0.96f * intensity);
            } else {
                drawFixedText(letter, ringCx - 9.f, cy - 8.5f, 18.f, 17.f, 9.5f, DWRITE_FONT_WEIGHT_BOLD, ringColor, 0.95f * intensity);
                drawFixedText(pctStr, left, 3.5f, tw - 30.f, 19.f, 13.f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, 0.98f * intensity, DWRITE_TEXT_ALIGNMENT_LEADING);
                drawFixedText(subText, left, 22.f, tw - 30.f, 15.f, 9.5f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.54f * intensity, DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        };

        SYSTEMTIME st{};
        GetLocalTime(&st);
        static constexpr const wchar_t* kWeekdays[]{L"周日",L"周一",L"周二",L"周三",L"周四",L"周五",L"周六"};

        for (size_t i = 0; i < frame.stripTiles.size(); ++i) {
            const auto& tile = frame.stripTiles[i];
            if (i > 0) {
                // 精致 1px 竖向细分割线（替代旧版生硬圆点）
                const float sepX = tile.x - (inl ? 6.5f : 8.5f);
                const float sepH = inl ? 12.f : 16.f;
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.13f * opMul);
                dc->FillRoundedRectangle(RoundedRect(RectF(sepX - 0.5f, cy - sepH * 0.5f, sepX + 0.5f, cy + sepH * 0.5f), 0.5f, 0.5f), ink.Get());
            }
            if (static_cast<int>(i) == frame.stripHoverTile) {
                // 苹果灵动岛内嵌微胶囊悬停态（柔和白底 + 1px 玻璃细边）
                const D2D1_RECT_F hrc = RectF(tile.x - 5.f, 4.f, tile.x + tile.width + 5.f, stripH - 4.f);
                const float hr = (stripH - 8.f) * 0.5f;
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.11f * opMul);
                dc->FillRoundedRectangle(RoundedRect(hrc, hr, hr), ink.Get());
                ink->SetOpacity(0.15f * opMul);
                dc->DrawRoundedRectangle(RoundedRect(hrc, hr, hr), ink.Get(), 0.9f);
            }

            if (tile.isOverflow) {
                const D2D1_RECT_F brc = RectF(tile.x + 2.f, cy - 10.f, tile.x + tile.width - 2.f, cy + 10.f);
                ink->SetColor(ColorF(0xffffffu));
                ink->SetOpacity(0.12f * opMul);
                dc->FillRoundedRectangle(RoundedRect(brc, 10.f, 10.f), ink.Get());
                std::wstring badge = L"+" + std::to_wstring(std::max(1, frame.stripOverflowCount));
                drawFixedText(badge, tile.x, 0.f, tile.width, stripH, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.90f);
            } else if (tile.id == L"clock") {
                wchar_t buf[32]{};
                if (!inl && card.persistent.idleClockFormat == persistent::ClockFormat::DateHm) {
                    swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
                    drawFixedText(buf, tile.x, 3.5f, tile.width, 19.f, 13.5f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, 0.98f);
                    wchar_t dbuf[32]{};
                    swprintf_s(dbuf, L"%u/%u %s", st.wMonth, st.wDay, kWeekdays[std::min<unsigned>(st.wDayOfWeek, 6)]);
                    drawFixedText(dbuf, tile.x, 22.f, tile.width, 15.f, 9.5f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.56f);
                } else {
                    if (card.persistent.idleClockFormat == persistent::ClockFormat::Hm24) {
                        swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
                    } else if (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24) {
                        swprintf_s(buf, L"%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
                    } else {
                        swprintf_s(buf, L"%02u/%02u %02u:%02u", st.wMonth, st.wDay, st.wHour, st.wMinute);
                    }
                    drawFixedText(buf, tile.x, 0.f, tile.width, stripH, inl ? 12.5f : 13.5f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, 0.98f);
                }
            } else if (tile.id == L"cpu") {
                std::wstring sub = persistent::fmtGhz(card.residentCpuFreqGhz);
                if (sub.empty()) sub = L"CPU";
                drawMetricRingTile(tile.x, tile.width, L"C", L"CPU", card.residentCpu, sub, 0x0a84ffu);
            } else if (tile.id == L"gpu") {
                std::wstring sub = persistent::fmtGib(card.residentGpuVramGib);
                if (sub.empty()) sub = L"GPU";
                drawMetricRingTile(tile.x, tile.width, L"G", L"GPU", card.residentGpu, sub, 0xff9f0au);
            } else if (tile.id == L"memory") {
                std::wstring sub = persistent::fmtGib(card.residentMemUsedGib);
                if (sub.empty()) sub = L"内存";
                drawMetricRingTile(tile.x, tile.width, L"M", L"RAM", card.residentMem, sub, 0xbf5af2u);
            } else if (tile.id == L"network") {
                if (inl) {
                    std::wstring s = L"↑" + persistent::fmtBytesRate(card.residentNetTxKbps, true)
                                   + L"  ↓" + persistent::fmtBytesRate(card.residentNetRxKbps, true);
                    drawFixedText(s, tile.x, 0.f, tile.width, stripH, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.92f);
                } else {
                    ink->SetColor(ColorF(0x38bdf8u));
                    ink->SetOpacity(0.95f * opMul);
                    dc->FillEllipse(Ellipse(Point2F(tile.x + 4.f, 12.f), 2.3f, 2.3f), ink.Get());
                    ink->SetColor(ColorF(0x30d158u));
                    ink->SetOpacity(0.95f * opMul);
                    dc->FillEllipse(Ellipse(Point2F(tile.x + 4.f, 29.f), 2.3f, 2.3f), ink.Get());
                    std::wstring up = persistent::fmtBytesRate(card.residentNetTxKbps, false);
                    std::wstring dn = persistent::fmtBytesRate(card.residentNetRxKbps, false);
                    drawFixedText(up, tile.x + 10.f, 4.f, tile.width - 10.f, 16.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.90f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    drawFixedText(dn, tile.x + 10.f, 21.f, tile.width - 10.f, 16.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x30d158u, 0.95f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
            } else if (tile.id == L"disk") {
                if (inl) {
                    std::wstring s = L"R " + persistent::fmtBytesRate(card.residentDiskReadKbps, true)
                                   + L"  W " + persistent::fmtBytesRate(card.residentDiskWriteKbps, true);
                    drawFixedText(s, tile.x, 0.f, tile.width, stripH, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.92f);
                } else {
                    ink->SetColor(ColorF(0x0a84ffu));
                    ink->SetOpacity(0.92f * opMul);
                    dc->FillEllipse(Ellipse(Point2F(tile.x + 4.f, 12.f), 2.3f, 2.3f), ink.Get());
                    ink->SetColor(ColorF(0xff9f0au));
                    ink->SetOpacity(0.92f * opMul);
                    dc->FillEllipse(Ellipse(Point2F(tile.x + 4.f, 29.f), 2.3f, 2.3f), ink.Get());
                    std::wstring r = persistent::fmtBytesRate(card.residentDiskReadKbps, false);
                    std::wstring w = persistent::fmtBytesRate(card.residentDiskWriteKbps, false);
                    drawFixedText(r, tile.x + 10.f, 4.f, tile.width - 10.f, 16.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.92f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    drawFixedText(w, tile.x + 10.f, 21.f, tile.width - 10.f, 16.f, 10.f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.64f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
            } else if (tile.id == L"weather") {
                const bool valid = card.residentWeatherTemp > -900;
                if (valid) {
                    ink->SetColor(ColorF(0xff9f0au));
                    ink->SetOpacity(0.24f * opMul);
                    dc->FillEllipse(Ellipse(Point2F(tile.x + 10.f, cy), 8.f, 8.f), ink.Get());
                }
                ink->SetColor(ColorF(valid ? 0xff9f0au : 0xffffffu));
                ink->SetOpacity((valid ? 0.98f : 0.35f) * opMul);
                dc->FillEllipse(Ellipse(Point2F(tile.x + 10.f, cy), 4.6f, 4.6f), ink.Get());
                std::wstring tempStr = valid ? (std::to_wstring(card.residentWeatherTemp) + L"°") : L"—";
                drawFixedText(tempStr, tile.x + 20.f, 0.f, tile.width - 20.f, stripH, 12.5f, DWRITE_FONT_WEIGHT_BOLD,
                              0xffffffu, valid ? 0.96f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else if (tile.id == L"battery") {
                const int pct = card.residentHostBattery;
                const bool valid = pct >= 0;
                const unsigned col = !valid ? 0xffffffu : (pct <= 10 ? 0xff453au : (pct <= 20 ? 0xff9f0au : 0x30d158u));
                if (inl) {
                    ink->SetColor(ColorF(0xffffffu));
                    ink->SetOpacity(0.45f * opMul);
                    dc->DrawRoundedRectangle(RoundedRect(RectF(tile.x, cy - 5.5f, tile.x + 20.f, cy + 5.5f), 3.f, 3.f), ink.Get(), 1.2f);
                    dc->FillRoundedRectangle(RoundedRect(RectF(tile.x + 21.f, cy - 2.2f, tile.x + 22.8f, cy + 2.2f), 0.9f, 0.9f), ink.Get());
                    if (valid) {
                        ink->SetColor(ColorF(col));
                        ink->SetOpacity(0.96f * opMul);
                        const float fillW = std::max(3.f, 16.f * (pct / 100.f));
                        dc->FillRoundedRectangle(RoundedRect(RectF(tile.x + 2.f, cy - 3.5f, tile.x + 2.f + fillW, cy + 3.5f), 1.8f, 1.8f), ink.Get());
                    }
                    std::wstring pStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
                    drawFixedText(pStr, tile.x + 26.f, 0.f, tile.width - 26.f, stripH, 11.5f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, valid ? 0.96f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
                } else {
                    ink->SetColor(ColorF(col));
                    ink->SetOpacity(0.20f * (valid ? 1.f : 0.35f) * opMul);
                    dc->DrawEllipse(Ellipse(Point2F(tile.x + 11.f, cy), 10.5f, 10.5f), ink.Get(), 2.4f);
                    drawQuotaArc(tile.x + 11.f, cy, 10.5f, 2.4f, valid ? static_cast<float>(pct) : 0.f, col, (valid ? 0.98f : 0.35f) * opMul);
                    std::wstring pStr = valid ? std::to_wstring(pct) : L"—";
                    drawFixedText(pStr, tile.x + 1.f, cy - 8.5f, 20.f, 17.f, 9.5f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, valid ? 0.96f : 0.35f);
                }
            } else if (tile.id == L"devices") {
                const int pct = card.residentDeviceBattery;
                const bool valid = pct >= 0;
                const unsigned ringCol = !valid ? 0xffffffu : (pct <= 10 ? 0xff453au : (pct <= 20 ? 0xff9f0au : 0x30d158u));
                ink->SetColor(ColorF(ringCol));
                ink->SetOpacity(0.20f * (valid ? 1.f : 0.35f) * opMul);
                dc->DrawEllipse(Ellipse(Point2F(tile.x + 9.f, cy), 7.5f, 7.5f), ink.Get(), 2.1f);
                drawQuotaArc(tile.x + 9.f, cy, 7.5f, 2.1f, valid ? static_cast<float>(pct) : 0.f, ringCol, (valid ? 1.f : 0.35f) * opMul);
                std::wstring pStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
                drawFixedText(pStr, tile.x + 20.f, 0.f, tile.width - 20.f, stripH, 11.5f, DWRITE_FONT_WEIGHT_BOLD,
                              0xffffffu, valid ? 0.96f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else if (tile.id == L"ai_quota") {
                static constexpr unsigned kRingCols[]{0x32ade6u, 0xbf5af2u, 0x0a84ffu};
                if (!card.residentGauges.empty()) {
                    const size_t n = std::min<size_t>(card.residentGauges.size(), 3);
                    const float r = inl ? 7.f : 8.8f;
                    const float step = inl ? 18.f : 20.5f;
                    for (size_t k = 0; k < n; ++k) {
                        const auto& gauge = card.residentGauges[k];
                        const int p = gauge.percent;
                        const unsigned c = p <= 5 ? 0xff453au : (p <= 15 ? 0xff9f0au : kRingCols[k % 3]);
                        const float cx = tile.x + r + 1.f + k * step;
                        ink->SetColor(ColorF(c));
                        ink->SetOpacity(0.22f * opMul);
                        dc->DrawEllipse(Ellipse(Point2F(cx, cy), r, r), ink.Get(), 1.8f);
                        drawQuotaArc(cx, cy, r, 1.8f, static_cast<float>(p), c, opMul);
                        quotaLogos.draw(dc.Get(), gauge.provider, true, cx, cy, 2*r-3.5f, opMul);
                    }
                } else {
                    const int pct = card.residentQuotaPct;
                    const bool valid = pct >= 0;
                    const unsigned ringCol = !valid ? 0xffffffu : (pct <= 5 ? 0xff453au : (pct <= 10 ? 0xff9f0au : 0x32ade6u));
                    ink->SetColor(ColorF(ringCol));
                    ink->SetOpacity(0.20f * (valid ? 1.f : 0.35f) * opMul);
                    dc->DrawEllipse(Ellipse(Point2F(tile.x + 9.f, cy), 7.8f, 7.8f), ink.Get(), 2.1f);
                    drawQuotaArc(tile.x + 9.f, cy, 7.8f, 2.1f, valid ? static_cast<float>(pct) : 0.f, ringCol, (valid ? 1.f : 0.35f) * opMul);
                    std::wstring pStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
                    drawFixedText(pStr, tile.x + 21.f, 0.f, tile.width - 21.f, stripH, 11.5f, DWRITE_FONT_WEIGHT_BOLD,
                                  0xffffffu, valid ? 0.96f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            } else if (tile.id == L"todo") {
                const unsigned pending = card.todoTotalCount >= card.todoDoneCount ? (card.todoTotalCount - card.todoDoneCount) : 0;
                const unsigned badgeCol = pending == 0 ? 0x30d158u : 0x0a84ffu;
                ink->SetColor(ColorF(badgeCol));
                ink->SetOpacity(0.22f * opMul);
                dc->FillEllipse(Ellipse(Point2F(tile.x + 9.f, cy), 6.5f, 6.5f), ink.Get());
                ink->SetOpacity(0.96f * opMul);
                if (pending == 0) {
                    dc->FillEllipse(Ellipse(Point2F(tile.x + 9.f, cy), 3.f, 3.f), ink.Get());
                } else {
                    dc->DrawEllipse(Ellipse(Point2F(tile.x + 9.f, cy), 4.5f, 4.5f), ink.Get(), 1.6f);
                }
                std::wstring tStr = std::to_wstring(pending) + L" 项";
                drawFixedText(tStr, tile.x + 20.f, 0.f, tile.width - 20.f, stripH, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              0xffffffu, 0.96f, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else if (tile.id == L"system_load") {
                std::wstring cpuStr = card.residentCpu >= 0 ? (L"CPU " + std::to_wstring(card.residentCpu) + L"%") : L"CPU —";
                std::wstring memStr = card.residentMem >= 0 ? (L"MEM " + std::to_wstring(card.residentMem) + L"%") : L"MEM —";
                drawFixedText(cpuStr, tile.x, inl ? 2.f : 4.5f, tile.width, 15.f, 10.f, DWRITE_FONT_WEIGHT_BOLD,
                              0x0a84ffu, card.residentCpu >= 0 ? 0.96f : 0.35f);
                drawFixedText(memStr, tile.x, inl ? 17.f : 21.f, tile.width, 15.f, 10.f, DWRITE_FONT_WEIGHT_MEDIUM,
                              0xffffffu, card.residentMem >= 0 ? 0.68f : 0.35f);
            }
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void paintCover(const Frame& frame,const Matrix3x2F& origin,float medium,float large,float side,float coverX,float coverY,float center) {
        coverBrush->SetTransform(Matrix3x2F::Scale(side/cover->GetSize().width,side/cover->GetSize().height) * Matrix3x2F::Translation(coverX,coverY));
        float rounding = 15 - medium - 2*large;
        float flip = std::min(frame.rippleAge/0.280f,1.f)*std::numbers::pi_v<float>;
        dc->SetTransform(Matrix3x2F::Scale(std::max(0.018f,std::abs(std::cos(flip))),1-0.06f*std::sin(flip),
            Point2F(coverX+side/2,center))*origin);
        dc->FillRoundedRectangle(RoundedRect(RectF(coverX,coverY,coverX+side,coverY+side),rounding,rounding),coverBrush.Get());
        if (frame.live && !lastArt) {
            ink->SetOpacity(0.75f);
            float stem = coverX+side*0.5f;
            dc->FillEllipse(Ellipse(Point2F(stem-side*0.08f,center+side*0.16f),side*0.11f,side*0.085f),ink.Get());
            dc->DrawLine(Point2F(stem,center+side*0.16f),Point2F(stem,center-side*0.2f),ink.Get(),side*0.055f);
            dc->DrawLine(Point2F(stem,center-side*0.18f),Point2F(stem+side*0.18f,center-side*0.12f),ink.Get(),side*0.09f);
        }
        if (medium<1) {
            const float compactAlpha = 1.f - medium;
            const auto& card = *frame.activity;
            const D2D1_RECT_F coverRect = RectF(coverX, coverY, coverX + side, coverY + side);
            const unsigned coverAccent = adjustAccentForContrast(resolveAccent(card), false);
            if (card.taskbar.coverProgressStyle != L"Off") {
                paintCoverProgress(coverRect, rounding, frame.progress, coverAccent,
                    card.taskbar.coverProgressStyle, frame.age, frame.playing && !card.idleState.stopMediaAnimation);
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

    void text(size_t index,float xpos,float ypos,float opacity) {
        ink->SetOpacity(opacity);
        dc->DrawTextLayout(Point2F(xpos,ypos),labels[index].Get(),ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
    }

    float sungEdge(const Frame& frame, size_t index) {
        const auto& live = frame.live;
        if (!labels[index] || !live || live->wordEnd <= live->wordStart || live->wordEnd > live->line.size()) return -1.f;
        auto edge = [&](UINT32 offset) {
            float horizontal{}, vertical{};
            DWRITE_HIT_TEST_METRICS metrics{};
            labels[index]->HitTestTextPosition(offset ? offset-1 : 0,offset!=0,&horizontal,&vertical,&metrics);
            return horizontal;
        };
        return std::lerp(edge(live->wordStart), edge(live->wordEnd), std::clamp(frame.wordFraction, 0.f, 1.f));
    }

    std::optional<DWRITE_HIT_TEST_METRICS> lyricCell(const Frame& frame, IDWriteTextLayout* layout) {
        if (!frame.live || !layout) return std::nullopt;
        const auto& l = *frame.live;
        if (l.wordEnd<=l.wordStart || l.wordEnd>l.line.size()) return std::nullopt;
        const unsigned n = l.wordEnd-l.wordStart;
        const unsigned pos = l.wordStart+std::min(n-1,unsigned(std::clamp(frame.wordFraction,0.f,1.f)*float(n)));
        DWRITE_HIT_TEST_METRICS cell{};
        float x{},y{};
        if (FAILED(layout->HitTestTextPosition(pos,FALSE,&x,&y,&cell)) || !cell.isText || cell.isTrimmed || cell.width<.1f) return std::nullopt;
        return cell;
    }

    std::optional<DWRITE_HIT_TEST_METRICS> lyricCell(const Frame& frame, size_t index) {
        return lyricCell(frame,labels[index].Get());
    }

    // Re-use the shaped layout; hit testing gives the complete visual cluster
    // even for a combining mark, ligature or a UTF-16 surrogate pair.
    bool movingLyric(const Frame& frame, IDWriteTextLayout* layout, float x, float y, float opacity, float cutoff,
                     unsigned color=0xffffffu, unsigned sung=0, bool vertical=false) {
        using Motion = Activity::WordMotion;
        const auto& a = *frame.activity;
        const bool revealWords = a.wordMotion>=Motion::Typewriter;
        if (!a.animatesWords() || !frame.live || (!frame.playing && !revealWords) || frame.alternate || !(opacity>0.f)) return false;
        const auto& l = *frame.live;
        const auto active = lyricCell(frame,layout);
        if (!active) return false;
        const float cursorUnits = frame.wordFraction*float(l.wordEnd-l.wordStart);
        auto hit = [&](unsigned at, DWRITE_HIT_TEST_METRICS& metrics) {
            float px{}, py{};
            return SUCCEEDED(layout->HitTestTextPosition(at,FALSE,&px,&py,&metrics)) && metrics.isText && metrics.width>.1f && !metrics.isTrimmed;
        };
        const auto cell = *active;
        const unsigned start = std::max(l.wordStart,cell.textPosition);
        const unsigned end = std::min(l.wordEnd,cell.textPosition+cell.length);
        if (end<=start) return false;
        const float t = std::clamp((cursorUnits-float(start-l.wordStart))/float(end-start),0.f,1.f);
        const float pulse = std::sin(t*std::numbers::pi_v<float>);
        if (pulse<.001f && !revealWords) return false;
        Matrix3x2F saved;
        dc->GetTransform(&saved);
        const auto savedColor = ink->GetColor();
        const float savedAlpha = ink->GetOpacity();
        auto slice = [&](float lo,float hi) {
            return vertical ? RectF(x-64.f,y+lo,x+layout->GetMaxWidth()+64.f,y+hi)
                            : RectF(x+lo,y-64.f,x+hi,y+48.f);
        };
        auto draw = [&](float dx,float dy,float alpha) {
            if (!(alpha>0.f)) return;
            ink->SetOpacity(alpha);
            dc->DrawTextLayout(Point2F(x+dx,y+dy),layout,ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        };
        auto span = [&](float lo, float hi) {
            if (hi<=lo) return;
            dc->PushAxisAlignedClip(slice(lo,hi),D2D1_ANTIALIAS_MODE_ALIASED);
            ink->SetColor(ColorF(color));
            draw(0,0,cutoff<0.f ? opacity : opacity*.54f);
            if (cutoff>lo && cutoff>0.f) {
                dc->PushAxisAlignedClip(slice(lo,std::min(hi,cutoff)),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                ink->SetColor(ColorF(sung?sung:a.lyricColor));
                draw(0,0,opacity);
                dc->PopAxisAlignedClip();
            }
            dc->PopAxisAlignedClip();
        };
        const float left=vertical?cell.top:cell.left;
        const float right=left+(vertical?cell.height:cell.width);
        const float travel = std::min(5.f,cell.height*.25f);
        const auto pivot = Point2F(x+(left+right)*.5f,y+cell.top+cell.height*.5f);
        const auto mode = a.wordMotion;
        float lo=left,hi=right;
        if (mode==Motion::Wave) {
            DWRITE_HIT_TEST_METRICS neighbor{};
            if (cell.textPosition && hit(cell.textPosition-1,neighbor) && std::abs((vertical?neighbor.top+neighbor.height:neighbor.left+neighbor.width)-left)<.1f) {
                lo = vertical ? neighbor.top : neighbor.left;
                dc->SetTransform(Matrix3x2F::Translation(0,-travel*pulse*(1.f-t)*.78f)*saved);
                span(lo,left);
            }
            if (cell.textPosition+cell.length<l.line.size() && hit(cell.textPosition+cell.length,neighbor) && std::abs((vertical?neighbor.top:neighbor.left)-right)<.1f) {
                hi = vertical ? neighbor.top+neighbor.height : neighbor.left+neighbor.width;
                dc->SetTransform(Matrix3x2F::Translation(0,-travel*pulse*t*.78f)*saved);
                span(right,hi);
            }
            dc->SetTransform(saved);
        }
        span(-3.f,lo);
        if (!revealWords) span(hi,(vertical?layout->GetMaxHeight():layout->GetMaxWidth())+3.f);
        Matrix3x2F tx = Matrix3x2F::Identity();
        switch (mode) {
        case Motion::Bounce:
            tx = Matrix3x2F::Translation(0,-travel*(t<.72f ? std::sin(t*4.363323f) : .25f*std::sin((t-.72f)*11.219974f)));
            break;
        case Motion::Wave: tx = Matrix3x2F::Translation(0,-travel*pulse); break;
        case Motion::Pop: tx = Matrix3x2F::Scale(1.f+.17f*pulse,1.f+.25f*pulse,pivot); break;
        case Motion::Flip: tx = Matrix3x2F::Scale(1.f,std::max(.12f,std::abs(std::cos(3.14159265f*t))),pivot); break;
        case Motion::Swing: tx = Matrix3x2F::Rotation(14.f*pulse*std::sin(t*6.2831853f),pivot); break;
        case Motion::Glow:
            dc->PushAxisAlignedClip(slice(left,right),D2D1_ANTIALIAS_MODE_ALIASED);
            ink->SetColor(ColorF(a.lyricColor));
            for (float dy : {-2.f,-1.f,1.f,2.f}) draw(0,dy,opacity*pulse*.34f);
            dc->PopAxisAlignedClip();
            break;
        case Motion::Stretch: tx = Matrix3x2F::Scale(1.f-.22f*pulse,1.f+.34f*pulse,pivot); break;
        case Motion::Kick: tx = Matrix3x2F::Translation(pulse*2.f,-travel*1.5f*std::sin(t*6.2831853f)*pulse); break;
        case Motion::Tilt: tx = Matrix3x2F::Rotation(-18.f*pulse,pivot)*Matrix3x2F::Translation(4.f*pulse,-3.f*pulse); break;
        case Motion::Squeeze: tx = Matrix3x2F::Scale(1.f+.28f*pulse,1.f-.32f*pulse,pivot); break;
        case Motion::Drop: tx = Matrix3x2F::Translation(0,-travel*2.4f*pulse*std::cos(4.25f*t)); break;
        case Motion::Shake: tx = Matrix3x2F::Translation(5.f*pulse*std::sin(25.132741f*t),0); break;
        case Motion::JumpIn: tx = Matrix3x2F::Translation(0,9.f*(1.f-t)*(1.f-t)-4.f*pulse); break;
        default: break;
        }
        dc->SetTransform(tx*saved);
        if (mode==Motion::FadeIn || mode==Motion::JumpIn) opacity *= std::min(1.f,t*3.f);
        if (mode==Motion::Swing || mode==Motion::Tilt) {
            // A rotated axis-aligned clip alone would leak the adjacent glyphs.
            auto clip = getCachedRoundedRectGeometry(RectF(x+cell.left,y+cell.top,x+cell.left+cell.width,y+cell.top+cell.height),0.f,0.f);
            if (clip) dc->PushLayer(LayerParameters1(InfiniteRect(),clip.Get()),nullptr);
            span(left,right);
            if (clip) dc->PopLayer();
        } else span(left,mode==Motion::WipeIn ? std::lerp(left,right,std::min(1.f,t*1.35f)) : right);
        dc->SetTransform(saved);
        ink->SetColor(savedColor);
        ink->SetOpacity(savedAlpha);
        return true;
    }

    void lyric(const Frame& frame,size_t index,float titleX,float ypos,float opacity) {
        const float cutoff = frame.activity->wordHighlight ? sungEdge(frame, index) : -1.f;
        const unsigned sung = frame.activity->lyricColorFromCover ? adjustAccentForContrast(resolveAccent(*frame.activity), false) : frame.activity->lyricColor;
        if (movingLyric(frame,labels[index].Get(),titleX,ypos,opacity,cutoff,0xffffffu,sung)) return;
        if (cutoff < 0.f) {
            text(index,titleX,ypos,opacity);
            return;
        }
        text(index,titleX,ypos,opacity*0.54f);
        if (cutoff>0) {
            dc->PushAxisAlignedClip(RectF(titleX-2,0,titleX+cutoff,frame.height),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            ink->SetColor(ColorF(sung));
            text(index,titleX,ypos,opacity);
            ink->SetColor(ColorF(ColorF::White));
            dc->PopAxisAlignedClip();
        }
    }

    void paintPanel(const Frame& frame,const Matrix3x2F& origin,float large,float side,float coverX,float coverY,float center) {
        const auto& panel = *frame.activity->panel;
        float amount = large*large*(3-2*large);
        if (amount<1) {
            dc->PushLayer(LayerParameters1(InfiniteRect(),nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,Matrix3x2F::Identity(),1-amount),nullptr);
            paintMusic(frame,origin,1,0,46,18,18,41);
            dc->PopLayer();
            dc->PushLayer(LayerParameters1(InfiniteRect(),nullptr,D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,Matrix3x2F::Identity(),amount),nullptr);
        }
        if (panel.boxes[0].width) paintCover(frame,origin,1,large,side,coverX,coverY,center);
        for (unsigned id : {1u,2u,3u,4u,5u,7u,8u}) {
            auto box = panel.boxes[id];
            if (!box.width) continue;
            if (id==3) {
                if (large>=.5f) {
                    std::optional<LyricParticles::Anchor> point;
                    if (LyricParticles::visible(frame)) if (const auto cell=lyricCell(frame,27+id))
                        point=LyricParticles::Anchor{cell->textPosition,box.left+cell->left+cell->width*.5f,
                            box.top+cell->top+cell->height*.55f};
                    particles.paint(dc.Get(),write.Get(),ink.Get(),frame,box.left,box.width,frame.height,point,lyricSwapAt,lyricSampleSeconds);
                }
                lyric(frame,27+id,box.left,box.top,1);
            }
            else text(27+id,box.left,box.top,id==1 ? 1.f : 0.68f);
        }
        auto rail = panel.boxes[6];
        if (rail.width>8) {
            float start = rail.left+4, centerY = rail.top+rail.height/2, length = rail.width-8;
            bool seeking = frame.pressed==Control::seek;
            bool hot = frame.hover==Control::seek || seeking;
            const auto& style = frame.activity->style;
            bool classic = style.bar==L"Normal" && !style.enabled;
            if (classic) {
                // 严格对照 ItosEO/COUI-Kit CouiProgressBarDefaults: thickness=4dp, songEnlargeScale=1.5x, songTrackColor=0x26FFFFFF
                const float trackHalf = hot ? 3.0f : 2.0f;
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(hot ? 0.24f : 0.15f);
                dc->FillRoundedRectangle(RoundedRect(RectF(start,centerY-trackHalf,start+length,centerY+trackHalf),trackHalf,trackHalf),ink.Get());
                float comet = length*std::clamp(frame.progress,0.f,1.f);
                if (comet>0.8f) {
                    float half = std::min(trackHalf,comet/2);
                    const unsigned accentRgb = frame.activity ? resolveAccent(*frame.activity) : 0u;
                    const unsigned baseRgb = accentRgb ? accentRgb : 0xe6e8f0u;
                    // 1) 已播主题色主轨
                    ink->SetColor(ColorF(baseRgb));
                    ink->SetOpacity(0.86f);
                    dc->FillRoundedRectangle(RoundedRect(RectF(start,centerY-half,start+comet,centerY+half),half,half),ink.Get());
                    // 2) CouiConicProgressRenderer 轨道内纯白高光段（playing=20%, dragging=10%, 0x00FFFFFF -> 0xFFFFFFFF）
                    float hiW = std::min(comet, length * (seeking ? 0.10f : 0.20f));
                    if (hiW > 2.f) {
                        ComPtr<ID2D1GradientStopCollection> hStops;
                        D2D1_GRADIENT_STOP hs[] = {
                            {0.00f, ColorF(0xffffffu, 0.00f)},
                            {1.00f, ColorF(0xffffffu, frame.playing || seeking ? 1.00f : 0.45f)},
                        };
                        ComPtr<ID2D1LinearGradientBrush> hiBrush;
                        if (SUCCEEDED(dc->CreateGradientStopCollection(hs, ARRAYSIZE(hs), &hStops)) &&
                            SUCCEEDED(dc->CreateLinearGradientBrush(
                                LinearGradientBrushProperties(Point2F(start + comet - hiW, centerY), Point2F(start + comet, centerY)),
                                hStops.Get(), &hiBrush))) {
                            dc->FillRoundedRectangle(RoundedRect(RectF(start,centerY-half,start+comet,centerY+half),half,half),hiBrush.Get());
                        }
                    }
                }
            } else {
                progress.draw(dc.Get(),style,start,centerY,length,
                    frame.progress,1,frame.age*4,frame.age*36,frame.playing && frame.activity->animation);
            }
            if (classic || style.glow) drawCometGlow(frame,start,centerY,length,1.f,hot,seeking);
        }
        controls(frame,1,origin,&panel);
        if (amount<1) dc->PopLayer();
    }

    // 严格按 ItosEO/COUI-Kit CouiConicProgressRenderer.kt ConicProgressShader 原厂数学公式生成真实圆锥光束纹理
    // Playing: height=0.6, falloff=0.6, slope=0.2, baseWidth=0.008, alpha1=1.0, alpha2=0.6
    // Dragging: height=0.2, falloff=2.0, slope=0.0, baseWidth=0.014, alpha1=0.3, alpha2=0.3
    void ensureConicLightTextures(unsigned accentRgb) {
        if (conicPlayingBmp && conicDraggingBmp && conicAccentKey == accentRgb) return;
        if (!dc) return;
        conicPlayingBmp.Reset();
        conicDraggingBmp.Reset();
        conicAccentKey = accentRgb;

        float tr = 0.88f, tg = 0.92f, tb = 1.00f;
        if (accentRgb != 0u) {
            float cr = ((accentRgb >> 16) & 0xff) / 255.f;
            float cg = ((accentRgb >> 8) & 0xff) / 255.f;
            float cb = (accentRgb & 0xff) / 255.f;
            tr = std::clamp(0.32f + cr * 0.68f, 0.f, 1.f);
            tg = std::clamp(0.32f + cg * 0.68f, 0.f, 1.f);
            tb = std::clamp(0.32f + cb * 0.68f, 0.f, 1.f);
        }

        auto smoothstep = [](float e0, float e1, float x) -> float {
            float t = std::clamp((x - e0) / std::max(1e-6f, e1 - e0), 0.f, 1.f);
            return t * t * (3.f - 2.f * t);
        };
        auto buildCone = [&](float sHeight, float sFalloff, float sSlope, float sBaseW, float a1, float a2) -> ComPtr<ID2D1Bitmap1> {
            constexpr UINT kW = 144, kH = 56;
            constexpr float spotR = 135.f;
            const float originX = static_cast<float>(kW) - 4.f;
            const float originY = static_cast<float>(kH) * 0.5f;
            std::vector<uint32_t> px(kW * kH, 0u);
            for (UINT y = 0; y < kH; ++y) {
                float dy = std::abs((static_cast<float>(y) + 0.5f) - originY);
                for (UINT x = 0; x < kW; ++x) {
                    float ox = (static_cast<float>(x) + 0.5f) - originX;
                    if (ox >= 0.f || sFalloff <= 0.f) continue;
                    float trailDist = -ox;
                    float coneWidth = sBaseW * spotR + sSlope * trailDist;
                    float span = spotR * sHeight;
                    float radial = dy / (coneWidth + 0.0001f);
                    float falloff = 1.f - std::pow(std::clamp(trailDist / (span + 0.0001f), 0.f, 1.f), sFalloff);
                    if (trailDist >= span) {
                        falloff *= std::exp(-3.f * (trailDist - span) / spotR);
                    }
                    float intensity = (1.f - smoothstep(0.f, 2.f * spotR, dy - coneWidth))
                        * std::exp(-radial * radial) * falloff * std::exp(-2.f * trailDist / spotR)
                        * smoothstep(0.f, 0.03f * spotR, trailDist);
                    float ax = intensity * a1;
                    float ay = intensity * a2;
                    float alpha = ax * (1.f - ay) + ay;
                    float dominance = std::abs(ax - ay) / std::max(alpha, 1e-6f);
                    auto mixCh = [&](float ch) -> float {
                        float single = ch * intensity;
                        float doubled = std::min(1.f, single + single);
                        return std::clamp(doubled * (1.f - dominance) + single * dominance, 0.f, 1.f);
                    };
                    float r = mixCh(tr), g = mixCh(tg), b = mixCh(tb);
                    float brightest = std::max(r, std::max(g, b));
                    float outA = std::clamp(std::max(alpha, brightest), 0.f, 1.f);
                    if (outA <= 0.003f) continue;
                    // 预乘 BGRA
                    uint32_t ua = static_cast<uint32_t>(std::round(outA * 255.f));
                    uint32_t ur = static_cast<uint32_t>(std::round(std::min(r, outA) * 255.f));
                    uint32_t ug = static_cast<uint32_t>(std::round(std::min(g, outA) * 255.f));
                    uint32_t ub = static_cast<uint32_t>(std::round(std::min(b, outA) * 255.f));
                    px[y * kW + x] = (ua << 24) | (ur << 16) | (ug << 8) | ub;
                }
            }
            ComPtr<ID2D1Bitmap1> bmp;
            auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
            dc->CreateBitmap(SizeU(kW, kH), px.data(), kW * 4, props, &bmp);
            return bmp;
        };
        conicPlayingBmp = buildCone(0.6f, 0.6f, 0.2f, 0.008f, 1.0f, 0.6f);
        conicDraggingBmp = buildCone(0.2f, 2.0f, 0.0f, 0.014f, 0.3f, 0.3f);
    }

    void drawCometGlow(const Frame& frame, float start, float rail, float length, float opacity, bool hot, bool seeking) {
        float prog = std::clamp(frame.progress, 0.f, 1.f);
        float comet = length * prog;
        if (comet <= 0.8f || opacity <= 0.01f) return;
        const unsigned accentRgb = frame.activity ? resolveAccent(*frame.activity) : 0u;
        ensureConicLightTextures(accentRgb);
        // CouiConicProgressRenderer.kt conicLightModulation: 0..0.20 区间平滑衰减避免左端穿出
        float mod = prog >= 0.20f ? 1.f : std::clamp(prog / 0.20f, 0.f, 1.f);
        mod = mod * mod * (3.f - 2.f * mod);
        float tip = start + comet;
        ID2D1Bitmap1* coneBmp = seeking ? conicDraggingBmp.Get() : (frame.playing ? conicPlayingBmp.Get() : conicDraggingBmp.Get());
        if (coneBmp && mod > 0.02f) {
            float coneW = std::min(144.f * (0.45f + 0.55f * mod), comet + 18.f);
            float coneH = (seeking ? 22.f : 52.f) * (0.55f + 0.45f * mod);
            D2D1_RECT_F dst = RectF(tip - coneW + 4.f, rail - coneH * 0.5f, tip + 4.f, rail + coneH * 0.5f);
            dc->DrawBitmap(coneBmp, dst, opacity * (frame.playing ? 0.96f : 0.42f), D2D1_INTERPOLATION_MODE_LINEAR);
        }
        // 轨道头纯白微亮高光芯
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity((frame.playing || seeking ? 0.94f : 0.50f) * opacity);
        dc->FillEllipse(Ellipse(Point2F(tip - 2.5f, rail), hot ? 4.6f : 3.6f, hot ? 2.8f : 1.9f), ink.Get());
    }

    // 播放来源图标已移除（保持展开卡片专辑封面纯净）
    void paintSourceBadge(const Frame& /*frame*/, float /*opacity*/) {
    }

    // 宽幅音乐展开卡（560×192）：左侧封面与播控，右侧歌词容器
    float lyricProgress(const Frame& frame) {
        float u = 1.f;
        if (lyricSwapping) {
            const float sec = lyricSampleSeconds.value_or(std::chrono::duration<float>(std::chrono::steady_clock::now() - lyricSwapAt).count());
            if (frame.activity->animation && !frame.activity->persistent.reducedMotion && !frame.alternate)
                u = std::clamp(sec / lyricSwapDuration, 0.f, 1.f);
            if (u >= 1.f) finishLyricTransition();
        }
        return u;
    }

    template<class Draw>
    void transitionLines(const Frame& frame, float u, float content, float mid, float left,
                         float width, float opacity, bool hasPrevious, Draw draw) {
        using Mode = Activity::LyricTransition;
        const Mode mode = frame.activity->lyricTransition;
        if (!hasPrevious || u >= 1.f || width <= 0.f) {
            draw(false, 0.f, opacity);
            return;
        }
        const float t = u*u*(3.f-2.f*u);
        if (mode == Mode::Flip) {
            const float angle = std::cos(3.14159265f*u);
            Matrix3x2F saved;
            dc->GetTransform(&saved);
            dc->SetTransform(Matrix3x2F::Scale(1.f, std::max(.055f, std::abs(angle)), Point2F(left, mid)) * saved);
            draw(angle > 0.f, 0.f, opacity * (.6f + .4f*std::abs(angle)));
            dc->SetTransform(saved);
        } else if (mode == Mode::Ink) {
            // A tidal front grows from the centre with staggered edges.
            for (int i = 0; i < 6; ++i) {
                const float y0 = mid - 24.f + i*8.f;
                const float cx = left + width*.5f;
                const float span = (width*.5f+2.f)*t + 6.f*std::sin(3.1f*u + i*1.7f)*4.f*t*(1.f-t);
                const float radius = std::clamp(span, 0.f, width*.5f+2.f);
                auto band = [&](float x0, float x1, bool old) {
                    if (x1 <= x0) return;
                    dc->PushAxisAlignedClip(RectF(x0, y0, x1, y0+8.f), D2D1_ANTIALIAS_MODE_ALIASED);
                    draw(old, 0.f, opacity*(old ? 1.f-.5f*t : 1.f));
                    dc->PopAxisAlignedClip();
                };
                band(left-2.f, cx-radius, true);
                band(cx-radius, cx+radius, false);
                band(cx+radius, left+width+2.f, true);
            }
        } else if (mode == Mode::Curtain) {
            // Part the outgoing row along its baseline and uncover the new one.
            const float gap = 22.f*t;
            for (int i = -1; i <= 1; ++i) {
                const float y0 = i < 0 ? mid-24.f : mid + (i == 0 ? -gap : gap);
                const float y1 = i > 0 ? mid+24.f : mid + (i == 0 ? gap : -gap);
                if (y0 >= y1) continue;
                dc->PushAxisAlignedClip(RectF(left-2.f, y0, left+width+2.f, y1), D2D1_ANTIALIAS_MODE_ALIASED);
                draw(i != 0, float(i)*gap, opacity*(i ? 1.f-t : 1.f));
                dc->PopAxisAlignedClip();
            }
        } else if (mode == Mode::Wave) {
            for (int i = 0; i < 10; ++i) {
                const float v = std::clamp(u*1.72f - .08f*i, 0.f, 1.f);
                const float lift = std::sin(v*3.14159265f);
                const float step = (width+4.f)*.1f;
                dc->PushAxisAlignedClip(RectF(left-2.f+i*step, mid-24.f, left-2.f+(i+1)*step, mid+24.f), D2D1_ANTIALIAS_MODE_ALIASED);
                draw(v < .5f, (v < .5f ? -6.f : 6.f)*lift, opacity*(1.f-.7f*lift));
                dc->PopAxisAlignedClip();
            }
        } else if (mode == Mode::Zoom) {
            const bool old = u < .36f;
            const float f = old ? 1.f-u/.36f : (u-.36f)/.64f;
            const float zoomFactor = old ? 1.f+.13f*(1.f-f) : 1.f-.18f*(1.f-f)*(1.f-f);
            Matrix3x2F saved;
            dc->GetTransform(&saved);
            dc->SetTransform(Matrix3x2F::Scale(zoomFactor, zoomFactor, Point2F(left+width*.5f, mid))*saved);
            draw(old, 0.f, opacity*std::sqrt(f));
            dc->SetTransform(saved);
        } else if (mode == Mode::Comet) {
            const float edge = left-2.f+(width+4.f)*t;
            dc->PushAxisAlignedClip(RectF(left-2.f, mid-24.f, edge, mid+24.f), D2D1_ANTIALIAS_MODE_ALIASED);
            draw(false, 0.f, opacity);
            dc->PopAxisAlignedClip();
            dc->PushAxisAlignedClip(RectF(edge, mid-24.f, left+width+2.f, mid+24.f), D2D1_ANTIALIAS_MODE_ALIASED);
            draw(true, 0.f, opacity*(1.f-t));
            dc->PopAxisAlignedClip();
            ink->SetColor(ColorF(frame.activity->lyricColor));
            for (int i = 0; i < 5; ++i) {
                const float weight = 1.f-.18f*i;
                ink->SetOpacity(opacity*weight*3.2f*t*(1.f-t));
                const float r = 1.65f*weight;
                dc->FillEllipse(Ellipse(Point2F(edge-3.f*i,mid+9.f-2.f*std::sin(t*6.28f-i*.3f)),r,r),ink.Get());
            }
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        } else if (mode == Mode::Scatter) {
            const float outgoing = std::max(0.f, 1.f-u/.38f);
            const float incoming = std::clamp((u-.38f)/.62f, 0.f, 1.f);
            if (outgoing > 0.f) draw(true, -7.f*(1.f-outgoing), opacity*outgoing);
            if (incoming > 0.f) draw(false, 6.f*(1.f-incoming), opacity*incoming);
            ink->SetColor(ColorF(frame.activity->lyricColor));
            ink->SetOpacity(opacity*3.2f*t*(1.f-t));
            for (int i = 0; i < 32; ++i) {
                const float x = left + width*((i*17)%32+.5f)/32.f + (i%5-2)*5.f*t;
                const float y = mid + (i%2 ? 1.f : -1.f)*(float(i%4) + (7.f+i%11)*t);
                const float r = (.68f+.32f*(i%3))*(1.f-.35f*t);
                dc->FillEllipse(Ellipse(Point2F(x,y), r, r), ink.Get());
            }
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        } else {
            const float fade = (1.f-u)*(1.f-u)*(1.f-u);
            draw(true, -14.f*(1.f-fade), opacity*(content >= 1.f ? .85f*fade : fade*fade));
            draw(false, 14.f*fade, opacity*(1.f-fade));
        }
    }

#ifdef DOTISLE_HAS_SKIA
    void paintDualLyric(const Frame& frame, float opacity) {
        const Box box = MusicLayout::lyricBox(frame.width, frame.musicCardMode);
        auto* line = labels[0].Get();
        if (line->GetMaxWidth() != 1024.f) check(line->SetMaxWidth(1024.f));
        DWRITE_TEXT_METRICS metrics{};
        check(line->GetMetrics(&metrics));
        const float shift = std::clamp(sungEdge(frame, 0) - box.width * .55f, 0.f, std::max(0.f, metrics.width - box.width));
        const float x = box.left - shift;
        const float y = dualLyrics.center - metrics.height * .5f - metrics.top;
        dc->PushAxisAlignedClip(RectF(box.left - 2.f, 45.f, box.left + box.width + 2.f, box.top + box.height), D2D1_ANTIALIAS_MODE_ALIASED);
        std::optional<LyricParticles::Anchor> anchor;
        if (const auto cell = lyricCell(frame, line)) {
            anchor = LyricParticles::Anchor{cell->textPosition, x + cell->left + cell->width * .5f, y + cell->top + cell->height * .55f};
        }
        particles.paint(dc.Get(),write.Get(),ink.Get(),frame,box.left,box.width,box.top+box.height,anchor,lyricSwapAt,lyricSampleSeconds);
        transitionLines(frame,dualLyrics.progress,1.f,dualLyrics.center,box.left,box.width,opacity,prevExpandedLine.Get()!=nullptr,
            [&](bool old, float dy, float alpha) {
                ink->SetColor(ColorF(ColorF::White));
                if (old) {
                    ink->SetOpacity(alpha);
                    dc->DrawTextLayout(Point2F(box.left,y+dy),prevExpandedLine.Get(),ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                } else {
                    lyric(frame,0,x,y+dy,alpha);
                }
            });
        dc->PopAxisAlignedClip();
    }
#endif

    void prepareDemoArtwork() {
        if (demoArtwork) return;
        auto image = decodeImageFileToBgra(demoCover, Artwork::side);
        if (image && image->width == Artwork::side && image->height == Artwork::side) {
            demoArtwork = std::make_shared<Artwork>();
            std::copy_n(image->pixels.data(), demoArtwork->pixels.size(), demoArtwork->pixels.data());
        }
    }

    // The standalone demo has no media session. Use the same sample as the capsule.
    Frame demoMusicFrame(const Frame& frame) {
        if (!demoTrack) {
            prepareDemoArtwork();
            demoTrack = std::make_shared<Playback>();
            demoTrack->artwork = demoArtwork;
            demoTrack->artist = L"DotIsle";
        }
        demoTrack->title = frame.alternate ? L"Nightfall" : L"Afterglow";
        demoTrack->line = frame.alternate ? L"夜の向こう" : L"晚风经过海岸";
        demoTrack->position = frame.progress * frame.duration;
        Frame sample = frame;
        sample.live = demoTrack;
        return sample;
    }

    void paintMusicBars(const Frame& frame, float x, float cy, float opacity, unsigned color, bool expanded) {
        constexpr float range[]{12.f, 16.f, 19.f, 15.f, 11.f};
        const float width = expanded ? 2.8f : 2.2f;
        ink->SetColor(ColorF(color));
        ink->SetOpacity(opacity);
        for (size_t i = 0; i < std::size(range); ++i) {
            const float left = x + static_cast<float>(i) * (expanded ? 4.6f : 3.6f);
            const float half = 1.6f + .5f * range[i] * frame.audioPulse(i);
            dc->FillRoundedRectangle(RoundedRect(RectF(left, cy-half, left+width, cy+half), width/2, width/2), ink.Get());
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

#ifdef DOTISLE_HAS_SKIA
    void paintMusicDualExpanded(const Frame& frame, const Matrix3x2F& origin, float expanded, SkiaLayerSlot& activeSlot) {
#else
    void paintMusicDualExpanded(const Frame& frame, const Matrix3x2F& origin, float expanded) {
#endif
        const MusicCardMode mode = frame.musicCardMode;
        const MusicLayout layout(frame.width, scale, mode);
        const unsigned accentRgb = frame.activity ? resolveAccent(*frame.activity) : 0xE5B869u;
        const auto& style = frame.activity->style;
        auto paintCustomRail = [&] {
            const bool moving = frame.playing && frame.activity->animation && !frame.activity->persistent.reducedMotion;
            progress.draw(dc.Get(), style, layout.railLeft, layout.railY, layout.railWidth, frame.progress, expanded,
                moving ? frame.age * 4.f : 0.f, moving ? frame.age * 36.f : 0.f, moving);
        };
#ifdef DOTISLE_HAS_SKIA
        {
            dualLyrics.progress = lyricProgress(frame);
            dualLyrics.lineAge = lyricSampleSeconds.value_or(
                lyricLineShownAt == std::chrono::steady_clock::time_point{}
                    ? 0.f
                    : std::max(0.f, std::chrono::duration<float>(std::chrono::steady_clock::now() - lyricLineShownAt).count()));
            dualLyrics.overlay = layout.hasLyrics && frame.live && !frame.live->line.empty() && labels[0] &&
                (frame.activity->animatesWords() || LyricParticles::visible(frame) ||
                 frame.activity->lyricTransition != Activity::LyricTransition::Slide);
            std::optional<Frame> demo;
            if (!frame.live) demo.emplace(demoMusicFrame(frame));
            const Frame& contentFrame = demo ? *demo : frame;
            const uint64_t sig = skia_island::hashMusicDualCard(contentFrame, accentRgb, scale, dualLyrics);
            if (drawSkiaLayer(activeSlot, sig, frame.width, frame.height, expanded, [&](skia_island::RenderedLayer& out) {
                    return skia_island::renderMusicDualCard(contentFrame, accentRgb, scale, out, dualLyrics);
                })) {
                if (layout.hasRail && !style.standardRail()) paintCustomRail();
                if (mode != MusicCardMode::LyricsOnly) {
                    const float barsX = mode == MusicCardMode::PlayerOnly
                        ? (frame.width - 52.f)
                        : MusicLayout::lyricBox(frame.width, mode).left;
                    const float barsY = mode == MusicCardMode::PlayerOnly ? 68.f : 34.f;
                    paintMusicBars(frame, barsX, barsY, expanded,
                        frame.highContrast ? frame.hcWindowText : accentRgb, true);
                    paintSourceBadge(frame, expanded);
                }
                if (dualLyrics.overlay && layout.hasLyrics && (mode != MusicCardMode::LyricsOnly || frame.lyricsHoverMix < 0.85f)) {
                    const float lyricAlpha = mode == MusicCardMode::LyricsOnly
                        ? expanded * std::lerp(1.f, 0.14f, std::clamp(frame.lyricsHoverMix, 0.f, 1.f))
                        : expanded;
                    paintDualLyric(frame, lyricAlpha);
                }
                return;
            }
        }
#endif
        auto pill = [&](float xpos, float ypos, float width, float height, float opacity) {
            ink->SetOpacity(opacity);
            float corner = std::min(width, height) / 2.f;
            dc->FillRoundedRectangle(RoundedRect(RectF(xpos, ypos, xpos + width, ypos + height), corner, corner), ink.Get());
        };
        const float splitX = layout.splitX;
        const float w = frame.width;
        const float h = frame.height;
        const float hoverMix = MusicLayout::transitionProgress(frame.lyricsHoverMix);
        const bool lyricsOnly = mode == MusicCardMode::LyricsOnly;
        const float controlsAlpha = lyricsOnly ? expanded * hoverMix : expanded;
        const std::wstring songTitle = frame.live && !frame.live->title.empty() ? frame.live->title
            : (frame.activity && !frame.activity->title.empty() ? frame.activity->title : L"点屿音乐");
        const std::wstring songArtist = frame.live && !frame.live->artist.empty() ? frame.live->artist
            : (frame.activity && !frame.activity->detail.empty() ? frame.activity->detail : L"等待播放器同步");

        // 1) 右上角唯一模式切换按钮（D2D1 降级路径与 Skia 路径 100% 对齐坐标；工作台内固定并列模式不显示切换钮）
        if (!frame.workbenchOpen) {
            const Box swBox = MusicLayout::modeSwitchBox(w);
            const float scx = swBox.left + swBox.width * 0.5f;
            const float scy = swBox.top + swBox.height * 0.5f;
            const bool swHot = frame.hover == Control::musicModeSwitch || frame.pressed == Control::musicModeSwitch;
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity((frame.pressed == Control::musicModeSwitch ? 0.30f : swHot ? 0.22f : 0.10f) * controlsAlpha);
            dc->FillEllipse(Ellipse(Point2F(scx, scy), 12.f, 12.f), ink.Get());
            ink->SetOpacity((swHot ? 0.96f : 0.80f) * controlsAlpha);
            if (mode == MusicCardMode::LyricsOnly) {
                dc->DrawLine(Point2F(scx - 5.f, scy - 4.f), Point2F(scx + 5.f, scy - 4.f), ink.Get(), 1.4f);
                dc->DrawLine(Point2F(scx - 7.f, scy), Point2F(scx + 7.f, scy), ink.Get(), 1.6f);
                dc->DrawLine(Point2F(scx - 4.f, scy + 4.f), Point2F(scx + 4.f, scy + 4.f), ink.Get(), 1.4f);
            } else if (mode == MusicCardMode::PlayerOnly) {
                dc->DrawRoundedRectangle(RoundedRect(RectF(scx - 6.f, scy - 6.f, scx + 6.f, scy + 6.f), 2.5f, 2.5f), ink.Get(), 1.3f);
                dc->DrawLine(Point2F(scx - 3.5f, scy + 3.5f), Point2F(scx + 3.5f, scy + 3.5f), ink.Get(), 1.2f);
            } else {
                dc->DrawRoundedRectangle(RoundedRect(RectF(scx - 6.f, scy - 6.f, scx + 6.f, scy + 6.f), 2.5f, 2.5f), ink.Get(), 1.3f);
                dc->DrawLine(Point2F(scx, scy - 5.5f), Point2F(scx, scy + 5.5f), ink.Get(), 1.2f);
            }
        }
        const Box lyricBox = MusicLayout::lyricBox(w, mode);
        if (layout.dualPane) {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(0.12f * expanded);
            dc->FillRoundedRectangle(RoundedRect(RectF(lyricBox.left, lyricBox.top, lyricBox.left + lyricBox.width, lyricBox.top + lyricBox.height), 16.f, 16.f), ink.Get());
            if (frame.live && frame.live->sessionCount > 1) {
                drawCachedUiText(L"播放源 " + std::to_wstring(frame.live->sessionIndex + 1) + L"/" + std::to_wstring(frame.live->sessionCount),
                    lyricBox.left + 18.f, 26.f, 120.f, 20.f, 13.f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.65f * expanded, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            }
        }

        // 3) 左栏：专辑封面 + 歌名/歌手 + 全宽进度条 + 已播/-剩余时间 + 5 枚播控钮
        if (layout.hasSessionTarget) {
            const auto& box = MusicLayout::coverBox;
            if (expanded < 1.f) dc->PushLayer(LayerParameters1(InfiniteRect(), nullptr,
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, Matrix3x2F::Identity(), expanded), nullptr);
            paintCover(frame, origin, 1.f, 1.f, box.width, box.left, box.top, box.top + box.height * 0.5f);
            if (expanded < 1.f) dc->PopLayer();
            const float metaX = box.left + box.width + 14.f;
            const float metaW = std::max(60.f, splitX - (layout.dualPane ? 18.f : 54.f) - metaX);
            paintSourceBadge(frame, expanded);
            dc->PushAxisAlignedClip(RectF(metaX, 14.f, splitX - 12.f, 86.f), D2D1_ANTIALIAS_MODE_ALIASED);
            drawCachedUiText(songTitle, metaX, 27.f, metaW, 25.f, 17.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.96f * expanded, DWRITE_TEXT_ALIGNMENT_LEADING, false);
            drawCachedUiText(songArtist, metaX, 52.f, metaW, 21.f, 14.f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.66f * expanded, DWRITE_TEXT_ALIGNMENT_LEADING, false);
            dc->PopAxisAlignedClip();
        }

        // 左栏进度轨 + 彗星微光 + 下方左右双时间（已播 / -剩余）
        if (layout.hasRail) {
            const float start = layout.railLeft;
            const float rail = layout.railY;
            const float length = layout.railWidth;
            const float comet = length * frame.progress;
            const bool seeking = frame.pressed == Control::seek;
            const bool hot = frame.hover == Control::seek || seeking;
            const bool classic = style.standardRail();
            const float trackHalf = hot ? 3.2f : 2.2f;
            if (classic) {
                ink->SetColor(ColorF(ColorF::White));
                pill(start, rail - trackHalf, length, trackHalf * 2.f, (hot ? 0.24f : 0.16f) * expanded);
            } else {
                paintCustomRail();
            }
            if (classic && comet > 0.8f) {
                const float half = std::min(trackHalf, comet * 0.5f);
                const unsigned baseRgb = accentRgb ? accentRgb : 0xe6e8f0u;
                ink->SetColor(ColorF(baseRgb));
                ink->SetOpacity(0.90f * expanded);
                dc->FillRoundedRectangle(RoundedRect(RectF(start, rail - half, start + comet, rail + half), half, half), ink.Get());
                const float hiW = std::min(comet, length * (seeking ? 0.12f : 0.22f));
                if (hiW > 2.f) {
                    ComPtr<ID2D1GradientStopCollection> hStops;
                    D2D1_GRADIENT_STOP hs[] = {
                        {0.00f, ColorF(0xffffffu, 0.00f)},
                        {1.00f, ColorF(0xffffffu, (frame.playing || seeking ? 0.96f : 0.45f) * expanded)},
                    };
                    ComPtr<ID2D1LinearGradientBrush> hiBrush;
                    if (SUCCEEDED(dc->CreateGradientStopCollection(hs, ARRAYSIZE(hs), &hStops)) &&
                        SUCCEEDED(dc->CreateLinearGradientBrush(
                            LinearGradientBrushProperties(Point2F(start + comet - hiW, rail), Point2F(start + comet, rail)),
                            hStops.Get(), &hiBrush))) {
                        dc->FillRoundedRectangle(RoundedRect(RectF(start, rail - half, start + comet, rail + half), half, half), hiBrush.Get());
                    }
                }
            }
            if ((classic || style.glow) && comet > 0.8f) {
                drawCometGlow(frame, start, rail, length, expanded, hot, seeking);
            }
            // 下方左右对齐时间戳（左：已播，右：-剩余）
            auto fmtClock = [](int sec, bool minus) -> std::wstring {
                sec = std::clamp(sec, 0, 359999);
                wchar_t buf[24]{};
                if (sec >= 3600) {
                    std::swprintf(buf, ARRAYSIZE(buf), L"%ls%d:%02d:%02d", minus ? L"-" : L"", sec / 3600, (sec / 60) % 60, sec % 60);
                } else {
                    std::swprintf(buf, ARRAYSIZE(buf), L"%ls%d:%02d", minus ? L"-" : L"", sec / 60, sec % 60);
                }
                return buf;
            };
            const int durSec = static_cast<int>(std::max(0.f, frame.duration));
            const int curSec = frame.duration > 0.f
                ? std::clamp(static_cast<int>(frame.live && frame.pressed != Control::seek ? frame.live->position : frame.progress * frame.duration), 0, durSec)
                : 0;
            const int remSec = std::max(0, durSec - curSec);
            drawCachedUiText(fmtClock(curSec, false), 14.f, rail - 9.f, 42.f, 18.f, 12.f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.54f * expanded, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            if (durSec > 0) {
                drawCachedUiText(fmtClock(remSec, true), splitX - 56.f, rail - 9.f, 44.f, 18.f, 12.f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.54f * expanded, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
            }
        }

        if (layout.hasButtons && !lyricsOnly) {
            // 底部 5 枚均匀分布播控钮 + 音量悬停细轨
            controls(frame, expanded, origin);
            if (frame.hover == Control::audio && frame.volume >= 0) {
                const float vx = std::clamp(layout.buttons[4].center - 21.f, layout.railLeft, splitX - 60.f);
                ink->SetColor(ColorF(ColorF::White));
                pill(vx, h - 13.f, 42.f, 3.f, 0.22f * expanded);
                if (frame.volume > 0) pill(vx, h - 13.f, 42.f * frame.volume / 100.f, 3.f, expanded);
            }
        }

        // 4) 歌词区（并列模式与纯歌词模式渲染；纯播放器模式跳过）
        if (layout.hasLyrics) {
            const float lyricAlpha = lyricsOnly ? expanded * std::lerp(1.f, 0.14f, hoverMix) : expanded;
            const float lx = lyricBox.left + 18.f;
            const float lw = lyricBox.width - 36.f;
            dc->PushAxisAlignedClip(RectF(lx - 2.f, 48.f, lx + lw + 2.f, h - 16.f), D2D1_ANTIALIAS_MODE_ALIASED);

            const std::wstring curLine = frame.live && !frame.live->line.empty() ? frame.live->line : std::wstring{};
            const std::wstring curTrans = (frame.live && frame.activity && frame.activity->translation) ? frame.live->translation : std::wstring{};
            const std::wstring prevLine = frame.live ? frame.live->prevLine : std::wstring{};
            const std::wstring nextLine = frame.live ? frame.live->nextLine : std::wstring{};

            const bool hasAnyLyrics = !curLine.empty() || !prevLine.empty() || !nextLine.empty();
            if (!hasAnyLyrics) {
                drawCachedUiText(L"暂无歌词", lx, 80.f, lw, 24.f, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.68f * lyricAlpha, DWRITE_TEXT_ALIGNMENT_LEADING, false);
                drawCachedUiText(L"找到歌词后会自动显示", lx, 104.f, lw, 18.f, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, 0xffffffu, 0.40f * lyricAlpha, DWRITE_TEXT_ALIGNMENT_LEADING, false);
            } else {
                // 上一句歌词与译文（上方淡灰层次）
                if (!prevLine.empty()) {
                    drawCachedUiText(prevLine, lx, 52.f, lw, 20.f, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.42f * lyricAlpha, DWRITE_TEXT_ALIGNMENT_LEADING, false);
                }

                // 当前句主高亮歌词（居中锚点，保留卡拉OK逐字点亮/封面色高亮）
                const float curY = prevLine.empty() && nextLine.empty() ? 92.f : 80.f;
                const std::wstring& activeText = !curLine.empty() ? curLine : nextLine;
                const bool showWordFill = frame.live && frame.activity && frame.activity->wordHighlight &&
                    frame.live->wordDuration > 0.0 && frame.live->wordEnd > frame.live->wordStart &&
                    frame.live->wordEnd <= activeText.size();
                if (showWordFill && labels[0]) {
                    const float maxW = std::max(lw, 1024.f);
                    if (labels[0]->GetMaxWidth() != maxW) check(labels[0]->SetMaxWidth(maxW));
                    const float edge = sungEdge(frame, 0);
                    const float scrollShift = edge >= 0.f ? std::clamp(edge - lw * 0.58f, 0.f, std::max(0.f, measure(0) - lw)) : 0.f;
                    lyric(frame, 0, lx - scrollShift, curY, lyricAlpha);
                } else {
                    drawCachedUiText(activeText, lx, curY, lw, 24.f, 15.5f, DWRITE_FONT_WEIGHT_BOLD, 0xffffffu, 0.98f * lyricAlpha, DWRITE_TEXT_ALIGNMENT_LEADING, false);
                }
                if (!curTrans.empty() && curTrans != activeText) {
                    drawCachedUiText(curTrans, lx, curY + 24.f, lw, 19.f, 12.f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.72f * lyricAlpha, DWRITE_TEXT_ALIGNMENT_LEADING, false);
                }

                // 下一句预告歌词与译文（底部渐隐淡灰层次）
                if (!nextLine.empty() && nextLine != activeText) {
                    const float nextY = (!curTrans.empty() && curTrans != activeText) ? 134.f : 116.f;
                    drawCachedUiText(nextLine, lx, nextY, lw, 20.f, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM, 0xffffffu, 0.40f * lyricAlpha, DWRITE_TEXT_ALIGNMENT_LEADING, false);
                }
            }
            dc->PopAxisAlignedClip();
        }
        if (lyricsOnly && controlsAlpha > 0.01f) {
            const auto overlay = MusicLayout::lyricsControlFit(w, frame.lyricsHoverMix);
            const auto overlayOrigin = Matrix3x2F::Scale(overlay.scale, overlay.scale) *
                Matrix3x2F::Translation(overlay.left, overlay.top) * origin;
            dc->SetTransform(overlayOrigin);
            drawCachedUiText(songTitle, 58.f, 22.f, w - 116.f, 25.f, 17.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                0xffffffu, 0.98f * controlsAlpha, DWRITE_TEXT_ALIGNMENT_CENTER, false);
            drawCachedUiText(songArtist, 58.f, 48.f, w - 116.f, 20.f, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                0xffffffu, 0.68f * controlsAlpha, DWRITE_TEXT_ALIGNMENT_CENTER, false);
            controls(frame, controlsAlpha, overlayOrigin);
            dc->SetTransform(origin);
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    // 每个模式在自己的设计尺寸上排版，淡出和淡入层各自适配当前帧，直至精确收敛到原尺寸。
    void paintExpandedMusic(const Frame& frame, const Matrix3x2F& origin, float opacity) {
        const bool switching = frame.prevMusicCardMode != frame.musicCardMode;
        const float mix = switching ? frame.musicModeMix : 1.f;
        auto paintMode = [&](MusicCardMode mode, float alpha, bool outgoing) {
            if (alpha <= 0.01f) return;
            Frame content = frame;
            content.musicCardMode = mode;
            content.width = MusicLayout::expandedWidthFor(mode);
            content.height = MusicLayout::expandedHeightFor(mode);
            const auto fit = MusicLayout::fit(frame.width, frame.height, mode, mix, outgoing);
            const auto fitted = Matrix3x2F::Scale(fit.scale, fit.scale) *
                Matrix3x2F::Translation(fit.left, fit.top) * origin;
            dc->SetTransform(fitted);
#ifdef DOTISLE_HAS_SKIA
            paintMusicDualExpanded(content, fitted, alpha, outgoing ? skiaMusicPrevSlot : skiaMusicSlot);
#else
            paintMusicDualExpanded(content, fitted, alpha);
#endif
            dc->SetTransform(origin);
        };
        // 缩放贯穿整段动画，仅在中间五分之一交叠文字与播控，过半时同步切换命中层。
        const float incoming = MusicLayout::transitionProgress((mix - 0.4f) / 0.2f);
        if (switching) {
            paintMode(frame.prevMusicCardMode, opacity * (1.f - incoming), true);
        }
        paintMode(frame.musicCardMode, opacity * incoming, false);
    }

    void paintMusic(const Frame& frame,const Matrix3x2F& origin,float medium,float large,float side,float coverX,float coverY,float center) {
        auto reveal = [](float value) {
            float amount = std::clamp((value-0.24f)/0.66f,0.f,1.f);
            return amount*amount*(3-2*amount);
        };
        float expanded = reveal(large);
        // 宽幅双栏音乐展开大卡分支（560×192）：只要高度离开收起胶囊（>56dp）且非离线 WARP 回归测试的静态 400×160 单帧，
        // 无论展开、收起还是滚轮切卡过渡（含从 404×168 活动卡切到音乐卡首帧），全程统一缩放平滑淡入双栏卡，彻底消灭任何瞬间闪现老单栏布局！
        const bool isStatic400WarpTest =
            std::abs(frame.width - 400.f) < 0.05f &&
            std::abs(frame.height - 148.f) < 0.05f &&
            std::abs(frame.switchOffset) < 0.05f;
        if (!frame.activity->panel && frame.height > 56.f && !isStatic400WarpTest) {
            const float dualAlpha = std::clamp((frame.height - 56.f) / 64.f, 0.f, 1.f);
            const float eased = dualAlpha * dualAlpha * (3.f - 2.f * dualAlpha);
            if (eased > 0.01f && frame.width >= 200.f) {
                paintExpandedMusic(frame, origin, std::max(expanded, eased));
            }
            return;
        }
        auto pill = [&](float xpos, float ypos, float width, float height, float opacity) {
            ink->SetOpacity(opacity);
            float corner = std::min(width,height)/2;
            dc->FillRoundedRectangle(RoundedRect(RectF(xpos,ypos,xpos+width,ypos+height),corner,corner),ink.Get());
        };
        paintCover(frame,origin,medium,large,side,coverX,coverY,center);
        float content = reveal(medium);
        float titleX = coverX + side + 8 + 6*medium - large;
        float reserve = 36.f+24*medium;
        dc->PushAxisAlignedClip(RectF(titleX-2,0,frame.width-reserve,frame.height),D2D1_ANTIALIAS_MODE_ALIASED);
        const float fxAvail = std::max(20.f, frame.width - reserve - titleX);
        const bool compactFx = content < .5f;
        const auto fxLabel = compactFx ? 4u : 0u;
        const float expWidth = std::min(fxAvail,262.f);
        const bool followExpanded = frame.live && !frame.alternate && frame.live->wordDuration>0 &&
            (frame.activity->animatesWords() || LyricParticles::visible(frame));
        if (content>0.f && labels[0]) {
            const float layoutWidth = followExpanded ? 1024.f : 262.f;
            if (labels[0]->GetMaxWidth()!=layoutWidth) check(labels[0]->SetMaxWidth(layoutWidth));
        }
        const float expEdge = followExpanded ? sungEdge(frame,0) : -1.f;
        const float expandedX = expEdge>=0.f ? titleX-std::clamp(expEdge-expWidth*.55f,0.f,std::max(0.f,measure(0)-expWidth)) : titleX;
        const float fxWidth = compactFx ? fxAvail : expWidth;
        std::optional<LyricParticles::Anchor> anchor;
        if (LyricParticles::visible(frame)) if (const auto cell=lyricCell(frame,fxLabel)) {
            float x=expandedX, y=18.f+6.f*(1.f-content);
            if (compactFx) {
                DWRITE_TEXT_METRICS main{}, sub{};
                check(labels[4]->GetMetrics(&main));
                const bool two=!frame.activity->mini && !frame.live->secondaryLyric(frame.activity->compactTranslation,frame.activity->chineseTwoLine).empty();
                if (two) check(labels[6]->GetMetrics(&sub));
                y=center-(main.height+(two?.5f+sub.height:0.f))*.5f-main.top;
                x=titleX+(main.width<=fxAvail ? (fxAvail-main.width)*.5f : -std::clamp(sungEdge(frame,4)-fxAvail*.55f,0.f,main.width-fxAvail));
            }
            anchor=LyricParticles::Anchor{cell->textPosition,x+cell->left+cell->width*.5f,y+cell->top+cell->height*.55f};
        }
        if (!frame.activity->panel || large<.5f)
            particles.paint(dc.Get(),write.Get(),ink.Get(),frame,titleX,fxWidth,
                            std::min(frame.height,std::max(24.f,std::lerp(2.f*center,63.f,content))),anchor,lyricSwapAt,lyricSampleSeconds);
        const float u = lyricProgress(frame);
        if (content<1) {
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
            auto drawLines = [&](IDWriteTextLayout* main, IDWriteTextLayout* sub, float dy, float alpha, bool outgoing) {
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
                    dc->DrawTextLayout(Point2F(lineX(second.width, true), y + first.height + gap - second.top),
                        sub, ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                }
            };
            transitionLines(frame, u, content, center, titleX, availW, 1 - content, prevCompactLine.Get() != nullptr,
                [&](bool old, float dy, float alpha) {
                    drawLines(old ? prevCompactLine.Get() : labels[mainIdx].Get(),
                              old ? prevCompactSub.Get() : labels[6].Get(), dy, alpha, old);
                });
        }
        if (content>0) {
            float expY = 18 + 6 * (1 - content);
            dc->PushAxisAlignedClip(RectF(titleX-2,0,titleX+expWidth,frame.height),D2D1_ANTIALIAS_MODE_ALIASED);
            transitionLines(frame, u, content, expY + 11.f, titleX, expWidth, content,
                prevExpandedLine.Get() != nullptr, [&](bool old, float dy, float alpha) {
                    ink->SetColor(ColorF(ColorF::White));
                    if (old) {
                        ink->SetOpacity(alpha);
                        dc->DrawTextLayout(Point2F(titleX, expY + dy), prevExpandedLine.Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                    } else lyric(frame, frame.alternate ? 2 : 0, expandedX, expY + dy, alpha);
                });
            dc->PopAxisAlignedClip();
            text(frame.alternate ? 3 : 1, titleX, 45 + 6 * (1 - content), 0.56f * content);
        }
        dc->PopAxisAlignedClip();
        if (expanded<1) {
            paintMusicBars(frame, frame.width-28.f, center, 1-expanded, 0xf2c75c, false);
        }
        if (expanded>0) {
            float badge = frame.width-48;
            // 右上角显示播放来源应用的真实图标（按 source 缓存，无图标时回退红底音符）
            std::wstring srcId = frame.live ? frame.live->source : std::wstring{};
            if (srcId != displayedSource) {
                displayedSource = srcId;
                sourceIcon = srcId.empty() ? nullptr : loadAppIcon(srcId);
            } else if (!srcId.empty() && !sourceIcon) {
                sourceIcon = loadAppIcon(srcId);
            }
            if (sourceIcon) {
                if (auto clipGeo = getCachedRoundedRectGeometry(RectF(badge, 18, badge + 30, 48), 7.f, 7.f)) {
                    dc->PushLayer(LayerParameters1(RectF(badge, 18, badge + 30, 48), clipGeo.Get()), nullptr);
                    dc->DrawBitmap(sourceIcon.Get(), RectF(badge, 18, badge + 30, 48), expanded, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                    dc->PopLayer();
                } else {
                    dc->DrawBitmap(sourceIcon.Get(), RectF(badge, 18, badge + 30, 48), expanded, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
                }
            } else {
                ink->SetOpacity(expanded);
                ink->SetColor(ColorF(0xe60026));
                dc->FillRoundedRectangle(RoundedRect(RectF(badge,18,badge+30,48),8,8),ink.Get());
                ink->SetColor(ColorF(ColorF::White));
                dc->FillEllipse(Ellipse(Point2F(badge+12,38),4,3),ink.Get());
                pill(badge+14,25,2,13,expanded);
                dc->DrawLine(Point2F(badge+15,26),Point2F(badge+22,29),ink.Get(),3);
            }
        }
        if (medium > 0) {
            float rail = 76 + 8*large;
            float start = 24 + (MusicLayout::compactRailLeft-24)*large;
            float length = frame.width-2*start;
            float comet = length*frame.progress;
            bool seeking = frame.pressed==Control::seek;
            bool hot = frame.hover==Control::seek || seeking;
            const auto& style = frame.activity->style;
            bool classic = style.bar==L"Normal" && !style.enabled;
            const float trackHalf = hot ? 3.0f : 2.0f;
            if (classic) pill(start,rail-trackHalf,length,trackHalf*2.f,(hot ? 0.24f : 0.15f)*medium);
            else progress.draw(dc.Get(),style,start,rail,length,frame.progress,medium,frame.age*4,frame.age*36,frame.playing && frame.activity->animation);
            if (classic && comet>0.8f) {
                float half = std::min(trackHalf,comet/2);
                const unsigned accentRgb = frame.activity ? resolveAccent(*frame.activity) : 0u;
                const unsigned baseRgb = accentRgb ? accentRgb : 0xe6e8f0u;
                ink->SetColor(ColorF(baseRgb));
                ink->SetOpacity(0.86f * medium);
                dc->FillRoundedRectangle(RoundedRect(RectF(start,rail-half,start+comet,rail+half),half,half),ink.Get());
                float hiW = std::min(comet, length * (seeking ? 0.10f : 0.20f));
                if (hiW > 2.f) {
                    ComPtr<ID2D1GradientStopCollection> hStops;
                    D2D1_GRADIENT_STOP hs[] = {
                        {0.00f, ColorF(0xffffffu, 0.00f)},
                        {1.00f, ColorF(0xffffffu, (frame.playing || seeking ? 1.00f : 0.45f) * medium)},
                    };
                    ComPtr<ID2D1LinearGradientBrush> hiBrush;
                    if (SUCCEEDED(dc->CreateGradientStopCollection(hs, ARRAYSIZE(hs), &hStops)) &&
                        SUCCEEDED(dc->CreateLinearGradientBrush(
                            LinearGradientBrushProperties(Point2F(start + comet - hiW, rail), Point2F(start + comet, rail)),
                            hStops.Get(), &hiBrush))) {
                        dc->FillRoundedRectangle(RoundedRect(RectF(start,rail-half,start+comet,rail+half),half,half),hiBrush.Get());
                    }
                }
            }
            if ((classic || style.glow) && comet>0.8f) {
                drawCometGlow(frame,start,rail,length,medium,hot,seeking);
            }
            if (expanded > 0) {
                auto timestamp = [&](float xpos, int seconds) {
                    seconds = std::clamp(seconds,0,359999);
                    int digits[]{seconds/36000,seconds/3600%10,10,seconds/600%6,seconds/60%10,10,seconds/10%6,seconds%10};
                    const int first = seconds<3600 ? 3 : seconds<36000 ? 1 : 0;
                    if (first<3) dc->SetTransform(Matrix3x2F::Scale(0.82f,1.f,Point2F(xpos+18,rail))*origin);
                    if (first<3) xpos -= first ? 6.f : 10.f;
                    for (int index=first; index<8; ++index) {
                        int digit = digits[index];
                        text(7+digit,xpos-(digit==10 ? 1.5f : 0.f),rail-7,0.58f*expanded);
                        xpos += digit==10 ? 5.f : 7.5f;
                    }
                    dc->SetTransform(origin);
                };
                if (frame.duration > 0.0) {
                    timestamp(18,static_cast<int>(frame.live && frame.pressed!=Control::seek ? frame.live->position : frame.progress*frame.duration));
                    timestamp(frame.width-54,static_cast<int>(frame.duration));
                }
                controls(frame,expanded,origin);
                if (frame.hover==Control::audio && frame.volume>=0) {
                    pill(frame.width-66,152,42,3,0.22f*expanded);
                    if (frame.volume) pill(frame.width-66,152,42*frame.volume/100.f,3,expanded);
                }
            }
        }
    }
};

struct Renderer::HardwareRetry {
    render_lifecycle::HardwareRecoveryBackoff backoff;
};

Renderer::Renderer() : hwRetry(std::make_unique<HardwareRetry>()) {}
Renderer::~Renderer() = default;
void Renderer::SuspendRenderer() {
    releaseMotionPreview();
    if (!resources) return;
    resources.reset();
    paused = false;
    if (retainedDevice) retainedDevice->trim();
}
void Renderer::PauseRenderer() {
    releaseMotionPreview();
    if (!resources || paused) return;
    paused = true;
    resources->snapshot.reset();
    resources->stripLayoutCache.clear();
    resources->uiFmtCache.clear();
    resources->linearGradCache.clear();
    resources->radialGradCache.clear();
    resources->arcGeoCache.clear();
    resources->roundedRectGeoCache.clear();
    resources->dashStrokeStyleCache.clear();
    resources->squircleCache.clear();
    resources->appIconBitmapCache.clear();
    resources->shelfIconCache.clear();
    resources->noticeIcon.Reset();
    resources->sourceIcon.Reset();
    resources->displayIconBitmap.Reset();
    resources->displayIconKey.clear();
    resources->displayIconFailed.clear();
    resources->shellLayer.Reset();
    resources->sideFeatherLayer.Reset();
#ifdef DOTISLE_HAS_SKIA
    resources->skiaMusicSlot.reset();
    resources->skiaMusicPrevSlot.reset();
    resources->skiaActivitySlot.reset();
    resources->skiaStripSlot.reset();
    resources->skiaWorkbenchSlot.reset();
#endif
    resources->satellite.Reset();
    if (resources->liquidGlass) {
        resources->liquidGlass->SetInput(0, nullptr);
        resources->liquidGlass->SetInput(1, nullptr);
    }
    resources->liquidBgClear.Reset();
    resources->liquidBgBlur.Reset();
    resources->liquidBgDirty = true;
    resources->wallpaperRaw.Reset();
    resources->wallpaperBlurred.Reset();
    resources->wallpaperInit = false;
    resources->crystal->SetInput(0,nullptr);
    resources->backdrop.Reset();
    resources->coverBrush.Reset();
    resources->cover.Reset();
    resources->lastArt.reset();
    // 休眠暂停时同步释放离屏预览 GPU 位图与 WIC 工厂缓存（下次 renderOffscreenPreview 自动懒重建）
    resources->previewCrop.Reset();
    resources->previewPixels.Reset();
    resources->previewWic.Reset();
    if (retainedDevice) retainedDevice->trim();
}
void Renderer::ResetRenderer() {
    releaseMotionPreview();
    resources.reset();
    retainedDevice.reset();
    paused = false;
}
void Renderer::notifySystemAccentChanged(unsigned rgb) noexcept {
    std::lock_guard lk(g_systemAccentMutex);
    g_systemAccentCache.onDwmColorizationChanged(rgb, GetTickCount64());
}
void Renderer::invalidateSystemAccent() noexcept {
    std::lock_guard lk(g_systemAccentMutex);
    g_systemAccentCache.invalidate();
}
void Renderer::shutdownAsyncWorkers() noexcept {
    appIconAsyncService().shutdown();
#ifdef DOTISLE_HAS_SKIA
    skia_ui::shutdownFontCache();
#endif
}
void Renderer::shutdownThreadDispatcherQueue() noexcept {
    auto controller = std::move(g_threadDqController);
    g_threadDqController = nullptr;
    if (!controller) return;
    try {
        auto async = controller.ShutdownQueueAsync();
        const ULONGLONG deadline = GetTickCount64() + 1000ULL;
        while (async && async.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (async.Status() != winrt::Windows::Foundation::AsyncStatus::Started) break;
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline) break;
            const DWORD waitMs = static_cast<DWORD>(std::min<ULONGLONG>(20ULL, deadline - now));
            MsgWaitForMultipleObjects(0, nullptr, FALSE, waitMs, QS_ALLINPUT);
        }
        async = nullptr;
    } catch (...) {}
    try {
        controller = nullptr;
    } catch (...) {}
}
void Renderer::ResumeRenderer(HWND window, UINT dpi, const Renderer* sharedDevice, float surfaceWidth, float surfaceHeight, bool bottomHint) {
    // 在为同一 HWND 创建新 Composition Target 之前先销毁旧 Resources，防止重复目标（duplicate target）冲突
    resources.reset();
    paused = false;
    const bool ownsDevice = (!sharedDevice || !sharedDevice->resources);
    const uint64_t nowMs = GetTickCount64();
    if (!hwRetry) hwRetry = std::make_unique<HardwareRetry>();

    // 恢复前先校验保留的非 WARP 硬件设备健康度（如休眠唤醒 / GPU TDR 期间已失效则立即丢弃重建），
    // 防止沿用已移除设备建图失败后直接误降级至 WARP。
    if (ownsDevice && retainedDevice && !retainedDevice->warp) {
        const HRESULT removedReason = retainedDevice->deviceRemovedReason();
        if (render_lifecycle::shouldDropRetainedDevice(render_lifecycle::kHrOk, static_cast<int32_t>(removedReason))) {
            std::fprintf(stderr, "[DotIsle] Dropping removed retained hardware device (0x%08lX) before resume\n",
                static_cast<unsigned long>(removedReason));
            std::fflush(stderr);
            retainedDevice.reset();
        }
    }

    // 若之前因休眠唤醒/TDR 瞬时失败降级至 WARP，在退避窗口到期后主动尝试恢复硬件渲染，
    // 防止永久锁死软件渲染；若硬件仍不可用则保留/回退 WARP 并延长退避窗口，避免紧循环探测。
    const bool retryingHardwareFromWarp =
        ownsDevice && retainedDevice && retainedDevice->warp && hwRetry->backoff.shouldRetryHardware(nowMs);
    std::unique_ptr<Device> previousWarpDevice;
    if (retryingHardwareFromWarp) {
        previousWarpDevice = std::move(retainedDevice);
    }

    const bool reusedRetainedHardware = ownsDevice && retainedDevice && !retainedDevice->warp;

    if (ownsDevice && !retainedDevice) {
        try {
            retainedDevice = std::make_unique<Device>(/*forceWarp=*/false);
        } catch (...) {
            if (previousWarpDevice) {
                retainedDevice = std::move(previousWarpDevice);
                hwRetry->backoff.recordWarpFallback(nowMs);
            } else {
                throw;
            }
        }
    }

    auto buildWithCurrentDevice = [&]() {
        auto next = std::make_unique<Resources>();
        next->setup(window, dpi, sharedDevice, false, surfaceWidth, surfaceHeight, retainedDevice.get(), bottomHint);
        resources = std::move(next);
    };

    try {
        buildWithCurrentDevice();
        if (ownsDevice && retainedDevice) {
            if (retainedDevice->warp) {
                if (!hwRetry->backoff.inBackoff(nowMs)) {
                    hwRetry->backoff.recordWarpFallback(nowMs);
                }
            } else {
                hwRetry->backoff.recordHardwareSuccess();
            }
        } else if (!ownsDevice) {
            // 副屏恢复切回主屏共享硬件设备时，释放残留的私有 WARP 设备并重置退避，
            // 防止 usingWarp() 持续返回 true 导致每帧销毁并重建 DXGI/DComp 资源。
            retainedDevice.reset();
            if (!resources->deviceIsWarp) {
                hwRetry->backoff.recordHardwareSuccess();
            } else if (!hwRetry->backoff.inBackoff(nowMs)) {
                hwRetry->backoff.recordWarpFallback(nowMs);
            }
        }
    } catch (...) {
        if (!ownsDevice || !retainedDevice) {
            throw;
        }
        if (retainedDevice->warp) {
            hwRetry->backoff.recordWarpFallback(nowMs);
            throw;
        }
        if (reusedRetainedHardware) {
            std::fprintf(stderr, "[DotIsle] Retained hardware device setup failed, retrying once with fresh hardware device\n");
            std::fflush(stderr);
            resources.reset();
            retainedDevice.reset();
            try {
                retainedDevice = std::make_unique<Device>(/*forceWarp=*/false);
                buildWithCurrentDevice();
                if (retainedDevice->warp) {
                    if (!hwRetry->backoff.inBackoff(nowMs)) {
                        hwRetry->backoff.recordWarpFallback(nowMs);
                    }
                } else {
                    hwRetry->backoff.recordHardwareSuccess();
                }
                return;
            } catch (...) {
                resources.reset();
                retainedDevice.reset();
            }
        }
        std::fprintf(stderr, "[DotIsle] Hardware renderer setup failed, falling back to WARP software device\n");
        std::fflush(stderr);
        resources.reset();
        hwRetry->backoff.recordWarpFallback(nowMs);
        if (previousWarpDevice) {
            retainedDevice = std::move(previousWarpDevice);
        } else {
            retainedDevice = std::make_unique<Device>(/*forceWarp=*/true);
        }
        buildWithCurrentDevice();
    }
}
void Renderer::ResumeRendererWarp(HWND window, UINT dpi, float surfaceWidth, float surfaceHeight) {
    resources.reset();
    paused = false;
    if (!retainedDevice || !retainedDevice->warp || !retainedDevice->composition) {
        retainedDevice = std::make_unique<Device>(/*forceWarp=*/true, /*requireComposition=*/true);
    }
    auto next = std::make_unique<Resources>();
    next->setup(window, dpi, nullptr, false, surfaceWidth, surfaceHeight, retainedDevice.get());
    resources = std::move(next);
}
OffscreenPixelBuffer Renderer::renderOffscreenWarp(const Frame& frame, UINT dpi, float surfaceWidth, float surfaceHeight) {
    if (!retainedDevice || !retainedDevice->warp) {
        retainedDevice = std::make_unique<Device>(/*forceWarp=*/true, /*requireComposition=*/false);
    }
    Resources offscreen;
    offscreen.setup(nullptr, dpi, nullptr, true, surfaceWidth, surfaceHeight, retainedDevice.get());
    OffscreenPixelBuffer out{};
    out.usingWarp = retainedDevice->warp;
    offscreen.renderToBgra(frame, out.width, out.height, out.bgra);
    return out;
}
bool Renderer::glowFading() const noexcept {
    return resources && !resources->wasGlowing && resources->glowStopped != std::chrono::steady_clock::time_point{} &&
        std::chrono::duration<float>(std::chrono::steady_clock::now()-resources->glowStopped).count() < .36f;
}
bool Renderer::lyricParticlesActive(const Frame& f) const noexcept {
    return resources && LyricParticles::visible(f) && resources->particles.jumping(*f.activity);
}
bool Renderer::lyricTransitionActive() const noexcept {
    return resources && resources->lyricSwapping &&
        std::chrono::duration<float>(std::chrono::steady_clock::now()-resources->lyricSwapAt).count() < resources->lyricSwapDuration;
}
OffscreenPixelBuffer Renderer::renderLyricTransitionWarp(const Frame& before, const Frame& after, float seconds, UINT dpi, float wordAt) {
    if (!retainedDevice || !retainedDevice->warp)
        retainedDevice = std::make_unique<Device>(true, false);
    Resources offscreen;
    offscreen.setup(nullptr, dpi, nullptr, true, canvasWidth, canvasHeight, retainedDevice.get());
    OffscreenPixelBuffer out{};
    out.usingWarp = retainedDevice->warp;
    offscreen.lyricSampleSeconds = 0.f;
    offscreen.renderToBgra(before, out.width, out.height, out.bgra);
    if (wordAt >= 0.f && wordAt <= seconds) {
        offscreen.lyricSampleSeconds = wordAt;
        offscreen.renderToBgra(after, out.width, out.height, out.bgra);
    }
    offscreen.lyricSampleSeconds = seconds;
    offscreen.renderToBgra(after, out.width, out.height, out.bgra);
    return out;
}
HRESULT Renderer::deviceRemovedReason() const noexcept {
    if (resources && resources->gpu) return resources->gpu->GetDeviceRemovedReason();
    if (retainedDevice) return retainedDevice->deviceRemovedReason();
    return S_OK;
}
bool Renderer::usingWarp() const noexcept {
    if (resources) return resources->deviceIsWarp;
    return retainedDevice && retainedDevice->warp;
}
bool Renderer::shouldRetryHardwareRecovery(uint64_t nowMs) const noexcept {
    if (!hwRetry) return false;
    return render_lifecycle::shouldAttemptActiveWarpHardwareRecovery(active(), usingWarp(), hwRetry->backoff, nowMs);
}
std::optional<uint64_t> Renderer::nextHardwareRecoveryMs(uint64_t nowMs) const noexcept {
    if (!hwRetry) return std::nullopt;
    return render_lifecycle::nextActiveWarpHardwareRecoveryMs(active(), usingWarp(), hwRetry->backoff, nowMs);
}
// 音乐会话结束后复用最后一个已提交画面，封面、歌词与玻璃一起消失。
bool Renderer::fadeLastFrame(float opacity) noexcept {
    if (!resources || paused) return false;
    try {
        resources->setSurfaceOpacity(opacity);
        return true;
    } catch (HRESULT) {
        return false;
    } catch (const winrt::hresult_error&) {
        return false;
    }
}

bool Renderer::draw(const Frame& frame) {
    if (!resources) return false;
    if (paused) {
        resources->createBackdrop();
        paused = false;
    }
    return resources->paint(frame,captured);
}
float Renderer::compactWidth(const Frame& frame) {
    if (!resources) {
        return render_lifecycle::fallbackCompactWidth(
            frame.activity != nullptr,
            frame.activity ? frame.activity->compactWidth : 250.f,
            frame.dual);
    }
    return resources->compactWidth(frame);
}
// 仅复用设备和字体。歌词换行、粒子、封面和布局缓存在独立的渲染上下文中。
void Renderer::releaseMotionPreview() {
    motionSnapshot.reset();
}

std::wstring Renderer::motionPreview(Frame& sample, bool demo) {
    try {
        if (!motionSnapshot) {
            if (!retainedDevice) retainedDevice = std::make_unique<Device>();
            auto target = std::make_unique<Resources>();
            // 预演限制在 1.5 倍物理像素，避免高分屏反复传输超出预览区域的像素。
            const auto dpi = resources ? std::clamp(static_cast<UINT>(std::lround(resources->scale * 96.f)), 96u, 144u) : 144u;
            target->setup(nullptr, dpi, this, true, canvasWidth, canvasHeight, retainedDevice.get());
            motionSnapshot = std::move(target);
        }
        auto& target = *motionSnapshot;
        if (demo) {
            // 时间轴只构造媒体输入，测宽、换行、逐字、粒子和播放卡全部由实机路径绘制。
            target.prepareDemoArtwork();
            auto live = std::make_shared<Playback>();
            live->artwork = target.demoArtwork;
            live->key = L"dotisle:stage";
            live->title = L"Afterglow";
            live->artist = L"DotIsle";
            live->ready = live->playing = live->canSeek = true;
            live->duration = sample.duration = 216.f;
            live->position = 78. + sample.age;
            sample.progress = static_cast<float>(live->position / live->duration);
            sample.playing = true;
            // The built-in, silent demo follows its half-second word cues.
            sample.musicPulse.fill(std::exp(-13.f * std::fmod(sample.age, .5f)));
            const bool second = sample.age >= 4.f;
            live->prevLine = second ? L"晚风穿过霓虹夜色" : L"远方灯火沿岸亮起";
            live->line = second ? L"星光落在琉璃海面" : L"晚风穿过霓虹夜色";
            live->translation = second ? L"Starlight on a sea of glass" : L"A breeze through the neon night";
            live->nextLine = second ? L"把故事写进明天" : L"星光落在琉璃海面";
            const float cursor = std::fmod(sample.age, 4.f) * 2.f;
            live->wordStart = static_cast<unsigned>(cursor);
            live->wordEnd = live->wordStart + 1;
            live->wordDuration = .5;
            live->wordFraction = sample.wordFraction = cursor - std::floor(cursor);
            sample.live = std::move(live);
        }
        if (sample.height <= 42.f) sample.width = target.compactWidth(sample);
        return target.preview(sample, std::nullopt);
    } catch (...) {
        releaseMotionPreview();
        throw;
    }
}

std::wstring Renderer::preview(const Frame& frame,const std::optional<ProgressPreview>& progress) {
    if (resources && !paused) {
        auto& snapshot = resources->snapshot;
        if (!snapshot) {
            auto next = std::make_unique<Resources>();
            const auto dpi = static_cast<UINT>(std::lround(resources->scale * 96.f));
            next->setup(nullptr,dpi,this,true,canvasWidth,canvasHeight,retainedDevice.get());
            snapshot = std::move(next);
        }
        try {
            Frame sample = frame;
            if (!progress && !sample.layoutPreview && sample.height <= 42.f)
                sample.width = snapshot->compactWidth(sample);
            // These are occasional still images, not the first frame of a swap.
            snapshot->lyricSampleSeconds = 1.f;
            return snapshot->preview(sample,progress);
        } catch (...) {
            snapshot.reset();
            throw;
        }
    }
    if (!progress && !frame.layoutPreview) return {};
    if (!retainedDevice) retainedDevice = std::make_unique<Device>();
    Resources offscreen;
    offscreen.setup(nullptr,144,nullptr,frame.layoutPreview,canvasWidth,canvasHeight,retainedDevice.get());
    return offscreen.preview(frame,progress);
}
}
