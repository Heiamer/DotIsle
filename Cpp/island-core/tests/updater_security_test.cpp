// DotIsle OTA 更新器 P0+P1 安全加固单元测试（跨平台纯 C++23，Release 安全 CHECK 宏，支持 Linux ASan/UBSan 与 Windows MSVC CTest）。
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "updater_http.h"
#endif

#include "updater_security.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(cond, msg)                                                 \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg); \
            ++g_failures;                                                \
        }                                                                \
    } while (0)

namespace {

// 模拟 Windows CommandLineToArgvW 参数解析规则，用于跨平台往返验证 quoteWinArg。
std::vector<std::wstring> parseWinCommandLine(std::wstring_view cmd) {
    std::vector<std::wstring> args;
    size_t i = 0;
    const size_t n = cmd.size();
    while (i < n) {
        while (i < n && (cmd[i] == L' ' || cmd[i] == L'\t')) ++i;
        if (i >= n) break;
        std::wstring arg;
        bool inQuotes = false;
        while (i < n) {
            if (!inQuotes && (cmd[i] == L' ' || cmd[i] == L'\t')) break;
            if (cmd[i] == L'\\') {
                size_t bs = 0;
                while (i < n && cmd[i] == L'\\') {
                    ++bs;
                    ++i;
                }
                if (i < n && cmd[i] == L'"') {
                    arg.append(bs / 2, L'\\');
                    if (bs % 2 == 1) {
                        arg.push_back(L'"');
                    } else {
                        inQuotes = !inQuotes;
                    }
                    ++i;
                } else {
                    arg.append(bs, L'\\');
                }
            } else if (cmd[i] == L'"') {
                inQuotes = !inQuotes;
                ++i;
            } else {
                arg.push_back(cmd[i]);
                ++i;
            }
        }
        args.push_back(std::move(arg));
    }
    return args;
}

#ifdef _WIN32
class LocalHttpServer {
public:
    using Handler = std::function<std::string(const std::string& method, const std::string& path)>;

    explicit LocalHttpServer(Handler handler) : handler_(std::move(handler)) {
        listenSock_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listenSock_ == INVALID_SOCKET) return;

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(listenSock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
            ::listen(listenSock_, 16) != 0) {
            ::closesocket(listenSock_);
            listenSock_ = INVALID_SOCKET;
            return;
        }

        int addrLen = sizeof(addr);
        if (::getsockname(listenSock_, reinterpret_cast<sockaddr*>(&addr), &addrLen) != 0) {
            ::closesocket(listenSock_);
            listenSock_ = INVALID_SOCKET;
            return;
        }
        port_ = ::ntohs(addr.sin_port);

        worker_ = std::thread([this]() { serveLoop(); });
    }

    ~LocalHttpServer() {
        stop_.store(true, std::memory_order_release);
        if (worker_.joinable()) worker_.join();
        if (listenSock_ != INVALID_SOCKET) {
            ::closesocket(listenSock_);
            listenSock_ = INVALID_SOCKET;
        }
    }

    LocalHttpServer(const LocalHttpServer&) = delete;
    LocalHttpServer& operator=(const LocalHttpServer&) = delete;

    uint16_t port() const { return port_; }
    int requestCount() const { return requests_.load(std::memory_order_acquire); }

private:
    void serveLoop() {
        while (!stop_.load(std::memory_order_acquire)) {
            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(listenSock_, &readSet);
            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 50000; // 50ms poll interval for fast clean shutdown
            const int sel = ::select(0, &readSet, nullptr, nullptr, &tv);
            if (sel <= 0) continue;

            SOCKET client = ::accept(listenSock_, nullptr, nullptr);
            if (client == INVALID_SOCKET) continue;

            DWORD timeoutMs = 2000;
            ::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
            ::setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

            requests_.fetch_add(1, std::memory_order_acq_rel);

            std::string reqData;
            char buf[2048];
            while (reqData.find("\r\n\r\n") == std::string::npos && reqData.size() < 16384) {
                const int got = ::recv(client, buf, sizeof(buf), 0);
                if (got <= 0) break;
                reqData.append(buf, static_cast<size_t>(got));
            }

            std::string method, path;
            {
                std::istringstream iss(reqData);
                iss >> method >> path;
            }
            const std::string resp = handler_ ? handler_(method, path) : "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            size_t sentTotal = 0;
            while (sentTotal < resp.size()) {
                const int sent = ::send(client, resp.data() + sentTotal,
                                        static_cast<int>(resp.size() - sentTotal), 0);
                if (sent <= 0) break;
                sentTotal += static_cast<size_t>(sent);
            }
            ::shutdown(client, SD_SEND);
            ::closesocket(client);
        }
    }

