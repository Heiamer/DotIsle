#pragma once
#include "calendar_winhttp_guard.h"
#include "dotisle_version.h"
#include "store.h"
#include "worker_lifecycle_guard.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace island {

// 纯 C++23 软件更新服务：
// 支持 GitCode / GitHub（以及内置测试源 Gitee）真实版本检测、发布说明读取、
// 便携包下载、SHA-256 校验，并拉起独立仿 Rust 悬浮卡片更新器 DotIsle.Updater.exe 完成热替换重启。
class UpdaterService {
public:
    static constexpr const wchar_t* kCurrentVersion = DOTISLE_VERSION_WSTR;

    UpdaterService() = default;
    ~UpdaterService();

    void configure(const Path& dataDir, std::function<void()> onStateChanged, std::wstring testEndpoint = {});
    bool reloadPersistedState();
    Object snapshot() const;
    uint64_t snapshotRevision() const noexcept { return stateRev.load(std::memory_order_acquire); }
    bool transferring() const;
    bool busy() const;
    bool updateAvailable() const;
    std::wstring availableVersion() const;
    Object releaseNotesReply() const;

    void checkAsync(std::wstring channel, std::wstring source);
    void downloadAsync(std::wstring channel, std::wstring source);
    void cancel();
    void shutdown();
    bool skip(std::wstring version = {});
    bool unskip();
    bool launchInstall(const Path& appDir, std::wstring& outMessage);

private:
    struct State {
        std::wstring phase = L"idle"; // idle | checking | upToDate | available | skipped | downloading | verifying | ready | applying | failed
        std::wstring version = kCurrentVersion;
        std::wstring skippedVersion;
        std::wstring channel = L"stable";
        std::wstring source = L"gitcode";
        std::wstring message = L"检查此渠道可用的新版本";
        std::wstring releaseNotes;
        std::wstring packageUrl;
        std::wstring shaUrl;
        std::wstring packageName;
        std::wstring stagedFile;
        std::wstring expectedSha256;
        uint64_t receivedBytes = 0;
        uint64_t totalBytes = 0;
    };

    struct ReleaseInfo {
        std::wstring version;
        std::wstring notes;
        std::wstring source;
        std::wstring packageUrl;
        std::wstring shaUrl;
        std::wstring packageName;
    };

    bool querySource(const std::wstring& source, const std::wstring& channel, ReleaseInfo& out, std::wstring& err) const;
    void notify();

    mutable std::mutex mu;
    State st;
    Path dataDir;
    std::wstring persistedStateError;
    std::wstring testEndpoint;
    std::function<void()> onChanged;
    std::atomic<bool> cancelFlag{false};
    mutable calendar::CancelGroup cancelGroup;
    std::atomic<uint64_t> generation{0};
    std::atomic<uint64_t> stateRev{1};
    std::atomic<bool> workerRunning{false};
    std::atomic<bool> shuttingDown{false};
    std::mutex workerMu;
    worker_lifecycle::SingleWorkerGuard workerLifecycle;
};

} // namespace island
