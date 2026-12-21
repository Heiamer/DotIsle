#pragma once
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <future>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include "activity.h"
#include "music.h"

namespace island {
class Media;
struct MediaPolicy;
int run(bool standalone) noexcept;
std::wstring environment(const wchar_t* key);

struct Handle {
    HANDLE value{};
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit Handle(HANDLE handle) : value(handle) {}
};

/// 解析十进制正整数 PID（拒绝空串、负号、非数字字符、0 与 uint32 溢出）。
inline std::optional<DWORD> parsePositivePid(std::wstring_view text) noexcept {
    if (text.empty()) return std::nullopt;
    uint64_t value = 0;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') return std::nullopt;
        value = value * 10u + static_cast<uint64_t>(ch - L'0');
        if (value > static_cast<uint64_t>((std::numeric_limits<DWORD>::max)())) return std::nullopt;
    }
    if (value == 0) return std::nullopt;
    return static_cast<DWORD>(value);
}

/// 从命令行参数数组中解析 `--restart-wait-pid <pid>` 或 `--restart-wait-pid=<pid>`。
inline std::optional<DWORD> parseRestartWaitPid(int argc, const wchar_t* const* argv) noexcept {
    if (!argv || argc <= 1) return std::nullopt;
    constexpr std::wstring_view kFlag = L"--restart-wait-pid";
    constexpr std::wstring_view kPrefix = L"--restart-wait-pid=";
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        std::wstring_view arg(argv[i]);
        if (arg == kFlag) {
            if (i + 1 < argc && argv[i + 1]) return parsePositivePid(argv[i + 1]);
            return std::nullopt;
        }
        if (arg.starts_with(kPrefix)) {
            return parsePositivePid(arg.substr(kPrefix.size()));
        }
    }
    return std::nullopt;
}

/// 构造带安全引号的重启命令行：`"exePath" --restart-wait-pid <pid>`。
inline std::wstring buildRestartCommandLine(std::wstring_view exePath, DWORD currentPid) {
    std::wstring cmd;
    cmd.reserve(exePath.size() + 40);
    cmd.push_back(L'"');
    for (wchar_t ch : exePath) {
        if (ch != L'"') cmd.push_back(ch);
    }
    cmd.push_back(L'"');
    if (currentPid != 0) {
        cmd += L" --restart-wait-pid ";
        cmd += std::to_wstring(currentPid);
    }
    return cmd;
}

/// 计算单实例唤醒事件名（生产实例使用 `Local\DotIsle.Island.Wake`，测试管道独立隔离）。
inline std::wstring instanceWakeEventName(std::wstring_view pipeName) {
    if (pipeName.starts_with(L"LyricIsland.Settings.test.")) {
        return L"Local\\DotIsle.Island.Wake." + std::wstring(pipeName);
    }
    return L"Local\\DotIsle.Island.Wake";
}

/// 统一判定媒体进度条拖动门控：连接真实媒体后端时必须严格校验 `live && live->canSeek`。
inline bool isMediaSeekAllowed(bool hasMediaBackend, const std::shared_ptr<const Playback>& live) noexcept {
    return !hasMediaBackend || (live && live->canSeek);
}

/// 统一过滤 Top / Taskbar / SideDock 三处音乐展开卡片命中结果。
inline Control filterMusicHit(
    Control hit,
    bool isMusicCard,
    bool hasMediaBackend,
    const std::shared_ptr<const Playback>& live,
    bool allowLike,
    bool allowCycle = false) noexcept {
    if (!isMusicCard || !hasMediaBackend) return hit;
    if (hit == Control::settings || hit == Control::translation || (allowCycle && hit == Control::cycle)) {
        return hit;
    }
    if (hit == Control::like && !allowLike) return Control::none;
    if (hit == Control::seek && !isMediaSeekAllowed(true, live)) return Control::none;
    if (hit != Control::surface && (!live || live->key.empty())) return Control::none;
    return hit;
}

/// 统一帧步进档位（Top / Taskbar / SideDock 共享）。
enum class PaceTier {
    Idle,
    Hz1,
    Hz30,
    Hz60,
    Hz120
};

/// 统一帧步进调度器：保证每次活跃调度都推进 `next > now`，静止时解除定时器，彻底消灭 `-1` (100ns) 忙等。
struct FramePacer {
    std::chrono::steady_clock::time_point next{};
    bool armed = false;
    uint64_t clampCount = 0;

