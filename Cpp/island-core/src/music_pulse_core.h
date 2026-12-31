#pragma once

// 纯 C++23 音乐音波/光晕采样可见性门控、WASAPI 音频源预解析、
// 设备失效退避重建状态机与电平包络平滑核心（零 Win32/COM 依赖，支持跨平台 CTest）。

#include <algorithm>
#include <array>
#include <cstdint>
#include <cwctype>
#include <span>
#include <string>
#include <string_view>

namespace island::music_pulse {

/// WASAPI 音频设备失效错误码（对应 AUDCLNT_E_DEVICE_INVALIDATED = 0x88890004）。
inline constexpr std::int32_t kHrDeviceInvalidated = static_cast<std::int32_t>(0x88890004u);

/// 设备切换或全部计量器失效后的防抖重建退避间隔（毫秒）。
inline constexpr std::int64_t kDeviceInvalidatedDebounceMs = 150;
/// 未找到任何计量器时的重试间隔（毫秒）。
inline constexpr std::int64_t kEmptyMetersRefreshMs = 1000;
/// 稳态下周期刷新计量器的间隔（毫秒）。
inline constexpr std::int64_t kSteadyMetersRefreshMs = 3000;
/// 采样线程异常或 COM 初始化失败后的最短重启退避（毫秒）。
inline constexpr std::int64_t kWorkerRestartCooldownMs = 1000;

/// 判定当前帧是否需要唤醒 40Hz WASAPI 音频采样线程的完整输入。
struct VisibilityInput {
    bool mediaAvailable = false;
    bool cardEnabled = false;
    bool manualHidden = false;
    bool sessionPaused = false;
    bool fullscreenSuppressed = false;
    bool playing = false;
    bool hasLiveTrackKey = false;
    bool animationEnabled = false;
    bool reducedMotion = false;
    bool isMusicCardOrDualMusic = false;
    bool miniMode = false;
    bool hiddenStrip = false;
    bool stopMediaAnimation = false;
    bool secondaryMusicVisible = false;
    bool taskbarMusicVisible = false;
    bool taskbarEnabled = false;
    bool sideDockActive = false;
    bool sideMusicVisible = false;
};

/// 仅当屏幕上存在可见音波条或律动光晕时返回 true；
/// 迷你态、靠边隐藏态、空闲省电停动画态、任务栏收起态或全屏避让（且无副屏/任务栏/侧边可见音波）返回 false，
/// 促使采样线程立即释放 WASAPI 计量器并进入零功耗休眠。
inline bool shouldSampleMusicPulse(const VisibilityInput& in) noexcept {
    if (!in.mediaAvailable || !in.cardEnabled || in.manualHidden || in.sessionPaused) {
        return false;
    }
    if (!in.playing || !in.hasLiveTrackKey || !in.animationEnabled || in.reducedMotion) {
        return false;
    }
    if (!in.isMusicCardOrDualMusic || in.stopMediaAnimation) {
        return false;
    }
    const bool mainIslandVisible = !in.fullscreenSuppressed && !in.miniMode && !in.hiddenStrip &&
        !in.taskbarEnabled && !in.sideDockActive;
    return mainIslandVisible || in.secondaryMusicVisible || in.taskbarMusicVisible || in.sideMusicVisible;
}

/// 判断音频源是否应直接短路绑定系统默认渲染端点，跳过全量进程与会话枚举。
inline bool shouldShortCircuitDefaultEndpoint(std::wstring_view source) noexcept {
    while (!source.empty() && std::iswspace(source.front())) source.remove_prefix(1);
    while (!source.empty() && std::iswspace(source.back())) source.remove_suffix(1);
    return source.empty() || source == L"*";
}

/// 预解析后的音频源匹配目标（在 visitAudioMeters 外部构造一次，避免内层循环重复路径解析）。
struct ParsedAudioSourceTarget {
    bool isWildcardOrEmpty = false;
    bool isCloudMusic = false;
    bool matchByExe = false;
    std::wstring exeLower;
    std::wstring rawLower;
};

inline std::wstring toLowerWideAsciiAndUnicode(std::wstring_view input) {
    std::wstring out(input);
    for (auto& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return out;
}

/// 从完整路径或文件名中零分配提取基名视图（同时支持 '/' 与 '\\'）。
inline std::wstring_view extractFileNameView(std::wstring_view path) noexcept {
    const std::size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos) {
        path.remove_prefix(slash + 1);
    }
    return path;
}

/// 预解析音频源字符串：识别通配/空源、网易云音乐及 .exe 进程目标。
inline ParsedAudioSourceTarget parseAudioSourceTarget(std::wstring_view source) {
    ParsedAudioSourceTarget target{};
    while (!source.empty() && std::iswspace(source.front())) source.remove_prefix(1);
    while (!source.empty() && std::iswspace(source.back())) source.remove_suffix(1);

    if (source.empty() || source == L"*") {
        target.isWildcardOrEmpty = true;
        return target;
    }

    target.rawLower = toLowerWideAsciiAndUnicode(source);
    if (target.rawLower.find(L"cloudmusic") != std::wstring::npos) {
        target.isCloudMusic = true;
        target.matchByExe = true;
        target.exeLower = L"cloudmusic.exe";
        return target;
    }

    const std::wstring_view baseName = extractFileNameView(target.rawLower);
    if (baseName.size() > 4 && baseName.ends_with(L".exe")) {
        target.matchByExe = true;
        target.exeLower = std::wstring(baseName);
    }
    return target;
}

/// 使用预解析目标快速匹配小写进程可执行文件名。
inline bool matchesParsedAudioSourceExe(const ParsedAudioSourceTarget& target,
                                        std::wstring_view procExeLower) noexcept {
    if (!target.matchByExe || procExeLower.empty()) return false;
    return procExeLower == target.exeLower;
}

/// 单次 GetPeakValue 轮询样本（HRESULT 与峰值）。
struct PeakSampleResult {
    std::int32_t hr = 0;
    float value = 0.0f;
};

/// 一轮多计量器峰值读取的汇总结果。
struct PeakPollOutcome {
    float peak = 0.0f;
    std::size_t succeededCount = 0;
    bool deviceInvalidated = false;
    bool allFailed = false;
};

/// 汇总本轮所有 IAudioMeterInformation::GetPeakValue 调用结果。
inline PeakPollOutcome evaluatePeakPoll(std::span<const PeakSampleResult> samples) noexcept {
    PeakPollOutcome out{};
    for (const auto& s : samples) {
        if (s.hr >= 0) {
            ++out.succeededCount;
            if (s.value > out.peak) {
                out.peak = s.value;
            }
        } else if (s.hr == kHrDeviceInvalidated) {
            out.deviceInvalidated = true;
        }
    }
    out.allFailed = !samples.empty() && out.succeededCount == 0;
    return out;
}

/// 设备失效或计量器读数异常后的重建决策。
struct MeterRefreshAction {
    bool clearMeters = false;
    bool resetEnumerator = false;
    std::int64_t nextRefreshDelayMs = kSteadyMetersRefreshMs;
};

/// 判定本轮采样后是否立即清空计量器并进入 150ms 防抖退避重建。
inline MeterRefreshAction decidePostPollRefresh(const PeakPollOutcome& outcome,
                                                bool hadMeters) noexcept {
    MeterRefreshAction action{};
    if (hadMeters && (outcome.deviceInvalidated || outcome.allFailed)) {
        action.clearMeters = true;
        action.resetEnumerator = outcome.deviceInvalidated;
        action.nextRefreshDelayMs = kDeviceInvalidatedDebounceMs;
        return action;
    }
    action.nextRefreshDelayMs = hadMeters ? kSteadyMetersRefreshMs : kEmptyMetersRefreshMs;
    return action;
}

/// 活跃采样周期（40Hz = 25ms）。
inline constexpr std::int64_t kActiveSampleIntervalMs = 25;

/// 计算采样线程下一次 wait_for 的等待毫秒数：
/// 有计量器时按 25ms（40Hz）采样；无计量器时直接按刷新退避间隔休眠（150ms 设备重建或 1000ms 空源重试），避免 40Hz 空醒。
inline std::int64_t computeSampleWaitMs(bool hasMeters, std::int64_t nextRefreshDelayMs) noexcept {
    if (hasMeters) {
        return kActiveSampleIntervalMs;
    }
    return std::clamp(nextRefreshDelayMs, kDeviceInvalidatedDebounceMs, kEmptyMetersRefreshMs);
}

/// 5 柱音波包络平滑、自适应动态范围（AGC）、衰减与静音归零滤波器。
class PulseEnvelopeFilter {
public:
    void reset() noexcept {
        baseline_ = 0.0f;
        envelope_ = 0.0f;
        crest_ = 0.003f;
        history_.fill(0.0f);
    }

