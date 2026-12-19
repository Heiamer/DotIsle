#pragma once
// DotIsle 灵动岛常驻模式核心引擎（严格按 dotisle_persistent_mode_spec.md 实现）：
// - 六种物理形态与精确像素规范（Hidden / EdgePeekTop / EdgePeekSide / TierS_Single / TierS_Dual / TierS_Strip / TierM / TierL）
// - 4 层优先级确定性帧状态求解器 ResolveIslandFrameState()
// - 抑制冷却表（30 分钟冷却 + 恢复自动清除）
// - 防误收「左右三角保持区」2D 叉积同号判定 IsInsideKeepZone()
// - 5 套标准 Semi-Implicit Euler 二阶弹簧预设（dt <= 1/120s，100% 可打断）
// - 四档帧率状态机（Stopped / EventDriven / Event1Hz / Active120Hz）与 ActiveVisibleMask 按需采集位掩码
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace island::persistent {

enum class Mode { AlwaysOn, ActiveOnly, EdgePeek };
enum class LayoutStyle { CompactPager, InlineStrip };
enum class StripStyle { Stacked, Inline, PillGrouped };
enum class PillBarTheme { Auto, Dark, Light };
enum class PillGroupKind { Media, Telemetry, Environment };
enum class PillActionKind {
    None,
    ExpandMedia,
    TogglePlayback,
    ExpandTelemetry,
    ExpandClockWeather,
    ToggleMicMute,
    TogglePin
};
enum class EdgeAnchor { Top, Left, Right };
enum class IdleContent { Clock, Blank, WidgetPager };
enum class ClockFormat { Hm24, Hms24, DateHm };
enum class ExpandTrigger { Hover, Click };
enum class InteractMode { Expandable, PageOnly, DisplayOnly };

enum class Shape { Hidden, EdgePeekTop, EdgePeekSide, TierS_Single, TierS_Dual, TierS_Strip, TierM, TierL };

enum class Pacing { Stopped, EventDriven, Event1Hz, Active120Hz };

// 可见性驱动的按需采集位掩码
enum VisibleBit : uint32_t {
    kVisNone = 0,
    kVisClock = 1u << 0,
    kVisWeather = 1u << 1,
    kVisBattery = 1u << 2,
    kVisAiQuota = 1u << 3,
    kVisTodo = 1u << 4,
    kVisSystemLoad = 1u << 5,
    kVisCpu = 1u << 6,
    kVisGpu = 1u << 7,
    kVisMemory = 1u << 8,
    kVisNetwork = 1u << 9,
    kVisDisk = 1u << 10,
    kVisMic = 1u << 11,
    kVisDevices = 1u << 12,
    kVisPin = 1u << 13,
    kVisNotifications = 1u << 14,
};

struct WidgetEntry {
    std::wstring id; // clock / weather / battery / ai_quota / todo / system_load
    bool enabled = false;
    InteractMode interactMode = InteractMode::DisplayOnly;
    bool operator==(const WidgetEntry&) const = default;
};

struct PillBarConfig {
    PillBarTheme theme = PillBarTheme::Auto;
    bool showMedia = true;
    bool monetTint = true;
    bool mediaClickTogglePlay = false;
    bool showCpu = true;
    bool showGpu = true;
    bool showMemory = true;
    bool showNetwork = true;
    bool showClock = true;
    bool showWeather = true;
    bool showMic = true;
    bool showPin = true;
    std::vector<PillGroupKind> groupOrder{PillGroupKind::Media, PillGroupKind::Telemetry, PillGroupKind::Environment};

    void clamp();
    bool operator==(const PillBarConfig&) const = default;
};

struct Config {
    Mode mode = Mode::AlwaysOn;
    LayoutStyle layoutStyle = LayoutStyle::InlineStrip;
    StripStyle stripStyle = StripStyle::Stacked;
    EdgeAnchor edgePeekAnchor = EdgeAnchor::Top;
    IdleContent idleContent = IdleContent::Clock;
    ClockFormat idleClockFormat = ClockFormat::DateHm;
    int stripMaxTiles = 10;  // [2, 10]
    int stripMaxWidth = 960; // [480, 1600]
    bool stripCompressOnMedia = true;
    bool avoidMaximized = false;
    int idleOpacity = 55; // [20, 100]
    ExpandTrigger expandTrigger = ExpandTrigger::Hover;
    int hoverExpandDelayMs = 300; // [150, 600]
    int collapseDelayMs = 450;    // [200, 1500]
    bool wheelPagingEnabled = true;
    bool globalClickThrough = false;
    bool reducedMotion = false;
    std::vector<WidgetEntry> widgets;
    PillBarConfig pillBar{};

    static Config defaults();
    void clamp();
    bool operator==(const Config&) const = default;
};

// P0 瞬态打断（固定 TTL 2500ms）
struct TransientEvent {
    std::wstring kind; // volume / power / device / notice
    std::wstring title;
    std::wstring detail;
    float progress = -1.f;
    uint64_t expiresAtMs = 0;
};

// P1 持续告警（低电量 / AI 额度告急 / 计时到期）
struct AlertEvent {
    std::wstring kind;     // battery / quota / timer
    std::wstring sourceId; // low / codex_5h / ...
    std::wstring title;
    std::wstring valueText;
    int urgency = 0;       // 越大越紧急（如电量 <=10% 为 100，<=20% 为 60）
    bool critical = false; // true=AccentRed, false=AccentAmber
    float ratio = 0.f;
    bool conditionActive = true;
};

// P2 实时活动（倒计时/番茄钟 > 播放中音乐 > 秒表）
struct LiveActivity {
    std::wstring id;
    std::wstring kind; // timer / music / stopwatch
    std::wstring title;
    std::wstring subtitle;
    int priority = 0; // timer=30, music=20, stopwatch=10
    bool active = false;
    bool playing = false;
    bool hasSpectrumOrStopwatch = false;
    uint64_t pausedSinceMs = 0; // 音乐暂停超过 10s 自动降级出 P2
    float progress = 0.f;
};

struct SuppressionRule {
    uint64_t dismissedAtMs = 0;
    uint64_t cooldownMs = 1800000; // 30 分钟
};

using SuppressionMap = std::unordered_map<std::wstring, SuppressionRule>;

struct StripTile {
    std::wstring id;
    float x = 0.f;     // 相对胶囊左边缘的固定偏移（DIP）
    float width = 0.f; // 固定原子格宽（DIP）
    InteractMode interactMode = InteractMode::DisplayOnly;
    bool isOverflow = false;
};

struct StripLayout {
    float totalWidthDip = 140.f;
    std::vector<StripTile> tiles;
    int overflowCount = 0;
    bool anyTileNeeds1Hz = false;
    uint32_t visibleMask = kVisNone;
};

struct SlotItem {
    std::wstring id;
    std::wstring kind; // transient / alert / live / widget / clock / blank
    std::wstring title;
    std::wstring subtitle;
    InteractMode interactMode = InteractMode::Expandable;
    bool critical = false;
    bool needsSecondTick = false;
    float ratio = 0.f;
};

struct RuntimeInputs {
    bool fullscreenSuppressed = false;
    bool userManuallyHidden = false;
    bool isExpanded = false;
    bool isPointerPeeking = false;
    bool energyGlowActive = false;
    bool springAnimating = false;
    std::wstring expandedTarget;
    int currentPageIndex = 0;
    float monitorWidthDip = 1920.f;
    std::optional<TransientEvent> activeTransient;
    std::vector<AlertEvent> alerts;
    std::vector<LiveActivity> liveActivities;
    SuppressionMap suppressionMap;
};

inline constexpr float kMinHitTargetDip = 24.f;

struct FramePlan {
    Shape shape = Shape::Hidden;
    Pacing pacing = Pacing::Stopped;
    float targetWidthDip = 0.f;
    float targetHeightDip = 0.f;
    float targetRadiusDip = 0.f;
    float hitWidthDip = 0.f;
    float hitHeightDip = 0.f;
    SlotItem primary{};
    std::optional<SlotItem> secondary;
    std::vector<StripTile> stripTiles;
    int stripOverflowCount = 0;
    uint32_t activeVisibleMask = kVisNone;
};

// 固定原子宽度查询（支持 stacked 双行精致风 / inline 单行极简风，并按系统文字缩放比例扩展）
float tileFixedWidthDip(const std::wstring& id, ClockFormat clockFmt, StripStyle style = StripStyle::Stacked,
                        float textScale = 1.f);

// 硬件遥测格式化纯函数（速率 / 频率 / 容量）
std::wstring fmtBytesRate(double kbps, bool compact = false);
std::wstring fmtGhz(double ghz);
std::wstring fmtGib(double gib);
std::wstring formatUnreadBadge(unsigned count);
StripStyle parseStripStyle(std::wstring_view s);
std::wstring stripStyleToString(StripStyle s);

// 构建展开长条布局（§2.2 唯一确定宽度公式 + 溢出 +N 折叠，支持系统文字缩放）
StripLayout buildStripTiles(const Config& cfg, float monitorWidthDip, float textScale = 1.f);

// 抑制冷却表操作（§4.2）
std::wstring suppressionKey(const std::wstring& kind, const std::wstring& sourceId);
void dismissAlert(SuppressionMap& map, const std::wstring& kind, const std::wstring& sourceId, uint64_t nowMs);
void pruneRecoveredSuppressions(SuppressionMap& map, const std::vector<AlertEvent>& alerts);
std::vector<AlertEvent> filterUnsuppressedAlerts(const std::vector<AlertEvent>& alerts, const SuppressionMap& map,
                                                 uint64_t nowMs);

// 核心 4 层优先级确定性帧状态求解器（§4.3）
FramePlan resolveIslandFrameState(uint64_t nowMs, const RuntimeInputs& in, const Config& cfg);

// 组件级交互三态判定（§5.1）
bool canTargetExpand(const std::wstring& targetId, const Config& cfg);
bool isTileClickThrough(InteractMode mode, bool globalClickThrough);

// 方案 A · M3E 药丸胶囊分组风（外层 42px 全圆角大胶囊 + 3 个 34px Tonal 子药丸）
struct RectF {
    float left = 0.f, top = 0.f, right = 0.f, bottom = 0.f;
    float width() const { return right - left; }
    float height() const { return bottom - top; }
    bool contains(float px, float py) const { return px >= left && px <= right && py >= top && py <= bottom; }
    bool containsExpanded(float px, float py, float pad) const {
        return px >= left - pad && px <= right + pad && py >= top - pad && py <= bottom + pad;
    }
};

struct PillBarMetrics {
    bool hasMediaTitle = false;
    std::wstring mediaText; // 曲名/实时歌词
    bool hasWeather = false;
    bool micMuted = false;
    bool micInUse = false;
    bool pinned = false;
};

struct PillHitZone {
    std::wstring id; // media / telemetry / env_clock_weather / env_mic / env_pin
    PillGroupKind group = PillGroupKind::Media;
    PillActionKind action = PillActionKind::None;
    RectF rect{};
    float radius = 15.f;
    bool isQuickButton = false;
};

struct PillGroupLayout {
    PillGroupKind kind = PillGroupKind::Media;
    RectF rect{};
    float radius = 15.f;
    bool hasCpu = false;
    bool hasGpu = false;
    bool hasMemory = false;
    bool hasNetwork = false;
    bool hasClock = false;
    bool hasWeather = false;
    bool hasMic = false;
    bool hasPin = false;
    RectF clockWeatherRect{};
    RectF micRect{};
    RectF pinRect{};
};

struct PillBarLayout {
    float totalWidthDip = 140.f;
    float totalHeightDip = 42.f;
    float outerRadiusDip = 21.f;
    std::vector<PillGroupLayout> groups;
    std::vector<PillHitZone> hitZones;
    bool anyNeeds1Hz = false;
    uint32_t visibleMask = kVisNone;
};

struct PillHitResult {
    int groupIndex = -1;
    int zoneIndex = -1;
    PillActionKind action = PillActionKind::None;
    std::wstring zoneId;
    RectF highlightRect{};
    float highlightRadius = 15.f;
};

struct PillMonetPalette {
    uint32_t pillBgRgb = 0x2E3A59u;
    float pillBgAlpha = 0.72f;
    uint32_t accentRgb = 0x8AB4F8u;
    uint32_t textPrimaryRgb = 0xE2E2ECu;
    uint32_t hoverRgb = 0xFFFFFFu;
    float hoverAlpha = 0.12f;
};

PillBarLayout buildPillBarLayout(const Config& cfg, const PillBarMetrics& metrics, float monitorWidthDip,
                                 float textScale = 1.f);
PillHitResult hitTestPillBar(const PillBarLayout& layout, float x, float y);
PillMonetPalette derivePillMonetPalette(uint32_t seedRgb, bool isLight, bool monetEnabled);

PillBarTheme parsePillBarTheme(std::wstring_view s);
std::wstring pillBarThemeToString(PillBarTheme t);
PillGroupKind parsePillGroupKind(std::wstring_view s);
std::wstring pillGroupKindToString(PillGroupKind g);

// 防误收「左右三角保持区」2D 叉积同号判定（§5.3）
bool isInsideKeepZone(float px, float py, const RectF& collapsedRect, const RectF& expandedRect);

// §6.1 五套标准二阶弹簧物理预设（Semi-Implicit Euler，固定子步 dt <= 1/120s，100% 可打断）
struct SpringPreset {
    double k = 320.0;
    double zeta = 0.78;
    double mass = 1.0;
};

constexpr SpringPreset kSpringMorphExpand{224.0, 0.82, 1.0}; // Apple HIG: response ≈ 0.42s, damping = 0.82
constexpr SpringPreset kSpringMorphCollapse{340.0, 0.88, 1.0};
constexpr SpringPreset kSpringWidthShift{300.0, 0.84, 1.0};
constexpr SpringPreset kSpringContentSlide{420.0, 0.90, 1.0};
constexpr SpringPreset kSpringPress{480.0, 0.72, 1.0};

struct SpringAxis {
    double x = 0.0;
    double v = 0.0;
    double target = 0.0;

    // 100% 可打断：直接更新目标，继承当前 x 与实时速度 v
    void retarget(double newTarget) { target = newTarget; }

    // 固定子步 Semi-Implicit Euler 积分（dt <= 1/120s），返回是否仍在运动
    bool step(double dtSec, const SpringPreset& preset, bool reducedMotion = false) {
        if (reducedMotion) {
            x = target;
            v = 0.0;
            return false;
        }
        if (dtSec <= 0.0) return !settled();
        const double maxSubStep = 1.0 / 120.0;
        const double c = 2.0 * preset.zeta * std::sqrt(preset.k * preset.mass);
        double remaining = std::min(dtSec, 0.25);
        while (remaining > 1e-9) {
            const double h = std::min(remaining, maxSubStep);
            const double a = (-preset.k * (x - target) - c * v) / preset.mass;
            v += a * h;
            x += v * h;
            remaining -= h;
        }
        if (settled()) {
            x = target;
            v = 0.0;
            return false;
        }
        return true;
    }

    // §6.1 静止收敛阈值：|x - target| < 0.25 DIP 且 |v| < 0.5 DIP/s
    bool settled() const { return std::abs(x - target) < 0.25 && std::abs(v) < 0.5; }
};

// 滚轮翻页循环索引计算（§5.2）
int cyclePageIndex(int current, int deltaSteps, int enabledCount);

// 枚举与字符串互转（Named Pipe JSON 向后兼容）
Mode parseMode(std::wstring_view s);
std::wstring modeToString(Mode m);
LayoutStyle parseLayoutStyle(std::wstring_view s);
std::wstring layoutStyleToString(LayoutStyle s);
EdgeAnchor parseEdgeAnchor(std::wstring_view s);
std::wstring edgeAnchorToString(EdgeAnchor a);
IdleContent parseIdleContent(std::wstring_view s);
std::wstring idleContentToString(IdleContent c);
ClockFormat parseClockFormat(std::wstring_view s);
std::wstring clockFormatToString(ClockFormat f);
ExpandTrigger parseExpandTrigger(std::wstring_view s);
std::wstring expandTriggerToString(ExpandTrigger t);
InteractMode parseInteractMode(std::wstring_view s);
std::wstring interactModeToString(InteractMode m);

} // namespace island::persistent
