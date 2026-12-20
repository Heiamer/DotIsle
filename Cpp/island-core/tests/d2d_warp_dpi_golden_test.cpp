#include "renderer.h"
#include <objbase.h>
#include <wincrypt.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;
using namespace island;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        throw std::runtime_error(message);
    }
}

struct ComApartmentGuard {
    bool initialized = false;

    ComApartmentGuard() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(hr)) {
            initialized = true;
        } else if (hr != RPC_E_CHANGED_MODE) {
            expect(false, "CoInitializeEx(COINIT_APARTMENTTHREADED) failed");
        }
    }

    ~ComApartmentGuard() {
        if (initialized) CoUninitialize();
    }
};

struct WindowClassGuard {
    std::wstring className;
    HINSTANCE instance = nullptr;

    explicit WindowClassGuard(const wchar_t* clsName) : className(clsName), instance(GetModuleHandleW(nullptr)) {
        WNDCLASSW wc{};
        wc.hInstance = instance;
        wc.lpfnWndProc = DefWindowProcW;
        wc.lpszClassName = className.c_str();
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            expect(false, "RegisterClassW failed for offscreen D2D/WARP test window");
        }
    }

    WindowClassGuard(const WindowClassGuard&) = delete;
    WindowClassGuard& operator=(const WindowClassGuard&) = delete;

    ~WindowClassGuard() {
        if (!className.empty() && instance) {
            UnregisterClassW(className.c_str(), instance);
        }
    }
};

struct ScopedHwnd {
    HWND hwnd = nullptr;

    ScopedHwnd() = default;
    explicit ScopedHwnd(const WindowClassGuard& wc) { recreate(wc); }

    ScopedHwnd(const ScopedHwnd&) = delete;
    ScopedHwnd& operator=(const ScopedHwnd&) = delete;

    void recreate(const WindowClassGuard& wc) {
        reset();
        hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.className.c_str(),
                               L"DotIsle D2D WARP DPI Test", WS_POPUP, 0, 0, static_cast<int>(canvasWidth),
                               static_cast<int>(canvasHeight), nullptr, nullptr, wc.instance, nullptr);
        expect(hwnd != nullptr, "CreateWindowExW failed for offscreen D2D/WARP test window");
    }

    void reset() {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }

    ~ScopedHwnd() { reset(); }
};

void drainThreadMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

struct DecodedImage {
    UINT width = 0;
    UINT height = 0;
    std::vector<BYTE> pixels; // 32bpp PBGRA
};

struct PixelMetrics {
    UINT width = 0;
    UINT height = 0;
    size_t totalPixels = 0;
    size_t nonTransparentPixels = 0;
    size_t nonZeroRgbPixels = 0;
    size_t capsuleCoreTotal = 0;
    size_t capsuleCoreAlpha = 0;
    size_t capsuleInteriorTotal = 0;
    size_t foregroundBrightPixels = 0;
    UINT minX = 0;
    UINT maxX = 0;
    UINT minY = 0;
    UINT maxY = 0;
    bool hasBounds = false;

    double nonTransparentRatio() const {
        return totalPixels > 0 ? static_cast<double>(nonTransparentPixels) / static_cast<double>(totalPixels) : 0.0;
    }

    double nonZeroRgbRatio() const {
        return totalPixels > 0 ? static_cast<double>(nonZeroRgbPixels) / static_cast<double>(totalPixels) : 0.0;
    }

    double capsuleCoreAlphaRatio() const {
        return capsuleCoreTotal > 0 ? static_cast<double>(capsuleCoreAlpha) / static_cast<double>(capsuleCoreTotal)
                                    : 0.0;
    }

    double foregroundBrightRatio() const {
        return capsuleInteriorTotal > 0
                   ? static_cast<double>(foregroundBrightPixels) / static_cast<double>(capsuleInteriorTotal)
                   : 0.0;
    }
};

