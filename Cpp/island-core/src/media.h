#pragma once
#include "host.h"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace island {
class MusicPulse {
public:
    std::array<float, 5> sample(std::wstring_view source);

private:
    void poll(std::stop_token stop);
    std::wstring source;
    std::mutex mutex;
    std::condition_variable_any signal;
    std::array<float, 5> levels{};
    bool workerRunning = false;
    std::chrono::steady_clock::time_point retryAfter{};
    std::jthread worker;
};

class Media {
public:
    static constexpr UINT changed = WM_APP + 1;
    std::atomic<std::shared_ptr<const Playback>> latest;
    void start(HWND window, const Settings& settings);
    void suspend(bool active);
    void cycleSession();
    void selectSessionByKey(std::wstring key);
    void setSessionLocked(bool locked);
    void toggleSessionLock();
    uint64_t enqueue(Control control, const Playback& current, double seconds = 0);
    std::atomic<uint64_t> receipt{};
private:
    struct Command {
        uint64_t id;
        Control control;
        std::wstring key;
        double seconds;
    };
    void poll(std::stop_token stop, HWND window, const Settings& settings);
    void notifyWake();
    uint64_t sequence{};
    std::mutex mutex;
    std::condition_variable_any signal;
    std::deque<Command> commands;
    bool pendingCycleSession = false;
    std::optional<std::wstring> pendingSelectSessionKey;
    std::optional<bool> pendingSetSessionLock;
    bool pendingToggleSessionLock = false;
    bool suspended = false;
    bool wakeRequested = false;
    std::jthread worker;
};
}
