// 独立纯 C++23 点屿更新器（DotIsle.Updater.exe）：
// 1:1 仿照老版 Rust update_card.rs + vello_overlay.rs 的顶置悬浮烟熏水晶卡片与纯白光学彗星进度条，
// 负责在主程序退出后执行 SHA-256 校验、解压替换与自动重启新版 LyricIsland.exe。
#include "i18n_catalog.h"
#include "utf8_util.h"
#include <windows.h>
#include <bcrypt.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include "updater_core.h"
#include "updater_security.h"
#include "accessibility_core.h"
#include "accessibility_contrast_core.h"
#include "accessibility_uia.h"

namespace {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

constexpr float kWinW = 448.f;
constexpr float kWinH = 252.f;
constexpr float kCardX = 24.f;
constexpr float kCardY = 24.f;
constexpr float kCardW = 400.f;
constexpr float kCardH = 196.f;
constexpr float kCardR = 28.f;
constexpr float kPi = 3.14159265358979323846f;

struct UiState {
    std::wstring title = island::i18n::trWCStr(island::i18n::TextKey::UpdaterStatusPreparing);
    std::wstring subtitle = island::i18n::trWCStr(island::i18n::TextKey::UpdaterStatusKeepRunningFull);
    std::wstring value;
    float progress = -1.f; // <0 表示不确定往复彗星，0..1 表示确定进度
    bool done = false;
    bool failed = false;
};

struct AppCtx {
    std::mutex mu;
    UiState state;
    std::atomic<bool> quit{false};
    bool previewMode = false;
    bool reducedMotion = false;
    island::accessibility::contrast::HighContrastPalette hc{};
    std::unique_ptr<island::accessibility::IslandUiaHost> uiaHost;
    std::wstring lastAnnounced;
    ULONGLONG startMs = 0;
    float dpiScale = 1.f;
    HWND hwnd = nullptr;
    int winX = 0, winY = 0;
    UINT pxW = 448, pxH = 252;
};

bool querySystemReducedMotion() noexcept {
    BOOL clientAreaAnimation = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &clientAreaAnimation, 0) != FALSE) {
        return clientAreaAnimation == FALSE;
    }
    return false;
}

island::accessibility::SemanticTree buildUpdaterSurfaceTree(const AppCtx& ctx, const UiState& s) {
    island::accessibility::NativeSurfaceDescriptor desc{};
    desc.kind = island::accessibility::NativeSurfaceKind::UpdaterOverlay;
    desc.visible = ctx.hwnd && IsWindowVisible(ctx.hwnd) != FALSE;
    desc.title = s.title.empty() ? island::i18n::trWCStr(island::i18n::TextKey::UpdaterAppTitle) : s.title;
    desc.summary = s.subtitle;
    if (!s.value.empty()) {
        if (!desc.summary.empty()) desc.summary += L" · ";
        desc.summary += s.value;
    }
    desc.progress = s.progress;
    desc.liveSetting = island::accessibility::LiveSetting::Polite;
    desc.windowBounds = {static_cast<double>(ctx.winX), static_cast<double>(ctx.winY),
                         static_cast<double>(ctx.pxW), static_cast<double>(ctx.pxH)};
    return island::accessibility::buildNativeSurfaceTree(desc);
}

LRESULT CALLBACK updaterWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* ctx = reinterpret_cast<AppCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!ctx) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_GETOBJECT:
        if (ctx->uiaHost) {
            if (auto res = ctx->uiaHost->handleGetObject(wp, lp)) return *res;
        }
        break;
    case island::accessibility::IslandUiaHost::kDefaultAsyncDispatchMessage:
        if (ctx->uiaHost) ctx->uiaHost->drainPendingActions();
        return 0;
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
    case WM_SETTINGCHANGE:
        ctx->hc = island::accessibility::contrast::querySystemHighContrastPalette();
        ctx->reducedMotion = querySystemReducedMotion();
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && ctx->previewMode) {
            ctx->quit.store(true, std::memory_order_release);
            return 0;
        }
        break;
    case WM_NCDESTROY:
        if (ctx->uiaHost) ctx->uiaHost->disconnect();
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

ComPtr<ID2D1PathGeometry> makeSquircle(ID2D1Factory* d2d, const D2D1_RECT_F& rect, float radius) {
    const float w = std::max(1.f, rect.right - rect.left);
    const float h = std::max(1.f, rect.bottom - rect.top);
    const float r = std::clamp(radius, 0.f, std::min(w, h) * 0.5f);
    const float extX = std::min(w * 0.5f, r * 1.28f);
    const float extY = std::min(h * 0.5f, r * 1.28f);
    const float cX = extX * 0.36f, cY = extY * 0.36f;
    ComPtr<ID2D1PathGeometry> geo;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(d2d->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) return nullptr;
    const float l = rect.left, t = rect.top, ri = rect.right, b = rect.bottom;
    sink->BeginFigure(D2D1::Point2F(l + extX, t), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(ri - extX, t));
    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(ri - cX, t), D2D1::Point2F(ri, t + cY), D2D1::Point2F(ri, t + extY)));
    sink->AddLine(D2D1::Point2F(ri, b - extY));
    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(ri, b - cY), D2D1::Point2F(ri - cX, b), D2D1::Point2F(ri - extX, b)));
    sink->AddLine(D2D1::Point2F(l + extX, b));
    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(l + cX, b), D2D1::Point2F(l, b - cY), D2D1::Point2F(l, b - extY)));
    sink->AddLine(D2D1::Point2F(l, t + extY));
    sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(l, t + cY), D2D1::Point2F(l + cX, t), D2D1::Point2F(l + extX, t)));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return nullptr;
    return geo;
}

float cometTravel(float phase) {
    float u = std::fmod(phase, 2.f);
    if (u < 0.f) u += 2.f;
    float tri = (u <= 1.f) ? u : (2.f - u);
    return 0.5f - 0.5f * std::cos(kPi * tri);
}

std::wstring sha256File(const fs::path& file) {
    std::ifstream ifs(file, std::ios::binary);
    if (!ifs) return {};
    BCRYPT_ALG_HANDLE alg{};
    BCRYPT_HASH_HANDLE hash{};
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) return {};
    if (!BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0))) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return {};
    }
    std::vector<unsigned char> buf(64 * 1024);
    while (ifs) {
        ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        auto n = ifs.gcount();
        if (n > 0) BCryptHashData(hash, buf.data(), static_cast<ULONG>(n), 0);
    }
    std::array<BYTE, 32> digest{};
    bool ok = BCRYPT_SUCCESS(BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0));
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return {};
    std::wstring hex;
    for (auto b : digest) hex += std::format(L"{:02x}", b);
    return hex;
}

