// 纯 C++23 软件更新服务实现（WinHTTP + BCrypt SHA-256 + 独立更新器拉起）。
#include "updater.h"
#include "dotisle_version.h"
#include "updater_core.h"
#include "updater_http.h"
#include "updater_security.h"
#include <bcrypt.h>
#include <roapi.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace island {
namespace {

struct WorkerDone {
    std::atomic<bool>& running;
    ~WorkerDone() { running.store(false,std::memory_order_release); }
};

bool httpGetBytes(const std::wstring& url, std::string& body, size_t maxBytes, std::wstring& err,
                  const std::atomic<bool>* cancel = nullptr,
                  const std::function<void(uint64_t, uint64_t)>& progress = nullptr,
                  const Path* saveToFile = nullptr, std::wstring* resolvedUrl = nullptr,
                  bool allowLoopbackHttp = false,
                  calendar::CancelGroup* cancelGroup = nullptr) {
    return updaterHttpGetBytes(url, body, maxBytes, err, cancel, progress, saveToFile, resolvedUrl, allowLoopbackHttp, cancelGroup);
}

std::wstring sha256File(const Path& file) {
    std::ifstream ifs(file, std::ios::binary);
    if (!ifs) return {};
    BCRYPT_ALG_HANDLE alg{};
    BCRYPT_HASH_HANDLE hash{};
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) return {};
    if (!BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0))) {
        BCryptCloseAlgorithmProvider(alg, 0);
        return {};
    }
    std::vector<unsigned char> buf(64 * 1024);
    while (ifs) {
        ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        auto n = ifs.gcount();
        if (n > 0) BCryptHashData(hash, buf.data(), static_cast<ULONG>(n), 0);
    }
    std::array<BYTE, 32> digest{};
    bool ok = BCRYPT_SUCCESS(BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0));
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return {};
    std::wstring hex;
    for (auto b : digest) hex += std::format(L"{:02x}", b);
    return hex;
}

std::wstring normalizeVersion(std::wstring_view tag) {
    return sanitizeSemverVersion(tag);
}

bool isNewerVersion(const std::wstring& remote, const std::wstring& local) {
    return isNewerSemver(remote, local);
}

constexpr std::wstring_view githubApi = L"https://api.github.com/repos/";

std::wstring repoEndpointFor(const std::wstring& source, const Path& appDir) {
    std::wstring gitcode = L"https://gitcode.com/Heiamer/Dotisle";
    std::wstring github = L"https://github.com/Heiamer/DotIsle";
    std::wstring gitee = L"https://gitee.com/heiamer/abc";
    try {
        auto cfgPath = appDir / L"Assets" / L"UpdateSources.json";
        if (std::filesystem::exists(cfgPath)) {
            auto obj = Object::Parse(readJson(cfgPath));
            if (auto v = field(obj, L"gitcodeRepository"); !v.empty()) gitcode = v;
            if (auto v = field(obj, L"githubRepository"); !v.empty()) github = v;
            if (auto v = field(obj, L"giteeRepository"); !v.empty()) gitee = v;
        }
    } catch (...) {}

    auto extractOwnerRepo = [](const std::wstring& url) -> std::wstring {
        auto pos = url.find(L"://");
        if (pos == std::wstring::npos) return {};
        auto slash = url.find(L'/', pos + 3);
        if (slash == std::wstring::npos) return {};
        auto rest = url.substr(slash + 1);
        while (!rest.empty() && rest.back() == L'/') rest.pop_back();
        return rest;
    };
    if (source == L"github") {
        auto slug = extractOwnerRepo(github);
        return std::wstring(githubApi) + (slug.empty() ? L"Heiamer/DotIsle" : slug) + L"/releases?per_page=10";
    }
    if (source == L"gitee") {
        auto slug = extractOwnerRepo(gitee);
        return L"https://gitee.com/api/v5/repos/" + (slug.empty() ? L"heiamer/abc" : slug) + L"/releases?per_page=10";
    }
    auto slug = extractOwnerRepo(gitcode);
    return L"https://api.gitcode.com/api/v5/repos/" + (slug.empty() ? L"Heiamer/Dotisle" : slug) + L"/releases?per_page=30";
}

