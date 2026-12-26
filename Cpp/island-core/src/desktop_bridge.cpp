#include "widget_grid.h"
#include "desktop_widget_scheduler.h"
#include "desktop_widget_sync.h"
#include "desktop_render_cache.h"
#include "async_asset_cache.h"
#include "photo_render_cache.h"
#include "multimonitor_runtime_core.h"
#include "launch_target_security.h"
#include "quota_logos.h"
#include "session_lifecycle.h"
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
#include <initializer_list>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <shellapi.h>
#include <shellscalingapi.h>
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
// apple-widget-craft 2.0 统一半格网格令牌（CELL=76, GAP=12, R=38）
constexpr float kOuterRadius = 38.f;
constexpr float kRadiusControl = 12.f;
constexpr float kSpaceXS = 4.f;
constexpr float kSpaceS = 8.f;
constexpr float kSpaceM = 12.f;
constexpr float kSpaceL = 16.f;
constexpr float kSpaceXL = 24.f;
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

std::atomic<bool> g_stop{false};
island::session_lifecycle::ModalMenuLifecycle g_widgetMenuLifecycle;
std::atomic<HWND> g_activeMenuHwnd{nullptr};
std::mutex g_snapMutex;
std::string g_lastSnapshot;
std::atomic<uint64_t> g_snapVersion{0};
std::mutex g_wakeMutex;
HANDLE g_wakeEvent = nullptr;
std::atomic<uint64_t> g_photoCacheGeneration{0};

#include <roapi.h>
#pragma comment(lib, "runtimeobject.lib")

// 本模块（dotisle_desktop.dll）内 WinRT/COM 活动作用域计数与生命周期锁：
// C++/WinRT 的 factory_cache（winrt::clear_factory_cache）是本模块级全局 SLIST。
// 若多线程在各自 ~CoScopeGuard() 中并发调用 winrt::clear_factory_cache()：
//   1) factory_cache::clear() 通过 InterlockedFlushSList 一次性摘下整条 SLIST；
//   2) entry->clear() 只做一次 _InterlockedCompareExchange128({object,count})（要求 count == 0）；
//      若另一线程恰好正在 call_factory() 内（m_value.count != 0），CAS 失败并跳过 Release，
//      但该节点已被移出 SLIST，而 m_value.object 仍非空，后续 call_factory 永远走快路径、不再 push 回链表，
//      后续 clear_factory_cache() 也永远碰不到该孤儿节点；
//   3) 工厂对象上的 COM 引用本身不阻止 combase 卸载模块镜像：当进程 COM 计数归零时 Windows.Data.Json.dll
//      会被 FreeLibrary 卸载，而孤儿 m_value.object 仍指向旧镜像 vtable，下一次 JsonObject::Parse 读取
//      [vtable+0x30]（Parse 槽位）即触发 0xC0000005 / ASan access-violation。
// 使用零初始化 SRWLOCK + 活动作用域计数严格串行化“最后一个作用域退出时的 clear_factory_cache + 反初始化”
// 与“新作用域进入”的边界，仅在活跃作用域数从 1 归 0 且无任何线程处于 WinRT 调用中时才清理工厂缓存。
// 红线：本 DLL 内任何线程调用 WinRT 工厂 API 必须经由 CoScopeGuard，且不得在 guard 外持有 WinRT 对象跨调用存活。
SRWLOCK g_coLifecycleLock = SRWLOCK_INIT;
uint32_t g_activeCoScopes = 0;

// 额外兜底：进程内永久持有 Windows.Data.Json.dll 的一份加载器引用，使其镜像页不会因 combase 卸载而 unmap。
// 即使未来出现未走 CoScopeGuard 的调用，也能保证缓存工厂的 vtable 地址始终有效；不影响线程套间模型与引用计数。
void pinJsonModuleForProcessLifetime() noexcept {
    static HMODULE pinned = LoadLibraryExW(L"Windows.Data.Json.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    (void)pinned;
}

// RAII 保证 RoInitialize(RO_INIT_SINGLETHREADED) 同时初始化 COM STA 与 WinRT 运行时，
// 支持同线程嵌套（thread_local 深度计数），遇到 RPC_E_CHANGED_MODE 等已有外部 MTA 套间时
// 配对调用 RoInitialize(RO_INIT_MULTITHREADED)，退出时仅释放本守卫持有的引用计数；
// 仅当本 DLL 内最后一个活跃作用域析构时，在 g_coLifecycleLock 保护下清空 C++/WinRT 工厂缓存后再反初始化。
struct CoScopeGuard {
    enum class InitMode : uint8_t {
        None,
        Ro,
        Co,
    };

    static inline thread_local uint32_t s_depth = 0;
    static inline thread_local bool s_initialized = false;

    HRESULT hr = S_OK;
    InitMode mode = InitMode::None;
    bool outermost = false;
    bool counted = false;
    bool initialized = false;

    explicit CoScopeGuard(DWORD coinit = COINIT_APARTMENTTHREADED) noexcept {
        if (s_depth++ > 0) {
            hr = S_FALSE;
            initialized = s_initialized;
            return;
        }
        outermost = true;
        pinJsonModuleForProcessLifetime();
        AcquireSRWLockExclusive(&g_coLifecycleLock);
        hr = RoInitialize(RO_INIT_SINGLETHREADED);
        if (SUCCEEDED(hr)) {
            mode = InitMode::Ro;
        } else if (hr == RPC_E_CHANGED_MODE) {
            // 调用线程已由外部初始化为 MTA：改用 RO_INIT_MULTITHREADED 配对初始化 WinRT，
            // 退出时仅反初始化本次 RoInitialize 引用计数，绝不破坏调用方既有 MTA 套间。
            hr = RoInitialize(RO_INIT_MULTITHREADED);
            if (SUCCEEDED(hr)) {
                mode = InitMode::Ro;
            }
        } else {
            hr = CoInitializeEx(nullptr, coinit);
            if (SUCCEEDED(hr)) {
                mode = InitMode::Co;
            }
        }
        if (mode != InitMode::None) {
            ++g_activeCoScopes;
            counted = true;
            s_initialized = true;
            initialized = true;
        } else {
            s_initialized = false;
            initialized = false;
        }
        ReleaseSRWLockExclusive(&g_coLifecycleLock);
    }

    ~CoScopeGuard() noexcept {
        if (s_depth > 0) {
            --s_depth;
        }
        if (!outermost || s_depth != 0) {
            return;
        }
        s_initialized = false;
        if (mode == InitMode::None) {
            return;
        }
        AcquireSRWLockExclusive(&g_coLifecycleLock);
        bool isLastScope = false;
        if (counted && g_activeCoScopes > 0) {
            --g_activeCoScopes;
            isLastScope = (g_activeCoScopes == 0);
        }
        if (isLastScope) {
            // 此时本 DLL 内已无任何其他活跃 CoScopeGuard（所有 call_factory 调用均已结束，m_count == 0），
            // 且 g_coLifecycleLock 阻止新线程在反初始化完成前进入，可安全彻底清空 C++/WinRT 工厂缓存。
            winrt::clear_factory_cache();
        }
        if (mode == InitMode::Ro) {
            RoUninitialize();
        } else if (mode == InitMode::Co) {
            CoUninitialize();
        }
        ReleaseSRWLockExclusive(&g_coLifecycleLock);
    }

    bool ok() const noexcept {
        return initialized;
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

// Keep the size choices in sync with widgetSizeOptions in the control center.
bool supportsLargeWidget(std::wstring_view kind) {
    return kind==L"clock" || kind==L"calendar" || kind==L"weather" || kind==L"music" ||
           kind==L"system" || kind==L"systemPro" || kind==L"todos" || kind==L"note" ||
           kind==L"worldClock" || kind==L"aiQuota" || kind==L"photoFrame" || kind==L"appFolder" || kind==L"plugin";
}

void resolveWidgetSize(std::wstring_view kind, std::wstring& size) {
    if (size==L"large" || size==L"4x4" || size==L"Large") size = supportsLargeWidget(kind) ? L"large" : L"medium";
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
    return std::max(12.f, kOuterRadius - pad);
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

// apple-widget-craft 2.0 精确哑光色彩令牌（Apple Black #1C1C1E / Apple White #FFFFFF）
struct AppleTokens {
    bool light = false;
    float cardAlpha = 1.f;
    uint32_t cardBg = 0x1c1c1eu;
    uint32_t cardBgTop = 0x1c1c1eu;
    uint32_t cardBgBot = 0x1c1c1eu;
    uint32_t border = 0xffffffu;
    float borderAlpha = 0.08f;
    uint32_t textPrimary = 0xffffffu;
    uint32_t textSecondary = 0xebebf5u;
    float textSecondaryAlpha = 0.62f;
    uint32_t textTertiary = 0xebebf5u;
    float textTertiaryAlpha = 0.38f;
    uint32_t divider = 0xffffffu;
    float dividerAlpha = 0.08f;
    uint32_t trackBg = 0xffffffu;
    float trackBgAlpha = 0.12f;
    uint32_t pillBg = 0x2c2c2eu;
    float pillBgAlpha = 1.0f;
    uint32_t actionBg = 0x2c2c2eu;
    float actionBgAlpha = 1.0f;
    uint32_t sliderTrack = 0x2c2c2eu;
    uint32_t sliderFill = 0xffffffu;
    uint32_t red = kRedDark;
    uint32_t blue = kBlueDark;
    uint32_t green = kGreenDark;
    uint32_t cyan = kCyanDark;
    uint32_t pink = kPinkDark;
    uint32_t orange = kAmber;
    uint32_t purple = 0xbf5af2u;
};

struct TodoTarget {
    Box box;
    Text id;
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
};

AppleTokens tokensFor(const WidgetRenderData& d) {
    AppleTokens t;
    t.light = (d.material == L"solidLight");
    t.cardAlpha = std::clamp(d.opacity, 0.05f, 1.0f);
    if (t.light) {
        t.cardBg = 0xffffffu;
        t.cardBgTop = 0xffffffu;
        t.cardBgBot = 0xffffffu;
        t.border = 0x000000u;
        t.borderAlpha = 0.06f;
        t.textPrimary = 0x1c1c1eu;
        t.textSecondary = 0x3c3c43u;
        t.textSecondaryAlpha = 0.65f;
        t.textTertiary = 0x3c3c43u;
        t.textTertiaryAlpha = 0.40f;
        t.divider = 0x3c3c43u;
        t.dividerAlpha = 0.09f;
        t.trackBg = 0x3c3c43u;
        t.trackBgAlpha = 0.12f;
        t.pillBg = 0xf2f2f7u;
        t.pillBgAlpha = 1.0f;
        t.actionBg = 0xf2f2f7u;
        t.actionBgAlpha = 1.0f;
        t.sliderTrack = 0xe5e5eau;
        t.sliderFill = 0x1c1c1eu;
        t.red = kRedLight;
        t.blue = kBlueLight;
        t.green = kGreenLight;
        t.cyan = kCyanLight;
        t.pink = kPinkLight;
        t.orange = kOrange;
        t.purple = kPurple;
    }
    return t;
}

// AWStatus 语义色阈值映射（参考 agent-widgets AWStatus + system-pulse / ai-limits）
uint32_t awStatusColor(double pct, const AppleTokens& c, bool higherIsBad = true) {
    if (pct < 0.0) return c.textSecondary;
    if (higherIsBad) {
        if (pct >= 90.0) return c.red;
        if (pct >= 75.0) return c.orange;
        return c.green;
    }
    if (pct <= 20.0) return c.red;
    if (pct <= 40.0) return c.orange;
    return c.green;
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

// AWRing: 复刻 agent-widgets 宽厚圆头进度环（同色 20% 底轨 + 100% 亮色进度弧）
void drawProgressRing(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                      float cx, float cy, float r, float thickness, float fraction,
                      uint32_t /*trackRgb*/, float /*trackAlpha*/, uint32_t fillRgb, float topNotchDeg = 0.f) {
    auto cap = roundStroke(d2d);
    const float strokeW = std::clamp(thickness * 1.15f, 3.2f, 10.5f);
    const float usableRad = (360.f - topNotchDeg) * kPi / 180.f;
    const float startRad = -kPi * 0.5f + (topNotchDeg * 0.5f) * kPi / 180.f;

    auto strokeArc = [&](float sweep, uint32_t rgb, float alpha) {
        if (sweep <= 0.01f) return;
        if (sweep >= 2.f * kPi - 0.01f) {
            brush->SetColor(D2D1::ColorF(rgb, alpha));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush, strokeW, cap.Get());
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
            rt->DrawGeometry(geo.Get(), brush, strokeW, cap.Get());
        }
    };

    // 同色 20% 透明底轨（agent-widgets AWRing 核心特征）
    strokeArc(usableRad, fillRgb, 0.20f);
    strokeArc(usableRad * std::clamp(fraction, 0.f, 1.f), fillRgb, 1.f);
}

// AWSparkline: 复刻 agent-widgets 渐变填充面积折线图（30%->2% 垂直渐变 + 2pt 圆头线 + 末端高亮圆点）
void drawSparkline(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                   float x, float y, float w, float h, const std::vector<float>& vals, uint32_t rgb) {
    if (vals.size() < 2) return;
    ComPtr<ID2D1PathGeometry> lineGeo, areaGeo;
    ComPtr<ID2D1GeometrySink> lineSink, areaSink;
    if (FAILED(d2d->CreatePathGeometry(&lineGeo)) || FAILED(lineGeo->Open(&lineSink))) return;
    if (FAILED(d2d->CreatePathGeometry(&areaGeo)) || FAILED(areaGeo->Open(&areaSink))) return;

    auto pt = [&](size_t i) {
        float fx = x + (w - 4.f) * (static_cast<float>(i) / static_cast<float>(vals.size() - 1));
        float fy = y + h - std::clamp(vals[i], 0.06f, 0.94f) * (h - 6.f) - 3.f;
        return D2D1::Point2F(fx, fy);
    };
    auto p0 = pt(0);
    D2D1_POINT_2F pLast = p0;
    lineSink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    areaSink->BeginFigure(D2D1::Point2F(x, y + h), D2D1_FIGURE_BEGIN_FILLED);
    areaSink->AddLine(p0);
    for (size_t i = 1; i < vals.size(); ++i) {
        auto p = pt(i);
        pLast = p;
        lineSink->AddLine(p);
        areaSink->AddLine(p);
    }
    areaSink->AddLine(D2D1::Point2F(pLast.x, y + h));
    lineSink->EndFigure(D2D1_FIGURE_END_OPEN);
    areaSink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(areaSink->Close())) {
        D2D1_GRADIENT_STOP stops[]{
            {0.0f, D2D1::ColorF(rgb, 0.30f)},
            {1.0f, D2D1::ColorF(rgb, 0.01f)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        ComPtr<ID2D1LinearGradientBrush> grad;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &coll)) &&
            SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x, y + h)),
                coll.Get(), &grad))) {
            rt->FillGeometry(areaGeo.Get(), grad.Get());
        } else {
            brush->SetColor(D2D1::ColorF(rgb, 0.16f));
            rt->FillGeometry(areaGeo.Get(), brush);
        }
    }
    if (SUCCEEDED(lineSink->Close())) {
        auto cap = roundStroke(d2d);
        brush->SetColor(D2D1::ColorF(rgb, 1.f));
        rt->DrawGeometry(lineGeo.Get(), brush, 2.0f, cap.Get());
        // 末端高亮数据点（agent-widgets AWSparkline showsLastPoint）
        rt->FillEllipse(D2D1::Ellipse(pLast, 3.0f, 3.0f), brush);
    }
}

// AWBar: 复刻 agent-widgets 全圆角胶囊进度条（同色 20% 轨道 + 高饱和填充 + 可选白色均速刻度线）
void drawRangeBar(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                  float x, float y, float w, float h, float startFrac, float endFrac,
                  const AppleTokens& tk, uint32_t fillRgb, float paceMark = -1.f) {
    const float barH = std::max(h, 5.f);
    const float r = barH * 0.5f;
    brush->SetColor(D2D1::ColorF(fillRgb, tk.light ? 0.16f : 0.20f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + barH), r, r), brush);
    float s = std::clamp(startFrac, 0.f, 1.f);
    float e = std::clamp(endFrac, s, 1.f);
    if (e > s) {
        float fillW = std::max(barH, w * (e - s));
        float fx = std::min(x + w - fillW, x + w * s);
        brush->SetColor(D2D1::ColorF(fillRgb, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(fx, y, fx + fillW, y + barH), r, r), brush);
    }
    if (paceMark >= 0.f && paceMark <= 1.f) {
        const float mx = x + w * paceMark;
        brush->SetColor(D2D1::ColorF(tk.light ? 0x141416u : 0xffffffu, 0.85f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(mx - 1.f, y - 2.f, mx + 1.f, y + barH + 2.f), 1.f, 1.f), brush);
    }
}

// AWStatus 语义圆点图标（绿勾 / 橙叹号 / 红叉，色彩与形状双重编码）
void drawAWStatusDot(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                     float cx, float cy, float r, uint32_t rgb, int kind, const AppleTokens& c) {
    auto cap = roundStroke(d2d);
    const uint32_t ink = c.light ? 0xffffffu : 0x141416u;
    brush->SetColor(D2D1::ColorF(rgb, 1.f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush);
    brush->SetColor(D2D1::ColorF(ink, 1.f));
    if (kind == 0) { // ok: 对勾
        rt->DrawLine(D2D1::Point2F(cx - r * 0.42f, cy), D2D1::Point2F(cx - r * 0.10f, cy + r * 0.36f), brush, 1.5f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - r * 0.10f, cy + r * 0.36f), D2D1::Point2F(cx + r * 0.44f, cy - r * 0.32f), brush, 1.5f, cap.Get());
    } else if (kind == 1) { // warning: 叹号
        rt->DrawLine(D2D1::Point2F(cx, cy - r * 0.42f), D2D1::Point2F(cx, cy + r * 0.10f), brush, 1.6f, cap.Get());
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + r * 0.42f), 1.0f, 1.0f), brush);
    } else { // critical: 叉号
        rt->DrawLine(D2D1::Point2F(cx - r * 0.34f, cy - r * 0.34f), D2D1::Point2F(cx + r * 0.34f, cy + r * 0.34f), brush, 1.5f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.34f, cy - r * 0.34f), D2D1::Point2F(cx - r * 0.34f, cy + r * 0.34f), brush, 1.5f, cap.Get());
    }
}

// AWBarChart: 复刻 agent-widgets 圆角柱状图（未高亮 35% 透明，高亮 100% 实色）
void drawAWBarChart(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                    float x, float y, float w, float h, const std::vector<float>& vals, int highlightIdx, uint32_t rgb) {
    if (vals.empty() || w <= 4.f || h <= 4.f) return;
    const size_t n = vals.size();
    const float slot = w / static_cast<float>(n);
    const float barW = std::max(2.f, slot * 0.62f);
    for (size_t i = 0; i < n; ++i) {
        const float frac = std::clamp(vals[i], 0.08f, 1.f);
        const float bh = std::max(4.f, h * frac);
        const float bx = x + static_cast<float>(i) * slot + (slot - barW) * 0.5f;
        const bool hi = (static_cast<int>(i) == highlightIdx);
        brush->SetColor(D2D1::ColorF(rgb, hi ? 1.f : 0.35f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, y + h - bh, bx + barW, y + h), 3.f, 3.f), brush);
    }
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
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.86f, cy + r * 0.05f, cx - r * 0.44f, cy + r * 0.72f), 2.2f, 2.2f), brush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + r * 0.44f, cy + r * 0.05f, cx + r * 0.86f, cy + r * 0.72f), 2.2f, 2.2f), brush);
    } else if (name == L"mouse") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.48f, cy - r * 0.76f, cx + r * 0.48f, cy + r * 0.76f), r * 0.48f, r * 0.48f), brush, 1.6f);
        rt->DrawLine(D2D1::Point2F(cx, cy - r * 0.44f), D2D1::Point2F(cx, cy - r * 0.12f), brush, 1.8f, cap.Get());
    } else if (name == L"keyboard") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.88f, cy - r * 0.48f, cx + r * 0.88f, cy + r * 0.48f), 2.5f, 2.5f), brush, 1.5f);
        for (int col = -2; col <= 2; ++col) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + col * r * 0.28f, cy - r * 0.14f), 1.1f, 1.1f), brush);
        }
        rt->DrawLine(D2D1::Point2F(cx - r * 0.42f, cy + r * 0.18f), D2D1::Point2F(cx + r * 0.42f, cy + r * 0.18f), brush, 1.5f, cap.Get());
    } else if (name == L"laptop") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.72f, cy - r * 0.54f, cx + r * 0.72f, cy + r * 0.34f), 2.f, 2.f), brush, 1.5f);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.90f, cy + r * 0.56f), D2D1::Point2F(cx + r * 0.90f, cy + r * 0.56f), brush, 1.8f, cap.Get());
    } else if (name == L"cloud" || name == L"rain") {
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.34f, cy + r * 0.08f), r * 0.38f, r * 0.34f), brush);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.32f, cy + r * 0.12f), r * 0.34f, r * 0.30f), brush);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.02f, cy - r * 0.18f), r * 0.42f, r * 0.38f), brush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.58f, cy + r * 0.04f, cx + r * 0.58f, cy + r * 0.42f), r * 0.18f, r * 0.18f), brush);
        if (name == L"rain") {
            for (int i = -1; i <= 1; ++i) {
                float rx = cx + i * r * 0.36f;
                rt->DrawLine(D2D1::Point2F(rx, cy + r * 0.56f), D2D1::Point2F(rx - r * 0.12f, cy + r * 0.88f), brush, 1.5f, cap.Get());
            }
        }
    } else if (name == L"moon") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx + r * 0.18f, cy - r * 0.72f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx - r * 0.78f, cy - r * 0.56f),
                D2D1::Point2F(cx - r * 0.76f, cy + r * 0.76f), D2D1::Point2F(cx + r * 0.56f, cy + r * 0.58f)));
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx - r * 0.18f, cy + r * 0.52f),
                D2D1::Point2F(cx - r * 0.24f, cy - r * 0.34f), D2D1::Point2F(cx + r * 0.18f, cy - r * 0.72f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"heart") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx, cy + r * 0.76f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx - r * 0.95f, cy + r * 0.18f),
                D2D1::Point2F(cx - r * 0.82f, cy - r * 0.78f), D2D1::Point2F(cx, cy - r * 0.22f)));
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(cx + r * 0.82f, cy - r * 0.78f),
                D2D1::Point2F(cx + r * 0.95f, cy + r * 0.18f), D2D1::Point2F(cx, cy + r * 0.76f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"flag") {
        rt->DrawLine(D2D1::Point2F(cx - r * 0.42f, cy - r * 0.75f), D2D1::Point2F(cx - r * 0.42f, cy + r * 0.75f), brush, 1.8f, cap.Get());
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
        rt->DrawLine(D2D1::Point2F(cx, cy - r * 0.78f), D2D1::Point2F(cx + r * 0.50f, cy - r * 0.34f), brush, 1.6f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.50f, cy - r * 0.34f), D2D1::Point2F(cx - r * 0.46f, cy + r * 0.36f), brush, 1.6f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx, cy + r * 0.78f), D2D1::Point2F(cx + r * 0.50f, cy + r * 0.34f), brush, 1.6f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.50f, cy + r * 0.34f), D2D1::Point2F(cx - r * 0.46f, cy - r * 0.36f), brush, 1.6f, cap.Get());
    } else if (name == L"spark") {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx, cy - r * 0.85f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + r * 0.85f, cy)));
            s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy), D2D1::Point2F(cx, cy + r * 0.85f)));
            s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy), D2D1::Point2F(cx - r * 0.85f, cy)));
            s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy), D2D1::Point2F(cx, cy - r * 0.85f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"clipboard") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.62f, cy - r * 0.54f, cx + r * 0.62f, cy + r * 0.78f), 2.5f, 2.5f), brush, 1.5f);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.30f, cy - r * 0.74f, cx + r * 0.30f, cy - r * 0.38f), 2.f, 2.f), brush);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.30f, cy + r * 0.06f), D2D1::Point2F(cx + r * 0.30f, cy + r * 0.06f), brush, 1.4f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - r * 0.30f, cy + r * 0.36f), D2D1::Point2F(cx + r * 0.16f, cy + r * 0.36f), brush, 1.4f, cap.Get());
    } else if (name == L"photo") {
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.82f, cy - r * 0.64f, cx + r * 0.82f, cy + r * 0.64f), 3.f, 3.f), brush, 1.5f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.36f, cy - r * 0.24f), r * 0.14f, r * 0.14f), brush);
        rt->DrawLine(D2D1::Point2F(cx - r * 0.56f, cy + r * 0.44f), D2D1::Point2F(cx - r * 0.04f, cy - r * 0.04f), brush, 1.5f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - r * 0.04f, cy - r * 0.04f), D2D1::Point2F(cx + r * 0.26f, cy + r * 0.22f), brush, 1.5f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.16f, cy + r * 0.14f), D2D1::Point2F(cx + r * 0.54f, cy - r * 0.16f), brush, 1.5f, cap.Get());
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
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - g - b * 2, cy - g - b * 2, cx - g, cy - g), 2.f, 2.f), brush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + g, cy - g - b * 2, cx + g + b * 2, cy - g), 2.f, 2.f), brush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - g - b * 2, cy + g, cx - g, cy + g + b * 2), 2.f, 2.f), brush);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + g, cy + g, cx + g + b * 2, cy + g + b * 2), 2.f, 2.f), brush);
    } else if (name == L"check") {
        rt->DrawLine(D2D1::Point2F(cx - r * 0.54f, cy + r * 0.04f), D2D1::Point2F(cx - r * 0.12f, cy + r * 0.48f), brush, 2.0f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - r * 0.12f, cy + r * 0.48f), D2D1::Point2F(cx + r * 0.58f, cy - r * 0.44f), brush, 2.0f, cap.Get());
    } else if (name == L"arrowDown" || name == L"arrowUp") {
        float dir = (name == L"arrowDown") ? 1.f : -1.f;
        rt->DrawLine(D2D1::Point2F(cx, cy - r * 0.65f * dir), D2D1::Point2F(cx, cy + r * 0.62f * dir), brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx - r * 0.42f, cy + r * 0.22f * dir), D2D1::Point2F(cx, cy + r * 0.65f * dir), brush, 1.7f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx + r * 0.42f, cy + r * 0.22f * dir), D2D1::Point2F(cx, cy + r * 0.65f * dir), brush, 1.7f, cap.Get());
    } else {
        // 默认耳机/设备圆点
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.62f, r * 0.62f), brush, 1.6f);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r * 0.22f, r * 0.22f), brush);
    }
}

