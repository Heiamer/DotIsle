#pragma once

#include "desktop_widget_glass_core.h"
#include "desktop_render_cache.h"
#include "stability_guards.h"
#include "wic_decode_guard.h"

#include <windows.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "dwmapi.lib")

namespace island::desktop_glass {

struct ScreenDc {
    HDC dc = GetDC(nullptr);
    ScreenDc() = default;
    ScreenDc(const ScreenDc&) = delete;
    ScreenDc& operator=(const ScreenDc&) = delete;
    ~ScreenDc() { if (dc) ReleaseDC(nullptr, dc); }
};

struct WidgetGdiSurface {
    HDC memDc = nullptr;
    HBITMAP dib = nullptr;
    HGDIOBJ oldBmp = nullptr;
    void* bits = nullptr;
    UINT w = 0;
    UINT h = 0;

    WidgetGdiSurface() = default;
    WidgetGdiSurface(const WidgetGdiSurface&) = delete;
    WidgetGdiSurface& operator=(const WidgetGdiSurface&) = delete;
    ~WidgetGdiSurface() { reset(); }

    void reset() {
        if (memDc && oldBmp) {
            SelectObject(memDc, oldBmp);
            oldBmp = nullptr;
        }
        if (dib) {
            DeleteObject(dib);
            dib = nullptr;
        }
        if (memDc) {
            DeleteDC(memDc);
            memDc = nullptr;
        }
        bits = nullptr;
        w = 0;
        h = 0;
    }

    bool ensure(HDC screenDc, UINT reqW, UINT reqH) {
        if (!screenDc || reqW == 0 || reqH == 0) return false;
        const bool hasLive = (memDc != nullptr && dib != nullptr && bits != nullptr);
        if (desktop_cache::evaluateGdiSurfaceCache(w, h, reqW, reqH, hasLive) == desktop_cache::CacheAction::Reuse) {
            return true;
        }
        reset();
        memDc = CreateCompatibleDC(screenDc);
        if (!memDc) return false;
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(reqW);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(reqH);
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits) {
            reset();
            return false;
        }
        oldBmp = SelectObject(memDc, dib);
        if (!oldBmp || oldBmp == HGDI_ERROR) {
            oldBmp = nullptr;
            reset();
            return false;
        }
        w = reqW;
        h = reqH;
        return true;
    }
};

/// Win32 双模桌面背景采样与莫奈取色服务：
/// - 默认 Wallpaper 模式：经 IDesktopWallpaper / SPI_GETDESKWALLPAPER 读取并缓存每块显示器壁纸，零捕屏闪烁；
/// - 可选 Live 模式：按帧率节流捕获桌面与背后窗口（自身小组件窗口配置 WDA_EXCLUDEFROMCAPTURE 防止自套娃），
///   并结合全屏/最大化窗口遮挡检测实现 0% 遮挡绘制休眠。
class Win32DesktopBackdropService {
public:
    void invalidateWallpaper() {
        wallpaperKey_.clear();
        monitors_.clear();
        ++generation_;
    }

    bool hasCachedWallpapers() const noexcept {
        return !monitors_.empty();
    }

    /// 关闭所有玻璃小组件后及时释放多屏壁纸像素缓冲，归还堆内存。
    void releaseWallpaperCache() noexcept {
        if (monitors_.empty() && wallpaperKey_.empty()) {
            return;
        }
        wallpaperKey_.clear();
        wallpaperKey_.shrink_to_fit();
        monitors_.clear();
        monitors_.shrink_to_fit();
        lastWallpaperCheckMs_ = 0ULL;
        ++generation_;
    }

    std::uint64_t generation() const noexcept { return generation_; }

    const MonetPalette& paletteForPoint(int screenX, int screenY) const noexcept {
        for (const auto& m : monitors_) {
            if (screenX >= m.bounds.left && screenX < m.bounds.right &&
                screenY >= m.bounds.top && screenY < m.bounds.bottom) {
                return m.monet;
            }
        }
        return fallbackMonet_;
    }