Path executableDir() {
    wchar_t buf[32768]{};
    GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    return Path(buf).parent_path();
}

} // namespace

UpdaterService::~UpdaterService() {
    shutdown();
}

void UpdaterService::configure(const Path& dir, std::function<void()> onStateChanged, std::wstring endpoint) {
    {
        std::scoped_lock lock(mu);
        dataDir = dir;
        if (endpoint.starts_with(L"http://127.0.0.1:")) testEndpoint = std::move(endpoint);
        onChanged = std::move(onStateChanged);
    }
    reloadPersistedState();
}

bool UpdaterService::reloadPersistedState() {
    bool changed = false;
    bool ok = true;
    {
        // Serialize the bounded state-file read with skip/unskip and phase changes.
        std::scoped_lock lock(mu);
        const auto loaded = updater_core::loadPersistedUpdaterState(dataDir);
        ok = loaded.status != updater_core::PersistedStateStatus::Corrupted;
        const auto& next = loaded.skippedVersion;
        changed = st.skippedVersion != next || persistedStateError != loaded.errorMessage;
        persistedStateError = loaded.errorMessage;
        st.skippedVersion = next;
        const bool matches = !next.empty() && st.version == next;
        if (st.phase == L"available" && matches) {
            st.phase = L"skipped";
            st.message = L"已跳过此次更新 v" + next;
            changed = true;
        } else if (st.phase == L"skipped" && !matches) {
            if (!st.packageUrl.empty() && isNewerVersion(st.version, kCurrentVersion)) {
                st.phase = L"available";
                st.message = L"发现新版本 v" + st.version + L"（来源：" + st.source + L"）";
            } else {
                st.phase = L"idle";
                st.message = L"检查此渠道可用的新版本";
            }
            changed = true;
        }
    }
    if (changed) notify();
    return ok;
}

void UpdaterService::notify() {
    stateRev.fetch_add(1, std::memory_order_release);
    std::function<void()> cb;
    {
        std::scoped_lock lock(mu);
        cb = onChanged;
    }
    if (cb) cb();
}

bool UpdaterService::transferring() const {
    std::scoped_lock lock(mu);
    return updater_core::computeUpdateReminderState(st.phase, st.version, st.skippedVersion).transferring;
}

bool UpdaterService::busy() const {
    if (workerRunning.load(std::memory_order_acquire)) return true;
    std::scoped_lock lock(mu);
    return st.phase == L"checking" || st.phase == L"downloading" || st.phase == L"verifying" || st.phase == L"applying";
}

bool UpdaterService::updateAvailable() const {
    std::scoped_lock lock(mu);
    return updater_core::computeUpdateReminderState(st.phase, st.version, st.skippedVersion).reminderActive;
}

std::wstring UpdaterService::availableVersion() const {
    std::scoped_lock lock(mu);
    if (!updater_core::computeUpdateReminderState(st.phase, st.version, st.skippedVersion).reminderActive) return {};
    return st.version;
}

Object UpdaterService::snapshot() const {
    std::scoped_lock lock(mu);
    const auto rem = updater_core::computeUpdateReminderState(st.phase, st.version, st.skippedVersion);
    Object o;
    o.SetNamedValue(L"phase", str(st.phase));
    o.SetNamedValue(L"version", str(st.version));
    o.SetNamedValue(L"skippedVersion", str(st.skippedVersion));
    o.SetNamedValue(L"persistenceError", str(persistedStateError));
    o.SetNamedValue(L"channel", str(st.channel));
    o.SetNamedValue(L"source", str(st.source));
    o.SetNamedValue(L"message", str(st.message));
    o.SetNamedValue(L"receivedBytes", num(static_cast<double>(st.receivedBytes)));
    o.SetNamedValue(L"totalBytes", num(static_cast<double>(st.totalBytes)));
    o.SetNamedValue(L"updateAvailable", flag(rem.updateAvailable));
    o.SetNamedValue(L"reminderActive", flag(rem.reminderActive));
    return o;
}