void presentLayered(HWND hwnd, int x, int y, UINT w, UINT h, const std::vector<uint8_t>& bgra) {
    if (!hwnd || w == 0 || h == 0 || bgra.size() < static_cast<size_t>(w) * h * 4) return;
    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return;
    struct ScreenDcGuard { HDC dc; ~ScreenDcGuard() { if (dc) ReleaseDC(nullptr, dc); } } screenGuard{screenDc};

    HDC memDc = CreateCompatibleDC(screenDc);
    if (!memDc) return;
    struct MemDcGuard { HDC dc; ~MemDcGuard() { if (dc) DeleteDC(dc); } } memGuard{memDc};

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(w);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(h);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) return;
    struct DibGuard { HBITMAP bmp; ~DibGuard() { if (bmp) DeleteObject(bmp); } } dibGuard{dib};

    if (bits) {
        std::memcpy(bits, bgra.data(), static_cast<size_t>(w) * h * 4);
        HGDIOBJ old = SelectObject(memDc, dib);
        POINT ptDst{x, y};
        SIZE sz{static_cast<LONG>(w), static_cast<LONG>(h)};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(hwnd, screenDc, &ptDst, &sz, memDc, &ptSrc, 0, &bf, ULW_ALPHA);
        SelectObject(memDc, old);
    }
}

