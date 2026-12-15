// 纯 C++23 实现的 dotisle_desktop.dll 桥接层（apple-widget-craft 规范全面重构版）：
// - Rule 1: Unified Half-Cell Grid Geometry (CELL=76, GAP=12, 统一外圆角 R=38 DIP, 同心内圆角 max(10, R-P))
// - Rule 2: Pure Apple White (#FFFFFF) & Apple Black (#1C1C1E) 哑光表面，零液态玻璃、零模糊、零彩色大底
// - Rule 3: Hero + Whisper 极致字重与字号反差，等宽数字排版
// - Rule 4: 90% 纯黑白灰单色 + 10% Apple 系统语义信号色
// - Rule 5: 6 大空间原型（Corner-Anchored / Perimeter-Framed / Split Hero + Micro-Grid / Equal-Slot Rings / Split-Art Media / Full-Bleed Clipped Fill）
// - Rule 6: 零杂音微可视化（Squircle 60 刻度周长表盘 / 28° 缺口进度环 / 双裁切地平线波 / 行内面积 Sparkline / 比例范围条）
#include "store.h"
#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <shellapi.h>
#include <mmsystem.h>
#include <random>
#include <cwctype>
#include <utility>
#include <windowsx.h>
#pragma comment(lib,"winmm.lib")
#pragma comment(lib,"shell32.lib")

namespace {
using Microsoft::WRL::ComPtr;
using namespace island;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kCell = 76.f;
constexpr float kGap = 12.f;
constexpr float kOuterRadius = kCell * 0.5f; // 38.0 DIP 统一半格圆角

// Apple System Semantic Colors (Rule 4)
constexpr uint32_t kRedLight = 0xff3b30u;
constexpr uint32_t kRedDark = 0xff453au;
constexpr uint32_t kBlueLight = 0x007affu;
constexpr uint32_t kBlueDark = 0x0a84ffu;
constexpr uint32_t kGreenLight = 0x34c759u;
constexpr uint32_t kGreenDark = 0x30d158u;
constexpr uint32_t kAmber = 0xff9f0au;
constexpr uint32_t kPurple = 0xaf52deu;
constexpr uint32_t kOrange = 0xff9500u;

std::atomic<bool> g_stop{false};
std::mutex g_snapMutex;
std::string g_lastSnapshot;
std::atomic<uint64_t> g_snapVersion{0};
std::mutex g_wakeMutex;
HANDLE g_wakeEvent = nullptr;

#include <roapi.h>
#pragma comment(lib, "runtimeobject.lib")

// RAII 保证 RoInitialize(RO_INIT_SINGLETHREADED) 同时初始化 COM STA 与 WinRT 运行时，
// 防止消息泵卸载 Windows.Data.Json.dll 导致 C++/WinRT factory_cache 悬空触发 0xC0000005，
// 并在所有 COM / WinRT 对象析构之后再清理工厂缓存并 RoUninitialize()。
struct CoScopeGuard {
    HRESULT hr = E_FAIL;
    bool useRo = false;
    explicit CoScopeGuard(DWORD coinit = COINIT_APARTMENTTHREADED) noexcept {
        hr = RoInitialize(RO_INIT_SINGLETHREADED);
        if (SUCCEEDED(hr)) {
            useRo = true;
        } else {
            hr = CoInitializeEx(nullptr, coinit);
        }
    }
    ~CoScopeGuard() noexcept {
        winrt::clear_factory_cache();
        if (useRo) {
            RoUninitialize();
        } else if (SUCCEEDED(hr)) {
            CoUninitialize();
        }
    }
    CoScopeGuard(const CoScopeGuard&) = delete;
    CoScopeGuard& operator=(const CoScopeGuard&) = delete;
};

std::string wideToUtf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (need <= 0) return {};
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), need, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(const uint8_t* data, size_t len) {
    if (!data || len == 0) return {};
    int need = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(data), static_cast<int>(len), nullptr, 0);
    if (need <= 0) return {};
    std::wstring out(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(data), static_cast<int>(len), out.data(), need);
    return out;
}

ptrdiff_t writeOut(const void* src, size_t len, uint8_t* out, size_t cap) {
    if (!out || len > cap) return -static_cast<ptrdiff_t>(len);
    if (len > 0) std::memcpy(out, src, len);
    return static_cast<ptrdiff_t>(len);
}

// Rule 1: Unified Half-Cell Grid Geometry (CELL=76, GAP=12, R=38)
std::pair<UINT, UINT> widgetDimensions(std::wstring_view size) {
    if (size == L"1x1") return {76, 76};
    if (size == L"2x1") return {164, 76};
    if (size == L"1x2") return {76, 164};
    if (size == L"4x1") return {340, 76};
    if (size == L"medium" || size == L"Medium" || size == L"4x2") return {340, 164};
    if (size == L"large" || size == L"Large" || size == L"4x4") return {340, 340};
    return {164, 164}; // small / 2x2
}

float innerRadius(float pad) {
    return std::max(10.f, kOuterRadius - pad);
}

std::wstring normalizeKind(std::wstring_view raw) {
    if (raw == L"Clock") return L"clock";
    if (raw == L"Calendar") return L"calendar";
    if (raw == L"Todo" || raw == L"todo") return L"todos";
    if (raw == L"Focus" || raw == L"timer") return L"focus";
    if (raw == L"Music") return L"music";
    if (raw == L"System") return L"system";
    if (raw == L"Notes" || raw == L"notes" || raw == L"Note") return L"note";
    if (raw == L"Weather") return L"weather";
    if (raw == L"Hydration") return L"hydration";
    return std::wstring(raw);
}

std::wstring safeField(const Object& obj, const wchar_t* key, std::wstring_view fallback = L"") {
    if (!obj) return std::wstring(fallback);
    return field(obj, key, fallback);
}

Object namedObj(const Object& parent, const wchar_t* key) {
    if (parent && parent.HasKey(key) && parent.Lookup(key).ValueType() == JsonValueType::Object) {
        return parent.GetNamedObject(key);
    }
    return Object{nullptr};
}

Array namedArr(const Object& parent, const wchar_t* key) {
    if (parent && parent.HasKey(key) && parent.Lookup(key).ValueType() == JsonValueType::Array) {
        return parent.GetNamedArray(key);
    }
    return Array{nullptr};
}

// Rule 2: Pure Apple White & Apple Black Design Tokens
struct AppleTokens {
    bool light = false;
    float cardAlpha = 1.f;
    uint32_t cardBg = 0x1c1c1eu;
    uint32_t border = 0xffffffu;
    float borderAlpha = 0.08f;
    uint32_t textPrimary = 0xffffffu;
    uint32_t textSecondary = 0xebebf5u;
    float textSecondaryAlpha = 0.60f;
    uint32_t textTertiary = 0xebebf5u;
    float textTertiaryAlpha = 0.30f;
    uint32_t divider = 0x545458u;
    float dividerAlpha = 0.48f;
    uint32_t trackBg = 0x787880u;
    float trackBgAlpha = 0.28f;
    uint32_t pillBg = 0x787880u;
    float pillBgAlpha = 0.24f;
    uint32_t sliderTrack = 0x2c2c2eu;
    uint32_t sliderFill = 0xffffffu;
    uint32_t red = kRedDark;
    uint32_t blue = kBlueDark;
    uint32_t green = kGreenDark;
};

struct WidgetRenderData {
    std::wstring kind;
    std::wstring size;
    std::wstring id;
    std::wstring material = L"solidDark";
    float opacity = 1.0f;
    SYSTEMTIME now{};
    Object snapshot{nullptr};
    Object config{nullptr};
    Object widgetData{nullptr};
};

AppleTokens tokensFor(const WidgetRenderData& d) {
    AppleTokens t;
    t.light = (d.material == L"solidLight");
    // 纯实心哑光表面（桌面小组件支持透明度滑块，默认 100% 不透明，无液态玻璃）
    t.cardAlpha = std::clamp(d.opacity, 0.05f, 1.0f);
    if (t.light) {
        t.cardBg = 0xffffffu;
        t.border = 0x000000u;
        t.borderAlpha = 0.06f;
        t.textPrimary = 0x1c1c1eu;
        t.textSecondary = 0x55555bu;
        t.textSecondaryAlpha = 1.0f;
        t.textTertiary = 0x66666cu;
        t.textTertiaryAlpha = 1.0f;
        t.divider = 0x3c3c43u;
        t.dividerAlpha = 0.12f;
        t.trackBg = 0x787880u;
        t.trackBgAlpha = 0.14f;
        t.pillBg = 0x787880u;
        t.pillBgAlpha = 0.12f;
        t.sliderTrack = 0xe5e5eau;
        t.sliderFill = 0x1c1c1eu;
        t.red = kRedLight;
        t.blue = kBlueLight;
        t.green = kGreenLight;
    }
    return t;
}

ComPtr<ID2D1PathGeometry> makeSquircle(ID2D1Factory* d2d, const D2D1_RECT_F& rect, float radius) {
    const float w = std::max(1.f, rect.right - rect.left);
    const float h = std::max(1.f, rect.bottom - rect.top);
    const float r = std::clamp(radius, 0.f, std::min(w, h) * 0.5f);
    const float extX = std::min(w * 0.5f, r * 1.24f);
    const float extY = std::min(h * 0.5f, r * 1.24f);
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

ComPtr<ID2D1StrokeStyle> roundStroke(ID2D1Factory* d2d) {
    ComPtr<ID2D1StrokeStyle> style;
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    d2d->CreateStrokeStyle(sp, nullptr, 0, &style);
    return style;
}

// Pattern 2: Squircle Perimeter Scale Algorithm (Archetype B)
// 在正方形区域内沿 pad=7, R=33 的 9 段顺时针轮廓均匀采样 N 个刻度（15 的倍数加长加粗）
void drawSquircleTicks(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                       float x0, float y0, float side, int activeCount, int totalTicks,
                       uint32_t activeRgb, uint32_t minorRgb, float minorAlpha) {
    const float scale = side / 164.f;
    const float pad = 7.f * scale;
    const float r = 33.f * scale;
    const float inner = side - 2.f * pad;
    const float straight = std::max(1.f, inner - 2.f * r);
    const float halfTop = straight * 0.5f;
    const float qArc = 0.5f * kPi * r;
    const float totalLen = 4.f * straight + 4.f * qArc;

    const float cxR = x0 + side - pad - r;
    const float cxL = x0 + pad + r;
    const float cyT = y0 + pad + r;
    const float cyB = y0 + side - pad - r;
    auto cap = roundStroke(d2d);

    for (int i = 0; i < totalTicks; ++i) {
        float d = (static_cast<float>(i) / static_cast<float>(totalTicks)) * totalLen;
        float px = 0.f, py = 0.f, nx = 0.f, ny = 0.f;

        if (d < halfTop) {
            px = x0 + side * 0.5f + d; py = y0 + pad; nx = 0.f; ny = 1.f;
        } else if ((d -= halfTop) < qArc) {
            float a = -kPi * 0.5f + (d / r);
            px = cxR + std::cos(a) * r; py = cyT + std::sin(a) * r; nx = -std::cos(a); ny = -std::sin(a);
        } else if ((d -= qArc) < straight) {
            px = x0 + side - pad; py = cyT + d; nx = -1.f; ny = 0.f;
        } else if ((d -= straight) < qArc) {
            float a = d / r;
            px = cxR + std::cos(a) * r; py = cyB + std::sin(a) * r; nx = -std::cos(a); ny = -std::sin(a);
        } else if ((d -= qArc) < straight) {
            px = cxR - d; py = y0 + side - pad; nx = 0.f; ny = -1.f;
        } else if ((d -= straight) < qArc) {
            float a = kPi * 0.5f + (d / r);
            px = cxL + std::cos(a) * r; py = cyB + std::sin(a) * r; nx = -std::cos(a); ny = -std::sin(a);
        } else if ((d -= qArc) < straight) {
            px = x0 + pad; py = cyB - d; nx = 1.f; ny = 0.f;
        } else if ((d -= straight) < qArc) {
            float a = kPi + (d / r);
            px = cxL + std::cos(a) * r; py = cyT + std::sin(a) * r; nx = -std::cos(a); ny = -std::sin(a);
        } else {
            d -= qArc;
            px = cxL + d; py = y0 + pad; nx = 0.f; ny = 1.f;
        }

        const bool cardinal = (i % 15 == 0);
        const bool major = (i % 5 == 0);
        const float tickLen = (cardinal ? 8.5f : (major ? 6.5f : 5.0f)) * scale;
        const float strokeW = (cardinal ? 2.1f : (major ? 1.5f : 1.2f)) * scale;
        const bool isActive = (i < activeCount);
        brush->SetColor(D2D1::ColorF(isActive ? activeRgb : minorRgb, isActive ? 1.f : (cardinal ? std::min(1.f, minorAlpha * 1.9f) : minorAlpha)));
        rt->DrawLine(D2D1::Point2F(px, py), D2D1::Point2F(px + nx * tickLen, py + ny * tickLen), brush, strokeW, cap.Get());
    }
}

// Pattern 3: Circular Progress Ring with Optional Top Notch (Archetype D)
void drawProgressRing(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                      float cx, float cy, float r, float thickness, float fraction,
                      uint32_t trackRgb, float trackAlpha, uint32_t fillRgb, float topNotchDeg = 0.f) {
    auto cap = roundStroke(d2d);
    const float usableRad = (360.f - topNotchDeg) * kPi / 180.f;
    const float startRad = -kPi * 0.5f + (topNotchDeg * 0.5f) * kPi / 180.f;

    auto strokeArc = [&](float sweep, uint32_t rgb, float alpha) {
        if (sweep <= 0.01f) return;
        if (sweep >= 2.f * kPi - 0.01f) {
            brush->SetColor(D2D1::ColorF(rgb, alpha));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush, thickness, cap.Get());
            return;
        }
        const float endRad = startRad + sweep;
        ComPtr<ID2D1PathGeometry> geo;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(d2d->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) return;
        sink->BeginFigure(D2D1::Point2F(cx + std::cos(startRad) * r, cy + std::sin(startRad) * r), D2D1_FIGURE_BEGIN_HOLLOW);
        D2D1_ARC_SEGMENT arc{};
        arc.point = D2D1::Point2F(cx + std::cos(endRad) * r, cy + std::sin(endRad) * r);
        arc.size = D2D1::SizeF(r, r);
        arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
        arc.arcSize = sweep > kPi ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
        sink->AddArc(arc);
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (SUCCEEDED(sink->Close())) {
            brush->SetColor(D2D1::ColorF(rgb, alpha));
            rt->DrawGeometry(geo.Get(), brush, thickness, cap.Get());
        }
    };

    strokeArc(usableRad, trackRgb, trackAlpha);
    strokeArc(usableRad * std::clamp(fraction, 0.f, 1.f), fillRgb, 1.f);
}

// Pattern 5: Inline Area Sparkline (Micro-Viz, 零坐标轴零网格)
void drawSparkline(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                   float x, float y, float w, float h, const std::vector<float>& vals, uint32_t rgb) {
    if (vals.size() < 2) return;
    ComPtr<ID2D1PathGeometry> lineGeo, areaGeo;
    ComPtr<ID2D1GeometrySink> lineSink, areaSink;
    if (FAILED(d2d->CreatePathGeometry(&lineGeo)) || FAILED(lineGeo->Open(&lineSink))) return;
    if (FAILED(d2d->CreatePathGeometry(&areaGeo)) || FAILED(areaGeo->Open(&areaSink))) return;

    auto pt = [&](size_t i) {
        float fx = x + w * (static_cast<float>(i) / static_cast<float>(vals.size() - 1));
        float fy = y + h - std::clamp(vals[i], 0.05f, 0.95f) * (h - 4.f) - 2.f;
        return D2D1::Point2F(fx, fy);
    };
    auto p0 = pt(0);
    lineSink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    areaSink->BeginFigure(D2D1::Point2F(x, y + h), D2D1_FIGURE_BEGIN_FILLED);
    areaSink->AddLine(p0);
    for (size_t i = 1; i < vals.size(); ++i) {
        auto p = pt(i);
        lineSink->AddLine(p);
        areaSink->AddLine(p);
    }
    areaSink->AddLine(D2D1::Point2F(x + w, y + h));
    lineSink->EndFigure(D2D1_FIGURE_END_OPEN);
    areaSink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(areaSink->Close())) {
        brush->SetColor(D2D1::ColorF(rgb, 0.18f));
        rt->FillGeometry(areaGeo.Get(), brush);
    }
    if (SUCCEEDED(lineSink->Close())) {
        auto cap = roundStroke(d2d);
        brush->SetColor(D2D1::ColorF(rgb, 1.f));
        rt->DrawGeometry(lineGeo.Get(), brush, 1.6f, cap.Get());
    }
}