Object UpdaterService::releaseNotesReply() const {
    std::scoped_lock lock(mu);
    static constexpr const wchar_t* kDefaultNotes =
        L"点屿 DotIsle " DOTISLE_VERSION_WSTR L"\n"
        L"优化灵动岛展开动画、双行歌词和倒计时，更新常驻条与卫星岛。\n"
        L"桌面小组件支持网格对齐，AI 额度使用透明品牌图标。";
    Object o;
    o.SetNamedValue(L"version", str(st.version));
    o.SetNamedValue(L"channel", str(st.channel));
    o.SetNamedValue(L"source", str(st.source));
    o.SetNamedValue(L"releaseNotes", str(st.releaseNotes.empty() ? kDefaultNotes : st.releaseNotes));
    return o;
}

bool UpdaterService::querySource(const std::wstring& source, const std::wstring& channel, ReleaseInfo& out, std::wstring& err) const {
    std::string body;
    const bool allowLoopback = !testEndpoint.empty();
    auto endpoint = allowLoopback ? testEndpoint : repoEndpointFor(source, executableDir());
    if (!httpGetBytes(endpoint, body, 4 * 1024 * 1024, err, &cancelFlag, {}, nullptr, nullptr, allowLoopback, &cancelGroup)) {
        // GitHub's anonymous API quota is shared across a public IP. The public
        // stable release permalink redirects to the published tag independently.
        if (allowLoopback || source != L"github" || channel != L"stable" || cancelFlag.load()) return false;
        const auto repo = L"https://github.com/" + endpoint.substr(githubApi.size(), endpoint.rfind(L"/releases") - githubApi.size());
        const auto prefix = repo + L"/releases/tag/v";
        std::wstring resolved;
        if (!httpGetBytes(repo + L"/releases/latest", body, 0, err, &cancelFlag, {}, nullptr, &resolved, false, &cancelGroup) ||
            !resolved.starts_with(prefix)) return false;
        auto version = sanitizeSemverVersion(resolved.substr(prefix.size()));
        if (version.empty() || hasSemverPrerelease(version)) return false;
        auto base = repo + L"/releases/download/v" + version + L"/";
        auto stem = L"LyricIsland-" + version;
        auto package = stem + L"-Portable.zip";
        const std::wstring pkgUrl = base + package;
        const std::wstring shaUrl = base + stem + L"-SHA256.txt";
        if (!isAllowedUpdaterUrl(pkgUrl, false) || !isAllowedUpdaterUrl(shaUrl, false)) return false;
        out = {version, L"正式版更新说明\n" + resolved, source, pkgUrl, shaUrl, package};
        return true;
    }

    Array arr{nullptr};
    try {
        arr = Array::Parse(winrt::to_hstring(body));
    } catch (...) {
        err = L"更新源返回格式无效";
        return false;
    }

    const bool allowBeta = (channel == L"beta");
    for (const auto& iv : arr) {
        if (iv.ValueType() != JsonValueType::Object) continue;
        auto rel = iv.GetObject();
        if (rel.GetNamedBoolean(L"draft", false)) continue;
        bool pre = rel.GetNamedBoolean(L"prerelease", false);
        auto tag = normalizeVersion(field(rel, L"tag_name"));
        if (tag.empty()) continue;
        if (!allowBeta && (pre || hasSemverPrerelease(tag))) continue;

        ReleaseInfo info;
        info.version = tag;
        info.notes = field(rel, L"body");
        info.source = source;

        if (rel.HasKey(L"assets") && rel.Lookup(L"assets").ValueType() == JsonValueType::Array) {
            for (const auto& av : rel.GetNamedArray(L"assets")) {
                if (av.ValueType() != JsonValueType::Object) continue;
                auto a = av.GetObject();
                auto name = field(a, L"name");
                auto url = field(a, L"browser_download_url");
                if (url.empty() || !isAllowedUpdaterUrl(url, allowLoopback)) continue;
                if (name == L"LyricIsland-" + tag + L"-SHA256.txt") {
                    info.shaUrl = url;
                } else if (name == L"LyricIsland-" + tag + L"-Portable.zip") {
                    info.packageUrl = url;
                    info.packageName = name;
                }
            }
        }
        if (info.packageUrl.empty() || info.shaUrl.empty()) continue;
        if (out.version.empty() || isNewerVersion(info.version, out.version)) out = std::move(info);
    }
    if (!out.version.empty()) return true;
    err = L"该更新源暂无可用发行版本";
    return false;
}