void renderFrame(IWICImagingFactory* wic, ID2D1Factory* d2d, IDWriteFactory* dw, AppCtx& ctx, std::vector<uint8_t>& pixels) {
    UiState s;
    {
        std::scoped_lock lock(ctx.mu);
        s = ctx.state;
    }
    const float timeMs = static_cast<float>(GetTickCount64() - ctx.startMs);
    ComPtr<IWICBitmap> bmp;
    if (FAILED(wic->CreateBitmap(ctx.pxW, ctx.pxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp))) return;
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f * ctx.dpiScale, 96.f * ctx.dpiScale);
    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) return;
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    ComPtr<ID2D1SolidColorBrush> brush;
    rt->CreateSolidColorBrush(D2D1::ColorF(0xffffffu, 1.f), &brush);
    auto makeFmt = [&](float sz, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT al = DWRITE_TEXT_ALIGNMENT_LEADING, bool wrap = false) {
        ComPtr<IDWriteTextFormat> f;
        dw->CreateTextFormat(L"Microsoft YaHei UI", nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sz, L"zh-CN", &f);
        if (f) {
            f->SetTextAlignment(al);
            f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        return f;
    };
    auto fLabel = makeFmt(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    auto fTitle = makeFmt(15.f, DWRITE_FONT_WEIGHT_BOLD);
    auto fSub = makeFmt(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    auto fRight = makeFmt(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING);
    auto fFoot = makeFmt(12.f, DWRITE_FONT_WEIGHT_NORMAL);
    auto fFootR = makeFmt(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0.f));

    const D2D1_RECT_F card{kCardX, kCardY, kCardX + kCardW, kCardY + kCardH};
    auto squircle = makeSquircle(d2d, card, kCardR);
    namespace ct = island::accessibility::contrast::tokens;
    const bool highContrast = ctx.hc.enabled;
    const uint32_t hcBg = ctx.hc.windowBg;
    const uint32_t hcText = ctx.hc.windowText;
    const uint32_t hcAccent = ctx.hc.highlight;
    const uint32_t hcBorder = ctx.hc.border;

    // 外缘柔和投影（高对比度模式下不画半透明阴影，保证纯色边缘锐利）
    if (!highContrast) {
        for (int i = 0; i < 4; ++i) {
            float expand = 2.f + i * 3.5f;
            if (auto sh = makeSquircle(d2d, D2D1::RectF(card.left - expand, card.top - expand * 0.4f + 4.f, card.right + expand, card.bottom + expand + 4.f), kCardR + expand * 0.5f)) {
                brush->SetColor(D2D1::ColorF(0x000000u, 0.10f * (4 - i) / 4.f));
                rt->FillGeometry(sh.Get(), brush.Get());
            }
        }
    }

    // ColorOS 17 玄墨水晶深色四段垂直渐变底（高对比度下采用系统实色底）
    if (highContrast) {
        if (squircle) {
            brush->SetColor(D2D1::ColorF(hcBg, 1.f));
            rt->FillGeometry(squircle.Get(), brush.Get());
        }
    } else {
        ComPtr<ID2D1GradientStopCollection> stops;
        D2D1_GRADIENT_STOP gs[] = {
            {0.00f, D2D1::ColorF(0x06070au, 0.98f)},
            {0.35f, D2D1::ColorF(0x0c0e13u, 0.98f)},
            {0.72f, D2D1::ColorF(0x161922u, 0.98f)},
            {1.00f, D2D1::ColorF(0x232630u, 0.98f)},
        };
        if (squircle && SUCCEEDED(rt->CreateGradientStopCollection(gs, ARRAYSIZE(gs), &stops))) {
            ComPtr<ID2D1LinearGradientBrush> grad;
            if (SUCCEEDED(rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, card.top), D2D1::Point2F(0, card.bottom)), stops.Get(), &grad))) {
                rt->FillGeometry(squircle.Get(), grad.Get());
            }
        }
    }

    // 顶部 1px 中性细玻璃丝光（仿 Rust update_card.rs top_filament）
    if (!highContrast) {
        brush->SetColor(D2D1::ColorF(0xffffffu, 0.24f));
        rt->DrawLine(D2D1::Point2F(card.left + 28.f, card.top + 1.2f), D2D1::Point2F(card.right - 28.f, card.top + 1.2f), brush.Get(), 1.f);
    }

    // 左侧 44x44 圆角 14px 中性玻璃图标座 + 灵动岛胶囊微标
    const float pad = 24.f;
    const float tx = card.left + pad, ty = card.top + 20.f, tile = 44.f;
    brush->SetColor(D2D1::ColorF(highContrast ? ctx.hc.buttonFace : 0xffffffu, highContrast ? 1.f : 0.10f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tile, ty + tile), 14.f, 14.f), brush.Get());
    brush->SetColor(D2D1::ColorF(highContrast ? hcBorder : 0xffffffu, highContrast ? 1.f : 0.22f));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx + 0.5f, ty + 0.5f, tx + tile - 0.5f, ty + tile - 0.5f), 13.5f, 13.5f), brush.Get(), 1.f);
    brush->SetColor(D2D1::ColorF(highContrast ? hcAccent : 0xffffffu, 0.96f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx + 10.f, ty + 16.f, tx + 34.f, ty + 28.f), 6.f, 6.f), brush.Get());

    // 两级标题与副标题（完全对齐 Rust update_card.rs 像素坐标）
    const float textX = tx + tile + 14.f;
    const float rightEdge = card.right - pad;
    if (fLabel) {
        brush->SetColor(D2D1::ColorF(highContrast ? hcText : 0xa8aab0u, 1.f));
        const std::wstring_view kHdr = island::i18n::trWCStr(island::i18n::TextKey::UpdaterUiHeader);
        rt->DrawText(kHdr.data(), static_cast<UINT32>(kHdr.size()), fLabel.Get(), D2D1::RectF(textX, ty + 1.f, rightEdge - 64.f, ty + 18.f), brush.Get());
    }
    if (fTitle) {
        brush->SetColor(D2D1::ColorF(highContrast ? hcText : (s.failed ? 0xff6961u : 0xffffffu), 1.f));
        rt->DrawText(s.title.data(), static_cast<UINT32>(s.title.size()), fTitle.Get(), D2D1::RectF(textX, ty + 18.f, rightEdge - 40.f, ty + 40.f), brush.Get());
    }
    if (fSub) {
        brush->SetColor(D2D1::ColorF(highContrast ? hcText : 0xb8bcc4u, 1.f));
        rt->DrawText(s.subtitle.data(), static_cast<UINT32>(s.subtitle.size()), fSub.Get(), D2D1::RectF(textX, ty + 44.f, rightEdge, ty + 82.f), brush.Get());
    }
    if (!s.value.empty() && fRight) {
        brush->SetColor(D2D1::ColorF(highContrast ? hcText : 0xffffffu, 1.f));
        rt->DrawText(s.value.data(), static_cast<UINT32>(s.value.size()), fRight.Get(), D2D1::RectF(rightEdge - 72.f, ty + 2.f, rightEdge, ty + 20.f), brush.Get());
    }
    if (s.progress >= 1.f) {
        float cx = rightEdge - 14.f, cy = ty + tile * 0.5f;
        brush->SetColor(D2D1::ColorF(highContrast ? ctx.hc.buttonFace : 0xffffffu, highContrast ? 1.f : 0.16f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 14.f, 14.f), brush.Get());
        brush->SetColor(D2D1::ColorF(highContrast ? hcAccent : 0x30d158u, 1.f));
        rt->DrawLine(D2D1::Point2F(cx - 5.f, cy), D2D1::Point2F(cx - 1.f, cy + 4.f), brush.Get(), 2.2f);
        rt->DrawLine(D2D1::Point2F(cx - 1.f, cy + 4.f), D2D1::Point2F(cx + 6.f, cy - 4.f), brush.Get(), 2.2f);
    }

    // 纯白光学彗星进度条（仿 Rust update_card.rs comet_progress；底轨满足 WCAG 2.2 >= 3:1）
    const float barX = card.left + pad;
    const float barY = card.bottom - 64.f;
    const float barW = kCardW - pad * 2.f;
    const float barH = 4.f;
    brush->SetColor(D2D1::ColorF(highContrast ? hcBorder : 0xffffffu, highContrast ? 0.60f : ct::kUpdaterTrackAlpha));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + barW, barY + barH), 2.f, 2.f), brush.Get());

    auto drawFlare = [&](float hx, float cy, float rx, float ry) {
        D2D1_GRADIENT_STOP fs[] = {
            {0.0f, D2D1::ColorF(0xffffffu, 0.85f)},
            {0.5f, D2D1::ColorF(0x90c8ffu, 0.30f)},
            {1.0f, D2D1::ColorF(0x90c8ffu, 0.00f)},
        };
        ComPtr<ID2D1GradientStopCollection> sc;
        ComPtr<ID2D1RadialGradientBrush> rb;
        if (SUCCEEDED(rt->CreateGradientStopCollection(fs, 3, &sc)) &&
            SUCCEEDED(rt->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(D2D1::Point2F(hx, cy), D2D1::Point2F(), rx, ry), sc.Get(), &rb))) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hx, cy), rx, ry), rb.Get());
        }
    };

    if (s.progress >= 0.f) {
        float frac = std::clamp(s.progress, 0.f, 1.f);
        if (frac > 0.005f) {
            float fw = barW * frac;
            brush->SetColor(D2D1::ColorF(highContrast ? hcAccent : 0xffffffu, 1.f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + fw, barY + barH), 2.f, 2.f), brush.Get());
            if (!highContrast) drawFlare(barX + fw - 4.f, barY + barH * 0.5f, 22.f, 8.f);
        }
    } else {
        float headW = std::clamp(barW * 0.26f, 44.f, barW);
        // 遵守系统 reducedMotion 偏好：减弱动效开启时暂停连续往复循环彗星
        float ease = island::accessibility::shouldAnimateContinuousLoop(true, ctx.reducedMotion)
            ? cometTravel(timeMs / 1400.f)
            : 0.5f;
        float hx = barX + (barW - headW) * ease;
        if (!highContrast) drawFlare(hx + headW * 0.5f, barY + barH * 0.5f, headW * 0.72f, 10.f);
        brush->SetColor(D2D1::ColorF(highContrast ? hcAccent : 0xffffffu, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(hx, barY, hx + headW, barY + barH), 2.f, 2.f), brush.Get());
    }

    // 底部状态栏
    if (fFoot) {
        brush->SetColor(D2D1::ColorF(highContrast ? hcText : 0xb8bcc4u, 1.f));
        const std::wstring_view kSvc = island::i18n::trWCStr(island::i18n::TextKey::UpdaterAppTitle);
        rt->DrawText(kSvc.data(), static_cast<UINT32>(kSvc.size()), fFoot.Get(), D2D1::RectF(barX, card.bottom - 34.f, barX + 160.f, card.bottom - 14.f), brush.Get());
    }
    if (fFootR) {
        brush->SetColor(D2D1::ColorF(highContrast ? hcText : 0xb8bcc4u, 1.f));
        std::wstring_view hint = s.failed ? island::i18n::trWCStr(island::i18n::TextKey::UpdaterUiKeptOriginal) : (s.progress >= 1.f ? island::i18n::trWCStr(island::i18n::TextKey::UpdaterUiDoneReady) : island::i18n::trWCStr(island::i18n::TextKey::UpdaterUiKeepRunning));
        rt->DrawText(hint.data(), static_cast<UINT32>(hint.size()), fFootR.Get(), D2D1::RectF(rightEdge - 180.f, card.bottom - 34.f, rightEdge, card.bottom - 14.f), brush.Get());
    }

    // 卡片外缘清晰光学边（满足 WCAG 2.2 >= 3:1）
    if (squircle) {
        brush->SetColor(D2D1::ColorF(highContrast ? hcBorder : 0xffffffu, highContrast ? 1.f : ct::kUpdaterBorderAlpha));
        rt->DrawGeometry(squircle.Get(), brush.Get(), highContrast ? 2.f : 1.f);
    }

    if (FAILED(rt->EndDraw())) return;
    pixels.resize(static_cast<size_t>(ctx.pxW) * ctx.pxH * 4);
    WICRect rc{0, 0, static_cast<INT>(ctx.pxW), static_cast<INT>(ctx.pxH)};
    bmp->CopyPixels(&rc, ctx.pxW * 4, static_cast<UINT>(pixels.size()), pixels.data());
}

