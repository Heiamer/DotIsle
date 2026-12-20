// 纯 C++23 软件更新服务实现（WinHTTP + BCrypt SHA-256 + 独立更新器拉起）。
#include "updater.h"
#include "bcrypt_hash.h"
#include "i18n.h"
#include "updater_security.h"
#include <bcrypt.h>
#include <roapi.h>
#include <winhttp.h>
#include "handles.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>
#include <vector>

namespace island {
namespace {

struct WorkerDone {
    std::atomic<bool>& running;
    ~WorkerDone() { running.store(false, std::memory_order_release); }
};

bool parseUrl(const std::wstring& url, std::wstring& host, INTERNET_PORT& port, std::wstring& path, bool& isHttps,
              bool allowLocalTestHttp) {
    updater_sec::ParsedUpdateUrl parsed;
    if (!updater_sec::isAllowedUpdateUrl(url, allowLocalTestHttp, &parsed)) {
        updater_sec::logRejectedUpdateUrl(L"policy", url);
        return false;
    }
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = ARRAYSIZE(hostBuf);
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = ARRAYSIZE(pathBuf);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) {
        updater_sec::logRejectedUpdateUrl(L"crack-failed", url);
        return false;
    }
    const bool winhttpHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    const bool winhttpHttp = (uc.nScheme == INTERNET_SCHEME_HTTP);
    if (!winhttpHttps && !(allowLocalTestHttp && winhttpHttp)) {
        updater_sec::logRejectedUpdateUrl(L"scheme-rejected", url);
        return false;
    }
    const std::wstring winhttpHost = updater_sec::normalizeAsciiHost(hostBuf);
    if (winhttpHost.empty() || winhttpHost != parsed.host || winhttpHttps != parsed.isHttps ||
        !updater_sec::isAllowedUpdateHost(winhttpHost, allowLocalTestHttp)) {
        updater_sec::logRejectedUpdateUrl(L"host-mismatch", url);
        return false;
    }
    host = winhttpHost;
    port = uc.nPort;
    path = pathBuf;
    isHttps = winhttpHttps;
    return !host.empty();
}

struct ActiveHttpStateRef {
    std::mutex* mtx = nullptr;
    void** session = nullptr;
    void** connect = nullptr;
    void** request = nullptr;
};

class ScopedActiveWinHttp {
public:
    ScopedActiveWinHttp(ActiveHttpStateRef* state, void** slot, const std::atomic<bool>* cancel, HINTERNET h) noexcept
        : state_(state), slot_(slot), handle_(h) {
        if (!handle_ || !state_ || !state_->mtx || !slot_) return;
        HINTERNET toClose = nullptr;
        {
            std::scoped_lock lock(*state_->mtx);
            if (cancel && cancel->load(std::memory_order_acquire)) {
                toClose = std::exchange(handle_, nullptr);
            } else {
                *slot_ = handle_;
            }
        }
        if (toClose) {
            WinHttpCloseHandle(toClose);
        }
    }

    ~ScopedActiveWinHttp() { reset(); }

    ScopedActiveWinHttp(const ScopedActiveWinHttp&) = delete;
    ScopedActiveWinHttp& operator=(const ScopedActiveWinHttp&) = delete;

    HINTERNET get() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return handle_ != nullptr; }

    void reset() noexcept {
        HINTERNET toClose = nullptr;
        if (handle_) {
            if (state_ && state_->mtx && slot_) {
                std::scoped_lock lock(*state_->mtx);
                if (*slot_ == handle_) {
                    *slot_ = nullptr;
                    toClose = handle_;
                }
            } else {
                toClose = handle_;
            }
            handle_ = nullptr;
        }
        if (toClose) {
            WinHttpCloseHandle(toClose);
        }
    }

private:
    ActiveHttpStateRef* state_ = nullptr;
    void** slot_ = nullptr;
    HINTERNET handle_ = nullptr;
};