    /// 刷新壁纸缓存（仅当壁纸路径、文件时间戳或显示器几何变化时重新解码，常态开销极低）。
    bool refreshWallpaperIfNeeded(IWICImagingFactory* wic, bool force = false) {
        if (!wic) return false;
        const ULONGLONG now = GetTickCount64();
        if (!force && !monitors_.empty() && now - lastWallpaperCheckMs_ < 2500ULL) {
            return false;
        }
        lastWallpaperCheckMs_ = now;

        struct MonSpec {
            RECT bounds{};
            std::wstring path;
            std::uint64_t fileStamp = 0;
        };
        std::vector<MonSpec> specs;

        // 优先尝试 IDesktopWallpaper 获取多屏各自壁纸路径
        std::unordered_map<std::wstring, std::wstring> monitorWallpapers;
        {
            Microsoft::WRL::ComPtr<IDesktopWallpaper> dw;
            if (SUCCEEDED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dw))) && dw) {
                UINT count = 0;
                if (SUCCEEDED(dw->GetMonitorDevicePathCount(&count))) {
                    for (UINT i = 0; i < count; ++i) {
                        LPWSTR monId = nullptr;
                        if (SUCCEEDED(dw->GetMonitorDevicePathAt(i, &monId)) && monId) {
                            RECT rc{};
                            LPWSTR wp = nullptr;
                            if (SUCCEEDED(dw->GetMonitorRECT(monId, &rc)) &&
                                SUCCEEDED(dw->GetWallpaper(monId, &wp)) && wp && wp[0] != L'\0') {
                                const std::wstring key = std::to_wstring(rc.left) + L"," + std::to_wstring(rc.top) +
                                    L"," + std::to_wstring(rc.right) + L"," + std::to_wstring(rc.bottom);
                                monitorWallpapers[key] = wp;
                            }
                            if (wp) CoTaskMemFree(wp);
                            CoTaskMemFree(monId);
                        }
                    }
                }
            }
        }

        // 兜底读取全局 SPI_GETDESKWALLPAPER
        wchar_t globalWp[MAX_PATH * 2]{};
        SystemParametersInfoW(SPI_GETDESKWALLPAPER, ARRAYSIZE(globalWp), globalWp, 0);
        const std::wstring fallbackPath(globalWp);

        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
            auto* out = reinterpret_cast<std::vector<MonSpec>*>(lp);
            MONITORINFO info{sizeof(info)};
            if (GetMonitorInfoW(mon, &info)) {
                MonSpec s{};
                s.bounds = info.rcMonitor;
                out->push_back(std::move(s));
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&specs));

        std::wstring compositeKey;
        for (auto& s : specs) {
            const std::wstring rectKey = std::to_wstring(s.bounds.left) + L"," + std::to_wstring(s.bounds.top) +
                L"," + std::to_wstring(s.bounds.right) + L"," + std::to_wstring(s.bounds.bottom);
            if (auto it = monitorWallpapers.find(rectKey); it != monitorWallpapers.end()) {
                s.path = it->second;
            } else {
                s.path = fallbackPath;
            }
            s.fileStamp = queryFileStamp(s.path);
            compositeKey += rectKey + L"=" + s.path + L"#" + std::to_wstring(s.fileStamp) + L";";
        }
        const COLORREF desktopColor = GetSysColor(COLOR_DESKTOP);
        compositeKey += L"bg=" + std::to_wstring(static_cast<std::uint32_t>(desktopColor));

        if (!force && compositeKey == wallpaperKey_ && !monitors_.empty()) {
            return false;
        }
        wallpaperKey_ = std::move(compositeKey);
        monitors_.clear();

        // 同一张壁纸在多屏复用解码结果
        std::unordered_map<std::wstring, BgraImage> decodedPool;
        for (const auto& s : specs) {
            MonitorBackdrop mb{};
            mb.bounds = s.bounds;
            const std::uint32_t mw = static_cast<std::uint32_t>(std::max<long>(1, s.bounds.right - s.bounds.left));
            const std::uint32_t mh = static_cast<std::uint32_t>(std::max<long>(1, s.bounds.bottom - s.bounds.top));
            // 降采样到最高 1920 宽以兼顾高清折射锐度与低内存占用（约 ~8MB/屏）
            const float scale = (mw > 1920u) ? (1920.0f / static_cast<float>(mw)) : 1.0f;
            const std::uint32_t targetW = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::lround(mw * scale)));
            const std::uint32_t targetH = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::lround(mh * scale)));

            if (!s.path.empty()) {
                const std::wstring poolKey = s.path + L"@" + std::to_wstring(targetW) + L"x" + std::to_wstring(targetH);
                auto pit = decodedPool.find(poolKey);
                if (pit == decodedPool.end()) {
                    BgraImage img = decodeWallpaperCover(wic, s.path, targetW, targetH);
                    pit = decodedPool.emplace(poolKey, std::move(img)).first;
                }
                mb.wallpaper = pit->second;
            }
            if (!mb.wallpaper.valid()) {
                mb.wallpaper = makeSolidColorBackdrop(targetW, targetH, desktopColor);
            }
            mb.monet = extractMonetPalette(mb.wallpaper);
            monitors_.push_back(std::move(mb));
        }

        if (!monitors_.empty()) {
            fallbackMonet_ = monitors_.front().monet;
        }
        ++generation_;
        return true;
    }

    /// 枚举当前顶层窗口供全屏/最大化遮挡检测使用。
    static std::vector<OccluderWindow> collectOccluderWindows(const std::vector<HWND>& selfWidgetHwnds) {
        struct Ctx {
            const std::vector<HWND>* selfHwnds;
            std::vector<OccluderWindow> out;
        } ctx{&selfWidgetHwnds, {}};

        EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (!hwnd || !IsWindowVisible(hwnd)) return TRUE;

            OccluderWindow w{};
            w.visible = true;
            w.minimized = (IsIconic(hwnd) != FALSE);
            if (w.minimized) return TRUE;

            for (HWND sh : *c->selfHwnds) {
                if (sh == hwnd) {
                    w.isWidgetSelf = true;
                    break;
                }
            }
            if (w.isWidgetSelf) return TRUE;

            DWORD cloaked = 0;
            if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
                return TRUE;
            }

            wchar_t cls[96]{};
            GetClassNameW(hwnd, cls, ARRAYSIZE(cls));
            std::wstring_view clsView(cls);
            if (clsView == L"Progman" || clsView == L"WorkerW" ||
                clsView == L"Shell_TrayWnd" || clsView == L"Shell_SecondaryTrayWnd") {
                w.isDesktopShell = true;
                return TRUE;
            }
            if (clsView == L"DotIsle.DesktopWidget.Native") {
                w.isWidgetSelf = true;
                return TRUE;
            }

            const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if ((exStyle & WS_EX_TOOLWINDOW) != 0) {
                w.isToolOrOverlay = true;
                return TRUE;
            }
            if ((exStyle & WS_EX_LAYERED) != 0) {
                BYTE alpha = 255;
                DWORD flags = 0;
                if (GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) &&
                    (flags & LWA_ALPHA) != 0 && alpha < 235) {
                    w.opaque = false;
                    return TRUE;
                }
            }

            RECT rc{};
            if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
                if (!GetWindowRect(hwnd, &rc)) return TRUE;
            }
            w.bounds = {rc.left, rc.top, rc.right, rc.bottom};
            if (!w.bounds.valid()) return TRUE;
            c->out.push_back(w);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));

        return ctx.out;
    }

    /// 按需为指定屏幕坐标矩形采样背景切片（支持壁纸直读模式与实时背后窗口模式）。
    /// 当 live 模式捕获失败或不可用时自动优雅回退到壁纸直读模式，绝不返回黑帧。
    bool sampleBackdropForRect(
        IWICImagingFactory* wic,
        const RECT& screenRect,
        std::uint32_t outW,
        std::uint32_t outH,
        BackdropSampleMode mode,
        BgraImage& outImage,
        MonetPalette& outMonet) {
        refreshWallpaperIfNeeded(wic, false);

        const int cx = (screenRect.left + screenRect.right) / 2;
        const int cy = (screenRect.top + screenRect.bottom) / 2;
        outMonet = paletteForPoint(cx, cy);

        if (mode == BackdropSampleMode::Live) {
            if (captureLiveScreenRegion(screenRect, outW, outH, outImage)) {
                // 实时捕获时也同步微调局部感知亮度，同时保留全屏壁纸莫奈色相的稳定美学
                const MonetPalette localPal = extractMonetPalette(outImage);
                outMonet.averageLuma = localPal.averageLuma;
                outMonet.preferDarkText = localPal.preferDarkText;
                return true;
            }
        }

        if (sliceWallpaperRegion(screenRect, outW, outH, outImage)) {
            return true;
        }
        outImage = makeSyntheticPreviewBackdrop(outW, outH, false);
        outMonet = extractMonetPalette(outImage);
        return true;
    }

    /// 为小组件窗口启用 WDA_EXCLUDEFROMCAPTURE（防止 Live 模式自捕获自身窗口产生重影）。
    static void applyCaptureExclusion(HWND hwnd, bool exclude) noexcept {
        if (!hwnd) return;
        const DWORD affinity = exclude ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE;
        SetWindowDisplayAffinity(hwnd, affinity);
    }