void UpdaterService::checkAsync(std::wstring channel, std::wstring source) {
    if (shuttingDown.load(std::memory_order_acquire) || workerRunning.load(std::memory_order_acquire)) return;
    {
        std::scoped_lock lock(mu);
        if (st.phase == L"checking" || st.phase == L"downloading" || st.phase == L"verifying" || st.phase == L"applying") return;
    }
    workerLifecycle.stop(
        workerMu,
        /*permanent=*/false,
        []() {},
        [this]() {
            cancelFlag.store(true, std::memory_order_release);
            cancelGroup.cancel();
        });
    if (shuttingDown.load(std::memory_order_acquire)) return;
    cancelFlag.store(false, std::memory_order_release);
    cancelGroup.reset();
    uint64_t gen = generation.fetch_add(1, std::memory_order_acq_rel) + 1;

    {
        std::scoped_lock lock(mu);
        std::wstring preservedSkipped = st.skippedVersion;
        st = State{};
        st.skippedVersion = std::move(preservedSkipped);
        st.phase = L"checking";
        st.channel = channel;
        st.source = source;
        st.message = L"正在检查更新…";
    }
    notify();

    std::unique_lock<std::mutex> wlock(workerMu);
    if (shuttingDown.load(std::memory_order_acquire)) return;
    workerLifecycle.startLocked(
        wlock,
        [this, channel, source, gen]() {
        WorkerDone finished{workerRunning};
        const HRESULT init = RoInitialize(RO_INIT_MULTITHREADED);
        // Prefer the selected mirror, then try the other public feeds.
        std::vector<std::wstring> order;
        if (source == L"gitee") {
            order = {L"gitee", L"gitcode", L"github"};
        } else if (source == L"github") {
            order = {L"github", L"gitcode", L"gitee"};
        } else {
            order = {L"gitcode", L"github", L"gitee"};
        }

        ReleaseInfo found;
        std::wstring lastErr = L"无法连接更新源";
        bool ok = false;
        for (const auto& s : order) {
            if (cancelFlag.load(std::memory_order_acquire) || generation.load(std::memory_order_acquire) != gen) break;
            try {
                ReleaseInfo candidate;
                if (!querySource(s, channel, candidate, lastErr)) continue;
                if (!ok || isNewerVersion(candidate.version, found.version)) found = std::move(candidate);
                ok = true;
                if (isNewerVersion(found.version, kCurrentVersion) || (s == L"github" && found.version == kCurrentVersion)) break;
            } catch (...) {
                lastErr = L"无法解析更新源的发行信息";
            }
        }
        if (SUCCEEDED(init)) RoUninitialize();

        {
            std::scoped_lock lock(mu);
            if (generation.load(std::memory_order_acquire) != gen) return;
            if (!ok) {
                st.phase = L"failed";
                st.message = L"检查更新失败：" + lastErr;
            } else if (!isNewerVersion(found.version, kCurrentVersion)) {
                st.phase = L"upToDate";
                st.version = kCurrentVersion;
                st.source = found.source;
                st.releaseNotes = found.notes;
                st.message = L"当前已是最新版本 v" + std::wstring(kCurrentVersion);
            } else {
                st.version = found.version;
                st.source = found.source;
                st.releaseNotes = found.notes;
                st.packageUrl = found.packageUrl;
                st.shaUrl = found.shaUrl;
                st.packageName = found.packageName;
                if (!st.skippedVersion.empty() && st.skippedVersion == found.version) {
                    st.phase = L"skipped";
                    st.message = L"已跳过此次更新 v" + found.version;
                } else {
                    st.phase = L"available";
                    st.message = L"发现新版本 v" + found.version + L"（来源：" + found.source + L"）";
                }
            }
        }
        notify();
    },
    [this]() { workerRunning.store(true, std::memory_order_release); });
}