bool httpGetBytes(const std::wstring& url, std::string& body, size_t maxBytes, std::wstring& err,
                  const std::atomic<bool>* cancel = nullptr,
                  const std::function<void(uint64_t, uint64_t)>& progress = nullptr, const Path* saveToFile = nullptr,
                  std::wstring* resolvedUrl = nullptr, bool allowLocalTestHttp = false,
                  ActiveHttpStateRef* activeHttp = nullptr) {
    auto uTr = [](const char* key, const wchar_t* enFb, const wchar_t* zhFb) {
        return i18n::tr(key, i18n::isEnglish() ? enFb : zhFb);
    };
    auto setCancelled = [&]() {
        err = uTr("updater.err_cancelled", L"Update cancelled", L"更新已取消");
        return false;
    };
    if (cancel && cancel->load(std::memory_order_acquire)) return setCancelled();
    std::wstring host, path;
    INTERNET_PORT port = 0;
    bool isHttps = true;
    if (!parseUrl(url, host, port, path, isHttps, allowLocalTestHttp)) {
        err = uTr("updater.err_invalid_url", L"Invalid or untrusted update URL", L"更新地址不受信任或无效");
        return false;
    }
    ScopedActiveWinHttp session(activeHttp, activeHttp ? activeHttp->session : nullptr, cancel,
                                WinHttpOpen(L"DotIsle-Updater/5.6.3", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        if (cancel && cancel->load(std::memory_order_acquire)) return setCancelled();
        err = uTr("updater.err_init_session", L"Unable to initialize network session", L"无法初始化网络会话");
        return false;
    }
    WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 30000);
    ScopedActiveWinHttp connect(activeHttp, activeHttp ? activeHttp->connect : nullptr, cancel,
                                WinHttpConnect(session.get(), host.c_str(), port, 0));
    if (!connect) {
        if (cancel && cancel->load(std::memory_order_acquire)) return setCancelled();
        err = uTr("updater.err_connect", L"Unable to connect to update server", L"无法连接更新服务器");
        return false;
    }
    DWORD flags = isHttps ? WINHTTP_FLAG_SECURE : 0;
    ScopedActiveWinHttp req(activeHttp, activeHttp ? activeHttp->request : nullptr, cancel,
                            WinHttpOpenRequest(connect.get(), resolvedUrl ? L"HEAD" : L"GET", path.c_str(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!req) {
        if (cancel && cancel->load(std::memory_order_acquire)) return setCancelled();
        err = uTr("updater.err_create_req", L"Unable to create network request", L"无法创建网络请求");
        return false;
    }
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));
    const wchar_t* hdrs =
        L"Accept: application/vnd.github+json, application/json, */*\r\nUser-Agent: DotIsle-Updater/5.6.3\r\n";
    if (!WinHttpSendRequest(req.get(), hdrs, static_cast<DWORD>(wcslen(hdrs)), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr)) {
        if (cancel && cancel->load(std::memory_order_acquire)) return setCancelled();
        err = uTr("updater.err_timeout", L"Connection to update source timed out or failed", L"连接更新源超时或失败");
        return false;
    }
    wchar_t finalUrlBuf[2048]{};
    DWORD finalUrlBytes = sizeof(finalUrlBuf);
    if (!WinHttpQueryOption(req.get(), WINHTTP_OPTION_URL, finalUrlBuf, &finalUrlBytes)) {
        err = L"无法校验更新重定向地址";
        return false;
    }
    const std::wstring finalUrl(finalUrlBuf);
    if (!updater_sec::isAllowedRedirect(url, finalUrl, allowLocalTestHttp)) {
        updater_sec::logRejectedUpdateUrl(L"redirect-policy", finalUrl);
        err = L"更新重定向地址不受信任";
        return false;
    }
    DWORD status = 0, statusSize = sizeof(status);
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) {
        err = uTr("updater.err_http_status", L"Update source returned HTTP ", L"更新源返回状态码 ") +
              std::to_wstring(status);
        return false;
    }
    if (resolvedUrl) {
        *resolvedUrl = finalUrl;
        return true;
    }
    uint64_t total = 0;
    wchar_t clBuf[64]{};
    DWORD clSize = sizeof(clBuf);
    if (WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSize,
                            WINHTTP_NO_HEADER_INDEX)) {
        total = _wcstoui64(clBuf, nullptr, 10);
    }

    std::ofstream ofs;
    if (saveToFile) {
        std::error_code ec;
        std::filesystem::create_directories(saveToFile->parent_path(), ec);
        if (ec) {
            err = i18n::tr("updater.err_cache_dir", L"无法创建本地更新缓存目录");
            return false;
        }
        ofs.open(*saveToFile, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            err = i18n::tr("updater.err_cache_file", L"无法创建本地更新缓存文件");
            return false;
        }
    } else {
        body.clear();
    }

    uint64_t received = 0;
    std::vector<char> buf(64 * 1024);
    for (;;) {
        if (cancel && cancel->load(std::memory_order_acquire)) {
            err = i18n::tr("updater.err_cancelled", L"更新已取消");
            return false;
        }
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req.get(), &avail)) {
            if (cancel && cancel->load(std::memory_order_acquire)) return setCancelled();
            err = i18n::tr("updater.err_read_data", L"读取更新数据失败");
            return false;
        }
        if (avail == 0) break;
        DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, buf.size()));
        DWORD got = 0;
        if (!WinHttpReadData(req.get(), buf.data(), toRead, &got)) {
            if (cancel && cancel->load(std::memory_order_acquire)) return setCancelled();
            err = i18n::tr("updater.err_download_interrupted", L"下载数据中断");
            return false;
        }
        if (got == 0) break;
        received += got;
        if (received > maxBytes) {
            err = i18n::tr("updater.err_size_limit", L"更新内容超出大小限制");
            return false;
        }
        if (saveToFile && !ofs.write(buf.data(), static_cast<std::streamsize>(got))) {
            err = i18n::tr("updater.err_cache_write", L"无法写入更新缓存");
            return false;
        }
        if (!saveToFile) body.append(buf.data(), got);
        if (progress) progress(received, total);
    }
    if (saveToFile) {
        ofs.close();
        if (!ofs) {
            err = i18n::tr("updater.err_cache_finish", L"无法完成更新缓存写入");
            return false;
        }
    }
    return true;
}

