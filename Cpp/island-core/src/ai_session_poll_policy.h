#pragma once

// 纯 C++23 AI 会话后台轮询待机门控与空扫指数退避策略核（零 Win32 依赖）。
// 职责：
// 1. 禁用态或待机挂起态（锁屏 / 全屏抑制 / 手动隐藏 / 灵动岛禁用）返回零周期唤醒（indefiniteWait = true）；
// 2. 活跃态且检测到真实匹配 AI 进程或收到 Hook / 配置变更事件时维持 1500ms 实时探测；
// 3. 连续空探测无匹配进程时按确定性指数阶梯退避（1500 -> 3000 -> 6000 -> 12000 -> 15000ms），绝不伪造活跃状态。

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace island::ai_session {

inline constexpr std::uint32_t kAiSessionActivePollMs = 1500u;
inline constexpr std::uint32_t kAiSessionMaxBackoffPollMs = 15000u;
inline constexpr std::array<std::uint32_t, 5> kAiSessionBackoffLadderMs{
    1500u,
    3000u,
    6000u,
    12000u,
    kAiSessionMaxBackoffPollMs,
};

struct PollScheduleInput {
    bool enabled = false;
    bool suspended = false;
    bool hasActiveOrMatchedProcess = false;
    std::uint32_t consecutiveEmptyProbes = 0;
    bool hookEventPending = false;
};

struct PollScheduleDecision {
    bool shouldPoll = false;
    bool indefiniteWait = true;
    std::uint32_t nextWaitMs = 0;
};

/// 根据本轮真实探测结果更新连续空探测计数。
[[nodiscard]] constexpr std::uint32_t nextConsecutiveEmptyProbes(
    std::uint32_t currentEmptyProbes,
    bool hasActiveOrMatchedProcess,
    bool hookEventPending) noexcept {
    if (hasActiveOrMatchedProcess || hookEventPending) {
        return 0u;
    }
    if (currentEmptyProbes == std::numeric_limits<std::uint32_t>::max()) {
        return currentEmptyProbes;
    }
    return currentEmptyProbes + 1u;
}

/// 计算 AI 会话后台线程本轮是否应执行探测以及下一次等待策略。
[[nodiscard]] constexpr PollScheduleDecision evaluatePollSchedule(
    const PollScheduleInput& in) noexcept {
    PollScheduleDecision decision{};
    if (!in.enabled || in.suspended) {
        decision.shouldPoll = false;
        decision.indefiniteWait = true;
        decision.nextWaitMs = 0u;
        return decision;
    }

    decision.shouldPoll = true;
    decision.indefiniteWait = false;
    if (in.hasActiveOrMatchedProcess || in.hookEventPending || in.consecutiveEmptyProbes == 0u) {
        decision.nextWaitMs = kAiSessionActivePollMs;
        return decision;
    }

    const std::size_t idx = in.consecutiveEmptyProbes < kAiSessionBackoffLadderMs.size()
        ? static_cast<std::size_t>(in.consecutiveEmptyProbes)
        : (kAiSessionBackoffLadderMs.size() - 1u);
    decision.nextWaitMs = kAiSessionBackoffLadderMs[idx];
    return decision;
}

} // namespace island::ai_session
