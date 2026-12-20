#pragma once
#include "store.h"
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
    static constexpr const wchar_t* kCurrentVersion = L"5.6.3";

    UpdaterService() = default;
    ~UpdaterService();

    void configure(const Path& dataDir, std::function<void()> onStateChanged, std::wstring testEndpoint = {},
                   std::wstring testPublicKeyHex = {});
    Object snapshot() const;
    bool transferring() const;
    bool hasAvailableUpdate() const;
    std::wstring availableVersion() const;
    Object releaseNotesReply() const;

    void checkAsync(std::wstring channel, std::wstring source);
    void downloadAsync(std::wstring channel, std::wstring source);
    void cancel();
    bool launchInstall(const Path& appDir, std::wstring& outMessage, const std::wstring& displayId = {});

private:
    struct State {
        std::wstring phase =
            L"idle"; // idle | checking | upToDate | available | downloading | verifying | ready | applying | failed
        std::wstring version = kCurrentVersion;
        std::wstring channel = L"stable";
        std::wstring source = L"gitcode";
        std::wstring message = L"检查此渠道可用的新版本";
        std::wstring releaseNotes;
        std::wstring packageUrl;
        std::wstring shaUrl;
        std::wstring shaSigUrl;
        std::wstring packageName;
        std::wstring stagedFile;
        std::wstring stagedManifestFile;
        std::wstring stagedManifestSigFile;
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
        std::wstring shaSigUrl;
        std::wstring packageName;
    };

    struct ActiveHttpHandles {
        std::mutex mtx;
        void* session = nullptr;
        void* connect = nullptr;
        void* request = nullptr;
    };

    bool querySource(const std::wstring& source, const std::wstring& channel, ReleaseInfo& out,
                     std::wstring& err) const;
    void abortActiveHttp() const;
    void notify();

    mutable std::mutex mu;
    mutable ActiveHttpHandles activeHttp;
    State st;
    Path dataDir;
    std::wstring testEndpoint;
    std::wstring testPublicKeyHex;
    std::function<void()> onChanged;
    std::atomic<bool> cancelFlag{false};
    std::atomic<uint64_t> generation{0};
    std::atomic<bool> workerRunning{false};
    std::thread worker;
};

} // namespace island
