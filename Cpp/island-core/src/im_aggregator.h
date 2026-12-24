#pragma once

#include "wechat4_logic.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace island::im {

enum class ImPlatform : uint8_t {
    Unknown = 0,
    WeChat,
    QQ,
    Discord,
    Telegram,
    DingTalk,
    Feishu,
    WeCom,
};

enum class UiaStatus : uint8_t {
    Ok = 0,
    Disabled,
    Unavailable,
    Timeout,
    Empty,
    AccessDenied,
    WindowMinimized,
    Throttled,
    InvalidPayload,
};

enum class BodySource : uint8_t {
    None = 0,
    Toast,
    Uia,
};

struct ImConfig {
    bool enabled = true;
    bool uiaReadBody = true;
    bool wechat = false;
    bool qq = true;
    bool discord = true;
    bool telegram = true;
    bool dingtalk = true;
    bool feishu = true;
    bool wecom = true;
    int dedupeWindowSeconds = 8;
    int uiaTimeoutMs = 350;
    int uiaThrottleMs = 1200;
    int maxConversations = 24;

    bool isPlatformEnabled(ImPlatform platform) const noexcept;
    void setPlatformEnabled(ImPlatform platform, bool value) noexcept;
    bool needsActiveWindowPolling() const noexcept;
    void normalize() noexcept;
};

struct ImRawEvent {
    ImPlatform platform = ImPlatform::Unknown;
    std::wstring appId;
    std::wstring appName;
    std::wstring sender;
    std::wstring windowTitle;
    std::wstring toastTitle;
    std::wstring toastBody;
    int64_t timestampMs = 0; // Must be a real positive Unix epoch timestamp in ms
    uintptr_t windowHandle = 0;
    std::wstring sessionKey;
    uint32_t observedUnread = 0;
    uint32_t observedUnreadDelta = 0;
};

struct UiaProbeRequest {
    ImPlatform platform = ImPlatform::Unknown;
    std::wstring conversationId;
    std::wstring appId;
    std::wstring windowTitle;
    uintptr_t windowHandle = 0;
    int timeoutMs = 350;
    uint64_t generation = 0;
};

struct UiaProbeResult {
    struct ObservedSessionState {
        std::wstring sessionKey;
        std::wstring sender;
        std::wstring body;
        uint32_t unreadCount = 0;
    };

    UiaStatus status = UiaStatus::Unavailable;
    std::wstring sender;
    std::wstring body;
    std::wstring sessionKey;
    std::wstring reason;
    bool hasVerifiedBody = false;
    bool suppressed = false;
    uint32_t unreadCount = 0;
    bool hasSessionSnapshot = false;
    std::vector<ObservedSessionState> observedSessions;
};

struct ImConversation {
    std::wstring id;
    ImPlatform platform = ImPlatform::Unknown;
    std::wstring platformKey;
    std::wstring platformName;
    std::wstring sender;
    std::wstring body;
    std::wstring sessionKey;
    BodySource bodySource = BodySource::None;
    UiaStatus uiaStatus = UiaStatus::Disabled;
    std::wstring uiaReason;
    int unreadCount = 0;
    int64_t lastTimestampMs = 0;
    std::wstring appId;
    uintptr_t windowHandle = 0;
    bool canFocus = false;
    bool pendingFlashVerification = false;
    bool flashCreatedPlaceholder = false;
    int pendingFlashCount = 0;
    int fallbackFlashCount = 0;
    std::vector<uint64_t> pendingFlashGenerations;
    uint64_t lastDeliveredUiaGeneration = 0;
    uint64_t generation = 0;
    uint32_t lastObservedUiaUnread = 0;
    uint32_t pendingLocalUnread = 0;
};

struct IngestResult {
    bool accepted = false;
    bool deduplicated = false;
    bool shouldPopup = false;
    bool shouldProbeUia = false;
    std::wstring conversationId;
    uint64_t generation = 0;
    std::wstring rejectReason;
};

struct FocusResult {
    bool success = false;
    std::wstring message;
};

struct ImSnapshot {
    ImConfig config;
    int totalUnread = 0;
    UiaStatus uiaLastStatus = UiaStatus::Disabled;
    std::wstring uiaLastReason;
    std::vector<ImConversation> conversations;
};

struct ActiveImWindow {
    ImPlatform platform = ImPlatform::Unknown;
    uintptr_t windowHandle = 0;
    std::wstring title;
};

