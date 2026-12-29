#include "ai_session_http_security.h"
#include "ai_session_hooks.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace island::ai_session::http_security;

namespace {

int g_passed = 0;
int g_failures = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failures;
        std::fprintf(stderr, "[FAIL] %s\n", msg);
    }
}

void testConstantTimeAndTokenGeneration() {
    check(constantTimeEqual("abc123", "abc123"), "constantTimeEqual matches identical strings");
    check(!constantTimeEqual("abc123", "abc124"), "constantTimeEqual rejects 1-char diff");
    check(!constantTimeEqual("abc123", "abc1234"), "constantTimeEqual rejects length diff");
    check(constantTimeEqual("", ""), "constantTimeEqual matches empty strings");

    const std::string t1 = generateRandomHexToken();
    const std::string t2 = generateRandomHexToken();
    check(t1.size() == 64, "default random hex token must be 64 chars (256-bit)");
    check(t2.size() == 64, "second random hex token must be 64 chars");
    check(t1 != t2, "random hex tokens must be unique");
    check(isValidHookBearerToken(t1), "generated token must pass validation");

    check(!isValidHookBearerToken(""), "empty token rejected");
    check(!isValidHookBearerToken("short-weak-token"), "short weak token rejected");
    check(!isValidHookBearerToken("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa "), "token with space rejected");
    check(!isValidHookBearerToken("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\r\n"), "token with CRLF rejected");
}

void testHostAndOriginAndContentTypeGuards() {
    const std::string token = generateRandomHexToken();
    constexpr uint16_t kPort = 19876;

    // 1. 合法 POST /hook (127.0.0.1 / localhost / [::1])
    for (const char* validHost : {"127.0.0.1:19876", "localhost:19876", "LOCALHOST:19876", "[::1]:19876"}) {
        const std::string raw =
            std::string("POST /hook HTTP/1.1\r\n") +
            "Host: " + validHost + "\r\n" +
            "Authorization: Bearer " + token + "\r\n" +
            "Content-Type: application/json; charset=utf-8\r\n" +
            "Content-Length: 2";
        const auto head = parseHttpRequestHead(raw);
        check(head.valid, "valid POST /hook head parses");
        const auto res = validateHttpHookRequest(head, kPort, token);
        check(res.ok && res.route == HookRoute::Hook && res.statusCode == 200,
              "valid POST /hook with loopback Host and Bearer token must pass");
    }

    // 2. 合法 GET /health（需要鉴权 + 合法 Host + 无 Origin）
    {
        const std::string raw =
            "GET /health HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: bearer " + token;
        const auto head = parseHttpRequestHead(raw);
        const auto res = validateHttpHookRequest(head, kPort, token);
        check(res.ok && res.route == HookRoute::Health && res.statusCode == 200,
              "valid GET /health with case-insensitive Bearer must pass");
    }

    // 3. 恶意 Origin（CSRF 防护，含外部站点、null、甚至同源 Origin）
    for (const char* originVal : {"https://evil.example", "http://127.0.0.1:3000", "null", ""}) {
        const std::string raw =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Origin: " + std::string(originVal) + "\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: 2";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(raw), kPort, token);
        check(!res.ok && res.statusCode == 403 && res.errorCode == "cross_origin_forbidden",
              "request with Origin header must be rejected with 403 cross_origin_forbidden");
    }

    // 4. DNS Rebinding Host 攻击（恶意域名、错误端口、缺失端口、缺失 Host、重复 Host）
    for (const char* badHost : {
             "evil.com:19876",
             "127.0.0.1.evil.com:19876",
             "127.0.0.1:9999",
             "127.0.0.1",
             "localhost",
             "[::1]:9999",
             "0.0.0.0:19876",
         }) {
        const std::string raw =
            "POST /hook HTTP/1.1\r\n"
            "Host: " + std::string(badHost) + "\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: 2";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(raw), kPort, token);
        check(!res.ok && res.statusCode == 403 && res.errorCode == "invalid_host",
              "DNS rebinding or mismatched Host must be rejected with 403 invalid_host");
    }
    {
        const std::string dupHost =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Host: evil.com:19876\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(dupHost), kPort, token);
        check(!res.ok && res.statusCode == 403 && res.errorCode == "invalid_host",
              "duplicate Host header must be rejected with 403");
    }

    // 5. 缺失 / 错误 / 畸形 Bearer Token
    {
        const std::string noAuth =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Content-Type: application/json";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(noAuth), kPort, token);
        check(!res.ok && res.statusCode == 401 && res.errorCode == "unauthorized",
              "missing Authorization must return 401");
    }
    {
        std::string wrongToken = token;
        wrongToken[0] = (wrongToken[0] == 'a') ? 'b' : 'a';
        const std::string wrongAuth =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Bearer " + wrongToken + "\r\n"
            "Content-Type: application/json";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(wrongAuth), kPort, token);
        check(!res.ok && res.statusCode == 401 && res.errorCode == "unauthorized",
              "wrong Bearer token must return 401");
    }
    {
        const std::string basicAuth =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Basic " + token + "\r\n"
            "Content-Type: application/json";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(basicAuth), kPort, token);
        check(!res.ok && res.statusCode == 401 && res.errorCode == "unauthorized",
              "non-Bearer Authorization scheme must return 401");
    }

    // 6. 非 JSON Content-Type（拒绝 text/plain、表单、缺失 Content-Type）
    for (const char* badCt : {
             "text/plain",
             "application/x-www-form-urlencoded",
             "multipart/form-data; boundary=abc",
             "application/json-evil",
             "",
         }) {
        const std::string raw =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: " + std::string(badCt) + "\r\n"
            "Content-Length: 2";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(raw), kPort, token);
        check(!res.ok && res.statusCode == 415 && res.errorCode == "unsupported_media_type",
              "non-JSON Content-Type must return 415 unsupported_media_type");
    }
    {
        const std::string missingCt =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Length: 2";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(missingCt), kPort, token);
        check(!res.ok && res.statusCode == 415 && res.errorCode == "unsupported_media_type",
              "missing Content-Type on POST /hook must return 415");
    }

    // 7. HTTP 走私与畸形头拦截（Transfer-Encoding、冲突 Content-Length、超大载荷）
    {
        const std::string chunked =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json\r\n"
            "Transfer-Encoding: chunked";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(chunked), kPort, token);
        check(!res.ok && res.statusCode == 400 && res.errorCode == "transfer_encoding_not_allowed",
              "Transfer-Encoding must be rejected with 400");
    }
    {
        const std::string conflictCl =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: 2\r\n"
            "Content-Length: 10";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(conflictCl), kPort, token);
        check(!res.ok && res.statusCode == 400 && res.errorCode == "conflicting_content_length",
              "conflicting Content-Length must be rejected with 400");
    }
    {
        const std::string huge =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: 9999999";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(huge), kPort, token);
        check(!res.ok && res.statusCode == 413 && res.errorCode == "payload_too_large",
              "oversized Content-Length must return 413");
    }
}

