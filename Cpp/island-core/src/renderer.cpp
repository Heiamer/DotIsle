#include "renderer.h"
#include <initguid.h>
#include "crystal.h"
#include "progress.h"
#include "transport.h"
#include "taskbar.h"
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <dwmapi.h>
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
    ComPtr<ID2D1Effect> crystal;
    ComPtr<ID2D1Bitmap1> cover, backdrop, deviceIcon, noticeIcon, sourceIcon, satellite;
    DeviceKind displayedDevice = DeviceKind::none;
    std::wstring displayedNoticeId, displayedSource;
    ComPtr<ID2D1BitmapBrush1> coverBrush;
    ComPtr<ID2D1SolidColorBrush> ink;
    ComPtr<ID2D1PathGeometry> triangle, heart, speaker;
    ComPtr<ID2D1RadialGradientBrush> mist;
    ComPtr<ID2D1RadialGradientBrush> cometOuterBrush, cometCoreBrush;
    unsigned cometAccentKey = 0xffffffffu;
    struct SquircleSlot { float l = 0, t = 0, r = 0, b = 0, rad = -1; ComPtr<ID2D1PathGeometry> geo; };
    std::array<SquircleSlot, 2> squircleCache;
    ComPtr<ID2D1LinearGradientBrush> fill;
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteFontCollection1> collection;
    ProgressPainter progress;
    TransportPainter transport;
    std::array<ComPtr<IDWriteTextLayout>, 96> labels;
    std::array<std::wstring,96> cached;
    ComPtr<IDWriteTextLayout> prevCompactLine, prevCompactSub, prevExpandedLine;
    std::chrono::steady_clock::time_point lyricSwapAt{};
    bool lyricSwapping = false;
    std::optional<PanelGeometry> cachedPanel;
    std::shared_ptr<const Artwork> lastArt;
    std::wstring primary, lastTitle, lastArtist, lastTranslation;
    float compactFont = 14, secondFont = 0, measuredLine = 0, miniFont = 0, measuredMini = 0;
    bool hasLyrics = false, liveLabels = false;
    float scale;
    unsigned extractedAccent = 0xa9e6cd;
    float surfaceW = canvasWidth, surfaceH = canvasHeight;
    fs::path captureDir, demoCover;

    void setup(HWND window, UINT dpi,const Renderer* anchor = nullptr,bool layoutPreview = false,float widthDp = canvasWidth,float heightDp = canvasHeight) {
        surfaceW = widthDp;
        surfaceH = heightDp;
        const float resolution = static_cast<float>(dpi);
        scale = resolution / 96;
        auto create = [&](D3D_DRIVER_TYPE driver) {
            return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr, 0, D3D11_SDK_VERSION, gpu.GetAddressOf(), nullptr, nullptr);
        };
        auto shared = anchor ? anchor->resources.get() : nullptr;
        if (shared) gpu = shared->gpu;
        else if (FAILED(create(D3D_DRIVER_TYPE_HARDWARE))) check(create(D3D_DRIVER_TYPE_WARP));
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
            check(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition)));
            check(composition->CreateTargetForHwnd(window, TRUE, &target));
            check(composition->CreateVisual(&visual));
            check(composition->CreateEffectGroup(&visualEffect));
            check(visual->SetEffect(visualEffect.Get()));
            check(visual->SetContent(chain.Get()));
            if (anchor) {
                check(visual->SetOffsetX(-std::round(104*scale)));
                check(visual->SetOffsetY(-std::round(2*scale)));
            }
            check(target->SetRoot(visual.Get()));
            check(composition->Commit());
        }

        wchar_t path[32768]{};
        GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
        const auto assets = fs::path(path).parent_path() / L"Assets";
        if (GetEnvironmentVariableW(L"DOTISLE_POC_CAPTURE",nullptr,0)) captureDir = assets.parent_path();
        if (shared) {
            write = shared->write;
            collection = shared->collection;
        } else loadFonts(assets / L"Fonts");
        demoCover = assets / L"DemoCover.png";
        props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET;
        check(dc->CreateBitmap(SizeU(desc.Width, desc.Height), nullptr, 0, props, &backdrop));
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

    ~Resources() {
        if (dc) dc->SetTarget(nullptr);
        if (visual) visual->SetContent(nullptr);
        if (target) target->SetRoot(nullptr);
        if (composition) composition->Commit();
    }

    ComPtr<ID2D1Bitmap1> loadBitmap(const fs::path& path,UINT size) {
        ComPtr<IWICImagingFactory> wic;
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
        ComPtr<IWICBitmapDecoder> decoder;
        check(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder));
        ComPtr<IWICBitmapFrameDecode> image;
        check(decoder->GetFrame(0, &image));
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

    void loadFonts(const fs::path& dir) {
        check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5), reinterpret_cast<IUnknown**>(write.GetAddressOf())));
        ComPtr<IDWriteFontSetBuilder1> builder;
        check(write->CreateFontSetBuilder(&builder));
        for (const auto& item : fs::directory_iterator(dir)) {
            const auto name = item.path().filename().wstring();
            if (!(name.starts_with(L"GoogleSansFlex-") && name.ends_with(L".ttf")) && name != L"NotoSansSC.ttf" && name != L"NotoSansJP.ttf") continue;
            ComPtr<IDWriteFontFile> font;
            check(write->CreateFontFileReference(item.path().c_str(), nullptr, &font));
            check(builder->AddFontFile(font.Get()));
        }
        ComPtr<IDWriteFontSet> fonts;
        check(builder->CreateFontSet(&fonts));
        check(write->CreateFontCollectionFromFontSet(fonts.Get(), &collection));
        label(0, L"晚风经过海岸", L"Noto Sans SC", 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(1, L"Afterglow - DotIsle", L"Google Sans Flex", 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        label(2, L"夜の向こう", L"Noto Sans JP", 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(3, L"Nightfall - DotIsle", L"Google Sans Flex", 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        label(4, L"晚风经过海岸", L"Noto Sans SC", 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(5, L"夜の向こう", L"Noto Sans JP", 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        label(26,L"译",L"Noto Sans SC",16,DWRITE_FONT_WEIGHT_SEMI_BOLD,20);
        for (size_t index=0; index<=10; ++index) {
            const wchar_t glyph[]{static_cast<wchar_t>(L'0'+index),0};
            label(7+index,glyph,L"Google Sans Flex",12,DWRITE_FONT_WEIGHT_NORMAL);
            check(labels[7+index]->SetMaxWidth(8));
            check(labels[7+index]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
        }
    }

    void label(size_t index, std::wstring_view text, const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight, float width = 230) {
        ComPtr<IDWriteTextFormat> format;
        check(write->CreateTextFormat(family,collection.Get(),weight,DWRITE_FONT_STYLE_NORMAL,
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

    static const wchar_t* familyOf(std::wstring_view value) {
        for (auto point : value) if (point>=0x3040 && point<=0x30ff) return L"Noto Sans JP";
        for (auto point : value) if (point>=0x2e80) return L"Noto Sans SC";
        return L"Google Sans Flex";
    }

    float measure(unsigned index) {
        DWRITE_TEXT_METRICS metrics{};
        check(labels[index]->GetMetrics(&metrics));
        return metrics.width;
    }

    void updateText(const Frame& frame) {
        const auto& live = *frame.live;
        std::wstring_view line = live.line.empty() ? live.title : live.line;
        if (line.empty()) line = live.failed ? L"音乐模块不可用" : live.ready ? L"暂无播放" : L"正在连接音乐模块";
        auto& card = *frame.activity;
        std::wstring_view subtitle = card.compactTranslation && card.chineseTwoLine && !card.mini && !live.line.empty() ? std::wstring_view(live.translation) : std::wstring_view{};
        float size = subtitle.empty() ? card.fontSize : std::min(card.fontSize,18.f);
        float smaller = std::clamp(card.fontSize*0.74f,9.f,13.f);
        if (primary!=line || compactFont!=size || subtitle!=cached[6] || smaller!=secondFont) {
            // 仅在真正切换歌词行时记录上一句用于平滑垂直滚动过渡（字号微调不触发）
            if (!primary.empty() && primary!=line && card.animation) {
                prevCompactLine = labels[4];
                prevCompactSub = labels[6];
                prevExpandedLine = labels[0];
                lyricSwapAt = std::chrono::steady_clock::now();
                lyricSwapping = true;
            }
            primary = line;
            compactFont = size;
            secondFont = smaller;
            label(0,line,familyOf(line),17.5f,DWRITE_FONT_WEIGHT_SEMI_BOLD,262);
            label(4,line,familyOf(line),compactFont,DWRITE_FONT_WEIGHT_SEMI_BOLD,1024);
            measuredLine = measure(4);
            cached[6] = subtitle;
            if (!subtitle.empty()) {
                label(6,subtitle,familyOf(subtitle),secondFont,DWRITE_FONT_WEIGHT_NORMAL,1024);
                measuredLine = std::max(measuredLine,measure(6));
            } else labels[6].Reset();
        }
        const bool showLyrics = !live.line.empty();
        std::wstring_view translation = frame.activity->translation ? std::wstring_view(live.translation) : std::wstring_view{};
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
            label(1,secondary,familyOf(secondary),13.5f,DWRITE_FONT_WEIGHT_NORMAL,262);
        }
    }

    void prepareMini(const Frame& frame) {
        auto& card = *frame.activity;
        float size = std::clamp(card.fontSize*0.8f,9.f,11.f);
        if (labels[25] && miniFont==size && card.card==Card::music && frame.live && cached[25]==primary) return;
        auto text = card.card!=Card::music ? card.title+L"   "+card.value : frame.live ? primary : frame.alternate ? L"夜の向こう" : L"晚风经过海岸";
        if (labels[25] && miniFont==size && cached[25]==text) return;
        miniFont = size;
        label(25,text,familyOf(text),size,DWRITE_FONT_WEIGHT_SEMI_BOLD,1024);
        measuredMini = measure(25);
        check(labels[25]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
        check(labels[25]->SetMaxHeight(14));
        check(labels[25]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
        cached[25] = std::move(text);
    }

    float compactWidth(const Frame& frame) {
        const auto& card = *frame.activity;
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
        check(dc->CreateBitmap(size,nullptr,0,props,&bitmap));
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
                if (frame.previewGap>0 || frame.layoutPreview) {
                    ComPtr<ID2D1Bitmap1> shifted;
                    if (frame.layoutPreview) size = SizeU(static_cast<UINT>(std::ceil(444*scale)),static_cast<UINT>(std::ceil(208*scale)));
                    check(dc->CreateBitmap(size,nullptr,0,props,&shifted));
                    dc->SetTarget(shifted.Get());
                    dc->BeginDraw();
                    dc->Clear(ColorF(0,0.f));
                    dc->DrawImage(bitmap.Get(),frame.layoutPreview ? Point2F(-18,6) : Point2F(0,std::round(frame.previewGap*scale)/scale));
                    check(dc->EndDraw());
                    bitmap = std::move(shifted);
                }
            }
        } catch (...) { dc->SetDpi(96*scale,96*scale); dc->SetTarget(original.Get()); throw; }
        dc->SetTarget(original.Get());
        ComPtr<ID2D1Bitmap1> pixels;
        props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,bitmap->GetPixelFormat(),96,96);
        check(dc->CreateBitmap(bitmap->GetPixelSize(),nullptr,0,props,&pixels));
        check(pixels->CopyFromBitmap(nullptr,bitmap.Get(),nullptr));
        ComPtr<IWICImagingFactory2> wic;
        check(CoCreateInstance(CLSID_WICImagingFactory2,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic)));
        ComPtr<IStream> stream;
        check(CreateStreamOnHGlobal(nullptr,TRUE,&stream));
        encode(wic.Get(),stream.Get(),pixels.Get());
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
        MusicLayout layout(frame.width,scale);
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
            for (const auto& button : layout.buttons) draw(button,layout.row,1);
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
            label(index,content,familyOf(content),std::min(size,box.height*0.79f),weight,box.width);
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
        HBITMAP hbmp{};
        SIZE sz{96, 96};
        if (FAILED(iconFactory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp)) || !hbmp) return {};
        auto out = bitmapFromHBitmap(hbmp);
        DeleteObject(hbmp);
        return out;
    }

    ComPtr<ID2D1Bitmap1> loadIconFromExePath(const std::wstring& exePath) {
        if (exePath.empty() || !fs::is_regular_file(exePath)) return {};
        if (auto bmp = loadIconFromParsingName(exePath)) return bmp;
        HICON hIcon{};
        if (ExtractIconExW(exePath.c_str(), 0, &hIcon, nullptr, 1) > 0 && hIcon) {
            ComPtr<ID2D1Bitmap1> out;
            try {
                ComPtr<IWICImagingFactory> wic;
                if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
                    ComPtr<IWICBitmap> wicBmp;
                    ComPtr<IWICFormatConverter> conv;
                    if (SUCCEEDED(wic->CreateBitmapFromHICON(hIcon, &wicBmp)) &&
                        SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
                        SUCCEEDED(conv->Initialize(wicBmp.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
                        auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
                        dc->CreateBitmapFromWicBitmap(conv.Get(), &props, &out);
                    }
                }
            } catch (...) {}
            DestroyIcon(hIcon);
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

        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return {};
        std::wstring matchedPath;
        PROCESSENTRY32W pe{sizeof(pe)};
        if (Process32FirstW(snap, &pe)) {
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
                HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
                if (!proc) continue;
                wchar_t buf[MAX_PATH * 2]{};
                DWORD len = ARRAYSIZE(buf);
                if (QueryFullProcessImageNameW(proc, 0, buf, &len) && len > 0) {
                    matchedPath.assign(buf, len);
                }
                CloseHandle(proc);
                if (!matchedPath.empty()) break;
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return matchedPath;
    }

    ComPtr<ID2D1Bitmap1> loadAppIcon(const std::wstring& appId) {
        if (appId.empty()) {
            auto brand = demoCover.parent_path() / L"LyricIsland-v3.png";
            if (fs::is_regular_file(brand)) {
                try { return loadBitmap(brand, 96); } catch (...) {}
            }
            return {};
        }
        // 1. 优先通过 shell:AppsFolder\<AUMID> 提取 UWP / MSIX / 已注册应用的高清图标
        if (auto bmp = loadIconFromParsingName(L"shell:AppsFolder\\" + appId)) return bmp;
        // 2. 若 appId 本身是本地可执行文件路径，直接提取图标
        if (appId.find(L'\\') != std::wstring::npos || appId.find(L'/') != std::wstring::npos) {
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
        const float w = frame.width, h = frame.height;

        // 1. 底部 OSD（240×44 居中胶囊，图标 + 标题 + 状态整组精准居中）
        if (frame.bottom) {
            auto measureSlot = [&](unsigned slot, std::wstring_view text, float size, DWRITE_FONT_WEIGHT weight, float maxW) -> float {
                if (text.empty()) return 0.f;
                std::wstring key = std::wstring(text) + L"|osd|" + std::to_wstring(static_cast<int>(size * 10));
                if (!labels[slot] || cached[slot] != key) {
                    cached[slot] = key;
                    label(slot, text, familyOf(text), size, weight, maxW);
                    check(labels[slot]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING));
                    check(labels[slot]->SetMaxHeight(h));
                    check(labels[slot]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
                }
                return std::min(maxW, measure(slot));
            };
            const float iconW = 24.f, gap = 8.f;
            const float titleW = measureSlot(19, card.title, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 112.f);
            const float valW = measureSlot(21, card.value, 12.f, DWRITE_FONT_WEIGHT_MEDIUM, 76.f);
            const float groupW = iconW + gap + titleW + (valW > 0.f ? gap + valW : 0.f);
            const float startX = std::max(12.f, (w - groupW) * 0.5f);
            const float iconY = (h - iconW) * 0.5f;
            ink->SetColor(ColorF(card.running ? 0x30d158u : 0xffffffu));
            ink->SetOpacity(card.running ? 0.20f : 0.14f);
            dc->FillRoundedRectangle(RoundedRect(RectF(startX, iconY, startX + iconW, iconY + iconW), 7.f, 7.f), ink.Get());
            ink->SetOpacity(1.f);
            auto cc = Point2F(startX + iconW * 0.5f, h * 0.5f);
            dc->DrawEllipse(Ellipse(cc, 6.f, 6.f), ink.Get(), 1.5f);
            if (card.running) dc->FillEllipse(Ellipse(cc, 3.f, 3.f), ink.Get());
            if (labels[19]) {
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(1.f);
                dc->DrawTextLayout(Point2F(startX + iconW + gap, 0.f), labels[19].Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            }
            if (valW > 0.f && labels[21]) {
                ink->SetColor(ColorF(card.running ? 0x30d158u : 0xb8c2d0u));
                ink->SetOpacity(0.95f);
                dc->DrawTextLayout(Point2F(startX + iconW + gap + titleW + gap, 0.f), labels[21].Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            }
            ink->SetColor(ColorF(ColorF::White));
            return;
        }

        // 2. ColorOS 17 / A2 顶部弹窗（404×92 DIP）：左槽 46×46 r=14 图标磁贴
        const float tileX = 18.f, tileSize = 46.f, tileY = (h - tileSize) * 0.5f;
        const bool isDevice = card.device != DeviceKind::none;
        const bool isOtp = !isDevice && card.value.size() >= 4 && card.value.size() <= 8 &&
            std::ranges::all_of(card.value, [](wchar_t c) { return c >= L'0' && c <= L'9'; });
        const bool isSystemOsd = !isDevice && !isOtp && card.detail == L"系统状态";

        if (isSystemOsd) {
            // 1:1 复刻原版紧凑单行系统状态胶囊（220×44，圆角 22）
            const float iSize = std::min(28.f, h - 14.f);
            const float ix = 10.f, iy = (h - iSize) * 0.5f;
            ink->SetColor(ColorF(card.running ? 0x30d158u : 0xffffffu));
            ink->SetOpacity(card.running ? 0.22f : 0.14f);
            dc->FillRoundedRectangle(RoundedRect(RectF(ix, iy, ix + iSize, iy + iSize), iSize * 0.34f, iSize * 0.34f), ink.Get());
            if (card.title.find(L"大写") != std::wstring::npos || card.title.find(L"数字") != std::wstring::npos) {
                std::wstring sym = card.title.find(L"大写") != std::wstring::npos ? L"A" : L"1";
                drawCachedText(44, sym, 14.f, DWRITE_FONT_WEIGHT_BOLD, ix, iy, iSize, iSize,
                    DWRITE_TEXT_ALIGNMENT_CENTER, card.running ? 0x30d158u : 0xd0d7e2u, 1.f, true);
            } else {
                ink->SetColor(ColorF(card.running ? 0x30d158u : 0xd0d7e2u));
                ink->SetOpacity(1.f);
                auto cc = Point2F(ix + iSize * 0.5f, iy + iSize * 0.5f);
                dc->DrawEllipse(Ellipse(cc, 6.f, 6.f), ink.Get(), 1.6f);
                if (card.running) dc->FillEllipse(Ellipse(cc, 3.f, 3.f), ink.Get());
            }
            const float pillW = 54.f, pillH = 22.f;
            const float pillX = w - 10.f - pillW, pillY = (h - pillH) * 0.5f;
            ink->SetColor(ColorF(card.running ? 0x30d158u : 0xffffffu));
            ink->SetOpacity(card.running ? 0.22f : 0.14f);
            dc->FillRoundedRectangle(RoundedRect(RectF(pillX, pillY, pillX + pillW, pillY + pillH), 11.f, 11.f), ink.Get());
            drawCachedText(21, card.value, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, pillX, pillY, pillW, pillH,
                DWRITE_TEXT_ALIGNMENT_CENTER, card.running ? 0x30d158u : 0xd0d7e2u, 1.f, true);

            const float textX = ix + iSize + 10.f;
            const float textW = std::max(56.f, pillX - 8.f - textX);
            drawCachedText(19, card.title, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, textX, 0.f, textW, h,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f, true);
            return;
        }

        if (isDevice) {
            // 1:1 复刻原版紧凑单行设备连接胶囊（276×48，圆角 24）
            const float iSize = std::min(30.f, h - 14.f);
            const float ix = 10.f, iy = (h - iSize) * 0.5f;
            ink->SetColor(ColorF(card.running ? 0x30d158u : 0xffffffu));
            ink->SetOpacity(card.running ? 0.18f : 0.12f);
            dc->FillRoundedRectangle(RoundedRect(RectF(ix, iy, ix + iSize, iy + iSize), iSize * 0.34f, iSize * 0.34f), ink.Get());
            if (deviceIcon) {
                const float pad = 4.f;
                dc->DrawBitmap(deviceIcon.Get(), RectF(ix + pad, iy + pad, ix + iSize - pad, iy + iSize - pad),
                    1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            }
            const float pillW = 56.f, pillH = 22.f;
            const float pillX = w - 10.f - pillW, pillY = (h - pillH) * 0.5f;
            ink->SetColor(ColorF(card.running ? 0x30d158u : 0xffffffu));
            ink->SetOpacity(card.running ? 0.22f : 0.14f);
            dc->FillRoundedRectangle(RoundedRect(RectF(pillX, pillY, pillX + pillW, pillY + pillH), 11.f, 11.f), ink.Get());
            drawCachedText(21, card.value, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, pillX, pillY, pillW, pillH,
                DWRITE_TEXT_ALIGNMENT_CENTER, card.running ? 0x30d158u : 0xd0d7e2u, 1.f, true);

            const float textX = ix + iSize + 10.f;
            const float textW = std::max(72.f, pillX - 8.f - textX);
            if (!card.detail.empty() && h >= 44.f) {
                drawCachedText(19, card.title, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, textX, 6.f, textW, 18.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f);
                drawCachedText(20, card.detail, 10.5f, DWRITE_FONT_WEIGHT_NORMAL, textX, 24.f, textW, 16.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0x9aa4b2u, 0.92f);
            } else {
                drawCachedText(19, card.title, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, textX, 0.f, textW, h,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f, true);
            }
            return;
        }

        if (isOtp) {
            // 验证码弹窗：左槽 46×46 OPPO 蓝磁贴 + 中槽来源/大号验证码 + 右槽 68×34 OPPO 蓝复制药丸
            ink->SetColor(ColorF(0x1f6bffu));
            ink->SetOpacity(0.24f);
            dc->FillRoundedRectangle(RoundedRect(RectF(tileX, tileY, tileX + tileSize, tileY + tileSize), 14.f, 14.f), ink.Get());
            ink->SetColor(ColorF(0x6ea8ffu));
            ink->SetOpacity(1.f);
            auto cc = Point2F(tileX + tileSize * 0.5f, tileY + tileSize * 0.5f);
            dc->DrawRoundedRectangle(RoundedRect(RectF(cc.x - 9.f, cc.y - 7.f, cc.x + 9.f, cc.y + 7.f), 3.f, 3.f), ink.Get(), 1.6f);
            dc->DrawLine(Point2F(cc.x - 5.f, cc.y), Point2F(cc.x + 5.f, cc.y), ink.Get(), 1.6f);

            const float pillW = 68.f, pillH = 34.f;
            const float pillX = w - 18.f - pillW, pillY = (h - pillH) * 0.5f;
            ink->SetColor(ColorF(0x1f6bffu));
            ink->SetOpacity(1.f);
            dc->FillRoundedRectangle(RoundedRect(RectF(pillX, pillY, pillX + pillW, pillY + pillH), 17.f, 17.f), ink.Get());
            drawCachedText(45, L"复制", 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, pillX, pillY, pillW, pillH,
                DWRITE_TEXT_ALIGNMENT_CENTER, 0xffffffu, 1.f);

            const float textX = tileX + tileSize + 14.f;
            const float textW = std::max(80.f, pillX - 12.f - textX);
            drawCachedText(19, card.title, 13.f, DWRITE_FONT_WEIGHT_MEDIUM, textX, 20.f, textW, 20.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xb8c2d0u, 1.f);
            drawCachedText(22, card.value, 22.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, textX, 42.f, textW, 28.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f, true);
            return;
        }

        // 普通通知 / 系统顶部提示弹窗：左槽 46×46 真实应用图标，右槽 36×36 关闭圆钮，中槽标题+时间+正文严格分行分栏零重叠
        if (noticeIcon) {
            ComPtr<ID2D1BitmapBrush1> iconBrush;
            if (SUCCEEDED(dc->CreateBitmapBrush(noticeIcon.Get(), &iconBrush))) {
                auto sz = noticeIcon->GetSize();
                iconBrush->SetTransform(Matrix3x2F::Scale(tileSize / std::max(1.f, sz.width), tileSize / std::max(1.f, sz.height)) *
                    Matrix3x2F::Translation(tileX, tileY));
                dc->FillRoundedRectangle(RoundedRect(RectF(tileX, tileY, tileX + tileSize, tileY + tileSize), 14.f, 14.f), iconBrush.Get());
            }
        } else {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(0.16f);
            dc->FillRoundedRectangle(RoundedRect(RectF(tileX, tileY, tileX + tileSize, tileY + tileSize), 14.f, 14.f), ink.Get());
            std::wstring glyph = card.title.empty() ? L"•" : card.title.substr(0, 1);
            drawCachedText(44, glyph, 20.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tileX, tileY, tileSize, tileSize,
                DWRITE_TEXT_ALIGNMENT_CENTER, 0xffffffu, 0.96f);
        }

        // 右槽：36×36 中性磨砂关闭圆钮（距右缘 18px）
        const float closeSize = 36.f;
        const float closeX = w - 18.f - closeSize, closeY = (h - closeSize) * 0.5f;
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(frame.hover == Control::surface ? 0.22f : 0.16f);
        dc->FillEllipse(Ellipse(Point2F(closeX + closeSize * 0.5f, closeY + closeSize * 0.5f), closeSize * 0.5f, closeSize * 0.5f), ink.Get());
        ink->SetOpacity(0.92f);
        const float cx = closeX + closeSize * 0.5f, cy = closeY + closeSize * 0.5f, arm = 5.2f;
        dc->DrawLine(Point2F(cx - arm, cy - arm), Point2F(cx + arm, cy + arm), ink.Get(), 1.6f);
        dc->DrawLine(Point2F(cx + arm, cy - arm), Point2F(cx - arm, cy + arm), ink.Get(), 1.6f);

        // 中槽：严格限定在 [textX .. closeX - 14]，标题与右侧时间分栏绝不重叠，正文单行截断不换行溢出
        const float textX = tileX + tileSize + 13.f;
        const float bodyW = std::max(80.f, closeX - 14.f - textX);
        const float timeW = card.value.empty() ? 0.f : 48.f;
        const float titleW = card.value.empty() ? bodyW : std::max(60.f, bodyW - timeW - 8.f);
        drawCachedText(19, card.title, 14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, textX, 23.f, titleW, 22.f,
            DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, 1.f);
        if (!card.value.empty()) {
            drawCachedText(21, card.value, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, textX + bodyW - timeW, 24.f, timeW, 20.f,
                DWRITE_TEXT_ALIGNMENT_TRAILING, 0x8d97a6u, 1.f, true);
        }
        drawCachedText(20, card.detail, 13.f, DWRITE_FONT_WEIGHT_NORMAL, textX, 47.f, bodyW, 22.f,
            DWRITE_TEXT_ALIGNMENT_LEADING, 0xd0d7e2u, 0.92f);
        ink->SetColor(ColorF(ColorF::White));
    }

    void drawCachedText(unsigned slot, std::wstring_view content, float size, DWRITE_FONT_WEIGHT weight,
        float x, float y, float w, float h, DWRITE_TEXT_ALIGNMENT align, unsigned rgb, float alpha, bool monoDigits = false) {
        if (content.empty() || alpha <= 0.01f) return;
        std::wstring key = std::wstring(content) + L"|" + std::to_wstring(static_cast<int>(size * 10)) + L"|" +
            std::to_wstring(static_cast<int>(w)) + L"|" + std::to_wstring(static_cast<int>(align));
        if (!labels[slot] || cached[slot] != key) {
            cached[slot] = key;
            const wchar_t* fam = monoDigits || content.find_first_not_of(L"0123456789:.-/% ") == std::wstring_view::npos
                ? L"Google Sans Flex" : familyOf(content);
            label(slot, content, fam, size, weight, std::max(8.f, w));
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
        float sc = pressed ? 0.89f : 1.f;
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
        float opacity, const Matrix3x2F& origin, float fontSize = 13.f) {
        float cx = r.left + r.width * 0.5f, cy = r.top + r.height * 0.5f;
        float sc = pressed ? 0.89f : 1.f;
        dc->SetTransform(Matrix3x2F::Scale(sc, sc, Point2F(cx, cy)) * origin);
        if (isPrimary) {
            ink->SetColor(ColorF(pressed ? 0x1858d6u : hot ? 0x357bffu : 0x1f6bffu));
            ink->SetOpacity(opacity);
        } else {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity((pressed ? 0.30f : hot ? 0.24f : 0.15f) * opacity);
        }
        dc->FillRoundedRectangle(RoundedRect(RectF(r.left, r.top, r.left + r.width, r.top + r.height), r.height * 0.5f, r.height * 0.5f), ink.Get());
        drawCachedText(slot, text, fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, r.left, r.top, r.width, r.height,
            DWRITE_TEXT_ALIGNMENT_CENTER, 0xffffffu, opacity);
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

    void drawTimerRing(float cx, float cy, float radius, float ratio, bool indefinite, float age, float opacity) {
        // 底环 4.6px rgba(255,255,255,0.16)
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(0.16f * opacity);
        dc->DrawEllipse(Ellipse(Point2F(cx, cy), radius, radius), ink.Get(), 4.6f);
        float frac = indefinite ? 0.28f : std::clamp(ratio, 0.f, 0.999f);
        if (frac <= 0.003f) return;
        float startAngle = indefinite ? (std::fmod(age * 0.85f, 1.f) * 2.f * std::numbers::pi_v<float> - std::numbers::pi_v<float> * 0.5f)
            : (-std::numbers::pi_v<float> * 0.5f);
        float sweep = frac * 2.f * std::numbers::pi_v<float>;
        float endAngle = startAngle + sweep;
        auto pt = [&](float a) { return Point2F(cx + radius * std::cos(a), cy + radius * std::sin(a)); };
        ComPtr<ID2D1PathGeometry> arc;
        if (SUCCEEDED(factory->CreatePathGeometry(&arc))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(arc->Open(&sink))) {
                sink->BeginFigure(pt(startAngle), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(ArcSegment(pt(endAngle), SizeF(radius, radius), 0.f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE, sweep > std::numbers::pi_v<float> ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                ComPtr<ID2D1StrokeStyle> roundCap;
                auto props = StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
                factory->CreateStrokeStyle(&props, nullptr, 0, &roundCap);
                // 凝光柔光底层 8.5px
                ink->SetOpacity(0.18f * opacity);
                dc->DrawGeometry(arc.Get(), ink.Get(), 8.5f, roundCap.Get());
                // 纯白高光进度弧 4.6px
                ink->SetOpacity(0.96f * opacity);
                dc->DrawGeometry(arc.Get(), ink.Get(), 4.6f, roundCap.Get());
            }
        }
        // 终点微光核
        auto tip = pt(endAngle);
        ink->SetOpacity(0.32f * opacity);
        dc->FillEllipse(Ellipse(tip, 5.f, 5.f), ink.Get());
        ink->SetOpacity(opacity);
        dc->FillEllipse(Ellipse(tip, 2.5f, 2.5f), ink.Get());
    }

    // 1:1 复刻原版 Rust renderer.rs:1872-1950 的同心圆弧仪表盘（quota_arc + quota_tile）
    void drawQuotaArc(float cx, float cy, float radius, float strokeW, float pct, unsigned tone, float opacity) {
        ink->SetColor(ColorF(0xffffffu));
        ink->SetOpacity(0.14f * opacity);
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
                ComPtr<ID2D1StrokeStyle> style;
                auto props = StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
                factory->CreateStrokeStyle(props, nullptr, 0, &style);
                dc->DrawGeometry(geo.Get(), ink.Get(), strokeW, style.Get());
            }
        }
    }

    void drawQuotaTileGlyph(const QuotaRow& row, float cx, float cy, float r, float opacity) {
        constexpr unsigned kHourBlue = 0x1f6bffu;
        constexpr unsigned kWeekViolet = 0xa78bfau;
        drawQuotaArc(cx, cy, r, std::clamp(r * 0.14f, 1.8f, 3.8f), row.hourPct, kHourBlue, opacity);
        drawQuotaArc(cx, cy, r * 0.71f, std::clamp(r * 0.12f, 1.5f, 3.0f), row.weekPct, kWeekViolet, opacity);

        const float k = r * 0.35f;
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(opacity);
        if (row.provider == L"antigravity") {
            float ka = r * 0.24f;
            float sw = std::max(1.1f, r * 0.08f);
            dc->DrawLine(Point2F(cx - ka, cy + ka * 0.68f), Point2F(cx, cy - ka * 0.78f), ink.Get(), sw);
            dc->DrawLine(Point2F(cx, cy - ka * 0.78f), Point2F(cx + ka, cy + ka * 0.68f), ink.Get(), sw);
            dc->DrawLine(Point2F(cx - ka * 0.43f, cy + ka * 0.27f), Point2F(cx + ka * 0.43f, cy + ka * 0.27f), ink.Get(), sw);
        } else if (row.provider == L"codex") {
            float sw = std::max(1.f, r * 0.075f);
            dc->DrawRoundedRectangle(RoundedRect(RectF(cx - k, cy - k * 0.72f, cx + k, cy + k * 0.72f), k * 0.36f, k * 0.36f), ink.Get(), sw);
            dc->DrawLine(Point2F(cx - k * 0.51f, cy - k * 0.25f), Point2F(cx - k * 0.16f, cy), ink.Get(), 1.f);
            dc->DrawLine(Point2F(cx - k * 0.16f, cy), Point2F(cx - k * 0.51f, cy + k * 0.25f), ink.Get(), 1.f);
            dc->DrawLine(Point2F(cx + k * 0.08f, cy + k * 0.25f), Point2F(cx + k * 0.51f, cy + k * 0.25f), ink.Get(), 1.f);
        } else if (row.provider == L"claude") {
            float sw = std::max(1.f, r * 0.075f);
            for (int i = 0; i < 10; ++i) {
                float a = static_cast<float>(i) * 2.f * std::numbers::pi_v<float> / 10.f;
                float l = k * (i % 3 == 0 ? 0.78f : 1.f);
                dc->DrawLine(Point2F(cx + std::cos(a) * k * 0.18f, cy + std::sin(a) * k * 0.18f),
                             Point2F(cx + std::cos(a) * l, cy + std::sin(a) * l), ink.Get(), sw);
            }
        } else if (row.provider == L"cursor") {
            float sw = std::max(1.f, r * 0.10f);
            dc->DrawLine(Point2F(cx - k * 0.7f, cy - k * 0.82f), Point2F(cx + k * 0.84f, cy), ink.Get(), sw);
            dc->DrawLine(Point2F(cx + k * 0.84f, cy), Point2F(cx - k * 0.65f, cy + k * 0.82f), ink.Get(), sw);
            dc->DrawLine(Point2F(cx - k * 0.65f, cy + k * 0.82f), Point2F(cx - k * 0.7f, cy - k * 0.82f), ink.Get(), sw);
        } else if (row.provider == L"zcode") {
            float sw = std::max(1.f, r * 0.092f);
            dc->DrawLine(Point2F(cx - k * 0.72f, cy - k * 0.62f), Point2F(cx + k * 0.72f, cy - k * 0.62f), ink.Get(), sw);
            dc->DrawLine(Point2F(cx + k * 0.72f, cy - k * 0.62f), Point2F(cx - k * 0.72f, cy + k * 0.62f), ink.Get(), sw);
            dc->DrawLine(Point2F(cx - k * 0.72f, cy + k * 0.62f), Point2F(cx + k * 0.72f, cy + k * 0.62f), ink.Get(), sw);
        } else {
            float sw = std::max(1.f, r * 0.09f);
            dc->DrawRoundedRectangle(RoundedRect(RectF(cx - k, cy - k * 0.64f, cx + k, cy + k * 0.64f), k * 0.28f, k * 0.28f), ink.Get(), sw);
            dc->DrawLine(Point2F(cx + k * 0.28f, cy), Point2F(cx + k * 0.65f, cy), ink.Get(), sw);
        }
        ink->SetOpacity(1.f);
    }

    static std::wstring formatQuotaPct(float v) {
        if (v < 0.f) return L"—";
        wchar_t buf[16]{};
        std::swprintf(buf, ARRAYSIZE(buf), L"%.0f%%", v);
        return buf;
    }

    void paintActivity(const Frame& frame, float medium, float large) {
        const auto& card = *frame.activity;
        if (frame.bottom || card.card == Card::notice) {
            paintNotice(frame);
            return;
        }
        const float w = frame.width, h = frame.height;
        Matrix3x2F origin{};
        dc->GetTransform(&origin);

        // ---- 1. 收起态胶囊（42 DIP 高）严格对齐原版 a1_panel_compact / a1_resident_compact ----
        if (medium < 0.99f) {
            float ca = 1.f - medium;
            float cy = h * 0.5f;
            if (card.card == Card::timer) {
                if (!card.timerIndefinite && card.progress > 0.005f) {
                    float barW = std::max(0.f, (w - 36.f) * std::clamp(card.progress, 0.f, 1.f));
                    ink->SetColor(ColorF(ColorF::White));
                    ink->SetOpacity(0.92f * ca);
                    dc->FillRoundedRectangle(RoundedRect(RectF(18.f, h - 4.f, 18.f + barW, h - 2.f), 1.f, 1.f), ink.Get());
                }
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(ca);
                dc->DrawEllipse(Ellipse(Point2F(21.f, cy), 6.5f, 6.5f), ink.Get(), 1.6f);
                dc->DrawLine(Point2F(21.f, cy), Point2F(21.f, cy - 3.8f), ink.Get(), 1.5f);
                dc->DrawLine(Point2F(21.f, cy), Point2F(24.2f, cy + 1.4f), ink.Get(), 1.5f);
                drawCachedText(18, card.title, 13.f, DWRITE_FONT_WEIGHT_MEDIUM, 35.f, 0.f, std::max(20.f, w - 126.f), h,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ca);
                drawCachedText(21, card.value, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 86.f, 0.f, 73.f, h,
                    DWRITE_TEXT_ALIGNMENT_TRAILING, 0xffffffu, ca, true);
            } else if (card.card == Card::todo) {
                ink->SetColor(ColorF(0x1f6bffu));
                ink->SetOpacity(ca);
                dc->DrawEllipse(Ellipse(Point2F(19.f, cy), 6.2f, 6.2f), ink.Get(), 1.8f);
                std::wstring_view src = card.todoRows.empty() ? std::wstring_view(card.title) : std::wstring_view(card.todoRows.front().title);
                drawCachedText(18, src, 13.f, DWRITE_FONT_WEIGHT_MEDIUM, 33.f, 0.f, std::max(20.f, w - 112.f), h,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ca);
                std::wstring badge = (!card.todoRows.empty() && !card.todoRows.front().clock.empty())
                    ? card.todoRows.front().clock : (std::to_wstring(card.todoRows.size()) + L" 项");
                drawCachedText(21, badge, 12.f, DWRITE_FONT_WEIGHT_MEDIUM, w - 78.f, 0.f, 65.f, h,
                    DWRITE_TEXT_ALIGNMENT_TRAILING, 0xb8c2d0u, ca, true);
            } else if (card.card == Card::clock) {
                if (card.residentPage == 1) {
                    drawCachedText(18, card.detail, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM, 12.f, 0.f, w - 24.f, h,
                        DWRITE_TEXT_ALIGNMENT_CENTER, 0xffffffu, ca);
                } else if (card.residentPage == 2 && card.residentDeviceBattery >= 0) {
                    drawHeadphones(13.f, cy - 8.f, 16.f, ca);
                    drawCachedText(18, card.title, 13.f, DWRITE_FONT_WEIGHT_MEDIUM, 36.f, 0.f, std::max(20.f, w - 90.f), h,
                        DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ca);
                    drawCachedText(21, card.value, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, w - 54.f, 0.f, 41.f, h,
                        DWRITE_TEXT_ALIGNMENT_TRAILING, 0xffffffu, ca, true);
                } else {
                    std::wstring_view clk = card.residentClock.empty() ? std::wstring_view(card.value) : std::wstring_view(card.residentClock);
                    float cw = 46.f;
                    float total = 7.f + 8.f + cw;
                    float sx = std::max(12.f, (w - total) * 0.5f);
                    ink->SetColor(ColorF(0x1f6bffu));
                    ink->SetOpacity(ca);
                    dc->FillEllipse(Ellipse(Point2F(sx + 3.5f, cy), 3.5f, 3.5f), ink.Get());
                    drawCachedText(18, clk, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, sx + 14.f, 0.f, cw + 12.f, h,
                        DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ca, true);
                }
            } else if (card.card == Card::quota) {
                // 1:1 复刻原版 Rust agent_compact：同心圆弧 + 品牌徽标 + 5h/周双行摘要
                if (card.quotaRows.empty()) {
                    QuotaRow ph{L"antigravity", L"AI 额度", card.value, card.value, -1.f, -1.f, -1.f};
                    drawQuotaTileGlyph(ph, 24.f, cy, 13.f, ca);
                    drawCachedText(63, L"AI 额度", 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                        44.f, cy - 14.f, std::max(40.f, w - 58.f), 15.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ca);
                    drawCachedText(64, card.value.empty() ? L"读取中…" : card.value, 9.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                        44.f, cy + 1.f, std::max(40.f, w - 58.f), 14.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0x9aa4b2u, ca);
                } else {
                    unsigned count = std::min<unsigned>(static_cast<unsigned>(card.quotaRows.size()), 2u);
                    float lane = std::min(w / static_cast<float>(count), 186.f);
                    float startX = (w - lane * static_cast<float>(count)) * 0.5f;
                    for (unsigned i = 0; i < count; ++i) {
                        const auto& row = card.quotaRows[i];
                        float lx = startX + static_cast<float>(i) * lane;
                        if (lane < 100.f) {
                            drawQuotaTileGlyph(row, lx + lane * 0.5f, cy, 13.f, ca);
                            continue;
                        }
                        drawQuotaTileGlyph(row, lx + 23.f, cy, 13.f, ca);
                        float tw = std::max(20.f, lane - 48.f);
                        drawCachedText(63u + i * 2u, row.name, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                            lx + 42.f, cy - 14.f, tw, 15.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ca);
                        std::wstring sub = (row.hourPct >= 0.f || row.weekPct >= 0.f)
                            ? (L"5h " + formatQuotaPct(row.hourPct) + L" · 周 " + formatQuotaPct(row.weekPct))
                            : (row.detail.empty() ? row.status : row.detail);
                        drawCachedText(64u + i * 2u, sub, 9.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                            lx + 42.f, cy + 1.f, tw, 14.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0x9aa4b2u, ca, true);
                    }
                }
            }
        }
        if (medium <= 0.01f) return;

        float ea = std::max(medium, large);

        // ---- 2. 计时 / 番茄专注 / 秒表展开卡（ColorOS 17 Tier L：404×168）----
        if (card.card == Card::timer) {
            const float ringSize = 108.f;
            const float ringX = 20.f, ringY = (h - ringSize) * 0.5f;
            const float rcx = ringX + ringSize * 0.5f, rcy = ringY + ringSize * 0.5f;
            drawTimerRing(rcx, rcy, 50.f, card.progress, card.timerIndefinite, frame.age, ea);
            // 环心 23px 等宽倒计时 + 10.5px 状态词
            drawCachedText(22, card.value, 22.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, ringX + 6.f, rcy - 19.f, ringSize - 12.f, 26.f,
                DWRITE_TEXT_ALIGNMENT_CENTER, 0xffffffu, ea, true);
            std::wstring statusWord = card.primary == L"restart" ? L"已完成" : card.running ? (card.timerIndefinite ? L"计时中" : L"专注中") : L"已暂停";
            drawCachedText(46, statusWord, 10.5f, DWRITE_FONT_WEIGHT_MEDIUM, ringX + 10.f, rcy + 9.f, ringSize - 20.f, 16.f,
                DWRITE_TEXT_ALIGNMENT_CENTER, 0x9aa4b2u, ea);

            // 右槽顶栏：微标签药丸 + 右上关闭圆钮
            const float rightX = std::min(146.f, w * 0.36f);
            std::wstring tagText = card.timerIndefinite ? L"秒表 · 正向计时" : (card.detail.find(L"专注") != std::wstring::npos ? L"番茄钟 · 专注" : L"计时 · 倒计时");
            float tagW = 104.f;
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(0.12f * ea);
            dc->FillRoundedRectangle(RoundedRect(RectF(rightX, 12.f, rightX + tagW, 34.f), 11.f, 11.f), ink.Get());
            drawCachedText(47, tagText, 11.f, DWRITE_FONT_WEIGHT_MEDIUM, rightX, 12.f, tagW, 22.f,
                DWRITE_TEXT_ALIGNMENT_CENTER, 0xd8e0eeu, ea);
            drawCloseButton(ActivityLayout::closeBox(w), frame.hover == Control::close, frame.pressed == Control::close, ea, origin);

            // 右槽中部：16px 标题 + 12px 副行
            float textW = std::max(80.f, w - 20.f - rightX);
            drawCachedText(19, card.title, 16.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, rightX, 50.f, textW, 24.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
            drawCachedText(20, card.detail, 12.f, DWRITE_FONT_WEIGHT_NORMAL, rightX, 76.f, textW, 20.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0x9aa4b2u, ea);

            // 右槽底部：3 枚 34px 药丸钮（暂停/继续 #1F6BFF + 重置/计次 + 设置）
            if (large > 0.05f && !card.primary.empty()) {
                auto btns = ActivityLayout::timerButtons(w, h);
                std::wstring primaryLabel = card.primary == L"pause" ? L"暂停" : card.primary == L"next" ? L"下一阶段" :
                    card.primary == L"restart" ? L"重新开始" : L"继续";
                std::wstring auxLabel = card.auxiliary == L"lap" ? L"计次" : card.auxiliary == L"extend5" ? L"+5分" : L"重置";
                drawPillButton(btns[0].second, true, frame.hover == Control::primary, frame.pressed == Control::primary,
                    primaryLabel, 23, large, origin);
                drawPillButton(btns[1].second, false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary,
                    auxLabel, 24, large, origin);
                drawPillButton(btns[2].second, false, frame.hover == Control::settings, frame.pressed == Control::settings,
                    L"设置", 48, large, origin);
            }
            return;
        }

        // ---- 3. 待办提醒展开卡（ColorOS 17 Tier L：404×168，3 行去盒化清单）----
        if (card.card == Card::todo) {
            drawCachedText(49, L"待办提醒", 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, 18.f, 12.f, 100.f, 22.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0x8d97a6u, ea);
            std::wstring progressTxt = std::to_wstring(card.todoDoneCount) + L" / " +
                std::to_wstring(std::max<unsigned>(card.todoTotalCount, static_cast<unsigned>(card.todoRows.size()))) + L" 已完成";
            drawCachedText(50, progressTxt, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, 120.f, 12.f, w - 226.f, 22.f,
                DWRITE_TEXT_ALIGNMENT_TRAILING, 0x9aa4b2u, ea);
            drawPillButton(ActivityLayout::todoNewBox(w), false, frame.hover == Control::todoNew, frame.pressed == Control::todoNew,
                L"+ 新建", 51, ea, origin, 11.f);
            drawCloseButton(ActivityLayout::closeBox(w), frame.hover == Control::close, frame.pressed == Control::close, ea, origin);

            int total = static_cast<int>(card.todoRows.size());
            int maxScroll = std::max(0, total - 3);
            int start = std::clamp(frame.todoScroll, 0, maxScroll);
            int visible = std::min(3, total - start);
            for (int row = 0; row < visible; ++row) {
                const auto& item = card.todoRows[start + row];
                float ry = 40.f + row * 32.f;
                bool hot = frame.todoHoverRow == row;
                if (row > 0) {
                    ink->SetColor(ColorF(ColorF::White));
                    ink->SetOpacity(0.08f * ea);
                    dc->DrawLine(Point2F(44.f, ry), Point2F(w - 18.f, ry), ink.Get(), 0.7f);
                }
                auto cc = Point2F(26.f, ry + 16.f);
                if (hot) {
                    ink->SetColor(ColorF(0x1f6bffu));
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
                drawCachedText(static_cast<unsigned>(titleSlot), item.title, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                    44.f, ry, std::max(60.f, w - 144.f), 32.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
                drawCachedText(static_cast<unsigned>(clockSlot), item.clock, 11.5f, DWRITE_FONT_WEIGHT_NORMAL,
                    w - 96.f, ry, 78.f, 32.f, DWRITE_TEXT_ALIGNMENT_TRAILING, 0x9aa4b2u, ea, true);
            }
            if (maxScroll > 0) {
                float trackH = 88.f;
                float thumbH = std::max(16.f, trackH * 3.f / total);
                float thumbY = 44.f + (trackH - thumbH) * (static_cast<float>(start) / maxScroll);
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.32f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(w - 8.f, thumbY, w - 5.5f, thumbY + thumbH), 1.25f, 1.25f), ink.Get());
                std::wstring moreTxt = L"共 " + std::to_wstring(total) + L" 项 · 滚轮查看更多";
                drawCachedText(52, moreTxt, 11.f, DWRITE_FONT_WEIGHT_NORMAL, 18.f, h - 28.f, 200.f, 20.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0x8d97a6u, ea);
            }
            auto footer = ActivityLayout::todoFooterBox(w, h);
            bool footHot = frame.hover == Control::todoManage || frame.pressed == Control::todoManage;
            if (footHot) {
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.12f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(footer.left, footer.top, footer.left + footer.width, footer.top + footer.height), 10.f, 10.f), ink.Get());
            }
            drawCachedText(53, L"管理清单 ›", 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, footer.left, footer.top, footer.width, footer.height,
                DWRITE_TEXT_ALIGNMENT_TRAILING, footHot ? 0xffffffu : 0xb0bac8u, ea);
            return;
        }

        // ---- 4. 常驻面板展开卡（ColorOS 17 Tier L：404×168，时钟 + CPU/内存 + 无线电量 + 三药丸）----
        if (card.card == Card::clock) {
            std::wstring_view clk = card.residentClock.empty() ? std::wstring_view(card.value) : std::wstring_view(card.residentClock);
            drawCachedText(19, clk, 26.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.f, 10.f, 92.f, 32.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea, true);
            drawCachedText(20, card.residentDate, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, 108.f, 17.f, 150.f, 20.f,
                DWRITE_TEXT_ALIGNMENT_LEADING, 0x9aa4b2u, ea);
            drawCloseButton(ActivityLayout::closeBox(w), frame.hover == Control::close, frame.pressed == Control::close, ea, origin);

            // 中部 CPU / 内存两列轻量卡片 + 纯白追光微轨
            const float gap = 10.f, metricW = (w - 36.f - gap) * 0.5f;
            for (int i = 0; i < 2; ++i) {
                float mx = 18.f + i * (metricW + gap), my = 48.f, mh = 36.f;
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.08f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(mx, my, mx + metricW, my + mh), 12.f, 12.f), ink.Get());
                int pct = i == 0 ? card.residentCpu : card.residentMem;
                std::wstring pctStr = pct >= 0 ? (std::to_wstring(pct) + L"%") : L"—";
                drawCachedText(54 + i * 2, i == 0 ? L"CPU" : L"内存", 11.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                    mx + 12.f, my + 4.f, 54.f, 18.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0x9aa4b2u, ea);
                drawCachedText(55 + i * 2, pctStr, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    mx + metricW - 76.f, my + 4.f, 64.f, 18.f, DWRITE_TEXT_ALIGNMENT_TRAILING, 0xffffffu, ea, true);
                float tx = mx + 12.f, ty = my + 26.f, tw = metricW - 24.f;
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.16f * ea);
                dc->FillRoundedRectangle(RoundedRect(RectF(tx, ty, tx + tw, ty + 3.5f), 1.75f, 1.75f), ink.Get());
                if (pct > 0) {
                    float fw = tw * std::clamp(pct / 100.f, 0.f, 1.f);
                    ink->SetOpacity(0.95f * ea);
                    dc->FillRoundedRectangle(RoundedRect(RectF(tx, ty, tx + fw, ty + 3.5f), 1.75f, 1.75f), ink.Get());
                }
            }

            // 单行无线设备电量概要
            if (card.residentDeviceBattery >= 0 && !card.residentDeviceName.empty()) {
                drawHeadphones(20.f, 95.f, 14.f, ea);
                drawCachedText(58, card.residentDeviceName, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM, 40.f, 92.f, w - 116.f, 20.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
                drawCachedText(59, std::to_wstring(card.residentDeviceBattery) + L"%", 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    w - 72.f, 92.f, 54.f, 20.f, DWRITE_TEXT_ALIGNMENT_TRAILING, 0xb8c2d0u, ea, true);
            } else {
                drawCachedText(58, L"暂无已连接无线外设", 12.f, DWRITE_FONT_WEIGHT_NORMAL, 20.f, 92.f, w - 40.f, 20.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0x8d97a6u, ea);
            }

            // 底部 3 枚 34px 药丸钮：开始专注 (#1F6BFF) / 快速记待办 / 控制中心
            if (large > 0.05f) {
                auto btns = ActivityLayout::residentButtons(w, h);
                drawPillButton(btns[0].second, true, frame.hover == Control::residentFocus, frame.pressed == Control::residentFocus,
                    L"开始专注", 60, large, origin);
                drawPillButton(btns[1].second, false, frame.hover == Control::residentTodo, frame.pressed == Control::residentTodo,
                    L"快速记待办", 61, large, origin);
                drawPillButton(btns[2].second, false, frame.hover == Control::residentCenter, frame.pressed == Control::residentCenter,
                    L"控制中心", 62, large, origin);
            }
            return;
        }

        // ============ 5. AI 额度活动岛展开卡（1:1 复刻 Rust agent_card） ============
        if (card.card == Card::quota) {
            if (ea > 0.05f) {
                drawCachedText(65, L"AI 额度", 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, 18.f, 12.f, w - 64.f, 20.f,
                    DWRITE_TEXT_ALIGNMENT_LEADING, 0x9aa4b2u, ea);
                drawCloseButton(ActivityLayout::closeBox(w), frame.hover == Control::close, frame.pressed == Control::close, ea, origin);
                if (card.quotaRows.empty()) {
                    drawCachedText(67, L"正在同步本机与已配置来源的余量…", 13.f, DWRITE_FONT_WEIGHT_NORMAL,
                        20.f, 64.f, w - 40.f, 24.f, DWRITE_TEXT_ALIGNMENT_CENTER, 0x9aa4b2u, ea);
                } else {
                    unsigned n = std::min<unsigned>(static_cast<unsigned>(card.quotaRows.size()), 4u);
                    unsigned cols = n == 1 ? 1u : 2u;
                    unsigned rowsN = (n + 1u) / 2u;
                    float padX = 16.f, gap = 10.f, topY = 38.f;
                    float availH = (large > 0.05f ? (h - 56.f) : (h - 14.f)) - topY;
                    float tileW = (w - padX * 2.f - gap * static_cast<float>(cols - 1u)) / static_cast<float>(cols);
                    float tileH = std::max(54.f, (availH - gap * static_cast<float>(rowsN - 1u)) / static_cast<float>(rowsN));
                    for (unsigned i = 0; i < n; ++i) {
                        const auto& row = card.quotaRows[i];
                        float bx = padX + static_cast<float>(i % cols) * (tileW + gap);
                        float by = topY + static_cast<float>(i / cols) * (tileH + gap);
                        // ColorOS 17 中性微透磁贴
                        ink->SetColor(ColorF(0xffffffu));
                        ink->SetOpacity(0.075f * ea);
                        dc->FillRoundedRectangle(RoundedRect(RectF(bx, by, bx + tileW, by + tileH), 14.f, 14.f), ink.Get());
                        float rRing = tileH >= 68.f ? 20.f : 15.f;
                        drawQuotaTileGlyph(row, bx + 34.f, by + tileH * 0.5f, rRing, ea);
                        float tx = bx + 66.f, tw = std::max(24.f, tileW - 76.f);
                        drawCachedText(67u + i * 3u, row.name, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                            tx, by + (tileH >= 68.f ? 8.f : 5.f), tw, 18.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea);
                        if (row.hourPct >= 0.f || row.weekPct >= 0.f) {
                            drawCachedText(68u + i * 3u, L"5 小时 " + formatQuotaPct(row.hourPct), 11.f, DWRITE_FONT_WEIGHT_MEDIUM,
                                tx, by + (tileH >= 68.f ? 28.f : 22.f), tw, 16.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0xffffffu, ea, true);
                            drawCachedText(69u + i * 3u, L"本周   " + formatQuotaPct(row.weekPct), 10.5f, DWRITE_FONT_WEIGHT_NORMAL,
                                tx, by + (tileH >= 68.f ? 45.f : 36.f), tw, 15.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0x9aa4b2u, ea, true);
                        } else {
                            drawCachedText(68u + i * 3u, row.detail.empty() ? row.status : row.detail, 11.f, DWRITE_FONT_WEIGHT_MEDIUM,
                                tx, by + (tileH >= 68.f ? 30.f : 24.f), tw, 18.f, DWRITE_TEXT_ALIGNMENT_LEADING, 0x9aa4b2u, ea);
                        }
                    }
                }
                if (large > 0.05f) {
                    auto btns = ActivityLayout::residentButtons(w, h);
                    drawPillButton(btns[0].second, true, frame.hover == Control::primary, frame.pressed == Control::primary,
                        L"刷新额度", 82, large, origin);
                    drawPillButton(btns[2].second, false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary,
                        L"控制中心", 83, large, origin);
                }
            }
        }
    }

    void paint(const Frame& frame, unsigned& captured) {
        if (lastOpacity!=frame.activity->opacity) {
            check(visualEffect->SetOpacity(frame.activity->opacity));
            check(composition->Commit());
            lastOpacity = frame.activity->opacity;
        }
        render(frame);
        if (!captureDir.empty()) capture(frame,captured);
        check(chain->Present(1,0));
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

    // G2 连续自由曲率超椭圆路径生成器（带两槽几何缓存，避免每帧重复 COM 堆分配）
    ComPtr<ID2D1PathGeometry> createSquircleGeometry(const D2D1_RECT_F& rect, float radius) {
        const float l = rect.left, t = rect.top, ri = rect.right, b = rect.bottom;
        for (auto& slot : squircleCache) {
            if (slot.geo && std::abs(slot.l - l) < 0.05f && std::abs(slot.t - t) < 0.05f &&
                std::abs(slot.r - ri) < 0.05f && std::abs(slot.b - b) < 0.05f && std::abs(slot.rad - radius) < 0.05f) {
                return slot.geo;
            }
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
        squircleCache[1] = std::move(squircleCache[0]);
        squircleCache[0] = SquircleSlot{l, t, ri, b, radius, geo};
        return geo;
    }

    void paintShell(const D2D1_RECT_F& rect, float radius, const Activity& card, bool isPopup, bool isExpanded,
                    float age = 0.f, bool playing = false, const CrystalParams* crystalParams = nullptr,
                    bool hasCursor = false, float cursorX = 0.f, float cursorY = 0.f) {
        (void)crystalParams;
        const auto& activeMat = isPopup ? card.popupMaterial :
            isExpanded ? card.islandMaterial :
            (rect.bottom - rect.top) < 30.f ? card.miniMaterial : card.classicMaterial;
        const bool isLightField = activeMat == L"LightField";
        const bool isAcrylic = activeMat == L"AcrylicClassic" || activeMat == L"LiquidGlass";
        const unsigned accent = resolveAccent(card);
        const bool allowContentMonet = (card.colorSource != L"Content") || (card.card == Card::music && lastArt != nullptr);
        const bool useMonet = allowContentMonet && (isExpanded ? card.expandedMonet : card.coverBackground);
        const bool useCoverOverlay = (isExpanded && card.expandedCoverOverlay) || (!isExpanded && card.coverBackground && card.acrylicCapsuleOpacity > 1.f);
        // 除收起态灵动岛胶囊外，所有卡片/弹窗统一使用自由曲率超椭圆（G2 Continuous Squircle）
        const bool useSquircle = isExpanded || isPopup || (rect.bottom - rect.top) > 56.f;
        auto shell = RoundedRect(rect, radius, radius);
        ComPtr<ID2D1PathGeometry> squircle = useSquircle ? createSquircleGeometry(rect, radius) : nullptr;
        auto fillShellShape = [&](ID2D1Brush* brush) {
            if (!brush) return;
            if (squircle) dc->FillGeometry(squircle.Get(), brush);
            else dc->FillRoundedRectangle(shell, brush);
        };
        auto drawShellBorder = [&](ID2D1Brush* brush, float strokeW, float inset = 0.f) {
            if (!brush) return;
            if (squircle) {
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
        auto makeClipGeometry = [&]() -> ComPtr<ID2D1Geometry> {
            if (squircle) return squircle;
            ComPtr<ID2D1RoundedRectangleGeometry> rr;
            if (SUCCEEDED(factory->CreateRoundedRectangleGeometry(shell, &rr))) return rr;
            return nullptr;
        };
        auto makeGrad = [&](std::initializer_list<D2D1_GRADIENT_STOP> stops) -> ComPtr<ID2D1LinearGradientBrush> {
            ComPtr<ID2D1GradientStopCollection> coll;
            ComPtr<ID2D1LinearGradientBrush> brush;
            if (SUCCEEDED(dc->CreateGradientStopCollection(stops.begin(), static_cast<UINT32>(stops.size()), &coll))) {
                dc->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(rect.left, rect.top), Point2F(rect.left, rect.bottom)), coll.Get(), &brush);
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

        // 岛周围的光效（音乐光晕 / 计时运行光晕 / 更新彩虹流光）：仅经典岛外围绘制，Mini 不显示
        // 采用 8 层指数衰减羽化柔光（最大外扩 10px，完全落在 guard=14 区域内，零锯齿）
        const bool classicIslandShell = !isPopup && (rect.bottom - rect.top) >= 36.f;
        const bool glowActive = classicIslandShell &&
            ((card.card == Card::music && card.musicGlow && playing) ||
             (card.card == Card::timer && card.timerGlow && card.running));
        if (glowActive) {
            float pulse = (card.card == Card::music && card.musicGlowMode == L"Rhythm")
                ? (0.28f + 0.72f * std::clamp(0.55f * std::abs(std::sin(age * 6.4f)) + 0.45f * std::abs(std::sin(age * 10.7f + 0.9f)), 0.f, 1.f))
                : (0.35f + 0.65f * (0.5f + 0.5f * std::sin(age * 2.0f)));
            ink->SetColor(ColorF(monetGlow));
            for (int step = 7; step >= 0; --step) {
                float t = step / 7.f;
                float expand = (0.6f + t * 8.4f) * (0.88f + 0.16f * pulse);
                float strokeW = 1.4f + t * 2.6f;
                float alpha = (0.42f * std::exp(-t * 2.5f)) * pulse;
                ink->SetOpacity(alpha);
                dc->DrawRoundedRectangle(
                    RoundedRect(RectF(rect.left - expand, rect.top - expand, rect.right + expand, rect.bottom + expand),
                        radius + expand, radius + expand),
                    ink.Get(), strokeW);
            }
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        }
        if (classicIslandShell && card.updateGlow) {
            // 更新彩虹流光：沿胶囊外轮廓柔和旋转流动的 6 色彩虹羽化光环
            float cx = (rect.left + rect.right) * 0.5f;
            float cy = (rect.top + rect.bottom) * 0.5f;
            float halfSpan = std::max(rect.right - rect.left, rect.bottom - rect.top) * 0.56f;
            float ang = age * 2.2f;
            float dx = std::cos(ang) * halfSpan, dy = std::sin(ang) * halfSpan;
            ComPtr<ID2D1GradientStopCollection> rbStops;
            D2D1_GRADIENT_STOP rbs[] = {
                {0.00f, ColorF(0xff5f6du, 1.0f)},
                {0.20f, ColorF(0xffc371u, 1.0f)},
                {0.40f, ColorF(0x38ef7du, 1.0f)},
                {0.60f, ColorF(0x36d1dcu, 1.0f)},
                {0.80f, ColorF(0x5b86e5u, 1.0f)},
                {1.00f, ColorF(0xc471f5u, 1.0f)},
            };
            if (SUCCEEDED(dc->CreateGradientStopCollection(rbs, ARRAYSIZE(rbs), &rbStops))) {
                ComPtr<ID2D1LinearGradientBrush> rb;
                if (SUCCEEDED(dc->CreateLinearGradientBrush(
                        LinearGradientBrushProperties(Point2F(cx - dx, cy - dy), Point2F(cx + dx, cy + dy)),
                        rbStops.Get(), &rb))) {
                    for (int step = 5; step >= 0; --step) {
                        float t = step / 5.f;
                        float expand = 0.8f + t * 6.5f;
                        float strokeW = 1.5f + t * 2.2f;
                        rb->SetOpacity(0.55f * std::exp(-t * 2.4f));
                        dc->DrawRoundedRectangle(
                            RoundedRect(RectF(rect.left - expand, rect.top - expand, rect.right + expand, rect.bottom + expand),
                                radius + expand, radius + expand),
                            rb.Get(), strokeW);
                    }
                }
            }
        }

        if (isLightField) {
            // 原版 v5.5.6 曜光玻璃（LightField）：上墨黑丝绒 -> 下通透冰雾玻璃 + Material You 深色莫奈折射
            unsigned lfTop = useMonet ? mixColor(0x050609u, monetTop, isExpanded ? 0.65f : 0.85f) : 0x050609u;
            unsigned lfMid = useMonet ? mixColor(0x0a0d16u, monetTop, isExpanded ? 0.72f : 0.90f) : 0x0a0d16u;
            unsigned lfBot = useMonet ? mixColor(0x162036u, monetBot, isExpanded ? 0.78f : 0.92f) : 0x162036u;
            ComPtr<ID2D1LinearGradientBrush> grad = (rect.bottom - rect.top) > 64.f
                ? makeGrad({
                    {0.00f, ColorF(lfTop, 0.94f)},
                    {0.42f, ColorF(lfMid, 0.88f)},
                    {0.76f, ColorF(lfBot, 0.76f)},
                    {1.00f, ColorF(lfBot, 0.66f)}
                  })
                : makeGrad({
                    {0.00f, ColorF(lfTop, 0.94f)},
                    {0.55f, ColorF(lfMid, 0.88f)},
                    {1.00f, ColorF(lfBot, 0.80f)}
                  });
            if (grad) fillShellShape(grad.Get());
            if (auto sheen = makeGrad({{0.00f, ColorF(0xffffffu, 0.14f)}, {0.36f, ColorF(0xffffffu, 0.04f)}, {1.00f, ColorF(0xffffffu, 0.0f)}})) {
                fillShellShape(sheen.Get());
            }
        } else if (isAcrylic) {
            float alpha = isExpanded
                ? std::clamp(0.70f + card.acrylicCardOpacity * 0.0026f, 0.65f, 0.96f)
                : std::clamp(0.82f + card.acrylicCapsuleOpacity * 0.0014f, 0.78f, 0.96f);
            unsigned base = useMonet ? monetBot : 0x14161cu;
            ink->SetColor(ColorF(base));
            ink->SetOpacity(alpha);
            fillShellShape(ink.Get());
        } else {
            // 1:1 还原原版 ColorOS 17 玄墨水晶（Dark Smoked Crystal，对照 Rust/crates/lyric-native/src/renderer.rs:1101-1141）
            // 严禁半透明透出背后窗口文字；未开封面磨砂叠层时呈现纯黑到中性深炭灰的不透明高端烟熏水晶质感
            const bool hasCoverBg = useCoverOverlay && backdrop;
            if (hasCoverBg) {
                // Z0: 先铺中性暗底避免半透明封面透出锯齿，再绘制模糊封面
                ink->SetColor(ColorF(0x040406u));
                ink->SetOpacity(0.92f);
                fillShellShape(ink.Get());
                if (auto clipGeom = makeClipGeometry()) {
                    ComPtr<ID2D1Layer> layer;
                    if (SUCCEEDED(dc->CreateLayer(nullptr, &layer))) {
                        dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer.Get());
                        float coverAlpha = isExpanded
                            ? std::clamp(card.acrylicCardOpacity / 100.f, 0.18f, 0.85f)
                            : std::clamp(card.acrylicCapsuleOpacity / 100.f, 0.15f, 0.75f);
                        dc->DrawBitmap(backdrop.Get(), rect, coverAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                        dc->PopLayer();
                    }
                }
                // Z1 (有封面叠层): 0% rgba(0,0,0,0.96) -> 30% rgba(4,4,6,0.82) -> 60% rgba(12,12,14,0.52) -> 100% rgba(16,16,18,0.42)
                if (auto grad = makeGrad({
                        {0.00f, ColorF(0x000000u, 0.96f)},
                        {0.30f, ColorF(0x040406u, 0.82f)},
                        {0.60f, ColorF(0x0c0c0eu, 0.52f)},
                        {1.00f, ColorF(0x101012u, 0.42f)}
                    })) {
                    fillShellShape(grad.Get());
                }
            } else {
                // 无封面叠层：不透明纯黑基座 + Z1 ColorOS 17 四段垂直中性烟熏水晶渐变（开启莫奈时混入深邃 Material You Dark Surface）
                unsigned s0 = useMonet ? mixColor(0x000000u, monetTop, 0.48f) : 0x000000u;
                unsigned s30 = useMonet ? mixColor(0x040406u, monetTop, 0.62f) : 0x040406u;
                unsigned s60 = useMonet ? mixColor(0x0c0c0eu, monetBot, 0.72f) : 0x0c0c0eu;
                unsigned s100 = useMonet ? mixColor(0x2a2a2eu, monetBot, 0.82f) : 0x222226u;
                if (auto grad = makeGrad({
                        {0.00f, ColorF(s0, 0.985f)},
                        {0.30f, ColorF(s30, 0.975f)},
                        {0.60f, ColorF(s60, 0.965f)},
                        {1.00f, ColorF(s100, 0.955f)}
                    })) {
                    fillShellShape(grad.Get());
                } else {
                    ink->SetColor(ColorF(s0));
                    ink->SetOpacity(0.98f);
                    fillShellShape(ink.Get());
                }
            }
        }

        // 非玄墨水晶材质（曜光玻璃 / 亚克力）下的封面磨砂叠层
        if ((isLightField || isAcrylic) && useCoverOverlay && backdrop) {
            if (auto clipGeom = makeClipGeometry()) {
                ComPtr<ID2D1Layer> layer;
                if (SUCCEEDED(dc->CreateLayer(nullptr, &layer))) {
                    dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer.Get());
                    float coverAlpha = isExpanded
                        ? std::clamp(card.acrylicCardOpacity / 100.f * 0.55f, 0.18f, 0.55f)
                        : std::clamp(card.acrylicCapsuleOpacity / 100.f * 0.45f, 0.12f, 0.45f);
                    dc->DrawBitmap(backdrop.Get(), rect, coverAlpha, D2D1_INTERPOLATION_MODE_LINEAR);
                    ink->SetColor(ColorF(0x050608u));
                    ink->SetOpacity(0.42f);
                    dc->FillRectangle(rect, ink.Get());
                    dc->PopLayer();
                }
            }
        }

        // 动态莫奈氛围径向辉光（克制通透，不发灰不吞字）
        if (useMonet) {
            ComPtr<ID2D1GradientStopCollection> auraStops;
            const float peakAlpha = isExpanded ? 0.18f : 0.22f;
            const float midAlpha = isExpanded ? 0.05f : 0.07f;
            D2D1_GRADIENT_STOP stops[]{{0.0f, ColorF(monetGlow, peakAlpha)}, {0.62f, ColorF(monetGlow, midAlpha)}, {1.0f, ColorF(monetGlow, 0.0f)}};
            if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 3, &auraStops))) {
                ComPtr<ID2D1RadialGradientBrush> aura;
                float rx = (rect.right - rect.left) * (isExpanded ? 0.55f : 0.65f);
                float ry = (rect.bottom - rect.top) * (isExpanded ? 0.85f : 1.10f);
                if (SUCCEEDED(dc->CreateRadialGradientBrush(
                        RadialGradientBrushProperties(Point2F(rect.left + (rect.right - rect.left) * 0.18f, rect.top + (rect.bottom - rect.top) * 0.30f), Point2F(), rx, ry),
                        auraStops.Get(), &aura))) {
                    fillShellShape(aura.Get());
                }
            }
        }

        // 切歌液态涟漪光效（1:1 复刻原版 crystal.hlsl 0.685s 主波 + 0.135s 余波 + 封面漫射高光，严格裁切在壳体自由曲率/圆角内）
        if (crystalParams && card.card == Card::music && crystalParams->rippleAge >= 0.f && crystalParams->rippleAge < 0.820f) {
            if (auto clipGeom = makeClipGeometry()) {
                ComPtr<ID2D1Layer> layer;
                if (SUCCEEDED(dc->CreateLayer(nullptr, &layer))) {
                    dc->PushLayer(LayerParameters(InfiniteRect(), clipGeom.Get()), layer.Get());
                    const float rAge = crystalParams->rippleAge;
                    const float cx = rect.left + crystalParams->coverX;
                    const float cy = rect.top + crystalParams->coverY;
                    const float maxR = std::hypot(std::max(crystalParams->coverX, (rect.right - rect.left) - crystalParams->coverX),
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
                    float intensity = (attack * attack * (3.f - 2.f * attack)) * (1.f - decay * decay * (3.f - 2.f * decay));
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
                                    RadialGradientBrushProperties(Point2F(cx + 42.f * decay, cy + 12.f * decay), Point2F(), br, br),
                                    bStops.Get(), &bloom))) {
                                fillShellShape(bloom.Get());
                            }
                        }
                    }
                    dc->PopLayer();
                }
            }
        }

        // 精致高光内描边（开启动态色彩的收起胶囊带克制莫奈微光描边，画完务必复位 ink 为纯白！）
        if (useMonet && !isExpanded) {
            ink->SetColor(ColorF(monetGlow));
            ink->SetOpacity(isLightField ? 0.38f : 0.28f);
        } else {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(isLightField ? 0.26f : 0.14f);
        }
        drawShellBorder(ink.Get(), 1.0f / scale, 0.f);

        // 1:1 复刻原版 ColorOS 17 Z2 随指弥散光层（150px 径向纯白 9%）+ Z6 近场 1px 光学边（120px 径向纯白 36%）
        if (hasCursor && cursorX >= rect.left && cursorX <= rect.right && cursorY >= rect.top && cursorY <= rect.bottom) {
            ComPtr<ID2D1GradientStopCollection> z2Stops;
            D2D1_GRADIENT_STOP s2[] = {
                {0.00f, ColorF(0xffffffu, 0.09f)},
                {0.50f, ColorF(0xffffffu, 0.035f)},
                {1.00f, ColorF(0xffffffu, 0.0f)},
            };
            if (SUCCEEDED(dc->CreateGradientStopCollection(s2, ARRAYSIZE(s2), &z2Stops))) {
                ComPtr<ID2D1RadialGradientBrush> z2;
                if (SUCCEEDED(dc->CreateRadialGradientBrush(
                        RadialGradientBrushProperties(Point2F(cursorX, cursorY), Point2F(), 150.f, 150.f),
                        z2Stops.Get(), &z2))) {
                    fillShellShape(z2.Get());
                }
            }
            ComPtr<ID2D1GradientStopCollection> z6Stops;
            D2D1_GRADIENT_STOP s6[] = {
                {0.00f, ColorF(0xffffffu, 0.36f)},
                {0.55f, ColorF(0xffffffu, 0.12f)},
                {1.00f, ColorF(0xffffffu, 0.0f)},
            };
            if (SUCCEEDED(dc->CreateGradientStopCollection(s6, ARRAYSIZE(s6), &z6Stops))) {
                ComPtr<ID2D1RadialGradientBrush> z6;
                if (SUCCEEDED(dc->CreateRadialGradientBrush(
                        RadialGradientBrushProperties(Point2F(cursorX, cursorY), Point2F(), 120.f, 120.f),
                        z6Stops.Get(), &z6))) {
                    drawShellBorder(z6.Get(), 1.0f, 0.5f);
                }
            }
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1.f);
    }

    void prepareSatellite(const Frame& frame) {
        const float satCx = canvasWidth * 0.5f;
        if (!satellite) {
            auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,backdrop->GetPixelFormat(),96*scale,96*scale);
            check(dc->CreateBitmap(SizeU(static_cast<UINT>(std::ceil((satCx + 24.f) * scale)),static_cast<UINT>(std::ceil(60*scale))),nullptr,0,props,&satellite));
        }
        ComPtr<ID2D1Image> targetImage;
        dc->GetTarget(&targetImage);
        dc->SetTarget(satellite.Get());
        dc->BeginDraw();
        dc->Clear(ColorF(0,0.f));
        dc->PushAxisAlignedClip(RectF(satCx - 24.f, 11, satCx + 24.f, 59), D2D1_ANTIALIAS_MODE_ALIASED);
        paintShell(RectF(satCx - 21.f, 14, satCx + 21.f, 56), 21.f, *frame.activity, false, false);
        auto center = Point2F(satCx,35);
        auto& secondary = frame.activity->secondary;
        ink->SetOpacity(frame.pressed==Control::cycle ? 0.65f : 1.f);
        ink->SetColor(ColorF(secondary==L"todos" ? 0xf3d79b : 0xa9e6cd));
        if (frame.hover==Control::cycle) {
            ink->SetOpacity(0.14f);
            dc->FillEllipse(Ellipse(center,19,19),ink.Get());
            ink->SetOpacity(frame.pressed==Control::cycle ? 0.65f : 1.f);
        }
        if (secondary==L"todos") {
            dc->DrawLine(Point2F(satCx-7.f,35.f),Point2F(satCx-2.f,40.f),ink.Get(),2.f);
            dc->DrawLine(Point2F(satCx-3.f,40.f),Point2F(satCx+7.f,30.f),ink.Get(),2.f);
        } else if (secondary==L"music") {
            constexpr float heights[]{8,14,10};
            for (int index=0; index<3; ++index) {
                float height = frame.playing && frame.activity->animation ? 6+std::abs(std::sin(frame.age/0.27f+index*1.4f))*9 : heights[index]*0.65f;
                float left = satCx - 6.f + index * 5.f;
                dc->FillRoundedRectangle(RoundedRect(RectF(left,35-height/2,left+2,35+height/2),1,1),ink.Get());
            }
        } else if (secondary==L"quota") {
            // AI 额度卫星岛：同心双环仪表盘 + 品牌 A 徽标
            QuotaRow satRow{L"antigravity", L"AI", L"", L"", 72.f, 55.f, 72.f};
            if (!frame.activity->quotaRows.empty()) satRow = frame.activity->quotaRows.front();
            drawQuotaTileGlyph(satRow, satCx, 35.f, 11.5f, frame.pressed==Control::cycle ? 0.65f : 1.f);
        } else if (secondary==L"resident") {
            // 常驻模式卫星岛新图标：精密青蓝双环系统仪表盘（外环 CPU 青色 + 内环内存湛蓝 + 四方位微刻度 + 柔光核心）
            const float op = frame.pressed == Control::cycle ? 0.65f : 1.f;
            const float cpuPct = frame.activity->residentCpu >= 0
                ? static_cast<float>(std::clamp(frame.activity->residentCpu, 4, 100)) : 68.f;
            const float memPct = frame.activity->residentMem >= 0
                ? static_cast<float>(std::clamp(frame.activity->residentMem, 4, 100)) : 52.f;
            // 四方位 12 / 3 / 6 / 9 点精密微刻度
            ink->SetColor(ColorF(0xffffffu));
            ink->SetOpacity(0.36f * op);
            dc->FillEllipse(Ellipse(Point2F(satCx, 35.f - 15.2f), 0.95f, 0.95f), ink.Get());
            dc->FillEllipse(Ellipse(Point2F(satCx + 15.2f, 35.f), 0.95f, 0.95f), ink.Get());
            dc->FillEllipse(Ellipse(Point2F(satCx, 35.f + 15.2f), 0.95f, 0.95f), ink.Get());
            dc->FillEllipse(Ellipse(Point2F(satCx - 15.2f, 35.f), 0.95f, 0.95f), ink.Get());
            // 外环：CPU 青色进度环 (#22B8CF)
            drawQuotaArc(satCx, 35.f, 11.6f, 2.2f, cpuPct, 0x22b8cfu, 0.96f * op);
            // 内环：内存湛蓝进度环 (#3B82F6)
            drawQuotaArc(satCx, 35.f, 7.6f, 2.0f, memPct, 0x3b82f6u, 0.92f * op);
            // 圆心柔光在线核心
            ink->SetColor(ColorF(0x38bdf8u));
            ink->SetOpacity(0.28f * op);
            dc->FillEllipse(Ellipse(center, 4.0f, 4.0f), ink.Get());
            ink->SetColor(ColorF(0xe0f2feu));
            ink->SetOpacity(0.95f * op);
            dc->FillEllipse(Ellipse(center, 2.0f, 2.0f), ink.Get());
        } else {
            float angle = frame.activity->secondarySecond*std::numbers::pi_v<float>/30;
            dc->DrawEllipse(Ellipse(center,8,8),ink.Get(),1.4f);
            dc->DrawLine(center,Point2F(satCx+std::sin(angle)*5.f,35.f-std::cos(angle)*5.f),ink.Get(),1.4f);
            dc->DrawLine(center,Point2F(satCx+4.f,37.f),ink.Get(),1.4f);
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1);
        dc->PopAxisAlignedClip();
        auto result = dc->EndDraw();
        dc->SetTarget(targetImage.Get());
        check(result);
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

        const bool hasTrack = card.card == Card::music && (!frame.live || !frame.live->key.empty());
        const float badgeSize = std::clamp(c.height - 10.f, 24.f, 28.f);
        const float badgeX = c.left + 6.f;
        const float badgeY = c.top + (c.height - badgeSize) * 0.5f;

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
            // 计时/待办任务栏微条
            const unsigned tint = card.card == Card::todo ? 0x16a34au : 0x2563ebu;
            ink->SetColor(ColorF(tint));
            ink->SetOpacity(light ? 0.14f : 0.22f);
            dc->FillRoundedRectangle(RoundedRect(RectF(badgeX, badgeY, badgeX + badgeSize, badgeY + badgeSize), 8, 8), ink.Get());
            ink->SetOpacity(1.f);
            auto cc = Point2F(badgeX + badgeSize * 0.5f, badgeY + badgeSize * 0.5f);
            if (card.card == Card::todo) {
                dc->DrawLine(Point2F(cc.x - 5, cc.y), Point2F(cc.x - 1, cc.y + 4), ink.Get(), 2.f);
                dc->DrawLine(Point2F(cc.x - 1, cc.y + 4), Point2F(cc.x + 6, cc.y - 4), ink.Get(), 2.f);
            } else {
                dc->DrawEllipse(Ellipse(cc, 7.f, 7.f), ink.Get(), 1.6f);
                dc->DrawLine(cc, Point2F(cc.x, cc.y - 4.5f), ink.Get(), 1.6f);
                dc->DrawLine(cc, Point2F(cc.x + 3.5f, cc.y + 1.5f), ink.Get(), 1.6f);
            }
            float tx = badgeX + badgeSize + 9.f;
            float tw = std::max(40.f, c.left + c.width - tx - 12.f);
            prepLabel(36, card.value.empty() ? card.title : card.value, 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, tw);
            prepLabel(37, card.title, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, tw);
            ink->SetColor(ColorF(textMain));
            text(36, tx, c.top + 1.5f, 1.f);
            ink->SetColor(ColorF(textMuted));
            text(37, tx, c.top + 18.5f, 0.9f);
            if (card.card == Card::timer && card.progress > 0.005f) {
                float rw = std::max(20.f, c.left + c.width - 16.f - tx);
                float ry = c.top + c.height - 5.f;
                ink->SetColor(ColorF(light ? 0x0f172au : 0xffffffu));
                ink->SetOpacity(0.12f);
                dc->FillRoundedRectangle(RoundedRect(RectF(tx, ry, tx + rw, ry + 2.f), 1.f, 1.f), ink.Get());
                ink->SetColor(ColorF(tint));
                ink->SetOpacity(1.f);
                dc->FillRoundedRectangle(RoundedRect(RectF(tx, ry, tx + rw * std::clamp(card.progress, 0.f, 1.f), ry + 2.f), 1.f, 1.f), ink.Get());
            }
            ink->SetColor(ColorF(ColorF::White));
            return;
        }

        // 音乐逐字歌词微条
        if (cover) {
            coverBrush->SetTransform(Matrix3x2F::Scale(badgeSize / cover->GetSize().width, badgeSize / cover->GetSize().height) * Matrix3x2F::Translation(badgeX, badgeY));
            dc->FillRoundedRectangle(RoundedRect(RectF(badgeX, badgeY, badgeX + badgeSize, badgeY + badgeSize), 6, 6), coverBrush.Get());
        } else {
            ink->SetColor(ColorF(badgeBg));
            ink->SetOpacity(badgeBgAlpha);
            dc->FillRoundedRectangle(RoundedRect(RectF(badgeX, badgeY, badgeX + badgeSize, badgeY + badgeSize), 6, 6), ink.Get());
        }
        ink->SetColor(ColorF(light ? 0x0f172au : 0xffffffu));
        ink->SetOpacity(0.10f);
        dc->DrawRoundedRectangle(RoundedRect(RectF(badgeX, badgeY, badgeX + badgeSize, badgeY + badgeSize), 6, 6), ink.Get(), 0.75f);

        auto btns = taskbarWidgetButtons(c);
        float rightBound = c.left + c.width - 12.f;
        if (hovered) {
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
        std::wstring_view mainLine = frame.live ? std::wstring_view(primary) : (frame.alternate ? L"夜の向こう" : L"晚风经过海岸");
        std::wstring subLine;
        if (frame.live) {
            if (card.compactTranslation && !frame.live->translation.empty()) subLine = frame.live->translation;
            else if (!frame.live->title.empty()) subLine = frame.live->artist.empty() ? frame.live->title : (frame.live->title + L" - " + frame.live->artist);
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
                dc->PushAxisAlignedClip(RectF(tx - 1.f, c.top, tx + cutoff, c.top + c.height), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                ink->SetColor(ColorF(light ? 0x0f62feu : card.lyricColor));
                text(36, tx, c.top + 2.f, 1.f);
                dc->PopAxisAlignedClip();
            }
        } else {
            ink->SetColor(ColorF(textMain));
            text(36, tx, c.top + 2.f, 1.f);
        }
        ink->SetColor(ColorF(textMuted));
        text(37, tx, c.top + 18.5f, 0.9f);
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

    void render(const Frame& frame) {
        prepareActivity(frame);
        if (!frame.bottom) updateCover(frame);
        if (frame.live) updateText(frame);
        else if (!frame.bottom && compactFont!=frame.activity->fontSize) {
            compactFont = frame.activity->fontSize;
            label(4,L"晚风经过海岸",L"Noto Sans SC",compactFont,DWRITE_FONT_WEIGHT_SEMI_BOLD,162);
            label(5,L"夜の向こう",L"Noto Sans JP",compactFont,DWRITE_FONT_WEIGHT_SEMI_BOLD,162);
        }
        if (frame.taskbar) {
            dc->BeginDraw();
            dc->Clear(ColorF(0,0.f));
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
                    if (box.width) { coverX = box.left; coverY = box.top; side = box.width; center = coverY + side / 2.f; }
                }
                paintShell(RectF(cardBox.left, cardBox.top, cardBox.left + cardBox.width, cardBox.top + cardBox.height),
                    std::min(cardBox.height * 0.5f, frame.activity->radius), *frame.activity, false, true,
                    frame.age, frame.playing, nullptr, frame.hasCursor, frame.cursorX, frame.cursorY);
                auto origin = Matrix3x2F::Translation(cardBox.left, cardBox.top);
                dc->SetTransform(origin);
                dc->PushAxisAlignedClip(RectF(0, 0, cardBox.width, cardBox.height), D2D1_ANTIALIAS_MODE_ALIASED);
                if (panel) paintPanel(frame, origin, 1.f, side, coverX, coverY, center);
                else if (frame.activity->card == Card::music) paintMusic(frame, origin, 1.f, 1.f, side, coverX, coverY, center);
                else paintActivity(frame, 1.f, 1.f);
                dc->PopAxisAlignedClip();
                dc->SetTransform(Matrix3x2F::Identity());
            }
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
        // 常驻模式：EdgePeekTop (120x6 顶边微光条)
        if (frame.persistentShape == persistent::Shape::EdgePeekTop && !frame.hiddenStrip) {
            dc->BeginDraw();
            dc->Clear(ColorF(0, 0.f));
            float sx = (canvasWidth - frame.width) * 0.5f;
            float sy = 0.f;
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(frame.edgePeekHovered ? 0.85f : 0.38f);
            dc->FillRoundedRectangle(RoundedRect(RectF(sx, sy, sx + frame.width, sy + frame.height), 3.f, 3.f), ink.Get());
            ink->SetOpacity(1.f);
            check(dc->EndDraw());
            return;
        }
        // 右键隐藏成顶部蓝条时，使用弹簧动画四轴（宽/高/Y/圆角）平滑形变过渡（1:1 对照原版）
        const float stripBlend = frame.hiddenStrip ? std::clamp((22.f - frame.height) / 14.f, 0.f, 1.f)
            : (frame.height < 11.f ? std::clamp((11.f - frame.height) / 6.f, 0.f, 1.f) : 0.f);
        if (stripBlend >= 0.96f) {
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
        if (medium>0 && frame.activity->card==Card::music) progress.prepare(dc.Get(),frame.activity->style,0xffffff);
        float reveal = frame.dual && frame.height>=33.f && frame.width <= (canvasWidth - 60.f) ? std::max(0.f,1-(std::max(0.f, frame.height-42.f))/7.56f) : 0.f;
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
        paintShell(RectF(left, shellTop, left + frame.width, shellTop + frame.height), frame.radius,
            *frame.activity, frame.activity->card == Card::notice, frame.height > 100.f, frame.age, frame.playing, &crystalParams,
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
            dc->DrawBitmap(satellite.Get(), RectF(halfCanvas - 24.f + offset, 11, halfCanvas + 24.f + offset, 59), reveal,
                D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, RectF(halfCanvas - 24.f, 11, halfCanvas + 24.f, 59));
        }
        auto clipOrigin = Matrix3x2F::Translation(left, shellTop);
        dc->SetTransform(clipOrigin);
        dc->PushAxisAlignedClip(RectF(0,0,frame.width,frame.height), D2D1_ANTIALIAS_MODE_ALIASED);
        auto origin = Matrix3x2F::Translation(left + frame.switchOffset, shellTop);
        dc->SetTransform(origin);
        const float miniContentAlpha = frame.morphActive ? frame.miniAlpha : (frame.height < 36.f ? 1.f - effectiveStrip : 0.f);
        const float mainContentAlpha = frame.morphActive ? std::max(frame.classicAlpha, frame.cardAlpha) : (frame.height < 36.f ? 0.f : 1.f - effectiveStrip);
        if (miniContentAlpha > 0.02f && labels[25]) {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(miniContentAlpha);
            dc->DrawTextLayout(Point2F(18,(frame.height-14)/2),labels[25].Get(),ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            ink->SetColor(ColorF(frame.activity->coverBackground ? resolveAccent(*frame.activity) : 0xa9e6cd));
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
            if (frame.persistentShape == persistent::Shape::TierS_Strip && !frame.stripTiles.empty()) {
                paintInlineStrip(frame);
            } else if (panel) paintPanel(frame,origin,large,side,coverX,coverY,center);
            else if (frame.activity->card==Card::music) paintMusic(frame,origin,medium,large,side,coverX,coverY,center);
            else paintActivity(frame,medium,large);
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
        check(dc->EndDraw());
    }

    // 常驻自由拼接长条（TierS_Strip）渲染：支持 Stacked 双行精致风（高 42）与 Inline 单行极简风（高 34）
    void paintInlineStrip(const Frame& frame) {
        const auto& card = *frame.activity;
        const bool inl = (card.persistent.stripStyle == persistent::StripStyle::Inline);
        const float stripH = inl ? 34.f : 42.f;
        const float cy = stripH * 0.5f;
        const float opMul = std::clamp(frame.stripOpacity, 0.2f, 1.f);
        auto drawFixedText = [&](std::wstring_view s, float x, float y, float w, float h, float sz,
                                 DWRITE_FONT_WEIGHT wt, unsigned rgb, float alpha, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER) {
            ComPtr<IDWriteTextFormat> fmt;
            if (FAILED(write->CreateTextFormat(L"Microsoft YaHei UI", nullptr, wt, DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL, sz, L"zh-CN", &fmt))) return;
            fmt->SetTextAlignment(align);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ComPtr<IDWriteTextLayout> layout;
            if (FAILED(write->CreateTextLayout(s.data(), static_cast<UINT32>(s.size()), fmt.Get(), w, h, &layout))) return;
            ComPtr<IDWriteTypography> typo;
            if (SUCCEEDED(write->CreateTypography(&typo))) {
                DWRITE_FONT_FEATURE feat{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
                typo->AddFontFeature(feat);
                layout->SetTypography(typo.Get(), DWRITE_TEXT_RANGE{0, static_cast<UINT32>(s.size())});
            }
            ink->SetColor(ColorF(rgb));
            ink->SetOpacity(alpha * opMul);
            dc->DrawTextLayout(Point2F(x, y), layout.Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1.f);
        };

        auto drawMetricRingTile = [&](float tx, float tw, const wchar_t* letter, const wchar_t* inlLabel,
                                      int pct, const std::wstring& subText, unsigned ringColor) {
            const bool valid = pct >= 0;
            const std::wstring pctStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
            if (inl) {
                drawFixedText(inlLabel, tx, 0.f, 26.f, stripH, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.62f, DWRITE_TEXT_ALIGNMENT_LEADING);
                drawQuotaArc(tx + 34.f, cy, 6.2f, 1.8f, valid ? static_cast<float>(pct) : 0.f, ringColor, (valid ? 0.96f : 0.35f) * opMul);
                drawFixedText(pctStr, tx + 43.f, 0.f, tw - 43.f, stripH, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, valid ? 0.95f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else {
                drawQuotaArc(tx + 10.f, cy, 9.2f, 2.2f, valid ? static_cast<float>(pct) : 0.f, ringColor, (valid ? 0.96f : 0.35f) * opMul);
                drawFixedText(letter, tx + 1.f, cy - 9.f, 18.f, 18.f, 9.f, DWRITE_FONT_WEIGHT_BOLD, ringColor, 0.96f);
                drawFixedText(pctStr, tx + 23.f, 4.f, tw - 23.f, 17.f, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, valid ? 0.96f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
                drawFixedText(subText, tx + 23.f, 21.f, tw - 23.f, 15.f, 9.5f, DWRITE_FONT_WEIGHT_NORMAL, 0xffffffu, 0.58f, DWRITE_TEXT_ALIGNMENT_LEADING);
            }
        };

        SYSTEMTIME st{};
        GetLocalTime(&st);
        static constexpr const wchar_t* kWeekdays[]{L"周日",L"周一",L"周二",L"周三",L"周四",L"周五",L"周六"};

        for (size_t i = 0; i < frame.stripTiles.size(); ++i) {
            const auto& tile = frame.stripTiles[i];
            if (i > 0) {
                const float sepX = tile.x - (inl ? 6.5f : 8.5f);
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.14f * opMul);
                dc->FillRectangle(RectF(sepX, cy - 7.f, sepX + 1.f, cy + 7.f), ink.Get());
            }
            if (static_cast<int>(i) == frame.stripHoverTile) {
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(0.08f * opMul);
                dc->FillRoundedRectangle(RoundedRect(RectF(tile.x - 4.f, 4.f, tile.x + tile.width + 4.f, stripH - 4.f), 12.f, 12.f), ink.Get());
            }

            if (tile.isOverflow) {
                std::wstring badge = L"+" + std::to_wstring(std::max(1, frame.stripOverflowCount));
                drawFixedText(badge, tile.x, 0.f, tile.width, stripH, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.85f);
            } else if (tile.id == L"clock") {
                wchar_t buf[32]{};
                if (!inl && card.persistent.idleClockFormat == persistent::ClockFormat::DateHm) {
                    swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
                    drawFixedText(buf, tile.x, 4.f, tile.width, 18.f, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.96f);
                    wchar_t dbuf[32]{};
                    swprintf_s(dbuf, L"%02u/%02u %s", st.wMonth, st.wDay, kWeekdays[std::min<unsigned>(st.wDayOfWeek, 6)]);
                    drawFixedText(dbuf, tile.x, 22.f, tile.width, 15.f, 9.5f, DWRITE_FONT_WEIGHT_NORMAL, 0xffffffu, 0.58f);
                } else {
                    if (card.persistent.idleClockFormat == persistent::ClockFormat::Hm24) {
                        swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
                    } else if (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24) {
                        swprintf_s(buf, L"%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
                    } else {
                        swprintf_s(buf, L"%02u/%02u %02u:%02u", st.wMonth, st.wDay, st.wHour, st.wMinute);
                    }
                    drawFixedText(buf, tile.x, 0.f, tile.width, stripH, inl ? 12.f : 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.96f);
                }
            } else if (tile.id == L"cpu") {
                std::wstring sub = persistent::fmtGhz(card.residentCpuFreqGhz);
                if (sub.empty()) sub = L"CPU";
                drawMetricRingTile(tile.x, tile.width, L"C", L"CPU", card.residentCpu, sub, 0x22b8cfu);
            } else if (tile.id == L"gpu") {
                std::wstring sub = persistent::fmtGib(card.residentGpuVramGib);
                if (sub.empty()) sub = L"GPU";
                drawMetricRingTile(tile.x, tile.width, L"G", L"GPU", card.residentGpu, sub, 0x6366f1u);
            } else if (tile.id == L"memory") {
                std::wstring sub = persistent::fmtGib(card.residentMemUsedGib);
                if (sub.empty()) sub = L"内存";
                drawMetricRingTile(tile.x, tile.width, L"M", L"RAM", card.residentMem, sub, 0x3b82f6u);
            } else if (tile.id == L"network") {
                if (inl) {
                    std::wstring s = L"↑" + persistent::fmtBytesRate(card.residentNetTxKbps, true)
                                   + L" ↓" + persistent::fmtBytesRate(card.residentNetRxKbps, true);
                    drawFixedText(s, tile.x, 0.f, tile.width, stripH, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.90f);
                } else {
                    std::wstring up = L"↑ " + persistent::fmtBytesRate(card.residentNetTxKbps, false);
                    std::wstring dn = L"↓ " + persistent::fmtBytesRate(card.residentNetRxKbps, false);
                    drawFixedText(up, tile.x, 4.f, tile.width, 16.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x38bdf8u, 0.92f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    drawFixedText(dn, tile.x, 21.f, tile.width, 16.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0x30d158u, 0.92f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
            } else if (tile.id == L"disk") {
                if (inl) {
                    std::wstring s = L"R " + persistent::fmtBytesRate(card.residentDiskReadKbps, true)
                                   + L" W " + persistent::fmtBytesRate(card.residentDiskWriteKbps, true);
                    drawFixedText(s, tile.x, 0.f, tile.width, stripH, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.90f);
                } else {
                    std::wstring r = L"R " + persistent::fmtBytesRate(card.residentDiskReadKbps, false);
                    std::wstring w = L"W " + persistent::fmtBytesRate(card.residentDiskWriteKbps, false);
                    drawFixedText(r, tile.x, 4.f, tile.width, 16.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, 0.88f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    drawFixedText(w, tile.x, 21.f, tile.width, 16.f, 10.f, DWRITE_FONT_WEIGHT_NORMAL, 0xffffffu, 0.62f, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
            } else if (tile.id == L"mic") {
                const float mx = tile.x + tile.width * 0.5f;
                const bool active = card.residentMicMuted || card.residentMicInUse;
                ink->SetColor(ColorF(active ? 0xff9f0au : 0xffffffu));
                ink->SetOpacity((active ? 0.95f : 0.55f) * opMul);
                dc->DrawRoundedRectangle(RoundedRect(RectF(mx - 3.f, cy - 6.5f, mx + 3.f, cy + 1.5f), 3.f, 3.f), ink.Get(), 1.5f);
                dc->DrawLine(Point2F(mx, cy + 2.f), Point2F(mx, cy + 6.5f), ink.Get(), 1.5f);
                dc->DrawLine(Point2F(mx - 3.5f, cy + 6.5f), Point2F(mx + 3.5f, cy + 6.5f), ink.Get(), 1.5f);
                if (card.residentMicMuted) {
                    dc->DrawLine(Point2F(mx - 6.f, cy - 6.f), Point2F(mx + 6.f, cy + 6.f), ink.Get(), 1.6f);
                }
            } else if (tile.id == L"pin") {
                const float px = tile.x + tile.width * 0.5f;
                if (frame.stripPinned) {
                    ink->SetColor(ColorF(0x1677ffu));
                    ink->SetOpacity(0.22f * opMul);
                    dc->FillEllipse(Ellipse(Point2F(px, cy), 10.f, 10.f), ink.Get());
                }
                ink->SetColor(ColorF(frame.stripPinned ? 0x3b82f6u : 0xffffffu));
                ink->SetOpacity((frame.stripPinned ? 0.98f : 0.48f) * opMul);
                dc->FillEllipse(Ellipse(Point2F(px, cy - 2.5f), 3.2f, 3.2f), ink.Get());
                dc->DrawLine(Point2F(px, cy + 0.5f), Point2F(px, cy + 6.5f), ink.Get(), 1.6f);
            } else if (tile.id == L"weather") {
                ink->SetColor(ColorF(card.residentWeatherTemp > -900 ? 0xf59e0bu : 0xffffffu));
                ink->SetOpacity((card.residentWeatherTemp > -900 ? 0.95f : 0.35f) * opMul);
                dc->FillEllipse(Ellipse(Point2F(tile.x + 10.f, cy), 5.5f, 5.5f), ink.Get());
                std::wstring tempStr = card.residentWeatherTemp > -900 ? (std::to_wstring(card.residentWeatherTemp) + L"°") : L"—";
                drawFixedText(tempStr, tile.x + 18.f, 0.f, tile.width - 18.f, stripH, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              0xffffffu, card.residentWeatherTemp > -900 ? 0.95f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else if (tile.id == L"battery") {
                const int pct = card.residentHostBattery;
                const bool valid = pct >= 0;
                const unsigned col = !valid ? 0xffffffu : (pct <= 10 ? 0xef4444u : (pct <= 20 ? 0xff9f0au : 0x30d158u));
                if (inl) {
                    ink->SetColor(ColorF(0xffffffu));
                    ink->SetOpacity(0.65f * opMul);
                    dc->DrawRoundedRectangle(RoundedRect(RectF(tile.x, cy - 5.f, tile.x + 18.f, cy + 5.f), 2.5f, 2.5f), ink.Get(), 1.2f);
                    dc->FillRectangle(RectF(tile.x + 19.f, cy - 2.f, tile.x + 20.5f, cy + 2.f), ink.Get());
                    if (valid) {
                        ink->SetColor(ColorF(col));
                        ink->SetOpacity(0.95f * opMul);
                        dc->FillRoundedRectangle(RoundedRect(RectF(tile.x + 2.f, cy - 3.f, tile.x + 2.f + 14.f * (pct / 100.f), cy + 3.f), 1.5f, 1.5f), ink.Get());
                    }
                    std::wstring pStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
                    drawFixedText(pStr, tile.x + 23.f, 0.f, tile.width - 23.f, stripH, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, valid ? 0.94f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
                } else {
                    drawQuotaArc(tile.x + 11.f, cy, 10.f, 2.2f, valid ? static_cast<float>(pct) : 0.f, col, (valid ? 0.96f : 0.35f) * opMul);
                    std::wstring pStr = valid ? std::to_wstring(pct) : L"—";
                    drawFixedText(pStr, tile.x + 1.f, cy - 9.f, 20.f, 18.f, 9.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, 0xffffffu, valid ? 0.95f : 0.35f);
                }
            } else if (tile.id == L"devices") {
                const int pct = card.residentDeviceBattery;
                const bool valid = pct >= 0;
                const unsigned ringCol = !valid ? 0xffffffu : (pct <= 10 ? 0xef4444u : (pct <= 20 ? 0xf59e0bu : 0x10b981u));
                drawQuotaArc(tile.x + 9.f, cy, 7.2f, 2.f, valid ? static_cast<float>(pct) : 0.f, ringCol, (valid ? 1.f : 0.35f) * opMul);
                std::wstring pStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
                drawFixedText(pStr, tile.x + 19.f, 0.f, tile.width - 19.f, stripH, 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              0xffffffu, valid ? 0.94f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else if (tile.id == L"ai_quota") {
                static constexpr unsigned kRingCols[]{0x22b8cfu, 0xa855f7u, 0x38bdf8u};
                if (!card.residentQuotaPcts.empty()) {
                    const size_t n = std::min<size_t>(card.residentQuotaPcts.size(), 3);
                    const float r = inl ? 7.f : 8.5f;
                    const float step = inl ? 18.f : 20.f;
                    for (size_t k = 0; k < n; ++k) {
                        const int p = card.residentQuotaPcts[k];
                        const unsigned c = p <= 5 ? 0xef4444u : (p <= 15 ? 0xf59e0bu : kRingCols[k % 3]);
                        drawQuotaArc(tile.x + r + 1.f + k * step, cy, r, 2.f, static_cast<float>(p), c, opMul);
                    }
                } else {
                    const int pct = card.residentQuotaPct;
                    const bool valid = pct >= 0;
                    const unsigned ringCol = !valid ? 0xffffffu : (pct <= 5 ? 0xef4444u : (pct <= 10 ? 0xf59e0bu : 0x22b8cfu));
                    drawQuotaArc(tile.x + 9.f, cy, 7.5f, 2.f, valid ? static_cast<float>(pct) : 0.f, ringCol, (valid ? 1.f : 0.35f) * opMul);
                    std::wstring pStr = valid ? (std::to_wstring(pct) + L"%") : L"—";
                    drawFixedText(pStr, tile.x + 20.f, 0.f, tile.width - 20.f, stripH, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  0xffffffu, valid ? 0.94f : 0.35f, DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            } else if (tile.id == L"todo") {
                const unsigned pending = card.todoTotalCount >= card.todoDoneCount ? (card.todoTotalCount - card.todoDoneCount) : 0;
                ink->SetColor(ColorF(0x1677ffu));
                ink->SetOpacity(0.95f * opMul);
                dc->DrawEllipse(Ellipse(Point2F(tile.x + 9.f, cy), 5.5f, 5.5f), ink.Get(), 1.6f);
                std::wstring tStr = std::to_wstring(pending) + L" 项";
                drawFixedText(tStr, tile.x + 19.f, 0.f, tile.width - 19.f, stripH, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              0xffffffu, 0.94f, DWRITE_TEXT_ALIGNMENT_LEADING);
            } else if (tile.id == L"system_load") {
                std::wstring cpuStr = card.residentCpu >= 0 ? (L"CPU " + std::to_wstring(card.residentCpu) + L"%") : L"CPU —";
                std::wstring memStr = card.residentMem >= 0 ? (L"MEM " + std::to_wstring(card.residentMem) + L"%") : L"MEM —";
                drawFixedText(cpuStr, tile.x, inl ? 2.f : 5.f, tile.width, 15.f, 10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                              0xffffffu, card.residentCpu >= 0 ? 0.92f : 0.35f);
                drawFixedText(memStr, tile.x, inl ? 17.f : 21.f, tile.width, 15.f, 10.f, DWRITE_FONT_WEIGHT_NORMAL,
                              0xffffffu, card.residentMem >= 0 ? 0.65f : 0.35f);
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
            ink->SetOpacity(0.22f*(1-medium));
            dc->DrawRoundedRectangle(RoundedRect(RectF(coverX,coverY,coverX+side,coverY+side),rounding,rounding),ink.Get(),0.85f);
        }
        dc->SetTransform(origin);
    }

    void text(size_t index,float xpos,float ypos,float opacity) {
        ink->SetOpacity(opacity);
        dc->DrawTextLayout(Point2F(xpos,ypos),labels[index].Get(),ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
    }

    void lyric(const Frame& frame,size_t index,float titleX,float ypos,float opacity) {
        const auto& live = frame.live;
        if (!live || !frame.activity->wordHighlight || !live->wordEnd || live->wordEnd>live->line.size()) {
            text(index,titleX,ypos,opacity);
            return;
        }
        auto edge = [&](UINT32 offset) {
            float horizontal{}, vertical{};
            DWRITE_HIT_TEST_METRICS metrics{};
            labels[index]->HitTestTextPosition(offset ? offset-1 : 0,offset!=0,&horizontal,&vertical,&metrics);
            return horizontal;
        };
        float cutoff = std::lerp(edge(live->wordStart),edge(live->wordEnd),frame.wordFraction);
        text(index,titleX,ypos,opacity*0.54f);
        if (cutoff>0) {
            dc->PushAxisAlignedClip(RectF(titleX-2,0,titleX+cutoff,frame.height),D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            ink->SetColor(ColorF(frame.activity->lyricColor));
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
            if (id==3) lyric(frame,27+id,box.left,box.top,1);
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
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(hot ? 0.24f : 0.18f);
                dc->FillRoundedRectangle(RoundedRect(RectF(start,centerY-2.f,start+length,centerY+2.f),2.f,2.f),ink.Get());
                float comet = length*std::clamp(frame.progress,0.f,1.f);
                if (comet>0.8f) {
                    float half = std::min(hot ? 2.6f : 2.2f,comet/2);
                    fill->SetStartPoint(Point2F(start,centerY));
                    fill->SetEndPoint(Point2F(start+comet,centerY));
                    fill->SetOpacity(1.f);
                    dc->FillRoundedRectangle(RoundedRect(RectF(start,centerY-half,start+comet,centerY+half),half,half),fill.Get());
                }
            } else {
                progress.draw(dc.Get(),style,start,centerY,length,
                    frame.progress,1,frame.age*4,frame.age*36,frame.playing && frame.activity->animation);
            }
            if (style.glow) drawCometGlow(frame,start,centerY,length,1.f,hot,seeking);
        }
        controls(frame,1,origin,&panel);
        if (amount<1) dc->PopLayer();
    }

    void drawCometGlow(const Frame& frame, float start, float rail, float length, float opacity, bool hot, bool seeking) {
        float comet = length * std::clamp(frame.progress, 0.f, 1.f);
        if (comet <= 0.8f || opacity <= 0.01f) return;
        float tip = start + comet;
        float pulse = (frame.playing ? 1.f + 0.06f * std::sin(frame.age * 4.3982f) : 0.92f) * (seeking ? 1.32f : hot ? 1.16f : 1.f);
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
                dc->CreateRadialGradientBrush(RadialGradientBrushProperties(Point2F(), Point2F(), 40.f, 12.f), ogsc.Get(), &cometOuterBrush);
            }
            if (SUCCEEDED(dc->CreateGradientStopCollection(coreStops, ARRAYSIZE(coreStops), &cgsc))) {
                dc->CreateRadialGradientBrush(RadialGradientBrushProperties(Point2F(), Point2F(), 20.f, 5.f), cgsc.Get(), &cometCoreBrush);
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

    void paintMusic(const Frame& frame,const Matrix3x2F& origin,float medium,float large,float side,float coverX,float coverY,float center) {
        auto pill = [&](float xpos, float ypos, float width, float height, float opacity) {
            ink->SetOpacity(opacity);
            float corner = std::min(width,height)/2;
            dc->FillRoundedRectangle(RoundedRect(RectF(xpos,ypos,xpos+width,ypos+height),corner,corner),ink.Get());
        };
        paintCover(frame,origin,medium,large,side,coverX,coverY,center);
        auto reveal = [](float value) {
            float amount = std::clamp((value-0.24f)/0.66f,0.f,1.f);
            return amount*amount*(3-2*amount);
        };
        float content = reveal(medium), expanded = reveal(large);
        float titleX = coverX + side + 8 + 6*medium - large;
        float reserve = 36.f+24*medium;
        dc->PushAxisAlignedClip(RectF(titleX-2,0,frame.width-reserve,frame.height),D2D1_ANTIALIAS_MODE_ALIASED);
        // 切行歌词垂直滚动过渡（280ms cubic ease-out，收起态胶囊与展开卡片同步生效）
        float swapEase = 1.f;
        if (lyricSwapping && frame.activity->animation) {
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
        const float inDy = (1.f - swapEase) * 14.f;
        const float outDy = -swapEase * 14.f;
        const float inAlpha = swapEase;
        const float outAlpha = 1.f - swapEase;

        if (content<1) {
            float lift = labels[6] ? 7.f : 0.f;
            float availW = std::max(20.f, (frame.width - reserve) - titleX);
            auto marqueeX = [&](unsigned idx) -> float {
                float wText = measure(idx);
                if (wText <= availW) return titleX + (availW - wText) * 0.5f;
                float overflow = wText - availW + 6.f;
                constexpr float speed = 34.f;
                constexpr float pause = 0.85f;
                float travel = overflow / speed;
                float cycle = travel + pause * 2.f;
                float t = std::fmod(std::max(0.f, frame.age), cycle);
                float shift = (t <= pause) ? 0.f : (t >= pause + travel ? overflow : (t - pause) * speed);
                return titleX - shift;
            };
            unsigned mainIdx = frame.alternate ? 5u : 4u;
            float baseY = center - 10 - lift - (compactFont - 14) * 0.68f;
            if (outAlpha > 0.02f && prevCompactLine) {
                DWRITE_TEXT_METRICS pm{};
                prevCompactLine->GetMetrics(&pm);
                float px = pm.width <= availW ? titleX + (availW - pm.width) * 0.5f : titleX;
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity((1 - content) * outAlpha * 0.85f);
                dc->DrawTextLayout(Point2F(px, baseY + outDy), prevCompactLine.Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                if (prevCompactSub) {
                    DWRITE_TEXT_METRICS sm{};
                    prevCompactSub->GetMetrics(&sm);
                    float spx = sm.width <= availW ? titleX + (availW - sm.width) * 0.5f : titleX;
                    ink->SetOpacity((1 - content) * outAlpha * 0.65f);
                    dc->DrawTextLayout(Point2F(spx, center + 1 + outDy), prevCompactSub.Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                }
            }
            lyric(frame, mainIdx, marqueeX(mainIdx), baseY + inDy, (1 - content) * inAlpha);
            if (labels[6]) text(6, marqueeX(6), center + 1 + inDy, (1 - content) * 0.78f * inAlpha);
        }
        if (content>0) {
            float expY = 18 + 6 * (1 - content);
            if (outAlpha > 0.02f && prevExpandedLine) {
                ink->SetColor(ColorF(ColorF::White));
                ink->SetOpacity(content * outAlpha * 0.85f);
                dc->DrawTextLayout(Point2F(titleX, expY + outDy), prevExpandedLine.Get(), ink.Get(), D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            }
            lyric(frame, frame.alternate ? 2 : 0, titleX, expY + inDy, content * inAlpha);
            text(frame.alternate ? 3 : 1, titleX, 45 + 6 * (1 - content), 0.56f * content);
        }
        dc->PopAxisAlignedClip();
        if (expanded<1) {
            constexpr float heights[]{8,15,20,13,7}, frequencies[]{175,142,128,156,188}, phases[]{0,1.15f,2.35f,3.6f,4.8f};
            ink->SetColor(ColorF(0xf2c75c));
            for (int index=0; index<5; ++index) {
                float wave = 0.65f+0.35f*std::sin(frame.age*1000/frequencies[index]+phases[index]);
                float height = std::max(3.2f,heights[index]*(frame.playing ? 0.28f+0.65f*wave : 0.34f));
                pill(frame.width-28+index*3.6f,center-height/2,2.2f,height,1-expanded);
            }
            ink->SetColor(ColorF(ColorF::White));
        }
        if (expanded>0) {
            float badge = frame.width-48;
            // 右上角显示播放来源应用的真实图标（按 source 缓存，无图标时回退红底音符）
            std::wstring srcId = frame.live ? frame.live->source : std::wstring{};
            if (srcId != displayedSource) {
                displayedSource = srcId;
                sourceIcon = srcId.empty() ? nullptr : loadAppIcon(srcId);
            }
            if (sourceIcon) {
                ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
                if (SUCCEEDED(factory->CreateRoundedRectangleGeometry(RoundedRect(RectF(badge, 18, badge + 30, 48), 7.f, 7.f), &clipGeo))) {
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
            float start = 24 + (MusicLayout::railLeft-24)*large;
            float length = frame.width-2*start;
            float comet = length*frame.progress;
            bool seeking = frame.pressed==Control::seek;
            bool hot = frame.hover==Control::seek || seeking;
            const auto& style = frame.activity->style;
            bool classic = style.bar==L"Normal" && !style.enabled;
            if (classic) pill(start,rail-2.4f,length,4.8f,(hot ? 0.21f : 0.16f)*medium);
            else progress.draw(dc.Get(),style,start,rail,length,frame.progress,medium,frame.age*4,frame.age*36,frame.playing && frame.activity->animation);
            if (classic && comet>0.8f) {
                float half = std::min(hot ? 2.8f : 2.5f,comet/2);
                fill->SetStartPoint(Point2F(start,rail));
                fill->SetEndPoint(Point2F(start+comet,rail));
                fill->SetOpacity(medium);
                dc->FillRoundedRectangle(RoundedRect(RectF(start,rail-half,start+comet,rail+half),half,half),fill.Get());
            }
            if (style.glow && comet>0.8f) {
                drawCometGlow(frame,start,rail,length,medium,hot,seeking);
            }
            if (expanded > 0) {
                auto timestamp = [&](float xpos, int seconds) {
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

Renderer::Renderer() = default;
Renderer::~Renderer() = default;
void Renderer::TrimMemory() {
    if (!resources || !resources->gpu) return;
    ComPtr<IDXGIDevice3> dxgi3;
    if (SUCCEEDED(resources->gpu.As(&dxgi3)) && dxgi3) {
        dxgi3->Trim();
    }
}
void Renderer::SuspendRenderer() {
    TrimMemory();
    resources.reset();
}
void Renderer::ResumeRenderer(HWND window, UINT dpi,const Renderer* anchor,float surfaceWidth,float surfaceHeight) {
    auto next = std::make_unique<Resources>();
    next->setup(window,dpi,anchor,false,surfaceWidth,surfaceHeight);
    resources = std::move(next);
}
void Renderer::draw(const Frame& frame) { resources->paint(frame,captured); }
float Renderer::compactWidth(const Frame& frame) { return resources->compactWidth(frame); }
std::wstring Renderer::preview(const Frame& frame,const std::optional<ProgressPreview>& progress) {
    if (resources) return resources->preview(frame,progress);
    if (!progress && !frame.layoutPreview) return {};
    Resources offscreen;
    offscreen.setup(nullptr,144,nullptr,frame.layoutPreview);
    return offscreen.preview(frame,progress);
}
}