std::wstring normalizeVersion(std::wstring_view tag) {
    while (!tag.empty() && (tag.front() == L'v' || tag.front() == L'V' || tag.front() == L' '))
        tag.remove_prefix(1);
    return std::wstring(tag);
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
    while (out.size() < 3)
        out.push_back(0);
    return out;
}

bool isNewerVersion(const std::wstring& remote, const std::wstring& local) {
    auto r = parseSemverNums(remote);
    auto l = parseSemverNums(local);
    for (size_t i = 0; i < std::min(r.size(), l.size()); ++i) {
        if (r[i] != l[i]) return r[i] > l[i];
    }
    bool rPre = remote.contains(L'-');
    bool lPre = local.contains(L'-');
    if (lPre && !rPre) return true;
    return false;
}

std::wstring extractShaForAsset(const std::string& manifest, const std::wstring& assetName) {
    return updater_sec::asciiToWide(updater_sec::extractShaForAssetUtf8(manifest, winrt::to_string(assetName)));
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
        while (!rest.empty() && rest.back() == L'/')
            rest.pop_back();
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
    return L"https://api.gitcode.com/api/v5/repos/" + (slug.empty() ? L"Heiamer/Dotisle" : slug) +
           L"/releases?per_page=30";
}

Path executableDir() {
    wchar_t buf[32768]{};
    GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    return Path(buf).parent_path();
}

} // namespace

UpdaterService::~UpdaterService() {
    cancelFlag.store(true, std::memory_order_release);
    abortActiveHttp();
    if (worker.joinable()) worker.join();
}