const wchar_t* deviceGlyphForName(std::wstring_view name) {
    std::wstring low(name);
    std::ranges::transform(low, low.begin(), [](wchar_t ch) { return std::towlower(ch); });
    if (low.find(L"airpod") != std::wstring::npos || low.find(L"bud") != std::wstring::npos ||
        low.find(L"head") != std::wstring::npos || low.find(L"ear") != std::wstring::npos ||
        low.find(L"耳机") != std::wstring::npos || low.find(L"音频") != std::wstring::npos) return L"headphones";
    if (low.find(L"mouse") != std::wstring::npos || low.find(L"master") != std::wstring::npos ||
        low.find(L"鼠标") != std::wstring::npos) return L"mouse";
    if (low.find(L"key") != std::wstring::npos || low.find(L"hhkb") != std::wstring::npos ||
        low.find(L"键盘") != std::wstring::npos) return L"keyboard";
    if (low.find(L"book") != std::wstring::npos || low.find(L"laptop") != std::wstring::npos ||
        low.find(L"pc") != std::wstring::npos || low.find(L"本机") != std::wstring::npos) return L"laptop";
    return L"dev";
}

void drawDashedRoundedRect(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                           const D2D1_RECT_F& rect, float r, uint32_t rgb, float alpha, float strokeW = 1.4f) {
    ComPtr<ID2D1StrokeStyle> dashStyle;
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 10.f, D2D1_DASH_STYLE_DASH, 0.f);
    d2d->CreateStrokeStyle(sp, nullptr, 0, &dashStyle);
    brush->SetColor(D2D1::ColorF(rgb, alpha));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, r, r), brush, strokeW, dashStyle.Get());
}

// 温度热力开放弧形仪表（含三角函数精准落点指示球）
void drawThermalArc(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                    float cx, float cy, float r, float thickness, float fraction,
                    const AppleTokens& tk, uint32_t fillRgb) {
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
void drawHorizonWave(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                     float x, float y, float w, float h, float sunFrac, const AppleTokens& tk) {
    const float hy = y + h * 0.58f;
    const float amp = h * 0.36f;
    drawDivider(rt, brush, x, x + w, hy, tk);
    auto cap = roundStroke(d2d);
    constexpr int kSteps = 32;
    auto waveY = [&](float t) {
        return hy - std::sin(t * 2.f * kPi - kPi * 0.5f) * amp;
    };
    for (int i = 0; i < kSteps; ++i) {
        float t0 = static_cast<float>(i) / static_cast<float>(kSteps);
        float t1 = static_cast<float>(i + 1) / static_cast<float>(kSteps);
        float x0 = x + w * t0, y0 = waveY(t0);
        float x1 = x + w * t1, y1 = waveY(t1);
        bool above = (y0 + y1) * 0.5f <= hy;
        brush->SetColor(D2D1::ColorF(above ? kAmber : tk.textSecondary, above ? 1.f : tk.textSecondaryAlpha * 0.45f));
        rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush, above ? 2.2f : 1.4f, cap.Get());
    }
    float sf = std::clamp(sunFrac, 0.08f, 0.92f);
    float sx = x + w * sf;
    float sy = waveY(sf);
    bool isDay = sy <= hy;
    uint32_t dotCol = isDay ? kAmber : tk.blue;
    brush->SetColor(D2D1::ColorF(dotCol, 0.24f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), 7.5f, 7.5f), brush);
    brush->SetColor(D2D1::ColorF(dotCol, 1.f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), 3.8f, 3.8f), brush);
}

// 迷你模拟表盘（世界时钟昼夜双色表盘）
void drawMiniAnalogDial(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                        float cx, float cy, float r, int hour, int minute, bool isDay, const AppleTokens& tk) {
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
                     D2D1::Point2F(cx + std::sin(a) * (r - 2.5f - len), cy - std::cos(a) * (r - 2.5f - len)),
                     brush, (i % 3 == 0) ? 1.4f : 1.0f, cap.Get());
    }
    float hAng = ((hour % 12) + minute / 60.f) * kPi / 6.f;
    float mAng = minute * kPi / 30.f;
    brush->SetColor(D2D1::ColorF(handRgb, 1.f));
    rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + std::sin(hAng) * r * 0.50f, cy - std::cos(hAng) * r * 0.50f), brush, 2.2f, cap.Get());
    rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + std::sin(mAng) * r * 0.76f, cy - std::cos(mAng) * r * 0.76f), brush, 1.5f, cap.Get());
    brush->SetColor(D2D1::ColorF(tk.red, 1.f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.2f, 2.2f), brush);
}

struct BundledFontStore {
    std::mutex mu;
    ComPtr<IDWriteFactory> dw;
    ComPtr<IDWriteFontCollection1> customFonts;
    bool initialized = false;
    bool hasNotoSC = false;
    bool hasGoogleSans = false;
    std::unordered_map<
        desktop_cache::TextFormatCacheKey,
        ComPtr<IDWriteTextFormat>,
        desktop_cache::TextFormatCacheKeyHash> formats;

    static BundledFontStore& shared() {
        static auto* instance = new BundledFontStore();
        return *instance;
    }

    static ComPtr<IDWriteFontCollection1> loadBundledFonts(IDWriteFactory* factory, bool& outNoto, bool& outGoogle) {
        outNoto = false;
        outGoogle = false;
        ComPtr<IDWriteFactory3> dw3;
        if (!factory || FAILED(factory->QueryInterface(IID_PPV_ARGS(&dw3)))) return nullptr;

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

    void ensureInitializedLocked() {
        if (initialized) return;
        DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dw.GetAddressOf()));
        if (dw) {
            customFonts = loadBundledFonts(dw.Get(), hasNotoSC, hasGoogleSans);
        }
        initialized = true;
    }

    IDWriteFactory* factory() {
        std::lock_guard lk(mu);
        ensureInitializedLocked();
        return dw.Get();
    }

    ComPtr<IDWriteTextFormat> getClockFont(float size) {
        const auto key = desktop_cache::makeTextFormatKey(
            size,
            static_cast<std::uint32_t>(DWRITE_FONT_WEIGHT_NORMAL),
            static_cast<std::uint32_t>(DWRITE_TEXT_ALIGNMENT_CENTER),
            false,
            false,
            true);
        std::lock_guard lk(mu);
        ensureInitializedLocked();
        if (!dw) return nullptr;
        if (auto it = formats.find(key); it != formats.end()) {
            return it->second;
        }
        ComPtr<IDWriteTextFormat> fmt;
        if (SUCCEEDED(dw->CreateTextFormat(L"Consolas",nullptr,DWRITE_FONT_WEIGHT_NORMAL,DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL,size,L"en-US",&fmt))) {
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (formats.size() >= desktop_cache::kMaxTextFormatCacheEntries) {
                formats.clear();
            }
            formats.emplace(key, fmt);
        }
        return fmt;
    }

    ComPtr<IDWriteTextFormat> getFormat(float size, DWRITE_FONT_WEIGHT weight,
                                        DWRITE_TEXT_ALIGNMENT align,
                                        bool wrap, bool numericHero) {
        const auto key = desktop_cache::makeTextFormatKey(
            size,
            static_cast<std::uint32_t>(weight),
            static_cast<std::uint32_t>(align),
            wrap,
            numericHero,
            false);
        std::lock_guard lk(mu);
        ensureInitializedLocked();
        if (!dw) return nullptr;
        if (auto it = formats.find(key); it != formats.end()) {
            return it->second;
        }
        ComPtr<IDWriteTextFormat> fmt;
        const auto adjusted = std::min(weight,DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (customFonts && numericHero && hasGoogleSans) {
            dw->CreateTextFormat(L"Google Sans Flex",customFonts.Get(),adjusted,DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL,size,L"en-US",&fmt);
        } else if (customFonts && hasNotoSC) {
            ComPtr<IDWriteFactory6> factory6;
            ComPtr<IDWriteTextFormat3> variable;
            DWRITE_FONT_AXIS_VALUE axis{DWRITE_FONT_AXIS_TAG_WEIGHT,weight>=500 ? 560.f : 420.f};
            if (SUCCEEDED(dw->QueryInterface(IID_PPV_ARGS(&factory6))) &&
                SUCCEEDED(factory6->CreateTextFormat(L"Noto Sans SC",customFonts.Get(),&axis,1,size,L"zh-CN",&variable))) {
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
            if (formats.size() >= desktop_cache::kMaxTextFormatCacheEntries) {
                formats.clear();
            }
            formats.emplace(key, fmt);
        }
        return fmt;
    }
};

struct TextKit {
    IDWriteFactory* dw = nullptr;
    BundledFontStore* store = nullptr;

    TextKit() : store(&BundledFontStore::shared()) {
        dw = store->factory();
    }

    explicit TextKit(IDWriteFactory* /*factory*/) : TextKit() {}

    ComPtr<IDWriteTextFormat> clockFont(float size) const {
        return store ? store->getClockFont(size) : nullptr;
    }

    ComPtr<IDWriteTextFormat> make(float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                                   DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                                   bool wrap = false, bool numericHero = false) const {
        return store ? store->getFormat(size, weight, align, wrap, numericHero) : nullptr;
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

// macOS WidgetKit 顶栏（DESIGN-TOKENS fontCaption: 11pt Medium + 1.2pt tracking，自动过滤冗余词）
void drawTrackedCaption(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
                        std::wstring_view text, D2D1_RECT_F rc, uint32_t rgb, float alpha,
                        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, float tracking = 1.2f) {
    if (!tk.dw || text.empty() || rc.right <= rc.left) return;
    auto fmt = tk.make(11.f, DWRITE_FONT_WEIGHT_MEDIUM, align);
    if (!fmt) return;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(tk.dw->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()),
                                       fmt.Get(), std::max(1.f, rc.right - rc.left),
                                       std::max(14.f, rc.bottom - rc.top), &layout))) {
        drawText(rt, brush, fmt.Get(), text, rc, rgb, alpha);
        return;
    }
    ComPtr<IDWriteTextLayout1> layout1;
    if (SUCCEEDED(layout.As(&layout1))) {
        layout1->SetCharacterSpacing(0.f, tracking, 0.f, DWRITE_TEXT_RANGE{0, static_cast<UINT32>(text.size())});
    }
    brush->SetColor(D2D1::ColorF(rgb, alpha));
    rt->DrawTextLayout(D2D1::Point2F(rc.left, rc.top), layout.Get(), brush,
                       D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
}

void drawAWHeader(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
                  float x, float y, float w, std::wstring_view glyph, std::wstring_view title,
                  std::wstring_view rightMeta, const AppleTokens& c, uint32_t iconRgb = 0xffffffffu) {
    float tx = x;
    if (!glyph.empty()) {
        const uint32_t gcol = (iconRgb == 0xffffffffu) ? c.textSecondary : iconRgb;
        const float galpha = (iconRgb == 0xffffffffu) ? c.textSecondaryAlpha : 1.f;
        drawGlyph(d2d, rt, brush, glyph, x + 6.f, y + 8.f, 12.f, gcol, galpha);
        tx += 16.f;
    }
    const bool suppressMeta = rightMeta.empty() || rightMeta == L"实时" || rightMeta == L"等待同步";
    const float metaW = suppressMeta ? 0.f : std::min(w * 0.42f, 92.f);
    drawTrackedCaption(rt, brush, tk, title, D2D1::RectF(tx, y, x + w - metaW, y + 16.f), c.textSecondary, c.textSecondaryAlpha);
    if (!suppressMeta) {
        auto fMeta = tk.make(11.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
        drawText(rt, brush, fMeta.Get(), rightMeta, D2D1::RectF(x + w - metaW, y, x + w, y + 16.f), c.textTertiary, c.textTertiaryAlpha);
    }
}

// macOS WidgetKit 自适应交互按钮（1:1 对标 Theme.swift + DrinkButton: radius 10pt + 微底 + 1px 描边）
void drawMacWidgetButton(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
                         float x, float y, float w, float h, std::wstring_view label,
                         uint32_t accentRgb, const AppleTokens& c, bool muted = false) {
    const float r = std::min(h * 0.5f, kRadiusControl);
    const D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
    const uint32_t fillRgb = muted ? c.textPrimary : accentRgb;
    const float fillAlpha = muted ? 0.12f : (c.light ? 0.12f : 0.16f);
    const float strokeAlpha = muted ? 0.25f : 0.35f;
    brush->SetColor(D2D1::ColorF(fillRgb, fillAlpha));
    rt->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), brush);
    brush->SetColor(D2D1::ColorF(fillRgb, strokeAlpha));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f), r, r), brush, 1.0f);
    auto fmt = tk.make(13.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    drawText(rt, brush, fmt.Get(), label, D2D1::RectF(x + kSpaceXS, y, x + w - kSpaceXS, y + h), muted ? c.textPrimary : accentRgb, 1.f);
}

// macOS WidgetKit .redacted(reason: .placeholder) 风格内容骨架占位条（杜绝空状态长文案与提示语）
void drawRedactedBar(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                     float x, float y, float w, float h, const AppleTokens& c) {
    brush->SetColor(D2D1::ColorF(c.textPrimary, c.light ? 0.08f : 0.12f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), h * 0.5f, h * 0.5f), brush);
}