private:
    struct MonitorBackdrop {
        RECT bounds{};
        BgraImage wallpaper;
        MonetPalette monet;
    };

    static std::uint64_t queryFileStamp(const std::wstring& path) noexcept {
        if (path.empty()) return 0;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
        const std::uint64_t hi = static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32;
        const std::uint64_t lo = static_cast<std::uint64_t>(data.ftLastWriteTime.dwLowDateTime);
        return (hi | lo) ^ static_cast<std::uint64_t>(data.nFileSizeLow);
    }

    static BgraImage makeSolidColorBackdrop(std::uint32_t w, std::uint32_t h, COLORREF color) {
        BgraImage img;
        img.width = std::max<std::uint32_t>(1u, w);
        img.height = std::max<std::uint32_t>(1u, h);
        img.pixels.resize(static_cast<std::size_t>(img.width) * img.height * 4u);
        const std::uint8_t r = GetRValue(color);
        const std::uint8_t g = GetGValue(color);
        const std::uint8_t b = GetBValue(color);
        for (std::size_t i = 0; i < img.pixels.size(); i += 4u) {
            img.pixels[i + 0] = b;
            img.pixels[i + 1] = g;
            img.pixels[i + 2] = r;
            img.pixels[i + 3] = 255u;
        }
        return img;
    }

    static BgraImage decodeWallpaperCover(
        IWICImagingFactory* wic,
        const std::wstring& path,
        std::uint32_t dstW,
        std::uint32_t dstH) {
        BgraImage out;
        if (!wic || path.empty() || dstW == 0 || dstH == 0) return out;
        std::error_code ec;
        const auto fileSize = std::filesystem::file_size(path, ec);
        if (ec || !island::wic_guard::isValidImageByteSize(
                static_cast<std::uint64_t>(fileSize), island::wic_guard::kMaxWallpaperBytes)) {
            return out;
        }
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame))) {
            return out;
        }
        UINT srcW = 0, srcH = 0;
        if (FAILED(frame->GetSize(&srcW, &srcH)) ||
            !island::stability_guards::validateWallpaperDecodeParams(
                static_cast<std::uint64_t>(fileSize), srcW, srcH, dstW, dstH)) {
            return out;
        }

        // 按 Windows 默认 Fill（等比裁切铺满）计算裁切区域
        const double srcAspect = static_cast<double>(srcW) / static_cast<double>(srcH);
        const double dstAspect = static_cast<double>(dstW) / static_cast<double>(dstH);
        WICRect crop{0, 0, static_cast<INT>(srcW), static_cast<INT>(srcH)};
        if (srcAspect > dstAspect) {
            const INT newW = std::max<INT>(1, static_cast<INT>(std::llround(static_cast<double>(srcH) * dstAspect)));
            crop.X = std::max<INT>(0, (static_cast<INT>(srcW) - newW) / 2);
            crop.Width = std::min<INT>(static_cast<INT>(srcW) - crop.X, newW);
        } else if (srcAspect < dstAspect) {
            const INT newH = std::max<INT>(1, static_cast<INT>(std::llround(static_cast<double>(srcW) / dstAspect)));
            crop.Y = std::max<INT>(0, (static_cast<INT>(srcH) - newH) / 2);
            crop.Height = std::min<INT>(static_cast<INT>(srcH) - crop.Y, newH);
        }

        Microsoft::WRL::ComPtr<IWICBitmapClipper> clipper;
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
        if (FAILED(wic->CreateBitmapClipper(&clipper)) ||
            FAILED(clipper->Initialize(frame.Get(), &crop)) ||
            FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(clipper.Get(), dstW, dstH, WICBitmapInterpolationModeFant)) ||
            FAILED(wic->CreateFormatConverter(&conv)) ||
            FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                    nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            return out;
        }

        out.width = dstW;
        out.height = dstH;
        const UINT stride = dstW * 4u;
        out.pixels.resize(static_cast<std::size_t>(stride) * dstH);
        if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(out.pixels.size()), out.pixels.data()))) {
            out = {};
        }
        return out;
    }

    bool sliceWallpaperRegion(const RECT& screenRect, std::uint32_t outW, std::uint32_t outH, BgraImage& out) const {
        if (monitors_.empty() || outW == 0 || outH == 0) return false;
        const int cx = (screenRect.left + screenRect.right) / 2;
        const int cy = (screenRect.top + screenRect.bottom) / 2;
        const MonitorBackdrop* target = &monitors_.front();
        for (const auto& m : monitors_) {
            if (cx >= m.bounds.left && cx < m.bounds.right && cy >= m.bounds.top && cy < m.bounds.bottom) {
                target = &m;
                break;
            }
        }
        if (!target->wallpaper.valid()) return false;

        const float monW = static_cast<float>(std::max<long>(1, target->bounds.right - target->bounds.left));
        const float monH = static_cast<float>(std::max<long>(1, target->bounds.bottom - target->bounds.top));
        const float rectW = static_cast<float>(std::max<long>(1, screenRect.right - screenRect.left));
        const float rectH = static_cast<float>(std::max<long>(1, screenRect.bottom - screenRect.top));

        const float scaleX = static_cast<float>(target->wallpaper.width) / monW;
        const float scaleY = static_cast<float>(target->wallpaper.height) / monH;
        const float srcX0 = static_cast<float>(screenRect.left - target->bounds.left) * scaleX;
        const float srcY0 = static_cast<float>(screenRect.top - target->bounds.top) * scaleY;
        const float stepX = (rectW * scaleX) / static_cast<float>(outW);
        const float stepY = (rectH * scaleY) / static_cast<float>(outH);

        out.width = outW;
        out.height = outH;
        out.pixels.resize(static_cast<std::size_t>(outW) * outH * 4u);
        for (std::uint32_t y = 0; y < outH; ++y) {
            const float sy = srcY0 + (static_cast<float>(y) + 0.5f) * stepY;
            const std::size_t row = static_cast<std::size_t>(y) * outW * 4u;
            for (std::uint32_t x = 0; x < outW; ++x) {
                const float sx = srcX0 + (static_cast<float>(x) + 0.5f) * stepX;
                float r = 0.0f, g = 0.0f, b = 0.0f;
                detail::sampleBilinear(target->wallpaper, sx, sy, r, g, b);
                const std::size_t idx = row + static_cast<std::size_t>(x) * 4u;
                out.pixels[idx + 0] = detail::toByte(b);
                out.pixels[idx + 1] = detail::toByte(g);
                out.pixels[idx + 2] = detail::toByte(r);
                out.pixels[idx + 3] = 255u;
            }
        }
        return true;
    }

    static bool captureLiveScreenRegion(
        const RECT& screenRect,
        std::uint32_t outW,
        std::uint32_t outH,
        BgraImage& out) {
        const int srcW = static_cast<int>(screenRect.right - screenRect.left);
        const int srcH = static_cast<int>(screenRect.bottom - screenRect.top);
        if (srcW <= 0 || srcH <= 0 || outW == 0 || outH == 0) return false;

        ScreenDc screen;
        WidgetGdiSurface surface;
        if (!surface.ensure(screen.dc, outW, outH)) return false;
        const HDC screenDc = screen.dc;
        const HDC memDc = surface.memDc;
        SetStretchBltMode(memDc, HALFTONE);
        const BOOL ok = (srcW == static_cast<int>(outW) && srcH == static_cast<int>(outH))
            ? BitBlt(memDc, 0, 0, static_cast<int>(outW), static_cast<int>(outH),
                     screenDc, screenRect.left, screenRect.top, SRCCOPY)
            : StretchBlt(memDc, 0, 0, static_cast<int>(outW), static_cast<int>(outH),
                         screenDc, screenRect.left, screenRect.top, srcW, srcH, SRCCOPY);

        bool validFrame = false;
        if (ok) {
            out.width = outW;
            out.height = outH;
            out.pixels.resize(static_cast<std::size_t>(outW) * outH * 4u);
            GdiFlush();
            std::memcpy(out.pixels.data(), surface.bits, out.pixels.size());
            // 强制不透明 Alpha 并执行黑帧自检（防止 DRM/锁定桌面返回全零黑帧）
            std::uint64_t energy = 0;
            for (std::size_t i = 0; i < out.pixels.size(); i += 4u) {
                energy += out.pixels[i + 0] + out.pixels[i + 1] + out.pixels[i + 2];
                out.pixels[i + 3] = 255u;
            }
            validFrame = (energy > 0);
        }

        return validFrame;
    }

    std::wstring wallpaperKey_;
    std::vector<MonitorBackdrop> monitors_;
    MonetPalette fallbackMonet_{};
    ULONGLONG lastWallpaperCheckMs_ = 0;
    std::uint64_t generation_ = 0;
};

} // namespace island::desktop_glass