void UpdaterService::abortActiveHttp() const {
    HINTERNET req = nullptr;
    HINTERNET conn = nullptr;
    HINTERNET sess = nullptr;
    {
        std::scoped_lock lock(activeHttp.mtx);
        req = static_cast<HINTERNET>(std::exchange(activeHttp.request, nullptr));
        conn = static_cast<HINTERNET>(std::exchange(activeHttp.connect, nullptr));
        sess = static_cast<HINTERNET>(std::exchange(activeHttp.session, nullptr));
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    if (sess) WinHttpCloseHandle(sess);
}

void UpdaterService::configure(const Path& dir, std::function<void()> onStateChanged, std::wstring endpoint,
                               std::wstring pubKeyHex) {
    std::scoped_lock lock(mu);
    dataDir = dir;
    testEndpoint.clear();
    testPublicKeyHex.clear();
#if defined(DOTISLE_ENABLE_TEST_HOOKS) && DOTISLE_ENABLE_TEST_HOOKS
    if (endpoint.starts_with(L"http://127.0.0.1:") && updater_sec::isAllowedUpdateUrl(endpoint, true)) {
        testEndpoint = std::move(endpoint);
        if (!pubKeyHex.empty()) testPublicKeyHex = std::move(pubKeyHex);
    }
#else
    (void)endpoint;
    (void)pubKeyHex;
#endif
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

bool UpdaterService::hasAvailableUpdate() const {
    std::scoped_lock lock(mu);
    return st.phase == L"available" || st.phase == L"ready";
}

std::wstring UpdaterService::availableVersion() const {
    std::scoped_lock lock(mu);
    if (st.phase == L"available" || st.phase == L"ready") return st.version;
    return {};
}

Object UpdaterService::snapshot() const {
    std::scoped_lock lock(mu);
    Object o;
    o.SetNamedValue(L"phase", str(st.phase));
    o.SetNamedValue(L"version", str(st.version));
    o.SetNamedValue(L"channel", str(st.channel));
    o.SetNamedValue(L"source", str(st.source));
    o.SetNamedValue(L"message", str(st.message));
    o.SetNamedValue(L"releaseNotes", str(st.releaseNotes));
    o.SetNamedValue(L"receivedBytes", num(static_cast<double>(st.receivedBytes)));
    o.SetNamedValue(L"totalBytes", num(static_cast<double>(st.totalBytes)));
    return o;
}

Object UpdaterService::releaseNotesReply() const {
    std::scoped_lock lock(mu);
    static constexpr const wchar_t* kDefaultNotes = L"点屿 DotIsle 5.6.3\n"
                                                    L"优化灵动岛展开动画、双行歌词和倒计时，更新常驻条与卫星岛。\n"
                                                    L"桌面小组件支持网格对齐，AI 额度使用透明品牌图标。";
    Object o;
    o.SetNamedValue(L"version", str(st.version));
    o.SetNamedValue(L"channel", str(st.channel));
    o.SetNamedValue(L"source", str(st.source));
    o.SetNamedValue(L"releaseNotes", str(st.releaseNotes.empty() ? kDefaultNotes : st.releaseNotes));
    return o;
}

bool UpdaterService::querySource(const std::wstring& source, const std::wstring& channel, ReleaseInfo& out,
                                 std::wstring& err) const {
    std::string body;
#if defined(DOTISLE_ENABLE_TEST_HOOKS) && DOTISLE_ENABLE_TEST_HOOKS
    const bool allowLocalTestHttp = !testEndpoint.empty();
    auto endpoint = allowLocalTestHttp ? testEndpoint : repoEndpointFor(source, executableDir());
#else
    const bool allowLocalTestHttp = false;
    auto endpoint = repoEndpointFor(source, executableDir());
#endif
    ActiveHttpStateRef httpRef{&activeHttp.mtx, &activeHttp.session, &activeHttp.connect, &activeHttp.request};
    if (!httpGetBytes(endpoint, body, 4 * 1024 * 1024, err, &cancelFlag, nullptr, nullptr, nullptr, allowLocalTestHttp,
                      &httpRef)) {
        // GitHub's anonymous API quota is shared across a public IP. The public
        // stable release permalink redirects to the published tag independently.
        if (allowLocalTestHttp || source != L"github" || channel != L"stable" || cancelFlag.load()) return false;
        const auto repo =
            L"https://github.com/" + endpoint.substr(githubApi.size(), endpoint.rfind(L"/releases") - githubApi.size());
        const auto prefix = repo + L"/releases/tag/v";
        std::wstring resolved;
        if (!httpGetBytes(repo + L"/releases/latest", body, 0, err, &cancelFlag, {}, nullptr, &resolved, false,
                          &httpRef) ||
            !resolved.starts_with(prefix))
            return false;
        auto version = resolved.substr(prefix.size());
        if (!isValidVersionTag(version) || version.contains(L'-')) return false;
        auto base = repo + L"/releases/download/v" + version + L"/";
        auto stem = L"LyricIsland-" + version;
        auto package = stem + L"-Portable.zip";
        const std::wstring pkgUrl = base + package;
        const std::wstring shaUrl = base + stem + L"-SHA256.txt";
        const std::wstring shaSigUrl = shaUrl + L".sig";
        if (!updater_sec::isAllowedUpdateUrl(pkgUrl, false) || !updater_sec::isAllowedUpdateUrl(shaUrl, false) ||
            !updater_sec::isAllowedUpdateUrl(shaSigUrl, false)) {
            err = L"更新下载地址不受信任";
            return false;
        }
        out = {version, L"正式版更新说明\n" + resolved, source, pkgUrl, shaUrl, shaSigUrl, package};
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
        if (!isValidVersionTag(tag)) continue;
        if (!allowBeta && (pre || tag.contains(L'-'))) continue;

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
                if (url.empty()) continue;
                const bool isSha = (name == L"LyricIsland-" + tag + L"-SHA256.txt");
                const bool isShaSig = (name == L"LyricIsland-" + tag + L"-SHA256.txt.sig");
                const bool isPkg = (name == L"LyricIsland-" + tag + L"-Portable.zip");
                if (!isSha && !isShaSig && !isPkg) continue;
                if (!updater_sec::isAllowedUpdateUrl(url, allowLocalTestHttp)) {
                    updater_sec::logRejectedUpdateUrl(L"asset-url", url);
                    continue;
                }
                if (isSha) {
                    info.shaUrl = url;
                } else if (isShaSig) {
                    info.shaSigUrl = url;
                } else if (isPkg) {
                    info.packageUrl = url;
                    info.packageName = name;
                }
            }
        }
        if (info.packageUrl.empty() || info.shaUrl.empty() || info.shaSigUrl.empty()) continue;
        if (out.version.empty() || isNewerVersion(info.version, out.version)) out = std::move(info);
    }
    if (!out.version.empty()) return true;
    err = i18n::tr("updater.err_no_releases",
                   i18n::isEnglish() ? L"No available releases from this update source" : L"该更新源暂无可用发行版本");
    return false;
}

