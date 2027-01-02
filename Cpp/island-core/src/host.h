#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <mutex>
#include <deque>
#include <future>
#include <vector>
#include "activity.h"
#include "music.h"
#include "hotkey_engine.h"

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

struct Settings {
    static constexpr UINT changed = WM_APP+51;
    static constexpr UINT previewMessage = WM_APP+52;
    static constexpr UINT deviceChanged = WM_APP+54;
    static constexpr UINT quickOpen = WM_APP+55, quickReady = WM_APP+56;
    static constexpr UINT shelfDragStart = WM_APP+57;
    static constexpr UINT hotkeysChanged = WM_APP+59;
    static constexpr UINT clipboardDragStart = WM_APP+61;
    static constexpr UINT identifyMonitors = WM_APP+63;
    static constexpr UINT workbenchReady = WM_APP+64;
    struct HotkeyApplyRequest {
        hotkey_engine::HotkeyConfigMap config;
        std::string externalQuickHotkey;
        bool rollbackOnFailure = false;
        std::promise<hotkey_engine::HotkeyRegistrationReport> result;
        std::mutex applyMutex;
        std::atomic<bool> cancelled{false};
        std::atomic<bool> finished{false};
        uint64_t generation = 0;
    };
    mutable std::mutex hotkeyLock;
    hotkey_engine::HotkeyConfigMap desiredHotkeys = hotkey_engine::HotkeyConfigMap::defaults();
    std::string desiredQuickHotkey;
    hotkey_engine::HotkeyRegistrationReport hotkeyReport{};
    std::atomic<uint64_t> hotkeyReportRevision{0};
    std::atomic<uint64_t> hotkeyApplyGeneration{0};
    std::atomic<std::shared_ptr<HotkeyApplyRequest>> pendingHotkeyApply;
    std::atomic<std::shared_ptr<const std::vector<std::wstring>>> pendingShelfDrag;
    std::atomic<std::shared_ptr<const std::vector<std::wstring>>> pendingClipboardDrag;
    std::atomic<uint64_t> lastExternalForegroundHwnd{0};
    std::atomic<bool> clipboardEnabled{false};
    std::atomic<bool> fileShelfEnabled{true};
    struct QuickReply {
        unsigned request{};
        std::wstring token,message;
        bool saved = false;
    };
    std::atomic<std::shared_ptr<const QuickReply>> quickReply;
    std::atomic<std::shared_ptr<const QuickReply>> workbenchReply;
    std::atomic<std::shared_ptr<const QuickReply>> workbenchActionReply;
    struct Preview {
        unsigned mode{};
        float radius = 21, gap = 0;
        bool mini = false;
        bool motionStage = false, follow = false;
        float seconds = 0, width = 0, height = 0;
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
    std::atomic<int> locks{-1};
    bool send(std::wstring command, std::wstring id = {}, double revision = 0);
    std::atomic<std::shared_ptr<const Playback>> live;
    std::shared_ptr<Media> media;
    std::wstring name, data;
    Handle mutex{nullptr}, wake{nullptr}, stop{nullptr}, activateEvent{nullptr}, activateAckEvent{nullptr};
    std::atomic<UINT64> frames{};
    std::atomic<float> compactTarget{250}, compactWidth{250};
    std::atomic<unsigned> generation{}, tier{};
    std::atomic<bool> fullscreen{}, fullscreenSuppressed{}, visible{}, playing{true};
    std::atomic<bool> rendererLoaded{}, residentIdle{};
    std::atomic<std::uint64_t> fullscreenTriggerWindow{0}, fullscreenTriggerMonitor{0};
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