void testPersistedTokenAndCurlConfig() {
    const auto dir = std::filesystem::temp_directory_path() / "dotisle_http_hook_sec_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    std::filesystem::path curlCfg;
    const std::string tok1 = loadOrCreatePersistedHookToken(dir, &curlCfg);
    check(isValidHookBearerToken(tok1), "persisted hook token must be valid");
    check(std::filesystem::is_regular_file(curlCfg, ec), "curl auth config file must exist");

    // 再次加载应复用同一个 Token
    std::filesystem::path curlCfg2;
    const std::string tok2 = loadOrCreatePersistedHookToken(dir, &curlCfg2);
    check(tok1 == tok2, "subsequent load must reuse persisted hook token");

    // 校验 curl 配置文件内容
    std::ifstream in(curlCfg, std::ios::binary);
    std::string cfgBody((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    check(cfgBody.find("Authorization: Bearer " + tok1) != std::string::npos,
          "curl auth config must contain Bearer token");

    const std::wstring cmd = buildAuthenticatedHookCurlCommand(curlCfg.wstring(), 19876);
    check(cmd.find(L"-K \"") != std::wstring::npos && cmd.find(L"127.0.0.1:19876/hook") != std::wstring::npos,
          "hook curl command must reference -K auth config file and loopback endpoint");

    // 损坏的弱 token 文件应自动再生高熵 token
    {
        std::ofstream bad(dir / "ai-sessions" / "hook.token", std::ios::binary | std::ios::trunc);
        bad << "weak\n";
    }
    const std::string tok3 = loadOrCreatePersistedHookToken(dir, &curlCfg2);
    check(isValidHookBearerToken(tok3) && tok3 != "weak", "corrupt/weak token file must be regenerated");

    std::filesystem::remove_all(dir, ec);
}

void testHttpBodyCompletenessAndJsonSurrogateDecoding() {
    // 1. HTTP 请求体完整性校验（Content-Length: 0、读齐、超时 408、提前断连 400、停机 503）
    {
        const auto zeroOk = validateHttpBodyCompleteness(0, 0, BodyReadOutcome::Complete);
        check(zeroOk.ok && zeroOk.statusCode == 200, "Content-Length: 0 must be accepted as complete");

        const auto fullOk = validateHttpBodyCompleteness(42, 42, BodyReadOutcome::Complete);
        check(fullOk.ok && fullOk.statusCode == 200, "exact Content-Length body must be accepted");

        const auto extraOk = validateHttpBodyCompleteness(42, 50, BodyReadOutcome::Complete);
        check(extraOk.ok && extraOk.statusCode == 200, "body with extra pipelined bytes >= Content-Length must be accepted");

        const auto timedOut = validateHttpBodyCompleteness(100, 32, BodyReadOutcome::TimedOut);
        check(!timedOut.ok && timedOut.statusCode == 408 && timedOut.errorCode == "request_body_timeout",
              "truncated body due to timeout must return 408 Request Timeout");

        const auto prematureEof = validateHttpBodyCompleteness(100, 32, BodyReadOutcome::PrematureEofOrError);
        check(!prematureEof.ok && prematureEof.statusCode == 400 && prematureEof.errorCode == "incomplete_request_body",
              "truncated body due to premature EOF/error must return 400 Bad Request");

        const auto stopped = validateHttpBodyCompleteness(100, 32, BodyReadOutcome::ServerStopped);
        check(!stopped.ok && stopped.statusCode == 503,
              "truncated body due to server stop must return 503");
    }

    // 2. JSONL 字符串 \uXXXX UTF-16 代理对合并与孤立代理拒绝
    {
        using island::ai_session::hooks::decodeJsonStringLiteral;
        using island::ai_session::hooks::isValidUtf8;

        // 合法表情符号代理对 U+1F600 (\uD83D\uDE00) -> 4 字节 UTF-8 F0 9F 98 80
        size_t pos = 0;
        const auto emoji = decodeJsonStringLiteral("\"Fix bug \\uD83D\\uDE00 now\"", pos);
        check(emoji.has_value() && *emoji == "Fix bug \xF0\x9F\x98\x80 now" && isValidUtf8(*emoji),
              "valid UTF-16 surrogate pair must decode to valid 4-byte UTF-8");

        // 连续代理对 U+1F680 + U+20000
        pos = 0;
        const auto multi = decodeJsonStringLiteral("\"\\uD83D\\uDE80\\uD840\\uDC00\"", pos);
        check(multi.has_value() && *multi == "\xF0\x9F\x9A\x80\xF0\xA0\x80\x80" && isValidUtf8(*multi),
              "consecutive surrogate pairs must decode to valid UTF-8");

        // 普通 BMP 转义
        pos = 0;
        const auto bmp = decodeJsonStringLiteral("\"\\u4E2D\\u6587\\n\\t\"", pos);
        check(bmp.has_value() && *bmp == "\xE4\xB8\xAD\xE6\x96\x87\n\t" && isValidUtf8(*bmp),
              "BMP unicode escapes must remain valid");

        // 孤立高代理（末尾、后接普通字符、后接非低代理 \uXXXX）、孤立低代理、截断与非法十六进制均拒绝
        for (std::string_view bad : {
                 std::string_view("\"\\uD83D\""),
                 std::string_view("\"\\uD83Dabc\""),
                 std::string_view("\"\\uD83D\\u0041\""),
                 std::string_view("\"\\uD83D\\uD83D\""),
                 std::string_view("\"\\uDE00\""),
                 std::string_view("\"\\u12\""),
                 std::string_view("\"\\u123G\""),
             }) {
            size_t p = 0;
            check(!decodeJsonStringLiteral(bad, p).has_value(),
                  "lone surrogate or malformed unicode escape must be rejected");
        }
    }
}

void testHttpEdgeCasesAndRouteAliases() {
    const std::string token = generateRandomHexToken();
    constexpr uint16_t kPort = 19876;

    // 1. 超过 16 KiB 请求头必须返回 431 header_too_large
    {
        const std::string huge =
            "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nX-Big: " +
            std::string(kMaxHttpHeaderBytes + 16, 'A');
        const auto head = parseHttpRequestHead(huge);
        check(!head.valid && head.errorStatus == 431 && head.errorCode == "header_too_large",
              "oversized HTTP header > 16 KiB must fail with 431 header_too_large");
        const auto res = validateHttpHookRequest(head, kPort, token);
        check(!res.ok && res.statusCode == 431 && res.errorCode == "header_too_large",
              "validateHttpHookRequest must propagate 431 header_too_large");
    }

    // 2. obs-fold 折行、裸 CR、裸 LF、非法头名、头值控制字符、HTTP/2.0
    {
        const std::string obsFold =
            "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\n continuation: yes";
        const auto h = parseHttpRequestHead(obsFold);
        check(!h.valid && h.errorCode == "malformed_header", "obs-fold must be rejected");
    }
    {
        const std::string bareLf =
            "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\nAuthorization: Bearer " + token;
        const auto h = parseHttpRequestHead(bareLf);
        check(!h.valid && h.errorCode == "malformed_header", "bare LF in header must be rejected");
    }
    {
        const std::string bareCr =
            "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\rAuthorization: Bearer " + token;
        const auto h = parseHttpRequestHead(bareCr);
        check(!h.valid && h.errorCode == "malformed_header", "bare CR in header must be rejected");
    }
    {
        const std::string badName =
            "POST /hook HTTP/1.1\r\nBad Header: 1\r\nHost: 127.0.0.1:19876";
        const auto h = parseHttpRequestHead(badName);
        check(!h.valid && h.errorCode == "malformed_header_name", "space in header name must be rejected");
    }
    {
        std::string ctrlVal = "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nX-Test: a";
        ctrlVal.push_back('\x07');
        const auto h = parseHttpRequestHead(ctrlVal);
        check(!h.valid && h.errorCode == "malformed_header_value", "control char in header value must be rejected");
    }
    {
        const std::string http2 =
            "POST /hook HTTP/2.0\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " + token;
        const auto h = parseHttpRequestHead(http2);
        check(!h.valid && h.errorCode == "unsupported_http_version", "HTTP/2.0 must be rejected");
    }

    // 3. 重复 Authorization 与重复 Content-Type
    {
        const std::string dupAuth =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(dupAuth), kPort, token);
        check(!res.ok && res.statusCode == 401 && res.errorCode == "unauthorized",
              "duplicate Authorization header must return 401");
    }
    {
        const std::string dupCt =
            "POST /hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json\r\n"
            "Content-Type: application/json";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(dupCt), kPort, token);
        check(!res.ok && res.statusCode == 415 && res.errorCode == "unsupported_media_type",
              "duplicate Content-Type header must return 415");
    }

    // 4. 状态码 405 / 404 / 500
    {
        const std::string getHook =
            "GET /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " + token;
        const auto res = validateHttpHookRequest(parseHttpRequestHead(getHook), kPort, token);
        check(!res.ok && res.statusCode == 405 && res.errorCode == "method_not_allowed",
              "GET /hook must return 405 method_not_allowed");
    }
    {
        const std::string notFound =
            "GET /unknown HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " + token;
        const auto res = validateHttpHookRequest(parseHttpRequestHead(notFound), kPort, token);
        check(!res.ok && res.statusCode == 404 && res.errorCode == "not_found",
              "GET /unknown must return 404 not_found");
    }
    {
        const std::string validReq =
            "GET /health HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " + token;
        const auto res = validateHttpHookRequest(parseHttpRequestHead(validReq), kPort, "weak");
        check(!res.ok && res.statusCode == 500 && res.errorCode == "server_token_uninitialized",
              "uninitialized server token must return 500");
    }

    // 5. /agent/health 与 /agent/hook 路由别名
    {
        const std::string agentHealth =
            "GET /agent/health HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " + token;
        const auto res = validateHttpHookRequest(parseHttpRequestHead(agentHealth), kPort, token);
        check(res.ok && res.route == HookRoute::Health && res.statusCode == 200,
              "GET /agent/health alias must succeed");
    }
    {
        const std::string agentHook =
            "POST /agent/hook HTTP/1.1\r\n"
            "Host: 127.0.0.1:19876\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: 2";
        const auto res = validateHttpHookRequest(parseHttpRequestHead(agentHook), kPort, token);
        check(res.ok && res.route == HookRoute::Hook && res.statusCode == 200,
              "POST /agent/hook alias must succeed");
    }
}