    static constexpr std::chrono::nanoseconds intervalFor(PaceTier tier) noexcept {
        switch (tier) {
        case PaceTier::Hz120: return std::chrono::nanoseconds(8333333);
        case PaceTier::Hz60:  return std::chrono::nanoseconds(16666667);
        case PaceTier::Hz30:  return std::chrono::nanoseconds(33333333);
        case PaceTier::Hz1:   return std::chrono::seconds(1);
        case PaceTier::Idle:  return std::chrono::nanoseconds::zero();
        }
        return std::chrono::nanoseconds::zero();
    }

    bool due(std::chrono::steady_clock::time_point now) const noexcept {
        return !armed || now >= next;
    }

    void schedule(std::chrono::steady_clock::time_point now, PaceTier tier, bool forceReset = false) noexcept {
        const auto interval = intervalFor(tier);
        if (interval.count() <= 0) {
            armed = false;
            return;
        }
        if (!armed || forceReset || now >= next + interval) {
            next = now + interval;
        } else if (now >= next) {
            next += interval;
            if (next <= now) next = now + interval;
        } else if (next > now + interval) {
            next = now + interval;
        }
        armed = true;
    }

    void scheduleAt(std::chrono::steady_clock::time_point deadline) noexcept {
        next = deadline;
        armed = true;
    }

    void disarm() noexcept {
        armed = false;
    }

    /// 返回 `SetWaitableTimer` 相对时间（负 100ns 单位）；未装填返回 0。
    int64_t waitDue100ns(std::chrono::steady_clock::time_point now) noexcept {
        if (!armed) return 0;
        const auto remaining100ns = std::chrono::duration_cast<std::chrono::nanoseconds>(next - now).count() / 100;
        if (remaining100ns <= 0) {
            ++clampCount;
            return -1;
        }
        return -remaining100ns;
    }
};

/// 窗口坐标/尺寸/可见性去重守卫，避免空闲轮询重复触发 `SetWindowPos`。
struct WindowBoundsState {
    bool valid = false;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    bool visible = false;

    bool operator==(const WindowBoundsState&) const = default;
};

inline bool shouldApplyWindowPos(
    const WindowBoundsState& prev,
    int x,
    int y,
    int w,
    int h,
    bool visible,
    bool zOrderNeedsRaise = false) noexcept {
    if (zOrderNeedsRaise || !prev.valid) return true;
    return prev.x != x || prev.y != y || prev.w != w || prev.h != h || prev.visible != visible;
}

struct Settings {
    static constexpr UINT changed = WM_APP+51;
    static constexpr UINT previewMessage = WM_APP+52;
    static constexpr UINT deviceChanged = WM_APP+54;
    static constexpr UINT quickOpen = WM_APP+55, quickReady = WM_APP+56;
    struct QuickReply {
        unsigned request{};
        std::wstring token,message;
        bool saved = false;
    };
    std::atomic<std::shared_ptr<const QuickReply>> quickReply;
    struct Preview {
        unsigned mode{};
        float radius = 21, gap = 0;
        bool mini = false;
        std::optional<ProgressPreview> progress;
        std::shared_ptr<const Activity> layout;
        std::promise<std::wstring> image;
    };
    std::atomic<std::shared_ptr<Preview>> preview;
    struct Input {
        std::wstring command, id;
        double revision = 0;
    };
    std::mutex queueLock;
    std::deque<Input> inputs;
    Handle inputReady{nullptr};
    std::atomic<std::shared_ptr<const Activity>> activity;
    std::atomic<std::shared_ptr<const Activity>> bottom;
    std::atomic<bool> bottomVisible{}, manual{};
    std::atomic<bool> taskbarVisible{}, taskbarSuppressed{}, taskbarTopDock{};
    std::atomic<bool> restartRequested{};
    std::atomic<int> locks{-1};
    bool send(std::wstring command, std::wstring id = {}, double revision = 0);
    std::atomic<std::shared_ptr<const Playback>> live;
    std::shared_ptr<Media> media;
    std::wstring name, data;
    Handle mutex{nullptr}, wake{nullptr}, stop{nullptr}, instanceWake{nullptr};
    std::atomic<UINT64> frames{};
    std::atomic<UINT64> loopWakeups{}, timerClamps{}, taskbarFrames{}, sideDockFrames{};
    std::atomic<float> compactTarget{250}, compactWidth{250};
    std::atomic<unsigned> generation{}, tier{};
    std::atomic<bool> fullscreen{}, visible{}, playing{true};
    std::atomic<bool> locked{}, osdEnabled{true};
    std::atomic<std::shared_ptr<const MediaPolicy>> mediaPolicy;
    std::atomic<int> offset{};
    std::atomic<bool> alternate{}, liked{}, muted{};
    std::atomic<int> seconds{78};
    std::jthread worker;
    bool start(HWND window, bool standalone);
    ~Settings();
};
}