// 4px 比例范围胶囊条 (Rule 6)
void drawRangeBar(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                  float x, float y, float w, float h, float startFrac, float endFrac,
                  const AppleTokens& tk, uint32_t fillRgb) {
    const float r = h * 0.5f;
    brush->SetColor(D2D1::ColorF(tk.trackBg, tk.trackBgAlpha));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush);
    float s = std::clamp(startFrac, 0.f, 1.f);
    float e = std::clamp(endFrac, s, 1.f);
    float fillW = std::max(h, w * (e - s));
    float fx = std::min(x + w - fillW, x + w * s);
    brush->SetColor(D2D1::ColorF(fillRgb, 1.f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(fx, y, fx + fillW, y + h), r, r), brush);
}

void drawDivider(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x0, float x1, float y, const AppleTokens& tk) {
    brush->SetColor(D2D1::ColorF(tk.divider, tk.dividerAlpha));
    rt->DrawLine(D2D1::Point2F(x0, y), D2D1::Point2F(x1, y), brush, 1.f);
}

// 简洁的 16px 单色几何图标绘制器，避免 Emoji 破坏苹果极简视觉一致性
void drawGlyph(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
               std::wstring_view name, float cx, float cy, float size, uint32_t rgb, float alpha = 1.f) {
    brush->SetColor(D2D1::ColorF(rgb, alpha));
    auto cap = roundStroke(d2d);
    const float r = size * 0.5f;
    if (name == L"cpu") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.65f, cy - r * 0.65f, cx + r * 0.65f, cy + r * 0.65f), 2.5f, 2.5f), brush, 1.5f);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.28f, cy - r * 0.28f, cx + r * 0.28f, cy + r * 0.28f), 1.f, 1.f), brush);
    } else if (name == L"ram") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.85f, cy - r * 0.45f, cx + r * 0.85f, cy + r * 0.45f), 2.f, 2.f), brush, 1.5f);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.35f, cy - r * 0.15f), D2D1::Point2F(cx - r * 0.35f, cy + r * 0.15f), brush, 1.5f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.35f, cy - r * 0.15f), D2D1::Point2F(cx + r * 0.35f, cy + r * 0.15f), brush, 1.5f, cap.Get());
    } else if (name == L"gpu") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.85f, cy - r * 0.55f, cx + r * 0.85f, cy + r * 0.55f), 2.5f, 2.5f), brush, 1.5f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.3f, cy), r * 0.24f, r * 0.24f), brush, 1.3f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.3f, cy), r * 0.24f, r * 0.24f), brush, 1.3f);
    } else if (name == L"disk") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.80f, cy - r * 0.50f, cx + r * 0.80f, cy + r * 0.50f), 3.f, 3.f), brush, 1.5f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.40f, cy), 1.6f, 1.6f), brush);
    } else if (name == L"bolt") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx + r * 0.12f, cy - r * 0.85f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(D2D1::Point2F(cx - r * 0.55f, cy + r * 0.08f));
            s->AddLine(D2D1::Point2F(cx - r * 0.02f, cy + r * 0.08f));
            s->AddLine(D2D1::Point2F(cx - r * 0.16f, cy + r * 0.85f));
            s->AddLine(D2D1::Point2F(cx + r * 0.55f, cy - r * 0.08f));
            s->AddLine(D2D1::Point2F(cx + r * 0.02f, cy - r * 0.08f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"drop") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx, cy - r * 0.85f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx + r * 0.72f, cy + r * 0.05f),
                D2D1::Point2F(cx + r * 0.65f, cy + r * 0.85f), D2D1::Point2F(cx, cy + r * 0.85f)));
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx - r * 0.65f, cy + r * 0.85f),
                D2D1::Point2F(cx - r * 0.72f, cy + r * 0.05f), D2D1::Point2F(cx, cy - r * 0.85f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"note") {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.25f, cy + r * 0.42f), r * 0.30f, r * 0.22f), brush);
        rt->DrawLine(D2D1::Point2F(cx + r * 0.02f, cy + r * 0.40f), D2D1::Point2F(cx + r * 0.02f, cy - r * 0.65f), brush, 1.8f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.02f, cy - r * 0.65f), D2D1::Point2F(cx + r * 0.55f, cy - r * 0.42f), brush, 2.2f, cap.Get());
    } else if (name == L"play") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx - r * 0.38f, cy - r * 0.58f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(D2D1::Point2F(cx + r * 0.58f, cy));
            s->AddLine(D2D1::Point2F(cx - r * 0.38f, cy + r * 0.58f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"pause") {
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.45f, cy - r * 0.55f, cx - r * 0.14f, cy + r * 0.55f), 1.5f, 1.5f), brush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + r * 0.14f, cy - r * 0.55f, cx + r * 0.45f, cy + r * 0.55f), 1.5f, 1.5f), brush);
    } else if (name == L"folder") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.8f, cy - r * 0.5f, cx + r * 0.8f, cy + r * 0.6f), 2.5f, 2.5f), brush, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.75f, cy - r * 0.5f), D2D1::Point2F(cx - r * 0.15f, cy - r * 0.5f), brush, 2.2f, cap.Get());
    } else if (name == L"speaker") {
        // 极简矢量扬声器图标
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx - r * 0.75f, cy - r * 0.28f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(D2D1::Point2F(cx - r * 0.35f, cy - r * 0.28f));
            s->AddLine(D2D1::Point2F(cx + r * 0.12f, cy - r * 0.68f));
            s->AddLine(D2D1::Point2F(cx + r * 0.12f, cy + r * 0.68f));
            s->AddLine(D2D1::Point2F(cx - r * 0.35f, cy + r * 0.28f));
            s->AddLine(D2D1::Point2F(cx - r * 0.75f, cy + r * 0.28f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
        rt->DrawLine(D2D1::Point2F(cx + r * 0.42f, cy - r * 0.30f), D2D1::Point2F(cx + r * 0.42f, cy + r * 0.30f), brush, 1.6f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.72f, cy - r * 0.52f), D2D1::Point2F(cx + r * 0.72f, cy + r * 0.52f), brush, 1.6f, cap.Get());
    } else if (name == L"sun") {
        // 极简矢量亮度太阳图标
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.36f, r * 0.36f), brush);
        for (int i = 0; i < 8; ++i) {
            float a = static_cast<float>(i) * kPi * 0.25f;
            rt->DrawLine(D2D1::Point2F(cx + std::cos(a) * r * 0.56f, cy + std::sin(a) * r * 0.56f),
                         D2D1::Point2F(cx + std::cos(a) * r * 0.84f, cy + std::sin(a) * r * 0.84f), brush, 1.5f, cap.Get());
        }
    } else if (name == L"lock") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.55f, cy - r * 0.08f, cx + r * 0.55f, cy + r * 0.72f), 2.5f, 2.5f), brush, 1.6f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - r * 0.36f), r * 0.34f, r * 0.34f), brush, 1.6f);
    } else {
        // 默认耳机/设备圆点
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.62f, r * 0.62f), brush, 1.6f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.22f, r * 0.22f), brush);
    }
}

struct TextKit {
    IDWriteFactory* dw = nullptr;
    ComPtr<IDWriteFontCollection1> customFonts;
    bool hasNotoSC = false;
    bool hasGoogleSans = false;

    explicit TextKit(IDWriteFactory* factory) : dw(factory) {
        customFonts=loadBundledFonts(factory,hasNotoSC,hasGoogleSans);
    }

    static ComPtr<IDWriteFontCollection1> loadBundledFonts(IDWriteFactory* dw, bool& outNoto, bool& outGoogle) {
        outNoto = false;
        outGoogle = false;
        ComPtr<IDWriteFactory3> dw3;
        if (!dw || FAILED(dw->QueryInterface(IID_PPV_ARGS(&dw3)))) return nullptr;

        HMODULE selfMod = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&loadBundledFonts), &selfMod);
        wchar_t dllPath[MAX_PATH * 2]{};
        if (!selfMod || GetModuleFileNameW(selfMod, dllPath, ARRAYSIZE(dllPath)) == 0) return nullptr;
        auto fontDir = std::filesystem::path(dllPath).parent_path() / L"Assets" / L"Fonts";
        if (!std::filesystem::is_directory(fontDir)) return nullptr;

        ComPtr<IDWriteFontSetBuilder> builder;
        if (FAILED(dw3->CreateFontSetBuilder(&builder))) return nullptr;

        static constexpr const wchar_t* kFiles[]{
            L"NotoSansSC.ttf",
            L"GoogleSansFlex-Regular.ttf",
            L"GoogleSansFlex-Medium.ttf",
            L"GoogleSansFlex-SemiBold.ttf",
            L"GoogleSansFlex-Bold.ttf",
        };
        int added = 0;
        for (const wchar_t* name : kFiles) {
            auto p = fontDir / name;
            if (!std::filesystem::is_regular_file(p)) continue;
            ComPtr<IDWriteFontFile> file;
            if (FAILED(dw3->CreateFontFileReference(p.c_str(), nullptr, &file))) continue;
            // AddFontFile registers all named instances of a variable family.
            // Adding only face index zero selects the hairline master of Noto Sans SC.
            ComPtr<IDWriteFontSetBuilder1> variableBuilder;
            if (FAILED(builder.As(&variableBuilder)) || FAILED(variableBuilder->AddFontFile(file.Get()))) continue;
            ++added;
            if (wcscmp(name,L"NotoSansSC.ttf")==0) outNoto=true;
            else outGoogle=true;
        }
        if (added == 0) return nullptr;
        ComPtr<IDWriteFontSet> fontSet;
        ComPtr<IDWriteFontCollection1> col;
        if (FAILED(builder->CreateFontSet(&fontSet)) || FAILED(dw3->CreateFontCollectionFromFontSet(fontSet.Get(), &col))) {
            return nullptr;
        }
        return col;
    }

    ComPtr<IDWriteTextFormat> make(float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                                   DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                                   bool wrap = false, bool numericHero = false) const {
        ComPtr<IDWriteTextFormat> fmt;
        const auto adjusted = std::min(weight,DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (customFonts && numericHero && hasGoogleSans) {
            dw->CreateTextFormat(L"Google Sans Flex",customFonts.Get(),adjusted,DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL,size,L"en-US",&fmt);
        } else if (customFonts && hasNotoSC) {
            ComPtr<IDWriteFactory6> factory;
            ComPtr<IDWriteTextFormat3> variable;
            DWRITE_FONT_AXIS_VALUE axis{DWRITE_FONT_AXIS_TAG_WEIGHT,weight>=500 ? 560.f : 420.f};
            if (SUCCEEDED(dw->QueryInterface(IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(factory->CreateTextFormat(L"Noto Sans SC",customFonts.Get(),&axis,1,size,L"zh-CN",&variable))) {
                fmt=variable;
            }
        }
        if (!fmt) {
            dw->CreateTextFormat(numericHero ? L"Segoe UI" : L"Microsoft YaHei UI",nullptr,adjusted,
                                 DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,L"zh-CN",&fmt);
        }
        if (fmt) {
            fmt->SetTextAlignment(align);
            fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
            if (!wrap) {
                fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
            {
                ComPtr<IDWriteInlineObject> ellipsis;
                if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsis))) {
                    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                    fmt->SetTrimming(&trim, ellipsis.Get());
                }
            }
        }
        return fmt;
    }
};

void drawText(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, IDWriteTextFormat* fmt,
              std::wstring_view text, D2D1_RECT_F rc, uint32_t rgb, float alpha = 1.f) {
    if (!fmt || text.empty() || rc.right<=rc.left) return;
    // Single-line boxes specify the visual center. Leave room for the complete
    // ascent and descent of CJK fonts, even at fractional desktop scale.
    if (fmt->GetWordWrapping()==DWRITE_WORD_WRAPPING_NO_WRAP) {
        const float center=(rc.top+rc.bottom)*0.5f;
        const float half=std::max((rc.bottom-rc.top)*0.5f,fmt->GetFontSize());
        rc.top=center-half;
        rc.bottom=center+half;
    }
    brush->SetColor(D2D1::ColorF(rgb, alpha));
    rt->DrawText(text.data(), static_cast<UINT32>(text.size()), fmt, rc, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
}

int daysInMonth(int year, int month) {
    static constexpr int kDays[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int d = kDays[std::clamp(month - 1, 0, 11)];
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) d = 29;
    return d;
}

int firstWeekdayOfMonth(int year, int month) {
    SYSTEMTIME st{};
    st.wYear = static_cast<WORD>(year);
    st.wMonth = static_cast<WORD>(month);
    st.wDay = 1;
    FILETIME ft{};
    SystemTimeToFileTime(&st, &ft);
    FileTimeToSystemTime(&ft, &st);
    return static_cast<int>(st.wDayOfWeek);
}

std::wstring formatTimeHM(const SYSTEMTIME& st) {
    wchar_t buf[16]{};
    swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
    return buf;
}

std::wstring weekdayCn(WORD dow) {
    static constexpr const wchar_t* kNames[]{L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"};
    return kNames[dow % 7];
}

double reading(const Object& obj, View key, double fallback = -1) {
    return obj ? obj.GetNamedNumber(key,fallback) : fallback;
}

Text localDate(const SYSTEMTIME& now) {
    return std::format(L"{:04}-{:02}-{:02}",now.wYear,now.wMonth,now.wDay);
}

Text nextTask(const WidgetRenderData& d) {
    Text first;
    if (auto todos = namedArr(d.snapshot,L"todos")) {
        for (auto entry : todos) {
            if (entry.ValueType()!=JsonValueType::Object) continue;
            auto task = entry.GetObject();
            if (task.GetNamedBoolean(L"completed",false)) continue;
            if (!task.GetNamedBoolean(L"daily",false) && field(task,L"date")!=localDate(d.now)) continue;
            auto label = field(task,L"time") + L"  " + field(task,L"title");
            if (first.empty() || label < first) first = label;
        }
    }
    return first.empty() ? L"今日暂无待办" : first;
}

Object activeTimer(const Object& snapshot) {
    Object selected{nullptr};
    if (auto timers = namedArr(snapshot,L"timers")) {
        for (auto entry : timers) {
            if (entry.ValueType()!=JsonValueType::Object) continue;
            auto timer = entry.GetObject();
            if (field(timer,L"mode")!=L"pomodoro" || timer.GetNamedBoolean(L"finished",false)) continue;
            selected = timer;
            if (timer.GetNamedBoolean(L"running",false)) break;
        }
    }
    return selected;
}

Text cityClock(View city) {
    static const std::map<Text,Text> zones{{L"北京",L"China Standard Time"},{L"东京",L"Tokyo Standard Time"},
        {L"伦敦",L"GMT Standard Time"},{L"纽约",L"Eastern Standard Time"},{L"悉尼",L"AUS Eastern Standard Time"}};
    SYSTEMTIME utc{}, local{};
    GetSystemTime(&utc);
    if (city==L"UTC") return formatTimeHM(utc);
    auto it = zones.find(Text(city));
    if (it == zones.end()) return L"城市未支持";
    static const auto installed = [] {
        std::map<Text,DYNAMIC_TIME_ZONE_INFORMATION> result;
        DYNAMIC_TIME_ZONE_INFORMATION zone{};
        for (DWORD i=0; EnumDynamicTimeZoneInformation(i,&zone)==ERROR_SUCCESS; ++i) result[zone.TimeZoneKeyName]=zone;
        return result;
    }();
    auto found = installed.find(it->second);
    if (found==installed.end()) return L"—";
    auto zone = found->second;
    return SystemTimeToTzSpecificLocalTimeEx(&zone,&utc,&local) ? formatTimeHM(local) : L"—";
}

Text timeLeft(const Text& date, const SYSTEMTIME& now, bool timed) {
    SYSTEMTIME end{}, start=now;
    int n=swscanf_s(date.c_str(),L"%hu-%hu-%hu %hu:%hu",&end.wYear,&end.wMonth,&end.wDay,&end.wHour,&end.wMinute);
    if (n!=(timed ? 5 : 3)) return L"请设置日期";
    if (!timed) start.wHour=start.wMinute=0;
    start.wSecond=start.wMilliseconds=0;
    FILETIME a{},b{};
    if (!SystemTimeToFileTime(&start,&a) || !SystemTimeToFileTime(&end,&b)) return L"日期无效";
    auto ticks=[](FILETIME f){return (static_cast<int64_t>(f.dwHighDateTime)<<32)+f.dwLowDateTime;};
    auto minutes=(ticks(b)-ticks(a))/600000000;
    if (!timed) return minutes==0 ? L"今天" : std::format(L"{}{} 天",minutes<0 ? L"已过 " : L"",std::abs(minutes)/1440);
    if (minutes<0) return L"已结束";
    return std::format(L"{} 天 {:02}:{:02}",minutes/1440,minutes/60%24,minutes%60);
}

thread_local Text noiseOwner;
thread_local std::array<std::vector<float>,3> history;

bool paintPhoto(ID2D1RenderTarget* rt,const Text& folder,float w,float h) {
    if (folder.empty()) return false;
    std::error_code ec;
    std::vector<Path> files;
    for (std::filesystem::directory_iterator it(Path(folder),ec),end; !ec && it!=end && files.size()<512; it.increment(ec)) {
        auto ext=it->path().extension().wstring();
        std::ranges::transform(ext,ext.begin(),[](wchar_t ch){return std::towlower(ch);});
        if (ext==L".jpg" || ext==L".jpeg" || ext==L".png" || ext==L".bmp") files.push_back(it->path());
    }
    if (files.empty()) return false;
    auto& file=files[GetTickCount64()/60000%files.size()];
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    ComPtr<ID2D1Bitmap> image;
    UINT width=0,height=0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(file.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder)) ||
        FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&width,&height)) || !width || !height) return false;
    float scale=std::max(w/width,h/height);
    float dw=width*scale, dh=height*scale;
    if (std::max(dw,dh)>4096 || FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(),UINT(dw*2),UINT(dh*2),WICBitmapInterpolationModeLinear)) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)) ||
        FAILED(rt->CreateBitmapFromWicBitmap(converter.Get(),&image))) return false;
    rt->DrawBitmap(image.Get(),D2D1::RectF((w-dw)/2,(h-dh)/2,(w+dw)/2,(h+dh)/2));
    return true;
}