void testPersistedTokenSymlinkGuards() {
    namespace fs = std::filesystem;
    const auto base = fs::temp_directory_path() / "dotisle_http_hook_symlink_sec_test";
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    const auto decoyDir = base / "decoy_dir";
    const auto decoyFile = base / "decoy_file.txt";
    fs::create_directories(decoyDir, ec);
    {
        std::ofstream out(decoyFile, std::ios::binary | std::ios::trunc);
        out << "decoy\n";
    }

    // 1. ai-sessions/ 目录为符号链接时必须拒绝
    {
        const auto caseDir = base / "case_dir_symlink";
        fs::create_directories(caseDir, ec);
        std::error_code symEc;
        fs::create_directory_symlink(decoyDir, caseDir / "ai-sessions", symEc);
        if (!symEc) {
            const std::string tok = loadOrCreatePersistedHookToken(caseDir);
            check(tok.empty(), "ai-sessions directory symlink must be rejected");
        }
    }

    // 2. hook.token 为符号链接时必须拒绝
    {
        const auto caseDir = base / "case_token_symlink";
        fs::create_directories(caseDir / "ai-sessions", ec);
        std::error_code symEc;
        fs::create_symlink(decoyFile, caseDir / "ai-sessions" / "hook.token", symEc);
        if (!symEc) {
            const std::string tok = loadOrCreatePersistedHookToken(caseDir);
            check(tok.empty(), "hook.token symlink must be rejected");
        }
    }

    // 3. hook-auth.curl 为符号链接时必须拒绝
    {
        const auto caseDir = base / "case_curl_symlink";
        fs::create_directories(caseDir / "ai-sessions", ec);
        std::error_code symEc;
        fs::create_symlink(decoyFile, caseDir / "ai-sessions" / "hook-auth.curl", symEc);
        if (!symEc) {
            const std::string tok = loadOrCreatePersistedHookToken(caseDir);
            check(tok.empty(), "hook-auth.curl symlink must be rejected");
        }
    }

    // 4. 预置 hook.token.tmp 符号链接时不得跟随或写入诱饵文件（使用随机独占临时文件，诱饵内容逐字节不变）
    {
        const auto caseDir = base / "case_tmp_symlink";
        fs::create_directories(caseDir / "ai-sessions", ec);
        std::error_code symEc;
        fs::create_symlink(decoyFile, caseDir / "ai-sessions" / "hook.token.tmp", symEc);
        if (!symEc) {
            const std::string tok = loadOrCreatePersistedHookToken(caseDir);
            check(isValidHookBearerToken(tok), "random exclusive temp file must bypass decoy hook.token.tmp symlink safely");
            std::ifstream decoyIn(decoyFile, std::ios::binary);
            std::string decoyContent((std::istreambuf_iterator<char>(decoyIn)), std::istreambuf_iterator<char>());
            check(decoyContent == "decoy\n", "decoy symlink target must remain completely untouched");
        }
    }

    fs::remove_all(base, ec);
}

