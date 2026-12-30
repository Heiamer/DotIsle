#include "widget_grid.h"
#include "desktop_widget_scheduler.h"
#include "desktop_widget_session_core.h"
#include "desktop_widget_sync.h"
#include "desktop_widget_stack_peek_core.h"
#include "desktop_widget_interaction_core.h"
#include "declarative_widget_core.h"
#include "desktop_render_cache.h"
#include "desktop_widget_glass_core.h"
#include "desktop_backdrop_win32.h"
#include "desktop_widget_lunar.h"
#include "async_asset_cache.h"
#include "photo_render_cache.h"
#include "multimonitor_runtime_core.h"
#include "launch_target_security.h"
#include "quota_logos.h"
#include "session_lifecycle.h"
#include "store.h"
#include "handles.h"
#include "utf8_util.h"
#include "accessibility_core.h"
#include "accessibility_contrast_core.h"
#include "accessibility_uia.h"
#ifdef DOTISLE_HAS_SKIA
#include "skia_widgets.h"
#include "yoga_skia_ui.h"
#endif
#include <d2d1_1.h>
#include <dwrite_3.h>
#include <shellapi.h>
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
#include <memory>
#include <mutex>
#include <optional>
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
#include <wtsapi32.h>
#pragma comment(lib,"winmm.lib")
#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"wtsapi32.lib")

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
std::atomic<uint64_t> g_wallpaperInvalidateSeq{0};
std::atomic<bool> g_desktopSessionSuspended{false};
std::atomic<uint64_t> g_sessionRecoverySeq{0};
UINT g_taskbarCreatedMsg = 0;
std::mutex g_desktopSessionMutex;
island::desktop_widget::DesktopSessionState g_desktopSessionState;

void handleDesktopSystemEvent(island::desktop_widget::DesktopSystemEvent ev) noexcept {
    island::desktop_widget::DesktopSessionTransition tr{};
    {
        std::lock_guard lk(g_desktopSessionMutex);
        tr = g_desktopSessionState.onEvent(ev);
    }
    g_desktopSessionSuspended.store(tr.suspended, std::memory_order_release);
    if (tr.invalidateWallpaper) {
        g_wallpaperInvalidateSeq.fetch_add(1, std::memory_order_release);
    }
    if (tr.markNeedsPlacement || tr.markDirty || tr.reanchorBottom) {
        g_sessionRecoverySeq.fetch_add(1, std::memory_order_release);
    }
    if (tr.wakeLoop) {
        std::lock_guard wlk(g_wakeMutex);
        if (g_wakeEvent) SetEvent(g_wakeEvent);
    }
}

LRESULT CALLBACK desktopHostSentinelWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_taskbarCreatedMsg != 0 && msg == g_taskbarCreatedMsg) {
        handleDesktopSystemEvent(island::desktop_widget::DesktopSystemEvent::TaskbarCreated);
        return 0;
    }
    switch (msg) {
    case WM_WTSSESSION_CHANGE:
        switch (wp) {
        case WTS_SESSION_LOCK:
            handleDesktopSystemEvent(island::desktop_widget::DesktopSystemEvent::SessionLock);
            break;
        case WTS_SESSION_UNLOCK:
            handleDesktopSystemEvent(island::desktop_widget::DesktopSystemEvent::SessionUnlock);
            break;
        case WTS_CONSOLE_CONNECT:
            handleDesktopSystemEvent(island::desktop_widget::DesktopSystemEvent::ConsoleConnect);
            break;
        case WTS_REMOTE_CONNECT:
            handleDesktopSystemEvent(island::desktop_widget::DesktopSystemEvent::RemoteConnect);
            break;
        default:
            break;
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMSUSPEND) {
            handleDesktopSystemEvent(island::desktop_widget::DesktopSystemEvent::PowerSuspend);
        } else if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
            handleDesktopSystemEvent(island::desktop_widget::DesktopSystemEvent::PowerResume);
        }
        return TRUE;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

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
    return island::utf8::wideToUtf8(ws);
}

std::wstring utf8ToWide(const uint8_t* data, size_t len) {
    return island::utf8::utf8ToWide(data, len);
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
           kind==L"worldClock" || kind==L"aiQuota" || kind==L"photoFrame" || kind==L"appFolder" || kind==L"plugin" ||
           kind==L"glassClock" || kind==L"lunarCalendar" || kind==L"moonPhase" ||
           kind==L"vinylRecord" || kind==L"weatherForecast" ||
           kind==L"polaroidMemories" || kind==L"aiAgentBoard" || kind==L"flipClock" || kind==L"declarative";
}

void resolveWidgetSize(std::wstring_view kind, std::wstring& size) {
    if (size==L"large" || size==L"4x4" || size==L"Large") size = supportsLargeWidget(kind) ? L"large" : L"medium";
}

std::pair<UINT, UINT> widgetDimensions(std::wstring_view size) {
    using widget_grid::extent;
    if (size == L"small" || size == L"Small" || size == L"2x2") return {extent(2), extent(2)};
    if (size == L"medium" || size == L"Medium" || size == L"4x2") return {extent(4), extent(2)};
    if (size == L"large" || size == L"Large" || size == L"4x4") return {extent(4), extent(4)};
    if (size == L"xlarge" || size == L"XLarge" || size == L"4x8") return {extent(8), extent(4)};
    // 通用 WxH 动态网格解析：完整覆盖 1x1 / 2x1 / 1x2 / 2x3 / 4x1 / 4x8 及 2x2..7x2 自由拉宽
    const auto sep = size.find_first_of(L"xX×*");
    if (sep != std::wstring_view::npos && sep > 0 && sep + 1 < size.size()) {
        int cols = _wtoi(std::wstring(size.substr(0, sep)).c_str());
        int rows = _wtoi(std::wstring(size.substr(sep + 1)).c_str());
        if (cols >= 1 && cols <= 8 && rows >= 1 && rows <= 8) {
            return {static_cast<UINT>(extent(cols)), static_cast<UINT>(extent(rows))};
        }
    }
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

struct ActionTarget {
    Box box;
    int action = 0;
};

struct AiTarget {
    Box box{};
    std::wstring verb; // L"approve" | L"reject" | L"focus"
    std::wstring sessionId;
};

struct DeclTarget {
    Box box{};
    std::string actionId;
};

struct WidgetRenderData {
    Text previousClock;
    float tickMix = 1.f;
    std::vector<TodoTarget>* todoTargets = nullptr;
    std::optional<std::vector<ActionTarget>>* actionTargets = nullptr;
    std::vector<desktop_widget::SliderHitSpec>* sliderTargets = nullptr;
    std::vector<AiTarget>* aiTargets = nullptr;
    std::vector<DeclTarget>* declTargets = nullptr;
    std::wstring kind;
    std::wstring size;
    std::wstring id;
    std::wstring material = L"solidDark";
    float opacity = 1.0f;
    bool systemDark = false;
    desktop_glass::GlassParams glassParams{};
    desktop_glass::MonetPalette monetPalette{};
    const desktop_glass::BgraImage* backdrop = nullptr;
    SYSTEMTIME now{};
    Object snapshot{nullptr};
    Object config{nullptr};
    Object widgetData{nullptr};
    int stackSize = 1;
    int stackIndex = 0;
    bool hovered = false;
    float cursorNormX = 0.5f;
    float cursorNormY = 0.5f;
};

desktop_glass::GlassParams parseGlassParamsFromSnapshot(const Object& snapshot) {
    desktop_glass::GlassParams params;
    auto settings = namedObj(snapshot, L"settings");
    auto glass = namedObj(settings, L"DesktopWidgetGlass");
    if (!glass) return params;
    params.backdropMode = desktop_glass::parseBackdropMode(safeField(glass, L"backdropMode", L"wallpaper"));
    params.refraction = static_cast<float>(glass.GetNamedNumber(L"refraction", params.refraction));
    params.dispersion = static_cast<float>(glass.GetNamedNumber(L"dispersion", params.dispersion));
    params.blur = static_cast<float>(glass.GetNamedNumber(L"blur", params.blur));
    params.saturation = static_cast<float>(glass.GetNamedNumber(L"saturation", params.saturation));
    params.specularAngle = static_cast<float>(glass.GetNamedNumber(L"specularAngle", params.specularAngle));
    params.borderEnabled = glass.GetNamedBoolean(L"borderEnabled", params.borderEnabled);
    params.tintStrength = static_cast<float>(glass.GetNamedNumber(L"tintStrength", params.tintStrength));
    params.pauseOnOccluded = glass.GetNamedBoolean(L"pauseOnOccluded", params.pauseOnOccluded);
    params.liveCaptureFps = static_cast<std::uint32_t>(std::lround(glass.GetNamedNumber(L"liveCaptureFps", static_cast<double>(params.liveCaptureFps))));
    params.cornerPreset = desktop_glass::parseCornerPreset(safeField(glass, L"cornerPreset", L"medium"));
    params.widgetTheme = desktop_glass::parseWidgetTheme(safeField(glass, L"widgetTheme", L"default"));
    params.marginLeft = static_cast<int>(std::lround(glass.GetNamedNumber(L"marginLeft", static_cast<double>(params.marginLeft))));
    params.marginTop = static_cast<int>(std::lround(glass.GetNamedNumber(L"marginTop", static_cast<double>(params.marginTop))));
    params.marginRight = static_cast<int>(std::lround(glass.GetNamedNumber(L"marginRight", static_cast<double>(params.marginRight))));
    params.marginBottom = static_cast<int>(std::lround(glass.GetNamedNumber(L"marginBottom", static_cast<double>(params.marginBottom))));
    params.customFontFamily = safeField(glass, L"customFontFamily", L"");
    params.clamp();
    return params;
}

RECT applyDesktopMargins(RECT work, const desktop_glass::GlassParams& gp) {
    RECT out = work;
    const long availW = work.right - work.left;
    const long availH = work.bottom - work.top;
    if (availW > gp.marginLeft + gp.marginRight + 240) {
        out.left += gp.marginLeft;
        out.right -= gp.marginRight;
    }
    if (availH > gp.marginTop + gp.marginBottom + 180) {
        out.top += gp.marginTop;
        out.bottom -= gp.marginBottom;
    }
    return out;
}

bool isSnapshotDarkTheme(const Object& snapshot) {
    auto settings = namedObj(snapshot, L"settings");
    const std::wstring theme = safeField(settings, L"SettingsTheme", L"System");
    if (theme == L"Dark") return true;
    if (theme == L"Light") return false;
    DWORD appsLight = 1;
    DWORD sz = sizeof(appsLight);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &appsLight, &sz) == ERROR_SUCCESS) {
        return appsLight == 0;
    }
    return false;
}

void extractWeatherCardHints(const WidgetRenderData& d, int& outCode, bool& outDay) {
    outCode = 0;
    outDay = (d.now.wHour >= 6 && d.now.wHour < 19);
    auto wd = d.widgetData ? d.widgetData : namedObj(d.snapshot, L"weather");
    if (!wd) return;
    if (wd.HasKey(L"code") && wd.Lookup(L"code").ValueType() == JsonValueType::Number) {
        outCode = static_cast<int>(std::lround(wd.GetNamedNumber(L"code", 0.0)));
    }
    if (wd.HasKey(L"day") && wd.Lookup(L"day").ValueType() == JsonValueType::Number) {
        outDay = wd.GetNamedNumber(L"day", 1.0) >= 0.5;
    } else if (wd.HasKey(L"isDay") && wd.Lookup(L"isDay").ValueType() == JsonValueType::Boolean) {
        outDay = wd.GetNamedBoolean(L"isDay", outDay);
    }
}

AppleTokens tokensFor(const WidgetRenderData& d, bool hasBackdropPref = false, bool preferDarkText = false) {
    AppleTokens t;
    const auto hc = accessibility::contrast::querySystemHighContrastPalette();
    if (hc.enabled) {
        t.light = !hc.darkSurface;
        t.cardAlpha = 1.0f;
        t.cardBg = hc.windowBg;
        t.cardBgTop = hc.windowBg;
        t.cardBgBot = hc.windowBg;
        t.border = hc.border;
        t.borderAlpha = 1.0f;
        t.textPrimary = hc.windowText;
        t.textSecondary = hc.windowText;
        t.textSecondaryAlpha = 1.0f;
        t.textTertiary = hc.disabledText;
        t.textTertiaryAlpha = 1.0f;
        t.divider = hc.border;
        t.dividerAlpha = 1.0f;
        t.trackBg = hc.windowText;
        t.trackBgAlpha = 0.55f;
        t.pillBg = hc.buttonFace;
        t.pillBgAlpha = 1.0f;
        t.actionBg = hc.buttonFace;
        t.actionBgAlpha = 1.0f;
        t.sliderTrack = hc.border;
        t.sliderFill = hc.highlight;
        t.red = hc.highlight;
        t.blue = hc.highlight;
        t.green = hc.highlight;
        t.cyan = hc.highlight;
        t.pink = hc.highlight;
        t.orange = hc.highlight;
        t.purple = hc.highlight;
        return t;
    }
    const auto mat = desktop_glass::parseMaterialKind(d.material, d.systemDark);
    t.cardAlpha = std::clamp(d.opacity, 0.05f, 1.0f);

    if (mat == desktop_glass::WidgetMaterialKind::ColorCard) {
        int code = 0;
        bool isDay = true;
        extractWeatherCardHints(d, code, isDay);
        const auto pal = desktop_glass::computeDynamicCardPalette(
            d.kind, code, isDay, safeField(d.config, L"noteColor"), safeField(d.config, L"cardColor"));
        t.light = pal.preferDarkText;
        t.cardBg = pal.topRgb;
        t.cardBgTop = pal.topRgb;
        t.cardBgBot = pal.bottomRgb;
        if (t.light) {
            t.border = 0xffffffu;
            t.borderAlpha = 0.58f;
            t.textPrimary = 0x1a1d24u;
            t.textSecondary = 0x2c3340u;
            t.textSecondaryAlpha = 0.72f;
            t.textTertiary = 0x3b4454u;
            t.textTertiaryAlpha = 0.48f;
            t.divider = 0x1a1d24u;
            t.dividerAlpha = 0.10f;
            t.trackBg = 0x1a1d24u;
            t.trackBgAlpha = 0.14f;
            t.pillBg = 0xffffffu;
            t.pillBgAlpha = 0.48f;
            t.actionBg = 0xffffffu;
            t.actionBgAlpha = 0.54f;
            t.sliderTrack = 0xdbe4f0u;
            t.sliderFill = 0x1a1d24u;
            t.red = kRedLight;
            t.blue = kBlueLight;
            t.green = kGreenLight;
            t.cyan = kCyanLight;
            t.pink = kPinkLight;
            t.orange = kOrange;
            t.purple = kPurple;
        } else {
            t.border = 0xffffffu;
            t.borderAlpha = 0.24f;
            t.textPrimary = 0xffffffu;
            t.textSecondary = 0xf4f7ffu;
            t.textSecondaryAlpha = 0.78f;
            t.textTertiary = 0xe8efffu;
            t.textTertiaryAlpha = 0.52f;
            t.divider = 0xffffffu;
            t.dividerAlpha = 0.14f;
            t.trackBg = 0xffffffu;
            t.trackBgAlpha = 0.20f;
            t.pillBg = 0xffffffu;
            t.pillBgAlpha = 0.16f;
            t.actionBg = 0xffffffu;
            t.actionBgAlpha = 0.20f;
            t.sliderTrack = 0x3a4a68u;
            t.sliderFill = 0xffffffu;
        }
        return t;
    }

    if (mat == desktop_glass::WidgetMaterialKind::LiquidGlass ||
        mat == desktop_glass::WidgetMaterialKind::MonetFrost) {
        t.light = hasBackdropPref ? preferDarkText : d.monetPalette.preferDarkText;
        t.cardBg = t.light ? d.monetPalette.lightTintRgb : d.monetPalette.darkTintRgb;
        t.cardBgTop = t.cardBg;
        t.cardBgBot = t.cardBg;
        if (t.light) {
            t.border = 0xffffffu;
            t.borderAlpha = 0.55f;
            t.textPrimary = 0x14171cu;
            t.textSecondary = 0x262c36u;
            t.textSecondaryAlpha = 0.72f;
            t.textTertiary = 0x2c3440u;
            t.textTertiaryAlpha = 0.48f;
            t.divider = 0x14171cu;
            t.dividerAlpha = 0.10f;
            t.trackBg = 0x14171cu;
            t.trackBgAlpha = 0.14f;
            t.pillBg = 0xffffffu;
            t.pillBgAlpha = 0.44f;
            t.actionBg = 0xffffffu;
            t.actionBgAlpha = 0.52f;
            t.sliderTrack = 0xd8dee6u;
            t.sliderFill = 0x14171cu;
            t.red = kRedLight;
            t.blue = kBlueLight;
            t.green = kGreenLight;
            t.cyan = kCyanLight;
            t.pink = kPinkLight;
            t.orange = kOrange;
            t.purple = kPurple;
        } else {
            t.border = 0xffffffu;
            t.borderAlpha = 0.26f;
            t.textPrimary = 0xffffffu;
            t.textSecondary = 0xf2f5fcu;
            t.textSecondaryAlpha = 0.78f;
            t.textTertiary = 0xe8edf8u;
            t.textTertiaryAlpha = 0.50f;
            t.divider = 0xffffffu;
            t.dividerAlpha = 0.14f;
            t.trackBg = 0xffffffu;
            t.trackBgAlpha = 0.20f;
            t.pillBg = 0xffffffu;
            t.pillBgAlpha = 0.14f;
            t.actionBg = 0xffffffu;
            t.actionBgAlpha = 0.18f;
            t.sliderTrack = 0x454a54u;
            t.sliderFill = 0xffffffu;
        }
        return t;
    }

    t.light = (mat == desktop_glass::WidgetMaterialKind::SolidLight);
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

// AWStatus 语义色阈值映射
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

// AWRing: 宽厚圆头进度环（同色 20% 底轨 + 100% 亮色进度弧）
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

    // 同色 20% 透明底轨
    strokeArc(usableRad, fillRgb, 0.20f);
    strokeArc(usableRad * std::clamp(fraction, 0.f, 1.f), fillRgb, 1.f);
}

// AWSparkline: 渐变填充面积折线图（30%->2% 垂直渐变 + 2pt 圆头线 + 末端高亮圆点）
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
        // 末端高亮数据点
        rt->FillEllipse(D2D1::Ellipse(pLast, 3.0f, 3.0f), brush);
    }
}

// AWBar: 全圆角胶囊进度条（同色 20% 轨道 + 高饱和填充 + 可选白色均速刻度线）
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

// AWBarChart: 圆角柱状图（未高亮 35% 透明，高亮 100% 实色）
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
    } else if (name == L"prev") {
        // 标准苹果矢量上一首（左竖条 + 左指三角）
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - r * 0.66f, cy - r * 0.52f, cx - r * 0.44f, cy + r * 0.52f), 1.f, 1.f), brush);
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx - r * 0.36f, cy), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(D2D1::Point2F(cx + r * 0.56f, cy - r * 0.54f));
            s->AddLine(D2D1::Point2F(cx + r * 0.56f, cy + r * 0.54f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
    } else if (name == L"next") {
        // 标准苹果矢量下一首（右指三角 + 右竖条）
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
            s->BeginFigure(D2D1::Point2F(cx + r * 0.36f, cy), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(D2D1::Point2F(cx - r * 0.56f, cy - r * 0.54f));
            s->AddLine(D2D1::Point2F(cx - r * 0.56f, cy + r * 0.54f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s->Close())) rt->FillGeometry(g.Get(), brush);
        }
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + r * 0.44f, cy - r * 0.52f, cx + r * 0.66f, cy + r * 0.52f), 1.f, 1.f), brush);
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
            static_cast<std::uint32_t>(DWRITE_FONT_WEIGHT_SEMI_BOLD),
            static_cast<std::uint32_t>(DWRITE_TEXT_ALIGNMENT_CENTER),
            false,
            true,
            true);
        std::lock_guard lk(mu);
        ensureInitializedLocked();
        if (!dw) return nullptr;
        if (auto it = formats.find(key); it != formats.end()) {
            return it->second;
        }
        ComPtr<IDWriteTextFormat> fmt;
        // 彻底淘汰老旧 Consolas，优先使用圆润现代 Google Sans Flex / Segoe UI Variable Display
        if (customFonts && hasGoogleSans) {
            dw->CreateTextFormat(L"Google Sans Flex", customFonts.Get(), DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", &fmt);
        }
        if (!fmt) {
            dw->CreateTextFormat(L"Segoe UI Variable Display", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", &fmt);
        }
        if (!fmt) {
            dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", &fmt);
        }
        if (fmt) {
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
        // 完整保留 Light(300) / Regular(400) / Medium(500) / SemiBold(600) / Bold(700) 连续字重层次
        if (numericHero && weight <= DWRITE_FONT_WEIGHT_LIGHT) {
            // 轻字重数字优先使用 Windows 11 原生 Segoe UI Variable Display Light，还原苹果纤细优雅呼吸感
            dw->CreateTextFormat(L"Segoe UI Variable Display", nullptr, DWRITE_FONT_WEIGHT_LIGHT,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", &fmt);
        }
        if (!fmt && customFonts && numericHero && hasGoogleSans) {
            const auto gWeight = std::clamp(weight, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_FONT_WEIGHT_BOLD);
            dw->CreateTextFormat(L"Google Sans Flex", customFonts.Get(), gWeight, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", &fmt);
        } else if (!fmt && customFonts && hasNotoSC) {
            ComPtr<IDWriteFactory6> factory6;
            ComPtr<IDWriteTextFormat3> variable;
            const float wAxis = static_cast<float>(std::clamp(static_cast<int>(weight), 300, 700));
            DWRITE_FONT_AXIS_VALUE axis{DWRITE_FONT_AXIS_TAG_WEIGHT, wAxis};
            if (SUCCEEDED(dw->QueryInterface(IID_PPV_ARGS(&factory6))) &&
                SUCCEEDED(factory6->CreateTextFormat(L"Noto Sans SC", customFonts.Get(), &axis, 1, size, L"zh-CN", &variable))) {
                fmt = variable;
            }
        }
        if (!fmt) {
            dw->CreateTextFormat(numericHero ? L"Segoe UI Variable Display" : L"Microsoft YaHei UI", nullptr, weight,
                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &fmt);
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

// Apple WidgetKit 高质感实心/磨砂胶囊按钮（彻底告别廉价 1px 细蓝框透明按钮）
void drawMacWidgetButton(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const TextKit& tk,
                         float x, float y, float w, float h, std::wstring_view label,
                         uint32_t accentRgb, const AppleTokens& c, bool muted = false,
                         ID2D1Factory* d2d = nullptr, std::wstring_view glyph = L"") {
    const float r = h * 0.5f;
    const D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
    if (muted) {
        brush->SetColor(D2D1::ColorF(c.textPrimary, c.light ? 0.11f : 0.16f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), brush);
    } else {
        brush->SetColor(D2D1::ColorF(accentRgb, 0.96f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), brush);
        // 顶部柔和微高光，营造苹果原生按键立体感
        D2D1_GRADIENT_STOP stops[]{
            {0.0f, D2D1::ColorF(0xffffffu, 0.18f)},
            {0.55f, D2D1::ColorF(0xffffffu, 0.0f)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        ComPtr<ID2D1LinearGradientBrush> grad;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &coll)) &&
            SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x, y + h)),
                coll.Get(), &grad))) {
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), grad.Get());
        }
    }
    const uint32_t fgRgb = muted ? c.textPrimary : 0xffffffu;
    auto fmt = tk.make(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (d2d && !glyph.empty() && w >= 66.f) {
        const float iconCx = x + w * 0.5f - 18.f;
        drawGlyph(d2d, rt, brush, glyph, iconCx, y + h * 0.5f, 10.f, fgRgb, 0.96f);
        drawText(rt, brush, fmt.Get(), label, D2D1::RectF(x + w * 0.5f - 10.f, y, x + w - 4.f, y + h), fgRgb, 0.98f);
    } else {
        drawText(rt, brush, fmt.Get(), label, D2D1::RectF(x + kSpaceXS, y, x + w - kSpaceXS, y + h), fgRgb, 0.98f);
    }
}

// 苹果风格分层多色矢量天气图标（暖金太阳光晕 + 柔白层次云朵 / 晴空雨滴）
void drawLayeredWeatherIcon(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                            float cx, float cy, float size, int weatherCode, bool isDay, const AppleTokens& c) {
    const float r = size * 0.5f;
    const bool isClear = (weatherCode == 0);
    const bool isRain = (weatherCode >= 51 && weatherCode <= 67) || (weatherCode >= 80 && weatherCode <= 99);
    const bool isCloudy = !isClear;

    if (isClear || (isDay && !isRain)) {
        const float sx = isCloudy ? (cx - r * 0.24f) : cx;
        const float sy = isCloudy ? (cy - r * 0.22f) : cy;
        const float sr = isCloudy ? (r * 0.36f) : (r * 0.44f);
        const uint32_t sunRgb = isDay ? 0xFFB830u : 0xFDE68Au;
        brush->SetColor(D2D1::ColorF(sunRgb, 0.22f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), sr * 1.48f, sr * 1.48f), brush);
        brush->SetColor(D2D1::ColorF(sunRgb, 0.96f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), sr, sr), brush);
        if (isClear && isDay) {
            auto cap = roundStroke(d2d);
            brush->SetColor(D2D1::ColorF(0xFFD15Cu, 0.92f));
            for (int i = 0; i < 8; ++i) {
                const float a = static_cast<float>(i) * kPi * 0.25f;
                rt->DrawLine(
                    D2D1::Point2F(sx + std::cos(a) * sr * 1.28f, sy + std::sin(a) * sr * 1.28f),
                    D2D1::Point2F(sx + std::cos(a) * sr * 1.66f, sy + std::sin(a) * sr * 1.66f),
                    brush, std::max(1.6f, size * 0.055f), cap.Get());
            }
        }
    }
    if (isCloudy) {
        const float cloudY = isRain ? (cy - r * 0.08f) : (cy + r * 0.08f);
        const uint32_t cloudRgb = c.light ? 0xF8FAFCu : 0xFFFFFFu;
        const uint32_t shadeRgb = c.light ? 0xCBD5E1u : 0xCBD5E1u;
        // 底层微妙投影边缘，保证浅色背景上白云同样立体清晰
        brush->SetColor(D2D1::ColorF(shadeRgb, c.light ? 0.55f : 0.20f));
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.60f, cloudY + r * 0.04f, cx + r * 0.62f, cloudY + r * 0.42f), r * 0.19f, r * 0.19f),
            brush);
        brush->SetColor(D2D1::ColorF(cloudRgb, 0.95f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.28f, cloudY + r * 0.08f), r * 0.34f, r * 0.30f), brush);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.28f, cloudY + r * 0.10f), r * 0.32f, r * 0.28f), brush);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.04f, cloudY - r * 0.14f), r * 0.38f, r * 0.34f), brush);
        rt->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(cx - r * 0.56f, cloudY + r * 0.02f, cx + r * 0.56f, cloudY + r * 0.38f), r * 0.18f, r * 0.18f),
            brush);
        if (isRain) {
            auto cap = roundStroke(d2d);
            brush->SetColor(D2D1::ColorF(0x38BDF8u, 0.95f));
            for (int i = -1; i <= 1; ++i) {
                const float rx = cx + static_cast<float>(i) * r * 0.32f;
                rt->DrawLine(
                    D2D1::Point2F(rx, cloudY + r * 0.52f),
                    D2D1::Point2F(rx - r * 0.11f, cloudY + r * 0.84f),
                    brush, std::max(1.7f, size * 0.055f), cap.Get());
            }
        }
    }
}

// 苹果质感柔和落日双层曲线山脉艺术封面（无实拍封面时呈现高级夕阳山峦氛围）
void drawMusicCoverArt(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                       float x, float y, float size, float radius, bool playing) {
    const D2D1_RECT_F rc = D2D1::RectF(x, y, x + size, y + size);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, radius, radius);
    D2D1_GRADIENT_STOP skyStops[]{
        {0.0f, D2D1::ColorF(0xF6A16Eu, 1.0f)},
        {0.50f, D2D1::ColorF(0xD86D8Cu, 1.0f)},
        {1.0f, D2D1::ColorF(0x523482u, 1.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> coll;
    ComPtr<ID2D1LinearGradientBrush> grad;
    if (SUCCEEDED(rt->CreateGradientStopCollection(skyStops, 3, &coll)) &&
        SUCCEEDED(rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x + size * 0.20f, y + size)),
            coll.Get(), &grad))) {
        rt->FillRoundedRectangle(rr, grad.Get());
    } else {
        brush->SetColor(D2D1::ColorF(0x6C4378u, 1.0f));
        rt->FillRoundedRectangle(rr, brush);
    }
    ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
    ComPtr<ID2D1Layer> coverLayer;
    if (SUCCEEDED(d2d->CreateRoundedRectangleGeometry(rr, &clipGeo)) &&
        SUCCEEDED(rt->CreateLayer(nullptr, &coverLayer))) {
        rt->PushLayer(D2D1::LayerParameters(rc, clipGeo.Get()), coverLayer.Get());
        // 温暖落日圆盘 + 外层柔晕
        const float cx = x + size * 0.50f;
        const float sunY = y + size * 0.56f;
        brush->SetColor(D2D1::ColorF(0xFEF3C7u, playing ? 0.28f : 0.18f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, sunY), size * 0.28f, size * 0.28f), brush);
        brush->SetColor(D2D1::ColorF(0xFFF3C4u, playing ? 0.96f : 0.85f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, sunY), size * 0.17f, size * 0.17f), brush);

        // 远山平滑曲线（柔紫红）
        ComPtr<ID2D1PathGeometry> hill1;
        ComPtr<ID2D1GeometrySink> s1;
        if (SUCCEEDED(d2d->CreatePathGeometry(&hill1)) && SUCCEEDED(hill1->Open(&s1))) {
            s1->BeginFigure(D2D1::Point2F(x - 2.f, y + size * 0.72f), D2D1_FIGURE_BEGIN_FILLED);
            s1->AddBezier(D2D1::BezierSegment(
                D2D1::Point2F(x + size * 0.30f, y + size * 0.58f),
                D2D1::Point2F(x + size * 0.68f, y + size * 0.60f),
                D2D1::Point2F(x + size + 2.f, y + size * 0.70f)));
            s1->AddLine(D2D1::Point2F(x + size + 2.f, y + size + 2.f));
            s1->AddLine(D2D1::Point2F(x - 2.f, y + size + 2.f));
            s1->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s1->Close())) {
                brush->SetColor(D2D1::ColorF(0x8A3B7Eu, 0.82f));
                rt->FillGeometry(hill1.Get(), brush);
            }
        }
        // 近山平滑曲线（深邃暮紫）
        ComPtr<ID2D1PathGeometry> hill2;
        ComPtr<ID2D1GeometrySink> s2;
        if (SUCCEEDED(d2d->CreatePathGeometry(&hill2)) && SUCCEEDED(hill2->Open(&s2))) {
            s2->BeginFigure(D2D1::Point2F(x - 2.f, y + size * 0.80f), D2D1_FIGURE_BEGIN_FILLED);
            s2->AddBezier(D2D1::BezierSegment(
                D2D1::Point2F(x + size * 0.36f, y + size * 0.70f),
                D2D1::Point2F(x + size * 0.70f, y + size * 0.78f),
                D2D1::Point2F(x + size + 2.f, y + size * 0.72f)));
            s2->AddLine(D2D1::Point2F(x + size + 2.f, y + size + 2.f));
            s2->AddLine(D2D1::Point2F(x - 2.f, y + size + 2.f));
            s2->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (SUCCEEDED(s2->Close())) {
                brush->SetColor(D2D1::ColorF(0x47256Bu, 0.94f));
                rt->FillGeometry(hill2.Get(), brush);
            }
        }
        rt->PopLayer();
    }
    // 微妙 1px 玻璃内边框
    brush->SetColor(D2D1::ColorF(0xFFFFFFu, 0.28f));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 0.5f, y + 0.5f, x + size - 0.5f, y + size - 0.5f), radius, radius), brush, 0.9f);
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

using photo_cache::PhotoFrame;

#ifdef DOTISLE_HAS_SKIA
std::mutex coverMutex;
Text lastCoverPath;
std::shared_ptr<const desktop_glass::BgraImage> lastCoverImage;
#endif

