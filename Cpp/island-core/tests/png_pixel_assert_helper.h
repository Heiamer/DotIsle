#pragma once

#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace dotisle_test {

template <typename T>
class WicComPtr {
public:
    WicComPtr() noexcept = default;
    ~WicComPtr() { reset(); }
    WicComPtr(const WicComPtr&) = delete;
    WicComPtr& operator=(const WicComPtr&) = delete;

    T** put() noexcept {
        reset();
        return &ptr_;
    }
    T* get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    void reset() noexcept {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

private:
    T* ptr_ = nullptr;
};

struct WicCoInitGuard {
    bool shouldUninit = false;

    WicCoInitGuard() noexcept {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr == S_OK || hr == S_FALSE) {
            shouldUninit = true;
        }
    }
    ~WicCoInitGuard() {
        if (shouldUninit) {
            CoUninitialize();
        }
    }
    WicCoInitGuard(const WicCoInitGuard&) = delete;
    WicCoInitGuard& operator=(const WicCoInitGuard&) = delete;
};

struct PngDecodedImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> bgra;
};

struct PngPixelStats {
    uint32_t width = 0;
    uint32_t height = 0;
    size_t totalPixels = 0;
    size_t nonZeroAlphaPixels = 0;
    size_t opaquePixels = 0;
    double meanR = 0.0;
    double meanG = 0.0;
    double meanB = 0.0;
    double meanLuma = 0.0;
    double lumaStdDev = 0.0;
    uint32_t distinctQuantizedColors = 0;
};

inline bool decodePngBgra(const uint8_t* data, size_t size, PngDecodedImage& out, std::string& err) {
    out = {};
    err.clear();
    if (!data || size < 8) {
        err = "PNG buffer is null or smaller than 8-byte signature";
        return false;
    }
    static constexpr uint8_t kSig[8]{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (std::memcmp(data, kSig, 8) != 0) {
        err = "PNG magic signature mismatch";
        return false;
    }

    WicCoInitGuard coGuard;
    WicComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IWICImagingFactory,
        reinterpret_cast<void**>(factory.put()));
    if (FAILED(hr) || !factory) {
        err = "CoCreateInstance(CLSID_WICImagingFactory) failed";
        return false;
    }

    WicComPtr<IWICStream> stream;
    hr = factory->CreateStream(stream.put());
    if (FAILED(hr) || !stream) {
        err = "IWICImagingFactory::CreateStream failed";
        return false;
    }
    if (size > 0x7FFFFFFFu) {
        err = "PNG buffer exceeds 2GiB WIC limit";
        return false;
    }
    hr = stream->InitializeFromMemory(const_cast<BYTE*>(reinterpret_cast<const BYTE*>(data)), static_cast<DWORD>(size));
    if (FAILED(hr)) {
        err = "IWICStream::InitializeFromMemory failed";
        return false;
    }

    WicComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromStream(
        stream.get(),
        nullptr,
        WICDecodeMetadataCacheOnDemand,
        decoder.put());
    if (FAILED(hr) || !decoder) {
        err = "IWICImagingFactory::CreateDecoderFromStream failed";
        return false;
    }

    WicComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, frame.put());
    if (FAILED(hr) || !frame) {
        err = "IWICBitmapDecoder::GetFrame(0) failed";
        return false;
    }

    UINT w = 0, h = 0;
    hr = frame->GetSize(&w, &h);
    if (FAILED(hr) || w == 0 || h == 0 || w > 16384 || h > 16384) {
        err = "Invalid decoded PNG dimensions";
        return false;
    }

    WicComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(converter.put());
    if (FAILED(hr) || !converter) {
        err = "IWICImagingFactory::CreateFormatConverter failed";
        return false;
    }
    hr = converter->Initialize(
        frame.get(),
        GUID_WICPixelFormat32bppBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) {
        err = "IWICFormatConverter::Initialize(32bppBGRA) failed";
        return false;
    }

    const uint64_t stride64 = static_cast<uint64_t>(w) * 4u;
    const uint64_t total64 = stride64 * static_cast<uint64_t>(h);
    if (stride64 > 0x7FFFFFFFu || total64 > 256ull * 1024ull * 1024ull) {
        err = "Decoded PNG buffer exceeds 256MiB safety cap";
        return false;
    }

    out.width = static_cast<uint32_t>(w);
    out.height = static_cast<uint32_t>(h);
    out.bgra.resize(static_cast<size_t>(total64));
    hr = converter->CopyPixels(
        nullptr,
        static_cast<UINT>(stride64),
        static_cast<UINT>(total64),
        out.bgra.data());
    if (FAILED(hr)) {
        out = {};
        err = "IWICFormatConverter::CopyPixels failed";
        return false;
    }
    return true;
}

