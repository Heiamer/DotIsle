// 纯 C++23 软件更新服务实现（WinHTTP + BCrypt SHA-256 + 独立更新器拉起）。
#include "updater.h"
#include "updater_security.h"
#include <bcrypt.h>
#include <roapi.h>
#include <winhttp.h>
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

struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle) : h(handle) {}
    ~WinHttpHandle() { if (h) WinHttpCloseHandle(h); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    operator HINTERNET() const { return h; }
};

bool parseUrl(const std::wstring& url, std::wstring& host, INTERNET_PORT& port, std::wstring& path, bool& isHttps,
              bool allowLoopbackHttp = false) {
    if (!isAllowedUpdaterUrl(url, allowLoopbackHttp)) return false;
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = ARRAYSIZE(hostBuf);
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = ARRAYSIZE(pathBuf);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) return false;
    host = hostBuf;
    port = uc.nPort;
    path = pathBuf;
    isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    if (!isHttps) {
        if (!allowLoopbackHttp || uc.nScheme != INTERNET_SCHEME_HTTP || host != L"127.0.0.1") return false;
    }
    return !host.empty();
}

bool httpGetBytes(const std::wstring& url, std::string& body, size_t maxBytes, std::wstring& err,
                  const std::atomic<bool>* cancel = nullptr,
                  const std::function<void(uint64_t, uint64_t)>& progress = nullptr,
                  const Path* saveToFile = nullptr, std::wstring* resolvedUrl = nullptr,
                  bool allowLoopbackHttp = false) {
    if (cancel && cancel->load(std::memory_order_acquire)) { err = L"更新已取消"; return false; }
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool isHttps = true;
    if (!parseUrl(url, host, port, path, isHttps, allowLoopbackHttp)) {
        err = L"更新地址无效或不在安全白名单内";
        return false;
    }
    WinHttpHandle session(WinHttpOpen(L"DotIsle-Updater/5.6.3", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) { err = L"无法初始化网络会话"; return false; }
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
    WinHttpHandle connect(WinHttpConnect(session, host.c_str(), port, 0));
    if (!connect) { err = L"无法连接更新服务器"; return false; }
    DWORD flags = isHttps ? WINHTTP_FLAG_SECURE : 0;
    WinHttpHandle req(WinHttpOpenRequest(connect, resolvedUrl ? L"HEAD" : L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!req) { err = L"无法创建网络请求"; return false; }
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));
    const wchar_t* hdrs = L"Accept: application/vnd.github+json, application/json, */*\r\nUser-Agent: DotIsle-Updater/5.6.3\r\n";
    if (!WinHttpSendRequest(req, hdrs, static_cast<DWORD>(wcslen(hdrs)), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        err = L"连接更新源超时或失败";
        return false;
    }
    DWORD status = 0, statusSize = sizeof(status);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) {
        err = L"更新源返回状态码 " + std::to_wstring(status);
        return false;
    }
    wchar_t finalUrl[2048]{};
    DWORD finalUrlBytes = sizeof(finalUrl);
    if (!WinHttpQueryOption(req, WINHTTP_OPTION_URL, finalUrl, &finalUrlBytes) ||
        !isAllowedUpdaterUrl(finalUrl, allowLoopbackHttp)) {
        err = L"更新源重定向目标不在安全白名单内";
        return false;
    }
    if (resolvedUrl) {
        *resolvedUrl = finalUrl;
        return true;
    }
    uint64_t total = 0;
    wchar_t clBuf[64]{};
    DWORD clSize = sizeof(clBuf);
    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSize, WINHTTP_NO_HEADER_INDEX)) {
        total = _wcstoui64(clBuf, nullptr, 10);
    }

    std::ofstream ofs;
    if (saveToFile) {
        std::error_code ec;
        std::filesystem::create_directories(saveToFile->parent_path(),ec);
        if (ec) { err = L"无法创建本地更新缓存目录"; return false; }
        ofs.open(*saveToFile, std::ios::binary | std::ios::trunc);
        if (!ofs) { err = L"无法创建本地更新缓存文件"; return false; }
    } else {
        body.clear();
    }

    uint64_t received = 0;
    std::vector<char> buf(64 * 1024);
    for (;;) {
        if (cancel && cancel->load(std::memory_order_acquire)) {
            err = L"更新已取消";
            return false;
        }
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) { err = L"读取更新数据失败"; return false; }
        if (avail == 0) break;
        DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, buf.size()));
        DWORD got = 0;
        if (!WinHttpReadData(req, buf.data(), toRead, &got)) { err = L"下载数据中断"; return false; }
        if (got == 0) break;
        received += got;
        if (received > maxBytes) { err = L"更新内容超出大小限制"; return false; }
        if (saveToFile && !ofs.write(buf.data(),static_cast<std::streamsize>(got))) { err = L"无法写入更新缓存"; return false; }
        if (!saveToFile) body.append(buf.data(), got);
        if (progress) progress(received, total);
    }
    if (saveToFile) {
        ofs.close();
        if (!ofs) { err = L"无法完成更新缓存写入"; return false; }
    }
    return true;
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

