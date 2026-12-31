#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace island::desktop_widget {

/// 无限期阻塞等待常量（映射至 Win32 INFINITE）。
inline constexpr std::uint32_t kInfiniteWaitMs = 0xFFFFFFFFu;

/// 桌面组件对本地系统时间的真实展示依赖粒度。
enum class TimeGranularity : std::uint8_t {
    None = 0,   ///< 纯数据/事件驱动，数据不变时不因时间流逝而唤醒重绘
    Day,        ///< 仅依赖年月日/星期，仅在跨午夜（00:00:00）时唤醒
    Minute,     ///< 依赖时:分或运行时长（分钟），仅在整分边界（:00 秒）唤醒
    Second,     ///< 依赖秒针或秒级进度条，仅在整秒边界（.000 毫秒）唤醒
    Sweep,      ///< 模拟表盘连续扫秒（约 30fps / 33ms 步进，遮挡与锁屏时仍自动休眠）
};

/// 跨平台本地时间快照（纯 C++23，不依赖 Win32 SYSTEMTIME）。
struct LocalClockTime {
    std::uint16_t year = 2026;
    std::uint16_t month = 1;
    std::uint16_t day = 1;
    std::uint16_t hour = 0;
    std::uint16_t minute = 0;
    std::uint16_t second = 0;
    std::uint16_t millisecond = 0;
    std::uint64_t uptimeMs = 0; ///< GetTickCount64()，仅 uptime 组件使用
};

/// FNV-1a 64-bit 增量哈希器，用于计算每个桌面组件的渲染输入内容指纹。
class ContentHasher {
public:
    static constexpr std::uint64_t kOffsetBasis = 14695981039346656037ULL;
    static constexpr std::uint64_t kPrime = 1099511628211ULL;

    constexpr void mixByte(std::uint8_t b) noexcept {
        hash_ ^= static_cast<std::uint64_t>(b);
        hash_ *= kPrime;
    }

