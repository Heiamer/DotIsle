#pragma once

#include "cc/controller.h"
#include "cc/ipc_client.h"
#include "cc/state.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dotisle::cc {

class AsyncBridgeWorker;
struct AsyncCommandResult;

// Platform/OS capability hooks decoupled from UI & rendering layers.
// On Windows, makeNativePlatformOps() wires real ShellExecuteW, Registry Run key,
// and DotIsle.Updater.exe process launch; tests can inject lightweight stubs.
struct PlatformOps {
    std::function<bool(const std::filesystem::path& dir)> openDirectory;
    std::function<bool(std::string_view url)> openUrl;
    std::function<bool(bool enabled)> writeAutoStart;
    std::function<std::optional<bool>()> readAutoStart;
    std::function<bool(std::string& outMessage)> launchUpdater;
    std::function<bool(std::string& outMessage)> launchIsland;
    std::function<void()> showWindow;
    std::function<void()> onThemeChanged;
    std::function<void()> onLanguageChanged;
    std::function<std::optional<std::filesystem::path>(const std::filesystem::path& defaultDir,
                                                       const std::string& suggestedFilename)>
        pickBackupSavePath;
    std::function<std::optional<std::filesystem::path>(const std::filesystem::path& defaultDir)> pickBackupOpenPath;
};

using IpcSendFn = std::function<IpcResponse(std::string_view command, const JsonValue& value)>;

inline constexpr std::size_t kMaxInstalledJsonFileBytes = 1u * 1024u * 1024u; // 1 MiB

// Validates that `raw` is a local Windows absolute drive-letter path (e.g. `C:\...`),
// rejecting UNC paths, device paths, relative paths, `..` traversal segments, control chars, and extra colons.
[[nodiscard]] bool isSafeWindowsLocalDrivePath(std::string_view raw) noexcept;

// Platform-aware dataDirectory validator used by resolveDataDirectory(), applyStateSnapshot(),
// RuntimeBridge::activeDataDir(), and openDirectoryInExplorerImpl().
// On Windows, strictly requires isSafeWindowsLocalDrivePath().
// On non-Windows test hosts, accepts either a Windows local drive path or a safe POSIX absolute path.
[[nodiscard]] bool isSafeLocalDataDirectoryPath(std::string_view raw) noexcept;

// Validates that `url` is either a safe HTTPS URL (e.g. GitHub Issues) or an explicitly
// allowlisted Windows Settings deep link (e.g. `ms-settings:privacy-notifications`).
[[nodiscard]] bool isAllowedExternalUrl(std::string_view url) noexcept;

// Resolves the DotIsle Data directory using the exact same priority order as
// Cpp/island-core/src/settings.cpp::dataDirectory():
//   1. cliDataDir (--data-dir)
//   2. envDataDir (LYRICISLAND_NATIVE_DATA)
//   3. <exeDir>/Portable.json exists -> <exeDir>/Data
//   4. <exeDir>/Installed.json contains "dataDirectory" -> that path
//   5. <appDataDir>/DotIsle/V3 (fallback <exeDir>/Data if appDataDir is empty)
[[nodiscard]] std::filesystem::path resolveDataDirectory(const std::filesystem::path& exeDir,
                                                         const std::filesystem::path& cliDataDir = {},
                                                         const std::filesystem::path& envDataDir = {},
                                                         const std::filesystem::path& appDataDir = {});

struct ControlCenterLaunchOptions {
    std::filesystem::path dataDir;
    std::string initialPage;
    bool warm = false;
};

// Parses Control Center CLI arguments (--data-dir <path>, --page <id>, --warm).
[[nodiscard]] ControlCenterLaunchOptions parseControlCenterArgs(const std::vector<std::string>& args);

struct InitialWindowSizePx {
    int width = 1200;
    int height = 780;
};

// Computes DPI-scaled initial client window size (1200x780 DIP) clamped safely within monitor work area.
[[nodiscard]] InitialWindowSizePx computeInitialWindowClientSizePx(float dpi, int workAreaWidthPx = 0,
                                                                   int workAreaHeightPx = 0) noexcept;

struct PendingPageRoute {
    PageId page = PageId::Island;
    std::optional<InboxFilter> inboxFilter{};
};

// Maps island-core pendingPage / legacy StartPage identifiers (including todos, notifications, focus, timers, settings)
// to native Control Center PageId and optional Integrations inbox filter.
[[nodiscard]] PendingPageRoute resolvePendingPageRoute(std::string_view pendingPage) noexcept;