std::vector<int> parseSemverNums(const std::wstring& v) {
    std::vector<int> out;
    int cur = 0;
    bool has = false;
    for (wchar_t ch : v) {
        if (ch >= L'0' && ch <= L'9') {
            cur = cur * 10 + (ch - L'0');
            has = true;
        } else if (ch == L'.') {
            out.push_back(has ? cur : 0);
            cur = 0;
            has = false;
        } else {
            break;
        }
    }
    if (has) out.push_back(cur);
    while (out.size() < 3) out.push_back(0);
    return out;
}

bool isNewerVersion(const std::wstring& remote, const std::wstring& local) {
    auto r = parseSemverNums(remote);
    auto l = parseSemverNums(local);
    for (size_t i = 0; i < std::min(r.size(), l.size()); ++i) {
        if (r[i] != l[i]) return r[i] > l[i];
    }
    bool rPre = remote.find(L'-') != std::wstring::npos;
    bool lPre = local.find(L'-') != std::wstring::npos;
    if (lPre && !rPre) return true;
    return false;
}

std::wstring extractShaForAsset(const std::string& manifest, const std::wstring& assetName) {
    std::string target = winrt::to_string(assetName);
    std::istringstream iss(manifest);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        std::istringstream ls(line);
        std::string hash, name;
        if (ls >> hash >> name) {
            if (!name.empty() && name[0] == '*') name.erase(0, 1);
            if (name == target && hash.size() == 64) {
                std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return std::wstring(winrt::to_hstring(hash));
            }
        }
    }
    return {};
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
    cancelFlag.store(true, std::memory_order_release);
    if (worker.joinable()) worker.join();
}

void UpdaterService::configure(const Path& dir, std::function<void()> onStateChanged, std::wstring endpoint) {
    std::scoped_lock lock(mu);
    dataDir = dir;
    if (endpoint.starts_with(L"http://127.0.0.1:")) testEndpoint = std::move(endpoint);
    onChanged = std::move(onStateChanged);
}

void UpdaterService::notify() {
    std::function<void()> cb;
    {
        std::scoped_lock lock(mu);
        cb = onChanged;
    }
    if (cb) cb();
}

bool UpdaterService::transferring() const {
    std::scoped_lock lock(mu);
    return st.phase == L"downloading" || st.phase == L"verifying";
}

Object UpdaterService::snapshot() const {
    std::scoped_lock lock(mu);
    Object o;
    o.SetNamedValue(L"phase", str(st.phase));
    o.SetNamedValue(L"version", str(st.version));
    o.SetNamedValue(L"channel", str(st.channel));
    o.SetNamedValue(L"source", str(st.source));
    o.SetNamedValue(L"message", str(st.message));
    o.SetNamedValue(L"receivedBytes", num(static_cast<double>(st.receivedBytes)));
    o.SetNamedValue(L"totalBytes", num(static_cast<double>(st.totalBytes)));
    return o;
}