Object desktopPlugin(const Object& snapshot, View id) {
    if (auto list = namedArr(snapshot,L"plugins")) for (auto entry : list) {
        auto plugin = entry.GetObject();
        if (field(plugin,L"id") == id && plugin.GetNamedBoolean(L"enabled",false) && field(plugin,L"error").empty()) return plugin;
    }
    return nullptr;
}

std::vector<ExtensionButton> desktopPluginButtons(const Object& plugin) {
    std::vector<ExtensionButton> result;
    if (auto blocks = namedArr(namedObj(plugin,L"views"),L"desktop")) for (auto entry : blocks) {
        auto block = entry.GetObject();
        if (field(block,L"kind") == L"button")
            result.push_back({field(block,L"id"),field(block,L"label"),block.GetNamedBoolean(L"enabled",false)});
    }
    return result;
}

void paintWidgetContent(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                        const TextKit& tk, float w, float h, const WidgetRenderData& d, const AppleTokens& c) {
    const bool isWide = (w >= 260.f);
    const bool isTall = (h >= 260.f);
    const bool isSmall = (!isWide && !isTall);
    const float pad = 18.f;
    const auto& k = d.kind;

    // 常用排版字号（Rule 3: Hero + Whisper，数字 Hero 用 Google Sans Flex，中文用 Noto Sans SC）
    auto fHeroImpact = tk.make(isSmall ? 44.f : 46.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fHeroAiry = tk.make(40.f, DWRITE_FONT_WEIGHT_LIGHT, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fTitle = tk.make(15.f, DWRITE_FONT_WEIGHT_MEDIUM);
    auto fSub = tk.make(12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    auto fWhisper = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL);
    auto fWhisperR = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    auto fNumBold = tk.make(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
    auto fNumR = tk.make(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
    auto fCenterBig = tk.make(38.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
    auto fCenterWhisp = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);

    const auto sys = namedObj(d.snapshot,L"systemMetrics");
    auto title = [&](View fallback) {
        auto text = safeField(d.config,L"title");
        return text.empty() ? Text(fallback) : text;
    };
    auto summary = [&](View label, View value, View detail, double progress = -1) {
        bool numeric = value.find_first_not_of(L"0123456789.°C%:/ GiBMKsmhl") == View::npos;
        auto hero = tk.make(value.size()>12 ? 15.f : (isSmall ? (value.size()>6 ? 17.f : 24.f) : (value.size()>8 ? 26.f : 36.f)),DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_TEXT_ALIGNMENT_LEADING,false,numeric);
        drawText(rt,brush,fTitle.Get(),title(label),D2D1::RectF(pad,18,w-pad,40),c.textPrimary);
        drawText(rt,brush,hero.Get(),value,D2D1::RectF(pad,45,w-pad,102),c.textPrimary);
        if (progress>=0) drawRangeBar(rt,brush,pad,106,w-pad*2,5,0,static_cast<float>(std::min(1.,progress)),c,c.blue);
        else drawDivider(rt,brush,pad,w-pad,106,c);
        drawText(rt,brush,fSub.Get(),detail,D2D1::RectF(pad,117,w-pad,144),c.textSecondary,c.textSecondaryAlpha);
    };
    auto percent = [&](const wchar_t* fieldName) {
        auto n = reading(sys,fieldName);
        return n<0 ? Text(L"—") : std::format(L"{:.0f}%",n);
    };
    if (k == L"plugin") {
        auto id = safeField(d.config,L"pluginId");
        auto plugin = desktopPlugin(d.snapshot,id);
        auto blocks = namedArr(namedObj(plugin,L"views"),L"desktop");
        drawText(rt,brush,fTitle.Get(),safeField(plugin,L"name",L"插件"),D2D1::RectF(pad,12,w-pad,36),c.textPrimary);
        if (!blocks || !blocks.Size()) {
            drawText(rt,brush,fSub.Get(),L"插件不可用",D2D1::RectF(pad,39,w-pad,h-8),c.textSecondary);
            return;
        }
        float y = 40.f;
        const auto buttons = desktopPluginButtons(plugin);
        const float bodyBottom = buttons.empty() ? h-9.f : h-49.f;
        const float step = std::min(28.f,(bodyBottom-y)/std::max(1.f,static_cast<float>(blocks.Size()-buttons.size())));
        const auto font = tk.make(std::clamp(step-2.f,7.f,13.f));
        for (auto entry : blocks) {
            if (step < 8.f) break;
            auto block = entry.GetObject();
            auto kind = field(block,L"kind");
            if (kind == L"button") continue;
            auto label = field(block,L"label"), value = field(block,L"text");
            if (kind == L"divider") drawDivider(rt,brush,pad,w-pad,y+step/2.f,c);
            else {
                if (!label.empty()) value = value.empty() ? label : label+L"  "+value;
                drawText(rt,brush,font.Get(),value,D2D1::RectF(pad,y,w-pad,y+step),c.textPrimary);
                if (kind == L"progress") drawRangeBar(rt,brush,pad,y+step-2.f,w-pad*2.f,2.f,0,
                    static_cast<float>(block.GetNamedNumber(L"value",0)),c,c.blue);
            }
            y += step;
        }
        for (unsigned index = 0; index < buttons.size(); ++index) {
            const auto& button = buttons[index];
            auto box = extensionButtonBox(w,h,index,static_cast<unsigned>(buttons.size()));
            if (box.width <= 0.f) continue;
            auto rect = D2D1::RectF(box.left,box.top,box.left+box.width,box.top+box.height);
            brush->SetColor(D2D1::ColorF(c.blue,button.enabled ? 0.23f : 0.09f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rect,8.f,8.f),brush);
            auto centered = tk.make(12.f,DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_TEXT_ALIGNMENT_CENTER);
            rect.top += 7.f;
            drawText(rt,brush,centered.Get(),button.label,rect,button.enabled ? c.textPrimary : c.textSecondary);
        }
        return;
    }
    if (k == L"clock") {
        wchar_t dateBuf[48]{};
        swprintf_s(dateBuf, L"%u月%u日 %ls", d.now.wMonth, d.now.wDay, weekdayCn(d.now.wDayOfWeek).c_str());
        if (isSmall) {
            drawSquircleTicks(d2d, rt, brush, 0.f, 0.f, w, static_cast<int>(d.now.wSecond), 60,
                              c.red, c.textSecondary, c.textSecondaryAlpha * 0.45f);
            drawText(rt, brush, fCenterWhisp.Get(), weekdayCn(d.now.wDayOfWeek),
                     D2D1::RectF(24.f, 40.f, w - 24.f, 56.f), c.red);
            drawText(rt, brush, fCenterBig.Get(), formatTimeHM(d.now),
                     D2D1::RectF(14.f, 54.f, w - 14.f, 108.f), c.textPrimary);
            drawText(rt, brush, fCenterWhisp.Get(), dateBuf,
                     D2D1::RectF(24.f, 112.f, w - 24.f, 130.f), c.textSecondary, c.textSecondaryAlpha);
        } else {
            // 4x2 / 4x4：左侧 164×164 60 刻度方圆盘 + 右侧大号数字与城市时区
            drawSquircleTicks(d2d, rt, brush, 0.f, 0.f, 164.f, static_cast<int>(d.now.wSecond), 60,
                              c.red, c.textSecondary, c.textSecondaryAlpha * 0.45f);
            wchar_t secBuf[16]{};
            swprintf_s(secBuf, L":%02u", d.now.wSecond);
            drawText(rt, brush, fCenterBig.Get(), formatTimeHM(d.now), D2D1::RectF(14.f, 54.f, 150.f, 108.f), c.textPrimary);
            drawText(rt, brush, fCenterWhisp.Get(), secBuf, D2D1::RectF(14.f, 108.f, 150.f, 126.f), c.red);

            drawDivider(rt, brush, 168.f, 168.f, 22.f, c); // 保持简洁留白，右侧直接排信息
            drawText(rt, brush, fWhisper.Get(), L"LOCAL TIME", D2D1::RectF(178.f, 26.f, w - pad, 42.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fTitle.Get(), dateBuf, D2D1::RectF(178.f, 48.f, w - pad, 70.f), c.textPrimary);
            drawDivider(rt, brush, 178.f, w - pad, 82.f, c);
            drawText(rt, brush, fWhisper.Get(), L"系统本地时间", D2D1::RectF(178.f, 94.f, w - pad, 112.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fWhisper.Get(), d.now.wHour < 12 ? L"上午 · 清醒专注" : L"下午 · 保持节奏",
                     D2D1::RectF(178.f, 118.f, w - pad, 138.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }

    // 2. analogClock —— Archetype B: 60 刻度方圆轮廓 + 极简黑白指针 + 系统红秒针
    if (k == L"analogClock") {
        const float side = isSmall ? w : 164.f;
        drawSquircleTicks(d2d, rt, brush, 0.f, 0.f, side, 0, 60, c.textPrimary, c.textSecondary, c.textSecondaryAlpha * 0.55f);
        const float cx = side * 0.5f, cy = side * 0.5f, r = side * 0.34f;
        const float hAng = ((d.now.wHour % 12) + d.now.wMinute / 60.f) * kPi / 6.f;
        const float mAng = (d.now.wMinute + d.now.wSecond / 60.f) * kPi / 30.f;
        const float sAng = d.now.wSecond * kPi / 30.f;
        auto cap = roundStroke(d2d);
        brush->SetColor(D2D1::ColorF(c.textPrimary, 1.f));
        rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + std::sin(hAng) * r * 0.56f, cy - std::cos(hAng) * r * 0.56f), brush, 3.6f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + std::sin(mAng) * r * 0.88f, cy - std::cos(mAng) * r * 0.88f), brush, 2.4f, cap.Get());
        brush->SetColor(D2D1::ColorF(c.red, 1.f));
        rt->DrawLine(D2D1::Point2F(cx - std::sin(sAng) * r * 0.22f, cy + std::cos(sAng) * r * 0.22f),
                     D2D1::Point2F(cx + std::sin(sAng) * r * 0.96f, cy - std::cos(sAng) * r * 0.96f), brush, 1.4f, cap.Get());
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.2f, 3.2f), brush);
        if (isWide) {
            drawText(rt, brush, fWhisper.Get(), L"ANALOG", D2D1::RectF(178.f, 28.f, w - pad, 44.f), c.red);
            drawText(rt, brush, fHeroImpact.Get(), formatTimeHM(d.now), D2D1::RectF(176.f, 44.f, w - pad, 108.f), c.textPrimary);
            wchar_t dt[32]{};
            swprintf_s(dt, L"%u月%u日 %ls", d.now.wMonth, d.now.wDay, weekdayCn(d.now.wDayOfWeek).c_str());
            drawText(rt, brush, fSub.Get(), dt, D2D1::RectF(178.f, 114.f, w - pad, 136.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }

    // 3. calendar —— Archetype A (2x2 Corner-Anchored Hero) / Archetype C (4x2 Split Hero + 无框月历 + 17px 红圆点)
    if (k == L"calendar") {
        wchar_t head[32]{}, dayStr[8]{};
        swprintf_s(head, L"%ls · %u月", weekdayCn(d.now.wDayOfWeek).c_str(), d.now.wMonth);
        swprintf_s(dayStr, L"%u", d.now.wDay);
        drawText(rt, brush, fTitle.Get(), head, D2D1::RectF(pad, 18.f, 150.f, 38.f), c.red);
        auto fDay = tk.make(isSmall ? 64.f : 68.f, DWRITE_FONT_WEIGHT_EXTRA_BOLD);
        drawText(rt, brush, fDay.Get(), dayStr, D2D1::RectF(pad - 2.f, 44.f, 150.f, 122.f), c.textPrimary);
        wchar_t yr[32]{};
        swprintf_s(yr, L"%u年 · 今日日程", d.now.wYear);
        drawText(rt, brush, fWhisper.Get(), yr, D2D1::RectF(pad, h - 32.f, 150.f, h - 14.f), c.textSecondary, c.textSecondaryAlpha);

        if (isWide) {
            const float gx = 158.f, gw = w - gx - pad;
            const float cw = gw / 7.f;
            static constexpr const wchar_t* kWk[]{L"日", L"一", L"二", L"三", L"四", L"五", L"六"};
            auto fCell = tk.make(10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
            for (int i = 0; i < 7; ++i) {
                drawText(rt, brush, fCell.Get(), kWk[i], D2D1::RectF(gx + i * cw, 18.f, gx + (i + 1) * cw, 34.f),
                         (i == 0 || i == 6) ? c.red : c.textSecondary, (i == 0 || i == 6) ? 0.9f : c.textSecondaryAlpha);
            }
            drawDivider(rt, brush, gx, w - pad, 36.f, c);
            int first = firstWeekdayOfMonth(d.now.wYear, d.now.wMonth);
            int total = daysInMonth(d.now.wYear, d.now.wMonth);
            const float rowH = isTall ? 34.f : 19.5f;
            for (int day = 1; day <= total; ++day) {
                int idx = first + day - 1;
                int row = idx / 7, col = idx % 7;
                if (!isTall && row >= 6) break;
                float cx = gx + col * cw + cw * 0.5f;
                float cy = 40.f + row * rowH + rowH * 0.5f;
                if (day == d.now.wDay) {
                    // Rule 6: 17px 实心 #FF3B30 圆点高亮今日
                    brush->SetColor(D2D1::ColorF(c.red, 1.f));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 8.5f, 8.5f), brush);
                }
                wchar_t ds[8]{};
                swprintf_s(ds, L"%d", day);
                drawText(rt, brush, fCell.Get(), ds, D2D1::RectF(cx - 10.f, cy - 7.f, cx + 10.f, cy + 7.f),
                         day == d.now.wDay ? 0xffffffu : c.textPrimary, day == d.now.wDay ? 1.f : 0.88f);
            }
        }
        return;
    }

    // 4. weather —— Archetype C (Split Hero + 1px Divider + Dual-Clip Horizon Wave)
    if (k == L"weather" || k == L"daylight") {
        auto data = d.widgetData;
        auto city = safeField(d.config,L"city");
        if (city.empty()) city = safeField(namedObj(d.snapshot,L"settings"),L"WeatherCity");
        auto global = namedObj(d.snapshot,L"weather");
        if (!data && (city.empty() || safeField(global,L"city")==city)) data = global;
        city = safeField(data,L"city",city);
        if (!data || !data.HasKey(L"temperature")) {
            summary(city.empty() ? L"天气" : city,L"—",city.empty() ? L"右键设置城市" : safeField(data,L"error",L"正在获取天气"));
            return;
        }
        auto rise=field(data,L"sunrise",L"—"), set=field(data,L"sunset",L"—");
        Text stale = data.GetNamedBoolean(L"stale",false) ? L" · 缓存" : L"";
        if (k==L"daylight") {
            summary(city+stale,L"日出 "+rise,L"日落 "+set);
            return;
        }
        static const std::map<int,Text> conditions{{0,L"晴"},{3,L"多云"},{45,L"雾"},{61,L"雨"},{71,L"雪"},{80,L"阵雨"},{95,L"雷雨"}};
        auto code = conditions.find(static_cast<int>(reading(data,L"code")));
        Text detail = code==conditions.end() ? L"" : code->second+L"  ";
        if (data.HasKey(L"high") && data.HasKey(L"low")) detail += std::format(L"{:.0f}° / {:.0f}°",reading(data,L"low"),reading(data,L"high"));
        summary(city+stale,std::format(L"{:.0f}°C",reading(data,L"temperature")),detail);
        if (isWide && !rise.empty() && rise!=L"—") {
            drawText(rt,brush,fWhisperR.Get(),L"日出  "+rise,D2D1::RectF(155,46,w-pad,70),c.textSecondary);
            drawText(rt,brush,fWhisperR.Get(),L"日落  "+set,D2D1::RectF(155,72,w-pad,96),c.textSecondary);
        }
        return;
    }
    if (k == L"music") {
        auto m = namedObj(d.snapshot,L"media");
        Text track = safeField(m,L"title",L"未在播放");
        Text artist = safeField(m,L"artist");
        bool playing = m && m.GetNamedBoolean(L"playing",false);
        double duration = reading(m,L"duration");
        double progress = duration>0 ? std::clamp(reading(m,L"position")/duration,0.,1.) : 0;
        if (isSmall) {
            // 2x2: 左上 56px 同心圆角封面 + 右上 32px 圆形音符徽标 + 左下曲名与进度条
            const float artR = innerRadius(pad);
            brush->SetColor(D2D1::ColorF(c.pillBg, c.pillBgAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, pad, pad + 56.f, pad + 56.f), std::min(16.f, artR), std::min(16.f, artR)), brush);
            drawGlyph(d2d, rt, brush, L"note", pad + 28.f, pad + 28.f, 22.f, c.textPrimary);

            brush->SetColor(D2D1::ColorF(playing ? c.red : c.pillBg, playing ? 1.f : c.pillBgAlpha));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(w - pad - 16.f, pad + 16.f), 16.f, 16.f), brush);
            drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", w - pad - 16.f, pad + 16.f, 12.f, playing ? 0xffffffu : c.textPrimary);

            drawText(rt, brush, fTitle.Get(), track, D2D1::RectF(pad, 88.f, w - pad, 108.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(), artist, D2D1::RectF(pad, 108.f, w - pad, 124.f), c.textSecondary, c.textSecondaryAlpha);
            drawRangeBar(rt, brush, pad, h - 24.f, w - pad * 2.f, 4.f, 0.f, static_cast<float>(progress), c, c.textPrimary);
        } else {
            const float artSize = 128.f;
            const float artR = innerRadius(pad); // 20px 同心圆角
            brush->SetColor(D2D1::ColorF(c.pillBg, c.pillBgAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, pad, pad + artSize, pad + artSize), artR, artR), brush);
            drawGlyph(d2d, rt, brush, L"note", pad + artSize * 0.5f, pad + artSize * 0.5f, 36.f, c.textPrimary, 0.85f);

            const float rx = pad + artSize + 16.f;
            const float rw = w - rx - pad;
            drawText(rt, brush, fTitle.Get(), track, D2D1::RectF(rx, 22.f, w - pad - 38.f, 44.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(), artist, D2D1::RectF(rx, 44.f, w - pad - 38.f, 62.f), c.textSecondary, c.textSecondaryAlpha);

            // 右上 32px 圆形操作徽标
            brush->SetColor(D2D1::ColorF(c.red, 1.f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(w - pad - 16.f, 36.f), 16.f, 16.f), brush);
            drawGlyph(d2d, rt, brush, L"note", w - pad - 16.f, 36.f, 14.f, 0xffffffu);

            // 中部极简播控
            const float midX = rx + rw * 0.5f, midY = 92.f;
            brush->SetColor(D2D1::ColorF(c.pillBg, c.pillBgAlpha));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(midX, midY), 19.f, 19.f), brush);
            drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", midX, midY, 14.f, c.textPrimary);
            drawText(rt, brush, fSub.Get(), L"‹‹", D2D1::RectF(midX - 56.f, midY - 10.f, midX - 28.f, midY + 10.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fSub.Get(), L"››", D2D1::RectF(midX + 34.f, midY - 10.f, midX + 62.f, midY + 10.f), c.textSecondary, c.textSecondaryAlpha);

            // 底部 4px 胶囊进度条
            drawRangeBar(rt, brush, rx, h - 32.f, rw, 4.f, 0.f, static_cast<float>(progress), c, c.textPrimary);
            drawText(rt, brush, fWhisper.Get(), playing ? L"正在播放" : (m ? L"已暂停" : L""), D2D1::RectF(rx, h - 24.f, rx + 80.f, h - 10.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fWhisperR.Get(), L"", D2D1::RectF(w - pad - 48.f, h - 24.f, w - pad, h - 10.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }

    // 6. system —— Archetype D: Equal-Slot Ring Array (CPU / RAM / GPU / DISK 4 环阵列)
    if (k == L"system") {
        struct Metric { const wchar_t* label; const wchar_t* glyph; float pct; uint32_t col; };
        auto ratio = [&](View key){return static_cast<float>(reading(sys,key)/100.);};
        float cpu=ratio(L"cpuPercent"), ram=ratio(L"memoryPercent"), gpu=ratio(L"gpuPercent"), disk=ratio(L"diskPercent");
        const Metric items[4]{
            {L"CPU", L"cpu", cpu, c.blue},
            {L"RAM", L"ram", ram, c.green},
            {L"GPU", L"gpu", gpu, kPurple},
            {L"DISK", L"disk", disk, kOrange},
        };
        if (isSmall) {
            for (int i = 0; i < 4; ++i) {
                float cx = (i % 2 == 0) ? 48.f : w - 48.f;
                float cy = (i < 2) ? 46.f : h - 46.f;
                drawProgressRing(d2d, rt, brush, cx, cy, 22.f, 4.2f, std::max(0.f,items[i].pct), c.trackBg, c.trackBgAlpha, items[i].col);
                drawGlyph(d2d, rt, brush, items[i].glyph, cx, cy, 13.f, c.textPrimary);
                wchar_t p[12]{};
                if (items[i].pct<0) wcscpy_s(p,L"—");
                else swprintf_s(p,L"%.0f%%",items[i].pct*100.);
                drawText(rt, brush, fCenterWhisp.Get(), p, D2D1::RectF(cx - 26.f, cy + 25.f, cx + 26.f, cy + 39.f), c.textSecondary, c.textSecondaryAlpha);
            }
        } else {
            drawText(rt, brush, fTitle.Get(), title(L"系统状态"), D2D1::RectF(pad, 15.f, w-115.f, 39.f), c.textPrimary);
            drawText(rt, brush, fWhisperR.Get(), L"实时遥测", D2D1::RectF(w - 110.f, 15.f, w - pad, 39.f), c.textSecondary, c.textSecondaryAlpha);
            const float slotW = (w - pad * 2.f) / 4.f;
            for (int i = 0; i < 4; ++i) {
                float cx = pad + slotW * (static_cast<float>(i) + 0.5f);
                float cy = 80.f;
                drawProgressRing(d2d, rt, brush, cx, cy, 25.f, 4.6f, std::max(0.f,items[i].pct), c.trackBg, c.trackBgAlpha, items[i].col);
                drawGlyph(d2d, rt, brush, items[i].glyph, cx, cy, 15.f, c.textPrimary);
                wchar_t p[12]{};
                if (items[i].pct<0) wcscpy_s(p,L"—");
                else swprintf_s(p,L"%.0f%%",items[i].pct*100.);
                drawText(rt, brush, fNumBold.Get(), p, D2D1::RectF(cx - 34.f, 114.f, cx + 34.f, 132.f), c.textPrimary);
                drawText(rt, brush, fCenterWhisp.Get(), items[i].label, D2D1::RectF(cx - 34.f, 133.f, cx + 34.f, 148.f), c.textSecondary, c.textSecondaryAlpha);
            }
        }
        return;
    }

    // 7. systemPro —— Rule 6 Pattern 5: Inline Area Sparkline 探针
    if (k == L"systemPro") {
        drawText(rt,brush,fTitle.Get(),title(L"性能探针 Pro"),D2D1::RectF(pad,16,w-pad,36),c.textPrimary);
        struct Row { const wchar_t* glyph; const wchar_t* name; Text val; uint32_t col; };
        auto gb = reading(sys,L"memoryUsedGiB");
        const Row rows[]{
            {L"cpu",L"CPU",percent(L"cpuPercent"),c.blue},
            {L"ram",L"内存",gb<0 ? percent(L"memoryPercent") : std::format(L"{:.1f} GiB",gb),c.green},
            {L"gpu",L"GPU",percent(L"gpuPercent"),kPurple},
        };
        for (int i = 0; i < 3; ++i) {
            float ry = 46.f + i * 38.f;
            if (i > 0) drawDivider(rt, brush, pad, w - pad, ry - 4.f, c);
            drawGlyph(d2d, rt, brush, rows[i].glyph, pad + 8.f, ry + 14.f, 14.f, rows[i].col);
            drawText(rt, brush, fSub.Get(), rows[i].name, D2D1::RectF(pad + 24.f, ry + 5.f, 128.f, ry + 24.f), c.textPrimary);
            if (isWide) {
                drawSparkline(d2d, rt, brush, 146.f, ry + 2.f, 96.f, 24.f, history[i], rows[i].col);
            }
            drawText(rt, brush, fNumR.Get(), rows[i].val, D2D1::RectF(w - 88.f, ry + 4.f, w - pad, ry + 24.f), c.textPrimary);
        }
        return;
    }

    // 8. focus —— Archetype B: Perimeter-Framed Center (60 刻度专注进度盘 + 倒计时 Hero)
    if (k == L"focus" || k==L"pomodoro") {
        auto timer = activeTimer(d.snapshot);
        auto minutes = static_cast<int>(reading(d.config,L"minutes",25));
        summary(k==L"focus" ? L"专注计时" : L"番茄钟",safeField(timer,L"clock",std::format(L"{:02}:00",minutes)),
            timer ? (timer.GetNamedBoolean(L"running",false) ? field(timer,L"subtitle",L"计时中") : L"已暂停") : L"右键开始专注",reading(timer,L"progress"));
        return;
    }
    if (k == L"todos") {
        std::vector<std::wstring> pending;
        if (auto arr = namedArr(d.snapshot, L"todos")) {
            for (uint32_t i = 0; i < arr.Size(); ++i) {
                auto obj = arr.GetObjectAt(i);
                if (!obj.GetNamedBoolean(L"completed", false)) {
                    pending.push_back(safeField(obj, L"title", L"待办事项"));
                }
            }
        }
        wchar_t cnt[12]{};
        swprintf_s(cnt, L"%zu", pending.size());
        if (isSmall) {
            drawText(rt, brush, fTitle.Get(), L"待办", D2D1::RectF(pad, 18.f, w - pad, 36.f), c.blue);
            auto fCnt = tk.make(56.f, DWRITE_FONT_WEIGHT_EXTRA_BOLD);
            drawText(rt, brush, fCnt.Get(), cnt, D2D1::RectF(pad, 44.f, w - pad, 114.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(), pending.empty() ? L"今日已清零" : pending[0],
                     D2D1::RectF(pad, h - 32.f, w - pad, h - 14.f), c.textSecondary, c.textSecondaryAlpha);
        } else {
            drawText(rt, brush, fHeroImpact.Get(), cnt, D2D1::RectF(pad, 12.f, 96.f, 76.f), c.textPrimary);
            drawText(rt, brush, fTitle.Get(), title(L"待办清单"), D2D1::RectF(104.f, 22.f, w - pad, 42.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(), pending.empty() ? L"全部已完成" : L"进行中任务",
                     D2D1::RectF(104.f, 44.f, w - pad, 62.f), c.textSecondary, c.textSecondaryAlpha);
            drawDivider(rt, brush, pad, w - pad, 76.f, c);
            const size_t maxRows = isTall ? 7 : 3;
            if (pending.empty()) {
                drawText(rt, brush, fSub.Get(), L"享受片刻宁静，暂无待处理事项", D2D1::RectF(pad, 92.f, w - pad, 114.f), c.textSecondary, c.textSecondaryAlpha);
            } else {
                for (size_t i = 0; i < std::min(maxRows, pending.size()); ++i) {
                    float ry = 86.f + static_cast<float>(i) * 24.f;
                    brush->SetColor(D2D1::ColorF(c.blue, 1.f));
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 6.f, ry + 9.f), 5.f, 5.f), brush, 1.5f);
                    drawText(rt, brush, fSub.Get(), pending[i], D2D1::RectF(pad + 20.f, ry, w - pad, ry + 20.f), c.textPrimary);
                }
            }
        }
        return;
    }

    // 10. battery & wireless —— Archetype D: 28° 缺口充电环 / 4 环设备电量阵列
    if (k == L"battery" || k == L"wireless") {
        struct Dev { std::wstring name; int pct; bool charging; };
        std::vector<Dev> devs;
        if (k==L"battery") {
            int level=static_cast<int>(reading(sys,L"batteryPercent"));
            if (level>=0 && level<=100) devs.push_back({L"本机",level,sys.GetNamedBoolean(L"externalPower",false)});
        } else if (auto devices=namedArr(d.snapshot,L"deviceBatteries")) {
            for (auto entry : devices) {
                if (entry.ValueType()!=JsonValueType::Object) continue;
                auto device=entry.GetObject();
                int level=static_cast<int>(reading(device,L"batteryPercent"));
                if (level>=0 && level<=100 && device.GetNamedBoolean(L"connected",true)) devs.push_back({field(device,L"name"),level,false});
            }
        }
        if (devs.empty()) {
            summary(k==L"battery" ? L"本机电源" : L"无线设备",L"—",k==L"battery" ? L"未检测到电池" : L"暂无设备电量");
            return;
        }
        if (k == L"battery" && devs.size() == 1) {
            const auto& dv = devs[0];
            uint32_t ringCol = dv.pct <= 20 ? c.red : c.green;
            float cx = isSmall ? w * 0.5f : 82.f;
            float cy = isSmall ? 74.f : h * 0.5f;
            drawProgressRing(d2d, rt, brush, cx, cy, 40.f, 5.2f, dv.pct / 100.f, c.trackBg, c.trackBgAlpha, ringCol, dv.charging ? 28.f : 0.f);
            if (dv.charging) drawGlyph(d2d, rt, brush, L"bolt", cx, cy - 40.f, 11.f, c.green);
            wchar_t p[12]{};
            swprintf_s(p, L"%d%%", dv.pct);
            auto fPct = tk.make(22.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER,false,true);
            drawText(rt, brush, fPct.Get(), p, D2D1::RectF(cx - 36.f, cy - 14.f, cx + 36.f, cy + 16.f), c.textPrimary);
            if (isSmall) {
                drawText(rt, brush, fCenterWhisp.Get(), dv.charging ? L"已接通电源" : L"电池供电", D2D1::RectF(pad, h - 30.f, w - pad, h - 12.f), c.textSecondary, c.textSecondaryAlpha);
            } else {
                drawText(rt, brush, fTitle.Get(), title(L"本机电源"), D2D1::RectF(156.f, 44.f, w - pad, 64.f), c.textPrimary);
                drawText(rt, brush, fSub.Get(), dv.charging ? L"已接通电源适配器" : L"电池供电", D2D1::RectF(156.f, 70.f, w - pad, 92.f), c.textSecondary, c.textSecondaryAlpha);
                drawRangeBar(rt, brush, 156.f, 108.f, w - pad - 156.f, 4.f, 0.f, dv.pct / 100.f, c, ringCol);
            }
        } else {
            drawText(rt, brush, fTitle.Get(), k == L"battery" ? L"电池电量" : L"无线设备", D2D1::RectF(pad, 18.f, w - pad, 36.f), c.textPrimary);
            const size_t n = std::min<size_t>(isSmall ? 2 : 4, devs.size());
            const float slotW = (w - pad * 2.f) / static_cast<float>(n);
            for (size_t i = 0; i < n; ++i) {
                float cx = pad + slotW * (static_cast<float>(i) + 0.5f);
                float cy = 80.f;
                uint32_t rc = devs[i].pct <= 20 ? c.red : c.green;
                drawProgressRing(d2d, rt, brush, cx, cy, 24.f, 4.5f, devs[i].pct / 100.f, c.trackBg, c.trackBgAlpha, rc);
                drawGlyph(d2d, rt, brush, L"dev", cx, cy, 13.f, c.textPrimary);
                wchar_t p[12]{};
                swprintf_s(p, L"%d%%", devs[i].pct);
                drawText(rt, brush, fNumBold.Get(), p, D2D1::RectF(cx - 32.f, 112.f, cx + 32.f, 130.f), c.textPrimary);
                drawText(rt, brush, fCenterWhisp.Get(), devs[i].name, D2D1::RectF(cx - 34.f, 131.f, cx + 34.f, 146.f), c.textSecondary, c.textSecondaryAlpha);
            }
        }
        return;
    }

    // 11. activityRings —— Archetype D: 同心三环（专注 / 待办 / 喝水）
    if (k==L"hydration" || k==L"waterGoal") {
        auto water=namedObj(namedObj(d.snapshot,L"reminderPlugins"),L"hydration");
        double goal=std::max(1.,reading(d.config,L"goalMl",reading(water,L"dailyGoalMl",2000)));
        double amount=reading(namedObj(d.snapshot,L"hydrationToday"),L"drankMl");
        summary(L"今日饮水",amount<0 ? L"—" : std::format(L"{:.0f} ml",amount),std::format(L"目标 {:.0f} ml",goal),amount/goal);
        return;
    }
    if (k==L"anniversary" || k==L"countdown" || k==L"schedule") {
        bool timed=k==L"schedule";
        auto date=safeField(d.config,timed ? L"deadline" : L"date");
        summary(timed ? L"日程倒计时" : (k==L"anniversary" ? L"纪念日" : L"事件倒计时"),timeLeft(date,d.now,timed),date.empty() ? L"右键编辑" : date);
        return;
    }
    if (k == L"note") {
        auto heading=title(L"便签");
        std::wstring body = safeField(d.config, L"text", L"右键编辑便签");
        drawText(rt, brush, fTitle.Get(), heading, D2D1::RectF(pad, 18.f, w - 80.f, 36.f), kAmber);
        drawText(rt, brush, fWhisperR.Get(), formatTimeHM(d.now), D2D1::RectF(w - 80.f, 20.f, w - pad, 36.f), c.textSecondary, c.textSecondaryAlpha);
        drawDivider(rt, brush, pad, w - pad, 44.f, c);
        auto fWrap = tk.make(12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        drawText(rt, brush, fWrap.Get(), body, D2D1::RectF(pad, 54.f, w - pad, h - 18.f), c.textPrimary, 0.90f);
        return;
    }

    // 15. worldClock —— Archetype C: 1px 分隔线对齐城市时间表
    if (k == L"worldClock") {
        auto city=safeField(d.config,L"city");
        if (city.empty()) city=L"北京";
        summary(city,cityClock(city),L"本地  "+formatTimeHM(d.now));
        return;
    }
    if (k == L"storage") {
        ULARGE_INTEGER avail{}, total{}, freeBytes{};
        float usedFrac=0;
        Text freeText;
        auto drive=safeField(d.config,L"drive");
        if (drive.empty()) drive=L"C:";
        auto root=drive.substr(0,1)+L":\\";
        if (GetDriveTypeW(root.c_str())==DRIVE_FIXED && GetDiskFreeSpaceExW(root.c_str(),&avail,&total,&freeBytes) && total.QuadPart>0) {
            usedFrac = static_cast<float>(1.0 - static_cast<double>(avail.QuadPart) / static_cast<double>(total.QuadPart));
            wchar_t fb[32]{};
            swprintf_s(fb, L"%.0f GiB 可用", static_cast<double>(avail.QuadPart) / (1024.0 * 1024.0 * 1024.0));
            freeText = fb;
        } else {
            summary(L"存储空间",drive,L"磁盘不可用");
            return;
        }
        float cx = isSmall ? w * 0.5f : 78.f;
        float cy = isSmall ? 72.f : h * 0.5f;
        uint32_t col = usedFrac > 0.85f ? c.red : c.blue;
        drawProgressRing(d2d, rt, brush, cx, cy, 36.f, 5.f, usedFrac, c.trackBg, c.trackBgAlpha, col);
        drawGlyph(d2d, rt, brush, L"disk", cx, cy, 18.f, c.textPrimary);
        if (isSmall) {
            drawText(rt, brush, fCenterWhisp.Get(), freeText, D2D1::RectF(pad, h - 30.f, w - pad, h - 12.f), c.textSecondary, c.textSecondaryAlpha);
        } else {
            drawText(rt, brush, fTitle.Get(), title(L"本地磁盘 ("+root.substr(0,2)+L")"), D2D1::RectF(146.f, 36.f, w - pad, 56.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), freeText, D2D1::RectF(146.f, 60.f, w - pad, 80.f), c.textSecondary, c.textSecondaryAlpha);
            drawRangeBar(rt, brush, 146.f, 96.f, w - pad - 146.f, 4.f, 0.f, usedFrac, c, col);
            wchar_t p[24]{};
            swprintf_s(p, L"已用 %d%%", static_cast<int>(std::lround(usedFrac * 100.f)));
            drawText(rt, brush, fWhisper.Get(), p, D2D1::RectF(146.f, 110.f, w - pad, 126.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }

    // 17. focusStats & screenTime —— Archetype C (Airy Hero + 零坐标轴极简柱状微图)
    if (k==L"screenTime" || k==L"focusStats") {
        double ms=reading(namedObj(d.snapshot,k.c_str()),L"todayMs");
        double goal=std::max(1.,reading(d.config,L"minutes",60));
        auto mins=static_cast<int>(ms/60000);
        summary(k==L"screenTime" ? L"今日用机" : L"今日专注",ms<0 ? L"—" : std::format(L"{}h {:02}m",mins/60,mins%60),
                std::format(L"目标 {:.0f} 分钟",goal),ms/60000/goal);
        return;
    }
    if (k==L"activityRings") {
        int total=0,done=0;
        if (auto tasks=namedArr(d.snapshot,L"todos")) {
            for (auto entry : tasks) {
                if (entry.ValueType()!=JsonValueType::Object) continue;
                auto task=entry.GetObject();
                if (field(task,L"date")!=localDate(d.now) && !task.GetNamedBoolean(L"daily",false)) continue;
                ++total;
                if (task.GetNamedBoolean(L"completed",false)) ++done;
            }
        }
        double focus=reading(namedObj(d.snapshot,L"focusStats"),L"todayMs")/60000;
        double water=reading(namedObj(d.snapshot,L"hydrationToday"),L"drankMl");
        double goal=reading(namedObj(namedObj(d.snapshot,L"reminderPlugins"),L"hydration"),L"dailyGoalMl",2000);
        float cx=isSmall ? w/2 : 82;
        drawProgressRing(d2d,rt,brush,cx,72,48,8,float(focus/std::max(1.,reading(d.config,L"minutes",60))),c.trackBg,c.trackBgAlpha,c.red);
        drawProgressRing(d2d,rt,brush,cx,72,36,8,float(water/std::max(1.,goal)),c.trackBg,c.trackBgAlpha,c.blue);
        drawProgressRing(d2d,rt,brush,cx,72,24,8,float(done)/std::max(total,1),c.trackBg,c.trackBgAlpha,c.green);
        if (isSmall) drawText(rt,brush,fCenterWhisp.Get(),L"专注 · 饮水 · 待办",D2D1::RectF(12,128,w-12,148),c.textPrimary);
        else {
            drawText(rt,brush,fTitle.Get(),focus<0 ? L"专注 —" : std::format(L"专注  {} 分钟",int(focus)),D2D1::RectF(158,32,w-pad,56),c.red);
            drawText(rt,brush,fTitle.Get(),water<0 ? L"饮水 —" : std::format(L"饮水  {:.0f} ml",water),D2D1::RectF(158,68,w-pad,92),c.blue);
            drawText(rt,brush,fTitle.Get(),std::format(L"待办  {} / {}",done,total),D2D1::RectF(158,104,w-pad,128),c.green);
        }
        return;
    }
    if (k==L"habitTracker") {
        double count=safeField(d.config,L"day")==localDate(d.now) ? reading(d.config,L"count",0) : 0;
        double goal=std::max(1.,reading(d.config,L"goal",1));
        summary(L"每日习惯",std::format(L"{:.0f} / {:.0f}",count,goal),count>=goal ? L"今日已完成" : L"右键打卡",count/goal);
        return;
    }
    if (k==L"netSpeed" || k==L"diskSpeed") {
        bool net=k==L"netSpeed";
        auto speed=[&](View key) {
            double value=reading(sys,key);
            if (value<0) return Text(L"—");
            return value<1024 ? std::format(L"{:.1f} KiB/s",value) : std::format(L"{:.2f} MiB/s",value/1024);
        };
        summary(net ? L"网络下载" : L"磁盘读取",speed(net ? L"rxKiB" : L"readKiB"),(net ? L"上传  " : L"写入  ")+speed(net ? L"txKiB" : L"writeKiB"));
        return;
    }
    if (k==L"cpuTemp") {
        auto temp=reading(sys,L"cpuTemperature");
        summary(L"处理器温度",temp<0 ? L"—" : std::format(L"{:.0f} °C",temp),temp<0 ? L"未接入温度传感器" : L"CPU");
        return;
    }
    if (k==L"volumeSlider") {
        summary(L"系统音量",percent(L"volume"),sys && sys.GetNamedBoolean(L"muted",false) ? L"已静音" : L"右键调节音量与亮度",reading(sys,L"volume")/100);
        return;
    }
    if (k==L"aiQuota") {
        auto quota=namedObj(d.snapshot,L"aiQuota");
        if (auto sources=namedArr(quota,L"readings")) {
            for (auto entry : sources) {
                if (entry.ValueType()!=JsonValueType::Object) continue;
                auto source=entry.GetObject();
                auto metrics=namedArr(source,L"metrics");
                if (!metrics || !metrics.Size()) continue;
                auto metric=metrics.GetObjectAt(0);
                summary(field(source,L"name"),field(metric,L"value",L"—"),field(metric,L"label"));
                return;
            }
        }
        summary(L"AI 额度",L"—",safeField(quota,L"status",L"暂无读数"));
        return;
    }
    if (k==L"quote") {
        static constexpr View quotes[]{L"慢一点，也能走得很远。",L"从今天最想完成的一件事开始。",L"给生活留一点空白。"};
        auto text=safeField(d.config,L"text");
        if (text.empty()) text=quotes[d.now.wDay%3];
        auto font=tk.make(isSmall ? 14.f : 16.f,DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_TEXT_ALIGNMENT_LEADING,true);
        drawText(rt,brush,fSub.Get(),title(L"日签"),D2D1::RectF(pad,16,w-pad,38),c.textSecondary);
        drawText(rt,brush,font.Get(),text,D2D1::RectF(pad,44,w-pad,h-pad),c.textPrimary);
        return;
    }
    if (k==L"photoFrame") {
        if (!paintPhoto(rt,safeField(d.config,L"folder"),w,h)) summary(L"桌面相框",L"暂无照片",L"右键选择照片目录");
        return;
    }
    if (k==L"appFolder") {
        auto items=namedArr(d.config,L"items");
        summary(L"应用文件夹",std::format(L"{} 项",items ? items.Size() : 0),L"右键添加或打开应用");
        return;
    }
    if (k==L"launcher" || k==L"dropzone") {
        auto target=safeField(d.config,k==L"launcher" ? L"target" : L"folder");
        auto name=Path(target).filename().wstring();
        summary(k==L"launcher" ? L"快捷启动" : L"文件暂存台",target.empty() ? L"待设置" : (name.empty() ? target : name),target.empty() ? L"右键编辑" : L"右键打开");
        return;
    }
    if (k==L"clipboard") {
        Text type=IsClipboardFormatAvailable(CF_HDROP) ? L"文件" : IsClipboardFormatAvailable(CF_DIB) ? L"图片" :
                  IsClipboardFormatAvailable(CF_UNICODETEXT) ? L"文本" : CountClipboardFormats() ? L"其他格式" : L"空";
        summary(L"剪贴板",type,L"Win + V 查看历史");
        return;
    }
    if (k==L"whiteNoise") {
        summary(L"白噪音",noiseOwner==d.id && !d.id.empty() ? L"播放中" : L"已停止",L"右键播放或停止");
        return;
    }
    if (k==L"shortcuts" || k==L"quickDock") {
        summary(k==L"shortcuts" ? L"系统快捷" : L"控制矩阵",formatTimeHM(d.now),L"右键打开快捷菜单");
        return;
    }
    if (k == L"yearProgress") {
        int passed=d.now.wDay;
        for (int month=1; month<d.now.wMonth; ++month) passed+=daysInMonth(d.now.wYear,month);
        int totalDays = ((d.now.wYear % 4 == 0 && d.now.wYear % 100 != 0) || d.now.wYear % 400 == 0) ? 366 : 365;
        passed = std::clamp(passed, 1, totalDays);
        float pct = static_cast<float>(passed) * 100.f / static_cast<float>(totalDays);
        wchar_t pctStr[16]{}, remStr[32]{};
        swprintf_s(pctStr, L"%.1f%%", pct);
        swprintf_s(remStr, L"%u年 · 余 %d 天", d.now.wYear, totalDays - passed);
        drawText(rt, brush, fHeroAiry.Get(), pctStr, D2D1::RectF(pad, 14.f, 160.f, 66.f), c.textPrimary);
        if (isWide) drawText(rt, brush, fWhisperR.Get(), remStr, D2D1::RectF(w - 150.f, 24.f, w - pad, 42.f), c.textSecondary, c.textSecondaryAlpha);
        drawDivider(rt, brush, pad, w - pad, 76.f, c);
        const int cols = isSmall ? 6 : 12;
        const int rows = isSmall ? 2 : 1;
        const float slotW = (w - pad * 2.f) / static_cast<float>(cols);
        for (int m = 1; m <= 12; ++m) {
            int col = (m - 1) % cols;
            int row = (m - 1) / cols;
            float cx = pad + slotW * (static_cast<float>(col) + 0.5f);
            float cy = (rows == 1) ? 114.f : (98.f + row * 30.f);
            uint32_t colRgb = (m == d.now.wMonth) ? c.red : (m < d.now.wMonth ? c.textPrimary : c.trackBg);
            float alpha = (m == d.now.wMonth) ? 1.f : (m < d.now.wMonth ? 0.85f : c.trackBgAlpha * 1.4f);
            brush->SetColor(D2D1::ColorF(colRgb, alpha));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), m == d.now.wMonth ? 7.f : 5.5f, m == d.now.wMonth ? 7.f : 5.5f), brush);
            if (rows == 1) {
                wchar_t ms[8]{};
                swprintf_s(ms, L"%d", m);
                drawText(rt, brush, fCenterWhisp.Get(), ms, D2D1::RectF(cx - 10.f, cy + 12.f, cx + 10.f, cy + 28.f), c.textSecondary, c.textSecondaryAlpha);
            }
        }
        return;
    }

    // 25. pomodoro —— Archetype B + 今日番茄圆点序列
    if (k==L"uptime") {
        auto minutes=GetTickCount64()/60000;
        summary(L"系统运行时长",std::format(L"{}h {:02}m",minutes/60,minutes%60),L"自上次系统启动");
        return;
    }
    if (k == L"miniCalendar") {
        wchar_t ym[32]{};
        swprintf_s(ym, L"%u年%u月", d.now.wYear, d.now.wMonth);
        drawText(rt, brush, fTitle.Get(), ym, D2D1::RectF(pad, 18.f, 140.f, 36.f), c.textPrimary);
        if (isWide) drawText(rt, brush, fWhisperR.Get(), weekdayCn(d.now.wDayOfWeek), D2D1::RectF(w - 100.f, 20.f, w - pad, 36.f), c.red);
        static constexpr const wchar_t* kWk[7]{L"日", L"一", L"二", L"三", L"四", L"五", L"六"};
        const float weekPad = isSmall ? 10.f : pad;
        const float slotW = (w - weekPad * 2.f) / 7.f;
        const float radius = isSmall ? 9.5f : 11.f;
        auto dayFont = tk.make(isSmall ? 12.f : 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
        for (int i = 0; i < 7; ++i) {
            float cx = weekPad + slotW * (static_cast<float>(i) + 0.5f);
            drawText(rt, brush, fCenterWhisp.Get(), kWk[i], D2D1::RectF(cx - 12.f, 46.f, cx + 12.f, 62.f),
                     c.textSecondary, c.textSecondaryAlpha);
            int dayNum = static_cast<int>(d.now.wDay) - static_cast<int>(d.now.wDayOfWeek) + i;
            int maxD = daysInMonth(d.now.wYear, d.now.wMonth);
            if (dayNum < 1) dayNum += daysInMonth(d.now.wYear,d.now.wMonth==1 ? 12 : d.now.wMonth-1);
            if (dayNum > maxD) dayNum -= maxD;
            bool isToday = (i == static_cast<int>(d.now.wDayOfWeek));
            if (isToday) {
                brush->SetColor(D2D1::ColorF(c.red, 1.f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, 82.f), radius, radius), brush);
            }
            wchar_t ds[8]{};
            swprintf_s(ds, L"%d", dayNum);
            drawText(rt, brush, dayFont.Get(), ds, D2D1::RectF(cx - 14.f, 73.f, cx + 14.f, 91.f), isToday ? 0xffffffu : c.textPrimary);
        }
        drawDivider(rt, brush, pad, w - pad, 108.f, c);
        drawText(rt, brush, fWhisper.Get(), nextTask(d), D2D1::RectF(pad, h - 32.f, w - pad, h - 14.f), c.textSecondary, c.textSecondaryAlpha);
        return;
    }

    // 38. today / schedule / 兜底 —— Archetype C: Split Hero + 1px Divider + 对齐摘要行
    wchar_t dateStr[32]{};
    swprintf_s(dateStr, L"%u月%u日 %ls", d.now.wMonth, d.now.wDay, weekdayCn(d.now.wDayOfWeek).c_str());
    drawText(rt, brush, fTitle.Get(), title(L"今日概览"), D2D1::RectF(pad, 18.f, 160.f, 38.f), c.textPrimary);
    if (isWide) drawText(rt, brush, fWhisperR.Get(), dateStr, D2D1::RectF(w - 140.f, 20.f, w - pad, 36.f), c.red);
    drawDivider(rt, brush, pad, w - pad, 46.f, c);
    drawText(rt, brush, fHeroAiry.Get(), formatTimeHM(d.now), D2D1::RectF(pad, 56.f, 160.f, 106.f), c.textPrimary);
    drawText(rt, brush, fWhisper.Get(), nextTask(d), D2D1::RectF(pad, h - 32.f, w - pad, h - 14.f), c.textSecondary, c.textSecondaryAlpha);
}

bool renderCardToBitmap(IWICImagingFactory* wic, ID2D1Factory* d2d, const TextKit& tk,
                        UINT dipW, UINT dipH, const WidgetRenderData& d,
                        std::vector<uint8_t>& bgraOut, ComPtr<IWICBitmap>* wicOut = nullptr, float dpiScale = 1.f) {
    const UINT pxW = std::max<UINT>(1, static_cast<UINT>(std::lround(dipW * dpiScale)));
    const UINT pxH = std::max<UINT>(1, static_cast<UINT>(std::lround(dipH * dpiScale)));
    ComPtr<IWICBitmap> bmp;
    // The gallery already requests a double-resolution PNG. For desktop windows
    // integrate four premultiplied samples per pixel, including the shell alpha.
    const UINT factor = wicOut ? 1u : 2u;
    if (FAILED(wic->CreateBitmap(pxW*factor, pxH*factor, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp))) return false;

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f * dpiScale * factor, 96.f * dpiScale * factor);
    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) return false;
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush))) return false;

    const float w = static_cast<float>(dipW);
    const float h = static_cast<float>(dipH);
    const AppleTokens c = tokensFor(d);
    const D2D1_RECT_F cardRc = D2D1::RectF(1.f, 1.f, w - 1.f, h - 1.f);
    // Rule 1: 所有卡片外圆角严格锁定 R = CELL / 2 = 38 DIP
    auto shell = makeSquircle(d2d, cardRc, kOuterRadius);
    if (!shell) return false;

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));

    // Rule 2: 纯正 Apple White (#FFFFFF) / Apple Black (#1C1C1E) 实心哑光表面，零液态玻璃、零模糊
    brush->SetColor(D2D1::ColorF(c.cardBg, c.cardAlpha));
    rt->FillGeometry(shell.Get(), brush.Get());

    // overflow: hidden 严格裁剪内部全部子元素
    ComPtr<ID2D1Layer> clipLayer;
    if (SUCCEEDED(rt->CreateLayer(nullptr, &clipLayer))) {
        rt->PushLayer(D2D1::LayerParameters(cardRc, shell.Get()), clipLayer.Get());
        // Center wide layouts inside a square card without distorting rings or text.
        if (h>w*0.9f && w>=300 && d.kind!=L"photoFrame" && d.kind!=L"note") {
            rt->SetTransform(D2D1::Matrix3x2F::Translation(0,(h-164.f)*.5f));
            paintWidgetContent(d2d,rt.Get(),brush.Get(),tk,w,164.f,d,c);
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
        } else paintWidgetContent(d2d, rt.Get(), brush.Get(), tk, w, h, d, c);
        rt->PopLayer();
    }

    // Rule 2: 1px 极细外轮廓边界（浅色 rgba(0,0,0,0.06) / 深色 rgba(255,255,255,0.08)）
    brush->SetColor(D2D1::ColorF(c.border, c.borderAlpha));
    rt->DrawGeometry(shell.Get(), brush.Get(), 1.f);

    if (FAILED(rt->EndDraw())) return false;

    if (wicOut) {
        *wicOut = bmp;
        return true;
    }
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(bmp.Get(),pxW,pxH,WICBitmapInterpolationModeFant))) return false;
    bgraOut.resize(static_cast<size_t>(pxW) * pxH * 4);
    if (FAILED(scaler->CopyPixels(nullptr,pxW*4,static_cast<UINT>(bgraOut.size()),bgraOut.data()))) return false;
    return true;
}