DecodedImage decodeBase64Png(const std::wstring& pngB64) {
    expect(!pngB64.empty(), "Renderer::preview returned empty Base64 PNG");

    DWORD binarySize = 0;
    expect(CryptStringToBinaryW(pngB64.c_str(), static_cast<DWORD>(pngB64.size()), CRYPT_STRING_BASE64, nullptr,
                                &binarySize, nullptr, nullptr) != FALSE &&
               binarySize > 8,
           "Base64 PNG size query failed");

    std::vector<BYTE> pngBytes(binarySize);
    expect(CryptStringToBinaryW(pngB64.c_str(), static_cast<DWORD>(pngB64.size()), CRYPT_STRING_BASE64, pngBytes.data(),
                                &binarySize, nullptr, nullptr) != FALSE,
           "Base64 PNG decode failed");
    pngBytes.resize(binarySize);
    expect(pngBytes[0] == 0x89 && pngBytes[1] == 'P' && pngBytes[2] == 'N' && pngBytes[3] == 'G',
           "Decoded preview does not have a valid PNG header");

    ComPtr<IWICImagingFactory> wic;
    expect(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))),
           "WIC factory creation failed");

    ComPtr<IStream> stream;
    expect(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)), "WIC memory stream creation failed");
    ULONG written = 0;
    expect(SUCCEEDED(stream->Write(pngBytes.data(), static_cast<ULONG>(pngBytes.size()), &written)) &&
               written == pngBytes.size(),
           "Writing PNG bytes to memory stream failed");
    LARGE_INTEGER zero{};
    expect(SUCCEEDED(stream->Seek(zero, STREAM_SEEK_SET, nullptr)), "Rewinding PNG stream failed");

    ComPtr<IWICBitmapDecoder> decoder;
    expect(SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)),
           "WIC PNG decoder creation failed");
    ComPtr<IWICBitmapFrameDecode> frameDecode;
    expect(SUCCEEDED(decoder->GetFrame(0, &frameDecode)), "WIC PNG frame 0 decode failed");
    ComPtr<IWICFormatConverter> converter;
    expect(SUCCEEDED(wic->CreateFormatConverter(&converter)), "WIC format converter creation failed");
    expect(SUCCEEDED(converter->Initialize(frameDecode.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                           nullptr, 0.0, WICBitmapPaletteTypeCustom)),
           "WIC format converter initialization failed");

    DecodedImage out;
    expect(SUCCEEDED(converter->GetSize(&out.width, &out.height)), "WIC GetSize failed");
    expect(out.width > 0 && out.height > 0 && out.width <= 8192 && out.height <= 8192,
           "Decoded PNG dimensions must be non-zero and free of overflow");

    const uint64_t expectedBytes = static_cast<uint64_t>(out.width) * static_cast<uint64_t>(out.height) * 4ull;
    expect(expectedBytes > 0 && expectedBytes <= 64ull * 1024ull * 1024ull, "Decoded pixel buffer size overflow");
    const UINT stride = out.width * 4u;
    out.pixels.resize(static_cast<size_t>(expectedBytes));
    expect(SUCCEEDED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(out.pixels.size()), out.pixels.data())),
           "WIC CopyPixels readback failed");
    return out;
}