    /// 输入当前采样帧的 WASAPI 峰值，输出 5 根音波柱高度 [0, 1]。
    std::array<float, 5> step(float rawPeak) noexcept {
        // 随歌曲响度调整动态范围，保留轻声起音和真正的静音。
        const float level = std::clamp(rawPeak - 0.0001f, 0.0f, 1.0f);
        crest_ = std::max({0.003f, level, crest_ * 0.975f});
        baseline_ += (level - baseline_) * 0.075f;
        const float attack = std::max(0.0f, level - baseline_);
        const float target = std::min(1.0f, (0.62f * level + 1.4f * attack) / crest_);
        envelope_ += (target - envelope_) * (target > envelope_ ? 0.92f : 0.42f);
        std::shift_right(history_.begin(), history_.end(), 1);
        history_.front() = envelope_ < 0.005f ? 0.0f : envelope_;
        // 中间柱显示最新峰值，两侧展示最近 150 毫秒内的不同采样。
        return {history_[5], history_[2], history_[0], history_[1], history_[6]};
    }

    float baseline() const noexcept { return baseline_; }
    float envelope() const noexcept { return envelope_; }
    float crest() const noexcept { return crest_; }

private:
    float baseline_ = 0.0f;
    float envelope_ = 0.0f;
    float crest_ = 0.003f;
    std::array<float, 7> history_{};
};

/// 计算音乐律动模式（Rhythm）下纤薄柔光的脉冲强度乘数（与 renderer.cpp 保持完全一致）。
inline float computeRhythmGlowPulse(const std::array<float, 5>& levels) noexcept {
    const float peak = std::clamp(*std::max_element(levels.begin(), levels.end()), 0.0f, 1.0f);
    return 0.26f + 0.74f * peak;
}

} // namespace island::music_pulse