bool encodeWicToPng(IWICImagingFactory* wic, IWICBitmap* bmp, UINT w, UINT h, std::vector<uint8_t>& outPng) {
    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))) return false;
    if (FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return false;
    if (FAILED(enc->CreateNewFrame(&frame, nullptr))) return false;
    if (FAILED(frame->Initialize(nullptr))) return false;
    if (FAILED(frame->SetSize(w, h))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppPBGRA;
    frame->SetPixelFormat(&fmt);
    if (FAILED(frame->WriteSource(bmp, nullptr))) return false;
    if (FAILED(frame->Commit()) || FAILED(enc->Commit())) return false;
    STATSTG st{};
    if (FAILED(stream->Stat(&st, STATFLAG_NONAME)) || st.cbSize.QuadPart == 0) return false;
    outPng.resize(static_cast<size_t>(st.cbSize.QuadPart));
    LARGE_INTEGER zero{};
    ULONG read = 0;
    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    return SUCCEEDED(stream->Read(outPng.data(), static_cast<ULONG>(outPng.size()), &read)) && read == outPng.size();
}

bool renderPreviewPng(UINT width, UINT height, const WidgetRenderData& data, std::vector<uint8_t>& pngBytes) {
    CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2d))) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw.GetAddressOf())))) {
        return false;
    }
    constexpr float kPreviewDpi = 2.0f; // 2x Retina 级高清超采样，字形锐利无发糊
    std::vector<uint8_t> pixels;
    ComPtr<IWICBitmap> wicBmp;
    if (!renderCardToBitmap(wic.Get(), d2d.Get(), TextKit(dw.Get()), width, height, data, pixels, &wicBmp, kPreviewDpi)) {
        return false;
    }
    const UINT pxW = static_cast<UINT>(std::lround(width * kPreviewDpi));
    const UINT pxH = static_cast<UINT>(std::lround(height * kPreviewDpi));
    return encodeWicToPng(wic.Get(), wicBmp.Get(), pxW, pxH, pngBytes);
}