    Handler handler_;
    SOCKET listenSock_ = INVALID_SOCKET;
    uint16_t port_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<int> requests_{0};
    std::thread worker_;
};

void runWinHttpRedirectIntegrationTests() {
    WSADATA wsa{};
    const bool wsaOk = (::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    CHECK(wsaOk, "WSAStartup succeeded");
    if (!wsaOk) return;

    struct WsaGuard {
        ~WsaGuard() { ::WSACleanup(); }
    } wsaGuard;

    LocalHttpServer disallowedServer([](const std::string&, const std::string&) {
        return std::string("HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\nEVIL");
    });
    CHECK(disallowedServer.port() != 0, "disallowedServer bound ephemeral port");

    const std::string disallowedPortStr = std::to_string(disallowedServer.port());
    const std::string payload = "DOTISLE-ZIP-OK";

    LocalHttpServer primaryServer([disallowedPortStr, payload](const std::string& method, const std::string& path) -> std::string {
        if (path == "/head-evil-https" || path == "/get-evil-https") {
            return "HTTP/1.1 302 Found\r\nLocation: https://localhost:" + disallowedPortStr +
                   "/evil\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        }
        if (path == "/head-evil-http" || path == "/dl-evil-http") {
            const std::string code = (path == "/dl-evil-http") ? "307 Temporary Redirect" : "302 Found";
            return "HTTP/1.1 " + code + "\r\nLocation: http://localhost:" + disallowedPortStr +
                   "/evil\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        }
        if (path == "/releases/latest") {
            return "HTTP/1.1 302 Found\r\nLocation: /releases/tag/v5.6.4\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        }
        if (path == "/releases/tag/v5.6.4") {
            return "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        }
        if (path == "/dl/start") {
            return "HTTP/1.1 301 Moved Permanently\r\nLocation: sub/step2\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        }
        if (path == "/dl/sub/step2") {
            return "HTTP/1.1 308 Permanent Redirect\r\nLocation: /final.zip\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        }
        if (path == "/final.zip") {
            if (method == "HEAD") {
                return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(payload.size()) +
                       "\r\nConnection: close\r\n\r\n";
            }
            return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(payload.size()) +
                   "\r\nConnection: close\r\n\r\n" + payload;
        }
        if (path == "/loop") {
            return "HTTP/1.1 302 Found\r\nLocation: /loop\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        }
        if (path == "/no-loc") {
            return "HTTP/1.1 302 Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        }
        return "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    });
    CHECK(primaryServer.port() != 0, "primaryServer bound ephemeral port");
    if (primaryServer.port() == 0 || disallowedServer.port() == 0) return;

    const std::wstring base = L"http://127.0.0.1:" + std::to_wstring(primaryServer.port());

    // 1. HEAD 重定向到非白名单 HTTPS 主机：必须在发请求前拦截，目标主机收到 0 个请求
    {
        std::string body;
        std::wstring err, resolved;
        const bool ok = island::updaterHttpGetBytes(base + L"/head-evil-https", body, 0, err, nullptr, {}, nullptr,
                                                    &resolved, true);
        CHECK(!ok, "HEAD redirect to disallowed HTTPS host rejected");
        CHECK(resolved.empty(), "HEAD disallowed redirect leaves resolvedUrl empty");
        CHECK(disallowedServer.requestCount() == 0, "disallowed host received 0 requests on HEAD HTTPS redirect");
    }

    // 2. HEAD 重定向到非白名单 HTTP 主机：目标主机收到 0 个请求
    {
        std::string body;
        std::wstring err, resolved;
        const bool ok = island::updaterHttpGetBytes(base + L"/head-evil-http", body, 0, err, nullptr, {}, nullptr,
                                                    &resolved, true);
        CHECK(!ok, "HEAD redirect to disallowed HTTP host rejected");
        CHECK(disallowedServer.requestCount() == 0, "disallowed host received 0 requests on HEAD HTTP redirect");
    }

    // 3. GET 重定向到非白名单 HTTPS 主机：目标主机收到 0 个请求
    {
        std::string body;
        std::wstring err;
        const bool ok = island::updaterHttpGetBytes(base + L"/get-evil-https", body, 65536, err, nullptr, {}, nullptr,
                                                    nullptr, true);
        CHECK(!ok, "GET redirect to disallowed HTTPS host rejected");
        CHECK(body.empty(), "GET disallowed redirect yields empty body");
        CHECK(disallowedServer.requestCount() == 0, "disallowed host received 0 requests on GET HTTPS redirect");
    }

    // 4. GET 文件下载路径重定向到非白名单主机：目标主机收到 0 个请求且不落盘
    {
        std::error_code ec;
        const fs::path dlDir = fs::temp_directory_path(ec) / L"dotisle_updater_redirect_test";
        fs::remove_all(dlDir, ec);
        const fs::path evilDest = dlDir / L"evil.zip";
        std::string body;
        std::wstring err;
        const bool ok = island::updaterHttpGetBytes(base + L"/dl-evil-http", body, 65536, err, nullptr, {}, &evilDest,
                                                    nullptr, true);
        CHECK(!ok, "download redirect to disallowed host rejected");
        CHECK(!fs::exists(evilDest, ec), "disallowed download did not create local file");
        CHECK(disallowedServer.requestCount() == 0, "disallowed host received 0 requests on download redirect");

        // 5. GET 文件下载路径允许白名单内多跳相对/根相对重定向（301 -> 308 -> 200）
        const fs::path goodDest = dlDir / L"good.zip";
        const bool dlOk = island::updaterHttpGetBytes(base + L"/dl/start", body, 65536, err, nullptr, {}, &goodDest,
                                                      nullptr, true);
        CHECK(dlOk, "download allowed multi-hop relative redirect succeeded");
        if (dlOk) {
            std::ifstream ifs(goodDest, std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            CHECK(content == payload, "downloaded payload matches after multi-hop redirect");
        }
        fs::remove_all(dlDir, ec);
    }

    // 6. HEAD 允许白名单内相对重定向并返回最终 URL
    {
        std::string body;
        std::wstring err, resolved;
        const bool ok = island::updaterHttpGetBytes(base + L"/releases/latest", body, 0, err, nullptr, {}, nullptr,
                                                    &resolved, true);
        CHECK(ok, "HEAD allowed relative redirect succeeded");
        CHECK(resolved == base + L"/releases/tag/v5.6.4", "HEAD resolvedUrl matches final redirected URL");
    }

    // 7. 无限重定向环路触发最大跳数限制
    {
        std::string body;
        std::wstring err;
        const bool ok = island::updaterHttpGetBytes(base + L"/loop", body, 65536, err, nullptr, {}, nullptr, nullptr,
                                                    true);
        CHECK(!ok, "redirect loop rejected after max hops");
    }

    // 8. 缺少 Location 头的 302 响应被拒绝
    {
        std::string body;
        std::wstring err;
        const bool ok = island::updaterHttpGetBytes(base + L"/no-loc", body, 65536, err, nullptr, {}, nullptr, nullptr,
                                                    true);
        CHECK(!ok, "302 without Location header rejected");
    }

    CHECK(disallowedServer.requestCount() == 0, "final check: disallowed host received 0 requests across all tests");

    // 9. 协作取消测试：服务端挂起不响应时，CancelGroup::cancel() 必须在 <1.5s 内中止 WinHTTP 请求
    {
        std::atomic<bool> releaseHang{false};
        SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        CHECK(listenSock != INVALID_SOCKET, "hang test listen socket created");
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        int bound = bind(listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        CHECK(bound == 0, "hang test bind succeeded");
        sockaddr_in boundAddr{};
        int boundLen = sizeof(boundAddr);
        getsockname(listenSock, reinterpret_cast<sockaddr*>(&boundAddr), &boundLen);
        const uint16_t hangPort = ntohs(boundAddr.sin_port);
        CHECK(listen(listenSock, 4) == 0, "hang test listen succeeded");

        std::thread hangServer([&]() {
            SOCKET client = accept(listenSock, nullptr, nullptr);
            if (client != INVALID_SOCKET) {
                char buf[1024];
                (void)recv(client, buf, sizeof(buf), 0);
                while (!releaseHang.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                closesocket(client);
            }
            closesocket(listenSock);
        });

        island::calendar::CancelGroup cancelGroup;
        std::string body;
        std::wstring err;
        bool ok = true;
        const std::wstring hangUrl = L"http://127.0.0.1:" + std::to_wstring(hangPort) + L"/hang";

        std::thread reqThread([&]() {
            ok = island::updaterHttpGetBytes(hangUrl, body, 65536, err, nullptr, {}, nullptr, nullptr, true,
                                             &cancelGroup);
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const auto cancelAt = std::chrono::steady_clock::now();
        cancelGroup.cancel();
        reqThread.join();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - cancelAt).count();

        releaseHang.store(true, std::memory_order_release);
        hangServer.join();

        CHECK(!ok, "hung WinHTTP request aborted by CancelGroup");
        CHECK(elapsedMs < 1500, "hung WinHTTP request aborted promptly (<1500ms)");
        CHECK(err.find(L"取消") != std::wstring::npos, "cancelled error message reports cancellation");

        // 10. 预先已取消的 CancelGroup 立即返回失败而不发起网络请求
        std::string preBody;
        std::wstring preErr;
        const bool preOk = island::updaterHttpGetBytes(base + L"/releases/latest", preBody, 65536, preErr, nullptr, {},
                                                       nullptr, nullptr, true, &cancelGroup);
        CHECK(!preOk, "pre-cancelled CancelGroup immediately rejects request");
        CHECK(preErr.find(L"取消") != std::wstring::npos, "pre-cancelled error reports cancellation");
    }
}
#endif

} // namespace

int main() {
    // 1. 合法 SemVer 2.0.0 版本号校验
    {
        CHECK(island::isValidSemverVersion(L"0.0.0"), "valid semver 0.0.0");
        CHECK(island::isValidSemverVersion(L"5.6.3"), "valid stable semver 5.6.3");
        CHECK(island::isValidSemverVersion(L"5.6.3+build.1"), "valid semver with build metadata 5.6.3+build.1");
        CHECK(island::isValidSemverVersion(L"5.6.3+build-1.001"), "valid semver with hyphen and leading-zero build metadata");
        CHECK(island::isValidSemverVersion(L"5.7.0-rc.1"), "valid prerelease 5.7.0-rc.1");
        CHECK(island::isValidSemverVersion(L"5.7.0-rc-1"), "valid prerelease with hyphen 5.7.0-rc-1");
        CHECK(island::isValidSemverVersion(L"5.7.0-rc-1+build.1"), "valid prerelease with hyphen and build metadata");
        CHECK(island::isValidSemverVersion(L"5.7.0-beta1"), "valid prerelease 5.7.0-beta1");
        CHECK(island::isValidSemverVersion(L"1.2.3-01a"), "valid alphanumeric prerelease with leading zero");
        CHECK(island::isValidSemverVersion(L"1.2.3-0"), "valid numeric prerelease 0");
        CHECK(island::isValidSemverVersion(L"10.20.30-alpha.1.2"), "valid multi-dot prerelease");
        CHECK(island::isValidSemverVersion(L"999999999.0.0"), "valid 9-digit core segment");
        CHECK(island::sanitizeSemverVersion(L"v5.6.3") == L"5.6.3", "sanitize strips leading v");
        CHECK(island::sanitizeSemverVersion(L"  V5.7.0-rc-1+b.1") == L"5.7.0-rc-1+b.1", "sanitize strips leading spaces and V");
        CHECK(!island::hasSemverPrerelease(L"5.6.3+build-1"), "build metadata hyphen is not prerelease");
        CHECK(island::hasSemverPrerelease(L"5.7.0-rc-1"), "prerelease detected");
        CHECK(island::hasSemverPrerelease(L"5.7.0-rc-1+build.1"), "prerelease with build detected");
        const std::wstring maxLen32 = L"12345.67890.12345-rc.12345678901";
        CHECK(maxLen32.size() == 32, "boundary test string is 32 chars");
        CHECK(island::isValidSemverVersion(maxLen32), "32-char semver allowed");
    }

    // 2. 恶意与非法 SemVer 版本号拒绝（前导零、超长数字段溢出、路径遍历、引号逃逸、参数注入、超长字符串、控制字符）
    {
        CHECK(island::sanitizeSemverVersion(L"").empty(), "reject empty version");
        CHECK(island::sanitizeSemverVersion(L"v").empty(), "reject bare v");
        CHECK(island::sanitizeSemverVersion(L"5.6").empty(), "reject 2-part version");
        CHECK(island::sanitizeSemverVersion(L"5.6.3.4").empty(), "reject 4-part version");
        CHECK(island::sanitizeSemverVersion(L"01.02.03").empty(), "reject leading zeros in core segments 01.02.03");
        CHECK(island::sanitizeSemverVersion(L"1.02.3").empty(), "reject leading zero in minor");
        CHECK(island::sanitizeSemverVersion(L"1.2.03").empty(), "reject leading zero in patch");
        CHECK(island::sanitizeSemverVersion(L"1.2.3-01").empty(), "reject leading zero in numeric prerelease 1.2.3-01");
        CHECK(island::sanitizeSemverVersion(L"1.2.3-rc.01").empty(), "reject leading zero in dotted numeric prerelease");
        CHECK(island::sanitizeSemverVersion(L"9999999999.0.0").empty(), "reject 10-digit core segment");
        CHECK(island::sanitizeSemverVersion(L"99999999999.0.0").empty(), "reject 11-digit overflow core segment");
        CHECK(island::sanitizeSemverVersion(L"1.99999999999.0").empty(), "reject 11-digit overflow minor segment");
        CHECK(island::sanitizeSemverVersion(L"5.7.0-").empty(), "reject trailing dash");
        CHECK(island::sanitizeSemverVersion(L"5.7.0+").empty(), "reject trailing plus");
        CHECK(island::sanitizeSemverVersion(L"5.7.0+build.").empty(), "reject trailing dot in build metadata");
        CHECK(island::sanitizeSemverVersion(L"5.7.0+.build").empty(), "reject leading dot in build metadata");
        CHECK(island::sanitizeSemverVersion(L"5.7.0+build..1").empty(), "reject double dot in build metadata");
        CHECK(island::sanitizeSemverVersion(L"5.7.0-rc.").empty(), "reject trailing dot in prerelease");
        CHECK(island::sanitizeSemverVersion(L"5.7.0-.rc").empty(), "reject leading dot in prerelease");
        CHECK(island::sanitizeSemverVersion(L"5.7.0-rc..1").empty(), "reject double dot in prerelease");
        CHECK(island::sanitizeSemverVersion(L"v9.9.9/../../../victim").empty(), "reject forward-slash traversal");
        CHECK(island::sanitizeSemverVersion(L"v9.9.9\\..\\..\\victim").empty(), "reject backslash traversal");
        CHECK(island::sanitizeSemverVersion(L"v9.9.9\\").empty(), "reject trailing backslash quote breaker");
        CHECK(island::sanitizeSemverVersion(L"v9.9.9\" --target \"C:\\Canary").empty(), "reject double-quote arg injection");
        CHECK(island::sanitizeSemverVersion(L"5.6.3 ").empty(), "reject trailing space");
        CHECK(island::sanitizeSemverVersion(L"5.6.3\n").empty(), "reject newline control char");
        CHECK(island::sanitizeSemverVersion(std::wstring(L"5.6.3") + L'\0' + L"extra").empty(), "reject embedded NUL");
        const std::wstring len33 = L"12345.67890.12345-rc.123456789012";
        CHECK(len33.size() == 33, "boundary test string is 33 chars");
        CHECK(island::sanitizeSemverVersion(len33).empty(), "reject >32 char semver");
        const std::wstring len140 = L"9.9.9-" + std::wstring(134, L'a');
        CHECK(island::sanitizeSemverVersion(len140).empty(), "reject >128 char swprintf overflow payload");
    }

    // 2b. SemVer 2.0.0 版本比较器（无溢出、忽略 build metadata、支持预发布优先级）
    {
        CHECK(island::isNewerSemver(L"5.6.4", L"5.6.3"), "5.6.4 > 5.6.3");
        CHECK(!island::isNewerSemver(L"5.6.3", L"5.6.3"), "5.6.3 == 5.6.3");
        CHECK(!island::isNewerSemver(L"5.6.3+build.2", L"5.6.3+build.1"), "build metadata ignored in precedence");
        CHECK(!island::isNewerSemver(L"5.6.3+build.1", L"5.6.3"), "5.6.3+build.1 == 5.6.3");
        CHECK(island::isNewerSemver(L"5.7.0", L"5.7.0-rc-1"), "release > prerelease");
        CHECK(!island::isNewerSemver(L"5.7.0-rc-1", L"5.7.0"), "prerelease < release");
        CHECK(island::isNewerSemver(L"5.7.0-rc.10", L"5.7.0-rc.2"), "numeric prerelease 10 > 2");
        CHECK(island::isNewerSemver(L"5.7.0-rc.1", L"5.7.0-rc"), "more prerelease fields > fewer");
        CHECK(island::isNewerSemver(L"5.7.0-beta", L"5.7.0-1"), "alphanumeric prerelease > numeric");
        CHECK(island::isNewerSemver(L"999999999.0.0", L"5.6.3"), "9-digit max core compares safely");
        CHECK(!island::isNewerSemver(L"99999999999.0.0", L"5.6.3"), "overlong invalid core rejected safely");
        CHECK(!island::isNewerSemver(L"01.02.03", L"1.2.2"), "leading-zero invalid version rejected safely");
    }

    // 3. CLI 路径参数控制字符校验
    {
        CHECK(island::isSafeCliPathArg(L"C:\\Program Files\\DotIsle"), "accept normal Windows path");
        CHECK(!island::isSafeCliPathArg(L""), "reject empty CLI path");
        CHECK(!island::isSafeCliPathArg(std::wstring(L"C:\\DotIsle") + L'\0' + L"bad"), "reject NUL in CLI path");
        CHECK(!island::isSafeCliPathArg(L"C:\\DotIsle\r\n--evil"), "reject CRLF control chars in CLI path");
        CHECK(!island::isSafeCliPathArg(L"C:\\DotIsle\x1f"), "reject ASCII control char 0x1F");
        CHECK(!island::isSafeCliPathArg(L"C:\\DotIsle\x7f"), "reject DEL control char 0x7F");
    }

    // 4. 下载 URL 协议与域名白名单校验
    {
        // 合法官方 HTTPS 地址
        CHECK(island::isAllowedUpdaterUrl(L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip"),
              "allow github.com release download");
        CHECK(island::isAllowedUpdaterUrl(L"https://api.github.com/repos/Heiamer/DotIsle/releases?per_page=10"),
              "allow api.github.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://objects.githubusercontent.com/github-production-release-asset-123/file.zip"),
              "allow objects.githubusercontent.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://release-assets.githubusercontent.com/asset.zip"),
              "allow release-assets.githubusercontent.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://github-releases.githubusercontent.com/asset.zip"),
              "allow github-releases.githubusercontent.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://gitee.com/api/v5/repos/heiamer/abc/releases?per_page=10"),
              "allow gitee.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://gitcode.com/Heiamer/Dotisle/releases/download/v5.6.3/pkg.zip"),
              "allow gitcode.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://api.gitcode.com/api/v5/repos/Heiamer/Dotisle/releases?per_page=30"),
              "allow api.gitcode.com");
        CHECK(island::isAllowedUpdaterUrl(L"https://cdn-static.gitcode.com/releases/pkg.zip"),
              "allow gitcode.com subdomain");
        CHECK(island::isAllowedUpdaterUrl(L"HTTPS://GitHub.com:443/Heiamer/DotIsle/releases/latest"),
              "allow case-insensitive scheme/host with valid port");

        // 非法协议 / HTTP 降级 / 第三方域名 / IP / userinfo 欺骗
        CHECK(!island::isAllowedUpdaterUrl(L"http://github.com/Heiamer/DotIsle/releases/download/v5.6.3/pkg.zip"),
              "reject plaintext http github.com");
        CHECK(!island::isAllowedUpdaterUrl(L"http://github.com/Heiamer/DotIsle/releases/download/v5.6.3/pkg.zip", true),
              "reject plaintext http github.com even in test mode");
        CHECK(!island::isAllowedUpdaterUrl(L"http://127.0.0.1:18080/releases"),
              "reject loopback http in production mode");
        CHECK(!island::isAllowedUpdaterUrl(L"https://127.0.0.1:18080/releases"),
              "reject loopback https in production mode");
        CHECK(island::isAllowedUpdaterUrl(L"http://127.0.0.1:18080/releases", true),
              "allow loopback http only in explicit test mode");
        CHECK(!island::isAllowedUpdaterUrl(L"http://127.0.0.1/releases", true),
              "reject loopback http without explicit port in test mode");
        CHECK(!island::isAllowedUpdaterUrl(L"https://evil.example.com/LyricIsland-5.6.4-Portable.zip"),
              "reject arbitrary third-party host");
        CHECK(!island::isAllowedUpdaterUrl(L"https://evilgithub.com/pkg.zip"),
              "reject suffix-spoofed evilgithub.com");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com.evil.com/pkg.zip"),
              "reject subdomain-spoofed github.com.evil.com");
        CHECK(!island::isAllowedUpdaterUrl(L"https://evilgitcode.com/pkg.zip"),
              "reject suffix-spoofed evilgitcode.com");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com@evil.com/pkg.zip"),
              "reject userinfo authority spoofing");
        CHECK(!island::isAllowedUpdaterUrl(L"https://192.168.1.10/pkg.zip"),
              "reject IPv4 literal");
        CHECK(!island::isAllowedUpdaterUrl(L"https://[::1]/pkg.zip"),
              "reject IPv6 literal");
        CHECK(!island::isAllowedUpdaterUrl(L"file:///C:/Windows/System32/calc.exe"),
              "reject file scheme");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com:0/pkg.zip"),
              "reject port 0");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com:70000/pkg.zip"),
              "reject port > 65535");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com\\evil.com/pkg.zip"),
              "reject backslash in URL");
        CHECK(!island::isAllowedUpdaterUrl(L"https://github.com/pkg.zip\r\nX-Injected: 1"),
              "reject CRLF in URL");
    }

    // 4b. 重定向相对 Location 解析与降级识别
    {
        const std::wstring base = L"https://github.com/Heiamer/DotIsle/releases/latest";
        CHECK(island::resolveUpdaterRedirectUrl(base, L"https://objects.githubusercontent.com/asset.zip") ==
                  L"https://objects.githubusercontent.com/asset.zip",
              "resolve absolute HTTPS redirect");
        CHECK(island::resolveUpdaterRedirectUrl(base, L"/Heiamer/DotIsle/releases/tag/v5.6.4") ==
                  L"https://github.com/Heiamer/DotIsle/releases/tag/v5.6.4",
              "resolve root-relative redirect");
        CHECK(island::resolveUpdaterRedirectUrl(base, L"tag/v5.6.4") ==
                  L"https://github.com/Heiamer/DotIsle/releases/tag/v5.6.4",
              "resolve relative path redirect");
        CHECK(island::resolveUpdaterRedirectUrl(base, L"../releases/tag/v5.6.4#notes") ==
                  L"https://github.com/Heiamer/DotIsle/releases/tag/v5.6.4",
              "resolve dot-dot relative redirect and strip fragment");
        CHECK(island::resolveUpdaterRedirectUrl(base, L"//objects.githubusercontent.com/pkg.zip") ==
                  L"https://objects.githubusercontent.com/pkg.zip",
              "resolve scheme-relative redirect");
        CHECK(island::resolveUpdaterRedirectUrl(base, L"?per_page=10") ==
                  L"https://github.com/Heiamer/DotIsle/releases/latest?per_page=10",
              "resolve query-only redirect");
        CHECK(island::resolveUpdaterRedirectUrl(base, L"http://evil.example/x") == L"http://evil.example/x",
              "resolve absolute HTTP redirect for subsequent downgrade rejection");
        CHECK(island::isHttpSchemeUrl(L"http://evil.example/x"), "detect http scheme");
        CHECK(island::isHttpSchemeUrl(L"HTTP://127.0.0.1:8080/x"), "detect uppercase HTTP scheme");
        CHECK(!island::isHttpSchemeUrl(L"https://github.com/x"), "https is not http scheme");
        CHECK(island::resolveUpdaterRedirectUrl(base, L"").empty(), "reject empty Location");
        CHECK(island::resolveUpdaterRedirectUrl(base, L"/bad\\path").empty(), "reject backslash in Location");
        CHECK(island::resolveUpdaterRedirectUrl(base, L"/bad\r\nHeader: 1").empty(), "reject CRLF in Location");
    }

    // 5. 规范路径包含校验 isPathStrictlyUnder
    {
        std::error_code ec;
        const fs::path tempRoot = fs::temp_directory_path(ec) / L"dotisle_updater_sec_test";
        fs::remove_all(tempRoot, ec);
        const fs::path cacheDir = tempRoot / L"UpdateCache";
        const fs::path siblingDir = tempRoot / L"UpdateCache2";
        fs::create_directories(cacheDir, ec);
        fs::create_directories(siblingDir, ec);

        CHECK(island::isPathStrictlyUnder(cacheDir, cacheDir / L"DotIsle-5.6.4-update.zip"),
              "accept direct child file under cacheDir");
        CHECK(island::isPathStrictlyUnder(cacheDir, cacheDir / L"stage-5.6.4"),
              "accept direct child stage dir under cacheDir");
        CHECK(island::isPathStrictlyUnder(cacheDir, cacheDir / L"sub" / L"nested.log"),
              "accept nested child under cacheDir");
        CHECK(!island::isPathStrictlyUnder(cacheDir, cacheDir),
              "reject candidate equal to baseDir");
        CHECK(!island::isPathStrictlyUnder(cacheDir, cacheDir / L"."),
              "reject candidate dot equal to baseDir");
        CHECK(!island::isPathStrictlyUnder(cacheDir, cacheDir / L".." / L"victim"),
              "reject parent traversal escape");
        CHECK(!island::isPathStrictlyUnder(cacheDir, cacheDir / L"stage-9.9.9/../../../victim"),
              "reject multi-level traversal escape");
        CHECK(!island::isPathStrictlyUnder(cacheDir, siblingDir / L"file.zip"),
              "reject sibling directory prefix collision (UpdateCache vs UpdateCache2)");
        CHECK(!island::isPathStrictlyUnder(fs::path{}, cacheDir / L"a"),
              "reject empty baseDir");
        CHECK(!island::isPathStrictlyUnder(cacheDir, fs::path{}),
              "reject empty candidatePath");

        fs::remove_all(tempRoot, ec);
    }

    // 6. quoteWinArg 边界用例与 CommandLineToArgvW 往返校验
    {
        CHECK(island::quoteWinArg(L"") == L"\"\"", "quote empty arg");
        CHECK(island::quoteWinArg(L"5.6.3") == L"\"5.6.3\"", "quote simple semver");
        CHECK(island::quoteWinArg(L"C:\\DotIsle\\") == L"\"C:\\DotIsle\\\\\"", "double trailing backslash before closing quote");
        CHECK(island::quoteWinArg(L"C:\\DotIsle\\\\") == L"\"C:\\DotIsle\\\\\\\\\"", "double multiple trailing backslashes");
        CHECK(island::quoteWinArg(L"a\"b") == L"\"a\\\"b\"", "escape embedded double quote");
        CHECK(island::quoteWinArg(L"a\\\"b") == L"\"a\\\\\\\"b\"", "double backslash before embedded quote");
        CHECK(island::quoteWinArg(L"9.9.9\\") == L"\"9.9.9\\\\\"", "neutralize trailing backslash quote breaker");

        const std::vector<std::wstring> trickyArgs = {
            L"C:\\Program Files\\DotIsle\\DotIsle.Updater.exe",
            L"--apply",
            L"--target",
            L"C:\\Users\\Alice\\AppData\\Local\\DotIsle\\",
            L"--package",
            L"C:\\Temp\\dir with spaces\\DotIsle-5.6.4-update.zip",
            L"--version",
            L"9.9.9\\",
            L"9.9.9\" --target \"C:\\Canary",
            L"path\\with\\\"mixed\\\\slashes\\",
            L"",
        };
        std::wstring cmdLine;
        for (size_t i = 0; i < trickyArgs.size(); ++i) {
            if (i > 0) cmdLine.push_back(L' ');
            cmdLine += island::quoteWinArg(trickyArgs[i]);
        }
        const auto parsed = parseWinCommandLine(cmdLine);
        CHECK(parsed.size() == trickyArgs.size(), "round-trip arg count matches");
        if (parsed.size() == trickyArgs.size()) {
            for (size_t i = 0; i < trickyArgs.size(); ++i) {
                CHECK(parsed[i] == trickyArgs[i], "round-trip arg value matches exactly");
            }
        }
    }

#ifdef _WIN32
    // 7. Windows 本地 WinHTTP 重定向集成测试（HEAD 与 GET/下载路径）
    runWinHttpRedirectIntegrationTests();
#endif

    if (g_failures > 0) {
        std::fprintf(stderr, "updater_security_test FAILED with %d failure(s).\n", g_failures);
        return 1;
    }
    std::printf("updater_security_test PASSED (all checks succeeded).\n");
    return 0;
}