inline PngPixelStats computePngStats(const PngDecodedImage& img) {
    PngPixelStats st;
    st.width = img.width;
    st.height = img.height;
    st.totalPixels = static_cast<size_t>(img.width) * static_cast<size_t>(img.height);
    if (st.totalPixels == 0 || img.bgra.size() < st.totalPixels * 4) {
        return st;
    }

    double sumR = 0.0;
    double sumG = 0.0;
    double sumB = 0.0;
    double sumLuma = 0.0;
    double sumLumaSq = 0.0;
    std::unordered_set<uint32_t> quantizedColors;
    quantizedColors.reserve(256);

    for (size_t i = 0; i < st.totalPixels; ++i) {
        const size_t off = i * 4;
        const uint8_t b = img.bgra[off + 0];
        const uint8_t g = img.bgra[off + 1];
        const uint8_t r = img.bgra[off + 2];
        const uint8_t a = img.bgra[off + 3];
        if (a >= 240) {
            ++st.opaquePixels;
        }
        if (a > 8) {
            ++st.nonZeroAlphaPixels;
            sumR += static_cast<double>(r);
            sumG += static_cast<double>(g);
            sumB += static_cast<double>(b);
            const double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            sumLuma += luma;
            sumLumaSq += luma * luma;
            const uint32_t q = (static_cast<uint32_t>(r >> 4) << 8) |
                               (static_cast<uint32_t>(g >> 4) << 4) |
                               static_cast<uint32_t>(b >> 4);
            quantizedColors.insert(q);
        }
    }

    if (st.nonZeroAlphaPixels > 0) {
        const double inv = 1.0 / static_cast<double>(st.nonZeroAlphaPixels);
        st.meanR = sumR * inv;
        st.meanG = sumG * inv;
        st.meanB = sumB * inv;
        st.meanLuma = sumLuma * inv;
        const double var = std::max(0.0, (sumLumaSq * inv) - (st.meanLuma * st.meanLuma));
        st.lumaStdDev = std::sqrt(var);
    }
    st.distinctQuantizedColors = static_cast<uint32_t>(quantizedColors.size());
    return st;
}

inline bool decodePngStatsFromBytes(const uint8_t* data, size_t size, PngPixelStats& out, std::string& err) {
    PngDecodedImage img;
    if (!decodePngBgra(data, size, img, err)) {
        out = {};
        return false;
    }
    out = computePngStats(img);
    return true;
}

inline bool decodePngStatsFromFile(const std::filesystem::path& path, PngPixelStats& out, std::string& err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        err = "Failed to open PNG file";
        out = {};
        return false;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return decodePngStatsFromBytes(bytes.data(), bytes.size(), out, err);
}

inline bool computePngMeanAbsDiff(
    const uint8_t* a, size_t aSize,
    const uint8_t* b, size_t bSize,
    double& meanAbsDiff,
    double& diffPixelRatio,
    std::string& err) {
    meanAbsDiff = 0.0;
    diffPixelRatio = 0.0;
    PngDecodedImage imgA, imgB;
    if (!decodePngBgra(a, aSize, imgA, err)) {
        err = "Image A decode failed: " + err;
        return false;
    }
    if (!decodePngBgra(b, bSize, imgB, err)) {
        err = "Image B decode failed: " + err;
        return false;
    }
    if (imgA.width != imgB.width || imgA.height != imgB.height) {
        err = "Image dimensions differ";
        return false;
    }
    const size_t nPix = static_cast<size_t>(imgA.width) * static_cast<size_t>(imgA.height);
    if (nPix == 0) {
        err = "Zero pixel image";
        return false;
    }
    double totalDiff = 0.0;
    size_t diffPixels = 0;
    for (size_t i = 0; i < nPix; ++i) {
        const size_t off = i * 4;
        const int db = std::abs(static_cast<int>(imgA.bgra[off + 0]) - static_cast<int>(imgB.bgra[off + 0]));
        const int dg = std::abs(static_cast<int>(imgA.bgra[off + 1]) - static_cast<int>(imgB.bgra[off + 1]));
        const int dr = std::abs(static_cast<int>(imgA.bgra[off + 2]) - static_cast<int>(imgB.bgra[off + 2]));
        const int da = std::abs(static_cast<int>(imgA.bgra[off + 3]) - static_cast<int>(imgB.bgra[off + 3]));
        const int maxC = std::max({db, dg, dr, da});
        if (maxC >= 4) {
            ++diffPixels;
        }
        totalDiff += static_cast<double>(db + dg + dr + da) * 0.25;
    }
    meanAbsDiff = totalDiff / static_cast<double>(nPix);
    diffPixelRatio = static_cast<double>(diffPixels) / static_cast<double>(nPix);
    return true;
}

} // namespace dotisle_test