// ---------- 原生桌面小组件窗口管理器 ----------

struct WidgetWindow {
    std::wstring id;
    std::wstring kind;
    std::wstring size;
    std::wstring material = L"solidDark";
    float opacity = 1.0f;
    Object config{nullptr};
    HWND hwnd = nullptr;
    int x = 48;
    int y = 96;
    UINT w = 164;
    UINT h = 164;
    float scale = 1.25f;
    int waterGoal=2000;
    double revision=0;
    bool locked = false;
    Object timer{nullptr};
    bool dragging = false;
    std::vector<ExtensionButton> pluginButtons;
    Text pressedPluginButton, pressedPluginId;
    POINT dragStartCursor{};
    POINT dragStartWin{};
    ULONGLONG nextPaint=0;
    ~WidgetWindow() {
        if (hwnd) {
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
            DestroyWindow(hwnd);
        }
    }
};

void sendWidgetCommand(View command, const Object& value) {
    Object request;
    request.SetNamedValue(L"command",str(command));
    request.SetNamedValue(L"value",value);
    auto message = wideToUtf8(request.Stringify()) + "\n";
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE),message.data(),static_cast<DWORD>(message.size()),&written,nullptr);
}

void toggleNoise(const Text& id) {
    if (!noiseOwner.empty()) PlaySoundW(nullptr,nullptr,0);
    bool stop = noiseOwner==id;
    noiseOwner.clear();
    if (stop) return;
    static const auto wav = [] {
        constexpr DWORD samples = 22050*8;
        std::vector<BYTE> bytes(44+samples);
        std::memcpy(bytes.data(),"RIFF    WAVEfmt ",16);
        auto put = [&](int offset,DWORD value,int count=4){std::memcpy(bytes.data()+offset,&value,count);};
        put(4,samples+36);
        put(16,16);
        put(20,1,2);
        put(22,1,2);
        put(24,22050);
        put(28,22050);
        put(32,1,2);
        put(34,8,2);
        std::memcpy(bytes.data()+36,"data",4);
        put(40,samples);
        std::mt19937 random;
        for (size_t i=44; i<bytes.size(); ++i) bytes[i]=static_cast<BYTE>(120+random()%17);
        return bytes;
    }();
    if (PlaySoundW(reinterpret_cast<LPCWSTR>(wav.data()),nullptr,SND_MEMORY|SND_LOOP|SND_ASYNC|SND_NODEFAULT)) noiseOwner=id;
}