Object UpdaterService::releaseNotesReply() const {
    std::scoped_lock lock(mu);
    static constexpr const wchar_t* kDefaultNotes =
        L"点屿 DotIsle 5.6.3\n"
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
    if (!httpGetBytes(endpoint, body, 4 * 1024 * 1024, err, &cancelFlag, {}, nullptr, nullptr, allowLoopback)) {
        // GitHub's anonymous API quota is shared across a public IP. The public
        // stable release permalink redirects to the published tag independently.
        if (allowLoopback || source != L"github" || channel != L"stable" || cancelFlag.load()) return false;
        const auto repo = L"https://github.com/" + endpoint.substr(githubApi.size(), endpoint.rfind(L"/releases") - githubApi.size());
        const auto prefix = repo + L"/releases/tag/v";
        std::wstring resolved;
        if (!httpGetBytes(repo + L"/releases/latest", body, 0, err, &cancelFlag, {}, nullptr, &resolved, false) ||
            !resolved.starts_with(prefix)) return false;
        auto version = sanitizeSemverVersion(resolved.substr(prefix.size()));
        if (version.empty() || version.find(L'-') != std::wstring::npos) return false;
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
        if (!allowBeta && (pre || tag.find(L'-') != std::wstring::npos)) continue;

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
    if (workerRunning.load(std::memory_order_acquire)) return;
    {
        std::scoped_lock lock(mu);
        if (st.phase == L"checking" || st.phase == L"downloading" || st.phase == L"verifying" || st.phase == L"applying") return;
    }
    cancelFlag.store(true, std::memory_order_release);
    if (worker.joinable()) worker.join();
    cancelFlag.store(false, std::memory_order_release);
    uint64_t gen = generation.fetch_add(1, std::memory_order_acq_rel) + 1;

    {
        std::scoped_lock lock(mu);
        st = State{};
        st.phase = L"checking";
        st.channel = channel;
        st.source = source;
        st.message = L"正在检查更新…";
    }
    notify();

    workerRunning.store(true,std::memory_order_release);
    worker = std::thread([this, channel, source, gen]() {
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
                st.phase = L"available";
                st.version = found.version;
                st.source = found.source;
                st.releaseNotes = found.notes;
                st.packageUrl = found.packageUrl;
                st.shaUrl = found.shaUrl;
                st.packageName = found.packageName;
                st.message = L"发现新版本 v" + found.version + L"（来源：" + found.source + L"）";
            }
        }
        notify();
    });
}

void UpdaterService::downloadAsync(std::wstring channel, std::wstring source) {
    if (workerRunning.load(std::memory_order_acquire)) return;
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

    cancelFlag.store(true, std::memory_order_release);
    if (worker.joinable()) worker.join();
    cancelFlag.store(false, std::memory_order_release);
    uint64_t gen = generation.fetch_add(1, std::memory_order_acq_rel) + 1;

    {
        std::scoped_lock lock(mu);
        st.phase = L"downloading";
        st.message = L"正在下载新版本 v" + ver;
        st.receivedBytes = 0;
        st.totalBytes = 0;
    }
    notify();

    workerRunning.store(true, std::memory_order_release);
    worker = std::thread([this, pkgUrl, shaUrl, pkgName, ver, cacheDir, gen, allowLoopback]() {
        WorkerDone finished{workerRunning};
        std::wstring err;
        const std::wstring safeVer = sanitizeSemverVersion(ver);
        if (safeVer.empty() || !isAllowedUpdaterUrl(pkgUrl, allowLoopback) ||
            (!shaUrl.empty() && !isAllowedUpdaterUrl(shaUrl, allowLoopback))) {
            {
                std::scoped_lock lock(mu);
                if (generation.load(std::memory_order_acquire) != gen) return;
                st.phase = L"failed";
                st.message = L"更新版本或下载地址未通过安全校验，原程序保持不变";
            }
            notify();
            return;
        }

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

        std::wstring expectedHash;
        if (!shaUrl.empty()) {
            std::string manifest;
            if (httpGetBytes(shaUrl, manifest, 256 * 1024, err, &cancelFlag, {}, nullptr, nullptr, allowLoopback)) {
                expectedHash = extractShaForAsset(manifest, pkgName);
            }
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
            }, &dest, nullptr, allowLoopback);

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
        if (expectedHash.empty() || actual != expectedHash) {
            std::error_code ec;
            std::filesystem::remove(dest, ec);
            {
                std::scoped_lock lock(mu);
                if (generation.load(std::memory_order_acquire) != gen) return;
                st.phase = L"failed";
                st.message = L"更新包 SHA-256 校验失败，原程序保持不变";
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
    });
}

void UpdaterService::cancel() {
    cancelFlag.store(true, std::memory_order_release);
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
