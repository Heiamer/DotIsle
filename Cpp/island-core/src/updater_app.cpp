// 独立纯 C++23 点屿更新器（DotIsle.Updater.exe）：
// 1:1 仿照老版 Rust update_card.rs + vello_overlay.rs 的顶置悬浮烟熏水晶卡片与纯白光学彗星进度条，
// 负责在主程序退出后执行 SHA-256 校验、解压替换与自动重启新版 LyricIsland.exe。
#include <windows.h>
#include <bcrypt.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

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
    std::wstring title = L"正在准备更新";
    std::wstring subtitle = L"请保持点屿运行，完成后将自动重启";
    std::wstring value;
    float progress = -1.f; // <0 表示不确定往复彗星，0..1 表示确定进度
    bool done = false;
    bool failed = false;
};

struct AppCtx {
    std::mutex mu;
    UiState state;
    std::atomic<bool> quit{false};
    ULONGLONG startMs = 0;
    float dpiScale = 1.f;
    HWND hwnd = nullptr;
    int winX = 0, winY = 0;
    UINT pxW = 448, pxH = 252;
};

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

    // 外缘柔和投影
    for (int i = 0; i < 4; ++i) {
        float expand = 2.f + i * 3.5f;
        if (auto sh = makeSquircle(d2d, D2D1::RectF(card.left - expand, card.top - expand * 0.4f + 4.f, card.right + expand, card.bottom + expand + 4.f), kCardR + expand * 0.5f)) {
            brush->SetColor(D2D1::ColorF(0x000000u, 0.10f * (4 - i) / 4.f));
            rt->FillGeometry(sh.Get(), brush.Get());
        }
    }

    // ColorOS 17 玄墨水晶深色四段垂直渐变底
    {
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
    brush->SetColor(D2D1::ColorF(0xffffffu, 0.24f));
    rt->DrawLine(D2D1::Point2F(card.left + 28.f, card.top + 1.2f), D2D1::Point2F(card.right - 28.f, card.top + 1.2f), brush.Get(), 1.f);

    // 左侧 44x44 圆角 14px 中性玻璃图标座 + 灵动岛胶囊微标
    const float pad = 24.f;
    const float tx = card.left + pad, ty = card.top + 20.f, tile = 44.f;
    brush->SetColor(D2D1::ColorF(0xffffffu, 0.10f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tile, ty + tile), 14.f, 14.f), brush.Get());
    brush->SetColor(D2D1::ColorF(0xffffffu, 0.12f));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx + 0.5f, ty + 0.5f, tx + tile - 0.5f, ty + tile - 0.5f), 13.5f, 13.5f), brush.Get(), 1.f);
    brush->SetColor(D2D1::ColorF(0xffffffu, 0.96f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx + 10.f, ty + 16.f, tx + 34.f, ty + 28.f), 6.f, 6.f), brush.Get());

    // 两级标题与副标题（完全对齐 Rust update_card.rs 像素坐标）
    const float textX = tx + tile + 14.f;
    const float rightEdge = card.right - pad;
    if (fLabel) {
        brush->SetColor(D2D1::ColorF(0xa8aab0u, 0.95f));
        static constexpr std::wstring_view kHdr = L"软件更新";
        rt->DrawText(kHdr.data(), static_cast<UINT32>(kHdr.size()), fLabel.Get(), D2D1::RectF(textX, ty + 1.f, rightEdge - 64.f, ty + 18.f), brush.Get());
    }
    if (fTitle) {
        brush->SetColor(D2D1::ColorF(s.failed ? 0xff6961u : 0xffffffu, 0.98f));
        rt->DrawText(s.title.data(), static_cast<UINT32>(s.title.size()), fTitle.Get(), D2D1::RectF(textX, ty + 18.f, rightEdge - 40.f, ty + 40.f), brush.Get());
    }
    if (fSub) {
        brush->SetColor(D2D1::ColorF(0xa8aab0u, 0.92f));
        rt->DrawText(s.subtitle.data(), static_cast<UINT32>(s.subtitle.size()), fSub.Get(), D2D1::RectF(textX, ty + 44.f, rightEdge, ty + 82.f), brush.Get());
    }
    if (!s.value.empty() && fRight) {
        brush->SetColor(D2D1::ColorF(0xffffffu, 0.96f));
        rt->DrawText(s.value.data(), static_cast<UINT32>(s.value.size()), fRight.Get(), D2D1::RectF(rightEdge - 72.f, ty + 2.f, rightEdge, ty + 20.f), brush.Get());
    }
    if (s.progress >= 1.f) {
        float cx = rightEdge - 14.f, cy = ty + tile * 0.5f;
        brush->SetColor(D2D1::ColorF(0xffffffu, 0.16f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 14.f, 14.f), brush.Get());
        brush->SetColor(D2D1::ColorF(0x30d158u, 0.98f));
        rt->DrawLine(D2D1::Point2F(cx - 5.f, cy), D2D1::Point2F(cx - 1.f, cy + 4.f), brush.Get(), 2.2f);
        rt->DrawLine(D2D1::Point2F(cx - 1.f, cy + 4.f), D2D1::Point2F(cx + 6.f, cy - 4.f), brush.Get(), 2.2f);
    }

    // 纯白光学彗星进度条（仿 Rust update_card.rs comet_progress）
    const float barX = card.left + pad;
    const float barY = card.bottom - 64.f;
    const float barW = kCardW - pad * 2.f;
    const float barH = 4.f;
    brush->SetColor(D2D1::ColorF(0xffffffu, 0.16f));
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
            brush->SetColor(D2D1::ColorF(0xffffffu, 0.96f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + fw, barY + barH), 2.f, 2.f), brush.Get());
            drawFlare(barX + fw - 4.f, barY + barH * 0.5f, 22.f, 8.f);
        }
    } else {
        float headW = std::clamp(barW * 0.26f, 44.f, barW);
        float ease = cometTravel(timeMs / 1400.f);
        float hx = barX + (barW - headW) * ease;
        drawFlare(hx + headW * 0.5f, barY + barH * 0.5f, headW * 0.72f, 10.f);
        brush->SetColor(D2D1::ColorF(0xffffffu, 0.96f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(hx, barY, hx + headW, barY + barH), 2.f, 2.f), brush.Get());
    }

    // 底部状态栏
    if (fFoot) {
        brush->SetColor(D2D1::ColorF(0xa8aab0u, 0.85f));
        static constexpr std::wstring_view kSvc = L"点屿更新服务";
        rt->DrawText(kSvc.data(), static_cast<UINT32>(kSvc.size()), fFoot.Get(), D2D1::RectF(barX, card.bottom - 34.f, barX + 160.f, card.bottom - 14.f), brush.Get());
    }
    if (fFootR) {
        brush->SetColor(D2D1::ColorF(0xa8aab0u, 0.85f));
        std::wstring_view hint = s.failed ? L"原程序已保留" : (s.progress >= 1.f ? L"已完成，可继续使用" : L"请保持点屿运行");
        rt->DrawText(hint.data(), static_cast<UINT32>(hint.size()), fFootR.Get(), D2D1::RectF(rightEdge - 180.f, card.bottom - 34.f, rightEdge, card.bottom - 14.f), brush.Get());
    }

    // 卡片 1px 外缘微光学边
    if (squircle) {
        brush->SetColor(D2D1::ColorF(0xffffffu, 0.16f));
        rt->DrawGeometry(squircle.Get(), brush.Get(), 1.f);
    }

    if (FAILED(rt->EndDraw())) return;
    pixels.resize(static_cast<size_t>(ctx.pxW) * ctx.pxH * 4);
    WICRect rc{0, 0, static_cast<INT>(ctx.pxW), static_cast<INT>(ctx.pxH)};
    bmp->CopyPixels(&rc, ctx.pxW * 4, static_cast<UINT>(pixels.size()), pixels.data());
}