struct WidgetField {
    Text key, label;
    int minimum=0, maximum=0, initial=0;
};

WidgetField primaryField(const WidgetWindow& widget) {
    const auto& kind=widget.kind;
    if (kind==L"weather" || kind==L"daylight") return {L"city",L"设置城市"};
    if (kind==L"worldClock") return {L"city",L"世界时钟城市"};
    if (kind==L"storage") return {L"drive",L"设置盘符"};
    if (kind==L"focus" || kind==L"pomodoro") return {L"minutes",L"设置专注时长（分钟）",1,240,25};
    if (kind==L"focusStats" || kind==L"screenTime" || kind==L"activityRings") return {L"minutes",L"每日目标（分钟）",1,1440,60};
    if (kind==L"waterGoal" || kind==L"hydration") return {L"goalMl",L"饮水目标（毫升）",1,20000,widget.waterGoal};
    if (kind==L"habitTracker") return {L"goal",L"每日打卡次数",1,999,1};
    if (kind==L"anniversary" || kind==L"countdown") return {L"date",L"日期  YYYY-MM-DD"};
    if (kind==L"schedule") return {L"deadline",L"日期与时间  YYYY-MM-DD HH:mm"};
    if (kind==L"quote") return {L"text",L"编辑日签"};
    if (kind==L"photoFrame" || kind==L"dropzone") return {L"folder",L"设置文件夹路径"};
    if (kind==L"launcher") return {L"target",L"设置启动路径或 HTTPS 网址"};
    return {};
}

struct QuickEditor {
    HWND window = nullptr;
    WidgetWindow* widget = nullptr;
    WidgetField field;
    POINT origin{};
};
thread_local QuickEditor editor;

Text saveQuickValue(Text text) {
    const auto& widget=*editor.widget;
    const auto& field=editor.field;
    const auto& key=field.key;
    Object value;
    value.SetNamedValue(L"id",str(widget.id));
    JsonValue data{nullptr};
    if (field.maximum) {
        if (text.empty() || text.size()>5 || text.find_first_not_of(L"0123456789")!=Text::npos) return L"请输入整数";
        int number=_wtoi(text.c_str());
        if (number<field.minimum || number>field.maximum) return std::format(L"请输入 {} 到 {} 之间的整数",field.minimum,field.maximum);
        if (key==L"opacity" || key==L"scale") {
            value.SetNamedValue(key,num(number/100.));
            if (key==L"scale") value.SetNamedValue(L"opacity",num(widget.opacity));
            sendWidgetCommand(L"widgetUpdate",value);
            return {};
        }
        data=num(number);
    } else {
        text.erase(0,text.find_first_not_of(L" \t"));
        text.erase(text.find_last_not_of(L" \t")+1);
        if (key==L"drive") {
            if (text.size()==1) text+=L":";
            if (text.size()!=2 || text[1]!=L':' || text[0]>127 || !iswalpha(text[0])) return L"请输入盘符，例如 D:";
            text[0]=towupper(text[0]);
        }
        if (key==L"date" || key==L"deadline") {
            SYSTEMTIME now{};
            GetLocalTime(&now);
            bool timed=key==L"deadline";
            if (text.size()!=(timed ? 16 : 10) || text[4]!=L'-' || text[7]!=L'-' ||
                (timed && (text[10]!=L' ' || text[13]!=L':')) || timeLeft(text,now,timed).starts_with(L"日期无效") ||
                timeLeft(text,now,timed)==L"请设置日期") return L"请按上方格式填写有效日期";
        }
        if (key==L"city" && text.size()>100) return L"城市名称过长";
        if (widget.kind==L"worldClock" && key==L"city" && cityClock(text)==L"城市未支持") return L"可选北京、东京、伦敦、纽约、悉尼、UTC";
        data=str(text);
    }
    Object patch;
    patch.SetNamedValue(key,data);
    value.SetNamedValue(L"configPatch",patch);
    sendWidgetCommand(L"widgetUpdate",value);
    return {};
}