struct PhotoAsyncService {
    std::mutex catalogMu;
    island::async_cache::PhotoFolderCatalogCache catalog{16, 60'000ULL};
    island::photo_cache::PhotoValidationTracker validationTracker{island::photo_cache::kDefaultValidationTtlMs};
    island::photo_cache::PhotoLastGoodFrameCache lastGoodFrames{island::photo_cache::kDefaultLastGoodEntries};
    island::async_cache::AsyncAssetLoader<
        island::async_cache::PhotoRequestKey,
        PhotoFrame,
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
                  /*maxCacheBytes=*/photo_cache::kPhotoCacheBytes,
                  /*maxQueueDepth=*/16,
                  /*maxNegativeEntries=*/64,
                  /*failureCooldownMs=*/15'000ULL,
              },
              [this](const island::async_cache::PhotoRequestKey& key) { return loadPhotoOnWorker(key); },
              [](const PhotoFrame& f) { return f && f->valid(); },
              [](const PhotoFrame& f) { return f->byteSize(); },
              [this](const island::async_cache::PhotoRequestKey& key) {
                  validationTracker.markFresh(key, GetTickCount64());
                  g_photoCacheGeneration.fetch_add(1, std::memory_order_release);
                  std::lock_guard wlk(g_wakeMutex);
                  if (g_wakeEvent) SetEvent(g_wakeEvent);
              },
              []() {
                  tlPhotoComInitialized() = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
              },
              []() {
                  if (tlPhotoComInitialized()) {
                      tlPhotoComInitialized() = false;
                      CoUninitialize();
                  }
              }) {}

    static bool& tlPhotoComInitialized() noexcept {
        thread_local bool initialized = false;
        return initialized;
    }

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

    PhotoFrame currentFrame(const async_cache::PhotoRequestKey& key, std::uint64_t nowMs) {
        loader.ensureRunning();
        const auto lookup = loader.tryGetOrEnqueue(key, nowMs);
        if (lookup.status == async_cache::AsyncLookupStatus::Ready && lookup.value) {
            const auto& frame = *lookup.value;
            lastGoodFrames.put(key.folder, frame);
            scheduleBackgroundValidation(key, *frame, nowMs);
            return frame;
        }
        if (lookup.status == async_cache::AsyncLookupStatus::Pending) {
            return lastGoodFrames.get(key.folder);
        }
        lastGoodFrames.erase(key.folder);
        return nullptr;
    }

    std::optional<PhotoFrame> loadPhotoOnWorker(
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
        // Keep 2x sampling when possible. A frame must fit the cache before WIC allocates it.
        constexpr double maxPixels = photo_cache::kPhotoCacheBytes / 4u;
        const double sampling = std::min({2.0, 4096.0 / std::max(dw, dh),
                                          std::sqrt(maxPixels / (static_cast<double>(dw) * dh))});
        const UINT scaledW = std::max<UINT>(1u, static_cast<UINT>(dw * sampling));
        const UINT scaledH = std::max<UINT>(1u, static_cast<UINT>(dh * sampling));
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
        if (totalBytes > photo_cache::kPhotoCacheBytes) return std::nullopt;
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
        return std::make_shared<const async_cache::DecodedPhotoFrame>(std::move(out));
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
    const uint64_t nowMs = GetTickCount64();
    island::async_cache::PhotoRequestKey key{
        folder,
        static_cast<uint32_t>(std::max(1L, std::lround(w))),
        static_cast<uint32_t>(std::max(1L, std::lround(h))),
        nowMs / 60000ULL,
    };
    const auto frameToDraw = svc.currentFrame(key, nowMs);
    if (!frameToDraw) return false;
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

#include "desktop_widget_showcase_cards.h"

void paintWidgetContent(ID2D1Factory* d2d, ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                        const TextKit& tk, float w, float h, const WidgetRenderData& d, const AppleTokens& c,
                        PhotoRenderSurfaceCache* photoSurfaceCache = nullptr) {
    if (showcase_cards::paintShowcaseWidget(d2d, rt, brush, tk, w, h, d, c)) {
        return;
    }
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
    // #01 时钟（Apple HIG 重绘）：2x2 沿超椭圆内缘排布 60 精细表盘刻度 + 现代无衬线大时钟，彻底去除丑陋红灰粗短棍；4x2 纪念碑式大时钟 + 农历日期
    if (k == L"clock") {
        const auto lun = desktop_astro::solarToLunar(d.now.wYear, d.now.wMonth, d.now.wDay);
        const auto lunText = lun.monthName + lun.dayName;
        const auto dateShort = std::format(L"{}月{}日 {}", d.now.wMonth, d.now.wDay, weekdayCn(d.now.wDayOfWeek));
        const auto dateWithLunar = dateShort + L" · " + lunText;
        if (isTall) {
            auto dateFmt = tk.make(13.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            auto timeFont = tk.make(64.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, dateFmt.Get(), dateWithLunar, D2D1::RectF(pad, 22.f, w - pad, 42.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, timeFont.Get(), formatTimeHM(d.now), D2D1::RectF(pad, 46.f, w - pad, 126.f), c.textPrimary);
            drawDivider(rt, brush, pad + 6.f, w - pad - 6.f, 144.f, c);
            monthGrid(pad, 174.f, w - 2.f * pad, h - pad, true);
        } else if (isWide) {
            auto dateFmt = tk.make(13.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            auto timeFont = tk.make(72.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, dateFmt.Get(), dateWithLunar, D2D1::RectF(pad, 24.f, w - pad, 44.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, timeFont.Get(), formatTimeHM(d.now), D2D1::RectF(pad, 50.f, w - pad, 138.f), c.textPrimary);
        } else {
            // 2x2 极简数字刻度（对标高级内缩悬浮超椭圆刻度环，四周留足呼吸空间，零压抑感）
            const int activeSec = static_cast<int>(d.now.wSecond);
            const float inset = 22.f;
            const float ringSide = w - inset * 2.f;
            drawSquircleTicks(d2d, rt, brush, inset, inset, ringSide, activeSec, 60,
                              c.textPrimary, c.textSecondary, c.textSecondaryAlpha * 0.36f);
            auto timeFont = tk.make(35.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            wchar_t hm[16]{};
            swprintf_s(hm, L"%d:%02u", d.now.wHour, d.now.wMinute);
            drawText(rt, brush, timeFont.Get(), hm, D2D1::RectF(inset + 8.f, h * 0.5f - 24.f, w - inset - 8.f, h * 0.5f + 24.f), c.textPrimary);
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
        const float secSmooth = static_cast<float>(d.now.wSecond) + static_cast<float>(d.now.wMilliseconds) / 1000.f;
        const float sAng = secSmooth * kPi / 30.f;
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
        const auto lun = desktop_astro::solarToLunar(d.now.wYear, d.now.wMonth, d.now.wDay);
        const auto lunText = lun.monthName + lun.dayName;
        const auto month = std::format(L"{}月", d.now.wMonth);
        const auto nextStr = nextTask(d);
        const bool hasAgenda = (nextStr != L"今日暂无待办");
        auto drawAgendaSlot = [&](float ax, float ay, float aw, float ah) {
            const float sr = std::min(10.f, ah * 0.36f);
            // 浅底玻璃用纯净奶白半透明微槽 + 细白高光描边，彻底告别灰脏底块
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.46f : 0.11f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ax, ay, ax + aw, ay + ah), sr, sr), brush);
            if (c.light) {
                brush->SetColor(D2D1::ColorF(0xffffffu, 0.58f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ax + 0.5f, ay + 0.5f, ax + aw - 0.5f, ay + ah - 0.5f), sr, sr), brush, 0.8f);
            }
            brush->SetColor(D2D1::ColorF(hasAgenda ? c.red : c.blue, hasAgenda ? 0.92f : 0.72f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ax + 6.f, ay + 5.f, ax + 9.f, ay + ah - 5.f), 1.5f, 1.5f), brush);
            auto fSlot = tk.make(11.f, hasAgenda ? DWRITE_FONT_WEIGHT_MEDIUM : DWRITE_FONT_WEIGHT_NORMAL);
            drawText(rt, brush, fSlot.Get(), hasAgenda ? nextStr : L"今日日程清爽",
                     D2D1::RectF(ax + 15.f, ay, ax + aw - 8.f, ay + ah),
                     hasAgenda ? c.textPrimary : c.textSecondary, hasAgenda ? 0.96f : c.textSecondaryAlpha);
        };
        if (isTall) {
            auto heading = tk.make(22.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            auto lunFmt = tk.make(12.f, DWRITE_FONT_WEIGHT_NORMAL);
            drawText(rt, brush, heading.Get(), month, D2D1::RectF(pad, 14.f, 110.f, 46.f), c.red);
            drawText(rt, brush, lunFmt.Get(), lunText, D2D1::RectF(pad + 54.f, 20.f, w - 92.f, 42.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fNumR.Get(), std::to_wstring(d.now.wYear), D2D1::RectF(w - 92.f, 16.f, w - pad, 44.f), c.textSecondary, c.textSecondaryAlpha);
            monthGrid(12.f, 78.f, w - 24.f, h - 58.f, false);
            drawAgendaSlot(pad, h - 46.f, w - 2.f * pad, 30.f);
        } else if (isWide) {
            const float leftW = 132.f;
            auto fHdr = tk.make(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            auto fDay = tk.make(54.f, DWRITE_FONT_WEIGHT_LIGHT, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            auto fLun = tk.make(11.f, DWRITE_FONT_WEIGHT_NORMAL);
            drawText(rt, brush, fHdr.Get(), weekdayCn(d.now.wDayOfWeek) + L" · " + month, D2D1::RectF(pad, 16.f, pad + leftW, 34.f), c.red);
            drawText(rt, brush, fDay.Get(), std::to_wstring(d.now.wDay), D2D1::RectF(pad - 2.f, 32.f, pad + leftW, 96.f), c.textPrimary);
            drawText(rt, brush, fLun.Get(), lunText, D2D1::RectF(pad, 96.f, pad + leftW, 112.f), c.textSecondary, c.textSecondaryAlpha);
            drawAgendaSlot(pad, 118.f, leftW, 28.f);
            drawDivider(rt, brush, 156.f, 156.f, 22.f, c); // 保持极简空气感
            monthGrid(162.f, 38.f, w - 176.f, h - 14.f, true);
        } else {
            // 2x2 Apple Calendar：左上苹果红星期月份 + 右上精致农历 + 左中轻字重大日期 + 底部全宽日程微胶囊
            auto fHdr = tk.make(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            auto fLunR = tk.make(11.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
            auto fDay = tk.make(56.f, DWRITE_FONT_WEIGHT_LIGHT, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawText(rt, brush, fHdr.Get(), weekdayCn(d.now.wDayOfWeek) + L" " + month, D2D1::RectF(pad, 16.f, w - 58.f, 35.f), c.red);
            drawText(rt, brush, fLunR.Get(), lunText, D2D1::RectF(w - 72.f, 17.f, w - pad, 34.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fDay.Get(), std::to_wstring(d.now.wDay), D2D1::RectF(pad - 2.f, 36.f, w - pad, 102.f), c.textPrimary);
            drawAgendaSlot(pad, h - 44.f, w - 2.f * pad, 28.f);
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
            const bool isDayNow = (d.now.wHour >= 6 && d.now.wHour < 19);
            drawText(rt, brush, fTitle.Get(), city.empty() ? (k == L"daylight" ? L"日照轨迹" : L"天气") : city,
                     D2D1::RectF(pad, 16.f, w - pad, 36.f), c.textPrimary);
            if (isSmall) {
                drawLayeredWeatherIcon(d2d, rt, brush, w * 0.5f, h * 0.47f, 52.f, k == L"daylight" ? 0 : 2, isDayNow, c);
                brush->SetColor(D2D1::ColorF(c.textPrimary, c.light ? 0.06f : 0.10f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, h - 42.f, w - pad, h - 16.f), 9.f, 9.f), brush);
                drawText(rt, brush, fCenterWhisp.Get(), city.empty() ? L"轻点设置城市" : safeField(data, L"error", L"同步中…"),
                         D2D1::RectF(pad + 4.f, h - 42.f, w - pad - 4.f, h - 16.f), c.textSecondary, c.textSecondaryAlpha);
            } else {
                drawLayeredWeatherIcon(d2d, rt, brush, 66.f, h * 0.54f, 64.f, k == L"daylight" ? 0 : 2, isDayNow, c);
                auto fHintTitle = tk.make(15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                drawText(rt, brush, fHintTitle.Get(), city.empty() ? L"暂未配置所在城市" : city,
                         D2D1::RectF(124.f, 52.f, w - pad, 74.f), c.textPrimary);
                drawText(rt, brush, fSub.Get(), city.empty() ? L"在控制中心设置城市后自动同步" : safeField(data, L"error", L"正在同步实时气象…"),
                         D2D1::RectF(124.f, 78.f, w - pad, 104.f), c.textSecondary, c.textSecondaryAlpha);
            }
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
        const uint32_t glyphCol = (wCode == 0) ? kAmber : (wCode >= 61 ? c.blue : c.cyan);
        const double temp = reading(data, L"temperature");
        const bool hasRange = data.HasKey(L"low") && data.HasKey(L"high");
        const double lo = reading(data,L"low",temp), hi = reading(data,L"high",temp);
        const float tempPos = static_cast<float>(std::clamp((temp-lo)/std::max(1.,hi-lo),0.,1.));
        const Text tempNum = std::format(L"{:.0f}°",temp);
        const bool isDayWeather = (d.now.wHour >= 6 && d.now.wHour < 19);
        if (isTall) {
            drawText(rt,brush,fTitle.Get(),city.empty() ? L"天气" : city+stale,D2D1::RectF(pad,16,w-pad,39),c.textPrimary);
            auto hero = tk.make(68,DWRITE_FONT_WEIGHT_LIGHT,DWRITE_TEXT_ALIGNMENT_LEADING,false,true);
            drawText(rt,brush,hero.Get(),tempNum,D2D1::RectF(pad,43,w-96,130),c.textPrimary);
            drawLayeredWeatherIcon(d2d, rt, brush, w - 58.f, 82.f, 58.f, wCode, isDayWeather, c);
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
            drawText(rt, brush, fTitle.Get(), city.empty() ? L"天气" : city + stale, D2D1::RectF(pad, 16.f, w - 52.f, 36.f), c.textPrimary);
            drawLayeredWeatherIcon(d2d, rt, brush, w - pad - 16.f, 28.f, 28.f, wCode, isDayWeather, c);
            auto hero = tk.make(46,DWRITE_FONT_WEIGHT_LIGHT,DWRITE_TEXT_ALIGNMENT_LEADING,false,true);
            drawText(rt,brush,hero.Get(),tempNum,D2D1::RectF(pad,38,w-pad,94),c.textPrimary);
            drawText(rt,brush,fTitle.Get(),condText,D2D1::RectF(pad,99,w-pad,121),c.textPrimary);
            if (hasRange) drawText(rt,brush,fWhisper.Get(),std::format(L"最高 {:.0f}°  最低 {:.0f}°",hi,lo),
                D2D1::RectF(pad,122,w-pad,146),c.textSecondary,c.textSecondaryAlpha);
        } else {
            drawText(rt, brush, fTitle.Get(), city.empty() ? L"天气" : city + stale, D2D1::RectF(pad, 16.f, 184.f, 36.f), c.textPrimary);
            auto heroM = tk.make(50.f, DWRITE_FONT_WEIGHT_LIGHT, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            drawText(rt,brush,heroM.Get(),tempNum,D2D1::RectF(pad,38,190,100),c.textPrimary);
            drawText(rt,brush,fSub.Get(),hasRange ? std::format(L"{} · 最低 {:.0f}° / 最高 {:.0f}°",condText,lo,hi) : condText,
                D2D1::RectF(pad,106,198,126),c.textSecondary,c.textSecondaryAlpha);
            if (hasRange) drawRangeBar(rt,brush,pad,134,164,5,0,tempPos,c,glyphCol);
            // 右栏：分层多色气象图标 + 日出/日落时间
            const float rx = 204.f;
            drawLayeredWeatherIcon(d2d, rt, brush, rx + 58.f, 48.f, 46.f, wCode, isDayWeather, c);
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
        Text artist = safeField(m,L"artist", m ? L"" : L"打开音乐应用开始聆听");
        bool playing = m && m.GetNamedBoolean(L"playing",false);
        double duration = reading(m,L"duration");
        double progress = duration>0 ? std::clamp(reading(m,L"position")/duration,0.,1.) : 0;
        auto fmtSec = [](double seconds) {
            const int v = static_cast<int>(std::clamp(seconds, 0., 359999.));
            return std::format(L"{}:{:02}", v / 60, v % 60);
        };
        if (isTall) {
            const float artSz = 128.f;
            drawMusicCoverArt(d2d, rt, brush, (w - artSz) * 0.5f, 24.f, artSz, 22.f, playing);
            auto heading = tk.make(19.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, heading.Get(), track, D2D1::RectF(pad, 166.f, w - pad, 194.f), c.textPrimary);
            drawText(rt, brush, fCenterWhisp.Get(), artist, D2D1::RectF(pad, 194.f, w - pad, 214.f), c.textSecondary, c.textSecondaryAlpha);
            drawRangeBar(rt, brush, pad, 232.f, w - 2.f * pad, 4.f, 0.f, float(progress), c, c.textPrimary);
            auto timeFont = tk.make(11.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            auto timeFontR = tk.make(11.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
            if (duration > 0) {
                drawText(rt, brush, timeFont.Get(), fmtSec(duration * progress), D2D1::RectF(pad, 242.f, pad + 56.f, 258.f), c.textSecondary, c.textSecondaryAlpha);
                drawText(rt, brush, timeFontR.Get(), fmtSec(duration), D2D1::RectF(w - pad - 56.f, 242.f, w - pad, 258.f), c.textSecondary, c.textSecondaryAlpha);
            }
            const float cx = w * 0.5f, cy = 290.f;
            brush->SetColor(D2D1::ColorF(c.textPrimary, c.light ? 0.10f : 0.16f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 22.f, 22.f), brush);
            drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", cx, cy, 16.f, c.textPrimary);
            drawGlyph(d2d, rt, brush, L"prev", cx - 64.f, cy, 16.f, c.textPrimary, 0.86f);
            drawGlyph(d2d, rt, brush, L"next", cx + 64.f, cy, 16.f, c.textPrimary, 0.86f);
            return;
        }
        if (isSmall) {
            const float artR = std::min(16.f, innerRadius(pad));
            drawMusicCoverArt(d2d, rt, brush, pad, pad, 56.f, artR, playing);

            brush->SetColor(D2D1::ColorF(playing ? c.red : c.textPrimary, playing ? 0.96f : (c.light ? 0.10f : 0.16f)));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(w - pad - 16.f, pad + 16.f), 16.f, 16.f), brush);
            drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", w - pad - 16.f, pad + 16.f, 11.5f, playing ? 0xffffffu : c.textPrimary);

            drawText(rt, brush, fTitle.Get(), track, D2D1::RectF(pad, 88.f, w - pad, 108.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(), artist, D2D1::RectF(pad, 108.f, w - pad, 124.f), c.textSecondary, c.textSecondaryAlpha);
            drawRangeBar(rt, brush, pad, h - 22.f, w - pad * 2.f, 4.f, 0.f, static_cast<float>(progress), c, c.textPrimary);
        } else {
            const float artSize = 128.f;
            const float artR = innerRadius(pad);
            drawMusicCoverArt(d2d, rt, brush, pad, pad, artSize, artR, playing);

            const float rx = pad + artSize + 16.f;
            const float rw = w - rx - pad;
            auto fSong = tk.make(15.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            drawText(rt, brush, fSong.Get(), track, D2D1::RectF(rx, 20.f, w - pad - 36.f, 42.f), c.textPrimary);
            drawText(rt, brush, fWhisper.Get(), artist, D2D1::RectF(rx, 42.f, w - pad - 36.f, 60.f), c.textSecondary, c.textSecondaryAlpha);

            // 右上 28px 极淡半透明输出设备徽标（耳机/音符）
            brush->SetColor(D2D1::ColorF(c.textPrimary, c.light ? 0.08f : 0.14f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(w - pad - 14.f, 34.f), 14.f, 14.f), brush);
            drawGlyph(d2d, rt, brush, L"headphones", w - pad - 14.f, 34.f, 12.f, c.textPrimary, 0.78f);

            // 中部极致轻盈无底圆矢量播控（彻底移除笨重灰大圆饼）
            const float midX = rx + rw * 0.5f, midY = 92.f;
            drawGlyph(d2d, rt, brush, playing ? L"pause" : L"play", midX, midY, 18.f, c.textPrimary, 0.94f);
            showcase_cards::drawMediaSkipIcon(d2d, rt, brush, midX - 46.f, midY, 14.5f, false, c.textPrimary, 0.82f);
            showcase_cards::drawMediaSkipIcon(d2d, rt, brush, midX + 46.f, midY, 14.5f, true, c.textPrimary, 0.82f);

            // 底部 3.5px 细腻进度条 + 进度指示圆点 + 等宽时间戳
            const float barY = h - 34.f;
            drawRangeBar(rt, brush, rx, barY, rw, 3.5f, 0.f, static_cast<float>(progress), c, c.textPrimary);
            const float knobX = rx + rw * static_cast<float>(std::clamp(progress, 0.02, 0.98));
            brush->SetColor(D2D1::ColorF(c.textPrimary, 0.92f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobX, barY + 2.5f), 4.f, 4.f), brush);
            auto fTmL = tk.make(10.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
            auto fTmR = tk.make(10.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
            const double remainSec = std::max(0.0, duration * (1.0 - progress));
            drawText(rt, brush, fTmL.Get(), duration > 0 ? fmtSec(duration * progress) : (playing ? L"0:00" : L"0:00"),
                     D2D1::RectF(rx, h - 23.f, rx + 72.f, h - 9.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fTmR.Get(), duration > 0 ? (L"-" + fmtSec(remainSec)) : L"—:—",
                     D2D1::RectF(w - pad - 54.f, h - 23.f, w - pad, h - 9.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }

    // 6. system —— 苹果级系统资源四维圆环（纯中文、纤细精致线宽、居中硬件图标 + 清晰数值与中文副标）
    if (k == L"system") {
        struct Metric { View name, key; const wchar_t* glyph; bool higherBad; };
        const Metric items[]{
            {L"处理器", L"cpuPercent", L"cpu", true},
            {L"内存", L"memoryPercent", L"ram", true},
            {L"显卡", L"gpuPercent", L"gpu", true},
            {L"磁盘", L"diskPercent", L"disk", true},
        };
        if (isSmall) {
            // 小卡 2x2 精致四环（无多余英文顶栏，最大化呼吸感）
            const surface_layout::Axis cols{w, pad, pad, 10.f};
            const surface_layout::Axis rows{h, 14.f, 12.f, 8.f};
            auto fNumS = tk.make(13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            auto fLblS = tk.make(9.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            for (unsigned i = 0; i < 4; ++i) {
                const auto col = cols.span(2, i % 2);
                const auto row = rows.span(2, i / 2);
                const float cx = col.start + col.length * 0.5f;
                const float cy = row.start + 24.f;
                const double val = reading(sys, items[i].key);
                const uint32_t colRgb = val < 0 ? c.blue : awStatusColor(val, c, items[i].higherBad);
                drawProgressRing(d2d, rt, brush, cx, cy, 19.f, 3.6f, std::max(0.f, float(val / 100.0)), c.trackBg, c.trackBgAlpha, colRgb);
                const auto numStr = val < 0 ? Text(L"—") : std::format(L"{:.0f}%", val);
                drawText(rt, brush, fNumS.Get(), numStr, D2D1::RectF(cx - 22.f, cy - 9.f, cx + 22.f, cy + 9.f), c.textPrimary);
                drawText(rt, brush, fLblS.Get(), items[i].name, D2D1::RectF(col.start, cy + 23.f, col.start + col.length, cy + 37.f), c.textSecondary, c.textSecondaryAlpha);
            }
            return;
        }
        // 极简苹果风 4 环一字排开：去掉多余顶栏废话标题，纤细 3.4px 四色区分圆环，呼吸感拉满
        static constexpr uint32_t kRingPalette[4]{0x3B82F6u, 0x22C55Eu, 0x8B5CF6u, 0xF59E0Bu};
        const surface_layout::Axis cols{w, pad, pad, 10.f};
        auto fPctM = tk.make(16.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
        auto fLblM = tk.make(10.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        const float ringCy = isTall ? 70.f : 64.f;
        const float ringR = isTall ? 25.f : 25.f;
        for (unsigned i = 0; i < 4; ++i) {
            const auto col = cols.span(4, i);
            const float cx = col.start + col.length * 0.5f;
            const double val = reading(sys, items[i].key);
            const uint32_t colRgb = (val >= 90.0) ? c.red : kRingPalette[i];
            drawProgressRing(d2d, rt, brush, cx, ringCy, ringR, 3.4f, std::max(0.f, float(val / 100.0)), c.trackBg, c.trackBgAlpha, colRgb);
            drawGlyph(d2d, rt, brush, items[i].glyph, cx, ringCy, 15.f, c.textPrimary, 0.84f);
            const auto numStr = val < 0 ? Text(L"—") : std::format(L"{:.0f}%", val);
            drawText(rt, brush, fPctM.Get(), numStr, D2D1::RectF(col.start, ringCy + ringR + 12.f, col.start + col.length, ringCy + ringR + 32.f), c.textPrimary);
            drawText(rt, brush, fLblM.Get(), items[i].name, D2D1::RectF(col.start, ringCy + ringR + 34.f, col.start + col.length, ringCy + ringR + 48.f), c.textSecondary, c.textSecondaryAlpha);
        }
        if (isTall) {
            auto fSec = tk.make(11.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_LEADING);
            drawText(rt, brush, fSec.Get(), L"处理器近期负载", D2D1::RectF(pad, 152.f, w - pad, 168.f), c.textSecondary, c.textSecondaryAlpha);
            if (history[0].size() >= 2) {
                drawSparkline(d2d, rt, brush, pad, 170.f, w - 2.f * pad, 44.f, history[0], c.blue);
            } else {
                const double cpuV = std::max(0.0, reading(sys, L"cpuPercent", 0.0));
                drawRangeBar(rt, brush, pad, 188.f, w - 2.f * pad, 6.f, 0.f, float(cpuV / 100.0), c, c.blue);
            }
            const auto memGb = reading(sys, L"memoryUsedGiB");
            for (unsigned i = 0; i < 4; ++i) {
                const float ry = 226.f + i * 26.f;
                const double val = reading(sys, items[i].key);
                const uint32_t colRgb = val < 0 ? c.blue : awStatusColor(val, c, items[i].higherBad);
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
    // 7. systemPro —— 性能探针 Pro（纯中文顶栏 + 状态圆点 + 渐变面积折线图）
    if (k == L"systemPro") {
        drawAWHeader(d2d, rt, brush, tk, pad, 14.f, w - 2.f * pad, L"cpu", title(L"性能探针"), L"", c);
        struct Row { const wchar_t* glyph; const wchar_t* name; View key; Text val; uint32_t col; };
        auto gb = reading(sys, L"memoryUsedGiB");
        const Row rows[]{
            {L"cpu", L"处理器", L"cpuPercent", percent(L"cpuPercent"), c.blue},
            {L"ram", L"内存", L"memoryPercent", gb < 0 ? percent(L"memoryPercent") : std::format(L"{:.1f} GiB", gb), c.green},
            {L"gpu", L"显卡", L"gpuPercent", percent(L"gpuPercent"), c.purple},
        };
        for (int i = 0; i < 3; ++i) {
            float ry = 42.f + i * (isTall ? 96.f : 39.f);
            if (i > 0) drawDivider(rt, brush, pad, w - pad, ry - 4.f, c);
            const double v = reading(sys, rows[i].key);
            const uint32_t dotCol = v < 0 ? rows[i].col : awStatusColor(v, c, true);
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

    // #04 focus (专注计时) & #30 pomodoro (番茄钟) —— Apple HIG 精致双层环 + 圆润现代数字 + 实心饱满胶囊按钮
    if (k == L"focus" || k == L"pomodoro") {
        const bool tomato = k == L"pomodoro";
        const auto color = tomato ? c.red : c.blue;
        auto timer = activeTimer(d.snapshot);
        const int minutes = static_cast<int>(reading(d.config, L"minutes", 25));
        const Text clock = safeField(timer, L"clock", std::format(L"{:02}:00", minutes));
        const bool running = timer && timer.GetNamedBoolean(L"running", false);
        const float progress = static_cast<float>(std::clamp(reading(timer, L"progress", 0.), 0., 1.));
        const auto action = running ? L"暂停" : timer ? L"继续" : L"开始";
        const wchar_t* btnGlyph = running ? L"pause" : L"play";
        const float cx = isSmall ? w * 0.5f : 80.f;
        const float cy = isSmall ? 64.f : 82.f;
        const float radius = isSmall ? 40.f : 50.f;

        if (tomato) {
            auto cap = roundStroke(d2d);
            const int activeTicks = static_cast<int>(std::round(progress * 36.f));
            for (int i = 0; i < 36; ++i) {
                const float ang = -kPi * 0.5f + (static_cast<float>(i) / 36.f) * 2.f * kPi;
                const bool major = (i % 9 == 0);
                const float rOut = radius;
                const float rIn = radius - (major ? 8.5f : 5.0f);
                const bool lit = (i < activeTicks) || (activeTicks == 0 && major);
                brush->SetColor(D2D1::ColorF(lit ? c.red : c.textSecondary, lit ? 0.96f : 0.28f));
                rt->DrawLine(D2D1::Point2F(cx + std::cos(ang) * rIn, cy + std::sin(ang) * rIn),
                             D2D1::Point2F(cx + std::cos(ang) * rOut, cy + std::sin(ang) * rOut),
                             brush, major ? 2.1f : 1.3f, cap.Get());
            }
            if (!isSmall) {
                const int round = static_cast<int>(std::clamp(reading(timer, L"round", 1.), 1., 4.));
                for (int rIdx = 0; rIdx < 4; ++rIdx) {
                    brush->SetColor(D2D1::ColorF(rIdx < round ? c.red : c.textSecondary, rIdx < round ? 0.95f : 0.24f));
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(166.f + static_cast<float>(rIdx) * 14.f, 34.f), 3.6f, 3.6f), brush);
                }
            }
        } else {
            // 精致双层柔和圆环：低干扰中性底轨 + 饱满圆头进弧 + 12 点起点微光珠
            const float ringW = isSmall ? 5.2f : 6.0f;
            brush->SetColor(D2D1::ColorF(c.textPrimary, c.light ? 0.08f : 0.14f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush, ringW);
            if (progress > 0.005f) {
                drawProgressRing(d2d, rt, brush, cx, cy, radius, ringW * 0.88f, progress, c.trackBg, c.trackBgAlpha, color);
            } else {
                // 静止态 12 点钟微光起点，赋予表盘质感而不生硬
                brush->SetColor(D2D1::ColorF(color, 0.95f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - radius), ringW * 0.62f, ringW * 0.62f), brush);
            }
            // 内环极细柔光收边
            brush->SetColor(D2D1::ColorF(c.textPrimary, c.light ? 0.04f : 0.06f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius - 7.5f, radius - 7.5f), brush, 1.0f);
        }

        const float digit = std::min(isSmall ? 12.2f : 15.2f, (radius * 2.f - 28.f) / std::max<size_t>(1, clock.size()));
        auto font = tk.clockFont(digit / 0.56f);
        const float clockCy = isSmall ? cy : (cy - 5.f);
        rt->PushAxisAlignedClip(D2D1::RectF(cx - radius + 6.f, clockCy - digit * 1.15f, cx + radius - 6.f, clockCy + digit * 1.15f), D2D1_ANTIALIAS_MODE_ALIASED);
        surface_layout::clockDigits(clock, d.previousClock, d.tickMix, cx - digit * clock.size() / 2.f, digit, 1.38f * digit,
            [&](View glyph, float x, float dy, float alpha) {
                drawText(rt, brush, font.Get(), glyph, D2D1::RectF(x, clockCy + dy - digit, x + digit, clockCy + dy + digit), c.textPrimary, alpha);
            });
        rt->PopAxisAlignedClip();
        if (!isSmall) {
            auto fMini = tk.make(10.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            drawText(rt, brush, fMini.Get(), running ? L"专注中" : (timer ? L"已暂停" : L"准备就绪"),
                     D2D1::RectF(cx - 34.f, cy + 12.f, cx + 34.f, cy + 26.f),
                     running ? color : c.textSecondary, running ? 0.96f : c.textSecondaryAlpha);
            auto fState = tk.make(16.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
            drawText(rt, brush, fState.Get(), tomato ? title(L"极简番茄钟") : title(L"专注计时"),
                     D2D1::RectF(166.f, tomato ? 48.f : 36.f, w - pad, tomato ? 70.f : 58.f), c.textPrimary);
            const auto status = timer ? safeField(timer, L"subtitle", std::format(L"{} 分钟目标", minutes))
                                      : std::format(L"{} 分钟专注 · 5 分钟休息", minutes);
            drawText(rt, brush, fSub.Get(), status, D2D1::RectF(166.f, tomato ? 72.f : 63.f, w - pad, 88.f), c.textSecondary, c.textSecondaryAlpha);
        }
        // 严格保持 actionAt(LPARAM) 点击命中区（isSmall: 42,124,80,26 / medium: 166,102,80,26）
        drawMacWidgetButton(rt, brush, tk, isSmall ? 42.f : 166.f, isSmall ? 124.f : 102.f, 80.f, 26.f,
                            action, color, c, running, d2d, btnGlyph);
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
        // Apple Reminders 极简重绘：纯中文顶栏 + 右上大号轻字重计数 + 精致清单/空态微槽（彻底消灭 ✓ TASKS 与孤立大绿球）
        const uint32_t accentCol = pending.empty() ? c.blue : c.orange;
        brush->SetColor(D2D1::ColorF(accentCol, 0.95f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 10.f, 24.f), 10.f, 10.f), brush);
        drawGlyph(d2d, rt, brush, L"check", pad + 10.f, 24.f, 9.5f, 0xffffffu);
        auto fHead = tk.make(14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        drawText(rt, brush, fHead.Get(), title(L"待办事项"), D2D1::RectF(pad + 27.f, 14.f, w - 68.f, 34.f), c.textPrimary);
        auto fCount = tk.make(22.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
        drawText(rt, brush, fCount.Get(), std::to_wstring(pending.size()), D2D1::RectF(w - 72.f, 10.f, w - pad, 36.f),
                 pending.empty() ? c.textSecondary : accentCol, pending.empty() ? c.textSecondaryAlpha : 1.f);
        drawDivider(rt, brush, pad, w - pad, 42.f, c);

        if (pending.empty()) {
            const float boxY = 56.f;
            const float boxH = h - boxY - pad;
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.44f : 0.10f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, boxY, w - pad, boxY + boxH), 14.f, 14.f), brush);
            if (c.light) {
                brush->SetColor(D2D1::ColorF(0xffffffu, 0.56f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad + 0.5f, boxY + 0.5f, w - pad - 0.5f, boxY + boxH - 0.5f), 14.f, 14.f), brush, 0.8f);
            }
            if (isSmall) {
                brush->SetColor(D2D1::ColorF(c.green, 0.18f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(w * 0.5f, boxY + boxH * 0.36f), 14.f, 14.f), brush);
                drawGlyph(d2d, rt, brush, L"check", w * 0.5f, boxY + boxH * 0.36f, 12.f, c.green);
                drawText(rt, brush, fCenterWhisp.Get(), L"今日清单已清空",
                         D2D1::RectF(pad + 6.f, boxY + boxH * 0.58f, w - pad - 6.f, boxY + boxH - 6.f),
                         c.textSecondary, c.textSecondaryAlpha);
            } else {
                const float midY = boxY + boxH * 0.5f;
                brush->SetColor(D2D1::ColorF(c.green, 0.16f));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 30.f, midY), 16.f, 16.f), brush);
                drawGlyph(d2d, rt, brush, L"check", pad + 30.f, midY, 13.f, c.green);
                auto fDoneT = tk.make(14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                drawText(rt, brush, fDoneT.Get(), L"今日待办已全部完成",
                         D2D1::RectF(pad + 58.f, midY - 19.f, w - pad - 14.f, midY + 1.f), c.textPrimary);
                drawText(rt, brush, fWhisper.Get(), L"保持专注，可随时在控制中心添加新事项",
                         D2D1::RectF(pad + 58.f, midY + 3.f, w - pad - 14.f, midY + 21.f), c.textSecondary, c.textSecondaryAlpha);
            }
            return;
        }
        const unsigned rows = isTall ? std::clamp(static_cast<unsigned>(pending.size()), 5u, 8u) : 3;
        const surface_layout::Axis list{h, 46.f, 12.f, 0.f};
        for (unsigned i = 0; i < std::min<size_t>(rows, pending.size()); ++i) {
            const auto row = list.span(rows, i);
            const float cy = row.start + row.length * 0.5f;
            brush->SetColor(D2D1::ColorF(i == 0 ? c.orange : c.textSecondary, i == 0 ? 0.92f : 0.45f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 8.f, cy), 6.5f, 6.5f), brush, 1.5f);
            if (i) drawDivider(rt, brush, pad + 24.f, w - pad, row.start, c);
            const auto due = safeField(pending[i], L"time");
            const float right = (due.empty() || isSmall) ? w - pad : w - pad - 56.f;
            drawText(rt, brush, isTall ? fTitle.Get() : fSub.Get(), safeField(pending[i], L"title", L"待办事项"),
                     D2D1::RectF(pad + 24.f, cy - 11.f, right, cy + 11.f), c.textPrimary);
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
            // 极简多设备电量 4 环：去掉多余顶栏废话标题，纤细 3.4px 圆环居中垂直对齐
            const size_t n = std::min<size_t>(isSmall ? 2 : 4, devs.size());
            const float slotW = (w - pad * 2.f) / static_cast<float>(n);
            auto fDevPct = tk.make(15.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            for (size_t i = 0; i < n; ++i) {
                float cx = pad + slotW * (static_cast<float>(i) + 0.5f);
                float cy = 66.f;
                uint32_t rc = devs[i].pct <= 20 ? c.red : c.green;
                drawProgressRing(d2d, rt, brush, cx, cy, 25.f, 3.4f, devs[i].pct / 100.f, c.trackBg, c.trackBgAlpha, rc);
                drawGlyph(d2d, rt, brush, deviceGlyphForName(devs[i].name), cx, cy, 15.f, c.textPrimary, 0.88f);
                wchar_t p[12]{};
                swprintf_s(p, L"%d%%", devs[i].pct);
                drawText(rt, brush, fDevPct.Get(), p, D2D1::RectF(cx - 34.f, 102.f, cx + 34.f, 122.f), c.textPrimary);
                drawText(rt, brush, fCenterWhisp.Get(), devs[i].name, D2D1::RectF(cx - 36.f, 124.f, cx + 36.f, 140.f), c.textSecondary, c.textSecondaryAlpha);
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

    // 12. anniversary / countdown / schedule —— 苹果双栏精致倒数卡（彻底消除右半空白与粗糙大字）
    if (k == L"anniversary") {
        auto date = safeField(d.config, L"date");
        const Text left = timeLeft(date, d.now, false);
        const bool hasDate = !date.empty();
        // 提取天数数字用于右侧精致数字徽章
        int dayVal = -1;
        bool passed = false;
        if (hasDate) {
            if (left.find(L"已过") != Text::npos) passed = true;
            for (wchar_t ch : left) {
                if (ch >= L'0' && ch <= L'9') {
                    dayVal = (dayVal < 0 ? 0 : dayVal * 10) + (ch - L'0');
                }
            }
        }
        if (isSmall) {
            brush->SetColor(D2D1::ColorF(c.pink, 0.16f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 13.f, 29.f), 13.f, 13.f), brush);
            drawGlyph(d2d, rt, brush, L"heart", pad + 13.f, 29.f, 12.f, c.pink);
            drawText(rt, brush, fTitle.Get(), title(L"纪念日"), D2D1::RectF(pad + 33.f, 19.f, w - pad, 39.f), c.textPrimary);
            if (dayVal >= 0) {
                drawHeroWithUnit(rt, brush, tk, pad, 54.f, w - 2.f * pad, 38.f, std::to_wstring(dayVal), L"天", c, c.textPrimary);
            } else {
                auto fVal = tk.make(24.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                drawText(rt, brush, fVal.Get(), hasDate ? left : L"轻点设置", D2D1::RectF(pad, 60.f, w - pad, 94.f), c.textPrimary);
            }
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.46f : 0.11f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, h - 40.f, w - pad, h - 16.f), 9.f, 9.f), brush);
            drawText(rt, brush, fCenterWhisp.Get(), hasDate ? date : L"记录特别的日子",
                     D2D1::RectF(pad + 6.f, h - 40.f, w - pad - 6.f, h - 16.f), c.textSecondary, c.textSecondaryAlpha);
        } else {
            // 4x2 左信息 + 右精致玻璃数字徽章卡
            const float rightCardW = 112.f;
            const float rightX = w - pad - rightCardW;
            brush->SetColor(D2D1::ColorF(c.pink, 0.16f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pad + 14.f, 30.f), 14.f, 14.f), brush);
            drawGlyph(d2d, rt, brush, L"heart", pad + 14.f, 30.f, 13.f, c.pink);
            drawText(rt, brush, fWhisper.Get(), passed ? L"已相伴" : L"纪念日", D2D1::RectF(pad + 36.f, 21.f, rightX - 10.f, 39.f), c.pink);
            auto fBigT = tk.make(19.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            drawText(rt, brush, fBigT.Get(), title(L"特别的日子"), D2D1::RectF(pad, 56.f, rightX - 12.f, 84.f), c.textPrimary);
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.46f : 0.11f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, h - 46.f, rightX - 14.f, h - 18.f), 10.f, 10.f), brush);
            drawText(rt, brush, fWhisper.Get(), hasDate ? (L"目标 · " + date) : L"前往设置纪念日期",
                     D2D1::RectF(pad + 10.f, h - 46.f, rightX - 20.f, h - 18.f), c.textSecondary, c.textSecondaryAlpha);

            // 右侧独立圆角数字卡片
            const D2D1_RECT_F badgeRc = D2D1::RectF(rightX, 20.f, w - pad, h - 20.f);
            brush->SetColor(D2D1::ColorF(c.pink, c.light ? 0.11f : 0.18f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(badgeRc, 18.f, 18.f), brush);
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.56f : 0.14f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(badgeRc.left + 0.5f, badgeRc.top + 0.5f, badgeRc.right - 0.5f, badgeRc.bottom - 0.5f), 18.f, 18.f), brush, 0.9f);
            auto fNum = tk.make(dayVal >= 1000 ? 30.f : 42.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, fNum.Get(), dayVal >= 0 ? std::to_wstring(dayVal) : (hasDate ? L"0" : L"—"),
                     D2D1::RectF(rightX + 4.f, 36.f, w - pad - 4.f, 94.f), c.pink);
            drawText(rt, brush, fCenterWhisp.Get(), hasDate ? (passed ? L"天前" : L"天后") : L"待设置",
                     D2D1::RectF(rightX + 4.f, 98.f, w - pad - 4.f, 120.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"countdown") {
        auto date = safeField(d.config, L"date");
        const Text left = timeLeft(date, d.now, false);
        const bool hasDate = !date.empty();
        int dayVal = -1;
        if (hasDate) {
            for (wchar_t ch : left) {
                if (ch >= L'0' && ch <= L'9') dayVal = (dayVal < 0 ? 0 : dayVal * 10) + (ch - L'0');
            }
        }
        if (isSmall) {
            brush->SetColor(D2D1::ColorF(kAmber, 0.16f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, 18.f, pad + 26.f, 44.f), 8.f, 8.f), brush);
            drawGlyph(d2d, rt, brush, L"flag", pad + 13.f, 31.f, 12.f, kAmber);
            drawText(rt, brush, fTitle.Get(), title(L"倒计时"), D2D1::RectF(pad + 33.f, 20.f, w - pad, 40.f), c.textPrimary);
            if (dayVal >= 0) {
                drawHeroWithUnit(rt, brush, tk, pad, 56.f, w - 2.f * pad, 38.f, std::to_wstring(dayVal), L"天", c, c.textPrimary);
            } else {
                auto fVal = tk.make(24.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
                drawText(rt, brush, fVal.Get(), hasDate ? left : L"轻点设置", D2D1::RectF(pad, 62.f, w - pad, 96.f), c.textPrimary);
            }
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.46f : 0.11f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, h - 40.f, w - pad, h - 16.f), 9.f, 9.f), brush);
            drawText(rt, brush, fCenterWhisp.Get(), hasDate ? date : L"设定目标日期",
                     D2D1::RectF(pad + 6.f, h - 40.f, w - pad - 6.f, h - 16.f), c.textSecondary, c.textSecondaryAlpha);
        } else {
            const float rightCardW = 112.f;
            const float rightX = w - pad - rightCardW;
            brush->SetColor(D2D1::ColorF(kAmber, 0.18f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, 18.f, pad + 28.f, 46.f), 9.f, 9.f), brush);
            drawGlyph(d2d, rt, brush, L"flag", pad + 14.f, 32.f, 13.f, kAmber);
            drawText(rt, brush, fWhisper.Get(), L"事件倒计时", D2D1::RectF(pad + 36.f, 22.f, rightX - 10.f, 40.f), kAmber);
            auto fBigT = tk.make(19.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            drawText(rt, brush, fBigT.Get(), title(L"目标节点"), D2D1::RectF(pad, 56.f, rightX - 12.f, 84.f), c.textPrimary);
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.46f : 0.11f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, h - 46.f, rightX - 14.f, h - 18.f), 10.f, 10.f), brush);
            drawText(rt, brush, fWhisper.Get(), hasDate ? (L"截止 · " + date) : L"点击配置目标日期",
                     D2D1::RectF(pad + 10.f, h - 46.f, rightX - 20.f, h - 18.f), c.textSecondary, c.textSecondaryAlpha);

            const D2D1_RECT_F badgeRc = D2D1::RectF(rightX, 20.f, w - pad, h - 20.f);
            brush->SetColor(D2D1::ColorF(kAmber, c.light ? 0.12f : 0.18f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(badgeRc, 18.f, 18.f), brush);
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.56f : 0.14f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(badgeRc.left + 0.5f, badgeRc.top + 0.5f, badgeRc.right - 0.5f, badgeRc.bottom - 0.5f), 18.f, 18.f), brush, 0.9f);
            auto fNum = tk.make(dayVal >= 1000 ? 30.f : 42.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, fNum.Get(), dayVal >= 0 ? std::to_wstring(dayVal) : L"—",
                     D2D1::RectF(rightX + 4.f, 36.f, w - pad - 4.f, 94.f), kAmber);
            drawText(rt, brush, fCenterWhisp.Get(), hasDate ? L"剩余天数" : L"待设置",
                     D2D1::RectF(rightX + 4.f, 98.f, w - pad - 4.f, 120.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }
    if (k == L"schedule") {
        auto date = safeField(d.config, L"deadline");
        const Text left = timeLeft(date, d.now, true);
        const bool hasDate = !date.empty();
        // 左栏：苹果红圆角竖条 + 日程标题与具体时间；右栏（4x2）：独立高质感倒计时数值面板
        brush->SetColor(D2D1::ColorF(c.red, 0.95f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, 22.f, pad + 4.f, h - 22.f), 2.f, 2.f), brush);
        const float leftEnd = isSmall ? (w - pad) : (w - pad - 122.f);
        drawText(rt, brush, fWhisper.Get(), L"即将到来", D2D1::RectF(pad + 14.f, 22.f, leftEnd, 38.f), c.red);
        auto fSchedT = tk.make(18.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        drawText(rt, brush, fSchedT.Get(), title(L"日程倒计时"), D2D1::RectF(pad + 14.f, 46.f, leftEnd, 72.f), c.textPrimary);
        drawText(rt, brush, fWhisper.Get(), hasDate ? date : L"未设置截止时间",
                 D2D1::RectF(pad + 14.f, 76.f, leftEnd, 96.f), c.textSecondary, c.textSecondaryAlpha);
        if (isSmall) {
            drawPill(rt, brush, tk, pad + 14.f, h - 44.f, w - pad * 2.f - 14.f, 26.f,
                     hasDate ? left : L"待配置日程", c.red, 0.15f, c.red, 1.f, 11.5f);
        } else {
            drawPill(rt, brush, tk, pad + 14.f, h - 46.f, 76.f, 24.f, hasDate ? L"提醒已开" : L"待配置",
                     c.red, 0.14f, c.red, 1.f, 11.f);
            const float rx = w - pad - 114.f;
            const D2D1_RECT_F panelRc = D2D1::RectF(rx, 20.f, w - pad, h - 20.f);
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.50f : 0.12f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(panelRc, 18.f, 18.f), brush);
            brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.62f : 0.16f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(panelRc.left + 0.5f, panelRc.top + 0.5f, panelRc.right - 0.5f, panelRc.bottom - 0.5f), 18.f, 18.f), brush, 0.9f);
            // 解析 "X 天 HH:MM" 拆成上下清晰排版
            Text topBig = L"—", botSmall = L"剩余时间";
            if (hasDate) {
                const auto pos = left.find(L' ');
                if (pos != Text::npos && left.find(L"天") != Text::npos) {
                    const auto dayEnd = left.find(L"天");
                    topBig = left.substr(0, dayEnd + 1);
                    if (dayEnd + 2 < left.size()) botSmall = left.substr(dayEnd + 2);
                } else {
                    topBig = left;
                }
            }
            auto fCdTop = tk.make(24.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            auto fCdSub = tk.make(12.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, false, true);
            drawText(rt, brush, fCdTop.Get(), topBig, D2D1::RectF(rx + 6.f, 44.f, w - pad - 6.f, 84.f), c.red);
            drawText(rt, brush, fCdSub.Get(), botSmall, D2D1::RectF(rx + 6.f, 88.f, w - pad - 6.f, 112.f), c.textSecondary, c.textSecondaryAlpha);
        }
        return;
    }
    // #07 便签（Apple Notes 温和通透重绘：去除刺眼生硬大黄条，改为柔和暖金半透明顶带 + 精致横线书写区）
    if (k == L"note") {
        auto body = safeField(d.config, L"text");
        const float hdrH = 38.f;
        D2D1_GRADIENT_STOP hdrStops[]{
            {0.0f, D2D1::ColorF(0xF5B928u, c.light ? 0.88f : 0.82f)},
            {1.0f, D2D1::ColorF(0xF8CC46u, c.light ? 0.78f : 0.72f)},
        };
        ComPtr<ID2D1GradientStopCollection> hdrColl;
        ComPtr<ID2D1LinearGradientBrush> hdrGrad;
        if (SUCCEEDED(rt->CreateGradientStopCollection(hdrStops, 2, &hdrColl)) &&
            SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, 0.f), D2D1::Point2F(w, hdrH)),
                hdrColl.Get(), &hdrGrad))) {
            rt->FillRectangle(D2D1::RectF(0.f, 0.f, w, hdrH), hdrGrad.Get());
        } else {
            brush->SetColor(D2D1::ColorF(0xF5C238u, 0.85f));
            rt->FillRectangle(D2D1::RectF(0.f, 0.f, w, hdrH), brush);
        }
        drawGlyph(d2d, rt, brush, L"clipboard", pad + 6.f, hdrH * 0.5f, 12.f, 0x3b2c06u, 0.85f);
        auto fHdrNote = tk.make(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
        drawText(rt, brush, fHdrNote.Get(), title(L"备忘录"), D2D1::RectF(pad + 18.f, 9.f, w - 84.f, 30.f), 0x261d04u, 0.96f);
        auto fHdrDate = tk.make(11.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
        drawText(rt, brush, fHdrDate.Get(), std::format(L"{}月{}日", d.now.wMonth, d.now.wDay),
                 D2D1::RectF(w - 84.f, 10.f, w - pad, 29.f), 0x3b2c06u, 0.72f);

        const int lines = isTall ? 7 : 3;
        for (int line = 1; line <= lines; ++line) {
            drawDivider(rt, brush, pad, w - pad, hdrH + static_cast<float>(line) * 34.f, c);
        }
        if (body.empty()) {
            auto fHint = tk.make(13.f, DWRITE_FONT_WEIGHT_NORMAL);
            drawText(rt, brush, fHint.Get(), L"记录灵感、待办摘记或常用备忘…",
                     D2D1::RectF(pad, hdrH + 10.f, w - pad, hdrH + 34.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fWhisper.Get(), L"右键点击卡片可随时编辑便签文字",
                     D2D1::RectF(pad, hdrH + 44.f, w - pad, hdrH + 68.f), c.textTertiary, c.textTertiaryAlpha);
        } else {
            auto wrap = tk.make(13.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
            drawText(rt, brush, wrap.Get(), body, D2D1::RectF(pad, hdrH + 10.f, w - pad, h - 12.f), c.textPrimary, 0.96f);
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
        drawAWHeader(d2d, rt, brush, tk, pad, 14.f, w - 2.f * pad, L"wifi", title(L"实时网速"), L"", c, c.green);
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
        drawAWHeader(d2d, rt, brush, tk, pad, 14.f, w - 2.f * pad, L"cpu", title(L"核心温度"), isSmall ? L"" : badge, c, col);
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
    // 25. aiQuota —— （小卡绿/橙/红 AWRing + LEFT / 中卡大数字 + 右侧多源双窗口 AWBar / 大卡顶部环 + 均速标尺 AWBar）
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
                         title(k == L"quickDock" ? L"设备控制" : L"快捷操作"), L"", c);
        }
        const float gap = 10.f;
        const float tileW = (w - pad * 2.f - gap) * 0.5f;
        const float tileH = (h - topY - pad - gap) * 0.5f;
        for (int i = 0; i < 4; ++i) {
            float tx = pad + static_cast<float>(i % 2) * (tileW + gap);
            float ty = topY + static_cast<float>(i / 2) * (tileH + gap);
            // 哑光暗灰操作块（不铺花哨亮彩底）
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

    // 38. today / 兜底 —— 苹果 Bento 双栏今日概览（带农历日期、日程微胶囊与实时百分比数据条）
    const auto todayLun = desktop_astro::solarToLunar(d.now.wYear, d.now.wMonth, d.now.wDay);
    const auto dateStr = std::format(L"{}月{}日 {} · {}", d.now.wMonth, d.now.wDay, weekdayCn(d.now.wDayOfWeek), todayLun.monthName + todayLun.dayName);
    auto fTodayHead = tk.make(14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    drawText(rt, brush, fTodayHead.Get(), title(L"今日概览"), D2D1::RectF(pad, 16.f, 140.f, 36.f), c.textPrimary);
    if (isWide) drawText(rt, brush, fWhisperR.Get(), dateStr, D2D1::RectF(140.f, 18.f, w - pad, 34.f), c.red);
    drawDivider(rt, brush, pad, w - pad, 42.f, c);
    auto fTodayClock = tk.make(42.f, DWRITE_FONT_WEIGHT_LIGHT, DWRITE_TEXT_ALIGNMENT_LEADING, false, true);
    drawText(rt, brush, fTodayClock.Get(), formatTimeHM(d.now), D2D1::RectF(pad, 48.f, 168.f, 104.f), c.textPrimary);
    const auto todayAgenda = nextTask(d);
    const float agendaW = isWide ? 156.f : (w - 2.f * pad);
    brush->SetColor(D2D1::ColorF(0xffffffu, c.light ? 0.46f : 0.11f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad, h - 42.f, pad + agendaW, h - 16.f), 9.f, 9.f), brush);
    brush->SetColor(D2D1::ColorF(todayAgenda == L"今日暂无待办" ? c.blue : c.red, 0.85f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pad + 6.f, h - 37.f, pad + 9.f, h - 21.f), 1.5f, 1.5f), brush);
    drawText(rt, brush, fWhisper.Get(), todayAgenda == L"今日暂无待办" ? L"今日日程清爽" : todayAgenda,
             D2D1::RectF(pad + 15.f, h - 42.f, pad + agendaW - 6.f, h - 16.f), c.textSecondary, c.textSecondaryAlpha);
    if (isWide) {
        brush->SetColor(D2D1::ColorF(c.divider, c.dividerAlpha));
        rt->DrawLine(D2D1::Point2F(182.f, 52.f), D2D1::Point2F(182.f, h - 16.f), brush, 1.f);
        struct MiniStat { const wchar_t* name; double val; uint32_t col; };
        const MiniStat stats[3]{
            {L"处理器", reading(sys, L"cpuPercent"), c.blue},
            {L"内存", reading(sys, L"memoryPercent"), c.green},
            {L"电量", reading(sys, L"batteryPercent"), kAmber},
        };
        auto fStatPct = tk.make(11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING, false, true);
        for (int i = 0; i < 3; ++i) {
            float ry = 52.f + static_cast<float>(i) * 32.f;
            drawText(rt, brush, fWhisper.Get(), stats[i].name, D2D1::RectF(194.f, ry, 242.f, ry + 15.f), c.textSecondary, c.textSecondaryAlpha);
            drawText(rt, brush, fStatPct.Get(), stats[i].val < 0 ? Text(L"—") : std::format(L"{:.0f}%", stats[i].val),
                     D2D1::RectF(w - pad - 44.f, ry, w - pad, ry + 15.f), c.textPrimary);
            drawRangeBar(rt, brush, 194.f, ry + 18.f, w - pad - 194.f, 5.f, 0.f,
                         stats[i].val < 0 ? 0.f : static_cast<float>(std::clamp(stats[i].val / 100.0, 0.0, 1.0)), c, stats[i].col);
        }
    }
}

// 支持 5 种桌面材质：流光折射玻璃 / 莫奈毛玻璃 / 彩色动态卡 / 纯黑曜石 / 纯白极简
void paintWidgetSurface(ID2D1RenderTarget* rt, ID2D1Geometry* shell, ID2D1SolidColorBrush* brush,
                        float w, float h, const WidgetRenderData& d, const AppleTokens& c,
                        const desktop_glass::BgraImage* glassSurface = nullptr) {
    const auto mat = desktop_glass::parseMaterialKind(d.material, d.systemDark);
    if ((mat == desktop_glass::WidgetMaterialKind::LiquidGlass ||
         mat == desktop_glass::WidgetMaterialKind::MonetFrost) &&
        glassSurface && glassSurface->valid()) {
        ComPtr<ID2D1Bitmap> bmp;
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (SUCCEEDED(rt->CreateBitmap(
                D2D1::SizeU(glassSurface->width, glassSurface->height),
                glassSurface->pixels.data(),
                glassSurface->width * 4u,
                &props,
                &bmp)) && bmp) {
            rt->DrawBitmap(bmp.Get(), D2D1::RectF(0.f, 0.f, w, h), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            return;
        }
    }
    if (mat == desktop_glass::WidgetMaterialKind::ColorCard) {
        D2D1_GRADIENT_STOP stops[]{
            {0.0f, D2D1::ColorF(c.cardBgTop, c.cardAlpha)},
            {1.0f, D2D1::ColorF(c.cardBgBot, c.cardAlpha)},
        };
        ComPtr<ID2D1GradientStopCollection> coll;
        ComPtr<ID2D1LinearGradientBrush> grad;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &coll)) &&
            SUCCEEDED(rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, 0.f), D2D1::Point2F(w * 0.35f, h)),
                coll.Get(), &grad))) {
            rt->FillGeometry(shell, grad.Get());
            // 顶部通透微光带（保留玻璃光泽质感）
            D2D1_GRADIENT_STOP sheenStops[]{
                {0.0f, D2D1::ColorF(0xffffffu, (c.light ? 0.34f : 0.16f) * c.cardAlpha)},
                {0.42f, D2D1::ColorF(0xffffffu, 0.0f)},
            };
            ComPtr<ID2D1GradientStopCollection> sheenColl;
            ComPtr<ID2D1LinearGradientBrush> sheenBrush;
            if (SUCCEEDED(rt->CreateGradientStopCollection(sheenStops, 2, &sheenColl)) &&
                SUCCEEDED(rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.f, 0.f), D2D1::Point2F(0.f, h)),
                    sheenColl.Get(), &sheenBrush))) {
                rt->FillGeometry(shell, sheenBrush.Get());
            }
            return;
        }
    }
    brush->SetColor(D2D1::ColorF(c.cardBg, c.cardAlpha));
    rt->FillGeometry(shell, brush);
}

void paintWidgetRim(ID2D1RenderTarget* rt, ID2D1Geometry* shell, ID2D1SolidColorBrush* brush, float /*h*/,
                    const WidgetRenderData& d, const AppleTokens& c) {
    if (!brush) return;
    const auto mat = desktop_glass::parseMaterialKind(d.material, d.systemDark);
    if (mat == desktop_glass::WidgetMaterialKind::LiquidGlass ||
        mat == desktop_glass::WidgetMaterialKind::MonetFrost) {
        // 光学玻璃的定向菲涅尔斜切描边已沿超椭圆 SDF 逐像素精确合成，避免二次贝塞尔描边产生微差双线
        return;
    }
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
    float cachedCornerRadius = 0.f;

    void reset() {
        photoCache.clear();
        scaler.Reset();
        shell.Reset();
        clipLayer.Reset();
        brush.Reset();
        rt.Reset();
        bmp.Reset();
        key = {};
        cachedCornerRadius = 0.f;
    }

    bool ensure(IWICImagingFactory* wic, ID2D1Factory* d2d, UINT dipW, UINT dipH, float dpiScale, UINT factor, float cornerRadius = kOuterRadius) {
        if (!wic || !d2d || dipW == 0 || dipH == 0) return false;
        const auto requested = desktop_cache::makeSurfaceCacheKey(dipW, dipH, dpiScale, factor, deviceEpoch);
        const bool radiusMatch = std::abs(cachedCornerRadius - cornerRadius) < 0.25f;
        const bool hasLive = bmp && rt && brush && clipLayer && shell && radiusMatch && (factor == 1u || scaler);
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
        shell = makeSquircle(d2d, cardRc, cornerRadius);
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
        cachedCornerRadius = cornerRadius;
        return true;
    }
};

using desktop_glass::WidgetGdiSurface;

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

#ifdef DOTISLE_HAS_SKIA
void fillWeatherSnapshot(const WidgetRenderData& d, skia_widgets::WidgetSnapshot& sk) {
    extractWeatherCardHints(d, sk.weatherCode, sk.weatherIsDay);
    auto data = d.widgetData ? d.widgetData : namedObj(d.snapshot, L"weather");
    const auto city = safeField(d.config, L"city", safeField(data, L"city", safeField(namedObj(d.snapshot, L"settings"), L"WeatherCity")));
    sk.weatherCity = skia_ui::wideToUtf8(city);
    if (data) {
        const auto riseW = safeField(data, L"sunrise");
        const auto setW = safeField(data, L"sunset");
        if (!riseW.empty() && riseW != L"—") {
            const int rm = parseClockMinutes(riseW, -1);
            if (rm >= 0) {
                sk.weatherSunrise = skia_ui::wideToUtf8(riseW);
                sk.weatherSunriseMin = rm;
            }
        }
        if (!setW.empty() && setW != L"—") {
            const int sm = parseClockMinutes(setW, -1);
            if (sm >= 0) {
                sk.weatherSunset = skia_ui::wideToUtf8(setW);
                sk.weatherSunsetMin = sm;
            }
        }
    }
    if (!data || !data.HasKey(L"temperature")) return;
    const auto whole = [](const Object& obj, View key, int fallback) {
        return static_cast<int>(std::lround(reading(obj, key, static_cast<double>(fallback))));
    };
    sk.hasWeather = true;
    sk.weatherTemp = whole(data, L"temperature", 0);
    sk.hasWeatherRange = data.HasKey(L"high") && data.HasKey(L"low");
    sk.weatherHigh = whole(data, L"high", 0);
    sk.weatherLow = whole(data, L"low", 0);
    sk.weatherFeels = whole(data, L"feelsLike", skia_widgets::kMissing);
    sk.weatherHumidity = whole(data, L"humidity", skia_widgets::kMissing);

    auto days = namedArr(data, L"forecast");
    if (!days) return;
    static constexpr const char* kWeekdays[7]{"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    const auto today = localDate(d.now);
    int offset = 0;
    for (auto entry : days) {
        if (entry.ValueType() != JsonValueType::Object) continue;
        auto day = entry.GetObject();
        const auto date = safeField(day, L"date");
        if (date < today) continue;
        const bool isToday = date == today;
        if (!isToday && offset == 0) offset = 1;
        sk.weatherDaily.push_back({isToday ? "今天" : kWeekdays[(d.now.wDayOfWeek + offset) % 7],
                                   whole(day, L"low", 0), whole(day, L"high", 0), whole(day, L"code", 0)});
        ++offset;
        auto hours = namedArr(day, L"hours");
        if (!hours) continue;
        for (auto slot : hours) {
            if (slot.ValueType() != JsonValueType::Object || sk.weatherHourly.size() >= 6) continue;
            auto obj = slot.GetObject();
            const int hour = whole(obj, L"hour", 0);
            if (isToday && hour <= d.now.wHour) continue;
            if (sk.weatherHourly.empty()) sk.weatherHourly.push_back({"现在", sk.weatherTemp, sk.weatherCode, sk.weatherIsDay});
            if (sk.weatherHourly.size() >= 6) break;
            sk.weatherHourly.push_back({std::to_string(hour) + "时", whole(obj, L"temperature", 0), whole(obj, L"code", 0), hour >= 6 && hour < 19});
        }
    }
}
#endif

bool renderCardToBitmap(IWICImagingFactory* wic, ID2D1Factory* d2d, const TextKit& tk,
                        UINT dipW, UINT dipH, const WidgetRenderData& d,
                        std::vector<uint8_t>& bgraOut, ComPtr<IWICBitmap>* wicOut = nullptr,
                        float dpiScale = 1.f, WidgetRenderSurface* cache = nullptr) {
#ifdef DOTISLE_HAS_SKIA
    if (skia_widgets::isSkiaWidgetKind(d.kind)) {
        const float w = static_cast<float>(dipW);
        const float h = static_cast<float>(dipH);
        const auto mat = desktop_glass::parseMaterialKind(d.material, d.systemDark);

        desktop_glass::BgraImage localBackdrop;
        const desktop_glass::BgraImage* srcBackdrop = d.backdrop;
        desktop_glass::MonetPalette effectiveMonet = d.monetPalette;
        if (desktop_glass::materialNeedsBackdrop(mat)) {
            const std::uint32_t synthW = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::lround(dipW * dpiScale)));
            const std::uint32_t synthH = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::lround(dipH * dpiScale)));
            if (!srcBackdrop || !srcBackdrop->valid()) {
                // 控制中心预览画廊绝不强塞假蓝白壁纸：双主题统一使用纯净无渐变中性画布
                localBackdrop = desktop_glass::makeSyntheticPreviewBackdrop(synthW, synthH, d.systemDark);
                effectiveMonet = desktop_glass::extractMonetPalette(localBackdrop);
                srcBackdrop = &localBackdrop;
            } else {
                // 真实桌面壁纸切片：使用当前小组件背后局部切片亮度决策前景明暗，避免半亮半暗壁纸下深蓝区误刷白底
                const auto localPal = desktop_glass::extractMonetPalette(*srcBackdrop);
                effectiveMonet.averageLuma = localPal.averageLuma;
                effectiveMonet.preferDarkText = localPal.preferDarkText;
            }
        }

        skia_widgets::WidgetSnapshot sk;
        sk.kind = d.kind;
        sk.size = d.size;
        sk.material = d.material;
        sk.cardColor = safeField(d.config, L"cardColor");
        sk.opacity = d.opacity;
        sk.systemDark = d.systemDark;
        const auto hcPal = accessibility::contrast::querySystemHighContrastPalette();
        sk.systemHighContrast = hcPal.enabled;
        sk.highContrastPalette = hcPal;
        sk.glassParams = d.glassParams;
        sk.monet = effectiveMonet;
        sk.backdrop = srcBackdrop;
        sk.now = d.now;

        if (const auto titleCfg = safeField(d.config, L"title"); !titleCfg.empty()) sk.widgetTitle = skia_ui::wideToUtf8(titleCfg);
        if (const auto face = safeField(d.config, L"faceStyle"); !face.empty()) sk.clockFace = skia_ui::wideToUtf8(face);
        if (d.config) {
            sk.clockShowSeconds = d.config.GetNamedBoolean(L"showSeconds", false);
            sk.clockHour12 = d.config.GetNamedBoolean(L"hour12", false);
        }
        if (const auto mode = safeField(d.config, L"toggleKind"); !mode.empty()) sk.toggleKind = skia_ui::wideToUtf8(mode);

        // 1) 待办（同时统计今日已完成与总数，供效率三环/今日概览使用）
        const auto todayStr = localDate(d.now);
        if (auto arr = namedArr(d.snapshot, L"todos")) {
            for (auto entry : arr) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto obj = entry.GetObject();
                const bool completed = obj.GetNamedBoolean(L"completed", false);
                if (safeField(obj, L"date") == todayStr || obj.GetNamedBoolean(L"daily", false)) {
                    ++sk.todosTotalCount;
                    if (completed) ++sk.todosDoneCount;
                }
                if (completed) continue;
                sk.todos.push_back({skia_ui::wideToUtf8(safeField(obj, L"id")),
                                    skia_ui::wideToUtf8(safeField(obj, L"title", L"未命名待办")),
                                    skia_ui::wideToUtf8(safeField(obj, L"time"))});
            }
        }

        // 2) 专注计时、专注统计、屏幕时长、饮水、习惯、白噪音
        sk.focusMinutes = static_cast<int>(std::lround(reading(d.config, L"minutes", 25.0)));
        sk.focusGoalMinutes = std::max(1, static_cast<int>(std::lround(reading(d.config, L"minutes", 60.0))));
        if (auto timer = activeTimer(d.snapshot)) {
            sk.focusActive = true;
            sk.focusRunning = timer.GetNamedBoolean(L"running", false);
            sk.focusProgress = static_cast<float>(reading(timer, L"progress", 0.0));
            sk.focusClock = skia_ui::wideToUtf8(safeField(timer, L"clock"));
            sk.focusPhase = skia_ui::wideToUtf8(safeField(timer, L"subtitle"));
        }
        if (const double fms = reading(namedObj(d.snapshot, L"focusStats"), L"todayMs"); fms >= 0.0) {
            sk.focusTodayMinutes = static_cast<int>(fms / 60000.0);
        }
        if (const double sms = reading(namedObj(d.snapshot, L"screenTime"), L"todayMs"); sms >= 0.0) {
            sk.screenTimeTodayMinutes = static_cast<int>(sms / 60000.0);
        }
        if (const double drank = reading(namedObj(d.snapshot, L"hydrationToday"), L"drankMl"); drank >= 0.0) {
            sk.hydrationDrankMl = static_cast<int>(std::lround(drank));
        }
        {
            auto water = namedObj(namedObj(d.snapshot, L"reminderPlugins"), L"hydration");
            const double cfgGoal = reading(d.config, L"goalMl", 0.0);
            sk.hydrationGoalMl = std::max(250, static_cast<int>(std::lround(
                cfgGoal > 0.0 ? cfgGoal : reading(water, L"dailyGoalMl", 2000.0))));
        }
        if (d.kind == L"habitTracker") {
            sk.habitTitle = skia_ui::wideToUtf8(safeField(d.config, L"title", L"每日习惯"));
            sk.habitGoal = std::max(1, static_cast<int>(std::lround(reading(d.config, L"goal", 1.0))));
            sk.habitCount = (safeField(d.config, L"day") == todayStr)
                                ? std::max(0, static_cast<int>(std::lround(reading(d.config, L"count", 0.0))))
                                : 0;
        }
        if (d.kind == L"whiteNoise") {
            sk.whiteNoisePlaying = (noiseOwner == d.id && !d.id.empty());
            sk.whiteNoiseTitle = skia_ui::wideToUtf8(safeField(d.config, L"title", L"雨夜林风"));
        }

        // 2b) 便签 / 纪念日 / 倒计时 / 日程 / 世界时钟
        if (d.kind == L"note") {
            sk.noteTitle = skia_ui::wideToUtf8(safeField(d.config, L"title", L"备忘录"));
            sk.noteText = skia_ui::wideToUtf8(safeField(d.config, L"text"));
        } else if (d.kind == L"anniversary" || d.kind == L"countdown" || d.kind == L"schedule") {
            const bool isSchedule = (d.kind == L"schedule");
            const auto dateW = safeField(d.config, isSchedule ? L"deadline" : L"date");
            sk.eventTitle = skia_ui::wideToUtf8(safeField(
                d.config, L"title",
                d.kind == L"anniversary" ? L"特别的日子" : (d.kind == L"countdown" ? L"目标节点" : L"重要日程")));
            sk.eventDate = skia_ui::wideToUtf8(dateW);
            sk.hasEventDate = !dateW.empty();
            if (sk.hasEventDate) {
                const Text left = timeLeft(dateW, d.now, isSchedule);
                sk.eventLeftText = skia_ui::wideToUtf8(left);
                int dayVal = -1;
                const bool passed = (left.find(L"已过") != Text::npos);
                for (wchar_t ch : left) {
                    if (ch >= L'0' && ch <= L'9') {
                        dayVal = (dayVal < 0 ? 0 : dayVal * 10) + (ch - L'0');
                    } else if (dayVal >= 0 && ch == L'天') {
                        break;
                    }
                }
                sk.eventDaysDelta = dayVal >= 0 ? (passed ? -dayVal : dayVal) : 0;
            }
        } else if (d.kind == L"worldClock") {
            auto primary = safeField(d.config, L"city");
            if (primary.empty()) primary = L"北京";
            std::vector<Text> cities{primary};
            for (const wchar_t* cand : {L"东京", L"纽约", L"伦敦", L"北京"}) {
                if (cities.size() >= 4) break;
                if (std::find(cities.begin(), cities.end(), Text(cand)) == cities.end()) cities.emplace_back(cand);
            }
            const int localMins = static_cast<int>(d.now.wHour) * 60 + static_cast<int>(d.now.wMinute);
            for (const auto& cityW : cities) {
                SYSTEMTIME st = d.now;
                const bool ok = cityLocalTime(cityW, st);
                const int cityMins = static_cast<int>(st.wHour) * 60 + static_cast<int>(st.wMinute);
                int diff = static_cast<int>(std::lround(static_cast<double>(cityMins - localMins) / 60.0));
                if (diff > 12) diff -= 24;
                if (diff < -12) diff += 24;
                sk.worldCities.push_back({skia_ui::wideToUtf8(cityW), st.wHour, st.wMinute, diff,
                                          st.wHour >= 6 && st.wHour < 18, ok});
            }
        }

        // 3) 天气
        fillWeatherSnapshot(d, sk);

        // 4) 音乐
        if (auto m = namedObj(d.snapshot, L"media")) {
            sk.musicTitle = skia_ui::wideToUtf8(safeField(m, L"title"));
            sk.musicArtist = skia_ui::wideToUtf8(safeField(m, L"artist"));
            sk.hasMusic = !sk.musicTitle.empty();
            sk.musicPlaying = m.GetNamedBoolean(L"playing", false);
            sk.musicPosition = std::max(0.0, reading(m, L"position", 0.0));
            sk.musicDuration = std::max(0.0, reading(m, L"duration", 0.0));
        }

        // 5) 杂志日签
        if (d.config) {
            const auto qt = safeField(d.config, L"text");
            if (!qt.empty()) sk.quoteText = skia_ui::wideToUtf8(qt);
            const auto qa = safeField(d.config, L"author");
            if (!qa.empty()) sk.quoteAuthor = skia_ui::wideToUtf8(qa);
        }

        // 6) 系统状态、温度、磁盘 IO、网络质量、音量亮度与运行时长
        if (auto sys = namedObj(d.snapshot, L"systemMetrics")) {
            const auto percent = [&](View key) { return static_cast<float>(std::min(100.0, reading(sys, key))); };
            sk.cpuPct = percent(L"cpuPercent");
            sk.memPct = percent(L"memoryPercent");
            sk.gpuPct = percent(L"gpuPercent");
            sk.diskPct = percent(L"diskPercent");
            sk.cpuTempC = static_cast<float>(reading(sys, L"cpuTemperature"));
            sk.gpuTempC = static_cast<float>(reading(sys, L"gpuTemperature"));
            sk.diskReadKbps = static_cast<float>(reading(sys, L"readKiB"));
            sk.diskWriteKbps = static_cast<float>(reading(sys, L"writeKiB"));
            sk.netDownKbps = static_cast<float>(reading(sys, L"rxKiB"));
            sk.netUpKbps = static_cast<float>(reading(sys, L"txKiB"));
            sk.netPingMs = static_cast<float>(reading(sys, L"pingMs", reading(sys, L"latencyMs")));
            if (const double bat = reading(sys, L"batteryPercent"); bat >= 0.0 && bat <= 100.0) {
                sk.hostBatteryPct = static_cast<int>(std::lround(bat));
                sk.hostBatteryCharging = sys.GetNamedBoolean(L"batteryCharging", sys.GetNamedBoolean(L"charging", false));
            }
            if (const double vol = reading(sys, L"volume"); vol >= 0.0) {
                sk.systemVolumePct = std::clamp(static_cast<int>(std::lround(vol)), 0, 100);
                sk.systemMuted = sys.GetNamedBoolean(L"muted", false);
            }
            if (const double bri = reading(sys, L"brightness"); bri >= 0.0) {
                sk.systemBrightnessPct = std::clamp(static_cast<int>(std::lround(bri)), 0, 100);
            }
        }
        sk.uptimeSec = GetTickCount64() / 1000ULL;
        sk.cpuHistory = history[0];
        sk.netDownHistory = history[3];
        sk.netUpHistory = history[4];

        // 6b) 本地存储空间 / 剪贴板 / 应用文件夹 / 快捷启动 / 暂存台
        if (d.kind == L"storage") {
            auto drive = safeField(d.config, L"drive");
            if (drive.empty()) drive = L"C:";
            std::vector<Text> candidates{drive.substr(0, 1) + L":\\"};
            for (wchar_t ch : {L'C', L'D', L'E'}) {
                Text cand(1, ch);
                cand += L":\\";
                if (std::find(candidates.begin(), candidates.end(), cand) == candidates.end()) {
                    candidates.push_back(cand);
                }
            }
            for (const auto& root : candidates) {
                if (sk.storageDisks.size() >= 3) break;
                ULARGE_INTEGER avail{}, total{}, freeBytes{};
                if (GetDriveTypeW(root.c_str()) == DRIVE_FIXED &&
                    GetDiskFreeSpaceExW(root.c_str(), &avail, &total, &freeBytes) && total.QuadPart > 0) {
                    const double totGb = static_cast<double>(total.QuadPart) / (1024.0 * 1024.0 * 1024.0);
                    const double freeGb = static_cast<double>(avail.QuadPart) / (1024.0 * 1024.0 * 1024.0);
                    const double usedGb = std::max(0.0, totGb - freeGb);
                    sk.storageDisks.push_back({skia_ui::wideToUtf8(root.substr(0, 2)),
                                               static_cast<float>(usedGb), static_cast<float>(totGb),
                                               static_cast<float>(std::clamp(usedGb / totGb * 100.0, 0.0, 100.0))});
                }
            }
        } else if (d.kind == L"clipboard") {
            const Text ctype = IsClipboardFormatAvailable(CF_HDROP) ? L"文件"
                               : IsClipboardFormatAvailable(CF_DIB) ? L"图片"
                               : IsClipboardFormatAvailable(CF_UNICODETEXT) ? L"文本"
                               : CountClipboardFormats() ? L"其他格式"
                               : L"空";
            sk.clipboardKind = skia_ui::wideToUtf8(ctype);
        } else if (d.kind == L"appFolder") {
            std::wstring gridModeRaw = safeField(d.config, L"caption");
            if (gridModeRaw.empty()) gridModeRaw = safeField(d.config, L"gridMode");
            sk.appFolderGridSide = desktop_widget::resolveAppFolderGridSide(gridModeRaw);
            if (auto items = namedArr(d.config, L"items")) {
                for (uint32_t i = 0; i < std::min<uint32_t>(9u, items.Size()); ++i) {
                    const auto fname = Path(Text(items.GetStringAt(i))).filename().wstring();
                    sk.appFolderItems.push_back(skia_ui::wideToUtf8(fname.empty() ? Text(items.GetStringAt(i)) : fname));
                }
            }
        } else if (d.kind == L"launcher") {
            const auto tgt = safeField(d.config, L"target");
            const auto fname = Path(tgt).filename().wstring();
            sk.launcherTarget = skia_ui::wideToUtf8(fname.empty() ? tgt : fname);
        } else if (d.kind == L"dropzone") {
            const auto folder = safeField(d.config, L"folder");
            const auto fname = Path(folder).filename().wstring();
            sk.dropzoneFolder = skia_ui::wideToUtf8(fname.empty() ? folder : fname);
        }

        // 7) AI 额度
        if (auto readings = namedArr(namedObj(d.snapshot, L"aiQuota"), L"readings")) {
            for (auto entry : readings) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto source = entry.GetObject();
                auto metrics = namedArr(source, L"metrics");
                if (!metrics) continue;
                for (auto item : metrics) {
                    if (item.ValueType() != JsonValueType::Object) continue;
                    auto metric = item.GetObject();
                    double remaining = reading(metric, L"remaining", reading(metric, L"percent"));
                    if (remaining < 0.0) {
                        const auto text = safeField(metric, L"value");
                        float parsed = 0.f;
                        if (text.find(L'%') == Text::npos || swscanf_s(text.c_str(), L"%f", &parsed) != 1) continue;
                        remaining = parsed;
                    }
                    sk.quotas.push_back({skia_ui::wideToUtf8(safeField(source, L"name", L"AI")),
                                         skia_ui::wideToUtf8(safeField(metric, L"label")),
                                         static_cast<float>(std::clamp(remaining, 0.0, 100.0))});
                }
            }
        }

        // 8) 无线设备电量
        if (auto devs = namedArr(d.snapshot, L"deviceBatteries")) {
            for (auto entry : devs) {
                if (entry.ValueType() != JsonValueType::Object) continue;
                auto obj = entry.GetObject();
                const double level = reading(obj, L"batteryPercent");
                if (level < 0.0 || level > 100.0 || !obj.GetNamedBoolean(L"connected", true)) continue;
                sk.devices.push_back({skia_ui::wideToUtf8(safeField(obj, L"name", L"设备")),
                                      static_cast<int>(std::lround(level)), false});
            }
        }

        // 9) 桌面相框与时光拍立得相册真实本地图片（复用非阻塞异步相片服务，零渲染线程磁盘阻塞）
        PhotoFrame photoFrameHolder;
        if (d.kind == L"photoFrame" || d.kind == L"polaroidMemories") {
            const auto folder = safeField(d.config, L"folder");
            const auto cap = safeField(d.config, L"caption");
            if (!cap.empty()) sk.photoCaption = skia_ui::wideToUtf8(cap);
            if (!folder.empty()) {
                auto& svc = photoAsyncService();
                const uint64_t nowMs = GetTickCount64();
                island::async_cache::PhotoRequestKey pkey{
                    folder,
                    static_cast<uint32_t>(std::max(1L, std::lround(w * dpiScale))),
                    static_cast<uint32_t>(std::max(1L, std::lround(h * dpiScale))),
                    nowMs / 60000ULL,
                };
                photoFrameHolder = svc.currentFrame(pkey, nowMs);
                if (photoFrameHolder) sk.photoImage = &photoFrameHolder->image;
            }
        }

        // 9.5) AI Agent 实时会话列表与悬停追光/叠放元信息/声明式配置透传
        sk.cursorHighlight = desktop_glass::CursorHighlight{d.hovered, d.cursorNormX, d.cursorNormY, 0.85f};
        sk.stackSize = d.stackSize;
        sk.stackIndex = d.stackIndex;
        if (d.kind == L"aiAgentBoard") {
            if (auto aiArr = namedArr(d.snapshot, L"aiSessions")) {
                for (auto entry : aiArr) {
                    if (entry.ValueType() != JsonValueType::Object) continue;
                    auto so = entry.GetObject();
                    skia_widgets::AiAgentEntry ae{};
                    ae.id = skia_ui::wideToUtf8(safeField(so, L"id"));
                    ae.agentId = skia_ui::wideToUtf8(safeField(so, L"agentId"));
                    ae.displayName = skia_ui::wideToUtf8(safeField(so, L"displayName", L"AI Agent"));
                    ae.project = skia_ui::wideToUtf8(safeField(so, L"project"));
                    ae.status = skia_ui::wideToUtf8(safeField(so, L"status"));
                    ae.waitingApproval = (ae.status == "waiting_approval");
                    const auto prompt = safeField(so, L"approvalPrompt");
                    const auto tool = safeField(so, L"currentTool");
                    ae.detail = skia_ui::wideToUtf8(!prompt.empty() ? prompt : tool);
                    if (!ae.id.empty()) sk.aiAgents.push_back(std::move(ae));
                }
            }
        }
        if (d.kind == L"declarative" || d.kind == L"plugin") {
            if (d.config && d.config.HasKey(L"declarativeSpec")) {
                auto specVal = d.config.Lookup(L"declarativeSpec");
                if (specVal && specVal.ValueType() == JsonValueType::String) {
                    sk.declarativeSpecJson = skia_ui::wideToUtf8(std::wstring_view(specVal.GetString()));
                } else if (specVal && specVal.ValueType() == JsonValueType::Object) {
                    auto specStr = specVal.Stringify();
                    sk.declarativeSpecJson = skia_ui::wideToUtf8(std::wstring_view(specStr.c_str(), specStr.size()));
                }
            }
            if (d.config && d.config.HasKey(L"declarativeState")) {
                auto stVal = d.config.Lookup(L"declarativeState");
                if (stVal && stVal.ValueType() == JsonValueType::String) {
                    sk.declarativeStateJson = skia_ui::wideToUtf8(std::wstring_view(stVal.GetString()));
                } else if (stVal && stVal.ValueType() == JsonValueType::Object) {
                    auto stStr = stVal.Stringify();
                    sk.declarativeStateJson = skia_ui::wideToUtf8(std::wstring_view(stStr.c_str(), stStr.size()));
                }
            }
        }

        // 10) 专辑封面路径透传（snapshot.musicPreview.coverPath 指向有效本地图片，安全解码并单条缓存）
        std::shared_ptr<const desktop_glass::BgraImage> coverImageHolder;
        if (d.kind == L"music" || d.kind == L"vinylRecord") {
            const auto coverPath = safeField(namedObj(d.snapshot, L"musicPreview"), L"coverPath");
            if (!coverPath.empty() && wic) {
                std::lock_guard lk(coverMutex);
                if (coverPath == lastCoverPath && lastCoverImage) {
                    coverImageHolder = lastCoverImage;
                } else {
                    lastCoverImage.reset();
                    lastCoverPath.clear();
                    ComPtr<IWICBitmapDecoder> dec;
                    ComPtr<IWICBitmapFrameDecode> frame;
                    ComPtr<IWICFormatConverter> conv;
                    if (SUCCEEDED(wic->CreateDecoderFromFilename(coverPath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &dec)) &&
                        SUCCEEDED(dec->GetFrame(0, &frame)) &&
                        SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
                        SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                        UINT cw = 0, ch = 0;
                        if (SUCCEEDED(conv->GetSize(&cw, &ch)) && cw > 0 && ch > 0 && cw <= 2048 && ch <= 2048) {
                            desktop_glass::BgraImage img;
                            img.width = cw;
                            img.height = ch;
                            img.pixels.resize(static_cast<size_t>(cw) * ch * 4u);
                            if (SUCCEEDED(conv->CopyPixels(nullptr, cw * 4u, static_cast<UINT>(img.pixels.size()), img.pixels.data()))) {
                                lastCoverPath = coverPath;
                                lastCoverImage = std::make_shared<const desktop_glass::BgraImage>(std::move(img));
                                coverImageHolder = lastCoverImage;
                            }
                        }
                    }
                }
                sk.albumArt = coverImageHolder.get();
            }
        }

        std::vector<uint8_t> skBgra;
        uint32_t pxW = 0, pxH = 0;
        std::vector<skia_ui::HitBox> hits;
        if (skia_widgets::renderSkiaWidget(w, h, dpiScale, sk, skBgra, pxW, pxH, &hits)) {
            if (d.actionTargets) {
                auto& actions = d.actionTargets->emplace();
                for (const auto& hb : hits) {
                    if (hb.tag.starts_with("action:")) actions.push_back({Box{hb.x, hb.y, hb.w, hb.h}, std::atoi(hb.tag.c_str() + 7)});
                }
            }
            if (d.todoTargets) {
                d.todoTargets->clear();
                for (const auto& hb : hits) {
                    if (hb.tag.starts_with("todo:")) {
                        TodoTarget tt;
                        tt.box = Box{hb.x, hb.y, hb.w, hb.h};
                        tt.id = utf8ToWide(reinterpret_cast<const uint8_t*>(hb.tag.data() + 5), hb.tag.size() - 5);
                        d.todoTargets->push_back(std::move(tt));
                    }
                }
            }
            if (d.sliderTargets) {
                d.sliderTargets->clear();
                for (const auto& hb : hits) {
                    if (auto spec = desktop_widget::parseSliderHitTag(hb.tag, hb.x, hb.y, hb.w, hb.h)) {
                        d.sliderTargets->push_back(*spec);
                    }
                }
            }
            if (d.aiTargets) {
                d.aiTargets->clear();
                for (const auto& hb : hits) {
                    if (hb.tag.starts_with("ai:")) {
                        const std::string_view rest(hb.tag.data() + 3, hb.tag.size() - 3);
                        const size_t sep = rest.find(':');
                        if (sep != std::string_view::npos && sep > 0 && sep + 1 < rest.size()) {
                            AiTarget at{};
                            at.box = Box{hb.x, hb.y, hb.w, hb.h};
                            at.verb = utf8ToWide(reinterpret_cast<const uint8_t*>(rest.data()), sep);
                            at.sessionId = utf8ToWide(reinterpret_cast<const uint8_t*>(rest.data() + sep + 1), rest.size() - sep - 1);
                            d.aiTargets->push_back(std::move(at));
                        }
                    }
                }
            }
            if (d.declTargets) {
                d.declTargets->clear();
                for (const auto& hb : hits) {
                    if (hb.tag.starts_with("decl:") && hb.tag.size() > 5) {
                        DeclTarget dt{};
                        dt.box = Box{hb.x, hb.y, hb.w, hb.h};
                        dt.actionId = hb.tag.substr(5);
                        d.declTargets->push_back(std::move(dt));
                    }
                }
            }
            if (wicOut) {
                ComPtr<IWICBitmap> bmp;
                if (SUCCEEDED(wic->CreateBitmapFromMemory(
                        pxW, pxH, GUID_WICPixelFormat32bppPBGRA,
                        pxW * 4u, static_cast<UINT>(skBgra.size()), skBgra.data(), &bmp))) {
                    *wicOut = std::move(bmp);
                    return true;
                }
            } else {
                bgraOut = std::move(skBgra);
                return true;
            }
        }
    }
#endif
    // The gallery already requests a double-resolution PNG. For desktop windows
    // integrate four premultiplied samples per pixel, including the shell alpha.
    const UINT factor = wicOut ? 1u : 2u;
    WidgetRenderSurface localSurface;
    WidgetRenderSurface& surf = cache ? *cache : localSurface;

    const float w = static_cast<float>(dipW);
    const float h = static_cast<float>(dipH);
    const D2D1_RECT_F cardRc = D2D1::RectF(1.f, 1.f, w - 1.f, h - 1.f);
    const auto mat = desktop_glass::parseMaterialKind(d.material, d.systemDark);
    const bool framelessGlassClock = (d.kind == L"glassClock") && desktop_glass::materialNeedsBackdrop(mat);

    desktop_glass::GlassBackdropResult glassRes;
    bool hasGlassSurface = false;
    if (desktop_glass::materialNeedsBackdrop(mat)) {
        const std::uint32_t synthW = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::lround(dipW * dpiScale)));
        const std::uint32_t synthH = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::lround(dipH * dpiScale)));
        desktop_glass::BgraImage localSynthetic;
        const desktop_glass::BgraImage* srcBackdrop = d.backdrop;
        desktop_glass::MonetPalette effectiveMonet = d.monetPalette;
        if (!srcBackdrop || !srcBackdrop->valid()) {
            // 控制中心预览画廊绝不强塞假蓝白壁纸：双主题统一使用纯净无渐变中性画布
            localSynthetic = desktop_glass::makeSyntheticPreviewBackdrop(synthW, synthH, d.systemDark);
            effectiveMonet = desktop_glass::extractMonetPalette(localSynthetic);
            srcBackdrop = &localSynthetic;
        }
        if (framelessGlassClock) {
            // 透明玻璃大时钟直接借壁纸亮度决策字色，无厚重底板框
            const auto pal = desktop_glass::extractMonetPalette(*srcBackdrop);
            glassRes.averageLuma = pal.averageLuma;
            glassRes.preferDarkText = pal.preferDarkText;
            hasGlassSurface = false;
        } else {
            const float outerR = desktop_glass::cornerRadiusForPreset(
                d.glassParams.cornerPreset, w, h, d.glassParams.widgetTheme);
            const std::optional<bool> forcedDark =
                (d.glassParams.widgetTheme == desktop_glass::WidgetTheme::MacOS && mat == desktop_glass::WidgetMaterialKind::LiquidGlass)
                    ? std::optional<bool>(effectiveMonet.averageLuma < 0.78f)
                    : std::nullopt;
            glassRes = desktop_glass::synthesizeGlassBackdrop(
                *srcBackdrop, mat, d.glassParams, effectiveMonet, outerR * dpiScale, d.opacity, dpiScale,
                forcedDark, desktop_glass::CursorHighlight{d.hovered, d.cursorNormX, d.cursorNormY, 0.85f});
            hasGlassSurface = glassRes.image.valid();
        }
    }
    const float resolvedCornerR = desktop_glass::cornerRadiusForPreset(
        d.glassParams.cornerPreset, w, h, d.glassParams.widgetTheme);
    const AppleTokens c = tokensFor(d, hasGlassSurface || framelessGlassClock, glassRes.preferDarkText);

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!surf.ensure(wic, d2d, dipW, dipH, dpiScale, factor, resolvedCornerR)) return false;
        ID2D1RenderTarget* rt = surf.rt.Get();
        ID2D1SolidColorBrush* brush = surf.brush.Get();
        ID2D1PathGeometry* shell = surf.shell.Get();
        ID2D1Layer* clipLayer = surf.clipLayer.Get();

        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        if (!framelessGlassClock) {
            paintWidgetSurface(rt, shell, brush, w, h, d, c, hasGlassSurface ? &glassRes.image : nullptr);
        }
        // overflow: hidden 严格裁剪内部全部子元素
        rt->PushLayer(D2D1::LayerParameters(cardRc, shell), clipLayer);
        const auto& kind = d.kind;
        surf.photoCache.deviceEpoch = surf.deviceEpoch;
        if (std::min(w,h)<100 && kind!=L"plugin" && kind!=L"photoFrame" && kind!=L"quickToggle") {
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

        if (!framelessGlassClock) {
            paintWidgetRim(rt, shell, brush, h, d, c);
        }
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
    std::optional<std::vector<ActionTarget>> actionTargets;
    accessibility::KeyboardNavigationState keyboardNav;
    std::unique_ptr<accessibility::IslandUiaHost> uiaHost;

    accessibility::SemanticTree buildSurfaceTree() const {
        accessibility::NativeSurfaceDescriptor desc{};
        desc.kind = accessibility::NativeSurfaceKind::DesktopWidget;
        desc.visible = hwnd && IsWindowVisible(hwnd) != FALSE;
        desc.title = kind.empty() ? L"点屿桌面小组件" : (L"点屿桌面小组件 · " + kind);
        desc.summary = size;
        if (hwnd) {
            RECT wr{};
            if (GetWindowRect(hwnd, &wr)) {
                desc.windowBounds = {static_cast<double>(wr.left), static_cast<double>(wr.top),
                                     static_cast<double>(wr.right - wr.left), static_cast<double>(wr.bottom - wr.top)};
            }
        }
        return accessibility::buildNativeSurfaceTree(desc);
    }

    void syncAccessibility(bool emitEvents = false) {
        if (!uiaHost || !hwnd) return;
        const auto tree = buildSurfaceTree();
        keyboardNav.syncTree(tree);
        uiaHost->syncTree(tree, keyboardNav.focusedAutomationId(), emitEvents);
    }

    int actionAt(LPARAM pos) const {
        const float eff = effectiveScale();
        const float px = GET_X_LPARAM(pos)/eff, py = GET_Y_LPARAM(pos)/eff;
        // 声明式布局会回报按钮的真实位置；没有回报时才使用下面的固定坐标
        if (actionTargets) {
            for (const auto& target : *actionTargets) {
                if (target.box.contains(px,py)) return target.action;
            }
            return 0;
        }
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
        if (kind==L"vinylRecord") {
            if (w<260 && h<260 && std::hypot(px-(w*.5f-4.f), py-(h*.5f-8.f)) < 52.f) return 19;
            if (w>=260 && h<260 && std::abs(py-96.f)<24.f) {
                const float rx = 18.f + 56.f * 2.f + 28.f;
                const float cx = rx + (w - 18.f - rx) * 0.5f;
                for (int i=-1; i<=1; ++i) if (std::abs(px - cx - i * 44.f) < 22.f) return 19 + i;
            }
            if (h>=260 && std::abs(py-290.f)<24.f) {
                for (int i=-1; i<=1; ++i) if (std::abs(px - w * 0.5f - i * 60.f) < 24.f) return 19 + i;
            }
        }
        if (kind==L"quickToggle" && px>=0 && px<w && py>=0 && py<h) {
            const std::wstring mode = safeField(config, L"toggleKind", L"wifi");
            if (mode == L"bluetooth") return 17;
            if (mode == L"mute") return 13;
            if (mode == L"focus") return 6;
            if (mode == L"display") return 14;
            if (mode == L"power") return 22;
            return 16;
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
    std::vector<desktop_widget::SliderHitSpec> sliderTargets;
    std::optional<desktop_widget::SliderHitSpec> activeSlider;
    desktop_widget::SliderDragThrottle sliderThrottle;
    std::optional<desktop_widget::SliderHitSpec> sliderAt(LPARAM pos) const {
        const float eff = effectiveScale();
        const float px = GET_X_LPARAM(pos) / eff;
        const float py = GET_Y_LPARAM(pos) / eff;
        for (const auto& s : sliderTargets) {
            if (px >= s.x && px < s.x + s.w && py >= s.y && py < s.y + s.h) return s;
        }
        return std::nullopt;
    }
    std::vector<AiTarget> aiTargets;
    std::optional<AiTarget> pressedAi;
    std::optional<AiTarget> aiAt(LPARAM pos) const {
        const float eff = effectiveScale();
        const float px = GET_X_LPARAM(pos) / eff;
        const float py = GET_Y_LPARAM(pos) / eff;
        for (const auto& a : aiTargets) {
            if (a.box.contains(px, py)) return a;
        }
        return std::nullopt;
    }
    std::vector<DeclTarget> declTargets;
    std::optional<DeclTarget> pressedDecl;
    std::optional<DeclTarget> declAt(LPARAM pos) const {
        const float eff = effectiveScale();
        const float px = GET_X_LPARAM(pos) / eff;
        const float py = GET_Y_LPARAM(pos) / eff;
        for (const auto& dt : declTargets) {
            if (dt.box.contains(px, py)) return dt;
        }
        return std::nullopt;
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
    bool stackAutoRotate = true;
    bool stackVisible = true;
    int stackSize = 1;
    int stackIndex = 0;
    bool hovered = false;
    bool trackingMouse = false;
    float cursorNormX = 0.5f;
    float cursorNormY = 0.5f;
    RECT workArea{};
    SIZE pixels() const {
        const float eff = effectiveScale();
        return {std::lround(w * eff), std::lround(h * eff)};
    }
    RECT bounds() const { return {x, y, x + pixels().cx, y + pixels().cy}; }
    bool dirty = true;
    bool hasPaintedOnce = false;
    bool clipboardListening = false;
    bool captureExcluded = false;
    ULONGLONG lastDragPaintMs = 0;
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
        if (uiaHost) {
            uiaHost->disconnect();
            uiaHost.reset();
        }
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
    if (kind==L"weather" || kind==L"weatherForecast" || kind==L"daylight") return {L"city",L"设置城市"};
    if (kind==L"worldClock") return {L"city",L"世界时钟城市"};
    if (kind==L"storage") return {L"drive",L"设置盘符"};
    if (kind==L"focus" || kind==L"pomodoro") return {L"minutes",L"设置专注时长（分钟）",1,240,25};
    if (kind==L"focusStats" || kind==L"screenTime" || kind==L"activityRings") return {L"minutes",L"每日目标（分钟）",1,1440,60};
    if (kind==L"waterGoal" || kind==L"hydration") return {L"goalMl",L"饮水目标（毫升）",1,20000,widget.waterGoal};
    if (kind==L"habitTracker") return {L"goal",L"每日打卡次数",1,999,1};
    if (kind==L"anniversary" || kind==L"countdown") return {L"date",L"日期  YYYY-MM-DD"};
    if (kind==L"schedule") return {L"deadline",L"日期与时间  YYYY-MM-DD HH:mm"};
    if (kind==L"quote") return {L"text",L"编辑日签"};
    if (kind==L"note") return {L"text",L"编辑便签内容"};
    if (kind==L"todos") return {L"quickTodo",L"快速新增一条待办"};
    if (kind==L"photoFrame" || kind==L"polaroidMemories" || kind==L"dropzone") return {L"folder",L"设置文件夹路径"};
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
        const auto firstPos = text.find_first_not_of(L" \t");
        if (firstPos == Text::npos) text.clear();
        else {
            text.erase(0, firstPos);
            text.erase(text.find_last_not_of(L" \t") + 1);
        }
        if (key == L"quickTodo") {
            if (text.empty()) return L"请输入待办标题";
            Object todoReq;
            todoReq.SetNamedValue(L"title", str(text));
            sendWidgetCommand(L"todoSave", todoReq);
            return {};
        }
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
    if (choice==25) {
        if (!widget.timer) return;
        value.SetNamedValue(L"id",widget.timer.Lookup(L"id"));
        value.SetNamedValue(L"revision",widget.timer.Lookup(L"revision"));
        value.SetNamedValue(L"action",str(L"reset"));
        sendWidgetCommand(L"timerAction",value);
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
    if (choice==13) {
        value.SetNamedValue(L"step",num(5));
        value.SetNamedValue(L"mute",flag(true));
        sendWidgetCommand(L"widgetVolume",value);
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
    bool weather = kind==L"weather" || kind==L"weatherForecast" || kind==L"daylight";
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
    if (kind==L"music" || kind==L"vinylRecord") {
        add(18,L"上一首");
        add(19,L"播放 / 暂停");
        add(20,L"下一首");
    }
#ifdef DOTISLE_HAS_SKIA
    const bool clockDial = kind==L"clock" && (widget.w<260 ? widget.w>=140 && widget.h>=140 : widget.h>=260);
#else
    const bool clockDial = false;
#endif
    if (kind==L"squareClock" || clockDial) {
        const std::wstring fs = safeField(widget.config, L"faceStyle", clockDial ? L"classic" : L"square");
        add(60, L"表盘 · 方形刻度", fs == L"square");
        add(61, L"表盘 · 数字刻度", fs == L"digitalRim");
        add(62, L"表盘 · 简约指针", fs == L"minimal");
        add(63, L"表盘 · 经典表盘", fs == L"classic");
    }
    if (kind==L"quickToggle") {
        const std::wstring tkMode = safeField(widget.config, L"toggleKind", L"wifi");
        add(70, L"开关 · Wi-Fi", tkMode == L"wifi");
        add(71, L"开关 · 蓝牙", tkMode == L"bluetooth");
        add(72, L"开关 · 静音切换", tkMode == L"mute");
        add(73, L"开关 · 一键专注", tkMode == L"focus");
        add(74, L"开关 · 显示亮度", tkMode == L"display");
        add(75, L"开关 · 电源睡眠", tkMode == L"power");
    }
    if (kind==L"glassClock") {
        const std::wstring fs = safeField(widget.config, L"faceStyle", L"sculpted");
        add(90, L"风格 · 液态玻璃雕塑", fs.empty() || fs == L"sculpted" || fs == L"classic");
        add(91, L"风格 · 双行巨幅立雕", fs == L"stacked");
        add(92, L"风格 · 衬线水晶立雕", fs == L"editorial");
        add(93, L"风格 · 液态水滴胶囊", fs == L"capsule");
        add(94, L"风格 · 刻度环绕数字", fs == L"rim" || fs == L"digitalRim");
        separator();
        const bool secOn = widget.config && widget.config.GetNamedBoolean(L"showSeconds", false);
        const bool h12On = widget.config && widget.config.GetNamedBoolean(L"hour12", false);
        add(76, L"显示秒数", secOn);
        add(77, L"12 小时制", h12On);
        for (int cols = 2; cols <= 7; ++cols) {
            const std::wstring szKey = std::to_wstring(cols) + L"x2";
            add(80 + cols, std::format(L"宽度  {} 格", cols), widget.size == szKey || (cols == 4 && widget.size == L"medium"));
        }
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
    const auto curMat = desktop_glass::parseMaterialKind(widget.material, false);
    add(33,L"流光玻璃",curMat==desktop_glass::WidgetMaterialKind::LiquidGlass);
    add(34,L"莫奈毛玻璃",curMat==desktop_glass::WidgetMaterialKind::MonetFrost);
    add(44,L"彩色动态卡",curMat==desktop_glass::WidgetMaterialKind::ColorCard);
    if (curMat == desktop_glass::WidgetMaterialKind::ColorCard) {
        const std::wstring curCardColor = safeField(widget.config, L"cardColor");
        HMENU colorMenu = CreatePopupMenu();
        auto addColor = [&](UINT id, const std::wstring& label, bool checked) {
            AppendMenuW(colorMenu, MF_STRING | (checked ? MF_CHECKED : 0u), id, label.c_str());
        };
        addColor(120, L"自动语义色", curCardColor.empty() || curCardColor == L"auto");
        AppendMenuW(colorMenu, MF_SEPARATOR, 0, nullptr);
        struct ColorPresetItem { UINT id; const wchar_t* label; const wchar_t* hex; };
        static constexpr ColorPresetItem kCardPresets[] = {
            {121, L"晴空蔚蓝",   L"#2C76D6"},
            {122, L"丝绒莓红",   L"#A92D4B"},
            {123, L"冰川青蓝",   L"#2D7FB8"},
            {124, L"森林苔绿",   L"#256B54"},
            {125, L"陶土暖橙",   L"#B44B32"},
            {126, L"午夜蓝靛",   L"#2E3E6E"},
            {127, L"暮光紫罗兰", L"#5B4A8A"},
            {128, L"纯净白瓷",   L"#F5F6FA"},
        };
        for (const auto& preset : kCardPresets) {
            addColor(preset.id, preset.label, _wcsicmp(curCardColor.c_str(), preset.hex) == 0);
        }
        AppendMenuW(colorMenu, MF_SEPARATOR, 0, nullptr);
        addColor(129, L"打开控制中心取色板…", false);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(colorMenu), L"彩卡自定义颜色");
    }
    add(45,L"纯黑曜石",curMat==desktop_glass::WidgetMaterialKind::SolidDark);
    add(46,L"纯白极简",curMat==desktop_glass::WidgetMaterialKind::SolidLight);
    add(35,L"完全不透明",widget.opacity>=.999f);
    add(36,L"锁定位置",widget.locked);
    add(43,L"整理此屏幕的小组件");
    add(47,L"顶层速览全部小组件");

    // 「智能叠放」子菜单：加入同尺寸叠放 / 上移 / 下移 / 智能上下文轮换开关 / 移出叠放
    std::vector<WidgetWindow*> sameSizeJoinPeers;
    if (widget.peers && !widget.locked) {
        for (auto* peer : *widget.peers) {
            if (!peer || peer == &widget) continue;
            if (!widget.stackId.empty() && peer->stackId == widget.stackId) continue;
            if (desktop_widget::canMergeIntoStack(
                    wideToUtf8(widget.id), wideToUtf8(widget.size),
                    wideToUtf8(peer->id), wideToUtf8(peer->size), peer->locked)) {
                sameSizeJoinPeers.push_back(peer);
            }
        }
    }
    const bool inStack = widget.stackSize >= 2 && !widget.stackId.empty();
    if (inStack || !sameSizeJoinPeers.empty()) {
        HMENU stackMenu = CreatePopupMenu();
        auto addStackItem = [&](UINT id, const std::wstring& label, bool checked = false) {
            AppendMenuW(stackMenu, MF_STRING | (checked ? MF_CHECKED : 0), id, label.c_str());
        };
        if (inStack) {
            addStackItem(48, std::format(L"下一张叠放卡片  ({}/{})", widget.stackIndex + 1, widget.stackSize));
            addStackItem(140, L"在叠放中上移");
            addStackItem(141, L"在叠放中下移");
            addStackItem(142, L"智能上下文轮换", widget.stackAutoRotate);
            AppendMenuW(stackMenu, MF_SEPARATOR, 0, nullptr);
            addStackItem(49, L"移出智能叠放");
        }
        if (!sameSizeJoinPeers.empty()) {
            if (inStack) AppendMenuW(stackMenu, MF_SEPARATOR, 0, nullptr);
            const size_t limit = std::min<size_t>(sameSizeJoinPeers.size(), 16);
            for (size_t i = 0; i < limit; ++i) {
                addStackItem(static_cast<UINT>(150 + i),
                             L"叠放到 " + sameSizeJoinPeers[i]->kind);
            }
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(stackMenu), L"智能叠放");
    }

    // 「移至显示器」子菜单：多显示器环境下跨屏迁移单个小组件或整个智能叠放组
    extern std::vector<desktop_widget::WidgetDisplayDescriptor> enumerateWidgetDisplayDescriptors(const Object& parsedRoot);
    const auto menuDisplays = enumerateWidgetDisplayDescriptors(Object{});
    if (menuDisplays.size() > 1) {
        HMENU dispMenu = CreatePopupMenu();
        const size_t limit = std::min<size_t>(menuDisplays.size(), 16);
        for (size_t i = 0; i < limit; ++i) {
            const auto& d = menuDisplays[i];
            std::wstring label = std::format(L"显示器 {}{}", i + 1, d.primary ? L"（主屏）" : L"");
            const bool isCur = !widget.targetDisplay.empty() &&
                               desktop_widget::displayDescriptorMatchesId(d, wideToUtf8(widget.targetDisplay));
            AppendMenuW(dispMenu, MF_STRING | (isCur ? MF_CHECKED : 0), static_cast<UINT>(170 + i), label.c_str());
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(dispMenu), L"移至显示器");
    }

    separator();
    add(37,L"管理小组件");
    add(38,L"删除小组件");
    if (g_stop.load(std::memory_order_acquire) || g_widgetMenuLifecycle.isShutdownRequested()) return;
    UINT choice=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,cursor.x,cursor.y,widget.hwnd,nullptr);
    if (!choice || g_stop.load(std::memory_order_acquire) || g_widgetMenuLifecycle.isShutdownRequested()) return;
    if (choice==43) return arrangeWidgets(widget);
    if (choice==47) {
        sendWidgetCommand(L"widgetPeekToggle", Object{});
        return;
    }
    if (choice==48) {
        PostMessageW(widget.hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
        return;
    }
    if (choice==49) {
        Object patch;
        patch.SetNamedValue(L"id", str(widget.id));
        patch.SetNamedValue(L"stackId", str(L""));
        patch.SetNamedValue(L"stackOrder", num(0));
        sendWidgetCommand(L"widgetUpdate", patch);
        return;
    }
    if ((choice == 140 || choice == 141) && inStack && widget.peers) {
        std::vector<desktop_widget::SmartStackAutoCandidate> members;
        for (const auto* peer : *widget.peers) {
            if (peer && peer->stackId == widget.stackId) {
                members.push_back(desktop_widget::SmartStackAutoCandidate{
                    wideToUtf8(peer->id), wideToUtf8(peer->kind), peer->stackOrder
                });
            }
        }
        const auto reordered = desktop_widget::reorderStackMembers(
            members, wideToUtf8(widget.id), choice == 140 ? -1 : 1);
        for (const auto& m : reordered) {
            Object patch;
            patch.SetNamedValue(L"id", str(utf8ToWide(reinterpret_cast<const uint8_t*>(m.id.data()), m.id.size())));
            patch.SetNamedValue(L"stackOrder", num(m.stackOrder));
            sendWidgetCommand(L"widgetUpdate", patch);
        }
        return;
    }
    if (choice == 142 && inStack && widget.peers) {
        const bool nextRotate = !widget.stackAutoRotate;
        for (auto* peer : *widget.peers) {
            if (!peer || peer->stackId != widget.stackId) continue;
            Object patch;
            patch.SetNamedValue(L"id", str(peer->id));
            patch.SetNamedValue(L"stackAutoRotate", flag(nextRotate));
            sendWidgetCommand(L"widgetUpdate", patch);
        }
        return;
    }
    if (choice >= 150 && choice < 166) {
        const size_t idx = choice - 150;
        if (idx < sameSizeJoinPeers.size()) {
            auto* joinTarget = sameSizeJoinPeers[idx];
            std::wstring targetStack = joinTarget->stackId;
            int nextOrder = 1;
            if (targetStack.empty()) {
                targetStack = L"stack-" + joinTarget->id;
                Object targetPatch;
                targetPatch.SetNamedValue(L"id", str(joinTarget->id));
                targetPatch.SetNamedValue(L"stackId", str(targetStack));
                targetPatch.SetNamedValue(L"stackOrder", num(0));
                sendWidgetCommand(L"widgetUpdate", targetPatch);
            } else if (widget.peers) {
                int maxOrder = -1;
                for (const auto* peer : *widget.peers) {
                    if (peer && peer->stackId == targetStack) {
                        maxOrder = std::max(maxOrder, peer->stackOrder);
                    }
                }
                nextOrder = maxOrder + 1;
            }
            Object selfPatch;
            selfPatch.SetNamedValue(L"id", str(widget.id));
            selfPatch.SetNamedValue(L"stackId", str(targetStack));
            selfPatch.SetNamedValue(L"stackOrder", num(nextOrder));
            selfPatch.SetNamedValue(L"x", num(joinTarget->x));
            selfPatch.SetNamedValue(L"y", num(joinTarget->y));
            sendWidgetCommand(L"widgetUpdate", selfPatch);
        }
        return;
    }
    if (choice >= 170 && choice < 186) {
        const size_t idx = choice - 170;
        if (idx < menuDisplays.size()) {
            const auto& dest = menuDisplays[idx];
            const std::string destIdUtf8 = !dest.id.empty() ? dest.id : dest.device;
            const std::wstring destIdW = utf8ToWide(
                reinterpret_cast<const uint8_t*>(destIdUtf8.data()), destIdUtf8.size());
            desktop_widget::TargetMonitorMatch match{};
            match.monitor = dest;
            match.matchedSavedDisplay = true;
            const auto prep = desktop_widget::prepareTargetMonitorPlacement(
                widget.x, widget.y, widget.dpi, widget.w, widget.h, widget.scale,
                destIdUtf8, match, dest.workArea);
            std::vector<WidgetWindow*> group{&widget};
            if (inStack && widget.peers) {
                group.clear();
                for (auto* peer : *widget.peers) {
                    if (peer && peer->stackId == widget.stackId) {
                        group.push_back(peer);
                    }
                }
            }
            for (auto* member : group) {
                Object patch;
                patch.SetNamedValue(L"id", str(member->id));
                patch.SetNamedValue(L"x", num(prep.x));
                patch.SetNamedValue(L"y", num(prep.y));
                Object dp;
                dp.SetNamedValue(L"display", str(destIdW));
                patch.SetNamedValue(L"displayPosition", dp);
                sendWidgetCommand(L"widgetUpdate", patch);
            }
        }
        return;
    }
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
    if (choice>=60 && choice<=63) {
        static constexpr const wchar_t* kFaces[]{L"square", L"digitalRim", L"minimal", L"classic"};
        Object patch;
        patch.SetNamedValue(L"faceStyle", str(kFaces[choice - 60]));
        value.SetNamedValue(L"configPatch", patch);
        sendWidgetCommand(L"widgetUpdate", value);
        return;
    }
    if (choice>=70 && choice<=75) {
        static constexpr const wchar_t* kToggles[]{L"wifi", L"bluetooth", L"mute", L"focus", L"display", L"power"};
        Object patch;
        patch.SetNamedValue(L"toggleKind", str(kToggles[choice - 70]));
        value.SetNamedValue(L"configPatch", patch);
        sendWidgetCommand(L"widgetUpdate", value);
        return;
    }
    if (choice>=90 && choice<=94) {
        static constexpr const wchar_t* kGlassFaces[]{L"sculpted", L"stacked", L"editorial", L"capsule", L"rim"};
        Object patch;
        patch.SetNamedValue(L"faceStyle", str(kGlassFaces[choice - 90]));
        value.SetNamedValue(L"configPatch", patch);
        sendWidgetCommand(L"widgetUpdate", value);
        return;
    }
    if (choice==76 || choice==77) {
        Object patch;
        if (choice==76) {
            const bool cur = widget.config && widget.config.GetNamedBoolean(L"showSeconds", false);
            patch.SetNamedValue(L"showSeconds", flag(!cur));
        } else {
            const bool cur = widget.config && widget.config.GetNamedBoolean(L"hour12", false);
            patch.SetNamedValue(L"hour12", flag(!cur));
        }
        value.SetNamedValue(L"configPatch", patch);
        sendWidgetCommand(L"widgetUpdate", value);
        return;
    }
    if (choice>=82 && choice<=87) {
        value.SetNamedValue(L"size", str(std::to_wstring(choice - 80) + L"x2"));
        sendWidgetCommand(L"widgetUpdate", value);
        return;
    }
    if (choice>=120 && choice<=128) {
        static constexpr const wchar_t* kCardHexes[]{
            L"", L"#2C76D6", L"#A92D4B", L"#2D7FB8", L"#256B54",
            L"#B44B32", L"#2E3E6E", L"#5B4A8A", L"#F5F6FA",
        };
        Object patch;
        patch.SetNamedValue(L"cardColor", str(kCardHexes[choice - 120]));
        value.SetNamedValue(L"configPatch", patch);
        sendWidgetCommand(L"widgetUpdate", value);
        return;
    }
    if (choice==129) {
        value.SetNamedValue(L"page", str(L"widgets"));
        value.SetNamedValue(L"action", str(L"widgetConfigure"));
        sendWidgetCommand(L"settings", value);
        return;
    }
    if (choice>=30 && choice<=32) value.SetNamedValue(L"size",str(choice==30 ? L"small" : choice==31 ? L"medium" : L"large"));
    if (choice==33) value.SetNamedValue(L"material",str(L"liquidGlass"));
    if (choice==34) value.SetNamedValue(L"material",str(L"monetFrost"));
    if (choice==44) value.SetNamedValue(L"material",str(L"colorCard"));
    if (choice==45) value.SetNamedValue(L"material",str(L"solidDark"));
    if (choice==46) value.SetNamedValue(L"material",str(L"solidLight"));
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

// 当前快照同步的桌面边距参数，保证初始化布局、拖动网格、实时吸附预览与松手落位 100% 共享同一坐标系
desktop_glass::GlassParams g_desktopGlassParams{};

void arrangeWidgets(WidgetWindow& owner) {
    const RECT rawWork = availableSpace(owner.x, owner.y);
    const RECT work = applyDesktopMargins(rawWork, g_desktopGlassParams);
    std::vector<desktop_widget::ArrangeWidgetEntry> arrangeEntries;
    std::unordered_map<std::string, WidgetWindow*> byId;
    for (auto* peer : *owner.peers) {
        if (!peer || !EqualRect(&peer->workArea, &rawWork)) continue;
        const std::string idUtf8 = wideToUtf8(peer->id);
        byId[idUtf8] = peer;
        arrangeEntries.push_back(desktop_widget::ArrangeWidgetEntry{
            idUtf8, wideToUtf8(peer->stackId), peer->stackVisible, peer->locked
        });
    }
    const auto filtered = desktop_widget::filterWidgetsForArrange(arrangeEntries);
    std::vector<RECT> occupied;
    std::vector<WidgetWindow*> movable;
    for (const auto& id : filtered.lockedIds) {
        if (auto it = byId.find(id); it != byId.end()) {
            occupied.push_back(it->second->bounds());
        }
    }
    for (const auto& id : filtered.movableIds) {
        if (auto it = byId.find(id); it != byId.end()) {
            movable.push_back(it->second);
        }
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
    for (size_t i = 0; i < movable.size(); ++i) {
        auto* leader = movable[i];
        const RECT targetRect = occupied[reserved + i];
        positionWidget(*leader, targetRect, true);
        // 同步同叠放组隐藏成员的坐标与目标显示器，避免整理后翻牌跳回旧位
        if (!leader->stackId.empty()) {
            for (auto* peer : *owner.peers) {
                if (!peer || peer == leader || peer->stackId != leader->stackId || peer->stackVisible) continue;
                peer->x = targetRect.left;
                peer->y = targetRect.top;
                peer->targetDisplay = leader->targetDisplay;
                Object patch;
                patch.SetNamedValue(L"id", str(peer->id));
                patch.SetNamedValue(L"x", num(peer->x));
                patch.SetNamedValue(L"y", num(peer->y));
                if (!leader->targetDisplay.empty()) {
                    Object dp;
                    dp.SetNamedValue(L"display", str(leader->targetDisplay));
                    patch.SetNamedValue(L"displayPosition", dp);
                }
                sendWidgetCommand(L"widgetUpdate", patch);
            }
        }
    }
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

// 桌面圆角虚线吸附网格覆盖窗（拖动小组件时浮现，所见即所得高亮当前目标吸附槽）
struct DesktopGridOverlay {
    HWND hwnd = nullptr;
    bool visible = false;
    RECT lastWork{};
    RECT lastSnap{};
    float lastScale = 0.f;
    bool lastStackMerge = false;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    WidgetGdiSurface gdi;

    static LRESULT CALLBACK overlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (m == WM_NCHITTEST) return HTTRANSPARENT;
        return DefWindowProcW(h, m, w, l);
    }

    bool ensureInit() {
        if (!wic) {
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        }
        if (!d2d) {
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2d));
        }
        if (!hwnd) {
            static bool reg = false;
            if (!reg) {
                WNDCLASSEXW wc{sizeof(wc)};
                wc.lpfnWndProc = overlayProc;
                wc.hInstance = GetModuleHandleW(nullptr);
                wc.lpszClassName = L"DotIsleWidgetGridOverlay";
                RegisterClassExW(&wc);
                reg = true;
            }
            hwnd = CreateWindowExW(
                WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                L"DotIsleWidgetGridOverlay", L"", WS_POPUP,
                0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        }
        return hwnd && wic && d2d;
    }

    void destroy() noexcept {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        visible = false;
        lastStackMerge = false;
        gdi.reset();
        d2d.Reset();
        wic.Reset();
    }

    void show(RECT work, RECT snapRect, float scale, HWND draggedHwnd, bool stackMerge = false) {
        const LONG w = work.right - work.left;
        const LONG h = work.bottom - work.top;
        if (w <= 0 || h <= 0 || !ensureInit()) return;
        if (visible && EqualRect(&work, &lastWork) && EqualRect(&snapRect, &lastSnap) &&
            std::abs(scale - lastScale) < 0.01f && stackMerge == lastStackMerge) {
            return;
        }
        lastWork = work;
        lastSnap = snapRect;
        lastScale = scale;
        lastStackMerge = stackMerge;

        ComPtr<IWICBitmap> bmp;
        if (FAILED(wic->CreateBitmap(static_cast<UINT>(w), static_cast<UINT>(h), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp))) return;
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.f, 96.f);
        ComPtr<ID2D1RenderTarget> rt;
        if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) return;

        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush))) return;

        const float dashes[2] = {5.f * scale, 5.f * scale};
        ComPtr<ID2D1StrokeStyle> dashStyle;
        D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 10.f, D2D1_DASH_STYLE_CUSTOM, 0.f);
        d2d->CreateStrokeStyle(sp, dashes, 2, &dashStyle);

        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0.f, 0.f, 0.f, 0.f));

        // 1. 绘制与 widget_grid::place 100% 同源的 1×1 标准圆角方格阵（2×2 组件恰好占 2×2 格，4×2 占 4×2 格，严丝合缝）
        const float inset = std::round(widget_grid::gap * scale);
        const float cellStep = widget_grid::pitch * scale;
        const float cellSide = widget_grid::extent(1) * scale;
        const float rad = std::min(cellSide * 0.22f, 16.f * scale);
        for (int row = 0; ; ++row) {
            const float y0 = inset + std::round(row * cellStep);
            if (y0 + cellSide > static_cast<float>(h) + 1.f) break;
            for (int col = 0; ; ++col) {
                const float x0 = inset + std::round(col * cellStep);
                if (x0 + cellSide > static_cast<float>(w) + 1.f) break;
                const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                    D2D1::RectF(x0 + 0.5f, y0 + 0.5f, x0 + cellSide - 0.5f, y0 + cellSide - 0.5f), rad, rad);
                brush->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, 0.11f));
                rt->DrawRoundedRectangle(rr, brush.Get(), 1.6f * scale, dashStyle.Get());
                brush->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, 0.34f));
                rt->DrawRoundedRectangle(rr, brush.Get(), 1.0f * scale, dashStyle.Get());
            }
        }

        // 2. 高亮当前拖动目标吸附槽：普通吸附用科技蓝白框，智能叠放合并用琥珀金双层光晕框
        if (snapRect.right > snapRect.left && snapRect.bottom > snapRect.top) {
            const float sx0 = static_cast<float>(snapRect.left - work.left);
            const float sy0 = static_cast<float>(snapRect.top - work.top);
            const float sx1 = static_cast<float>(snapRect.right - work.left);
            const float sy1 = static_cast<float>(snapRect.bottom - work.top);
            const float sRad = std::min(std::min(sx1 - sx0, sy1 - sy0) * 0.24f, 26.f * scale);
            const D2D1_ROUNDED_RECT srr = D2D1::RoundedRect(
                D2D1::RectF(sx0 + 1.f, sy0 + 1.f, sx1 - 1.f, sy1 - 1.f), sRad, sRad);
            if (stackMerge) {
                brush->SetColor(D2D1::ColorF(1.0f, 0.68f, 0.18f, 0.22f));
                rt->FillRoundedRectangle(srr, brush.Get());
                brush->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, 0.24f));
                rt->DrawRoundedRectangle(srr, brush.Get(), 4.0f * scale);
                brush->SetColor(D2D1::ColorF(1.0f, 0.78f, 0.32f, 0.96f));
                rt->DrawRoundedRectangle(srr, brush.Get(), 2.6f * scale);
                const D2D1_ROUNDED_RECT innerRr = D2D1::RoundedRect(
                    D2D1::RectF(sx0 + 6.f * scale, sy0 + 6.f * scale, sx1 - 6.f * scale, sy1 - 6.f * scale),
                    std::max(4.f, sRad - 5.f * scale), std::max(4.f, sRad - 5.f * scale));
                brush->SetColor(D2D1::ColorF(1.0f, 0.92f, 0.68f, 0.75f));
                rt->DrawRoundedRectangle(innerRr, brush.Get(), 1.4f * scale, dashStyle.Get());
            } else {
                brush->SetColor(D2D1::ColorF(0.22f, 0.56f, 1.f, 0.16f));
                rt->FillRoundedRectangle(srr, brush.Get());
                brush->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, 0.20f));
                rt->DrawRoundedRectangle(srr, brush.Get(), 3.2f * scale);
                brush->SetColor(D2D1::ColorF(0.45f, 0.78f, 1.f, 0.92f));
                rt->DrawRoundedRectangle(srr, brush.Get(), 2.0f * scale);
            }
        }

        if (FAILED(rt->EndDraw())) return;

        // Write directly into the selected DIB. At 4K a second full-screen buffer costs 32 MiB.
        desktop_glass::ScreenDc screen;
        if (!gdi.ensure(screen.dc, static_cast<UINT>(w), static_cast<UINT>(h))) return;
        WICRect copyRc{0, 0, w, h};
        const UINT stride = static_cast<UINT>(w) * 4u;
        if (FAILED(bmp->CopyPixels(&copyRc, stride, stride * static_cast<UINT>(h), static_cast<BYTE*>(gdi.bits)))) return;
        POINT ptDst{work.left, work.top};
        SIZE sz{w, h};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(hwnd, screen.dc, &ptDst, &sz, gdi.memDc, &ptSrc, 0, &bf, ULW_ALPHA)) return;
        SetWindowPos(hwnd, draggedHwnd ? draggedHwnd : HWND_BOTTOM, work.left, work.top, w, h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        visible = true;
    }
} g_gridOverlay;