bool runCommandWait(const fs::path& appPath, const std::wstring& cmdLine) {
    std::wstring mutableCmd = cmdLine;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    const wchar_t* lpApp = appPath.empty() ? nullptr : appPath.c_str();
    if (!CreateProcessW(lpApp, mutableCmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

fs::path resolvePayloadRoot(const fs::path& extractedDir) {
    if (fs::exists(extractedDir / L"LyricIsland.exe")) return extractedDir;
    std::error_code ec;
    fs::path found;
    for (const auto& entry : fs::directory_iterator(extractedDir, ec)) {
        if (entry.is_directory() && fs::exists(entry.path() / L"LyricIsland.exe")) {
            if (!found.empty()) return extractedDir;
            found = entry.path();
        }
    }
    return found.empty() ? extractedDir : found;
}

std::string toUtf8(const std::wstring& text) {
    return island::utf8::wideToUtf8(text);
}

std::wstring fromUtf8(const std::string& text) {
    return island::utf8::utf8ToWide(text);
}

std::wstring lowerCopy(std::wstring text) {
    for (auto& ch : text) ch = static_cast<wchar_t>(towlower(ch));
    return text;
}

std::wstring normalizeRelative(const std::wstring& name) {
    std::wstring text = name;
    std::replace(text.begin(), text.end(), L'/', L'\\');
    return text;
}

class UpdateLog {
public:
    void open(const fs::path& targetDir, const std::wstring& version) {
        const std::wstring safeVer = island::sanitizeSemverVersion(version);
        if (safeVer.empty()) {
            path.clear();
            return;
        }
        std::error_code ec;
        const fs::path dir = targetDir / L"Logs" / L"Update";
        fs::create_directories(dir, ec);
        SYSTEMTIME st{};
        GetLocalTime(&st);
        const std::wstring name = std::format(L"updater-{}-{:04}{:02}{:02}-{:02}{:02}{:02}.log",
                                              safeVer, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        const fs::path candidate = dir / name;
        if (!island::isPathStrictlyUnder(dir, candidate)) {
            path.clear();
            return;
        }
        path = candidate;
    }
    void write(const std::wstring& text) {
        std::scoped_lock lock(mu);
        if (path.empty()) return;
        std::ofstream ofs(path, std::ios::app | std::ios::binary);
        if (!ofs) return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t stamp[32]{};
        swprintf_s(stamp, L"[%02u:%02u:%02u] ", st.wHour, st.wMinute, st.wSecond);
        const std::string line = toUtf8(std::wstring(stamp) + text + L"\r\n");
        ofs.write(line.data(), static_cast<std::streamsize>(line.size()));
    }
    fs::path path;
private:
    std::mutex mu;
};

class JsonScanner {
public:
    explicit JsonScanner(std::string_view text) : s(text) {}
    void ws() {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\n' || s[pos] == '\r' || s[pos] == '\t')) ++pos;
    }
    bool consume(char c) {
        ws();
        if (pos < s.size() && s[pos] == c) { ++pos; return true; }
        return false;
    }
    bool string(std::string& out) {
        ws();
        if (pos >= s.size() || s[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < s.size()) {
            const char c = s[pos++];
            if (c == '"') return true;
            if (c != '\\') { out.push_back(c); continue; }
            if (pos >= s.size()) return false;
            const char esc = s[pos++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos + 4 > s.size()) return false;
                    unsigned code = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char h = s[pos++];
                        code <<= 4;
                        if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                        else return false;
                    }
                    if (code < 0x80) out.push_back(static_cast<char>(code));
                    else if (code < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                    }
                    break;
                }
                default: return false;
            }
        }
        return false;
    }
    bool number(int& out) {
        ws();
        if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
        out = 0;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            if (out < 100000000) out = out * 10 + (s[pos] - '0');
            ++pos;
        }
        return true;
    }
    bool skipValue() {
        ws();
        if (pos >= s.size()) return false;
        const char c = s[pos];
        if (c == '"') { std::string tmp; return string(tmp); }
        if (c == '{') {
            ++pos;
            if (consume('}')) return true;
            for (;;) {
                std::string key;
                if (!string(key) || !consume(':') || !skipValue()) return false;
                if (consume(',')) continue;
                return consume('}');
            }
        }
        if (c == '[') {
            ++pos;
            if (consume(']')) return true;
            for (;;) {
                if (!skipValue()) return false;
                if (consume(',')) continue;
                return consume(']');
            }
        }
        const size_t start = pos;
        while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' &&
               s[pos] != ' ' && s[pos] != '\n' && s[pos] != '\r' && s[pos] != '\t') ++pos;
        return pos > start;
    }
private:
    std::string_view s;
    size_t pos = 0;
};

struct RuntimeInventory {
    bool present = false;
    int schema = 0;
    std::wstring product;
    std::wstring version;
    std::vector<std::pair<std::wstring, std::wstring>> files;
};

RuntimeInventory parseInventory(std::string_view raw) {
    RuntimeInventory inv;
    JsonScanner js(raw);
    if (!js.consume('{')) return inv;
    if (js.consume('}')) { inv.present = true; return inv; }
    for (;;) {
        std::string key;
        if (!js.string(key) || !js.consume(':')) return inv;
        if (key == "schemaVersion") {
            int value = 0;
            if (!js.number(value)) return inv;
            inv.schema = value;
        } else if (key == "product") {
            std::string value;
            if (!js.string(value)) return inv;
            inv.product = fromUtf8(value);
        } else if (key == "version") {
            std::string value;
            if (!js.string(value)) return inv;
            inv.version = fromUtf8(value);
        } else if (key == "files") {
            if (!js.consume('{')) return inv;
            if (!js.consume('}')) {
                for (;;) {
                    std::string name, hash;
                    if (!js.string(name) || !js.consume(':') || !js.string(hash)) return inv;
                    inv.files.emplace_back(fromUtf8(name), fromUtf8(hash));
                    if (js.consume(',')) continue;
                    if (!js.consume('}')) return inv;
                    break;
                }
            }
        } else if (!js.skipValue()) return inv;
        if (js.consume(',')) continue;
        if (!js.consume('}')) return inv;
        break;
    }
    inv.present = true;
    return inv;
}