void UpdaterService::downloadAsync(std::wstring channel, std::wstring source) {
    if (shuttingDown.load(std::memory_order_acquire) || workerRunning.load(std::memory_order_acquire)) return;
    std::wstring pkgUrl, shaUrl, pkgName, ver;
    Path cacheDir;
    bool allowLoopback = false;
    {
        std::scoped_lock lock(mu);
        if (st.phase == L"applying") return;
        pkgUrl = st.packageUrl;
        shaUrl = st.shaUrl;
        pkgName = st.packageName;
        ver = st.version;
        allowLoopback = !testEndpoint.empty();
        cacheDir = dataDir.empty() ? (executableDir() / L"Data" / L"UpdateCache") : (dataDir / L"Cache" / L"Updates");
    }
    if (pkgUrl.empty()) {
        checkAsync(std::move(channel), std::move(source));
        return;
    }

    workerLifecycle.stop(
        workerMu,
        /*permanent=*/false,
        []() {},
        [this]() {
            cancelFlag.store(true, std::memory_order_release);
            cancelGroup.cancel();
        });
    if (shuttingDown.load(std::memory_order_acquire)) return;
    cancelFlag.store(false, std::memory_order_release);
    cancelGroup.reset();
    uint64_t gen = generation.fetch_add(1, std::memory_order_acq_rel) + 1;

    {
        std::scoped_lock lock(mu);
        st.phase = L"downloading";
        st.message = L"正在下载新版本 v" + ver;
        st.receivedBytes = 0;
        st.totalBytes = 0;
    }
    notify();

    std::unique_lock<std::mutex> wlock(workerMu);
    if (shuttingDown.load(std::memory_order_acquire)) return;
    workerLifecycle.startLocked(
        wlock,
        [this, pkgUrl, shaUrl, pkgName, ver, cacheDir, gen, allowLoopback]() {
        WorkerDone finished{workerRunning};
        std::wstring err;

        // 下载安装包前先拉取并校验 SHA-256 清单，清单缺失或格式无效时立即中止，绝不浪费带宽或误报校验和不匹配
        const updater_core::DownloadPreflightInput preflightIn{ver, pkgUrl, shaUrl, pkgName, allowLoopback};
        const auto preflight = updater_core::runDownloadPreflight(
            preflightIn,
            [&](const std::wstring& manifestUrl, std::string& outBody, std::wstring& outErr) {
                return httpGetBytes(manifestUrl, outBody, 256 * 1024, outErr, &cancelFlag, {}, nullptr, nullptr, allowLoopback, &cancelGroup);
            },
            [&]() {
                return cancelFlag.load(std::memory_order_acquire) || generation.load(std::memory_order_acquire) != gen;
            });
        if (preflight.status != updater_core::DownloadPreflightStatus::Ok) {
            {
                std::scoped_lock lock(mu);
                if (generation.load(std::memory_order_acquire) != gen) return;
                st.phase = (preflight.status == updater_core::DownloadPreflightStatus::Cancelled) ? L"idle" : L"failed";
                st.message = preflight.userMessage;
            }
            notify();
            return;
        }

        const std::wstring& safeVer = preflight.safeVersion;
        const std::wstring& expectedHash = preflight.expectedSha256;

        Path dest = cacheDir / (L"DotIsle-" + safeVer + L"-update.zip");
        if (!isPathStrictlyUnder(cacheDir, dest)) {
            {
                std::scoped_lock lock(mu);
                if (generation.load(std::memory_order_acquire) != gen) return;
                st.phase = L"failed";
                st.message = L"更新缓存路径未通过安全校验，原程序保持不变";
            }
            notify();
            return;
        }

        ULONGLONG lastNotify = 0;
        std::string unused;
        bool dlOk = httpGetBytes(pkgUrl, unused, 512ULL * 1024 * 1024, err, &cancelFlag,
            [&](uint64_t rec, uint64_t tot) {
                ULONGLONG now = GetTickCount64();
                if (now - lastNotify >= 220 || (tot > 0 && rec >= tot)) {
                    lastNotify = now;
                    {
                        std::scoped_lock lock(mu);
                        if (generation.load(std::memory_order_acquire) != gen) return;
                        st.receivedBytes = rec;
                        st.totalBytes = tot;
                    }
                    notify();
                }
            }, &dest, nullptr, allowLoopback, &cancelGroup);

        if (!dlOk) {
            std::error_code ec;
            std::filesystem::remove(dest, ec);
            {
                std::scoped_lock lock(mu);
                if (generation.load(std::memory_order_acquire) != gen) return;
                st.phase = cancelFlag.load(std::memory_order_acquire) ? L"idle" : L"failed";
                st.message = cancelFlag.load(std::memory_order_acquire) ? L"更新已取消，原程序保持不变" : (L"下载失败：" + err);
            }
            notify();
            return;
        }

        {
            std::scoped_lock lock(mu);
            if (generation.load(std::memory_order_acquire) != gen) return;
            st.phase = L"verifying";
            st.message = L"正在校验更新包完整性…";
        }
        notify();

        auto actual = sha256File(dest);
        std::wstring digestErr;
        if (!updater_core::verifyDownloadedDigest(expectedHash, actual, digestErr)) {
            std::error_code ec;
            std::filesystem::remove(dest, ec);
            {
                std::scoped_lock lock(mu);
                if (generation.load(std::memory_order_acquire) != gen) return;
                st.phase = L"failed";
                st.message = digestErr;
            }
            notify();
            return;
        }

        {
            std::scoped_lock lock(mu);
            if (generation.load(std::memory_order_acquire) != gen) return;
            st.phase = L"ready";
            st.stagedFile = dest.wstring();
            st.expectedSha256 = actual;
            st.message = L"v" + ver + L" 已下载并校验完成，点击立即安装并重启";
        }
        notify();
    },
    [this]() { workerRunning.store(true, std::memory_order_release); });
}

