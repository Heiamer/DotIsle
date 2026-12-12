#include "renderer.h"
#include <initguid.h>
#include "crystal.h"
#include "progress.h"
#include "transport.h"
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wincrypt.h>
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
    ComPtr<ID2D1Bitmap1> cover, backdrop, deviceIcon, satellite;
    DeviceKind displayedDevice = DeviceKind::none;
    ComPtr<ID2D1BitmapBrush1> coverBrush;
    ComPtr<ID2D1SolidColorBrush> ink;
    ComPtr<ID2D1PathGeometry> triangle, heart, speaker;
    ComPtr<ID2D1RadialGradientBrush> mist;
    ComPtr<ID2D1LinearGradientBrush> fill;
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteFontCollection1> collection;
    ProgressPainter progress;
    TransportPainter transport;
    std::array<ComPtr<IDWriteTextLayout>, 36> labels;
    std::array<std::wstring,36> cached;
    std::optional<PanelGeometry> cachedPanel;
    std::shared_ptr<const Artwork> lastArt;
    std::wstring primary, lastTitle, lastArtist, lastTranslation;
    float compactFont = 14, secondFont = 0, measuredLine = 0, miniFont = 0, measuredMini = 0;
    bool hasLyrics = false, liveLabels = false;
    float scale;
    fs::path captureDir, demoCover;

    void setup(HWND window, UINT dpi,const Renderer* anchor = nullptr,bool layoutPreview = false) {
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
        desc.Width = static_cast<UINT>(std::ceil(canvasWidth * scale));
        desc.Height = static_cast<UINT>(std::ceil(canvasHeight * scale));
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
        const D2D1_GRADIENT_STOP bar[]{{0,ColorF(ColorF::White,0.75f)},{0.7f,ColorF(ColorF::White)},{1,ColorF(ColorF::White)}};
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
        std::wstring_view subtitle = card.compactTranslation && !card.mini && !live.line.empty() ? std::wstring_view(live.translation) : std::wstring_view{};
        float size = subtitle.empty() ? card.fontSize : std::min(card.fontSize,15.f);
        float smaller = std::clamp(card.fontSize*0.78f,9.f,11.5f);
        if (primary!=line || compactFont!=size || subtitle!=cached[6] || smaller!=secondFont) {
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
        float nominal = frame.dual ? 288.f : 250.f;
        if (card.card!=Card::music) return nominal;
        float limit = frame.dual ? 376.f : 476.f;
        if (!card.autoCompact) return std::min(limit,card.compactWidth);
        if (!frame.live || frame.live->key.empty()) return std::min(nominal,card.maxCompact);
        updateText(frame);
        if (card.mini) prepareMini(frame);
        float extent = card.mini ? measuredMini+48 : measuredLine+100;
        return std::clamp(std::ceil(extent*scale)/scale,140.f,std::min(limit,card.maxCompact));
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
        auto draw = [&](const Button& button,float row,float ratio) {
            bool disabled = frame.live && button.control!=Control::settings && button.control!=Control::translation &&
                (button.control==Control::like || frame.live->key.empty());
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
            if (seconds>=3600) swprintf_s(buffer,L"%d:%02d:%02d",seconds/3600,seconds/60%60,seconds%60);
            else swprintf_s(buffer,L"%02d:%02d",seconds/60,seconds%60);
            prepare(id,buffer,12);
        };
        timestamp(7,static_cast<int>(live && frame.pressed!=Control::seek ? live->position : frame.progress*frame.duration));
        timestamp(8,static_cast<int>(frame.duration));
        if (changed) cachedPanel = panel;
    }

    void prepareActivity(const Frame& frame) {
        const auto& card = *frame.activity;
        if (displayedDevice!=card.device) {
            deviceIcon.Reset();
            displayedDevice = card.device;
            if (card.device!=DeviceKind::none) {
                constexpr const wchar_t* names[]{L"",L"headphones",L"speaker",L"gamepad",L"mouse",L"keyboard",L"phone",L"hard-drive",L"usb-drive"};
                auto path = demoCover.parent_path()/L"DeviceIcons"/(std::wstring(names[static_cast<unsigned>(card.device)])+L"-128.png");
                if (fs::is_regular_file(path)) deviceIcon = loadBitmap(path,128);
            }
        }
        auto prepare = [&](unsigned index,std::wstring_view content,float size,float width,bool centered = false) {
            if (labels[index] && cached[index]==content) return;
            cached[index] = content;
            const auto family = content.find_first_not_of(L"0123456789:.")==std::wstring_view::npos ? L"Google Sans Flex" : L"Noto Sans SC";
            label(index,content,family,size,DWRITE_FONT_WEIGHT_SEMI_BOLD,width);
            if (centered) check(labels[index]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
        };
        if (frame.bottom) {
            prepare(19,card.title,14,105);
            prepare(21,card.value,13,82,true);
            return;
        }
        if (card.card==Card::music) return;
        prepare(18,card.title,14,117);
        prepare(19,card.title,18,190);
        prepare(20,card.detail,13,207);
        prepare(21,card.value,14,72,true);
        prepare(22,card.value,29,150,true);
        if (card.primary.empty()) return;
        prepare(23,card.primary==L"pause" ? L"暂停" : card.primary==L"next" ? L"下一阶段" : card.primary==L"restart" ? L"重新开始" : card.primary==L"todoComplete" ? L"完成" : L"继续",14,146,true);
        prepare(24,card.auxiliary==L"lap" ? L"计次" : card.auxiliary==L"extend5" ? L"延长 5 分钟" : card.auxiliary==L"todoSnooze" ? L"推迟 10 分钟" : L"重置",14,146,true);
    }

    void paintActivity(const Frame& frame,float medium,float large) {
        const auto& card = *frame.activity;
        auto text = [&](unsigned index,float xpos,float ypos,float alpha) {
            ink->SetOpacity(alpha);
            dc->DrawTextLayout(Point2F(xpos,ypos),labels[index].Get(),ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        };
        auto center = Point2F(25+10*medium,21+20*medium);
        if (frame.bottom) {
            ink->SetOpacity(1);
            ink->SetColor(ColorF(card.running ? 0xa9e6cd : 0xb2b7bc));
            dc->DrawEllipse(Ellipse(Point2F(23,22),8,8),ink.Get(),1.5f);
            if (card.running) dc->FillEllipse(Ellipse(Point2F(23,22),4,4),ink.Get());
            text(21,145,12,1);
            ink->SetColor(ColorF(ColorF::White));
            text(19,43,11,1);
            return;
        }
        float radius = 10+4*medium;
        ink->SetColor(ColorF(card.card==Card::todo ? 0xf3d79b : 0xa9e6cd));
        ink->SetOpacity(1);
        if (deviceIcon) {
            float half = 15+9*medium;
            dc->DrawBitmap(deviceIcon.Get(),RectF(center.x-half,center.y-half,center.x+half,center.y+half),1,D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        } else if (card.card==Card::todo) {
            dc->DrawEllipse(Ellipse(center,radius,radius),ink.Get(),2);
            dc->DrawLine(Point2F(center.x-5,center.y),Point2F(center.x-1,center.y+4),ink.Get(),2);
            dc->DrawLine(Point2F(center.x-1,center.y+4),Point2F(center.x+6,center.y-4),ink.Get(),2);
        } else {
            dc->DrawEllipse(Ellipse(center,radius,radius),ink.Get(),2);
            dc->DrawLine(center,Point2F(center.x,center.y-radius*0.68f),ink.Get(),2);
            dc->DrawLine(center,Point2F(center.x+radius*0.55f,center.y+2),ink.Get(),2);
        }
        ink->SetColor(ColorF(ColorF::White));
        if (medium<1) {
            text(18,44,11,1-medium);
            text(21,frame.width-82,11,1-medium);
        }
        if (medium>0) {
            text(19,deviceIcon ? 70.f : 60.f,16,medium);
            text(20,deviceIcon ? 70.f : 60.f,45,medium*0.64f);
            text(22,frame.width-161,19,medium);
            if (card.card==Card::timer) {
                ink->SetOpacity(0.18f*medium);
                dc->FillRoundedRectangle(RoundedRect(RectF(26,76,frame.width-26,80),2,2),ink.Get());
                ink->SetOpacity(medium);
                if (card.progress>0) dc->FillRoundedRectangle(RoundedRect(RectF(26,76,26+(frame.width-52)*card.progress,80),2,2),ink.Get());
            }
        }
        if (large>0 && !card.primary.empty()) {
            for (auto control : {Control::auxiliary,Control::primary}) {
                bool main = control==Control::primary, hot = frame.hover==control, pressed = frame.pressed==control;
                float left = (main ? ActivityLayout::primary : ActivityLayout::auxiliary)-ActivityLayout::width/2;
                ink->SetColor(ColorF(main ? (pressed ? 0x1858d6 : hot ? 0x357bff : 0x1f6bff) : 0xffffff));
                ink->SetOpacity(large*(main ? 1.f : pressed ? 0.27f : hot ? 0.21f : 0.14f));
                dc->FillRoundedRectangle(RoundedRect(RectF(left,106,left+ActivityLayout::width,148),21,21),ink.Get());
                ink->SetColor(ColorF(ColorF::White));
                text(main ? 23 : 24,left,117,large);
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

    void prepareSatellite(const Frame& frame) {
        if (!satellite) {
            auto props = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,backdrop->GetPixelFormat(),96*scale,96*scale);
            check(dc->CreateBitmap(SizeU(static_cast<UINT>(std::ceil(264*scale)),static_cast<UINT>(std::ceil(60*scale))),nullptr,0,props,&satellite));
        }
        CrystalParams params{42,42,21,scale,frame.age,2,21,21,frame.alternate ? 1.f : 0.f,10,{}};
        check(crystal->SetValue(0,D2D1_PROPERTY_TYPE_BLOB,reinterpret_cast<const BYTE*>(&params),sizeof(params)));
        ComPtr<ID2D1Image> targetImage;
        dc->GetTarget(&targetImage);
        dc->SetTarget(satellite.Get());
        dc->BeginDraw();
        dc->Clear(ColorF(0,0.f));
        dc->PushAxisAlignedClip(RectF(216,11,264,59),D2D1_ANTIALIAS_MODE_ALIASED);
        dc->DrawImage(crystal.Get());
        auto center = Point2F(240,35);
        auto& secondary = frame.activity->secondary;
        ink->SetOpacity(frame.pressed==Control::cycle ? 0.65f : 1.f);
        ink->SetColor(ColorF(secondary==L"todos" ? 0xf3d79b : 0xa9e6cd));
        if (frame.hover==Control::cycle) {
            ink->SetOpacity(0.14f);
            dc->FillEllipse(Ellipse(center,19,19),ink.Get());
            ink->SetOpacity(frame.pressed==Control::cycle ? 0.65f : 1.f);
        }
        if (secondary==L"todos") {
            dc->DrawLine(Point2F(233,35),Point2F(238,40),ink.Get(),2);
            dc->DrawLine(Point2F(237,40),Point2F(247,30),ink.Get(),2);
        } else if (secondary==L"music") {
            constexpr float heights[]{8,14,10};
            for (int index=0; index<3; ++index) {
                float height = frame.playing && frame.activity->animation ? 6+std::abs(std::sin(frame.age/0.27f+index*1.4f))*9 : heights[index]*0.65f;
                float left = 234.f+index*5;
                dc->FillRoundedRectangle(RoundedRect(RectF(left,35-height/2,left+2,35+height/2),1,1),ink.Get());
            }
        } else {
            float angle = frame.activity->secondarySecond*std::numbers::pi_v<float>/30;
            dc->DrawEllipse(Ellipse(center,8,8),ink.Get(),1.4f);
            dc->DrawLine(center,Point2F(240+std::sin(angle)*5,35-std::cos(angle)*5),ink.Get(),1.4f);
            dc->DrawLine(center,Point2F(244,37),ink.Get(),1.4f);
        }
        ink->SetColor(ColorF(ColorF::White));
        ink->SetOpacity(1);
        dc->PopAxisAlignedClip();
        auto result = dc->EndDraw();
        dc->SetTarget(targetImage.Get());
        check(result);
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
        if (frame.height<42) {
            prepareMini(frame);
            if (labels[25]->GetMaxWidth()!=frame.width-36) check(labels[25]->SetMaxWidth(frame.width-36));
        } else if (frame.height==42 && frame.activity->card==Card::music) {
            for (unsigned index : {4u,5u,6u}) {
                if (labels[index] && labels[index]->GetMaxWidth()!=frame.width-88) check(labels[index]->SetMaxWidth(frame.width-88));
            }
        }
        float left = (canvasWidth - frame.width) / 2;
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
        float reveal = frame.dual && frame.height>=42 && frame.width<=380 ? std::max(0.f,1-(frame.height-42)/7.56f) : 0.f;
        if (reveal>0) prepareSatellite(frame);
        else satellite.Reset();
        CrystalParams params{frame.width,frame.height,frame.radius,scale,frame.age,frame.rippleAge,
            coverX + side / 2,center,frame.alternate ? 1.f : 0.f,side/2,{}};
        check(crystal->SetValue(0, D2D1_PROPERTY_TYPE_BLOB, reinterpret_cast<const BYTE*>(&params), sizeof(params)));
        dc->BeginDraw();
        dc->Clear(ColorF(0,0.f));
        dc->DrawImage(crystal.Get());
        if (reveal>0) {
            float offset = std::round((Satellite::center(frame.width)-240)*scale)/scale;
            dc->DrawBitmap(satellite.Get(),RectF(216+offset,11,264+offset,59),reveal,D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR,RectF(216,11,264,59));
        }
        auto origin = Matrix3x2F::Translation(left,top);
        dc->SetTransform(origin);
        dc->PushAxisAlignedClip(RectF(0,0,frame.width,frame.height), D2D1_ANTIALIAS_MODE_ALIASED);
        if (frame.height<42) {
            ink->SetColor(ColorF(ColorF::White));
            ink->SetOpacity(1);
            dc->DrawTextLayout(Point2F(18,(frame.height-14)/2),labels[25].Get(),ink.Get(),D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
            ink->SetColor(ColorF(0xa9e6cd));
            dc->FillEllipse(Ellipse(Point2F(11,frame.height/2),2.5f,2.5f),ink.Get());
            ink->SetColor(ColorF(ColorF::White));
        } else if (panel) paintPanel(frame,origin,large,side,coverX,coverY,center);
        else if (frame.activity->card==Card::music) paintMusic(frame,origin,medium,large,side,coverX,coverY,center);
        else paintActivity(frame,medium,large);
        dc->PopAxisAlignedClip();
        dc->SetTransform(Matrix3x2F::Identity());
        check(dc->EndDraw());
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
        if (rail.width>8) progress.draw(dc.Get(),frame.activity->style,rail.left+4,rail.top+rail.height/2,rail.width-8,
            frame.progress,1,frame.age*4,frame.age*36,frame.playing && frame.activity->animation);
        controls(frame,1,origin,&panel);
        if (amount<1) dc->PopLayer();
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
        if (content<1) {
            float lift = labels[6] ? 7.f : 0.f;
            lyric(frame,frame.alternate ? 5 : 4,titleX,center-10-lift-(compactFont-14)*0.68f,1-content);
            if (labels[6]) text(6,titleX,center+1,(1-content)*0.72f);
        }
        if (content>0) {
            lyric(frame,frame.alternate ? 2 : 0,titleX,18+6*(1-content),content);
            text(frame.alternate ? 3 : 1,titleX,45+6*(1-content),0.56f*content);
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
            ink->SetOpacity(expanded);
            ink->SetColor(ColorF(0xe60026));
            dc->FillRoundedRectangle(RoundedRect(RectF(badge,18,badge+30,48),8,8),ink.Get());
            ink->SetColor(ColorF(ColorF::White));
            dc->FillEllipse(Ellipse(Point2F(badge+12,38),4,3),ink.Get());
            pill(badge+14,25,2,13,expanded);
            dc->DrawLine(Point2F(badge+15,26),Point2F(badge+22,29),ink.Get(),3);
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
                float pulse = (frame.playing ? 1+0.05f*std::sin(frame.age*4.3982f) : 0.9f)*(seeking ? 1.35f : hot ? 1.18f : 1.f);
                float span = std::min(40*pulse,comet*0.60f+3);
                float rise = std::min(14*pulse,span*0.55f);
                auto spot = Point2F(start+comet-span*0.62f,rail);
                mist->SetCenter(spot);
                mist->SetRadiusX(span);
                mist->SetRadiusY(rise);
                mist->SetOpacity(medium);
                dc->FillEllipse(Ellipse(spot,span,rise),mist.Get());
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
                timestamp(18,static_cast<int>(frame.live && frame.pressed!=Control::seek ? frame.live->position : frame.progress*frame.duration));
                timestamp(frame.width-54,static_cast<int>(frame.duration));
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
void Renderer::SuspendRenderer() { resources.reset(); }
void Renderer::ResumeRenderer(HWND window, UINT dpi,const Renderer* anchor) {
    auto next = std::make_unique<Resources>();
    next->setup(window,dpi,anchor);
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