// 顶层速览（Quick Peek）与智能叠放（Smart Stack）运行时协调状态（桌面宿主 UI 线程独占）
thread_local desktop_widget::QuickPeekState g_quickPeek;
thread_local desktop_widget::SmartStackWheelController g_stackWheel;
thread_local std::unordered_map<std::string, std::string> g_stackActiveOverride;
thread_local std::unordered_map<std::string, std::uint64_t> g_stackManualSwitchMs;
thread_local std::vector<WidgetWindow*>* g_activePeersRef = nullptr;

struct QuickPeekBackdrop {
    HWND hwnd = nullptr;
    bool visible = false;

    static LRESULT CALLBACK backdropProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || (m == WM_KEYDOWN && w == VK_ESCAPE)) {
            const auto now = GetTickCount64();
            const bool exited = (m == WM_KEYDOWN)
                ? g_quickPeek.onEscapeKey(now)
                : g_quickPeek.onBackdropClick(now);
            if (exited) {
                ShowWindow(h, SW_HIDE);
                if (g_activePeersRef) {
                    for (auto* peer : *g_activePeersRef) {
                        if (peer && peer->hwnd && peer->stackVisible) {
                            SetWindowPos(peer->hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                        }
                    }
                }
                std::lock_guard wlk(g_wakeMutex);
                if (g_wakeEvent) SetEvent(g_wakeEvent);
            }
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }

    void ensureWindow() {
        if (hwnd) return;
        static bool reg = false;
        if (!reg) {
            WNDCLASSEXW wc{sizeof(wc)};
            wc.lpfnWndProc = backdropProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"DotIsleWidgetQuickPeekBackdrop";
            wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            RegisterClassExW(&wc);
            reg = true;
        }
        hwnd = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
            L"DotIsleWidgetQuickPeekBackdrop", L"", WS_POPUP,
            0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (hwnd) {
            const BYTE alpha = static_cast<BYTE>(std::clamp(std::lround(desktop_widget::QuickPeekState::kActiveBackdropAlpha * 255.f), 0L, 255L));
            SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
        }
    }

    void sync(bool active, const std::vector<WidgetWindow*>* peers) {
        if (active) {
            ensureWindow();
            if (hwnd) {
                const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
                const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
                const int vw = std::max(1, GetSystemMetrics(SM_CXVIRTUALSCREEN));
                const int vh = std::max(1, GetSystemMetrics(SM_CYVIRTUALSCREEN));
                SetWindowPos(hwnd, HWND_TOPMOST, vx, vy, vw, vh, SWP_SHOWWINDOW);
                SetForegroundWindow(hwnd);
                visible = true;
            }
            if (peers) {
                for (auto* peer : *peers) {
                    if (peer && peer->hwnd && peer->stackVisible) {
                        SetWindowPos(peer->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                        peer->dirty = true;
                    }
                }
            }
        } else if (visible || (hwnd && IsWindowVisible(hwnd))) {
            if (hwnd) ShowWindow(hwnd, SW_HIDE);
            visible = false;
            if (peers) {
                for (auto* peer : *peers) {
                    if (peer && peer->hwnd && peer->stackVisible) {
                        SetWindowPos(peer->hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    }
                }
            }
        }
    }

    void destroy() noexcept {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
        visible = false;
    }
} g_quickPeekBackdrop;

std::optional<desktop_widget::StackDropMatch> findWidgetStackDropTarget(const WidgetWindow& self) {
    if (!self.peers || self.locked) return std::nullopt;
    std::vector<desktop_widget::StackDragCandidate> cands;
    cands.reserve(self.peers->size());
    for (const auto* peer : *self.peers) {
        if (!peer) continue;
        const auto b = peer->bounds();
        desktop_widget::StackDragCandidate c{};
        c.id = wideToUtf8(peer->id);
        c.size = wideToUtf8(peer->size);
        c.stackId = wideToUtf8(peer->stackId);
        c.stackOrder = peer->stackOrder;
        c.bounds = {b.left, b.top, b.right, b.bottom};
        c.visible = peer->stackVisible;
        c.locked = peer->locked;
        cands.push_back(std::move(c));
    }
    const auto sb = self.bounds();
    return desktop_widget::findStackDropTarget(
        wideToUtf8(self.id),
        wideToUtf8(self.size),
        desktop_widget::RectInt{sb.left, sb.top, sb.right, sb.bottom},
        cands);
}

bool cycleWidgetStackMember(WidgetWindow& self, int stepDelta) {
    if (!self.peers || self.stackId.empty() || stepDelta == 0) return false;
    std::vector<std::pair<int, std::string>> ordered;
    for (const auto* peer : *self.peers) {
        if (peer && peer->stackId == self.stackId) {
            ordered.emplace_back(peer->stackOrder, wideToUtf8(peer->id));
        }
    }
    if (ordered.size() < 2) return false;
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first < b.first;
        return a.second < b.second;
    });
    std::vector<std::string> ids;
    ids.reserve(ordered.size());
    for (const auto& [_, uid] : ordered) ids.push_back(uid);
    const auto res = desktop_widget::stepSmartStackActive(ids, wideToUtf8(self.id), stepDelta);
    if (!res.changed || res.nextActiveId.empty()) return false;
    const std::string sid = wideToUtf8(self.stackId);
    g_stackActiveOverride[sid] = res.nextActiveId;
    g_stackManualSwitchMs[sid] = GetTickCount64();
    std::lock_guard wlk(g_wakeMutex);
    if (g_wakeEvent) SetEvent(g_wakeEvent);
    return true;
}