// Maps Data/settings.json ControlCenterStartPage to native Control Center PageId.
[[nodiscard]] PageId resolveStartPageId(std::string_view startPage) noexcept;

// Converts a Win32 virtual key code + modifier states into a canonical hotkey string
// strictly compatible with Cpp/island-core/src/quick.cpp::Shortcut::parse
// (requires at least one modifier + A-Z / 0-9 / F1-F24).
[[nodiscard]] std::optional<std::string> formatWin32HotkeyCombo(std::uint32_t vkCode, bool ctrl, bool alt, bool shift,
                                                                bool win);

// Writes an offline diagnostics snapshot JSON atomically to <dataDir>/dotisle-diagnostics.json.
[[nodiscard]] std::optional<std::filesystem::path> writeOfflineDiagnosticsFile(const ControlCenterState& state,
                                                                               const std::filesystem::path& dataDir);

// Writes an offline AI session approval decision JSON atomically to <baseDir>/decisions/<id>.json.
[[nodiscard]] std::optional<std::filesystem::path>
writeOfflineAiApprovalDecisionFile(const JsonValue& payload, const std::filesystem::path& baseDir);

// Builds default native PlatformOps (real Win32 APIs on Windows; portable no-ops elsewhere).
// `windowHandle` is an opaque HWND on Windows (may be nullptr).
[[nodiscard]] PlatformOps makeNativePlatformOps(const std::filesystem::path& exeDir, void* windowHandle = nullptr);

// Bridges Controller actions to island-core Named Pipe IPC (when online) and
// lossless atomic Data/settings.json + native OS fallback (when offline).
// Keeping this bridge independent of layout/renderer allows replacing the UI layer freely.
class RuntimeBridge {
public:
    RuntimeBridge(ControlCenterState& state, IpcSendFn ipcSend, std::filesystem::path dataDir, PlatformOps ops = {});

    // Loads local Data/settings.json, optionally queries live island-core snapshot synchronously
    // (pass queryServerSync=false on Win32 UI thread to avoid blocking startup on offline Named Pipe IPC),
    // and initializes activePage (preferring CLI initialPageOverride when provided) + themeMode.
    void bootstrap(bool queryServerSync = true, std::string_view initialPageOverride = {});

    // Polls island-core for live state updates (e.g. from WM_TIMER).
    bool pollState();

    // Applies an already-fetched "state" IPC response on the UI thread without blocking.
    // If outChanged is provided, sets *outChanged to true only when observable state changed.
    bool applyPolledResponse(const IpcResponse& resp, bool* outChanged = nullptr);

    // Attaches or detaches an AsyncBridgeWorker so all IPC and offline disk/directory I/O
    // run off the UI thread while preserving synchronous fallback when nullptr.
    void setAsyncWorker(AsyncBridgeWorker* worker) noexcept { asyncWorker_ = worker; }

    // Applies a completed ordered async command result on the UI thread.
    // Returns true if observable state changed.
    bool applyCommandResult(const AsyncCommandResult& result);

    // Produces the complete ControllerCallbacks wired to IPC + offline persistence + OS ops.
    [[nodiscard]] ControllerCallbacks makeCallbacks();

    [[nodiscard]] std::filesystem::path activeDataDir() const;
    [[nodiscard]] std::filesystem::path settingsFilePath() const;

private:
    ControlCenterState& state_;
    IpcSendFn ipcSend_;
    std::filesystem::path dataDir_;
    PlatformOps ops_;
    AsyncBridgeWorker* asyncWorker_ = nullptr;
    std::string lastPolledPayloadDump_;
    std::uint64_t lastConsumedPendingRequestId_ = 0;
    std::string lastConsumedPendingPage_;

    void applyThemeFromSettings(bool notifyPlatform);
    void applyLanguageFromSettings(bool notifyPlatform);
    void refreshBackupSummary();
    void notifyCoreSettingsReloaded(std::string_view onlineMessage, std::string_view offlineMessage);
    void persistOffline(std::string_view contextNotice, StatusBannerSeverity severity = StatusBannerSeverity::Info);
    bool refreshFromServer();
    void handleSettingChanged(std::string_view key, const JsonValue& value);
    void handleActionCommand(std::string_view command);
    void handleWidgetCommand(std::string_view command, const JsonValue& payload);
    void handleExtensionCommand(std::string_view command, const JsonValue& payload);
    void handleSystemCommand(std::string_view command, const JsonValue& payload);
};

} // namespace dotisle::cc