void UpdaterService::cancel() {
    cancelFlag.store(true, std::memory_order_release);
    cancelGroup.cancel();
    generation.fetch_add(1, std::memory_order_acq_rel);
    {
        std::scoped_lock lock(mu);
        st.phase = L"idle";
        st.message = L"更新已取消，原程序保持不变";
        st.receivedBytes = 0;
        st.totalBytes = 0;
    }
    notify();
}

void UpdaterService::shutdown() {
    shuttingDown.store(true, std::memory_order_release);
    cancelFlag.store(true, std::memory_order_release);
    cancelGroup.cancel();
    generation.fetch_add(1, std::memory_order_acq_rel);
    {
        std::scoped_lock lock(mu);
        onChanged = {};
        if (st.phase == L"checking" || st.phase == L"downloading" || st.phase == L"verifying") {
            st.phase = L"idle";
            st.message = L"更新已取消，原程序保持不变";
            st.receivedBytes = 0;
            st.totalBytes = 0;
        }
    }
    workerLifecycle.stop(
        workerMu,
        /*permanent=*/true,
        []() {},
        [this]() {
            cancelFlag.store(true, std::memory_order_release);
            cancelGroup.cancel();
        });
}

bool UpdaterService::skip(std::wstring version) {
    std::wstring target;
    {
        std::scoped_lock lock(mu);
        if (st.phase == L"checking" || st.phase == L"downloading" || st.phase == L"verifying" || st.phase == L"applying") {
            return false;
        }
        if (version.empty()) {
            target = sanitizeSemverVersion(st.version);
        } else {
            target = sanitizeSemverVersion(version);
        }
        if (target.empty()) {
            return false;
        }
        // Revalidate on each attempt: a temporary write failure must not lock out retries.
        if (!dataDir.empty() && !updater_core::savePersistedUpdaterState(dataDir, target, persistedStateError)) {
            stateRev.fetch_add(1, std::memory_order_release);
            return false;
        }
        persistedStateError.clear();
        st.skippedVersion = target;
        st.phase = L"skipped";
        st.message = L"已跳过此次更新 v" + target;
    }
    notify();
    return true;
}