void UpdaterService::checkAsync(std::wstring channel, std::wstring source) {
    {
        std::scoped_lock lock(mu);
        if (st.phase == L"checking" || st.phase == L"downloading" || st.phase == L"verifying" ||
            st.phase == L"applying")
            return;
    }
    if (workerRunning.load(std::memory_order_acquire) && !cancelFlag.load(std::memory_order_acquire)) return;
    cancelFlag.store(true, std::memory_order_release);
    abortActiveHttp();
    if (worker.joinable()) worker.join();
    cancelFlag.store(false, std::memory_order_release);
    uint64_t gen = generation.fetch_add(1, std::memory_order_acq_rel) + 1;

    {
        std::scoped_lock lock(mu);
        st = State{};
        st.phase = L"checking";
        st.channel = channel;
        st.source = source;
        st.message = i18n::tr("updater.checking", i18n::isEnglish() ? L"Checking for updates…" : L"正在检查更新…");
    }
    notify();

    workerRunning.store(true, std::memory_order_release);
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

        const bool en = i18n::isEnglish();
        ReleaseInfo found;
        std::wstring lastErr =
            i18n::tr("updater.err_connect_source", en ? L"Unable to connect to update source" : L"无法连接更新源");
        bool ok = false;
        for (const auto& s : order) {
            if (cancelFlag.load(std::memory_order_acquire) || generation.load(std::memory_order_acquire) != gen) break;
            try {
                ReleaseInfo candidate;
                if (!querySource(s, channel, candidate, lastErr)) continue;
                if (!ok || isNewerVersion(candidate.version, found.version)) found = std::move(candidate);
                ok = true;
                if (isNewerVersion(found.version, kCurrentVersion) ||
                    (s == L"github" && found.version == kCurrentVersion))
                    break;
            } catch (...) {
                lastErr =
                    i18n::tr("updater.err_parse_release",
                             en ? L"Unable to parse release metadata from update source" : L"无法解析更新源的发行信息");
            }
        }
        if (SUCCEEDED(init)) RoUninitialize();

        {
            std::scoped_lock lock(mu);
            if (generation.load(std::memory_order_acquire) != gen) return;
            if (!ok) {
                st.phase = L"failed";
                st.message =
                    i18n::tr("updater.check_failed_prefix", en ? L"Update check failed: " : L"检查更新失败：") +
                    lastErr;
            } else if (!isNewerVersion(found.version, kCurrentVersion)) {
                st.phase = L"upToDate";
                st.version = kCurrentVersion;
                st.source = found.source;
                st.releaseNotes = found.notes;
                st.message =
                    i18n::tr("updater.up_to_date_prefix", en ? L"Already up to date: v" : L"当前已是最新版本 v") +
                    std::wstring(kCurrentVersion);
            } else {
                st.phase = L"available";
                st.version = found.version;
                st.source = found.source;
                st.releaseNotes = found.notes;
                st.packageUrl = found.packageUrl;
                st.shaUrl = found.shaUrl;
                st.shaSigUrl = found.shaSigUrl;
                st.packageName = found.packageName;
                st.message = en ? (i18n::tr("updater.found_prefix", L"Update available: v") + found.version + L" (" +
                                   found.source + L")")
                                : (i18n::tr("updater.found_prefix", L"发现新版本 v") + found.version + L"（来源：" +
                                   found.source + L"）");
            }
        }
        notify();
    });
}