using UiaProbeFn = std::function<UiaProbeResult(const UiaProbeRequest&)>;
using WindowFocusFn = std::function<FocusResult(uintptr_t windowHandle, std::wstring_view appId, ImPlatform platform)>;
using ActiveWindowScannerFn = std::function<std::vector<ActiveImWindow>(const ImConfig&)>;

// Platform helpers
ImPlatform identifyPlatform(std::wstring_view exeOrAppId, std::wstring_view displayName = {});
std::wstring_view platformKey(ImPlatform platform) noexcept;
std::wstring_view platformDisplayName(ImPlatform platform) noexcept;
std::wstring_view platformLegacySettingKey(ImPlatform platform) noexcept;
ImPlatform parsePlatformKey(std::wstring_view key) noexcept;
bool platformUsesTaskbarFlash(ImPlatform platform) noexcept;
bool isFlashMainFrameWindow(ImPlatform platform, std::wstring_view className, uint32_t style, uint32_t exStyle, bool hasOwner) noexcept;

// Status & string helpers
std::wstring_view uiaStatusKey(UiaStatus status) noexcept;
std::wstring_view uiaStatusDefaultReason(UiaStatus status) noexcept;
std::wstring_view bodySourceKey(BodySource source) noexcept;
std::wstring sanitizeText(std::wstring_view input, size_t maxCodePoints);
std::wstring extractSenderFromMetadata(ImPlatform platform, std::wstring_view explicitSender, std::wstring_view windowTitle, std::wstring_view toastTitle = {});

// Default platform probes/focusers (safe cross-platform stubs on non-Windows, real Win32/UIA on Windows)
UiaProbeResult defaultWindowsUiaProbe(const UiaProbeRequest& request);
FocusResult defaultWindowsFocusWindow(uintptr_t windowHandle, std::wstring_view appId, ImPlatform platform);
std::vector<ActiveImWindow> defaultActiveWindowScanner(const ImConfig& config);

// 跨平台微信 4.x UIA 探测与基线交叉验证核心执行器（供 defaultWindowsUiaProbe 与集成测试共用同一生产路径）
UiaProbeResult evaluateWeChatUiaProbe(
    const UiaProbeRequest& request,
    wechat4::WeChatBaselineCache& baselineCache,
    std::mutex& baselineMu,
    const std::function<wechat4::WeChatSessionSnapshot(uintptr_t, int)>& captureSnapshot,
    const std::function<int64_t()>& clockMs,
    const std::function<void(int)>& sleepMs,
    int64_t baselineTtlMs = wechat4::WeChatBaselineCache::kDefaultTtlMs);
void pruneWeChatBaselineCache(int64_t nowMs);
void clearWeChatBaselineCache();

// Dedicated background worker for UIA probing (strict COM/thread isolation on Windows)
class UiaWorker {
public:
    explicit UiaWorker(UiaProbeFn probeFn = defaultWindowsUiaProbe);
    ~UiaWorker();

    UiaWorker(const UiaWorker&) = delete;
    UiaWorker& operator=(const UiaWorker&) = delete;

    struct CompletedProbe {
        std::wstring conversationId;
        uint64_t generation = 0;
        UiaProbeResult result;
    };

    void start();
    void stop();
    bool isRunning() const;
    size_t pendingCount() const;
    bool enqueue(UiaProbeRequest request, int64_t nowMs, int throttleMs, UiaStatus* failStatusOut = nullptr);
    std::vector<CompletedProbe> drainCompleted();
    void setProbeFn(UiaProbeFn fn);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Core IM aggregator state machine
class ImAggregator {
public:
    explicit ImAggregator(UiaProbeFn uiaProbe = defaultWindowsUiaProbe,
                          WindowFocusFn focusFn = defaultWindowsFocusWindow);
    ~ImAggregator();

    ImAggregator(const ImAggregator&) = delete;
    ImAggregator& operator=(const ImAggregator&) = delete;

    void configure(const ImConfig& config);
    ImConfig config() const;
    void setDisplaySuppressed(bool locked, bool fullscreen) noexcept;
    bool isDisplaySuppressed() const noexcept;
    bool isWorkerRunning() const;
    size_t pendingProbeCount() const;

    IngestResult ingest(const ImRawEvent& event);
    bool applyUiaResult(std::wstring_view conversationId, uint64_t generation, const UiaProbeResult& result);

