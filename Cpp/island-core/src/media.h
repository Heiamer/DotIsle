#pragma once
#include "host.h"
#include <condition_variable>
#include <deque>
#include <mutex>

namespace island {
class Media {
public:
    static constexpr UINT changed = WM_APP + 1;
    std::atomic<std::shared_ptr<const Playback>> latest;
    void start(HWND window, const Settings& settings);
    void suspend(bool active);
    void cycleSession();
    uint64_t enqueue(Control control, const Playback& current, double seconds = 0);
    std::atomic<uint64_t> receipt{};
    std::atomic<int> lockedSessionSlot{-1};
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
    bool suspended = false;
    bool wakeRequested = false;
    std::jthread worker;
};
}