bool UpdaterService::unskip() {
    {
        std::scoped_lock lock(mu);
        if (st.phase == L"checking" || st.phase == L"downloading" || st.phase == L"verifying" || st.phase == L"applying") {
            return false;
        }
        // Revalidate on each attempt: a temporary write failure must not lock out retries.
        if (!dataDir.empty() && !updater_core::savePersistedUpdaterState(dataDir, L"", persistedStateError)) {
            stateRev.fetch_add(1, std::memory_order_release);
            return false;
        }
        persistedStateError.clear();
        st.skippedVersion.clear();
        if (st.phase == L"skipped") {
            if (!st.packageUrl.empty() && isNewerVersion(st.version, kCurrentVersion)) {
                st.phase = L"available";
                st.message = L"发现新版本 v" + st.version + L"（来源：" + st.source + L"）";
            } else {
                st.phase = L"idle";
                st.message = L"已恢复更新提示，可重新检查更新";
            }
        }
    }
    notify();
    return true;
}

bool UpdaterService::launchInstall(const Path& appDir, std::wstring& outMessage) {
    std::wstring staged, ver, sha;
    {
        std::scoped_lock lock(mu);
        if (st.phase != L"ready" || st.stagedFile.empty()) {
            outMessage = L"尚无已就绪的更新包";
            return false;
        }
        staged = st.stagedFile;
        ver = st.version;
        sha = st.expectedSha256;
    }
    ver = sanitizeSemverVersion(ver);
    if (ver.empty()) {
        outMessage = L"更新版本号未通过安全校验";
        return false;
    }
    Path updaterExe = appDir / L"DotIsle.Updater.exe";
    if (!std::filesystem::exists(updaterExe)) {
        outMessage = L"缺少更新程序 DotIsle.Updater.exe";
        return false;
    }
    // 将更新器复制到临时目录运行，避免热替换自身文件被占用
    Path tempExe = Path(staged).parent_path() / L"DotIsle.Updater.run.exe";
    std::error_code ec;
    std::filesystem::copy_file(updaterExe, tempExe, std::filesystem::copy_options::overwrite_existing, ec);
    const Path& runExe = ec ? updaterExe : tempExe;

    std::wstring cmd = std::format(L"{} --apply --pid {} --target {} --package {} --version {} --sha256 {}",
                                   quoteWinArg(runExe.wstring()), GetCurrentProcessId(),
                                   quoteWinArg(appDir.wstring()), quoteWinArg(staged),
                                   quoteWinArg(ver), quoteWinArg(sha));
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(runExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, appDir.c_str(), &si, &pi)) {
        outMessage = L"无法启动点屿更新器";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    {
        std::scoped_lock lock(mu);
        st.phase = L"applying";
        st.message = L"正在交由更新器安装 v" + ver + L"…";
    }
    notify();
    outMessage = L"正在退出主程序并安装更新";
    return true;
}

} // namespace island