bool safeRelative(const fs::path& rel) {
    if (rel.empty() || rel.is_absolute()) return false;
    for (const auto& part : rel) {
        const std::wstring text = part.wstring();
        if (text.empty() || text == L"." || text == L".." || text.find(L':') != std::wstring::npos) return false;
    }
    return true;
}

bool collectFiles(const fs::path& root, std::vector<fs::path>& files, std::wstring& err) {
    std::error_code ec;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    if (ec) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrReadPkgDir); return false; }
    for (; it != end; it.increment(ec)) {
        if (ec) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrWalkPkg); return false; }
        std::error_code sec;
        const auto status = fs::symlink_status(it->path(), sec);
        if (sec) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrStatPkg); return false; }
        if (fs::is_symlink(status)) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrSymlink); return false; }
        if (!fs::is_regular_file(status)) continue;
        const fs::path rel = fs::relative(it->path(), root, sec);
        if (sec || !safeRelative(rel)) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrInvalidPath); return false; }
        files.push_back(rel);
    }
    if (ec) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrWalkPkg); return false; }
    return true;
}

bool validatePayload(const fs::path& root, const std::wstring& version, std::vector<fs::path>& files, std::wstring& err) {
    std::error_code ec;
    if (!fs::is_regular_file(root / L"LyricIsland.exe", ec)) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrMissingExe); return false; }
    if (!collectFiles(root, files, err)) return false;
    std::ifstream ifs(root / L"Assets" / L"RuntimeFiles.json", std::ios::binary);
    if (!ifs) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrMissingManifest); return false; }
    const std::string raw((std::istreambuf_iterator<char>(ifs)), {});
    const RuntimeInventory inv = parseInventory(raw);
    if (!inv.present || inv.schema != 1 || inv.product != L"DotIsle" || inv.version != version) {
        err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrVersionMismatch);
        return false;
    }
    std::map<std::wstring, std::wstring> declared;
    for (const auto& [name, hash] : inv.files) {
        if (hash.size() != 64 || hash.find_first_not_of(L"0123456789abcdefABCDEF") != std::wstring::npos) {
            err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrInvalidHash);
            return false;
        }
        const fs::path rel(name);
        if (!safeRelative(rel)) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrManifestPath); return false; }
        declared[lowerCopy(normalizeRelative(name))] = hash;
    }
    if (declared.find(L"lyricisland.exe") == declared.end()) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrManifestExe); return false; }
    if (declared.size() + 1 != files.size()) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrFileMismatch); return false; }
    for (const auto& rel : files) {
        const std::wstring key = lowerCopy(rel.wstring());
        if (key == L"assets\\runtimefiles.json") continue;
        const auto it = declared.find(key);
        if (it == declared.end()) { err = island::i18n::trWStr(island::i18n::TextKey::UpdaterErrExtraFile) + rel.wstring(); return false; }
        const std::wstring actual = sha256File(root / rel);
        if (actual.empty() || _wcsicmp(actual.c_str(), it->second.c_str()) != 0) {
            err = island::i18n::trWStr(island::i18n::TextKey::UpdaterErrHashMismatch) + rel.wstring();
            return false;
        }
    }
    return true;
}

std::wstring normalizedDirectory(const fs::path& dir) {
    std::error_code ec;
    fs::path abs = fs::weakly_canonical(dir, ec);
    if (ec) abs = fs::absolute(dir, ec);
    std::wstring text = abs.lexically_normal().wstring();
    while (text.size() > 3 && (text.back() == L'\\' || text.back() == L'/')) text.pop_back();
    return text;
}

bool sameDirectory(const fs::path& left, const fs::path& right) {
    return _wcsicmp(normalizedDirectory(left).c_str(), normalizedDirectory(right).c_str()) == 0;
}

std::vector<DWORD> appProcessesInDirectory(const fs::path& targetDir) {
    std::vector<DWORD> pids;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry)) {
        if (entry.th32ProcessID == 0 || entry.th32ProcessID == GetCurrentProcessId()) continue;
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t image[32768]{};
        DWORD length = ARRAYSIZE(image);
        if (QueryFullProcessImageNameW(process, 0, image, &length)) {
            const fs::path exe(image);
            const std::wstring name = exe.filename().wstring();
            if ((_wcsicmp(name.c_str(), L"LyricIsland.exe") == 0 ||
                 _wcsicmp(name.c_str(), L"LyricIsland.Center.exe") == 0 ||
                 _wcsicmp(name.c_str(), L"DotIsle.Updater.exe") == 0) &&
                sameDirectory(exe.parent_path(), targetDir)) {
                pids.push_back(entry.th32ProcessID);
            }
        }
        CloseHandle(process);
    }
    CloseHandle(snap);
    return pids;
}

struct WindowCloseContext { DWORD pid; };

BOOL CALLBACK closeProcessWindow(HWND window, LPARAM param) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == reinterpret_cast<WindowCloseContext*>(param)->pid) PostMessageW(window, WM_CLOSE, 0, 0);
    return TRUE;
}

bool waitNoAppProcesses(const fs::path& targetDir, int timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
    for (;;) {
        if (appProcessesInDirectory(targetDir).empty()) return true;
        if (GetTickCount64() >= deadline) return false;
        Sleep(100);
    }
}

bool mainAppRunningInDirectory(const fs::path& targetDir) {
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool running = false;
    for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry)) {
        if (entry.th32ProcessID == 0 || entry.th32ProcessID == GetCurrentProcessId()) continue;
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t image[32768]{};
        DWORD length = ARRAYSIZE(image);
        if (QueryFullProcessImageNameW(process, 0, image, &length)) {
            const fs::path exe(image);
            if (_wcsicmp(exe.filename().wstring().c_str(), L"LyricIsland.exe") == 0 &&
                sameDirectory(exe.parent_path(), targetDir)) {
                running = true;
            }
        }
        CloseHandle(process);
        if (running) break;
    }
    CloseHandle(snap);
    return running;
}

