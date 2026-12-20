#include "widget_grid.h"
#include "widget_target_security.h"
#include "quota_logos.h"
#include "store.h"
#include "i18n.h"
#include "uia_focus.h"
#include "accessible_palette.h"
#include "classic_widget_layout.h"
#include "ole_dnd.h"
#include <ole2.h>
#include "single_pointer.h"
#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "layered_window.h"
#include "squircle.h"
#include "utf8_util.h"
#include "widget_render_cache.h"
#include "a11y_policy.h"
#include "widget_interaction.h"
#include "widget_i18n.h"
#include "widget_popover.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <initializer_list>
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
#include <dwmapi.h>
#include <imm.h>
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "imm32.lib")

namespace {
using Microsoft::WRL::ComPtr;
using namespace island;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kOuterRadius = 24.f;
constexpr float kCouiOuterRadius = island::accessible::CouiWidgetMetrics::kOuterRadius;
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
constexpr uint32_t kCyanLight = 0x32ade6u;
constexpr uint32_t kCyanDark = 0x64d2ffu;
constexpr uint32_t kPinkLight = 0xff2d55u;
constexpr uint32_t kPinkDark = 0xff375fu;
constexpr uint32_t kYellow = 0xffd60au;

// Accessible semantic colors are defined in island::accessible::WidgetTokens (accessible_palette.h).
std::mutex g_hcMutex;
island::accessible::HighContrastPalette g_highContrast{};
std::atomic<bool> g_hcRepaintNeeded{false};

island::accessible::HighContrastPalette refreshWidgetHighContrast() {
    auto hc = island::accessible::refreshHighContrastCache();
    island::a11y::refreshSystemFocusRingStyle();
    std::lock_guard lk(g_hcMutex);
    g_highContrast = hc;
    return hc;
}

island::accessible::HighContrastPalette currentWidgetHighContrast() {
    std::lock_guard lk(g_hcMutex);
    return g_highContrast;
}

std::atomic<bool> g_stop{false};
std::mutex g_snapMutex;
std::string g_lastSnapshot;
std::atomic<uint64_t> g_snapVersion{0};
std::mutex g_wakeMutex;
HANDLE g_wakeEvent = nullptr;
std::once_flag g_i18nInitOnce;

void ensureI18nInitialized() {
    std::call_once(g_i18nInitOnce, []() {
        std::filesystem::path baseDir;
        HMODULE mod = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&ensureI18nInitialized), &mod) &&
            mod) {
            wchar_t dllPath[32768]{};
            if (GetModuleFileNameW(mod, dllPath, ARRAYSIZE(dllPath)) > 0) {
                baseDir = std::filesystem::path(dllPath).parent_path();
            }
        }
        island::i18n::init(baseDir, "auto");
    });
}

bool syncLocaleFromSnapshot(const Object& snap) {
    ensureI18nInitialized();
    if (!snap) return false;
    std::wstring lang;
    if (snap.HasKey(L"language") && snap.Lookup(L"language").ValueType() == JsonValueType::String) {
        lang = std::wstring(snap.GetNamedString(L"language"));
    }
    if (lang.empty() && snap.HasKey(L"settings") && snap.Lookup(L"settings").ValueType() == JsonValueType::Object) {
        auto settings = snap.GetNamedObject(L"settings");
        if (settings.HasKey(L"Language") && settings.Lookup(L"Language").ValueType() == JsonValueType::String) {
            lang = std::wstring(settings.GetNamedString(L"Language"));
        }
    }
    if (lang.empty() && snap.HasKey(L"resolvedLanguage") &&
        snap.Lookup(L"resolvedLanguage").ValueType() == JsonValueType::String) {
        lang = std::wstring(snap.GetNamedString(L"resolvedLanguage"));
    }
    if (lang.empty()) return false;
    const std::string before = island::i18n::currentLocale();
    island::i18n::setLanguage(island::i18n::wideToUtf8(lang));
    return island::i18n::currentLocale() != before;
}

#include <roapi.h>
#pragma comment(lib, "runtimeobject.lib")

// RAII 保证 RoInitialize(RO_INIT_SINGLETHREADED) 同时初始化 COM STA 与 WinRT 运行时，
// 防止消息泵卸载 Windows.Data.Json.dll 导致 C++/WinRT factory_cache 悬空触发 0xC0000005，
// 并在所有 COM / WinRT 对象析构之后再清理工厂缓存并 RoUninitialize()。
struct CoScopeGuard {
    HRESULT hr = E_FAIL;
    HRESULT oleHr = E_FAIL;
    bool useRo = false;
    explicit CoScopeGuard(DWORD coinit = COINIT_APARTMENTTHREADED, bool enableOle = false) noexcept {
        hr = RoInitialize(RO_INIT_SINGLETHREADED);
        if (SUCCEEDED(hr)) {
            useRo = true;
        } else {
            hr = CoInitializeEx(nullptr, coinit);
        }
        if (enableOle) {
            oleHr = OleInitialize(nullptr);
        }
    }
    ~CoScopeGuard() noexcept {
        if (SUCCEEDED(oleHr)) {
            OleUninitialize();
        }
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

ptrdiff_t writeOut(const void* src, size_t len, uint8_t* out, size_t cap) {
    if (!out || len > cap) return -static_cast<ptrdiff_t>(len);
    if (len > 0) std::memcpy(out, src, len);
    return static_cast<ptrdiff_t>(len);
}

// Keep the size choices in sync with widgetSizeOptions in the control center.
bool supportsLargeWidget(std::wstring_view kind) {
    return kind == L"clock" || kind == L"calendar" || kind == L"weather" || kind == L"music" || kind == L"system" ||
           kind == L"systemPro" || kind == L"todos" || kind == L"note" || kind == L"worldClock" || kind == L"aiQuota" ||
           kind == L"photoFrame" || kind == L"appFolder" || kind == L"plugin";
}

void resolveWidgetSize(std::wstring_view kind, std::wstring& size) {
    if (size == L"large" || size == L"4x4" || size == L"Large") size = supportsLargeWidget(kind) ? L"large" : L"medium";
}

std::pair<UINT, UINT> widgetDimensions(std::wstring_view size) {
    using widget_grid::extent;
    if (size == L"1x1") return {extent(1), extent(1)};
    if (size == L"2x1") return {extent(2), extent(1)};
    if (size == L"1x2") return {extent(1), extent(2)};
    if (size == L"4x1") return {extent(4), extent(1)};
    if (size == L"medium" || size == L"Medium" || size == L"4x2") return {extent(4), extent(2)};
    if (size == L"large" || size == L"Large" || size == L"4x4") return {extent(4), extent(4)};
    return {extent(2), extent(2)};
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

// Rule 2: WCAG 2.2 AA & High Contrast Design Tokens (shared via accessible_palette.h)
using AppleTokens = island::accessible::WidgetTokens;

struct TodoTarget {
    Box box;
    Text id;
};

struct WidgetHoverTarget {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;
    float cornerRadius = 8.f;
    bool isMenuButton = false;

    bool valid() const noexcept { return width > 0.f && height > 0.f; }
};

struct WidgetRenderData {
    Text previousClock;
    float tickMix = 1.f;
    std::vector<TodoTarget>* todoTargets = nullptr;
    std::wstring kind;
    std::wstring size;
    std::wstring id;
    std::wstring material = L"solidDark";
    float opacity = 1.0f;
    SYSTEMTIME now{};
    Object snapshot{nullptr};
    Object config{nullptr};
    Object widgetData{nullptr};
    bool dropHover = false;
    WidgetHoverTarget hoverTarget{};
    float hoverMix = 0.f;
    float pressMix = 0.f;
    float pressScale = 1.f;
};

AppleTokens tokensFor(const WidgetRenderData& d) {
    const auto theme = island::accessible::parseWidgetTheme(d.material, true);
    return island::accessible::widgetTokens(theme, d.opacity, currentWidgetHighContrast());
}

ComPtr<ID2D1PathGeometry> makeSquircle(ID2D1Factory* d2d, const D2D1_RECT_F& rect, float radius) {
    return dotisle::geometry::createD2DSquircle<ComPtr<ID2D1PathGeometry>>(d2d, rect, radius, 1.24f);
}

ComPtr<ID2D1StrokeStyle> roundStroke(ID2D1Factory* d2d) {
    ComPtr<ID2D1StrokeStyle> style;
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                  D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    d2d->CreateStrokeStyle(sp, nullptr, 0, &style);
    return style;
}

// Pattern 2: Squircle Perimeter Scale Algorithm (Archetype B)
// 在正方形区域内沿 pad=7, R=33 的 9 段顺时针轮廓均匀采样 N 个刻度（15 的倍数加长加粗）
void drawSquircleTicks(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x0, float y0,
                       float side, int activeCount, int totalTicks, uint32_t activeRgb, uint32_t minorRgb,
                       float minorAlpha) {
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
            px = x0 + side * 0.5f + d;
            py = y0 + pad;
            nx = 0.f;
            ny = 1.f;
        } else if ((d -= halfTop) < qArc) {
            float a = -kPi * 0.5f + (d / r);
            px = cxR + std::cos(a) * r;
            py = cyT + std::sin(a) * r;
            nx = -std::cos(a);
            ny = -std::sin(a);
        } else if ((d -= qArc) < straight) {
            px = x0 + side - pad;
            py = cyT + d;
            nx = -1.f;
            ny = 0.f;
        } else if ((d -= straight) < qArc) {
            float a = d / r;
            px = cxR + std::cos(a) * r;
            py = cyB + std::sin(a) * r;
            nx = -std::cos(a);
            ny = -std::sin(a);
        } else if ((d -= qArc) < straight) {
            px = cxR - d;
            py = y0 + side - pad;
            nx = 0.f;
            ny = -1.f;
        } else if ((d -= straight) < qArc) {
            float a = kPi * 0.5f + (d / r);
            px = cxL + std::cos(a) * r;
            py = cyB + std::sin(a) * r;
            nx = -std::cos(a);
            ny = -std::sin(a);
        } else if ((d -= qArc) < straight) {
            px = x0 + pad;
            py = cyB - d;
            nx = 1.f;
            ny = 0.f;
        } else if ((d -= straight) < qArc) {
            float a = kPi + (d / r);
            px = cxL + std::cos(a) * r;
            py = cyT + std::sin(a) * r;
            nx = -std::cos(a);
            ny = -std::sin(a);
        } else {
            d -= qArc;
            px = cxL + d;
            py = y0 + pad;
            nx = 0.f;
            ny = 1.f;
        }

        const bool cardinal = (i % 15 == 0);
        const bool major = (i % 5 == 0);
        const float tickLen = (cardinal ? 8.5f : (major ? 6.5f : 5.0f)) * scale;
        const float strokeW = (cardinal ? 2.1f : (major ? 1.5f : 1.2f)) * scale;
        const bool isActive = (i < activeCount);
        brush->SetColor(D2D1::ColorF(isActive ? activeRgb : minorRgb,
                                     isActive ? 1.f : (cardinal ? std::min(1.f, minorAlpha * 1.9f) : minorAlpha)));
        rt->DrawLine(D2D1::Point2F(px, py), D2D1::Point2F(px + nx * tickLen, py + ny * tickLen), brush, strokeW,
                     cap.Get());
    }
}

// Pattern 3: Circular Progress Ring with Optional Top Notch (Archetype D)
void drawProgressRing(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy,
                      float r, float thickness, float fraction, uint32_t trackRgb, float trackAlpha, uint32_t fillRgb,
                      float topNotchDeg = 0.f) {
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
        sink->BeginFigure(D2D1::Point2F(cx + std::cos(startRad) * r, cy + std::sin(startRad) * r),
                          D2D1_FIGURE_BEGIN_HOLLOW);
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
void drawSparkline(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x, float y, float w,
                   float h, const std::vector<float>& vals, uint32_t rgb) {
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

// 4px 比例范围胶囊条 (Rule 6)；在 ColorOS 17 (COUI) 主题下自动升级为 COUI 17 粗胶囊进度条（最高 18px，纯色轨道 + 连续填充，无末端圆点）
void drawRangeBar(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x, float y, float w, float h,
                  float startFrac, float endFrac, const AppleTokens& tk, uint32_t fillRgb) {
    if (tk.coui) {
        using M = island::accessible::CouiWidgetMetrics;
        const float th = std::clamp(h, M::kCompactProgressHeight, M::kProgressHeight);
        const float ty = y + (h - th) * 0.5f;
        const float r = th * 0.5f;
        brush->SetColor(D2D1::ColorF(tk.sliderTrack, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, ty, x + w, ty + th), r, r), brush);
        const float s = std::clamp(startFrac, 0.f, 1.f);
        const float e = std::clamp(endFrac, s, 1.f);
        if (e > s) {
            const float fillW = std::max(th, w * (e - s));
            const float fx = std::min(x + w - fillW, x + w * s);
            const uint32_t activeRgb = (fillRgb == tk.accent || fillRgb == tk.blue) ? tk.sliderFill : fillRgb;
            brush->SetColor(D2D1::ColorF(activeRgb, 1.f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(fx, ty, fx + fillW, ty + th), r, r), brush);
        }
        return;
    }
    const float r = h * 0.5f;
    brush->SetColor(D2D1::ColorF(tk.trackBg, tk.trackBgAlpha));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush);
    float s = std::clamp(startFrac, 0.f, 1.f);
    float e = std::clamp(endFrac, s, 1.f);
    if (e <= s) return;
    float fillW = std::max(h, w * (e - s));
    float fx = std::min(x + w - fillW, x + w * s);
    brush->SetColor(D2D1::ColorF(fillRgb, 1.f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(fx, y, fx + fillW, y + h), r, r), brush);
}

void drawDivider(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x0, float x1, float y,
                 const AppleTokens& tk) {
    brush->SetColor(D2D1::ColorF(tk.divider, tk.dividerAlpha));
    rt->DrawLine(D2D1::Point2F(x0, y), D2D1::Point2F(x1, y), brush, 1.f);
}

// 简洁的 16px 单色几何图标绘制器，避免 Emoji 破坏苹果极简视觉一致性
void drawGlyph(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, std::wstring_view name, float cx,
               float cy, float size, uint32_t rgb, float alpha = 1.f) {
    brush->SetColor(D2D1::ColorF(rgb, alpha));
    auto cap = roundStroke(d2d);
    const float r = size * 0.5f;
    if (name == L"cpu") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.65f, cy - r * 0.65f, cx + r * 0.65f, cy + r * 0.65f), 2.5f, 2.5f),
            brush, 1.5f);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.28f, cy - r * 0.28f, cx + r * 0.28f, cy + r * 0.28f), 1.f, 1.f),
            brush);
    } else if (name == L"ram") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.85f, cy - r * 0.45f, cx + r * 0.85f, cy + r * 0.45f), 2.f, 2.f),
            brush, 1.5f);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.35f, cy - r * 0.15f), D2D1::Point2F(cx - r * 0.35f, cy + r * 0.15f),
                     brush, 1.5f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.35f, cy - r * 0.15f), D2D1::Point2F(cx + r * 0.35f, cy + r * 0.15f),
                     brush, 1.5f, cap.Get());
    } else if (name == L"gpu") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.85f, cy - r * 0.55f, cx + r * 0.85f, cy + r * 0.55f), 2.5f, 2.5f),
            brush, 1.5f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.3f, cy), r * 0.24f, r * 0.24f), brush, 1.3f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.3f, cy), r * 0.24f, r * 0.24f), brush, 1.3f);
    } else if (name == L"disk") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.80f, cy - r * 0.50f, cx + r * 0.80f, cy + r * 0.50f), 3.f, 3.f),
            brush, 1.5f);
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
                                             D2D1::Point2F(cx + r * 0.65f, cy + r * 0.85f),
                                             D2D1::Point2F(cx, cy + r * 0.85f)));
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx - r * 0.65f, cy + r * 0.85f),
                                             D2D1::Point2F(cx - r * 0.72f, cy + r * 0.05f),
                                             D2D1::Point2F(cx, cy - r * 0.85f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"note") {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.25f, cy + r * 0.42f), r * 0.30f, r * 0.22f), brush);
        rt->DrawLine(D2D1::Point2F(cx + r * 0.02f, cy + r * 0.40f), D2D1::Point2F(cx + r * 0.02f, cy - r * 0.65f),
                     brush, 1.8f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.02f, cy - r * 0.65f), D2D1::Point2F(cx + r * 0.55f, cy - r * 0.42f),
                     brush, 2.2f, cap.Get());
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
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.45f, cy - r * 0.55f, cx - r * 0.14f, cy + r * 0.55f), 1.5f, 1.5f),
            brush);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx + r * 0.14f, cy - r * 0.55f, cx + r * 0.45f, cy + r * 0.55f), 1.5f, 1.5f),
            brush);
    } else if (name == L"folder") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.8f, cy - r * 0.5f, cx + r * 0.8f, cy + r * 0.6f), 2.5f, 2.5f),
            brush, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.75f, cy - r * 0.5f), D2D1::Point2F(cx - r * 0.15f, cy - r * 0.5f), brush,
                     2.2f, cap.Get());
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
        rt->DrawLine(D2D1::Point2F(cx + r * 0.42f, cy - r * 0.30f), D2D1::Point2F(cx + r * 0.42f, cy + r * 0.30f),
                     brush, 1.6f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.72f, cy - r * 0.52f), D2D1::Point2F(cx + r * 0.72f, cy + r * 0.52f),
                     brush, 1.6f, cap.Get());
    } else if (name == L"sun") {
        // 极简矢量亮度太阳图标
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.36f, r * 0.36f), brush);
        for (int i = 0; i < 8; ++i) {
            float a = static_cast<float>(i) * kPi * 0.25f;
            rt->DrawLine(D2D1::Point2F(cx + std::cos(a) * r * 0.56f, cy + std::sin(a) * r * 0.56f),
                         D2D1::Point2F(cx + std::cos(a) * r * 0.84f, cy + std::sin(a) * r * 0.84f), brush, 1.5f,
                         cap.Get());
        }
    } else if (name == L"lock") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.55f, cy - r * 0.08f, cx + r * 0.55f, cy + r * 0.72f), 2.5f, 2.5f),
            brush, 1.6f);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - r * 0.36f), r * 0.34f, r * 0.34f), brush, 1.6f);
    } else if (name == L"headphones") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx - r * 0.72f, cy + r * 0.15f), D2D1_FIGURE_BEGIN_HOLLOW);
            D2D1_ARC_SEGMENT arc{};
            arc.point = D2D1::Point2F(cx + r * 0.72f, cy + r * 0.15f);
            arc.size = D2D1::SizeF(r * 0.72f, r * 0.76f);
            arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            arc.arcSize = D2D1_ARC_SIZE_SMALL;
            s->AddArc(arc);
            s->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(s->Close())) rt->DrawGeometry(g.Get(), brush, 1.7f, cap.Get());
        }
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.86f, cy + r * 0.05f, cx - r * 0.44f, cy + r * 0.72f), 2.2f, 2.2f),
            brush);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx + r * 0.44f, cy + r * 0.05f, cx + r * 0.86f, cy + r * 0.72f), 2.2f, 2.2f),
            brush);
    } else if (name == L"mouse") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.48f, cy - r * 0.76f, cx + r * 0.48f, cy + r * 0.76f), r * 0.48f,
                              r * 0.48f),
            brush, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx, cy - r * 0.44f), D2D1::Point2F(cx, cy - r * 0.12f), brush, 1.8f, cap.Get());
    } else if (name == L"keyboard") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.88f, cy - r * 0.48f, cx + r * 0.88f, cy + r * 0.48f), 2.5f, 2.5f),
            brush, 1.5f);
        for (int col = -2; col <= 2; ++col) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + col * r * 0.28f, cy - r * 0.14f), 1.1f, 1.1f), brush);
        }
        rt->DrawLine(D2D1::Point2F(cx - r * 0.42f, cy + r * 0.18f), D2D1::Point2F(cx + r * 0.42f, cy + r * 0.18f),
                     brush, 1.5f, cap.Get());
    } else if (name == L"laptop") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.72f, cy - r * 0.54f, cx + r * 0.72f, cy + r * 0.34f), 2.f, 2.f),
            brush, 1.5f);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.90f, cy + r * 0.56f), D2D1::Point2F(cx + r * 0.90f, cy + r * 0.56f),
                     brush, 1.8f, cap.Get());
    } else if (name == L"cloud" || name == L"rain") {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.34f, cy + r * 0.08f), r * 0.38f, r * 0.34f), brush);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.32f, cy + r * 0.12f), r * 0.34f, r * 0.30f), brush);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.02f, cy - r * 0.18f), r * 0.42f, r * 0.38f), brush);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.58f, cy + r * 0.04f, cx + r * 0.58f, cy + r * 0.42f), r * 0.18f,
                              r * 0.18f),
            brush);
        if (name == L"rain") {
            for (int i = -1; i <= 1; ++i) {
                float rx = cx + i * r * 0.36f;
                rt->DrawLine(D2D1::Point2F(rx, cy + r * 0.56f), D2D1::Point2F(rx - r * 0.12f, cy + r * 0.88f), brush,
                             1.5f, cap.Get());
            }
        }
    } else if (name == L"moon") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx + r * 0.18f, cy - r * 0.72f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx - r * 0.78f, cy - r * 0.56f),
                                             D2D1::Point2F(cx - r * 0.76f, cy + r * 0.76f),
                                             D2D1::Point2F(cx + r * 0.56f, cy + r * 0.58f)));
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx - r * 0.18f, cy + r * 0.52f),
                                             D2D1::Point2F(cx - r * 0.24f, cy - r * 0.34f),
                                             D2D1::Point2F(cx + r * 0.18f, cy - r * 0.72f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"heart") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx, cy + r * 0.76f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx - r * 0.95f, cy + r * 0.18f),
                                             D2D1::Point2F(cx - r * 0.82f, cy - r * 0.78f),
                                             D2D1::Point2F(cx, cy - r * 0.22f)));
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx + r * 0.82f, cy - r * 0.78f),
                                             D2D1::Point2F(cx + r * 0.95f, cy + r * 0.18f),
                                             D2D1::Point2F(cx, cy + r * 0.76f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"flag") {
        rt->DrawLine(D2D1::Point2F(cx - r * 0.42f, cy - r * 0.75f), D2D1::Point2F(cx - r * 0.42f, cy + r * 0.75f),
                     brush, 1.8f, cap.Get());
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx - r * 0.42f, cy - r * 0.72f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(D2D1::Point2F(cx + r * 0.65f, cy - r * 0.34f));
            s->AddLine(D2D1::Point2F(cx - r * 0.42f, cy + r * 0.08f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"wifi") {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + r * 0.56f), r * 0.15f, r * 0.15f), brush);
        for (int ring = 1; ring <= 2; ++ring) {
            float rr = r * (0.34f * static_cast<float>(ring) + 0.12f);
            ComPtr<ID2D1PathGeometry> g;
            ComPtr<ID2D1GeometrySink> s;
            if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
                float a0 = -kPi * 0.78f, a1 = -kPi * 0.22f;
                float by = cy + r * 0.56f;
                s->BeginFigure(D2D1::Point2F(cx + std::cos(a0) * rr, by + std::sin(a0) * rr), D2D1_FIGURE_BEGIN_HOLLOW);
                D2D1_ARC_SEGMENT arc{};
                arc.point = D2D1::Point2F(cx + std::cos(a1) * rr, by + std::sin(a1) * rr);
                arc.size = D2D1::SizeF(rr, rr);
                arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
                arc.arcSize = D2D1_ARC_SIZE_SMALL;
                s->AddArc(arc);
                s->EndFigure(D2D1_FIGURE_END_OPEN);
                if (SUCCEEDED(s->Close())) rt->DrawGeometry(g.Get(), brush, 1.7f, cap.Get());
            }
        }
    } else if (name == L"bluetooth") {
        rt->DrawLine(D2D1::Point2F(cx, cy - r * 0.78f), D2D1::Point2F(cx, cy + r * 0.78f), brush, 1.6f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx, cy - r * 0.78f), D2D1::Point2F(cx + r * 0.50f, cy - r * 0.34f), brush, 1.6f,
                     cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.50f, cy - r * 0.34f), D2D1::Point2F(cx - r * 0.46f, cy + r * 0.36f),
                     brush, 1.6f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx, cy + r * 0.78f), D2D1::Point2F(cx + r * 0.50f, cy + r * 0.34f), brush, 1.6f,
                     cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.50f, cy + r * 0.34f), D2D1::Point2F(cx - r * 0.46f, cy - r * 0.36f),
                     brush, 1.6f, cap.Get());
    } else if (name == L"spark") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx, cy - r * 0.85f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddQuadraticBezier(
                D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + r * 0.85f, cy)));
            s->AddQuadraticBezier(
                D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy), D2D1::Point2F(cx, cy + r * 0.85f)));
            s->AddQuadraticBezier(
                D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy), D2D1::Point2F(cx - r * 0.85f, cy)));
            s->AddQuadraticBezier(
                D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy), D2D1::Point2F(cx, cy - r * 0.85f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"clipboard") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.62f, cy - r * 0.54f, cx + r * 0.62f, cy + r * 0.78f), 2.5f, 2.5f),
            brush, 1.5f);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.30f, cy - r * 0.74f, cx + r * 0.30f, cy - r * 0.38f), 2.f, 2.f),
            brush);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.30f, cy + r * 0.06f), D2D1::Point2F(cx + r * 0.30f, cy + r * 0.06f),
                     brush, 1.4f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - r * 0.30f, cy + r * 0.36f), D2D1::Point2F(cx + r * 0.16f, cy + r * 0.36f),
                     brush, 1.4f, cap.Get());
    } else if (name == L"photo") {
        rt->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.82f, cy - r * 0.64f, cx + r * 0.82f, cy + r * 0.64f), 3.f, 3.f),
            brush, 1.5f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.36f, cy - r * 0.24f), r * 0.14f, r * 0.14f), brush);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.56f, cy + r * 0.44f), D2D1::Point2F(cx - r * 0.04f, cy - r * 0.04f),
                     brush, 1.5f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - r * 0.04f, cy - r * 0.04f), D2D1::Point2F(cx + r * 0.26f, cy + r * 0.22f),
                     brush, 1.5f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.16f, cy + r * 0.14f), D2D1::Point2F(cx + r * 0.54f, cy - r * 0.16f),
                     brush, 1.5f, cap.Get());
    } else if (name == L"capture") {
        const float d = r * 0.72f, k = r * 0.32f;
        rt->DrawLine(D2D1::Point2F(cx - d, cy - d + k), D2D1::Point2F(cx - d, cy - d), brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - d, cy - d), D2D1::Point2F(cx - d + k, cy - d), brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + d - k, cy - d), D2D1::Point2F(cx + d, cy - d), brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + d, cy - d), D2D1::Point2F(cx + d, cy - d + k), brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - d, cy + d - k), D2D1::Point2F(cx - d, cy + d), brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - d, cy + d), D2D1::Point2F(cx - d + k, cy + d), brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + d - k, cy + d), D2D1::Point2F(cx + d, cy + d), brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + d, cy + d), D2D1::Point2F(cx + d, cy + d - k), brush, 1.7f, cap.Get());
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.20f, r * 0.20f), brush);
    } else if (name == L"power") {
        rt->DrawLine(D2D1::Point2F(cx, cy - r * 0.78f), D2D1::Point2F(cx, cy - r * 0.08f), brush, 1.8f, cap.Get());
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            float a0 = -kPi * 0.30f, a1 = kPi * 1.30f, rr = r * 0.64f;
            s->BeginFigure(D2D1::Point2F(cx + std::cos(a0) * rr, cy + std::sin(a0) * rr), D2D1_FIGURE_BEGIN_HOLLOW);
            D2D1_ARC_SEGMENT arc{};
            arc.point = D2D1::Point2F(cx + std::cos(a1) * rr, cy + std::sin(a1) * rr);
            arc.size = D2D1::SizeF(rr, rr);
            arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            arc.arcSize = D2D1_ARC_SIZE_LARGE;
            s->AddArc(arc);
            s->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(s->Close())) rt->DrawGeometry(g.Get(), brush, 1.7f, cap.Get());
        }
    } else if (name == L"grid") {
        const float b = r * 0.34f, g = r * 0.14f;
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - g - b * 2, cy - g - b * 2, cx - g, cy - g), 2.f, 2.f), brush);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx + g, cy - g - b * 2, cx + g + b * 2, cy - g), 2.f, 2.f), brush);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - g - b * 2, cy + g, cx - g, cy + g + b * 2), 2.f, 2.f), brush);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx + g, cy + g, cx + g + b * 2, cy + g + b * 2), 2.f, 2.f), brush);
    } else if (name == L"check") {
        rt->DrawLine(D2D1::Point2F(cx - r * 0.54f, cy + r * 0.04f), D2D1::Point2F(cx - r * 0.12f, cy + r * 0.48f),
                     brush, 2.0f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - r * 0.12f, cy + r * 0.48f), D2D1::Point2F(cx + r * 0.58f, cy - r * 0.44f),
                     brush, 2.0f, cap.Get());
    } else if (name == L"arrowDown" || name == L"arrowUp") {
        float dir = (name == L"arrowDown") ? 1.f : -1.f;
        rt->DrawLine(D2D1::Point2F(cx, cy - r * 0.65f * dir), D2D1::Point2F(cx, cy + r * 0.62f * dir), brush, 1.7f,
                     cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - r * 0.42f, cy + r * 0.22f * dir), D2D1::Point2F(cx, cy + r * 0.65f * dir),
                     brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.42f, cy + r * 0.22f * dir), D2D1::Point2F(cx, cy + r * 0.65f * dir),
                     brush, 1.7f, cap.Get());
    } else {
        // 默认耳机/设备圆点
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.62f, r * 0.62f), brush, 1.6f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.22f, r * 0.22f), brush);
    }
}

const wchar_t* deviceGlyphForName(std::wstring_view name) {
    std::wstring low(name);
    std::ranges::transform(low, low.begin(), [](wchar_t ch) { return std::towlower(ch); });
    const std::wstring icon = island::widget_i18n::classifyDeviceIcon(low);
    if (icon == L"earbuds") return L"headphones";
    if (icon == L"mouse") return L"mouse";
    if (icon == L"keyboard") return L"keyboard";
    if (icon == L"laptop") return L"laptop";
    return L"dev";
}

void drawDashedRoundedRect(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                           const D2D1_RECT_F& rect, float r, uint32_t rgb, float alpha, float strokeW = 1.4f) {
    ComPtr<ID2D1StrokeStyle> dashStyle;
    D2D1_STROKE_STYLE_PROPERTIES sp =
        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                    D2D1_LINE_JOIN_ROUND, 10.f, D2D1_DASH_STYLE_DASH, 0.f);
    d2d->CreateStrokeStyle(sp, nullptr, 0, &dashStyle);
    brush->SetColor(D2D1::ColorF(rgb, alpha));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, r, r), brush, strokeW, dashStyle.Get());
}

// 温度热力开放弧形仪表（含三角函数精准落点指示球）
void drawThermalArc(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy, float r,
                    float thickness, float fraction, const AppleTokens& tk, uint32_t fillRgb) {
    auto cap = roundStroke(d2d);
    const float startDeg = 145.f;
    const float sweepDeg = 250.f;
    const float startRad = startDeg * kPi / 180.f;
    const float totalRad = sweepDeg * kPi / 180.f;
    auto strokeArc = [&](float a0, float sweep, uint32_t rgb, float alpha) {
        if (sweep <= 0.01f) return;
        const float a1 = a0 + sweep;
        ComPtr<ID2D1PathGeometry> geo;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(d2d->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) return;
        sink->BeginFigure(D2D1::Point2F(cx + std::cos(a0) * r, cy + std::sin(a0) * r), D2D1_FIGURE_BEGIN_HOLLOW);
        D2D1_ARC_SEGMENT arc{};
        arc.point = D2D1::Point2F(cx + std::cos(a1) * r, cy + std::sin(a1) * r);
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
    strokeArc(startRad, totalRad, tk.trackBg, tk.trackBgAlpha);
    float f = std::clamp(fraction, 0.f, 1.f);
    strokeArc(startRad, totalRad * f, fillRgb, 1.f);
    // 严格落在弧线轨迹上的圆形指针点
    const float dotAng = startRad + totalRad * f;
    const float dx = cx + std::cos(dotAng) * r;
    const float dy = cy + std::sin(dotAng) * r;
    brush->SetColor(D2D1::ColorF(tk.cardBg, 1.f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), thickness * 0.85f, thickness * 0.85f), brush);
    brush->SetColor(D2D1::ColorF(fillRgb, 1.f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dx, dy), thickness * 0.56f, thickness * 0.56f), brush);
}

// 双裁切地平线正弦波（日出/日落轨迹微可视化）
void drawHorizonWave(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x, float y, float w,
                     float h, float sunFrac, const AppleTokens& tk) {
    const float hy = y + h * 0.58f;
    const float amp = h * 0.36f;
    drawDivider(rt, brush, x, x + w, hy, tk);
    auto cap = roundStroke(d2d);
    constexpr int kSteps = 32;
    auto waveY = [&](float t) { return hy - std::sin(t * 2.f * kPi - kPi * 0.5f) * amp; };
    for (int i = 0; i < kSteps; ++i) {
        float t0 = static_cast<float>(i) / static_cast<float>(kSteps);
        float t1 = static_cast<float>(i + 1) / static_cast<float>(kSteps);
        float x0 = x + w * t0, y0 = waveY(t0);
        float x1 = x + w * t1, y1 = waveY(t1);
        bool above = (y0 + y1) * 0.5f <= hy;
        brush->SetColor(D2D1::ColorF(above ? tk.amber : tk.textSecondary, above ? 1.f : tk.textSecondaryAlpha * 0.45f));
        rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush, above ? 2.2f : 1.4f, cap.Get());
    }
    float sf = std::clamp(sunFrac, 0.08f, 0.92f);
    float sx = x + w * sf;
    float sy = waveY(sf);
    bool isDay = sy <= hy;
    uint32_t dotCol = isDay ? tk.amber : tk.blue;
    brush->SetColor(D2D1::ColorF(dotCol, 0.24f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), 7.5f, 7.5f), brush);
    brush->SetColor(D2D1::ColorF(dotCol, 1.f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), 3.8f, 3.8f), brush);
}

// 迷你模拟表盘（世界时钟昼夜双色表盘）
void drawMiniAnalogDial(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float cx, float cy,
                        float r, int hour, int minute, bool isDay, const AppleTokens& tk) {
    uint32_t faceRgb = isDay ? (tk.light ? 0xf2f2f7u : 0xf2f2f7u) : 0x2c2c2eu;
    uint32_t handRgb = isDay ? 0x1c1c1eu : 0xffffffu;
    uint32_t tickRgb = isDay ? 0x8e8e93u : 0x8e8e93u;
    brush->SetColor(D2D1::ColorF(faceRgb, 1.f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush);
    brush->SetColor(D2D1::ColorF(tk.border, tk.borderAlpha * 1.5f));
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush, 1.f);
    auto cap = roundStroke(d2d);
    for (int i = 0; i < 12; ++i) {
        float a = static_cast<float>(i) * kPi / 6.f;
        float len = (i % 3 == 0) ? 4.2f : 2.6f;
        brush->SetColor(D2D1::ColorF(tickRgb, (i % 3 == 0) ? 0.85f : 0.45f));
        rt->DrawLine(D2D1::Point2F(cx + std::sin(a) * (r - 2.5f), cy - std::cos(a) * (r - 2.5f)),
                     D2D1::Point2F(cx + std::sin(a) * (r - 2.5f - len), cy - std::cos(a) * (r - 2.5f - len)), brush,
                     (i % 3 == 0) ? 1.4f : 1.0f, cap.Get());
    }
    float hAng = ((hour % 12) + minute / 60.f) * kPi / 6.f;
    float mAng = minute * kPi / 30.f;
    brush->SetColor(D2D1::ColorF(handRgb, 1.f));
    rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + std::sin(hAng) * r * 0.50f, cy - std::cos(hAng) * r * 0.50f),
                 brush, 2.2f, cap.Get());
    rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + std::sin(mAng) * r * 0.76f, cy - std::cos(mAng) * r * 0.76f),
                 brush, 1.5f, cap.Get());
    brush->SetColor(D2D1::ColorF(tk.red, 1.f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.2f, 2.2f), brush);
}

struct TextKit {
    IDWriteFactory* dw = nullptr;
    ComPtr<IDWriteFontCollection1> customFonts;
    bool hasNotoSC = false;
    bool hasGoogleSans = false;

    explicit TextKit(IDWriteFactory* factory) : dw(factory) {
        customFonts = loadBundledFonts(factory, hasNotoSC, hasGoogleSans);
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
            if (wcscmp(name, L"NotoSansSC.ttf") == 0)
                outNoto = true;
            else
                outGoogle = true;
        }
        if (added == 0) return nullptr;
        ComPtr<IDWriteFontSet> fontSet;
        ComPtr<IDWriteFontCollection1> col;
        if (FAILED(builder->CreateFontSet(&fontSet)) ||
            FAILED(dw3->CreateFontCollectionFromFontSet(fontSet.Get(), &col))) {
            return nullptr;
        }
        return col;
    }

    ComPtr<IDWriteTextFormat> clockFont(float size) const {
        ComPtr<IDWriteTextFormat> fmt;
        if (SUCCEEDED(dw->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", &fmt))) {
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        return fmt;
    }

    ComPtr<IDWriteTextFormat> make(float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                                   DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, bool wrap = false,
                                   bool numericHero = false) const {
        ComPtr<IDWriteTextFormat> fmt;
        const auto adjusted = std::min(weight, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (customFonts && (numericHero || i18n::isEnglish()) && hasGoogleSans) {
            dw->CreateTextFormat(L"Google Sans Flex", customFonts.Get(), adjusted, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", &fmt);
        } else if (customFonts && hasNotoSC) {
            ComPtr<IDWriteFactory6> factory;
            ComPtr<IDWriteTextFormat3> variable;
            DWRITE_FONT_AXIS_VALUE axis{DWRITE_FONT_AXIS_TAG_WEIGHT, weight >= 500 ? 560.f : 420.f};
            if (SUCCEEDED(dw->QueryInterface(IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(factory->CreateTextFormat(L"Noto Sans SC", customFonts.Get(), &axis, 1, size,
                                                    i18n::dwriteLocale(), &variable))) {
                fmt = variable;
            }
        }
        if (!fmt) {
            dw->CreateTextFormat(numericHero ? L"Segoe UI" : i18n::uiFontFamily(), nullptr, adjusted,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, i18n::dwriteLocale(),
                                 &fmt);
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

void drawText(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, IDWriteTextFormat* fmt, std::wstring_view rawText,
              D2D1_RECT_F rc, uint32_t rgb, float alpha = 1.f) {
    if (!fmt || rawText.empty() || rc.right <= rc.left) return;
    // Single-line boxes specify the visual center. Leave room for the complete
    // ascent and descent of CJK fonts, even at fractional desktop scale.
    if (fmt->GetWordWrapping() == DWRITE_WORD_WRAPPING_NO_WRAP) {
        const float center = (rc.top + rc.bottom) * 0.5f;
        const float half = std::max((rc.bottom - rc.top) * 0.5f, fmt->GetFontSize());
        rc.top = center - half;
        rc.bottom = center + half;
    }
    brush->SetColor(D2D1::ColorF(rgb, alpha));
    rt->DrawText(rawText.data(), static_cast<UINT32>(rawText.size()), fmt, rc, brush,
                 D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
}

void drawPill(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk, float x, float y, float w, float h,
              std::wstring_view label, uint32_t bgRgb, float bgAlpha, uint32_t fgRgb, float fgAlpha = 1.f,
              float fontSize = 11.f) {
    const float r = h * 0.5f;
    brush->SetColor(D2D1::ColorF(bgRgb, bgAlpha));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush);
    auto fmt = tk.make(fontSize, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    drawText(rt, brush, fmt.Get(), label, D2D1::RectF(x + 4.f, y, x + w - 4.f, y + h), fgRgb, fgAlpha);
}

// DirectWrite tabular-figure (tnum) text renderer for classic agent-widgets numeric heroes & aligned columns.
void drawTabularText(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk, IDWriteTextFormat* fmt,
                     std::wstring_view rawText, D2D1_RECT_F rc, uint32_t rgb, float alpha = 1.f) {
    if (!fmt || !tk.dw || rawText.empty() || rc.right <= rc.left) return;
    const float boxW = std::max(1.f, rc.right - rc.left);
    const float boxH = std::max(fmt->GetFontSize() * 1.25f, rc.bottom - rc.top);
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(
            tk.dw->CreateTextLayout(rawText.data(), static_cast<UINT32>(rawText.size()), fmt, boxW, boxH, &layout))) {
        drawText(rt, brush, fmt, rawText, rc, rgb, alpha);
        return;
    }
    ComPtr<IDWriteTypography> tnumTypo;
    if (SUCCEEDED(tk.dw->CreateTypography(&tnumTypo)) &&
        SUCCEEDED(tnumTypo->AddFontFeature(DWRITE_FONT_FEATURE{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1}))) {
        layout->SetTypography(tnumTypo.Get(), DWRITE_TEXT_RANGE{0, static_cast<UINT32>(rawText.size())});
    }
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(tk.dw->CreateEllipsisTrimmingSign(fmt, &ellipsis))) {
        DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        layout->SetTrimming(&trim, ellipsis.Get());
    }
    const float center = (rc.top + rc.bottom) * 0.5f;
    const float top = center - boxH * 0.5f;
    brush->SetColor(D2D1::ColorF(rgb, alpha));
    rt->DrawTextLayout(D2D1::Point2F(rc.left, top), layout.Get(), brush,
                       D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
}

// Strictly single-line status / action pill for classic widgets (min 11pt, NO_WRAP, optional semantic dot).
void drawClassicPill(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk, float x, float y, float w,
                     float h, std::wstring_view label, uint32_t bgRgb, float bgAlpha, uint32_t fgRgb,
                     float fgAlpha = 1.f, float fontSize = 11.5f, bool leadingDot = false, uint32_t dotRgb = 0u) {
    if (w <= 4.f || h <= 4.f) return;
    const float r = h * 0.5f;
    brush->SetColor(D2D1::ColorF(bgRgb, bgAlpha));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush);
    const float clampedPt = island::classic_widget::ClassicWidgetMetrics::clampFontPt(fontSize);
    auto fmt = tk.make(clampedPt, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, false, false);
    float textLeft = x + 6.f;
    if (leadingDot && w >= 42.f) {
        const float dotX = x + 10.f;
        const float dotY = y + h * 0.5f;
        brush->SetColor(D2D1::ColorF(dotRgb ? dotRgb : fgRgb, fgAlpha));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotX, dotY), 2.8f, 2.8f), brush);
        textLeft = x + 16.f;
    }
    drawText(rt, brush, fmt.Get(), label, D2D1::RectF(textLeft, y, x + w - 6.f, y + h), fgRgb, fgAlpha);
}

void drawClassicSubCard(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x, float y, float w, float h,
                        float radius, const AppleTokens& c) {
    if (w <= 2.f || h <= 2.f) return;
    const float r = std::max(island::classic_widget::ClassicWidgetMetrics::kMinInnerRadius, radius);
    const D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
    brush->SetColor(D2D1::ColorF(c.surfaceContainer, c.highContrast ? 1.f : 0.92f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), brush);
    brush->SetColor(D2D1::ColorF(c.border, c.highContrast ? 1.f : c.borderAlpha * 0.75f));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(rc, r, r), brush, 1.f);
}

struct InlineRun {
    std::wstring_view text;
    IDWriteTextFormat* fmt = nullptr;
    uint32_t rgb = 0xffffffu;
    float alpha = 1.f;
    float yOffset = 0.f;
    float gapAfter = 2.f;
    bool tabular = false;
};

// 混合基线排版渲染器（支持等宽数字 DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES 与 40% 缩放弱化中文单位）
void drawInlineRuns(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk, float x, float y, float maxW,
                    float lineH, std::initializer_list<InlineRun> runs) {
    if (!tk.dw || maxW <= 0.f) return;
    ComPtr<IDWriteTypography> tnumTypo;
    if (SUCCEEDED(tk.dw->CreateTypography(&tnumTypo))) {
        tnumTypo->AddFontFeature(DWRITE_FONT_FEATURE{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
    }
    float curX = x;
    for (const auto& run : runs) {
        if (!run.fmt || run.text.empty() || curX >= x + maxW) continue;
        ComPtr<IDWriteTextLayout> layout;
        const float availW = std::max(1.f, (x + maxW) - curX);
        if (FAILED(tk.dw->CreateTextLayout(run.text.data(), static_cast<UINT32>(run.text.size()), run.fmt, availW,
                                           lineH, &layout)))
            continue;
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(tk.dw->CreateEllipsisTrimmingSign(run.fmt, &ellipsis))) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            layout->SetTrimming(&trim, ellipsis.Get());
        }
        if (run.tabular && tnumTypo) {
            layout->SetTypography(tnumTypo.Get(), DWRITE_TEXT_RANGE{0, static_cast<UINT32>(run.text.size())});
        }
        DWRITE_TEXT_METRICS m{};
        if (FAILED(layout->GetMetrics(&m))) continue;
        brush->SetColor(D2D1::ColorF(run.rgb, run.alpha));
        rt->DrawTextLayout(D2D1::Point2F(curX, y + run.yOffset), layout.Get(), brush,
                           D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
        curX += m.widthIncludingTrailingWhitespace + run.gapAfter;
    }
}

void drawHeroWithUnit(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk, float x, float y,
                      float maxW, float numSize, std::wstring_view numStr, std::wstring_view unitStr,
                      const AppleTokens& c, uint32_t numRgb = 0xffffffffu) {
    const float unitSize = std::max(11.f, numSize * 0.42f);
    const float lineH = numSize * 1.24f;
    const float dy = (numSize - unitSize) * 0.34f;
    auto fNum = tk.make(numSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fUnit = tk.make(unitSize, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
    const uint32_t fg = (numRgb == 0xffffffffu) ? c.textPrimary : numRgb;
    drawInlineRuns(rt, brush, tk, x, y, maxW, lineH,
                   {
                       {numStr, fNum.Get(), fg, 1.f, 0.f, 3.f, true},
                       {unitStr, fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 0.f, false},
                   });
}

// 40% 缩放弱化中文时长单位（如 3天 14时 20分）
void drawDurationCn(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk, float x, float y, float maxW,
                    float numSize, int64_t totalMinutes, const AppleTokens& c) {
    const float unitSize = std::max(11.f, numSize * 0.42f);
    const float lineH = numSize * 1.24f;
    const float dy = (numSize - unitSize) * 0.34f;
    auto fNum = tk.make(numSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fUnit = tk.make(unitSize, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
    if (totalMinutes < 0) {
        drawInlineRuns(rt, brush, tk, x, y, maxW, lineH, {{L"—", fNum.Get(), c.textPrimary, 1.f, 0.f, 0.f, true}});
        return;
    }
    const int64_t days = totalMinutes / 1440;
    const int64_t hours = (totalMinutes / 60) % 24;
    const int64_t mins = totalMinutes % 60;
    const auto uDay = i18n::tr("widgets.unit.day");
    const auto uHour = i18n::tr("widgets.unit.hour");
    const auto uMin = i18n::tr("widgets.unit.minute");
    if (days > 0) {
        auto dStr = std::to_wstring(days);
        auto hStr = std::format(L"{:02}", hours);
        auto mStr = std::format(L"{:02}", mins);
        drawInlineRuns(rt, brush, tk, x, y, maxW, lineH,
                       {
                           {dStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
                           {uDay, fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 6.f, false},
                           {hStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
                           {uHour, fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 6.f, false},
                           {mStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
                           {uMin, fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 0.f, false},
                       });
    } else if (hours > 0) {
        auto hStr = std::to_wstring(hours);
        auto mStr = std::format(L"{:02}", mins);
        drawInlineRuns(rt, brush, tk, x, y, maxW, lineH,
                       {
                           {hStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
                           {uHour, fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 6.f, false},
                           {mStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
                           {uMin, fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 0.f, false},
                       });
    } else {
        auto mStr = std::to_wstring(mins);
        drawInlineRuns(rt, brush, tk, x, y, maxW, lineH,
                       {
                           {mStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
                           {uMin, fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 0.f, false},
                       });
    }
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
    return std::format(L"{:02}:{:02}", st.wHour, st.wMinute);
}

std::wstring weekdayCn(WORD dow) {
    return island::widget_i18n::weekdayShort(dow);
}

double reading(const Object& obj, View key, double fallback = -1) {
    return obj ? obj.GetNamedNumber(key, fallback) : fallback;
}

Text localDate(const SYSTEMTIME& now) {
    return std::format(L"{:04}-{:02}-{:02}", now.wYear, now.wMonth, now.wDay);
}

Text nextTask(const WidgetRenderData& d) {
    Text first;
    if (auto todos = namedArr(d.snapshot, L"todos")) {
        for (auto entry : todos) {
            if (entry.ValueType() != JsonValueType::Object) continue;
            auto task = entry.GetObject();
            if (task.GetNamedBoolean(L"completed", false)) continue;
            if (!task.GetNamedBoolean(L"daily", false) && field(task, L"date") != localDate(d.now)) continue;
            auto label = field(task, L"time") + L"  " + field(task, L"title");
            if (first.empty() || label < first) first = label;
        }
    }
    return first.empty() ? i18n::tr("widgets.todos.emptyToday") : first;
}

Object activeTimer(const Object& snapshot) {
    Object selected{nullptr};
    if (auto timers = namedArr(snapshot, L"timers")) {
        for (auto entry : timers) {
            if (entry.ValueType() != JsonValueType::Object) continue;
            auto timer = entry.GetObject();
            if (field(timer, L"mode") != L"pomodoro" || timer.GetNamedBoolean(L"finished", false)) continue;
            selected = timer;
            if (timer.GetNamedBoolean(L"running", false)) break;
        }
    }
    return selected;
}

bool cityLocalTime(View city, SYSTEMTIME& local) {
    const auto info = island::widget_i18n::resolveWorldCity(city);
    if (!info.has_value()) return false;
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    if (info->isUtc) {
        local = utc;
        return true;
    }
    static const auto installed = [] {
        std::map<Text, DYNAMIC_TIME_ZONE_INFORMATION> result;
        DYNAMIC_TIME_ZONE_INFORMATION zone{};
        for (DWORD i = 0; EnumDynamicTimeZoneInformation(i, &zone) == ERROR_SUCCESS; ++i)
            result[zone.TimeZoneKeyName] = zone;
        return result;
    }();
    auto found = installed.find(Text(info->windowsTz));
    if (found == installed.end()) return false;
    auto zone = found->second;
    return SystemTimeToTzSpecificLocalTimeEx(&zone, &utc, &local) != FALSE;
}

int parseClockMinutes(View hm, int fallback) {
    int hh = 0, mm = 0;
    if (swscanf_s(std::wstring(hm).c_str(), L"%d:%d", &hh, &mm) == 2) return hh * 60 + mm;
    return fallback;
}

Text timeLeft(const Text& date, const SYSTEMTIME& now, bool timed) {
    const island::widget_i18n::SimpleDateTime dt{now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute};
    return island::widget_i18n::formatTimeLeft(date, dt, timed);
}

thread_local Text noiseOwner;
thread_local std::array<std::vector<float>, 5> history;

bool paintPhoto(ID2D1RenderTarget* rt, const Text& folder, float w, float h) {
    if (folder.empty()) return false;
    std::error_code ec;
    std::vector<Path> files;
    for (std::filesystem::directory_iterator it(Path(folder), ec), end; !ec && it != end && files.size() < 512;
         it.increment(ec)) {
        auto ext = it->path().extension().wstring();
        std::ranges::transform(ext, ext.begin(), [](wchar_t ch) { return std::towlower(ch); });
        if (ext == L".jpg" || ext == L".jpeg" || ext == L".png" || ext == L".bmp") files.push_back(it->path());
    }
    if (files.empty()) return false;
    auto& file = files[GetTickCount64() / 60000 % files.size()];
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    ComPtr<ID2D1Bitmap> image;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                  &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || !width || !height)
        return false;
    float scale = std::max(w / width, h / height);
    float dw = width * scale, dh = height * scale;
    if (std::max(dw, dh) > 4096 || FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), UINT(dw * 2), UINT(dh * 2), WICBitmapInterpolationModeLinear)) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)) ||
        FAILED(rt->CreateBitmapFromWicBitmap(converter.Get(), &image)))
        return false;
    rt->DrawBitmap(image.Get(), D2D1::RectF((w - dw) / 2, (h - dh) / 2, (w + dw) / 2, (h + dh) / 2));
    return true;
}

Object desktopPlugin(const Object& snapshot, View id) {
    if (auto list = namedArr(snapshot, L"plugins"))
        for (auto entry : list) {
            auto plugin = entry.GetObject();
            if (field(plugin, L"id") == id && plugin.GetNamedBoolean(L"enabled", false) &&
                field(plugin, L"error").empty())
                return plugin;
        }
    return nullptr;
}

std::vector<ExtensionButton> desktopPluginButtons(const Object& plugin) {
    std::vector<ExtensionButton> result;
    if (auto blocks = namedArr(namedObj(plugin, L"views"), L"desktop"))
        for (auto entry : blocks) {
            auto block = entry.GetObject();
            if (field(block, L"kind") == L"button")
                result.push_back(
                    {field(block, L"id"), field(block, L"label"), block.GetNamedBoolean(L"enabled", false)});
        }
    return result;
}

// ---------- ColorOS 17 (COUI) 桌面小组件原语与三档网格渲染 ----------
// 仅在用户显式选择 couiLight / couiDark（含旧配置 m3eLight / m3eDark 回退）主题时启用；既有 solidDark / solidLight 零改动。

void drawCouiGroupCard(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x, float y, float w, float h,
                       uint32_t bgRgb, float r = island::accessible::CouiWidgetMetrics::kInnerRadius,
                       float alpha = 1.f) {
    if (w <= 0.f || h <= 0.f) return;
    const float rr = std::min(r, std::min(w, h) * 0.5f);
    brush->SetColor(D2D1::ColorF(bgRgb, alpha));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), rr, rr), brush);
}

// COUI 17 列表行间分割线：左右严格内缩 16px，1px 柔和细线（#14000000 浅色 / #24FFFFFF 深色），首尾不画线。
void drawCouiListDivider(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float left, float right, float y,
                         const AppleTokens& c) {
    using M = island::accessible::CouiWidgetMetrics;
    const auto span = M::listDividerSpan(left, right);
    if (!span.valid()) return;
    brush->SetColor(D2D1::ColorF(c.divider, c.dividerAlpha));
    rt->DrawLine(D2D1::Point2F(span.x0, y), D2D1::Point2F(span.x1, y), brush, M::kDividerThickness);
}

// COUI 17 粗胶囊进度条：全圆角连续填充（#007AFF 浅色 / #1A8CFF 深色），纯色轨道（#E5E6EA / #2C2C2E），零末端圆点。
void drawCouiCapsuleProgress(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, float x, float y, float w, float h,
                             float frac, const AppleTokens& c, uint32_t overrideFillRgb = 0u) {
    if (w <= 0.f || h <= 0.f) return;
    const float r = h * 0.5f;
    brush->SetColor(D2D1::ColorF(c.sliderTrack, 1.f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush);
    const float f = std::clamp(frac, 0.f, 1.f);
    if (f > 0.001f) {
        const float fillW = std::max(h, w * f);
        const uint32_t fillRgb = overrideFillRgb ? overrideFillRgb : c.sliderFill;
        brush->SetColor(D2D1::ColorF(fillRgb, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + std::min(w, fillW), y + h), r, r), brush);
    }
}

// COUI 17 柔和胶囊分段操作栏：外层全圆角胶囊轨道 + 内缩选中胶囊，无 M3E 非对称内角。
void drawCouiSegmentedBar(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk, float x, float y,
                          float w, float h, const std::vector<std::wstring>& labels, int activeIdx,
                          const AppleTokens& c) {
    if (labels.empty() || w <= 0.f || h <= 0.f) return;
    const float outerR = h * 0.5f;
    drawCouiGroupCard(rt, brush, x, y, w, h, c.surfaceContainer, outerR);
    constexpr float kInset = 3.f;
    const size_t n = labels.size();
    const float innerW = std::max(1.f, w - kInset * 2.f);
    const float innerH = std::max(1.f, h - kInset * 2.f);
    const float segW = innerW / static_cast<float>(n);
    auto fmt = tk.make(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    for (size_t i = 0; i < n; ++i) {
        const float sx = x + kInset + static_cast<float>(i) * segW;
        const bool active = (static_cast<int>(i) == activeIdx);
        if (active) {
            drawCouiGroupCard(rt, brush, sx, y + kInset, segW, innerH, c.accentSolid, innerH * 0.5f);
        }
        drawText(rt, brush, fmt.Get(), labels[i], D2D1::RectF(sx + 2.f, y, sx + segW - 2.f, y + h),
                 active ? c.onAccent : c.textPrimary);
    }
}

void drawCouiTabularText(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk, IDWriteTextFormat* fmt,
                         std::wstring_view rawText, D2D1_RECT_F rc, uint32_t rgb, float alpha = 1.f) {
    if (!fmt || rawText.empty() || rc.right <= rc.left) return;
    if (tk.dw) {
        if (fmt->GetWordWrapping() == DWRITE_WORD_WRAPPING_NO_WRAP) {
            const float center = (rc.top + rc.bottom) * 0.5f;
            const float half = std::max((rc.bottom - rc.top) * 0.5f, fmt->GetFontSize());
            rc.top = center - half;
            rc.bottom = center + half;
        }
        const float maxW = std::max(1.f, rc.right - rc.left);
        const float maxH = std::max(1.f, rc.bottom - rc.top);
        ComPtr<IDWriteTextLayout> layout;
        ComPtr<IDWriteTypography> typo;
        if (SUCCEEDED(tk.dw->CreateTextLayout(rawText.data(), static_cast<UINT32>(rawText.size()), fmt, maxW, maxH,
                                              &layout)) &&
            SUCCEEDED(tk.dw->CreateTypography(&typo))) {
            DWRITE_FONT_FEATURE tnum{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1u};
            if (SUCCEEDED(typo->AddFontFeature(tnum)) &&
                SUCCEEDED(
                    layout->SetTypography(typo.Get(), DWRITE_TEXT_RANGE{0u, static_cast<UINT32>(rawText.size())}))) {
                brush->SetColor(D2D1::ColorF(rgb, alpha));
                rt->DrawTextLayout(D2D1::Point2F(rc.left, rc.top), layout.Get(), brush,
                                   D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                return;
            }
        }
    }
    drawText(rt, brush, fmt, rawText, rc, rgb, alpha);
}

bool paintCouiWidgetContent(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
                            float w, float h, const WidgetRenderData& d, const AppleTokens& c) {
    using M = island::accessible::CouiWidgetMetrics;
    const auto& k = d.kind;
    if (k == L"photoFrame" || k == L"plugin") return false;

    const bool isWide = (w >= 260.f);
    const bool isTall = (h >= 260.f);
    const bool isSmall = (!isWide && !isTall);
    const float pad = isTall ? M::kPadLarge : (isWide ? M::kPadMedium : M::kPadSmall);
    constexpr float kBarH = M::kProgressHeight;

    // COUI 17 极简文本优先字阶：清晰主次字重层级 + 等宽数字
    auto fHero = tk.make(isSmall ? 42.f : 48.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fHeroMd = tk.make(isSmall ? 26.f : 32.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fHeroCenter = tk.make(44.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
    auto fTitle = tk.make(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    auto fRow = tk.make(13.5f, DWRITE_FONT_WEIGHT_MEDIUM);
    auto fSub = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL);
    auto fSubR = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
    auto fNumR = tk.make(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
    auto fNumC = tk.make(15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
    auto fCenterSub = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);

    const auto sys = namedObj(d.snapshot, L"systemMetrics");
    auto title = [&](View fallback) {
        auto text = safeField(d.config, L"title");
        return text.empty() ? Text(fallback) : text;
    };
    auto percent = [&](const wchar_t* fieldName) {
        auto n = reading(sys, fieldName);
        return n < 0 ? Text(L"—") : std::format(L"{:.0f}%", n);
    };
    auto drawHeader = [&](View leftText, View rightText = L"", uint32_t rightCol = 0u) {
        const float split = rightText.empty() ? (w - pad) : (w - pad - 108.f);
        drawText(rt, brush, fTitle.Get(), leftText, D2D1::RectF(pad, pad, split, pad + 20.f), c.textSecondary);
        if (!rightText.empty()) {
            drawCouiTabularText(rt, brush, tk, fSubR.Get(), rightText, D2D1::RectF(split, pad, w - pad, pad + 20.f),
                                rightCol ? rightCol : c.textTertiary);
        }
    };
    auto drawCouiMonthGrid = [&](float x, float top, float width, float bottom, bool compact) {
        const int first = firstWeekdayOfMonth(d.now.wYear, d.now.wMonth);
        const int days = daysInMonth(d.now.wYear, d.now.wMonth);
        const int rows = (first + days + 6) / 7;
        const surface_layout::Axis columns{width, 0, 0, 0};
        const surface_layout::Axis lines{bottom - top, 0, 0, 0};
        const float radius = compact ? 8.f : 13.f;
        auto label = tk.make(compact ? 9.5f : 12.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto number =
            tk.make(compact ? 10.5f : 14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
        const std::array<Text, 7> week{island::widget_i18n::weekdayTiny(0), island::widget_i18n::weekdayTiny(1),
                                       island::widget_i18n::weekdayTiny(2), island::widget_i18n::weekdayTiny(3),
                                       island::widget_i18n::weekdayTiny(4), island::widget_i18n::weekdayTiny(5),
                                       island::widget_i18n::weekdayTiny(6)};
        for (int col = 0; col < 7; ++col) {
            const auto track = columns.span(7, col);
            const float left = x + track.start, right = left + track.length;
            const bool weekend = (col == 0 || col == 6);
            drawText(rt, brush, label.Get(), week[col], D2D1::RectF(left, top - 18.f, right, top - 2.f),
                     c.textTertiary);
            for (int row = 0; row < rows; ++row) {
                const int day = row * 7 + col - first + 1;
                if (day < 1 || day > days) continue;
                const auto line = lines.span(rows, row);
                const float cy = top + line.start + line.length * 0.5f;
                const bool today = (day == d.now.wDay);
                if (today) {
                    brush->SetColor(D2D1::ColorF(c.accentSolid, 1.f));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F((left + right) * 0.5f, cy), radius, radius), brush);
                }
                drawCouiTabularText(rt, brush, tk, number.Get(), std::to_wstring(day),
                                    D2D1::RectF(left, cy - 9.f, right, cy + 9.f),
                                    today ? c.onAccent : (weekend ? c.textTertiary : c.textPrimary));
            }
        }
    };

    // 1. clock (2x2 Hero + 18px Capsule / 4x2 Split + Inset Calendar / 4x4 Hero Card + 18px Capsule + Calendar)
    if (k == L"clock") {
        const auto date = island::widget_i18n::formatMonthDayDotWeekday(d.now.wMonth, d.now.wDay, d.now.wDayOfWeek);
        const float secFrac = static_cast<float>(d.now.wSecond) / 60.f;
        if (isSmall) {
            drawHeader(title(i18n::tr("widgets.clock.localTime")), std::format(L"{:02}s", d.now.wSecond));
            drawCouiTabularText(rt, brush, tk, fHero.Get(), formatTimeHM(d.now),
                                D2D1::RectF(pad - 1.f, 44.f, w - pad, 102.f), c.textPrimary);
            drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, secFrac, c);
            return true;
        }
        if (isTall) {
            drawCouiGroupCard(rt, brush, pad, pad, w - pad * 2.f, 114.f, c.surfaceContainer);
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.clock.localTime")),
                     D2D1::RectF(pad + 16.f, pad + 12.f, w - pad - 16.f, pad + 32.f), c.textSecondary);
            auto bigClock = tk.make(50.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawCouiTabularText(rt, brush, tk, bigClock.Get(), formatTimeHM(d.now),
                                D2D1::RectF(pad + 14.f, pad + 32.f, w - pad - 16.f, pad + 88.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), date, D2D1::RectF(pad + 16.f, pad + 88.f, w - pad - 16.f, pad + 106.f),
                     c.textTertiary);
            drawCouiCapsuleProgress(rt, brush, pad, pad + 124.f, w - pad * 2.f, kBarH, secFrac, c);
            drawCouiGroupCard(rt, brush, pad, pad + 152.f, w - pad * 2.f, h - pad * 2.f - 152.f, c.surfaceContainer);
            drawCouiMonthGrid(pad + 12.f, pad + 176.f, w - pad * 2.f - 24.f, h - pad - 10.f, true);
            return true;
        }
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.clock.localTime")),
                 D2D1::RectF(pad, pad, 162.f, pad + 20.f), c.textSecondary);
        drawCouiTabularText(rt, brush, tk, fHero.Get(), formatTimeHM(d.now), D2D1::RectF(pad - 1.f, 40.f, 166.f, 96.f),
                            c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad, 102.f, 144.f, kBarH, secFrac, c);
        drawText(rt, brush, fSub.Get(), date, D2D1::RectF(pad, 126.f, 166.f, h - pad), c.textTertiary);
        drawCouiGroupCard(rt, brush, 174.f, pad, w - 174.f - pad, h - pad * 2.f, c.surfaceContainer);
        drawCouiMonthGrid(182.f, pad + 24.f, w - 190.f - pad, h - pad - 8.f, true);
        return true;
    }

    // 2. analogClock (Clean matte dial + tabular digital readout)
    if (k == L"analogClock") {
        const float side = isSmall ? w : 164.f;
        const float cx = side * 0.5f, cy = side * 0.5f, r = side * 0.36f;
        brush->SetColor(D2D1::ColorF(c.surfaceContainer, 1.f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r + 14.f, r + 14.f), brush);
        drawSquircleTicks(d2d, rt, brush, 0.f, 0.f, side, 0, 60, c.textPrimary, c.textTertiary, 0.7f);
        const float hAng = ((d.now.wHour % 12) + d.now.wMinute / 60.f) * kPi / 6.f;
        const float mAng = (d.now.wMinute + d.now.wSecond / 60.f) * kPi / 30.f;
        const float sAng = d.now.wSecond * kPi / 30.f;
        auto cap = roundStroke(d2d);
        brush->SetColor(D2D1::ColorF(c.textPrimary, 1.f));
        rt->DrawLine(D2D1::Point2F(cx, cy),
                     D2D1::Point2F(cx + std::sin(hAng) * r * 0.56f, cy - std::cos(hAng) * r * 0.56f), brush, 3.6f,
                     cap.Get());
        rt->DrawLine(D2D1::Point2F(cx, cy),
                     D2D1::Point2F(cx + std::sin(mAng) * r * 0.88f, cy - std::cos(mAng) * r * 0.88f), brush, 2.4f,
                     cap.Get());
        brush->SetColor(D2D1::ColorF(c.sliderFill, 1.f));
        rt->DrawLine(D2D1::Point2F(cx - std::sin(sAng) * r * 0.22f, cy + std::cos(sAng) * r * 0.22f),
                     D2D1::Point2F(cx + std::sin(sAng) * r * 0.96f, cy - std::cos(sAng) * r * 0.96f), brush, 1.6f,
                     cap.Get());
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.4f, 3.4f), brush);
        if (isWide) {
            drawCouiGroupCard(rt, brush, 174.f, pad, w - 174.f - pad, h - pad * 2.f, c.surfaceContainer);
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.clock.analogTitle")),
                     D2D1::RectF(190.f, pad + 14.f, w - pad - 14.f, pad + 34.f), c.textSecondary);
            drawCouiTabularText(rt, brush, tk, fHero.Get(), formatTimeHM(d.now),
                                D2D1::RectF(188.f, pad + 36.f, w - pad - 14.f, pad + 94.f), c.textPrimary);
            const auto dt = island::widget_i18n::formatMonthDayDotWeekday(d.now.wMonth, d.now.wDay, d.now.wDayOfWeek);
            drawText(rt, brush, fSub.Get(), dt, D2D1::RectF(190.f, pad + 98.f, w - pad - 14.f, h - pad - 10.f),
                     c.textTertiary);
        }
        return true;
    }

    // 3. calendar & miniCalendar (Text-first Hero Day / Inset Grid / Restrained Next Task)
    if (k == L"calendar" || k == L"miniCalendar") {
        const auto month = island::widget_i18n::monthLabel(d.now.wMonth);
        if (isTall) {
            auto heading = tk.make(20.f, DWRITE_FONT_WEIGHT_BOLD);
            drawText(rt, brush, heading.Get(), month + L" · " + weekdayCn(d.now.wDayOfWeek),
                     D2D1::RectF(pad, pad, w - 92.f, pad + 28.f), c.textPrimary);
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), std::to_wstring(d.now.wYear),
                                D2D1::RectF(w - 92.f, pad + 4.f, w - pad, pad + 26.f), c.textTertiary);
            drawCouiGroupCard(rt, brush, pad, pad + 38.f, w - pad * 2.f, h - pad * 2.f - 90.f, c.surfaceContainer);
            drawCouiMonthGrid(pad + 12.f, pad + 66.f, w - pad * 2.f - 24.f, h - pad - 58.f, false);
            drawCouiGroupCard(rt, brush, pad, h - pad - 42.f, w - pad * 2.f, 42.f, c.surfaceContainer);
            drawText(rt, brush, fSub.Get(), nextTask(d),
                     D2D1::RectF(pad + 16.f, h - pad - 34.f, w - pad - 16.f, h - pad - 8.f), c.textPrimary);
            return true;
        }
        if (k == L"miniCalendar") {
            drawHeader(island::widget_i18n::formatYearMonth(d.now.wYear, d.now.wMonth), weekdayCn(d.now.wDayOfWeek),
                       c.accent);
            const float boxTop = pad + 28.f;
            const float boxH = 68.f;
            drawCouiGroupCard(rt, brush, pad, boxTop, w - pad * 2.f, boxH, c.surfaceContainer);
            const std::array<Text, 7> kWk{island::widget_i18n::weekdayTiny(0), island::widget_i18n::weekdayTiny(1),
                                          island::widget_i18n::weekdayTiny(2), island::widget_i18n::weekdayTiny(3),
                                          island::widget_i18n::weekdayTiny(4), island::widget_i18n::weekdayTiny(5),
                                          island::widget_i18n::weekdayTiny(6)};
            const float innerPad = isSmall ? 6.f : 12.f;
            const float slotW = (w - pad * 2.f - innerPad * 2.f) / 7.f;
            const float radius = isSmall ? 9.5f : 11.f;
            auto wkFmt = tk.make(10.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            auto dayFmt = tk.make(isSmall ? 11.5f : 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER,
                                  false, true);
            for (int i = 0; i < 7; ++i) {
                const float cx = pad + innerPad + slotW * (static_cast<float>(i) + 0.5f);
                drawText(rt, brush, wkFmt.Get(), kWk[i], D2D1::RectF(cx - 12.f, boxTop + 8.f, cx + 12.f, boxTop + 24.f),
                         c.textTertiary);
                int dayNum = static_cast<int>(d.now.wDay) - static_cast<int>(d.now.wDayOfWeek) + i;
                const int maxD = daysInMonth(d.now.wYear, d.now.wMonth);
                if (dayNum < 1) dayNum += daysInMonth(d.now.wYear, d.now.wMonth == 1 ? 12 : d.now.wMonth - 1);
                if (dayNum > maxD) dayNum -= maxD;
                const bool isToday = (i == static_cast<int>(d.now.wDayOfWeek));
                if (isToday) {
                    brush->SetColor(D2D1::ColorF(c.accentSolid, 1.f));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, boxTop + 46.f), radius, radius), brush);
                }
                drawCouiTabularText(rt, brush, tk, dayFmt.Get(), std::to_wstring(dayNum),
                                    D2D1::RectF(cx - 14.f, boxTop + 37.f, cx + 14.f, boxTop + 55.f),
                                    isToday ? c.onAccent : c.textPrimary);
            }
            drawText(rt, brush, fSub.Get(), nextTask(d), D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad),
                     c.textTertiary);
            return true;
        }
        const float right = isWide ? 156.f : w - pad;
        auto dayFont = tk.make(54.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
        drawText(rt, brush, fTitle.Get(), month + L" · " + weekdayCn(d.now.wDayOfWeek),
                 D2D1::RectF(pad, pad, right, pad + 20.f), c.accent);
        drawCouiTabularText(rt, brush, tk, dayFont.Get(), std::to_wstring(d.now.wDay),
                            D2D1::RectF(pad - 2.f, 40.f, right, 106.f), c.textPrimary);
        drawText(rt, brush, fSub.Get(), nextTask(d), D2D1::RectF(pad, h - pad - 20.f, right, h - pad), c.textTertiary);
        if (isWide) {
            drawCouiGroupCard(rt, brush, 168.f, pad, w - 168.f - pad, h - pad * 2.f, c.surfaceContainer);
            drawCouiMonthGrid(176.f, pad + 24.f, w - 184.f - pad, h - pad - 8.f, true);
        }
        return true;
    }

    // 4. weather & daylight (Zero decorative icon boxes; zero inline colored pills; 16px-inset list dividers)
    if (k == L"weather" || k == L"daylight") {
        auto data = d.widgetData;
        auto city = safeField(d.config, L"city");
        if (city.empty()) city = safeField(namedObj(d.snapshot, L"settings"), L"WeatherCity");
        auto global = namedObj(d.snapshot, L"weather");
        if (!data && (city.empty() || safeField(global, L"city") == city)) data = global;
        city = safeField(data, L"city", city);
        if (!data || !data.HasKey(L"temperature")) {
            drawHeader(city.empty()
                           ? i18n::tr(k == L"daylight" ? "widgets.weather.daylightTitle" : "widgets.weather.title")
                           : city);
            drawCouiGroupCard(rt, brush, pad, pad + 32.f, w - pad * 2.f, h - pad * 2.f - 32.f, c.surfaceContainer);
            drawText(rt, brush, fCenterSub.Get(),
                     city.empty() ? i18n::tr("widgets.weather.cityUnconfigured")
                                  : safeField(data, L"error", i18n::tr("widgets.weather.syncing")),
                     D2D1::RectF(pad + 12.f, pad + 32.f, w - pad - 12.f, h - pad), c.textTertiary);
            return true;
        }
        auto rise = field(data, L"sunrise", L"—"), set = field(data, L"sunset", L"—");
        Text stale = data.GetNamedBoolean(L"stale", false) ? i18n::tr("widgets.weather.cachedSuffix") : Text{};
        if (k == L"daylight") {
            const int nowMin = static_cast<int>(d.now.wHour) * 60 + static_cast<int>(d.now.wMinute);
            const int riseMin = parseClockMinutes(rise, 372);
            const int setMin = std::max(riseMin + 60, parseClockMinutes(set, 1104));
            const bool isDay = (nowMin >= riseMin && nowMin <= setMin);
            const float sunFrac =
                isDay ? (0.25f + 0.50f * (static_cast<float>(nowMin - riseMin) / static_cast<float>(setMin - riseMin)))
                      : (nowMin < riseMin ? 0.12f : 0.88f);
            drawHeader(title(city.empty() ? i18n::tr("widgets.weather.daylightTitle") : city + stale),
                       i18n::tr(isDay ? "widgets.weather.daytime" : "widgets.weather.nighttime"),
                       isDay ? c.amber : c.accent);
            drawCouiGroupCard(rt, brush, pad, pad + 28.f, w - pad * 2.f, 74.f, c.surfaceContainer);
            drawHorizonWave(d2d, rt, brush, pad + 12.f, pad + 32.f, w - pad * 2.f - 24.f, 66.f, sunFrac, c);
            drawCouiTabularText(rt, brush, tk, fSub.Get(),
                                island::widget_i18n::trFormat("widgets.weather.sunriseValue", {{L"time", rise}}),
                                D2D1::RectF(pad, h - pad - 18.f, w * 0.5f, h - pad), c.textTertiary);
            drawCouiTabularText(rt, brush, tk, fSubR.Get(),
                                island::widget_i18n::trFormat("widgets.weather.sunsetValue", {{L"time", set}}),
                                D2D1::RectF(w * 0.5f, h - pad - 18.f, w - pad, h - pad), c.textTertiary);
            return true;
        }
        const int wCode = static_cast<int>(reading(data, L"code"));
        Text condText = island::widget_i18n::weatherConditionText(wCode);
        const wchar_t* wGlyph = (wCode == 0) ? L"sun" : (wCode >= 61 ? L"rain" : L"cloud");
        const uint32_t glyphCol = (wCode == 0) ? c.amber : (wCode >= 61 ? c.accent : c.cyan);
        const double temp = reading(data, L"temperature");
        const bool hasRange = data.HasKey(L"low") && data.HasKey(L"high");
        const double lo = reading(data, L"low", temp), hi = reading(data, L"high", temp);
        const float tempPos = static_cast<float>(std::clamp((temp - lo) / std::max(1., hi - lo), 0., 1.));
        const Text tempNum = std::format(L"{:.0f}°", temp);

        if (isSmall) {
            drawText(rt, brush, fTitle.Get(), city.empty() ? i18n::tr("widgets.weather.title") : city + stale,
                     D2D1::RectF(pad, pad, w - pad - 24.f, pad + 20.f), c.textSecondary);
            drawGlyph(d2d, rt, brush, wGlyph, w - pad - 10.f, pad + 10.f, 18.f, glyphCol);
            drawCouiTabularText(rt, brush, tk, fHero.Get(), tempNum, D2D1::RectF(pad, 44.f, w - pad, 102.f),
                                c.textPrimary);
            const Text foot = hasRange ? std::format(L"{} · {:.0f}° / {:.0f}°", condText, lo, hi) : condText;
            drawCouiTabularText(rt, brush, tk, fSub.Get(), foot, D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad),
                                c.textTertiary);
            return true;
        }
        if (isTall) {
            drawHeader(city.empty() ? i18n::tr("widgets.weather.title") : city + stale, condText, c.textSecondary);
            auto bigTemp = tk.make(64.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawCouiTabularText(rt, brush, tk, bigTemp.Get(), tempNum, D2D1::RectF(pad, 44.f, w - pad - 56.f, 120.f),
                                c.textPrimary);
            drawGlyph(d2d, rt, brush, wGlyph, w - pad - 24.f, 82.f, 34.f, glyphCol);
            if (hasRange) {
                drawCouiTabularText(
                    rt, brush, tk, fSub.Get(),
                    island::widget_i18n::trFormat("widgets.weather.lowTemp", {{L"temp", std::format(L"{:.0f}", lo)}}),
                    D2D1::RectF(pad, 134.f, w * 0.5f, 154.f), c.textTertiary);
                drawCouiTabularText(
                    rt, brush, tk, fNumR.Get(),
                    island::widget_i18n::trFormat("widgets.weather.highTemp", {{L"temp", std::format(L"{:.0f}", hi)}}),
                    D2D1::RectF(w * 0.5f, 134.f, w - pad, 154.f), c.textPrimary);
                drawCouiCapsuleProgress(rt, brush, pad, 160.f, w - pad * 2.f, kBarH, tempPos, c);
            }
            const float listTop = 198.f;
            const float listH = h - listTop - pad;
            const float rowH = listH * 0.5f;
            drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
            drawText(rt, brush, fRow.Get(), i18n::tr("widgets.weather.sunriseTime"),
                     D2D1::RectF(pad + 16.f, listTop, w * 0.5f, listTop + rowH), c.textSecondary);
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), rise,
                                D2D1::RectF(w * 0.5f, listTop, w - pad - 16.f, listTop + rowH), c.textPrimary);
            drawCouiListDivider(rt, brush, pad, w - pad, listTop + rowH, c);
            drawText(rt, brush, fRow.Get(), i18n::tr("widgets.weather.sunsetTime"),
                     D2D1::RectF(pad + 16.f, listTop + rowH, w * 0.5f, listTop + listH), c.textSecondary);
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), set,
                                D2D1::RectF(w * 0.5f, listTop + rowH, w - pad - 16.f, listTop + listH), c.textPrimary);
            return true;
        }
        // 4x2 Split Anchor: Left temperature hero + 18px range capsule; Right clean inset sunrise/sunset card
        drawText(rt, brush, fTitle.Get(), city.empty() ? i18n::tr("widgets.weather.title") : city + stale,
                 D2D1::RectF(pad, pad, 184.f, pad + 20.f), c.textSecondary);
        drawCouiTabularText(rt, brush, tk, fHero.Get(), tempNum, D2D1::RectF(pad, 38.f, 184.f, 94.f), c.textPrimary);
        drawCouiTabularText(rt, brush, tk, fSub.Get(),
                            hasRange ? std::format(L"{} · {:.0f}° / {:.0f}°", condText, lo, hi) : condText,
                            D2D1::RectF(pad, 96.f, 184.f, 114.f), c.textTertiary);
        if (hasRange) drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, 166.f, kBarH, tempPos, c);
        const float rx = 196.f;
        const float rw = w - rx - pad;
        const float rh = h - pad * 2.f;
        drawCouiGroupCard(rt, brush, rx, pad, rw, rh, c.surfaceContainer);
        drawGlyph(d2d, rt, brush, wGlyph, rx + 24.f, pad + 24.f, 20.f, glyphCol);
        drawText(rt, brush, fRow.Get(), condText, D2D1::RectF(rx + 42.f, pad + 14.f, w - pad - 14.f, pad + 34.f),
                 c.textPrimary);
        drawCouiListDivider(rt, brush, rx, rx + rw, pad + 48.f, c);
        drawText(rt, brush, fSub.Get(), i18n::tr("widgets.weather.sunrise"),
                 D2D1::RectF(rx + 16.f, pad + 56.f, rx + 56.f, pad + 78.f), c.textTertiary);
        drawCouiTabularText(rt, brush, tk, fNumR.Get(), rise,
                            D2D1::RectF(rx + 52.f, pad + 56.f, w - pad - 16.f, pad + 78.f), c.textPrimary);
        drawCouiListDivider(rt, brush, rx, rx + rw, pad + 88.f, c);
        drawText(rt, brush, fSub.Get(), i18n::tr("widgets.weather.sunset"),
                 D2D1::RectF(rx + 16.f, pad + 96.f, rx + 56.f, pad + 118.f), c.textTertiary);
        drawCouiTabularText(rt, brush, tk, fNumR.Get(), set,
                            D2D1::RectF(rx + 52.f, pad + 96.f, w - pad - 16.f, pad + 118.f), c.textPrimary);
        return true;
    }

    // 5. music (Text-first header, zero oversized icon box, 18px capsule progress, COUI soft-pill segmented transport)
    if (k == L"music") {
        auto m = namedObj(d.snapshot, L"media");
        Text track = safeField(m, L"title", i18n::tr("widgets.music.notPlaying"));
        Text artist = safeField(m, L"artist", i18n::tr("widgets.music.player"));
        const bool playing = m && m.GetNamedBoolean(L"playing", false);
        const double duration = reading(m, L"duration");
        const double pos = reading(m, L"position");
        const float progress = duration > 0 ? static_cast<float>(std::clamp(pos / duration, 0., 1.)) : 0.f;
        const std::vector<std::wstring> transportLabels = {
            i18n::tr("widgets.music.prev"), i18n::tr(playing ? "widgets.music.pause" : "widgets.music.play"),
            i18n::tr("widgets.music.next")};
        if (isSmall) {
            drawText(rt, brush, fTitle.Get(), i18n::tr(playing ? "widgets.music.nowPlaying" : "widgets.music.title"),
                     D2D1::RectF(pad, pad + 6.f, w - pad - 42.f, pad + 26.f), playing ? c.accent : c.textSecondary);
            drawCouiGroupCard(rt, brush, w - pad - 34.f, pad, 34.f, 34.f, playing ? c.accentSolid : c.surfaceContainer,
                              17.f);
            drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", w - pad - 17.f, pad + 17.f, 12.f,
                      playing ? c.onAccent : c.textPrimary);
            auto fTrack = tk.make(16.f, DWRITE_FONT_WEIGHT_BOLD);
            drawText(rt, brush, fTrack.Get(), track, D2D1::RectF(pad, 62.f, w - pad, 86.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), artist, D2D1::RectF(pad, 88.f, w - pad, 108.f), c.textTertiary);
            drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, progress, c);
            return true;
        }
        if (isTall) {
            drawHeader(i18n::tr(playing ? "widgets.music.nowPlaying" : "widgets.music.title"),
                       duration > 0 ? std::format(L"{:.0f}%", progress * 100.f) : L"—",
                       playing ? c.accent : c.textTertiary);
            drawCouiGroupCard(rt, brush, pad, pad + 32.f, w - pad * 2.f, 146.f, c.surfaceContainer);
            auto fTrackLg = tk.make(22.f, DWRITE_FONT_WEIGHT_BOLD);
            drawText(rt, brush, fTrackLg.Get(), track, D2D1::RectF(pad + 18.f, pad + 60.f, w - pad - 18.f, pad + 92.f),
                     c.textPrimary);
            drawText(rt, brush, fRow.Get(), artist, D2D1::RectF(pad + 18.f, pad + 98.f, w - pad - 18.f, pad + 122.f),
                     c.textSecondary);
            drawText(rt, brush, fSub.Get(),
                     i18n::tr(playing ? "widgets.music.sourceConnected" : "widgets.music.clickToControl"),
                     D2D1::RectF(pad + 18.f, pad + 132.f, w - pad - 18.f, pad + 154.f), c.textTertiary);
            drawCouiCapsuleProgress(rt, brush, pad, pad + 198.f, w - pad * 2.f, kBarH, progress, c);
            drawCouiSegmentedBar(rt, brush, tk, pad, h - pad - 44.f, w - pad * 2.f, 44.f, transportLabels,
                                 playing ? 1 : -1, c);
            return true;
        }
        // 4x2: Text-first track/artist + 18px capsule progress + COUI segmented transport bar
        auto fTrack = tk.make(16.f, DWRITE_FONT_WEIGHT_BOLD);
        drawText(rt, brush, fTrack.Get(), track, D2D1::RectF(pad, pad, w - pad - 68.f, pad + 24.f), c.textPrimary);
        drawText(rt, brush, fSubR.Get(), i18n::tr(playing ? "widgets.music.playing" : "widgets.music.paused"),
                 D2D1::RectF(w - pad - 68.f, pad + 2.f, w - pad, pad + 22.f), playing ? c.accent : c.textTertiary);
        drawText(rt, brush, fSub.Get(), artist, D2D1::RectF(pad, pad + 26.f, w - pad, pad + 44.f), c.textTertiary);
        drawCouiCapsuleProgress(rt, brush, pad, 74.f, w - pad * 2.f, kBarH, progress, c);
        drawCouiSegmentedBar(rt, brush, tk, pad, h - pad - 38.f, w - pad * 2.f, 38.f, transportLabels, playing ? 1 : -1,
                             c);
        return true;
    }

    // 6. system (2x2 CPU Hero + 18px Capsule / 4x2 Split + 2x2 Inset Tiles / 4x4 Inset Grouped List with 16px Dividers)
    if (k == L"system") {
        struct Metric {
            Text name;
            const wchar_t* key;
            uint32_t col;
        };
        const Metric metrics[] = {
            {L"CPU", L"cpuPercent", c.sliderFill},
            {i18n::tr("widgets.system.memory"), L"memoryPercent", c.green},
            {L"GPU", L"gpuPercent", c.purple},
            {i18n::tr("widgets.system.disk"), L"diskPercent", c.orange},
        };
        if (isSmall) {
            const double cpu = reading(sys, L"cpuPercent");
            const Text cpuStr = cpu < 0 ? Text(L"—") : std::format(L"{:.0f}%", cpu);
            drawHeader(title(i18n::tr("widgets.system.cpuLoad")));
            drawCouiTabularText(rt, brush, tk, fHero.Get(), cpuStr, D2D1::RectF(pad, 44.f, w - pad, 102.f),
                                c.textPrimary);
            drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH,
                                    static_cast<float>(std::clamp(cpu / 100.0, 0.0, 1.0)), c);
            return true;
        }
        if (isTall) {
            drawHeader(title(i18n::tr("widgets.system.title")), i18n::tr("widgets.system.liveLoad"));
            const float listTop = pad + 30.f;
            const float listH = h - listTop - pad;
            const float rowH = listH / 4.f;
            drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
            for (int i = 0; i < 4; ++i) {
                const float ry = listTop + static_cast<float>(i) * rowH;
                if (M::shouldDrawListDivider(i, 4)) drawCouiListDivider(rt, brush, pad, w - pad, ry, c);
                const double val = reading(sys, metrics[i].key);
                const Text numStr = val < 0 ? Text(L"—") : std::format(L"{:.0f}%", val);
                drawText(rt, brush, fRow.Get(), metrics[i].name,
                         D2D1::RectF(pad + 16.f, ry + 10.f, pad + 116.f, ry + 30.f), c.textPrimary);
                drawCouiTabularText(rt, brush, tk, fNumR.Get(), numStr,
                                    D2D1::RectF(w - pad - 96.f, ry + 10.f, w - pad - 16.f, ry + 30.f), c.textPrimary);
                drawCouiCapsuleProgress(rt, brush, pad + 16.f, ry + rowH - kBarH - 10.f, w - pad * 2.f - 32.f, kBarH,
                                        static_cast<float>(std::clamp(val / 100.0, 0.0, 1.0)), c, metrics[i].col);
            }
            return true;
        }
        const double cpu = reading(sys, L"cpuPercent");
        const Text cpuStr = cpu < 0 ? Text(L"—") : std::format(L"{:.0f}%", cpu);
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.system.title")),
                 D2D1::RectF(pad, pad, 148.f, pad + 20.f), c.textSecondary);
        drawCouiTabularText(rt, brush, tk, fHero.Get(), cpuStr, D2D1::RectF(pad, 40.f, 152.f, 98.f), c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, 136.f, kBarH,
                                static_cast<float>(std::clamp(cpu / 100.0, 0.0, 1.0)), c);
        const float gx = 166.f;
        const float gw = (w - gx - pad - 6.f) * 0.5f;
        const float gh = (h - pad * 2.f - 6.f) * 0.5f;
        for (int i = 0; i < 4; ++i) {
            const float tx = gx + static_cast<float>(i % 2) * (gw + 6.f);
            const float ty = pad + static_cast<float>(i / 2) * (gh + 6.f);
            const double val = reading(sys, metrics[i].key);
            const Text numStr = val < 0 ? Text(L"—") : std::format(L"{:.0f}%", val);
            drawCouiGroupCard(rt, brush, tx, ty, gw, gh, i == 0 ? c.primaryContainer : c.surfaceContainer);
            drawText(rt, brush, fSub.Get(), metrics[i].name,
                     D2D1::RectF(tx + 10.f, ty + 8.f, tx + gw - 10.f, ty + 24.f),
                     i == 0 ? c.onPrimaryContainer : c.textTertiary);
            drawCouiTabularText(rt, brush, tk, fNumC.Get(), numStr,
                                D2D1::RectF(tx + 6.f, ty + 28.f, tx + gw - 6.f, ty + gh - 8.f),
                                i == 0 ? c.onPrimaryContainer : c.textPrimary);
        }
        return true;
    }

    // 7. systemPro (2x2 Hero / 4x2 & 4x4 Inset Grouped List with 16px-inset 1px Dividers)
    if (k == L"systemPro") {
        struct Row {
            Text name;
            const wchar_t* key;
            Text val;
            uint32_t col;
        };
        const auto gb = reading(sys, L"memoryUsedGiB");
        const Row rows[] = {
            {L"CPU", L"cpuPercent", percent(L"cpuPercent"), c.sliderFill},
            {i18n::tr("widgets.system.memory"), L"memoryPercent",
             gb < 0 ? percent(L"memoryPercent") : std::format(L"{:.1f} GiB", gb), c.green},
            {L"GPU", L"gpuPercent", percent(L"gpuPercent"), c.purple},
        };
        drawHeader(title(i18n::tr("widgets.system.proTitle")));
        if (isSmall) {
            const double cpu = reading(sys, L"cpuPercent");
            drawCouiTabularText(rt, brush, tk, fHero.Get(), rows[0].val, D2D1::RectF(pad, 44.f, w - pad, 102.f),
                                c.textPrimary);
            drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH,
                                    static_cast<float>(std::clamp(cpu / 100.0, 0.0, 1.0)), c);
            return true;
        }
        const float listTop = pad + 28.f;
        const float listH = h - listTop - pad;
        const float rowH = listH / 3.f;
        drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
        for (int i = 0; i < 3; ++i) {
            const float ry = listTop + static_cast<float>(i) * rowH;
            if (M::shouldDrawListDivider(i, 3)) drawCouiListDivider(rt, brush, pad, w - pad, ry, c);
            drawText(rt, brush, fRow.Get(), rows[i].name, D2D1::RectF(pad + 16.f, ry + 4.f, pad + 84.f, ry + 22.f),
                     c.textSecondary);
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), rows[i].val,
                                D2D1::RectF(w - pad - 104.f, ry + 4.f, w - pad - 16.f, ry + 22.f), c.textPrimary);
            if (isTall && history[i].size() >= 2) {
                drawSparkline(d2d, rt, brush, pad + 16.f, ry + 32.f, w - pad * 2.f - 32.f, rowH - 42.f, history[i],
                              rows[i].col);
            } else {
                const double pct = reading(sys, rows[i].key);
                const float barH = isTall ? kBarH : M::kCompactProgressHeight;
                drawCouiCapsuleProgress(rt, brush, pad + 16.f, ry + rowH - barH - 4.f, w - pad * 2.f - 32.f, barH,
                                        static_cast<float>(std::clamp(pct / 100.0, 0.0, 1.0)), c, rows[i].col);
            }
        }
        return true;
    }

    // 8. todos (Inset Grouped List with 16px-inset 1px Dividers; zero inline colored status pills)
    if (k == L"todos") {
        std::vector<Object> pending;
        if (auto arr = namedArr(d.snapshot, L"todos")) {
            for (uint32_t i = 0; i < arr.Size(); ++i) {
                auto obj = arr.GetObjectAt(i);
                if (!obj.GetNamedBoolean(L"completed", false)) pending.push_back(obj);
            }
        }
        drawHeader(title(i18n::tr("widgets.todos.title")), std::to_wstring(pending.size()), c.accent);
        if (isSmall) {
            drawCouiTabularText(rt, brush, tk, fHeroCenter.Get(), std::to_wstring(pending.size()),
                                D2D1::RectF(pad, 48.f, w - pad, 106.f), c.textPrimary);
            const Text sub = pending.empty() ? i18n::tr("widgets.todos.emptyShort")
                                             : safeField(pending[0], L"title", i18n::tr("widgets.todos.itemFallback"));
            drawText(rt, brush, fCenterSub.Get(), sub, D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad),
                     c.textTertiary);
            return true;
        }
        const float listTop = pad + 28.f;
        const float listH = h - listTop - pad;
        drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
        if (pending.empty()) {
            drawText(rt, brush, fCenterSub.Get(), i18n::tr("widgets.todos.empty"),
                     D2D1::RectF(pad, listTop, w - pad, listTop + listH), c.textTertiary);
            return true;
        }
        const int maxRows = isTall ? 5 : 2;
        const int count = static_cast<int>(std::min<size_t>(static_cast<size_t>(maxRows), pending.size()));
        const float rowH = listH / static_cast<float>(count);
        for (int i = 0; i < count; ++i) {
            const float ry = listTop + static_cast<float>(i) * rowH;
            const float cy = ry + rowH * 0.5f;
            if (M::shouldDrawListDivider(i, count)) drawCouiListDivider(rt, brush, pad, w - pad, ry, c);
            brush->SetColor(D2D1::ColorF(c.accent, 1.f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 22.f, cy), 6.5f, 6.5f), brush, 1.6f);
            drawText(rt, brush, fRow.Get(),
                     safeField(pending[static_cast<size_t>(i)], L"title", i18n::tr("widgets.todos.itemFallback")),
                     D2D1::RectF(pad + 38.f, ry + 4.f, w - pad - 16.f, ry + rowH - 4.f), c.textPrimary);
            if (d.todoTargets) {
                D2D1_MATRIX_3X2_F transform{};
                rt->GetTransform(&transform);
                d.todoTargets->push_back(
                    {{(pad + 6.f) * transform._11 + transform._31, (cy - 13.f) * transform._22 + transform._32,
                      30.f * transform._11, 26.f * transform._22},
                     safeField(pending[static_cast<size_t>(i)], L"id")});
            }
        }
        return true;
    }

    // 9. focus / pomodoro (Hero Tabular Clock + 18px Capsule Progress + COUI Action Capsule)
    if (k == L"focus" || k == L"pomodoro") {
        const bool tomato = (k == L"pomodoro");
        auto timer = activeTimer(d.snapshot);
        const int minutes = static_cast<int>(reading(d.config, L"minutes", 25));
        const Text clock = safeField(timer, L"clock", std::format(L"{:02}:00", minutes));
        const bool running = timer && timer.GetNamedBoolean(L"running", false);
        const float progress = static_cast<float>(std::clamp(reading(timer, L"progress", 0.), 0., 1.));
        const Text action = i18n::tr(running ? "widgets.focus.pause"
                                     : timer ? "widgets.focus.resume"
                                             : "widgets.focus.start");
        const uint32_t barCol = tomato ? c.red : c.sliderFill;
        const auto status =
            timer ? safeField(timer, L"subtitle", i18n::tr(running ? "widgets.focus.running" : "widgets.focus.paused"))
                  : island::widget_i18n::trFormat("widgets.focus.minutes", {{L"minutes", std::to_wstring(minutes)}});
        drawHeader(title(i18n::tr(tomato ? "widgets.focus.pomodoroTitle" : "widgets.focus.title")),
                   isWide ? status : L"", running ? (tomato ? c.red : c.accent) : c.textTertiary);
        if (isSmall) {
            drawCouiTabularText(rt, brush, tk, fHero.Get(), clock, D2D1::RectF(pad, 44.f, w - pad, 102.f),
                                c.textPrimary);
            drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, progress, c, barCol);
            return true;
        }
        drawCouiTabularText(rt, brush, tk, fHero.Get(), clock, D2D1::RectF(pad, 40.f, w - pad - 108.f, 98.f),
                            c.textPrimary);
        // COUI capsule action button aligned with actionAt()
        const float btnX = w - pad - 96.f;
        const float btnY = 48.f;
        drawCouiGroupCard(rt, brush, btnX, btnY, 96.f, 36.f, running ? c.accentSolid : c.surfaceContainer, 18.f);
        auto fBtn = tk.make(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        drawText(rt, brush, fBtn.Get(), action, D2D1::RectF(btnX, btnY, btnX + 96.f, btnY + 36.f),
                 running ? c.onAccent : c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, progress, c, barCol);
        return true;
    }

    // 10. battery (Text-First Status + Bold Tabular Hero + 18px Capsule Bar)
    if (k == L"battery") {
        const int level = static_cast<int>(std::clamp(reading(sys, L"batteryPercent", 85.0), 0.0, 100.0));
        const bool charging = sys && sys.GetNamedBoolean(L"externalPower", false);
        const uint32_t barCol = (level <= 20) ? c.red : (charging ? c.green : c.sliderFill);
        drawHeader(title(i18n::tr("widgets.battery.thisPcPower")),
                   isWide ? i18n::tr(charging ? "widgets.battery.charging" : "widgets.battery.onBattery") : Text{},
                   charging ? c.green : (level <= 20 ? c.red : c.textTertiary));
        drawCouiTabularText(rt, brush, tk, fHero.Get(), std::format(L"{}%", level),
                            D2D1::RectF(pad, 44.f, w - pad, 102.f), c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH,
                                static_cast<float>(level) / 100.f, c, barCol);
        return true;
    }

    // 11. wireless (Inset Grouped Device List with 16px-inset 1px Dividers)
    if (k == L"wireless") {
        struct Dev {
            Text name;
            int pct;
        };
        std::vector<Dev> devs;
        if (auto devices = namedArr(d.snapshot, L"deviceBatteries")) {
            for (auto entry : devices) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto device = entry.GetObject();
                const int level = static_cast<int>(reading(device, L"batteryPercent"));
                if (level >= 0 && level <= 100 && device.GetNamedBoolean(L"connected", true)) {
                    devs.push_back({field(device, L"name", i18n::tr("widgets.wireless.peripheral")), level});
                }
            }
        }
        drawHeader(title(i18n::tr("widgets.wireless.title")),
                   devs.empty() ? Text{}
                                : island::widget_i18n::trFormat("widgets.wireless.deviceCount",
                                                                {{L"count", std::to_wstring(devs.size())}}));
        const float listTop = pad + 28.f;
        const float listH = h - listTop - pad;
        drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
        if (devs.empty()) {
            drawText(rt, brush, fCenterSub.Get(), i18n::tr("widgets.wireless.empty"),
                     D2D1::RectF(pad, listTop, w - pad, listTop + listH), c.textTertiary);
            return true;
        }
        const int count = static_cast<int>(std::min<size_t>(isSmall ? 2u : 3u, devs.size()));
        const float rowH = listH / static_cast<float>(count);
        for (int i = 0; i < count; ++i) {
            const float ry = listTop + static_cast<float>(i) * rowH;
            if (M::shouldDrawListDivider(i, count)) drawCouiListDivider(rt, brush, pad, w - pad, ry, c);
            drawText(rt, brush, fRow.Get(), devs[static_cast<size_t>(i)].name,
                     D2D1::RectF(pad + 16.f, ry, w - pad - 64.f, ry + rowH), c.textPrimary);
            const int pct = devs[static_cast<size_t>(i)].pct;
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), std::format(L"{}%", pct),
                                D2D1::RectF(w - pad - 64.f, ry, w - pad - 16.f, ry + rowH),
                                pct <= 20 ? c.red : c.textPrimary);
        }
        return true;
    }

    // 12. waterGoal / hydration (Title + Right Target + Hero Intake + 18px Capsule Bar)
    if (k == L"waterGoal" || k == L"hydration") {
        auto water = namedObj(namedObj(d.snapshot, L"reminderPlugins"), L"hydration");
        const int goal = static_cast<int>(std::max(250.0, reading(water, L"dailyGoalMl", 2000.0)));
        const int drank = static_cast<int>(std::max(0.0, reading(namedObj(d.snapshot, L"hydrationToday"), L"ml", 0.0)));
        const float frac = std::clamp(static_cast<float>(drank) / static_cast<float>(goal), 0.f, 1.f);
        drawHeader(title(i18n::tr("widgets.water.title")),
                   isWide ? island::widget_i18n::trFormat("widgets.water.goalMl", {{L"goal", std::to_wstring(goal)}})
                          : std::format(L"{:.0f}%", frac * 100.f));
        const Text valStr = isSmall ? std::format(L"{}", drank) : std::format(L"{} ml", drank);
        drawCouiTabularText(rt, brush, tk, fHero.Get(), valStr, D2D1::RectF(pad, 44.f, w - pad, 102.f), c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, frac, c);
        return true;
    }

    // 13. note (Clean Header + Inset Matte Note Surface)
    if (k == L"note") {
        auto body = safeField(d.config, L"text");
        drawHeader(title(i18n::tr("widgets.note.title")));
        drawCouiGroupCard(rt, brush, pad, pad + 28.f, w - pad * 2.f, h - pad * 2.f - 28.f, c.surfaceContainer);
        auto wrap = tk.make(13.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        drawText(rt, brush, wrap.Get(), body.empty() ? i18n::tr("widgets.note.placeholderLong") : body,
                 D2D1::RectF(pad + 16.f, pad + 40.f, w - pad - 16.f, h - pad - 12.f),
                 body.empty() ? c.textTertiary : c.textPrimary);
        return true;
    }

    // 14. worldClock (2x2 Hero / 4x2 & 4x4 Inset Grouped List with 16px-inset 1px Dividers)
    if (k == L"worldClock") {
        auto primary = safeField(d.config, L"city");
        if (primary.empty()) primary = L"beijing";
        if (isSmall) {
            SYSTEMTIME st = d.now;
            const bool ok = cityLocalTime(primary, st);
            drawHeader(island::widget_i18n::worldCityDisplayName(primary));
            drawCouiTabularText(rt, brush, tk, fHero.Get(), ok ? formatTimeHM(st) : L"—",
                                D2D1::RectF(pad, 44.f, w - pad, 102.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(),
                     i18n::tr((st.wHour >= 6 && st.wHour < 18) ? "widgets.worldClock.dayPeriod"
                                                               : "widgets.worldClock.nightPeriod"),
                     D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad), c.textTertiary);
            return true;
        }
        auto canonicalCity = [](View cName) -> Text {
            if (auto info = island::widget_i18n::resolveWorldCity(cName)) return info->canonicalId;
            return Text(cName);
        };
        auto hasCity = [&](const std::vector<Text>& list, View cand) {
            const auto cid = canonicalCity(cand);
            return std::any_of(list.begin(), list.end(),
                               [&](const Text& existing) { return canonicalCity(existing) == cid; });
        };
        std::vector<Text> cities{primary};
        const size_t targetCount = isTall ? 4u : 3u;
        for (const wchar_t* cand : {L"tokyo", L"newYork", L"london", L"beijing"}) {
            if (cities.size() >= targetCount) break;
            if (!hasCity(cities, cand)) cities.emplace_back(cand);
        }
        drawHeader(title(i18n::tr("widgets.worldClock.title")));
        const float listTop = pad + 28.f;
        const float listH = h - listTop - pad;
        const int n = static_cast<int>(cities.size());
        const float rowH = listH / static_cast<float>(n);
        drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
        for (int i = 0; i < n; ++i) {
            SYSTEMTIME st = d.now;
            const bool ok = cityLocalTime(cities[static_cast<size_t>(i)], st);
            const float ry = listTop + static_cast<float>(i) * rowH;
            if (M::shouldDrawListDivider(i, n)) drawCouiListDivider(rt, brush, pad, w - pad, ry, c);
            drawText(rt, brush, fRow.Get(), island::widget_i18n::worldCityDisplayName(cities[static_cast<size_t>(i)]),
                     D2D1::RectF(pad + 16.f, ry, w * 0.55f, ry + rowH), i == 0 ? c.accent : c.textPrimary);
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), ok ? formatTimeHM(st) : L"—",
                                D2D1::RectF(w * 0.55f, ry, w - pad - 16.f, ry + rowH), c.textPrimary);
        }
        return true;
    }

    // 15. aiQuota (2x2 Hero + 18px Capsule / 4x2 & 4x4 Inset Grouped List with 16px-inset 1px Dividers)
    if (k == L"aiQuota") {
        auto quota = namedObj(d.snapshot, L"aiQuota");
        struct QuotaRow {
            Text name;
            Text val;
            float frac;
        };
        std::vector<QuotaRow> rows;
        if (auto sources = namedArr(quota, L"readings")) {
            for (auto entry : sources) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto source = entry.GetObject();
                auto metrics = namedArr(source, L"metrics");
                if (!metrics) continue;
                for (auto metricEntry : metrics) {
                    if (metricEntry.ValueType() != JsonValueType::Object) continue;
                    auto metric = metricEntry.GetObject();
                    const double pct = reading(metric, L"percent", -1.0);
                    const float frac = (pct >= 0.0) ? static_cast<float>(std::clamp(pct / 100.0, 0.0, 1.0)) : 0.f;
                    rows.push_back({field(source, L"name", L"AI") + L" · " +
                                        field(metric, L"label", i18n::tr("widgets.aiQuota.quotaLabel")),
                                    field(metric, L"value", L"—"), frac});
                    if (rows.size() >= (isTall ? 4u : 2u)) break;
                }
                if (rows.size() >= (isTall ? 4u : 2u)) break;
            }
        }
        drawHeader(title(i18n::tr("widgets.aiQuota.title")));
        if (rows.empty()) {
            drawCouiGroupCard(rt, brush, pad, pad + 28.f, w - pad * 2.f, h - pad * 2.f - 28.f, c.surfaceContainer);
            drawText(rt, brush, fCenterSub.Get(), safeField(quota, L"status", i18n::tr("widgets.aiQuota.waitingSync")),
                     D2D1::RectF(pad, pad + 28.f, w - pad, h - pad), c.textTertiary);
            return true;
        }
        if (isSmall) {
            drawCouiTabularText(rt, brush, tk, fHero.Get(), rows[0].val, D2D1::RectF(pad, 44.f, w - pad, 102.f),
                                c.textPrimary);
            drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, rows[0].frac, c);
            return true;
        }
        const float listTop = pad + 28.f;
        const float listH = h - listTop - pad;
        const int n = static_cast<int>(rows.size());
        const float rowH = listH / static_cast<float>(n);
        drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
        for (int i = 0; i < n; ++i) {
            const float ry = listTop + static_cast<float>(i) * rowH;
            if (M::shouldDrawListDivider(i, n)) drawCouiListDivider(rt, brush, pad, w - pad, ry, c);
            drawText(rt, brush, fRow.Get(), rows[static_cast<size_t>(i)].name,
                     D2D1::RectF(pad + 16.f, ry + 6.f, w - pad - 96.f, ry + 26.f), c.textPrimary);
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), rows[static_cast<size_t>(i)].val,
                                D2D1::RectF(w - pad - 96.f, ry + 6.f, w - pad - 16.f, ry + 26.f), c.textPrimary);
            const float barH = isTall ? kBarH : M::kCompactProgressHeight;
            drawCouiCapsuleProgress(rt, brush, pad + 16.f, ry + rowH - barH - 8.f, w - pad * 2.f - 32.f, barH,
                                    rows[static_cast<size_t>(i)].frac, c);
        }
        return true;
    }

    // 16. quickDock / shortcuts (COUI Soft-Pill Segmented Bar on 4x2 / Clean 2x2 Tonal Grid on 2x2)
    if (k == L"quickDock" || k == L"shortcuts") {
        const std::vector<std::wstring> labels =
            (k == L"quickDock")
                ? std::vector<std::wstring>{i18n::tr("widgets.quickDock.network"),
                                            i18n::tr("widgets.quickDock.bluetooth"),
                                            i18n::tr("widgets.quickDock.display"), i18n::tr("widgets.quickDock.power")}
                : std::vector<std::wstring>{i18n::tr("widgets.shortcuts.settings"),
                                            i18n::tr("widgets.shortcuts.clipboard"),
                                            i18n::tr("widgets.shortcuts.power"), i18n::tr("widgets.shortcuts.tasks")};
        drawHeader(title(i18n::tr(k == L"quickDock" ? "widgets.quickDock.title" : "widgets.shortcuts.title")));
        if (isWide) {
            drawCouiSegmentedBar(rt, brush, tk, pad, 58.f, w - pad * 2.f, 56.f, labels, 0, c);
            return true;
        }
        const float topY = 44.f;
        const float gap = 8.f;
        const float tileW = (w - pad * 2.f - gap) * 0.5f;
        const float tileH = (h - topY - pad - gap) * 0.5f;
        for (int i = 0; i < 4; ++i) {
            const float tx = pad + static_cast<float>(i % 2) * (tileW + gap);
            const float ty = topY + static_cast<float>(i / 2) * (tileH + gap);
            drawCouiGroupCard(rt, brush, tx, ty, tileW, tileH, i == 0 ? c.primaryContainer : c.surfaceContainer);
            drawText(rt, brush, fCenterSub.Get(), labels[static_cast<size_t>(i)],
                     D2D1::RectF(tx + 4.f, ty, tx + tileW - 4.f, ty + tileH),
                     i == 0 ? c.onPrimaryContainer : c.textPrimary);
        }
        return true;
    }

    // 17. anniversary / countdown / schedule (Zero decorative icon boxes; zero inline colored pills)
    if (k == L"anniversary" || k == L"countdown" || k == L"schedule") {
        const bool isSchedule = (k == L"schedule");
        const auto date = safeField(d.config, isSchedule ? L"deadline" : L"date");
        const Text left = timeLeft(date, d.now, isSchedule);
        const Text defTitle =
            i18n::tr((k == L"anniversary") ? "widgets.anniversary.title"
                                           : (isSchedule ? "widgets.schedule.title" : "widgets.countdown.title"));
        drawHeader(title(defTitle), isSchedule ? i18n::tr("widgets.schedule.upcoming") : Text{},
                   isSchedule ? c.red : 0u);
        drawCouiTabularText(rt, brush, tk, fHeroMd.Get(), date.empty() ? i18n::tr("widgets.dateCard.unset") : left,
                            D2D1::RectF(pad, 48.f, w - pad, 104.f), c.textPrimary);
        const Text sub =
            date.empty()
                ? i18n::tr(isSchedule ? "widgets.dateCard.deadlineUnset" : "widgets.dateCard.targetUnset")
                : (k == L"countdown" ? island::widget_i18n::trFormat("widgets.dateCard.targetPrefix", {{L"date", date}})
                                     : date);
        drawText(rt, brush, fSub.Get(), sub, D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad), c.textTertiary);
        return true;
    }

    // 18. storage (Text-First Hero Free Space + Right Used % + 18px Capsule Progress)
    if (k == L"storage") {
        ULARGE_INTEGER avail{}, total{}, freeBytes{};
        float usedFrac = 0.f;
        Text freeText;
        auto drive = safeField(d.config, L"drive");
        if (drive.empty()) drive = L"C:";
        const auto root = drive.substr(0, 1) + L":\\";
        const bool ok = GetDriveTypeW(root.c_str()) == DRIVE_FIXED &&
                        GetDiskFreeSpaceExW(root.c_str(), &avail, &total, &freeBytes) && total.QuadPart > 0;
        if (!ok) {
            drawHeader(island::widget_i18n::trFormat("widgets.storage.localDisk", {{L"drive", root.substr(0, 2)}}));
            drawCouiGroupCard(rt, brush, pad, pad + 28.f, w - pad * 2.f, h - pad * 2.f - 28.f, c.surfaceContainer);
            drawText(rt, brush, fCenterSub.Get(), i18n::tr("widgets.storage.unavailable"),
                     D2D1::RectF(pad, pad + 28.f, w - pad, h - pad), c.textTertiary);
            return true;
        }
        usedFrac = static_cast<float>(1.0 - static_cast<double>(avail.QuadPart) / static_cast<double>(total.QuadPart));
        freeText = std::format(L"{:.0f} GiB", static_cast<double>(avail.QuadPart) / (1024.0 * 1024.0 * 1024.0));
        const int usedPct = static_cast<int>(std::lround(usedFrac * 100.f));
        const uint32_t barCol = (usedFrac > 0.85f) ? c.red : c.sliderFill;
        drawHeader(
            title(island::widget_i18n::trFormat("widgets.storage.localDisk", {{L"drive", root.substr(0, 2)}})),
            island::widget_i18n::trFormat("widgets.storage.usedPercent", {{L"percent", std::to_wstring(usedPct)}}),
            usedFrac > 0.85f ? c.red : c.textTertiary);
        drawCouiTabularText(rt, brush, tk, fHeroMd.Get(),
                            isSmall ? freeText
                                    : island::widget_i18n::trFormat("widgets.storage.freeSpace", {{L"free", freeText}}),
                            D2D1::RectF(pad, 48.f, w - pad, 102.f), c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, usedFrac, c, barCol);
        return true;
    }

    // 19. focusStats / screenTime (Header + Tabular Duration + 18px Capsule Progress)
    if (k == L"focusStats" || k == L"screenTime") {
        const bool isFocus = (k == L"focusStats");
        const double ms = reading(namedObj(d.snapshot, k.c_str()), L"todayMs");
        const double goal = std::max(1., reading(d.config, L"minutes", 60.));
        const int64_t mins = ms < 0 ? -1 : static_cast<int64_t>(ms / 60000.);
        const float ratio = mins < 0 ? 0.f : static_cast<float>(std::clamp(mins / goal, 0.0, 1.0));
        const Text valStr = mins < 0       ? Text(L"—")
                            : (mins >= 60) ? island::widget_i18n::trFormat("widgets.stats.hoursMinutes",
                                                                           {{L"hours", std::to_wstring(mins / 60)},
                                                                            {L"minutes", std::to_wstring(mins % 60)}})
                                           : island::widget_i18n::trFormat("widgets.focus.minutes",
                                                                           {{L"minutes", std::to_wstring(mins)}});
        const uint32_t barCol = (!isFocus && mins > goal) ? c.orange : c.sliderFill;
        drawHeader(title(i18n::tr(isFocus ? "widgets.stats.todayFocus" : "widgets.stats.screenTime")),
                   mins < 0 ? L"—" : std::format(L"{:.0f}%", (mins / goal) * 100.0),
                   (!isFocus && mins > goal) ? c.orange : c.textTertiary);
        drawCouiTabularText(rt, brush, tk, fHeroMd.Get(), valStr, D2D1::RectF(pad, 44.f, w - pad, 96.f), c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, ratio, c, barCol);
        return true;
    }

    // 20. activityRings (Clean Rings + 4x2 Inset Grouped 3-Row List with 16px-inset 1px Dividers)
    if (k == L"activityRings") {
        int total = 0, done = 0;
        if (auto tasks = namedArr(d.snapshot, L"todos")) {
            for (auto entry : tasks) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto task = entry.GetObject();
                if (field(task, L"date") != localDate(d.now) && !task.GetNamedBoolean(L"daily", false)) continue;
                ++total;
                if (task.GetNamedBoolean(L"completed", false)) ++done;
            }
        }
        const double focusMin = reading(namedObj(d.snapshot, L"focusStats"), L"todayMs") / 60000.0;
        const double water = reading(namedObj(d.snapshot, L"hydrationToday"), L"drankMl");
        const double goal =
            reading(namedObj(namedObj(d.snapshot, L"reminderPlugins"), L"hydration"), L"dailyGoalMl", 2000.0);
        const float cx = isSmall ? w * 0.5f : 76.f;
        const float cy = isSmall ? 70.f : h * 0.5f;
        drawProgressRing(d2d, rt, brush, cx, cy, 46.f, 7.f,
                         static_cast<float>(focusMin / std::max(1.0, reading(d.config, L"minutes", 60.0))),
                         c.sliderTrack, 1.f, c.red);
        drawProgressRing(d2d, rt, brush, cx, cy, 35.f, 7.f, static_cast<float>(water / std::max(1.0, goal)),
                         c.sliderTrack, 1.f, c.sliderFill);
        drawProgressRing(d2d, rt, brush, cx, cy, 24.f, 7.f,
                         static_cast<float>(done) / static_cast<float>(std::max(total, 1)), c.sliderTrack, 1.f,
                         c.green);
        if (isSmall) {
            drawText(rt, brush, fCenterSub.Get(), i18n::tr("widgets.rings.summary"),
                     D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad), c.textTertiary);
            return true;
        }
        const float rx = 148.f;
        const float rw = w - rx - pad;
        const float rh = h - pad * 2.f;
        const float rowH = rh / 3.f;
        drawCouiGroupCard(rt, brush, rx, pad, rw, rh, c.surfaceContainer);
        struct RingRow {
            Text name;
            Text val;
            uint32_t col;
        };
        const RingRow rows[3]{
            {i18n::tr("widgets.rings.focus"),
             focusMin < 0 ? Text(L"—")
                          : island::widget_i18n::trFormat("widgets.focus.minutes",
                                                          {{L"minutes", std::to_wstring(static_cast<int>(focusMin))}}),
             c.red},
            {i18n::tr("widgets.rings.water"), water < 0 ? Text(L"—") : std::format(L"{:.0f} ml", water), c.sliderFill},
            {i18n::tr("widgets.rings.todos"), std::format(L"{} / {}", done, total), c.green},
        };
        for (int i = 0; i < 3; ++i) {
            const float ry = pad + static_cast<float>(i) * rowH;
            if (M::shouldDrawListDivider(i, 3)) drawCouiListDivider(rt, brush, rx, rx + rw, ry, c);
            drawText(rt, brush, fRow.Get(), rows[i].name, D2D1::RectF(rx + 16.f, ry, rx + 76.f, ry + rowH),
                     rows[i].col);
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), rows[i].val,
                                D2D1::RectF(rx + 72.f, ry, w - pad - 16.f, ry + rowH), c.textPrimary);
        }
        return true;
    }

    // 21. habitTracker (Zero colored status pill; clean right-aligned tabular count + 7-day matte dots)
    if (k == L"habitTracker") {
        const double count = safeField(d.config, L"day") == localDate(d.now) ? reading(d.config, L"count", 0.0) : 0.0;
        const double goal = std::max(1.0, reading(d.config, L"goal", 1.0));
        const bool doneToday = count >= goal;
        drawHeader(title(i18n::tr("widgets.habit.title")), std::format(L"{:.0f} / {:.0f}", count, goal),
                   doneToday ? c.green : c.textTertiary);
        const int todayIdx = (static_cast<int>(d.now.wDayOfWeek) + 6) % 7;
        const std::array<Text, 7> kWk{
            island::widget_i18n::weekdayTinyMonFirst(0), island::widget_i18n::weekdayTinyMonFirst(1),
            island::widget_i18n::weekdayTinyMonFirst(2), island::widget_i18n::weekdayTinyMonFirst(3),
            island::widget_i18n::weekdayTinyMonFirst(4), island::widget_i18n::weekdayTinyMonFirst(5),
            island::widget_i18n::weekdayTinyMonFirst(6)};
        if (isSmall) {
            drawCouiTabularText(rt, brush, tk, fHero.Get(), std::format(L"{:.0f}", count),
                                D2D1::RectF(pad, 44.f, w - pad, 102.f), c.textPrimary);
            const float slotW = (w - pad * 2.f) / 7.f;
            for (int i = 0; i < 7; ++i) {
                const float cx = pad + slotW * (static_cast<float>(i) + 0.5f);
                const bool checked = (i == todayIdx && doneToday);
                brush->SetColor(D2D1::ColorF(checked ? c.accentSolid : c.sliderTrack, 1.f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, h - pad - 10.f), 7.f, 7.f), brush);
                if (checked) drawGlyph(d2d, rt, brush, L"check", cx, h - pad - 10.f, 8.f, c.onAccent);
            }
            return true;
        }
        drawText(rt, brush, fSub.Get(), i18n::tr(doneToday ? "widgets.habit.doneToday" : "widgets.habit.thisWeek"),
                 D2D1::RectF(pad, pad + 26.f, w - pad, pad + 44.f), c.textTertiary);
        drawCouiGroupCard(rt, brush, pad, pad + 50.f, w - pad * 2.f, h - pad * 2.f - 50.f, c.surfaceContainer);
        const float slotW = (w - pad * 2.f - 16.f) / 7.f;
        for (int i = 0; i < 7; ++i) {
            const float cx = pad + 8.f + slotW * (static_cast<float>(i) + 0.5f);
            const float cy = pad + 82.f;
            const bool checked = (i == todayIdx && doneToday);
            const bool isToday = (i == todayIdx);
            brush->SetColor(D2D1::ColorF(checked ? c.accentSolid : c.sliderTrack, 1.f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 14.f, 14.f), brush);
            if (checked) {
                drawGlyph(d2d, rt, brush, L"check", cx, cy, 12.f, c.onAccent);
            } else if (isToday) {
                brush->SetColor(D2D1::ColorF(c.accent, 1.f));
                rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 14.f, 14.f), brush, 1.6f);
            }
            drawText(rt, brush, fCenterSub.Get(), kWk[i], D2D1::RectF(cx - 12.f, cy + 18.f, cx + 12.f, cy + 34.f),
                     isToday ? c.accent : c.textTertiary);
        }
        return true;
    }

    // 22. netSpeed (Inset Grouped 2-Row List with 16px-inset 1px Divider + Tabular Speeds)
    if (k == L"netSpeed") {
        auto fmtSpeed = [&](View key) -> Text {
            const double v = reading(sys, key);
            if (v < 0.0) return L"—";
            if (v < 1024.0) return std::format(L"{:.1f} KB/s", v);
            return std::format(L"{:.2f} MB/s", v / 1024.0);
        };
        drawHeader(title(i18n::tr("widgets.net.title")), i18n::tr("widgets.net.online"), c.green);
        const float listTop = pad + 28.f;
        const float listH = h - listTop - pad;
        const float rowH = listH * 0.5f;
        drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
        struct NetRow {
            Text name;
            Text val;
            uint32_t col;
            size_t histIdx;
        };
        const NetRow rows[2]{
            {i18n::tr("widgets.net.download"), fmtSpeed(L"rxKiB"), c.sliderFill, 0},
            {i18n::tr("widgets.net.upload"), fmtSpeed(L"txKiB"), c.green, 1},
        };
        for (int i = 0; i < 2; ++i) {
            const float ry = listTop + static_cast<float>(i) * rowH;
            if (M::shouldDrawListDivider(i, 2)) drawCouiListDivider(rt, brush, pad, w - pad, ry, c);
            drawText(rt, brush, fRow.Get(), rows[i].name, D2D1::RectF(pad + 16.f, ry, pad + 64.f, ry + rowH),
                     c.textSecondary);
            if (isWide) {
                auto samples = history[3 + rows[i].histIdx];
                if (!samples.empty()) {
                    const float peak = std::max(1.f, *std::max_element(samples.begin(), samples.end()));
                    for (float& sample : samples)
                        sample /= peak;
                    drawSparkline(d2d, rt, brush, pad + 68.f, ry + 10.f, 108.f, rowH - 20.f, samples, rows[i].col);
                }
            }
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), rows[i].val,
                                D2D1::RectF(pad + 60.f, ry, w - pad - 16.f, ry + rowH), c.textPrimary);
        }
        return true;
    }

    // 23. diskSpeed (Inset Grouped 2-Row List with 16px-inset 1px Divider + Capsule Bars)
    if (k == L"diskSpeed") {
        auto fmtSpeed = [&](View key) -> std::pair<Text, float> {
            const double v = reading(sys, key);
            if (v < 0.0) return {L"—", 0.f};
            const float frac = static_cast<float>(std::clamp(v / (1024.0 * 120.0), 0.04, 1.0));
            Text s = v < 1024.0 ? std::format(L"{:.0f} KB/s", v) : std::format(L"{:.1f} MB/s", v / 1024.0);
            return {s, frac};
        };
        auto [rdStr, rdFrac] = fmtSpeed(L"readKiB");
        auto [wrStr, wrFrac] = fmtSpeed(L"writeKiB");
        drawHeader(title(i18n::tr("widgets.disk.title")), L"I/O");
        const float listTop = pad + 28.f;
        const float listH = h - listTop - pad;
        const float rowH = listH * 0.5f;
        drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
        struct IoRow {
            Text label;
            Text val;
            float frac;
            uint32_t col;
        };
        const IoRow rows[2]{{i18n::tr("widgets.disk.read"), rdStr, rdFrac, c.sliderFill},
                            {i18n::tr("widgets.disk.write"), wrStr, wrFrac, c.orange}};
        for (int i = 0; i < 2; ++i) {
            const float ry = listTop + static_cast<float>(i) * rowH;
            if (M::shouldDrawListDivider(i, 2)) drawCouiListDivider(rt, brush, pad, w - pad, ry, c);
            drawText(rt, brush, fRow.Get(), rows[i].label, D2D1::RectF(pad + 16.f, ry + 5.f, pad + 64.f, ry + 24.f),
                     c.textSecondary);
            drawCouiTabularText(rt, brush, tk, fNumR.Get(), rows[i].val,
                                D2D1::RectF(pad + 60.f, ry + 5.f, w - pad - 16.f, ry + 24.f), c.textPrimary);
            drawCouiCapsuleProgress(rt, brush, pad + 16.f, ry + rowH - M::kCompactProgressHeight - 7.f,
                                    w - pad * 2.f - 32.f, M::kCompactProgressHeight, rows[i].frac, c, rows[i].col);
        }
        return true;
    }

    // 24. cpuTemp (Zero colored status pill; Text-First Status + Tabular Temp Hero + 18px Capsule Bar)
    if (k == L"cpuTemp") {
        const double temp = reading(sys, L"cpuTemperature");
        const bool valid = (temp >= 0.0);
        const float frac = valid ? static_cast<float>(std::clamp((temp - 25.0) / 70.0, 0.05, 1.0)) : 0.f;
        const uint32_t col = !valid ? c.textTertiary : (temp < 55.0 ? c.sliderFill : (temp < 76.0 ? c.green : c.red));
        const Text status =
            i18n::tr(!valid ? "widgets.cpuTemp.disconnected"
                            : (temp < 55.0 ? "widgets.cpuTemp.cool"
                                           : (temp < 76.0 ? "widgets.cpuTemp.normal" : "widgets.cpuTemp.high")));
        const Text tempStr = valid ? std::format(L"{:.0f}°C", temp) : L"—";
        drawHeader(title(i18n::tr("widgets.cpuTemp.title")), status, col);
        drawCouiTabularText(rt, brush, tk, fHero.Get(), tempStr, D2D1::RectF(pad, 44.f, w - pad, 102.f), c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, frac, c, col);
        return true;
    }

    // 25. volumeSlider (Zero colored status pill; COUI 17 18px Capsule Sliders + Tabular %)
    if (k == L"volumeSlider") {
        const double vol = reading(sys, L"volume");
        const bool muted = sys && sys.GetNamedBoolean(L"muted", false);
        const float volFrac = (vol < 0.0 || muted) ? 0.f : static_cast<float>(std::clamp(vol / 100.0, 0.0, 1.0));
        const double bri = reading(sys, L"brightness");
        const float briFrac = static_cast<float>(std::clamp(bri / 100.0, 0.0, 1.0));
        if (isSmall) {
            drawHeader(title(i18n::tr("widgets.volume.title")), muted ? i18n::tr("widgets.volume.muted") : Text{},
                       muted ? c.red : c.textTertiary);
            drawCouiTabularText(rt, brush, tk, fHero.Get(), muted ? L"0%" : percent(L"volume"),
                                D2D1::RectF(pad, 44.f, w - pad, 102.f), c.textPrimary);
            drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, volFrac, c);
            return true;
        }
        drawHeader(title(i18n::tr("widgets.volume.comboTitle")),
                   i18n::tr(muted ? "widgets.volume.muted" : "widgets.volume.normal"), muted ? c.red : c.textTertiary);
        const float listTop = pad + 28.f;
        const float listH = h - listTop - pad;
        const float rowH = listH * 0.5f;
        drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
        drawText(rt, brush, fRow.Get(), i18n::tr("widgets.volume.systemTitle"),
                 D2D1::RectF(pad + 16.f, listTop + 6.f, pad + 116.f, listTop + 26.f), c.textPrimary);
        drawCouiTabularText(rt, brush, tk, fNumR.Get(),
                            muted ? i18n::tr("widgets.volume.muteShort") : percent(L"volume"),
                            D2D1::RectF(w - pad - 96.f, listTop + 6.f, w - pad - 16.f, listTop + 26.f), c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad + 16.f, listTop + rowH - kBarH - 6.f, w - pad * 2.f - 32.f, kBarH,
                                volFrac, c);
        drawCouiListDivider(rt, brush, pad, w - pad, listTop + rowH, c);
        drawText(rt, brush, fRow.Get(), i18n::tr("widgets.volume.screenBrightness"),
                 D2D1::RectF(pad + 16.f, listTop + rowH + 6.f, pad + 116.f, listTop + rowH + 26.f), c.textPrimary);
        drawCouiTabularText(rt, brush, tk, fNumR.Get(), percent(L"brightness"),
                            D2D1::RectF(w - pad - 96.f, listTop + rowH + 6.f, w - pad - 16.f, listTop + rowH + 26.f),
                            c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad + 16.f, listTop + listH - kBarH - 6.f, w - pad * 2.f - 32.f, kBarH,
                                briFrac, c);
        return true;
    }

    // 26. quote (Minimalist typographic card with generous whitespace)
    if (k == L"quote") {
        const std::array<Text, 3> quotes{i18n::tr("widgets.quote.default1"), i18n::tr("widgets.quote.default2"),
                                         i18n::tr("widgets.quote.default3")};
        auto text = safeField(d.config, L"text");
        if (text.empty()) text = quotes[d.now.wDay % 3];
        drawHeader(title(i18n::tr("widgets.quote.title")),
                   island::widget_i18n::formatMonthDay(d.now.wMonth, d.now.wDay));
        auto font = tk.make(isSmall ? 15.f : 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        drawText(rt, brush, font.Get(), text, D2D1::RectF(pad, pad + 32.f, w - pad, h - pad), c.textPrimary);
        return true;
    }

    // 27. appFolder (Zero multi-color icon boxes; zero status pill; 16px-inset list dividers on 4x4)
    if (k == L"appFolder") {
        auto items = namedArr(d.config, L"items");
        const uint32_t count = items ? items.Size() : 0u;
        drawHeader(title(i18n::tr("widgets.appFolder.title")),
                   island::widget_i18n::trFormat("widgets.appFolder.itemCount", {{L"count", std::to_wstring(count)}}));
        const float listTop = pad + 28.f;
        const float listH = h - listTop - pad;
        drawCouiGroupCard(rt, brush, pad, listTop, w - pad * 2.f, listH, c.surfaceContainer);
        if (count == 0u) {
            drawText(rt, brush, fCenterSub.Get(), i18n::tr("widgets.appFolder.rightClickAdd"),
                     D2D1::RectF(pad, listTop, w - pad, listTop + listH), c.textTertiary);
            return true;
        }
        const int maxRows = isTall ? 6 : (isWide ? 3 : 2);
        const int show = static_cast<int>(std::min<uint32_t>(count, static_cast<uint32_t>(maxRows)));
        const float rowH = listH / static_cast<float>(show);
        for (int i = 0; i < show; ++i) {
            const float ry = listTop + static_cast<float>(i) * rowH;
            if (M::shouldDrawListDivider(i, show)) drawCouiListDivider(rt, brush, pad, w - pad, ry, c);
            drawText(rt, brush, fRow.Get(),
                     Path(Text(items.GetStringAt(static_cast<uint32_t>(i)))).filename().wstring(),
                     D2D1::RectF(pad + 16.f, ry, w - pad - 16.f, ry + rowH), c.textPrimary);
        }
        return true;
    }

    // 28. launcher (Zero multi-color icon boxes; zero colored status pill)
    if (k == L"launcher") {
        auto target = safeField(d.config, L"target");
        auto name = Path(target).filename().wstring();
        const Text label =
            target.empty() ? i18n::tr("widgets.launcher.unconfiguredApp") : (name.empty() ? target : name);
        drawHeader(title(i18n::tr("widgets.launcher.title")),
                   i18n::tr(target.empty() ? "widgets.launcher.unconfigured" : "widgets.launcher.ready"),
                   target.empty() ? c.textTertiary : c.accent);
        drawCouiGroupCard(rt, brush, pad, pad + 32.f, w - pad * 2.f, h - pad * 2.f - 32.f, c.surfaceContainer);
        auto fApp = tk.make(isSmall ? 16.f : 20.f, DWRITE_FONT_WEIGHT_BOLD);
        drawText(rt, brush, fApp.Get(), label, D2D1::RectF(pad + 16.f, pad + 48.f, w - pad - 16.f, pad + 78.f),
                 c.textPrimary);
        drawText(rt, brush, fSub.Get(),
                 i18n::tr(target.empty() ? "widgets.launcher.rightClickTarget" : "widgets.launcher.clickToLaunch"),
                 D2D1::RectF(pad + 16.f, h - pad - 30.f, w - pad - 16.f, h - pad - 10.f), c.textTertiary);
        return true;
    }

    // 29. dropzone (Zero colored pills; preserves exact dropzoneHitTest coordinates)
    if (k == L"dropzone") {
        auto target = safeField(d.config, L"folder");
        auto name = Path(target).filename().wstring();
        auto shelfObj = namedObj(d.snapshot, L"shelf");
        auto shelfArr = namedArr(shelfObj, L"items");
        const uint32_t stagedCount = shelfArr ? shelfArr.Size() : 0u;
        const Text shelfMode = safeField(shelfObj, L"mode", safeField(d.config, L"transferMode", L"copy"));
        const bool isMove = (shelfMode == L"move");
        const bool hover = d.dropHover;
        const Text label = target.empty() ? i18n::tr("widgets.dropzone.dragHint") : (name.empty() ? target : name);
        if (isSmall) {
            drawCouiGroupCard(rt, brush, pad, pad, w - pad * 2.f, 94.f,
                              hover ? c.primaryContainer : c.surfaceContainer);
            drawText(rt, brush, fCenterSub.Get(),
                     hover
                         ? i18n::tr("widgets.dropzone.releaseToStage")
                         : (stagedCount > 0 ? island::widget_i18n::trFormat("widgets.dropzone.stagedCount",
                                                                            {{L"count", std::to_wstring(stagedCount)}})
                                            : label),
                     D2D1::RectF(pad + 10.f, pad + 26.f, w - pad - 10.f, pad + 68.f),
                     hover ? c.onPrimaryContainer : c.textPrimary);
            // Mode toggle hit target matches dropzoneHitTest: [w*0.5-34, w*0.5+34] x [116, 138]
            drawText(rt, brush, fCenterSub.Get(),
                     i18n::tr(isMove ? "widgets.dropzone.modeMove" : "widgets.dropzone.modeCopy"),
                     D2D1::RectF(w * 0.5f - 48.f, 116.f, w * 0.5f + 48.f, 138.f), c.accent);
            return true;
        }
        drawCouiGroupCard(rt, brush, pad, 20.f, 130.f, h - 40.f, hover ? c.primaryContainer : c.surfaceContainer);
        drawText(rt, brush, fCenterSub.Get(),
                 i18n::tr(hover ? "widgets.dropzone.releaseToStage"
                                : (stagedCount > 0 ? "widgets.dropzone.dragAllOut" : "widgets.dropzone.area")),
                 D2D1::RectF(pad + 8.f, h * 0.5f - 12.f, 146.f - 8.f, h * 0.5f + 12.f),
                 hover ? c.onPrimaryContainer : c.textSecondary);
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.dropzone.title")),
                 D2D1::RectF(164.f, 20.f, w - pad, 40.f), c.textSecondary);
        if (stagedCount > 0 && shelfArr) {
            const uint32_t maxRows = (h >= 240.f) ? 5u : 2u;
            const uint32_t show = std::min<uint32_t>(stagedCount, maxRows);
            const float listH = static_cast<float>(show) * 28.f;
            drawCouiGroupCard(rt, brush, 164.f, 46.f, w - pad - 164.f, listH, c.surfaceContainer);
            for (uint32_t idx = 0; idx < show; ++idx) {
                if (shelfArr.GetAt(idx).ValueType() != JsonValueType::Object) continue;
                auto row = shelfArr.GetObjectAt(idx);
                const bool isMissing = row.GetNamedBoolean(L"missing", false);
                const Text fname = safeField(row, L"name", i18n::tr("widgets.dropzone.fileFallback"));
                const float ry = 46.f + static_cast<float>(idx) * 28.f;
                if (M::shouldDrawListDivider(static_cast<int>(idx), static_cast<int>(show))) {
                    drawCouiListDivider(rt, brush, 164.f, w - pad, ry, c);
                }
                drawText(rt, brush, fSub.Get(),
                         isMissing ? island::widget_i18n::trFormat("widgets.dropzone.missingSuffix", {{L"name", fname}})
                                   : fname,
                         D2D1::RectF(178.f, ry, w - pad - 12.f, ry + 28.f), isMissing ? c.red : c.textPrimary);
            }
        } else {
            drawText(rt, brush, fSub.Get(), label, D2D1::RectF(164.f, 52.f, w - pad, 76.f), c.textTertiary);
        }
        const float pillY = h - 42.f;
        drawText(rt, brush, fRow.Get(), i18n::tr(isMove ? "widgets.dropzone.move" : "widgets.dropzone.copy"),
                 D2D1::RectF(164.f, pillY, 228.f, pillY + 22.f), c.accent);
        drawText(rt, brush, fSubR.Get(),
                 stagedCount > 0
                     ? island::widget_i18n::trFormat("widgets.dropzone.stagedCount",
                                                     {{L"count", std::to_wstring(stagedCount)}})
                     : i18n::tr(target.empty() ? "widgets.dropzone.selectFolder" : "widgets.dropzone.folderReady"),
                 D2D1::RectF(228.f, pillY, w - pad, pillY + 22.f), c.textTertiary);
        return true;
    }

    // 30. clipboard (Zero Win+V pill; zero circle icon box)
    if (k == L"clipboard") {
        const bool hasContent = IsClipboardFormatAvailable(CF_HDROP) || IsClipboardFormatAvailable(CF_DIB) ||
                                IsClipboardFormatAvailable(CF_UNICODETEXT) || CountClipboardFormats() != 0;
        const Text type = i18n::tr(IsClipboardFormatAvailable(CF_HDROP)         ? "widgets.clipboard.file"
                                   : IsClipboardFormatAvailable(CF_DIB)         ? "widgets.clipboard.image"
                                   : IsClipboardFormatAvailable(CF_UNICODETEXT) ? "widgets.clipboard.text"
                                   : CountClipboardFormats()                    ? "widgets.clipboard.other"
                                                                                : "widgets.clipboard.empty");
        drawHeader(title(i18n::tr("widgets.clipboard.title")), L"Win+V");
        drawCouiGroupCard(rt, brush, pad, pad + 30.f, w - pad * 2.f, h - pad * 2.f - 30.f, c.surfaceContainer);
        auto fType = tk.make(24.f, DWRITE_FONT_WEIGHT_BOLD);
        drawText(rt, brush, fType.Get(), type, D2D1::RectF(pad + 16.f, pad + 44.f, w - pad - 16.f, pad + 76.f),
                 c.textPrimary);
        drawText(rt, brush, fSub.Get(), i18n::tr(hasContent ? "widgets.clipboard.ready" : "widgets.clipboard.waiting"),
                 D2D1::RectF(pad + 16.f, h - pad - 30.f, w - pad - 16.f, h - pad - 10.f), c.textTertiary);
        return true;
    }

    // 31. whiteNoise (Zero green status pill; preserves actionAt() coordinates)
    if (k == L"whiteNoise") {
        const bool playing = (noiseOwner == d.id && !d.id.empty());
        drawHeader(title(i18n::tr("widgets.whiteNoise.title")),
                   i18n::tr(playing ? "widgets.music.playing" : "widgets.music.paused"),
                   playing ? c.accent : c.textTertiary);
        static constexpr float kEq[6]{0.42f, 0.84f, 0.60f, 0.94f, 0.52f, 0.72f};
        if (isSmall) {
            const float bx0 = 36.f;
            for (int i = 0; i < 6; ++i) {
                const float bh = (playing ? kEq[i] : 0.24f) * 44.f;
                const float bx = bx0 + static_cast<float>(i) * 15.f;
                brush->SetColor(D2D1::ColorF(playing ? c.sliderFill : c.sliderTrack, 1.f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, 100.f - bh, bx + 8.f, 100.f), 4.f, 4.f),
                                         brush);
            }
            drawText(rt, brush, fCenterSub.Get(),
                     i18n::tr(playing ? "widgets.whiteNoise.clickPause" : "widgets.whiteNoise.clickPlay"),
                     D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad), c.textTertiary);
            return true;
        }
        drawText(rt, brush, fSub.Get(),
                 i18n::tr(playing ? "widgets.whiteNoise.clickRightPause" : "widgets.whiteNoise.clickRightPlay"),
                 D2D1::RectF(pad, pad + 30.f, w - 96.f, pad + 50.f), c.textTertiary);
        for (int i = 0; i < 6; ++i) {
            const float bh = (playing ? kEq[i] : 0.24f) * 40.f;
            const float bx = pad + static_cast<float>(i) * 14.f;
            brush->SetColor(D2D1::ColorF(playing ? c.sliderFill : c.sliderTrack, 1.f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, h - pad - bh, bx + 7.f, h - pad), 3.5f, 3.5f),
                                     brush);
        }
        const float cx = w - 46.f, cy = 104.f;
        brush->SetColor(D2D1::ColorF(playing ? c.accentSolid : c.surfaceContainer, 1.f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 24.f, 24.f), brush);
        drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", cx, cy, 16.f, playing ? c.onAccent : c.textPrimary);
        return true;
    }

    // 32. yearProgress (Title + Right Remaining Days + Tabular % Hero + 18px Capsule Progress)
    if (k == L"yearProgress") {
        int passed = d.now.wDay;
        for (int month = 1; month < d.now.wMonth; ++month)
            passed += daysInMonth(d.now.wYear, month);
        const int totalDays = ((d.now.wYear % 4 == 0 && d.now.wYear % 100 != 0) || d.now.wYear % 400 == 0) ? 366 : 365;
        passed = std::clamp(passed, 1, totalDays);
        const float frac = static_cast<float>(passed) / static_cast<float>(totalDays);
        drawHeader(title(i18n::tr("widgets.yearProgress.title")),
                   island::widget_i18n::trFormat("widgets.yearProgress.daysLeft",
                                                 {{L"days", std::to_wstring(totalDays - passed)}}));
        drawCouiTabularText(rt, brush, tk, fHero.Get(), std::format(L"{:.1f}%", frac * 100.f),
                            D2D1::RectF(pad, 44.f, w - pad, 102.f), c.textPrimary);
        drawCouiCapsuleProgress(rt, brush, pad, h - pad - kBarH, w - pad * 2.f, kBarH, frac, c);
        return true;
    }

    // 33. uptime (Zero green status pill; Text-First Status + Tabular Duration Hero)
    if (k == L"uptime") {
        const int64_t minutes = static_cast<int64_t>(GetTickCount64() / 60000);
        const int64_t days = minutes / 1440;
        const int64_t hrs = (minutes / 60) % 24;
        const int64_t mins = minutes % 60;
        const Text durStr =
            days > 0 ? island::widget_i18n::trFormat("widgets.uptime.daysHours", {{L"days", std::to_wstring(days)},
                                                                                  {L"hours", std::to_wstring(hrs)}})
            : hrs > 0
                ? island::widget_i18n::trFormat("widgets.stats.hoursMinutes",
                                                {{L"hours", std::to_wstring(hrs)}, {L"minutes", std::to_wstring(mins)}})
                : island::widget_i18n::trFormat("widgets.focus.minutes", {{L"minutes", std::to_wstring(mins)}});
        drawHeader(title(i18n::tr("widgets.uptime.title")), isWide ? i18n::tr("widgets.uptime.stable") : Text{},
                   c.green);
        drawCouiTabularText(rt, brush, tk, fHeroMd.Get(), durStr, D2D1::RectF(pad, 48.f, w - pad, 102.f),
                            c.textPrimary);
        drawText(rt, brush, fSub.Get(), i18n::tr("widgets.uptime.sinceBoot"),
                 D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad), c.textTertiary);
        return true;
    }

    // 34. today / fallback (Text-First Clock & Task + 4x2 Inset Grouped 3-Row Metrics with 16px-inset 1px Dividers)
    const auto dateStr = island::widget_i18n::formatMonthDaySpaceWeekday(d.now.wMonth, d.now.wDay, d.now.wDayOfWeek);
    drawHeader(title(i18n::tr("widgets.today.title")), isWide ? dateStr : L"");
    drawCouiTabularText(rt, brush, tk, fHero.Get(), formatTimeHM(d.now),
                        D2D1::RectF(pad, 44.f, isWide ? 168.f : w - pad, 102.f), c.textPrimary);
    drawText(rt, brush, fSub.Get(), nextTask(d), D2D1::RectF(pad, h - pad - 20.f, isWide ? 168.f : w - pad, h - pad),
             c.textTertiary);
    if (isWide) {
        const float rx = 180.f;
        const float rw = w - rx - pad;
        const float top = pad + 28.f;
        const float listH = h - top - pad;
        const float rowH = listH / 3.f;
        drawCouiGroupCard(rt, brush, rx, top, rw, listH, c.surfaceContainer);
        struct MiniStat {
            Text name;
            Text val;
        };
        const MiniStat stats[3]{
            {L"CPU", percent(L"cpuPercent")},
            {i18n::tr("widgets.system.memory"), percent(L"memoryPercent")},
            {i18n::tr("widgets.today.battery"), percent(L"batteryPercent")},
        };
        const auto statCols = M::wideStatRowColumns(rx, rx + rw);
        for (int i = 0; i < 3; ++i) {
            const float ry = top + static_cast<float>(i) * rowH;
            if (M::shouldDrawListDivider(i, 3)) drawCouiListDivider(rt, brush, rx, rx + rw, ry, c);
            if (statCols.valid()) {
                drawText(rt, brush, fSub.Get(), stats[i].name,
                         D2D1::RectF(statCols.labelLeft, ry, statCols.labelRight, ry + rowH), c.textTertiary);
                drawCouiTabularText(rt, brush, tk, fNumR.Get(), stats[i].val,
                                    D2D1::RectF(statCols.valueLeft, ry, statCols.valueRight, ry + rowH), c.textPrimary);
            }
        }
    }
    return true;
}

void paintWidgetContent(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
                        float w, float h, const WidgetRenderData& d, const AppleTokens& c) {
    if (c.coui && paintCouiWidgetContent(d2d, rt, brush, tk, w, h, d, c)) {
        return;
    }
    using CM = island::classic_widget::ClassicWidgetMetrics;
    const bool isWide = (w >= 260.f);
    const bool isTall = (h >= 260.f);
    const bool isSmall = (!isWide && !isTall);
    const float pad = CM::cardPadding(w, h);
    const float innerR = CM::innerRadius(kOuterRadius, pad);
    const auto& k = d.kind;

    // agent-widgets typographic scale: all auxiliary labels >= 11pt, numeric heroes use tabular figures (tnum).
    auto fHeroImpact =
        tk.make(isSmall ? 40.f : 44.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fHeroAiry = tk.make(36.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fTitle = tk.make(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    auto fSub = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL);
    auto fWhisper = tk.make(11.5f, DWRITE_FONT_WEIGHT_NORMAL);
    auto fWhisperR = tk.make(11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    auto fNumBold = tk.make(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
    auto fNumR = tk.make(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
    auto fCenterWhisp = tk.make(11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);

    const auto sys = namedObj(d.snapshot, L"systemMetrics");
    auto title = [&](View fallback) {
        auto text = safeField(d.config, L"title");
        return text.empty() ? Text(fallback) : text;
    };

    auto percent = [&](const wchar_t* fieldName) {
        auto n = reading(sys, fieldName);
        return n < 0 ? Text(L"—") : std::format(L"{:.0f}%", n);
    };
    if (k == L"plugin") {
        auto id = safeField(d.config, L"pluginId");
        auto plugin = desktopPlugin(d.snapshot, id);
        auto blocks = namedArr(namedObj(plugin, L"views"), L"desktop");
        drawText(rt, brush, fTitle.Get(), safeField(plugin, L"name", i18n::tr("widgets.plugin.fallbackName")),
                 D2D1::RectF(pad, pad, w - pad, pad + 22.f), c.textPrimary);
        if (!blocks || !blocks.Size()) {
            drawText(rt, brush, fSub.Get(), i18n::tr("widgets.plugin.unavailable"),
                     D2D1::RectF(pad, pad + 28.f, w - pad, h - pad), c.textSecondary, c.textSecondaryAlpha);
            return;
        }
        float y = pad + 28.f;
        const auto buttons = desktopPluginButtons(plugin);
        const float bodyBottom = buttons.empty() ? h - pad : h - 49.f;
        const float step =
            std::min(28.f, (bodyBottom - y) / std::max(1.f, static_cast<float>(blocks.Size() - buttons.size())));
        const auto font = tk.make(std::clamp(step - 2.f, CM::kMinFontPt, 13.f));
        for (auto entry : blocks) {
            if (step < 12.f) break;
            auto block = entry.GetObject();
            auto kind = field(block, L"kind");
            if (kind == L"button") continue;
            auto label = field(block, L"label"), value = field(block, L"text");
            if (kind == L"divider")
                drawDivider(rt, brush, pad, w - pad, y + step * 0.5f, c);
            else {
                if (!label.empty()) value = value.empty() ? label : label + L"  " + value;
                drawText(rt, brush, font.Get(), value, D2D1::RectF(pad, y, w - pad, y + step), c.textPrimary);
                if (kind == L"progress")
                    drawRangeBar(rt, brush, pad, y + step - 3.f, w - pad * 2.f, 3.f, 0.f,
                                 static_cast<float>(block.GetNamedNumber(L"value", 0)), c, c.blue);
            }
            y += step;
        }
        for (unsigned index = 0; index < buttons.size(); ++index) {
            const auto& button = buttons[index];
            auto box = extensionButtonBox(w, h, index, static_cast<unsigned>(buttons.size()));
            if (box.width <= 0.f) continue;
            auto rect = D2D1::RectF(box.left, box.top, box.left + box.width, box.top + box.height);
            const float btnR = std::min(10.f, innerR);
            brush->SetColor(D2D1::ColorF(c.blue, button.enabled ? 0.18f : 0.08f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rect, btnR, btnR), brush);
            auto centered = tk.make(11.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, centered.Get(), button.label, rect, button.enabled ? c.blue : c.textSecondary);
        }
        return;
    }
    auto monthGrid = [&](float x, float top, float width, float bottom, bool compact) {
        const int first = firstWeekdayOfMonth(d.now.wYear, d.now.wMonth);
        const int days = daysInMonth(d.now.wYear, d.now.wMonth);
        const int rows = (first + days + 6) / 7;
        const surface_layout::Axis columns{width, 0, 0, 0};
        const surface_layout::Axis lines{bottom - top, 0, 0, 0};
        const float radius = compact ? 8.5f : 13.5f;
        auto label = tk.make(compact ? 11.f : 12.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto number =
            tk.make(compact ? 11.f : 15.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
        const std::array<Text, 7> week{island::widget_i18n::weekdayTiny(0), island::widget_i18n::weekdayTiny(1),
                                       island::widget_i18n::weekdayTiny(2), island::widget_i18n::weekdayTiny(3),
                                       island::widget_i18n::weekdayTiny(4), island::widget_i18n::weekdayTiny(5),
                                       island::widget_i18n::weekdayTiny(6)};
        for (int col = 0; col < 7; ++col) {
            const auto track = columns.span(7, col);
            const float left = x + track.start, right = left + track.length;
            const bool weekend = col == 0 || col == 6;
            drawText(rt, brush, label.Get(), week[col], D2D1::RectF(left, top - 20.f, right, top - 2.f),
                     c.textSecondary, c.textSecondaryAlpha);
            for (int row = 0; row < rows; ++row) {
                const int day = row * 7 + col - first + 1;
                if (day < 1 || day > days) continue;
                const auto line = lines.span(rows, row);
                const float cy = top + line.start + line.length * .5f;
                const bool today = day == d.now.wDay;
                if (today) {
                    brush->SetColor(D2D1::ColorF(c.badgeFill));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F((left + right) * .5f, cy), radius, radius), brush);
                }
                drawTabularText(rt, brush, tk, number.Get(), std::to_wstring(day),
                                D2D1::RectF(left, cy - 10.f, right, cy + 10.f), today ? c.badgeText : c.textPrimary,
                                weekend && !today ? 0.68f : 1.f);
            }
        }
    };
    if (k == L"clock") {
        const auto date = island::widget_i18n::formatMonthDaySpaceWeekday(d.now.wMonth, d.now.wDay, d.now.wDayOfWeek);
        const auto secText = std::format(L":{:02}", d.now.wSecond);
        if (isTall) {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.clock.localTime")),
                     D2D1::RectF(pad, pad, w * 0.55f, pad + 20.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fWhisperR.Get(), date, D2D1::RectF(w * 0.45f, pad, w - pad, pad + 20.f), c.red);
            auto timeFont = tk.make(54.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawTabularText(rt, brush, tk, timeFont.Get(), formatTimeHM(d.now),
                            D2D1::RectF(pad - 1.f, pad + 24.f, w - pad - 54.f, pad + 84.f), c.textPrimary);
            auto secFont = tk.make(20.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
            drawTabularText(rt, brush, tk, secFont.Get(), secText,
                            D2D1::RectF(w - pad - 56.f, pad + 48.f, w - pad, pad + 78.f), c.red);
            drawRangeBar(rt, brush, pad, pad + 92.f, w - pad * 2.f, 4.f, 0.f, d.now.wSecond / 60.f, c, c.red);
            drawClassicSubCard(rt, brush, pad, pad + 108.f, w - pad * 2.f, h - pad * 2.f - 108.f, innerR, c);
            monthGrid(pad + 8.f, pad + 136.f, w - pad * 2.f - 16.f, h - pad - 10.f, true);
        } else if (isSmall) {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.clock.localTime")),
                     D2D1::RectF(pad, pad, w - pad - 34.f, pad + 20.f), c.textSecondary, c.textSecondaryAlpha);
            drawTabularText(rt, brush, tk, fWhisperR.Get(), secText,
                            D2D1::RectF(w - pad - 36.f, pad, w - pad, pad + 20.f), c.red);
            auto timeFont = tk.make(42.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawTabularText(rt, brush, tk, timeFont.Get(), formatTimeHM(d.now),
                            D2D1::RectF(pad - 1.f, 44.f, w - pad, 96.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), date, D2D1::RectF(pad, 102.f, w - pad, 122.f), c.textSecondary,
                     c.textSecondaryAlpha);
            drawRangeBar(rt, brush, pad, h - pad - 6.f, w - pad * 2.f, 5.f, 0.f, d.now.wSecond / 60.f, c, c.red);
        } else {
            const float leftW = 138.f;
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.clock.localTime")),
                     D2D1::RectF(pad, pad, pad + leftW, pad + 20.f), c.textSecondary, c.textSecondaryAlpha);
            auto timeFont = tk.make(40.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawTabularText(rt, brush, tk, timeFont.Get(), formatTimeHM(d.now),
                            D2D1::RectF(pad - 1.f, 42.f, pad + leftW, 92.f), c.textPrimary);
            drawRangeBar(rt, brush, pad, 102.f, leftW - 6.f, 4.f, 0.f, d.now.wSecond / 60.f, c, c.red);
            drawText(rt, brush, fSub.Get(), date, D2D1::RectF(pad, 114.f, pad + leftW, 136.f), c.textSecondary,
                     c.textSecondaryAlpha);
            const float rx = 166.f;
            drawClassicSubCard(rt, brush, rx, pad, w - rx - pad, h - pad * 2.f, innerR, c);
            monthGrid(rx + 6.f, pad + 24.f, w - rx - pad - 12.f, h - pad - 6.f, true);
        }
        return;
    }
    // 2. analogClock —— 60 刻度方圆轮廓 + 极简指针 + 4x2 本地化数字对照
    if (k == L"analogClock") {
        const float side = isSmall ? w : 156.f;
        const float ox = isSmall ? 0.f : 4.f;
        const float oy = isSmall ? 0.f : (h - side) * 0.5f;
        drawSquircleTicks(d2d, rt, brush, ox, oy, side, 0, 60, c.textPrimary, c.textSecondary,
                          c.textSecondaryAlpha * 0.55f);
        const float cx = ox + side * 0.5f, cy = oy + side * 0.5f, r = side * 0.34f;
        const float hAng = ((d.now.wHour % 12) + d.now.wMinute / 60.f) * kPi / 6.f;
        const float mAng = (d.now.wMinute + d.now.wSecond / 60.f) * kPi / 30.f;
        const float sAng = d.now.wSecond * kPi / 30.f;
        auto cap = roundStroke(d2d);
        // Subtle inner date pill on 2x2 so center-lower dial feels purposeful without clutter.
        if (isSmall) {
            drawTabularText(rt, brush, tk, fCenterWhisp.Get(), std::to_wstring(d.now.wDay),
                            D2D1::RectF(cx - 18.f, cy + r * 0.38f, cx + 18.f, cy + r * 0.38f + 16.f), c.textSecondary,
                            c.textSecondaryAlpha);
        }
        brush->SetColor(D2D1::ColorF(c.textPrimary, 1.f));
        rt->DrawLine(D2D1::Point2F(cx, cy),
                     D2D1::Point2F(cx + std::sin(hAng) * r * 0.56f, cy - std::cos(hAng) * r * 0.56f), brush, 3.6f,
                     cap.Get());
        rt->DrawLine(D2D1::Point2F(cx, cy),
                     D2D1::Point2F(cx + std::sin(mAng) * r * 0.88f, cy - std::cos(mAng) * r * 0.88f), brush, 2.4f,
                     cap.Get());
        brush->SetColor(D2D1::ColorF(c.red, 1.f));
        rt->DrawLine(D2D1::Point2F(cx - std::sin(sAng) * r * 0.22f, cy + std::cos(sAng) * r * 0.22f),
                     D2D1::Point2F(cx + std::sin(sAng) * r * 0.96f, cy - std::cos(sAng) * r * 0.96f), brush, 1.4f,
                     cap.Get());
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.2f, 3.2f), brush);
        if (isWide) {
            const float rx = 172.f;
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.clock.analogTitle")),
                     D2D1::RectF(rx, pad + 4.f, w - pad, pad + 24.f), c.red);
            drawTabularText(rt, brush, tk, fHeroImpact.Get(), formatTimeHM(d.now),
                            D2D1::RectF(rx - 1.f, 44.f, w - pad, 102.f), c.textPrimary);
            const auto dt = island::widget_i18n::formatMonthDaySpaceWeekday(d.now.wMonth, d.now.wDay, d.now.wDayOfWeek);
            drawText(rt, brush, fSub.Get(), dt, D2D1::RectF(rx, 108.f, w - pad, 128.f), c.textSecondary,
                     c.textSecondaryAlpha);
            drawRangeBar(rt, brush, rx, h - pad - 6.f, w - pad - rx, 4.f, 0.f, d.now.wSecond / 60.f, c, c.red);
        }
        return;
    }

    if (k == L"calendar" || (k == L"miniCalendar" && isTall)) {
        const auto month = island::widget_i18n::monthLabel(d.now.wMonth);
        if (isTall) {
            auto heading = tk.make(22.f, DWRITE_FONT_WEIGHT_BOLD);
            drawText(rt, brush, heading.Get(), month, D2D1::RectF(pad, pad, w - 108.f, pad + 28.f), c.red);
            drawTabularText(rt, brush, tk, fNumR.Get(), std::to_wstring(d.now.wYear),
                            D2D1::RectF(w - 104.f, pad + 4.f, w - pad, pad + 26.f), c.textSecondary,
                            c.textSecondaryAlpha);
            drawClassicSubCard(rt, brush, pad, pad + 38.f, w - pad * 2.f, h - pad * 2.f - 84.f, innerR, c);
            monthGrid(pad + 8.f, pad + 64.f, w - pad * 2.f - 16.f, h - pad - 52.f, false);
            drawClassicSubCard(rt, brush, pad, h - pad - 38.f, w - pad * 2.f, 38.f, std::min(10.f, innerR), c);
            brush->SetColor(D2D1::ColorF(c.red, 1.f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 14.f, h - pad - 19.f), 3.5f, 3.5f), brush);
            drawText(rt, brush, fSub.Get(), nextTask(d),
                     D2D1::RectF(pad + 24.f, h - pad - 30.f, w - pad - 10.f, h - pad - 8.f), c.textPrimary);
        } else {
            const float right = isWide ? 148.f : w - pad;
            auto day =
                tk.make(isSmall ? 52.f : 54.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawText(rt, brush, fTitle.Get(), month + L" · " + weekdayCn(d.now.wDayOfWeek),
                     D2D1::RectF(pad, pad, right, pad + 20.f), c.red);
            drawTabularText(rt, brush, tk, day.Get(), std::to_wstring(d.now.wDay),
                            D2D1::RectF(pad - 2.f, pad + 22.f, right, pad + 88.f), c.textPrimary);
            drawDivider(rt, brush, pad, right, h - pad - 28.f, c);
            drawText(rt, brush, fWhisper.Get(), nextTask(d), D2D1::RectF(pad, h - pad - 22.f, right, h - pad),
                     c.textSecondary, c.textSecondaryAlpha);
            if (isWide) {
                const float rx = 160.f;
                drawClassicSubCard(rt, brush, rx, pad, w - rx - pad, h - pad * 2.f, innerR, c);
                monthGrid(rx + 6.f, pad + 24.f, w - rx - pad - 12.f, h - pad - 6.f, true);
            }
        }
        return;
    }
    // 4. weather & daylight
    if (k == L"weather" || k == L"daylight") {
        auto data = d.widgetData;
        auto city = safeField(d.config, L"city");
        if (city.empty()) city = safeField(namedObj(d.snapshot, L"settings"), L"WeatherCity");
        auto global = namedObj(d.snapshot, L"weather");
        if (!data && (city.empty() || safeField(global, L"city") == city)) data = global;
        city = safeField(data, L"city", city);
        if (!data || !data.HasKey(L"temperature")) {
            drawText(rt, brush, fTitle.Get(),
                     city.empty()
                         ? i18n::tr(k == L"daylight" ? "widgets.weather.daylightTitle" : "widgets.weather.title")
                         : city,
                     D2D1::RectF(pad, pad, w - pad, pad + 22.f), c.textPrimary);
            drawClassicSubCard(rt, brush, pad, pad + 28.f, w - pad * 2.f, h - pad * 2.f - 52.f, innerR, c);
            drawGlyph(d2d, rt, brush, k == L"daylight" ? L"sun" : L"cloud", w * 0.5f, h * 0.5f - 4.f,
                      isTall ? 56.f : 32.f, c.blue, 0.85f);
            drawText(rt, brush, fWhisper.Get(),
                     city.empty() ? i18n::tr("widgets.weather.cityUnconfigured")
                                  : safeField(data, L"error", i18n::tr("widgets.weather.syncing")),
                     D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad), c.textSecondary, c.textSecondaryAlpha);
            return;
        }
        auto rise = field(data, L"sunrise", L"—"), set = field(data, L"sunset", L"—");
        Text stale = data.GetNamedBoolean(L"stale", false) ? i18n::tr("widgets.weather.cachedSuffix") : Text{};
        if (k == L"daylight") {
            const int nowMin = static_cast<int>(d.now.wHour) * 60 + static_cast<int>(d.now.wMinute);
            const int riseMin = parseClockMinutes(rise, 372);
            const int setMin = std::max(riseMin + 60, parseClockMinutes(set, 1104));
            const bool isDay = (nowMin >= riseMin && nowMin <= setMin);
            float sunFrac = 0.5f;
            if (isDay) {
                sunFrac = 0.25f + 0.50f * (static_cast<float>(nowMin - riseMin) / static_cast<float>(setMin - riseMin));
            } else {
                sunFrac = nowMin < riseMin ? 0.12f : 0.88f;
            }
            const uint32_t accentCol = isDay ? c.amber : c.blue;
            drawText(rt, brush, fTitle.Get(),
                     title(city.empty() ? i18n::tr("widgets.weather.daylightTitle") : city + stale),
                     D2D1::RectF(pad, pad, w - pad - 62.f, pad + 22.f), c.textPrimary);
            drawClassicPill(rt, brush, tk, w - pad - 58.f, pad - 1.f, 58.f, 22.f,
                            i18n::tr(isDay ? "widgets.weather.daytime" : "widgets.weather.nighttime"), accentCol, 0.16f,
                            accentCol, 1.f, 11.f, true);
            drawHorizonWave(d2d, rt, brush, pad, pad + 30.f, w - pad * 2.f, h - pad * 2.f - 58.f, sunFrac, c);
            drawTabularText(rt, brush, tk, fWhisper.Get(),
                            island::widget_i18n::trFormat("widgets.weather.sunriseValue", {{L"time", rise}}),
                            D2D1::RectF(pad, h - pad - 18.f, w * 0.5f, h - pad), c.textSecondary, c.textSecondaryAlpha);
            drawTabularText(rt, brush, tk, fWhisperR.Get(),
                            island::widget_i18n::trFormat("widgets.weather.sunsetValue", {{L"time", set}}),
                            D2D1::RectF(w * 0.5f, h - pad - 18.f, w - pad, h - pad), c.textSecondary,
                            c.textSecondaryAlpha);
            return;
        }
        const int wCode = static_cast<int>(reading(data, L"code"));
        Text condText = island::widget_i18n::weatherConditionText(wCode);
        const wchar_t* wGlyph = (wCode == 0) ? L"sun" : (wCode >= 61 ? L"rain" : L"cloud");
        const uint32_t glyphCol = (wCode == 0) ? c.amber : (wCode >= 61 ? c.blue : c.cyan);
        const double temp = reading(data, L"temperature");
        const bool hasRange = data.HasKey(L"low") && data.HasKey(L"high");
        const double lo = reading(data, L"low", temp), hi = reading(data, L"high", temp);
        const float tempPos = static_cast<float>(std::clamp((temp - lo) / std::max(1., hi - lo), 0., 1.));
        const Text tempNum = std::format(L"{:.0f}°", temp);
        if (isTall) {
            drawText(rt, brush, fTitle.Get(), city.empty() ? i18n::tr("widgets.weather.title") : city + stale,
                     D2D1::RectF(pad, pad, w - pad, pad + 22.f), c.textSecondary, c.textSecondaryAlpha);
            auto hero = tk.make(64.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawTabularText(rt, brush, tk, hero.Get(), tempNum, D2D1::RectF(pad, 44.f, w - 100.f, 122.f),
                            c.textPrimary);
            drawClassicSubCard(rt, brush, w - pad - 76.f, 44.f, 76.f, 76.f, innerR, c);
            drawGlyph(d2d, rt, brush, wGlyph, w - pad - 38.f, 82.f, 42.f, glyphCol);
            drawText(rt, brush, fTitle.Get(), condText, D2D1::RectF(pad, 130.f, w - pad, 152.f), c.textPrimary);
            if (hasRange) {
                drawRangeBar(rt, brush, pad, 166.f, w - pad * 2.f, 6.f, 0.f, tempPos, c, glyphCol);
                drawTabularText(
                    rt, brush, tk, fSub.Get(),
                    island::widget_i18n::trFormat("widgets.weather.lowTemp", {{L"temp", std::format(L"{:.0f}", lo)}}),
                    D2D1::RectF(pad, 180.f, w * 0.5f, 200.f), c.textSecondary, c.textSecondaryAlpha);
                drawTabularText(
                    rt, brush, tk, fWhisperR.Get(),
                    island::widget_i18n::trFormat("widgets.weather.highTemp", {{L"temp", std::format(L"{:.0f}", hi)}}),
                    D2D1::RectF(w * 0.5f, 180.f, w - pad, 200.f), c.textSecondary, c.textSecondaryAlpha);
            }
            const float boxTop = 216.f;
            const float boxH = h - pad - boxTop;
            const float halfW = (w - pad * 2.f - 10.f) * 0.5f;
            drawClassicSubCard(rt, brush, pad, boxTop, halfW, boxH, innerR, c);
            drawClassicSubCard(rt, brush, pad + halfW + 10.f, boxTop, halfW, boxH, innerR, c);
            drawText(rt, brush, fWhisper.Get(), i18n::tr("widgets.weather.sunrise"),
                     D2D1::RectF(pad + 12.f, boxTop + 14.f, pad + halfW - 12.f, boxTop + 32.f), c.textSecondary,
                     c.textSecondaryAlpha);
            drawText(rt, brush, fWhisper.Get(), i18n::tr("widgets.weather.sunset"),
                     D2D1::RectF(pad + halfW + 22.f, boxTop + 14.f, w - pad - 12.f, boxTop + 32.f), c.textSecondary,
                     c.textSecondaryAlpha);
            auto hour = tk.make(26.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawTabularText(rt, brush, tk, hour.Get(), rise,
                            D2D1::RectF(pad + 12.f, boxTop + 44.f, pad + halfW - 12.f, boxTop + 80.f), c.textPrimary);
            drawTabularText(rt, brush, tk, hour.Get(), set,
                            D2D1::RectF(pad + halfW + 22.f, boxTop + 44.f, w - pad - 12.f, boxTop + 80.f),
                            c.textPrimary);
            return;
        }
        if (isSmall) {
            drawText(rt, brush, fTitle.Get(), city.empty() ? i18n::tr("widgets.weather.title") : city + stale,
                     D2D1::RectF(pad, pad, w - pad - 28.f, pad + 20.f), c.textSecondary, c.textSecondaryAlpha);
            drawGlyph(d2d, rt, brush, wGlyph, w - pad - 12.f, pad + 10.f, 20.f, glyphCol);
            auto hero = tk.make(44.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawTabularText(rt, brush, tk, hero.Get(), tempNum, D2D1::RectF(pad, 36.f, w - pad, 90.f), c.textPrimary);
            drawText(rt, brush, fTitle.Get(), condText, D2D1::RectF(pad, 94.f, w - pad, 114.f), c.textPrimary);
            if (hasRange) {
                drawRangeBar(rt, brush, pad, 118.f, w - pad * 2.f, 4.f, 0.f, tempPos, c, glyphCol);
                drawTabularText(
                    rt, brush, tk, fWhisper.Get(),
                    island::widget_i18n::trFormat("widgets.weather.highLow", {{L"high", std::format(L"{:.0f}", hi)},
                                                                              {L"low", std::format(L"{:.0f}", lo)}}),
                    D2D1::RectF(pad, h - pad - 18.f, w - pad, h - pad), c.textSecondary, c.textSecondaryAlpha);
            }
        } else {
            drawText(rt, brush, fTitle.Get(), city.empty() ? i18n::tr("widgets.weather.title") : city + stale,
                     D2D1::RectF(pad, pad, 184.f, pad + 20.f), c.textSecondary, c.textSecondaryAlpha);
            drawTabularText(rt, brush, tk, fHeroImpact.Get(), tempNum, D2D1::RectF(pad, 38.f, 184.f, 96.f),
                            c.textPrimary);
            drawText(rt, brush, fSub.Get(),
                     hasRange ? island::widget_i18n::trFormat("widgets.weather.condRange",
                                                              {{L"cond", condText},
                                                               {L"low", std::format(L"{:.0f}", lo)},
                                                               {L"high", std::format(L"{:.0f}", hi)}})
                              : condText,
                     D2D1::RectF(pad, 104.f, 188.f, 124.f), c.textPrimary);
            if (hasRange) drawRangeBar(rt, brush, pad, h - pad - 8.f, 166.f, 5.f, 0.f, tempPos, c, glyphCol);
            const float rx = 196.f;
            drawClassicSubCard(rt, brush, rx, pad, w - rx - pad, h - pad * 2.f, innerR, c);
            drawGlyph(d2d, rt, brush, wGlyph, rx + (w - rx - pad) * 0.5f, pad + 28.f, 28.f, glyphCol);
            drawDivider(rt, brush, rx + 10.f, w - pad - 10.f, pad + 56.f, c);
            drawText(rt, brush, fWhisper.Get(), i18n::tr("widgets.weather.sunrise"),
                     D2D1::RectF(rx + 10.f, pad + 66.f, rx + 56.f, pad + 84.f), c.textSecondary, c.textSecondaryAlpha);
            drawTabularText(rt, brush, tk, fNumR.Get(), rise,
                            D2D1::RectF(rx + 56.f, pad + 64.f, w - pad - 10.f, pad + 84.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(), i18n::tr("widgets.weather.sunset"),
                     D2D1::RectF(rx + 10.f, pad + 94.f, rx + 56.f, pad + 112.f), c.textSecondary, c.textSecondaryAlpha);
            drawTabularText(rt, brush, tk, fNumR.Get(), set,
                            D2D1::RectF(rx + 56.f, pad + 92.f, w - pad - 10.f, pad + 112.f), c.textPrimary);
        }
        return;
    }
    if (k == L"music") {
        auto m = namedObj(d.snapshot, L"media");
        Text track = safeField(m, L"title", i18n::tr("widgets.music.notPlaying"));
        Text artist = safeField(m, L"artist");
        bool playing = m && m.GetNamedBoolean(L"playing", false);
        double duration = reading(m, L"duration");
        double progress = duration > 0 ? std::clamp(reading(m, L"position") / duration, 0., 1.) : 0;
        auto formatMMSS = [](double seconds) {
            const int v = static_cast<int>(std::clamp(seconds, 0., 359999.));
            return std::format(L"{:02}:{:02}", v / 60, v % 60);
        };
        if (isTall) {
            const float artSide = 128.f;
            const float artX = (w - artSide) * 0.5f;
            drawClassicSubCard(rt, brush, artX, pad + 6.f, artSide, artSide, innerR, c);
            drawGlyph(d2d, rt, brush, L"note", w * 0.5f, pad + 6.f + artSide * 0.5f, 40.f, c.red);
            auto heading = tk.make(18.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, heading.Get(), track, D2D1::RectF(pad, 162.f, w - pad, 188.f), c.textPrimary);
            drawText(rt, brush, fCenterWhisp.Get(),
                     artist.empty() ? i18n::tr(playing ? "widgets.music.nowPlaying" : "widgets.music.paused") : artist,
                     D2D1::RectF(pad, 190.f, w - pad, 210.f), c.textSecondary, c.textSecondaryAlpha);
            drawRangeBar(rt, brush, pad, 224.f, w - pad * 2.f, 5.f, 0.f, static_cast<float>(progress), c, c.red);
            if (duration > 0) {
                drawTabularText(rt, brush, tk, fWhisper.Get(), formatMMSS(duration * progress),
                                D2D1::RectF(pad, 234.f, pad + 54.f, 252.f), c.textSecondary, c.textSecondaryAlpha);
                drawTabularText(rt, brush, tk, fWhisperR.Get(), formatMMSS(duration),
                                D2D1::RectF(w - pad - 54.f, 234.f, w - pad, 252.f), c.textSecondary,
                                c.textSecondaryAlpha);
            }
            for (int i = 0; i < 3; ++i) {
                const auto btn = island::classic_widget::musicControlRect(w, h, i);
                if (!btn.valid()) continue;
                const bool center = (i == 1);
                brush->SetColor(D2D1::ColorF(center ? c.red : c.surfaceContainer, center ? 1.f : 1.f));
                rt->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(btn.centerX(), btn.centerY()), btn.width * 0.5f, btn.height * 0.5f),
                    brush);
                if (center) {
                    drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", btn.centerX(), btn.centerY(), 18.f,
                              0xffffffu);
                } else {
                    drawText(rt, brush, fNumBold.Get(), i == 0 ? L"‹‹" : L"››",
                             D2D1::RectF(btn.left, btn.top, btn.right(), btn.bottom()), c.textPrimary);
                }
            }
            return;
        }
        if (isSmall) {
            drawClassicSubCard(rt, brush, pad, pad, 54.f, 54.f, innerR, c);
            drawGlyph(d2d, rt, brush, L"note", pad + 27.f, pad + 27.f, 22.f, c.red);
            const auto playBtn = island::classic_widget::musicControlRect(w, h, 1);
            brush->SetColor(D2D1::ColorF(playing ? c.red : c.surfaceContainer, 1.f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(playBtn.centerX(), playBtn.centerY()), playBtn.width * 0.5f,
                                          playBtn.height * 0.5f),
                            brush);
            drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", playBtn.centerX(), playBtn.centerY(), 12.f,
                      playing ? 0xffffffu : c.textPrimary);
            drawText(rt, brush, fTitle.Get(), track, D2D1::RectF(pad, 82.f, w - pad, 102.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(),
                     artist.empty() ? i18n::tr(playing ? "widgets.music.nowPlaying" : "widgets.music.paused") : artist,
                     D2D1::RectF(pad, 104.f, w - pad, 122.f), c.textSecondary, c.textSecondaryAlpha);
            drawRangeBar(rt, brush, pad, h - pad - 6.f, w - pad * 2.f, 5.f, 0.f, static_cast<float>(progress), c,
                         c.red);
        } else {
            const float artSize = 128.f;
            drawClassicSubCard(rt, brush, pad, pad, artSize, artSize, innerR, c);
            drawGlyph(d2d, rt, brush, L"note", pad + artSize * 0.5f, pad + artSize * 0.5f, 36.f, c.red, 0.9f);
            const float rx = pad + artSize + 16.f;
            const float rw = w - rx - pad;
            drawText(rt, brush, fTitle.Get(), track, D2D1::RectF(rx, pad + 2.f, w - pad, pad + 24.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(),
                     artist.empty() ? i18n::tr(playing ? "widgets.music.nowPlaying" : "widgets.music.paused") : artist,
                     D2D1::RectF(rx, pad + 26.f, w - pad, pad + 44.f), c.textSecondary, c.textSecondaryAlpha);
            for (int i = 0; i < 3; ++i) {
                const auto btn = island::classic_widget::musicControlRect(w, h, i);
                if (!btn.valid()) continue;
                const bool center = (i == 1);
                brush->SetColor(D2D1::ColorF(center ? c.red : c.surfaceContainer, 1.f));
                rt->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(btn.centerX(), btn.centerY()), btn.width * 0.5f, btn.height * 0.5f),
                    brush);
                if (center) {
                    drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", btn.centerX(), btn.centerY(), 14.f,
                              0xffffffu);
                } else {
                    drawText(rt, brush, fSub.Get(), i == 0 ? L"‹‹" : L"››",
                             D2D1::RectF(btn.left, btn.top, btn.right(), btn.bottom()), c.textPrimary);
                }
            }
            drawRangeBar(rt, brush, rx, h - pad - 20.f, rw, 4.f, 0.f, static_cast<float>(progress), c, c.red);
            drawText(rt, brush, fWhisper.Get(),
                     playing ? i18n::tr("widgets.music.nowPlaying") : (m ? i18n::tr("widgets.music.paused") : Text{}),
                     D2D1::RectF(rx, h - pad - 13.f, rx + 96.f, h - pad + 3.f), c.textSecondary, c.textSecondaryAlpha);
            if (duration > 0) {
                drawTabularText(rt, brush, tk, fWhisperR.Get(), formatMMSS(duration),
                                D2D1::RectF(w - pad - 48.f, h - pad - 13.f, w - pad, h - pad + 3.f), c.textSecondary,
                                c.textSecondaryAlpha);
            }
        }
        return;
    }

    // 6. system —— CPU / RAM / GPU / DISK
    if (k == L"system") {
        struct Metric {
            Text name;
            View key;
            uint32_t color;
        };
        const Metric items[]{{L"CPU", L"cpuPercent", c.blue},
                             {i18n::tr("widgets.system.memory"), L"memoryPercent", c.green},
                             {L"GPU", L"gpuPercent", c.purple},
                             {i18n::tr("widgets.system.disk"), L"diskPercent", c.orange}};
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.system.title")),
                 D2D1::RectF(pad, pad, w - pad, pad + 20.f), c.textPrimary);
        const unsigned columns = isSmall ? 1u : 2u;
        const surface_layout::Axis horizontal{w, pad, pad, isSmall ? 0.f : 10.f};
        const surface_layout::Axis vertical{h, pad + 28.f, pad, isSmall ? 6.f : 10.f};
        for (unsigned i = 0; i < 4; ++i) {
            const auto col = horizontal.span(columns, i % columns);
            const auto row = vertical.span(4 / columns, i / columns);
            const float x = col.start, y = row.start;
            const double value = reading(sys, items[i].key);
            const auto number = value < 0 ? Text(L"—") : std::format(L"{:.0f}%", value);
            const float frac = std::clamp(static_cast<float>(value / 100.0), 0.f, 1.f);
            if (isTall) {
                drawClassicSubCard(rt, brush, x, y, col.length, row.length, innerR, c);
                const float cx = x + col.length * 0.5f;
                const float cy = y + row.length * 0.44f;
                drawProgressRing(d2d, rt, brush, cx, cy, 38.f, 6.5f, frac, c.trackBg, c.trackBgAlpha, items[i].color);
                auto big = tk.make(20.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
                drawTabularText(rt, brush, tk, big.Get(), number, D2D1::RectF(x, cy - 14.f, x + col.length, cy + 14.f),
                                c.textPrimary);
                drawText(rt, brush, fCenterWhisp.Get(), items[i].name,
                         D2D1::RectF(x, y + row.length - 26.f, x + col.length, y + row.length - 8.f), c.textSecondary,
                         c.textSecondaryAlpha);
                continue;
            }
            if (isSmall) {
                const float cy = y + row.length * 0.5f;
                drawText(rt, brush, fWhisper.Get(), items[i].name, D2D1::RectF(x, cy - 9.f, x + 38.f, cy + 9.f),
                         c.textSecondary, c.textSecondaryAlpha);
                drawRangeBar(rt, brush, x + 40.f, cy - 2.5f, col.length - 82.f, 5.f, 0.f, frac, c, items[i].color);
                drawTabularText(rt, brush, tk, fNumR.Get(), number,
                                D2D1::RectF(x + col.length - 40.f, cy - 9.f, x + col.length, cy + 9.f), c.textPrimary);
            } else {
                drawClassicSubCard(rt, brush, x, y, col.length, row.length, std::min(10.f, innerR), c);
                drawText(rt, brush, fWhisper.Get(), items[i].name,
                         D2D1::RectF(x + 10.f, y + 8.f, x + col.length * 0.55f, y + 26.f), c.textSecondary,
                         c.textSecondaryAlpha);
                drawTabularText(rt, brush, tk, fNumR.Get(), number,
                                D2D1::RectF(x + col.length * 0.45f, y + 7.f, x + col.length - 10.f, y + 27.f),
                                c.textPrimary);
                drawRangeBar(rt, brush, x + 10.f, y + row.length - 13.f, col.length - 20.f, 5.f, 0.f, frac, c,
                             items[i].color);
            }
        }
        return;
    }
    // 7. systemPro —— 多通道实时曲线探针
    if (k == L"systemPro") {
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.system.proTitle")),
                 D2D1::RectF(pad, pad, w - pad, pad + 20.f), c.textPrimary);
        struct Row {
            const wchar_t* glyph;
            Text name;
            Text val;
            float frac;
            uint32_t col;
        };
        auto gb = reading(sys, L"memoryUsedGiB");
        const Row rows[]{
            {L"cpu", L"CPU", percent(L"cpuPercent"),
             std::clamp(static_cast<float>(reading(sys, L"cpuPercent") / 100.0), 0.f, 1.f), c.blue},
            {L"ram", i18n::tr("widgets.system.memory"),
             gb < 0 ? percent(L"memoryPercent") : std::format(L"{:.1f}G", gb),
             std::clamp(static_cast<float>(reading(sys, L"memoryPercent") / 100.0), 0.f, 1.f), c.green},
            {L"gpu", L"GPU", percent(L"gpuPercent"),
             std::clamp(static_cast<float>(reading(sys, L"gpuPercent") / 100.0), 0.f, 1.f), c.purple},
        };
        const surface_layout::Axis vertical{h, pad + 28.f, pad, isTall ? 10.f : 6.f};
        for (int i = 0; i < 3; ++i) {
            const auto slot = vertical.span(3, i);
            const float ry = slot.start;
            if (isTall) {
                drawClassicSubCard(rt, brush, pad, ry, w - pad * 2.f, slot.length, innerR, c);
                drawGlyph(d2d, rt, brush, rows[i].glyph, pad + 18.f, ry + 18.f, 14.f, rows[i].col);
                drawText(rt, brush, fSub.Get(), rows[i].name, D2D1::RectF(pad + 32.f, ry + 8.f, 140.f, ry + 28.f),
                         c.textPrimary);
                drawTabularText(rt, brush, tk, fNumR.Get(), rows[i].val,
                                D2D1::RectF(w - pad - 88.f, ry + 8.f, w - pad - 12.f, ry + 28.f), c.textPrimary);
                if (history[i].size() >= 2)
                    drawSparkline(d2d, rt, brush, pad + 12.f, ry + 34.f, w - pad * 2.f - 24.f, slot.length - 44.f,
                                  history[i], rows[i].col);
                else
                    drawRangeBar(rt, brush, pad + 12.f, ry + slot.length - 18.f, w - pad * 2.f - 24.f, 6.f, 0.f,
                                 rows[i].frac, c, rows[i].col);
            } else {
                if (i > 0) drawDivider(rt, brush, pad, w - pad, ry - 3.f, c);
                const float cy = ry + slot.length * 0.5f;
                drawGlyph(d2d, rt, brush, rows[i].glyph, pad + 8.f, cy, 13.f, rows[i].col);
                drawText(rt, brush, fWhisper.Get(), rows[i].name,
                         D2D1::RectF(pad + 22.f, cy - 9.f, isSmall ? 76.f : 112.f, cy + 9.f), c.textPrimary);
                if (isWide) {
                    if (history[i].size() >= 2)
                        drawSparkline(d2d, rt, brush, 120.f, ry + 3.f, 124.f, slot.length - 6.f, history[i],
                                      rows[i].col);
                    else
                        drawRangeBar(rt, brush, 120.f, cy - 3.f, 124.f, 6.f, 0.f, rows[i].frac, c, rows[i].col);
                } else {
                    drawRangeBar(rt, brush, pad + 22.f, ry + slot.length - 5.f, w - pad * 2.f - 22.f, 3.5f, 0.f,
                                 rows[i].frac, c, rows[i].col);
                }
                drawTabularText(rt, brush, tk, fNumR.Get(), rows[i].val,
                                D2D1::RectF(w - pad - 68.f, cy - 9.f, w - pad, cy + 9.f), c.textPrimary);
            }
        }
        return;
    }

    // 8-9. focus & pomodoro —— 单行状态胶囊 + 像素对齐启停与重置按钮
    if (k == L"focus" || k == L"pomodoro") {
        const bool tomato = (k == L"pomodoro");
        const uint32_t color = tomato ? c.red : c.blue;
        auto timer = activeTimer(d.snapshot);
        const bool hasTimer = static_cast<bool>(timer);
        const int minutes = static_cast<int>(reading(d.config, L"minutes", 25));
        const Text clock = safeField(timer, L"clock", std::format(L"{:02}:00", minutes));
        const bool running = timer && timer.GetNamedBoolean(L"running", false);
        const float progress = static_cast<float>(std::clamp(reading(timer, L"progress", 0.), 0., 1.));
        const Text action = i18n::tr(running ? "widgets.focus.pause"
                                     : timer ? "widgets.focus.resume"
                                             : "widgets.focus.start");
        const auto toggleRc = island::classic_widget::focusToggleRect(w, h, hasTimer);
        if (isSmall) {
            // Compact single-line header: dot + title (zero 2-line wrap).
            brush->SetColor(D2D1::ColorF(running ? color : c.textSecondary, running ? 1.f : 0.65f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 4.f, pad + 8.f), 3.f, 3.f), brush);
            drawText(rt, brush, fWhisper.Get(),
                     title(i18n::tr(tomato ? "widgets.focus.pomodoroTitle" : "widgets.focus.title")),
                     D2D1::RectF(pad + 12.f, pad - 1.f, w - pad, pad + 17.f), c.textSecondary, c.textSecondaryAlpha);
            const float cx = w * 0.5f, cy = 76.f, radius = 40.f;
            drawProgressRing(d2d, rt, brush, cx, cy, radius, 5.5f, progress, c.trackBg, c.trackBgAlpha, color);
            const float digit = std::min(15.f, (radius * 2.f - 14.f) / std::max<size_t>(1, clock.size()));
            auto font = tk.clockFont(digit / .58f);
            rt->PushAxisAlignedClip(D2D1::RectF(12.f, cy - digit, w - 12.f, cy + digit), D2D1_ANTIALIAS_MODE_ALIASED);
            surface_layout::clockDigits(clock, d.previousClock, d.tickMix, cx - digit * clock.size() * 0.5f, digit,
                                        1.38f * digit, [&](View glyph, float x, float dy, float alpha) {
                                            drawText(rt, brush, font.Get(), glyph,
                                                     D2D1::RectF(x, cy + dy - digit, x + digit, cy + dy + digit),
                                                     c.textPrimary, alpha);
                                        });
            rt->PopAxisAlignedClip();
            // Strictly single-line bottom action pill (+ compact reset button when timer active).
            drawClassicPill(rt, brush, tk, toggleRc.left, toggleRc.top, toggleRc.width, toggleRc.height, action, color,
                            0.18f, color, 1.f, 11.5f);
            if (hasTimer) {
                const auto resetRc = island::classic_widget::focusResetRect(w, h, true);
                brush->SetColor(D2D1::ColorF(c.surfaceContainer, 1.f));
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(resetRc.left, resetRc.top, resetRc.right(), resetRc.bottom()),
                                      resetRc.cornerRadius, resetRc.cornerRadius),
                    brush);
                drawGlyph(d2d, rt, brush, L"refresh", resetRc.centerX(), resetRc.centerY(), 12.f, c.textSecondary);
            }
        } else {
            const float cx = 82.f, cy = h * 0.5f, radius = 58.f;
            drawProgressRing(d2d, rt, brush, cx, cy, radius, 6.f, progress, c.trackBg, c.trackBgAlpha, color);
            const float digit = std::min(20.f, (radius * 2.f - 16.f) / std::max<size_t>(1, clock.size()));
            auto font = tk.clockFont(digit / .58f);
            rt->PushAxisAlignedClip(D2D1::RectF(10.f, cy - digit, 154.f, cy + digit), D2D1_ANTIALIAS_MODE_ALIASED);
            surface_layout::clockDigits(clock, d.previousClock, d.tickMix, cx - digit * clock.size() * 0.5f, digit,
                                        1.38f * digit, [&](View glyph, float x, float dy, float alpha) {
                                            drawText(rt, brush, font.Get(), glyph,
                                                     D2D1::RectF(x, cy + dy - digit, x + digit, cy + dy + digit),
                                                     c.textPrimary, alpha);
                                        });
            rt->PopAxisAlignedClip();
            const float rx = 162.f;
            drawText(rt, brush, fTitle.Get(),
                     title(i18n::tr(tomato ? "widgets.focus.pomodoroTitle" : "widgets.focus.title")),
                     D2D1::RectF(rx, pad + 2.f, w - pad, pad + 24.f), c.textPrimary);
            const Text stateBadge = timer ? i18n::tr(running ? "widgets.focus.running" : "widgets.focus.paused")
                                          : island::widget_i18n::trFormat("widgets.focus.minutes",
                                                                          {{L"minutes", std::to_wstring(minutes)}});
            drawClassicPill(rt, brush, tk, rx, pad + 30.f, std::min(112.f, w - pad - rx), 22.f, stateBadge, color,
                            0.14f, color, 1.f, 11.f, true);
            const Text sub = timer ? safeField(timer, L"subtitle",
                                               island::widget_i18n::trFormat("widgets.focus.minutes",
                                                                             {{L"minutes", std::to_wstring(minutes)}}))
                                   : i18n::tr(tomato ? "widgets.focus.pomodoroTitle" : "widgets.focus.title");
            drawText(rt, brush, fWhisper.Get(), sub, D2D1::RectF(rx, pad + 60.f, w - pad, pad + 78.f), c.textSecondary,
                     c.textSecondaryAlpha);
            drawClassicPill(rt, brush, tk, toggleRc.left, toggleRc.top, toggleRc.width, toggleRc.height, action, color,
                            0.18f, color, 1.f, 11.5f);
            if (hasTimer) {
                const auto resetRc = island::classic_widget::focusResetRect(w, h, true);
                drawClassicPill(rt, brush, tk, resetRc.left, resetRc.top, resetRc.width, resetRc.height,
                                i18n::tr("widgets.focus.reset"), c.surfaceContainer, 1.f, c.textSecondary, 1.f, 11.f);
            }
        }
        return;
    }
    if (k == L"todos") {
        std::vector<Object> pending;
        size_t totalTodos = 0;
        size_t doneTodos = 0;
        if (auto arr = namedArr(d.snapshot, L"todos")) {
            totalTodos = arr.Size();
            for (uint32_t i = 0; i < arr.Size(); ++i) {
                auto obj = arr.GetObjectAt(i);
                if (obj.GetNamedBoolean(L"completed", false))
                    ++doneTodos;
                else
                    pending.push_back(obj);
            }
        }
        if (isWide && !isTall) {
            // 4x2 Medium: left summary column + right 3-row interactive list
            const float leftW = 112.f;
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.todos.title")),
                     D2D1::RectF(pad, pad, pad + leftW, pad + 20.f), c.blue);
            drawTabularText(rt, brush, tk, fHeroImpact.Get(), std::to_wstring(pending.size()),
                            D2D1::RectF(pad, 40.f, pad + leftW, 92.f), c.textPrimary);
            const auto summary = island::widget_i18n::trFormat(
                "widgets.todos.completedSummary",
                {{L"done", std::to_wstring(doneTodos)}, {L"total", std::to_wstring(totalTodos)}});
            drawText(rt, brush, fWhisper.Get(), summary, D2D1::RectF(pad, 98.f, pad + leftW, 116.f), c.textSecondary,
                     c.textSecondaryAlpha);
            const float frac = totalTodos > 0 ? static_cast<float>(doneTodos) / static_cast<float>(totalTodos) : 0.f;
            drawRangeBar(rt, brush, pad, h - pad - 6.f, leftW - 6.f, 5.f, 0.f, frac, c, c.blue);

            const float rx = pad + leftW + 10.f;
            const float rw = w - rx - pad;
            drawClassicSubCard(rt, brush, rx, pad, rw, h - pad * 2.f, innerR, c);
            if (pending.empty()) {
                drawGlyph(d2d, rt, brush, L"check", rx + rw * 0.5f, h * 0.5f - 10.f, 22.f, c.green);
                drawText(rt, brush, fCenterWhisp.Get(), i18n::tr("widgets.todos.empty"),
                         D2D1::RectF(rx + 8.f, h * 0.5f + 10.f, rx + rw - 8.f, h * 0.5f + 30.f), c.textSecondary,
                         c.textSecondaryAlpha);
            } else {
                const surface_layout::Axis list{h - pad * 2.f, 6.f, 6.f, 0.f};
                for (unsigned i = 0; i < std::min<size_t>(3u, pending.size()); ++i) {
                    const auto row = list.span(3, i);
                    const float cy = pad + row.start + row.length * 0.5f;
                    if (i > 0) drawDivider(rt, brush, rx + 28.f, rx + rw - 10.f, pad + row.start, c);
                    brush->SetColor(D2D1::ColorF(c.blue, 0.85f));
                    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rx + 16.f, cy), 6.f, 6.f), brush, 1.4f);
                    drawText(rt, brush, fSub.Get(),
                             safeField(pending[i], L"title", i18n::tr("widgets.todos.itemFallback")),
                             D2D1::RectF(rx + 28.f, cy - 10.f, rx + rw - 10.f, cy + 10.f), c.textPrimary);
                    if (d.todoTargets) {
                        D2D1_MATRIX_3X2_F transform{};
                        rt->GetTransform(&transform);
                        d.todoTargets->push_back(
                            {{(rx + 4.f) * transform._11 + transform._31, (cy - 13.f) * transform._22 + transform._32,
                              26.f * transform._11, 26.f * transform._22},
                             safeField(pending[i], L"id")});
                    }
                }
            }
            return;
        }
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.todos.title")),
                 D2D1::RectF(pad, pad, w - pad - 44.f, pad + 22.f), c.blue);
        auto countFont = tk.make(20.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
        drawTabularText(rt, brush, tk, countFont.Get(), std::to_wstring(pending.size()),
                        D2D1::RectF(w - pad - 48.f, pad - 2.f, w - pad, pad + 24.f), c.blue);
        if (pending.empty()) {
            drawClassicSubCard(rt, brush, pad, pad + 28.f, w - pad * 2.f, h - pad * 2.f - 28.f, innerR, c);
            drawGlyph(d2d, rt, brush, L"check", w * 0.5f, h * 0.5f + 2.f, 24.f, c.green);
            drawText(rt, brush, fCenterWhisp.Get(), i18n::tr("widgets.todos.empty"),
                     D2D1::RectF(pad + 8.f, h * 0.5f + 22.f, w - pad - 8.f, h * 0.5f + 42.f), c.textSecondary,
                     c.textSecondaryAlpha);
            return;
        }
        const unsigned rows = isTall ? std::clamp(static_cast<unsigned>(pending.size()), 5u, 7u) : 3u;
        const surface_layout::Axis list{h, pad + 28.f, pad, 0.f};
        for (unsigned i = 0; i < std::min<size_t>(rows, pending.size()); ++i) {
            const auto row = list.span(rows, i);
            const float cy = row.start + row.length * .5f;
            brush->SetColor(D2D1::ColorF(c.blue, 0.85f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 7.f, cy), 6.f, 6.f), brush, 1.4f);
            if (i > 0) drawDivider(rt, brush, pad + 22.f, w - pad, row.start, c);
            const auto due = isTall ? safeField(pending[i], L"time") : Text{};
            const float right = due.empty() ? w - pad : w - pad - 60.f;
            drawText(rt, brush, isTall ? fTitle.Get() : fSub.Get(),
                     safeField(pending[i], L"title", i18n::tr("widgets.todos.itemFallback")),
                     D2D1::RectF(pad + 22.f, cy - 11.f, right, cy + 11.f), c.textPrimary);
            if (!due.empty())
                drawTabularText(rt, brush, tk, fWhisperR.Get(), due, D2D1::RectF(right, cy - 10.f, w - pad, cy + 10.f),
                                c.textSecondary, c.textSecondaryAlpha);
            if (d.todoTargets) {
                D2D1_MATRIX_3X2_F transform{};
                rt->GetTransform(&transform);
                d.todoTargets->push_back(
                    {{(pad - 6.f) * transform._11 + transform._31, (cy - 13.f) * transform._22 + transform._32,
                      26.f * transform._11, 26.f * transform._22},
                     safeField(pending[i], L"id")});
            }
        }
        return;
    }
    // 10. battery & wireless —— 28° 缺口充电环 / 设备电量阵列
    if (k == L"battery" || k == L"wireless") {
        struct Dev {
            std::wstring name;
            int pct;
            bool charging;
        };
        std::vector<Dev> devs;
        if (k == L"battery") {
            int level = static_cast<int>(reading(sys, L"batteryPercent"));
            if (level >= 0 && level <= 100)
                devs.push_back(
                    {i18n::tr("widgets.battery.thisPc"), level, sys.GetNamedBoolean(L"externalPower", false)});
        } else if (auto devices = namedArr(d.snapshot, L"deviceBatteries")) {
            for (auto entry : devices) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto device = entry.GetObject();
                int level = static_cast<int>(reading(device, L"batteryPercent"));
                if (level >= 0 && level <= 100 && device.GetNamedBoolean(L"connected", true))
                    devs.push_back({field(device, L"name"), level, false});
            }
        }
        if (devs.empty()) {
            drawClassicSubCard(rt, brush, pad, pad, w - pad * 2.f, h - pad * 2.f, innerR, c);
            const float cx = isSmall ? w * 0.5f : 78.f;
            const float cy = isSmall ? 64.f : h * 0.5f;
            drawProgressRing(d2d, rt, brush, cx, cy, 32.f, 5.f, 0.f, c.trackBg, c.trackBgAlpha, c.green);
            drawGlyph(d2d, rt, brush, k == L"battery" ? L"bolt" : L"headphones", cx, cy, 18.f, c.textSecondary,
                      c.textSecondaryAlpha);
            if (isSmall) {
                drawText(rt, brush, fCenterWhisp.Get(),
                         i18n::tr(k == L"battery" ? "widgets.battery.notDetected" : "widgets.wireless.empty"),
                         D2D1::RectF(pad + 6.f, h - pad - 24.f, w - pad - 6.f, h - pad - 6.f), c.textSecondary,
                         c.textSecondaryAlpha);
            } else {
                drawText(rt, brush, fTitle.Get(),
                         i18n::tr(k == L"battery" ? "widgets.battery.thisPcPower" : "widgets.wireless.title"),
                         D2D1::RectF(136.f, 48.f, w - pad - 10.f, 68.f), c.textPrimary);
                drawText(rt, brush, fSub.Get(),
                         i18n::tr(k == L"battery" ? "widgets.battery.noBatteryDetail" : "widgets.wireless.emptyDetail"),
                         D2D1::RectF(136.f, 76.f, w - pad - 10.f, 98.f), c.textSecondary, c.textSecondaryAlpha);
            }
            return;
        }
        if (k == L"battery" && devs.size() == 1) {
            const auto& dv = devs[0];
            const uint32_t ringCol = dv.pct <= 20 ? c.red : c.green;
            const float cx = isSmall ? w * 0.5f : 80.f;
            const float cy = isSmall ? 70.f : h * 0.5f;
            drawProgressRing(d2d, rt, brush, cx, cy, 42.f, 5.5f, dv.pct / 100.f, c.trackBg, c.trackBgAlpha, ringCol,
                             dv.charging ? 28.f : 0.f);
            if (dv.charging) drawGlyph(d2d, rt, brush, L"bolt", cx, cy - 42.f, 11.f, c.green);
            const auto p = std::format(L"{}%", dv.pct);
            auto fPct = tk.make(22.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawTabularText(rt, brush, tk, fPct.Get(), p, D2D1::RectF(cx - 38.f, cy - 14.f, cx + 38.f, cy + 16.f),
                            c.textPrimary);
            if (isSmall) {
                drawClassicPill(rt, brush, tk, pad + 6.f, h - pad - 22.f, w - (pad + 6.f) * 2.f, 22.f,
                                i18n::tr(dv.charging ? "widgets.battery.pluggedIn" : "widgets.battery.onBattery"),
                                ringCol, 0.14f, ringCol, 1.f, 11.f);
            } else {
                const float rx = 148.f;
                drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.battery.thisPcPower")),
                         D2D1::RectF(rx, pad + 6.f, w - pad, pad + 26.f), c.textPrimary);
                drawClassicPill(
                    rt, brush, tk, rx, pad + 34.f, std::min(128.f, w - pad - rx), 22.f,
                    i18n::tr(dv.charging ? "widgets.battery.adapterConnected" : "widgets.battery.onBattery"), ringCol,
                    0.14f, ringCol, 1.f, 11.f, true);
                drawRangeBar(rt, brush, rx, h - pad - 34.f, w - pad - rx, 6.f, 0.f, dv.pct / 100.f, c, ringCol);
                drawText(rt, brush, fWhisper.Get(), dv.name, D2D1::RectF(rx, h - pad - 20.f, w - pad, h - pad),
                         c.textSecondary, c.textSecondaryAlpha);
            }
        } else {
            drawText(rt, brush, fTitle.Get(),
                     i18n::tr(k == L"battery" ? "widgets.battery.levelTitle" : "widgets.wireless.title"),
                     D2D1::RectF(pad, pad, w - pad, pad + 20.f), c.textPrimary);
            const size_t n = std::min<size_t>(isSmall ? 2 : 4, devs.size());
            const float gap = 8.f;
            const float tileW = (w - pad * 2.f - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
            const float tileY = pad + 26.f;
            const float tileH = h - tileY - pad;
            for (size_t i = 0; i < n; ++i) {
                const float tx = pad + static_cast<float>(i) * (tileW + gap);
                drawClassicSubCard(rt, brush, tx, tileY, tileW, tileH, std::max(6.f, innerR - 2.f), c);
                const float cx = tx + tileW * 0.5f;
                const float cy = tileY + 34.f;
                const uint32_t rc = devs[i].pct <= 20 ? c.red : c.green;
                drawProgressRing(d2d, rt, brush, cx, cy, 22.f, 4.5f, devs[i].pct / 100.f, c.trackBg, c.trackBgAlpha,
                                 rc);
                drawGlyph(d2d, rt, brush, deviceGlyphForName(devs[i].name), cx, cy, 13.f, c.textPrimary);
                drawTabularText(rt, brush, tk, fNumBold.Get(), std::format(L"{}%", devs[i].pct),
                                D2D1::RectF(tx + 2.f, tileY + 62.f, tx + tileW - 2.f, tileY + 80.f), c.textPrimary);
                drawText(rt, brush, fCenterWhisp.Get(), devs[i].name,
                         D2D1::RectF(tx + 2.f, tileY + 82.f, tx + tileW - 2.f, tileY + tileH - 4.f), c.textSecondary,
                         c.textSecondaryAlpha);
            }
        }
        return;
    }

    // 11. hydration / waterGoal —— 单主指标 + 可点击加杯胶囊
    if (k == L"waterGoal") {
        auto water = namedObj(namedObj(d.snapshot, L"reminderPlugins"), L"hydration");
        const double goal = std::max(250.0, reading(d.config, L"goalMl", reading(water, L"dailyGoalMl", 2000.0)));
        const double amount = std::max(0.0, reading(namedObj(d.snapshot, L"hydrationToday"), L"drankMl", 0.0));
        const float frac = static_cast<float>(std::clamp(amount / goal, 0.0, 1.0));
        const int cupsGoal = std::clamp(static_cast<int>(std::lround(goal / 250.0)), 4, 8);
        const int cupsDone = std::clamp(static_cast<int>(amount / 250.0), 0, cupsGoal);
        const auto actRc = island::classic_widget::waterGoalActionRect(w, h);
        if (isSmall) {
            drawText(rt, brush, fWhisper.Get(), title(i18n::tr("widgets.water.goalTitle")),
                     D2D1::RectF(pad, pad, w - pad, pad + 16.f), c.textSecondary, c.textSecondaryAlpha);
            drawProgressRing(d2d, rt, brush, w * 0.5f, 74.f, 38.f, 5.5f, frac, c.trackBg, c.trackBgAlpha, c.cyan);
            drawGlyph(d2d, rt, brush, L"drop", w * 0.5f, 62.f, 15.f, c.cyan);
            drawTabularText(rt, brush, tk, fNumBold.Get(), std::format(L"{}/{}", cupsDone, cupsGoal),
                            D2D1::RectF(pad, 76.f, w - pad, 94.f), c.textPrimary);
            drawClassicPill(rt, brush, tk, actRc.left, actRc.top, actRc.width, actRc.height,
                            i18n::tr("widgets.water.addCup"), c.cyan, 0.16f, c.cyan, 1.f, 11.f);
        } else {
            drawProgressRing(d2d, rt, brush, 76.f, h * 0.5f, 46.f, 6.f, frac, c.trackBg, c.trackBgAlpha, c.cyan);
            drawGlyph(d2d, rt, brush, L"drop", 76.f, h * 0.5f - 14.f, 17.f, c.cyan);
            drawTabularText(rt, brush, tk, fNumBold.Get(), std::format(L"{:.0f}%", frac * 100.f),
                            D2D1::RectF(40.f, h * 0.5f + 4.f, 112.f, h * 0.5f + 24.f), c.textPrimary);
            const float rx = 144.f;
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.water.goalTitle")),
                     D2D1::RectF(rx, pad + 2.f, actRc.left - 8.f, pad + 22.f), c.textPrimary);
            drawClassicPill(rt, brush, tk, actRc.left, actRc.top, actRc.width, actRc.height,
                            i18n::tr("widgets.water.addCup"), c.cyan, 0.16f, c.cyan, 1.f, 11.f);
            drawHeroWithUnit(rt, brush, tk, rx, pad + 30.f, w - pad - rx, 30.f,
                             std::format(L"{} / {}", cupsDone, cupsGoal), i18n::tr("widgets.unit.cup"), c);
            const float gw = w - pad - rx, gap = 6.f;
            const float cw = (gw - gap * static_cast<float>(cupsGoal - 1)) / static_cast<float>(cupsGoal);
            for (int i = 0; i < cupsGoal; ++i) {
                const float cx = rx + static_cast<float>(i) * (cw + gap);
                const bool filled = i < cupsDone;
                brush->SetColor(D2D1::ColorF(filled ? c.cyan : c.trackBg, filled ? 1.f : c.trackBgAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, 102.f, cx + cw, 122.f), 5.f, 5.f), brush);
            }
            drawText(
                rt, brush, fWhisper.Get(),
                island::widget_i18n::trFormat("widgets.water.perCupGoal", {{L"goal", std::format(L"{:.0f}", goal)}}),
                D2D1::RectF(rx, h - pad - 18.f, w - pad, h - pad), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"hydration") {
        auto water = namedObj(namedObj(d.snapshot, L"reminderPlugins"), L"hydration");
        const double goal = std::max(1.0, reading(d.config, L"goalMl", reading(water, L"dailyGoalMl", 2000.0)));
        const double amount = reading(namedObj(d.snapshot, L"hydrationToday"), L"drankMl");
        const float frac = amount < 0.0 ? 0.f : static_cast<float>(std::clamp(amount / goal, 0.0, 1.0));
        const Text numStr = amount < 0.0 ? L"—" : std::format(L"{:.0f}", amount);
        const auto actRc = island::classic_widget::waterActionRect(w, h);
        if (isSmall) {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.water.todayTitle")),
                     D2D1::RectF(pad, pad, w - pad - 24.f, pad + 20.f), c.textPrimary);
            drawGlyph(d2d, rt, brush, L"drop", w - pad - 8.f, pad + 10.f, 15.f, c.cyan);
            drawHeroWithUnit(rt, brush, tk, pad, 44.f, w - pad * 2.f, 34.f, numStr, L"ml", c);
            drawRangeBar(rt, brush, pad, 92.f, w - pad * 2.f, 6.f, 0.f, frac, c, c.cyan);
            drawText(rt, brush, fWhisper.Get(),
                     island::widget_i18n::trFormat("widgets.water.goalMl", {{L"goal", std::format(L"{:.0f}", goal)}}),
                     D2D1::RectF(pad, 104.f, w - pad, 120.f), c.textSecondary, c.textSecondaryAlpha);
            drawClassicPill(rt, brush, tk, actRc.left, actRc.top, actRc.width, actRc.height, L"+250 ml", c.cyan, 0.16f,
                            c.cyan, 1.f, 11.f);
        } else {
            drawGlyph(d2d, rt, brush, L"drop", pad + 8.f, pad + 10.f, 15.f, c.cyan);
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.water.todayTitle")),
                     D2D1::RectF(pad + 22.f, pad, 224.f, pad + 20.f), c.textPrimary);
            drawHeroWithUnit(rt, brush, tk, pad, 44.f, 220.f, 40.f, numStr, L"ml", c);
            drawText(
                rt, brush, fWhisper.Get(),
                island::widget_i18n::trFormat("widgets.water.dailyGoalMl", {{L"goal", std::format(L"{:.0f}", goal)}}),
                D2D1::RectF(pad, 96.f, 220.f, 114.f), c.textSecondary, c.textSecondaryAlpha);
            drawClassicPill(rt, brush, tk, actRc.left, actRc.top, actRc.width, actRc.height, L"+250 ml", c.cyan, 0.18f,
                            c.cyan, 1.f, 11.5f);
            // 右侧竖向水位胶囊舱
            const float tx = w - pad - 72.f, ty = pad, tw = 72.f, th = h - pad * 2.f, tr = innerR;
            const D2D1_RECT_F tankRc = D2D1::RectF(tx, ty, tx + tw, ty + th);
            auto tankGeo = makeSquircle(d2d, tankRc, tr);
            brush->SetColor(D2D1::ColorF(c.trackBg, c.trackBgAlpha));
            if (tankGeo) rt->FillGeometry(tankGeo.Get(), brush);
            ComPtr<ID2D1Layer> tankLayer;
            if (tankGeo && SUCCEEDED(rt->CreateLayer(nullptr, &tankLayer))) {
                rt->PushLayer(D2D1::LayerParameters(tankRc, tankGeo.Get()), tankLayer.Get());
                const float fillH = th * frac;
                if (fillH > 1.f) {
                    brush->SetColor(D2D1::ColorF(c.cyan, 0.88f));
                    rt->FillRectangle(D2D1::RectF(tx, ty + th - fillH, tx + tw, ty + th), brush);
                }
                rt->PopLayer();
            }
            const Text pctStr = std::format(L"{:.0f}%", frac * 100.f);
            drawTabularText(rt, brush, tk, fNumBold.Get(), pctStr,
                            D2D1::RectF(tx, ty + th * 0.5f - 10.f, tx + tw, ty + th * 0.5f + 10.f),
                            frac > 0.52f ? 0xffffffu : c.textPrimary);
        }
        return;
    }

    // 12. anniversary / countdown / schedule —— 拆分三套独立视觉原型（宽卡配右栏信息舱消除留白）
    if (k == L"anniversary") {
        auto date = safeField(d.config, L"date");
        const Text left = timeLeft(date, d.now, false);
        brush->SetColor(D2D1::ColorF(c.pink, 0.16f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 13.f, pad + 13.f), 13.f, 13.f), brush);
        drawGlyph(d2d, rt, brush, L"heart", pad + 13.f, pad + 13.f, 12.f, c.pink);
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.anniversary.title")),
                 D2D1::RectF(pad + 34.f, pad + 3.f, isSmall ? w - pad : 200.f, pad + 23.f), c.textPrimary);
        auto fVal =
            tk.make(isSmall ? 26.f : 34.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
        drawTabularText(rt, brush, tk, fVal.Get(), date.empty() ? i18n::tr("widgets.dateCard.unset") : left,
                        D2D1::RectF(pad, 56.f, isSmall ? w - pad : 200.f, 104.f), c.textPrimary);
        if (isSmall) {
            drawText(rt, brush, fWhisper.Get(), date.empty() ? i18n::tr("widgets.dateCard.anniversaryUnset") : date,
                     D2D1::RectF(pad, h - pad - 18.f, w - pad, h - pad), c.textSecondary, c.textSecondaryAlpha);
        } else {
            drawText(rt, brush, fWhisper.Get(), i18n::tr("widgets.anniversary.title"),
                     D2D1::RectF(pad, h - pad - 18.f, 200.f, h - pad), c.pink);
            const float rx = 208.f, rw = w - rx - pad;
            drawClassicSubCard(rt, brush, rx, pad, rw, h - pad * 2.f, innerR, c);
            drawGlyph(d2d, rt, brush, L"heart", rx + rw * 0.5f, pad + 36.f, 24.f, c.pink);
            drawText(rt, brush, fCenterWhisp.Get(), date.empty() ? i18n::tr("widgets.dateCard.anniversaryUnset") : date,
                     D2D1::RectF(rx + 8.f, h - pad - 42.f, rx + rw - 8.f, h - pad - 18.f), c.textSecondary,
                     c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"countdown") {
        auto date = safeField(d.config, L"date");
        const Text left = timeLeft(date, d.now, false);
        brush->SetColor(D2D1::ColorF(c.amber, 0.16f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, pad, pad + 26.f, pad + 26.f), 8.f, 8.f), brush);
        drawGlyph(d2d, rt, brush, L"flag", pad + 13.f, pad + 13.f, 12.f, c.amber);
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.countdown.title")),
                 D2D1::RectF(pad + 34.f, pad + 3.f, isSmall ? w - pad : 200.f, pad + 23.f), c.textPrimary);
        auto fVal =
            tk.make(isSmall ? 26.f : 34.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
        drawTabularText(rt, brush, tk, fVal.Get(), date.empty() ? i18n::tr("widgets.dateCard.unset") : left,
                        D2D1::RectF(pad, 56.f, isSmall ? w - pad : 200.f, 104.f), c.textPrimary);
        const Text targetLine = date.empty()
                                    ? i18n::tr("widgets.dateCard.targetUnset")
                                    : island::widget_i18n::trFormat("widgets.dateCard.targetPrefix", {{L"date", date}});
        if (isSmall) {
            drawText(rt, brush, fWhisper.Get(), targetLine, D2D1::RectF(pad, h - pad - 18.f, w - pad, h - pad),
                     c.textSecondary, c.textSecondaryAlpha);
        } else {
            drawText(rt, brush, fWhisper.Get(), targetLine, D2D1::RectF(pad, h - pad - 18.f, 200.f, h - pad),
                     c.textSecondary, c.textSecondaryAlpha);
            const float rx = 208.f, rw = w - rx - pad;
            drawClassicSubCard(rt, brush, rx, pad, rw, h - pad * 2.f, innerR, c);
            drawGlyph(d2d, rt, brush, L"flag", rx + rw * 0.5f, pad + 36.f, 24.f, c.amber);
            drawText(rt, brush, fCenterWhisp.Get(), date.empty() ? i18n::tr("widgets.dateCard.unset") : date,
                     D2D1::RectF(rx + 8.f, h - pad - 42.f, rx + rw - 8.f, h - pad - 18.f), c.textPrimary);
        }
        return;
    }
    if (k == L"schedule") {
        auto date = safeField(d.config, L"deadline");
        const Text left = timeLeft(date, d.now, true);
        brush->SetColor(D2D1::ColorF(c.red, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, pad + 4.f, pad + 4.f, h - pad - 4.f), 2.f, 2.f),
                                 brush);
        const float tx = pad + 14.f;
        const float leftMaxX = isSmall ? (w - pad) : 204.f;
        drawText(rt, brush, fWhisper.Get(), i18n::tr("widgets.schedule.upcoming"),
                 D2D1::RectF(tx, pad + 2.f, leftMaxX, pad + 18.f), c.red);
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.schedule.title")),
                 D2D1::RectF(tx, pad + 24.f, leftMaxX, pad + 46.f), c.textPrimary);
        drawText(rt, brush, fWhisper.Get(), date.empty() ? i18n::tr("widgets.dateCard.deadlineUnset") : date,
                 D2D1::RectF(tx, pad + 52.f, leftMaxX, pad + 72.f), c.textSecondary, c.textSecondaryAlpha);
        drawClassicPill(rt, brush, tk, tx, h - pad - 28.f, std::min(168.f, leftMaxX - tx), 26.f,
                        date.empty() ? i18n::tr("widgets.dateCard.scheduleUnset") : left, c.red, 0.16f, c.red, 1.f,
                        11.5f);
        if (!isSmall) {
            const float rx = 212.f, rw = w - rx - pad;
            drawClassicSubCard(rt, brush, rx, pad, rw, h - pad * 2.f, innerR, c);
            drawGlyph(d2d, rt, brush, L"calendar", rx + rw * 0.5f, pad + 38.f, 24.f, c.red);
            drawText(rt, brush, fCenterWhisp.Get(), date.empty() ? i18n::tr("widgets.dateCard.unset") : date,
                     D2D1::RectF(rx + 8.f, h - pad - 42.f, rx + rw - 8.f, h - pad - 18.f), c.textPrimary);
        }
        return;
    }
    if (k == L"note") {
        auto body = safeField(d.config, L"text");
        brush->SetColor(D2D1::ColorF(c.amber, 1.f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 5.f, pad + 10.f), 4.f, 4.f), brush);
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.note.title")),
                 D2D1::RectF(pad + 15.f, pad, w - pad, pad + 20.f), c.amber);
        drawClassicSubCard(rt, brush, pad, pad + 28.f, w - pad * 2.f, h - pad * 2.f - 28.f, innerR, c);
        auto wrap = tk.make(isSmall ? 13.f : 14.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        drawText(rt, brush, wrap.Get(), body.empty() ? i18n::tr("widgets.note.placeholderShort") : body,
                 D2D1::RectF(pad + 10.f, pad + 36.f, w - pad - 10.f, h - pad - 8.f), c.textPrimary,
                 body.empty() ? 0.65f : 1.f);
        return;
    }
    // 15. worldClock —— 昼夜双色迷你模拟表盘矩阵（修复 4x2 本地化城市名）
    if (k == L"worldClock") {
        auto primary = safeField(d.config, L"city");
        if (primary.empty()) primary = L"beijing";
        if (isSmall) {
            SYSTEMTIME st = d.now;
            const bool ok = cityLocalTime(primary, st);
            const bool isDay = (st.wHour >= 6 && st.wHour < 18);
            drawText(rt, brush, fTitle.Get(), island::widget_i18n::worldCityDisplayName(primary),
                     D2D1::RectF(pad, pad, w - pad, pad + 20.f), c.textPrimary);
            drawMiniAnalogDial(d2d, rt, brush, w * 0.5f, 82.f, 38.f, st.wHour, st.wMinute, isDay, c);
            drawTabularText(rt, brush, tk, fNumBold.Get(), ok ? formatTimeHM(st) : L"—",
                            D2D1::RectF(pad, h - pad - 20.f, w - pad, h - pad), c.textSecondary, c.textSecondaryAlpha);
        } else {
            auto canonicalCity = [](View cName) -> Text {
                if (auto info = island::widget_i18n::resolveWorldCity(cName)) return info->canonicalId;
                return Text(cName);
            };
            auto hasCity = [&](const std::vector<Text>& list, View cand) {
                const auto cid = canonicalCity(cand);
                return std::any_of(list.begin(), list.end(),
                                   [&](const Text& existing) { return canonicalCity(existing) == cid; });
            };
            std::vector<Text> cities{primary};
            for (const wchar_t* cand : {L"tokyo", L"newYork", L"london", L"beijing"}) {
                if (cities.size() >= 3) break;
                if (!hasCity(cities, cand)) cities.emplace_back(cand);
            }
            if (isTall) {
                if (!hasCity(cities, L"london"))
                    cities.emplace_back(L"london");
                else
                    cities.emplace_back(L"beijing");
                const float gap = 10.f;
                const float cellW = (w - pad * 2.f - gap) * 0.5f;
                const float cellH = (h - pad * 2.f - gap) * 0.5f;
                for (unsigned i = 0; i < 4; ++i) {
                    const float tx = pad + static_cast<float>(i % 2) * (cellW + gap);
                    const float ty = pad + static_cast<float>(i / 2) * (cellH + gap);
                    drawClassicSubCard(rt, brush, tx, ty, cellW, cellH, innerR, c);
                    SYSTEMTIME local{};
                    const bool known = cityLocalTime(cities[i], local);
                    const float cx = tx + cellW * 0.5f;
                    if (known)
                        drawMiniAnalogDial(d2d, rt, brush, cx, ty + 52.f, 38.f, local.wHour, local.wMinute,
                                           local.wHour >= 6 && local.wHour < 18, c);
                    drawText(rt, brush, fCenterWhisp.Get(), island::widget_i18n::worldCityDisplayName(cities[i]),
                             D2D1::RectF(tx + 6.f, ty + 98.f, tx + cellW - 6.f, ty + 116.f), c.textSecondary,
                             c.textSecondaryAlpha);
                    drawTabularText(rt, brush, tk, fNumBold.Get(), known ? formatTimeHM(local) : L"—",
                                    D2D1::RectF(tx + 6.f, ty + 118.f, tx + cellW - 6.f, ty + 140.f), c.textPrimary);
                }
                return;
            }
            const float gap = 8.f;
            const float slotW = (w - pad * 2.f - gap * 2.f) / 3.f;
            for (size_t i = 0; i < cities.size(); ++i) {
                SYSTEMTIME st = d.now;
                const bool ok = cityLocalTime(cities[i], st);
                const bool isDay = (st.wHour >= 6 && st.wHour < 18);
                const float tx = pad + static_cast<float>(i) * (slotW + gap);
                drawClassicSubCard(rt, brush, tx, pad, slotW, h - pad * 2.f, innerR, c);
                const float cx = tx + slotW * 0.5f;
                drawMiniAnalogDial(d2d, rt, brush, cx, pad + 38.f, 28.f, st.wHour, st.wMinute, isDay, c);
                auto fCity = tk.make(12.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
                drawText(rt, brush, fCity.Get(), island::widget_i18n::worldCityDisplayName(cities[i]),
                         D2D1::RectF(tx + 4.f, pad + 74.f, tx + slotW - 4.f, pad + 94.f), c.textPrimary);
                drawTabularText(rt, brush, tk, fNumBold.Get(), ok ? formatTimeHM(st) : L"—",
                                D2D1::RectF(tx + 4.f, pad + 96.f, tx + slotW - 4.f, pad + 118.f), c.textSecondary,
                                c.textSecondaryAlpha);
            }
        }
        return;
    }
    if (k == L"storage") {
        ULARGE_INTEGER avail{}, total{}, freeBytes{};
        float usedFrac = 0;
        Text freeText;
        auto drive = safeField(d.config, L"drive");
        if (drive.empty()) drive = L"C:";
        auto root = drive.substr(0, 1) + L":\\";
        if (GetDriveTypeW(root.c_str()) == DRIVE_FIXED &&
            GetDiskFreeSpaceExW(root.c_str(), &avail, &total, &freeBytes) && total.QuadPart > 0) {
            usedFrac =
                static_cast<float>(1.0 - static_cast<double>(avail.QuadPart) / static_cast<double>(total.QuadPart));
            freeText = island::widget_i18n::trFormat(
                "widgets.storage.freeSpace", {{L"free", std::format(L"{:.0f} GiB", static_cast<double>(avail.QuadPart) /
                                                                                       (1024.0 * 1024.0 * 1024.0))}});
        } else {
            drawClassicSubCard(rt, brush, pad, pad, w - pad * 2.f, h - pad * 2.f, innerR, c);
            drawText(rt, brush, fTitle.Get(),
                     island::widget_i18n::trFormat("widgets.storage.spaceTitle", {{L"drive", drive}}),
                     D2D1::RectF(pad + 10.f, pad + 10.f, w - pad - 10.f, pad + 30.f), c.textPrimary);
            drawGlyph(d2d, rt, brush, L"disk", pad + 24.f, h * 0.5f + 10.f, 22.f, c.textSecondary,
                      c.textSecondaryAlpha);
            drawText(rt, brush, fSub.Get(), i18n::tr("widgets.storage.unavailable"),
                     D2D1::RectF(pad + 44.f, h * 0.5f, w - pad - 10.f, h * 0.5f + 22.f), c.textSecondary,
                     c.textSecondaryAlpha);
            return;
        }
        const float cx = isSmall ? w * 0.5f : 78.f;
        const float cy = isSmall ? 70.f : h * 0.5f;
        const uint32_t col = usedFrac > 0.85f ? c.red : c.blue;
        drawProgressRing(d2d, rt, brush, cx, cy, isSmall ? 38.f : 44.f, 5.5f, usedFrac, c.trackBg, c.trackBgAlpha, col);
        drawGlyph(d2d, rt, brush, L"disk", cx, cy - 10.f, 16.f, c.textPrimary);
        drawTabularText(rt, brush, tk, fNumBold.Get(), std::format(L"{:.0f}%", usedFrac * 100.f),
                        D2D1::RectF(cx - 32.f, cy + 4.f, cx + 32.f, cy + 22.f), c.textPrimary);
        if (isSmall) {
            drawText(rt, brush, fCenterWhisp.Get(), freeText, D2D1::RectF(pad, h - pad - 18.f, w - pad, h - pad),
                     c.textSecondary, c.textSecondaryAlpha);
        } else {
            const float rx = 144.f;
            drawText(rt, brush, fTitle.Get(),
                     title(island::widget_i18n::trFormat("widgets.storage.localDisk", {{L"drive", root.substr(0, 2)}})),
                     D2D1::RectF(rx, pad + 10.f, w - pad, pad + 30.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), freeText, D2D1::RectF(rx, pad + 36.f, w - pad, pad + 56.f), c.textSecondary,
                     c.textSecondaryAlpha);
            drawRangeBar(rt, brush, rx, pad + 72.f, w - pad - rx, 6.f, 0.f, usedFrac, c, col);
            const auto p = island::widget_i18n::trFormat(
                "widgets.storage.usedPercent",
                {{L"percent", std::to_wstring(static_cast<int>(std::lround(usedFrac * 100.f)))}});
            drawText(rt, brush, fWhisper.Get(), p, D2D1::RectF(rx, pad + 88.f, w - pad, pad + 106.f), c.textSecondary,
                     c.textSecondaryAlpha);
        }
        return;
    }

    if (k == L"focusStats" || k == L"screenTime") {
        const bool focus = k == L"focusStats";
        const double ms = reading(namedObj(d.snapshot, k.c_str()), L"todayMs");
        const double goal = std::max(1., reading(d.config, L"minutes", 60.));
        const int64_t mins = ms < 0 ? -1 : static_cast<int64_t>(ms / 60000.);
        const float ratio = std::max(0.f, static_cast<float>(mins / goal));
        const auto accent = focus ? c.blue : ratio > 1 ? c.orange : c.cyan;
        drawText(rt, brush, fTitle.Get(),
                 title(i18n::tr(focus ? "widgets.stats.todayFocus" : "widgets.stats.screenTime")),
                 D2D1::RectF(pad, pad, isSmall ? w - pad : w - 130.f, pad + 20.f), c.textPrimary);
        drawDurationCn(rt, brush, tk, pad, 48.f, isSmall ? w - pad * 2.f : 186.f, isSmall ? 26.f : 32.f, mins, c);
        auto goalText =
            island::widget_i18n::trFormat(focus ? "widgets.stats.goalMinutes" : "widgets.stats.limitMinutes",
                                          {{L"goal", std::format(L"{:.0f}", goal)}});
        if (isSmall) {
            drawRangeBar(rt, brush, pad, 102.f, w - pad * 2.f, 6.f, 0.f, std::min(1.f, ratio), c, accent);
            drawText(rt, brush, fWhisper.Get(), goalText, D2D1::RectF(pad, h - pad - 18.f, w - pad, h - pad),
                     c.textSecondary, c.textSecondaryAlpha);
        } else {
            drawProgressRing(d2d, rt, brush, w - 74.f, h * 0.5f, 46.f, 7.f, std::min(1.f, ratio), c.trackBg,
                             c.trackBgAlpha, accent);
            drawTabularText(rt, brush, tk, fNumBold.Get(), mins < 0 ? L"—" : std::format(L"{:.0f}%", ratio * 100.f),
                            D2D1::RectF(w - 114.f, h * 0.5f - 12.f, w - 34.f, h * 0.5f + 12.f), c.textPrimary);
            if (mins >= 0)
                goalText +=
                    island::widget_i18n::trFormat(ratio > 1 ? "widgets.stats.overMinutes" : "widgets.stats.leftMinutes",
                                                  {{L"diff", std::format(L"{:.0f}", std::abs(goal - mins))}});
            drawText(rt, brush, fSub.Get(), goalText, D2D1::RectF(pad, h - pad - 24.f, w - 130.f, h - pad),
                     c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"activityRings") {
        int total = 0, done = 0;
        if (auto tasks = namedArr(d.snapshot, L"todos")) {
            for (auto entry : tasks) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto task = entry.GetObject();
                if (field(task, L"date") != localDate(d.now) && !task.GetNamedBoolean(L"daily", false)) continue;
                ++total;
                if (task.GetNamedBoolean(L"completed", false)) ++done;
            }
        }
        const double focus = reading(namedObj(d.snapshot, L"focusStats"), L"todayMs") / 60000.0;
        const double water = reading(namedObj(d.snapshot, L"hydrationToday"), L"drankMl");
        const double goal =
            reading(namedObj(namedObj(d.snapshot, L"reminderPlugins"), L"hydration"), L"dailyGoalMl", 2000.0);
        const float cx = isSmall ? w * 0.5f : 80.f;
        const float cy = isSmall ? 70.f : h * 0.5f;
        drawProgressRing(
            d2d, rt, brush, cx, cy, 48.f, 8.f,
            std::clamp(static_cast<float>(focus / std::max(1.0, reading(d.config, L"minutes", 60.0))), 0.f, 1.f),
            c.trackBg, c.trackBgAlpha, c.red);
        drawProgressRing(d2d, rt, brush, cx, cy, 36.f, 8.f,
                         std::clamp(static_cast<float>(water / std::max(1.0, goal)), 0.f, 1.f), c.trackBg,
                         c.trackBgAlpha, c.blue);
        drawProgressRing(d2d, rt, brush, cx, cy, 24.f, 8.f,
                         std::clamp(static_cast<float>(done) / static_cast<float>(std::max(total, 1)), 0.f, 1.f),
                         c.trackBg, c.trackBgAlpha, c.green);
        if (isSmall) {
            drawText(rt, brush, fCenterWhisp.Get(), i18n::tr("widgets.rings.summary"),
                     D2D1::RectF(pad, h - pad - 18.f, w - pad, h - pad), c.textPrimary);
        } else {
            const float rx = 148.f, rw = w - rx - pad;
            drawClassicSubCard(rt, brush, rx, pad, rw, h - pad * 2.f, innerR, c);
            const struct {
                Text label;
                uint32_t col;
            } items[3]{
                {focus < 0 ? i18n::tr("widgets.rings.focusEmpty")
                           : island::widget_i18n::trFormat("widgets.rings.focusMinutes",
                                                           {{L"minutes", std::to_wstring(static_cast<int>(focus))}}),
                 c.red},
                {water < 0
                     ? i18n::tr("widgets.rings.waterEmpty")
                     : island::widget_i18n::trFormat("widgets.rings.waterMl", {{L"ml", std::format(L"{:.0f}", water)}}),
                 c.blue},
                {island::widget_i18n::trFormat("widgets.rings.todosFraction",
                                               {{L"done", std::to_wstring(done)}, {L"total", std::to_wstring(total)}}),
                 c.green},
            };
            const surface_layout::Axis list{h - pad * 2.f, 8.f, 8.f, 0.f};
            for (unsigned i = 0; i < 3; ++i) {
                const auto row = list.span(3, i);
                const float ry = pad + row.start + row.length * 0.5f;
                if (i > 0) drawDivider(rt, brush, rx + 12.f, rx + rw - 12.f, pad + row.start, c);
                brush->SetColor(D2D1::ColorF(items[i].col, 1.f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rx + 16.f, ry), 4.f, 4.f), brush);
                drawText(rt, brush, fSub.Get(), items[i].label,
                         D2D1::RectF(rx + 28.f, ry - 10.f, rx + rw - 10.f, ry + 10.f), c.textPrimary);
            }
        }
        return;
    }
    if (k == L"habitTracker") {
        const double count = safeField(d.config, L"day") == localDate(d.now) ? reading(d.config, L"count", 0.0) : 0.0;
        const double goal = std::max(1.0, reading(d.config, L"goal", 1.0));
        const bool doneToday = count >= goal;
        const auto checkRc = island::classic_widget::habitCheckInRect(w, h);
        const int todayIdx = (static_cast<int>(d.now.wDayOfWeek) + 6) % 7;
        const std::array<Text, 7> kWk{
            island::widget_i18n::weekdayTinyMonFirst(0), island::widget_i18n::weekdayTinyMonFirst(1),
            island::widget_i18n::weekdayTinyMonFirst(2), island::widget_i18n::weekdayTinyMonFirst(3),
            island::widget_i18n::weekdayTinyMonFirst(4), island::widget_i18n::weekdayTinyMonFirst(5),
            island::widget_i18n::weekdayTinyMonFirst(6)};
        if (isSmall) {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.habit.title")),
                     D2D1::RectF(pad, pad, w - pad - 48.f, pad + 20.f), c.textPrimary);
            drawTabularText(rt, brush, tk, fNumR.Get(), std::format(L"{:.0f}/{:.0f}", count, goal),
                            D2D1::RectF(w - pad - 52.f, pad + 2.f, w - pad, pad + 20.f), c.green);
            drawHeroWithUnit(rt, brush, tk, pad, 42.f, w - pad * 2.f, 32.f, std::format(L"{:.0f}", count),
                             i18n::tr("widgets.unit.times"), c);
            const float slotW = (w - pad * 2.f) / 7.f;
            for (int i = 0; i < 7; ++i) {
                const float cx = pad + slotW * (static_cast<float>(i) + 0.5f);
                const bool checked = i == todayIdx && doneToday;
                brush->SetColor(D2D1::ColorF(checked ? c.green : c.trackBg, checked ? 1.f : c.trackBgAlpha * 1.4f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, 102.f), 6.5f, 6.5f), brush);
                if (checked) drawGlyph(d2d, rt, brush, L"check", cx, 102.f, 7.5f, 0xffffffu);
            }
            drawClassicPill(rt, brush, tk, checkRc.left, checkRc.top, checkRc.width, checkRc.height,
                            i18n::tr("widgets.habit.checkInShort"), c.green, doneToday ? 0.22f : 0.16f, c.green, 1.f,
                            11.f);
        } else {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.habit.title")),
                     D2D1::RectF(pad, pad + 2.f, checkRc.left - 8.f, pad + 22.f), c.textPrimary);
            drawClassicPill(rt, brush, tk, checkRc.left, checkRc.top, checkRc.width, checkRc.height,
                            i18n::tr("widgets.habit.checkInShort"), c.green, doneToday ? 0.22f : 0.16f, c.green, 1.f,
                            11.f);
            drawText(rt, brush, fWhisper.Get(),
                     std::format(L"{:.0f} / {:.0f} · {}", count, goal,
                                 i18n::tr(doneToday ? "widgets.habit.doneToday" : "widgets.habit.weeklyStamps")),
                     D2D1::RectF(pad, pad + 28.f, w - pad, pad + 46.f), c.textSecondary, c.textSecondaryAlpha);
            const float slotW = (w - pad * 2.f) / 7.f;
            for (int i = 0; i < 7; ++i) {
                const float cx = pad + slotW * (static_cast<float>(i) + 0.5f);
                const float cy = 98.f;
                const bool checked = i == todayIdx && doneToday;
                const bool isToday = (i == todayIdx);
                if (checked) {
                    brush->SetColor(D2D1::ColorF(c.green, 1.f));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 15.f, 15.f), brush);
                    drawGlyph(d2d, rt, brush, L"check", cx, cy, 13.f, 0xffffffu);
                } else {
                    brush->SetColor(D2D1::ColorF(c.trackBg, c.trackBgAlpha));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 15.f, 15.f), brush);
                    if (isToday) {
                        brush->SetColor(D2D1::ColorF(c.green, 0.9f));
                        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 15.f, 15.f), brush, 1.8f);
                    }
                }
                drawText(rt, brush, fCenterWhisp.Get(), kWk[i], D2D1::RectF(cx - 14.f, 120.f, cx + 14.f, 138.f),
                         isToday ? c.green : c.textSecondary, isToday ? 1.f : c.textSecondaryAlpha);
            }
        }
        return;
    }
    if (k == L"netSpeed") {
        auto fmtSpeed = [&](View key) -> std::pair<Text, Text> {
            double v = reading(sys, key);
            if (v < 0.0) return {L"—", L""};
            if (v < 1024.0) return {std::format(L"{:.1f}", v), L"KB/s"};
            return {std::format(L"{:.2f}", v / 1024.0), L"MB/s"};
        };
        auto [rxN, rxU] = fmtSpeed(L"rxKiB");
        auto [txN, txU] = fmtSpeed(L"txKiB");
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.net.title")),
                 D2D1::RectF(pad, pad, w - pad - 20.f, pad + 20.f), c.textPrimary);
        brush->SetColor(D2D1::ColorF(c.green, 1.f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(w - pad - 6.f, pad + 10.f), 4.f, 4.f), brush);
        struct NetRow {
            const wchar_t* glyph;
            Text name;
            Text num;
            Text unit;
            uint32_t col;
            size_t histIdx;
        };
        const NetRow rows[2]{
            {L"arrowDown", i18n::tr("widgets.net.download"), rxN, rxU, c.blue, 0},
            {L"arrowUp", i18n::tr("widgets.net.upload"), txN, txU, c.green, 1},
        };
        for (int i = 0; i < 2; ++i) {
            const float ry = pad + 32.f + static_cast<float>(i) * 52.f;
            if (i > 0) drawDivider(rt, brush, pad, w - pad, ry - 8.f, c);
            drawGlyph(d2d, rt, brush, rows[i].glyph, pad + 8.f, ry + 18.f, 14.f, rows[i].col);
            if (isSmall) {
                drawHeroWithUnit(rt, brush, tk, pad + 22.f, ry + 2.f, w - pad * 2.f - 22.f, 22.f, rows[i].num,
                                 rows[i].unit, c);
            } else {
                drawText(rt, brush, fSub.Get(), rows[i].name, D2D1::RectF(pad + 22.f, ry + 8.f, 82.f, ry + 28.f),
                         c.textSecondary, c.textSecondaryAlpha);
                auto samples = history[3 + rows[i].histIdx];
                if (!samples.empty()) {
                    const float peak = std::max(1.f, *std::max_element(samples.begin(), samples.end()));
                    for (float& sample : samples)
                        sample /= peak;
                    drawSparkline(d2d, rt, brush, 86.f, ry + 2.f, 118.f, 30.f, samples, rows[i].col);
                }
                drawHeroWithUnit(rt, brush, tk, 214.f, ry + 2.f, w - pad - 214.f, 24.f, rows[i].num, rows[i].unit, c);
            }
        }
        return;
    }
    if (k == L"diskSpeed") {
        auto fmtSpeed = [&](View key) -> std::pair<Text, float> {
            double v = reading(sys, key);
            if (v < 0.0) return {L"—", 0.f};
            float frac = static_cast<float>(std::clamp(v / (1024.0 * 120.0), 0.06, 1.0));
            Text s = v < 1024.0 ? std::format(L"{:.0f} KB/s", v) : std::format(L"{:.1f} MB/s", v / 1024.0);
            return {s, frac};
        };
        auto [rdStr, rdFrac] = fmtSpeed(L"readKiB");
        auto [wrStr, wrFrac] = fmtSpeed(L"writeKiB");
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.disk.title")),
                 D2D1::RectF(pad, pad, w - pad - 44.f, pad + 20.f), c.textPrimary);
        drawText(rt, brush, fWhisperR.Get(), L"I/O", D2D1::RectF(w - pad - 44.f, pad + 2.f, w - pad, pad + 20.f),
                 c.textSecondary, c.textSecondaryAlpha);
        struct IoRow {
            Text label;
            Text val;
            float frac;
            uint32_t col;
        };
        const IoRow rows[2]{{i18n::tr("widgets.disk.read"), rdStr, rdFrac, c.blue},
                            {i18n::tr("widgets.disk.write"), wrStr, wrFrac, c.orange}};
        for (int i = 0; i < 2; ++i) {
            const float ry = pad + 32.f + static_cast<float>(i) * 52.f;
            drawText(rt, brush, fSub.Get(), rows[i].label, D2D1::RectF(pad, ry, 84.f, ry + 20.f), c.textSecondary,
                     c.textSecondaryAlpha);
            drawTabularText(rt, brush, tk, fNumR.Get(), rows[i].val, D2D1::RectF(84.f, ry, w - pad, ry + 20.f),
                            c.textPrimary);
            const int segs = isSmall ? 10 : 18;
            const int lit = static_cast<int>(std::lround(rows[i].frac * static_cast<float>(segs)));
            const float totalW = w - pad * 2.f;
            const float gap = 4.f;
            const float sw = (totalW - gap * static_cast<float>(segs - 1)) / static_cast<float>(segs);
            for (int s = 0; s < segs; ++s) {
                const float sx = pad + static_cast<float>(s) * (sw + gap);
                const bool on = s < lit;
                brush->SetColor(D2D1::ColorF(on ? rows[i].col : c.trackBg, on ? 1.f : c.trackBgAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, ry + 26.f, sx + sw, ry + 36.f), 2.5f, 2.5f),
                                         brush);
            }
        }
        return;
    }
    if (k == L"cpuTemp") {
        const double temp = reading(sys, L"cpuTemperature");
        const bool valid = (temp >= 0.0);
        const float frac = valid ? static_cast<float>(std::clamp((temp - 25.0) / 70.0, 0.05, 1.0)) : 0.f;
        const uint32_t col = !valid ? c.textSecondary : (temp < 55.0 ? c.blue : (temp < 76.0 ? c.green : c.red));
        const Text badge =
            i18n::tr(!valid ? "widgets.cpuTemp.disconnected"
                            : (temp < 55.0 ? "widgets.cpuTemp.cool"
                                           : (temp < 76.0 ? "widgets.cpuTemp.normal" : "widgets.cpuTemp.high")));
        const Text tempStr = valid ? std::format(L"{:.0f}", temp) : L"—";
        if (isSmall) {
            drawThermalArc(d2d, rt, brush, w * 0.5f, 74.f, 44.f, 6.f, frac, c, col);
            auto fVal = tk.make(28.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawTabularText(rt, brush, tk, fVal.Get(), valid ? tempStr + L"°" : L"—",
                            D2D1::RectF(26.f, 56.f, w - 26.f, 92.f), c.textPrimary);
            drawClassicPill(rt, brush, tk, (w - 78.f) * 0.5f, h - pad - 22.f, 78.f, 22.f, badge, col, 0.16f, col, 1.f,
                            11.f);
        } else {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.cpuTemp.title")),
                     D2D1::RectF(pad, pad + 2.f, 196.f, pad + 22.f), c.textPrimary);
            drawHeroWithUnit(rt, brush, tk, pad, 48.f, 180.f, 44.f, tempStr, L"°C", c);
            drawClassicPill(rt, brush, tk, pad, h - pad - 24.f, 78.f, 24.f, badge, col, 0.16f, col, 1.f, 11.f);
            drawThermalArc(d2d, rt, brush, w - 78.f, h * 0.5f + 2.f, 46.f, 6.5f, frac, c, col);
            drawText(rt, brush, fCenterWhisp.Get(), L"CPU",
                     D2D1::RectF(w - 110.f, h * 0.5f - 8.f, w - 46.f, h * 0.5f + 12.f), c.textSecondary,
                     c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"volumeSlider") {
        // 竖向裁切滑块胶囊（音量 / 亮度）
        const double vol = reading(sys, L"volume");
        const bool muted = sys && sys.GetNamedBoolean(L"muted", false);
        const float volFrac = (vol < 0.0 || muted) ? 0.f : static_cast<float>(std::clamp(vol / 100.0, 0.0, 1.0));
        const double bri = reading(sys, L"brightness");
        const float briFrac = static_cast<float>(std::clamp(bri / 100.0, 0.0, 1.0));
        auto drawVerticalCapsule = [&](float x, float y, float cw, float ch, float frac, const wchar_t* glyph,
                                       View valStr) {
            const D2D1_RECT_F rc = D2D1::RectF(x, y, x + cw, y + ch);
            const float r = std::min(innerR, cw * 0.36f);
            auto geo = makeSquircle(d2d, rc, r);
            brush->SetColor(D2D1::ColorF(c.sliderTrack, 1.f));
            if (geo) rt->FillGeometry(geo.Get(), brush);
            ComPtr<ID2D1Layer> layer;
            if (geo && SUCCEEDED(rt->CreateLayer(nullptr, &layer))) {
                rt->PushLayer(D2D1::LayerParameters(rc, geo.Get()), layer.Get());
                const float fillH = ch * frac;
                if (fillH > 1.f) {
                    brush->SetColor(D2D1::ColorF(c.sliderFill, 1.f));
                    rt->FillRectangle(D2D1::RectF(x, y + ch - fillH, x + cw, y + ch), brush);
                }
                rt->PopLayer();
            }
            const bool iconOnFill = frac > 0.22f;
            const uint32_t iconRgb = iconOnFill ? (c.light ? 0xffffffu : 0x1c1c1eu) : c.textSecondary;
            drawGlyph(d2d, rt, brush, glyph, x + cw * 0.5f, y + ch - 22.f, 16.f, iconRgb);
            const bool txtOnFill = frac > 0.80f;
            const uint32_t txtRgb = txtOnFill ? (c.light ? 0xffffffu : 0x1c1c1eu) : c.textPrimary;
            drawTabularText(rt, brush, tk, fNumBold.Get(), valStr, D2D1::RectF(x, y + 12.f, x + cw, y + 32.f), txtRgb);
        };
        if (isSmall) {
            drawVerticalCapsule((w - 82.f) * 0.5f, pad, 82.f, h - pad * 2.f, volFrac, L"speaker",
                                muted ? i18n::tr("widgets.volume.muteShort") : percent(L"volume"));
        } else {
            if (isTall) {
                const surface_layout::Axis cols{w, 32.f, 32.f, 28.f};
                for (unsigned i = 0; i < 2; ++i) {
                    auto track = cols.span(2, i);
                    const auto label = i == 0 ? (muted ? i18n::tr("widgets.volume.muteShort") : percent(L"volume"))
                                              : percent(L"brightness");
                    drawVerticalCapsule(track.start, 24.f, track.length, 246.f, i == 0 ? volFrac : briFrac,
                                        i == 0 ? L"speaker" : L"sun", label);
                    drawText(rt, brush, fNumBold.Get(),
                             i18n::tr(i == 0 ? "widgets.volume.title" : "widgets.volume.brightness"),
                             D2D1::RectF(track.start, 280.f, track.start + track.length, 313.f), c.textPrimary);
                }
                return;
            }
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.volume.systemTitle")),
                     D2D1::RectF(pad, pad + 2.f, 164.f, pad + 22.f), c.textPrimary);
            drawHeroWithUnit(rt, brush, tk, pad, 48.f, 152.f, 40.f,
                             muted ? L"0" : (vol < 0.0 ? L"—" : std::format(L"{:.0f}", vol)), L"%", c);
            drawClassicPill(rt, brush, tk, pad, h - pad - 24.f, 84.f, 24.f,
                            i18n::tr(muted     ? "widgets.volume.muted"
                                     : vol < 0 ? "widgets.volume.noData"
                                               : "widgets.volume.normal"),
                            muted ? c.red : c.blue, 0.16f, muted ? c.red : c.blue, 1.f, 11.f);
            drawVerticalCapsule(w - pad - 144.f, pad, 64.f, h - pad * 2.f, volFrac, L"speaker",
                                muted ? i18n::tr("widgets.volume.muteShort") : percent(L"volume"));
            drawVerticalCapsule(w - pad - 68.f, pad, 64.f, h - pad * 2.f, briFrac, L"sun", percent(L"brightness"));
        }
        return;
    }
    if (k == L"aiQuota") {
        auto quota = namedObj(d.snapshot, L"aiQuota");
        QuotaLogos logos;
        if (isTall) {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.aiQuota.title")),
                     D2D1::RectF(pad, pad, w - pad, pad + 22.f), c.textPrimary);
            unsigned index = 0;
            if (auto sources = namedArr(quota, L"readings"))
                for (auto entry : sources) {
                    if (entry.ValueType() != JsonValueType::Object) continue;
                    auto source = entry.GetObject();
                    auto metrics = namedArr(source, L"metrics");
                    if (!metrics) continue;
                    for (auto metricEntry : metrics) {
                        if (index == 6 || metricEntry.ValueType() != JsonValueType::Object) break;
                        auto metric = metricEntry.GetObject();
                        const float y = pad + 32.f + static_cast<float>(index++) * 46.f;
                        auto label = field(source, L"name") + L"  " + field(metric, L"label");
                        const bool branded =
                            logos.draw(rt, field(source, L"provider"), !c.light, pad + 10.f, y + 11.f, 20.f);
                        drawText(rt, brush, fSub.Get(), label,
                                 D2D1::RectF(pad + (branded ? 26.f : 0.f), y, w - 104.f, y + 22.f), c.textPrimary);
                        drawTabularText(rt, brush, tk, fNumR.Get(), field(metric, L"value", L"—"),
                                        D2D1::RectF(w - 104.f, y, w - pad, y + 22.f), c.textPrimary);
                        const auto pct = reading(metric, L"percent");
                        if (pct >= 0)
                            drawRangeBar(rt, brush, pad, y + 28.f, w - 2.f * pad, 5.f, 0.f,
                                         static_cast<float>(pct / 100.0), c, c.purple);
                        else
                            drawDivider(rt, brush, pad, w - pad, y + 30.f, c);
                    }
                }
            if (!index) {
                drawClassicSubCard(rt, brush, pad, pad + 30.f, w - pad * 2.f, h - pad * 2.f - 30.f, innerR, c);
                drawGlyph(d2d, rt, brush, L"spark", w * 0.5f, h * 0.45f, 44.f, c.purple);
                drawText(rt, brush, fCenterWhisp.Get(),
                         safeField(quota, L"status", i18n::tr("widgets.aiQuota.waitingSync")),
                         D2D1::RectF(pad + 8.f, h * 0.55f, w - pad - 8.f, h * 0.55f + 24.f), c.textSecondary,
                         c.textSecondaryAlpha);
            }
            return;
        }
        Text providerId;
        Text provider = title(i18n::tr("widgets.aiQuota.title")), valStr = L"—",
             labelStr = safeField(quota, L"status", i18n::tr("widgets.aiQuota.waitingSync"));
        float frac = 0.f;
        if (auto sources = namedArr(quota, L"readings")) {
            for (auto entry : sources) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto source = entry.GetObject();
                auto metrics = namedArr(source, L"metrics");
                if (!metrics || !metrics.Size()) continue;
                auto metric = metrics.GetObjectAt(0);
                providerId = field(source, L"provider");
                provider = field(source, L"name", provider);
                valStr = field(metric, L"value", L"—");
                labelStr = field(metric, L"label", labelStr);
                double pct = reading(metric, L"percent", -1.0);
                if (pct >= 0.0)
                    frac = static_cast<float>(std::clamp(pct / 100.0, 0.0, 1.0));
                else {
                    float parsed = 0.f;
                    if (swscanf_s(valStr.c_str(), L"%f", &parsed) == 1 && valStr.find(L'%') != Text::npos) {
                        frac = std::clamp(parsed / 100.f, 0.f, 1.f);
                    }
                }
                break;
            }
        }
        if (isSmall) {
            drawProgressRing(d2d, rt, brush, w * 0.5f, 68.f, 40.f, 5.5f, frac, c.trackBg, c.trackBgAlpha, c.purple);
            if (!logos.draw(rt, providerId, !c.light, w * 0.5f, 54.f, 24.f))
                drawGlyph(d2d, rt, brush, L"spark", w * 0.5f, 54.f, 16.f, c.purple);
            drawTabularText(rt, brush, tk, fNumBold.Get(), valStr, D2D1::RectF(24.f, 70.f, w - 24.f, 90.f),
                            c.textPrimary);
            drawText(rt, brush, fCenterWhisp.Get(), provider, D2D1::RectF(pad, h - pad - 18.f, w - pad, h - pad),
                     c.textSecondary, c.textSecondaryAlpha);
        } else {
            drawProgressRing(d2d, rt, brush, 78.f, h * 0.5f, 46.f, 6.f, frac, c.trackBg, c.trackBgAlpha, c.purple);
            if (!logos.draw(rt, providerId, !c.light, 78.f, h * 0.5f, 44.f))
                drawGlyph(d2d, rt, brush, L"spark", 78.f, h * 0.5f, 22.f, c.purple);
            drawText(rt, brush, fTitle.Get(), provider, D2D1::RectF(146.f, pad + 6.f, w - pad, pad + 26.f),
                     c.textPrimary);
            auto fVal = tk.make(valStr.size() > 8 ? 22.f : 34.f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawTabularText(rt, brush, tk, fVal.Get(), valStr, D2D1::RectF(146.f, 50.f, w - pad, 98.f), c.textPrimary);
            drawClassicPill(rt, brush, tk, 146.f, h - pad - 24.f, std::min(156.f, w - pad - 146.f), 24.f, labelStr,
                            c.purple, 0.16f, c.purple, 1.f, 11.f, true);
        }
        return;
    }
    if (k == L"quote") {
        const std::array<Text, 3> quotes{i18n::tr("widgets.quote.default1"), i18n::tr("widgets.quote.default2"),
                                         i18n::tr("widgets.quote.default3")};
        auto text = safeField(d.config, L"text");
        if (text.empty()) text = quotes[d.now.wDay % 3];
        brush->SetColor(D2D1::ColorF(c.amber, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, pad + 4.f, pad + 3.5f, h - pad - 30.f), 1.8f, 1.8f),
                                 brush);
        auto font = tk.make(isSmall ? 14.f : 16.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        drawText(rt, brush, font.Get(), text, D2D1::RectF(pad + 14.f, pad + 4.f, w - pad, h - pad - 28.f),
                 c.textPrimary);
        drawDivider(rt, brush, pad, w - pad, h - pad - 22.f, c);
        drawText(rt, brush, fWhisper.Get(), title(i18n::tr("widgets.quote.title")),
                 D2D1::RectF(pad, h - pad - 16.f, w * 0.55f, h - pad), c.amber);
        drawText(rt, brush, fWhisperR.Get(), island::widget_i18n::formatMonthDay(d.now.wMonth, d.now.wDay),
                 D2D1::RectF(w * 0.55f, h - pad - 16.f, w - pad, h - pad), c.textSecondary, c.textSecondaryAlpha);
        return;
    }
    if (k == L"photoFrame") {
        if (!paintPhoto(rt, safeField(d.config, L"folder"), w, h)) {
            drawClassicSubCard(rt, brush, pad, pad, w - pad * 2.f, h - pad * 2.f, innerR, c);
            drawDashedRoundedRect(d2d, rt, brush, D2D1::RectF(pad + 4.f, pad + 4.f, w - pad - 4.f, h - pad - 4.f),
                                  std::max(4.f, innerR - 4.f), c.textSecondary, c.textSecondaryAlpha * 0.65f);
            drawGlyph(d2d, rt, brush, L"photo", w * 0.5f, h * 0.5f - 12.f, 28.f, c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fCenterWhisp.Get(), i18n::tr("widgets.photoFrame.unconfigured"),
                     D2D1::RectF(pad + 8.f, h * 0.5f + 12.f, w - pad - 8.f, h * 0.5f + 32.f), c.textSecondary,
                     c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"appFolder") {
        auto items = namedArr(d.config, L"items");
        const uint32_t count = items ? items.Size() : 0;
        if (isTall) {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.appFolder.title")),
                     D2D1::RectF(pad, pad, w - pad, pad + 22.f), c.textPrimary);
            if (!count) {
                drawClassicSubCard(rt, brush, pad, pad + 30.f, w - pad * 2.f, h - pad * 2.f - 30.f, innerR, c);
                drawGlyph(d2d, rt, brush, L"folder", w * 0.5f, h * 0.46f, 52.f, c.blue);
                drawText(rt, brush, fCenterWhisp.Get(), i18n::tr("widgets.appFolder.rightClickAdd"),
                         D2D1::RectF(pad + 8.f, h * 0.58f, w - pad - 8.f, h * 0.58f + 24.f), c.textSecondary,
                         c.textSecondaryAlpha);
            }
            for (unsigned i = 0; i < std::min(9u, count); ++i) {
                const float y = pad + 30.f + 30.f * static_cast<float>(i);
                drawGlyph(d2d, rt, brush, L"grid", pad + 8.f, y + 14.f, 14.f, c.blue);
                drawText(rt, brush, fSub.Get(), Path(Text(items.GetStringAt(i))).filename().wstring(),
                         D2D1::RectF(pad + 26.f, y, w - pad, y + 28.f), c.textPrimary);
                if (i) drawDivider(rt, brush, pad + 26.f, w - pad, y, c);
            }
            return;
        }
        const uint32_t tileCols[4]{c.blue, c.green, c.orange, c.purple};
        const wchar_t* tileGlyphs[4]{L"grid", L"folder", L"note", L"spark"};
        auto drawCluster = [&](float ox, float oy, float boxSide) {
            const float gap = 8.f;
            const float cell = (boxSide - gap) * 0.5f;
            for (int i = 0; i < 4; ++i) {
                const float tx = ox + static_cast<float>(i % 2) * (cell + gap);
                const float ty = oy + static_cast<float>(i / 2) * (cell + gap);
                const bool hasItem = static_cast<uint32_t>(i) < count;
                brush->SetColor(D2D1::ColorF(hasItem ? tileCols[i] : c.surfaceContainer, hasItem ? 0.18f : 1.f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + cell, ty + cell), innerR, innerR),
                                         brush);
                drawGlyph(d2d, rt, brush, tileGlyphs[i], tx + cell * 0.5f, ty + cell * 0.5f, cell * 0.38f,
                          hasItem ? tileCols[i] : c.textSecondary, hasItem ? 1.f : c.textSecondaryAlpha);
            }
        };
        if (isSmall) {
            drawCluster(pad, pad, w - pad * 2.f);
        } else {
            drawCluster(pad, pad + 4.f, h - pad * 2.f - 8.f);
            const float rx = pad + (h - pad * 2.f - 8.f) + 16.f;
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.appFolder.title")),
                     D2D1::RectF(rx, pad + 8.f, w - pad, pad + 28.f), c.textPrimary);
            drawHeroWithUnit(rt, brush, tk, rx, 52.f, w - pad - rx, 34.f, std::to_wstring(count),
                             i18n::tr("widgets.unit.apps"), c);
            drawClassicPill(rt, brush, tk, rx, h - pad - 24.f, 92.f, 24.f,
                            i18n::tr(count > 0 ? "widgets.appFolder.oneClick" : "widgets.appFolder.pendingAdd"), c.blue,
                            0.16f, c.blue, 1.f, 11.f);
        }
        return;
    }
    if (k == L"launcher") {
        auto target = safeField(d.config, L"target");
        auto name = Path(target).filename().wstring();
        const Text label =
            target.empty() ? i18n::tr("widgets.launcher.unconfiguredApp") : (name.empty() ? target : name);
        const auto actRc = island::classic_widget::launcherActionRect(w, h);
        const Text actText = i18n::tr(target.empty() ? "widgets.launcher.unconfigured" : "widgets.launcher.launchNow");
        if (isSmall) {
            brush->SetColor(D2D1::ColorF(c.blue, 0.16f));
            rt->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(w * 0.5f - 26.f, pad + 6.f, w * 0.5f + 26.f, pad + 58.f), innerR, innerR),
                brush);
            drawGlyph(d2d, rt, brush, L"play", w * 0.5f, pad + 32.f, 20.f, c.blue);
            auto fLbl = tk.make(13.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, fLbl.Get(), label, D2D1::RectF(pad, 84.f, w - pad, 106.f), c.textPrimary);
            drawClassicPill(rt, brush, tk, actRc.left, actRc.top, actRc.width, actRc.height, actText, c.blue, 0.16f,
                            c.blue, 1.f, 11.f);
        } else {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.launcher.title")),
                     D2D1::RectF(pad, pad + 6.f, 174.f, pad + 26.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), label, D2D1::RectF(pad, pad + 36.f, 174.f, pad + 58.f), c.textSecondary,
                     c.textSecondaryAlpha);
            drawClassicPill(rt, brush, tk, actRc.left, actRc.top, actRc.width, actRc.height, actText, c.blue, 0.18f,
                            c.blue, 1.f, 11.5f);
            const uint32_t cols[4]{c.blue, c.green, c.amber, c.purple};
            const wchar_t* glyphs[4]{L"play", L"folder", L"grid", L"spark"};
            const float gap = 8.f;
            const float tileW = (w - pad - 186.f - gap) * 0.5f;
            const float tileH = (h - pad * 2.f - gap) * 0.5f;
            for (int i = 0; i < 4; ++i) {
                const float tx = 186.f + static_cast<float>(i % 2) * (tileW + gap);
                const float ty = pad + static_cast<float>(i / 2) * (tileH + gap);
                brush->SetColor(D2D1::ColorF(cols[i], 0.15f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tileW, ty + tileH), innerR, innerR),
                                         brush);
                drawGlyph(d2d, rt, brush, glyphs[i], tx + tileW * 0.5f, ty + tileH * 0.5f, 18.f, cols[i]);
            }
        }
        return;
    }
    if (k == L"dropzone") {
        auto target = safeField(d.config, L"folder");
        auto name = Path(target).filename().wstring();
        auto shelfObj = namedObj(d.snapshot, L"shelf");
        auto shelfArr = namedArr(shelfObj, L"items");
        const uint32_t stagedCount = shelfArr ? shelfArr.Size() : 0u;
        const Text shelfMode = safeField(shelfObj, L"mode", safeField(d.config, L"transferMode", L"copy"));
        const bool isMove = (shelfMode == L"move");
        const bool hover = d.dropHover;
        const Text label = target.empty() ? i18n::tr("widgets.dropzone.dragHint") : (name.empty() ? target : name);
        const auto stageRc = island::classic_widget::dropzoneStageAreaRect(w, h);
        const auto modeRc = island::classic_widget::dropzoneModePillRect(w, h);
        if (isSmall) {
            const D2D1_RECT_F dropRc = D2D1::RectF(pad, pad, w - pad, h - pad);
            if (hover) {
                brush->SetColor(D2D1::ColorF(c.blue, 0.14f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(dropRc, innerR, innerR), brush);
            }
            drawDashedRoundedRect(d2d, rt, brush, dropRc, innerR, c.blue, hover ? 0.96f : 0.55f);
            drawGlyph(d2d, rt, brush, L"folder", stageRc.centerX(), stageRc.top + 32.f, 24.f, c.blue);
            const Text centerText =
                hover ? i18n::tr("widgets.dropzone.releaseToStage")
                      : (stagedCount > 0 ? island::widget_i18n::trFormat("widgets.dropzone.stagedCount",
                                                                         {{L"count", std::to_wstring(stagedCount)}})
                                         : label);
            drawText(rt, brush, fCenterWhisp.Get(), centerText, D2D1::RectF(pad + 8.f, 82.f, w - pad - 8.f, 104.f),
                     hover ? c.blue : c.textPrimary);
            drawClassicPill(rt, brush, tk, modeRc.left, modeRc.top, modeRc.width, modeRc.height,
                            i18n::tr(isMove ? "widgets.dropzone.move" : "widgets.dropzone.copy"), c.blue, 0.16f, c.blue,
                            1.0f, 11.f);
        } else {
            const D2D1_RECT_F dropRc = D2D1::RectF(stageRc.left, stageRc.top, stageRc.right(), stageRc.bottom());
            if (hover) {
                brush->SetColor(D2D1::ColorF(c.blue, 0.14f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(dropRc, innerR, innerR), brush);
            }
            drawDashedRoundedRect(d2d, rt, brush, dropRc, innerR, c.blue, hover ? 0.96f : 0.55f);
            drawGlyph(d2d, rt, brush, L"folder", stageRc.centerX(), stageRc.centerY() - 14.f, 26.f, c.blue);
            drawText(rt, brush, fCenterWhisp.Get(),
                     i18n::tr(hover ? "widgets.dropzone.releaseToStage"
                                    : (stagedCount > 0 ? "widgets.dropzone.dragAllOut" : "widgets.dropzone.area")),
                     D2D1::RectF(stageRc.left + 4.f, stageRc.centerY() + 14.f, stageRc.right() - 4.f,
                                 stageRc.centerY() + 34.f),
                     c.blue);
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.dropzone.title")),
                     D2D1::RectF(162.f, pad, w - pad, pad + 20.f), c.textPrimary);
            if (stagedCount > 0 && shelfArr) {
                const uint32_t maxRows = (h >= 240.f) ? 5u : 2u;
                const uint32_t show = std::min<uint32_t>(stagedCount, maxRows);
                for (uint32_t idx = 0; idx < show; ++idx) {
                    if (shelfArr.GetAt(idx).ValueType() != JsonValueType::Object) continue;
                    auto row = shelfArr.GetObjectAt(idx);
                    const bool isMissing = row.GetNamedBoolean(L"missing", false);
                    const Text fname = safeField(row, L"name", i18n::tr("widgets.dropzone.fileFallback"));
                    const auto rowRc = island::classic_widget::dropzoneRowRect(w, h, idx);
                    const D2D1_RECT_F chipRc = D2D1::RectF(rowRc.left, rowRc.top, rowRc.right(), rowRc.bottom());
                    brush->SetColor(D2D1::ColorF(isMissing ? c.red : c.surfaceContainer, isMissing ? 0.18f : 1.f));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(chipRc, rowRc.cornerRadius, rowRc.cornerRadius), brush);
                    drawText(rt, brush, fWhisper.Get(),
                             isMissing
                                 ? island::widget_i18n::trFormat("widgets.dropzone.missingSuffix", {{L"name", fname}})
                                 : fname,
                             D2D1::RectF(rowRc.left + 8.f, rowRc.top + 3.f, rowRc.right() - 8.f, rowRc.bottom() - 3.f),
                             isMissing ? c.red : c.textPrimary);
                }
            } else {
                drawText(rt, brush, fSub.Get(), label, D2D1::RectF(162.f, 48.f, w - pad, 72.f), c.textSecondary,
                         c.textSecondaryAlpha);
            }
            drawClassicPill(rt, brush, tk, modeRc.left, modeRc.top, modeRc.width, modeRc.height,
                            i18n::tr(isMove ? "widgets.dropzone.move" : "widgets.dropzone.copy"), c.blue, 0.16f, c.blue,
                            1.0f, 11.f);
            const float secondX = modeRc.right() + 6.f;
            const float secondW = std::max(60.f, w - pad - secondX);
            drawClassicPill(rt, brush, tk, secondX, modeRc.top, secondW, modeRc.height,
                            stagedCount > 0 ? island::widget_i18n::trFormat("widgets.dropzone.stagedCount",
                                                                            {{L"count", std::to_wstring(stagedCount)}})
                                            : i18n::tr(target.empty() ? "widgets.dropzone.selectFolder"
                                                                      : "widgets.dropzone.folderReady"),
                            target.empty() && stagedCount == 0 ? c.surfaceContainer : c.blue,
                            target.empty() && stagedCount == 0 ? 1.f : 0.16f,
                            target.empty() && stagedCount == 0 ? c.textSecondary : c.blue, 1.0f, 11.f);
        }
        return;
    }
    if (k == L"clipboard") {
        const bool hasContent = IsClipboardFormatAvailable(CF_HDROP) || IsClipboardFormatAvailable(CF_DIB) ||
                                IsClipboardFormatAvailable(CF_UNICODETEXT) || CountClipboardFormats() != 0;
        const Text type = i18n::tr(IsClipboardFormatAvailable(CF_HDROP)         ? "widgets.clipboard.file"
                                   : IsClipboardFormatAvailable(CF_DIB)         ? "widgets.clipboard.image"
                                   : IsClipboardFormatAvailable(CF_UNICODETEXT) ? "widgets.clipboard.text"
                                   : CountClipboardFormats()                    ? "widgets.clipboard.other"
                                                                                : "widgets.clipboard.empty");
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.clipboard.title")),
                 D2D1::RectF(pad, pad + 1.f, w - pad - 66.f, pad + 21.f), c.textPrimary);
        drawClassicPill(rt, brush, tk, w - pad - 60.f, pad, 60.f, 22.f, L"Win+V", c.surfaceContainer, 1.f,
                        c.textSecondary, c.textSecondaryAlpha, 11.f);
        const float boxY = pad + 32.f;
        const float boxH = h - boxY - pad;
        drawClassicSubCard(rt, brush, pad, boxY, w - pad * 2.f, boxH, innerR, c);
        const float cy = boxY + boxH * 0.5f;
        brush->SetColor(D2D1::ColorF(c.blue, hasContent ? 0.18f : 0.08f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 28.f, cy), 17.f, 17.f), brush);
        drawGlyph(d2d, rt, brush, L"clipboard", pad + 28.f, cy, 15.f, hasContent ? c.blue : c.textSecondary);
        drawText(rt, brush, fTitle.Get(), type, D2D1::RectF(pad + 54.f, cy - 20.f, w - pad - 10.f, cy), c.textPrimary);
        drawText(rt, brush, fWhisper.Get(),
                 i18n::tr(hasContent ? "widgets.clipboard.ready" : "widgets.clipboard.waiting"),
                 D2D1::RectF(pad + 54.f, cy + 2.f, w - pad - 10.f, cy + 20.f), c.textSecondary, c.textSecondaryAlpha);
        return;
    }
    if (k == L"whiteNoise") {
        const bool playing = (noiseOwner == d.id && !d.id.empty());
        const auto toggleRc = island::classic_widget::whiteNoiseToggleRect(w, h);
        static constexpr float kEq[6]{0.42f, 0.84f, 0.60f, 0.94f, 0.52f, 0.72f};
        if (isSmall) {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.whiteNoise.title")),
                     D2D1::RectF(pad, pad, w - pad - 18.f, pad + 20.f), c.textPrimary);
            brush->SetColor(D2D1::ColorF(playing ? c.green : c.textSecondary, playing ? 1.f : 0.5f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(w - pad - 6.f, pad + 10.f), 4.f, 4.f), brush);
            const float bx0 = (w - (6.f * 8.f + 5.f * 7.f)) * 0.5f;
            for (int i = 0; i < 6; ++i) {
                const float bh = (playing ? kEq[i] : 0.24f) * 44.f;
                const float bx = bx0 + static_cast<float>(i) * 15.f;
                brush->SetColor(D2D1::ColorF(playing ? c.blue : c.trackBg, playing ? 1.f : c.trackBgAlpha * 1.5f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, 102.f - bh, bx + 8.f, 102.f), 4.f, 4.f),
                                         brush);
            }
            drawClassicPill(rt, brush, tk, toggleRc.left, toggleRc.top, toggleRc.width, toggleRc.height,
                            i18n::tr(playing ? "widgets.music.playing" : "widgets.music.paused"),
                            playing ? c.green : c.blue, 0.16f, playing ? c.green : c.blue, 1.f, 11.f);
        } else {
            drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.whiteNoise.title")),
                     D2D1::RectF(pad, pad + 1.f, w - pad - 78.f, pad + 21.f), c.textPrimary);
            drawClassicPill(rt, brush, tk, w - pad - 70.f, pad, 70.f, 22.f,
                            i18n::tr(playing ? "widgets.music.playing" : "widgets.music.paused"),
                            playing ? c.green : c.surfaceContainer, playing ? 0.18f : 1.f,
                            playing ? c.green : c.textSecondary, 1.f, 11.f);
            drawText(rt, brush, fSub.Get(),
                     i18n::tr(playing ? "widgets.whiteNoise.clickPause" : "widgets.whiteNoise.clickPlay"),
                     D2D1::RectF(pad, pad + 32.f, toggleRc.left - 12.f, pad + 56.f), c.textSecondary,
                     c.textSecondaryAlpha);
            for (int i = 0; i < 6; ++i) {
                const float bh = (playing ? kEq[i] : 0.24f) * 42.f;
                const float bx = pad + static_cast<float>(i) * 14.f;
                brush->SetColor(D2D1::ColorF(playing ? c.blue : c.trackBg, playing ? 0.9f : c.trackBgAlpha * 1.4f));
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(bx, h - pad - bh, bx + 7.f, h - pad), 3.5f, 3.5f), brush);
            }
            brush->SetColor(D2D1::ColorF(playing ? c.blue : c.surfaceContainer, 1.f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(toggleRc.centerX(), toggleRc.centerY()), toggleRc.width * 0.5f,
                                          toggleRc.height * 0.5f),
                            brush);
            drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", toggleRc.centerX(), toggleRc.centerY(), 16.f,
                      playing ? 0xffffffu : c.textPrimary);
        }
        return;
    }
    if (k == L"shortcuts" || k == L"quickDock") {
        struct Tile {
            const wchar_t* glyph;
            Text label;
            uint32_t col;
        };
        const Tile shortcuts[]{
            {L"grid", i18n::tr("widgets.shortcuts.settings"), c.blue},
            {L"clipboard", i18n::tr("widgets.shortcuts.clipboard"), c.green},
            {L"power", i18n::tr("widgets.shortcuts.power"), c.amber},
            {L"cpu", i18n::tr("widgets.shortcuts.taskManager"), c.red},
        };
        const Tile quick[]{
            {L"wifi", i18n::tr("widgets.quickDock.network"), c.blue},
            {L"bluetooth", i18n::tr("widgets.quickDock.bluetooth"), c.blue},
            {L"sun", i18n::tr("widgets.quickDock.display"), c.amber},
            {L"power", i18n::tr("widgets.quickDock.power"), c.green},
        };
        const auto* tiles = k == L"quickDock" ? quick : shortcuts;
        if (isWide) {
            drawText(rt, brush, fTitle.Get(),
                     title(i18n::tr(k == L"quickDock" ? "widgets.quickDock.title" : "widgets.shortcuts.title")),
                     D2D1::RectF(pad, pad - 2.f, w - pad, pad + 18.f), c.textPrimary);
        }
        for (int i = 0; i < 4; ++i) {
            const auto rc = island::classic_widget::quickTileRect(w, h, i);
            brush->SetColor(D2D1::ColorF(tiles[i].col, 0.14f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rc.left, rc.top, rc.right(), rc.bottom()),
                                                       rc.cornerRadius, rc.cornerRadius),
                                     brush);
            if (isSmall) {
                drawGlyph(d2d, rt, brush, tiles[i].glyph, rc.centerX(), rc.top + rc.height * 0.38f, 17.f, tiles[i].col);
                drawText(rt, brush, fCenterWhisp.Get(), tiles[i].label,
                         D2D1::RectF(rc.left + 2.f, rc.top + rc.height * 0.58f, rc.right() - 2.f, rc.bottom() - 4.f),
                         c.textPrimary);
            } else {
                drawGlyph(d2d, rt, brush, tiles[i].glyph, rc.left + 22.f, rc.centerY(), 17.f, tiles[i].col);
                drawText(rt, brush, fTitle.Get(), tiles[i].label,
                         D2D1::RectF(rc.left + 42.f, rc.top, rc.right() - 8.f, rc.bottom()), c.textPrimary);
            }
        }
        return;
    }
    if (k == L"yearProgress") {
        int passed = d.now.wDay;
        for (int month = 1; month < d.now.wMonth; ++month)
            passed += daysInMonth(d.now.wYear, month);
        const int totalDays = ((d.now.wYear % 4 == 0 && d.now.wYear % 100 != 0) || d.now.wYear % 400 == 0) ? 366 : 365;
        passed = std::clamp(passed, 1, totalDays);
        const float pct = static_cast<float>(passed) * 100.f / static_cast<float>(totalDays);
        const auto pctStr = std::format(L"{:.1f}%", pct);
        const auto remStr = island::widget_i18n::trFormat(
            "widgets.yearProgress.yearDaysLeft",
            {{L"year", std::to_wstring(d.now.wYear)}, {L"days", std::to_wstring(totalDays - passed)}});
        drawTabularText(rt, brush, tk, fHeroAiry.Get(), pctStr, D2D1::RectF(pad, pad, 168.f, 66.f), c.textPrimary);
        if (isWide)
            drawText(rt, brush, fWhisperR.Get(), remStr, D2D1::RectF(172.f, pad + 8.f, w - pad, pad + 26.f),
                     c.textSecondary, c.textSecondaryAlpha);
        drawDivider(rt, brush, pad, w - pad, 74.f, c);
        const int cols = isSmall ? 6 : 12;
        const int rows = isSmall ? 2 : 1;
        const float slotW = (w - pad * 2.f) / static_cast<float>(cols);
        for (int m = 1; m <= 12; ++m) {
            const int col = (m - 1) % cols;
            const int row = (m - 1) / cols;
            const float cx = pad + slotW * (static_cast<float>(col) + 0.5f);
            const float cy = (rows == 1) ? 110.f : (96.f + static_cast<float>(row) * 30.f);
            const uint32_t colRgb = (m == d.now.wMonth) ? c.red : (m < d.now.wMonth ? c.textPrimary : c.trackBg);
            const float alpha = (m == d.now.wMonth) ? 1.f : (m < d.now.wMonth ? 0.85f : c.trackBgAlpha * 1.4f);
            brush->SetColor(D2D1::ColorF(colRgb, alpha));
            rt->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(cx, cy), m == d.now.wMonth ? 7.f : 5.5f, m == d.now.wMonth ? 7.f : 5.5f),
                brush);
            if (rows == 1) {
                drawTabularText(rt, brush, tk, fCenterWhisp.Get(), std::format(L"{}", m),
                                D2D1::RectF(cx - 10.f, cy + 12.f, cx + 10.f, cy + 28.f), c.textSecondary,
                                c.textSecondaryAlpha);
            }
        }
        return;
    }

    // 25. uptime —— 绿点在线状态 + 弱化时长 + 健康条
    if (k == L"uptime") {
        const int64_t minutes = static_cast<int64_t>(GetTickCount64() / 60000);
        brush->SetColor(D2D1::ColorF(c.green, 1.f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 5.f, pad + 10.f), 4.f, 4.f), brush);
        drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.uptime.title")),
                 D2D1::RectF(pad + 16.f, pad, w - pad - 76.f, pad + 20.f), c.textPrimary);
        if (isWide) {
            drawClassicPill(rt, brush, tk, w - pad - 70.f, pad, 70.f, 22.f, i18n::tr("widgets.uptime.stable"), c.green,
                            0.18f, c.green, 1.f, 11.f);
        }
        drawDurationCn(rt, brush, tk, pad, 46.f, w - pad * 2.f, isSmall ? 24.f : 32.f, minutes, c);
        const int bars = isSmall ? 12 : 24;
        const float gap = 4.f;
        const float bw = (w - pad * 2.f - gap * static_cast<float>(bars - 1)) / static_cast<float>(bars);
        for (int i = 0; i < bars; ++i) {
            const float bx = pad + static_cast<float>(i) * (bw + gap);
            brush->SetColor(D2D1::ColorF(c.green, i == bars - 1 ? 1.f : 0.72f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, 102.f, bx + bw, 116.f), 2.f, 2.f), brush);
        }
        drawText(rt, brush, fWhisper.Get(), i18n::tr("widgets.uptime.sinceBoot"),
                 D2D1::RectF(pad, h - pad - 18.f, w - pad, h - pad), c.textSecondary, c.textSecondaryAlpha);
        return;
    }
    if (k == L"miniCalendar") {
        const auto ym = island::widget_i18n::formatYearMonth(d.now.wYear, d.now.wMonth);
        drawText(rt, brush, fTitle.Get(), ym, D2D1::RectF(pad, pad, 150.f, pad + 20.f), c.textPrimary);
        if (isWide)
            drawText(rt, brush, fWhisperR.Get(), weekdayCn(d.now.wDayOfWeek),
                     D2D1::RectF(w - 110.f, pad + 2.f, w - pad, pad + 20.f), c.red);
        const std::array<Text, 7> kWk{island::widget_i18n::weekdayTiny(0), island::widget_i18n::weekdayTiny(1),
                                      island::widget_i18n::weekdayTiny(2), island::widget_i18n::weekdayTiny(3),
                                      island::widget_i18n::weekdayTiny(4), island::widget_i18n::weekdayTiny(5),
                                      island::widget_i18n::weekdayTiny(6)};
        const float weekPad = isSmall ? 10.f : pad;
        const float slotW = (w - weekPad * 2.f) / 7.f;
        const float radius = isSmall ? 9.5f : 11.f;
        auto dayFont =
            tk.make(isSmall ? 12.f : 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
        for (int i = 0; i < 7; ++i) {
            const float cx = weekPad + slotW * (static_cast<float>(i) + 0.5f);
            drawText(rt, brush, fCenterWhisp.Get(), kWk[i], D2D1::RectF(cx - 12.f, 44.f, cx + 12.f, 60.f),
                     c.textSecondary, c.textSecondaryAlpha);
            int dayNum = static_cast<int>(d.now.wDay) - static_cast<int>(d.now.wDayOfWeek) + i;
            const int maxD = daysInMonth(d.now.wYear, d.now.wMonth);
            if (dayNum < 1) dayNum += daysInMonth(d.now.wYear, d.now.wMonth == 1 ? 12 : d.now.wMonth - 1);
            if (dayNum > maxD) dayNum -= maxD;
            const bool isToday = (i == static_cast<int>(d.now.wDayOfWeek));
            if (isToday) {
                brush->SetColor(D2D1::ColorF(c.red, 1.f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, 80.f), radius, radius), brush);
            }
            drawTabularText(rt, brush, tk, dayFont.Get(), std::format(L"{}", dayNum),
                            D2D1::RectF(cx - 14.f, 71.f, cx + 14.f, 89.f), isToday ? 0xffffffu : c.textPrimary);
        }
        drawDivider(rt, brush, pad, w - pad, 106.f, c);
        drawText(rt, brush, fWhisper.Get(), nextTask(d), D2D1::RectF(pad, h - pad - 18.f, w - pad, h - pad),
                 c.textSecondary, c.textSecondaryAlpha);
        return;
    }

    // 38. today / 兜底 —— 宽卡双栏（左：日期时间待办 / 右：实时三项微型进度条舱）
    const auto dateStr = island::widget_i18n::formatMonthDaySpaceWeekday(d.now.wMonth, d.now.wDay, d.now.wDayOfWeek);
    drawText(rt, brush, fTitle.Get(), title(i18n::tr("widgets.today.title")), D2D1::RectF(pad, pad, 160.f, pad + 20.f),
             c.textPrimary);
    if (isWide)
        drawText(rt, brush, fWhisperR.Get(), dateStr, D2D1::RectF(w - 150.f, pad + 2.f, w - pad, pad + 20.f), c.red);
    drawDivider(rt, brush, pad, w - pad, pad + 28.f, c);
    drawTabularText(rt, brush, tk, fHeroAiry.Get(), formatTimeHM(d.now), D2D1::RectF(pad, 54.f, 170.f, 106.f),
                    c.textPrimary);
    drawText(rt, brush, fWhisper.Get(), nextTask(d),
             D2D1::RectF(pad, h - pad - 18.f, isWide ? 174.f : w - pad, h - pad), c.textSecondary,
             c.textSecondaryAlpha);
    if (isWide) {
        const float rx = 182.f, ry0 = pad + 36.f, rw = w - rx - pad, rh = h - ry0 - pad;
        drawClassicSubCard(rt, brush, rx, ry0, rw, rh, innerR, c);
        struct MiniStat {
            Text name;
            float frac;
            uint32_t col;
        };
        const MiniStat stats[3]{
            {L"CPU", static_cast<float>(std::max(0.0, reading(sys, L"cpuPercent")) / 100.0), c.blue},
            {i18n::tr("widgets.system.memory"),
             static_cast<float>(std::max(0.0, reading(sys, L"memoryPercent")) / 100.0), c.green},
            {i18n::tr("widgets.today.battery"),
             static_cast<float>(std::max(0.0, reading(sys, L"batteryPercent")) / 100.0), c.amber},
        };
        const surface_layout::Axis list{rh, 6.f, 6.f, 0.f};
        for (unsigned i = 0; i < 3; ++i) {
            const auto row = list.span(3, i);
            const float cy = ry0 + row.start + row.length * 0.5f;
            drawText(rt, brush, fWhisper.Get(), stats[i].name, D2D1::RectF(rx + 10.f, cy - 8.f, rx + 50.f, cy + 8.f),
                     c.textSecondary, c.textSecondaryAlpha);
            drawRangeBar(rt, brush, rx + 52.f, cy - 2.5f, rw - 62.f, 5.f, 0.f, std::clamp(stats[i].frac, 0.f, 1.f), c,
                         stats[i].col);
        }
    }
}

// The same material pass feeds the library bitmap and the layered desktop window.
void paintWidgetSurface(ID2D1RenderTarget* rt, ID2D1Geometry* shell, ID2D1SolidColorBrush* brush, float w, float h,
                        const WidgetRenderData& d, const AppleTokens& c) {
    (void)w;
    (void)d;
    if (c.coui) {
        // ColorOS 17 pure flat surface layering: zero gradients, zero drop shadow, zero glow.
        brush->SetColor(D2D1::ColorF(c.cardBg, c.cardAlpha));
        rt->FillGeometry(shell, brush);
        return;
    }
    if (c.highContrast) {
        brush->SetColor(D2D1::ColorF(c.cardBg, 1.0f));
        rt->FillGeometry(shell, brush);
        return;
    }
    // Classic macOS WidgetKit matte card: zero loud colored radial blobs.
    // solidLight: clean alabaster (#FFFFFF -> #F7F8FA); solidDark: calm obsidian (#1C1D21 -> #212329).
    const uint32_t topRgb = c.light ? 0xffffffu : 0x1c1d21u;
    const uint32_t botRgb = c.light ? 0xf7f8fau : 0x22242au;
    D2D1_GRADIENT_STOP stops[]{{0.0f, D2D1::ColorF(topRgb, c.cardAlpha)}, {1.0f, D2D1::ColorF(botRgb, c.cardAlpha)}};
    ComPtr<ID2D1GradientStopCollection> colors;
    ComPtr<ID2D1LinearGradientBrush> surface;
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &colors)) &&
        SUCCEEDED(rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, 0.f), D2D1::Point2F(0.f, h)), colors.Get(),
            &surface))) {
        rt->FillGeometry(shell, surface.Get());
    } else {
        brush->SetColor(D2D1::ColorF(c.cardBg, c.cardAlpha));
        rt->FillGeometry(shell, brush);
    }
}

void paintWidgetRim(ID2D1RenderTarget* rt, ID2D1Geometry* shell, ID2D1SolidColorBrush* brush, float h,
                    const AppleTokens& c) {
    (void)h;
    if (c.coui) {
        // ColorOS 17 subtle 1px hairline border (#14000000 light / #22FFFFFF dark): strictly zero fake white highlight.
        brush->SetColor(D2D1::ColorF(c.border, c.borderAlpha * c.cardAlpha));
        rt->DrawGeometry(shell, brush, 1.f);
        return;
    }
    // Crisp 1px hairline border for classic solidLight / solidDark and High Contrast.
    brush->SetColor(D2D1::ColorF(c.border, c.highContrast ? 1.f : c.borderAlpha * c.cardAlpha));
    rt->DrawGeometry(shell, brush, 1.f);
}

struct WidgetRenderResources {
    ComPtr<IWICBitmap> bmp;
    ComPtr<ID2D1RenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1PathGeometry> shell;
    ComPtr<ID2D1PathGeometry> shellCoui;
    ComPtr<ID2D1Layer> clipLayer;
    ComPtr<IWICBitmapScaler> scaler;

    bool ready(const WidgetRenderCacheKey& key) const noexcept {
        if (!bmp || !rt || !brush || !shell || !shellCoui || !clipLayer) return false;
        if (key.factor > 1u && !scaler) return false;
        return true;
    }

    void reset() noexcept {
        // Release in reverse dependency order so render targets and scalers drop references before the backing bitmap.
        scaler.Reset();
        clipLayer.Reset();
        shellCoui.Reset();
        shell.Reset();
        brush.Reset();
        rt.Reset();
        bmp.Reset();
    }
};

struct WidgetRenderCache {
    WidgetRenderCacheState<WidgetRenderResources> state;

    bool ensure(IWICImagingFactory* wic, ID2D1Factory* d2d, UINT dipW, UINT dipH, float dpiScale, UINT factor) {
        const auto expected = makeWidgetRenderCacheKey(dipW, dipH, dpiScale, factor, wic, d2d);
        return state.ensure(expected, [&](WidgetRenderResources& res, const WidgetRenderCacheKey& key) {
            if (FAILED(wic->CreateBitmap(key.pxW * key.factor, key.pxH * key.factor, GUID_WICPixelFormat32bppPBGRA,
                                         WICBitmapCacheOnDemand, &res.bmp))) {
                return false;
            }
            const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                96.f * dpiScale * static_cast<float>(key.factor), 96.f * dpiScale * static_cast<float>(key.factor));
            if (FAILED(d2d->CreateWicBitmapRenderTarget(res.bmp.Get(), props, &res.rt))) return false;
            res.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            res.rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            if (FAILED(res.rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &res.brush))) return false;

            const D2D1_RECT_F cardRc =
                D2D1::RectF(1.f, 1.f, static_cast<float>(key.dipW) - 1.f, static_cast<float>(key.dipH) - 1.f);
            res.shell = makeSquircle(d2d, cardRc, kOuterRadius);
            res.shellCoui = makeSquircle(d2d, cardRc, kCouiOuterRadius);
            if (!res.shell || !res.shellCoui) return false;
            if (FAILED(res.rt->CreateLayer(nullptr, &res.clipLayer))) return false;

            if (key.factor > 1u) {
                if (FAILED(wic->CreateBitmapScaler(&res.scaler)) ||
                    FAILED(res.scaler->Initialize(res.bmp.Get(), key.pxW, key.pxH, WICBitmapInterpolationModeFant))) {
                    return false;
                }
            }
            return true;
        });
    }

    void reset() noexcept { state.invalidate(); }
    WidgetRenderResources& resources() noexcept { return state.resources(); }
    const WidgetRenderCacheKey& key() const noexcept { return state.key(); }
};

bool renderCardToBitmap(IWICImagingFactory* wic, ID2D1Factory* d2d, const TextKit& tk, UINT dipW, UINT dipH,
                        const WidgetRenderData& d, std::vector<uint8_t>& bgraOut, ComPtr<IWICBitmap>* wicOut = nullptr,
                        float dpiScale = 1.f, const island::a11y::A11yNode* focusedNode = nullptr,
                        WidgetRenderCache* cache = nullptr) {
    if (!wic || !d2d || dipW == 0 || dipH == 0 || !(dpiScale > 0.f)) return false;

    // The gallery already requests a double-resolution PNG. For desktop windows
    // integrate four premultiplied samples per pixel, including the shell alpha.
    const UINT factor = wicOut ? 1u : 2u;
    WidgetRenderCache localCache;
    WidgetRenderCache* activeCache = cache ? cache : &localCache;

    const float w = static_cast<float>(dipW);
    const float h = static_cast<float>(dipH);
    const AppleTokens c = tokensFor(d);
    const D2D1_RECT_F cardRc = D2D1::RectF(1.f, 1.f, w - 1.f, h - 1.f);

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!activeCache->ensure(wic, d2d, dipW, dipH, dpiScale, factor)) return false;
        auto& res = activeCache->resources();
        auto* rt = res.rt.Get();
        auto* brush = res.brush.Get();
        auto* shell = c.coui ? res.shellCoui.Get() : res.shell.Get();

        rt->BeginDraw();
        const bool hasPressScale = std::abs(d.pressScale - 1.f) > 1e-4f;
        const D2D1::Matrix3x2F cardXf =
            hasPressScale ? D2D1::Matrix3x2F::Scale(d.pressScale, d.pressScale, D2D1::Point2F(w * 0.5f, h * 0.5f))
                          : D2D1::Matrix3x2F::Identity();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        brush->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, 1.f));
        brush->SetOpacity(1.f);
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        rt->SetTransform(cardXf);
        paintWidgetSurface(rt, shell, brush, w, h, d, c);
        // overflow: hidden 严格裁剪内部全部子元素
        rt->PushLayer(D2D1::LayerParameters(cardRc, shell), res.clipLayer.Get());
        const auto& kind = d.kind;
        if (std::min(w, h) < 100 && kind != L"plugin" && kind != L"photoFrame") {
            const float designWidth = w > h ? 340.f : 164.f;
            const float zoom = surface_layout::fit(w, h, designWidth, 164.f);
            rt->SetTransform(D2D1::Matrix3x2F::Scale(zoom, zoom) *
                             D2D1::Matrix3x2F::Translation((w - designWidth * zoom) * .5f, (h - 164.f * zoom) * .5f) *
                             cardXf);
            paintWidgetContent(d2d, rt, brush, tk, designWidth, 164.f, d, c);
        } else {
            paintWidgetContent(d2d, rt, brush, tk, w, h, d, c);
        }
        rt->SetTransform(cardXf);
        if (d.hoverTarget.valid() && (d.hoverMix > 1e-3f || d.pressMix > 1e-3f)) {
            const D2D1_RECT_F hr =
                D2D1::RectF(d.hoverTarget.left, d.hoverTarget.top, d.hoverTarget.left + d.hoverTarget.width,
                            d.hoverTarget.top + d.hoverTarget.height);
            const float rad =
                std::min(d.hoverTarget.cornerRadius, std::min(d.hoverTarget.width, d.hoverTarget.height) * 0.5f);
            const uint32_t hlRgb = c.light ? 0x000000u : 0xffffffu;
            const float hlAlpha = std::clamp(0.08f * d.hoverMix + 0.12f * d.pressMix, 0.f, 0.24f);
            brush->SetColor(D2D1::ColorF(hlRgb, hlAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(hr, rad, rad), brush);
            if (d.pressMix > 0.15f) {
                brush->SetColor(D2D1::ColorF(hlRgb, 0.18f * d.pressMix));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(hr, rad, rad), brush, 1.f);
            }
            if (d.hoverTarget.isMenuButton) {
                const float cx = (hr.left + hr.right) * 0.5f;
                const float cy = (hr.top + hr.bottom) * 0.5f;
                const float dotAlpha = std::clamp(0.65f * std::max(d.hoverMix, d.pressMix), 0.f, 0.85f);
                brush->SetColor(D2D1::ColorF(c.textPrimary, dotAlpha));
                for (int dot = -1; dot <= 1; ++dot) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + static_cast<float>(dot) * 4.5f, cy), 1.35f, 1.35f),
                                    brush);
                }
            }
        }
        rt->PopLayer();

        paintWidgetRim(rt, shell, brush, h, c);
        if (focusedNode && !focusedNode->bounds.empty()) {
            island::a11y::drawFocusRing(rt, brush, focusedNode->bounds, focusedNode->cornerRadius,
                                        island::a11y::cachedSystemFocusRingStyle());
        }
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        const HRESULT endHr = rt->EndDraw();
        if (FAILED(endHr)) {
            activeCache->reset();
            if (endHr == D2DERR_RECREATE_TARGET && attempt == 0) continue;
            return false;
        }

        if (wicOut) {
            *wicOut = res.bmp;
            return true;
        }
        const UINT pxW = activeCache->key().pxW;
        const UINT pxH = activeCache->key().pxH;
        bgraOut.resize(static_cast<size_t>(pxW) * pxH * 4);
        if (FAILED(res.scaler->CopyPixels(nullptr, pxW * 4, static_cast<UINT>(bgraOut.size()), bgraOut.data()))) {
            activeCache->reset();
            return false;
        }
        return true;
    }
    return false;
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
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dw.GetAddressOf())))) {
        return false;
    }
    constexpr float kPreviewDpi = 2.0f; // 2x Retina 级高清超采样，字形锐利无发糊
    std::vector<uint8_t> pixels;
    ComPtr<IWICBitmap> wicBmp;
    if (!renderCardToBitmap(wic.Get(), d2d.Get(), TextKit(dw.Get()), width, height, data, pixels, &wicBmp,
                            kPreviewDpi)) {
        return false;
    }
    const UINT pxW = static_cast<UINT>(std::lround(width * kPreviewDpi));
    const UINT pxH = static_cast<UINT>(std::lround(height * kPreviewDpi));
    return encodeWicToPng(wic.Get(), wicBmp.Get(), pxW, pxH, pngBytes);
}

// ---------- 原生桌面小组件窗口管理器 ----------

double monotonicSeconds() noexcept {
    static const double invFreq = [] {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        return freq.QuadPart > 0 ? (1.0 / static_cast<double>(freq.QuadPart)) : 0.0;
    }();
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) * invFreq;
}

void wakeWidgetLoop() noexcept {
    std::lock_guard wlk(g_wakeMutex);
    if (g_wakeEvent) SetEvent(g_wakeEvent);
}

uint32_t queryDwmFrameIntervalMs() noexcept {
    DWM_TIMING_INFO timing{};
    timing.cbSize = sizeof(timing);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing))) {
        return island::widget_interaction::frameIntervalMsFromDwmRefresh(timing.rateCompose.uiNumerator,
                                                                         timing.rateCompose.uiDenominator);
    }
    return island::widget_interaction::kDefaultFrameIntervalMs;
}

struct WidgetMotionSettings {
    bool animation = true;
    bool reduceMotion = false;
    bool persistentReduce = false;
};

WidgetMotionSettings readWidgetMotionSettings(const Object& root) {
    WidgetMotionSettings out{};
    if (!root) return out;
    auto settings = namedObj(root, L"settings");
    out.animation = !settings || settings.GetNamedBoolean(L"Animation", true);
    out.reduceMotion = settings && settings.GetNamedBoolean(L"ReduceMotionEnabled", false);
    if (auto persistent = namedObj(settings, L"persistent")) {
        out.persistentReduce = persistent.GetNamedBoolean(L"reducedMotion", false);
    }
    return out;
}

LRESULT CALLBACK snapPreviewWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

struct SnapPreviewWindow {
    HWND hwnd = nullptr;
    IWICImagingFactory* wic = nullptr;
    ID2D1Factory* d2d = nullptr;
    bool visible = false;
    UINT cachedW = 0;
    UINT cachedH = 0;
    bool cachedValid = true;
    bool cachedLight = false;
    bool cachedCoui = false;
    std::vector<uint8_t> pixels;

    void ensureCreated() {
        if (hwnd) return;
        hwnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
                               L"DotIsle.DesktopWidget.SnapPreview", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    }

    bool renderGhost(UINT pxW, UINT pxH, bool validSlot, bool light, bool coui, float effScale) {
        if (!wic || !d2d || pxW == 0 || pxH == 0) return false;
        ComPtr<IWICBitmap> bmp;
        if (FAILED(wic->CreateBitmap(pxW, pxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp))) {
            return false;
        }
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        ComPtr<ID2D1RenderTarget> rt;
        if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) return false;
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush))) return false;

        const float inset = std::max(1.5f, 1.5f * effScale);
        const float radius = std::min((coui ? kCouiOuterRadius : kOuterRadius) * effScale,
                                      std::min(static_cast<float>(pxW), static_cast<float>(pxH)) * 0.45f);
        const D2D1_RECT_F rc = D2D1::RectF(inset, inset, std::max(inset + 1.f, static_cast<float>(pxW) - inset),
                                           std::max(inset + 1.f, static_cast<float>(pxH) - inset));
        auto shell = makeSquircle(d2d, rc, radius);

        const uint32_t accentRgb = validSlot ? (light ? kBlueLight : kBlueDark) : (light ? kRedLight : kRedDark);
        const float fillAlpha = validSlot ? (light ? 0.16f : 0.20f) : (light ? 0.18f : 0.24f);
        const float strokeAlpha = validSlot ? 0.80f : 0.88f;
        const float strokeW = std::clamp(2.f * effScale, 1.5f, 4.f);

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        if (shell) {
            brush->SetColor(D2D1::ColorF(accentRgb, fillAlpha));
            rt->FillGeometry(shell.Get(), brush.Get());
            brush->SetColor(D2D1::ColorF(accentRgb, strokeAlpha));
            rt->DrawGeometry(shell.Get(), brush.Get(), strokeW);
        } else {
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, radius, radius);
            brush->SetColor(D2D1::ColorF(accentRgb, fillAlpha));
            rt->FillRoundedRectangle(rr, brush.Get());
            brush->SetColor(D2D1::ColorF(accentRgb, strokeAlpha));
            rt->DrawRoundedRectangle(rr, brush.Get(), strokeW);
        }
        if (FAILED(rt->EndDraw())) return false;

        pixels.resize(static_cast<size_t>(pxW) * pxH * 4);
        return SUCCEEDED(bmp->CopyPixels(nullptr, pxW * 4, static_cast<UINT>(pixels.size()), pixels.data()));
    }

    void show(HWND draggedHwnd, RECT rect, bool validSlot, bool light, bool coui, float effScale) {
        const UINT pxW = static_cast<UINT>(std::max<long>(1L, rect.right - rect.left));
        const UINT pxH = static_cast<UINT>(std::max<long>(1L, rect.bottom - rect.top));
        ensureCreated();
        if (!hwnd) return;
        const bool needRender = pixels.empty() || cachedW != pxW || cachedH != pxH || cachedValid != validSlot ||
                                cachedLight != light || cachedCoui != coui;
        if (needRender) {
            if (!renderGhost(pxW, pxH, validSlot, light, coui, effScale)) return;
            cachedW = pxW;
            cachedH = pxH;
            cachedValid = validSlot;
            cachedLight = light;
            cachedCoui = coui;
        }
        SetWindowPos(hwnd, draggedHwnd ? draggedHwnd : HWND_BOTTOM, rect.left, rect.top, static_cast<int>(pxW),
                     static_cast<int>(pxH), SWP_NOACTIVATE | SWP_SHOWWINDOW);
        presentLayered(hwnd, rect.left, rect.top, pxW, pxH, pixels);
        visible = true;
    }

    void hide() noexcept {
        if (hwnd && visible) {
            ShowWindow(hwnd, SW_HIDE);
            visible = false;
        }
    }

    void destroy() noexcept {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        visible = false;
        pixels.clear();
        wic = nullptr;
        d2d = nullptr;
    }

    ~SnapPreviewWindow() { destroy(); }
};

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
    float monitorDpiScale = 1.0f;
    int waterGoal = 2000;
    double revision = 0;
    bool locked = false;
    Object timer{nullptr};
    Text previousClock;
    ULONGLONG tickStarted = 0;
    int pressedAction = 0;

    float effectiveScale() const noexcept { return island::computeEffectiveWidgetScale(scale, monitorDpiScale); }
    void setMonitorDpi(UINT dpi) noexcept { monitorDpiScale = island::monitorDpiScaleFromDpi(dpi); }

    int actionAt(LPARAM pos, WidgetHoverTarget* hitBoxOut = nullptr) const {
        const float eff = effectiveScale();
        const float px = GET_X_LPARAM(pos) / eff, py = GET_Y_LPARAM(pos) / eff;
        const bool coui = island::accessible::isCouiWidgetTheme(island::accessible::parseWidgetTheme(material, true));
        auto hit = [&](float left, float top, float width, float height, float rad, int code) {
            if (hitBoxOut) *hitBoxOut = WidgetHoverTarget{left, top, width, height, rad, false};
            return code;
        };
        auto hitRect = [&](const island::classic_widget::RectF& r, int code) {
            if (hitBoxOut) *hitBoxOut = WidgetHoverTarget{r.left, r.top, r.width, r.height, r.cornerRadius, false};
            return code;
        };
        const float fw = static_cast<float>(w);
        const float fh = static_cast<float>(h);
        if (kind == L"focus" || kind == L"pomodoro") {
            if (coui && w >= 260) {
                const float left = static_cast<float>(w) - 16.f - 96.f;
                if (px >= left && px < left + 96.f && py >= 48.f && py < 84.f)
                    return hit(left, 48.f, 96.f, 36.f, 18.f, 6);
                return 0;
            }
            if (coui) {
                const float left = w < 260 ? 42.f : 166.f, top = w < 260 ? 124.f : 102.f;
                if (px >= left && px < left + 80 && py >= top && py < top + 26)
                    return hit(left, top, 80.f, 26.f, 13.f, 6);
                return 0;
            }
            const bool hasTimer = static_cast<bool>(timer);
            const auto toggleRc = island::classic_widget::focusToggleRect(fw, fh, hasTimer);
            if (toggleRc.contains(px, py)) return hitRect(toggleRc, 6);
            if (hasTimer) {
                const auto resetRc = island::classic_widget::focusResetRect(fw, fh, true);
                if (resetRc.contains(px, py)) return hitRect(resetRc, 25);
            }
        }
        if (kind == L"quickDock" || kind == L"shortcuts") {
            constexpr int quick[]{16, 17, 14, 22}, shortcuts[]{15, 21, 22, 23};
            if (coui) {
                constexpr float pad = 16.f;
                if (w >= 260) {
                    if (px >= pad && px < static_cast<float>(w) - pad && py >= 58.f && py < 114.f) {
                        const float segW = (static_cast<float>(w) - pad * 2.f) / 4.f;
                        const int idx = std::clamp(static_cast<int>((px - pad) / segW), 0, 3);
                        return hit(pad + static_cast<float>(idx) * segW, 58.f, segW, 56.f, 14.f,
                                   kind == L"quickDock" ? quick[idx] : shortcuts[idx]);
                    }
                    return 0;
                }
                const surface_layout::Axis columns{static_cast<float>(w), pad, pad, 8.f};
                const surface_layout::Axis rows{static_cast<float>(h), 44.f, pad, 8.f};
                for (int i = 0; i < 4; ++i) {
                    auto col = columns.span(2, i % 2), row = rows.span(2, i / 2);
                    if (px >= col.start && px < col.start + col.length && py >= row.start &&
                        py < row.start + row.length)
                        return hit(col.start, row.start, col.length, row.length, 14.f,
                                   kind == L"quickDock" ? quick[i] : shortcuts[i]);
                }
                return 0;
            }
            for (int i = 0; i < 4; ++i) {
                const auto rc = island::classic_widget::quickTileRect(fw, fh, i);
                if (rc.contains(px, py)) return hitRect(rc, kind == L"quickDock" ? quick[i] : shortcuts[i]);
            }
        }
        if (kind == L"whiteNoise" && px >= 0 && px < w && py >= 0 && py < h) {
            if (coui) {
                if (w < 260 ? py >= 110 : std::hypot(px - (w - 46), py - 104) < 26) {
                    if (w < 260) return hit(16.f, 110.f, static_cast<float>(w) - 32.f, 38.f, 14.f, 10);
                    return hit(static_cast<float>(w) - 72.f, 78.f, 52.f, 52.f, 26.f, 10);
                }
                return 0;
            }
            const auto btnRc = island::classic_widget::whiteNoiseToggleRect(fw, fh);
            if (btnRc.contains(px, py)) return hitRect(btnRc, 10);
        }
        if (!coui && (kind == L"hydration" || kind == L"waterGoal")) {
            const auto rc = (kind == L"waterGoal") ? island::classic_widget::waterGoalActionRect(fw, fh)
                                                   : island::classic_widget::waterActionRect(fw, fh);
            if (rc.contains(px, py)) return hitRect(rc, 3);
        }
        if (!coui && kind == L"habitTracker") {
            const auto rc = island::classic_widget::habitCheckInRect(fw, fh);
            if (rc.contains(px, py)) return hitRect(rc, 4);
        }
        if (!coui && kind == L"launcher") {
            const auto rc = island::classic_widget::launcherActionRect(fw, fh);
            if (rc.contains(px, py)) return hitRect(rc, 24);
        }
        if (kind == L"music") {
            if (coui) {
                const float pad = (h >= 260) ? 18.f : 16.f;
                if (w < 260 && h < 260) {
                    const float cx = static_cast<float>(w) - pad - 17.f;
                    const float cy = pad + 17.f;
                    if (std::hypot(px - cx, py - cy) < 20.f) return hit(cx - 20.f, cy - 20.f, 40.f, 40.f, 20.f, 19);
                    return 0;
                }
                const float barH = (h >= 260) ? 44.f : 38.f;
                const float barTop = static_cast<float>(h) - pad - barH;
                if (px >= pad && px < static_cast<float>(w) - pad && py >= barTop && py < barTop + barH) {
                    const float segW = (static_cast<float>(w) - pad * 2.f) / 3.f;
                    const int idx = std::clamp(static_cast<int>((px - pad) / segW), 0, 2);
                    return hit(pad + static_cast<float>(idx) * segW, barTop, segW, barH, barH * 0.5f, 18 + idx);
                }
                return 0;
            }
            for (int i = 0; i < 3; ++i) {
                const auto rc = island::classic_widget::musicControlRect(fw, fh, i);
                if (rc.contains(px, py)) return hitRect(rc, 18 + i);
            }
        }
        return 0;
    }
    bool dragging = false;
    bool pendingDrag = false;
    std::vector<TodoTarget> todoTargets;
    Text pressedTodo;
    Text todoAt(LPARAM pos, WidgetHoverTarget* hitBoxOut = nullptr) const {
        const float eff = effectiveScale();
        const float px = GET_X_LPARAM(pos) / eff;
        const float py = GET_Y_LPARAM(pos) / eff;
        for (const auto& target : todoTargets) {
            if (target.box.contains(px, py)) {
                if (hitBoxOut) {
                    *hitBoxOut = WidgetHoverTarget{
                        target.box.left, target.box.top, target.box.width, target.box.height, 8.f, false};
                }
                return target.id;
            }
        }
        return {};
    }
    std::vector<ExtensionButton> pluginButtons;
    Text pressedPluginButton, pressedPluginId;
    POINT dragStartCursor{};
    POINT dragStartWin{};
    std::vector<WidgetWindow*>* peers = nullptr;
    SnapPreviewWindow* snapPreview = nullptr;
    bool needsPlacement = true;
    bool autoPlace = true;
    POINT saved{LONG_MIN, LONG_MIN};
    RECT workArea{};
    SIZE pixels() const {
        const float eff = effectiveScale();
        return {std::lround(w * eff), std::lround(h * eff)};
    }
    RECT bounds() const { return {x, y, x + pixels().cx, y + pixels().cy}; }
    ULONGLONG nextPaint = 0;
    bool dirty = true;
    bool pressedMenuButton = false;
    bool dropRegistered = false;
    bool dropHover = false;
    double shelfRevision = -1.0;
    std::wstring shelfMode = L"copy";
    std::vector<shelf::ShelfItem> shelfItems;
    bool shelfDragPending = false;
    int shelfPressedChip = -1;
    POINT shelfDragStart{};
    bool trackingMouse = false;
    bool hoveringInteractive = false;
    bool motionAllowed = true;
    WidgetHoverTarget activeHoverTarget{};
    island::widget_interaction::WidgetPressSpring pressSpring{};
    island::widget_interaction::WidgetSnapSpring snapSpring{};
    a11y::SurfaceUiaHost uia;
    HWND priorForeground = nullptr;
    bool keyboardFocused = false;
    WidgetRenderCache renderCache;

    bool anyControlPressed() const noexcept {
        return pressedAction != 0 || !pressedTodo.empty() || !pressedPluginButton.empty() || pressedMenuButton ||
               shelfPressedChip != -1;
    }

    ~WidgetWindow() {
        renderCache.reset();
        uia.disconnect();
        if (hwnd) {
            if (dropRegistered) {
                dnd::revokeFileDropTarget(hwnd);
                dropRegistered = false;
            }
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            DestroyWindow(hwnd);
        }
    }
};

UINT g_focusWidgetMsg = 0;
void showWidgetMenu(WidgetWindow& widget, POINT cursor);
void sendWidgetCommand(View command, const Object& value);

std::wstring widgetAccessibleName(const WidgetWindow& widget) {
    const auto pluginName = (widget.kind == L"plugin") ? safeField(widget.config, L"pluginName") : std::wstring{};
    return island::widget_i18n::widgetAccessibleName(widget.kind, pluginName);
}

bool invokeWidgetNode(WidgetWindow& widget, const std::wstring& nodeId) {
    if (nodeId.starts_with(L"plugin:")) {
        const std::wstring actionId = nodeId.substr(7);
        const std::wstring pluginId = safeField(widget.config, L"pluginId");
        for (const auto& btn : widget.pluginButtons) {
            if (btn.id == actionId && btn.enabled) {
                try {
                    Object value;
                    value.SetNamedValue(L"pluginId", str(pluginId));
                    value.SetNamedValue(L"surface", str(L"desktop"));
                    value.SetNamedValue(L"actionId", str(actionId));
                    sendWidgetCommand(L"pluginActionInvoke", value);
                    return true;
                } catch (...) {
                    return false;
                }
            }
        }
        return false;
    }
    if (nodeId == L"widget_menu" && widget.hwnd) {
        RECT wr{};
        GetWindowRect(widget.hwnd, &wr);
        POINT pt{(wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2};
        try {
            showWidgetMenu(widget, pt);
            return true;
        } catch (...) {
            return false;
        }
    }
    return false;
}

void syncWidgetA11y(WidgetWindow& widget) {
    if (!widget.hwnd) return;
    widget.uia.attach(widget.hwnd);
    a11y::A11yTreeSnapshot snap{};
    snap.surface = a11y::SurfaceKind::DesktopWidget;
    snap.rootName = widgetAccessibleName(widget);
    snap.rootRole = a11y::A11yRole::Group;
    snap.interactive = true;
    snap.dpiScale = widget.effectiveScale();
    snap.rootBounds = a11y::DipRect{0.f, 0.f, static_cast<float>(widget.w), static_cast<float>(widget.h)};

    a11y::A11yNode primary{};
    primary.id = L"widget_menu";
    primary.name = island::widget_i18n::widgetMenuAccessibleName(snap.rootName);
    primary.role = a11y::A11yRole::Button;
    primary.patterns = a11y::kPatternInvoke;
    primary.bounds = a11y::DipRect{4.f, 4.f, std::max(8.f, static_cast<float>(widget.w) - 8.f),
                                   std::max(8.f, static_cast<float>(widget.h) - 8.f)};
    primary.cornerRadius = kOuterRadius - 4.f;
    primary.enabled = true;
    primary.focusable = true;
    snap.nodes.push_back(std::move(primary));

    for (unsigned idx = 0; idx < widget.pluginButtons.size(); ++idx) {
        const auto& btn = widget.pluginButtons[idx];
        const Box box = extensionButtonBox(static_cast<float>(widget.w), static_cast<float>(widget.h), idx,
                                           static_cast<unsigned>(widget.pluginButtons.size()));
        a11y::A11yNode node{};
        node.id = L"plugin:" + btn.id;
        node.name = btn.label.empty() ? btn.id : btn.label;
        node.role = a11y::A11yRole::Button;
        node.patterns = a11y::kPatternInvoke;
        node.bounds = a11y::DipRect{box.left, box.top, box.width, box.height};
        node.cornerRadius = 10.f;
        node.enabled = btn.enabled;
        node.focusable = true;
        snap.nodes.push_back(std::move(node));
    }

    widget.uia.syncSnapshot(std::move(snap));
    widget.uia.setCallbacks({.onInvoke = [&widget](const std::wstring& id) { return invokeWidgetNode(widget, id); },
                             .onToggle = [&widget](const std::wstring& id) { return invokeWidgetNode(widget, id); },
                             .onSetRangeValue = {},
                             .onSetFocus =
                                 [&widget](const std::wstring&) {
                                     if (widget.hwnd) {
                                         widget.keyboardFocused = true;
                                         a11y::activateForKeyboardFocus(widget.hwnd);
                                         widget.dirty = true;
                                         widget.nextPaint = 0;
                                         wakeWidgetLoop();
                                     }
                                     widget.uia.notifyFocusChanged();
                                     return true;
                                 }});
}

void sendWidgetCommand(View command, const Object& value) {
    Object request;
    request.SetNamedValue(L"command", str(command));
    request.SetNamedValue(L"value", value);
    auto message = wideToUtf8(request.Stringify()) + "\n";
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), message.data(), static_cast<DWORD>(message.size()), &written, nullptr);
}

void toggleNoise(const Text& id) {
    if (!noiseOwner.empty()) PlaySoundW(nullptr, nullptr, 0);
    bool stop = noiseOwner == id;
    noiseOwner.clear();
    if (stop) return;
    static const auto wav = [] {
        constexpr DWORD samples = 22050 * 8;
        std::vector<BYTE> bytes(44 + samples);
        std::memcpy(bytes.data(), "RIFF    WAVEfmt ", 16);
        auto put = [&](int offset, DWORD value, int count = 4) { std::memcpy(bytes.data() + offset, &value, count); };
        put(4, samples + 36);
        put(16, 16);
        put(20, 1, 2);
        put(22, 1, 2);
        put(24, 22050);
        put(28, 22050);
        put(32, 1, 2);
        put(34, 8, 2);
        std::memcpy(bytes.data() + 36, "data", 4);
        put(40, samples);
        std::mt19937 random;
        for (size_t i = 44; i < bytes.size(); ++i)
            bytes[i] = static_cast<BYTE>(120 + random() % 17);
        return bytes;
    }();
    if (PlaySoundW(reinterpret_cast<LPCWSTR>(wav.data()), nullptr, SND_MEMORY | SND_LOOP | SND_ASYNC | SND_NODEFAULT))
        noiseOwner = id;
}

RECT availableSpace(int x, int y);
void arrangeWidgets(WidgetWindow& owner);
bool executeWidgetCommand(WidgetWindow& widget, int choice);

void runWidgetAction(WidgetWindow& widget, int choice) {
    Object value;
    value.SetNamedValue(L"id", str(widget.id));
    if (choice == 10) return toggleNoise(widget.id);
    if (choice == 3 || choice == 4 || choice == 24) {
        executeWidgetCommand(widget, choice);
        return;
    }
    if ((choice >= 14 && choice <= 17) || (choice >= 21 && choice <= 23)) {
        Text target;
        if (choice == 14) target = L"ms-settings:display";
        if (choice == 15) target = L"ms-settings:";
        if (choice == 16) target = L"ms-settings:network";
        if (choice == 17) target = L"ms-settings:bluetooth";
        if (choice == 21) target = L"ms-settings:clipboard";
        if (choice == 22) target = L"ms-settings:powersleep";
        if (choice == 23) {
            wchar_t dir[MAX_PATH]{};
            GetSystemDirectoryW(dir, MAX_PATH);
            target = (Path(dir) / L"Taskmgr.exe").wstring();
        }
        ShellExecuteW(widget.hwnd, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (choice == 6) {
        if (widget.timer) {
            value.SetNamedValue(L"id", widget.timer.Lookup(L"id"));
            value.SetNamedValue(L"revision", widget.timer.Lookup(L"revision"));
            value.SetNamedValue(L"action", str(L"toggle"));
            return sendWidgetCommand(L"timerAction", value);
        }
        auto timer = Object::Parse(LR"({"mode":"pomodoro","rounds":1,"rest":300})");
        auto seconds = num(reading(widget.config, L"minutes", 25) * 60);
        timer.SetNamedValue(L"focus", seconds);
        timer.SetNamedValue(L"duration", seconds);
        return sendWidgetCommand(L"timerCreate", timer);
    }
    if (choice == 25) {
        if (widget.timer) {
            value.SetNamedValue(L"id", widget.timer.Lookup(L"id"));
            value.SetNamedValue(L"revision", widget.timer.Lookup(L"revision"));
            value.SetNamedValue(L"action", str(L"reset"));
            return sendWidgetCommand(L"timerAction", value);
        }
        return;
    }
    if (choice >= 18 && choice <= 20) {
        value.SetNamedValue(L"action", str(choice == 18 ? L"previous" : choice == 19 ? L"toggle" : L"next"));
        return sendWidgetCommand(L"media", value);
    }
}

void applyWidgetScale(WidgetWindow& widget, float nextScale) {
    const float clamped = std::clamp(nextScale, 0.75f, 2.0f);
    if (std::abs(clamped - widget.scale) < 0.004f) return;
    widget.scale = clamped;
    Object value;
    value.SetNamedValue(L"id", str(widget.id));
    value.SetNamedValue(L"scale", num(clamped));
    value.SetNamedValue(L"opacity", num(widget.opacity));
    sendWidgetCommand(L"widgetUpdate", value);
}

void applyWidgetOpacity(WidgetWindow& widget, float nextOpacity) {
    const float clamped = std::clamp(nextOpacity, 0.05f, 1.0f);
    if (std::abs(clamped - widget.opacity) < 0.004f) return;
    widget.opacity = clamped;
    Object value;
    value.SetNamedValue(L"id", str(widget.id));
    value.SetNamedValue(L"opacity", num(clamped));
    sendWidgetCommand(L"widgetUpdate", value);
}

// Executes a widget command and returns true if the popover should close afterward.
bool executeWidgetCommand(WidgetWindow& widget, int choice) {
    if (choice == 43) {
        arrangeWidgets(widget);
        return true;
    }
    const auto& kind = widget.kind;
    auto items = namedArr(widget.config, L"items");
    auto target = safeField(widget.config, kind == L"launcher" ? L"target" : L"folder");
    if (kind == L"storage") target = safeField(widget.config, L"drive", L"C:").substr(0, 1) + L":\\";

    Object value;
    value.SetNamedValue(L"id", str(widget.id));
    if (choice == 1 || choice == 37 || choice == 7 || choice == 8 || choice == 9) {
        value.SetNamedValue(L"page", str(choice == 7                    ? L"timers"
                                         : (choice == 8 || choice == 9) ? L"todos"
                                                                        : L"widgets"));
        if (choice == 1) value.SetNamedValue(L"action", str(L"widgetConfigure"));
        if (choice == 8) {
            value.SetNamedValue(L"action", str(L"todoEdit"));
            value.SetNamedValue(L"id", str(L""));
        }
        sendWidgetCommand(L"settings", value);
        return true;
    }
    if (choice == 2) {
        sendWidgetCommand(L"weatherRefresh", value);
        return true;
    }
    if (choice == 3) {
        sendWidgetCommand(L"hydrationRecord", value);
        return true;
    }
    if (choice == 4 || choice == 5) {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        auto config = widget.config ? Object::Parse(widget.config.Stringify()) : Object{};
        auto day = localDate(now);
        double count = field(config, L"day") == day ? reading(config, L"count", 0) : 0;
        config.SetNamedValue(L"day", str(day));
        config.SetNamedValue(L"count", num(std::max(0., count + (choice == 4 ? 1 : -1))));
        value.SetNamedValue(L"config", config);
        sendWidgetCommand(L"widgetUpdate", value);
        return true;
    }
    if (choice == 6 || choice == 10 || (choice >= 14 && choice <= 23)) {
        runWidgetAction(widget, choice);
        return true;
    }
    if (choice >= 11 && choice <= 13) {
        value.SetNamedValue(L"step", num(choice == 11 ? 10 : choice == 12 ? 0 : 5));
        value.SetNamedValue(L"mute", flag(choice == 13));
        sendWidgetCommand(L"widgetVolume", value);
        return false;
    }
    if (choice == 24 || (choice >= 100 && choice <= 108)) {
        const bool isAppFolderItem = (choice >= 100);
        if (isAppFolderItem) {
            const unsigned itemIdx = static_cast<unsigned>(choice - 100);
            if (!items || itemIdx >= items.Size()) return false;
            target = Text(items.GetStringAt(itemIdx));
        }
        const bool isFolderAction = (choice == 24 && kind != L"launcher");
        const auto validated = isFolderAction ? island::widget_security::validateFolderTarget(target)
                                              : island::widget_security::validateLauncherTarget(target);
        if (validated.kind == island::widget_security::TargetActionKind::LocalDirectory) {
            ShellExecuteW(widget.hwnd, L"explore", validated.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (!isFolderAction && (validated.kind == island::widget_security::TargetActionKind::LocalApp ||
                                       validated.kind == island::widget_security::TargetActionKind::WebUrl)) {
            ShellExecuteW(widget.hwnd, L"open", validated.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return true;
    }
    if (choice == 60) {
        Object modeVal;
        modeVal.SetNamedValue(L"mode", str(widget.shelfMode == L"move" ? L"copy" : L"move"));
        sendWidgetCommand(L"shelfSetMode", modeVal);
        return false;
    }
    if (choice == 61) {
        sendWidgetCommand(L"shelfClear", Object{});
        return true;
    }
    if (choice >= 120 && choice < 125) {
        const size_t idx = static_cast<size_t>(choice - 120);
        if (idx < widget.shelfItems.size()) dnd::openPathInShell(widget.hwnd, widget.shelfItems[idx].path);
        return true;
    }
    if (choice >= 130 && choice < 135) {
        const size_t idx = static_cast<size_t>(choice - 130);
        if (idx < widget.shelfItems.size()) dnd::revealPathInExplorer(widget.shelfItems[idx].path);
        return true;
    }
    if (choice >= 30 && choice <= 32) {
        const wchar_t* sz = (choice == 30) ? L"small" : (choice == 31) ? L"medium" : L"large";
        widget.size = sz;
        value.SetNamedValue(L"size", str(sz));
        sendWidgetCommand(L"widgetUpdate", value);
        return false;
    }
    if (choice == 33 || choice == 34 || choice == 39 || choice == 44) {
        const wchar_t* mat = (choice == 33)   ? L"solidLight"
                             : (choice == 39) ? L"couiLight"
                             : (choice == 44) ? L"couiDark"
                                              : L"solidDark";
        widget.material = mat;
        value.SetNamedValue(L"material", str(mat));
        sendWidgetCommand(L"widgetUpdate", value);
        return false;
    }
    if (choice == 35) {
        widget.opacity = 1.0f;
        value.SetNamedValue(L"opacity", num(1));
        sendWidgetCommand(L"widgetUpdate", value);
        return false;
    }
    if (choice == 36) {
        widget.locked = !widget.locked;
        value.SetNamedValue(L"locked", flag(widget.locked));
        value.SetNamedValue(L"x", num(widget.x));
        value.SetNamedValue(L"y", num(widget.y));
        sendWidgetCommand(L"widgetUpdate", value);
        return false;
    }
    if (choice == 38) {
        sendWidgetCommand(L"widgetRemove", value);
        return true;
    }
    if (choice >= 50 && choice <= 57) {
        if (widget.locked) return false;
        const RECT area = availableSpace(widget.x, widget.y);
        const island::single_pointer::WorkArea work{area.left, area.top, area.right, area.bottom};
        const SIZE px = widget.pixels();
        const long width = px.cx;
        const long height = px.cy;
        const long step =
            std::max<long>(16, std::lround(island::single_pointer::kWidgetNudgeDp * widget.effectiveScale()));
        using Action = island::single_pointer::WidgetMoveAction;
        Action action = Action::nudgeUp;
        switch (choice) {
        case 50:
            action = Action::nudgeUp;
            break;
        case 51:
            action = Action::nudgeDown;
            break;
        case 52:
            action = Action::nudgeLeft;
            break;
        case 53:
            action = Action::nudgeRight;
            break;
        case 54:
            action = Action::snapTopLeft;
            break;
        case 55:
            action = Action::snapTopRight;
            break;
        case 56:
            action = Action::snapBottomLeft;
            break;
        case 57:
            action = Action::snapBottomRight;
            break;
        default:
            break;
        }
        const auto next =
            island::single_pointer::computeWidgetMove(work, widget.x, widget.y, width, height, action, step);
        widget.x = static_cast<int>(next.x);
        widget.y = static_cast<int>(next.y);
        if (widget.hwnd) SetWindowPos(widget.hwnd, HWND_BOTTOM, widget.x, widget.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        value.SetNamedValue(L"x", num(widget.x));
        value.SetNamedValue(L"y", num(widget.y));
        sendWidgetCommand(L"widgetUpdate", value);
        return false;
    }
    return false;
}

D2D1_RECT_F toD2dRect(const island::widget_popover::RectF& r) noexcept {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}

a11y::DipRect toDipRect(const island::widget_popover::RectF& r) noexcept {
    return a11y::DipRect{r.left, r.top, r.width(), r.height()};
}

LRESULT CALLBACK popoverWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

struct WidgetPopoverWindow {
    HWND hwnd = nullptr;
    HWND priorForeground = nullptr;
    WidgetWindow* widget = nullptr;
    IWICImagingFactory* wic = nullptr;
    ID2D1Factory* d2d = nullptr;
    const TextKit* fonts = nullptr;
    std::vector<uint8_t> pixels;

    bool visible = false;
    bool dirty = false;
    bool trackingMouse = false;
    bool keyboardFocused = false;
    bool draggingScale = false;
    bool draggingOpacity = false;
    bool imeComposing = false;
    float dpiScale = 1.0f;
    POINT anchorScreen{};
    int winX = 0;
    int winY = 0;
    UINT winPxW = 0;
    UINT winPxH = 0;
    float scrollOffsetDip = 0.f;

    widget_popover::PopoverHitResult hovered{};
    widget_popover::PopoverHitResult pressed{};
    widget_popover::PopoverOpenAnim openAnim{};
    a11y::SurfaceUiaHost uia;

    bool quickEditExpanded = false;
    widget_popover::QuickEditFieldSpec quickEditField{};
    std::wstring quickEditText;
    size_t quickEditCaret = 0;
    bool quickEditSelectAll = false;
    std::wstring quickEditError;

    std::vector<widget_popover::PopoverActionItem> actions;
    widget_popover::PopoverLayout layout{};

    void ensureCreated() {
        if (hwnd) return;
        const auto title = i18n::tr("widgets.popover.title");
        hwnd =
            CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"DotIsle.DesktopWidget.Popover",
                            title.c_str(), WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (hwnd) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        }
    }

    static std::vector<widget_popover::PopoverActionItem> buildActions(const WidgetWindow& w) {
        std::vector<widget_popover::PopoverActionItem> list;
        auto add = [&](int cmd, std::wstring label, bool checked = false, bool destructive = false,
                       bool isQuickEdit = false, bool sepBefore = false) {
            list.push_back(widget_popover::PopoverActionItem{cmd, L"action_" + std::to_wstring(cmd), std::move(label),
                                                             checked, destructive, isQuickEdit, sepBefore});
        };
        const auto& kind = w.kind;
        const bool weather = (kind == L"weather" || kind == L"daylight");
        const auto primary = widget_popover::primaryFieldSpec(kind, w.waterGoal);
        if (!primary.empty()) {
            add(40, i18n::tr(primary.labelKey) + L"\u2026", false, false, true, false);
        }
        if (weather) add(2, i18n::tr("widgets.menu.refreshWeather"));
        if (kind == L"hydration" || kind == L"waterGoal") add(3, i18n::tr("widgets.menu.recordWater"));
        if (kind == L"habitTracker") {
            add(4, i18n::tr("widgets.menu.habitCheckIn"));
            add(5, i18n::tr("widgets.menu.habitUndo"));
        }
        if (kind == L"focus" || kind == L"pomodoro") {
            const char* focusKey = w.timer ? (w.timer.GetNamedBoolean(L"running", false) ? "widgets.menu.focusPause"
                                                                                         : "widgets.menu.focusResume")
                                           : "widgets.menu.focusStart";
            add(6, i18n::tr(focusKey));
            add(7, i18n::tr("widgets.menu.manageTimers"));
        }
        if (kind == L"todos" || kind == L"today" || kind == L"calendar" || kind == L"miniCalendar") {
            add(8, i18n::tr("widgets.menu.newTodo"));
            add(9, i18n::tr("widgets.menu.manageTodos"));
        }
        if (kind == L"whiteNoise") {
            add(10, i18n::tr(noiseOwner == w.id ? "widgets.menu.noiseStop" : "widgets.menu.noisePlay"));
        }
        if (kind == L"volumeSlider" || kind == L"quickDock") {
            add(11, i18n::tr("widgets.menu.volumeUp"));
            add(12, i18n::tr("widgets.menu.volumeDown"));
            add(13, i18n::tr("widgets.menu.volumeMute"));
            add(14, i18n::tr("widgets.menu.brightness"));
        }
        if (kind == L"shortcuts" || kind == L"quickDock") {
            add(15, i18n::tr("widgets.menu.systemSettings"));
            add(16, i18n::tr("widgets.menu.networkSettings"));
            add(17, i18n::tr("widgets.menu.bluetoothSettings"));
        }
        if (kind == L"music") {
            add(18, i18n::tr("widgets.menu.mediaPrev"));
            add(19, i18n::tr("widgets.menu.mediaToggle"));
            add(20, i18n::tr("widgets.menu.mediaNext"));
        }
        if (kind == L"clipboard") add(21, i18n::tr("widgets.menu.clipboardSettings"));
        if (kind == L"battery") add(22, i18n::tr("widgets.menu.powerSettings"));
        if (kind == L"wireless") add(17, i18n::tr("widgets.menu.bluetoothSettings"));
        if (kind == L"system" || kind == L"systemPro" || kind == L"cpuTemp" || kind == L"diskSpeed" ||
            kind == L"netSpeed") {
            add(23, i18n::tr("widgets.menu.taskManager"));
        }
        auto target = safeField(w.config, kind == L"launcher" ? L"target" : L"folder");
        if (kind == L"storage") target = safeField(w.config, L"drive", L"C:").substr(0, 1) + L":\\";
        if (!target.empty()) {
            add(24, widget_i18n::trFormat("widgets.menu.openTarget", {{L"target", target}}));
        }
        if (kind == L"dropzone") {
            const bool isMove = (w.shelfMode == L"move");
            add(60, i18n::tr(isMove ? "widgets.menu.switchCopyMode" : "widgets.menu.switchMoveMode"));
            if (!w.shelfItems.empty()) {
                add(61, i18n::tr("widgets.menu.clearShelf"));
                const size_t maxMenu = std::min<size_t>(w.shelfItems.size(), 5u);
                for (size_t i = 0; i < maxMenu; ++i) {
                    const auto& si = w.shelfItems[i];
                    add(static_cast<int>(120 + i),
                        widget_i18n::trFormat("widgets.menu.openTarget", {{L"target", si.displayName}}), false, false,
                        false, i == 0);
                    add(static_cast<int>(130 + i),
                        widget_i18n::trFormat("widgets.menu.revealTarget", {{L"target", si.displayName}}));
                }
            }
        }
        auto items = namedArr(w.config, L"items");
        if (kind == L"appFolder" && items) {
            for (unsigned i = 0; i < std::min(9u, items.Size()); ++i) {
                add(static_cast<int>(100 + i), Path(Text(items.GetStringAt(i))).filename().wstring());
            }
        }

        const bool hasPrimaryGroup = !list.empty();
        add(35, i18n::tr("widgets.menu.fullOpacity"), w.opacity >= 0.999f, false, false, hasPrimaryGroup);
        add(36, i18n::tr("widgets.menu.lockPosition"), w.locked);
        add(43, i18n::tr("widgets.menu.arrangeScreen"));
        add(1, i18n::tr("widgets.menu.moreSettings"));
        add(37, i18n::tr("widgets.menu.manageWidgets"));
        add(38, i18n::tr("widgets.menu.removeWidget"), false, true, false, true);
        return list;
    }

    void rebuildLayoutAndPosition(bool repositionToAnchor) {
        if (!widget || !hwnd) return;
        actions = buildActions(*widget);
        const RECT work = availableSpace(anchorScreen.x, anchorScreen.y);
        const float workH = static_cast<float>(std::max<long>(260L, work.bottom - work.top - 24L));
        const float maxHDip = std::min(widget_popover::kPopoverMaxHeightDip, std::max(260.f, workH / dpiScale));

        widget_popover::PopoverLayoutInput in{};
        in.supportsLarge = supportsLargeWidget(widget->kind);
        in.size = widget->size;
        in.theme = island::accessible::parseWidgetTheme(widget->material, true);
        in.scale = widget->scale;
        in.opacity = widget->opacity;
        in.locked = widget->locked;
        in.quickEditExpanded = quickEditExpanded;
        in.quickEditHasHintOrError =
            !quickEditError.empty() || !widget_popover::quickEditHintText(quickEditField).empty();
        in.maxHeightDip = maxHDip;
        in.scrollOffsetDip = scrollOffsetDip;
        in.actions = actions;

        layout = widget_popover::PopoverLayout::build(in);
        scrollOffsetDip = layout.scrollOffsetDip;

        const UINT nextW = static_cast<UINT>(std::max<long>(1L, std::lround(layout.widthDip * dpiScale)));
        const UINT nextH = static_cast<UINT>(std::max<long>(1L, std::lround(layout.heightDip * dpiScale)));
        const widget_popover::WorkAreaI workI{work.left, work.top, work.right, work.bottom};
        const widget_popover::PointI anchorPt = repositionToAnchor
                                                    ? widget_popover::PointI{anchorScreen.x, anchorScreen.y}
                                                    : widget_popover::PointI{winX, winY};
        const auto pos = widget_popover::clampPopoverToWorkArea(anchorPt, static_cast<long>(nextW),
                                                                static_cast<long>(nextH), workI, 8L);
        winX = static_cast<int>(pos.x);
        winY = static_cast<int>(pos.y);
        winPxW = nextW;
        winPxH = nextH;

        SetWindowPos(hwnd, HWND_TOPMOST, winX, winY, static_cast<int>(winPxW), static_cast<int>(winPxH),
                     visible ? SWP_NOACTIVATE : (SWP_SHOWWINDOW));
        syncUia();
        dirty = true;
    }

    void beginQuickEdit() {
        if (!widget) return;
        const auto spec = widget_popover::primaryFieldSpec(widget->kind, widget->waterGoal);
        if (spec.empty()) return;
        quickEditField = spec;
        quickEditExpanded = true;
        quickEditError.clear();
        if (spec.isNumeric()) {
            quickEditText = std::to_wstring(static_cast<int>(reading(widget->config, spec.key, spec.initial)));
        } else {
            quickEditText = safeField(widget->config, spec.key.c_str());
        }
        quickEditCaret = quickEditText.size();
        quickEditSelectAll = !quickEditText.empty();
        rebuildLayoutAndPosition(false);
        keyboardFocused = true;
        uia.state().enterFocusMode(L"quick_edit_input");
        uia.notifyFocusChanged();
        wakeWidgetLoop();
    }

    void cancelQuickEdit() {
        if (!quickEditExpanded) return;
        quickEditExpanded = false;
        quickEditError.clear();
        quickEditSelectAll = false;
        rebuildLayoutAndPosition(false);
        wakeWidgetLoop();
    }

    void submitQuickEdit() {
        if (!widget || !quickEditExpanded) return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        const widget_i18n::SimpleDateTime now{st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute};
        const auto res = widget_popover::validateQuickEditValue(widget->kind, quickEditField, quickEditText, now);
        if (!res.valid) {
            quickEditError = res.errorMessage;
            rebuildLayoutAndPosition(false);
            uia.announce(quickEditError, true, L"DotIsleWidgetQuickEditError");
            wakeWidgetLoop();
            return;
        }
        try {
            Object value;
            value.SetNamedValue(L"id", str(widget->id));
            Object patch;
            patch.SetNamedValue(quickEditField.key, res.isNumeric ? num(res.numericValue) : str(res.normalizedText));
            value.SetNamedValue(L"configPatch", patch);
            sendWidgetCommand(L"widgetUpdate", value);
            quickEditExpanded = false;
            quickEditError.clear();
            quickEditSelectAll = false;
            rebuildLayoutAndPosition(false);
            wakeWidgetLoop();
        } catch (...) {
            quickEditError = i18n::tr("widgets.edit.errSaveFailed");
            rebuildLayoutAndPosition(false);
            wakeWidgetLoop();
        }
    }

    void open(WidgetWindow& target, POINT cursor, const WidgetMotionSettings& motion) {
        ensureCreated();
        if (!hwnd) return;
        priorForeground = GetForegroundWindow();
        if (priorForeground == hwnd) priorForeground = nullptr;
        widget = &target;
        anchorScreen = cursor;
        scrollOffsetDip = 0.f;
        hovered = {};
        pressed = {};
        draggingScale = false;
        draggingOpacity = false;
        imeComposing = false;
        quickEditExpanded = false;
        quickEditError.clear();
        quickEditText.clear();
        quickEditCaret = 0;
        quickEditSelectAll = false;

        UINT dpi = GetDpiForWindow(target.hwnd ? target.hwnd : hwnd);
        dpiScale = (dpi > 0) ? (static_cast<float>(dpi) / 96.f) : 1.0f;

        openAnim.startOpen(monotonicSeconds(), motion.animation, motion.reduceMotion, motion.persistentReduce);
        visible = false;
        rebuildLayoutAndPosition(true);
        visible = true;
        keyboardFocused = true;
        uia.state().enterFocusMode();
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
        uia.notifyFocusChanged();
        render();
        wakeWidgetLoop();
    }

    void close(bool restoreFocus) {
        if (!visible && !widget) return;
        draggingScale = false;
        draggingOpacity = false;
        imeComposing = false;
        quickEditExpanded = false;
        quickEditError.clear();
        hovered = {};
        pressed = {};
        if (GetCapture() == hwnd) ReleaseCapture();
        uia.state().exitFocusMode();
        uia.disconnect();
        if (hwnd) ShowWindow(hwnd, SW_HIDE);
        visible = false;
        dirty = false;
        widget = nullptr;
        HWND prev = std::exchange(priorForeground, nullptr);
        if (restoreFocus && prev && IsWindow(prev) && prev != hwnd) {
            SetForegroundWindow(prev);
        }
    }

    void destroy() noexcept {
        if (hwnd) {
            uia.disconnect();
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        visible = false;
        dirty = false;
        widget = nullptr;
        priorForeground = nullptr;
    }

    void syncUia() {
        if (!hwnd || !widget) return;
        uia.attach(hwnd);
        a11y::A11yTreeSnapshot snap{};
        snap.surface = a11y::SurfaceKind::DesktopWidget;
        snap.rootName = widget_i18n::widgetPopoverAccessibleName(widgetAccessibleName(*widget));
        snap.rootRole = a11y::A11yRole::Pane;
        snap.interactive = true;
        snap.dpiScale = dpiScale;
        snap.screenOriginX = winX;
        snap.screenOriginY = winY;
        snap.rootBounds = a11y::DipRect{0.f, 0.f, layout.widthDip, layout.heightDip};

        auto addBtn = [&](std::wstring id, std::wstring name, const widget_popover::RectF& rc, float cr,
                          bool enabled = true, bool toggle = false, bool checked = false) {
            a11y::A11yNode node{};
            node.id = std::move(id);
            node.name = std::move(name);
            node.role = toggle ? a11y::A11yRole::ToggleButton : a11y::A11yRole::Button;
            node.patterns = toggle ? (a11y::kPatternToggle | a11y::kPatternInvoke) : a11y::kPatternInvoke;
            node.toggleState = checked ? a11y::ToggleValue::On : a11y::ToggleValue::Off;
            node.bounds = toDipRect(rc);
            node.cornerRadius = cr;
            node.enabled = enabled;
            node.focusable = enabled;
            snap.nodes.push_back(std::move(node));
        };

        addBtn(L"popover_close", i18n::tr("widgets.popover.close"), layout.closeBtnRect, 11.f);

        if (layout.quickEditExpanded) {
            a11y::A11yNode input{};
            input.id = L"quick_edit_input";
            input.name = i18n::tr(quickEditField.labelKey);
            input.value = quickEditText;
            input.helpText =
                quickEditError.empty() ? widget_popover::quickEditHintText(quickEditField) : quickEditError;
            input.role = a11y::A11yRole::Document;
            input.patterns = a11y::kPatternValue;
            input.valueReadOnly = false;
            input.bounds = toDipRect(layout.quickEditInputRect);
            input.cornerRadius = 8.f;
            input.enabled = true;
            input.focusable = true;
            snap.nodes.push_back(std::move(input));

            addBtn(L"quick_edit_cancel", i18n::tr("widgets.popover.cancel"), layout.quickEditCancelRect, 7.f);
            addBtn(L"quick_edit_save", i18n::tr("widgets.popover.save"), layout.quickEditSaveRect, 7.f);
        }

        for (const auto& p : layout.sizePills) {
            addBtn(p.id, p.label, p.rect, 8.f, p.enabled, true, p.selected);
        }
        for (const auto& p : layout.themePills) {
            addBtn(p.id, p.label, p.rect, 8.f, p.enabled, true, p.selected);
        }

        {
            a11y::A11yNode s{};
            s.id = L"slider_scale";
            s.name = i18n::tr("widgets.popover.scale");
            s.role = a11y::A11yRole::Slider;
            s.patterns = a11y::kPatternRangeValue;
            s.bounds = toDipRect(layout.scaleTrackRect);
            s.cornerRadius = 9.f;
            s.rangeMin = widget_popover::kScaleMinPct;
            s.rangeMax = widget_popover::kScaleMaxPct;
            s.rangeStep = 5.0;
            s.rangeValue = std::round(widget->scale * 100.0);
            s.enabled = true;
            s.focusable = true;
            snap.nodes.push_back(std::move(s));
        }
        {
            a11y::A11yNode o{};
            o.id = L"slider_opacity";
            o.name = i18n::tr("widgets.popover.opacity");
            o.role = a11y::A11yRole::Slider;
            o.patterns = a11y::kPatternRangeValue;
            o.bounds = toDipRect(layout.opacityTrackRect);
            o.cornerRadius = 9.f;
            o.rangeMin = widget_popover::kOpacityMinPct;
            o.rangeMax = widget_popover::kOpacityMaxPct;
            o.rangeStep = 5.0;
            o.rangeValue = std::round(widget->opacity * 100.0);
            o.enabled = true;
            o.focusable = true;
            snap.nodes.push_back(std::move(o));
        }

        const std::array<const char*, 8> moveKeys{"widgets.menu.nudgeUp",        "widgets.menu.nudgeDown",
                                                  "widgets.menu.nudgeLeft",      "widgets.menu.nudgeRight",
                                                  "widgets.menu.snapTopLeft",    "widgets.menu.snapTopRight",
                                                  "widgets.menu.snapBottomLeft", "widgets.menu.snapBottomRight"};
        for (size_t i = 0; i < layout.moveButtons.size() && i < moveKeys.size(); ++i) {
            const auto& b = layout.moveButtons[i];
            addBtn(b.id, i18n::tr(moveKeys[i]), b.rect, 7.f, b.enabled);
        }

        for (const auto& row : layout.actionRows) {
            if (!row.visible || row.itemIndex < 0 || static_cast<size_t>(row.itemIndex) >= actions.size()) continue;
            const auto& item = actions[static_cast<size_t>(row.itemIndex)];
            addBtn(item.id, item.label, row.rect, 8.f, true, item.checked, item.checked);
        }

        uia.syncSnapshot(std::move(snap));
        uia.setCallbacks({.onInvoke = [this](const std::wstring& id) { return activateNodeById(id); },
                          .onToggle = [this](const std::wstring& id) { return activateNodeById(id); },
                          .onSetRangeValue =
                              [this](const std::wstring& id, double val) {
                                  if (!widget) return false;
                                  if (id == L"slider_scale") {
                                      applyWidgetScale(*widget, static_cast<float>(val / 100.0));
                                      rebuildLayoutAndPosition(false);
                                      wakeWidgetLoop();
                                      return true;
                                  }
                                  if (id == L"slider_opacity") {
                                      applyWidgetOpacity(*widget, static_cast<float>(val / 100.0));
                                      rebuildLayoutAndPosition(false);
                                      wakeWidgetLoop();
                                      return true;
                                  }
                                  return false;
                              },
                          .onSetFocus =
                              [this](const std::wstring& id) {
                                  keyboardFocused = true;
                                  uia.state().setFocusById(id);
                                  uia.notifyFocusChanged();
                                  dirty = true;
                                  wakeWidgetLoop();
                                  return true;
                              }});
    }

    bool activateNodeById(const std::wstring& id) {
        if (!widget) return false;
        if (id == L"popover_close") {
            close(true);
            return true;
        }
        if (id == L"quick_edit_save") {
            submitQuickEdit();
            return true;
        }
        if (id == L"quick_edit_cancel") {
            cancelQuickEdit();
            return true;
        }
        if (id == L"quick_edit_input") {
            keyboardFocused = true;
            uia.state().setFocusById(id);
            dirty = true;
            wakeWidgetLoop();
            return true;
        }
        for (const auto& p : layout.sizePills) {
            if (p.id == id) {
                executeWidgetCommand(*widget, p.commandId);
                rebuildLayoutAndPosition(false);
                wakeWidgetLoop();
                return true;
            }
        }
        for (const auto& p : layout.themePills) {
            if (p.id == id) {
                executeWidgetCommand(*widget, p.commandId);
                rebuildLayoutAndPosition(false);
                wakeWidgetLoop();
                return true;
            }
        }
        for (const auto& b : layout.moveButtons) {
            if (b.id == id && b.enabled) {
                executeWidgetCommand(*widget, b.commandId);
                dirty = true;
                wakeWidgetLoop();
                return true;
            }
        }
        for (const auto& item : actions) {
            if (item.id == id) {
                if (item.isQuickEditTrigger) {
                    beginQuickEdit();
                    return true;
                }
                const bool shouldClose = executeWidgetCommand(*widget, item.commandId);
                if (shouldClose) {
                    close(false);
                } else {
                    rebuildLayoutAndPosition(false);
                    wakeWidgetLoop();
                }
                return true;
            }
        }
        return false;
    }

    void updateSliderFromDipX(bool isScale, float dipX) {
        if (!widget) return;
        const auto& track = isScale ? layout.scaleTrackRect : layout.opacityTrackRect;
        const float frac = std::clamp((dipX - track.left) / std::max(1.f, track.width()), 0.f, 1.f);
        if (isScale) {
            applyWidgetScale(*widget, widget_popover::fractionToScale(frac));
        } else {
            applyWidgetOpacity(*widget, widget_popover::fractionToOpacity(frac));
        }
        syncUia();
        dirty = true;
        wakeWidgetLoop();
    }

    void render() {
        if (!hwnd || !widget || !wic || !d2d || !fonts || winPxW == 0 || winPxH == 0) return;
        ComPtr<IWICBitmap> bmp;
        if (FAILED(wic->CreateBitmap(winPxW, winPxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp))) {
            return;
        }
        const D2D1_RENDER_TARGET_PROPERTIES props =
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                         96.f * dpiScale, 96.f * dpiScale);
        ComPtr<ID2D1RenderTarget> rt;
        if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) return;
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush))) return;

        const double nowSec = monotonicSeconds();
        const float animAlpha = std::clamp(openAnim.alpha(nowSec), 0.0f, 1.0f);
        const float animScale = openAnim.scale(nowSec);
        const auto theme = island::accessible::parseWidgetTheme(widget->material, true);
        const auto tk = island::accessible::widgetTokens(theme, 1.0f, currentWidgetHighContrast());

        const float w = layout.widthDip;
        const float h = layout.heightDip;
        const D2D1_RECT_F shellRc = D2D1::RectF(1.f, 1.f, w - 1.f, h - 1.f);
        const float outerRadius = tk.coui ? 20.f : 16.f;
        auto shell = makeSquircle(d2d, shellRc, outerRadius);

        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        if (std::abs(animScale - 1.f) > 1e-4f) {
            rt->SetTransform(D2D1::Matrix3x2F::Scale(animScale, animScale, D2D1::Point2F(w * 0.5f, 0.f)));
        }

        // Card background & border
        if (shell) {
            brush->SetColor(D2D1::ColorF(tk.cardBg, animAlpha));
            rt->FillGeometry(shell.Get(), brush.Get());
            brush->SetColor(D2D1::ColorF(tk.border, std::max(tk.borderAlpha, 0.22f) * animAlpha));
            rt->DrawGeometry(shell.Get(), brush.Get(), tk.highContrast ? 2.0f : 1.0f);
        } else {
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(shellRc, outerRadius, outerRadius);
            brush->SetColor(D2D1::ColorF(tk.cardBg, animAlpha));
            rt->FillRoundedRectangle(rr, brush.Get());
            brush->SetColor(D2D1::ColorF(tk.border, std::max(tk.borderAlpha, 0.22f) * animAlpha));
            rt->DrawRoundedRectangle(rr, brush.Get(), tk.highContrast ? 2.0f : 1.0f);
        }

        auto fmtTitle = fonts->make(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto fmtSection = fonts->make(10.5f, DWRITE_FONT_WEIGHT_MEDIUM);
        auto fmtSectionRight =
            fonts->make(10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
        auto fmtPill = fonts->make(11.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto fmtRow = fonts->make(12.f, DWRITE_FONT_WEIGHT_NORMAL);
        auto fmtRowBold = fonts->make(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        auto fmtSmall = fonts->make(10.5f, DWRITE_FONT_WEIGHT_NORMAL);
        auto fmtGlyph = fonts->make(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);

        const uint32_t hoverRgb = tk.light ? 0x000000u : 0xffffffu;
        const float hoverAlpha = tk.light ? 0.08f : 0.11f;
        const float pressAlpha = tk.light ? 0.14f : 0.18f;

        // Header title & close button
        drawText(rt.Get(), brush.Get(), fmtTitle.Get(), widgetAccessibleName(*widget), toD2dRect(layout.headerRect),
                 tk.textPrimary, animAlpha);
        {
            const bool isHov = hovered.kind == widget_popover::PopoverHitKind::CloseButton;
            const bool isPrs = pressed.kind == widget_popover::PopoverHitKind::CloseButton;
            const D2D1_RECT_F cb = toD2dRect(layout.closeBtnRect);
            if (isHov || isPrs) {
                brush->SetColor(D2D1::ColorF(hoverRgb, (isPrs ? pressAlpha : hoverAlpha) * animAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(cb, 11.f, 11.f), brush.Get());
            }
            drawText(rt.Get(), brush.Get(), fmtGlyph.Get(), L"\u00D7", cb, tk.textSecondary, animAlpha);
        }

        // Inline Quick-Edit section
        if (layout.quickEditExpanded) {
            const D2D1_RECT_F qbox = toD2dRect(layout.quickEditBoxRect);
            brush->SetColor(D2D1::ColorF(tk.surfaceContainer, (tk.highContrast ? 1.0f : 0.85f) * animAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(qbox, 12.f, 12.f), brush.Get());
            brush->SetColor(D2D1::ColorF(tk.border, std::max(tk.borderAlpha, 0.25f) * animAlpha));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(qbox, 12.f, 12.f), brush.Get(), 1.f);

            drawText(rt.Get(), brush.Get(), fmtSection.Get(), i18n::tr(quickEditField.labelKey),
                     toD2dRect(layout.quickEditLabelRect), tk.textPrimary, animAlpha);

            // Input box
            const D2D1_RECT_F irc = toD2dRect(layout.quickEditInputRect);
            const bool inputFocused = keyboardFocused && uia.state().focusedId() == L"quick_edit_input";
            brush->SetColor(D2D1::ColorF(tk.cardBg, animAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(irc, 8.f, 8.f), brush.Get());
            const uint32_t borderCol = !quickEditError.empty() ? tk.red : (inputFocused ? tk.accent : tk.border);
            const float borderA = (!quickEditError.empty() || inputFocused) ? 0.95f : std::max(tk.borderAlpha, 0.35f);
            brush->SetColor(D2D1::ColorF(borderCol, borderA * animAlpha));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(irc, 8.f, 8.f), brush.Get(), inputFocused ? 1.5f : 1.f);

            const D2D1_RECT_F textRc = D2D1::RectF(irc.left + 8.f, irc.top + 2.f, irc.right - 8.f, irc.bottom - 2.f);
            if (quickEditSelectAll && !quickEditText.empty()) {
                brush->SetColor(D2D1::ColorF(tk.accent, 0.24f * animAlpha));
                rt->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(irc.left + 5.f, irc.top + 4.f, irc.right - 5.f, irc.bottom - 4.f),
                                      4.f, 4.f),
                    brush.Get());
            }
            if (!quickEditText.empty()) {
                drawText(rt.Get(), brush.Get(), fmtRow.Get(), quickEditText, textRc, tk.textPrimary, animAlpha);
            } else {
                const auto placeholder = widget_popover::quickEditHintText(quickEditField);
                if (!placeholder.empty()) {
                    drawText(rt.Get(), brush.Get(), fmtRow.Get(), placeholder, textRc, tk.textTertiary, animAlpha);
                }
            }
            if (inputFocused && !quickEditSelectAll && fonts->dw && fmtRow) {
                float caretX = textRc.left;
                const size_t clampedCaret = std::min(quickEditCaret, quickEditText.size());
                if (clampedCaret > 0) {
                    ComPtr<IDWriteTextLayout> tl;
                    if (SUCCEEDED(fonts->dw->CreateTextLayout(quickEditText.c_str(), static_cast<UINT32>(clampedCaret),
                                                              fmtRow.Get(), std::max(1.f, textRc.right - textRc.left),
                                                              std::max(1.f, textRc.bottom - textRc.top), &tl))) {
                        DWRITE_TEXT_METRICS tm{};
                        if (SUCCEEDED(tl->GetMetrics(&tm))) {
                            caretX = std::min(textRc.right - 2.f, textRc.left + tm.widthIncludingTrailingWhitespace);
                        }
                    }
                }
                brush->SetColor(D2D1::ColorF(tk.accent, animAlpha));
                rt->DrawLine(D2D1::Point2F(caretX, irc.top + 6.f), D2D1::Point2F(caretX, irc.bottom - 6.f), brush.Get(),
                             1.5f);
            }

            if (!layout.quickEditHintRect.empty()) {
                const bool isErr = !quickEditError.empty();
                const std::wstring msg = isErr ? quickEditError : widget_popover::quickEditHintText(quickEditField);
                drawText(rt.Get(), brush.Get(), fmtSmall.Get(), msg, toD2dRect(layout.quickEditHintRect),
                         isErr ? tk.red : tk.textSecondary, animAlpha);
            }

            // Cancel & Save buttons
            {
                const D2D1_RECT_F crc = toD2dRect(layout.quickEditCancelRect);
                const bool hov = hovered.kind == widget_popover::PopoverHitKind::QuickEditCancel;
                brush->SetColor(
                    D2D1::ColorF(tk.pillBg, std::min(1.f, tk.pillBgAlpha + (hov ? 0.14f : 0.f)) * animAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(crc, 7.f, 7.f), brush.Get());
                drawText(rt.Get(), brush.Get(), fmtPill.Get(), i18n::tr("widgets.popover.cancel"), crc, tk.textPrimary,
                         animAlpha);
            }
            {
                const D2D1_RECT_F src = toD2dRect(layout.quickEditSaveRect);
                const bool hov = hovered.kind == widget_popover::PopoverHitKind::QuickEditSave;
                brush->SetColor(D2D1::ColorF(tk.accentSolid, (hov ? 0.90f : 1.0f) * animAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(src, 7.f, 7.f), brush.Get());
                drawText(rt.Get(), brush.Get(), fmtPill.Get(), i18n::tr("widgets.popover.save"), src, tk.onAccent,
                         animAlpha);
            }
        }

        // Helper for segmented pills
        auto drawSegmentedRow = [&](const widget_popover::RectF& labelRc, const char* labelKey,
                                    const std::vector<widget_popover::ControlBox>& pills,
                                    widget_popover::PopoverHitKind hitKind) {
            drawText(rt.Get(), brush.Get(), fmtSection.Get(), i18n::tr(labelKey), toD2dRect(labelRc), tk.textSecondary,
                     animAlpha);
            for (size_t i = 0; i < pills.size(); ++i) {
                const auto& p = pills[i];
                const D2D1_RECT_F rc = toD2dRect(p.rect);
                const bool isHov = (hovered.kind == hitKind && hovered.index == static_cast<int>(i));
                const bool isPrs = (pressed.kind == hitKind && pressed.index == static_cast<int>(i));
                if (p.selected) {
                    brush->SetColor(D2D1::ColorF(tk.coui ? tk.primaryContainer : tk.accentSolid, animAlpha));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.f, 8.f), brush.Get());
                    drawText(rt.Get(), brush.Get(), fmtPill.Get(), p.label, rc,
                             tk.coui ? tk.onPrimaryContainer : tk.onAccent, animAlpha);
                } else {
                    const float bgA = std::min(1.f, tk.pillBgAlpha + (isPrs   ? pressAlpha
                                                                      : isHov ? hoverAlpha
                                                                              : 0.f)) *
                                      animAlpha;
                    brush->SetColor(D2D1::ColorF(tk.pillBg, bgA));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.f, 8.f), brush.Get());
                    drawText(rt.Get(), brush.Get(), fmtPill.Get(), p.label, rc, tk.textPrimary, animAlpha);
                }
            }
        };

        drawSegmentedRow(layout.sizeLabelRect, "widgets.popover.size", layout.sizePills,
                         widget_popover::PopoverHitKind::SizePill);
        drawSegmentedRow(layout.themeLabelRect, "widgets.popover.theme", layout.themePills,
                         widget_popover::PopoverHitKind::ThemePill);

        // Live sliders
        auto drawSlider = [&](const widget_popover::RectF& labelRc, const widget_popover::RectF& valRc,
                              const widget_popover::RectF& trackRc, const char* labelKey, int pct, float frac,
                              bool activeDrag) {
            drawText(rt.Get(), brush.Get(), fmtSection.Get(), i18n::tr(labelKey), toD2dRect(labelRc), tk.textSecondary,
                     animAlpha);
            drawText(rt.Get(), brush.Get(), fmtSectionRight.Get(), std::to_wstring(pct) + L"%", toD2dRect(valRc),
                     tk.textPrimary, animAlpha);
            const float cy = (trackRc.top + trackRc.bottom) * 0.5f;
            const float th = tk.coui ? 8.f : 5.f;
            const D2D1_RECT_F tr = D2D1::RectF(trackRc.left, cy - th * 0.5f, trackRc.right, cy + th * 0.5f);
            brush->SetColor(D2D1::ColorF(tk.sliderTrack, (tk.coui ? 1.f : tk.trackBgAlpha) * animAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(tr, th * 0.5f, th * 0.5f), brush.Get());

            const float f = std::clamp(frac, 0.f, 1.f);
            const float fillW = std::max(th, trackRc.width() * f);
            const D2D1_RECT_F fr = D2D1::RectF(trackRc.left, cy - th * 0.5f, trackRc.left + fillW, cy + th * 0.5f);
            brush->SetColor(D2D1::ColorF(tk.sliderFill, animAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(fr, th * 0.5f, th * 0.5f), brush.Get());

            const float thumbR = activeDrag ? 7.5f : 6.5f;
            const float thumbX =
                std::clamp(trackRc.left + trackRc.width() * f, trackRc.left + thumbR, trackRc.right - thumbR);
            brush->SetColor(D2D1::ColorF(tk.light ? 0xffffffu : 0xf5f5f7u, animAlpha));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, cy), thumbR, thumbR), brush.Get());
            brush->SetColor(D2D1::ColorF(tk.sliderFill, animAlpha));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(thumbX, cy), thumbR, thumbR), brush.Get(), 1.5f);
        };

        drawSlider(layout.scaleLabelRect, layout.scaleValueRect, layout.scaleTrackRect, "widgets.popover.scale",
                   static_cast<int>(std::lround(widget->scale * 100.f)), widget_popover::scaleToFraction(widget->scale),
                   draggingScale);
        drawSlider(layout.opacityLabelRect, layout.opacityValueRect, layout.opacityTrackRect, "widgets.popover.opacity",
                   static_cast<int>(std::lround(widget->opacity * 100.f)),
                   widget_popover::opacityToFraction(widget->opacity), draggingOpacity);

        // Compact Move & Snap bar
        drawText(rt.Get(), brush.Get(), fmtSection.Get(),
                 i18n::tr(widget->locked ? "widgets.popover.moveLocked" : "widgets.popover.move"),
                 toD2dRect(layout.moveLabelRect), tk.textSecondary, animAlpha);
        for (size_t i = 0; i < layout.moveButtons.size(); ++i) {
            const auto& b = layout.moveButtons[i];
            const D2D1_RECT_F rc = toD2dRect(b.rect);
            const bool isHov = b.enabled && hovered.kind == widget_popover::PopoverHitKind::MoveButton &&
                               hovered.index == static_cast<int>(i);
            const bool isPrs = b.enabled && pressed.kind == widget_popover::PopoverHitKind::MoveButton &&
                               pressed.index == static_cast<int>(i);
            const float bgA = (b.enabled ? std::min(1.f, tk.pillBgAlpha + (isPrs   ? pressAlpha
                                                                           : isHov ? hoverAlpha
                                                                                   : 0.f))
                                         : tk.pillBgAlpha * 0.45f) *
                              animAlpha;
            brush->SetColor(D2D1::ColorF(tk.pillBg, bgA));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 7.f, 7.f), brush.Get());
            drawText(rt.Get(), brush.Get(), fmtGlyph.Get(), b.label, rc, b.enabled ? tk.textPrimary : tk.textTertiary,
                     (b.enabled ? 1.f : 0.45f) * animAlpha);
        }

        // Divider before actions
        brush->SetColor(D2D1::ColorF(tk.divider, tk.dividerAlpha * animAlpha));
        rt->DrawLine(D2D1::Point2F(widget_popover::kPopoverPadDip, layout.dividerBeforeActionsY),
                     D2D1::Point2F(w - widget_popover::kPopoverPadDip, layout.dividerBeforeActionsY), brush.Get(), 1.f);

        // Scrollable action rows (clipped to actionsViewportRect)
        const D2D1_RECT_F vp = toD2dRect(layout.actionsViewportRect);
        rt->PushAxisAlignedClip(vp, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        for (const auto& row : layout.actionRows) {
            if (row.separatorBefore && row.separatorY >= vp.top && row.separatorY <= vp.bottom) {
                brush->SetColor(D2D1::ColorF(tk.divider, tk.dividerAlpha * animAlpha));
                rt->DrawLine(D2D1::Point2F(vp.left + 4.f, row.separatorY),
                             D2D1::Point2F(vp.right - 4.f, row.separatorY), brush.Get(), 1.f);
            }
            if (!row.visible || row.itemIndex < 0 || static_cast<size_t>(row.itemIndex) >= actions.size()) continue;
            const auto& item = actions[static_cast<size_t>(row.itemIndex)];
            const D2D1_RECT_F rc = toD2dRect(row.rect);
            const bool isHov =
                hovered.kind == widget_popover::PopoverHitKind::ActionRow && hovered.index == row.itemIndex;
            const bool isPrs =
                pressed.kind == widget_popover::PopoverHitKind::ActionRow && pressed.index == row.itemIndex;
            if (isHov || isPrs) {
                const uint32_t hlRgb = item.destructive ? tk.red : hoverRgb;
                const float hlA = item.destructive ? (isPrs ? 0.22f : 0.14f) : (isPrs ? pressAlpha : hoverAlpha);
                brush->SetColor(D2D1::ColorF(hlRgb, hlA * animAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.f, 8.f), brush.Get());
            }
            const D2D1_RECT_F labelRc = D2D1::RectF(rc.left + 10.f, rc.top, rc.right - 26.f, rc.bottom);
            const uint32_t fgRgb = item.destructive ? tk.red : (item.isQuickEditTrigger ? tk.accent : tk.textPrimary);
            drawText(rt.Get(), brush.Get(), (item.isQuickEditTrigger ? fmtRowBold.Get() : fmtRow.Get()), item.label,
                     labelRc, fgRgb, animAlpha);
            if (item.checked) {
                drawText(rt.Get(), brush.Get(), fmtGlyph.Get(), L"\u2713",
                         D2D1::RectF(rc.right - 24.f, rc.top, rc.right - 6.f, rc.bottom), tk.accent, animAlpha);
            } else if (item.isQuickEditTrigger) {
                drawText(rt.Get(), brush.Get(), fmtGlyph.Get(), quickEditExpanded ? L"\u25B4" : L"\u25BE",
                         D2D1::RectF(rc.right - 24.f, rc.top, rc.right - 6.f, rc.bottom), tk.accent, animAlpha);
            }
        }
        rt->PopAxisAlignedClip();

        // Subtle scrollbar thumb when scrollable
        if (layout.maxScrollDip > 0.5f && layout.actionsContentHeightDip > 1.f) {
            const float vpH = layout.actionsViewportRect.height();
            const float thumbH = std::max(20.f, vpH * (vpH / layout.actionsContentHeightDip));
            const float thumbY =
                vp.top + (vpH - thumbH) * std::clamp(layout.scrollOffsetDip / layout.maxScrollDip, 0.f, 1.f);
            const D2D1_RECT_F sb = D2D1::RectF(vp.right - 4.f, thumbY, vp.right - 1.f, thumbY + thumbH);
            brush->SetColor(D2D1::ColorF(tk.textTertiary, 0.45f * animAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 1.5f, 1.5f), brush.Get());
        }

        // WCAG 2.2 keyboard focus ring
        if (keyboardFocused) {
            if (auto focusedOpt = uia.state().focusedNode(); focusedOpt && !focusedOpt->bounds.empty()) {
                island::a11y::drawFocusRing(rt.Get(), brush.Get(), focusedOpt->bounds, focusedOpt->cornerRadius,
                                            island::a11y::cachedSystemFocusRingStyle());
            }
        }

        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        if (FAILED(rt->EndDraw())) return;

        pixels.resize(static_cast<size_t>(winPxW) * winPxH * 4);
        if (SUCCEEDED(bmp->CopyPixels(nullptr, winPxW * 4, static_cast<UINT>(pixels.size()), pixels.data()))) {
            presentLayered(hwnd, winX, winY, winPxW, winPxH, pixels);
        }
        dirty = false;
    }

    void handleQuickEditKeyDown(WPARAM wp) {
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const size_t maxLen = quickEditField.isNumeric() ? 5u : 2048u;
        auto deleteSelection = [&]() -> bool {
            if (!quickEditSelectAll) return false;
            quickEditText.clear();
            quickEditCaret = 0;
            quickEditSelectAll = false;
            return true;
        };
        if (ctrl && (wp == 'A' || wp == 'a')) {
            quickEditSelectAll = !quickEditText.empty();
            quickEditCaret = quickEditText.size();
            dirty = true;
            wakeWidgetLoop();
            return;
        }
        if (ctrl && (wp == 'C' || wp == 'c' || wp == 'X' || wp == 'x')) {
            if (!quickEditText.empty() && OpenClipboard(hwnd)) {
                EmptyClipboard();
                const size_t bytes = (quickEditText.size() + 1) * sizeof(wchar_t);
                if (HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                    if (void* p = GlobalLock(hMem)) {
                        std::memcpy(p, quickEditText.c_str(), bytes);
                        GlobalUnlock(hMem);
                        SetClipboardData(CF_UNICODETEXT, hMem);
                    } else {
                        GlobalFree(hMem);
                    }
                }
                CloseClipboard();
                if (wp == 'X' || wp == 'x') {
                    quickEditText.clear();
                    quickEditCaret = 0;
                    quickEditSelectAll = false;
                    quickEditError.clear();
                    dirty = true;
                    wakeWidgetLoop();
                }
            }
            return;
        }
        if (ctrl && (wp == 'V' || wp == 'v')) {
            if (OpenClipboard(hwnd)) {
                if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
                    if (const auto* raw = static_cast<const wchar_t*>(GlobalLock(hData))) {
                        std::wstring paste(raw);
                        GlobalUnlock(hData);
                        std::erase_if(paste, [](wchar_t ch) { return ch == L'\r' || ch == L'\n'; });
                        deleteSelection();
                        const size_t room = (quickEditText.size() < maxLen) ? (maxLen - quickEditText.size()) : 0u;
                        if (paste.size() > room) paste.resize(room);
                        quickEditText.insert(std::min(quickEditCaret, quickEditText.size()), paste);
                        quickEditCaret = std::min(quickEditCaret + paste.size(), quickEditText.size());
                        quickEditError.clear();
                        dirty = true;
                        wakeWidgetLoop();
                    }
                }
                CloseClipboard();
            }
            return;
        }
        if (wp == VK_BACK) {
            if (!deleteSelection() && quickEditCaret > 0 && quickEditCaret <= quickEditText.size()) {
                quickEditText.erase(quickEditCaret - 1, 1);
                --quickEditCaret;
            }
            quickEditError.clear();
            dirty = true;
            wakeWidgetLoop();
        } else if (wp == VK_DELETE) {
            if (!deleteSelection() && quickEditCaret < quickEditText.size()) {
                quickEditText.erase(quickEditCaret, 1);
            }
            quickEditError.clear();
            dirty = true;
            wakeWidgetLoop();
        } else if (wp == VK_LEFT) {
            quickEditSelectAll = false;
            if (quickEditCaret > 0) --quickEditCaret;
            dirty = true;
            wakeWidgetLoop();
        } else if (wp == VK_RIGHT) {
            quickEditSelectAll = false;
            if (quickEditCaret < quickEditText.size()) ++quickEditCaret;
            dirty = true;
            wakeWidgetLoop();
        } else if (wp == VK_HOME) {
            quickEditSelectAll = false;
            quickEditCaret = 0;
            dirty = true;
            wakeWidgetLoop();
        } else if (wp == VK_END) {
            quickEditSelectAll = false;
            quickEditCaret = quickEditText.size();
            dirty = true;
            wakeWidgetLoop();
        }
    }

    void handleQuickEditChar(wchar_t ch) {
        if (ch == L'\r') {
            submitQuickEdit();
            return;
        }
        if (ch == 0x1B) {
            cancelQuickEdit();
            return;
        }
        if (ch < 0x20 || ch == 0x7F) return;
        const size_t maxLen = quickEditField.isNumeric() ? 5u : 2048u;
        if (quickEditSelectAll) {
            quickEditText.clear();
            quickEditCaret = 0;
            quickEditSelectAll = false;
        }
        if (quickEditText.size() >= maxLen) return;
        quickEditText.insert(std::min(quickEditCaret, quickEditText.size()), 1, ch);
        ++quickEditCaret;
        quickEditError.clear();
        dirty = true;
        wakeWidgetLoop();
    }
};

thread_local WidgetPopoverWindow* g_popover = nullptr;
thread_local WidgetMotionSettings g_popoverMotion{};

LRESULT CALLBACK popoverWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<WidgetPopoverWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_GETOBJECT: {
        LRESULT uiaRes = 0;
        if (self->uia.handleGetObject(hwnd, wp, lp, uiaRes)) return uiaRes;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && self->visible && !self->imeComposing) {
            self->close(false);
        }
        return 0;
    case WM_IME_STARTCOMPOSITION: {
        self->imeComposing = true;
        if (self->quickEditExpanded) {
            if (HIMC imc = ImmGetContext(hwnd)) {
                COMPOSITIONFORM cf{};
                cf.dwStyle = CFS_POINT;
                cf.ptCurrentPos.x =
                    static_cast<LONG>(std::lround((self->layout.quickEditInputRect.left + 8.f) * self->dpiScale));
                cf.ptCurrentPos.y =
                    static_cast<LONG>(std::lround((self->layout.quickEditInputRect.bottom + 2.f) * self->dpiScale));
                ImmSetCompositionWindow(imc, &cf);
                ImmReleaseContext(hwnd, imc);
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_IME_ENDCOMPOSITION:
        self->imeComposing = false;
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_DPICHANGED: {
        const UINT newDpi = HIWORD(wp);
        if (newDpi > 0) {
            self->dpiScale = static_cast<float>(newDpi) / 96.f;
            self->rebuildLayoutAndPosition(false);
            wakeWidgetLoop();
        }
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            LPCWSTR idc = IDC_ARROW;
            if (self->hovered.kind == widget_popover::PopoverHitKind::QuickEditInput) {
                idc = IDC_IBEAM;
            } else if (self->hovered.kind != widget_popover::PopoverHitKind::None || self->draggingScale ||
                       self->draggingOpacity) {
                idc = IDC_HAND;
            }
            SetCursor(LoadCursorW(nullptr, idc));
            return TRUE;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSEMOVE: {
        if (!self->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            if (TrackMouseEvent(&tme)) self->trackingMouse = true;
        }
        const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
        const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
        if (self->draggingScale) {
            self->updateSliderFromDipX(true, dipX);
            return 0;
        }
        if (self->draggingOpacity) {
            self->updateSliderFromDipX(false, dipX);
            return 0;
        }
        const auto hit = self->layout.hitTest(dipX, dipY);
        if (hit.kind != self->hovered.kind || hit.index != self->hovered.index) {
            self->hovered = hit;
            self->dirty = true;
            wakeWidgetLoop();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->trackingMouse = false;
        if (self->hovered.kind != widget_popover::PopoverHitKind::None) {
            self->hovered = {};
            self->dirty = true;
            wakeWidgetLoop();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
        const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
        const auto hit = self->layout.hitTest(dipX, dipY);
        self->pressed = hit;
        if (hit.kind == widget_popover::PopoverHitKind::ScaleSlider) {
            self->draggingScale = true;
            SetCapture(hwnd);
            self->updateSliderFromDipX(true, dipX);
            return 0;
        }
        if (hit.kind == widget_popover::PopoverHitKind::OpacitySlider) {
            self->draggingOpacity = true;
            SetCapture(hwnd);
            self->updateSliderFromDipX(false, dipX);
            return 0;
        }
        if (hit.kind == widget_popover::PopoverHitKind::QuickEditInput) {
            self->keyboardFocused = true;
            self->quickEditSelectAll = false;
            self->quickEditCaret = self->quickEditText.size();
            self->uia.state().setFocusById(L"quick_edit_input");
            self->uia.notifyFocusChanged();
        }
        self->dirty = true;
        wakeWidgetLoop();
        return 0;
    }
    case WM_LBUTTONUP: {
        const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
        const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
        if (self->draggingScale || self->draggingOpacity) {
            self->draggingScale = false;
            self->draggingOpacity = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            self->pressed = {};
            self->dirty = true;
            wakeWidgetLoop();
            return 0;
        }
        const auto hit = self->layout.hitTest(dipX, dipY);
        const auto prevPressed = self->pressed;
        self->pressed = {};
        if (hit.kind != widget_popover::PopoverHitKind::None && hit.kind == prevPressed.kind &&
            hit.index == prevPressed.index && !hit.a11yId.empty()) {
            self->activateNodeById(hit.a11yId);
        } else {
            self->dirty = true;
            wakeWidgetLoop();
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        self->draggingScale = false;
        self->draggingOpacity = false;
        self->pressed = {};
        self->dirty = true;
        wakeWidgetLoop();
        return 0;
    case WM_MOUSEWHEEL: {
        if (self->layout.maxScrollDip > 0.5f) {
            const short delta = GET_WHEEL_DELTA_WPARAM(wp);
            const float step = 36.f * (-static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA));
            const float next = std::clamp(self->scrollOffsetDip + step, 0.f, self->layout.maxScrollDip);
            if (std::abs(next - self->scrollOffsetDip) > 0.5f) {
                self->scrollOffsetDip = next;
                self->rebuildLayoutAndPosition(false);
                wakeWidgetLoop();
            }
        }
        return 0;
    }
    case WM_KEYDOWN: {
        const auto focusedId = self->uia.state().focusedId();
        const bool inQuickInput = self->quickEditExpanded && focusedId == L"quick_edit_input";
        if (wp == VK_ESCAPE) {
            if (self->quickEditExpanded) {
                self->cancelQuickEdit();
            } else {
                self->close(true);
            }
            return 0;
        }
        if (inQuickInput && wp == VK_RETURN) {
            self->submitQuickEdit();
            return 0;
        }
        if (inQuickInput && wp != VK_TAB) {
            self->handleQuickEditKeyDown(wp);
            return 0;
        }
        const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool isSlider = (focusedId == L"slider_scale" || focusedId == L"slider_opacity");
        const auto action = a11y::translateWin32Key(wp, shiftDown, isSlider);
        const auto res = self->uia.state().handleKey(action);
        if (res.exitedFocusMode) {
            self->close(true);
            return 0;
        }
        if (!res.rangeAdjustedId.empty() && self->widget) {
            if (res.rangeAdjustedId == L"slider_scale") {
                applyWidgetScale(*self->widget, static_cast<float>(res.newRangeValue / 100.0));
            } else if (res.rangeAdjustedId == L"slider_opacity") {
                applyWidgetOpacity(*self->widget, static_cast<float>(res.newRangeValue / 100.0));
            }
            self->rebuildLayoutAndPosition(false);
            wakeWidgetLoop();
            return 0;
        }
        if (res.focusChanged) {
            self->keyboardFocused = true;
            self->uia.notifyFocusChanged();
            self->dirty = true;
            wakeWidgetLoop();
        }
        if (!res.activatedId.empty()) {
            self->activateNodeById(res.activatedId);
        }
        if (res.handled) return 0;
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_CHAR:
        if (self->quickEditExpanded && self->uia.state().focusedId() == L"quick_edit_input") {
            self->handleQuickEditChar(static_cast<wchar_t>(wp));
            return 0;
        }
        return 0;
    case WM_DESTROY:
        self->uia.disconnect();
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void showWidgetMenu(WidgetWindow& widget, POINT cursor) {
    if (!g_popover) return;
    g_popover->open(widget, cursor, g_popoverMotion);
}

RECT availableSpace(int x, int y) {
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint({x, y}, MONITOR_DEFAULTTONEAREST), &monitor);
    return monitor.rcWork;
}

void positionWidget(WidgetWindow& widget, RECT rect, bool save) {
    widget.x = rect.left;
    widget.y = rect.top;
    widget.workArea = availableSpace(widget.x, widget.y);
    SetWindowPos(widget.hwnd, HWND_BOTTOM, widget.x, widget.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    if (!save) return;
    Object position;
    position.SetNamedValue(L"id", str(widget.id));
    position.SetNamedValue(L"x", num(widget.x));
    position.SetNamedValue(L"y", num(widget.y));
    sendWidgetCommand(L"widgetUpdate", position);
    widget.autoPlace = false;
}

void arrangeWidgets(WidgetWindow& owner) {
    const auto work = availableSpace(owner.x, owner.y);
    std::vector<RECT> occupied;
    std::vector<WidgetWindow*> movable;
    for (auto* peer : *owner.peers) {
        if (!EqualRect(&peer->workArea, &work)) continue;
        if (peer->locked)
            occupied.push_back(peer->bounds());
        else
            movable.push_back(peer);
    }
    std::stable_sort(movable.begin(), movable.end(), [](auto* a, auto* b) { return a->pixels().cy > b->pixels().cy; });
    const auto reserved = occupied.size();
    for (auto* peer : movable) {
        auto rect =
            widget_grid::place(work, {peer->x, peer->y}, peer->pixels(), peer->effectiveScale(), occupied, true);
        RECT overlap{};
        for (auto& other : occupied)
            if (IntersectRect(&overlap, &rect, &other)) {
                MessageBeep(MB_ICONWARNING);
                return;
            }
        occupied.push_back(rect);
    }
    for (size_t i = 0; i < movable.size(); ++i)
        positionWidget(*movable[i], occupied[reserved + i], true);
}
const ExtensionButton* widgetPluginHit(const WidgetWindow& widget, LPARAM position,
                                       WidgetHoverTarget* hitBoxOut = nullptr) {
    const float eff = widget.effectiveScale();
    const float x = GET_X_LPARAM(position) / eff, y = GET_Y_LPARAM(position) / eff;
    for (unsigned index = 0; index < widget.pluginButtons.size(); ++index) {
        const auto box = extensionButtonBox(static_cast<float>(widget.w), static_cast<float>(widget.h), index,
                                            static_cast<unsigned>(widget.pluginButtons.size()));
        if (box.contains(x, y)) {
            if (hitBoxOut) *hitBoxOut = WidgetHoverTarget{box.left, box.top, box.width, box.height, 10.f, false};
            return &widget.pluginButtons[index];
        }
    }
    return nullptr;
}

// Returns >= 0 for staged chip index, -2 for drag-all area, -3 for mode toggle pill, -1 for non-item area (drag widget).
int dropzoneHitTest(const WidgetWindow& widget, LPARAM position, WidgetHoverTarget* hitBoxOut = nullptr) {
    if (widget.kind != L"dropzone") return -1;
    const float eff = widget.effectiveScale();
    const float x = GET_X_LPARAM(position) / eff;
    const float y = GET_Y_LPARAM(position) / eff;
    const float w = static_cast<float>(widget.w);
    const float h = static_cast<float>(widget.h);
    const bool coui =
        island::accessible::isCouiWidgetTheme(island::accessible::parseWidgetTheme(widget.material, true));
    const bool isSmall = (w < 240.f);
    auto hit = [&](float left, float top, float width, float height, float rad, int code) {
        if (hitBoxOut) *hitBoxOut = WidgetHoverTarget{left, top, width, height, rad, false};
        return code;
    };
    if (!coui) {
        auto hitRect = [&](const island::classic_widget::RectF& r, int code) {
            if (hitBoxOut) *hitBoxOut = WidgetHoverTarget{r.left, r.top, r.width, r.height, r.cornerRadius, false};
            return code;
        };
        const auto modeRc = island::classic_widget::dropzoneModePillRect(w, h);
        if (modeRc.contains(x, y)) return hitRect(modeRc, -3);
        if (!widget.shelfItems.empty()) {
            if (!isSmall) {
                const size_t maxRows = (h >= 240.f) ? 5u : 2u;
                const size_t show = std::min<size_t>(widget.shelfItems.size(), maxRows);
                for (size_t idx = 0; idx < show; ++idx) {
                    const auto rowRc = island::classic_widget::dropzoneRowRect(w, h, idx);
                    if (rowRc.contains(x, y)) return hitRect(rowRc, static_cast<int>(idx));
                }
            }
            const auto stageRc = island::classic_widget::dropzoneStageAreaRect(w, h);
            if (stageRc.contains(x, y)) return hitRect(stageRc, -2);
        }
        return -1;
    }
    if (isSmall) {
        if (x >= w * 0.5f - 34.f && x <= w * 0.5f + 34.f && y >= 116.f && y <= 138.f)
            return hit(w * 0.5f - 34.f, 116.f, 68.f, 22.f, 11.f, -3);
        if (!widget.shelfItems.empty() && x >= 18.f && x <= w - 18.f && y >= 24.f && y <= 112.f)
            return hit(18.f, 24.f, w - 36.f, 88.f, 12.f, -2);
        return -1;
    }
    const float pillY = h - 42.f;
    if (x >= 164.f && x <= 228.f && y >= pillY && y <= pillY + 22.f) return hit(164.f, pillY, 64.f, 22.f, 11.f, -3);
    if (!widget.shelfItems.empty()) {
        const size_t maxRows = (h >= 240.f) ? 5u : 2u;
        const size_t show = std::min<size_t>(widget.shelfItems.size(), maxRows);
        for (size_t idx = 0; idx < show; ++idx) {
            const float ry = 48.f + static_cast<float>(idx) * 28.f;
            if (x >= 164.f && x <= w - 16.f && y >= ry && y <= ry + 24.f)
                return hit(164.f, ry, w - 180.f, 24.f, 10.f, static_cast<int>(idx));
        }
        if (x >= 16.f && x <= 146.f && y >= 20.f && y <= h - 20.f) return hit(16.f, 20.f, 130.f, h - 40.f, 12.f, -2);
    }
    return -1;
}

void beginDropzoneDragOut(WidgetWindow& widget, int targetChip) {
    if (widget.shelfItems.empty()) return;
    std::vector<std::wstring> paths;
    std::wstring singleId;
    if (targetChip >= 0 && static_cast<size_t>(targetChip) < widget.shelfItems.size()) {
        const auto& item = widget.shelfItems[static_cast<size_t>(targetChip)];
        std::error_code ec;
        if (!item.missing && std::filesystem::exists(std::filesystem::path(item.path), ec) && !ec) {
            paths.push_back(item.path);
            singleId = item.id;
        }
    } else if (targetChip == -2) {
        for (const auto& item : widget.shelfItems) {
            std::error_code ec;
            if (!item.missing && std::filesystem::exists(std::filesystem::path(item.path), ec) && !ec) {
                paths.push_back(item.path);
            }
        }
    }
    if (paths.empty()) return;
    const auto mode = shelf::modeFromString(widget.shelfMode);
    DWORD performed = DROPEFFECT_NONE;
    if (dnd::startFileDragOut(paths, mode, performed) && (performed & DROPEFFECT_MOVE) != 0) {
        if (!singleId.empty()) {
            Object val;
            val.SetNamedValue(L"id", str(singleId));
            sendWidgetCommand(L"shelfRemove", val);
        } else {
            sendWidgetCommand(L"shelfClear", Object{});
        }
    }
}

void syncDropzoneShelf(WidgetWindow& widget, const Object& root) {
    auto shelfObj = namedObj(root, L"shelf");
    if (!shelfObj) return;
    double rev = shelfObj.GetNamedNumber(L"revision", 0.0);
    widget.shelfMode = safeField(shelfObj, L"mode", L"copy");
    if (rev == widget.shelfRevision) return;
    widget.shelfRevision = rev;
    widget.shelfItems.clear();
    auto arr = namedArr(shelfObj, L"items");
    for (uint32_t i = 0; arr && i < arr.Size(); ++i) {
        if (arr.GetAt(i).ValueType() != JsonValueType::Object) continue;
        auto row = arr.GetObjectAt(i);
        shelf::ShelfItem si;
        si.id = safeField(row, L"id");
        si.path = safeField(row, L"path");
        si.displayName = safeField(row, L"name");
        si.isDirectory = row.GetNamedBoolean(L"isDirectory", false);
        si.missing = row.GetNamedBoolean(L"missing", false);
        widget.shelfItems.push_back(std::move(si));
    }
    widget.dirty = true;
    widget.nextPaint = 0;
}

void ensureDropzoneTarget(WidgetWindow& widget, HANDLE wakeEvent) {
    if (!widget.hwnd) return;
    if (widget.kind == L"dropzone") {
        if (widget.dropRegistered) return;
        WidgetWindow* raw = &widget;
        dnd::FileDropCallbacks cb;
        cb.onDragEnter = [raw, wakeEvent](POINTL, DWORD keyState, DWORD allowed) -> DWORD {
            raw->dropHover = true;
            raw->dirty = true;
            raw->nextPaint = 0;
            if (wakeEvent) SetEvent(wakeEvent);
            return shelf::resolveDropEffect(shelf::modeFromString(raw->shelfMode), keyState, allowed);
        };
        cb.onDragOver = [raw](POINTL, DWORD keyState, DWORD allowed) -> DWORD {
            return shelf::resolveDropEffect(shelf::modeFromString(raw->shelfMode), keyState, allowed);
        };
        cb.onDragLeave = [raw, wakeEvent]() {
            raw->dropHover = false;
            raw->dirty = true;
            raw->nextPaint = 0;
            if (wakeEvent) SetEvent(wakeEvent);
        };
        cb.onDrop = [raw, wakeEvent](std::vector<std::wstring> paths, DWORD, DWORD) {
            raw->dropHover = false;
            raw->dirty = true;
            raw->nextPaint = 0;
            if (wakeEvent) SetEvent(wakeEvent);
            try {
                Object val;
                Array arr;
                for (const auto& p : paths)
                    arr.Append(str(p));
                val.SetNamedValue(L"paths", arr);
                auto folder = safeField(raw->config, L"folder");
                if (!folder.empty()) {
                    val.SetNamedValue(L"targetFolder", str(folder));
                    val.SetNamedValue(L"dropAction", str(safeField(raw->config, L"dropAction", L"stage")));
                }
                sendWidgetCommand(L"shelfAdd", val);
            } catch (...) {}
        };
        widget.dropRegistered = SUCCEEDED(dnd::registerFileDropTarget(widget.hwnd, std::move(cb)));
    } else if (widget.dropRegistered) {
        dnd::revokeFileDropTarget(widget.hwnd);
        widget.dropRegistered = false;
        widget.dropHover = false;
    }
}

bool widgetMenuButtonHit(const WidgetWindow& widget, LPARAM position, WidgetHoverTarget* hitBoxOut = nullptr) {
    const float eff = widget.effectiveScale();
    const float x = GET_X_LPARAM(position) / eff;
    const float y = GET_Y_LPARAM(position) / eff;
    const auto box =
        island::single_pointer::widgetMenuButtonBox(static_cast<float>(widget.w), static_cast<float>(widget.h));
    if (box.contains(x, y)) {
        if (hitBoxOut) *hitBoxOut = WidgetHoverTarget{box.left, box.top, box.width, box.height, 12.f, true};
        return true;
    }
    return false;
}

bool resolveWidgetHoverTarget(const WidgetWindow& widget, LPARAM position, WidgetHoverTarget& out) {
    out = {};
    if (widget.actionAt(position, &out) != 0) return true;
    if (!widget.todoTargets.empty() && !widget.todoAt(position, &out).empty()) return true;
    if (const auto* btn = widgetPluginHit(widget, position, &out); btn && btn->enabled) return true;
    if (widgetMenuButtonHit(widget, position, &out)) return true;
    if (widget.kind == L"dropzone" && dropzoneHitTest(widget, position, &out) != -1) return true;
    return false;
}

struct SnapCandidate {
    RECT rect{};
    bool valid = true;
};

SnapCandidate computeDragSnapCandidate(const WidgetWindow& widget) {
    std::vector<RECT> occupied;
    if (widget.peers) {
        for (auto* peer : *widget.peers) {
            if (peer && peer != &widget) occupied.push_back(peer->bounds());
        }
    }
    const auto size = widget.pixels();
    const auto work = availableSpace(widget.x + size.cx / 2, widget.y + size.cy / 2);
    const RECT rect = widget_grid::place(work, {widget.x, widget.y}, size, widget.effectiveScale(), occupied, false);
    RECT overlap{};
    for (const auto& other : occupied) {
        if (IntersectRect(&overlap, &rect, &other)) {
            return {rect, false};
        }
    }
    return {rect, true};
}

LRESULT CALLBACK widgetWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<WidgetWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (g_focusWidgetMsg != 0 && msg == g_focusWidgetMsg && self) {
        self->priorForeground = reinterpret_cast<HWND>(wp);
        self->keyboardFocused = true;
        syncWidgetA11y(*self);
        a11y::activateForKeyboardFocus(hwnd);
        self->uia.state().enterFocusMode();
        self->uia.notifyFocusChanged();
        self->dirty = true;
        self->nextPaint = 0;
        wakeWidgetLoop();
        return 1;
    }
    switch (msg) {
    case WM_GETOBJECT:
        if (self) {
            LRESULT uiaRes = 0;
            if (self->uia.handleGetObject(hwnd, wp, lp, uiaRes)) return uiaRes;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSEACTIVATE:
        return (self && self->keyboardFocused) ? MA_ACTIVATE : MA_NOACTIVATE;
    case WM_SETFOCUS:
        if (self) {
            self->keyboardFocused = true;
            syncWidgetA11y(*self);
            self->uia.state().enterFocusMode();
            self->uia.notifyFocusChanged();
            self->dirty = true;
            self->nextPaint = 0;
            wakeWidgetLoop();
        }
        return 0;
    case WM_KILLFOCUS:
        if (self) {
            self->keyboardFocused = false;
            self->uia.state().exitFocusMode();
            a11y::restorePassiveNoActivate(hwnd, nullptr);
            self->priorForeground = nullptr;
            self->dirty = true;
            self->nextPaint = 0;
            wakeWidgetLoop();
        }
        return 0;
    case WM_KEYDOWN:
        if (self) {
            const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const auto action = a11y::translateWin32Key(wp, shiftDown, false);
            const auto res = self->uia.state().handleKey(action);
            if (res.exitedFocusMode) {
                HWND prev = std::exchange(self->priorForeground, nullptr);
                self->keyboardFocused = false;
                a11y::restorePassiveNoActivate(hwnd, prev);
                self->dirty = true;
                self->nextPaint = 0;
                wakeWidgetLoop();
                return 0;
            }
            if (res.focusChanged) {
                self->uia.notifyFocusChanged();
                self->dirty = true;
                self->nextPaint = 0;
                wakeWidgetLoop();
            }
            if (!res.activatedId.empty()) {
                invokeWidgetNode(*self, res.activatedId);
                self->dirty = true;
                self->nextPaint = 0;
                wakeWidgetLoop();
            }
            if (res.handled) return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_DESTROY:
        if (self) {
            if (self->snapPreview) self->snapPreview->hide();
            self->uia.disconnect();
        }
        return 0;
    case WM_SETCURSOR:
        if (self && LOWORD(lp) == HTCLIENT) {
            using island::widget_interaction::WidgetCursorKind;
            const auto cursorKind =
                island::widget_interaction::resolveWidgetCursor(self->dragging, self->hoveringInteractive);
            LPCWSTR idc = IDC_ARROW;
            if (cursorKind == WidgetCursorKind::SizeAll)
                idc = IDC_SIZEALL;
            else if (cursorKind == WidgetCursorKind::Hand)
                idc = IDC_HAND;
            SetCursor(LoadCursorW(nullptr, idc));
            return TRUE;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSELEAVE:
        if (self) {
            self->trackingMouse = false;
            if (self->hoveringInteractive || !self->anyControlPressed()) {
                self->hoveringInteractive = false;
                if (!self->anyControlPressed()) {
                    self->pressSpring.setInteraction(false, false, monotonicSeconds(), self->motionAllowed);
                    self->dirty = true;
                    self->nextPaint = 0;
                    wakeWidgetLoop();
                }
            }
        }
        return 0;
    case WM_CONTEXTMENU:
        if (self) {
            POINT cursor{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
            if (lp == -1) GetCursorPos(&cursor);
            try {
                showWidgetMenu(*self, cursor);
            } catch (...) {
                MessageBeep(MB_ICONWARNING);
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (self) {
            const double nowSec = monotonicSeconds();
            if (self->snapPreview) self->snapPreview->hide();
            self->pendingDrag = false;
            if (self->dragging) {
                self->dragging = false;
                const auto start = self->dragStartWin;
                self->snapSpring.start(static_cast<double>(self->x), static_cast<double>(self->y), start.x, start.y,
                                       nowSec, self->motionAllowed, false);
                if (!self->snapSpring.animating) {
                    positionWidget(*self, {start.x, start.y}, false);
                }
            }
            const bool hadPress = self->anyControlPressed();
            self->pressedPluginButton.clear();
            self->pressedTodo.clear();
            self->pressedAction = 0;
            self->pressedPluginId.clear();
            self->pressedMenuButton = false;
            self->shelfDragPending = false;
            self->shelfPressedChip = -1;
            if (hadPress) {
                self->pressSpring.setInteraction(self->hoveringInteractive, false, nowSec, self->motionAllowed);
            }
            self->dirty = true;
            self->nextPaint = 0;
            wakeWidgetLoop();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        if (!self) return 0;
        const double nowSec = monotonicSeconds();
        self->snapSpring.cancel();
        WidgetHoverTarget hitBox{};
        if ((self->pressedAction = self->actionAt(lp, &hitBox)) != 0) {
            self->activeHoverTarget = hitBox;
            self->hoveringInteractive = true;
            self->pressSpring.setInteraction(true, true, nowSec, self->motionAllowed);
            self->dirty = true;
            self->nextPaint = 0;
            wakeWidgetLoop();
            SetCapture(hwnd);
            return 0;
        }
        if (!self->todoTargets.empty()) {
            self->pressedTodo = self->todoAt(lp, &hitBox);
            if (!self->pressedTodo.empty()) {
                self->activeHoverTarget = hitBox;
                self->hoveringInteractive = true;
                self->pressSpring.setInteraction(true, true, nowSec, self->motionAllowed);
                self->dirty = true;
                self->nextPaint = 0;
                wakeWidgetLoop();
                SetCapture(hwnd);
                return 0;
            }
        }
        if (auto button = widgetPluginHit(*self, lp, &hitBox)) {
            if (button->enabled) {
                self->pressedPluginButton = button->id;
                self->pressedPluginId = safeField(self->config, L"pluginId");
                self->activeHoverTarget = hitBox;
                self->hoveringInteractive = true;
                self->pressSpring.setInteraction(true, true, nowSec, self->motionAllowed);
                self->dirty = true;
                self->nextPaint = 0;
                wakeWidgetLoop();
                SetCapture(hwnd);
            }
            return 0;
        }
        if (widgetMenuButtonHit(*self, lp, &hitBox)) {
            self->pressedMenuButton = true;
            self->activeHoverTarget = hitBox;
            self->hoveringInteractive = true;
            self->pressSpring.setInteraction(true, true, nowSec, self->motionAllowed);
            self->dirty = true;
            self->nextPaint = 0;
            wakeWidgetLoop();
            SetCapture(hwnd);
            return 0;
        }
        if (self->kind == L"dropzone") {
            int hit = dropzoneHitTest(*self, lp, &hitBox);
            if (hit != -1) {
                self->shelfPressedChip = hit;
                self->shelfDragPending = (hit >= 0 || hit == -2);
                GetCursorPos(&self->shelfDragStart);
                self->activeHoverTarget = hitBox;
                self->hoveringInteractive = true;
                self->pressSpring.setInteraction(true, true, nowSec, self->motionAllowed);
                self->dirty = true;
                self->nextPaint = 0;
                wakeWidgetLoop();
                SetCapture(hwnd);
                return 0;
            }
        }
        if (!self->locked) {
            self->pendingDrag = true;
            self->dragging = false;
            self->dragStartCursor = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &self->dragStartCursor);
            RECT r{};
            GetWindowRect(hwnd, &r);
            self->dragStartWin = {r.left, r.top};
            SetCapture(hwnd);
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!self) return 0;
        if (!self->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            if (TrackMouseEvent(&tme)) self->trackingMouse = true;
        }
        if (self->shelfDragPending && (wp & MK_LBUTTON)) {
            POINT cur{};
            GetCursorPos(&cur);
            const long cxDrag = std::max<long>(4L, GetSystemMetrics(SM_CXDRAG));
            const long cyDrag = std::max<long>(4L, GetSystemMetrics(SM_CYDRAG));
            if (island::widget_interaction::exceedsDragThreshold(self->shelfDragStart.x, self->shelfDragStart.y, cur.x,
                                                                 cur.y, cxDrag, cyDrag)) {
                int targetChip = self->shelfPressedChip;
                self->shelfDragPending = false;
                self->shelfPressedChip = -1;
                self->pressSpring.setInteraction(false, false, monotonicSeconds(), self->motionAllowed);
                self->dirty = true;
                self->nextPaint = 0;
                wakeWidgetLoop();
                ReleaseCapture();
                beginDropzoneDragOut(*self, targetChip);
            }
            return 0;
        }
        if (self->pendingDrag && (wp & MK_LBUTTON)) {
            POINT cur{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &cur);
            const long cxDrag = std::max<long>(4L, GetSystemMetrics(SM_CXDRAG));
            const long cyDrag = std::max<long>(4L, GetSystemMetrics(SM_CYDRAG));
            if (island::widget_interaction::exceedsDragThreshold(self->dragStartCursor.x, self->dragStartCursor.y,
                                                                 cur.x, cur.y, cxDrag, cyDrag)) {
                self->pendingDrag = false;
                self->dragging = true;
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            }
        }
        if (self->dragging && (wp & MK_LBUTTON)) {
            POINT cur{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &cur);
            self->x = self->dragStartWin.x + (cur.x - self->dragStartCursor.x);
            self->y = self->dragStartWin.y + (cur.y - self->dragStartCursor.y);
            SetWindowPos(hwnd, HWND_BOTTOM, self->x, self->y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            if (self->snapPreview) {
                const auto candidate = computeDragSnapCandidate(*self);
                const auto theme = island::accessible::parseWidgetTheme(self->material, true);
                const bool light = (theme == island::accessible::WidgetTheme::SolidLight ||
                                    theme == island::accessible::WidgetTheme::CouiLight);
                const bool coui = island::accessible::isCouiWidgetTheme(theme);
                self->snapPreview->show(hwnd, candidate.rect, candidate.valid, light, coui, self->effectiveScale());
            }
            return 0;
        }
        if (!self->pendingDrag && !self->dragging) {
            WidgetHoverTarget hitBox{};
            const bool isHovered = resolveWidgetHoverTarget(*self, lp, hitBox);
            const bool boxChanged = isHovered && (std::abs(hitBox.left - self->activeHoverTarget.left) > 0.5f ||
                                                  std::abs(hitBox.top - self->activeHoverTarget.top) > 0.5f ||
                                                  std::abs(hitBox.width - self->activeHoverTarget.width) > 0.5f ||
                                                  std::abs(hitBox.height - self->activeHoverTarget.height) > 0.5f ||
                                                  hitBox.isMenuButton != self->activeHoverTarget.isMenuButton);
            if (isHovered != self->hoveringInteractive || boxChanged) {
                self->hoveringInteractive = isHovered;
                if (isHovered) self->activeHoverTarget = hitBox;
                self->pressSpring.setInteraction(isHovered, self->anyControlPressed(), monotonicSeconds(),
                                                 self->motionAllowed);
                self->dirty = true;
                self->nextPaint = 0;
                wakeWidgetLoop();
            }
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        if (!self) return 0;
        const double nowSec = monotonicSeconds();
        auto finishControlRelease = [&]() {
            WidgetHoverTarget hitBox{};
            const bool stillHovered = resolveWidgetHoverTarget(*self, lp, hitBox);
            self->hoveringInteractive = stillHovered;
            if (stillHovered) self->activeHoverTarget = hitBox;
            self->pressSpring.setInteraction(stillHovered, false, nowSec, self->motionAllowed);
            self->dirty = true;
            self->nextPaint = 0;
            wakeWidgetLoop();
        };
        if (self->pressedAction) {
            const int action = std::exchange(self->pressedAction, 0);
            ReleaseCapture();
            finishControlRelease();
            if (action == self->actionAt(lp)) {
                try {
                    runWidgetAction(*self, action);
                } catch (...) {
                    MessageBeep(MB_ICONWARNING);
                }
            }
            return 0;
        }
        if (!self->pressedTodo.empty()) {
            auto id = std::exchange(self->pressedTodo, Text{});
            ReleaseCapture();
            finishControlRelease();
            if (id == self->todoAt(lp)) {
                try {
                    Object value;
                    value.SetNamedValue(L"id", str(id));
                    value.SetNamedValue(L"completed", flag(true));
                    sendWidgetCommand(L"todoComplete", value);
                } catch (...) {
                    MessageBeep(MB_ICONWARNING);
                }
            }
            return 0;
        }
        if (self->shelfPressedChip != -1) {
            int pressed = std::exchange(self->shelfPressedChip, -1);
            self->shelfDragPending = false;
            ReleaseCapture();
            finishControlRelease();
            int hit = dropzoneHitTest(*self, lp);
            if (hit == pressed) {
                try {
                    if (pressed == -3) {
                        Object modeVal;
                        modeVal.SetNamedValue(L"mode", str(self->shelfMode == L"move" ? L"copy" : L"move"));
                        sendWidgetCommand(L"shelfSetMode", modeVal);
                    } else if (pressed >= 0 && static_cast<size_t>(pressed) < self->shelfItems.size()) {
                        dnd::openPathInShell(hwnd, self->shelfItems[static_cast<size_t>(pressed)].path);
                    }
                } catch (...) {
                    MessageBeep(MB_ICONWARNING);
                }
            }
            return 0;
        }
        if (!self->pressedPluginButton.empty()) {
            auto button = widgetPluginHit(*self, lp);
            auto id = std::exchange(self->pressedPluginButton, Text{});
            auto plugin = std::exchange(self->pressedPluginId, Text{});
            ReleaseCapture();
            finishControlRelease();
            if (button && button->enabled && button->id == id && safeField(self->config, L"pluginId") == plugin) {
                try {
                    Object value;
                    value.SetNamedValue(L"pluginId", str(plugin));
                    value.SetNamedValue(L"surface", str(L"desktop"));
                    value.SetNamedValue(L"actionId", str(id));
                    sendWidgetCommand(L"pluginActionInvoke", value);
                } catch (...) {
                    MessageBeep(MB_ICONWARNING);
                }
            }
            return 0;
        }
        if (self->pressedMenuButton) {
            self->pressedMenuButton = false;
            ReleaseCapture();
            finishControlRelease();
            if (widgetMenuButtonHit(*self, lp)) {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ClientToScreen(hwnd, &pt);
                try {
                    showWidgetMenu(*self, pt);
                } catch (...) {
                    MessageBeep(MB_ICONWARNING);
                }
            }
            return 0;
        }
        if (self->pendingDrag) {
            self->pendingDrag = false;
            ReleaseCapture();
            return 0;
        }
        if (self->dragging) {
            self->dragging = false;
            ReleaseCapture();
            if (self->snapPreview) self->snapPreview->hide();
            if (self->x != self->dragStartWin.x || self->y != self->dragStartWin.y) {
                try {
                    const auto candidate = computeDragSnapCandidate(*self);
                    const long targetX = candidate.valid ? candidate.rect.left : self->dragStartWin.x;
                    const long targetY = candidate.valid ? candidate.rect.top : self->dragStartWin.y;
                    const bool saveOnSettle = candidate.valid;
                    self->snapSpring.start(static_cast<double>(self->x), static_cast<double>(self->y), targetX, targetY,
                                           nowSec, self->motionAllowed, saveOnSettle);
                    if (!self->snapSpring.animating) {
                        const SIZE px = self->pixels();
                        positionWidget(*self, {targetX, targetY, targetX + px.cx, targetY + px.cy}, saveOnSettle);
                    } else {
                        wakeWidgetLoop();
                    }
                } catch (...) {
                    MessageBeep(MB_ICONWARNING);
                }
            }
        }
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE: {
        refreshWidgetHighContrast();
        g_hcRepaintNeeded.store(true, std::memory_order_release);
        wakeWidgetLoop();
        return 0;
    }
    case WM_DPICHANGED: {
        if (self) {
            const UINT newDpi = HIWORD(wp) ? HIWORD(wp) : LOWORD(wp);
            self->setMonitorDpi(newDpi);
            const SIZE px = self->pixels();
            if (const auto* suggested = reinterpret_cast<const RECT*>(lp)) {
                self->x = suggested->left;
                self->y = suggested->top;
                SetWindowPos(hwnd, HWND_BOTTOM, self->x, self->y, px.cx, px.cy, SWP_NOACTIVATE | SWP_NOZORDER);
                self->workArea = availableSpace(self->x, self->y);
            } else {
                SetWindowPos(hwnd, HWND_BOTTOM, self->x, self->y, px.cx, px.cy,
                             SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER);
            }
            self->renderCache.reset();
            self->dirty = true;
            self->nextPaint = 0;
        }
        g_hcRepaintNeeded.store(true, std::memory_order_release);
        wakeWidgetLoop();
        return 0;
    }
    case WM_DISPLAYCHANGE: {
        if (self) {
            self->setMonitorDpi(GetDpiForWindow(hwnd));
            self->workArea = availableSpace(self->x, self->y);
            self->renderCache.reset();
            self->dirty = true;
            self->nextPaint = 0;
        }
        g_hcRepaintNeeded.store(true, std::memory_order_release);
        wakeWidgetLoop();
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_WINDOWPOSCHANGING: {
        auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
        if (pos && !(pos->flags & SWP_NOZORDER)) pos->hwndInsertAfter = HWND_BOTTOM;
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

extern "C" {

__declspec(dllexport) uint32_t dotisle_desktop_abi() {
    return 1;
}

// Optional flat ABI for the Go shell. Each axis is length, leading/trailing
// insets and gutter. Return the first column and the vertical viewport.
__declspec(dllexport) int dotisle_surface_grid_v1(const float* input, unsigned columns, float* output) {
    if (!input || !output || !columns) return 0;
    for (unsigned i = 0; i < 8; ++i)
        if (!std::isfinite(input[i]) || input[i] < 0) return 0;
    for (unsigned i = 0; i < 2; ++i) {
        const auto* a = input + 4 * i;
        const surface_layout::Axis axis{a[0], a[1], a[2], a[3]};
        auto track = axis.span(i == 0 ? columns : 1);
        output[i * 2] = track.start;
        output[i * 2 + 1] = track.length;
    }
    return 1;
}

__declspec(dllexport) ptrdiff_t dotisle_desktop_layout(const uint8_t* data, size_t len, uint8_t* out, size_t capacity) {
    try {
        CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
        std::wstring text = utf8ToWide(data, len);
        if (text.empty()) {
            Object err;
            err.SetNamedValue(L"error", str(i18n::tr("widgets.error.emptyLayoutRequest")));
            std::string encoded = wideToUtf8(std::wstring_view(err.Stringify()));
            return writeOut(encoded.data(), encoded.size(), out, capacity);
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
        Object err;
        err.SetNamedValue(L"error", str(i18n::tr("widgets.error.layoutFailed")));
        std::string encoded = wideToUtf8(std::wstring_view(err.Stringify()));
        return writeOut(encoded.data(), encoded.size(), out, capacity);
    }
}

__declspec(dllexport) ptrdiff_t dotisle_desktop_preview(const uint8_t* data, size_t len, uint8_t* out,
                                                        size_t capacity) {
    try {
        ensureI18nInitialized();
        refreshWidgetHighContrast();
        std::wstring text = utf8ToWide(data, len);
        UINT w = 164, h = 164;
        WidgetRenderData rd;
        rd.kind = L"clock";
        rd.size = L"small";
        GetLocalTime(&rd.now);
        if (!text.empty()) {
            auto root = Object::Parse(text);
            rd.snapshot = namedObj(root, L"snapshot");
            syncLocaleFromSnapshot(rd.snapshot);
            if (auto p = namedObj(root, L"placement")) {
                rd.size = field(p, L"size", L"small");
                rd.kind = normalizeKind(field(p, L"kind", L"clock"));
                resolveWidgetSize(rd.kind, rd.size);
                auto [pw, ph] = widgetDimensions(rd.size);
                w = pw;
                h = ph;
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
        // CoScopeGuard 必须最先构造，确保所有 COM / WinRT / OLE 对象都在清理前析构！
        CoScopeGuard coGuard(COINIT_APARTMENTTHREADED, true);
        ensureI18nInitialized();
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

        if (g_focusWidgetMsg == 0) {
            g_focusWidgetMsg = RegisterWindowMessageW(a11y::kFocusWidgetMessageName);
        }
        refreshWidgetHighContrast();
        WNDCLASSW wc{};
        wc.lpfnWndProc = widgetWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"DotIsle.DesktopWidget.Native";
        RegisterClassW(&wc);

        WNDCLASSW ghostWc{};
        ghostWc.lpfnWndProc = snapPreviewWndProc;
        ghostWc.hInstance = GetModuleHandleW(nullptr);
        ghostWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        ghostWc.lpszClassName = L"DotIsle.DesktopWidget.SnapPreview";
        RegisterClassW(&ghostWc);

        WNDCLASSW popoverWc{};
        popoverWc.lpfnWndProc = popoverWndProc;
        popoverWc.hInstance = GetModuleHandleW(nullptr);
        popoverWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        popoverWc.lpszClassName = L"DotIsle.DesktopWidget.Popover";
        RegisterClassW(&popoverWc);

        ComPtr<IWICImagingFactory> wic;
        ComPtr<ID2D1Factory> d2d;
        ComPtr<IDWriteFactory> dw;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2d));
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(dw.GetAddressOf()));

        SnapPreviewWindow snapPreview;
        snapPreview.wic = wic.Get();
        snapPreview.d2d = d2d.Get();

        const TextKit fonts(dw.Get());
        WidgetPopoverWindow popover;
        popover.wic = wic.Get();
        popover.d2d = d2d.Get();
        popover.fonts = &fonts;
        g_popover = &popover;
        struct PopoverBindGuard {
            ~PopoverBindGuard() noexcept { g_popover = nullptr; }
        } popoverBindGuard;
        std::vector<uint8_t> sharedPixels;
        std::map<std::wstring, std::unique_ptr<WidgetWindow>> windows;
        std::vector<WidgetWindow*> peers;
        uint64_t seenVersion = 0;
        ULONGLONG lastHistoryMs = 0;
        Object parsedRoot{nullptr};

        struct SyncSchedule {
            bool anyDirty = false;
            bool anyAnimating = false;
            uint64_t nextTimerDeadlineMs = 0;
        };

        auto syncWidgets = [&](bool forceRepaint) -> SyncSchedule {
            SyncSchedule sched{};
            bool snapshotUpdated = false;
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
                        parsedRoot =
                            Object::Parse(utf8ToWide(reinterpret_cast<const uint8_t*>(raw.data()), raw.size()));
                        snapshotUpdated = true;
                        if (syncLocaleFromSnapshot(parsedRoot)) {
                            forceRepaint = true;
                        }
                    } catch (...) {}
                }
            }
            if (!parsedRoot) return sched;

            g_popoverMotion = readWidgetMotionSettings(parsedRoot);
            const bool motionAllowed = island::a11y::isAppMotionAllowed(
                g_popoverMotion.animation, g_popoverMotion.reduceMotion, g_popoverMotion.persistentReduce);
            bool widgetSystemOn = true;
            if (parsedRoot.HasKey(L"widgetSystemEnabled") &&
                parsedRoot.Lookup(L"widgetSystemEnabled").ValueType() == JsonValueType::Boolean) {
                widgetSystemOn = parsedRoot.GetNamedBoolean(L"widgetSystemEnabled", true);
            }
            std::map<std::wstring, bool> alive;
            peers.clear();
            if (widgetSystemOn) {
                auto arr = namedArr(parsedRoot, L"desktopWidgets");
                for (uint32_t i = 0; arr && i < arr.Size(); ++i) {
                    if (arr.GetAt(i).ValueType() != JsonValueType::Object) continue;
                    auto item = arr.GetObjectAt(i);
                    std::wstring id = safeField(item, L"id");
                    if (id.empty() || item.GetNamedBoolean(L"hidden", false)) continue;
                    alive[id] = true;
                    std::wstring kind = normalizeKind(safeField(item, L"kind", L"clock"));
                    std::wstring size = safeField(item, L"size", L"small");
                    std::wstring material = safeField(item, L"material", L"solidDark");
                    float opacity = static_cast<float>(std::clamp(item.GetNamedNumber(L"opacity", 1.0), 0.05, 1.0));
                    float scale = static_cast<float>(std::clamp(item.GetNamedNumber(L"scale", 1.25), 0.75, 2.0));
                    if (!item.HasKey(L"scale") && std::abs(opacity - .88f) < .001f) opacity = 1.f;
                    resolveWidgetSize(kind, size);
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
                        ww->scale = scale;
                        ww->motionAllowed = motionAllowed;
                        ww->x = static_cast<int>(item.GetNamedNumber(L"x", 24));
                        ww->y = static_cast<int>(item.GetNamedNumber(L"y", 24));
                        ww->peers = &peers;
                        ww->snapPreview = &snapPreview;
                        const SIZE initPx = ww->pixels();
                        const auto winTitle = i18n::tr("widgets.windowTitle");
                        ww->hwnd =
                            CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                            L"DotIsle.DesktopWidget.Native", winTitle.c_str(), WS_POPUP, ww->x, ww->y,
                                            initPx.cx, initPx.cy, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                        if (ww->hwnd) {
                            ww->setMonitorDpi(GetDpiForWindow(ww->hwnd));
                            const SIZE dpiPx = ww->pixels();
                            SetWindowLongPtrW(ww->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ww.get()));
                            SetWindowPos(ww->hwnd, HWND_BOTTOM, ww->x, ww->y, dpiPx.cx, dpiPx.cy,
                                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
                            ww->workArea = availableSpace(ww->x, ww->y);
                        }
                        ww->dirty = true;
                        it = windows.emplace(id, std::move(ww)).first;
                    } else {
                        it->second->motionAllowed = motionAllowed;
                        if (it->second->kind != kind || it->second->size != size || it->second->w != w ||
                            it->second->h != h || it->second->scale != scale || it->second->material != material ||
                            std::abs(it->second->opacity - opacity) > 0.001f) {
                            const bool sizeOrScaleChanged =
                                it->second->w != w || it->second->h != h || it->second->scale != scale;
                            it->second->needsPlacement |= sizeOrScaleChanged;
                            it->second->kind = kind;
                            it->second->size = size;
                            it->second->material = material;
                            it->second->opacity = opacity;
                            it->second->w = w;
                            it->second->h = h;
                            it->second->scale = scale;
                            if (sizeOrScaleChanged && it->second->hwnd) {
                                const SIZE px = it->second->pixels();
                                SetWindowPos(it->second->hwnd, HWND_BOTTOM, it->second->x, it->second->y, px.cx, px.cy,
                                             SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER);
                            }
                            it->second->dirty = true;
                        }
                        it->second->config = cfg;
                    }
                    auto& widget = *it->second;
                    double revision = item.GetNamedNumber(L"revision", 0);
                    if (widget.revision != revision) {
                        widget.revision = revision;
                        widget.dirty = true;
                    }
                    if (snapshotUpdated) {
                        widget.dirty = true;
                    }
                    if (kind == L"hydration" || kind == L"waterGoal") {
                        auto water = namedObj(namedObj(parsedRoot, L"reminderPlugins"), L"hydration");
                        widget.waterGoal = static_cast<int>(reading(water, L"dailyGoalMl", 2000));
                    }
                    widget.locked = item.GetNamedBoolean(L"locked", false);
                    if (kind == L"focus" || kind == L"pomodoro") {
                        auto timer = activeTimer(parsedRoot);
                        const auto previous = safeField(widget.timer, L"clock");
                        if (previous != safeField(timer, L"clock")) {
                            widget.dirty = true;
                            widget.previousClock.clear();
                            if (motionAllowed && timer && widget.timer && timer.GetNamedBoolean(L"running", false) &&
                                widget.timer.GetNamedBoolean(L"running", false) &&
                                field(timer, L"id") == field(widget.timer, L"id")) {
                                widget.previousClock = previous;
                                widget.tickStarted = GetTickCount64();
                            }
                        }
                        if (!timer || !timer.GetNamedBoolean(L"running", false)) widget.previousClock.clear();
                        widget.timer = timer;
                    }
                    peers.push_back(&widget);
                    const POINT saved{static_cast<long>(item.GetNamedNumber(L"x", 24)),
                                      static_cast<long>(item.GetNamedNumber(L"y", 24))};
                    if (!widget.dragging && !widget.snapSpring.animating &&
                        (saved.x != widget.saved.x || saved.y != widget.saved.y)) {
                        widget.saved = saved;
                        widget.x = saved.x;
                        widget.y = saved.y;
                        widget.needsPlacement = true;
                        widget.autoPlace = !(item.HasKey(L"x") && item.HasKey(L"y"));
                    }
                    if (!widget.dragging && !widget.snapSpring.animating) {
                        auto area = availableSpace(widget.x, widget.y);
                        widget.needsPlacement |= !EqualRect(&area, &widget.workArea);
                    }
                }
                // Reserve locked and settled windows before placing new or resized cards.
                auto priority = [](const WidgetWindow* widget) {
                    if (widget->locked || widget->dragging || widget->snapSpring.animating) return 0;
                    if (!widget->needsPlacement) return 1;
                    return widget->autoPlace ? 3 : 2;
                };
                std::stable_sort(peers.begin(), peers.end(),
                                 [&](auto* a, auto* b) { return priority(a) < priority(b); });
                std::vector<RECT> occupied;
                for (auto* widget : peers) {
                    if (!widget->dragging && !widget->snapSpring.animating && widget->needsPlacement) {
                        auto rect = widget_grid::place(availableSpace(widget->x, widget->y), {widget->x, widget->y},
                                                       widget->pixels(), widget->effectiveScale(), occupied,
                                                       widget->autoPlace, widget->locked);
                        positionWidget(*widget, rect, false);
                        widget->needsPlacement = false;
                        widget->autoPlace = false;
                        widget->dirty = true;
                    }
                    occupied.push_back(widget->bounds());
                }
            }

            for (auto it = windows.begin(); it != windows.end();) {
                if (!alive.contains(it->first)) {
                    if (popover.widget == it->second.get()) popover.close(false);
                    if (noiseOwner == it->first) toggleNoise(noiseOwner);
                    it = windows.erase(it);
                } else {
                    ++it;
                }
            }

            const ULONGLONG nowMs = GetTickCount64();
            const double nowSec = monotonicSeconds();
            if (snapshotUpdated && nowMs - lastHistoryMs >= 1000) {
                lastHistoryMs = nowMs;
                auto sys = namedObj(parsedRoot, L"systemMetrics");
                const wchar_t* keys[] = {L"cpuPercent", L"memoryPercent", L"gpuPercent", L"rxKiB", L"txKiB"};
                for (size_t i = 0; i < history.size(); ++i) {
                    auto& samples = history[i];
                    double value = reading(sys, keys[i]);
                    if (value < 0)
                        samples.clear();
                    else
                        samples.push_back(static_cast<float>(i < 3 ? value / 100 : value));
                    if (samples.size() > 60) samples.erase(samples.begin());
                }
            }

            auto wdRoot = namedObj(parsedRoot, L"widgetData");
            for (auto& [id, ww] : windows) {
                if (!ww->hwnd) continue;
                if (ww->snapSpring.animating) {
                    const auto step = ww->snapSpring.step(nowSec);
                    ww->x = static_cast<int>(step.x);
                    ww->y = static_cast<int>(step.y);
                    SetWindowPos(ww->hwnd, HWND_BOTTOM, ww->x, ww->y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                    if (step.settledNow) {
                        const SIZE px = ww->pixels();
                        const bool save = std::exchange(ww->snapSpring.commitOnSettle, false);
                        positionWidget(*ww, {step.x, step.y, step.x + px.cx, step.y + px.cy}, save);
                    } else if (step.stillAnimating) {
                        sched.anyAnimating = true;
                    }
                }
                if (ww->pressSpring.active(nowSec)) {
                    ww->dirty = true;
                    sched.anyAnimating = true;
                } else {
                    ww->pressSpring.settleIfDone(nowSec);
                }
                if (!ww->previousClock.empty()) {
                    ww->dirty = true;
                }
                if (ww->nextPaint != 0 && nowMs >= ww->nextPaint) {
                    ww->dirty = true;
                }
                if (forceRepaint) {
                    ww->dirty = true;
                }

                if (ww->dirty && wic && d2d && dw) {
                    WidgetRenderData rd;
                    if (!ww->previousClock.empty()) {
                        rd.tickMix = std::min(1.f, float(nowMs - ww->tickStarted) / 210.f);
                        rd.previousClock = ww->previousClock;
                        if (rd.tickMix < 1.f)
                            sched.anyAnimating = true;
                        else
                            ww->previousClock.clear();
                    }
                    rd.id = ww->id;
                    std::vector<TodoTarget> targets;
                    rd.todoTargets = &targets;
                    rd.kind = ww->kind;
                    rd.size = ww->size;
                    rd.material = ww->material;
                    rd.opacity = ww->opacity;
                    rd.snapshot = parsedRoot;
                    rd.config = ww->config;
                    rd.dropHover = ww->dropHover;
                    rd.hoverTarget = ww->activeHoverTarget;
                    const float hl = ww->pressSpring.highlight(nowSec);
                    rd.hoverMix = std::clamp(hl * 2.f, 0.f, 1.f);
                    rd.pressMix = std::clamp((hl - 0.5f) * 2.f, 0.f, 1.f);
                    rd.pressScale = ww->pressSpring.pressScale(nowSec);
                    if (wdRoot) rd.widgetData = namedObj(wdRoot, id.c_str());
                    GetLocalTime(&rd.now);
                    syncWidgetA11y(*ww);
                    auto focusedOpt = ww->keyboardFocused ? ww->uia.state().focusedNode() : std::nullopt;
                    const float effScale = ww->effectiveScale();
                    const SIZE px = ww->pixels();
                    if (renderCardToBitmap(wic.Get(), d2d.Get(), fonts, ww->w, ww->h, rd, sharedPixels, nullptr,
                                           effScale, focusedOpt ? &*focusedOpt : nullptr, &ww->renderCache)) {
                        ww->todoTargets = std::move(targets);
                        ww->pluginButtons =
                            ww->kind == L"plugin"
                                ? desktopPluginButtons(desktopPlugin(parsedRoot, safeField(rd.config, L"pluginId")))
                                : std::vector<ExtensionButton>{};
                        presentLayered(ww->hwnd, ww->x, ww->y, static_cast<UINT>(px.cx), static_cast<UINT>(px.cy),
                                       sharedPixels);
                    }
                    ww->dirty = false;

                    const bool hasRunningTimer = ww->timer && ww->timer.GetNamedBoolean(L"running", false);
                    const auto cadence = island::widget_interaction::widgetCadenceForKind(ww->kind, hasRunningTimer);
                    if (cadence == island::widget_interaction::WidgetCadence::SecondLive) {
                        ww->nextPaint = island::widget_interaction::nextSecondDeadlineMs(nowMs, rd.now.wMilliseconds);
                    } else if (cadence == island::widget_interaction::WidgetCadence::MinuteClock) {
                        ww->nextPaint = island::widget_interaction::nextMinuteDeadlineMs(nowMs, rd.now.wSecond,
                                                                                         rd.now.wMilliseconds);
                    } else {
                        ww->nextPaint = 0;
                    }
                }

                if (ww->dirty) sched.anyDirty = true;
                if (ww->nextPaint != 0) {
                    if (sched.nextTimerDeadlineMs == 0 || ww->nextPaint < sched.nextTimerDeadlineMs) {
                        sched.nextTimerDeadlineMs = ww->nextPaint;
                    }
                }
            }
            if (popover.visible && popover.widget) {
                if (popover.openAnim.active(nowSec)) {
                    popover.dirty = true;
                    sched.anyAnimating = true;
                } else {
                    popover.openAnim.settleIfDone(nowSec);
                }
                if (snapshotUpdated || forceRepaint) {
                    popover.rebuildLayoutAndPosition(false);
                }
                if (popover.dirty || forceRepaint) {
                    popover.render();
                }
            }
            return sched;
        };

        while (!g_stop.load(std::memory_order_acquire)) {
            const bool hcDirty = g_hcRepaintNeeded.exchange(false, std::memory_order_acq_rel);
            const auto sched = syncWidgets(hcDirty);
            const uint32_t frameIntervalMs =
                sched.anyAnimating ? queryDwmFrameIntervalMs() : island::widget_interaction::kDefaultFrameIntervalMs;
            const DWORD waitMs = island::widget_interaction::computeWaitTimeoutMs(
                {GetTickCount64(), sched.anyDirty, sched.anyAnimating, frameIntervalMs, sched.nextTimerDeadlineMs});
            if (localWake) {
                MsgWaitForMultipleObjectsEx(1, &localWake, waitMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            } else {
                Sleep(waitMs == INFINITE ? 100 : std::min<DWORD>(waitMs, 100));
            }
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    g_stop.store(true, std::memory_order_release);
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        popover.destroy();
        if (!noiseOwner.empty()) toggleNoise(noiseOwner);
        snapPreview.destroy();
        history = {};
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
        ensureI18nInitialized();
        std::wstring dir = utf8ToWide(path, len);
        if (dir.empty()) return 1;
        std::filesystem::create_directories(dir);
        static constexpr std::pair<const wchar_t*, const wchar_t*> kAll[]{
            {L"clock", L"small"},         {L"clock", L"medium"},        {L"calendar", L"small"},
            {L"calendar", L"medium"},     {L"todos", L"medium"},        {L"focus", L"small"},
            {L"music", L"medium"},        {L"system", L"medium"},       {L"note", L"medium"},
            {L"anniversary", L"medium"},  {L"weather", L"medium"},      {L"today", L"medium"},
            {L"battery", L"medium"},      {L"storage", L"medium"},      {L"worldClock", L"medium"},
            {L"launcher", L"medium"},     {L"focusStats", L"medium"},   {L"wireless", L"medium"},
            {L"schedule", L"medium"},     {L"screenTime", L"medium"},   {L"analogClock", L"small"},
            {L"activityRings", L"small"}, {L"quickDock", L"medium"},    {L"quote", L"medium"},
            {L"photoFrame", L"small"},    {L"dropzone", L"medium"},     {L"systemPro", L"medium"},
            {L"appFolder", L"small"},     {L"hydration", L"medium"},    {L"aiQuota", L"medium"},
            {L"netSpeed", L"medium"},     {L"yearProgress", L"medium"}, {L"pomodoro", L"medium"},
            {L"habitTracker", L"medium"}, {L"volumeSlider", L"small"},  {L"countdown", L"medium"},
            {L"uptime", L"medium"},       {L"waterGoal", L"medium"},    {L"shortcuts", L"medium"},
            {L"cpuTemp", L"medium"},      {L"diskSpeed", L"medium"},    {L"clipboard", L"medium"},
            {L"whiteNoise", L"medium"},   {L"daylight", L"medium"},     {L"miniCalendar", L"medium"},
        };
        for (const auto& [kind, size] : kAll) {
            for (const wchar_t* mat : {L"solidLight", L"solidDark", L"couiLight", L"couiDark"}) {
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
