#include "quota_logos.h"
#include <wincodec.h>
#include <algorithm>
#include <cwctype>
#include <d2d1_1.h>
#include <string>
#include <vector>
#include "quota_atlas.h"

namespace island {
namespace {
using Microsoft::WRL::ComPtr;

// Decode once per process. Only CPU pixels survive a device reset.
struct Atlas {
    UINT cell = 0;
    std::vector<BYTE> pixels;
    Atlas() {
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        UINT width = 0, height = 0;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateStream(&stream)) ||
            FAILED(stream->InitializeFromMemory(quotaPng,sizeof(quotaPng))) ||
            FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder)) ||
            FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&width,&height)) ||
            width<2 || width%2 || height!=width/2*quotaRows || FAILED(factory->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return;
        pixels.resize(width*height*4);
        if (SUCCEEDED(converter->CopyPixels(nullptr,width*4,static_cast<UINT>(pixels.size()),pixels.data()))) cell = width/2;
    }
};

const Atlas& sharedAtlas() {
    static const Atlas atlas;
    return atlas;
}

bool containsAsciiIgnoreCase(std::wstring_view haystack, std::wstring_view needle) noexcept {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (std::towlower(haystack[i + j]) != std::towlower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}
}

bool QuotaLogos::lookupPixels(std::wstring_view provider, bool dark, QuotaLogoPixels& out) noexcept {
    out = {};
    if (provider.empty()) return false;
    const auto* entry = std::find_if(std::begin(quotaProviders), std::end(quotaProviders),
                                     [&](const auto& item) { return provider == item.id; });
    if (entry == std::end(quotaProviders)) return false;
    const Atlas& atlas = sharedAtlas();
    if (!atlas.cell) return false;
    const UINT cell = atlas.cell;
    out.data = atlas.pixels.data() + (entry->row * 2 * cell + unsigned(dark)) * cell * 4;
    out.cell = cell;
    out.stride = cell * 8;
    return true;
}

std::wstring_view QuotaLogos::inferAgentProvider(std::wstring_view cardId, std::wstring_view title) noexcept {
    auto match = [&](std::wstring_view text) -> std::wstring_view {
        if (text.empty()) return {};
        if (containsAsciiIgnoreCase(text, L"antigravity") || containsAsciiIgnoreCase(text, L"agy")) return L"antigravity";
        if (containsAsciiIgnoreCase(text, L"claude")) return L"claude";
        if (containsAsciiIgnoreCase(text, L"codex")) return L"codex";
        if (containsAsciiIgnoreCase(text, L"cursor")) return L"cursor";
        if (containsAsciiIgnoreCase(text, L"gemini")) return L"gemini";
        if (containsAsciiIgnoreCase(text, L"opencode")) return L"opencode";
        if (containsAsciiIgnoreCase(text, L"qoder")) return L"qoder";
        if (containsAsciiIgnoreCase(text, L"trae")) return L"trae";
        if (containsAsciiIgnoreCase(text, L"deepseek")) return L"deepseek";
        if (containsAsciiIgnoreCase(text, L"kimi")) return L"kimi";
        if (containsAsciiIgnoreCase(text, L"grok")) return L"grokbot";
        if (containsAsciiIgnoreCase(text, L"zcode")) return L"zcode";
        return {};
    };
    if (auto p = match(cardId); !p.empty()) return p;
    return match(title);
}

bool QuotaLogos::draw(ID2D1RenderTarget* target, std::wstring_view provider, bool dark,
                      float cx, float cy, float size, float opacity) {
    const auto* entry = std::find_if(std::begin(quotaProviders),std::end(quotaProviders),
                                     [&](const auto& item) { return provider==item.id; });
    if (entry==std::end(quotaProviders)) return false;
    const Atlas& atlas = sharedAtlas();
    if (!atlas.cell) return false;
    const UINT cell = atlas.cell;
    auto& bitmap = bitmaps[entry->row*2 + unsigned(dark)];
    if (!bitmap) {
        const auto* data = atlas.pixels.data() + (entry->row*2*cell + unsigned(dark))*cell*4;
        const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(target->CreateBitmap(D2D1::SizeU(cell,cell),data,cell*8,props,&bitmap))) return false;
    }
    const float r = size*.5f;
    const auto bounds = D2D1::RectF(cx-r,cy-r,cx+r,cy+r);
    ComPtr<ID2D1DeviceContext> context;
    if (SUCCEEDED(target->QueryInterface(IID_PPV_ARGS(&context)))) {
        context->DrawBitmap(bitmap.Get(), &bounds, opacity, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr);
    } else {
        target->DrawBitmap(bitmap.Get(), bounds, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    return true;
}
}