bool stopDirectoryProcesses(const fs::path& targetDir, UpdateLog& log, size_t& stoppedCount, std::wstring& err) {
    stoppedCount = 0;
    const auto pids = appProcessesInDirectory(targetDir);
    if (pids.empty()) return true;
    stoppedCount = pids.size();
    log.write(island::i18n::trWCStr(island::i18n::TextKey::UpdaterLogReqExit));
    for (const DWORD pid : pids) {
        WindowCloseContext context{pid};
        EnumWindows(closeProcessWindow, reinterpret_cast<LPARAM>(&context));
    }
    if (waitNoAppProcesses(targetDir, 4000)) { log.write(island::i18n::trWCStr(island::i18n::TextKey::UpdaterLogExited)); return true; }
    for (const DWORD pid : appProcessesInDirectory(targetDir)) {
        const HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
        if (!process) continue;
        TerminateProcess(process, 1);
        WaitForSingleObject(process, 2000);
        CloseHandle(process);
    }
    if (waitNoAppProcesses(targetDir, 2500)) { log.write(island::i18n::trWCStr(island::i18n::TextKey::UpdaterLogTerminated)); return true; }
    err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrCloseProc);
    return false;
}

bool copyReplace(const fs::path& src, const fs::path& dst, std::wstring& err) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    fs::path temp = dst.parent_path() / (dst.filename().wstring() + L".dotisle-new-" + std::to_wstring(GetCurrentProcessId()));
    fs::remove(temp, ec);
    ec.clear();
    fs::copy_file(src, temp, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        err = island::i18n::trWStr(island::i18n::TextKey::UpdaterErrWriteTemp) + dst.filename().wstring();
        return false;
    }
    for (int retry = 0; retry < 40; ++retry) {
        if (MoveFileExW(temp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        const DWORD code = GetLastError();
        if (code != ERROR_ACCESS_DENIED && code != ERROR_SHARING_VIOLATION && code != ERROR_LOCK_VIOLATION) break;
        Sleep(100);
    }
    fs::remove(temp, ec);
    err = island::i18n::trWStr(island::i18n::TextKey::UpdaterErrReplaceFile) + dst.filename().wstring();
    return false;
}

struct ChangedFile {
    fs::path rel;
    bool existed = false;
};

void rollbackFiles(const fs::path& targetDir, const fs::path& backupDir, const std::vector<ChangedFile>& changed, UpdateLog& log) {
    for (auto it = changed.rbegin(); it != changed.rend(); ++it) {
        std::error_code ec;
        const fs::path dst = targetDir / it->rel;
        if (it->existed) {
            std::wstring err;
            if (copyReplace(backupDir / it->rel, dst, err)) log.write(island::i18n::trWStr(island::i18n::TextKey::UpdaterLogRolledBack) + it->rel.wstring());
            else log.write(island::i18n::trWStr(island::i18n::TextKey::UpdaterLogRollbackFail) + it->rel.wstring() + L" " + err);
        } else {
            ec.clear();
            fs::remove(dst, ec);
            if (ec) log.write(island::i18n::trWStr(island::i18n::TextKey::UpdaterLogRollbackDelFail) + it->rel.wstring());
            else log.write(island::i18n::trWStr(island::i18n::TextKey::UpdaterLogRemovedNew) + it->rel.wstring());
        }
    }
}

bool installFiles(const fs::path& srcRoot, const fs::path& targetDir, const fs::path& backupDir,
                  const std::vector<fs::path>& files, UpdateLog& log,
                  std::vector<ChangedFile>& changed, std::wstring& err) {
    for (const auto& rel : files) {
        if (!safeRelative(rel)) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrInvalidPath); return false; }
        if (_wcsicmp(rel.begin()->wstring().c_str(), L"Data") == 0) continue;
        const fs::path src = srcRoot / rel;
        const fs::path dst = targetDir / rel;
        std::error_code ec;
        if (fs::is_regular_file(dst, ec)) {
            const auto srcSize = fs::file_size(src, ec);
            if (!ec) {
                const auto dstSize = fs::file_size(dst, ec);
                if (!ec && srcSize == dstSize) {
                    const std::wstring left = sha256File(src);
                    const std::wstring right = sha256File(dst);
                    if (!left.empty() && _wcsicmp(left.c_str(), right.c_str()) == 0) continue;
                }
            }
            const fs::path backup = backupDir / rel;
            fs::create_directories(backup.parent_path(), ec);
            ec.clear();
            fs::copy_file(dst, backup, fs::copy_options::overwrite_existing, ec);
            if (ec) { err = island::i18n::trWStr(island::i18n::TextKey::UpdaterErrBackupFile) + rel.wstring(); return false; }
            if (!copyReplace(src, dst, err)) return false;
            changed.push_back(ChangedFile{rel, true});
        } else {
            if (!copyReplace(src, dst, err)) return false;
            changed.push_back(ChangedFile{rel, false});
        }
    }
    log.write(island::i18n::trWStr(island::i18n::TextKey::UpdaterLogReplacedPrefix) + std::to_wstring(changed.size()) + island::i18n::trWCStr(island::i18n::TextKey::UpdaterLogReplacedSuffix));
    return true;
}

bool managedPath(const std::wstring& key) {
    const std::wstring lower = lowerCopy(key);
    if (lower.empty() || lower.find(L"..") != std::wstring::npos || lower.find(L':') != std::wstring::npos) return false;
    const auto slash = lower.find(L'\\');
    if (slash == std::wstring::npos) {
        return lower.ends_with(L".exe") || lower.ends_with(L".dll") || lower == L"readme.md" || lower == L"license" ||
               lower == L"changelog.md" || lower == L"font-notice.md" || lower == L"third-party-notices.md" ||
               lower == L"rewrite.md" || lower == L"gesture-tutorial.md" || lower == L"netease-seekfix.md" ||
               lower == L"releasenotes.md" || lower == L"发布说明.md";
    }
    const std::wstring first = lower.substr(0, slash);
    return first == L"assets" || first == L"licenses" || first == L"docs" || first == L"examples" || first == L"sdk";
}

void cleanupObsolete(const fs::path& targetDir, const RuntimeInventory& oldInv, const std::vector<fs::path>& newFiles, UpdateLog& log) {
    std::set<std::wstring> keep;
    for (const auto& rel : newFiles) keep.insert(lowerCopy(rel.wstring()));
    std::error_code ec;
    for (const auto& [name, hash] : oldInv.files) {
        const std::wstring key = normalizeRelative(name);
        const std::wstring lower = lowerCopy(key);
        if (keep.contains(lower) || !managedPath(lower)) continue;
        const fs::path file = targetDir / key;
        if (!fs::is_regular_file(file, ec)) continue;
        const std::wstring actual = sha256File(file);
        if (actual.empty() || _wcsicmp(actual.c_str(), hash.c_str()) != 0) continue;
        ec.clear();
        if (!fs::remove(file, ec) || ec) continue;
        log.write(island::i18n::trWStr(island::i18n::TextKey::UpdaterLogCleanedOld) + key);
        fs::path parent = file.parent_path();
        while (parent != targetDir && parent != targetDir.root_path()) {
            ec.clear();
            if (!fs::remove(parent, ec) || ec) break;
            parent = parent.parent_path();
        }
    }
}