void testFileSddlPolicyAndTempInodeAndAclHardening() {
    // 1. 纯 C++23 文件级 SDDL 构造与不变量自检
    {
        using namespace island::pipe_security;
        const std::wstring sid = L"S-1-5-21-3623811015-3361044348-30300820-1013";
        const auto sddl = buildRestrictedFileSddl(sid);
        check(sddl.has_value(), "buildRestrictedFileSddl must succeed for valid SID");
        check(*sddl == L"D:P(A;;FA;;;SY)(A;;FA;;;" + sid + L")", "file SDDL must match D:P(A;;FA;;;SY)(A;;FA;;;<sid>)");
        check(verifyRestrictedFileSddlPolicy(*sddl, sid), "verifyRestrictedFileSddlPolicy must accept valid file SDDL");

        // 拒绝宽泛主体与未受保护 DACL
        check(!verifyRestrictedFileSddlPolicy(L"D:(A;;FA;;;SY)(A;;FA;;;" + sid + L")", sid), "unprotected DACL rejected");
        check(!verifyRestrictedFileSddlPolicy(L"D:P(A;;FA;;;SY)(A;;FA;;;" + sid + L")(A;;FA;;;WD)", sid), "WD rejected");
        check(!verifyRestrictedFileSddlPolicy(L"D:P(A;;FA;;;SY)(A;;FA;;;" + sid + L")(A;;FA;;;AU)", sid), "AU rejected");
        check(!verifyRestrictedFileSddlPolicy(L"D:P(A;;FA;;;SY)(A;;FA;;;" + sid + L")(A;;FA;;;BU)", sid), "BU rejected");
        check(!verifyRestrictedFileSddlPolicy(L"D:P(A;;FA;;;SY)(A;;FA;;;" + sid + L")(A;;FA;;;AN)", sid), "AN rejected");
        check(!buildRestrictedFileSddl(L"S-1-5-21-1-2-3)(A;;FA;;;WD)").has_value(), "SDDL injection in SID rejected");
    }

    namespace fs = std::filesystem;
    const auto base = fs::temp_directory_path() / "dotisle_http_hook_acl_inode_test";
    std::error_code ec;
    fs::remove_all(base, ec);
    const auto aiDir = base / "ai-sessions";
    fs::create_directories(aiDir, ec);

#ifndef _WIN32
    // 2. POSIX：预创建 hook.token.tmp / hook-auth.curl.tmp 常规文件，验证绝不复用其 inode 且预持有只读句柄读不到任何字节
    {
        const auto preTokenTmp = aiDir / "hook.token.tmp";
        const auto preCurlTmp = aiDir / "hook-auth.curl.tmp";
        const int preTokenFd = ::open(preTokenTmp.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0644);
        const int preCurlFd = ::open(preCurlTmp.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0644);
        check(preTokenFd >= 0 && preCurlFd >= 0, "pre-create .tmp files must succeed");
        struct stat beforeTokenSt{};
        struct stat beforeCurlSt{};
        check(::fstat(preTokenFd, &beforeTokenSt) == 0, "fstat preTokenFd");
        check(::fstat(preCurlFd, &beforeCurlSt) == 0, "fstat preCurlFd");

        fs::path curlCfg;
        const std::string token = loadOrCreatePersistedHookToken(base, &curlCfg);
        check(isValidHookBearerToken(token), "loadOrCreatePersistedHookToken must succeed with pre-existing .tmp files");

        struct stat afterTokenSt{};
        struct stat afterCurlSt{};
        check(::stat((aiDir / "hook.token").c_str(), &afterTokenSt) == 0, "stat hook.token");
        check(::stat(curlCfg.c_str(), &afterCurlSt) == 0, "stat hook-auth.curl");
        check(afterTokenSt.st_ino != beforeTokenSt.st_ino, "hook.token must NOT reuse pre-created hook.token.tmp inode");
        check(afterCurlSt.st_ino != beforeCurlSt.st_ino, "hook-auth.curl must NOT reuse pre-created hook-auth.curl.tmp inode");
        check((afterTokenSt.st_mode & 0777) == 0600, "hook.token mode must be 0600");
        check((afterCurlSt.st_mode & 0777) == 0600, "hook-auth.curl mode must be 0600");

        char probeBuf[64]{};
        check(::pread(preTokenFd, probeBuf, sizeof(probeBuf), 0) == 0, "pre-held hook.token.tmp fd must observe 0 bytes");
        check(::pread(preCurlFd, probeBuf, sizeof(probeBuf), 0) == 0, "pre-held hook-auth.curl.tmp fd must observe 0 bytes");
        ::close(preTokenFd);
        ::close(preCurlFd);

        // 存量升级：故意放宽既有 hook.token 为 0644 后再次调用，权限必须被自动收敛回 0600 且令牌不变
        check(::chmod((aiDir / "hook.token").c_str(), 0644) == 0, "widen existing hook.token to 0644");
        const std::string token2 = loadOrCreatePersistedHookToken(base, &curlCfg);
        check(token2 == token, "existing token value must be preserved when converging permissions");
        struct stat convergedSt{};
        check(::stat((aiDir / "hook.token").c_str(), &convergedSt) == 0, "stat converged hook.token");
        check((convergedSt.st_mode & 0777) == 0600, "existing hook.token permissions must converge to 0600");
    }
#else
    // 2. Windows 实机 ACL 验证：校验 hook.token 与 hook-auth.curl 具备 SE_DACL_PROTECTED 且仅含 SYSTEM 与当前用户 SID
    {
        fs::path curlCfg;
        const std::string token = loadOrCreatePersistedHookToken(base, &curlCfg);
        check(isValidHookBearerToken(token), "Win32 loadOrCreatePersistedHookToken must succeed");

        const auto verifyPrivateDacl = [&](const fs::path& target) {
            PSECURITY_DESCRIPTOR sd = nullptr;
            PACL pDacl = nullptr;
            const DWORD err = GetNamedSecurityInfoW(
                target.c_str(),
                SE_FILE_OBJECT,
                DACL_SECURITY_INFORMATION,
                nullptr,
                nullptr,
                &pDacl,
                nullptr,
                &sd);
            check(err == ERROR_SUCCESS && sd != nullptr && pDacl != nullptr, "GetNamedSecurityInfoW must succeed");
            if (err == ERROR_SUCCESS && sd && pDacl) {
                SECURITY_DESCRIPTOR_CONTROL ctrl = 0;
                DWORD rev = 0;
                check(GetSecurityDescriptorControl(sd, &ctrl, &rev) != FALSE, "GetSecurityDescriptorControl");
                check((ctrl & SE_DACL_PROTECTED) != 0, "DACL must have SE_DACL_PROTECTED");

                LPWSTR sddlStr = nullptr;
                check(ConvertSecurityDescriptorToStringSecurityDescriptorW(
                          sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &sddlStr, nullptr) != FALSE &&
                          sddlStr != nullptr,
                      "ConvertSecurityDescriptorToStringSecurityDescriptorW");
                if (sddlStr) {
                    const std::wstring sddl(sddlStr);
                    check(sddl.find(L";;;WD)") == std::wstring::npos, "Win32 DACL must not contain Everyone (WD)");
                    check(sddl.find(L";;;BU)") == std::wstring::npos, "Win32 DACL must not contain Builtin Users (BU)");
                    check(sddl.find(L";;;AU)") == std::wstring::npos, "Win32 DACL must not contain Authenticated Users (AU)");
                    check(sddl.find(L";;;SY)") != std::wstring::npos, "Win32 DACL must contain SYSTEM (SY)");
                    LocalFree(sddlStr);
                }
                LocalFree(sd);
            }
        };

        verifyPrivateDacl(aiDir / "hook.token");
        verifyPrivateDacl(curlCfg);

        // 存量升级：故意对既有 hook.token 赋予宽泛 Everyone 权限后再次调用，必须自动收敛回受保护私有 DACL 且保留原令牌
        PSECURITY_DESCRIPTOR wideSd = nullptr;
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:(A;;FA;;;WD)", SDDL_REVISION_1, &wideSd, nullptr) &&
            wideSd) {
            BOOL daclPresent = FALSE;
            BOOL daclDefaulted = FALSE;
            PACL wideDacl = nullptr;
            if (GetSecurityDescriptorDacl(wideSd, &daclPresent, &wideDacl, &daclDefaulted) && daclPresent && wideDacl) {
                std::wstring tokPathW = (aiDir / "hook.token").wstring();
                SetNamedSecurityInfoW(tokPathW.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, wideDacl, nullptr);
            }
            LocalFree(wideSd);
        }
        const std::string token2 = loadOrCreatePersistedHookToken(base, &curlCfg);
        check(token2 == token, "existing token must remain intact after Win32 DACL convergence");
        verifyPrivateDacl(aiDir / "hook.token");
    }
#endif

    fs::remove_all(base, ec);
}

} // namespace

int main() {
    testConstantTimeAndTokenGeneration();
    testHostAndOriginAndContentTypeGuards();
    testPersistedTokenAndCurlConfig();
    testHttpBodyCompletenessAndJsonSurrogateDecoding();
    testHttpEdgeCasesAndRouteAliases();
    testPersistedTokenSymlinkGuards();
    testFileSddlPolicyAndTempInodeAndAclHardening();
    if (g_failures != 0) {
        std::fprintf(stderr, "ai_session_http_security_test: FAILED (%d failures, %d passed)\n", g_failures, g_passed);
        return 1;
    }
    std::printf("ai_session_http_security_test: ALL %d CHECKS PASSED\n", g_passed);
    return 0;
}