void UpdaterService::downloadAsync(std::wstring channel, std::wstring source) {
    if (workerRunning.load(std::memory_order_acquire) && !cancelFlag.load(std::memory_order_acquire)) return;
    std::wstring pkgUrl, shaUrl, shaSigUrl, pkgName, ver;
    std::string testPubKeyAscii;
    bool allowLocalTestHttp = false;
    Path cacheDir;
    {
        std::scoped_lock lock(mu);
        if (st.phase == L"checking" || st.phase == L"downloading" || st.phase == L"verifying" ||
            st.phase == L"applying")
            return;
        pkgUrl = st.packageUrl;
        shaUrl = st.shaUrl;
        shaSigUrl = st.shaSigUrl;
        pkgName = st.packageName;
        ver = st.version;
#if defined(DOTISLE_ENABLE_TEST_HOOKS) && DOTISLE_ENABLE_TEST_HOOKS
        allowLocalTestHttp = !testEndpoint.empty();
        if (allowLocalTestHttp && !testPublicKeyHex.empty()) {
            testPubKeyAscii = updater_sec::wideToAscii(testPublicKeyHex);
        }
#endif
        cacheDir = dataDir.empty() ? (executableDir() / L"Data" / L"UpdateCache") : (dataDir / L"Cache" / L"Updates");
    }
    if (pkgUrl.empty()) {
        checkAsync(std::move(channel), std::move(source));
        return;
    }
    if (!isValidVersionTag(ver)) {
        {
            std::scoped_lock lock(mu);
            st.phase = L"failed";
            st.message = L"更新版本号格式无效，已拒绝下载";
        }
        notify();
        return;
    }

    cancelFlag.store(true, std::memory_order_release);
    abortActiveHttp();
    if (worker.joinable()) worker.join();
    cancelFlag.store(false, std::memory_order_release);
    uint64_t gen = generation.fetch_add(1, std::memory_order_acq_rel) + 1;

    {
        std::scoped_lock lock(mu);
        st.phase = L"downloading";
        st.message =
            i18n::tr("updater.downloading_new_prefix", i18n::isEnglish() ? L"Downloading v" : L"正在下载新版本 v") +
            ver;
        st.receivedBytes = 0;
        st.totalBytes = 0;
    }
    notify();

    workerRunning.store(true, std::memory_order_release);
    worker = std::thread(
        [this, pkgUrl, shaUrl, shaSigUrl, pkgName, ver, cacheDir, gen, allowLocalTestHttp, testPubKeyAscii]() {
            WorkerDone finished{workerRunning};
            auto failDownload = [&](const std::wstring& msg) {
                {
                    std::scoped_lock lock(mu);
                    if (generation.load(std::memory_order_acquire) != gen) return;
                    st.phase = cancelFlag.load(std::memory_order_acquire) ? L"idle" : L"failed";
                    st.message = cancelFlag.load(std::memory_order_acquire) ? L"更新已取消，原程序保持不变" : msg;
                }
                notify();
            };

            ActiveHttpStateRef httpRef{&activeHttp.mtx, &activeHttp.session, &activeHttp.connect, &activeHttp.request};
            std::wstring err;
            std::string manifest;
            std::string manifestSig;
            if (shaUrl.empty() || shaSigUrl.empty() ||
                !httpGetBytes(shaUrl, manifest, 256 * 1024, err, &cancelFlag, nullptr, nullptr, nullptr,
                              allowLocalTestHttp, &httpRef) ||
                !httpGetBytes(shaSigUrl, manifestSig, 4 * 1024, err, &cancelFlag, nullptr, nullptr, nullptr,
                              allowLocalTestHttp, &httpRef)) {
                failDownload(L"无法获取已签名的更新校验清单：" + err);
                return;
            }
            if (!updater_sec::verifyManifestSignature(manifest, manifestSig, testPubKeyAscii)) {
                failDownload(L"更新清单签名校验失败，原程序保持不变");
                return;
            }
            const std::wstring expectedHash = extractShaForAsset(manifest, pkgName);
            if (expectedHash.empty()) {
                failDownload(L"更新清单缺少目标安装包摘要，原程序保持不变");
                return;
            }

            Path dest = cacheDir / (L"DotIsle-" + ver + L"-update.zip");
            if (!isDirectChildPath(cacheDir, dest)) {
                {
                    std::scoped_lock lock(mu);
                    if (generation.load(std::memory_order_acquire) != gen) return;
                    st.phase = L"failed";
                    st.message = L"更新缓存路径无效，已拒绝下载";
                }
                notify();
                return;
            }
            ULONGLONG lastNotify = 0;
            std::string unused;
            bool dlOk = httpGetBytes(
                pkgUrl, unused, 512ULL * 1024 * 1024, err, &cancelFlag,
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
                },
                &dest, nullptr, allowLocalTestHttp, &httpRef);

            const bool en = i18n::isEnglish();
            if (!dlOk) {
                std::error_code ec;
                std::filesystem::remove(dest, ec);
                if (cancelFlag.load(std::memory_order_acquire)) {
                    {
                        std::scoped_lock lock(mu);
                        if (generation.load(std::memory_order_acquire) != gen) return;
                        st.phase = L"idle";
                        st.message =
                            i18n::tr("updater.cancelled_preserved",
                                     en ? L"Update cancelled; original app preserved" : L"更新已取消，原程序保持不变");
                    }
                    notify();
                } else {
                    failDownload(i18n::tr("updater.download_failed_prefix", en ? L"Download failed: " : L"下载失败：") +
                                 err);
                }
                return;
            }

            {
                std::scoped_lock lock(mu);
                if (generation.load(std::memory_order_acquire) != gen) return;
                st.phase = L"verifying";
                st.message = i18n::tr("updater.verifying_integrity",
                                      en ? L"Verifying update package integrity…" : L"正在校验更新包完整性…");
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
                    st.message = i18n::tr("updater.sha_failed_preserved",
                                          en ? L"Package SHA-256 verification failed; original app preserved"
                                             : L"更新包 SHA-256 校验失败，原程序保持不变");
                }
                notify();
                return;
            }

            const Path destManifest = cacheDir / (L"DotIsle-" + ver + L"-SHA256.txt");
            const Path destManifestSig = cacheDir / (L"DotIsle-" + ver + L"-SHA256.txt.sig");
            if (!isDirectChildPath(cacheDir, destManifest) || !isDirectChildPath(cacheDir, destManifestSig)) {
                std::error_code ec;
                std::filesystem::remove(dest, ec);
                failDownload(L"更新清单缓存路径无效，已拒绝保存");
                return;
            }
            auto writeFileBytes = [](const Path& p, const std::string& content) -> bool {
                std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
                if (!ofs) return false;
                ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
                ofs.close();
                return static_cast<bool>(ofs);
            };
            if (!writeFileBytes(destManifest, manifest) || !writeFileBytes(destManifestSig, manifestSig)) {
                std::error_code ec;
                std::filesystem::remove(dest, ec);
                std::filesystem::remove(destManifest, ec);
                std::filesystem::remove(destManifestSig, ec);
                failDownload(L"无法保存已校验的更新清单与签名");
                return;
            }

            {
                std::scoped_lock lock(mu);
                if (generation.load(std::memory_order_acquire) != gen) return;
                st.phase = L"ready";
                st.stagedFile = dest.wstring();
                st.stagedManifestFile = destManifest.wstring();
                st.stagedManifestSigFile = destManifestSig.wstring();
                st.expectedSha256 = actual;
                st.message =
                    L"v" + ver +
                    i18n::tr("updater.ready_suffix", en ? L" downloaded and verified — click to install and restart"
                                                        : L" 已下载并校验完成，点击立即安装并重启");
            }
            notify();
        });
}