INT_PTR CALLBACK quickEditorProc(HWND dialog,UINT message,WPARAM wp,LPARAM) {
    try {
        if (message==WM_INITDIALOG) {
            const auto& widget=*editor.widget;
            const auto& field=editor.field;
            auto text=safeField(widget.config,field.key.c_str());
            if (field.maximum) text=std::to_wstring(static_cast<int>(reading(widget.config,field.key,field.initial)));
            SetDlgItemTextW(dialog,502,field.label.c_str());
            SendDlgItemMessageW(dialog,503,EM_SETLIMITTEXT,field.maximum ? 5 : 2048,0);
            SetDlgItemTextW(dialog,503,text.c_str());
            if (field.maximum) SetDlgItemTextW(dialog,504,std::format(L"范围  {} – {}",field.minimum,field.maximum).c_str());
            if (field.key==L"city" && widget.kind!=L"worldClock") SetDlgItemTextW(dialog,504,L"留空时使用全局天气城市");
            MONITORINFO info{sizeof(info)};
            GetMonitorInfoW(MonitorFromPoint(editor.origin,MONITOR_DEFAULTTONEAREST),&info);
            RECT bounds{};
            GetWindowRect(dialog,&bounds);
            auto area=info.rcWork;
            auto x=std::clamp(editor.origin.x,area.left,std::max(area.left,area.right-bounds.right+bounds.left));
            auto y=std::clamp(editor.origin.y,area.top,std::max(area.top,area.bottom-bounds.bottom+bounds.top));
            SetWindowPos(dialog,HWND_TOPMOST,x,y,0,0,SWP_NOSIZE);
            return TRUE;
        }
        if (message==WM_COMMAND && LOWORD(wp)==IDOK) {
            wchar_t input[2049]{};
            GetDlgItemTextW(dialog,503,input,ARRAYSIZE(input));
            auto error=saveQuickValue(input);
            if (!error.empty()) SetDlgItemTextW(dialog,504,error.c_str());
            else DestroyWindow(dialog);
            return TRUE;
        }
        if (message==WM_CLOSE || (message==WM_COMMAND && LOWORD(wp)==IDCANCEL)) {
            DestroyWindow(dialog);
            return TRUE;
        }
        if (message==WM_NCDESTROY) editor={};
    } catch (...) { SetDlgItemTextW(dialog,504,L"保存失败，请重试"); }
    return FALSE;
}

void editBesideWidget(WidgetWindow& widget,WidgetField field,POINT cursor) {
    if (editor.window) DestroyWindow(editor.window);
    editor.widget=&widget;
    editor.field=std::move(field);
    editor.origin=cursor;
    HMODULE module=nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&quickEditorProc),&module);
    editor.window=CreateDialogParamW(module,MAKEINTRESOURCEW(501),nullptr,quickEditorProc,0);
    if (editor.window) {
        // The background host inherits SW_HIDE for its first ShowWindow call.
        SetWindowPos(editor.window,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
        SetForegroundWindow(editor.window);
        SetFocus(GetDlgItem(editor.window,503));
        SendDlgItemMessageW(editor.window,503,EM_SETSEL,0,-1);
    } else editor={};
}


void showWidgetMenu(WidgetWindow& widget,POINT cursor) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    struct Guard { HMENU handle; ~Guard(){DestroyMenu(handle);} } guard{menu};
    auto add = [&](UINT id,const Text& label,bool checked=false) {
        AppendMenuW(menu,MF_STRING|(checked ? MF_CHECKED : 0),id,label.c_str());
    };
    auto separator = [&]{AppendMenuW(menu,MF_SEPARATOR,0,nullptr);};
    auto& kind = widget.kind;
    bool weather = kind==L"weather" || kind==L"daylight";
    auto primary=primaryField(widget);
    if (!primary.key.empty()) add(40,primary.label+L"…");
    add(41,L"设置缩放比例…");
    add(42,L"设置不透明度…");
    add(1,L"更多设置(&E)…");
    if (weather) add(2,L"刷新天气");
    if (kind==L"hydration" || kind==L"waterGoal") add(3,L"记录一杯水");
    if (kind==L"habitTracker") {
        add(4,L"今日打卡");
        add(5,L"撤销一次打卡");
    }
    if (kind==L"focus" || kind==L"pomodoro") {
        add(6,widget.timer ? (widget.timer.GetNamedBoolean(L"running",false) ? L"暂停专注" : L"继续专注") : L"开始专注");
        add(7,L"管理计时器");
    }
    if (kind==L"todos" || kind==L"today" || kind==L"calendar" || kind==L"miniCalendar") {
        add(8,L"新建待办");
        add(9,L"管理待办");
    }
    if (kind==L"whiteNoise") add(10,noiseOwner==widget.id ? L"停止白噪音" : L"播放白噪音");
    if (kind==L"volumeSlider" || kind==L"quickDock") {
        add(11,L"音量 +5%");
        add(12,L"音量 −5%");
        add(13,L"静音 / 取消静音");
        add(14,L"调节屏幕亮度…");
    }
    if (kind==L"shortcuts" || kind==L"quickDock") {
        add(15,L"系统设置");
        add(16,L"网络设置");
        add(17,L"蓝牙设置");
    }
    if (kind==L"music") {
        add(18,L"上一首");
        add(19,L"播放 / 暂停");
        add(20,L"下一首");
    }
    if (kind==L"clipboard") add(21,L"剪贴板设置");
    if (kind==L"battery") add(22,L"电源设置");
    if (kind==L"wireless") add(17,L"蓝牙设置");
    if (kind==L"system" || kind==L"systemPro" || kind==L"cpuTemp" || kind==L"diskSpeed" || kind==L"netSpeed") add(23,L"任务管理器");
    auto target=safeField(widget.config,kind==L"launcher" ? L"target" : L"folder");
    if (kind==L"storage") target=safeField(widget.config,L"drive",L"C:").substr(0,1)+L":\\";
    if (!target.empty()) add(24,L"打开  "+target);
    auto items=namedArr(widget.config,L"items");
    if (kind==L"appFolder" && items) {
        for (unsigned i=0; i<std::min(9u,items.Size()); ++i) add(100+i,Path(Text(items.GetStringAt(i))).filename().wstring());
    }
    separator();
    add(30,L"小号",widget.size==L"small");
    add(31,L"中号",widget.size==L"medium");
    add(32,L"大号",widget.size==L"large");
    for (int scale : {100,125,150,175,200}) add(200+scale,std::format(L"缩放  {}%",scale),std::lround(widget.scale*100)==scale);
    separator();
    add(33,L"浅色",widget.material==L"solidLight");
    add(34,L"深色",widget.material==L"solidDark");
    add(35,L"完全不透明",widget.opacity>=.999f);
    add(36,L"锁定位置",widget.locked);
    separator();
    add(37,L"管理小组件");
    add(38,L"删除小组件");
    UINT choice=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,cursor.x,cursor.y,widget.hwnd,nullptr);
    if (!choice) return;
    if (choice==40) return editBesideWidget(widget,primary,cursor);
    if (choice==41) return editBesideWidget(widget,{L"scale",L"缩放比例（%）",75,200,int(std::lround(widget.scale*100))},cursor);
    if (choice==42) return editBesideWidget(widget,{L"opacity",L"不透明度（%）",5,100,int(std::lround(widget.opacity*100))},cursor);
    Object value;
    value.SetNamedValue(L"id",str(widget.id));
    if (choice==1 || choice==37 || choice==7 || choice==8 || choice==9) {
        value.SetNamedValue(L"page",str(choice==7 ? L"timers" : (choice==8 || choice==9) ? L"todos" : L"widgets"));
        if (choice==1) value.SetNamedValue(L"action",str(L"widgetConfigure"));
        if (choice==8) {
            value.SetNamedValue(L"action",str(L"todoEdit"));
            value.SetNamedValue(L"id",str(L""));
        }
        return sendWidgetCommand(L"settings",value);
    }
    if (choice==2) return sendWidgetCommand(L"weatherRefresh",value);
    if (choice==3) return sendWidgetCommand(L"hydrationRecord",value);
    if (choice==4 || choice==5) {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        auto config=widget.config ? Object::Parse(widget.config.Stringify()) : Object{};
        auto day=localDate(now);
        double count=field(config,L"day")==day ? reading(config,L"count",0) : 0;
        config.SetNamedValue(L"day",str(day));
        config.SetNamedValue(L"count",num(std::max(0.,count+(choice==4 ? 1 : -1))));
        value.SetNamedValue(L"config",config);
    }
    if (choice==6) {
        if (widget.timer) {
            value.SetNamedValue(L"id",widget.timer.Lookup(L"id"));
            value.SetNamedValue(L"revision",widget.timer.Lookup(L"revision"));
            value.SetNamedValue(L"action",str(L"toggle"));
            return sendWidgetCommand(L"timerAction",value);
        }
        auto timer=Object::Parse(LR"({"mode":"pomodoro","rounds":1,"rest":300})");
        auto seconds=num(reading(widget.config,L"minutes",25)*60);
        timer.SetNamedValue(L"focus",seconds);
        timer.SetNamedValue(L"duration",seconds);
        return sendWidgetCommand(L"timerCreate",timer);
    }
    if (choice==10) return toggleNoise(widget.id);
    if (choice>=11 && choice<=13) {
        value.SetNamedValue(L"step",num(choice==11 ? 10 : choice==12 ? 0 : 5));
        value.SetNamedValue(L"mute",flag(choice==13));
        return sendWidgetCommand(L"widgetVolume",value);
    }
    if (choice>=18 && choice<=20) {
        value.SetNamedValue(L"action",str(choice==18 ? L"previous" : choice==19 ? L"toggle" : L"next"));
        return sendWidgetCommand(L"media",value);
    }
    if ((choice>=14 && choice<=24) || (choice>=100 && choice<=108)) {
        if (choice>=100) target=items.GetStringAt(choice-100);
        if (choice==14) target=L"ms-settings:display";
        if (choice==15) target=L"ms-settings:";
        if (choice==16) target=L"ms-settings:network";
        if (choice==17) target=L"ms-settings:bluetooth";
        if (choice==21) target=L"ms-settings:clipboard";
        if (choice==22) target=L"ms-settings:powersleep";
        if (choice==23) {
            wchar_t dir[MAX_PATH]{};
            GetSystemDirectoryW(dir,MAX_PATH);
            target=(Path(dir)/L"Taskmgr.exe").wstring();
        }
        if (choice>=24 && !target.starts_with(L"https://") && !Path(target).is_absolute()) return;
        ShellExecuteW(widget.hwnd,L"open",target.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        return;
    }
    if (choice>=30 && choice<=32) value.SetNamedValue(L"size",str(choice==30 ? L"small" : choice==31 ? L"medium" : L"large"));
    if (choice==33 || choice==34) value.SetNamedValue(L"material",str(choice==33 ? L"solidLight" : L"solidDark"));
    if (choice==35) value.SetNamedValue(L"opacity",num(1));
    if (choice==36) value.SetNamedValue(L"locked",flag(!widget.locked));
    if (choice==38) return sendWidgetCommand(L"widgetRemove",value);
    if (choice>=300) {
        value.SetNamedValue(L"scale",num((choice-200)/100.));
        value.SetNamedValue(L"opacity",num(widget.opacity));
    }
    sendWidgetCommand(L"widgetUpdate",value);
}

RECT availableSpace(int x,int y) {
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint({x,y},MONITOR_DEFAULTTONEAREST),&monitor);
    return monitor.rcWork;
}

void placeWidget(WidgetWindow& widget,const std::vector<RECT>& occupied) {
    const auto area=availableSpace(widget.x,widget.y);
    long width=std::lround(widget.w*widget.scale), height=std::lround(widget.h*widget.scale);
    auto lastX=std::max(area.left,area.right-width), lastY=std::max(area.top,area.bottom-height);
    widget.x=std::clamp<long>(widget.x,area.left,lastX);
    widget.y=std::clamp<long>(widget.y,area.top,lastY);
    auto fits=[&](long x,long y) {
        RECT bounds{x-10,y-10,x+width+10,y+height+10},overlap{};
        for (auto& rect:occupied) if (IntersectRect(&overlap,&bounds,&rect)) return false;
        return true;
    };
    if (fits(widget.x,widget.y)) return;
    for (long y=area.top+12; y<=lastY; y+=16) {
        for (long x=area.left+12; x<=lastX; x+=16) {
            if (fits(x,y)) {
                widget.x=x;
                widget.y=y;
                return;
            }
        }
    }
}


const ExtensionButton* widgetPluginHit(const WidgetWindow& widget, LPARAM position) {
    const float x = GET_X_LPARAM(position)/widget.scale, y = GET_Y_LPARAM(position)/widget.scale;
    for (unsigned index = 0; index < widget.pluginButtons.size(); ++index) {
        if (extensionButtonBox(static_cast<float>(widget.w),static_cast<float>(widget.h),index,
            static_cast<unsigned>(widget.pluginButtons.size())).contains(x,y)) return &widget.pluginButtons[index];
    }
    return nullptr;
}

