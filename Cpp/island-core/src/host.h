#pragma once
#include <windows.h>
#include <atomic>
#include <string>
#include <thread>
#include <mutex>
#include <deque>
#include <future>
#include "activity.h"
#include "handles.h"
#include "music.h"
#include "clipboard.h"
#include "clipboard_win32.h"
#include "multi_monitor.h"

namespace island {
class Media;
struct MediaPolicy;
int run(bool standalone) noexcept;
std::wstring environment(const wchar_t* key);

struct Settings {
    static constexpr UINT changed = WM_APP + 51;
    static constexpr UINT previewMessage = WM_APP + 52;
    static constexpr UINT deviceChanged = WM_APP + 54;
    static constexpr UINT quickOpen = WM_APP + 55, quickReady = WM_APP + 56;
    static constexpr UINT clipboardSummon = WM_APP + 57, clipboardWrite = WM_APP + 58;
    static constexpr UINT renderReset = WM_APP + 59;
    std::mutex clipboardLock;
    std::deque<CapturedClipboard> clipboardCaptured;
    std::atomic<std::shared_ptr<const ClipboardEntry>> clipboardPendingWrite;
    std::atomic<bool> clipboardPendingAutoPaste{false};
    std::atomic<DWORD> clipboardIgnoreSeq{0};
    std::atomic<bool> clipboardCaptureEnabled{true};
    std::atomic<bool> clipboardCapturePaused{false};
    struct QuickReply {
        unsigned request{};
        std::wstring token, message;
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
        std::vector<std::wstring> paths;
    };
    std::mutex queueLock;
    std::deque<Input> inputs;
    UniqueHandle inputReady, telemetryReady, aiSessionReady;
    std::atomic<std::shared_ptr<const Activity>> activity;
    std::atomic<std::shared_ptr<const Activity>> bottom;
    std::atomic<bool> bottomVisible{}, manual{};
    std::atomic<bool> taskbarVisible{}, taskbarSuppressed{}, taskbarTopDock{};
    std::atomic<int> locks{-1};
    bool send(std::wstring command, std::wstring id = {}, double revision = 0);
    bool sendPaths(std::wstring command, std::vector<std::wstring> paths, std::wstring id = {}, double revision = 0);
    std::atomic<std::shared_ptr<const Playback>> live;
    std::shared_ptr<Media> media;
    std::wstring name, data;
    UniqueHandle mutex, wake, stop;
    std::atomic<UINT64> frames{};
    std::atomic<float> compactTarget{250}, compactWidth{250};
    std::atomic<unsigned> generation{}, tier{};
    std::atomic<bool> fullscreen{}, visible{}, playing{true};
    std::atomic<HMONITOR> fullscreenMonitor{nullptr};
    std::atomic<bool> locked{}, osdEnabled{true};
    std::atomic<bool> alertAutoDismiss{true}, alertPaused{};
    std::atomic<double> alertTimingMultiplier{1.0};
    std::atomic<std::shared_ptr<const MediaPolicy>> mediaPolicy;
    std::atomic<std::shared_ptr<const multi_monitor::MonitorIslandPlan>> multiMonitorPlan;
    std::atomic<int> offset{};
    std::atomic<bool> alternate{}, liked{}, muted{};
    std::atomic<int> seconds{78};
    std::atomic<bool> restartRequested{false};
    std::atomic<bool> alreadyRunningWoken{false};
    std::jthread worker;
    bool start(HWND window, bool standalone);
    ~Settings();
};
} // namespace island