void UpdaterService::cancel() {
    cancelFlag.store(true, std::memory_order_release);
    generation.fetch_add(1, std::memory_order_acq_rel);
    abortActiveHttp();
    {
        std::scoped_lock lock(mu);
        st.phase = L"idle";
        st.message =
            i18n::tr("updater.cancelled_preserved",
                     i18n::isEnglish() ? L"Update cancelled; original app preserved" : L"更新已取消，原程序保持不变");
        st.receivedBytes = 0;
        st.totalBytes = 0;
    }
    notify();
}

bool UpdaterService::launchInstall(const Path& appDir, std::wstring& outMessage, const std::wstring& displayId) {
    std::wstring staged, stagedManifest, stagedManifestSig, ver, sha;
    const bool en = i18n::isEnglish();
    {
        std::scoped_lock lock(mu);
        if (st.phase != L"ready" || st.stagedFile.empty() || st.stagedManifestFile.empty() ||
            st.stagedManifestSigFile.empty()) {
            outMessage =
                i18n::tr("updater.err_no_staged", en ? L"No staged update package is ready" : L"尚无已就绪的更新包");
            return false;
        }
        staged = st.stagedFile;
        stagedManifest = st.stagedManifestFile;
        stagedManifestSig = st.stagedManifestSigFile;
        ver = st.version;
        sha = st.expectedSha256;
    }
    if (!isValidVersionTag(ver)) {
        outMessage = L"更新版本号格式无效，已拒绝安装";
        return false;
    }
    Path updaterExe = appDir / L"DotIsle.Updater.exe";
    if (!std::filesystem::exists(updaterExe)) {
        outMessage = i18n::tr("updater.err_missing_exe",
                              en ? L"Missing DotIsle.Updater.exe" : L"缺少更新程序 DotIsle.Updater.exe");
        return false;
    }
    // 将更新器复制到临时目录运行，避免热替换自身文件被占用；复制失败时严禁静默回退到 targetDir 自锁
    const Path stagedDir = Path(staged).parent_path();
    Path tempExe = stagedDir / L"DotIsle.Updater.run.exe";
    std::error_code ec;
    bool copiedTemp = false;
    if (isDirectChildPath(stagedDir, tempExe)) {
        std::filesystem::copy_file(updaterExe, tempExe, std::filesystem::copy_options::overwrite_existing, ec);
        copiedTemp = !ec;
    }
    if (!copiedTemp) {
        outMessage = i18n::tr("updater.err_copy_updater", en ? L"Unable to copy DotIsle Updater to temporary directory"
                                                             : L"无法复制更新程序到临时目录，已终止安装");
        return false;
    }
    const Path& runExe = tempExe;

    const std::wstring runExeStr = runExe.wstring();
    const std::wstring appDirStr = appDir.wstring();
    const std::wstring pidStr = std::to_wstring(GetCurrentProcessId());
    const std::wstring langStr = i18n::currentLocaleW();
    std::wstring cmd = joinWindowsArgs({
        runExeStr,
        L"--apply",
        L"--pid",
        pidStr,
        L"--target",
        appDirStr,
        L"--package",
        staged,
        L"--version",
        ver,
        L"--sha256",
        sha,
        L"--manifest",
        stagedManifest,
        L"--manifest-sig",
        stagedManifestSig,
        L"--lang",
        langStr,
    });
    std::wstring cleanDisplay;
    cleanDisplay.reserve(displayId.size());
    for (wchar_t ch : displayId) {
        if (ch != L'"' && ch != L'\r' && ch != L'\n') cleanDisplay.push_back(ch);
    }
    while (!cleanDisplay.empty() && cleanDisplay.back() == L'\\')
        cleanDisplay.pop_back();
    if (!cleanDisplay.empty()) {
        cmd += L" ";
        cmd += joinWindowsArgs({L"--display", cleanDisplay});
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(runExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, appDir.c_str(), &si, &pi)) {
        outMessage =
            i18n::tr("updater.err_start_updater", en ? L"Unable to launch DotIsle Updater" : L"无法启动点屿更新器");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    {
        std::scoped_lock lock(mu);
        st.phase = L"applying";
        st.message =
            i18n::tr("updater.handing_off_prefix", en ? L"Handing off to updater for v" : L"正在交由更新器安装 v") +
            ver + L"…";
    }
    notify();
    outMessage =
        i18n::tr("updater.exiting_for_update", en ? L"Exiting DotIsle to install update" : L"正在退出主程序并安装更新");
    return true;
}

} // namespace island