bool runCommandWait(const std::wstring& cmdLine) {
    std::wstring mutableCmd = cmdLine;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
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
    for (const auto& entry : fs::directory_iterator(extractedDir, ec)) {
        if (entry.is_directory() && fs::exists(entry.path() / L"LyricIsland.exe")) {
            return entry.path();
        }
    }
    return extractedDir;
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
    std::wstring version = L"5.5.8", expectedSha;

    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--preview") previewMode = true;
        else if (a == L"--apply") applyMode = true;
        else if (a == L"--pid" && i + 1 < argc) parentPid = static_cast<DWORD>(_wtoi(argv[++i]));
        else if (a == L"--target" && i + 1 < argc) targetDir = argv[++i];
        else if (a == L"--package" && i + 1 < argc) packageFile = argv[++i];
        else if (a == L"--version" && i + 1 < argc) version = argv[++i];
        else if (a == L"--sha256" && i + 1 < argc) expectedSha = argv[++i];
    }
    if (argv) LocalFree(argv);

    if (!applyMode && !previewMode) previewMode = true;

    AppCtx ctx;
    ctx.startMs = GetTickCount64();
    ctx.dpiScale = std::max(1.f, static_cast<float>(GetDpiForSystem()) / 96.f);
    ctx.pxW = static_cast<UINT>(std::lround(kWinW * ctx.dpiScale));
    ctx.pxH = static_cast<UINT>(std::lround(kWinH * ctx.dpiScale));
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    ctx.winX = wa.left + ((wa.right - wa.left) - static_cast<int>(ctx.pxW)) / 2;
    ctx.winY = wa.top - static_cast<int>(std::lround(12.f * ctx.dpiScale));

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.lpszClassName = L"DotIsle.UpdaterOverlay.v1";
    RegisterClassW(&wc);

    ctx.hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        wc.lpszClassName, L"点屿更新服务", WS_POPUP | WS_VISIBLE,
        ctx.winX, ctx.winY, static_cast<int>(ctx.pxW), static_cast<int>(ctx.pxH),
        nullptr, nullptr, inst, nullptr);
    if (!ctx.hwnd) {
        CoUninitialize();
        return 1;
    }

    auto setUi = [&](std::wstring title, std::wstring sub, std::wstring val, float prog, bool failed = false) {
        std::scoped_lock lock(ctx.mu);
        ctx.state.title = std::move(title);
        ctx.state.subtitle = std::move(sub);
        ctx.state.value = std::move(val);
        ctx.state.progress = prog;
        ctx.state.failed = failed;
    };

    std::thread worker([&]() {
        if (previewMode) {
            setUi(L"正在下载更新 v" + version, L"已下载 14.2 MB / 24.8 MB · 来源 GitCode", L"57%", 0.57f);
            Sleep(1800);
            setUi(L"正在安装更新 v" + version, L"正在校验并替换文件，请勿关闭…", L"", -1.f);
            Sleep(1800);
            setUi(L"更新已完成 v" + version, L"点屿已就绪，即将重新启动", L"100%", 1.f);
            Sleep(1200);
            ctx.quit.store(true, std::memory_order_release);
            return;
        }

        // 1. 等待原主进程退出释放文件锁
        setUi(L"正在准备安装 v" + version, L"等待点屿主程序保存数据并退出…", L"", -1.f);
        if (parentPid != 0) {
            if (HANDLE hp = OpenProcess(SYNCHRONIZE, FALSE, parentPid)) {
                WaitForSingleObject(hp, 15000);
                CloseHandle(hp);
            }
        }
        Sleep(400);

        // 2. SHA-256 校验
        setUi(L"正在校验更新包 v" + version, L"校验下载文件完整性，确保安全替换", L"20%", 0.20f);
        if (!expectedSha.empty()) {
            auto actual = sha256File(packageFile);
            if (actual != expectedSha) {
                setUi(L"校验失败", L"更新包摘要不匹配，原程序保持不变", L"", 0.f, true);
                Sleep(3500);
                ctx.quit.store(true, std::memory_order_release);
                return;
            }
        }

        // 3. 解压更新包到临时目录
        setUi(L"正在解压更新 v" + version, L"正在展开新版运行文件…", L"48%", 0.48f);
        fs::path stageDir = packageFile.parent_path() / (L"stage-" + version);
        std::error_code ec;
        fs::remove_all(stageDir, ec);
        fs::create_directories(stageDir, ec);
        std::wstring extractCmd = std::format(L"tar.exe -xf \"{}\" -C \"{}\"", packageFile.wstring(), stageDir.wstring());
        if (!runCommandWait(extractCmd)) {
            setUi(L"解压更新包失败", L"无法展开更新归档，原程序保持不变", L"", 0.f, true);
            Sleep(3500);
            ctx.quit.store(true, std::memory_order_release);
            return;
        }

        // 4. 复制替换到目标目录（保留用户 Data/ 目录）
        setUi(L"正在安装更新 v" + version, L"正在替换程序文件，请勿断电或关闭…", L"78%", 0.78f);
        fs::path srcRoot = resolvePayloadRoot(stageDir);
        bool copyOk = true;
        for (const auto& entry : fs::recursive_directory_iterator(srcRoot, ec)) {
            auto rel = fs::relative(entry.path(), srcRoot, ec);
            if (rel.empty()) continue;
            auto top = rel.begin()->wstring();
            if (_wcsicmp(top.c_str(), L"Data") == 0) continue;
            fs::path dst = targetDir / rel;
            if (entry.is_directory()) {
                fs::create_directories(dst, ec);
            } else {
                fs::create_directories(dst.parent_path(), ec);
                for (int retry = 0; retry < 12; ++retry) {
                    ec.clear();
                    fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing, ec);
                    if (!ec) break;
                    Sleep(250);
                }
                if (ec) { copyOk = false; break; }
            }
        }
        fs::remove_all(stageDir, ec);

        if (!copyOk) {
            setUi(L"文件替换受阻", L"部分文件仍被占用，请关闭所有点屿窗口后重试", L"", 0.f, true);
            Sleep(4000);
            ctx.quit.store(true, std::memory_order_release);
            return;
        }

        // 5. 启动新版点屿
        setUi(L"更新已完成 v" + version, L"正在重新启动点屿…", L"100%", 1.f);
        fs::path launchExe = targetDir / L"LyricIsland.exe";
        if (fs::exists(launchExe)) {
            ShellExecuteW(nullptr, L"open", launchExe.c_str(), nullptr, targetDir.c_str(), SW_SHOWNORMAL);
        }
        Sleep(1600);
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
        Sleep(16);
    }

    if (worker.joinable()) worker.join();
    dw.Reset();
    d2d.Reset();
    wic.Reset();
    DestroyWindow(ctx.hwnd);
    CoUninitialize();
    return 0;
}