void drawPill(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
              float x, float y, float w, float h, std::wstring_view label,
              uint32_t bgRgb, float bgAlpha, uint32_t fgRgb, float fgAlpha = 1.f, float fontSize = 11.f) {
    const float r = std::min(h * 0.5f, 10.f);
    brush->SetColor(D2D1::ColorF(bgRgb, bgAlpha));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), brush);
    auto fmt = tk.make(fontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    drawText(rt, brush, fmt.Get(), label, D2D1::RectF(x + 4.f, y, x + w - 4.f, y + h), fgRgb, fgAlpha);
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
void drawInlineRuns(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
                    float x, float y, float maxW, float lineH, std::initializer_list<InlineRun> runs) {
    if (!tk.dw || maxW <= 0.f) return;
    ComPtr<IDWriteTypography> tnumTypo;
    if (SUCCEEDED(tk.dw->CreateTypography(&tnumTypo))) {
        tnumTypo->AddFontFeature(DWRITE_FONT_FEATURE{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
        tnumTypo->AddFontFeature(DWRITE_FONT_FEATURE{DWRITE_FONT_FEATURE_TAG_CASE_SENSITIVE_FORMS, 1});
    }
    float curX = x;
    for (const auto& run : runs) {
        if (!run.fmt || run.text.empty() || curX >= x + maxW) continue;
        ComPtr<IDWriteTextLayout> layout;
        const float availW = std::max(1.f, (x + maxW) - curX);
        if (FAILED(tk.dw->CreateTextLayout(run.text.data(), static_cast<UINT32>(run.text.size()),
                                           run.fmt, availW, lineH, &layout))) continue;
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

// apple-widget-craft 2.0 Rule 3：主数字 700 Bold（tnum+case）+ 40% 缩放弱化中文单位（500 Medium，text2）
void drawHeroWithUnit(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
                      float x, float y, float maxW, float numSize,
                      std::wstring_view numStr, std::wstring_view unitStr, const AppleTokens& c,
                      uint32_t numRgb = 0xffffffffu) {
    const float unitSize = std::max(11.f, numSize * 0.40f);
    const float lineH = numSize * 1.22f;
    const float dy = (numSize - unitSize) * 0.56f;
    auto fNum = tk.make(numSize, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fUnit = tk.make(unitSize, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
    const uint32_t fg = (numRgb == 0xffffffffu) ? c.textPrimary : numRgb;
    drawInlineRuns(rt, brush, tk, x, y, maxW, lineH, {
        {numStr, fNum.Get(), fg, 1.f, 0.f, 2.f, true},
        {unitStr, fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 0.f, false},
    });
}

// 40% 缩放弱化中文时长单位（如 14天 06时 42分，margin-left: 2px; margin-right: 7px）
void drawDurationCn(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
                    float x, float y, float maxW, float numSize, int64_t totalMinutes, const AppleTokens& c) {
    const float unitSize = std::max(11.f, numSize * 0.40f);
    const float lineH = numSize * 1.22f;
    const float dy = (numSize - unitSize) * 0.56f;
    auto fNum = tk.make(numSize, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    auto fUnit = tk.make(unitSize, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
    if (totalMinutes < 0) {
        drawInlineRuns(rt, brush, tk, x, y, maxW, lineH, {{L"—", fNum.Get(), c.textPrimary, 1.f, 0.f, 0.f, true}});
        return;
    }
    const int64_t days = totalMinutes / 1440;
    const int64_t hours = (totalMinutes / 60) % 24;
    const int64_t mins = totalMinutes % 60;
    if (days > 0) {
        auto dStr = std::to_wstring(days);
        auto hStr = std::format(L"{:02}", hours);
        auto mStr = std::format(L"{:02}", mins);
        drawInlineRuns(rt, brush, tk, x, y, maxW, lineH, {
            {dStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
            {L"天", fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 7.f, false},
            {hStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
            {L"时", fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 7.f, false},
            {mStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
            {L"分", fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 0.f, false},
        });
    } else if (hours > 0) {
        auto hStr = std::to_wstring(hours);
        auto mStr = std::format(L"{:02}", mins);
        drawInlineRuns(rt, brush, tk, x, y, maxW, lineH, {
            {hStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
            {L"时", fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 7.f, false},
            {mStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
            {L"分", fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 0.f, false},
        });
    } else {
        auto mStr = std::to_wstring(mins);
        drawInlineRuns(rt, brush, tk, x, y, maxW, lineH, {
            {mStr, fNum.Get(), c.textPrimary, 1.f, 0.f, 2.f, true},
            {L"分", fUnit.Get(), c.textSecondary, c.textSecondaryAlpha, dy, 0.f, false},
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

bool cityLocalTime(View city, SYSTEMTIME& local) {
    static const std::map<Text,Text> zones{{L"北京",L"China Standard Time"},{L"东京",L"Tokyo Standard Time"},
        {L"伦敦",L"GMT Standard Time"},{L"纽约",L"Eastern Standard Time"},{L"悉尼",L"AUS Eastern Standard Time"}};
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    if (city==L"UTC") { local = utc; return true; }
    auto it = zones.find(Text(city));
    if (it == zones.end()) return false;
    static const auto installed = [] {
        std::map<Text,DYNAMIC_TIME_ZONE_INFORMATION> result;
        DYNAMIC_TIME_ZONE_INFORMATION zone{};
        for (DWORD i=0; EnumDynamicTimeZoneInformation(i,&zone)==ERROR_SUCCESS; ++i) result[zone.TimeZoneKeyName]=zone;
        return result;
    }();
    auto found = installed.find(it->second);
    if (found==installed.end()) return false;
    auto zone = found->second;
    return SystemTimeToTzSpecificLocalTimeEx(&zone,&utc,&local) != FALSE;
}

Text cityClock(View city) {
    SYSTEMTIME local{};
    return cityLocalTime(city, local) ? formatTimeHM(local) : L"—";
}

int parseClockMinutes(View hm, int fallback) {
    int hh = 0, mm = 0;
    if (swscanf_s(std::wstring(hm).c_str(), L"%d:%d", &hh, &mm) == 2) return hh * 60 + mm;
    return fallback;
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
thread_local std::array<std::vector<float>,5> history;

namespace {

struct PhotoAsyncService {
    std::mutex catalogMu;
    island::async_cache::PhotoFolderCatalogCache catalog{16, 60'000ULL};
    island::photo_cache::PhotoValidationTracker validationTracker{island::photo_cache::kDefaultValidationTtlMs};
    island::photo_cache::PhotoLastGoodFrameCache lastGoodFrames{island::photo_cache::kDefaultLastGoodEntries};
    island::async_cache::AsyncAssetLoader<
        island::async_cache::PhotoRequestKey,
        island::async_cache::DecodedPhotoFrame,
        island::async_cache::PhotoRequestKeyHash> loader;

    // 独立后台校验线程：按 10s TTL 异步核验已缓存相册源文件是否被修改/删除，彻底避免渲染线程同步磁盘 stat。
    struct ValidationJob {
        island::async_cache::PhotoRequestKey key;
        std::wstring sourcePath;
        std::uint64_t sourceSize = 0;
        std::uint64_t sourceMtime = 0;
    };
    std::mutex valMu;
    std::condition_variable valCv;
    std::deque<ValidationJob> valQueue;
    std::thread valWorker;
    bool valStopped = false;

    PhotoAsyncService()
        : loader(
              island::async_cache::AsyncLoaderConfig{
                  /*maxCacheEntries=*/16,
                  /*maxCacheBytes=*/32u * 1024u * 1024u,
                  /*maxQueueDepth=*/16,
                  /*maxNegativeEntries=*/64,
                  /*failureCooldownMs=*/15'000ULL,
              },
              [this](const island::async_cache::PhotoRequestKey& key) { return loadPhotoOnWorker(key); },
              [](const island::async_cache::DecodedPhotoFrame& f) { return f.valid(); },
              [](const island::async_cache::DecodedPhotoFrame& f) { return f.byteSize(); },
              [this](const island::async_cache::PhotoRequestKey& key) {
                  validationTracker.markFresh(key, GetTickCount64());
                  g_photoCacheGeneration.fetch_add(1, std::memory_order_release);
                  std::lock_guard wlk(g_wakeMutex);
                  if (g_wakeEvent) SetEvent(g_wakeEvent);
              },
              []() {
                  (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
              },
              []() {
                  CoUninitialize();
              }) {}

    ~PhotoAsyncService() {
        shutdown();
    }

    static bool checkSourceStillCurrentDisk(const std::wstring& sourcePath,
                                            std::uint64_t sourceSize,
                                            std::uint64_t sourceMtime) noexcept {
        if (sourcePath.empty()) return false;
        std::error_code ec;
        if (!std::filesystem::exists(sourcePath, ec) || ec) return false;
        const auto size = static_cast<std::uint64_t>(std::filesystem::file_size(sourcePath, ec));
        if (ec || size != sourceSize) return false;
        const auto mtime = std::filesystem::last_write_time(sourcePath, ec);
        if (ec) return false;
        return static_cast<std::uint64_t>(mtime.time_since_epoch().count()) == sourceMtime;
    }

    void scheduleBackgroundValidation(const island::async_cache::PhotoRequestKey& key,
                                      const island::async_cache::DecodedPhotoFrame& photo,
                                      std::uint64_t nowMs) {
        if (!validationTracker.tryBeginValidation(key, nowMs)) return;
        std::lock_guard lk(valMu);
        if (valStopped) {
            validationTracker.finishValidation(key, true, nowMs);
            return;
        }
        if (!valWorker.joinable()) {
            valWorker = std::thread([this]() { validationWorkerLoop(); });
        }
        if (valQueue.size() < 32u) {
            valQueue.push_back(ValidationJob{key, photo.sourcePath, photo.sourceSize, photo.sourceMtime});
            valCv.notify_one();
        } else {
            validationTracker.finishValidation(key, true, nowMs);
        }
    }

    void validationWorkerLoop() {
        for (;;) {
            ValidationJob job{};
            {
                std::unique_lock lk(valMu);
                valCv.wait(lk, [this]() { return valStopped || !valQueue.empty(); });
                if (valStopped) break;
                job = std::move(valQueue.front());
                valQueue.pop_front();
            }
            bool current = false;
            try {
                current = checkSourceStillCurrentDisk(job.sourcePath, job.sourceSize, job.sourceMtime);
            } catch (...) {
                current = false;
            }
            const std::uint64_t nowMs = GetTickCount64();
            validationTracker.finishValidation(job.key, current, nowMs);
            if (!current) {
                loader.invalidate(job.key);
                {
                    std::lock_guard lk(catalogMu);
                    catalog.erase(job.key.folder);
                }
                loader.tryGetOrEnqueue(job.key, nowMs);
                g_photoCacheGeneration.fetch_add(1, std::memory_order_release);
                std::lock_guard wlk(g_wakeMutex);
                if (g_wakeEvent) SetEvent(g_wakeEvent);
            }
        }
    }

    void stopValidationWorker() noexcept {
        std::thread toJoin;
        {
            std::lock_guard lk(valMu);
            valStopped = true;
            valQueue.clear();
            toJoin = std::move(valWorker);
        }
        valCv.notify_all();
        if (toJoin.joinable()) {
            try {
                toJoin.join();
            } catch (...) {}
        }
    }

    std::optional<island::async_cache::DecodedPhotoFrame> loadPhotoOnWorker(
        const island::async_cache::PhotoRequestKey& key) {
        if (key.folder.empty() || key.targetW == 0 || key.targetH == 0) return std::nullopt;
        const uint64_t nowMs = GetTickCount64();
        std::vector<std::wstring> files;
        {
            std::lock_guard lk(catalogMu);
            if (auto cached = catalog.getValid(key.folder, nowMs)) {
                files = std::move(*cached);
            }
        }
        auto scanFolder = [&]() {
            files.clear();
            std::error_code ec;
            for (std::filesystem::directory_iterator it(Path(key.folder), ec), end;
                 !ec && it != end && files.size() < 512;
                 it.increment(ec)) {
                auto ext = it->path().extension().wstring();
                if (island::async_cache::isSupportedPhotoExtension(ext)) {
                    files.push_back(it->path().wstring());
                }
            }
        };
        if (files.empty()) {
            scanFolder();
            if (files.empty()) return std::nullopt;
            std::lock_guard lk(catalogMu);
            catalog.put(key.folder, files, nowMs);
        }
        std::wstring filePath = files[key.minuteBucket % files.size()];
        {
            std::error_code existsEc;
            if (!std::filesystem::exists(filePath, existsEc) || existsEc) {
                {
                    std::lock_guard lk(catalogMu);
                    catalog.erase(key.folder);
                }
                scanFolder();
                if (files.empty()) return std::nullopt;
                {
                    std::lock_guard lk(catalogMu);
                    catalog.put(key.folder, files, GetTickCount64());
                }
                filePath = files[key.minuteBucket % files.size()];
            }
        }
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICFormatConverter> converter;
        UINT width = 0, height = 0;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateDecoderFromFilename(filePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)) ||
            FAILED(frame->GetSize(&width, &height)) || !width || !height) {
            return std::nullopt;
        }
        const float w = static_cast<float>(key.targetW);
        const float h = static_cast<float>(key.targetH);
        const float scale = std::max(w / static_cast<float>(width), h / static_cast<float>(height));
        const float dw = static_cast<float>(width) * scale;
        const float dh = static_cast<float>(height) * scale;
        if (std::max(dw, dh) > 4096.f) return std::nullopt;
        const UINT scaledW = std::max<UINT>(1u, static_cast<UINT>(dw * 2.f));
        const UINT scaledH = std::max<UINT>(1u, static_cast<UINT>(dh * 2.f));
        if (scaledW > island::async_cache::kMaxDecodedImageDim || scaledH > island::async_cache::kMaxDecodedImageDim) {
            return std::nullopt;
        }
        if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(frame.Get(), scaledW, scaledH, WICBitmapInterpolationModeLinear)) ||
            FAILED(factory->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
            return std::nullopt;
        }
        island::async_cache::DecodedPhotoFrame out;
        out.image.width = scaledW;
        out.image.height = scaledH;
        const UINT stride = scaledW * 4u;
        const size_t totalBytes = static_cast<size_t>(stride) * static_cast<size_t>(scaledH);
        if (totalBytes > island::async_cache::kMaxDecodedImageBytes) return std::nullopt;
        out.image.pixels.resize(totalBytes);
        if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(totalBytes), out.image.pixels.data()))) {
            return std::nullopt;
        }
        out.drawWidth = dw;
        out.drawHeight = dh;
        out.sourcePath = filePath;
        std::error_code metaEc;
        out.sourceSize = static_cast<std::uint64_t>(std::filesystem::file_size(filePath, metaEc));
        if (metaEc) out.sourceSize = 0;
        const auto mtime = std::filesystem::last_write_time(filePath, metaEc);
        out.sourceMtime = metaEc ? 0 : static_cast<std::uint64_t>(mtime.time_since_epoch().count());
        return out.valid() ? std::optional<island::async_cache::DecodedPhotoFrame>(std::move(out)) : std::nullopt;
    }

    void restart() {
        stopValidationWorker();
        {
            std::lock_guard lk(valMu);
            valStopped = false;
        }
        validationTracker.clear();
        lastGoodFrames.clear();
        {
            std::lock_guard lk(catalogMu);
            catalog.clear();
        }
        loader.restart();
    }

    void shutdown() noexcept {
        stopValidationWorker();
        loader.shutdown();
        validationTracker.clear();
        lastGoodFrames.clear();
        std::lock_guard lk(catalogMu);
        catalog.clear();
    }
};

PhotoAsyncService& photoAsyncService() {
    static PhotoAsyncService svc;
    return svc;
}

} // namespace

struct PhotoRenderSurfaceCache {
    island::photo_cache::PhotoBitmapCache<ComPtr<ID2D1Bitmap>> bitmaps{island::photo_cache::kDefaultBitmapCacheEntries};
    std::uint64_t deviceEpoch = 0;

    void clear() noexcept {
        bitmaps.clear();
    }
};

bool paintPhoto(ID2D1RenderTarget* rt, const Text& folder, float w, float h,
                PhotoRenderSurfaceCache* surfaceCache = nullptr) {
    if (!rt || folder.empty() || w <= 0.f || h <= 0.f) return false;
    auto& svc = photoAsyncService();
    svc.loader.ensureRunning();
    const uint64_t nowMs = GetTickCount64();
    island::async_cache::PhotoRequestKey key{
        folder,
        static_cast<uint32_t>(std::max(1L, std::lround(w))),
        static_cast<uint32_t>(std::max(1L, std::lround(h))),
        nowMs / 60000ULL,
    };
    // 实况渲染线程严格非阻塞：零磁盘 stat、零 waitFor(800) 同步等待。
    const auto lookup = svc.loader.tryGetOrEnqueue(key, nowMs);
    std::optional<island::async_cache::DecodedPhotoFrame> frameToDraw;
    if (lookup.status == island::async_cache::AsyncLookupStatus::Ready &&
        lookup.value.has_value() && lookup.value->valid()) {
        frameToDraw = lookup.value;
        svc.lastGoodFrames.put(folder, *lookup.value);
        svc.scheduleBackgroundValidation(key, *lookup.value, nowMs);
    } else if (lookup.status == island::async_cache::AsyncLookupStatus::Pending) {
        // 后台解码进行中：保留上一帧平滑过渡，解码完成后由 onReady 异步唤醒重绘。
        frameToDraw = svc.lastGoodFrames.get(folder);
    } else {
        // 失败冷却（目录为空或全部图片损坏）：诚实清除旧帧并回退至“相册待配置”。
        svc.lastGoodFrames.erase(folder);
    }

    if (!frameToDraw.has_value() || !frameToDraw->valid()) {
        return false;
    }
    const auto& photo = *frameToDraw;
    ComPtr<ID2D1Bitmap> image;
    island::photo_cache::PhotoBitmapCacheKey bmpKey{};
    const bool useCache = (surfaceCache != nullptr && !photo.sourcePath.empty());
    if (useCache) {
        surfaceCache->bitmaps.onDeviceReset(surfaceCache->deviceEpoch);
        bmpKey = island::photo_cache::PhotoBitmapCacheKey{
            photo.sourcePath,
            photo.sourceSize,
            photo.sourceMtime,
            surfaceCache->deviceEpoch,
        };
        if (auto* cached = surfaceCache->bitmaps.find(bmpKey); cached && *cached) {
            image = *cached;
        }
    }
    if (!image) {
        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(rt->CreateBitmap(
                D2D1::SizeU(photo.image.width, photo.image.height),
                photo.image.pixels.data(),
                photo.image.width * 4u,
                props,
                &image)) || !image) {
            return false;
        }
        if (useCache) {
            surfaceCache->bitmaps.put(bmpKey, image);
        }
    }
    const float dw = photo.drawWidth;
    const float dh = photo.drawHeight;
    rt->DrawBitmap(image.Get(), D2D1::RectF((w - dw) / 2.f, (h - dh) / 2.f, (w + dw) / 2.f, (h + dh) / 2.f));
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
                        const TextKit& tk, float w, float h, const WidgetRenderData& d, const AppleTokens& c,
                        PhotoRenderSurfaceCache* photoSurfaceCache = nullptr) {
    const bool isWide = (w >= 260.f);
    const bool isTall = (h >= 260.f);
    const bool isSmall = (!isWide && !isTall);
    constexpr float pad = surface_layout::cardInset;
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
    auto fCenterWhisp = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);

    const auto sys = namedObj(d.snapshot,L"systemMetrics");
    auto title = [&](View fallback) {
        auto text = safeField(d.config,L"title");
        return text.empty() ? Text(fallback) : text;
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
    auto monthGrid = [&](float x, float top, float width, float bottom, bool compact) {
        const int first = firstWeekdayOfMonth(d.now.wYear,d.now.wMonth);
        const int days = daysInMonth(d.now.wYear,d.now.wMonth);
        const int rows = (first+days+6)/7;
        const surface_layout::Axis columns{width,0,0,0};
        const surface_layout::Axis lines{bottom-top,0,0,0};
        const float radius = compact ? 8.2f : 14.f;
        auto label = tk.make(compact ? 10.f : 13.f,DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_TEXT_ALIGNMENT_CENTER);
        auto number = tk.make(compact ? 10.5f : 16.f,DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_TEXT_ALIGNMENT_CENTER,false,true);
        constexpr const wchar_t* week[]{L"日",L"一",L"二",L"三",L"四",L"五",L"六"};
        for (int col=0; col<7; ++col) {
            const auto track = columns.span(7,col);
            const float left = x+track.start, right = left+track.length;
            const bool weekend = col==0 || col==6;
            drawText(rt,brush,label.Get(),week[col],D2D1::RectF(left,top-22,right,top-2),c.textSecondary,c.textSecondaryAlpha);
            for (int row=0; row<rows; ++row) {
                const int day = row*7+col-first+1;
                if (day<1 || day>days) continue;
                const auto line = lines.span(rows,row);
                const float cy = top+line.start+line.length*.5f;
                const bool today = day==d.now.wDay;
                if (today) {
                    brush->SetColor(D2D1::ColorF(c.red));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F((left+right)*.5f,cy),radius,radius),brush);
                }
                drawText(rt,brush,number.Get(),std::to_wstring(day),D2D1::RectF(left,cy-10,right,cy+10),
                         today ? 0xffffffu : c.textPrimary,weekend && !today ? .56f : 1.f);
            }
        }
    };
    // #01 时钟 (apple-widget-craft 2.0): 顶部居中日期 + 纪念碑级 72px Bold tnum+case 大时钟，零多余副标题
    if (k == L"clock") {
        auto date = std::format(L"{}月{}日  {}", d.now.wMonth, d.now.wDay, weekdayCn(d.now.wDayOfWeek));
        if (isTall) {
            auto timeFont = tk.make(64.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, fCenterWhisp.Get(), date, D2D1::RectF(pad, 20.f, w - pad, 38.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, timeFont.Get(), formatTimeHM(d.now), D2D1::RectF(pad, 44.f, w - pad, 126.f), c.textPrimary);
            drawRangeBar(rt, brush, pad + 24.f, 136.f, w - 2.f * (pad + 24.f), 4.f, 0.f, d.now.wSecond / 60.f, c, c.red);
            monthGrid(pad, 174.f, w - 2.f * pad, h - pad, true);
        } else if (isWide) {
            auto dateFmt = tk.make(13.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            auto timeFont = tk.make(72.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, dateFmt.Get(), date, D2D1::RectF(pad, 22.f, w - pad, 42.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, timeFont.Get(), formatTimeHM(d.now), D2D1::RectF(pad, 48.f, w - pad, 140.f), c.textPrimary);
        } else {
            auto timeFont = tk.make(46.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, fCenterWhisp.Get(), date, D2D1::RectF(pad, 24.f, w - pad, 44.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, timeFont.Get(), formatTimeHM(d.now), D2D1::RectF(pad, 52.f, w - pad, 114.f), c.textPrimary);
            drawRangeBar(rt, brush, pad + 12.f, 128.f, w - 2.f * (pad + 12.f), 4.f, 0.f, d.now.wSecond / 60.f, c, c.red);
        }
        return;
    }
    // #19 模拟表盘 (apple-widget-craft 2.0): 60 精细刻度 + 12/3/6/9 数字 + 橙色 #FF9F0A 秒针
    if (k == L"analogClock") {
        const float side = isSmall ? w : 164.f;
        drawSquircleTicks(d2d, rt, brush, 0.f, 0.f, side, 0, 60, c.textPrimary, c.textSecondary, c.textSecondaryAlpha * 0.65f);
        const float cx = side * 0.5f, cy = side * 0.5f, r = side * 0.34f;
        auto fDial = tk.make(11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
        const float nr = side * 0.32f;
        drawText(rt, brush, fDial.Get(), L"12", D2D1::RectF(cx - 12.f, cy - nr - 7.f, cx + 12.f, cy - nr + 7.f), c.textPrimary);
        drawText(rt, brush, fDial.Get(), L"3", D2D1::RectF(cx + nr - 8.f, cy - 7.f, cx + nr + 8.f, cy + 7.f), c.textPrimary);
        drawText(rt, brush, fDial.Get(), L"6", D2D1::RectF(cx - 10.f, cy + nr - 7.f, cx + 10.f, cy + nr + 7.f), c.textPrimary);
        drawText(rt, brush, fDial.Get(), L"9", D2D1::RectF(cx - nr - 8.f, cy - 7.f, cx - nr + 8.f, cy + 7.f), c.textPrimary);
        const float hAng = ((d.now.wHour % 12) + d.now.wMinute / 60.f) * kPi / 6.f;
        const float mAng = (d.now.wMinute + d.now.wSecond / 60.f) * kPi / 30.f;
        const float sAng = d.now.wSecond * kPi / 30.f;
        auto cap = roundStroke(d2d);
        brush->SetColor(D2D1::ColorF(c.textPrimary, 1.f));
        rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + std::sin(hAng) * r * 0.56f, cy - std::cos(hAng) * r * 0.56f), brush, 3.6f, cap.Get());
        rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + std::sin(mAng) * r * 0.86f, cy - std::cos(mAng) * r * 0.86f), brush, 2.4f, cap.Get());
        brush->SetColor(D2D1::ColorF(kAmber, 1.f));
        rt->DrawLine(D2D1::Point2F(cx - std::sin(sAng) * r * 0.22f, cy + std::cos(sAng) * r * 0.22f),
                     D2D1::Point2F(cx + std::sin(sAng) * r * 0.94f, cy - std::cos(sAng) * r * 0.94f), brush, 1.4f, cap.Get());
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.2f, 3.2f), brush);
        if (isWide) {
            drawText(rt, brush, fWhisper.Get(), L"模拟表盘", D2D1::RectF(178.f, 28.f, w - pad, 44.f), kAmber);
            drawText(rt, brush, fHeroImpact.Get(), formatTimeHM(d.now), D2D1::RectF(176.f, 46.f, w - pad, 108.f), c.textPrimary);
            wchar_t dt[32]{};
            swprintf_s(dt, L"%u月%u日 %ls", d.now.wMonth, d.now.wDay, weekdayCn(d.now.wDayOfWeek).c_str());
            drawText(rt, brush, fSub.Get(), dt, D2D1::RectF(178.f, 114.f, w - pad, 136.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }

    if (k == L"calendar" || (k == L"miniCalendar" && isTall)) {
        const auto month = std::format(L"{}月",d.now.wMonth);
        if (isTall) {
            auto heading = tk.make(23,DWRITE_FONT_WEIGHT_SEMI_BOLD);
            drawText(rt,brush,heading.Get(),month,D2D1::RectF(pad,14,w-100,48),c.red);
            drawText(rt,brush,fNumR.Get(),std::to_wstring(d.now.wYear),D2D1::RectF(w-100,15,w-pad,47),c.textSecondary,c.textSecondaryAlpha);
            monthGrid(12,80,w-24,h-57,false);
            drawDivider(rt,brush,pad,w-pad,h-49,c);
            drawText(rt,brush,fSub.Get(),nextTask(d),D2D1::RectF(pad,h-41,w-pad,h-13),c.textPrimary);
        } else {
            const float right = isWide ? 148.f : w-pad;
            auto day = tk.make(57,DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_TEXT_ALIGNMENT_LEADING,false,true);
            drawText(rt,brush,fTitle.Get(),month+L"  "+weekdayCn(d.now.wDayOfWeek),D2D1::RectF(pad,15,right,37),c.red);
            drawText(rt,brush,day.Get(),std::to_wstring(d.now.wDay),D2D1::RectF(pad-2,38,right,109),c.textPrimary);
            drawText(rt,brush,fSub.Get(),nextTask(d),D2D1::RectF(pad,120,right,146),c.textSecondary,c.textSecondaryAlpha);
            if (isWide) monthGrid(158,39,w-170,h-13,true);
        }
        return;
    }
    // 4. weather & daylight —— 拆分独立原型：天气双栏温幅条 / 日照双裁切地平线正弦波
    if (k == L"weather" || k == L"daylight") {
        auto data = d.widgetData;
        auto city = safeField(d.config,L"city");
        if (city.empty()) city = safeField(namedObj(d.snapshot,L"settings"),L"WeatherCity");
        auto global = namedObj(d.snapshot,L"weather");
        if (!data && (city.empty() || safeField(global,L"city")==city)) data = global;
        city = safeField(data,L"city",city);
        if (!data || !data.HasKey(L"temperature")) {
            drawText(rt, brush, fTitle.Get(), city.empty() ? (k == L"daylight" ? L"日照轨迹" : L"天气") : city,
                     D2D1::RectF(pad, 18.f, w - 52.f, 38.f), c.textPrimary);
            drawGlyph(d2d,rt,brush,k==L"daylight" ? L"sun" : L"cloud",w*.5f,h*.5f,isTall ? 72.f : 38.f,c.blue,.8f);
            drawText(rt, brush, fSub.Get(), city.empty() ? L"待配置城市" : safeField(data, L"error", L"正在同步天气"),
                     D2D1::RectF(pad, h - 34.f, w - pad, h - 14.f), c.textSecondary, c.textSecondaryAlpha);
            return;
        }
        auto rise = field(data,L"sunrise",L"—"), set = field(data,L"sunset",L"—");
        Text stale = data.GetNamedBoolean(L"stale", false) ? L" · 缓存" : L"";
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
            drawText(rt, brush, fTitle.Get(), title(city.empty() ? L"日照轨迹" : city + stale),
                     D2D1::RectF(pad, 16.f, w - 86.f, 36.f), c.textPrimary);
            drawPill(rt, brush, tk, w - pad - 54.f, 16.f, 54.f, 22.f, isDay ? L"白昼" : L"夜间",
                     isDay ? kAmber : c.blue, 0.18f, isDay ? kAmber : c.blue, 1.f, 11.f);
            drawHorizonWave(d2d, rt, brush, pad, 46.f, w - pad * 2.f, 70.f, sunFrac, c);
            drawText(rt, brush, fWhisper.Get(), L"日出 " + rise, D2D1::RectF(pad, h - 32.f, w * 0.5f, h - 14.f),
                     c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fWhisperR.Get(), L"日落 " + set, D2D1::RectF(w * 0.5f, h - 32.f, w - pad, h - 14.f),
                     c.textSecondary, c.textSecondaryAlpha);
            return;
        }
        const int wCode = static_cast<int>(reading(data, L"code"));
        static const std::map<int, Text> conditions{{0, L"晴"}, {3, L"多云"}, {45, L"雾"}, {61, L"雨"}, {71, L"雪"}, {80, L"阵雨"}, {95, L"雷雨"}};
        auto codeIt = conditions.find(wCode);
        Text condText = (codeIt == conditions.end()) ? L"多云" : codeIt->second;
        const wchar_t* wGlyph = (wCode == 0) ? L"sun" : (wCode >= 61 ? L"rain" : L"cloud");
        const uint32_t glyphCol = (wCode == 0) ? kAmber : (wCode >= 61 ? c.blue : c.cyan);
        const double temp = reading(data, L"temperature");
        const bool hasRange = data.HasKey(L"low") && data.HasKey(L"high");
        const double lo = reading(data,L"low",temp), hi = reading(data,L"high",temp);
        const float tempPos = static_cast<float>(std::clamp((temp-lo)/std::max(1.,hi-lo),0.,1.));
        const Text tempNum = std::format(L"{:.0f}°",temp);
        if (isTall) {
            drawText(rt,brush,fTitle.Get(),city.empty() ? L"天气" : city+stale,D2D1::RectF(pad,16,w-pad,39),c.textPrimary);
            auto hero = tk.make(68,DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_TEXT_ALIGNMENT_LEADING,false,true);
            drawText(rt,brush,hero.Get(),tempNum,D2D1::RectF(pad,43,w-92,130),c.textPrimary);
            drawGlyph(d2d,rt,brush,wGlyph,w-56,81,51,glyphCol);
            drawText(rt,brush,fTitle.Get(),condText,D2D1::RectF(pad,132,w-pad,158),c.textPrimary);
            if (hasRange) {
                drawRangeBar(rt,brush,pad,174,w-2*pad,7,0,tempPos,c,glyphCol);
                drawText(rt,brush,fSub.Get(),std::format(L"最低 {:.0f}°",lo),D2D1::RectF(pad,190,w/2,212),c.textSecondary,c.textSecondaryAlpha);
                drawText(rt,brush,fWhisperR.Get(),std::format(L"最高 {:.0f}°",hi),D2D1::RectF(w/2,190,w-pad,212),c.textSecondary,c.textSecondaryAlpha);
            }
            drawDivider(rt,brush,pad,w-pad,231,c);
            drawText(rt,brush,fSub.Get(),L"日出",D2D1::RectF(pad,246,w/2,266),c.textSecondary,c.textSecondaryAlpha);
            drawText(rt,brush,fSub.Get(),L"日落",D2D1::RectF(w/2,246,w-pad,266),c.textSecondary,c.textSecondaryAlpha);
            auto hour = tk.make(26,DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_TEXT_ALIGNMENT_LEADING,false,true);
            drawText(rt,brush,hour.Get(),rise,D2D1::RectF(pad,272,w/2,310),c.textPrimary);
            drawText(rt,brush,hour.Get(),set,D2D1::RectF(w/2,272,w-pad,310),c.textPrimary);
            return;
        }
        if (isSmall) {
            drawText(rt, brush, fTitle.Get(), city.empty() ? L"天气" : city + stale, D2D1::RectF(pad, 16.f, w - 48.f, 36.f), c.textPrimary);
            drawGlyph(d2d, rt, brush, wGlyph, w - pad - 14.f, 26.f, 22.f, glyphCol);
            auto hero = tk.make(46,DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_TEXT_ALIGNMENT_LEADING,false,true);
            drawText(rt,brush,hero.Get(),tempNum,D2D1::RectF(pad,38,w-pad,94),c.textPrimary);
            drawText(rt,brush,fTitle.Get(),condText,D2D1::RectF(pad,99,w-pad,121),c.textPrimary);
            if (hasRange) drawText(rt,brush,fWhisper.Get(),std::format(L"最高 {:.0f}°  最低 {:.0f}°",hi,lo),
                D2D1::RectF(pad,122,w-pad,146),c.textSecondary,c.textSecondaryAlpha);
        } else {
            drawText(rt, brush, fTitle.Get(), city.empty() ? L"天气" : city + stale, D2D1::RectF(pad, 16.f, 184.f, 36.f), c.textPrimary);
            drawText(rt,brush,fHeroImpact.Get(),tempNum,D2D1::RectF(pad,40,190,100),c.textPrimary);
            drawText(rt,brush,fSub.Get(),hasRange ? std::format(L"{} · 最低 {:.0f}° / 最高 {:.0f}°",condText,lo,hi) : condText,
                D2D1::RectF(pad,108,198,128),c.textSecondary,c.textSecondaryAlpha);
            if (hasRange) drawRangeBar(rt,brush,pad,134,164,5,0,tempPos,c,glyphCol);
            // 右栏：矢量气象图标 + 日出/日落时间
            const float rx = 204.f;
            brush->SetColor(D2D1::ColorF(glyphCol, 0.14f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rx + 56.f, 48.f), 26.f, 26.f), brush);
            drawGlyph(d2d, rt, brush, wGlyph, rx + 56.f, 48.f, 26.f, glyphCol);
            drawDivider(rt, brush, rx, w - pad, 86.f, c);
            drawText(rt, brush, fWhisper.Get(), L"日出", D2D1::RectF(rx, 96.f, rx + 42.f, 114.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fNumR.Get(), rise, D2D1::RectF(rx + 42.f, 94.f, w - pad, 114.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(), L"日落", D2D1::RectF(rx, 122.f, rx + 42.f, 140.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fNumR.Get(), set, D2D1::RectF(rx + 42.f, 120.f, w - pad, 140.f), c.textPrimary);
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
        if (isTall) {
            const auto center = D2D1::Point2F(w*.5f,88);
            for (float radius : {68.f,54.f,40.f}) {
                brush->SetColor(D2D1::ColorF(c.red,.1f));
                rt->FillEllipse(D2D1::Ellipse(center,radius,radius),brush);
            }
            drawGlyph(d2d,rt,brush,L"note",center.x,center.y,38,c.red);
            auto heading = tk.make(20,DWRITE_FONT_WEIGHT_SEMI_BOLD,DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt,brush,heading.Get(),track,D2D1::RectF(pad,164,w-pad,194),c.textPrimary);
            drawText(rt,brush,fCenterWhisp.Get(),artist,D2D1::RectF(pad,194,w-pad,216),c.textSecondary,c.textSecondaryAlpha);
            drawRangeBar(rt,brush,pad,232,w-2*pad,4,0,float(progress),c,c.red);
            auto timeFont = tk.clockFont(13);
            auto time = [](double seconds) {
                const int v = static_cast<int>(std::clamp(seconds,0.,359999.));
                return std::format(L"{:02}:{:02}",v/60,v%60);
            };
            if (duration>0) {
                drawText(rt,brush,timeFont.Get(),time(duration*progress),D2D1::RectF(pad,242,pad+46,262),c.textSecondary);
                drawText(rt,brush,timeFont.Get(),time(duration),D2D1::RectF(w-pad-46,242,w-pad,262),c.textSecondary);
            }
            if (m) {
                const float cx = w*.5f;
                drawGlyph(d2d,rt,brush,playing ? L"pause" : L"play",cx,291,24,c.textPrimary);
                drawText(rt,brush,heading.Get(),L"‹‹",D2D1::RectF(cx-92,268,cx-44,314),c.textPrimary);
                drawText(rt,brush,heading.Get(),L"››",D2D1::RectF(cx+44,268,cx+92,314),c.textPrimary);
            }
            return;
        }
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

    // 6. system —— 1:1 对标 agent-widgets system-pulse（小卡 2x2 状态环 / 中卡 4 环一字排开 / 大卡 4 环 + 渐变面积折线图 + 状态圆点明细行）
    if (k == L"system") {
        struct Metric { View name, key; const wchar_t* glyph; bool higherBad; };
        const Metric items[]{
            {L"CPU", L"cpuPercent", L"cpu", true},
            {L"内存", L"memoryPercent", L"ram", true},
            {L"GPU", L"gpuPercent", L"gpu", true},
            {L"磁盘", L"diskPercent", L"disk", true},
        };
        drawAWHeader(d2d, rt, brush, tk, pad, 14.f, w - 2.f * pad, L"cpu", title(L"SYSTEM"), isSmall ? L"" : L"实时", c);
        if (isSmall) {
            // 小卡 2x2 紧凑状态环（对标 system-pulse.jpg 左侧小卡）
            const surface_layout::Axis cols{w, pad, pad, 12.f};
            const surface_layout::Axis rows{h, 36.f, 10.f, 6.f};
            auto fNumS = tk.make(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            auto fLblS = tk.make(9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
            for (unsigned i = 0; i < 4; ++i) {
                const auto col = cols.span(2, i % 2);
                const auto row = rows.span(2, i / 2);
                const float cx = col.start + col.length * 0.5f;
                const float cy = row.start + 22.f;
                const double val = reading(sys, items[i].key);
                const uint32_t colRgb = awStatusColor(val, c, items[i].higherBad);
                drawProgressRing(d2d, rt, brush, cx, cy, 18.f, 3.8f, std::max(0.f, float(val / 100.0)), c.trackBg, c.trackBgAlpha, colRgb);
                const auto numStr = val < 0 ? Text(L"—") : std::format(L"{:.0f}", val);
                drawText(rt, brush, fNumS.Get(), numStr, D2D1::RectF(cx - 20.f, cy - 9.f, cx + 20.f, cy + 9.f), c.textPrimary);
                drawText(rt, brush, fLblS.Get(), items[i].name, D2D1::RectF(col.start, cy + 21.f, col.start + col.length, cy + 35.f), c.textSecondary, c.textSecondaryAlpha);
            }
            return;
        }
        // 中卡 & 大卡顶部：一字排开 4 枚大号状态环（对标 system-pulse.jpg 中卡与大卡）
        const surface_layout::Axis cols{w, pad, pad, 10.f};
        auto fPctM = tk.make(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
        auto fLblM = tk.make(10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        const float ringCy = isTall ? 78.f : 76.f;
        const float ringR = isTall ? 26.f : 25.f;
        for (unsigned i = 0; i < 4; ++i) {
            const auto col = cols.span(4, i);
            const float cx = col.start + col.length * 0.5f;
            const double val = reading(sys, items[i].key);
            const uint32_t colRgb = awStatusColor(val, c, items[i].higherBad);
            drawProgressRing(d2d, rt, brush, cx, ringCy, ringR, 5.2f, std::max(0.f, float(val / 100.0)), c.trackBg, c.trackBgAlpha, colRgb);
            if (val >= 75.0) {
                drawAWStatusDot(d2d, rt, brush, cx, ringCy, 9.5f, colRgb, val >= 90.0 ? 2 : 1, c);
            } else {
                drawGlyph(d2d, rt, brush, items[i].glyph, cx, ringCy, 16.f, c.textSecondary, 0.85f);
            }
            const auto numStr = val < 0 ? Text(L"—") : std::format(L"{:.0f}%", val);
            drawText(rt, brush, fPctM.Get(), numStr, D2D1::RectF(col.start, ringCy + ringR + 8.f, col.start + col.length, ringCy + ringR + 26.f), c.textPrimary);
            drawText(rt, brush, fLblM.Get(), items[i].name, D2D1::RectF(col.start, ringCy + ringR + 26.f, col.start + col.length, ringCy + ringR + 40.f), c.textSecondary, c.textSecondaryAlpha);
        }
        if (isTall) {
            // 大卡中段：CPU 趋势渐变面积折线图（对标 system-pulse.jpg 右侧大卡）
            auto fSec = tk.make(10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
            drawText(rt, brush, fSec.Get(), L"CPU 近期趋势", D2D1::RectF(pad, 152.f, w - pad, 168.f), c.textSecondary, c.textSecondaryAlpha);
            if (history[0].size() >= 2) {
                drawSparkline(d2d, rt, brush, pad, 170.f, w - 2.f * pad, 44.f, history[0], c.blue);
            } else {
                const double cpuV = std::max(0.0, reading(sys, L"cpuPercent", 0.0));
                drawRangeBar(rt, brush, pad, 188.f, w - 2.f * pad, 6.f, 0.f, float(cpuV / 100.0), c, c.blue);
            }
            // 大卡底段：4 行 AWStatus 圆点明细列表
            const auto memGb = reading(sys, L"memoryUsedGiB");
            for (unsigned i = 0; i < 4; ++i) {
                const float ry = 226.f + i * 26.f;
                const double val = reading(sys, items[i].key);
                const uint32_t colRgb = awStatusColor(val, c, items[i].higherBad);
                const int stKind = val >= 90.0 ? 2 : (val >= 75.0 ? 1 : 0);
                drawAWStatusDot(d2d, rt, brush, pad + 7.f, ry + 11.f, 6.5f, colRgb, stKind, c);
                drawText(rt, brush, fSub.Get(), items[i].name, D2D1::RectF(pad + 22.f, ry, 150.f, ry + 22.f), c.textPrimary);
                Text rightVal = val < 0 ? Text(L"—") : std::format(L"{:.0f}%", val);
                if (i == 1 && memGb >= 0.0) rightVal += std::format(L" · {:.1f} GiB", memGb);
                drawText(rt, brush, fNumR.Get(), rightVal, D2D1::RectF(150.f, ry, w - pad, ry + 22.f), c.textPrimary);
            }
        }
        return;
    }
    // 7. systemPro —— 性能探针 Pro（AWHeader + AWStatus 圆点 + 渐变面积折线图）
    if (k == L"systemPro") {
        drawAWHeader(d2d, rt, brush, tk, pad, 14.f, w - 2.f * pad, L"cpu", title(L"性能探针 PRO"), isSmall ? L"" : L"实时", c);
        struct Row { const wchar_t* glyph; const wchar_t* name; View key; Text val; uint32_t col; };
        auto gb = reading(sys, L"memoryUsedGiB");
        const Row rows[]{
            {L"cpu", L"CPU", L"cpuPercent", percent(L"cpuPercent"), c.blue},
            {L"ram", L"内存", L"memoryPercent", gb < 0 ? percent(L"memoryPercent") : std::format(L"{:.1f} GiB", gb), c.green},
            {L"gpu", L"GPU", L"gpuPercent", percent(L"gpuPercent"), c.purple},
        };
        for (int i = 0; i < 3; ++i) {
            float ry = 42.f + i * (isTall ? 96.f : 39.f);
            if (i > 0) drawDivider(rt, brush, pad, w - pad, ry - 4.f, c);
            const double v = reading(sys, rows[i].key);
            const uint32_t dotCol = awStatusColor(v, c, true);
            drawAWStatusDot(d2d, rt, brush, pad + 7.f, ry + 13.f, 6.f, dotCol, v >= 90.0 ? 2 : (v >= 75.0 ? 1 : 0), c);
            drawText(rt, brush, fSub.Get(), rows[i].name, D2D1::RectF(pad + 20.f, ry + 4.f, 128.f, ry + 24.f), c.textPrimary);
            if (isTall && history[i].size() < 2) {
                drawRangeBar(rt, brush, pad, ry + 49.f, w - 2.f * pad, 6.f, 0.f, float(std::max(0.0, v) / 100.0), c, rows[i].col);
            } else if (isTall) {
                drawSparkline(d2d, rt, brush, pad, ry + 32.f, w - 2.f * pad, 48.f, history[i], rows[i].col);
            } else if (isWide) {
                drawSparkline(d2d, rt, brush, 134.f, ry + 1.f, 108.f, 26.f, history[i], rows[i].col);
            }
            drawText(rt, brush, fNumR.Get(), rows[i].val, D2D1::RectF(w - 92.f, ry + 4.f, w - pad, ry + 24.f), c.textPrimary);
        }
        return;
    }

    // #04 focus (蓝环) & #30 pomodoro (36 刻度径向表盘 + 4 红会话圆点) —— 彻底反克隆区分
    if (k == L"focus" || k == L"pomodoro") {
        const bool tomato = k == L"pomodoro";
        const auto color = tomato ? c.red : c.blue;
        auto timer = activeTimer(d.snapshot);
        const int minutes = static_cast<int>(reading(d.config, L"minutes", 25));
        const Text clock = safeField(timer, L"clock", std::format(L"{:02}:00", minutes));
        const bool running = timer && timer.GetNamedBoolean(L"running", false);
        const float progress = static_cast<float>(std::clamp(reading(timer, L"progress", 0.), 0., 1.));
        const auto action = running ? L"暂停" : timer ? L"继续" : L"开始";
        const float cx = isSmall ? w * 0.5f : 82.f;
        const float cy = isSmall ? 68.f : 82.f;
        const float radius = isSmall ? 39.f : 52.f;

        if (tomato) {
            // #30 极简番茄钟：36 刻度径向表盘
            auto cap = roundStroke(d2d);
            const int activeTicks = static_cast<int>(std::round(progress * 36.f));
            for (int i = 0; i < 36; ++i) {
                const float ang = -kPi * 0.5f + (static_cast<float>(i) / 36.f) * 2.f * kPi;
                const bool major = (i % 9 == 0);
                const float rOut = radius;
                const float rIn = radius - (major ? 9.f : 5.5f);
                const bool lit = (i < activeTicks) || (activeTicks == 0 && major);
                brush->SetColor(D2D1::ColorF(lit ? c.red : c.textSecondary, lit ? 1.f : 0.30f));
                rt->DrawLine(D2D1::Point2F(cx + std::cos(ang) * rIn, cy + std::sin(ang) * rIn),
                             D2D1::Point2F(cx + std::cos(ang) * rOut, cy + std::sin(ang) * rOut),
                             brush, major ? 2.2f : 1.4f, cap.Get());
            }
            if (!isSmall) {
                // 右侧 4 枚红色会话圆点
                const int round = static_cast<int>(std::clamp(reading(timer, L"round", 1.), 1., 4.));
                for (int rIdx = 0; rIdx < 4; ++rIdx) {
                    brush->SetColor(D2D1::ColorF(rIdx < round ? c.red : c.trackBg, rIdx < round ? 1.f : 0.45f));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(172.f + static_cast<float>(rIdx) * 14.f, 34.f), 4.f, 4.f), brush);
                }
            }
        } else {
            // #04 专注计时：苹果蓝宽厚圆环
            drawProgressRing(d2d, rt, brush, cx, cy, radius, isSmall ? 6.f : 7.5f, progress, c.trackBg, c.trackBgAlpha, color);
        }

        const float digit = std::min(isSmall ? 14.5f : 19.f, (radius * 2.f - 22.f) / std::max<size_t>(1, clock.size()));
        auto font = tk.clockFont(digit / .58f);
        rt->PushAxisAlignedClip(D2D1::RectF(cx - radius, cy - digit, cx + radius, cy + digit), D2D1_ANTIALIAS_MODE_ALIASED);
        surface_layout::clockDigits(clock, d.previousClock, d.tickMix, cx - digit * clock.size() / 2.f, digit, 1.38f * digit,
            [&](View glyph, float x, float dy, float alpha) {
                drawText(rt, brush, font.Get(), glyph, D2D1::RectF(x, cy + dy - digit, x + digit, cy + dy + digit), c.textPrimary, alpha);
            });
        rt->PopAxisAlignedClip();
        if (!isSmall) {
            auto fState = tk.make(16.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
            drawText(rt, brush, fState.Get(), tomato ? title(L"极简番茄钟") : title(L"专注计时"),
                     D2D1::RectF(166.f, tomato ? 48.f : 36.f, w - pad, tomato ? 70.f : 58.f), c.textPrimary);
            const auto status = timer ? safeField(timer, L"subtitle", std::format(L"{} 分钟目标", minutes))
                                      : std::format(L"{} 分钟专注 · 5 分钟休息", minutes);
            drawText(rt, brush, fSub.Get(), status, D2D1::RectF(166.f, tomato ? 72.f : 64.f, w - pad, 92.f), c.textSecondary, c.textSecondaryAlpha);
        }
        // 严格保持 actionAt(LPARAM) 点击命中区（isSmall: 42,124,80,26 / medium: 166,102,80,26）
        drawMacWidgetButton(rt, brush, tk, isSmall ? 42.f : 166.f, isSmall ? 124.f : 102.f, 80.f, 26.f,
                            action, color, c, running);
        return;
    }
    if (k == L"todos") {
        std::vector<Object> pending;
        if (auto arr = namedArr(d.snapshot, L"todos")) {
            for (uint32_t i = 0; i < arr.Size(); ++i) {
                auto obj = arr.GetObjectAt(i);
                if (!obj.GetNamedBoolean(L"completed", false)) {
                    pending.push_back(obj);
                }
            }
        }
        drawAWHeader(d2d, rt, brush, tk, pad, 14.f, w - 2.f * pad, L"check", title(L"TASKS"),
                     std::format(L"{} 项待办", pending.size()), c, pending.empty() ? c.green : c.orange);
        if (pending.empty()) {
            drawAWStatusDot(d2d, rt, brush, w * 0.5f, h * 0.46f, 12.f, c.green, 0, c);
            drawText(rt, brush, fCenterWhisp.Get(), L"今日待办已全部完成", D2D1::RectF(pad, h * 0.46f + 18.f, w - pad, h - pad), c.textSecondary, c.textSecondaryAlpha);
        }
        const unsigned rows = isTall ? std::clamp(static_cast<unsigned>(pending.size()), 5u, 8u) : 3;
        const surface_layout::Axis list{h, 40.f, 12.f, 0.f};
        for (unsigned i = 0; i < std::min<size_t>(rows, pending.size()); ++i) {
            const auto row = list.span(rows, i);
            const float cy = row.start + row.length * 0.5f;
            brush->SetColor(D2D1::ColorF(i == 0 ? c.orange : c.textSecondary, i == 0 ? 0.90f : 0.50f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 7.f, cy), 6.2f, 6.2f), brush, 1.4f);
            if (i) drawDivider(rt, brush, pad + 22.f, w - pad, row.start, c);
            const auto due = safeField(pending[i], L"time");
            const float right = (due.empty() || isSmall) ? w - pad : w - pad - 56.f;
            drawText(rt, brush, isTall ? fTitle.Get() : fSub.Get(), safeField(pending[i], L"title", L"待办事项"),
                     D2D1::RectF(pad + 22.f, cy - 11.f, right, cy + 11.f), c.textPrimary);
            if (!due.empty() && !isSmall) {
                drawText(rt, brush, fWhisperR.Get(), due, D2D1::RectF(right, cy - 11.f, w - pad, cy + 11.f), c.textTertiary, c.textTertiaryAlpha);
            }
            if (d.todoTargets) {
                D2D1_MATRIX_3X2_F transform{};
                rt->GetTransform(&transform);
                d.todoTargets->push_back({{(pad - 6) * transform._11 + transform._31, (cy - 13) * transform._22 + transform._32,
                                           26 * transform._11, 26 * transform._22}, safeField(pending[i], L"id")});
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
            const float cx = isSmall ? w * 0.5f : 78.f;
            const float cy = isSmall ? 68.f : h * 0.5f;
            drawProgressRing(d2d, rt, brush, cx, cy, 34.f, 5.f, 0.f, c.trackBg, c.trackBgAlpha, c.green);
            drawGlyph(d2d, rt, brush, k == L"battery" ? L"bolt" : L"headphones", cx, cy, 18.f, c.textSecondary, c.textSecondaryAlpha);
            if (isSmall) {
                drawText(rt, brush, fCenterWhisp.Get(), k == L"battery" ? L"未检测到电池" : L"暂无已连设备",
                         D2D1::RectF(pad, h - 32.f, w - pad, h - 14.f), c.textSecondary, c.textSecondaryAlpha);
            } else {
                drawText(rt, brush, fTitle.Get(), k == L"battery" ? L"本机电源" : L"无线设备", D2D1::RectF(142.f, 48.f, w - pad, 68.f), c.textPrimary);
                drawText(rt, brush, fSub.Get(), k == L"battery" ? L"当前设备未接入电池" : L"暂无已连接的蓝牙外设",
                         D2D1::RectF(142.f, 76.f, w - pad, 98.f), c.textSecondary, c.textSecondaryAlpha);
            }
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
                drawGlyph(d2d, rt, brush, deviceGlyphForName(devs[i].name), cx, cy, 14.f, c.textPrimary);
                wchar_t p[12]{};
                swprintf_s(p, L"%d%%", devs[i].pct);
                drawText(rt, brush, fNumBold.Get(), p, D2D1::RectF(cx - 32.f, 112.f, cx + 32.f, 130.f), c.textPrimary);
                drawText(rt, brush, fCenterWhisp.Get(), devs[i].name, D2D1::RectF(cx - 34.f, 131.f, cx + 34.f, 146.f), c.textSecondary, c.textSecondaryAlpha);
            }
        }
        return;
    }

    // 11. hydration / waterGoal —— 左侧大数+单位+加杯胶囊 / 右侧竖向水位舱
    if (k == L"waterGoal") {
        auto water = namedObj(namedObj(d.snapshot, L"reminderPlugins"), L"hydration");
        const double goal = std::max(250.0, reading(d.config, L"goalMl", reading(water, L"dailyGoalMl", 2000.0)));
        const double amount = std::max(0.0, reading(namedObj(d.snapshot, L"hydrationToday"), L"drankMl", 0.0));
        const float frac = static_cast<float>(std::clamp(amount / goal, 0.0, 1.0));
        const int cupsGoal = std::clamp(static_cast<int>(std::lround(goal / 250.0)), 4, 8);
        const int cupsDone = std::clamp(static_cast<int>(amount / 250.0), 0, cupsGoal);
        if (isSmall) {
            drawProgressRing(d2d, rt, brush, w * 0.5f, 68.f, 40.f, 5.5f, frac, c.trackBg, c.trackBgAlpha, c.cyan);
            drawGlyph(d2d, rt, brush, L"drop", w * 0.5f, 68.f, 20.f, c.cyan);
            drawText(rt, brush, fCenterWhisp.Get(), std::format(L"{} / {} 杯", cupsDone, cupsGoal),
                     D2D1::RectF(pad, h - 32.f, w - pad, h - 14.f), c.textSecondary, c.textSecondaryAlpha);
        } else {
            drawProgressRing(d2d, rt, brush, 76.f, 82.f, 44.f, 6.f, frac, c.trackBg, c.trackBgAlpha, c.cyan);
            drawGlyph(d2d, rt, brush, L"drop", 76.f, 68.f, 18.f, c.cyan);
            drawText(rt, brush, fNumBold.Get(), std::format(L"{:.0f}%", frac * 100.f),
                     D2D1::RectF(42.f, 86.f, 110.f, 106.f), c.textPrimary);
            drawText(rt, brush, fTitle.Get(), title(L"饮水目标"), D2D1::RectF(146.f, 22.f, w - pad, 42.f), c.textPrimary);
            drawHeroWithUnit(rt, brush, tk, 146.f, 46.f, w - pad - 146.f, 30.f,
                             std::format(L"{} / {}", cupsDone, cupsGoal), L"杯", c);
            const float gx = 146.f, gw = w - pad - gx, gap = 6.f;
            const float cw = (gw - gap * static_cast<float>(cupsGoal - 1)) / static_cast<float>(cupsGoal);
            for (int i = 0; i < cupsGoal; ++i) {
                float cx = gx + static_cast<float>(i) * (cw + gap);
                bool filled = i < cupsDone;
                brush->SetColor(D2D1::ColorF(filled ? c.cyan : c.trackBg, filled ? 1.f : c.trackBgAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx, 108.f, cx + cw, 128.f), 5.f, 5.f), brush);
            }
            drawText(rt, brush, fWhisper.Get(), std::format(L"每杯 250 ml · 目标 {:.0f} ml", goal),
                     D2D1::RectF(146.f, 134.f, w - pad, 150.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"hydration") {
        auto water = namedObj(namedObj(d.snapshot, L"reminderPlugins"), L"hydration");
        const double goal = std::max(1.0, reading(d.config, L"goalMl", reading(water, L"dailyGoalMl", 2000.0)));
        // #35 饮水打卡 (apple-widget-craft 2.0): 左大数+40%单位+蓝色可点击 +250ml 胶囊 / 右 64x126 竖向液位胶囊舱
        const double amount = reading(namedObj(d.snapshot, L"hydrationToday"), L"drankMl");
        const float frac = amount < 0.0 ? 0.f : static_cast<float>(std::clamp(amount / goal, 0.0, 1.0));
        const Text numStr = amount < 0.0 ? L"0" : std::format(L"{:.0f}", amount);
        if (isSmall) {
            drawAWHeader(d2d, rt, brush, tk, kSpaceL, kSpaceL, w - 2.f * kSpaceL, L"drop", title(L"饮水打卡"), L"", c, c.blue);
            drawHeroWithUnit(rt, brush, tk, kSpaceL, 48.f, w - 2.f * kSpaceL, 34.f, numStr, L"ml", c);
            drawRangeBar(rt, brush, kSpaceL, 98.f, w - 2.f * kSpaceL, 6.f, 0.f, frac, c, c.blue);
            drawMacWidgetButton(rt, brush, tk, kSpaceL, h - kSpaceL - 30.f, w - 2.f * kSpaceL, 30.f, L"+250 ml", c.blue, c);
        } else {
            drawAWHeader(d2d, rt, brush, tk, kSpaceL, kSpaceL, 210.f, L"drop", title(L"饮水打卡"), L"", c, c.blue);
            drawHeroWithUnit(rt, brush, tk, kSpaceL, 46.f, 210.f, 40.f, numStr, L"ml", c);
            drawText(rt, brush, fWhisper.Get(), std::format(L"每日目标 {:.0f} ml", goal),
                     D2D1::RectF(kSpaceL, 96.f, 210.f, 114.f), c.textSecondary, c.textSecondaryAlpha);
            drawMacWidgetButton(rt, brush, tk, kSpaceL, h - kSpaceL - 30.f, 108.f, 30.f, L"+250 ml", c.blue, c);
            // 右侧 64×126 同心圆角竖向液位水位胶囊舱
            const float tx = w - kSpaceL - 64.f, ty = 19.f, tw = 64.f, th = h - 38.f, tr = innerRadius(kSpaceL);
            const D2D1_RECT_F tankRc = D2D1::RectF(tx, ty, tx + tw, ty + th);
            auto tankGeo = makeSquircle(d2d, tankRc, tr);
            brush->SetColor(D2D1::ColorF(c.trackBg, c.trackBgAlpha));
            if (tankGeo) rt->FillGeometry(tankGeo.Get(), brush);
            ComPtr<ID2D1Layer> tankLayer;
            if (tankGeo && SUCCEEDED(rt->CreateLayer(nullptr, &tankLayer))) {
                rt->PushLayer(D2D1::LayerParameters(tankRc, tankGeo.Get()), tankLayer.Get());
                const float fillH = th * frac;
                if (fillH > 1.f) {
                    brush->SetColor(D2D1::ColorF(c.blue, 0.90f));
                    rt->FillRectangle(D2D1::RectF(tx, ty + th - fillH, tx + tw, ty + th), brush);
                }
                rt->PopLayer();
            }
            const Text pctStr = std::format(L"{:.0f}%", frac * 100.f);
            drawText(rt, brush, fNumBold.Get(), pctStr, D2D1::RectF(tx, ty + th * 0.5f - 10.f, tx + tw, ty + th * 0.5f + 10.f),
                     frac > 0.50f ? 0xffffffu : c.textPrimary);
        }
        return;
    }

    // 12. anniversary / countdown / schedule —— 拆分三套独立视觉原型
    if (k == L"anniversary") {
        auto date = safeField(d.config, L"date");
        const Text left = timeLeft(date, d.now, false);
        brush->SetColor(D2D1::ColorF(c.pink, 0.18f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 14.f, 30.f), 14.f, 14.f), brush);
        drawGlyph(d2d, rt, brush, L"heart", pad + 14.f, 30.f, 13.f, c.pink);
        drawText(rt, brush, fTitle.Get(), title(L"纪念日"), D2D1::RectF(pad + 36.f, 20.f, w - pad, 40.f), c.textPrimary);
        auto fVal = tk.make(isSmall ? 26.f : 34.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
        drawText(rt, brush, fVal.Get(), date.empty() ? L"待设置" : left, D2D1::RectF(pad, 54.f, w - pad, 102.f), c.textPrimary);
        drawText(rt, brush, fWhisper.Get(), date.empty() ? L"纪念日期未设置" : date,
                 D2D1::RectF(pad, 124.f, w - pad, 144.f), c.textSecondary, c.textSecondaryAlpha);
        return;
    }
    if (k == L"countdown") {
        auto date = safeField(d.config, L"date");
        const Text left = timeLeft(date, d.now, false);
        brush->SetColor(D2D1::ColorF(kAmber, 0.18f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, 18.f, pad + 26.f, 44.f), 8.f, 8.f), brush);
        drawGlyph(d2d, rt, brush, L"flag", pad + 13.f, 31.f, 13.f, kAmber);
        drawText(rt, brush, fTitle.Get(), title(L"事件倒计时"), D2D1::RectF(pad + 34.f, 21.f, w - pad, 41.f), c.textPrimary);
        auto fVal = tk.make(isSmall ? 26.f : 34.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, false);
        drawText(rt, brush, fVal.Get(), date.empty() ? L"待设置" : left, D2D1::RectF(pad, 56.f, w - pad, 104.f), c.textPrimary);
        drawText(rt, brush, fWhisper.Get(), date.empty() ? L"目标日期未设置" : L"目标日期 · " + date,
                 D2D1::RectF(pad, 126.f, w - pad, 144.f), c.textSecondary, c.textSecondaryAlpha);
        return;
    }
    if (k == L"schedule") {
        auto date = safeField(d.config, L"deadline");
        const Text left = timeLeft(date, d.now, true);
        // 左侧 4px 系统红竖条 + 日程标题 + 右侧/底部红底倒计时胶囊
        brush->SetColor(D2D1::ColorF(c.red, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, 24.f, pad + 4.f, h - 24.f), 2.f, 2.f), brush);
        drawText(rt, brush, fWhisper.Get(), L"即将到来", D2D1::RectF(pad + 14.f, 24.f, w - pad, 40.f), c.red);
        drawText(rt, brush, fTitle.Get(), title(L"日程倒计时"), D2D1::RectF(pad + 14.f, 46.f, w - pad, 68.f), c.textPrimary);
        drawText(rt, brush, fWhisper.Get(), date.empty() ? L"未设置截止时间" : date,
                 D2D1::RectF(pad + 14.f, 72.f, w - pad, 92.f), c.textSecondary, c.textSecondaryAlpha);
        drawPill(rt, brush, tk, pad + 14.f, h - 46.f, std::min(168.f, w - pad * 2.f - 14.f), 26.f,
                 date.empty() ? L"待配置日程" : left, c.red, 0.16f, c.red, 1.f, 12.f);
        return;
    }
    // #07 便签 (apple-widget-craft 2.0): 苹果黄 #FFD60A 顶部标题横条 + 3 条清晰书写横线
    if (k == L"note") {
        auto body = safeField(d.config, L"text");
        brush->SetColor(D2D1::ColorF(kYellow, 1.f));
        rt->FillRectangle(D2D1::RectF(0.f, 0.f, w, 40.f), brush);
        auto fHdrNote = tk.make(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
        drawText(rt, brush, fHdrNote.Get(), title(L"便签"), D2D1::RectF(kSpaceL, 12.f, w - kSpaceL, 32.f), 0x1c1c1eu, 1.f);
        for (int line = 1; line <= 3; ++line) {
            drawDivider(rt, brush, kSpaceL, w - kSpaceL, 40.f + static_cast<float>(line) * 32.f, c);
        }
        if (body.empty()) {
            drawRedactedBar(rt, brush, kSpaceL, 52.f, (w - 2.f * kSpaceL) * 0.80f, 10.f, c);
            drawRedactedBar(rt, brush, kSpaceL, 84.f, (w - 2.f * kSpaceL) * 0.60f, 10.f, c);
            drawRedactedBar(rt, brush, kSpaceL, 116.f, (w - 2.f * kSpaceL) * 0.42f, 10.f, c);
        } else {
            auto wrap = tk.make(13.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            drawText(rt, brush, wrap.Get(), body, D2D1::RectF(kSpaceL, 48.f, w - kSpaceL, h - kSpaceL), c.textPrimary, 1.f);
        }
        return;
    }
    // 15. worldClock —— 昼夜双色迷你模拟表盘矩阵（2x2 单表盘 / 4x2 三城表盘）
    if (k == L"worldClock") {
        auto primary = safeField(d.config, L"city");
        if (primary.empty()) primary = L"北京";
        if (isSmall) {
            SYSTEMTIME st = d.now;
            bool ok = cityLocalTime(primary, st);
            bool isDay = (st.wHour >= 6 && st.wHour < 18);
            drawText(rt, brush, fTitle.Get(), primary, D2D1::RectF(pad, 14.f, w - pad, 34.f), c.textPrimary);
            drawMiniAnalogDial(d2d, rt, brush, w * 0.5f, 84.f, 38.f, st.wHour, st.wMinute, isDay, c);
            drawText(rt, brush, fNumBold.Get(), ok ? formatTimeHM(st) : L"—",
                     D2D1::RectF(pad, h - 32.f, w - pad, h - 12.f), c.textSecondary, c.textSecondaryAlpha);
        } else {
            std::vector<Text> cities{primary};
            for (const wchar_t* cand : {L"东京", L"纽约", L"伦敦", L"北京"}) {
                if (cities.size() >= 3) break;
                if (std::find(cities.begin(), cities.end(), Text(cand)) == cities.end()) cities.emplace_back(cand);
            }
            if (isTall) {
                if (std::find(cities.begin(),cities.end(),L"伦敦")==cities.end()) cities.emplace_back(L"伦敦");
                else cities.emplace_back(L"北京");
                const surface_layout::Axis axis{w,8,8,4};
                for (unsigned i=0; i<4; ++i) {
                    const auto col=axis.span(2,i%2), row=axis.span(2,i/2);
                    SYSTEMTIME local{};
                    const bool known=cityLocalTime(cities[i],local);
                    const float cx=col.start+col.length/2, y=row.start;
                    if (known) drawMiniAnalogDial(d2d,rt,brush,cx,y+52,42,local.wHour,local.wMinute,local.wHour>=6 && local.wHour<18,c);
                    drawText(rt,brush,fCenterWhisp.Get(),cities[i],D2D1::RectF(cx-72,y+98,cx+72,y+119),c.textSecondary,c.textSecondaryAlpha);
                    drawText(rt,brush,fNumBold.Get(),known ? formatTimeHM(local) : L"—",D2D1::RectF(cx-72,y+119,cx+72,y+143),c.textPrimary);
                }
                return;
            }
            const float slotW = (w - pad * 2.f) / 3.f;
            for (size_t i = 0; i < cities.size(); ++i) {
                SYSTEMTIME st = d.now;
                bool ok = cityLocalTime(cities[i], st);
                bool isDay = (st.wHour >= 6 && st.wHour < 18);
                float cx = pad + slotW * (static_cast<float>(i) + 0.5f);
                drawMiniAnalogDial(d2d, rt, brush, cx, 58.f, 30.f, st.wHour, st.wMinute, isDay, c);
                auto fCity = tk.make(13.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
                drawText(rt, brush, fCity.Get(), cities[i], D2D1::RectF(cx - 46.f, 98.f, cx + 46.f, 118.f), c.textPrimary);
                drawText(rt, brush, fNumBold.Get(), ok ? formatTimeHM(st) : L"—",
                         D2D1::RectF(cx - 46.f, 120.f, cx + 46.f, 140.f), c.textSecondary, c.textSecondaryAlpha);
            }
        }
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
            drawText(rt, brush, fTitle.Get(), L"存储空间 (" + drive + L")", D2D1::RectF(pad, 20.f, w - pad, 40.f), c.textPrimary);
            drawGlyph(d2d, rt, brush, L"disk", pad + 14.f, 80.f, 24.f, c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fSub.Get(), L"目标磁盘当前不可用", D2D1::RectF(pad + 36.f, 70.f, w - pad, 92.f), c.textSecondary, c.textSecondaryAlpha);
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

    if (k==L"focusStats" || k==L"screenTime") {
        const bool focus = k==L"focusStats";
        const double ms = reading(namedObj(d.snapshot,k.c_str()),L"todayMs");
        const double goal = std::max(1.,reading(d.config,L"minutes",60.));
        const int64_t mins = ms<0 ? -1 : static_cast<int64_t>(ms/60000.);
        const float ratio = std::max(0.f,static_cast<float>(mins/goal));
        const auto accent = focus ? c.blue : ratio>1 ? kOrange : c.cyan;
        drawText(rt,brush,fTitle.Get(),title(focus ? L"今日专注" : L"屏幕使用时间"),D2D1::RectF(pad,16,w-pad,38),c.textPrimary);
        drawDurationCn(rt,brush,tk,pad,48,isSmall ? w-pad*2 : 180,isSmall ? 26.f : 32.f,mins,c);
        auto goalText = std::format(L"{} {:.0f} 分钟",focus ? L"目标" : L"限额",goal);
        if (isSmall) drawRangeBar(rt,brush,pad,108,w-pad*2,5,0,ratio,c,accent);
        else {
            drawProgressRing(d2d,rt,brush,w-72,82,44,7,ratio,c.trackBg,c.trackBgAlpha,accent);
            drawText(rt,brush,fNumBold.Get(),mins<0 ? L"—" : std::format(L"{:.0f}%",ratio*100),D2D1::RectF(w-110,65,w-34,99),c.textPrimary);
            if (mins>=0) goalText += std::format(L"  ·  {} {:.0f} 分钟",ratio>1 ? L"超出" : L"还差",std::abs(goal-mins));
        }
        drawText(rt,brush,fSub.Get(),goalText,D2D1::RectF(pad,119,isSmall ? w-pad : w-115,145),c.textSecondary,c.textSecondaryAlpha);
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
    if (k == L"habitTracker") {
        const double count = safeField(d.config, L"day") == localDate(d.now) ? reading(d.config, L"count", 0.0) : 0.0;
        const double goal = std::max(1.0, reading(d.config, L"goal", 1.0));
        const bool doneToday = count >= goal;
        drawText(rt, brush, fTitle.Get(), title(L"每日习惯"), D2D1::RectF(pad, 18.f, w - 88.f, 38.f), c.textPrimary);
        drawPill(rt, brush, tk, w - pad - 68.f, 17.f, 68.f, 22.f, std::format(L"{:.0f} / {:.0f}", count, goal),
                 c.green, doneToday ? 0.24f : 0.14f, c.green);
        const int todayIdx = (static_cast<int>(d.now.wDayOfWeek) + 6) % 7;
        static constexpr const wchar_t* kWk[7]{L"一", L"二", L"三", L"四", L"五", L"六", L"日"};
        if (isSmall) {
            drawHeroWithUnit(rt, brush, tk, pad, 50.f, w - pad * 2.f, 34.f, std::format(L"{:.0f}", count), L"次", c);
            const float slotW = (w - pad * 2.f) / 7.f;
            for (int i = 0; i < 7; ++i) {
                float cx = pad + slotW * (static_cast<float>(i) + 0.5f);
                const bool checked = i == todayIdx && doneToday;
                brush->SetColor(D2D1::ColorF(checked ? c.green : c.trackBg, checked ? 1.f : c.trackBgAlpha * 1.4f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, 126.f), 7.f, 7.f), brush);
                if (checked) drawGlyph(d2d, rt, brush, L"check", cx, 126.f, 8.f, 0xffffffu);
            }
        } else {
            drawText(rt, brush, fWhisper.Get(), doneToday ? L"今日打卡已完成" : L"本周打卡印章",
                     D2D1::RectF(pad, 44.f, w - pad, 62.f), c.textSecondary, c.textSecondaryAlpha);
            const float slotW = (w - pad * 2.f) / 7.f;
            for (int i = 0; i < 7; ++i) {
                float cx = pad + slotW * (static_cast<float>(i) + 0.5f);
                float cy = 96.f;
                const bool checked = i == todayIdx && doneToday;
                bool isToday = (i == todayIdx);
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
        drawAWHeader(d2d, rt, brush, tk, pad, 14.f, w - 2.f * pad, L"wifi", title(L"NETWORK"), L"实时", c, c.green);
        struct NetRow { const wchar_t* glyph; const wchar_t* name; Text num; Text unit; uint32_t col; size_t histIdx; };
        const NetRow rows[2]{
            {L"arrowDown", L"下载", rxN, rxU, c.blue, 0},
            {L"arrowUp", L"上传", txN, txU, c.green, 1},
        };
        for (int i = 0; i < 2; ++i) {
            float ry = 46.f + static_cast<float>(i) * 54.f;
            if (i > 0) drawDivider(rt, brush, pad, w - pad, ry - 8.f, c);
            drawGlyph(d2d, rt, brush, rows[i].glyph, pad + 8.f, ry + 18.f, 14.f, rows[i].col);
            if (isSmall) {
                drawHeroWithUnit(rt, brush, tk, pad + 22.f, ry + 2.f, w - pad * 2.f - 22.f, 22.f, rows[i].num, rows[i].unit, c);
            } else {
                drawText(rt, brush, fSub.Get(), rows[i].name, D2D1::RectF(pad + 22.f, ry + 8.f, 76.f, ry + 28.f), c.textSecondary, c.textSecondaryAlpha);
                auto samples = history[3 + rows[i].histIdx];
                if (samples.size() >= 2) {
                    const float peak = std::max(1.f, *std::max_element(samples.begin(), samples.end()));
                    for (float& sample : samples) sample /= peak;
                    drawSparkline(d2d, rt, brush, 82.f, ry + 2.f, 120.f, 30.f, samples, rows[i].col);
                }
                drawHeroWithUnit(rt, brush, tk, 214.f, ry + 2.f, w - pad - 214.f, 24.f, rows[i].num, rows[i].unit, c);
            }
        }
        return;
    }
    // #38 磁盘读写 (apple-widget-craft 2.0): 读蓝/写橙 + 16 段 LED 电平表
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
        drawAWHeader(d2d, rt, brush, tk, kSpaceL, kSpaceL, w - 2.f * kSpaceL, L"disk", title(L"磁盘读写"), L"", c);
        struct IoRow { const wchar_t* label; Text val; float frac; uint32_t col; };
        const IoRow rows[2]{{L"读取", rdStr, rdFrac, c.blue}, {L"写入", wrStr, wrFrac, c.orange}};
        const int segs = isSmall ? 10 : 16;
        const float segGap = 3.f;
        const float segW = (w - 2.f * kSpaceL - segGap * static_cast<float>(segs - 1)) / static_cast<float>(segs);
        for (int i = 0; i < 2; ++i) {
            float ry = 46.f + static_cast<float>(i) * 54.f;
            drawText(rt, brush, fSub.Get(), rows[i].label, D2D1::RectF(kSpaceL, ry, 80.f, ry + 20.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fNumR.Get(), rows[i].val, D2D1::RectF(80.f, ry, w - kSpaceL, ry + 20.f), c.textPrimary);
            const int lit = static_cast<int>(std::round(rows[i].frac * static_cast<float>(segs)));
            for (int s = 0; s < segs; ++s) {
                const float sx = kSpaceL + static_cast<float>(s) * (segW + segGap);
                const bool on = (s < lit);
                brush->SetColor(D2D1::ColorF(on ? rows[i].col : c.trackBg, on ? 1.f : c.trackBgAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sx, ry + 26.f, sx + segW, ry + 36.f), 2.f, 2.f), brush);
            }
        }
        return;
    }
    if (k == L"cpuTemp") {
        const double temp = reading(sys, L"cpuTemperature");
        const bool valid = (temp >= 0.0);
        const float frac = valid ? static_cast<float>(std::clamp((temp - 25.0) / 70.0, 0.05, 1.0)) : 0.f;
        const uint32_t col = !valid ? c.textSecondary : (temp < 60.0 ? c.green : (temp < 80.0 ? c.orange : c.red));
        const wchar_t* badge = !valid ? L"未接入" : (temp < 60.0 ? L"凉爽" : (temp < 80.0 ? L"温热" : L"偏高"));
        const Text tempStr = valid ? std::format(L"{:.0f}", temp) : L"—";
        drawAWHeader(d2d, rt, brush, tk, pad, 14.f, w - 2.f * pad, L"cpu", title(L"THERMAL"), isSmall ? L"" : badge, c, col);
        if (isSmall) {
            drawThermalArc(d2d, rt, brush, w * 0.5f, 84.f, 40.f, 6.5f, frac, c, col);
            auto fVal = tk.make(26.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, fVal.Get(), valid ? tempStr + L"°" : L"—", D2D1::RectF(26.f, 66.f, w - 26.f, 98.f), c.textPrimary);
            drawText(rt, brush, fCenterWhisp.Get(), badge, D2D1::RectF(pad, h - 30.f, w - pad, h - 12.f), col);
        } else {
            drawHeroWithUnit(rt, brush, tk, pad, 46.f, 170.f, 42.f, tempStr, L"°C", c);
            drawPill(rt, brush, tk, pad, 114.f, 68.f, 24.f, badge, col, 0.18f, col);
            drawThermalArc(d2d, rt, brush, w - 78.f, 86.f, 44.f, 7.f, frac, c, col);
            drawText(rt, brush, fCenterWhisp.Get(), L"CPU", D2D1::RectF(w - 110.f, 76.f, w - 46.f, 96.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"volumeSlider") {
        // Archetype F: Full-Bleed 竖向裁切滑块胶囊（音量 / 亮度）
        const double vol = reading(sys, L"volume");
        const bool muted = sys && sys.GetNamedBoolean(L"muted", false);
        const float volFrac = (vol < 0.0 || muted) ? 0.f : static_cast<float>(std::clamp(vol / 100.0, 0.0, 1.0));
        const double bri = reading(sys,L"brightness");
        const float briFrac = static_cast<float>(std::clamp(bri / 100.0, 0.0, 1.0));
        auto drawVerticalCapsule = [&](float x, float y, float cw, float ch, float frac, const wchar_t* glyph, View valStr) {
            const D2D1_RECT_F rc = D2D1::RectF(x, y, x + cw, y + ch);
            const float r = std::min(22.f, cw * 0.38f);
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
            drawText(rt, brush, fNumBold.Get(), valStr, D2D1::RectF(x, y + 12.f, x + cw, y + 32.f), txtRgb);
        };
        if (isSmall) {
            drawVerticalCapsule((w - 76.f) * 0.5f, 18.f, 76.f, h - 36.f, volFrac, L"speaker", muted ? L"静音" : percent(L"volume"));
        } else {
            if (isTall) {
                const surface_layout::Axis cols{w,32,32,28};
                for (unsigned i=0; i<2; ++i) {
                    auto track = cols.span(2,i);
                    const auto label = i==0 ? (muted ? L"静音" : percent(L"volume")) : percent(L"brightness");
                    drawVerticalCapsule(track.start,24,track.length,246,i==0 ? volFrac : briFrac,i==0 ? L"speaker" : L"sun",label);
                    drawText(rt,brush,fNumBold.Get(),i==0 ? L"音量" : L"亮度",D2D1::RectF(track.start,280,track.start+track.length,313),c.textPrimary);
                }
                return;
            }
            drawText(rt, brush, fTitle.Get(), title(L"系统音量"), D2D1::RectF(pad, 20.f, 160.f, 40.f), c.textPrimary);
            drawHeroWithUnit(rt, brush, tk, pad, 50.f, 150.f, 40.f,
                             muted ? L"0" : (vol < 0.0 ? L"—" : std::format(L"{:.0f}", vol)), L"%", c);
            drawPill(rt, brush, tk, pad, 114.f, 82.f, 24.f, muted ? L"已静音" : vol<0 ? L"暂无数据" : L"输出正常",
                     muted ? c.red : c.blue, 0.16f, muted ? c.red : c.blue);
            drawVerticalCapsule(w - pad - 144.f, 18.f, 64.f, h - 36.f, volFrac, L"speaker", muted ? L"静音" : percent(L"volume"));
            drawVerticalCapsule(w-pad-68,18,64,h-36,briFrac,L"sun",percent(L"brightness"));
        }
        return;
    }
    // 25. aiQuota —— 1:1 对标 agent-widgets ai-limits.jpg（小卡绿/橙/红 AWRing + LEFT / 中卡大数字 + 右侧多源双窗口 AWBar / 大卡顶部环 + 均速标尺 AWBar）
    if (k == L"aiQuota") {
        auto quota = namedObj(d.snapshot, L"aiQuota");
        QuotaLogos logos;
        struct QuotaMetricEntry { Text provider, name, label, valStr; double pct; };
        std::vector<QuotaMetricEntry> allMetrics;
        if (auto sources = namedArr(quota, L"readings")) {
            for (auto entry : sources) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto source = entry.GetObject();
                auto metrics = namedArr(source, L"metrics");
                if (!metrics) continue;
                for (auto mEntry : metrics) {
                    if (mEntry.ValueType() != JsonValueType::Object) continue;
                    auto m = mEntry.GetObject();
                    double pct = reading(m, L"percent", -1.0);
                    Text vs = field(m, L"value", L"—");
                    if (pct < 0.0) {
                        float parsed = 0.f;
                        if (swscanf_s(vs.c_str(), L"%f", &parsed) == 1 && vs.find(L'%') != Text::npos) pct = parsed;
                    }
                    allMetrics.push_back({field(source, L"provider"), field(source, L"name", L"AI"), field(m, L"label", L"余量"), vs, pct});
                }
            }
        }
        drawAWHeader(d2d, rt, brush, tk, kSpaceL, kSpaceL, w - 2.f * kSpaceL, L"spark", title(L"AI 额度"),
                     allMetrics.empty() ? L"" : std::format(L"{} 项", allMetrics.size()), c);
        if (allMetrics.empty()) {
            drawRedactedBar(rt, brush, kSpaceL, 56.f, (w - 2.f * kSpaceL) * 0.56f, 24.f, c);
            drawRedactedBar(rt, brush, kSpaceL, 96.f, (w - 2.f * kSpaceL) * 0.88f, 6.f, c);
            drawRedactedBar(rt, brush, kSpaceL, 116.f, (w - 2.f * kSpaceL) * 0.68f, 6.f, c);
            return;
        }
        const auto& hero = allMetrics.front();
        const double heroPct = hero.pct >= 0.0 ? hero.pct : 0.0;
        const uint32_t heroCol = awStatusColor(hero.pct >= 0.0 ? hero.pct : 100.0, c, false);

        if (isSmall) {
            // 小卡：大号语义环 + 百分比 + LEFT 微标 + 底部来源名
            drawProgressRing(d2d, rt, brush, w * 0.5f, 74.f, 36.f, 6.2f, float(heroPct / 100.0), c.trackBg, c.trackBgAlpha, heroCol);
            auto fBig = tk.make(20.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            auto fTag = tk.make(9.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, fBig.Get(), hero.valStr, D2D1::RectF(24.f, 57.f, w - 24.f, 80.f), c.textPrimary);
            drawText(rt, brush, fTag.Get(), L"LEFT", D2D1::RectF(24.f, 79.f, w - 24.f, 93.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fSub.Get(), hero.name + L" · " + hero.label, D2D1::RectF(pad, h - 34.f, w - pad, h - 14.f), c.textPrimary);
            return;
        }
        if (isTall) {
            // 大卡：顶部左侧大号 AWRing + 右侧焦点状态，下方最多 5 组带均速标尺的 AWBar
            drawProgressRing(d2d, rt, brush, pad + 38.f, 80.f, 34.f, 6.5f, float(heroPct / 100.0), c.trackBg, c.trackBgAlpha, heroCol);
            auto fBig = tk.make(20.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            auto fTag = tk.make(9.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, fBig.Get(), hero.valStr, D2D1::RectF(pad + 4.f, 63.f, pad + 72.f, 86.f), c.textPrimary);
            drawText(rt, brush, fTag.Get(), L"LEFT", D2D1::RectF(pad + 4.f, 85.f, pad + 72.f, 99.f), c.textSecondary, c.textSecondaryAlpha);
            auto fHTitle = tk.make(16.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
            drawText(rt, brush, fHTitle.Get(), hero.name + L" · " + hero.label, D2D1::RectF(pad + 90.f, 54.f, w - pad, 76.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), safeField(quota, L"status", L"实时监控中"), D2D1::RectF(pad + 90.f, 78.f, w - pad, 100.f), c.textSecondary, c.textSecondaryAlpha);

            const size_t shown = std::min<size_t>(5, allMetrics.size());
            for (size_t i = 0; i < shown; ++i) {
                const auto& m = allMetrics[i];
                const float ry = 132.f + static_cast<float>(i) * 40.f;
                const uint32_t col = awStatusColor(m.pct >= 0.0 ? m.pct : 100.0, c, false);
                const bool branded = logos.draw(rt, m.provider, !c.light, pad + 8.f, ry + 9.f, 15.f);
                drawText(rt, brush, fSub.Get(), m.name + L"  " + m.label,
                         D2D1::RectF(pad + (branded ? 22.f : 0.f), ry, w - 88.f, ry + 18.f), c.textPrimary);
                drawText(rt, brush, fNumR.Get(), m.valStr, D2D1::RectF(w - 86.f, ry, w - pad, ry + 18.f), c.textPrimary);
                if (m.pct >= 0.0) {
                    drawRangeBar(rt, brush, pad, ry + 23.f, w - 2.f * pad, 6.f, 0.f, float(m.pct / 100.0), c, col, 0.5f);
                } else {
                    drawDivider(rt, brush, pad, w - pad, ry + 25.f, c);
                }
            }
            return;
        }
        // #27 AI 额度监控 (apple-widget-craft 2.0): 左 104px 紫色进度环内嵌星芒 / 右模型名 + Bold 主值 + 状态胶囊
        const float ringCx = 78.f, ringCy = 86.f, ringR = 44.f;
        drawProgressRing(d2d, rt, brush, ringCx, ringCy, ringR, 7.f, float(heroPct / 100.0), c.trackBg, c.trackBgAlpha, c.purple);
        drawGlyph(d2d, rt, brush, L"spark", ringCx, ringCy, 24.f, c.purple, 1.f);
        const float rx = 148.f, rw = w - kSpaceL - rx;
        drawText(rt, brush, fSub.Get(), hero.name + L" · " + hero.label, D2D1::RectF(rx, 40.f, rx + rw, 60.f), c.textSecondary, c.textSecondaryAlpha);
        auto fHero = tk.make(hero.valStr.size() > 6 ? 26.f : 40.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
        drawText(rt, brush, fHero.Get(), hero.valStr, D2D1::RectF(rx, 60.f, rx + rw, 108.f), c.textPrimary);
        const wchar_t* quotaStatus = heroPct <= 20.0 ? L"偏低" : (heroPct <= 45.0 ? L"注意" : L"充足");
        drawPill(rt, brush, tk, rx, 118.f, 56.f, 24.f, quotaStatus, heroCol, 0.18f, heroCol);
        return;
    }
    if (k == L"quote") {
        static constexpr View quotes[]{L"慢一点，也能走得很远。", L"从今天最想完成的一件事开始。", L"给生活留一点空白。"};
        auto text = safeField(d.config, L"text");
        if (text.empty()) text = quotes[d.now.wDay % 3];
        brush->SetColor(D2D1::ColorF(kAmber, 1.f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, 24.f, pad + 3.5f, h - 46.f), 1.8f, 1.8f), brush);
        auto font = tk.make(isSmall ? 14.5f : 17.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        drawText(rt, brush, font.Get(), text, D2D1::RectF(pad + 14.f, 24.f, w - pad, h - 44.f), c.textPrimary);
        drawDivider(rt, brush, pad, w - pad, h - 38.f, c);
        drawText(rt, brush, fWhisper.Get(), title(L"每日一言"), D2D1::RectF(pad, h - 30.f, w * 0.55f, h - 14.f), kAmber);
        drawText(rt, brush, fWhisperR.Get(), std::format(L"{}月{}日", d.now.wMonth, d.now.wDay),
                 D2D1::RectF(w * 0.55f, h - 30.f, w - pad, h - 14.f), c.textSecondary, c.textSecondaryAlpha);
        return;
    }
    if (k == L"photoFrame") {
        if (!paintPhoto(rt, safeField(d.config, L"folder"), w, h, photoSurfaceCache)) {
            drawDashedRoundedRect(d2d, rt, brush, D2D1::RectF(pad, pad, w - pad, h - pad), innerRadius(pad), c.textSecondary, c.textSecondaryAlpha * 0.6f);
            drawGlyph(d2d, rt, brush, L"photo", w * 0.5f, h * 0.5f - 14.f, 28.f, c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fCenterWhisp.Get(), L"相册待配置", D2D1::RectF(pad, h * 0.5f + 12.f, w - pad, h * 0.5f + 32.f),
                     c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"appFolder") {
        auto items = namedArr(d.config, L"items");
        const uint32_t count = items ? items.Size() : 0;
        if (isTall) {
            drawText(rt,brush,fTitle.Get(),title(L"应用文件夹"),D2D1::RectF(pad,17,w-pad,40),c.textPrimary);
            if (!count) {
                drawGlyph(d2d,rt,brush,L"folder",w/2,143,64,c.blue);
                drawText(rt,brush,fCenterWhisp.Get(),L"右键添加应用",D2D1::RectF(pad,192,w-pad,218),c.textSecondary,c.textSecondaryAlpha);
            }
            for (unsigned i=0; i<std::min(9u,count); ++i) {
                const float y = 48+30.f*i;
                drawGlyph(d2d,rt,brush,L"grid",pad+8,y+14,14,c.blue);
                drawText(rt,brush,fSub.Get(),Path(Text(items.GetStringAt(i))).filename().wstring(),D2D1::RectF(pad+26,y,w-pad,y+28),c.textPrimary);
                if (i) drawDivider(rt,brush,pad+26,w-pad,y,c);
            }
            return;
        }
        const uint32_t tileCols[4]{c.blue, c.green, kOrange, kPurple};
        const wchar_t* tileGlyphs[4]{L"grid", L"folder", L"note", L"spark"};
        std::wstring gridModeRaw = safeField(d.config, L"caption");
        if (gridModeRaw.empty()) gridModeRaw = safeField(d.config, L"gridMode");
        const int gridSide = desktop_widget::resolveAppFolderGridSide(gridModeRaw);
        const int totalSlots = gridSide * gridSide;
        auto drawCluster = [&](float ox, float oy, float boxSide) {
            const float gap = gridSide >= 3 ? 5.f : 8.f;
            const float cell = (boxSide - gap * static_cast<float>(gridSide - 1)) / static_cast<float>(gridSide);
            const float radius = gridSide >= 3 ? 9.f : 14.f;
            for (int i = 0; i < totalSlots; ++i) {
                float tx = ox + static_cast<float>(i % gridSide) * (cell + gap);
                float ty = oy + static_cast<float>(i / gridSide) * (cell + gap);
                bool hasItem = static_cast<uint32_t>(i) < count;
                const uint32_t col = tileCols[static_cast<size_t>(i % 4)];
                const wchar_t* glyph = tileGlyphs[static_cast<size_t>(i % 4)];
                brush->SetColor(D2D1::ColorF(hasItem ? col : c.pillBg, hasItem ? 0.20f : c.pillBgAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + cell, ty + cell), radius, radius), brush);
                drawGlyph(d2d, rt, brush, glyph, tx + cell * 0.5f, ty + cell * 0.5f, cell * 0.38f,
                          hasItem ? col : c.textSecondary, hasItem ? 1.f : c.textSecondaryAlpha);
            }
        };
        if (isSmall) {
            drawCluster(pad, pad, w - pad * 2.f);
        } else {
            drawCluster(pad, 22.f, 120.f);
            drawText(rt, brush, fTitle.Get(), title(L"应用文件夹"), D2D1::RectF(156.f, 28.f, w - pad, 48.f), c.textPrimary);
            drawHeroWithUnit(rt, brush, tk, 156.f, 54.f, w - pad - 156.f, 34.f, std::to_wstring(count), L"个应用", c);
            drawPill(rt, brush, tk, 156.f, 114.f, 84.f, 24.f, count > 0 ? L"一键直达" : L"待添加",
                     c.blue, 0.16f, c.blue);
        }
        return;
    }
    if (k == L"launcher") {
        auto target = safeField(d.config, L"target");
        auto name = Path(target).filename().wstring();
        const Text label = target.empty() ? L"待配置应用" : (name.empty() ? target : name);
        if (isSmall) {
            brush->SetColor(D2D1::ColorF(c.blue, 0.18f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(w * 0.5f - 28.f, 26.f, w * 0.5f + 28.f, 82.f), 16.f, 16.f), brush);
            drawGlyph(d2d, rt, brush, L"play", w * 0.5f, 54.f, 22.f, c.blue);
            auto fLbl = tk.make(14.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, fLbl.Get(), label, D2D1::RectF(pad, 96.f, w - pad, 118.f), c.textPrimary);
            drawText(rt, brush, fCenterWhisp.Get(), L"快捷启动", D2D1::RectF(pad, 122.f, w - pad, 140.f), c.textSecondary, c.textSecondaryAlpha);
        } else {
            drawText(rt, brush, fTitle.Get(), title(L"快捷启动"), D2D1::RectF(pad, 24.f, 170.f, 44.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), label, D2D1::RectF(pad, 52.f, 170.f, 74.f), c.textSecondary, c.textSecondaryAlpha);
            drawPill(rt, brush, tk, pad, 112.f, 84.f, 24.f, target.empty() ? L"待配置" : L"立即启动", c.blue, 0.18f, c.blue);
            const uint32_t cols[4]{c.blue, c.green, kAmber, kPurple};
            const wchar_t* glyphs[4]{L"play", L"folder", L"grid", L"spark"};
            for (int i = 0; i < 4; ++i) {
                float tx = 186.f + static_cast<float>(i % 2) * 68.f;
                float ty = 22.f + static_cast<float>(i / 2) * 62.f;
                brush->SetColor(D2D1::ColorF(cols[i], 0.16f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + 58.f, ty + 54.f), 16.f, 16.f), brush);
                drawGlyph(d2d, rt, brush, glyphs[i], tx + 29.f, ty + 27.f, 18.f, cols[i]);
            }
        }
        return;
    }
    if (k == L"dropzone") {
        auto target = safeField(d.config, L"folder");
        auto name = Path(target).filename().wstring();
        const Text label = target.empty() ? L"拖入文件暂存" : (name.empty() ? target : name);
        if (isSmall) {
            drawDashedRoundedRect(d2d, rt, brush, D2D1::RectF(pad, pad, w - pad, h - pad), innerRadius(pad), c.blue, 0.55f);
            drawGlyph(d2d, rt, brush, L"folder", w * 0.5f, 66.f, 26.f, c.blue);
            drawText(rt, brush, fCenterWhisp.Get(), label, D2D1::RectF(pad + 8.f, 100.f, w - pad - 8.f, 122.f), c.textPrimary);
        } else {
            drawDashedRoundedRect(d2d, rt, brush, D2D1::RectF(pad, 20.f, 146.f, h - 20.f), innerRadius(pad), c.blue, 0.55f);
            drawGlyph(d2d, rt, brush, L"folder", 82.f, 70.f, 28.f, c.blue);
            drawText(rt, brush, fCenterWhisp.Get(), L"拖放区域", D2D1::RectF(pad, 102.f, 146.f, 122.f), c.blue);
            drawText(rt, brush, fTitle.Get(), title(L"文件暂存台"), D2D1::RectF(164.f, 28.f, w - pad, 48.f), c.textPrimary);
            drawText(rt, brush, fSub.Get(), label, D2D1::RectF(164.f, 56.f, w - pad, 78.f), c.textSecondary, c.textSecondaryAlpha);
            drawPill(rt, brush, tk, 164.f, 112.f, 88.f, 24.f, target.empty() ? L"待选目录" : L"目录就绪",
                     target.empty() ? c.pillBg : c.blue, target.empty() ? c.pillBgAlpha : 0.16f,
                     target.empty() ? c.textSecondary : c.blue);
        }
        return;
    }
    if (k == L"clipboard") {
        const Text type = IsClipboardFormatAvailable(CF_HDROP) ? L"文件" : IsClipboardFormatAvailable(CF_DIB) ? L"图片" :
                          IsClipboardFormatAvailable(CF_UNICODETEXT) ? L"文本" : CountClipboardFormats() ? L"其他格式" : L"空";
        const bool hasContent = (type != L"空");
        drawText(rt, brush, fTitle.Get(), title(L"剪贴板"), D2D1::RectF(pad, 18.f, w - 82.f, 38.f), c.textPrimary);
        drawPill(rt, brush, tk, w - pad - 58.f, 17.f, 58.f, 22.f, L"Win+V", c.pillBg, c.pillBgAlpha, c.textSecondary, c.textSecondaryAlpha, 10.5f);
        const D2D1_RECT_F chipRc = D2D1::RectF(pad, 52.f, w - pad, h - 22.f);
        brush->SetColor(D2D1::ColorF(c.pillBg, c.pillBgAlpha));
        rt->FillRoundedRectangle(D2D1::RoundedRect(chipRc, 16.f, 16.f), brush);
        brush->SetColor(D2D1::ColorF(c.blue, hasContent ? 0.18f : 0.08f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 30.f, (chipRc.top + chipRc.bottom) * 0.5f), 18.f, 18.f), brush);
        drawGlyph(d2d, rt, brush, L"clipboard", pad + 30.f, (chipRc.top + chipRc.bottom) * 0.5f, 16.f, hasContent ? c.blue : c.textSecondary);
        drawText(rt, brush, fTitle.Get(), type, D2D1::RectF(pad + 58.f, chipRc.top + 16.f, w - pad - 12.f, chipRc.top + 38.f), c.textPrimary);
        drawText(rt, brush, fWhisper.Get(), hasContent ? L"剪贴板已就绪" : L"等待复制内容",
                 D2D1::RectF(pad + 58.f, chipRc.top + 42.f, w - pad - 12.f, chipRc.top + 62.f), c.textSecondary, c.textSecondaryAlpha);
        return;
    }
    if (k == L"whiteNoise") {
        const bool playing = (noiseOwner == d.id && !d.id.empty());
        drawText(rt, brush, fTitle.Get(), title(L"白噪音"), D2D1::RectF(pad, 18.f, w - 86.f, 38.f), c.textPrimary);
        drawPill(rt, brush, tk, w - pad - 62.f, 17.f, 62.f, 22.f, playing ? L"播放中" : L"已暂停",
                 playing ? c.green : c.pillBg, playing ? 0.20f : c.pillBgAlpha, playing ? c.green : c.textSecondary);
        static constexpr float kEq[6]{0.42f, 0.84f, 0.60f, 0.94f, 0.52f, 0.72f};
        if (isSmall) {
            const float bx0 = 38.f;
            for (int i = 0; i < 6; ++i) {
                float bh = (playing ? kEq[i] : 0.24f) * 44.f;
                float bx = bx0 + static_cast<float>(i) * 15.f;
                brush->SetColor(D2D1::ColorF(playing ? c.blue : c.trackBg, playing ? 1.f : c.trackBgAlpha * 1.5f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, 100.f - bh, bx + 8.f, 100.f), 4.f, 4.f), brush);
            }
            drawText(rt, brush, fCenterWhisp.Get(), playing ? L"点击暂停" : L"点击播放", D2D1::RectF(pad, h - 32.f, w - pad, h - 14.f),
                     c.textSecondary, c.textSecondaryAlpha);
        } else {
            drawText(rt,brush,fSub.Get(),playing ? L"点击暂停" : L"点击播放",D2D1::RectF(pad,54,w-pad,82),c.textSecondary,c.textSecondaryAlpha);
            // 右侧频谱条 + 播放/暂停圆钮
            for (int i = 0; i < 6; ++i) {
                float bh = (playing ? kEq[i] : 0.24f) * 42.f;
                float bx = pad + static_cast<float>(i) * 14.f;
                brush->SetColor(D2D1::ColorF(playing ? c.blue : c.trackBg, playing ? 0.9f : c.trackBgAlpha * 1.4f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, 140.f - bh, bx + 7.f, 140.f), 3.5f, 3.5f), brush);
            }
            const float cx = w - pad - 28.f, cy = 104.f;
            brush->SetColor(D2D1::ColorF(playing ? c.blue : c.pillBg, playing ? 1.f : c.pillBgAlpha));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 24.f, 24.f), brush);
            drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", cx, cy, 16.f, playing ? 0xffffffu : c.textPrimary);
        }
        return;
    }
    if (k == L"shortcuts" || k == L"quickDock") {
        struct Tile { const wchar_t* glyph; const wchar_t* label; uint32_t col; };
        const Tile shortcuts[]{
            {L"grid", L"设置", c.blue}, {L"clipboard", L"剪贴板", c.green},
            {L"power", L"电源", c.orange}, {L"cpu", L"任务管理器", c.red},
        };
        const Tile quick[]{
            {L"wifi", L"网络", c.blue}, {L"bluetooth", L"蓝牙", c.blue},
            {L"sun", L"显示", c.orange}, {L"power", L"电源", c.green},
        };
        const auto* tiles = k == L"quickDock" ? quick : shortcuts;
        const float topY = isSmall ? pad : 42.f;
        if (isWide) {
            drawAWHeader(d2d, rt, brush, tk, pad, 14.f, w - 2.f * pad, L"grid",
                         title(k == L"quickDock" ? L"DEVICE DOCK" : L"SHORTCUTS"), L"快捷", c);
        }
        const float gap = 10.f;
        const float tileW = (w - pad * 2.f - gap) * 0.5f;
        const float tileH = (h - topY - pad - gap) * 0.5f;
        for (int i = 0; i < 4; ++i) {
            float tx = pad + static_cast<float>(i % 2) * (tileW + gap);
            float ty = topY + static_cast<float>(i / 2) * (tileH + gap);
            // 复刻 agent-widgets 哑光暗灰操作块（不铺花哨亮彩底）
            brush->SetColor(D2D1::ColorF(c.actionBg, c.actionBgAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tileW, ty + tileH), 14.f, 14.f), brush);
            if (isSmall) {
                drawGlyph(d2d, rt, brush, tiles[i].glyph, tx + tileW * 0.5f, ty + tileH * 0.38f, 17.f, tiles[i].col);
                drawText(rt, brush, fCenterWhisp.Get(), tiles[i].label, D2D1::RectF(tx, ty + tileH * 0.58f, tx + tileW, ty + tileH - 4.f), c.textPrimary);
            } else {
                drawGlyph(d2d, rt, brush, tiles[i].glyph, tx + 22.f, ty + tileH * 0.5f, 16.f, tiles[i].col);
                drawText(rt, brush, fSub.Get(), tiles[i].label, D2D1::RectF(tx + 40.f, ty, tx + tileW - 8.f, ty + tileH), c.textPrimary);
            }
        }
        return;
    }
    // #29 年度进度 (apple-widget-craft 2.0): 顶部 95.6% Bold + 天数胶囊 / 底部 12 个月竖向填充药丸矩阵
    if (k == L"yearProgress") {
        int passed = d.now.wDay;
        for (int month = 1; month < d.now.wMonth; ++month) passed += daysInMonth(d.now.wYear, month);
        int totalDays = ((d.now.wYear % 4 == 0 && d.now.wYear % 100 != 0) || d.now.wYear % 400 == 0) ? 366 : 365;
        passed = std::clamp(passed, 1, totalDays);
        float frac = static_cast<float>(passed) / static_cast<float>(totalDays);
        float pct = frac * 100.f;
        wchar_t pctStr[16]{}, dayPill[24]{};
        swprintf_s(pctStr, L"%.1f%%", pct);
        swprintf_s(dayPill, L"%d/%d 天", passed, totalDays);
        auto fYearHero = tk.make(isSmall ? 28.f : 36.f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
        drawText(rt, brush, fYearHero.Get(), pctStr, D2D1::RectF(kSpaceL, 18.f, w - 104.f, 60.f), c.textPrimary);
        if (isWide) {
            drawPill(rt, brush, tk, w - kSpaceL - 86.f, 24.f, 86.f, 24.f, dayPill, c.blue, 0.16f, c.blue);
        }
        // 12 个月竖向填充药丸矩阵
        const int cols = isSmall ? 6 : 12;
        const int rows = isSmall ? 2 : 1;
        const float slotW = (w - 2.f * kSpaceL) / static_cast<float>(cols);
        const float pillW = std::min(14.f, slotW * 0.56f);
        const float pillH = rows == 1 ? 56.f : 32.f;
        for (int m = 1; m <= 12; ++m) {
            int col = (m - 1) % cols;
            int row = (m - 1) / cols;
            float px = kSpaceL + slotW * (static_cast<float>(col) + 0.5f) - pillW * 0.5f;
            float py = rows == 1 ? 74.f : (66.f + static_cast<float>(row) * 44.f);
            brush->SetColor(D2D1::ColorF(c.trackBg, c.trackBgAlpha));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px, py, px + pillW, py + pillH), pillW * 0.5f, pillW * 0.5f), brush);
            float mFill = 0.f;
            if (m < d.now.wMonth) mFill = 1.f;
            else if (m == d.now.wMonth) mFill = static_cast<float>(d.now.wDay) / static_cast<float>(daysInMonth(d.now.wYear, m));
            if (mFill > 0.02f) {
                float fh = std::max(pillW, pillH * mFill);
                brush->SetColor(D2D1::ColorF(m == d.now.wMonth ? c.orange : c.blue, 1.f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(px, py + pillH - fh, px + pillW, py + pillH), pillW * 0.5f, pillW * 0.5f), brush);
            }
            if (rows == 1) {
                wchar_t ms[8]{};
                swprintf_s(ms, L"%d", m);
                drawText(rt, brush, fCenterWhisp.Get(), ms, D2D1::RectF(px - 6.f, py + pillH + 6.f, px + pillW + 6.f, py + pillH + 22.f), c.textTertiary, c.textTertiaryAlpha);
            }
        }
        return;
    }

    // 25. uptime —— 绿点在线状态 + 40% 弱化中文时长（天/时/分）+ 24 格绿色健康条
    if (k == L"uptime") {
        const int64_t minutes = static_cast<int64_t>(GetTickCount64() / 60000);
        brush->SetColor(D2D1::ColorF(c.green, 1.f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 5.f, 27.f), 4.f, 4.f), brush);
        drawText(rt, brush, fTitle.Get(), title(L"系统运行时长"), D2D1::RectF(pad + 16.f, 17.f, w - 88.f, 37.f), c.textPrimary);
        if (isWide) {
            drawPill(rt, brush, tk, w - pad - 68.f, 16.f, 68.f, 22.f, L"稳定在线", c.green, 0.18f, c.green);
        }
        drawDurationCn(rt, brush, tk, pad, 46.f, w - pad * 2.f, isSmall ? 24.f : 32.f, minutes, c);
        const int bars = isSmall ? 12 : 24;
        const float gap = 4.f;
        const float bw = (w - pad * 2.f - gap * static_cast<float>(bars - 1)) / static_cast<float>(bars);
        for (int i = 0; i < bars; ++i) {
            float bx = pad + static_cast<float>(i) * (bw + gap);
            brush->SetColor(D2D1::ColorF(c.green, i == bars - 1 ? 1.f : 0.72f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, 106.f, bx + bw, 120.f), 2.f, 2.f), brush);
        }
        drawText(rt, brush, fWhisper.Get(), L"自上次系统启动", D2D1::RectF(pad, 128.f, w - pad, 146.f), c.textSecondary, c.textSecondaryAlpha);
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

    // 38. today / 兜底 —— 宽卡双栏 Bento（左：日期时间待办 / 右：实时三项微型进度条）
    wchar_t dateStr[32]{};
    swprintf_s(dateStr, L"%u月%u日 %ls", d.now.wMonth, d.now.wDay, weekdayCn(d.now.wDayOfWeek).c_str());
    drawText(rt, brush, fTitle.Get(), title(L"今日概览"), D2D1::RectF(pad, 18.f, 160.f, 38.f), c.textPrimary);
    if (isWide) drawText(rt, brush, fWhisperR.Get(), dateStr, D2D1::RectF(w - 140.f, 20.f, w - pad, 36.f), c.red);
    drawDivider(rt, brush, pad, w - pad, 46.f, c);
    drawText(rt, brush, fHeroAiry.Get(), formatTimeHM(d.now), D2D1::RectF(pad, 56.f, 166.f, 108.f), c.textPrimary);
    drawText(rt, brush, fWhisper.Get(), nextTask(d), D2D1::RectF(pad, h - 32.f, isWide ? 174.f : w - pad, h - 14.f),
             c.textSecondary, c.textSecondaryAlpha);
    if (isWide) {
        brush->SetColor(D2D1::ColorF(c.divider, c.dividerAlpha));
        rt->DrawLine(D2D1::Point2F(184.f, 56.f), D2D1::Point2F(184.f, h - 18.f), brush, 1.f);
        struct MiniStat { const wchar_t* name; float frac; uint32_t col; };
        const MiniStat stats[3]{
            {L"CPU", static_cast<float>(std::max(0.0, reading(sys, L"cpuPercent")) / 100.0), c.blue},
            {L"内存", static_cast<float>(std::max(0.0, reading(sys, L"memoryPercent")) / 100.0), c.green},
            {L"电量", static_cast<float>(std::max(0.0, reading(sys, L"batteryPercent")) / 100.0), kAmber},
        };
        for (int i = 0; i < 3; ++i) {
            float ry = 58.f + static_cast<float>(i) * 30.f;
            drawText(rt, brush, fWhisper.Get(), stats[i].name, D2D1::RectF(196.f, ry, 236.f, ry + 16.f), c.textSecondary, c.textSecondaryAlpha);
            drawRangeBar(rt, brush, 238.f, ry + 5.f, w - pad - 238.f, 5.f, 0.f, std::clamp(stats[i].frac, 0.f, 1.f), c, stats[i].col);
        }
    }
}

// apple-widget-craft 2.0 Rule 2 & Rule 6：纯色不透明哑光 Apple Black (#1C1C1E) / Apple White (#FFFFFF)，严禁液态玻璃与渐变洗底
void paintWidgetSurface(ID2D1RenderTarget* rt, ID2D1Geometry* shell, ID2D1SolidColorBrush* brush,
                        float /*w*/, float /*h*/, const WidgetRenderData& /*d*/, const AppleTokens& c) {
    brush->SetColor(D2D1::ColorF(c.cardBg, c.cardAlpha));
    rt->FillGeometry(shell, brush);
}

void paintWidgetRim(ID2D1RenderTarget* rt, ID2D1Geometry* shell, ID2D1SolidColorBrush* brush, float /*h*/, const AppleTokens& c) {
    if (!brush) return;
    brush->SetColor(D2D1::ColorF(c.border, c.borderAlpha * c.cardAlpha));
    rt->DrawGeometry(shell, brush, 1.0f);
}

struct WidgetRenderSurface {
    desktop_cache::SurfaceCacheKey key{};
    std::uint64_t deviceEpoch = 0;
    ComPtr<IWICBitmap> bmp;
    ComPtr<ID2D1RenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1Layer> clipLayer;
    ComPtr<ID2D1PathGeometry> shell;
    ComPtr<IWICBitmapScaler> scaler;
    PhotoRenderSurfaceCache photoCache;

    void reset() {
        photoCache.clear();
        scaler.Reset();
        shell.Reset();
        clipLayer.Reset();
        brush.Reset();
        rt.Reset();
        bmp.Reset();
        key = {};
    }

    bool ensure(IWICImagingFactory* wic, ID2D1Factory* d2d, UINT dipW, UINT dipH, float dpiScale, UINT factor) {
        if (!wic || !d2d || dipW == 0 || dipH == 0) return false;
        const auto requested = desktop_cache::makeSurfaceCacheKey(dipW, dipH, dpiScale, factor, deviceEpoch);
        const bool hasLive = bmp && rt && brush && clipLayer && shell && (factor == 1u || scaler);
        if (desktop_cache::evaluateSurfaceCache(key, requested, hasLive, false) == desktop_cache::CacheAction::Reuse) {
            return true;
        }
        reset();
        const UINT pxW = requested.pxW;
        const UINT pxH = requested.pxH;
        if (FAILED(wic->CreateBitmap(pxW * factor, pxH * factor, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp))) {
            reset();
            return false;
        }
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.f * dpiScale * factor, 96.f * dpiScale * factor);
        if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) {
            reset();
            return false;
        }
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush)) ||
            FAILED(rt->CreateLayer(nullptr, &clipLayer))) {
            reset();
            return false;
        }
        const float w = static_cast<float>(dipW);
        const float h = static_cast<float>(dipH);
        const D2D1_RECT_F cardRc = D2D1::RectF(1.f, 1.f, w - 1.f, h - 1.f);
        shell = makeSquircle(d2d, cardRc, kOuterRadius);
        if (!shell) {
            reset();
            return false;
        }
        if (factor > 1u) {
            if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
                FAILED(scaler->Initialize(bmp.Get(), pxW, pxH, WICBitmapInterpolationModeFant))) {
                reset();
                return false;
            }
        }
        key = requested;
        return true;
    }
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
        w = reqW;
        h = reqH;
        return true;
    }
};

struct PreviewRenderContext {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    WidgetRenderSurface surface;

    bool init() {
        if (wic && d2d) return true;
        return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
               SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2d)));
    }
};

bool renderCardToBitmap(IWICImagingFactory* wic, ID2D1Factory* d2d, const TextKit& tk,
                        UINT dipW, UINT dipH, const WidgetRenderData& d,
                        std::vector<uint8_t>& bgraOut, ComPtr<IWICBitmap>* wicOut = nullptr,
                        float dpiScale = 1.f, WidgetRenderSurface* cache = nullptr) {
    // The gallery already requests a double-resolution PNG. For desktop windows
    // integrate four premultiplied samples per pixel, including the shell alpha.
    const UINT factor = wicOut ? 1u : 2u;
    WidgetRenderSurface localSurface;
    WidgetRenderSurface& surf = cache ? *cache : localSurface;

    const float w = static_cast<float>(dipW);
    const float h = static_cast<float>(dipH);
    const AppleTokens c = tokensFor(d);
    const D2D1_RECT_F cardRc = D2D1::RectF(1.f, 1.f, w - 1.f, h - 1.f);

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!surf.ensure(wic, d2d, dipW, dipH, dpiScale, factor)) return false;
        ID2D1RenderTarget* rt = surf.rt.Get();
        ID2D1SolidColorBrush* brush = surf.brush.Get();
        ID2D1PathGeometry* shell = surf.shell.Get();
        ID2D1Layer* clipLayer = surf.clipLayer.Get();

        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        paintWidgetSurface(rt, shell, brush, w, h, d, c);
        // overflow: hidden 严格裁剪内部全部子元素
        rt->PushLayer(D2D1::LayerParameters(cardRc, shell), clipLayer);
        const auto& kind = d.kind;
        surf.photoCache.deviceEpoch = surf.deviceEpoch;
        if (std::min(w,h)<100 && kind!=L"plugin" && kind!=L"photoFrame") {
            const float designWidth = w>h ? 340.f : 164.f;
            const float zoom = surface_layout::fit(w,h,designWidth,164.f);
            rt->SetTransform(D2D1::Matrix3x2F::Scale(zoom,zoom)*D2D1::Matrix3x2F::Translation(
                (w-designWidth*zoom)*.5f,(h-164.f*zoom)*.5f));
            paintWidgetContent(d2d,rt,brush,tk,designWidth,164.f,d,c,&surf.photoCache);
        } else {
            paintWidgetContent(d2d,rt,brush,tk,w,h,d,c,&surf.photoCache);
        }
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->PopLayer();

        paintWidgetRim(rt, shell, brush, h, c);
        const HRESULT hrEnd = rt->EndDraw();
        if (hrEnd == D2DERR_RECREATE_TARGET && attempt == 0) {
            ++surf.deviceEpoch;
            surf.reset();
            continue;
        }
        if (FAILED(hrEnd)) {
            ++surf.deviceEpoch;
            surf.reset();
            return false;
        }
        break;
    }

    if (wicOut) {
        *wicOut = surf.bmp;
        return true;
    }
    const UINT pxW = surf.key.pxW;
    const UINT pxH = surf.key.pxH;
    bgraOut.resize(static_cast<size_t>(pxW) * pxH * 4);
    if (FAILED(surf.scaler->CopyPixels(nullptr,pxW*4,static_cast<UINT>(bgraOut.size()),bgraOut.data()))) {
        ++surf.deviceEpoch;
        surf.reset();
        return false;
    }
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

bool renderPreviewPng(UINT width, UINT height, const WidgetRenderData& data, std::vector<uint8_t>& pngBytes,
                      PreviewRenderContext* ctx = nullptr) {
    CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
    if (!coGuard.ok()) return false;
    PreviewRenderContext localCtx;
    PreviewRenderContext& active = ctx ? *ctx : localCtx;
    if (!active.init()) return false;
    const TextKit fonts;
    if (!fonts.dw) return false;
    constexpr float kPreviewDpi = 2.0f; // 2x Retina 级高清超采样，字形锐利无发糊
    std::vector<uint8_t> pixels;
    ComPtr<IWICBitmap> wicBmp;
    if (!renderCardToBitmap(active.wic.Get(), active.d2d.Get(), fonts, width, height, data, pixels, &wicBmp, kPreviewDpi, &active.surface)) {
        return false;
    }
    const UINT pxW = static_cast<UINT>(std::lround(width * kPreviewDpi));
    const UINT pxH = static_cast<UINT>(std::lround(height * kPreviewDpi));
    return encodeWicToPng(active.wic.Get(), wicBmp.Get(), pxW, pxH, pngBytes);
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
    UINT dpi = 96;
    float effectiveScale() const {
        return mm_runtime::computeWidgetEffectiveScale(scale, dpi);
    }
    int waterGoal=2000;
    double revision=0;
    bool locked = false;
    Object timer{nullptr};
    Text previousClock;
    ULONGLONG tickStarted = 0;
    int pressedAction = 0;

    int actionAt(LPARAM pos) const {
        const float eff = effectiveScale();
        const float px = GET_X_LPARAM(pos)/eff, py = GET_Y_LPARAM(pos)/eff;
        if (kind==L"focus" || kind==L"pomodoro") {
            const float left = w<260 ? 42.f : 166.f, top = w<260 ? 124.f : 102.f;
            if (px>=left && px<left+80 && py>=top && py<top+26) return 6;
        }
        if (kind==L"hydration") {
            const float left = kSpaceL;
            const float btnW = w<260 ? (w - 2.f * kSpaceL) : 108.f;
            const float btnH = 30.f;
            const float top = h - kSpaceL - btnH;
            if (px>=left && px<left+btnW && py>=top && py<top+btnH) return 3;
        }
        if (kind==L"quickDock" || kind==L"shortcuts") {
            constexpr int quick[]{16,17,14,22}, shortcuts[]{15,21,22,23};
            const surface_layout::Axis columns{float(w),18,18,10}, rows{float(h),w<260 ? 18.f : 42.f,18,10};
            for (int i=0; i<4; ++i) {
                auto col = columns.span(2,i%2), row = rows.span(2,i/2);
                if (px>=col.start && px<col.start+col.length && py>=row.start && py<row.start+row.length)
                    return kind==L"quickDock" ? quick[i] : shortcuts[i];
            }
        }
        if (kind==L"whiteNoise" && px>=0 && px<w && py>=0 && py<h) {
            if (w<260 ? py>=110 : std::hypot(px-(w-46),py-104)<26) return 10;
        }
        if (kind==L"music" && h<260) {
            if (w<260 && std::hypot(px-(w-34),py-34)<18) return 19;
            if (w>=260 && std::abs(py-92)<20) {
                for (int i=-1; i<=1; ++i) if (std::abs(px-(w+144)*.5f-i*46)<20) return 19+i;
            }
        }
        if (kind==L"music" && h>=300 && py>=268 && py<=314) {
            for (int i=-1; i<=1; ++i) if (std::abs(px-w*.5f-i*68)<24) return 19+i;
        }
        return 0;
    }
    bool dragging = false;
    std::vector<TodoTarget> todoTargets;
    Text pressedTodo;
    Text todoAt(LPARAM pos) const {
        const float eff = effectiveScale();
        for (const auto& target : todoTargets) {
            if (target.box.contains(GET_X_LPARAM(pos)/eff,GET_Y_LPARAM(pos)/eff)) return target.id;
        }
        return {};
    }
    std::vector<ExtensionButton> pluginButtons;
    Text pressedPluginButton, pressedPluginId;
    POINT dragStartCursor{};
    POINT dragStartWin{};
    std::vector<WidgetWindow*>* peers = nullptr;
    bool needsPlacement = true;
    bool autoPlace = true;
    bool hasSavedCoords = false;
    POINT saved{LONG_MIN,LONG_MIN};
    std::wstring targetDisplay;
    std::wstring savedDisplay;
    std::wstring stackId;
    int stackOrder = 0;
    bool stackVisible = true;
    RECT workArea{};
    SIZE pixels() const {
        const float eff = effectiveScale();
        return {std::lround(w * eff), std::lround(h * eff)};
    }
    RECT bounds() const { return {x, y, x + pixels().cx, y + pixels().cy}; }
    bool dirty = true;
    bool hasPaintedOnce = false;
    bool clipboardListening = false;
    std::uint64_t lastRenderHash = 0;
    WidgetRenderSurface renderSurface;
    WidgetGdiSurface gdiSurface;
    void syncClipboardListener() {
        const bool want = (hwnd != nullptr) && (kind == L"clipboard");
        if (want && !clipboardListening) {
            clipboardListening = (AddClipboardFormatListener(hwnd) != FALSE);
        } else if (!want && clipboardListening) {
            if (hwnd) RemoveClipboardFormatListener(hwnd);
            clipboardListening = false;
        }
    }
    ~WidgetWindow() {
        gdiSurface.reset();
        renderSurface.reset();
        if (hwnd) {
            if (clipboardListening) {
                RemoveClipboardFormatListener(hwnd);
                clipboardListening = false;
            }
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
            DestroyWindow(hwnd);
        }
    }
};

bool sendWidgetCommand(View command, const Object& value) {
    Object request;
    request.SetNamedValue(L"command",str(command));
    request.SetNamedValue(L"value",value);
    auto message = wideToUtf8(request.Stringify()) + "\n";
    DWORD written = 0;
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == nullptr || out == INVALID_HANDLE_VALUE) return false;
    if (!WriteFile(out, message.data(), static_cast<DWORD>(message.size()), &written, nullptr)) return false;
    return written == static_cast<DWORD>(message.size());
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
    if (!editor.widget) return L"小组件已关闭，请重新打开编辑";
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
            if (!editor.widget) {
                DestroyWindow(dialog);
                return FALSE;
            }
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
            if (!editor.widget) {
                DestroyWindow(dialog);
                return TRUE;
            }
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
        if (message==WM_NCDESTROY) {
            if (editor.window == dialog || editor.window == nullptr) editor = {};
        }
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


void arrangeWidgets(WidgetWindow& owner);

void runWidgetAction(WidgetWindow& widget,int choice) {
    Object value;
    value.SetNamedValue(L"id",str(widget.id));
    if (choice==10) return toggleNoise(widget.id);
    if ((choice>=14 && choice<=17) || (choice>=21 && choice<=23)) {
        Text target;
        launch_security::LaunchTargetPolicy policy{};
        policy.allowHttps = false;
        policy.allowMailto = false;
        if (choice==14) target=L"ms-settings:display";
        if (choice==15) target=L"ms-settings:";
        if (choice==16) target=L"ms-settings:network";
        if (choice==17) target=L"ms-settings:bluetooth";
        if (choice==21) target=L"ms-settings:clipboard";
        if (choice==22) target=L"ms-settings:powersleep";
        if (choice==23) {
            wchar_t dir[MAX_PATH]{};
            const UINT len = GetSystemDirectoryW(dir, MAX_PATH);
            if (len == 0 || len >= MAX_PATH) {
                OutputDebugStringW(L"[DotIsle][Security] 无法解析系统目录，已中止打开任务管理器\n");
                return;
            }
            target = (Path(std::wstring_view(dir, len)) / L"Taskmgr.exe").wstring();
            policy.allowLocalPath = true;
            policy.allowControlledMsSettings = false;
            policy.blockDangerousExtensions = false;
        } else {
            policy.allowLocalPath = false;
            policy.allowControlledMsSettings = true;
            policy.blockDangerousExtensions = true;
        }
        const auto check = launch_security::ValidateLaunchTarget(std::wstring_view(target), policy);
        if (!check.ok) {
            const std::wstring logMsg = L"[DotIsle][Security] 已拦截非法系统快捷操作: " + check.errorWide + L"\n";
            OutputDebugStringW(logMsg.c_str());
            return;
        }
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(widget.hwnd,L"open",target.c_str(),nullptr,nullptr,SW_SHOWNORMAL)) <= 32) {
            OutputDebugStringW(L"[DotIsle][Desktop] ShellExecuteW 执行系统快捷操作失败\n");
        }
        return;
    }
    if (choice==6) {
        if (widget.timer) {
            value.SetNamedValue(L"id",widget.timer.Lookup(L"id"));
            value.SetNamedValue(L"revision",widget.timer.Lookup(L"revision"));
            value.SetNamedValue(L"action",str(L"toggle"));
            sendWidgetCommand(L"timerAction",value);
            return;
        }
        auto timer=Object::Parse(LR"({"mode":"pomodoro","rounds":1,"rest":300})");
        auto seconds=num(reading(widget.config,L"minutes",25)*60);
        timer.SetNamedValue(L"focus",seconds);
        timer.SetNamedValue(L"duration",seconds);
        sendWidgetCommand(L"timerCreate",timer);
        return;
    }
    if (choice>=18 && choice<=20) {
        value.SetNamedValue(L"action",str(choice==18 ? L"previous" : choice==19 ? L"toggle" : L"next"));
        sendWidgetCommand(L"media",value);
        return;
    }
}

void showWidgetMenu(WidgetWindow& widget,POINT cursor) {
    if (g_stop.load(std::memory_order_acquire)) return;
    g_activeMenuHwnd.store(widget.hwnd, std::memory_order_release);
    if (!g_widgetMenuLifecycle.beginMenu()) {
        g_activeMenuHwnd.store(nullptr, std::memory_order_release);
        return;
    }
    struct MenuScope {
        ~MenuScope() noexcept {
            g_activeMenuHwnd.store(nullptr, std::memory_order_release);
            g_widgetMenuLifecycle.endMenu();
        }
    } menuScope;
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
    add(31,L"大号",widget.size==L"medium");
    if (supportsLargeWidget(kind)) add(32,L"特大",widget.size==L"large");
    for (int scale : {100,125,150,175,200}) add(200+scale,std::format(L"缩放  {}%",scale),std::lround(widget.scale*100)==scale);
    separator();
    add(33,L"浅色",widget.material==L"solidLight");
    add(34,L"深色",widget.material==L"solidDark");
    add(35,L"完全不透明",widget.opacity>=.999f);
    add(36,L"锁定位置",widget.locked);
    add(43,L"整理此屏幕的小组件");
    separator();
    add(37,L"管理小组件");
    add(38,L"删除小组件");
    if (g_stop.load(std::memory_order_acquire) || g_widgetMenuLifecycle.isShutdownRequested()) return;
    UINT choice=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,cursor.x,cursor.y,widget.hwnd,nullptr);
    if (!choice || g_stop.load(std::memory_order_acquire) || g_widgetMenuLifecycle.isShutdownRequested()) return;
    if (choice==43) return arrangeWidgets(widget);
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
        sendWidgetCommand(L"settings",value);
        return;
    }
    if (choice==2) {
        sendWidgetCommand(L"weatherRefresh",value);
        return;
    }
    if (choice==3) {
        sendWidgetCommand(L"hydrationRecord",value);
        return;
    }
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
    if (choice==6 || choice==10 || (choice>=14 && choice<=23)) return runWidgetAction(widget,choice);
    if (choice>=11 && choice<=13) {
        value.SetNamedValue(L"step",num(choice==11 ? 10 : choice==12 ? 0 : 5));
        value.SetNamedValue(L"mute",flag(choice==13));
        sendWidgetCommand(L"widgetVolume",value);
        return;
    }
    if (choice==24 || (choice>=100 && choice<=108)) {
        if (choice>=100) target=items.GetStringAt(choice-100);
        launch_security::LaunchTargetPolicy launchPolicy{};
        launchPolicy.allowHttps = true;
        launchPolicy.allowMailto = false;
        launchPolicy.allowLocalPath = true;
        launchPolicy.allowControlledMsSettings = false;
        launchPolicy.blockDangerousExtensions = true;
        const auto check = launch_security::ValidateLaunchTarget(std::wstring_view(target), launchPolicy);
        if (!check.ok) {
            const std::wstring logMsg = L"[DotIsle][Security] 已拦截非法桌面小组件启动目标: " + check.errorWide + L"\n";
            OutputDebugStringW(logMsg.c_str());
            return;
        }
        if (check.kind == launch_security::LaunchTargetKind::LocalPath) {
            std::error_code ec;
            if (!std::filesystem::exists(Path(target), ec) || ec) {
                OutputDebugStringW(L"[DotIsle][Security] 桌面小组件本地启动目标不存在，已拒绝打开\n");
                return;
            }
        }
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(widget.hwnd,L"open",target.c_str(),nullptr,nullptr,SW_SHOWNORMAL)) <= 32) {
            OutputDebugStringW(L"[DotIsle][Desktop] ShellExecuteW 打开桌面小组件目标失败\n");
        }
        return;
    }
    if (choice>=30 && choice<=32) value.SetNamedValue(L"size",str(choice==30 ? L"small" : choice==31 ? L"medium" : L"large"));
    if (choice==33 || choice==34) value.SetNamedValue(L"material",str(choice==33 ? L"solidLight" : L"solidDark"));
    if (choice==35) value.SetNamedValue(L"opacity",num(1));
    if (choice==36) {
        value.SetNamedValue(L"locked",flag(!widget.locked));
        value.SetNamedValue(L"x",num(widget.x));
        value.SetNamedValue(L"y",num(widget.y));
    }
    if (choice==38) {
        sendWidgetCommand(L"widgetRemove",value);
        return;
    }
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

UINT monitorDpiForPoint(int x, int y) {
    HMONITOR mon = MonitorFromPoint({x, y}, MONITOR_DEFAULTTONEAREST);
    UINT dx = 96, dy = 96;
    if (mon && SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
        return mm_runtime::sanitizeDpi(dx);
    }
    return 96;
}

std::vector<mm_runtime::MonitorGeometry> enumerateWidgetMonitors() {
    std::vector<mm_runtime::MonitorGeometry> list;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(mon, &info)) {
            mm_runtime::MonitorGeometry g{};
            g.id = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(mon));
            g.workArea = {info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom};
            g.monitorBounds = {info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.bottom};
            g.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
            UINT dx = 96, dy = 96;
            if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
                g.dpi = mm_runtime::sanitizeDpi(dx);
            }
            reinterpret_cast<std::vector<mm_runtime::MonitorGeometry>*>(lp)->push_back(g);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&list));
    return list;
}

std::vector<desktop_widget::WidgetDisplayDescriptor> enumerateWidgetDisplayDescriptors(const Object& parsedRoot) {
    std::vector<desktop_widget::WidgetDisplayDescriptor> list;
    std::unordered_map<std::string, std::string> deviceToId;
    if (parsedRoot) {
        if (auto dispArr = namedArr(parsedRoot, L"displays")) {
            for (uint32_t i = 0; i < dispArr.Size(); ++i) {
                if (dispArr.GetAt(i).ValueType() != JsonValueType::Object) continue;
                auto dObj = dispArr.GetObjectAt(i);
                const std::string dev = wideToUtf8(safeField(dObj, L"device"));
                const std::string id = wideToUtf8(safeField(dObj, L"id"));
                if (!dev.empty() && !id.empty()) {
                    deviceToId[dev] = id;
                }
            }
        }
    }
    struct EnumCtx {
        std::vector<desktop_widget::WidgetDisplayDescriptor>* out;
        const std::unordered_map<std::string, std::string>* deviceToId;
    } ctx{&list, &deviceToId};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lp);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(mon, &info)) {
            desktop_widget::WidgetDisplayDescriptor d{};
            d.device = wideToUtf8(info.szDevice);
            if (auto it = c->deviceToId->find(d.device); it != c->deviceToId->end()) {
                d.id = it->second;
            } else {
                d.id = d.device;
            }
            d.workArea = {info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom};
            d.monitorBounds = {info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.bottom};
            d.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
            UINT dx = 96, dy = 96;
            if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
                d.dpi = mm_runtime::sanitizeDpi(dx);
            }
            c->out->push_back(std::move(d));
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return list;
}

void positionWidget(WidgetWindow& widget, RECT rect, bool save) {
    widget.x = rect.left;
    widget.y = rect.top;
    const UINT nextDpi = monitorDpiForPoint(widget.x, widget.y);
    const bool dpiChanged = (nextDpi != widget.dpi);
    widget.dpi = nextDpi;
    if (dpiChanged) widget.dirty = true;
    widget.workArea = availableSpace(widget.x,widget.y);
    const auto sz = widget.pixels();
    SetWindowPos(widget.hwnd, HWND_BOTTOM, widget.x, widget.y, sz.cx, sz.cy, SWP_NOACTIVATE);
    if (!save) return;
    Object position;
    position.SetNamedValue(L"id",str(widget.id));
    position.SetNamedValue(L"x",num(widget.x));
    position.SetNamedValue(L"y",num(widget.y));
    if (!sendWidgetCommand(L"widgetUpdate",position)) {
        widget.needsPlacement = true;
        widget.dirty = true;
    }
    widget.autoPlace = false;
}

void arrangeWidgets(WidgetWindow& owner) {
    const auto work = availableSpace(owner.x,owner.y);
    std::vector<RECT> occupied;
    std::vector<WidgetWindow*> movable;
    for (auto* peer : *owner.peers) {
        if (!EqualRect(&peer->workArea,&work)) continue;
        if (peer->locked) occupied.push_back(peer->bounds());
        else movable.push_back(peer);
    }
    std::stable_sort(movable.begin(),movable.end(),[](auto* a, auto* b) {
        return a->pixels().cy > b->pixels().cy;
    });
    const auto reserved = occupied.size();
    for (auto* peer : movable) {
        auto rect = widget_grid::place(work,{peer->x,peer->y},peer->pixels(),peer->effectiveScale(),occupied,true);
        RECT overlap{};
        for (auto& other : occupied) if (IntersectRect(&overlap,&rect,&other)) {
            MessageBeep(MB_ICONWARNING);
            return;
        }
        occupied.push_back(rect);
    }
    for (size_t i = 0; i < movable.size(); ++i) positionWidget(*movable[i],occupied[reserved+i],true);
}
const ExtensionButton* widgetPluginHit(const WidgetWindow& widget, LPARAM position) {
    const float eff = widget.effectiveScale();
    const float x = GET_X_LPARAM(position)/eff, y = GET_Y_LPARAM(position)/eff;
    for (unsigned index = 0; index < widget.pluginButtons.size(); ++index) {
        if (extensionButtonBox(static_cast<float>(widget.w),static_cast<float>(widget.h),index,
            static_cast<unsigned>(widget.pluginButtons.size())).contains(x,y)) return &widget.pluginButtons[index];
    }
    return nullptr;
}

LRESULT CALLBACK widgetWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<WidgetWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp != 0) {
            if (self && self->dragging) {
                self->dragging = false;
                if (GetCapture() == hwnd) ReleaseCapture();
            }
            if (editor.window) {
                DestroyWindow(editor.window);
                editor.window = nullptr;
            }
            std::fflush(stdout);
            g_stop.store(true, std::memory_order_release);
            g_widgetMenuLifecycle.requestShutdown([hwnd] {
                EndMenu();
                SendMessageW(hwnd, WM_CANCELMODE, 0, 0);
            });
            {
                std::lock_guard wlk(g_wakeMutex);
                if (g_wakeEvent) SetEvent(g_wakeEvent);
            }
            PostQuitMessage(0);
        }
        return 0;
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
        if (self) {
            if (self->dragging) {
                self->dragging = false;
                const auto start = self->dragStartWin;
                positionWidget(*self,{start.x,start.y},false);
            }
            self->pressedPluginButton.clear();
            self->pressedTodo.clear();
            self->pressedAction = 0;
            self->pressedPluginId.clear();
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (self && (self->pressedAction=self->actionAt(lp))!=0) {
            SetCapture(hwnd);
            return 0;
        }
        if (self && !self->todoTargets.empty()) {
            self->pressedTodo = self->todoAt(lp);
            if (!self->pressedTodo.empty()) {
                SetCapture(hwnd);
                return 0;
            }
        }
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
            self->dragStartCursor = {GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd,&self->dragStartCursor);
            RECT r{};
            GetWindowRect(hwnd, &r);
            self->dragStartWin = {r.left, r.top};
            SetCapture(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (self && self->dragging && (wp & MK_LBUTTON)) {
            POINT cur{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd,&cur);
            self->x = self->dragStartWin.x + (cur.x - self->dragStartCursor.x);
            self->y = self->dragStartWin.y + (cur.y - self->dragStartCursor.y);
            SetWindowPos(hwnd, HWND_BOTTOM, self->x, self->y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (self && self->pressedAction) {
            const int action = std::exchange(self->pressedAction,0);
            ReleaseCapture();
            if (action==self->actionAt(lp)) {
                try { runWidgetAction(*self,action); } catch (...) { MessageBeep(MB_ICONWARNING); }
            }
            return 0;
        }
        if (self && !self->pressedTodo.empty()) {
            auto id = std::exchange(self->pressedTodo,Text{});
            ReleaseCapture();
            if (id==self->todoAt(lp)) {
                try {
                    Object value;
                    value.SetNamedValue(L"id",str(id));
                    value.SetNamedValue(L"completed",flag(true));
                    sendWidgetCommand(L"todoComplete",value);
                } catch (...) { MessageBeep(MB_ICONWARNING); }
            }
            return 0;
        }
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
                    std::vector<RECT> occupied;
                    for (auto* peer : *self->peers) {
                        if (peer != self && desktop_widget::widgetOccupiesCollisionSlot(peer->stackVisible)) {
                            occupied.push_back(peer->bounds());
                        }
                    }
                    const auto size = self->pixels();
                    const auto work = availableSpace(self->x + size.cx/2,self->y + size.cy/2);
                    const UINT targetDpi = monitorDpiForPoint(self->x + size.cx/2, self->y + size.cy/2);
                    if (self->dpi != targetDpi) {
                        self->dpi = targetDpi;
                        self->dirty = true;
                    }
                    const auto scaledSize = self->pixels();
                    auto rect = widget_grid::place(work,{self->x,self->y},scaledSize,self->effectiveScale(),occupied,false);
                    RECT overlap{};
                    for (auto& other : occupied) if (IntersectRect(&overlap,&rect,&other)) {
                        const auto start = self->dragStartWin;
                        positionWidget(*self,{start.x,start.y},false);
                        return 0;
                    }
                    positionWidget(*self,rect,true);
                } catch (...) { MessageBeep(MB_ICONWARNING); }
            }
        }
        return 0;
    case WM_DPICHANGED:
        if (self) {
            const UINT nextDpi = mm_runtime::sanitizeDpi(LOWORD(wp));
            if (self->dpi != nextDpi) {
                self->dpi = nextDpi;
                self->dirty = true;
                self->needsPlacement = true;
            }
            if (auto* suggested = reinterpret_cast<const RECT*>(lp); suggested && !self->dragging) {
                self->x = suggested->left;
                self->y = suggested->top;
                const auto sz = self->pixels();
                SetWindowPos(hwnd, HWND_BOTTOM, suggested->left, suggested->top, sz.cx, sz.cy, SWP_NOACTIVATE);
            }
            std::lock_guard wlk(g_wakeMutex);
            if (g_wakeEvent) SetEvent(g_wakeEvent);
        }
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (msg == WM_DISPLAYCHANGE || wp == SPI_SETWORKAREA) {
            if (self && self->peers) {
                for (auto* peer : *self->peers) {
                    if (!peer) continue;
                    peer->dpi = monitorDpiForPoint(peer->x, peer->y);
                    peer->needsPlacement = true;
                    peer->dirty = true;
                }
            } else if (self) {
                self->dpi = monitorDpiForPoint(self->x, self->y);
                self->needsPlacement = true;
                self->dirty = true;
            }
            std::lock_guard wlk(g_wakeMutex);
            if (g_wakeEvent) SetEvent(g_wakeEvent);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_WINDOWPOSCHANGING: {
        auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
        if (pos && !(pos->flags & SWP_NOZORDER)) pos->hwndInsertAfter = HWND_BOTTOM;
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void presentLayered(HWND hwnd, int x, int y, UINT w, UINT h, const std::vector<uint8_t>& bgra,
                    WidgetGdiSurface* gdiCache = nullptr) {
    if (!hwnd || w == 0 || h == 0 || bgra.size() < static_cast<size_t>(w) * h * 4) return;
    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return;
    struct ScreenDcGuard { HDC dc; ~ScreenDcGuard() { if (dc) ReleaseDC(nullptr, dc); } } screenGuard{screenDc};

    WidgetGdiSurface localSurface;
    WidgetGdiSurface& surface = gdiCache ? *gdiCache : localSurface;
    if (!surface.ensure(screenDc, w, h)) return;

    std::memcpy(surface.bits, bgra.data(), static_cast<size_t>(w) * h * 4);
    POINT ptDst{x, y};
    SIZE sz{static_cast<LONG>(w), static_cast<LONG>(h)};
    POINT ptSrc{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd, screenDc, &ptDst, &sz, surface.memDc, &ptSrc, 0, &bf, ULW_ALPHA);
}

void hashNamedJson(desktop_widget::ContentHasher& hasher, const Object& root, const wchar_t* key) {
    if (!root || !root.HasKey(key)) {
        hasher.mixByte(0);
        return;
    }
    hasher.mixByte(1);
    auto val = root.Lookup(key);
    auto strVal = val ? val.Stringify() : winrt::hstring{};
    hasher.mixString(std::wstring_view(strVal.c_str(), strVal.size()));
}

std::uint64_t computeWidgetRenderHash(
    const WidgetWindow& ww,
    const Object& parsedRoot,
    const Object& wdRoot,
    const desktop_widget::LocalClockTime& clockNow,
    std::uint64_t historyGeneration) {
    desktop_widget::ContentHasher h;
    h.mixString(ww.id);
    h.mixString(ww.kind);
    h.mixString(ww.size);
    h.mixString(ww.material);
    h.mixU32(ww.w);
    h.mixU32(ww.h);
    h.mixU32(static_cast<std::uint32_t>(std::lround(ww.opacity * 1000.f)));
    h.mixU32(static_cast<std::uint32_t>(std::lround(ww.scale * 1000.f)));
    h.mixU32(ww.dpi);
    h.mixU64(static_cast<std::uint64_t>(std::llround(ww.revision * 1000.0)));
    h.mixByte(ww.locked ? 1u : 0u);
    h.mixU32(static_cast<std::uint32_t>(ww.waterGoal));
    if (ww.config) {
        auto cfgStr = ww.config.Stringify();
        h.mixString(std::wstring_view(cfgStr.c_str(), cfgStr.size()));
    } else {
        h.mixByte(0);
    }
    if (wdRoot && wdRoot.HasKey(ww.id.c_str())) {
        hashNamedJson(h, wdRoot, ww.id.c_str());
    } else {
        h.mixByte(0);
    }
    const auto gran = desktop_widget::classifyWidgetTimeGranularity(ww.kind, ww.size);
    const bool isUptime = (ww.kind == L"uptime" || ww.kind == L"photoFrame");
    h.mixU64(desktop_widget::computeTimeBucket(gran, clockNow, isUptime));

    const auto& k = ww.kind;
    if (k == L"system" || k == L"systemPro" || k == L"cpuTemp" || k == L"diskSpeed" || k == L"netSpeed") {
        hashNamedJson(h, parsedRoot, L"systemMetrics");
        h.mixU64(historyGeneration);
    } else if (k == L"weather" || k == L"daylight") {
        hashNamedJson(h, parsedRoot, L"weather");
        hashNamedJson(h, parsedRoot, L"settings");
    } else if (k == L"music") {
        hashNamedJson(h, parsedRoot, L"media");
    } else if (k == L"focus" || k == L"pomodoro") {
        if (ww.timer) {
            auto tStr = ww.timer.Stringify();
            h.mixString(std::wstring_view(tStr.c_str(), tStr.size()));
        } else {
            h.mixByte(0);
        }
        hashNamedJson(h, parsedRoot, L"settings");
    } else if (k == L"todos" || k == L"calendar" || k == L"miniCalendar" || k == L"schedule") {
        hashNamedJson(h, parsedRoot, L"todos");
    } else if (k == L"today") {
        hashNamedJson(h, parsedRoot, L"todos");
        hashNamedJson(h, parsedRoot, L"systemMetrics");
        hashNamedJson(h, parsedRoot, L"weather");
    } else if (k == L"battery" || k == L"wireless") {
        hashNamedJson(h, parsedRoot, L"systemMetrics");
        hashNamedJson(h, parsedRoot, L"deviceBatteries");
    } else if (k == L"hydration" || k == L"waterGoal") {
        hashNamedJson(h, parsedRoot, L"reminderPlugins");
        hashNamedJson(h, parsedRoot, L"hydrationToday");
    } else if (k == L"activityRings") {
        hashNamedJson(h, parsedRoot, L"todos");
        hashNamedJson(h, parsedRoot, L"focusStats");
        hashNamedJson(h, parsedRoot, L"hydrationToday");
        hashNamedJson(h, parsedRoot, L"reminderPlugins");
    } else if (k == L"focusStats" || k == L"screenTime") {
        hashNamedJson(h, parsedRoot, k.c_str());
    } else if (k == L"aiQuota") {
        hashNamedJson(h, parsedRoot, L"aiQuota");
    } else if (k == L"volumeSlider") {
        hashNamedJson(h, parsedRoot, L"systemMetrics");
    } else if (k == L"clipboard") {
        h.mixU32(static_cast<std::uint32_t>(GetClipboardSequenceNumber()));
    } else if (k == L"whiteNoise") {
        h.mixByte(noiseOwner == ww.id ? 1u : 0u);
    } else if (k == L"plugin") {
        hashNamedJson(h, parsedRoot, L"plugins");
    } else if (k == L"photoFrame") {
        h.mixU64(g_photoCacheGeneration.load(std::memory_order_acquire));
    }
    return h.finish();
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
    for (unsigned i = 0; i < 8; ++i) if (!std::isfinite(input[i]) || input[i] < 0) return 0;
    for (unsigned i = 0; i < 2; ++i) {
        const auto* a = input + 4*i;
        const surface_layout::Axis axis{a[0],a[1],a[2],a[3]};
        auto track = axis.span(i == 0 ? columns : 1);
        output[i*2] = track.start;
        output[i*2+1] = track.length;
    }
    return 1;
}

__declspec(dllexport) ptrdiff_t dotisle_desktop_layout(const uint8_t* data, size_t len, uint8_t* out, size_t capacity) {
    CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
    if (!coGuard.ok()) {
        std::string err = R"({"error":"COM/WinRT 套间初始化失败"})";
        return writeOut(err.data(), err.size(), out, capacity);
    }
    try {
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
        // 纯字符串拼接错误响应：套间初始化失败（mode=None）时再构造 WinRT Object 会二次抛出
        // CO_E_NOTINITIALIZED 且穿透同级 catch(...)，直接越过 C ABI 边界终止进程。
        std::wstring wide(msg ? msg : L"未知错误");
        for (auto& ch : wide) {
            if (ch < 0x20 || ch == 0x7f || ch == L'"' || ch == L'\\') ch = L' ';
        }
        std::string err = R"({"error":")" + wideToUtf8(std::wstring_view(wide)) + R"("})";
        return writeOut(err.data(), err.size(), out, capacity);
    } catch (...) {
        std::string err = R"({"error":"布局几何计算失败"})";
        return writeOut(err.data(), err.size(), out, capacity);
    }
}

__declspec(dllexport) ptrdiff_t dotisle_desktop_preview(const uint8_t* data, size_t len, uint8_t* out, size_t capacity) {
    // CoScopeGuard 必须最先构造，确保 Object::Parse 在已初始化的 WinRT/COM 套间内执行，
    // 且 WidgetRenderData 中的所有 WinRT JsonObject 都在退出套间前析构。
    CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
    if (!coGuard.ok()) return -1;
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
                rd.kind = normalizeKind(field(p, L"kind", L"clock"));
                resolveWidgetSize(rd.kind,rd.size);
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
    g_widgetMenuLifecycle.requestShutdown([] {
        if (HWND menuHwnd = g_activeMenuHwnd.load(std::memory_order_acquire)) {
            PostMessageW(menuHwnd, WM_CANCELMODE, 0, 0);
        }
    });
    std::lock_guard wlk(g_wakeMutex);
    if (g_wakeEvent) SetEvent(g_wakeEvent);
}

__declspec(dllexport) int32_t dotisle_desktop_run(const uint8_t* /*pipe*/, size_t /*len*/) {
    try {
        g_widgetMenuLifecycle.reset();
        g_activeMenuHwnd.store(nullptr, std::memory_order_release);
        // CoScopeGuard 必须最先构造，确保所有 COM / WinRT 对象都在 CoUninitialize() 之前析构！
        CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
        if (!coGuard.ok()) return -1;
        HANDLE localWake = CreateEventW(nullptr, FALSE, TRUE, nullptr);
        {
            std::lock_guard wlk(g_wakeMutex);
            if (g_wakeEvent) CloseHandle(g_wakeEvent);
            g_wakeEvent = localWake;
        }
        struct WakeCleanup {
            ~WakeCleanup() noexcept {
                photoAsyncService().shutdown();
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
        photoAsyncService().restart();

        WNDCLASSW wc{};
        wc.lpfnWndProc = widgetWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"DotIsle.DesktopWidget.Native";
        RegisterClassW(&wc);

        ComPtr<IWICImagingFactory> wic;
        ComPtr<ID2D1Factory> d2d;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2d));

        const TextKit fonts;
        std::vector<uint8_t> sharedPixels;
        std::map<std::wstring, std::unique_ptr<WidgetWindow>> windows;
        std::vector<WidgetWindow*> peers;
        std::vector<desktop_widget::WidgetScheduleEntry> scheduleEntries;
        desktop_widget::WidgetPositionPersistQueue persistQueue{250};
        uint64_t seenVersion = 0;
        uint64_t historyGeneration = 0;
        Object parsedRoot{nullptr};

        auto flushPositionEntries = [&](const std::vector<desktop_widget::PendingWidgetPosition>& entries, std::uint64_t nowMs) {
            for (const auto& entry : entries) {
                std::wstring wid = utf8ToWide(reinterpret_cast<const uint8_t*>(entry.id.data()), entry.id.size());
                Object position;
                position.SetNamedValue(L"id", str(wid));
                position.SetNamedValue(L"x", num(entry.x));
                position.SetNamedValue(L"y", num(entry.y));
                if (!entry.displayId.empty()) {
                    Object dispPos;
                    std::wstring wdisp = utf8ToWide(reinterpret_cast<const uint8_t*>(entry.displayId.data()), entry.displayId.size());
                    dispPos.SetNamedValue(L"display", str(wdisp));
                    position.SetNamedValue(L"displayPosition", dispPos);
                }
                const bool wrote = sendWidgetCommand(L"widgetUpdate", position);
                if (!desktop_widget::persistWriteCommitted(wrote)) {
                    persistQueue.enqueue(entry.id, entry.x, entry.y, entry.displayId, nowMs);
                    if (auto wit = windows.find(wid); wit != windows.end()) {
                        wit->second->needsPlacement = true;
                        wit->second->dirty = true;
                    }
                    continue;
                }
                // Do not mark saved/hasSavedCoords here. The host may still reject
                // widgetUpdate (invalidSettings / pipe error after the stdout write).
                // Snapshot acknowledgeSaved is the source of truth; until then the
                // next sync re-enqueues if placed coordinates still differ.
            }
        };

        auto syncWidgets = [&](bool forceRepaint) -> std::uint32_t {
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
                        parsedRoot = Object::Parse(utf8ToWide(reinterpret_cast<const uint8_t*>(raw.data()), raw.size()));
                        snapshotUpdated = true;
                    } catch (...) {}
                }
            }
            if (!parsedRoot) return desktop_widget::kInfiniteWaitMs;

            if (snapshotUpdated) {
                auto sys = namedObj(parsedRoot, L"systemMetrics");
                if (sys) {
                    const wchar_t* keys[] = {L"cpuPercent", L"memoryPercent", L"gpuPercent", L"rxKiB", L"txKiB"};
                    bool anySample = false;
                    for (size_t i = 0; i < history.size(); ++i) {
                        auto& samples = history[i];
                        double value = reading(sys, keys[i]);
                        if (value < 0) {
                            if (!samples.empty()) {
                                samples.clear();
                                anySample = true;
                            }
                        } else {
                            samples.push_back(static_cast<float>(i < 3 ? value / 100 : value));
                            if (samples.size() > 60) samples.erase(samples.begin());
                            anySample = true;
                        }
                    }
                    if (anySample) ++historyGeneration;
                }
            }

            bool widgetSystemOn = true;
            if (parsedRoot.HasKey(L"widgetSystemEnabled") &&
                parsedRoot.Lookup(L"widgetSystemEnabled").ValueType() == JsonValueType::Boolean) {
                widgetSystemOn = parsedRoot.GetNamedBoolean(L"widgetSystemEnabled", true);
            }
            std::map<std::wstring, bool> alive;
            peers.clear();
            const ULONGLONG syncNowMs = GetTickCount64();
            if (widgetSystemOn) {
                const auto displayDescriptors = enumerateWidgetDisplayDescriptors(parsedRoot);
                auto arr = namedArr(parsedRoot, L"desktopWidgets");
                std::vector<desktop_widget::SmartStackMember> stackMembers;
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
                    resolveWidgetSize(kind,size);
                    auto [w, h] = widgetDimensions(size);
                    auto cfg = namedObj(item, L"config");
                    std::wstring nextDisplay;
                    if (auto dp = namedObj(item, L"displayPosition")) {
                        nextDisplay = safeField(dp, L"display");
                    }
                    std::wstring nextStackId = safeField(item, L"stackId");
                    int nextStackOrder = static_cast<int>(std::lround(item.GetNamedNumber(L"stackOrder", 0.0)));
                    stackMembers.push_back(desktop_widget::SmartStackMember{
                        wideToUtf8(id), wideToUtf8(nextStackId), nextStackOrder, false
                    });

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
                        ww->targetDisplay = nextDisplay;
                        ww->savedDisplay = nextDisplay;
                        ww->stackId = nextStackId;
                        ww->stackOrder = nextStackOrder;
                        ww->dpi = monitorDpiForPoint(ww->x, ww->y);
                        const auto initPx = ww->pixels();
                        if (!nextDisplay.empty()) {
                            const auto targetMatch = desktop_widget::resolveTargetMonitorMatch(
                                displayDescriptors, wideToUtf8(nextDisplay), ww->x, ww->y);
                            if (desktop_widget::shouldProjectOntoSavedMonitor(wideToUtf8(nextDisplay), targetMatch)) {
                                desktop_widget::projectPointIntoWorkArea(
                                    ww->x, ww->y, initPx.cx, initPx.cy, targetMatch.monitor->workArea);
                                ww->dpi = targetMatch.monitor->dpi;
                            }
                        } else {
                            const auto monitors = enumerateWidgetMonitors();
                            const auto clamped = mm_runtime::clampWindowRectToMonitors(
                                {ww->x, ww->y, ww->x + initPx.cx, ww->y + initPx.cy}, monitors, false);
                            ww->x = clamped.left;
                            ww->y = clamped.top;
                            ww->dpi = monitorDpiForPoint(ww->x, ww->y);
                        }
                        ww->peers = &peers;
                        ww->dirty = true;
                        const auto createPx = ww->pixels();
                        ww->hwnd = CreateWindowExW(
                            WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                            L"DotIsle.DesktopWidget.Native", L"点屿小组件", WS_POPUP,
                            ww->x, ww->y, createPx.cx, createPx.cy,
                            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                        if (ww->hwnd) {
                            SetWindowLongPtrW(ww->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ww.get()));
                            SetWindowPos(ww->hwnd, HWND_BOTTOM, ww->x, ww->y, createPx.cx, createPx.cy,
                                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
                        }
                        it = windows.emplace(id, std::move(ww)).first;
                    } else {
                        if (it->second->kind != kind || it->second->size != size || it->second->w != w || it->second->h != h ||
                            it->second->scale!=scale || it->second->material != material || std::abs(it->second->opacity - opacity) > 0.001f) {
                            it->second->needsPlacement |= it->second->w != w || it->second->h != h || it->second->scale != scale;
                            it->second->kind = kind;
                            it->second->size = size;
                            it->second->material = material;
                            it->second->opacity = opacity;
                            it->second->w = w;
                            it->second->h = h;
                            it->second->scale = scale;
                            it->second->dirty = true;
                        }
                        if (it->second->targetDisplay != nextDisplay) {
                            it->second->targetDisplay = nextDisplay;
                            it->second->savedDisplay = nextDisplay;
                            it->second->needsPlacement = true;
                            it->second->dirty = true;
                        }
                        if (it->second->stackId != nextStackId || it->second->stackOrder != nextStackOrder) {
                            it->second->stackId = nextStackId;
                            it->second->stackOrder = nextStackOrder;
                            it->second->needsPlacement = true;
                            it->second->dirty = true;
                        }
                        it->second->config = cfg;
                    }
                    auto& widget=*it->second;
                    widget.syncClipboardListener();
                    double revision=item.GetNamedNumber(L"revision",0);
                    if (widget.revision != revision) {
                        widget.revision = revision;
                        widget.dirty = true;
                    }
                    if (kind==L"hydration" || kind==L"waterGoal") {
                        auto water=namedObj(namedObj(parsedRoot,L"reminderPlugins"),L"hydration");
                        int nextGoal = static_cast<int>(reading(water,L"dailyGoalMl",2000));
                        if (widget.waterGoal != nextGoal) {
                            widget.waterGoal = nextGoal;
                            widget.dirty = true;
                        }
                    }
                    bool nextLocked = item.GetNamedBoolean(L"locked",false);
                    if (widget.locked != nextLocked) {
                        widget.locked = nextLocked;
                        widget.dirty = true;
                    }
                    if (kind==L"focus" || kind==L"pomodoro") {
                        auto timer = activeTimer(parsedRoot);
                        const auto previous = safeField(widget.timer,L"clock");
                        if (previous!=safeField(timer,L"clock")) {
                            widget.dirty = true;
                            widget.previousClock.clear();
                            BOOL motion = FALSE;
                            auto settings = namedObj(parsedRoot,L"settings");
                            const bool animate = !settings || (settings.GetNamedBoolean(L"Animation",true) && !settings.GetNamedBoolean(L"ReduceMotionEnabled",false));
                            if (animate && timer && widget.timer && timer.GetNamedBoolean(L"running",false) &&
                                widget.timer.GetNamedBoolean(L"running",false) && field(timer,L"id")==field(widget.timer,L"id") &&
                                SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&motion,0) && motion) {
                                widget.previousClock = previous;
                                widget.tickStarted = GetTickCount64();
                            }
                        }
                        if (!timer || !timer.GetNamedBoolean(L"running",false)) widget.previousClock.clear();
                        widget.timer = timer;
                    }
                    peers.push_back(&widget);
                    const bool hasXY = item.HasKey(L"x") && item.HasKey(L"y");
                    const POINT saved{static_cast<long>(item.GetNamedNumber(L"x",24)),
                                      static_cast<long>(item.GetNamedNumber(L"y",24))};
                    persistQueue.acknowledgeSaved(wideToUtf8(widget.id), saved.x, saved.y, wideToUtf8(nextDisplay));
                    if (!widget.dragging && (saved.x != widget.saved.x || saved.y != widget.saved.y || widget.hasSavedCoords != hasXY)) {
                        widget.saved = saved;
                        widget.hasSavedCoords = hasXY;
                        widget.x = saved.x;
                        widget.y = saved.y;
                        widget.needsPlacement = true;
                        widget.autoPlace = !hasXY;
                    }
                    if (!widget.dragging) {
                        RECT area = availableSpace(widget.x,widget.y);
                        if (!widget.targetDisplay.empty()) {
                            const auto targetMatch = desktop_widget::resolveTargetMonitorMatch(
                                displayDescriptors, wideToUtf8(widget.targetDisplay), widget.x, widget.y);
                            if (targetMatch.monitor) {
                                area = {targetMatch.monitor->workArea.left, targetMatch.monitor->workArea.top,
                                        targetMatch.monitor->workArea.right, targetMatch.monitor->workArea.bottom};
                            }
                        }
                        const UINT curDpi = monitorDpiForPoint(widget.x, widget.y);
                        if (curDpi != widget.dpi) {
                            widget.dpi = curDpi;
                            widget.needsPlacement = true;
                            widget.dirty = true;
                        }
                        widget.needsPlacement |= !EqualRect(&area,&widget.workArea);
                    }
                }
                const auto stackDecisions = desktop_widget::resolveSmartStackVisibility(stackMembers);
                for (auto* widget : peers) {
                    const std::string utf8Id = wideToUtf8(widget->id);
                    bool visible = true;
                    if (auto sit = stackDecisions.find(utf8Id); sit != stackDecisions.end()) {
                        visible = sit->second.visible;
                    }
                    if (widget->stackVisible != visible) {
                        widget->stackVisible = visible;
                        if (widget->hwnd) {
                            ShowWindow(widget->hwnd, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
                        }
                        if (visible) widget->dirty = true;
                    }
                }
                // Reserve locked and settled windows before placing new or resized cards.
                auto priority = [](const WidgetWindow* widget) {
                    if (widget->locked || widget->dragging) return 0;
                    if (!widget->needsPlacement) return 1;
                    return widget->autoPlace ? 3 : 2;
                };
                std::stable_sort(peers.begin(),peers.end(),[&](auto* a,auto* b) { return priority(a) < priority(b); });
                std::vector<RECT> occupied;
                for (auto* widget : peers) {
                    if (!widget->stackVisible) continue;
                    if (!widget->dragging && widget->needsPlacement) {
                        RECT workRect = availableSpace(widget->x, widget->y);
                        const std::string savedTargetDisplay = wideToUtf8(widget->targetDisplay);
                        const auto targetMatch = desktop_widget::resolveTargetMonitorMatch(
                            displayDescriptors, savedTargetDisplay, widget->x, widget->y);
                        if (targetMatch.monitor) {
                            workRect = {targetMatch.monitor->workArea.left, targetMatch.monitor->workArea.top,
                                        targetMatch.monitor->workArea.right, targetMatch.monitor->workArea.bottom};
                            const auto px = widget->pixels();
                            if (desktop_widget::shouldProjectOntoSavedMonitor(savedTargetDisplay, targetMatch)) {
                                desktop_widget::projectPointIntoWorkArea(
                                    widget->x, widget->y, px.cx, px.cy, targetMatch.monitor->workArea);
                            }
                        }
                        const std::string persistDispId = desktop_widget::persistableDisplayId(savedTargetDisplay, targetMatch);
                        auto rect = widget_grid::place(workRect,{widget->x,widget->y},
                            widget->pixels(),widget->effectiveScale(),occupied,widget->autoPlace,widget->locked);
                        positionWidget(*widget,rect,false);
                        if (desktop_widget::shouldPersistPlacedPosition(
                                rect.left, rect.top, widget->saved.x, widget->saved.y,
                                widget->hasSavedCoords, persistDispId, wideToUtf8(widget->savedDisplay))) {
                            persistQueue.enqueue(wideToUtf8(widget->id), rect.left, rect.top, persistDispId, syncNowMs);
                        }
                        widget->needsPlacement = false;
                        widget->autoPlace = false;
                        widget->dirty = true;
                    }
                    occupied.push_back(widget->bounds());
                }
                flushPositionEntries(persistQueue.collectDue(syncNowMs), syncNowMs);
            }

            for (auto it = windows.begin(); it != windows.end();) {
                if (!alive.contains(it->first)) {
                    persistQueue.remove(wideToUtf8(it->first));
                    if (editor.widget==it->second.get()) {
                        editor.widget = nullptr;
                        if (editor.window) DestroyWindow(editor.window);
                    }
                    if (noiseOwner==it->first) toggleNoise(noiseOwner);
                    it = windows.erase(it);
                } else {
                    ++it;
                }
            }

            SYSTEMTIME localSt{};
            GetLocalTime(&localSt);
            const ULONGLONG nowMs = GetTickCount64();
            desktop_widget::LocalClockTime clockNow{
                localSt.wYear, localSt.wMonth, localSt.wDay,
                localSt.wHour, localSt.wMinute, localSt.wSecond, localSt.wMilliseconds,
                nowMs
            };

            scheduleEntries.clear();
            scheduleEntries.reserve(windows.size());
            auto wdRoot = namedObj(parsedRoot, L"widgetData");

            if (wic && d2d && fonts.dw) {
                for (auto& [id, ww] : windows) {
                    if (!ww->hwnd || !ww->stackVisible) continue;
                    const bool flipActive = !ww->previousClock.empty();
                    const std::uint64_t renderHash = computeWidgetRenderHash(*ww, parsedRoot, wdRoot, clockNow, historyGeneration);
                    const bool needPaint = desktop_widget::shouldRepaintWidget(
                        forceRepaint || ww->dirty,
                        ww->hasPaintedOnce,
                        flipActive,
                        renderHash,
                        ww->lastRenderHash);

                    bool stillFlipping = false;
                    std::uint32_t flipRemainingMs = 0;
                    if (needPaint) {
                        WidgetRenderData rd;
                        if (flipActive) {
                            const ULONGLONG elapsedMs = nowMs >= ww->tickStarted ? (nowMs - ww->tickStarted) : 0ULL;
                            rd.tickMix = std::min(1.f, static_cast<float>(elapsedMs) / 210.f);
                            rd.previousClock = ww->previousClock;
                            if (rd.tickMix < 1.f) {
                                stillFlipping = true;
                                flipRemainingMs = elapsedMs < 210ULL ? static_cast<std::uint32_t>(210ULL - elapsedMs) : 1u;
                            } else {
                                ww->previousClock.clear();
                            }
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
                        if (wdRoot) rd.widgetData = namedObj(wdRoot, id.c_str());
                        rd.now = localSt;
                        const float effScale = ww->effectiveScale();
                        const auto pxSz = ww->pixels();
                        if (renderCardToBitmap(wic.Get(), d2d.Get(), fonts, ww->w, ww->h, rd, sharedPixels, nullptr, effScale, &ww->renderSurface)) {
                            ww->todoTargets = std::move(targets);
                            ww->pluginButtons = ww->kind == L"plugin" ? desktopPluginButtons(desktopPlugin(parsedRoot,safeField(rd.config,L"pluginId"))) : std::vector<ExtensionButton>{};
                            presentLayered(ww->hwnd, ww->x, ww->y, static_cast<UINT>(pxSz.cx), static_cast<UINT>(pxSz.cy), sharedPixels, &ww->gdiSurface);
                            ww->dirty = false;
                            ww->hasPaintedOnce = true;
                            ww->lastRenderHash = renderHash;
                        }
                    }

                    desktop_widget::WidgetScheduleEntry entry{};
                    entry.granularity = desktop_widget::classifyWidgetTimeGranularity(ww->kind, ww->size);
                    entry.isUptime = (ww->kind == L"uptime" || ww->kind == L"photoFrame");
                    entry.clockFlipAnimating = stillFlipping;
                    entry.clockFlipRemainingMs = flipRemainingMs;
                    scheduleEntries.push_back(entry);
                }
            }

            SYSTEMTIME afterSt{};
            GetLocalTime(&afterSt);
            const std::uint64_t afterTickMs = GetTickCount64();
            desktop_widget::LocalClockTime afterNow{
                afterSt.wYear, afterSt.wMonth, afterSt.wDay,
                afterSt.wHour, afterSt.wMinute, afterSt.wSecond, afterSt.wMilliseconds,
                afterTickMs
            };
            const std::uint32_t schedWait = desktop_widget::computeDesktopWaitTimeoutMs(scheduleEntries, afterNow);
            if (auto persistWait = persistQueue.nextWaitMs(afterTickMs)) {
                return std::min(schedWait, *persistWait);
            }
            return schedWait;
        };

        while (!g_stop.load(std::memory_order_acquire)) {
            const std::uint32_t waitTimeoutMs = syncWidgets(false);
            if (localWake) {
                MsgWaitForMultipleObjectsEx(1, &localWake, waitTimeoutMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            } else {
                MsgWaitForMultipleObjectsEx(0, nullptr, waitTimeoutMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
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

        flushPositionEntries(persistQueue.flushAll(), GetTickCount64());
        if (editor.window) DestroyWindow(editor.window);
        if (!noiseOwner.empty()) toggleNoise(noiseOwner);
        history={};
        windows.clear();
        parsedRoot = nullptr;
        d2d.Reset();
        wic.Reset();
        return 0;
    } catch (...) {
        return -1;
    }
}

__declspec(dllexport) int32_t dotisle_desktop_verify(const uint8_t* path, size_t len) {
    // 外层 CoScopeGuard 复用单一 WinRT/COM 套间，避免循环内 90+ 次渲染重复销毁工厂缓存与套间。
    CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
    if (!coGuard.ok()) return 5;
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
        PreviewRenderContext verifyCtx;
        if (!verifyCtx.init()) return 2;
        for (const auto& [kind, size] : kAll) {
            for (const wchar_t* mat : {L"solidLight", L"solidDark"}) {
                WidgetRenderData rd;
                rd.kind = kind;
                rd.size = size;
                rd.material = mat;
                GetLocalTime(&rd.now);
                auto [w, h] = widgetDimensions(size);
                std::vector<uint8_t> png;
                if (!renderPreviewPng(w, h, rd, png, &verifyCtx) || png.empty()) return 2;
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
