#pragma once

// 纯 C++23 专注计时器重启恢复状态机、阶段切换防丢失队列与提示音路由核心
// （零 Win32/WinRT 依赖，支持 Linux ASan/UBSan 与 Windows MSVC 双端单测）。

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace island::focus_timer {

inline constexpr int64_t kMaxRecoveryElapsedMs = 30LL * 24LL * 60LL * 60LL * 1000LL; // 30 天上限，防止异常时钟漂移溢出

enum class TimerMode {
    Countdown,
    Pomodoro,
    Stopwatch,
    Workflow,
};

struct TimerPersistedState {
    TimerMode mode = TimerMode::Countdown;
    bool running = false;
    bool finished = false;
    bool workflowWaiting = false;
    double elapsedMs = 0.0;
    double durationSec = 300.0;  // countdown
    double focusSec = 1500.0;    // pomodoro focus
    double restSec = 300.0;      // pomodoro rest
    bool isRestPhase = false;    // pomodoro phase
    unsigned round = 1;          // pomodoro current round (1..rounds)
    unsigned rounds = 4;         // pomodoro total rounds
    double workflowStageSec = 60.0;
    double revision = 1.0;
    bool hasDeadlineEpochMs = false;
    int64_t deadlineEpochMs = 0;
    bool hasLastSavedEpochMs = false;
    int64_t lastSavedEpochMs = 0;
    std::wstring pauseReason;
};

struct TimerRecoveryOutcome {
    bool modified = false;
    bool stillRunning = false;
    bool transitionOccurred = false;
    unsigned phasesSettled = 0;
};

inline double currentPhaseLimitMs(const TimerPersistedState& st) noexcept {
    switch (st.mode) {
        case TimerMode::Workflow:
            return std::max(1000.0, st.workflowStageSec * 1000.0);
        case TimerMode::Pomodoro:
            return std::max(1000.0, (st.isRestPhase ? st.restSec : st.focusSec) * 1000.0);
        case TimerMode::Countdown:
            return std::max(1000.0, st.durationSec * 1000.0);
        case TimerMode::Stopwatch:
        default:
            return 0.0;
    }
}

/// 根据当前运行态计算应持久化的截止时间戳（毫秒级 Unix Epoch）。
/// 暂停或已完成或正向计时器无截止时间，返回 0。
inline int64_t computeDeadlineEpochMs(const TimerPersistedState& st, int64_t nowEpochMs) noexcept {
    if (!st.running || st.finished || st.mode == TimerMode::Stopwatch || nowEpochMs <= 0) {
        return 0;
    }
    const double limitMs = currentPhaseLimitMs(st);
    const double remainMs = std::max(0.0, limitMs - st.elapsedMs);
    return nowEpochMs + static_cast<int64_t>(std::llround(remainMs));
}

/// 应用重启加载持久化计时器时，依据截止时间戳 / 上次落盘时间戳恢复真实运行态：
/// - 未到期：保持 running=true，按剩余时间准确还原 elapsedMs，不强行置为暂停；
/// - 重启期间已到期：如实结算到期阶段（含番茄钟跨多阶段/全部完成、流程进入 waiting、倒计时标记 finished），绝不伪造未到期；
/// - 缺少时间戳的旧版历史记录：安全回退为暂停态，避免凭空编造时间。
inline TimerRecoveryOutcome recoverTimerOnLoad(TimerPersistedState& st, int64_t nowEpochMs) noexcept {
    TimerRecoveryOutcome out;
    if (!st.running || st.finished) {
        out.stillRunning = false;
        return out;
    }

    if (st.mode == TimerMode::Stopwatch) {
        if (!st.hasLastSavedEpochMs || st.lastSavedEpochMs <= 0 || nowEpochMs <= 0) {
            st.running = false;
            st.pauseReason = L"manual";
            st.hasDeadlineEpochMs = false;
            st.deadlineEpochMs = 0;
            out.modified = true;
            out.stillRunning = false;
            return out;
        }
        int64_t deltaMs = 0;
        if (nowEpochMs > st.lastSavedEpochMs) {
            deltaMs = std::min<int64_t>(nowEpochMs - st.lastSavedEpochMs, kMaxRecoveryElapsedMs);
        }
        if (deltaMs > 0) {
            st.elapsedMs = std::floor(st.elapsedMs + static_cast<double>(deltaMs));
            out.modified = true;
        }
        st.lastSavedEpochMs = nowEpochMs;
        st.pauseReason.clear();
        out.stillRunning = true;
        return out;
    }

    // 有界计时器（Countdown / Pomodoro / Workflow）
    int64_t deadlineMs = 0;
    if (st.hasDeadlineEpochMs && st.deadlineEpochMs > 0) {
        deadlineMs = st.deadlineEpochMs;
    } else if (st.hasLastSavedEpochMs && st.lastSavedEpochMs > 0) {
        const double limitMs = currentPhaseLimitMs(st);
        const double remainMs = std::max(0.0, limitMs - st.elapsedMs);
        deadlineMs = st.lastSavedEpochMs + static_cast<int64_t>(std::llround(remainMs));
    } else {
        // 旧版未记录时间戳：安全回退为手动暂停
        st.running = false;
        st.pauseReason = L"manual";
        st.hasDeadlineEpochMs = false;
        st.deadlineEpochMs = 0;
        out.modified = true;
        out.stillRunning = false;
        return out;
    }

    if (nowEpochMs <= 0) {
        out.stillRunning = true;
        return out;
    }

    const double limitMs = currentPhaseLimitMs(st);
    const int64_t remainingMs = deadlineMs - nowEpochMs;

    if (remainingMs > 0) {
        // 仍未到期：按截止时间戳恢复准确已用时长，并防止时钟回拨导致 elapsedMs 倒退或小于 0
        const double targetElapsed = std::clamp(limitMs - static_cast<double>(remainingMs), 0.0, limitMs);
        const double floored = std::floor(targetElapsed);
        if (floored != st.elapsedMs) {
            st.elapsedMs = floored;
            out.modified = true;
        }
        st.running = true;
        st.pauseReason.clear();
        st.hasDeadlineEpochMs = true;
        st.deadlineEpochMs = deadlineMs;
        st.hasLastSavedEpochMs = true;
        st.lastSavedEpochMs = nowEpochMs;
        out.stillRunning = true;
        return out;
    }

    // 重启期间已到期：如实结算当前阶段（番茄钟支持按超期时长连续推进后续阶段直至未到期或全部完成）
    double overdueMs = static_cast<double>(-remainingMs);
    if (overdueMs > static_cast<double>(kMaxRecoveryElapsedMs)) {
        overdueMs = static_cast<double>(kMaxRecoveryElapsedMs);
    }

    if (st.mode == TimerMode::Countdown) {
        st.elapsedMs = limitMs;
        st.running = false;
        st.finished = true;
        st.pauseReason.clear();
        st.hasDeadlineEpochMs = false;
        st.deadlineEpochMs = 0;
        st.hasLastSavedEpochMs = false;
        st.lastSavedEpochMs = 0;
        st.revision += 1.0;
        out.modified = true;
        out.stillRunning = false;
        out.transitionOccurred = true;
        out.phasesSettled = 1;
        return out;
    }

    if (st.mode == TimerMode::Workflow) {
        st.elapsedMs = limitMs;
        st.running = false;
        st.workflowWaiting = true;
        st.pauseReason.clear();
        st.hasDeadlineEpochMs = false;
        st.deadlineEpochMs = 0;
        st.hasLastSavedEpochMs = false;
        st.lastSavedEpochMs = 0;
        st.revision += 1.0;
        out.modified = true;
        out.stillRunning = false;
        out.transitionOccurred = true;
        out.phasesSettled = 1;
        return out;
    }

    // Pomodoro：按真实超期时间逐阶段结算
    constexpr unsigned kMaxSteps = 64; // 最多 16 轮 * 2 阶段 = 32 步
    unsigned steps = 0;
    while (steps < kMaxSteps) {
        ++steps;
        ++out.phasesSettled;
        out.transitionOccurred = true;
        out.modified = true;
        st.revision += 1.0;

        if (st.isRestPhase || st.round < st.rounds) {
            const bool wasRest = st.isRestPhase;
            st.isRestPhase = !wasRest;
            if (wasRest) {
                ++st.round;
            }
            const double nextLimit = currentPhaseLimitMs(st);
            if (overdueMs < nextLimit) {
                st.elapsedMs = std::floor(overdueMs);
                st.running = true;
                st.finished = false;
                st.pauseReason.clear();
                st.hasDeadlineEpochMs = true;
                st.deadlineEpochMs = nowEpochMs + static_cast<int64_t>(std::llround(nextLimit - st.elapsedMs));
                st.hasLastSavedEpochMs = true;
                st.lastSavedEpochMs = nowEpochMs;
                out.stillRunning = true;
                return out;
            }
            overdueMs -= nextLimit;
        } else {
            // 最后一轮专注结束，全部完成
            st.elapsedMs = currentPhaseLimitMs(st);
            st.running = false;
            st.finished = true;
            st.pauseReason.clear();
            st.hasDeadlineEpochMs = false;
            st.deadlineEpochMs = 0;
            st.hasLastSavedEpochMs = false;
            st.lastSavedEpochMs = 0;
            out.stillRunning = false;
            return out;
        }
    }

    st.running = false;
    st.finished = true;
    st.hasDeadlineEpochMs = false;
    st.deadlineEpochMs = 0;
    out.stillRunning = false;
    return out;
}

/// 提示音类别路由：确保计时器阶段切换拥有独立 "Timer" 类别，不再混入 Todo 类别。
inline constexpr std::wstring_view soundCategoryForKind(std::wstring_view kind) noexcept {
    if (kind == L"device") return L"Device";
    if (kind == L"notice") return L"Notification";
    if (kind == L"timer") return L"Timer";
    return L"Todo";
}

/// 全屏/通知占位期间防丢失的阶段切换队列（按 id 合并去重，保持 FIFO 顺序，上限 kMaxItems）。
template <typename CardT>
class PhaseTransitionQueue {
public:
    static constexpr size_t kMaxItems = 16;

    void enqueue(const CardT& card) {
        for (auto& existing : queue_) {
            if (existing.id == card.id) {
                existing = card;
                return;
            }
        }
        if (queue_.size() >= kMaxItems) {
            queue_.pop_front();
        }
        queue_.push_back(card);
    }

    void enqueueBatch(const std::vector<CardT>& cards) {
        for (const auto& c : cards) {
            enqueue(c);
        }
    }

    bool empty() const noexcept { return queue_.empty(); }
    size_t size() const noexcept { return queue_.size(); }
    void clear() noexcept { queue_.clear(); }

    /// 若当前允许弹出且无通知占位，则取出一条阶段切换事件（优先匹配 preferredId）。
    bool popReady(bool allowAlerts, bool noticeBusy, std::wstring_view preferredId, CardT& outCard) {
        if (!allowAlerts || noticeBusy || queue_.empty()) {
            return false;
        }
        auto it = queue_.begin();
        if (!preferredId.empty()) {
            for (auto cur = queue_.begin(); cur != queue_.end(); ++cur) {
                if (cur->id == preferredId) {
                    it = cur;
                    break;
                }
            }
        }
        outCard = std::move(*it);
        queue_.erase(it);
        return true;
    }

private:
    std::deque<CardT> queue_;
};

} // namespace island::focus_timer