PixelMetrics analyzeImage(const DecodedImage& img, const Frame& frame, UINT dpi) {
    PixelMetrics m;
    m.width = img.width;
    m.height = img.height;
    m.totalPixels = static_cast<size_t>(img.width) * static_cast<size_t>(img.height);
    m.minX = img.width;
    m.minY = img.height;

    const double scale = static_cast<double>(dpi) / 96.0;
    const double padPx = static_cast<double>(layoutPadding) * scale;
    const double capW = static_cast<double>(frame.width) * scale;
    const double capH = static_cast<double>(frame.height) * scale;

    const UINT capLeft = static_cast<UINT>(std::clamp(std::floor(padPx), 0.0, static_cast<double>(img.width)));
    const UINT capRight = static_cast<UINT>(std::clamp(std::ceil(padPx + capW), 0.0, static_cast<double>(img.width)));
    const UINT capTop = static_cast<UINT>(std::clamp(std::floor(padPx), 0.0, static_cast<double>(img.height)));
    const UINT capBottom = static_cast<UINT>(std::clamp(std::ceil(padPx + capH), 0.0, static_cast<double>(img.height)));

    const UINT coreLeft =
        static_cast<UINT>(std::clamp(std::floor(padPx + capW * 0.25), 0.0, static_cast<double>(img.width)));
    const UINT coreRight =
        static_cast<UINT>(std::clamp(std::ceil(padPx + capW * 0.75), 0.0, static_cast<double>(img.width)));
    const UINT coreTop =
        static_cast<UINT>(std::clamp(std::floor(padPx + capH * 0.30), 0.0, static_cast<double>(img.height)));
    const UINT coreBottom =
        static_cast<UINT>(std::clamp(std::ceil(padPx + capH * 0.70), 0.0, static_cast<double>(img.height)));

    for (UINT y = 0; y < img.height; ++y) {
        const size_t rowBase = static_cast<size_t>(y) * static_cast<size_t>(img.width) * 4u;
        for (UINT x = 0; x < img.width; ++x) {
            const size_t idx = rowBase + static_cast<size_t>(x) * 4u;
            const BYTE b = img.pixels[idx + 0];
            const BYTE g = img.pixels[idx + 1];
            const BYTE r = img.pixels[idx + 2];
            const BYTE a = img.pixels[idx + 3];

            if (a > 0) {
                ++m.nonTransparentPixels;
                m.hasBounds = true;
                m.minX = std::min(m.minX, x);
                m.maxX = std::max(m.maxX, x);
                m.minY = std::min(m.minY, y);
                m.maxY = std::max(m.maxY, y);
                if (r > 0 || g > 0 || b > 0) {
                    ++m.nonZeroRgbPixels;
                }
            }

            if (x >= coreLeft && x < coreRight && y >= coreTop && y < coreBottom) {
                ++m.capsuleCoreTotal;
                if (a >= 128) ++m.capsuleCoreAlpha;
            }

            if (x >= capLeft && x < capRight && y >= capTop && y < capBottom) {
                ++m.capsuleInteriorTotal;
                if (a >= 128 && (r >= 96 || g >= 96 || b >= 96)) {
                    ++m.foregroundBrightPixels;
                }
            }
        }
    }
    return m;
}

double computeMeanAbsoluteError(const DecodedImage& a, const DecodedImage& b) {
    expect(a.width == b.width && a.height == b.height && a.pixels.size() == b.pixels.size(),
           "Golden comparison requires matching image dimensions");
    if (a.pixels.empty()) return 0.0;
    uint64_t diffSum = 0;
    for (size_t i = 0; i < a.pixels.size(); ++i) {
        const int d = static_cast<int>(a.pixels[i]) - static_cast<int>(b.pixels[i]);
        diffSum += static_cast<uint64_t>(d < 0 ? -d : d);
    }
    return static_cast<double>(diffSum) / static_cast<double>(a.pixels.size());
}

Frame makeNoticeFrame() {
    auto activity = std::make_shared<Activity>();
    activity->card = Card::notice;
    activity->title = L"DotIsle DPI Gate";
    activity->detail = L"D2D WARP 100/150/200% regression";
    activity->value = L"482910";
    activity->animation = false;
    activity->musicGlow = false;
    activity->opacity = 1.f;

    Frame frame;
    frame.activity = activity;
    frame.layoutPreview = true;
    frame.width = 400.f;
    frame.height = 92.f;
    frame.radius = 28.f;
    frame.posY = top;
    frame.age = 0.f;
    frame.rippleAge = 2.f;
    return frame;
}

Frame makeCompactTimerFrame() {
    auto activity = std::make_shared<Activity>();
    activity->card = Card::timer;
    activity->title = L"Focus";
    activity->value = L"25:00";
    activity->running = true;
    activity->progress = 0.65f;
    activity->animation = false;
    activity->timerGlow = false;
    activity->opacity = 1.f;

    Frame frame;
    frame.activity = activity;
    frame.layoutPreview = true;
    frame.width = 260.f;
    frame.height = 42.f;
    frame.radius = 21.f;
    frame.posY = top;
    frame.age = 0.f;
    frame.rippleAge = 2.f;
    return frame;
}