fs::path systemTarPath() {
    wchar_t dir[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(dir, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        const fs::path tar = fs::path(dir) / L"tar.exe";
        std::error_code ec;
        if (fs::exists(tar, ec)) return tar;
    }
    wchar_t resolved[32768]{};
    if (SearchPathW(nullptr, L"tar.exe", nullptr, ARRAYSIZE(resolved), resolved, nullptr) > 0) {
        return fs::path(resolved);
    }
    return L"tar.exe";
}

bool launchApp(const fs::path& exe, const fs::path& cwd, UpdateLog& log, bool confirm, std::wstring& err) {
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec)) { err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrExeNotFound); return false; }
    std::wstring command = island::quoteWinArg(exe.wstring());
    std::vector<wchar_t> buffer(command.begin(), command.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), buffer.data(), nullptr, nullptr, FALSE, 0, nullptr, cwd.c_str(), &si, &pi)) {
        err = island::i18n::trWStr(island::i18n::TextKey::UpdaterErrLaunchFailed) + std::to_wstring(GetLastError());
        log.write(err);
        return false;
    }
    bool ok = true;
    if (confirm) {
        const DWORD wait = WaitForSingleObject(pi.hProcess, 4500);
        DWORD code = 0;
        ok = wait == WAIT_TIMEOUT && GetExitCodeProcess(pi.hProcess, &code) && code == STILL_ACTIVE;
        if (!ok) err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrExitedEarly);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (ok) log.write(island::i18n::trWStr(island::i18n::TextKey::UpdaterLogLaunched) + exe.wstring());
    else log.write(err);
    return ok;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool previewMode = false;
    bool applyMode = false;
    DWORD parentPid = 0;
    fs::path targetDir, packageFile;
    std::wstring rawTarget, rawPackage;
    std::wstring version = L"6.0.0", expectedSha;

    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--preview") previewMode = true;
        else if (a == L"--apply") applyMode = true;
        else if (a == L"--pid" && i + 1 < argc) parentPid = static_cast<DWORD>(_wtoi(argv[++i]));
        else if (a == L"--target" && i + 1 < argc) rawTarget = argv[++i];
        else if (a == L"--package" && i + 1 < argc) rawPackage = argv[++i];
        else if (a == L"--version" && i + 1 < argc) version = argv[++i];
        else if (a == L"--sha256" && i + 1 < argc) expectedSha = argv[++i];
    }
    if (argv) LocalFree(argv);

    if (!applyMode && !previewMode) previewMode = true;

    version = island::sanitizeSemverVersion(version);
    if (version.empty()) {
        CoUninitialize();
        return 1;
    }
    if (applyMode) {
        if (!island::isSafeCliPathArg(rawTarget) || !island::isSafeCliPathArg(rawPackage)) {
            CoUninitialize();
            return 1;
        }
        targetDir = rawTarget;
        packageFile = rawPackage;
    }

    AppCtx ctx;
    ctx.previewMode = previewMode;
    ctx.reducedMotion = querySystemReducedMotion();
    ctx.hc = island::accessibility::contrast::querySystemHighContrastPalette();
    ctx.startMs = GetTickCount64();
    ctx.dpiScale = std::max(1.f, static_cast<float>(GetDpiForSystem()) / 96.f);
    ctx.pxW = static_cast<UINT>(std::lround(kWinW * ctx.dpiScale));
    ctx.pxH = static_cast<UINT>(std::lround(kWinH * ctx.dpiScale));
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    ctx.winX = wa.left + ((wa.right - wa.left) - static_cast<int>(ctx.pxW)) / 2;
    ctx.winY = wa.top - static_cast<int>(std::lround(12.f * ctx.dpiScale));

    WNDCLASSW wc{};
    wc.lpfnWndProc = updaterWndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"DotIsle.UpdaterOverlay.v1";
    RegisterClassW(&wc);

    ctx.hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        wc.lpszClassName, island::i18n::trWCStr(island::i18n::TextKey::UpdaterAppTitle), WS_POPUP | WS_VISIBLE,
        ctx.winX, ctx.winY, static_cast<int>(ctx.pxW), static_cast<int>(ctx.pxH),
        nullptr, nullptr, inst, nullptr);
    if (!ctx.hwnd) {
        CoUninitialize();
        return 1;
    }
    SetWindowLongPtrW(ctx.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&ctx));
    ctx.uiaHost = std::make_unique<island::accessibility::IslandUiaHost>(
        ctx.hwnd, [](const island::accessibility::SemanticNode&) {});

    auto setUi = [&](std::wstring title, std::wstring sub, std::wstring val, float prog, bool failed = false) {
        std::scoped_lock lock(ctx.mu);
        ctx.state.title = std::move(title);
        ctx.state.subtitle = std::move(sub);
        ctx.state.value = std::move(val);
        ctx.state.progress = prog;
        ctx.state.failed = failed;
    };

    std::atomic<int> exitCode{previewMode ? 0 : 1};

    std::thread worker([&]() {
        if (previewMode) {
            setUi(island::i18n::trWStr(island::i18n::TextKey::UpdaterUiDownloadingV) + version, island::i18n::trWCStr(island::i18n::TextKey::UpdaterUiDemoDl), L"57%", 0.57f);
            Sleep(1800);
            setUi(island::i18n::trWStr(island::i18n::TextKey::UpdaterUiInstallingV) + version, island::i18n::trWCStr(island::i18n::TextKey::UpdaterUiVerifying), L"", -1.f);
            Sleep(1800);
            setUi(island::i18n::trWStr(island::i18n::TextKey::UpdaterUiCompletedV) + version, island::i18n::trWCStr(island::i18n::TextKey::UpdaterUiRestarting), L"100%", 1.f);
            Sleep(1200);
            exitCode.store(0, std::memory_order_release);
            ctx.quit.store(true, std::memory_order_release);
            return;
        }

        UpdateLog log;
        log.open(targetDir, version);
        log.write(island::i18n::trWStr(island::i18n::TextKey::UpdaterLogStartInstall) + version + island::i18n::trWStr(island::i18n::TextKey::UpdaterLogTargetDir) + targetDir.wstring() + island::i18n::trWStr(island::i18n::TextKey::UpdaterLogPackageFile) + packageFile.wstring());

        const fs::path cacheRoot = packageFile.parent_path();
        const fs::path stageDir = cacheRoot / (L"stage-" + version);
        const fs::path backupDir = cacheRoot / (L"backup-" + version);
        fs::path srcRoot;
        std::vector<fs::path> newFiles;
        std::vector<ChangedFile> changed;
        RuntimeInventory oldInventory;
        bool parentWaited = false;

        island::updater_core::ApplyConfig cfg;
        cfg.version = version;
        cfg.expectedSha256 = expectedSha;
        cfg.hasParentProcess = (parentPid != 0);
        cfg.stagePathSafe = island::isPathStrictlyUnder(cacheRoot, stageDir);
        cfg.backupPathSafe = island::isPathStrictlyUnder(cacheRoot, backupDir);

        island::updater_core::ApplyCallbacks cb;
        cb.setUi = [&](std::wstring title, std::wstring sub, std::wstring val, float prog, bool failed) {
            setUi(std::move(title), std::move(sub), std::move(val), prog, failed);
        };
        cb.log = [&](const std::wstring& line) {
            log.write(line);
        };
        cb.computePackageSha256 = [&]() -> std::wstring {
            return sha256File(packageFile);
        };
        cb.extractPackage = [&](std::wstring& err) -> bool {
            std::error_code ec;
            fs::remove_all(stageDir, ec);
            fs::create_directories(stageDir, ec);
            const fs::path tarPath = systemTarPath();
            const std::wstring extractCmd = std::format(L"{} -xf {} -C {}",
                                                        island::quoteWinArg(tarPath.wstring()),
                                                        island::quoteWinArg(packageFile.wstring()),
                                                        island::quoteWinArg(stageDir.wstring()));
            if (!runCommandWait(tarPath, extractCmd)) {
                err = island::i18n::trWCStr(island::i18n::TextKey::UpdaterErrExtractFail);
                return false;
            }
            srcRoot = resolvePayloadRoot(stageDir);
            return true;
        };
        cb.validatePayload = [&](std::wstring& err, size_t& fileCount) -> bool {
            newFiles.clear();
            if (!validatePayload(srcRoot, version, newFiles, err)) return false;
            fileCount = newFiles.size();
            return true;
        };
        cb.cleanupStageDir = [&]() {
            if (cfg.stagePathSafe) {
                std::error_code ec;
                fs::remove_all(stageDir, ec);
            }
        };
        cb.cleanupBackupDir = [&]() {
            if (cfg.backupPathSafe) {
                std::error_code ec;
                fs::remove_all(backupDir, ec);
            }
        };
        cb.waitForParentExit = [&]() {
            if (parentWaited || parentPid == 0) return;
            parentWaited = true;
            if (HANDLE hp = OpenProcess(SYNCHRONIZE, FALSE, parentPid)) {
                if (WaitForSingleObject(hp, 15000) == WAIT_TIMEOUT) {
                    log.write(island::i18n::trWCStr(island::i18n::TextKey::UpdaterLogWaitTimeout));
                }
                CloseHandle(hp);
            }
            Sleep(300);
        };
        cb.stopDirectoryProcesses = [&]() -> island::updater_core::StopProcessesResult {
            island::updater_core::StopProcessesResult res;
            res.ok = stopDirectoryProcesses(targetDir, log, res.stoppedCount, res.error);
            return res;
        };
        cb.installFiles = [&](std::wstring& err) -> bool {
            {
                std::ifstream oldFile(targetDir / L"Assets" / L"RuntimeFiles.json", std::ios::binary);
                if (oldFile) {
                    const std::string raw((std::istreambuf_iterator<char>(oldFile)), {});
                    oldInventory = parseInventory(raw);
                }
            }
            std::error_code ec;
            fs::remove_all(backupDir, ec);
            fs::create_directories(backupDir, ec);
            changed.clear();
            return installFiles(srcRoot, targetDir, backupDir, newFiles, log, changed, err);
        };
        cb.rollbackFiles = [&]() {
            rollbackFiles(targetDir, backupDir, changed, log);
        };
        cb.launchMainApp = [&](bool confirm, std::wstring& err) -> bool {
            return launchApp(targetDir / L"LyricIsland.exe", targetDir, log, confirm, err);
        };
        cb.isMainAppRunning = [&]() -> bool {
            return mainAppRunningInDirectory(targetDir);
        };
        cb.cleanupObsoleteFiles = [&]() {
            if (oldInventory.present) cleanupObsolete(targetDir, oldInventory, newFiles, log);
        };

        const auto outcome = island::updater_core::executeUpdaterApply(cfg, cb);
        exitCode.store(island::updater_core::exitCodeForApplyOutcome(outcome), std::memory_order_release);
        Sleep(static_cast<DWORD>(std::max(0, outcome.uiHoldMs)));
        ctx.quit.store(true, std::memory_order_release);
    });

    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw.GetAddressOf()));

    std::vector<uint8_t> pixels;
    MSG msg{};
    while (!ctx.quit.load(std::memory_order_acquire)) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) ctx.quit.store(true, std::memory_order_release);
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (wic && d2d && dw) {
            renderFrame(wic.Get(), d2d.Get(), dw.Get(), ctx, pixels);
            if (!pixels.empty()) presentLayered(ctx.hwnd, ctx.winX, ctx.winY, ctx.pxW, ctx.pxH, pixels);
        }
        if (ctx.uiaHost) {
            UiState snap;
            {
                std::scoped_lock lock(ctx.mu);
                snap = ctx.state;
            }
            const auto tree = buildUpdaterSurfaceTree(ctx, snap);
            const std::wstring announcement = snap.title + (snap.subtitle.empty() ? L"" : (L" · " + snap.subtitle));
            const bool changed = (announcement != ctx.lastAnnounced);
            ctx.uiaHost->syncTree(tree, L"", changed);
            if (changed && !announcement.empty()) {
                ctx.lastAnnounced = announcement;
                ctx.uiaHost->announceLiveRegion(announcement);
            }
        }
        Sleep(16);
    }

    if (worker.joinable()) worker.join();
    if (ctx.uiaHost) {
        ctx.uiaHost->disconnect();
        ctx.uiaHost.reset();
    }
    dw.Reset();
    d2d.Reset();
    wic.Reset();
    DestroyWindow(ctx.hwnd);
    CoUninitialize();
    return exitCode.load(std::memory_order_acquire);
}