    constexpr void mixU64(std::uint64_t v) noexcept {
        for (int i = 0; i < 8; ++i) {
            mixByte(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
        }
    }

    constexpr void mixU32(std::uint32_t v) noexcept {
        for (int i = 0; i < 4; ++i) {
            mixByte(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
        }
    }

    constexpr void mixString(std::wstring_view text) noexcept {
        mixU64(static_cast<std::uint64_t>(text.size()));
        for (wchar_t ch : text) {
            const auto code = static_cast<std::uint32_t>(ch);
            mixByte(static_cast<std::uint8_t>(code & 0xFFu));
            mixByte(static_cast<std::uint8_t>((code >> 8) & 0xFFu));
        }
        mixByte(0xFFu); // 字段分隔符，防止相邻字符串拼接碰撞
    }

    constexpr void mixUtf8(std::string_view text) noexcept {
        mixU64(static_cast<std::uint64_t>(text.size()));
        for (char ch : text) {
            mixByte(static_cast<std::uint8_t>(ch));
        }
        mixByte(0xFEu);
    }

    constexpr std::uint64_t finish() const noexcept {
        return hash_;
    }

private:
    std::uint64_t hash_ = kOffsetBasis;
};

/// 根据桌面组件的真实渲染实现判定其时间依赖粒度。
/// 严格对齐 desktop_bridge.cpp 中各组件的 paintWidgetContent 实现，不做多余轮询。
constexpr TimeGranularity classifyWidgetTimeGranularity(
    std::wstring_view kind,
    std::wstring_view /*size*/) noexcept {
    // 模拟表盘/方形多表盘/全尺寸数字时钟均包含实时秒针或秒数显示；黑胶唱片播放态按秒旋转
    if (kind == L"analogClock" || kind == L"squareClock" || kind == L"vinylRecord" || kind == L"clock") {
        return TimeGranularity::Second;
    }

    // 分钟级展示组件（含透明玻璃大时钟、翻页时钟、拍立得相册、磁盘容量与声明式时间绑定）
    if (kind == L"glassClock" ||
        kind == L"flipClock" ||
        kind == L"worldClock" ||
        kind == L"today" ||
        kind == L"daylight" ||
        kind == L"schedule" ||
        kind == L"uptime" ||
        kind == L"photoFrame" ||
        kind == L"polaroidMemories" ||
        kind == L"storage" ||
        kind == L"moonPhase" ||
        kind == L"declarative") {
        return TimeGranularity::Minute;
    }

    // 仅依赖日期（跨天变化）的组件
    if (kind == L"calendar" ||
        kind == L"lunarCalendar" ||
        kind == L"miniCalendar" ||
        kind == L"yearProgress" ||
        kind == L"anniversary" ||
        kind == L"countdown" ||
        kind == L"quote" ||
        kind == L"todos" ||
        kind == L"habitTracker") {
        return TimeGranularity::Day;
    }

    // 其余组件（note / appFolder / launcher / dropzone / aiAgentBoard /
    // music / weather / battery / wireless / system / systemPro / cpuTemp / diskSpeed /
    // netSpeed / focus / pomodoro / focusStats / screenTime / activityRings / quickDock /
    // shortcuts / hydration / waterGoal / aiQuota / volumeSlider / clipboard / whiteNoise / plugin）
    // 均为纯快照/交互/剪贴板事件驱动。
    return TimeGranularity::None;
}

/// 统一判定使用 uptime 分钟桶（GetTickCount64()/60000）而非墙钟分钟桶的组件集合，
/// 确保 computeWidgetRenderHash 与调度器循环 100% 一致（避免极性/边界错位导致漏刷）。
[[nodiscard]] constexpr bool isUptimeBucketWidget(std::wstring_view kind) noexcept {
    return kind == L"uptime" || kind == L"photoFrame" || kind == L"polaroidMemories";
}

/// 声明每个组件种类在内容哈希中依赖的外部数据源集合，供单元测试与桥接层共享单一真源。
struct WidgetHashDependencies {
    bool aiSessions = false;
    bool systemMetrics = false;
    bool photoCacheGeneration = false;
};

[[nodiscard]] constexpr WidgetHashDependencies classifyWidgetHashDependencies(
    std::wstring_view kind) noexcept {
    WidgetHashDependencies deps{};
    if (kind == L"aiAgentBoard") {
        deps.aiSessions = true;
    } else if (kind == L"declarative") {
        deps.systemMetrics = true;
    } else if (kind == L"photoFrame" || kind == L"polaroidMemories") {
        deps.photoCacheGeneration = true;
    }
    return deps;
}

/// 桌面运行时调度粒度：在原有粒度基础上，为带连续扫秒秒针的模拟表盘启用 Sweep（30fps）。
/// 注意：worldClock large 仅在 macOS 主题下才渲染带秒针的四表盘，默认主题为纯数字分钟级展示。
constexpr TimeGranularity classifyWidgetSweepGranularity(
    std::wstring_view kind,
    std::wstring_view size,
    std::wstring_view faceStyle = L"",
    bool isMacosTheme = false) noexcept {
    const bool isStrip = (size == L"1x1" || size == L"2x1" || size == L"4x1");
    if (kind == L"analogClock") {
        return TimeGranularity::Sweep;
    }
    if (kind == L"squareClock" && faceStyle != L"digitalRim") {
        return TimeGranularity::Sweep;
    }
    if (kind == L"clock" && !isStrip && faceStyle != L"digitalRim") {
        return TimeGranularity::Sweep;
    }
    if (kind == L"worldClock" && size == L"large" && isMacosTheme) {
        return TimeGranularity::Sweep;
    }
    return classifyWidgetTimeGranularity(kind, size);
}

/// 计算指定时间粒度下的当前“时间桶”编号：只有时间桶推进时，时间维度才视为变脏。
constexpr std::uint64_t computeTimeBucket(
    TimeGranularity granularity,
    const LocalClockTime& now,
    bool isUptimeWidget = false) noexcept {
    if (granularity == TimeGranularity::None) return 0;
    if (isUptimeWidget) {
        return now.uptimeMs / 60000ULL;
    }
    const std::uint64_t dayKey =
        (static_cast<std::uint64_t>(now.year) << 16) |
        (static_cast<std::uint64_t>(now.month) << 8) |
        static_cast<std::uint64_t>(now.day);
    switch (granularity) {
    case TimeGranularity::Day:
        return dayKey;
    case TimeGranularity::Minute:
        return (dayKey << 16) |
               static_cast<std::uint64_t>(now.hour * 60u + now.minute);
    case TimeGranularity::Second:
        return (dayKey << 20) |
               static_cast<std::uint64_t>(now.hour * 3600u + now.minute * 60u + now.second);
    case TimeGranularity::Sweep: {
        const std::uint64_t secOfDay = static_cast<std::uint64_t>(now.hour * 3600u + now.minute * 60u + now.second);
        const std::uint64_t subFrame = static_cast<std::uint64_t>(std::min<std::uint16_t>(999u, now.millisecond) / 33u);
        return (dayKey << 25) | (secOfDay * 31ULL + subFrame);
    }
    case TimeGranularity::None:
    default:
        return 0;
    }
}

/// 计算单个组件距离下一次时间边界变脏所需的精确毫秒数。
/// 对于 TimeGranularity::None 返回 kInfiniteWaitMs。
constexpr std::uint32_t msUntilNextTimeBoundary(
    TimeGranularity granularity,
    const LocalClockTime& now,
    bool isUptimeWidget = false) noexcept {
    if (granularity == TimeGranularity::None) return kInfiniteWaitMs;
    if (isUptimeWidget) {
        const std::uint64_t rem = 60000ULL - (now.uptimeMs % 60000ULL);
        return static_cast<std::uint32_t>(std::max<std::uint64_t>(1ULL, rem));
    }
    const std::uint32_t ms = std::min<std::uint32_t>(999u, now.millisecond);
    const std::uint32_t sec = std::min<std::uint32_t>(59u, now.second);
    const std::uint32_t min = std::min<std::uint32_t>(59u, now.minute);
    const std::uint32_t hr = std::min<std::uint32_t>(23u, now.hour);

    switch (granularity) {
    case TimeGranularity::Sweep: {
        const std::uint32_t rem = 33u - (ms % 33u);
        return std::max<std::uint32_t>(1u, rem);
    }
    case TimeGranularity::Second:
        return std::max<std::uint32_t>(1u, 1000u - ms);
    case TimeGranularity::Minute:
        return std::max<std::uint32_t>(1u, (60u - sec) * 1000u - ms);
    case TimeGranularity::Day: {
        const std::uint64_t secUntilMidnight =
            static_cast<std::uint64_t>(23u - hr) * 3600ULL +
            static_cast<std::uint64_t>(59u - min) * 60ULL +
            static_cast<std::uint64_t>(60u - sec);
        const std::uint64_t msUntilMidnight = secUntilMidnight * 1000ULL - ms;
        return static_cast<std::uint32_t>(std::clamp<std::uint64_t>(msUntilMidnight, 1ULL, 86'400'000ULL));
    }
    case TimeGranularity::None:
    default:
        return kInfiniteWaitMs;
    }
}

/// 单个桌面组件的调度描述符。
struct WidgetScheduleEntry {
    TimeGranularity granularity = TimeGranularity::None;
    bool isUptime = false;
    bool clockFlipAnimating = false;
    std::uint32_t clockFlipRemainingMs = 0;
};

/// 桌面组件桥单轮事件循环的脏判定辅助：
/// 仅在显式脏标记、首次渲染、翻页动画中或内容指纹（含时间桶）发生变化时返回 true。
constexpr bool shouldRepaintWidget(
    bool explicitDirty,
    bool hasPaintedOnce,
    bool clockFlipAnimating,
    std::uint64_t currentRenderHash,
    std::uint64_t lastRenderHash) noexcept {
    return explicitDirty || !hasPaintedOnce || clockFlipAnimating || (currentRenderHash != lastRenderHash);
}

/// 计算桌面组件线程下一轮 MsgWaitForMultipleObjectsEx 的精确超时毫秒数。
/// - 无活跃组件或全部组件均为静态（TimeGranularity::None）且无翻页动画 -> 返回 kInfiniteWaitMs（INFINITE）
/// - 存在翻页动画（210ms 内）-> 返回精确帧间隔（min(16ms, remaining)）
/// - 存在秒/分/日时钟组件 -> 返回所有组件中最早的时间边界毫秒数
constexpr std::uint32_t computeDesktopWaitTimeoutMs(
    std::span<const WidgetScheduleEntry> widgets,
    const LocalClockTime& now) noexcept {
    std::uint32_t best = kInfiniteWaitMs;
    for (const auto& w : widgets) {
        if (w.clockFlipAnimating) {
            const std::uint32_t step = w.clockFlipRemainingMs == 0
                ? 16u
                : std::min<std::uint32_t>(16u, w.clockFlipRemainingMs);
            best = std::min(best, std::max<std::uint32_t>(1u, step));
            continue;
        }
        const std::uint32_t boundary = msUntilNextTimeBoundary(w.granularity, now, w.isUptime);
        if (boundary != kInfiniteWaitMs) {
            best = std::min(best, boundary);
        }
    }
    return best;
}

/// Live 玻璃背景被全屏/最大化窗口遮挡时的复查节拍（毫秒）。
inline constexpr std::uint32_t kOccludedLiveRecheckMs = 600u;
/// 存在时间驱动组件但无 Live 背景且被遮挡时的最小复查下界（毫秒），确保不短于自然调度下界。
inline constexpr std::uint32_t kOccludedTimedRecheckFloorMs = 2000u;

/// 判定当前轮次是否需要执行全量 EnumWindows 遮挡检测：
/// - 锁屏/电源挂起、关闭 pauseOnOccluded 或无可见组件时直接跳过；
/// - 既无玻璃材质组件也无 Live 实时背景需求时，跳过冗余全量 EnumWindows。
[[nodiscard]] constexpr bool shouldCheckOcclusion(
    bool pauseOnOccluded,
    bool hasVisibleWidgets,
    bool anyGlassWidget,
    bool liveModeRequested,
    bool sessionSuspended) noexcept {
    if (sessionSuspended || !pauseOnOccluded || !hasVisibleWidgets) {
        return false;
    }
    return anyGlassWidget || liveModeRequested;
}

struct DesktopEffectiveWaitInput {
    bool sessionSuspended = false;
    bool occludedSleep = false;
    bool anyGlassWidget = false;
    bool liveModeRequested = false;
    std::uint32_t liveIntervalMs = 33u;
    std::uint32_t liveRemainingMs = 33u;
};

/// 综合锁屏/电源挂起、遮挡休眠与 Live 背景需求计算桌面组件线程的最终等待超时：
/// - 锁屏或电源挂起态直接返回 kInfiniteWaitMs（0 周期唤醒）；
/// - 遮挡休眠态下：
///   * 若无玻璃 Live 动态刷新需求且全部组件均为静态（naturalWait == kInfiniteWaitMs），保持 kInfiniteWaitMs，不再反相降为 600ms；
///   * 若存在时钟等自然时间调度组件，返回 max(naturalWait, kOccludedTimedRecheckFloorMs)，绝不短于自然调度周期；
///   * 仅当存在活跃 Live 玻璃背景需求时，按 max(kOccludedLiveRecheckMs, liveIntervalMs) 复查遮挡解除。
[[nodiscard]] constexpr std::uint32_t computeEffectiveDesktopWaitTimeoutMs(
    std::span<const WidgetScheduleEntry> widgets,
    const LocalClockTime& now,
    const DesktopEffectiveWaitInput& in) noexcept {
    if (in.sessionSuspended) {
        return kInfiniteWaitMs;
    }

    const std::uint32_t naturalWait = computeDesktopWaitTimeoutMs(widgets, now);
    const bool liveDesired = in.anyGlassWidget && in.liveModeRequested;

    if (in.occludedSleep) {
        if (liveDesired) {
            return std::max<std::uint32_t>(kOccludedLiveRecheckMs, std::max<std::uint32_t>(16u, in.liveIntervalMs));
        }
        if (naturalWait == kInfiniteWaitMs) {
            return kInfiniteWaitMs;
        }
        return std::max<std::uint32_t>(naturalWait, kOccludedTimedRecheckFloorMs);
    }

    if (liveDesired) {
        return std::min<std::uint32_t>(naturalWait, std::max<std::uint32_t>(1u, in.liveRemainingMs));
    }
    return naturalWait;
}

} // namespace island::desktop_widget