void verifyStateAcrossDpis(const char* stateName, const Frame& frame, const WindowClassGuard& wc) {
    constexpr std::array<UINT, 3> kDpis{96u, 144u, 192u};
    const UINT expectedW100 = static_cast<UINT>(std::ceil(frame.width + 2.f * layoutPadding));
    const UINT expectedH100 = static_cast<UINT>(std::ceil(frame.height + 2.f * layoutPadding));

    // Declare ScopedHwnd before Renderer so Renderer releases DirectComposition targets before DestroyWindow on unwind.
    ScopedHwnd window;
    Renderer renderer;
    DecodedImage golden100;
    PixelMetrics metrics100;

    const auto resumeOnFreshWindow = [&](UINT dpi) {
        if (renderer.active()) {
            renderer.SuspendRenderer();
        }
        window.reset();
        drainThreadMessages();
        window.recreate(wc);
        renderer.ResumeRenderer(window.hwnd, dpi);
    };

    for (UINT dpi : kDpis) {
        resumeOnFreshWindow(dpi);
        expect(renderer.active(),
               std::string(stateName) + ": ResumeRenderer must activate resources at DPI " + std::to_string(dpi));

        // Exercise real swap-chain draw path to verify zero D2DERR_RECREATE_TARGET crashes.
        (void)renderer.draw(frame);

        const std::wstring pngB64 = renderer.preview(frame, std::nullopt);
        DecodedImage img = decodeBase64Png(pngB64);

        const double scale = static_cast<double>(dpi) / 96.0;
        const UINT expectedW = static_cast<UINT>(std::ceil(static_cast<double>(expectedW100) * scale));
        const UINT expectedH = static_cast<UINT>(std::ceil(static_cast<double>(expectedH100) * scale));

        expect(img.width == expectedW && img.height == expectedH,
               std::string(stateName) + ": physical size mismatch at DPI " + std::to_string(dpi) + " (got " +
                   std::to_string(img.width) + "x" + std::to_string(img.height) + ", expected " +
                   std::to_string(expectedW) + "x" + std::to_string(expectedH) + ")");

        if (dpi == 144u) {
            expect(img.width * 2u == expectedW100 * 3u && img.height * 2u == expectedH100 * 3u,
                   std::string(stateName) + ": 150% DPI dimensions must strictly scale 1.5x");
        } else if (dpi == 192u) {
            expect(img.width == expectedW100 * 2u && img.height == expectedH100 * 2u,
                   std::string(stateName) + ": 200% DPI dimensions must strictly scale 2.0x");
        }

        const PixelMetrics m = analyzeImage(img, frame, dpi);
        std::cout << "[METRIC] " << stateName << " dpi=" << dpi << " size=" << m.width << "x" << m.height
                  << " alphaRatio=" << std::fixed << std::setprecision(4) << m.nonTransparentRatio()
                  << " rgbRatio=" << m.nonZeroRgbRatio() << " coreAlpha=" << m.capsuleCoreAlphaRatio()
                  << " fgBright=" << m.foregroundBrightRatio() << " bounds=(" << m.minX << "," << m.minY << ")-("
                  << m.maxX << "," << m.maxY << ")\n";

        expect(m.hasBounds, std::string(stateName) + ": rendered image must have non-transparent bounds");
        expect(m.nonTransparentRatio() >= 0.25 && m.nonTransparentRatio() <= 0.95,
               std::string(stateName) + ": non-transparent pixel ratio out of expected [0.25, 0.95] range at DPI " +
                   std::to_string(dpi));
        expect(m.nonZeroRgbRatio() >= 0.01 && m.nonZeroRgbPixels >= 200u,
               std::string(stateName) + ": non-zero RGB pixel ratio must be >= 0.01 (>=200px) at DPI " +
                   std::to_string(dpi));
        expect(m.capsuleCoreAlphaRatio() >= 0.85,
               std::string(stateName) + ": capsule core alpha coverage must be >= 0.85 at DPI " + std::to_string(dpi));
        expect(m.foregroundBrightRatio() >= 0.005,
               std::string(stateName) + ": foreground text/icon bright pixel ratio must be >= 0.005 at DPI " +
                   std::to_string(dpi));

        if (dpi == 96u) {
            golden100 = std::move(img);
            metrics100 = m;
        } else {
            expect(std::abs(m.nonTransparentRatio() - metrics100.nonTransparentRatio()) <= 0.12,
                   std::string(stateName) + ": non-transparent ratio drifted excessively across DPI " +
                       std::to_string(dpi));
        }
    }

    // Exercise Pause -> draw (backdrop rebuild on existing target) -> Suspend -> Resume(144) -> Reset -> Resume(96).
    renderer.PauseRenderer();
    expect(renderer.active(), std::string(stateName) + ": PauseRenderer keeps composition resources active");
    (void)renderer.draw(frame);
    expect(!renderer.preview(frame, std::nullopt).empty(),
           std::string(stateName) + ": preview after PauseRenderer + draw recovery failed");

    renderer.SuspendRenderer();
    expect(!renderer.active(), std::string(stateName) + ": SuspendRenderer must deactivate resources");
    resumeOnFreshWindow(144u);
    expect(renderer.active(), std::string(stateName) + ": ResumeRenderer(144) after SuspendRenderer failed");
    (void)renderer.draw(frame);

    renderer.ResetRenderer();
    expect(!renderer.active(), std::string(stateName) + ": ResetRenderer must release device and resources");
    resumeOnFreshWindow(96u);
    expect(renderer.active(), std::string(stateName) + ": ResumeRenderer(96) after ResetRenderer failed");
    (void)renderer.draw(frame);

    const std::wstring finalB64 = renderer.preview(frame, std::nullopt);
    const DecodedImage final100 = decodeBase64Png(finalB64);
    const PixelMetrics finalMetrics = analyzeImage(final100, frame, 96u);

    expect(final100.width == golden100.width && final100.height == golden100.height,
           std::string(stateName) + ": final 100% frame dimensions must match initial 100% golden frame");

    const double mae = computeMeanAbsoluteError(golden100, final100);
    const double alphaDrift = std::abs(finalMetrics.nonTransparentRatio() - metrics100.nonTransparentRatio());
    const double fgDrift = std::abs(finalMetrics.foregroundBrightRatio() - metrics100.foregroundBrightRatio());
    const auto absDiffU = [](UINT a, UINT b) -> UINT { return a > b ? a - b : b - a; };
    const UINT maxBoundDiff =
        std::max({absDiffU(finalMetrics.minX, metrics100.minX), absDiffU(finalMetrics.maxX, metrics100.maxX),
                  absDiffU(finalMetrics.minY, metrics100.minY), absDiffU(finalMetrics.maxY, metrics100.maxY)});

    std::cout << "[METRIC] " << stateName << " roundtrip(100->150->200->Reset->100) mae=" << std::fixed
              << std::setprecision(4) << mae << " alphaDrift=" << alphaDrift << " fgDrift=" << fgDrift
              << " maxBoundDiff=" << maxBoundDiff << "px\n";

    expect(mae <= 1.5, std::string(stateName) + ": final 100% frame diverged from initial golden baseline (MAE > 1.5)");
    expect(alphaDrift <= 0.005, std::string(stateName) + ": final 100% alpha coverage drifted from golden baseline");
    expect(fgDrift <= 0.005, std::string(stateName) + ": final 100% foreground ratio drifted from golden baseline");
    expect(maxBoundDiff <= 2u, std::string(stateName) + ": final 100% capsule bounds drifted by > 2px");

    renderer.SuspendRenderer();
    window.reset();
    drainThreadMessages();
}

void runTests() {
    WindowClassGuard wc(L"DotIsle.Test.D2dWarpDpiGolden");
    verifyStateAcrossDpis("notice_expanded", makeNoticeFrame(), wc);
    verifyStateAcrossDpis("timer_compact", makeCompactTimerFrame(), wc);
}

} // namespace

int main() {
    try {
        ComApartmentGuard com;
        runTests();
        std::cout << "[PASS] d2d_warp_dpi_golden_test\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[FAIL] d2d_warp_dpi_golden_test exception: " << ex.what() << "\n";
        return 1;
    } catch (HRESULT hr) {
        std::cerr << "[FAIL] d2d_warp_dpi_golden_test HRESULT: 0x" << std::hex << static_cast<unsigned long>(hr)
                  << std::dec << "\n";
        return 1;
    } catch (...) {
        std::cerr << "[FAIL] d2d_warp_dpi_golden_test unknown exception\n";
        return 1;
    }
}