LRESULT CALLBACK widgetWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<WidgetWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_CONTEXTMENU:
        if (self) {
            POINT cursor{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            if (lp==-1) GetCursorPos(&cursor);
            try { showWidgetMenu(*self,cursor); } catch (...) { MessageBeep(MB_ICONWARNING); }
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (self) { self->dragging=false; self->pressedPluginButton.clear(); self->pressedPluginId.clear(); }
        return 0;
    case WM_LBUTTONDOWN:
        if (self) if (auto button = widgetPluginHit(*self,lp)) {
            if (button->enabled) {
                self->pressedPluginButton = button->id;
                self->pressedPluginId = safeField(self->config,L"pluginId");
                SetCapture(hwnd);
            }
            return 0;
        }
        if (self && !self->locked) {
            self->dragging = true;
            GetCursorPos(&self->dragStartCursor);
            RECT r{};
            GetWindowRect(hwnd, &r);
            self->dragStartWin = {r.left, r.top};
            SetCapture(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (self && self->dragging && (wp & MK_LBUTTON)) {
            POINT cur{};
            GetCursorPos(&cur);
            self->x = self->dragStartWin.x + (cur.x - self->dragStartCursor.x);
            self->y = self->dragStartWin.y + (cur.y - self->dragStartCursor.y);
            SetWindowPos(hwnd, HWND_BOTTOM, self->x, self->y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (self && !self->pressedPluginButton.empty()) {
            auto button = widgetPluginHit(*self,lp);
            auto id = std::exchange(self->pressedPluginButton,Text{});
            auto plugin = std::exchange(self->pressedPluginId,Text{});
            ReleaseCapture();
            if (button && button->enabled && button->id == id && safeField(self->config,L"pluginId") == plugin) {
                try {
                    Object value;
                    value.SetNamedValue(L"pluginId",str(plugin));
                    value.SetNamedValue(L"surface",str(L"desktop"));
                    value.SetNamedValue(L"actionId",str(id));
                    sendWidgetCommand(L"pluginActionInvoke",value);
                } catch (...) { MessageBeep(MB_ICONWARNING); }
            }
            return 0;
        }
        if (self && self->dragging) {
            self->dragging = false;
            ReleaseCapture();
            if (self->x!=self->dragStartWin.x || self->y!=self->dragStartWin.y) {
                try {
                    Object position;
                    position.SetNamedValue(L"id",str(self->id));
                    position.SetNamedValue(L"x",num(self->x));
                    position.SetNamedValue(L"y",num(self->y));
                    sendWidgetCommand(L"widgetUpdate",position);
                } catch (...) { MessageBeep(MB_ICONWARNING); }
            }
        }
        return 0;
    case WM_WINDOWPOSCHANGING: {
        auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
        if (pos && !(pos->flags & SWP_NOZORDER)) pos->hwndInsertAfter = HWND_BOTTOM;
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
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

} // namespace

extern "C" {

__declspec(dllexport) uint32_t dotisle_desktop_abi() {
    return 1;
}

__declspec(dllexport) ptrdiff_t dotisle_desktop_layout(const uint8_t* data, size_t len, uint8_t* out, size_t capacity) {
    try {
        CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
        std::wstring text = utf8ToWide(data, len);
        if (text.empty()) {
            std::string err = R"({"error":"布局请求为空"})";
            return writeOut(err.data(), err.size(), out, capacity);
        }
        auto root = Object::Parse(text);
        Object layout = defaultLayout();
        if (auto draft = namedObj(root, L"draft")) {
            layout = draft;
        } else if (root.HasKey(L"version")) {
            layout = root;
        }
        float fontSize = static_cast<float>(std::clamp(root.GetNamedNumber(L"fontSize", 14.0), 11.0, 20.0));
        auto geometry = layoutGeometry(layout, fontSize);
        Object reply;
        reply.SetNamedValue(L"layout", layout);
        reply.SetNamedValue(L"height", num(168.0));
        reply.SetNamedValue(L"elements", layoutElements(geometry));
        std::string encoded = wideToUtf8(std::wstring_view(reply.Stringify()));
        return writeOut(encoded.data(), encoded.size(), out, capacity);
    } catch (const wchar_t* msg) {
        Object err;
        err.SetNamedValue(L"error", str(msg));
        std::string encoded = wideToUtf8(std::wstring_view(err.Stringify()));
        return writeOut(encoded.data(), encoded.size(), out, capacity);
    } catch (...) {
        std::string err = R"({"error":"布局几何计算失败"})";
        return writeOut(err.data(), err.size(), out, capacity);
    }
}

__declspec(dllexport) ptrdiff_t dotisle_desktop_preview(const uint8_t* data, size_t len, uint8_t* out, size_t capacity) {
    try {
        std::wstring text = utf8ToWide(data, len);
        UINT w = 164, h = 164;
        WidgetRenderData rd;
        rd.kind = L"clock";
        rd.size = L"small";
        GetLocalTime(&rd.now);
        if (!text.empty()) {
            auto root = Object::Parse(text);
            rd.snapshot = namedObj(root, L"snapshot");
            if (auto p = namedObj(root, L"placement")) {
                rd.size = field(p, L"size", L"small");
                auto [pw, ph] = widgetDimensions(rd.size);
                w = pw;
                h = ph;
                rd.kind = normalizeKind(field(p, L"kind", L"clock"));
                rd.id = field(p, L"id");
                rd.material = field(p, L"material", L"solidDark");
                rd.opacity = static_cast<float>(std::clamp(p.GetNamedNumber(L"opacity", 1.0), 0.05, 1.0));
                rd.config = namedObj(p, L"config");
                if (auto wdRoot = namedObj(rd.snapshot, L"widgetData")) {
                    if (!rd.id.empty()) rd.widgetData = namedObj(wdRoot, rd.id.c_str());
                }
            }
        }
        std::vector<uint8_t> png;
        if (!renderPreviewPng(w, h, rd, png)) return -1;
        return writeOut(png.data(), png.size(), out, capacity);
    } catch (...) {
        return -1;
    }
}

__declspec(dllexport) int32_t dotisle_desktop_snapshot(const uint8_t* data, size_t len) {
    if (!data || len == 0) return -1;
    try {
        {
            std::lock_guard lk(g_snapMutex);
            g_lastSnapshot.assign(reinterpret_cast<const char*>(data), len);
            g_snapVersion.fetch_add(1, std::memory_order_release);
        }
        {
            std::lock_guard wlk(g_wakeMutex);
            if (g_wakeEvent) SetEvent(g_wakeEvent);
        }
        return 0;
    } catch (...) {
        return -1;
    }
}

__declspec(dllexport) int32_t dotisle_desktop_push(const uint8_t* data, size_t len) {
    return dotisle_desktop_snapshot(data, len);
}

__declspec(dllexport) void dotisle_desktop_stop() {
    g_stop.store(true, std::memory_order_release);
    std::lock_guard wlk(g_wakeMutex);
    if (g_wakeEvent) SetEvent(g_wakeEvent);
}

__declspec(dllexport) int32_t dotisle_desktop_run(const uint8_t* /*pipe*/, size_t /*len*/) {
    try {
        // CoScopeGuard 必须最先构造，确保所有 COM / WinRT 对象都在 CoUninitialize() 之前析构！
        CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
        HANDLE localWake = CreateEventW(nullptr, FALSE, TRUE, nullptr);
        {
            std::lock_guard wlk(g_wakeMutex);
            if (g_wakeEvent) CloseHandle(g_wakeEvent);
            g_wakeEvent = localWake;
        }
        struct WakeCleanup {
            ~WakeCleanup() noexcept {
                std::lock_guard wlk(g_wakeMutex);
                if (g_wakeEvent) {
                    CloseHandle(g_wakeEvent);
                    g_wakeEvent = nullptr;
                }
                g_stop.store(false, std::memory_order_release);
                std::lock_guard snapshotLock(g_snapMutex);
                std::string{}.swap(g_lastSnapshot);
            }
        } wakeGuard;

        WNDCLASSW wc{};
        wc.lpfnWndProc = widgetWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"DotIsle.DesktopWidget.Native";
        RegisterClassW(&wc);

        ComPtr<IWICImagingFactory> wic;
        ComPtr<ID2D1Factory> d2d;
        ComPtr<IDWriteFactory> dw;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2d));
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw.GetAddressOf()));

        const TextKit fonts(dw.Get());
        std::vector<uint8_t> sharedPixels;
        std::map<std::wstring, std::unique_ptr<WidgetWindow>> windows;
        uint64_t seenVersion = 0;
        ULONGLONG lastPaintMs = 0;
        Object parsedRoot{nullptr};

        auto syncWidgets = [&](bool forceRepaint) {
            uint64_t curVer = g_snapVersion.load(std::memory_order_acquire);
            if (curVer != seenVersion) {
                std::string raw;
                {
                    std::lock_guard lk(g_snapMutex);
                    raw = g_lastSnapshot;
                    seenVersion = g_snapVersion.load(std::memory_order_acquire);
                }
                if (!raw.empty()) {
                    try {
                        parsedRoot = Object::Parse(utf8ToWide(reinterpret_cast<const uint8_t*>(raw.data()), raw.size()));
                    } catch (...) {}
                }
            }
            if (!parsedRoot) return;

            bool widgetSystemOn = true;
            if (parsedRoot.HasKey(L"widgetSystemEnabled") &&
                parsedRoot.Lookup(L"widgetSystemEnabled").ValueType() == JsonValueType::Boolean) {
                widgetSystemOn = parsedRoot.GetNamedBoolean(L"widgetSystemEnabled", true);
            }
            std::map<std::wstring, bool> alive;
            if (widgetSystemOn) {
                auto arr = namedArr(parsedRoot, L"desktopWidgets");
                std::vector<RECT> occupied;
                for (uint32_t i = 0; arr && i < arr.Size(); ++i) {
                    if (arr.GetAt(i).ValueType() != JsonValueType::Object) continue;
                    auto item = arr.GetObjectAt(i);
                    std::wstring id = safeField(item, L"id");
                    if (id.empty() || item.GetNamedBoolean(L"hidden",false)) continue;
                    alive[id] = true;
                    std::wstring kind = normalizeKind(safeField(item, L"kind", L"clock"));
                    std::wstring size = safeField(item, L"size", L"small");
                    std::wstring material = safeField(item, L"material", L"solidDark");
                    float opacity = static_cast<float>(std::clamp(item.GetNamedNumber(L"opacity", 1.0), 0.05, 1.0));
                    float scale=static_cast<float>(std::clamp(item.GetNamedNumber(L"scale",1.25),0.75,2.0));
                    if (!item.HasKey(L"scale") && std::abs(opacity-.88f)<.001f) opacity=1.f;
                    auto [w, h] = widgetDimensions(size);
                    auto cfg = namedObj(item, L"config");

                    auto it = windows.find(id);
                    if (it == windows.end()) {
                        auto ww = std::make_unique<WidgetWindow>();
                        ww->id = id;
                        ww->kind = kind;
                        ww->size = size;
                        ww->material = material;
                        ww->opacity = opacity;
                        ww->config = cfg;
                        ww->w = w;
                        ww->h = h;
                        ww->scale=scale;
                        ww->x=static_cast<int>(item.GetNamedNumber(L"x",24));
                        ww->y=static_cast<int>(item.GetNamedNumber(L"y",24));
                        placeWidget(*ww,occupied);
                        ww->hwnd = CreateWindowExW(
                            WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            L"DotIsle.DesktopWidget.Native", L"点屿小组件", WS_POPUP,
                            ww->x, ww->y, std::lround(ww->w*scale), std::lround(ww->h*scale),
                            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                        if (ww->hwnd) {
                            SetWindowLongPtrW(ww->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ww.get()));
                            SetWindowPos(ww->hwnd, HWND_BOTTOM, ww->x, ww->y, std::lround(ww->w*scale), std::lround(ww->h*scale),
                                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
                        }
                        it = windows.emplace(id, std::move(ww)).first;
                        forceRepaint = true;
                    } else {
                        if (it->second->kind != kind || it->second->size != size || it->second->w != w || it->second->h != h ||
                            it->second->scale!=scale || it->second->material != material || std::abs(it->second->opacity - opacity) > 0.001f) {
                            it->second->kind = kind;
                            it->second->size = size;
                            it->second->material = material;
                            it->second->opacity = opacity;
                            it->second->w = w;
                            it->second->h = h;
                            it->second->scale = scale;
                            forceRepaint = true;
                        }
                        it->second->config = cfg;
                    }
                    auto& widget=*it->second;
                    double revision=item.GetNamedNumber(L"revision",0);
                    forceRepaint |= widget.revision!=revision;
                    widget.revision=revision;
                    if (kind==L"hydration" || kind==L"waterGoal") {
                        auto water=namedObj(namedObj(parsedRoot,L"reminderPlugins"),L"hydration");
                        widget.waterGoal=static_cast<int>(reading(water,L"dailyGoalMl",2000));
                    }
                    widget.locked=item.GetNamedBoolean(L"locked",false);
                    if (kind==L"focus" || kind==L"pomodoro") widget.timer=activeTimer(parsedRoot);
                    if (!widget.dragging) placeWidget(widget,occupied);
                    occupied.push_back({widget.x,widget.y,widget.x+std::lround(w*scale),widget.y+std::lround(h*scale)});
                }
            }

            for (auto it = windows.begin(); it != windows.end();) {
                if (!alive.contains(it->first)) {
                    if (editor.widget==it->second.get() && editor.window) DestroyWindow(editor.window);
                    if (noiseOwner==it->first) toggleNoise(noiseOwner);
                    it = windows.erase(it);
                } else {
                    ++it;
                }
            }

            ULONGLONG nowMs = GetTickCount64();
            if ((forceRepaint || nowMs - lastPaintMs >= 1000) && wic && d2d && dw) {
                if (nowMs-lastPaintMs>=1000) {
                    auto sys=namedObj(parsedRoot,L"systemMetrics");
                    const wchar_t* keys[]={L"cpuPercent",L"memoryPercent",L"gpuPercent"};
                    for (size_t i=0; i<history.size(); ++i) {
                        auto& samples=history[i];
                        double value=reading(sys,keys[i]);
                        if (value<0) samples.clear();
                        else samples.push_back(static_cast<float>(value/100));
                        if (samples.size()>60) samples.erase(samples.begin());
                    }
                }
                lastPaintMs = nowMs;
                auto wdRoot = namedObj(parsedRoot, L"widgetData");
                for (auto& [id, ww] : windows) {
                    if (!ww->hwnd || (!forceRepaint && nowMs<ww->nextPaint)) continue;
                    const auto& kind=ww->kind;
                    const bool slow=kind==L"photoFrame" || kind==L"storage" || kind==L"note" || kind==L"quote" ||
                                    kind==L"appFolder" || kind==L"launcher" || kind==L"dropzone" || kind==L"cpuTemp";
                    ww->nextPaint=nowMs+(slow ? 15000 : 0);
                    WidgetRenderData rd;
                    rd.id = ww->id;
                    rd.kind = ww->kind;
                    rd.size = ww->size;
                    rd.material = ww->material;
                    rd.opacity = ww->opacity;
                    rd.snapshot = parsedRoot;
                    rd.config = ww->config;
                    if (wdRoot) rd.widgetData = namedObj(wdRoot, id.c_str());
                    GetLocalTime(&rd.now);
                    if (renderCardToBitmap(wic.Get(), d2d.Get(), fonts, ww->w, ww->h, rd, sharedPixels, nullptr, ww->scale)) {
                        ww->pluginButtons = kind == L"plugin" ? desktopPluginButtons(desktopPlugin(parsedRoot,safeField(rd.config,L"pluginId"))) : std::vector<ExtensionButton>{};
                        presentLayered(ww->hwnd, ww->x, ww->y, std::lround(ww->w*ww->scale), std::lround(ww->h*ww->scale), sharedPixels);
                    }
                }
            }
        };

        while (!g_stop.load(std::memory_order_acquire)) {
            syncWidgets(false);
            if (localWake) {
                MsgWaitForMultipleObjectsEx(1, &localWake, 500, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            } else {
                Sleep(100);
            }
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    g_stop.store(true, std::memory_order_release);
                    break;
                }
                if (editor.window && IsDialogMessageW(editor.window,&msg)) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        if (editor.window) DestroyWindow(editor.window);
        if (!noiseOwner.empty()) toggleNoise(noiseOwner);
        history={};
        windows.clear();
        parsedRoot = nullptr;
        dw.Reset();
        d2d.Reset();
        wic.Reset();
        return 0;
    } catch (...) {
        return -1;
    }
}

__declspec(dllexport) int32_t dotisle_desktop_verify(const uint8_t* path, size_t len) {
    try {
        std::wstring dir = utf8ToWide(path, len);
        if (dir.empty()) return 1;
        std::filesystem::create_directories(dir);
        static constexpr std::pair<const wchar_t*, const wchar_t*> kAll[]{
            {L"clock", L"small"}, {L"clock", L"medium"}, {L"calendar", L"small"}, {L"calendar", L"medium"},
            {L"todos", L"medium"}, {L"focus", L"small"}, {L"music", L"medium"}, {L"system", L"medium"},
            {L"note", L"medium"}, {L"anniversary", L"medium"}, {L"weather", L"medium"}, {L"today", L"medium"},
            {L"battery", L"medium"}, {L"storage", L"medium"}, {L"worldClock", L"medium"}, {L"launcher", L"medium"},
            {L"focusStats", L"medium"}, {L"wireless", L"medium"}, {L"schedule", L"medium"}, {L"screenTime", L"medium"},
            {L"analogClock", L"small"}, {L"activityRings", L"small"}, {L"quickDock", L"medium"}, {L"quote", L"medium"},
            {L"photoFrame", L"small"}, {L"dropzone", L"medium"}, {L"systemPro", L"medium"}, {L"appFolder", L"small"},
            {L"hydration", L"medium"}, {L"aiQuota", L"medium"}, {L"netSpeed", L"medium"}, {L"yearProgress", L"medium"},
            {L"pomodoro", L"medium"}, {L"habitTracker", L"medium"}, {L"volumeSlider", L"small"},
            {L"countdown", L"medium"}, {L"uptime", L"medium"}, {L"waterGoal", L"medium"}, {L"shortcuts", L"medium"},
            {L"cpuTemp", L"medium"}, {L"diskSpeed", L"medium"}, {L"clipboard", L"medium"}, {L"whiteNoise", L"medium"},
            {L"daylight", L"medium"}, {L"miniCalendar", L"medium"},
        };
        for (const auto& [kind, size] : kAll) {
            for (const wchar_t* mat : {L"solidLight", L"solidDark"}) {
                WidgetRenderData rd;
                rd.kind = kind;
                rd.size = size;
                rd.material = mat;
                GetLocalTime(&rd.now);
                auto [w, h] = widgetDimensions(size);
                std::vector<uint8_t> png;
                if (!renderPreviewPng(w, h, rd, png) || png.empty()) return 2;
                auto outPath = std::filesystem::path(dir) / (std::wstring(kind) + L"_" + size + L"_" + mat + L".png");
                FILE* fp = nullptr;
                if (_wfopen_s(&fp, outPath.c_str(), L"wb") != 0 || !fp) return 3;
                fwrite(png.data(), 1, png.size(), fp);
                fclose(fp);
            }
        }
        return 0;
    } catch (...) {
        return 4;
    }
}

} // extern "C"