RECT computeWidgetSnapTarget(const WidgetWindow& self, RECT* outWork = nullptr) {
    std::vector<RECT> occupied;
    if (self.peers) {
        for (auto* peer : *self.peers) {
            if (peer && peer != &self && desktop_widget::widgetOccupiesCollisionSlot(peer->stackVisible)) {
                occupied.push_back(peer->bounds());
            }
        }
    }
    const auto sz = self.pixels();
    const auto work = applyDesktopMargins(availableSpace(self.x + sz.cx / 2, self.y + sz.cy / 2), g_desktopGlassParams);
    if (outWork) *outWork = work;
    return widget_grid::place(work, {self.x, self.y}, sz, self.effectiveScale(), occupied, false);
}

LRESULT CALLBACK widgetWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<WidgetWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp != 0) {
            g_gridOverlay.destroy();
            g_quickPeekBackdrop.destroy();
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
    case WM_GETOBJECT:
        if (self && self->uiaHost) {
            self->syncAccessibility(false);
            if (auto res = self->uiaHost->handleGetObject(wp, lp)) return *res;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case accessibility::IslandUiaHost::kDefaultAsyncDispatchMessage:
        if (self && self->uiaHost) self->uiaHost->drainPendingActions();
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && g_quickPeek.isActive()) {
            if (g_quickPeek.onEscapeKey(GetTickCount64())) {
                g_quickPeekBackdrop.sync(false, self ? self->peers : g_activePeersRef);
                std::lock_guard wlk(g_wakeMutex);
                if (g_wakeEvent) SetEvent(g_wakeEvent);
            }
            return 0;
        }
        if (self) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wp == VK_APPS || (wp == VK_F10 && shift)) {
                RECT wr{};
                GetWindowRect(hwnd, &wr);
                POINT pt{(wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2};
                try { showWidgetMenu(*self, pt); } catch (...) { MessageBeep(MB_ICONWARNING); }
                return 0;
            }
            const auto key = accessibility::keyboardKeyFromWin32Vk(static_cast<uint32_t>(wp));
            if (key != accessibility::KeyboardKey::Unknown) {
                const auto tree = self->buildSurfaceTree();
                const auto outcome = self->keyboardNav.handleKeyDown(key, shift, false, tree);
                if (outcome.handled) {
                    if (outcome.requestExitFocus) {
                        self->keyboardNav.exitFocus();
                    } else if (outcome.activateNode && outcome.activateNode->actionKind == accessibility::NodeActionKind::OpenContextMenu) {
                        RECT wr{};
                        GetWindowRect(hwnd, &wr);
                        POINT pt{(wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2};
                        try { showWidgetMenu(*self, pt); } catch (...) { MessageBeep(MB_ICONWARNING); }
                    }
                    self->syncAccessibility(true);
                    if (outcome.focusChanged && self->uiaHost) self->uiaHost->notifyFocusChanged();
                    self->dirty = true;
                    return 0;
                }
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSEWHEEL:
        if (self && !self->stackId.empty() && self->stackSize >= 2) {
            const int step = g_stackWheel.consumeWheel(
                wideToUtf8(self->stackId),
                GET_WHEEL_DELTA_WPARAM(wp),
                GetTickCount64());
            if (step != 0) {
                cycleWidgetStackMember(*self, step);
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_KILLFOCUS:
        if (self) {
            self->keyboardNav.exitFocus();
            self->dirty = true;
        }
        return 0;
    case WM_NCDESTROY:
        if (self && self->uiaHost) self->uiaHost->disconnect();
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
        if (self) {
            self->dirty = true;
            std::lock_guard wlk(g_wakeMutex);
            if (g_wakeEvent) SetEvent(g_wakeEvent);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_CONTEXTMENU:
        if (self) {
            POINT cursor{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            if (lp==-1) GetCursorPos(&cursor);
            try { showWidgetMenu(*self,cursor); } catch (...) { MessageBeep(MB_ICONWARNING); }
        }
        return 0;
    case WM_DROPFILES:
        if (self) {
            HDROP hDrop = reinterpret_cast<HDROP>(wp);
            const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
            std::vector<std::string> rawPaths;
            std::vector<bool> isDirFlags;
            rawPaths.reserve(std::min<UINT>(count, 16u));
            isDirFlags.reserve(std::min<UINT>(count, 16u));
            for (UINT i = 0; i < std::min<UINT>(count, 16u); ++i) {
                const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                if (len == 0 || len > 32760u) continue;
                std::wstring path(len, L'\0');
                if (DragQueryFileW(hDrop, i, path.data(), len + 1) == len) {
                    const DWORD attrs = GetFileAttributesW(path.c_str());
                    const bool isDir = (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);
                    rawPaths.push_back(wideToUtf8(path));
                    isDirFlags.push_back(isDir);
                }
            }
            DragFinish(hDrop);
            const auto decision = desktop_widget::classifyWidgetDrop(wideToUtf8(self->kind), rawPaths, isDirFlags);
            if (decision.action == desktop_widget::WidgetDropAction::SetPhotoSource && !decision.acceptedPaths.empty()) {
                const std::wstring droppedW = utf8ToWide(
                    reinterpret_cast<const uint8_t*>(decision.acceptedPaths.front().data()),
                    decision.acceptedPaths.front().size());
                std::error_code ec;
                const Path p(droppedW);
                const Text folderVal = std::filesystem::is_directory(p, ec) ? droppedW : p.parent_path().wstring();
                Object patch, req;
                patch.SetNamedValue(L"folder", str(folderVal));
                req.SetNamedValue(L"id", str(self->id));
                req.SetNamedValue(L"configPatch", patch);
                sendWidgetCommand(L"widgetUpdate", req);
            } else if (decision.action == desktop_widget::WidgetDropAction::SetLauncherTarget && !decision.acceptedPaths.empty()) {
                const std::wstring targetW = utf8ToWide(
                    reinterpret_cast<const uint8_t*>(decision.acceptedPaths.front().data()),
                    decision.acceptedPaths.front().size());
                Object patch, req;
                patch.SetNamedValue(L"target", str(targetW));
                req.SetNamedValue(L"id", str(self->id));
                req.SetNamedValue(L"configPatch", patch);
                sendWidgetCommand(L"widgetUpdate", req);
            } else if (decision.action == desktop_widget::WidgetDropAction::AppendAppItems && !decision.acceptedPaths.empty()) {
                Array merged;
                if (auto existing = namedArr(self->config, L"items")) {
                    for (unsigned i = 0; i < existing.Size() && merged.Size() < 9u; ++i) {
                        merged.Append(existing.GetAt(i));
                    }
                }
                for (const auto& pUtf8 : decision.acceptedPaths) {
                    if (merged.Size() >= 9u) break;
                    const std::wstring itemW = utf8ToWide(reinterpret_cast<const uint8_t*>(pUtf8.data()), pUtf8.size());
                    merged.Append(str(itemW));
                }
                Object patch, req;
                patch.SetNamedValue(L"items", merged);
                req.SetNamedValue(L"id", str(self->id));
                req.SetNamedValue(L"configPatch", patch);
                sendWidgetCommand(L"widgetUpdate", req);
            } else if (decision.action == desktop_widget::WidgetDropAction::AddToFileShelf && !decision.acceptedPaths.empty()) {
                for (const auto& pUtf8 : decision.acceptedPaths) {
                    const std::wstring itemW = utf8ToWide(reinterpret_cast<const uint8_t*>(pUtf8.data()), pUtf8.size());
                    Object req;
                    req.SetNamedValue(L"path", str(itemW));
                    sendWidgetCommand(L"shelfAdd", req);
                }
            }
            return 0;
        }
        return 0;
    case WM_CAPTURECHANGED:
        g_gridOverlay.destroy();
        if (self) {
            if (self->dragging) {
                self->dragging = false;
                const auto start = self->dragStartWin;
                positionWidget(*self,{start.x,start.y},false);
            }
            self->activeSlider.reset();
            self->sliderThrottle.reset();
            self->pressedAi.reset();
            self->pressedDecl.reset();
            self->pressedPluginButton.clear();
            self->pressedTodo.clear();
            self->pressedAction = 0;
            self->pressedPluginId.clear();
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (self) if (auto sl = self->sliderAt(lp)) {
            self->activeSlider = *sl;
            self->sliderThrottle.reset();
            SetCapture(hwnd);
            const float eff = self->effectiveScale();
            const float frac = desktop_widget::computeSliderFraction(*sl, GET_X_LPARAM(lp) / eff, GET_Y_LPARAM(lp) / eff);
            const int pct = desktop_widget::sliderFractionToPercent(frac);
            if (self->sliderThrottle.shouldEmit(pct, GetTickCount64(), false)) {
                if (sl->kind == desktop_widget::SliderKind::Volume) {
                    Object v;
                    v.SetNamedValue(L"level", num(pct));
                    sendWidgetCommand(L"widgetVolume", v);
                } else if (sl->kind == desktop_widget::SliderKind::Brightness) {
                    Object v;
                    v.SetNamedValue(L"brightness", num(pct));
                    sendWidgetCommand(L"widgetVolume", v);
                }
            }
            return 0;
        }
        if (self) if (auto ai = self->aiAt(lp)) {
            self->pressedAi = *ai;
            SetCapture(hwnd);
            return 0;
        }
        if (self) if (auto dt = self->declAt(lp)) {
            self->pressedDecl = *dt;
            SetCapture(hwnd);
            return 0;
        }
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
            RECT work{};
            const RECT snap = computeWidgetSnapTarget(*self, &work);
            g_gridOverlay.show(work, snap, self->effectiveScale(), hwnd, false);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (self && self->activeSlider && (wp & MK_LBUTTON)) {
            const float eff = self->effectiveScale();
            const float frac = desktop_widget::computeSliderFraction(*self->activeSlider, GET_X_LPARAM(lp) / eff, GET_Y_LPARAM(lp) / eff);
            const int pct = desktop_widget::sliderFractionToPercent(frac);
            if (self->sliderThrottle.shouldEmit(pct, GetTickCount64(), false)) {
                if (self->activeSlider->kind == desktop_widget::SliderKind::Volume) {
                    Object v;
                    v.SetNamedValue(L"level", num(pct));
                    sendWidgetCommand(L"widgetVolume", v);
                } else if (self->activeSlider->kind == desktop_widget::SliderKind::Brightness) {
                    Object v;
                    v.SetNamedValue(L"brightness", num(pct));
                    sendWidgetCommand(L"widgetVolume", v);
                }
            }
            return 0;
        }
        if (self && self->dragging && (wp & MK_LBUTTON)) {
            POINT cur{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd,&cur);
            self->x = self->dragStartWin.x + (cur.x - self->dragStartCursor.x);
            self->y = self->dragStartWin.y + (cur.y - self->dragStartCursor.y);
            SetWindowPos(hwnd, g_quickPeek.wantsTopmost() ? HWND_TOPMOST : HWND_BOTTOM, self->x, self->y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            RECT work{};
            const RECT snap = computeWidgetSnapTarget(*self, &work);
            if (const auto stackDrop = findWidgetStackDropTarget(*self)) {
                const RECT mergeRect{stackDrop->targetBounds.left, stackDrop->targetBounds.top,
                                     stackDrop->targetBounds.right, stackDrop->targetBounds.bottom};
                g_gridOverlay.show(work, mergeRect, self->effectiveScale(), hwnd, true);
            } else {
                g_gridOverlay.show(work, snap, self->effectiveScale(), hwnd, false);
            }
            // 晶透玻璃与莫奈毛玻璃支持「拖到哪，映到哪」实时折射刷新（~60fps 节流）
            if (desktop_glass::materialNeedsBackdrop(desktop_glass::parseMaterialKind(self->material, false))) {
                const ULONGLONG nowTick = GetTickCount64();
                if (nowTick - self->lastDragPaintMs >= 16ULL) {
                    self->lastDragPaintMs = nowTick;
                    self->dirty = true;
                    std::lock_guard wlk(g_wakeMutex);
                    if (g_wakeEvent) SetEvent(g_wakeEvent);
                }
            }
        } else if (self && !self->dragging) {
            if (!self->trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                self->trackingMouse = (TrackMouseEvent(&tme) != FALSE);
            }
            const auto pxSz = self->pixels();
            const float nx = pxSz.cx > 0 ? std::clamp(static_cast<float>(GET_X_LPARAM(lp)) / static_cast<float>(pxSz.cx), 0.f, 1.f) : 0.5f;
            const float ny = pxSz.cy > 0 ? std::clamp(static_cast<float>(GET_Y_LPARAM(lp)) / static_cast<float>(pxSz.cy), 0.f, 1.f) : 0.5f;
            const bool movedEnough = !self->hovered || std::abs(nx - self->cursorNormX) > 0.025f || std::abs(ny - self->cursorNormY) > 0.025f;
            self->hovered = true;
            self->cursorNormX = nx;
            self->cursorNormY = ny;
            if (movedEnough && desktop_glass::parseMaterialKind(self->material, false) == desktop_glass::WidgetMaterialKind::LiquidGlass) {
                const ULONGLONG nowTick = GetTickCount64();
                if (nowTick - self->lastDragPaintMs >= 33ULL) {
                    self->lastDragPaintMs = nowTick;
                    self->dirty = true;
                    std::lock_guard wlk(g_wakeMutex);
                    if (g_wakeEvent) SetEvent(g_wakeEvent);
                }
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        if (self) {
            self->trackingMouse = false;
            if (self->hovered) {
                self->hovered = false;
                self->cursorNormX = 0.5f;
                self->cursorNormY = 0.5f;
                if (desktop_glass::parseMaterialKind(self->material, false) == desktop_glass::WidgetMaterialKind::LiquidGlass) {
                    self->dirty = true;
                    std::lock_guard wlk(g_wakeMutex);
                    if (g_wakeEvent) SetEvent(g_wakeEvent);
                }
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (self && self->activeSlider) {
            const auto sl = *self->activeSlider;
            self->activeSlider.reset();
            ReleaseCapture();
            const float eff = self->effectiveScale();
            const float frac = desktop_widget::computeSliderFraction(sl, GET_X_LPARAM(lp) / eff, GET_Y_LPARAM(lp) / eff);
            const int pct = desktop_widget::sliderFractionToPercent(frac);
            if (self->sliderThrottle.shouldEmit(pct, GetTickCount64(), true)) {
                if (sl.kind == desktop_widget::SliderKind::Volume) {
                    Object v;
                    v.SetNamedValue(L"level", num(pct));
                    sendWidgetCommand(L"widgetVolume", v);
                } else if (sl.kind == desktop_widget::SliderKind::Brightness) {
                    Object v;
                    v.SetNamedValue(L"brightness", num(pct));
                    sendWidgetCommand(L"widgetVolume", v);
                }
            }
            self->sliderThrottle.reset();
            return 0;
        }
        if (self && self->pressedAi) {
            const auto target = *self->pressedAi;
            self->pressedAi.reset();
            ReleaseCapture();
            if (auto hit = self->aiAt(lp); hit && hit->verb == target.verb && hit->sessionId == target.sessionId) {
                try {
                    Object req;
                    req.SetNamedValue(L"sessionId", str(target.sessionId));
                    if (target.verb == L"focus") {
                        sendWidgetCommand(L"aiSessionFocus", req);
                    } else if (target.verb == L"approve" || target.verb == L"reject") {
                        req.SetNamedValue(L"action", str(target.verb));
                        sendWidgetCommand(L"aiSessionRespond", req);
                    }
                } catch (...) { MessageBeep(MB_ICONWARNING); }
            }
            return 0;
        }
        if (self && self->pressedDecl) {
            const auto target = *self->pressedDecl;
            self->pressedDecl.reset();
            ReleaseCapture();
            if (auto hit = self->declAt(lp); hit && hit->actionId == target.actionId) {
                try {
                    std::string specJson;
                    std::string stateJson;
                    if (self->config && self->config.HasKey(L"declarativeSpec")) {
                        auto sv = self->config.Lookup(L"declarativeSpec");
                        if (sv && sv.ValueType() == JsonValueType::String) {
                            specJson = wideToUtf8(std::wstring_view(sv.GetString()));
                        } else if (sv && sv.ValueType() == JsonValueType::Object) {
                            auto s = sv.Stringify();
                            specJson = wideToUtf8(std::wstring_view(s.c_str(), s.size()));
                        }
                    }
                    if (self->config && self->config.HasKey(L"declarativeState")) {
                        auto stv = self->config.Lookup(L"declarativeState");
                        if (stv && stv.ValueType() == JsonValueType::String) {
                            stateJson = wideToUtf8(std::wstring_view(stv.GetString()));
                        } else if (stv && stv.ValueType() == JsonValueType::Object) {
                            auto s = stv.Stringify();
                            stateJson = wideToUtf8(std::wstring_view(s.c_str(), s.size()));
                        }
                    }
                    const auto parsed = island::declarative_widget::parseAndValidateSpec(specJson);
                    if (parsed.ok) {
                        auto state = parsed.spec.initialState;
                        if (!stateJson.empty()) {
                            island::declarative_widget::mergeStateJson(stateJson, state);
                        }
                        SYSTEMTIME nowSt{};
                        GetLocalTime(&nowSt);
                        char dayBuf[16];
                        std::snprintf(dayBuf, sizeof(dayBuf), "%04u-%02u-%02u",
                                      static_cast<unsigned>(nowSt.wYear),
                                      static_cast<unsigned>(nowSt.wMonth),
                                      static_cast<unsigned>(nowSt.wDay));
                        if (island::declarative_widget::applyDeclarativeAction(parsed.spec, target.actionId, state, dayBuf)) {
                            const std::string nextJson = island::declarative_widget::serializeStateJson(state);
                            const std::wstring nextW = utf8ToWide(
                                reinterpret_cast<const uint8_t*>(nextJson.data()), nextJson.size());
                            Object cfgPatch;
                            cfgPatch.SetNamedValue(L"declarativeState", str(nextW));
                            Object req;
                            req.SetNamedValue(L"id", str(self->id));
                            req.SetNamedValue(L"configPatch", cfgPatch);
                            sendWidgetCommand(L"widgetUpdate", req);
                            if (self->config) {
                                self->config.SetNamedValue(L"declarativeState", str(nextW));
                            }
                            self->dirty = true;
                        }
                    }
                } catch (...) { MessageBeep(MB_ICONWARNING); }
            }
            return 0;
        }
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
            g_gridOverlay.destroy();
            ReleaseCapture();
            if (self->x!=self->dragStartWin.x || self->y!=self->dragStartWin.y) {
                try {
                    // 优先检测同尺寸智能叠放拖叠合并
                    if (const auto stackDrop = findWidgetStackDropTarget(*self)) {
                        const std::wstring stackIdW = utf8ToWide(
                            reinterpret_cast<const uint8_t*>(stackDrop->stackId.data()), stackDrop->stackId.size());
                        if (stackDrop->creatingNewStack) {
                            const std::wstring targetIdW = utf8ToWide(
                                reinterpret_cast<const uint8_t*>(stackDrop->targetId.data()), stackDrop->targetId.size());
                            Object targetPatch;
                            targetPatch.SetNamedValue(L"id", str(targetIdW));
                            targetPatch.SetNamedValue(L"stackId", str(stackIdW));
                            targetPatch.SetNamedValue(L"stackOrder", num(stackDrop->targetOrder));
                            sendWidgetCommand(L"widgetUpdate", targetPatch);
                        }
                        Object selfPatch;
                        selfPatch.SetNamedValue(L"id", str(self->id));
                        selfPatch.SetNamedValue(L"stackId", str(stackIdW));
                        selfPatch.SetNamedValue(L"stackOrder", num(stackDrop->nextOrder));
                        selfPatch.SetNamedValue(L"x", num(stackDrop->targetBounds.left));
                        selfPatch.SetNamedValue(L"y", num(stackDrop->targetBounds.top));
                        sendWidgetCommand(L"widgetUpdate", selfPatch);
                        const RECT targetRect{stackDrop->targetBounds.left, stackDrop->targetBounds.top,
                                              stackDrop->targetBounds.right, stackDrop->targetBounds.bottom};
                        positionWidget(*self, targetRect, false);
                        g_stackActiveOverride[stackDrop->stackId] = wideToUtf8(self->id);
                        g_stackManualSwitchMs[stackDrop->stackId] = GetTickCount64();
                        std::lock_guard wlk(g_wakeMutex);
                        if (g_wakeEvent) SetEvent(g_wakeEvent);
                        return 0;
                    }
                    std::vector<RECT> occupied;
                    for (auto* peer : *self->peers) {
                        if (peer != self && desktop_widget::widgetOccupiesCollisionSlot(peer->stackVisible)) {
                            occupied.push_back(peer->bounds());
                        }
                    }
                    const auto size = self->pixels();
                    const UINT targetDpi = monitorDpiForPoint(self->x + size.cx/2, self->y + size.cy/2);
                    if (self->dpi != targetDpi) {
                        self->dpi = targetDpi;
                        self->dirty = true;
                    }
                    // 松手落位与拖动蓝色吸附预览 100% 共享 computeWidgetSnapTarget，所见即所得绝不偏差或误弹
                    const auto rect = computeWidgetSnapTarget(*self);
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
                SetWindowPos(hwnd, g_quickPeek.wantsTopmost() ? HWND_TOPMOST : HWND_BOTTOM, suggested->left, suggested->top, sz.cx, sz.cy, SWP_NOACTIVATE);
            }
            std::lock_guard wlk(g_wakeMutex);
            if (g_wakeEvent) SetEvent(g_wakeEvent);
        }
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (msg == WM_DISPLAYCHANGE || wp == SPI_SETWORKAREA || wp == SPI_SETDESKWALLPAPER || wp == SPI_SETHIGHCONTRAST) {
            if (msg == WM_DISPLAYCHANGE || wp == SPI_SETDESKWALLPAPER) {
                g_wallpaperInvalidateSeq.fetch_add(1, std::memory_order_release);
            }
            if (self && self->peers) {
                for (auto* peer : *self->peers) {
                    if (!peer) continue;
                    if (msg == WM_DISPLAYCHANGE || wp == SPI_SETWORKAREA) {
                        peer->dpi = monitorDpiForPoint(peer->x, peer->y);
                        peer->needsPlacement = true;
                    }
                    peer->dirty = true;
                }
            } else if (self) {
                if (msg == WM_DISPLAYCHANGE || wp == SPI_SETWORKAREA) {
                    self->dpi = monitorDpiForPoint(self->x, self->y);
                    self->needsPlacement = true;
                }
                self->dirty = true;
            }
            std::lock_guard wlk(g_wakeMutex);
            if (g_wakeEvent) SetEvent(g_wakeEvent);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_WINDOWPOSCHANGING: {
        auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
        if (pos && !(pos->flags & SWP_NOZORDER)) {
            pos->hwndInsertAfter = g_quickPeek.wantsTopmost() ? HWND_TOPMOST : HWND_BOTTOM;
        }
        return 0;
    }
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void presentLayered(HWND hwnd, int x, int y, UINT w, UINT h, const std::vector<uint8_t>& bgra,
                    WidgetGdiSurface* gdiCache = nullptr) {
    if (!hwnd || w == 0 || h == 0 || bgra.size() < static_cast<size_t>(w) * h * 4) return;
    desktop_glass::ScreenDc screen;
    const HDC screenDc = screen.dc;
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
    std::uint64_t historyGeneration,
    const desktop_glass::GlassParams& glassParams,
    bool systemDark,
    std::uint64_t backdropGeneration,
    std::uint64_t liveCaptureFrame) {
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
    h.mixU32(static_cast<std::uint32_t>(ww.stackSize));
    h.mixU32(static_cast<std::uint32_t>(ww.stackIndex));
    h.mixByte(systemDark ? 1u : 0u);
    h.mixByte(static_cast<std::uint8_t>(glassParams.cornerPreset));
    h.mixByte(static_cast<std::uint8_t>(glassParams.widgetTheme));
    h.mixString(glassParams.customFontFamily);
    h.mixU32(static_cast<std::uint32_t>(ww.waterGoal));
    const auto matKind = desktop_glass::parseMaterialKind(ww.material, systemDark);
    if (desktop_glass::materialNeedsBackdrop(matKind)) {
        h.mixU32(static_cast<std::uint32_t>(ww.x));
        h.mixU32(static_cast<std::uint32_t>(ww.y));
        h.mixU64(backdropGeneration);
        h.mixByte(static_cast<std::uint8_t>(glassParams.backdropMode));
        h.mixU32(static_cast<std::uint32_t>(std::lround(glassParams.refraction * 1000.f)));
        h.mixU32(static_cast<std::uint32_t>(std::lround(glassParams.dispersion * 1000.f)));
        h.mixU32(static_cast<std::uint32_t>(std::lround(glassParams.blur * 1000.f)));
        h.mixU32(static_cast<std::uint32_t>(std::lround(glassParams.saturation * 1000.f)));
        h.mixU32(static_cast<std::uint32_t>(std::lround(glassParams.specularAngle * 10.f)));
        h.mixByte(glassParams.borderEnabled ? 1u : 0u);
        h.mixU32(static_cast<std::uint32_t>(std::lround(glassParams.tintStrength * 1000.f)));
        if (matKind == desktop_glass::WidgetMaterialKind::LiquidGlass) {
            h.mixByte(ww.hovered ? 1u : 0u);
            if (ww.hovered) {
                h.mixU32(static_cast<std::uint32_t>(std::lround(ww.cursorNormX * 40.f)));
                h.mixU32(static_cast<std::uint32_t>(std::lround(ww.cursorNormY * 40.f)));
            }
        }
        if (glassParams.backdropMode == desktop_glass::BackdropSampleMode::Live) {
            h.mixU64(liveCaptureFrame);
        }
    }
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
    const auto gran = desktop_widget::classifyWidgetSweepGranularity(
        ww.kind, ww.size, safeField(ww.config, L"faceStyle"));
    const bool isUptime = (ww.kind == L"uptime" || ww.kind == L"photoFrame");
    h.mixU64(desktop_widget::computeTimeBucket(gran, clockNow, isUptime));

    const auto& k = ww.kind;
    if (k == L"system" || k == L"systemPro" || k == L"cpuTemp" || k == L"diskSpeed" || k == L"netSpeed" || k == L"netQuality") {
        hashNamedJson(h, parsedRoot, L"systemMetrics");
        h.mixU64(historyGeneration);
    } else if (k == L"weather" || k == L"weatherForecast" || k == L"daylight") {
        hashNamedJson(h, parsedRoot, L"weather");
        hashNamedJson(h, parsedRoot, L"settings");
    } else if (k == L"music" || k == L"vinylRecord") {
        hashNamedJson(h, parsedRoot, L"media");
        hashNamedJson(h, parsedRoot, L"musicPreview");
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
            rd.glassParams = parseGlassParamsFromSnapshot(rd.snapshot);
            rd.systemDark = isSnapshotDarkTheme(rd.snapshot);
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
        // 强制启用 Per-Monitor V2 DPI 感知：确保 GetMonitorInfoW、GetDpiForMonitor、UpdateLayeredWindow
        // 与拖动吸附网格覆盖窗 100% 统一在真实物理像素坐标系下，彻底消灭高 DPI 虚拟化双倍放大与网格错位！
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        // CoScopeGuard 必须最先构造，确保所有 COM / WinRT 对象都在 CoUninitialize() 之前析构！
        CoScopeGuard coGuard(COINIT_APARTMENTTHREADED);
        if (!coGuard.ok()) return -1;
        UniqueHandle wake(CreateEventW(nullptr, FALSE, TRUE, nullptr));
        if (!wake) return -1;
        const HANDLE localWake = wake.get();
        {
            std::lock_guard wlk(g_wakeMutex);
            // Run owns the handle. A second caller cannot replace a live wait target.
            if (g_wakeEvent) return -1;
            g_wakeEvent = localWake;
        }
        struct WakeCleanup {
            ~WakeCleanup() noexcept {
                g_gridOverlay.destroy();
                photoAsyncService().shutdown();
#ifdef DOTISLE_HAS_SKIA
                {
                    std::lock_guard lk(coverMutex);
                    lastCoverImage.reset();
                    lastCoverPath.clear();
                }
                // 必须在 CoScopeGuard::~CoScopeGuard() 执行 CoUninitialize/RoUninitialize 之前释放 DirectWrite 字体缓存，
                // 消除 DirectWrite COM 对象泄漏与同进程二次运行时的悬空套间指针。
                skia_ui::shutdownFontCache();
#endif
                std::lock_guard wlk(g_wakeMutex);
                g_wakeEvent = nullptr;
                g_stop.store(false, std::memory_order_release);
                std::lock_guard snapshotLock(g_snapMutex);
                std::string{}.swap(g_lastSnapshot);
            }
        } wakeGuard;
        g_widgetMenuLifecycle.reset();
        g_activeMenuHwnd.store(nullptr, std::memory_order_release);
        photoAsyncService().restart();

        WNDCLASSW wc{};
        wc.lpfnWndProc = widgetWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"DotIsle.DesktopWidget.Native";
        RegisterClassW(&wc);

        {
            std::lock_guard lk(g_desktopSessionMutex);
            g_desktopSessionState.reset();
        }
        g_desktopSessionSuspended.store(false, std::memory_order_release);
        g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

        WNDCLASSW sentinelWc{};
        sentinelWc.lpfnWndProc = desktopHostSentinelWndProc;
        sentinelWc.hInstance = GetModuleHandleW(nullptr);
        sentinelWc.lpszClassName = L"DotIsle.DesktopHost.Sentinel";
        RegisterClassW(&sentinelWc);
        // 必须创建为不可见顶层窗口（非 HWND_MESSAGE），才能稳定接收 Explorer 广播的 TaskbarCreated 与 WM_POWERBROADCAST。
        HWND sentinelHwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            sentinelWc.lpszClassName, L"", WS_POPUP,
            0, 0, 0, 0, nullptr, nullptr, sentinelWc.hInstance, nullptr);
        bool wtsRegistered = false;
        if (sentinelHwnd) {
            if (WTSRegisterSessionNotification(sentinelHwnd, NOTIFY_FOR_THIS_SESSION)) {
                wtsRegistered = true;
            } else {
                const DWORD err = GetLastError();
                wchar_t dbg[160]{};
                swprintf_s(dbg, L"[DotIsle] WTSRegisterSessionNotification 失败（err=%lu），降级为仅电源/Explorer 恢复\n", err);
                OutputDebugStringW(dbg);
            }
        }
        struct SentinelCleanup {
            HWND hwnd = nullptr;
            bool wts = false;
            ~SentinelCleanup() noexcept {
                if (hwnd) {
                    if (wts) {
                        WTSUnRegisterSessionNotification(hwnd);
                    }
                    DestroyWindow(hwnd);
                }
            }
        } sentinelGuard{sentinelHwnd, wtsRegistered};
        uint64_t seenSessionRecoverySeq = g_sessionRecoverySeq.load(std::memory_order_acquire);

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
        desktop_glass::Win32DesktopBackdropService backdropService;
        uint64_t seenVersion = 0;
        uint64_t seenWallpaperSeq = g_wallpaperInvalidateSeq.load(std::memory_order_acquire);
        uint64_t historyGeneration = 0;
        uint64_t liveCaptureFrame = 0;
        ULONGLONG lastLiveCaptureMs = 0;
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
                    bool nextStackAutoRotate = item.GetNamedBoolean(L"stackAutoRotate", true);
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
                        ww->stackAutoRotate = nextStackAutoRotate;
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
                            DragAcceptFiles(ww->hwnd, TRUE);
                            auto* rawWidget = ww.get();
                            ww->uiaHost = std::make_unique<accessibility::IslandUiaHost>(
                                ww->hwnd,
                                [rawWidget](const accessibility::SemanticNode& node) {
                                    if (!rawWidget || !rawWidget->hwnd) return;
                                    if (node.actionKind == accessibility::NodeActionKind::OpenContextMenu) {
                                        RECT wr{};
                                        GetWindowRect(rawWidget->hwnd, &wr);
                                        POINT pt{(wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2};
                                        try { showWidgetMenu(*rawWidget, pt); } catch (...) {}
                                    }
                                });
                            ww->syncAccessibility(false);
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
                        if (it->second->stackId != nextStackId || it->second->stackOrder != nextStackOrder ||
                            it->second->stackAutoRotate != nextStackAutoRotate) {
                            it->second->stackId = nextStackId;
                            it->second->stackOrder = nextStackOrder;
                            it->second->stackAutoRotate = nextStackAutoRotate;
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
                        UINT curDpi = monitorDpiForPoint(widget.x, widget.y);
                        if (!widget.targetDisplay.empty()) {
                            const auto targetMatch = desktop_widget::resolveTargetMonitorMatch(
                                displayDescriptors, wideToUtf8(widget.targetDisplay), widget.x, widget.y);
                            if (targetMatch.monitor) {
                                area = {targetMatch.monitor->workArea.left, targetMatch.monitor->workArea.top,
                                        targetMatch.monitor->workArea.right, targetMatch.monitor->workArea.bottom};
                                if (targetMatch.monitor->dpi > 0) {
                                    curDpi = mm_runtime::sanitizeDpi(targetMatch.monitor->dpi);
                                }
                            }
                        }
                        if (curDpi != widget.dpi) {
                            widget.dpi = curDpi;
                            widget.needsPlacement = true;
                            widget.dirty = true;
                        }
                        widget.needsPlacement |= !EqualRect(&area,&widget.workArea);
                    }
                }
                g_activePeersRef = &peers;
                // 采集实时上下文信号用于智能叠放自动轮换（全部源自真实系统快照，无伪造数据）
                desktop_widget::SmartStackContext stackCtx{};
                if (auto mediaObj = namedObj(parsedRoot, L"media")) {
                    stackCtx.musicPlaying = mediaObj.GetNamedBoolean(L"playing", false);
                }
                if (auto timerObj = activeTimer(parsedRoot)) {
                    stackCtx.focusRunning = timerObj.GetNamedBoolean(L"running", false);
                }
                if (auto aiArr = namedArr(parsedRoot, L"aiSessions")) {
                    for (auto entry : aiArr) {
                        if (entry.ValueType() != JsonValueType::Object) continue;
                        auto so = entry.GetObject();
                        const auto st = safeField(so, L"status");
                        if (st == L"waiting_approval") {
                            stackCtx.aiWaitingApproval = true;
                            stackCtx.aiActive = true;
                        } else if (st == L"running" || st == L"thinking" || st == L"tool_use") {
                            stackCtx.aiActive = true;
                        }
                    }
                }
                if (auto calObj = namedObj(parsedRoot, L"calendar")) {
                    if (auto activeEv = namedObj(calObj, L"activeEvent")) {
                        const double remSec = activeEv.GetNamedNumber(L"remainingSec", -1.0);
                        if (activeEv.GetNamedBoolean(L"ongoing", false)) {
                            stackCtx.meetingSoonMinutes = 0;
                        } else if (remSec >= 0.0) {
                            stackCtx.meetingSoonMinutes = static_cast<int>(remSec / 60.0);
                        }
                    }
                }
                if (auto wObj = namedObj(parsedRoot, L"weather")) {
                    const int wCode = static_cast<int>(wObj.GetNamedNumber(L"code", 0.0));
                    stackCtx.weatherAlert = (wCode >= 65 && wCode <= 99);
                }

                std::map<std::string, std::vector<desktop_widget::SmartStackAutoCandidate>> stackCandidates;
                std::unordered_map<std::string, bool> stackAutoRotateEnabled;
                for (const auto* widget : peers) {
                    if (!widget || widget->stackId.empty()) continue;
                    const std::string sid = wideToUtf8(widget->stackId);
                    stackCandidates[sid].push_back(desktop_widget::SmartStackAutoCandidate{
                        wideToUtf8(widget->id), wideToUtf8(widget->kind), widget->stackOrder
                    });
                    if (!stackAutoRotateEnabled.contains(sid)) {
                        stackAutoRotateEnabled[sid] = true;
                    }
                    if (!widget->stackAutoRotate) {
                        stackAutoRotateEnabled[sid] = false;
                    }
                }
                std::unordered_map<std::string, std::string> effectiveOverrides = g_stackActiveOverride;
                for (const auto& [sid, members] : stackCandidates) {
                    const std::uint64_t lastManual = g_stackManualSwitchMs.contains(sid) ? g_stackManualSwitchMs[sid] : 0ULL;
                    const bool rotateOn = !stackAutoRotateEnabled.contains(sid) || stackAutoRotateEnabled[sid];
                    if (auto autoPick = desktop_widget::selectSmartStackAutoActive(
                            members, stackCtx, syncNowMs, lastManual, 120'000ULL, rotateOn)) {
                        effectiveOverrides[sid] = *autoPick;
                    }
                }
                const auto stackDecisions = desktop_widget::resolveSmartStackVisibility(stackMembers, effectiveOverrides);
                for (auto* widget : peers) {
                    const std::string utf8Id = wideToUtf8(widget->id);
                    bool visible = true;
                    int nextStackSize = 1;
                    int nextStackIdx = 0;
                    if (auto sit = stackDecisions.find(utf8Id); sit != stackDecisions.end()) {
                        visible = sit->second.visible;
                        nextStackSize = sit->second.stackSize;
                        nextStackIdx = sit->second.memberIndex;
                    }
                    if (widget->stackSize != nextStackSize || widget->stackIndex != nextStackIdx) {
                        widget->stackSize = nextStackSize;
                        widget->stackIndex = nextStackIdx;
                        widget->dirty = true;
                    }
                    if (widget->stackVisible != visible) {
                        widget->stackVisible = visible;
                        if (widget->hwnd) {
                            ShowWindow(widget->hwnd, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
                        }
                        if (visible) widget->dirty = true;
                    }
                }
                const std::uint64_t peekPulse = static_cast<std::uint64_t>(
                    std::max(0.0, parsedRoot.GetNamedNumber(L"widgetPeekPulse", 0.0)));
                if (g_quickPeek.applyExternalPulse(peekPulse, syncNowMs)) {
                    g_quickPeekBackdrop.sync(g_quickPeek.isActive(), &peers);
                }
                const uint64_t curRecoverySeq = g_sessionRecoverySeq.load(std::memory_order_acquire);
                const bool sessionRecoveredThisSync = (curRecoverySeq != seenSessionRecoverySeq);
                if (sessionRecoveredThisSync) {
                    seenSessionRecoverySeq = curRecoverySeq;
                    for (auto* widget : peers) {
                        widget->dpi = monitorDpiForPoint(widget->x, widget->y);
                        widget->needsPlacement = true;
                        widget->dirty = true;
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
                const desktop_glass::GlassParams layoutGlass = parseGlassParamsFromSnapshot(parsedRoot);
                g_desktopGlassParams = layoutGlass;
                for (auto* widget : peers) {
                    if (!widget->stackVisible) continue;
                    if (!widget->dragging && widget->needsPlacement) {
                        const RECT fallbackRawWork = availableSpace(widget->x, widget->y);
                        const std::string savedTargetDisplay = wideToUtf8(widget->targetDisplay);
                        const auto targetMatch = desktop_widget::resolveTargetMonitorMatch(
                            displayDescriptors, savedTargetDisplay, widget->x, widget->y);
                        // 混合 DPI 热插拔重连先同步目标屏 DPI 再执行坐标投影与网格避让，避免旧 DPI 落位 + 新 DPI 改窗尺寸错位。
                        const auto prep = desktop_widget::prepareTargetMonitorPlacement(
                            widget->x,
                            widget->y,
                            widget->dpi,
                            widget->w,
                            widget->h,
                            widget->scale,
                            savedTargetDisplay,
                            targetMatch,
                            desktop_widget::RectInt{
                                fallbackRawWork.left, fallbackRawWork.top,
                                fallbackRawWork.right, fallbackRawWork.bottom});
                        if (prep.dpiChanged) {
                            widget->dpi = mm_runtime::sanitizeDpi(prep.dpi);
                            widget->dirty = true;
                        }
                        widget->x = prep.x;
                        widget->y = prep.y;
                        RECT workRect{prep.workArea.left, prep.workArea.top, prep.workArea.right, prep.workArea.bottom};
                        workRect = applyDesktopMargins(workRect, layoutGlass);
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
                    } else if (sessionRecoveredThisSync && widget->hwnd) {
                        SetWindowPos(widget->hwnd, g_quickPeek.wantsTopmost() ? HWND_TOPMOST : HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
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
            const desktop_glass::GlassParams glassParams = parseGlassParamsFromSnapshot(parsedRoot);
            const bool systemDark = isSnapshotDarkTheme(parsedRoot);

            const uint64_t curWpSeq = g_wallpaperInvalidateSeq.load(std::memory_order_acquire);
            if (curWpSeq != seenWallpaperSeq) {
                seenWallpaperSeq = curWpSeq;
                backdropService.invalidateWallpaper();
            }

            bool anyGlassWidget = false;
            std::vector<desktop_glass::ScreenRect> visibleWidgetRects;
            std::vector<HWND> selfHwnds;
            visibleWidgetRects.reserve(windows.size());
            selfHwnds.reserve(windows.size());
            const bool wantExcludeCapture = (glassParams.backdropMode == desktop_glass::BackdropSampleMode::Live);
            for (auto& [id, ww] : windows) {
                if (!ww->hwnd) continue;
                selfHwnds.push_back(ww->hwnd);
                if (ww->captureExcluded != wantExcludeCapture) {
                    desktop_glass::Win32DesktopBackdropService::applyCaptureExclusion(ww->hwnd, wantExcludeCapture);
                    ww->captureExcluded = wantExcludeCapture;
                }
                if (!ww->stackVisible) continue;
                const auto b = ww->bounds();
                visibleWidgetRects.push_back(desktop_glass::ScreenRect{b.left, b.top, b.right, b.bottom});
                if (desktop_glass::materialNeedsBackdrop(desktop_glass::parseMaterialKind(ww->material, systemDark))) {
                    anyGlassWidget = true;
                }
            }

            const bool sessionSuspended = g_desktopSessionSuspended.load(std::memory_order_acquire);
            if (sessionSuspended) {
                if (g_quickPeek.onSessionSuspended(nowMs)) {
                    g_quickPeekBackdrop.sync(false, g_activePeersRef);
                }
                return desktop_widget::kInfiniteWaitMs;
            }

            const bool liveModeRequested = (glassParams.backdropMode == desktop_glass::BackdropSampleMode::Live);
            // 全屏/最大化窗口遮挡智能休眠：顶层速览态强制绕过遮挡休眠，确保呼出即清晰渲染
            bool occludedSleep = false;
            if (!g_quickPeek.bypassOcclusionSleep() && desktop_widget::shouldCheckOcclusion(
                    glassParams.pauseOnOccluded,
                    !visibleWidgetRects.empty(),
                    anyGlassWidget,
                    liveModeRequested,
                    sessionSuspended)) {
                const auto occluders = desktop_glass::Win32DesktopBackdropService::collectOccluderWindows(selfHwnds);
                occludedSleep = desktop_glass::areAllWidgetsOccluded(visibleWidgetRects, occluders);
            }

            if (!occludedSleep && anyGlassWidget && wic) {
                backdropService.refreshWallpaperIfNeeded(wic.Get(), false);
            }
            const std::uint32_t liveIntervalMs = std::max<std::uint32_t>(16u, 1000u / std::clamp<std::uint32_t>(glassParams.liveCaptureFps, 15u, 60u));
            const bool liveActive = !occludedSleep && anyGlassWidget && liveModeRequested;
            if (liveActive && (nowMs - lastLiveCaptureMs >= liveIntervalMs)) {
                lastLiveCaptureMs = nowMs;
                ++liveCaptureFrame;
            }

            for (auto& [id, ww] : windows) {
                if (!ww->hwnd || !ww->stackVisible) continue;
                bool stillFlipping = false;
                std::uint32_t flipRemainingMs = 0;

                if (!occludedSleep && wic && d2d && fonts.dw) {
                    desktop_glass::BgraImage sampledBackdrop;
                    const bool flipActive = !ww->previousClock.empty();
                    const std::uint64_t renderHash = computeWidgetRenderHash(
                        *ww, parsedRoot, wdRoot, clockNow, historyGeneration,
                        glassParams, systemDark, backdropService.generation(), liveCaptureFrame);
                    const bool needPaint = desktop_widget::shouldRepaintWidget(
                        forceRepaint || ww->dirty,
                        ww->hasPaintedOnce,
                        flipActive,
                        renderHash,
                        ww->lastRenderHash);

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
                        std::optional<std::vector<ActionTarget>> actions;
                        rd.actionTargets = &actions;
                        std::vector<desktop_widget::SliderHitSpec> sliders;
                        rd.sliderTargets = &sliders;
                        std::vector<AiTarget> aiTargets;
                        rd.aiTargets = &aiTargets;
                        std::vector<DeclTarget> declTargets;
                        rd.declTargets = &declTargets;
                        rd.kind = ww->kind;
                        rd.size = ww->size;
                        rd.material = ww->material;
                        rd.opacity = ww->opacity;
                        rd.systemDark = systemDark;
                        rd.glassParams = glassParams;
                        rd.snapshot = parsedRoot;
                        rd.config = ww->config;
                        if (wdRoot) rd.widgetData = namedObj(wdRoot, id.c_str());
                        rd.now = localSt;
                        rd.stackSize = ww->stackSize;
                        rd.stackIndex = ww->stackIndex;
                        rd.hovered = ww->hovered;
                        rd.cursorNormX = ww->cursorNormX;
                        rd.cursorNormY = ww->cursorNormY;
                        const float effScale = ww->effectiveScale();
                        const auto pxSz = ww->pixels();
                        const auto matKind = desktop_glass::parseMaterialKind(ww->material, systemDark);
                        if (desktop_glass::materialNeedsBackdrop(matKind)) {
                            const RECT sr{ww->x, ww->y, ww->x + pxSz.cx, ww->y + pxSz.cy};
                            if (backdropService.sampleBackdropForRect(
                                    wic.Get(), sr,
                                    static_cast<std::uint32_t>(std::max<LONG>(1, pxSz.cx)),
                                    static_cast<std::uint32_t>(std::max<LONG>(1, pxSz.cy)),
                                    glassParams.backdropMode, sampledBackdrop, rd.monetPalette)) {
                                rd.backdrop = &sampledBackdrop;
                            }
                        }
                        if (renderCardToBitmap(wic.Get(), d2d.Get(), fonts, ww->w, ww->h, rd, sharedPixels, nullptr, effScale, &ww->renderSurface)) {
                            ww->todoTargets = std::move(targets);
                            ww->actionTargets = std::move(actions);
                            ww->sliderTargets = std::move(sliders);
                            ww->aiTargets = std::move(aiTargets);
                            ww->declTargets = std::move(declTargets);
                            ww->pluginButtons = ww->kind == L"plugin" ? desktopPluginButtons(desktopPlugin(parsedRoot,safeField(rd.config,L"pluginId"))) : std::vector<ExtensionButton>{};
                            presentLayered(ww->hwnd, ww->x, ww->y, static_cast<UINT>(pxSz.cx), static_cast<UINT>(pxSz.cy), sharedPixels, &ww->gdiSurface);
                            ww->dirty = false;
                            ww->hasPaintedOnce = true;
                            ww->lastRenderHash = renderHash;
                        }
                    }
                }

                desktop_widget::WidgetScheduleEntry entry{};
                entry.granularity = desktop_widget::classifyWidgetSweepGranularity(
                    ww->kind, ww->size, safeField(ww->config, L"faceStyle"));
                entry.isUptime = (ww->kind == L"uptime" || ww->kind == L"photoFrame" || ww->kind == L"polaroidMemories");
                entry.clockFlipAnimating = stillFlipping;
                entry.clockFlipRemainingMs = flipRemainingMs;
                scheduleEntries.push_back(entry);
            }

            SYSTEMTIME afterSt{};
            GetLocalTime(&afterSt);
            const std::uint64_t afterTickMs = GetTickCount64();
            desktop_widget::LocalClockTime afterNow{
                afterSt.wYear, afterSt.wMonth, afterSt.wDay,
                afterSt.wHour, afterSt.wMinute, afterSt.wSecond, afterSt.wMilliseconds,
                afterTickMs
            };
            const std::uint64_t liveElapsed = afterTickMs >= lastLiveCaptureMs ? (afterTickMs - lastLiveCaptureMs) : 0ULL;
            const std::uint32_t liveRem = liveElapsed >= liveIntervalMs ? 1u : static_cast<std::uint32_t>(liveIntervalMs - liveElapsed);
            desktop_widget::DesktopEffectiveWaitInput waitIn{};
            waitIn.sessionSuspended = sessionSuspended;
            waitIn.occludedSleep = occludedSleep;
            waitIn.anyGlassWidget = anyGlassWidget;
            waitIn.liveModeRequested = liveModeRequested;
            waitIn.liveIntervalMs = liveIntervalMs;
            waitIn.liveRemainingMs = liveRem;
            const std::uint32_t schedWait = desktop_widget::computeEffectiveDesktopWaitTimeoutMs(
                scheduleEntries, afterNow, waitIn);
            if (auto persistWait = persistQueue.nextWaitMs(afterTickMs)) {
                return std::min(schedWait, *persistWait);
            }
            return schedWait;
        };

        while (!g_stop.load(std::memory_order_acquire)) {
            const std::uint32_t waitTimeoutMs = syncWidgets(false);
            MsgWaitForMultipleObjectsEx(1, &localWake, waitTimeoutMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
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
        g_quickPeekBackdrop.destroy();
        g_activePeersRef = nullptr;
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
    // 确保无论正常返回还是异常退出，都在 CoScopeGuard::~CoScopeGuard() 反初始化 COM 前释放 Skia DirectWrite 字体缓存。
    struct VerifyFontCacheCleanupGuard {
        ~VerifyFontCacheCleanupGuard() noexcept {
#ifdef DOTISLE_HAS_SKIA
            skia_ui::shutdownFontCache();
#endif
        }
    } verifyFontCacheGuard;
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
        // 追加验收核心重绘老组件与 8 款光学美学新组件在 3 种光学材质下的实机效果
        static constexpr std::pair<const wchar_t*, const wchar_t*> kGlassShowcase[]{
            {L"clock", L"small"}, {L"clock", L"medium"},
            {L"calendar", L"small"}, {L"calendar", L"medium"},
            {L"todos", L"medium"}, {L"focus", L"medium"}, {L"focus", L"small"},
            {L"weather", L"medium"}, {L"music", L"medium"},
            {L"system", L"medium"}, {L"systemPro", L"medium"}, {L"note", L"medium"},
            {L"glassClock", L"medium"}, {L"squareClock", L"small"}, {L"lunarCalendar", L"large"},
            {L"moonPhase", L"small"}, {L"vinylRecord", L"medium"}, {L"weatherForecast", L"large"},
            {L"netQuality", L"medium"}, {L"quickToggle", L"1x1"}, {L"quickToggle", L"2x1"},
        };
        for (const auto& [kind, size] : kGlassShowcase) {
            for (const wchar_t* mat : {L"liquidGlass", L"monetFrost", L"colorCard"}) {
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
        // 生成两张真实感壁纸桌面全景拼贴验收板（注入完整样板数据，直观检验装满真实内容后的苹果级观感）
        {
            const std::wstring sampleSnapJson =
                LR"({"weather":{"city":"杭州","temperature":15,"code":3,"high":16,"low":11,"sunrise":"06:48","sunset":"17:32","day":1,)"
                LR"("forecast":[)"
                LR"({"date":"2099-12-30","low":11,"high":16,"code":3,"hours":[{"hour":12,"temperature":15,"code":3},{"hour":13,"temperature":16,"code":3},{"hour":14,"temperature":15,"code":3},{"hour":15,"temperature":16,"code":2},{"hour":16,"temperature":15,"code":3},{"hour":17,"temperature":14,"code":3}]},)"
                LR"({"date":"2099-12-31","low":12,"high":16,"code":61},)"
                LR"({"date":"2099-12-32","low":14,"high":17,"code":61},)"
                LR"({"date":"2099-12-33","low":10,"high":15,"code":3},)"
                LR"({"date":"2099-12-34","low":9,"high":16,"code":0})"
                LR"(]},)"
                LR"("screenTime":{"todayMs":8100000},)"
                LR"("media":{"title":"慢慢展开","artist":"清晨电台","playing":true,"position":94,"duration":236},)"
                LR"("todos":[{"id":"t1","title":"整理产品视觉走查清单","time":"15:00","completed":false,"daily":true},)"
                LR"({"id":"t2","title":"傍晚公园慢跑 30 分钟","time":"18:30","completed":false,"daily":true},)"
                LR"({"id":"t3","title":"阅读设计美学第 4 章","time":"21:00","completed":false,"daily":true}],)"
                LR"("timers":[{"id":"f1","mode":"pomodoro","clock":"18:42","progress":0.28,"subtitle":"第 2 轮 · 25 分钟目标","running":true,"finished":false,"round":2}],)"
                LR"("systemMetrics":{"cpuPercent":23,"memoryPercent":41,"gpuPercent":18,"diskPercent":54,"memoryUsedGiB":13.1,"batteryPercent":86,"externalPower":true,"cpuTemperature":48,"rxKiB":6420,"txKiB":860},)"
                LR"("deviceBatteries":[{"name":"AirPods","connected":true,"batteryPercent":92},{"name":"无线鼠标","connected":true,"batteryPercent":84},{"name":"无线键盘","connected":true,"batteryPercent":96},{"name":"本机","connected":true,"batteryPercent":86}],)"
                LR"("hydrationToday":{"drankMl":1250},"reminderPlugins":{"hydration":{"dailyGoalMl":2000}},)"
                LR"("aiQuota":{"status":"实时同步","readings":[{"provider":"gemini","name":"Gemini Pro","metrics":[{"label":"日额度","value":"84%","percent":84}]}]}})";
            Object sampleSnap{nullptr};
            try { sampleSnap = Object::Parse(sampleSnapJson); } catch (...) {}
            Object noteCfg{nullptr}, annivCfg{nullptr}, schedCfg{nullptr}, countCfg{nullptr};
            try {
                noteCfg = Object::Parse(LR"({"title":"灵感备忘","text":"把今天过得从容一点\n读完两章书，傍晚出去散步\n给周末的旅行整理清单"})");
                annivCfg = Object::Parse(LR"({"title":"下一次海边旅行","date":"2027-01-23"})");
                countCfg = Object::Parse(LR"({"title":"新品发布节点","date":"2027-01-09"})");
                schedCfg = Object::Parse(LR"({"title":"产品设计评审","deadline":"2027-01-05 14:30"})");
            } catch (...) {}

            struct Placement { const wchar_t* kind; const wchar_t* size; const wchar_t* mat; int x; int y; Object cfg; };
            auto renderBoard = [&](const wchar_t* fileName, const std::vector<Placement>& items) {
                const UINT boardW = 1120u, boardH = 680u;
                desktop_glass::BgraImage bg = desktop_glass::makeSyntheticPreviewBackdrop(boardW, boardH, false);
                desktop_glass::MonetPalette boardMonet = desktop_glass::extractMonetPalette(bg);
                const TextKit boardFonts;
                std::vector<uint8_t> cardPx;
                for (const auto& item : items) {
                    auto [cw, ch] = widgetDimensions(item.size);
                    desktop_glass::BgraImage slice;
                    slice.width = cw;
                    slice.height = ch;
                    slice.pixels.resize(static_cast<size_t>(cw) * ch * 4u, 255u);
                    for (UINT sy = 0; sy < ch; ++sy) {
                        const UINT by = std::min(boardH - 1u, static_cast<UINT>(std::max(0, item.y)) + sy);
                        for (UINT sx = 0; sx < cw; ++sx) {
                            const UINT bx = std::min(boardW - 1u, static_cast<UINT>(std::max(0, item.x)) + sx);
                            const size_t srcIdx = (static_cast<size_t>(by) * boardW + bx) * 4u;
                            const size_t dstIdx = (static_cast<size_t>(sy) * cw + sx) * 4u;
                            std::memcpy(&slice.pixels[dstIdx], &bg.pixels[srcIdx], 4u);
                        }
                    }
                    WidgetRenderData rd;
                    rd.kind = item.kind;
                    rd.size = item.size;
                    rd.material = item.mat;
                    rd.backdrop = &slice;
                    rd.monetPalette = boardMonet;
                    rd.snapshot = sampleSnap;
                    rd.config = item.cfg;
                    GetLocalTime(&rd.now);
                    if (renderCardToBitmap(verifyCtx.wic.Get(), verifyCtx.d2d.Get(), boardFonts, cw, ch, rd, cardPx, nullptr, 1.0f)) {
                        for (UINT sy = 0; sy < ch; ++sy) {
                            const UINT by = static_cast<UINT>(item.y) + sy;
                            if (by >= boardH) continue;
                            for (UINT sx = 0; sx < cw; ++sx) {
                                const UINT bx = static_cast<UINT>(item.x) + sx;
                                if (bx >= boardW) continue;
                                const size_t sIdx = (static_cast<size_t>(sy) * cw + sx) * 4u;
                                const size_t dIdx = (static_cast<size_t>(by) * boardW + bx) * 4u;
                                const float a = static_cast<float>(cardPx[sIdx + 3]) / 255.0f;
                                const float invA = 1.0f - a;
                                for (int chIdx = 0; chIdx < 3; ++chIdx) {
                                    const float outV = static_cast<float>(cardPx[sIdx + chIdx]) + static_cast<float>(bg.pixels[dIdx + chIdx]) * invA;
                                    bg.pixels[dIdx + chIdx] = static_cast<uint8_t>(std::clamp(std::lround(outV), 0L, 255L));
                                }
                                bg.pixels[dIdx + 3] = 255u;
                            }
                        }
                    }
                }
                ComPtr<IWICBitmap> boardBmp;
                if (SUCCEEDED(verifyCtx.wic->CreateBitmapFromMemory(
                        boardW, boardH, GUID_WICPixelFormat32bppPBGRA, boardW * 4u,
                        static_cast<UINT>(bg.pixels.size()), bg.pixels.data(), &boardBmp)) && boardBmp) {
                    std::vector<uint8_t> boardPng;
                    if (encodeWicToPng(verifyCtx.wic.Get(), boardBmp.Get(), boardW, boardH, boardPng) && !boardPng.empty()) {
                        auto outPath = std::filesystem::path(dir) / fileName;
                        FILE* fp = nullptr;
                        if (_wfopen_s(&fp, outPath.c_str(), L"wb") == 0 && fp) {
                            fwrite(boardPng.data(), 1, boardPng.size(), fp);
                            fclose(fp);
                        }
                    }
                }
            };

            // 额外生成「丝绸折纸光学材质对比实验图 material_optical_lab.png」（直观检验流光玻璃边缘折弯与莫奈随壁纸变色！）
            {
                auto makeSilkWall = [](UINT ww, UINT hh, int theme) -> desktop_glass::BgraImage {
                    desktop_glass::BgraImage img;
                    img.width = ww;
                    img.height = hh;
                    img.pixels.resize(static_cast<size_t>(ww) * hh * 4u, 255u);
                    const float invW = 1.0f / static_cast<float>(std::max(1u, ww - 1u));
                    const float invH = 1.0f / static_cast<float>(std::max(1u, hh - 1u));
                    for (UINT y = 0; y < hh; ++y) {
                        const float v = static_cast<float>(y) * invH;
                        const size_t row = static_cast<size_t>(y) * ww * 4u;
                        for (UINT x = 0; x < ww; ++x) {
                            const float u = static_cast<float>(x) * invW;
                            // 丝绸斜向立体折纸折痕（便于清晰观测流光玻璃边缘斯涅尔折射弯曲！）
                            const float fold1 = std::tanh((u * 0.85f + v * 0.65f - 0.72f) * 14.0f) * 0.5f + 0.5f;
                            const float fold2 = std::tanh((u * 0.55f - v * 0.90f + 0.24f) * 12.0f) * 0.5f + 0.5f;
                            const float band = 0.5f * fold1 + 0.5f * fold2;
                            const float ridge = std::exp(-std::pow((u * 0.85f + v * 0.65f - 0.72f) * 18.0f, 2.0f)) * 0.14f;
                            float r = 0.f, g = 0.f, b = 0.f;
                            if (theme == 0) { // 暖桃橘丝绸折纸
                                r = 0.94f + 0.05f * band - ridge * 0.6f;
                                g = 0.74f + 0.12f * band - ridge * 0.8f;
                                b = 0.66f + 0.14f * band - ridge * 0.7f;
                            } else if (theme == 1) { // 薄荷青绿丝绸折纸
                                r = 0.64f + 0.16f * band - ridge * 0.7f;
                                g = 0.93f + 0.05f * band - ridge * 0.5f;
                                b = 0.84f + 0.10f * band - ridge * 0.6f;
                            } else if (theme == 2) { // 丁香柔紫丝绸折纸
                                r = 0.79f + 0.11f * band - ridge * 0.7f;
                                g = 0.71f + 0.15f * band - ridge * 0.8f;
                                b = 0.96f + 0.03f * band - ridge * 0.4f;
                            } else { // 深空午夜蓝丝绸折纸
                                r = 0.07f + 0.09f * band + ridge * 0.9f;
                                g = 0.12f + 0.13f * band + ridge * 1.1f;
                                b = 0.22f + 0.18f * band + ridge * 1.3f;
                            }
                            const size_t idx = row + static_cast<size_t>(x) * 4u;
                            img.pixels[idx + 0] = static_cast<uint8_t>(std::clamp(std::lround(b * 255.f), 0L, 255L));
                            img.pixels[idx + 1] = static_cast<uint8_t>(std::clamp(std::lround(g * 255.f), 0L, 255L));
                            img.pixels[idx + 2] = static_cast<uint8_t>(std::clamp(std::lround(r * 255.f), 0L, 255L));
                            img.pixels[idx + 3] = 255u;
                        }
                    }
                    return img;
                };

                const UINT labW = 1120u, labH = 720u;
                const UINT qw = labW / 2u, qh = labH / 2u;
                desktop_glass::BgraImage canvas;
                canvas.width = labW;
                canvas.height = labH;
                canvas.pixels.resize(static_cast<size_t>(labW) * labH * 4u, 255u);
                const TextKit labFonts;
                std::vector<uint8_t> cardPx;

                struct LabQuad { int theme; int ox; int oy; const wchar_t* mat1; const wchar_t* kind1; const wchar_t* mat2; const wchar_t* kind2; };
                const LabQuad quads[4]{
                    {0, 0, 0, L"liquidGlass", L"music", L"monetFrost", L"clock"},
                    {1, static_cast<int>(qw), 0, L"monetFrost", L"system", L"liquidGlass", L"calendar"},
                    {2, 0, static_cast<int>(qh), L"monetFrost", L"music", L"liquidGlass", L"clock"},
                    {3, static_cast<int>(qw), static_cast<int>(qh), L"liquidGlass", L"music", L"monetFrost", L"system"},
                };
                for (const auto& q : quads) {
                    auto wall = makeSilkWall(qw, qh, q.theme);
                    auto monet = desktop_glass::extractMonetPalette(wall);
                    for (UINT y = 0; y < qh; ++y) {
                        std::memcpy(&canvas.pixels[(static_cast<size_t>(q.oy + y) * labW + q.ox) * 4u],
                                    &wall.pixels[static_cast<size_t>(y) * qw * 4u], qw * 4u);
                    }
                    auto blitCard = [&](const wchar_t* kind, const wchar_t* size, const wchar_t* mat, int lx, int ly) {
                        auto [cw, ch] = widgetDimensions(size);
                        desktop_glass::BgraImage slice;
                        slice.width = cw;
                        slice.height = ch;
                        slice.pixels.resize(static_cast<size_t>(cw) * ch * 4u, 255u);
                        for (UINT sy = 0; sy < ch; ++sy) {
                            const UINT by = std::min(qh - 1u, static_cast<UINT>(std::max(0, ly)) + sy);
                            for (UINT sx = 0; sx < cw; ++sx) {
                                const UINT bx = std::min(qw - 1u, static_cast<UINT>(std::max(0, lx)) + sx);
                                std::memcpy(&slice.pixels[(static_cast<size_t>(sy) * cw + sx) * 4u],
                                            &wall.pixels[(static_cast<size_t>(by) * qw + bx) * 4u], 4u);
                            }
                        }
                        WidgetRenderData rd;
                        rd.kind = kind;
                        rd.size = size;
                        rd.material = mat;
                        rd.backdrop = &slice;
                        rd.monetPalette = monet;
                        rd.snapshot = sampleSnap;
                        GetLocalTime(&rd.now);
                        if (renderCardToBitmap(verifyCtx.wic.Get(), verifyCtx.d2d.Get(), labFonts, cw, ch, rd, cardPx, nullptr, 1.0f)) {
                            for (UINT sy = 0; sy < ch; ++sy) {
                                const UINT cy = static_cast<UINT>(q.oy + ly) + sy;
                                if (cy >= labH) continue;
                                for (UINT sx = 0; sx < cw; ++sx) {
                                    const UINT cx = static_cast<UINT>(q.ox + lx) + sx;
                                    if (cx >= labW) continue;
                                    const size_t sIdx = (static_cast<size_t>(sy) * cw + sx) * 4u;
                                    const size_t dIdx = (static_cast<size_t>(cy) * labW + cx) * 4u;
                                    const float a = static_cast<float>(cardPx[sIdx + 3]) / 255.0f;
                                    const float invA = 1.0f - a;
                                    for (int chIdx = 0; chIdx < 3; ++chIdx) {
                                        const float outV = static_cast<float>(cardPx[sIdx + chIdx]) + static_cast<float>(canvas.pixels[dIdx + chIdx]) * invA;
                                        canvas.pixels[dIdx + chIdx] = static_cast<uint8_t>(std::clamp(std::lround(outV), 0L, 255L));
                                    }
                                    canvas.pixels[dIdx + 3] = 255u;
                                }
                            }
                        }
                    };
                    blitCard(q.kind1, L"medium", q.mat1, 24, 96);
                    blitCard(q.kind2, L"small", q.mat2, 378, 96);
                }
                ComPtr<IWICBitmap> labBmp;
                if (SUCCEEDED(verifyCtx.wic->CreateBitmapFromMemory(
                        labW, labH, GUID_WICPixelFormat32bppPBGRA, labW * 4u,
                        static_cast<UINT>(canvas.pixels.size()), canvas.pixels.data(), &labBmp)) && labBmp) {
                    std::vector<uint8_t> labPng;
                    if (encodeWicToPng(verifyCtx.wic.Get(), labBmp.Get(), labW, labH, labPng) && !labPng.empty()) {
                        auto outPath = std::filesystem::path(dir) / L"material_optical_lab.png";
                        FILE* fp = nullptr;
                        if (_wfopen_s(&fp, outPath.c_str(), L"wb") == 0 && fp) {
                            fwrite(labPng.data(), 1, labPng.size(), fp);
                            fclose(fp);
                        }
                    }
                }
            }

            // 生成 macOS 主题液态玻璃展示板（macos_liquid_glass_showcase.png）
            {
                const UINT boardW = 1280u, boardH = 740u;
                desktop_glass::BgraImage bg = desktop_glass::makeMacOSPreviewBackdrop(boardW, boardH);
                desktop_glass::MonetPalette boardMonet = desktop_glass::extractMonetPalette(bg);
                const TextKit macFonts;
                std::vector<uint8_t> cardPx;
                struct MacItem { const wchar_t* kind; const wchar_t* size; int x; int y; desktop_glass::WidgetTheme theme; };
                const std::vector<MacItem> macItems = {
                    // 第一行：完整复刻 macOS 实机顶行（小月历、小天气、实时网速、提醒事项、中天气）
                    {L"calendar", L"small", 28, 28, desktop_glass::WidgetTheme::MacOS},
                    {L"weather", L"small", 210, 28, desktop_glass::WidgetTheme::MacOS},
                    {L"netSpeed", L"small", 392, 28, desktop_glass::WidgetTheme::MacOS},
                    {L"todos", L"small", 574, 28, desktop_glass::WidgetTheme::MacOS},
                    {L"weather", L"medium", 756, 28, desktop_glass::WidgetTheme::MacOS},
                    // 第二行：中日程+月历、大时间轴日历、实机模拟表盘时钟、无线设备电量
                    {L"calendar", L"medium", 28, 212, desktop_glass::WidgetTheme::MacOS},
                    {L"calendar", L"large", 392, 212, desktop_glass::WidgetTheme::MacOS},
                    {L"clock", L"small", 756, 212, desktop_glass::WidgetTheme::MacOS},
                    {L"wireless", L"small", 938, 212, desktop_glass::WidgetTheme::MacOS},
                    // 下排：天气详情+多日预报中卡、模拟表盘 Clock II、音乐液态玻璃卡
                    {L"weatherForecast", L"medium", 28, 396, desktop_glass::WidgetTheme::MacOS},
                    {L"analogClock", L"small", 756, 396, desktop_glass::WidgetTheme::MacOS},
                    {L"daylight", L"small", 938, 396, desktop_glass::WidgetTheme::MacOS},
                    {L"music", L"medium", 756, 566, desktop_glass::WidgetTheme::MacOS},
                };
                for (const auto& item : macItems) {
                    auto [cw, ch] = widgetDimensions(item.size);
                    desktop_glass::BgraImage slice;
                    slice.width = cw;
                    slice.height = ch;
                    slice.pixels.resize(static_cast<size_t>(cw) * ch * 4u, 255u);
                    for (UINT sy = 0; sy < ch; ++sy) {
                        const UINT by = std::min(boardH - 1u, static_cast<UINT>(std::max(0, item.y)) + sy);
                        for (UINT sx = 0; sx < cw; ++sx) {
                            const UINT bx = std::min(boardW - 1u, static_cast<UINT>(std::max(0, item.x)) + sx);
                            std::memcpy(&slice.pixels[(static_cast<size_t>(sy) * cw + sx) * 4u],
                                        &bg.pixels[(static_cast<size_t>(by) * boardW + bx) * 4u], 4u);
                        }
                    }
                    WidgetRenderData rd;
                    rd.kind = item.kind;
                    rd.size = item.size;
                    rd.material = L"liquidGlass";
                    rd.glassParams.widgetTheme = item.theme;
                    rd.backdrop = &slice;
                    rd.monetPalette = boardMonet;
                    rd.snapshot = sampleSnap;
                    GetLocalTime(&rd.now);
                    if (renderCardToBitmap(verifyCtx.wic.Get(), verifyCtx.d2d.Get(), macFonts, cw, ch, rd, cardPx, nullptr, 1.0f)) {
                        for (UINT sy = 0; sy < ch; ++sy) {
                            const UINT by = static_cast<UINT>(item.y) + sy;
                            if (by >= boardH) continue;
                            for (UINT sx = 0; sx < cw; ++sx) {
                                const UINT bx = static_cast<UINT>(item.x) + sx;
                                if (bx >= boardW) continue;
                                const size_t sIdx = (static_cast<size_t>(sy) * cw + sx) * 4u;
                                const size_t dIdx = (static_cast<size_t>(by) * boardW + bx) * 4u;
                                const float a = static_cast<float>(cardPx[sIdx + 3]) / 255.0f;
                                const float invA = 1.0f - a;
                                for (int chIdx = 0; chIdx < 3; ++chIdx) {
                                    const float outV = static_cast<float>(cardPx[sIdx + chIdx]) + static_cast<float>(bg.pixels[dIdx + chIdx]) * invA;
                                    bg.pixels[dIdx + chIdx] = static_cast<uint8_t>(std::clamp(std::lround(outV), 0L, 255L));
                                }
                                bg.pixels[dIdx + 3] = 255u;
                            }
                        }
                    }
                }
                ComPtr<IWICBitmap> macBmp;
                if (SUCCEEDED(verifyCtx.wic->CreateBitmapFromMemory(
                        boardW, boardH, GUID_WICPixelFormat32bppPBGRA, boardW * 4u,
                        static_cast<UINT>(bg.pixels.size()), bg.pixels.data(), &macBmp)) && macBmp) {
                    std::vector<uint8_t> macPng;
                    if (encodeWicToPng(verifyCtx.wic.Get(), macBmp.Get(), boardW, boardH, macPng) && !macPng.empty()) {
                        auto outPath = std::filesystem::path(dir) / L"macos_liquid_glass_showcase.png";
                        FILE* fp = nullptr;
                        if (_wfopen_s(&fp, outPath.c_str(), L"wb") == 0 && fp) {
                            fwrite(macPng.data(), 1, macPng.size(), fp);
                            fclose(fp);
                        }
                    }
                }

                // 第二张 macOS 主题内容全家福展示板（完整验证全部 macOS 时钟系列 + 天气 Daily/Forecast + Reminders/Notes/ScreenTime）
                desktop_glass::BgraImage bg2 = desktop_glass::makeMacOSPreviewBackdrop(boardW, boardH);
                desktop_glass::MonetPalette monet2 = desktop_glass::extractMonetPalette(bg2);
                struct MacItem2 { const wchar_t* kind; const wchar_t* size; int x; int y; Object cfg; };
                Object rimClockCfg{nullptr};
                try { rimClockCfg = Object::Parse(LR"({"faceStyle":"rim"})"); } catch (...) {}
                const std::vector<MacItem2> macItems2 = {
                    // 第一行：macOS 全套 6 款实机时钟（Clock Digital / Clock I / Clock II / Clock III / City Digital / World Clock 2x2）
                    {L"glassClock", L"small", 28, 28, rimClockCfg},
                    {L"clock", L"small", 210, 28, Object{nullptr}},
                    {L"analogClock", L"small", 392, 28, Object{nullptr}},
                    {L"squareClock", L"small", 574, 28, Object{nullptr}},
                    {L"flipClock", L"small", 756, 28, Object{nullptr}},
                    {L"worldClock", L"small", 938, 28, Object{nullptr}},
                    // 第二行：World Clock 横排 4 城 + Weather Daily Forecast 小卡 + Weather Large 完整预测 + Daylight 日落弧
                    {L"clock", L"medium", 28, 212, Object{nullptr}},
                    {L"weatherForecast", L"small", 392, 212, Object{nullptr}},
                    {L"daylight", L"small", 574, 212, Object{nullptr}},
                    {L"weather", L"large", 756, 212, Object{nullptr}},
                    // 第三行：Reminders 中卡 + Notes 顶栏玻璃条 + ScreenTime 24h 柱状图 + Stocks 中卡网速
                    {L"todos", L"medium", 28, 396, Object{nullptr}},
                    {L"note", L"medium", 392, 396, noteCfg},
                    {L"screenTime", L"medium", 28, 574, Object{nullptr}},
                    {L"netSpeed", L"medium", 392, 574, Object{nullptr}},
                };
                for (const auto& item : macItems2) {
                    auto [cw, ch] = widgetDimensions(item.size);
                    if (item.x + static_cast<int>(cw) > static_cast<int>(boardW) ||
                        item.y + static_cast<int>(ch) > static_cast<int>(boardH)) {
                        continue;
                    }
                    desktop_glass::BgraImage slice;
                    slice.width = cw;
                    slice.height = ch;
                    slice.pixels.resize(static_cast<size_t>(cw) * ch * 4u, 255u);
                    for (UINT sy = 0; sy < ch; ++sy) {
                        const UINT by = std::min(boardH - 1u, static_cast<UINT>(std::max(0, item.y)) + sy);
                        for (UINT sx = 0; sx < cw; ++sx) {
                            const UINT bx = std::min(boardW - 1u, static_cast<UINT>(std::max(0, item.x)) + sx);
                            std::memcpy(&slice.pixels[(static_cast<size_t>(sy) * cw + sx) * 4u],
                                        &bg2.pixels[(static_cast<size_t>(by) * boardW + bx) * 4u], 4u);
                        }
                    }
                    WidgetRenderData rd;
                    rd.kind = item.kind;
                    rd.size = item.size;
                    rd.material = L"liquidGlass";
                    rd.glassParams.widgetTheme = desktop_glass::WidgetTheme::MacOS;
                    rd.backdrop = &slice;
                    rd.monetPalette = monet2;
                    rd.snapshot = sampleSnap;
                    rd.config = item.cfg;
                    GetLocalTime(&rd.now);
                    if (renderCardToBitmap(verifyCtx.wic.Get(), verifyCtx.d2d.Get(), macFonts, cw, ch, rd, cardPx, nullptr, 1.0f)) {
                        for (UINT sy = 0; sy < ch; ++sy) {
                            const UINT by = static_cast<UINT>(item.y) + sy;
                            if (by >= boardH) continue;
                            for (UINT sx = 0; sx < cw; ++sx) {
                                const UINT bx = static_cast<UINT>(item.x) + sx;
                                if (bx >= boardW) continue;
                                const size_t sIdx = (static_cast<size_t>(sy) * cw + sx) * 4u;
                                const size_t dIdx = (static_cast<size_t>(by) * boardW + bx) * 4u;
                                const float a = static_cast<float>(cardPx[sIdx + 3]) / 255.0f;
                                const float invA = 1.0f - a;
                                for (int chIdx = 0; chIdx < 3; ++chIdx) {
                                    const float outV = static_cast<float>(cardPx[sIdx + chIdx]) + static_cast<float>(bg2.pixels[dIdx + chIdx]) * invA;
                                    bg2.pixels[dIdx + chIdx] = static_cast<uint8_t>(std::clamp(std::lround(outV), 0L, 255L));
                                }
                                bg2.pixels[dIdx + 3] = 255u;
                            }
                        }
                    }
                }
                ComPtr<IWICBitmap> macBmp2;
                if (SUCCEEDED(verifyCtx.wic->CreateBitmapFromMemory(
                        boardW, boardH, GUID_WICPixelFormat32bppPBGRA, boardW * 4u,
                        static_cast<UINT>(bg2.pixels.size()), bg2.pixels.data(), &macBmp2)) && macBmp2) {
                    std::vector<uint8_t> macPng2;
                    if (encodeWicToPng(verifyCtx.wic.Get(), macBmp2.Get(), boardW, boardH, macPng2) && !macPng2.empty()) {
                        auto outPath2 = std::filesystem::path(dir) / L"macos_widgets_gallery_board.png";
                        FILE* fp = nullptr;
                        if (_wfopen_s(&fp, outPath2.c_str(), L"wb") == 0 && fp) {
                            fwrite(macPng2.data(), 1, macPng2.size(), fp);
                            fclose(fp);
                        }
                    }
                }

                // 第三张 macOS 主题扩展组件全覆盖验收板（验证补齐的全部 25 款扩展小组件）
                const UINT extW = 1480u, extH = 920u;
                desktop_glass::BgraImage bg3 = desktop_glass::makeMacOSPreviewBackdrop(extW, extH);
                desktop_glass::MonetPalette monet3 = desktop_glass::extractMonetPalette(bg3);
                const std::vector<MacItem2> macItems3 = {
                    // 第 1 行：效率与日程
                    {L"yearProgress", L"medium", 24, 24, Object{nullptr}},
                    {L"uptime", L"small", 384, 24, Object{nullptr}},
                    {L"anniversary", L"small", 564, 24, annivCfg},
                    {L"countdown", L"small", 744, 24, countCfg},
                    {L"schedule", L"medium", 924, 24, schedCfg},
                    {L"clipboard", L"small", 1284, 24, Object{nullptr}},
                    // 第 2 行：健康、习惯与媒体
                    {L"activityRings", L"medium", 24, 206, Object{nullptr}},
                    {L"habitTracker", L"medium", 384, 206, Object{nullptr}},
                    {L"waterGoal", L"medium", 744, 206, Object{nullptr}},
                    {L"whiteNoise", L"medium", 1104, 206, Object{nullptr}},
                    // 第 3 行：桌搭与硬件监控
                    {L"vinylRecord", L"medium", 24, 388, Object{nullptr}},
                    {L"moonPhase", L"medium", 384, 388, Object{nullptr}},
                    {L"systemPro", L"medium", 744, 388, Object{nullptr}},
                    {L"storage", L"medium", 1104, 388, Object{nullptr}},
                    // 第 4 行：硬件细节与系统控制
                    {L"cpuTemp", L"small", 24, 570, Object{nullptr}},
                    {L"diskSpeed", L"small", 204, 570, Object{nullptr}},
                    {L"netQuality", L"small", 384, 570, Object{nullptr}},
                    {L"volumeSlider", L"small", 564, 570, Object{nullptr}},
                    {L"appFolder", L"small", 744, 570, Object{nullptr}},
                    {L"launcher", L"small", 924, 570, Object{nullptr}},
                    {L"dropzone", L"medium", 1104, 570, Object{nullptr}},
                    // 第 5 行：AI Agent 看板、回忆相册、相框与自定义声明式组件
                    {L"aiAgentBoard", L"medium", 24, 750, Object{nullptr}},
                    {L"polaroidMemories", L"medium", 384, 750, Object{nullptr}},
                    {L"photoFrame", L"small", 744, 750, Object{nullptr}},
                    {L"declarative", L"small", 924, 750, Object{nullptr}},
                    {L"quote", L"medium", 1104, 750, Object{nullptr}},
                };
                for (const auto& item : macItems3) {
                    auto [cw, ch] = widgetDimensions(item.size);
                    if (item.x + static_cast<int>(cw) > static_cast<int>(extW) ||
                        item.y + static_cast<int>(ch) > static_cast<int>(extH)) {
                        continue;
                    }
                    desktop_glass::BgraImage slice;
                    slice.width = cw;
                    slice.height = ch;
                    slice.pixels.resize(static_cast<size_t>(cw) * ch * 4u, 255u);
                    for (UINT sy = 0; sy < ch; ++sy) {
                        const UINT by = std::min(extH - 1u, static_cast<UINT>(std::max(0, item.y)) + sy);
                        for (UINT sx = 0; sx < cw; ++sx) {
                            const UINT bx = std::min(extW - 1u, static_cast<UINT>(std::max(0, item.x)) + sx);
                            std::memcpy(&slice.pixels[(static_cast<size_t>(sy) * cw + sx) * 4u],
                                        &bg3.pixels[(static_cast<size_t>(by) * extW + bx) * 4u], 4u);
                        }
                    }
                    WidgetRenderData rd;
                    rd.kind = item.kind;
                    rd.size = item.size;
                    rd.material = L"liquidGlass";
                    rd.glassParams.widgetTheme = desktop_glass::WidgetTheme::MacOS;
                    rd.backdrop = &slice;
                    rd.monetPalette = monet3;
                    rd.snapshot = sampleSnap;
                    rd.config = item.cfg;
                    GetLocalTime(&rd.now);
                    if (renderCardToBitmap(verifyCtx.wic.Get(), verifyCtx.d2d.Get(), macFonts, cw, ch, rd, cardPx, nullptr, 1.0f)) {
                        for (UINT sy = 0; sy < ch; ++sy) {
                            const UINT by = static_cast<UINT>(item.y) + sy;
                            if (by >= extH) continue;
                            for (UINT sx = 0; sx < cw; ++sx) {
                                const UINT bx = static_cast<UINT>(item.x) + sx;
                                if (bx >= extW) continue;
                                const size_t sIdx = (static_cast<size_t>(sy) * cw + sx) * 4u;
                                const size_t dIdx = (static_cast<size_t>(by) * extW + bx) * 4u;
                                const float a = static_cast<float>(cardPx[sIdx + 3]) / 255.0f;
                                const float invA = 1.0f - a;
                                for (int chIdx = 0; chIdx < 3; ++chIdx) {
                                    const float outV = static_cast<float>(cardPx[sIdx + chIdx]) + static_cast<float>(bg3.pixels[dIdx + chIdx]) * invA;
                                    bg3.pixels[dIdx + chIdx] = static_cast<uint8_t>(std::clamp(std::lround(outV), 0L, 255L));
                                }
                                bg3.pixels[dIdx + 3] = 255u;
                            }
                        }
                    }
                }
                ComPtr<IWICBitmap> macBmp3;
                if (SUCCEEDED(verifyCtx.wic->CreateBitmapFromMemory(
                        extW, extH, GUID_WICPixelFormat32bppPBGRA, extW * 4u,
                        static_cast<UINT>(bg3.pixels.size()), bg3.pixels.data(), &macBmp3)) && macBmp3) {
                    std::vector<uint8_t> macPng3;
                    if (encodeWicToPng(verifyCtx.wic.Get(), macBmp3.Get(), extW, extH, macPng3) && !macPng3.empty()) {
                        auto outPath3 = std::filesystem::path(dir) / L"macos_widgets_extended_board.png";
                        FILE* fp = nullptr;
                        if (_wfopen_s(&fp, outPath3.c_str(), L"wb") == 0 && fp) {
                            fwrite(macPng3.data(), 1, macPng3.size(), fp);
                            fclose(fp);
                        }
                    }
                }

                // 第四张：双场景（上半雪山白云 + 下半暖杏柔光）4 款 3D 液态玻璃折射时钟全家福验收板
                {
                    const UINT clkW = 1280u, clkH = 740u;
                    const UINT topH = 420u;
                    const UINT botH = clkH - topH;
                    desktop_glass::BgraImage bgTop = desktop_glass::makeAlpinePreviewBackdrop(clkW, topH);
                    desktop_glass::BgraImage bgBot = desktop_glass::makeWarmPeachPreviewBackdrop(clkW, botH);
                    desktop_glass::BgraImage bg4;
                    bg4.width = clkW;
                    bg4.height = clkH;
                    bg4.pixels.resize(static_cast<size_t>(clkW) * clkH * 4u, 255u);
                    std::memcpy(bg4.pixels.data(), bgTop.pixels.data(), bgTop.pixels.size());
                    std::memcpy(bg4.pixels.data() + bgTop.pixels.size(), bgBot.pixels.data(), bgBot.pixels.size());
                    Object cfgSculpted{nullptr}, cfgStacked{nullptr}, cfgEditorial{nullptr}, cfgCapsule{nullptr};
                    try {
                        cfgSculpted = Object::Parse(LR"({"faceStyle":"sculpted"})");
                        cfgStacked = Object::Parse(LR"({"faceStyle":"stacked"})");
                        cfgEditorial = Object::Parse(LR"({"faceStyle":"editorial"})");
                        cfgCapsule = Object::Parse(LR"({"faceStyle":"capsule"})");
                    } catch (...) {}

                    struct AlpineClockItem { const wchar_t* size; int x; int y; Object cfg; WORD hour; WORD min; WORD month; WORD day; WORD dow; };
                    const std::vector<AlpineClockItem> alpineClocks = {
                        // 上半幅（蓝天白云 + 自然雪山）：
                        // 1) 超宽巨幅 21:58 液态玻璃雕塑（1:1 对标雪山原图）
                        {L"6x2", 34, 140, cfgSculpted, 21, 58, 12, 25, 5},
                        // 2) 右侧巨幅双行立雕 21 / 58
                        {L"large", 760, 42, cfgStacked, 21, 58, 12, 25, 5},
                        // 下半幅（暖杏粉柔光丝绸）：
                        // 3) 9:41 同款暖杏液态玻璃雕塑（1:1 对标暖粉原图）
                        {L"medium", 36, 488, cfgSculpted, 9, 41, 12, 3, 4},
                        // 4) 衬线水晶立雕
                        {L"medium", 412, 488, cfgEditorial, 9, 41, 12, 3, 4},
                        // 5) 独立悬浮液态水滴胶囊
                        {L"medium", 788, 488, cfgCapsule, 9, 41, 12, 3, 4},
                    };
                    for (const auto& item : alpineClocks) {
                        auto [cw, ch] = widgetDimensions(item.size);
                        if (item.x + static_cast<int>(cw) > static_cast<int>(clkW) ||
                            item.y + static_cast<int>(ch) > static_cast<int>(clkH)) {
                            continue;
                        }
                        desktop_glass::BgraImage slice;
                        slice.width = cw;
                        slice.height = ch;
                        slice.pixels.resize(static_cast<size_t>(cw) * ch * 4u, 255u);
                        for (UINT sy = 0; sy < ch; ++sy) {
                            const UINT by = std::min(clkH - 1u, static_cast<UINT>(std::max(0, item.y)) + sy);
                            for (UINT sx = 0; sx < cw; ++sx) {
                                const UINT bx = std::min(clkW - 1u, static_cast<UINT>(std::max(0, item.x)) + sx);
                                std::memcpy(&slice.pixels[(static_cast<size_t>(sy) * cw + sx) * 4u],
                                            &bg4.pixels[(static_cast<size_t>(by) * clkW + bx) * 4u], 4u);
                            }
                        }
                        SYSTEMTIME demoClockTime{};
                        GetLocalTime(&demoClockTime);
                        demoClockTime.wMonth = item.month;
                        demoClockTime.wDay = item.day;
                        demoClockTime.wDayOfWeek = item.dow;
                        demoClockTime.wHour = item.hour;
                        demoClockTime.wMinute = item.min;
                        demoClockTime.wSecond = 30;
                        WidgetRenderData rd;
                        rd.kind = L"glassClock";
                        rd.size = item.size;
                        rd.material = L"liquidGlass";
                        rd.glassParams.widgetTheme = desktop_glass::WidgetTheme::MacOS;
                        rd.backdrop = &slice;
                        rd.monetPalette = desktop_glass::extractMonetPalette(slice);
                        rd.snapshot = sampleSnap;
                        rd.config = item.cfg;
                        rd.now = demoClockTime;
                        if (renderCardToBitmap(verifyCtx.wic.Get(), verifyCtx.d2d.Get(), macFonts, cw, ch, rd, cardPx, nullptr, 1.0f)) {
                            for (UINT sy = 0; sy < ch; ++sy) {
                                const UINT by = static_cast<UINT>(item.y) + sy;
                                if (by >= clkH) continue;
                                for (UINT sx = 0; sx < cw; ++sx) {
                                    const UINT bx = static_cast<UINT>(item.x) + sx;
                                    if (bx >= clkW) continue;
                                    const size_t sIdx = (static_cast<size_t>(sy) * cw + sx) * 4u;
                                    const size_t dIdx = (static_cast<size_t>(by) * clkW + bx) * 4u;
                                    const float a = static_cast<float>(cardPx[sIdx + 3]) / 255.0f;
                                    const float invA = 1.0f - a;
                                    for (int chIdx = 0; chIdx < 3; ++chIdx) {
                                        const float outV = static_cast<float>(cardPx[sIdx + chIdx]) + static_cast<float>(bg4.pixels[dIdx + chIdx]) * invA;
                                        bg4.pixels[dIdx + chIdx] = static_cast<uint8_t>(std::clamp(std::lround(outV), 0L, 255L));
                                    }
                                    bg4.pixels[dIdx + 3] = 255u;
                                }
                            }
                        }
                    }
                    ComPtr<IWICBitmap> clkBmp;
                    if (SUCCEEDED(verifyCtx.wic->CreateBitmapFromMemory(
                            clkW, clkH, GUID_WICPixelFormat32bppPBGRA, clkW * 4u,
                            static_cast<UINT>(bg4.pixels.size()), bg4.pixels.data(), &clkBmp)) && clkBmp) {
                        std::vector<uint8_t> clkPng;
                        if (encodeWicToPng(verifyCtx.wic.Get(), clkBmp.Get(), clkW, clkH, clkPng) && !clkPng.empty()) {
                            auto outPath4 = std::filesystem::path(dir) / L"macos_liquid_glass_clocks_showcase.png";
                            FILE* fp = nullptr;
                            if (_wfopen_s(&fp, outPath4.c_str(), L"wb") == 0 && fp) {
                                fwrite(clkPng.data(), 1, clkPng.size(), fp);
                                fclose(fp);
                            }
                        }
                    }
                }

                // 第五张：纯白漫画壁纸晶透玻璃 + 新版莫奈毛玻璃 + 现代彩色动态卡全材质验图板
                {
                    const UINT wW = 1480u, wH = 820u;
                    const UINT whiteBandH = 408u;
                    desktop_glass::BgraImage board5;
                    board5.width = wW;
                    board5.height = wH;
                    board5.pixels.resize(static_cast<size_t>(wW) * wH * 4u, 255u);
                    // 上半幅：纯白底漫画插画壁纸（模拟用户真机纯白底壁纸）
                    for (UINT y = 0; y < whiteBandH; ++y) {
                        const float v = static_cast<float>(y) / static_cast<float>(whiteBandH);
                        const size_t row = static_cast<size_t>(y) * wW * 4u;
                        for (UINT x = 0; x < wW; ++x) {
                            const float u = static_cast<float>(x) / static_cast<float>(wW);
                            float r = 0.992f, g = 0.992f, b = 0.996f;
                            const float s1 = std::abs(std::sin(u * 16.f + v * 5.f) - 0.12f);
                            const float s2 = std::abs(std::cos(u * 11.f - v * 9.f));
                            if (s1 < 0.032f) { r = 0.54f; g = 0.56f; b = 0.66f; }
                            else if (s2 < 0.025f) { r = 0.90f; g = 0.70f; b = 0.76f; }
                            const size_t idx = row + static_cast<size_t>(x) * 4u;
                            board5.pixels[idx + 0] = static_cast<uint8_t>(std::lround(b * 255.f));
                            board5.pixels[idx + 1] = static_cast<uint8_t>(std::lround(g * 255.f));
                            board5.pixels[idx + 2] = static_cast<uint8_t>(std::lround(r * 255.f));
                            board5.pixels[idx + 3] = 255u;
                        }
                    }
                    // 下半幅：柔和彩光壁纸（展示新版莫奈毛玻璃与现代彩色动态卡）
                    desktop_glass::BgraImage lowerBg = desktop_glass::makeMacOSPreviewBackdrop(wW, wH - whiteBandH);
                    std::memcpy(board5.pixels.data() + static_cast<size_t>(whiteBandH) * wW * 4u,
                                lowerBg.pixels.data(), lowerBg.pixels.size());

                    struct MatCase { const wchar_t* kind; const wchar_t* size; const wchar_t* mat; int x; int y; desktop_glass::WidgetTheme theme; };
                    const std::vector<MatCase> cases = {
                        // 第 1 行（纯白壁纸 · macOS 主题晶透玻璃）：时钟 + 液态玻璃 10:35 + 实时网速 + 日落
                        {L"clock", L"small", L"liquidGlass", 24, 24, desktop_glass::WidgetTheme::MacOS},
                        {L"glassClock", L"medium", L"liquidGlass", 206, 24, desktop_glass::WidgetTheme::MacOS},
                        {L"netSpeed", L"medium", L"liquidGlass", 564, 24, desktop_glass::WidgetTheme::MacOS},
                        {L"daylight", L"medium", L"liquidGlass", 922, 24, desktop_glass::WidgetTheme::MacOS},
                        {L"todos", L"small", L"liquidGlass", 1280, 24, desktop_glass::WidgetTheme::MacOS},
                        // 第 2 行（纯白壁纸 · 点屿原生晶透玻璃 & macOS 浅色莫奈毛玻璃对比）
                        {L"weather", L"medium", L"liquidGlass", 24, 212, desktop_glass::WidgetTheme::Default},
                        {L"music", L"medium", L"liquidGlass", 382, 212, desktop_glass::WidgetTheme::Default},
                        {L"calendar", L"medium", L"monetFrost", 740, 212, desktop_glass::WidgetTheme::MacOS},
                        {L"system", L"medium", L"monetFrost", 1098, 212, desktop_glass::WidgetTheme::MacOS},
                        // 第 3 行（彩光壁纸 · 新版莫奈毛玻璃 + 现代彩色动态卡：天气/音乐/备忘录/网速）
                        {L"quote", L"medium", L"monetFrost", 24, 434, desktop_glass::WidgetTheme::MacOS},
                        {L"weather", L"medium", L"colorCard", 382, 434, desktop_glass::WidgetTheme::MacOS},
                        {L"music", L"medium", L"colorCard", 740, 434, desktop_glass::WidgetTheme::MacOS},
                        {L"note", L"medium", L"colorCard", 1098, 434, desktop_glass::WidgetTheme::MacOS},
                        // 第 4 行（现代彩色动态卡全览：日历/网速Stocks/专注/快捷/效率三环/饮水）
                        {L"calendar", L"medium", L"colorCard", 24, 622, desktop_glass::WidgetTheme::MacOS},
                        {L"netSpeed", L"medium", L"colorCard", 382, 622, desktop_glass::WidgetTheme::MacOS},
                        {L"focus", L"small", L"colorCard", 740, 622, desktop_glass::WidgetTheme::MacOS},
                        {L"waterGoal", L"small", L"colorCard", 922, 622, desktop_glass::WidgetTheme::MacOS},
                        {L"quickToggle", L"small", L"colorCard", 1104, 622, desktop_glass::WidgetTheme::MacOS},
                        {L"activityRings", L"small", L"colorCard", 1286, 622, desktop_glass::WidgetTheme::Default},
                    };
                    for (const auto& item : cases) {
                        auto [cw, ch] = widgetDimensions(item.size);
                        if (item.x + static_cast<int>(cw) > static_cast<int>(wW) ||
                            item.y + static_cast<int>(ch) > static_cast<int>(wH)) {
                            continue;
                        }
                        desktop_glass::BgraImage slice;
                        slice.width = cw;
                        slice.height = ch;
                        slice.pixels.resize(static_cast<size_t>(cw) * ch * 4u, 255u);
                        for (UINT sy = 0; sy < ch; ++sy) {
                            const UINT by = std::min(wH - 1u, static_cast<UINT>(std::max(0, item.y)) + sy);
                            for (UINT sx = 0; sx < cw; ++sx) {
                                const UINT bx = std::min(wW - 1u, static_cast<UINT>(std::max(0, item.x)) + sx);
                                std::memcpy(&slice.pixels[(static_cast<size_t>(sy) * cw + sx) * 4u],
                                            &board5.pixels[(static_cast<size_t>(by) * wW + bx) * 4u], 4u);
                            }
                        }
                        WidgetRenderData rd;
                        rd.kind = item.kind;
                        rd.size = item.size;
                        rd.material = item.mat;
                        rd.glassParams.widgetTheme = item.theme;
                        rd.backdrop = &slice;
                        rd.monetPalette = desktop_glass::extractMonetPalette(slice);
                        rd.snapshot = sampleSnap;
                        if (std::wstring_view(item.kind) == L"note") rd.config = noteCfg;
                        if (std::wstring_view(item.kind) == L"quickToggle" && std::wstring_view(item.mat) == L"colorCard") {
                            try { rd.config = Object::Parse(LR"({"cardColor":"#7E4A9E"})"); } catch (...) {}
                        }
                        GetLocalTime(&rd.now);
                        if (renderCardToBitmap(verifyCtx.wic.Get(), verifyCtx.d2d.Get(), macFonts, cw, ch, rd, cardPx, nullptr, 1.0f)) {
                            for (UINT sy = 0; sy < ch; ++sy) {
                                const UINT by = static_cast<UINT>(item.y) + sy;
                                if (by >= wH) continue;
                                for (UINT sx = 0; sx < cw; ++sx) {
                                    const UINT bx = static_cast<UINT>(item.x) + sx;
                                    if (bx >= wW) continue;
                                    const size_t sIdx = (static_cast<size_t>(sy) * cw + sx) * 4u;
                                    const size_t dIdx = (static_cast<size_t>(by) * wW + bx) * 4u;
                                    const float a = static_cast<float>(cardPx[sIdx + 3]) / 255.0f;
                                    const float invA = 1.0f - a;
                                    for (int chIdx = 0; chIdx < 3; ++chIdx) {
                                        const float outV = static_cast<float>(cardPx[sIdx + chIdx]) + static_cast<float>(board5.pixels[dIdx + chIdx]) * invA;
                                        board5.pixels[dIdx + chIdx] = static_cast<uint8_t>(std::clamp(std::lround(outV), 0L, 255L));
                                    }
                                    board5.pixels[dIdx + 3] = 255u;
                                }
                            }
                        }
                    }
                    ComPtr<IWICBitmap> b5Bmp;
                    if (SUCCEEDED(verifyCtx.wic->CreateBitmapFromMemory(
                            wW, wH, GUID_WICPixelFormat32bppPBGRA, wW * 4u,
                            static_cast<UINT>(board5.pixels.size()), board5.pixels.data(), &b5Bmp)) && b5Bmp) {
                        std::vector<uint8_t> b5Png;
                        if (encodeWicToPng(verifyCtx.wic.Get(), b5Bmp.Get(), wW, wH, b5Png) && !b5Png.empty()) {
                            auto outPath5 = std::filesystem::path(dir) / L"white_wallpaper_crystal_and_colorcards.png";
                            FILE* fp = nullptr;
                            if (_wfopen_s(&fp, outPath5.c_str(), L"wb") == 0 && fp) {
                                fwrite(b5Png.data(), 1, b5Png.size(), fp);
                                fclose(fp);
                            }
                        }
                    }
                }
            }

            renderBoard(L"desktop_showcase_board.png", {
                {L"clock", L"small", L"liquidGlass", 36, 36, Object{nullptr}},
                {L"calendar", L"small", L"liquidGlass", 220, 36, Object{nullptr}},
                {L"todos", L"medium", L"monetFrost", 404, 36, Object{nullptr}},
                {L"focus", L"medium", L"liquidGlass", 764, 36, Object{nullptr}},
                {L"music", L"medium", L"monetFrost", 36, 224, Object{nullptr}},
                {L"system", L"medium", L"liquidGlass", 396, 224, Object{nullptr}},
                {L"weather", L"medium", L"colorCard", 756, 224, Object{nullptr}},
                {L"moonPhase", L"small", L"colorCard", 36, 412, Object{nullptr}},
                {L"squareClock", L"small", L"monetFrost", 220, 412, Object{nullptr}},
                {L"vinylRecord", L"medium", L"liquidGlass", 404, 412, Object{nullptr}},
                {L"clock", L"medium", L"solidDark", 764, 412, Object{nullptr}},
            });
            renderBoard(L"desktop_showcase_board_2.png", {
                {L"note", L"medium", L"liquidGlass", 36, 36, noteCfg},
                {L"anniversary", L"medium", L"monetFrost", 396, 36, annivCfg},
                {L"schedule", L"medium", L"liquidGlass", 756, 36, schedCfg},
                {L"today", L"medium", L"monetFrost", 36, 224, Object{nullptr}},
                {L"wireless", L"medium", L"liquidGlass", 396, 224, Object{nullptr}},
                {L"countdown", L"medium", L"liquidGlass", 756, 224, countCfg},
                {L"hydration", L"medium", L"liquidGlass", 36, 412, Object{nullptr}},
                {L"aiQuota", L"medium", L"monetFrost", 396, 412, Object{nullptr}},
                {L"worldClock", L"medium", L"liquidGlass", 756, 412, Object{nullptr}},
            });
        }
        return 0;
    } catch (...) {
        return 4;
    }
}

} // extern "C"