    // Asynchronous UIA probe scheduling & draining (never blocks caller thread)
    bool requestUiaProbeAsync(std::wstring_view conversationId, int64_t nowMs);
    // 竞品级后台主动 UIA 轮询：每 ~1.5s 扫描已启用 IM 平台可见窗口（微信/飞书/钉钉/企业微信/QQ 等），不再仅依赖 HSHELL_FLASH
    void pollActiveWindows(int64_t nowMs);
    // 拉取已完成的 UIA 探测结果，返回本次需要弹窗/刷新提醒的会话 ID 列表
    std::vector<std::wstring> pollUiaUpdates();
    size_t pollUiaResults();
    void stopWorker();

    bool markRead(std::wstring_view conversationId);
    size_t markPlatformRead(ImPlatform platform);
    bool dismiss(std::wstring_view conversationId);
    void dismissAll();

    FocusResult focusConversation(std::wstring_view conversationId);
    FocusResult focusByAppOrId(std::wstring_view idOrApp);

    std::optional<ImConversation> findConversation(std::wstring_view conversationId) const;
    ImSnapshot snapshot() const;

    void setUiaProbeFn(UiaProbeFn fn);
    void setWindowFocusFn(WindowFocusFn fn);
    void setActiveWindowScannerFn(ActiveWindowScannerFn fn);

private:
    struct DedupeRecord {
        std::wstring lastBody;
        std::wstring lastSender;
        uint32_t lastUnread = 0;
        int64_t lastTimestampMs = 0;
    };
    struct ActivePollSnapshot {
        bool seeded = false;
        std::wstring lastSender;
        std::wstring lastBody;
        std::wstring lastSessionKey;
        uint32_t lastUnread = 0;
        std::vector<UiaProbeResult::ObservedSessionState> lastObservedSessions;
        uintptr_t windowHandle = 0;
        std::wstring appId;
        ImPlatform platform = ImPlatform::Unknown;
        int64_t lastSeenMs = 0;
    };

    mutable std::mutex mu_;
    ImConfig config_;
    std::vector<ImConversation> conversations_;
    std::vector<std::pair<std::wstring, DedupeRecord>> dedupeHistory_;
    std::unordered_map<std::wstring, ActivePollSnapshot> activePolls_;
    std::vector<std::wstring> pendingFallbackUpdates_;
    int64_t lastActiveScanMs_ = 0;
    bool displayLocked_ = false;
    bool displayFullscreen_ = false;
    UiaStatus uiaLastStatus_ = UiaStatus::Disabled;
    std::wstring uiaLastReason_ = std::wstring(uiaStatusDefaultReason(UiaStatus::Disabled));
    uint64_t nextGeneration_ = 1;
    WindowFocusFn focusFn_;
    ActiveWindowScannerFn windowScanner_;
    UiaWorker worker_;

    void sortAndTrimLocked();
    DedupeRecord* findDedupeLocked(std::wstring_view convId);
    ImConversation* findConversationLocked(std::wstring_view convId);
    bool applyUiaResultImpl(std::wstring_view conversationId,
                            uint64_t generation,
                            const UiaProbeResult& result,
                            std::wstring* resolvedConversationIdOut = nullptr);
    void resetConversationDedupBaselineLocked(ImPlatform platform,
                                              std::wstring_view convId,
                                              std::wstring_view sessionKey,
                                              std::wstring_view sender);
};

// Portable three-state settings compatibility helper (clean / 5.6.2 upgrade / corrupted)
struct ImSettingsLoadResult {
    bool ok = true;
    bool corrupted = false;
    bool migratedFromLegacy = false;
    ImConfig config;
    std::wstring error;
};

ImSettingsLoadResult loadImConfigFromSettingsFile(const std::filesystem::path& settingsPath);
bool saveImConfigToSettingsFile(const std::filesystem::path& settingsPath, const ImConfig& config, std::wstring* errorOut = nullptr);
bool syncFlatImToggle(ImConfig& config, std::wstring_view flatKey, bool value) noexcept;
bool applyFlatImToggleToSettingsFile(const std::filesystem::path& settingsPath,
                                     std::wstring_view flatKey,
                                     bool value,
                                     ImConfig* updatedConfigOut = nullptr,
                                     std::wstring* errorOut = nullptr);

} // namespace island::im
