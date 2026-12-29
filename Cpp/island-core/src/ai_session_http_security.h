#pragma once

// DotIsle 本地 HTTP Hook 服务端安全校验核心（纯 C++23 跨平台头文件）
// 防御目标：
// 1. 高熵随机 Bearer Token 鉴权 + 常量时间比对，拒绝硬编码弱口令与未授权调用；
// 2. 严格校验 Host 头（仅允许 127.0.0.1:<port> / localhost:<port> / [::1]:<port>），阻断 DNS Rebinding；
// 3. 拒绝任何携带 Origin 头的跨站请求（CSRF 防护）；
// 4. POST Hook 端点强制校验 Content-Type: application/json，拒绝简单跨站表单/纯文本请求；
// 5. 拒绝重复关键安全头、Transfer-Encoding 走私与畸形 Content-Length。

#include "pipe_security_core.h"
#include "system_library_loader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace island::ai_session::http_security {

inline constexpr size_t kMinBearerTokenLength = 32;
inline constexpr size_t kMaxBearerTokenLength = 256;
inline constexpr size_t kDefaultTokenBytes = 32; // 256-bit -> 64 hex chars
inline constexpr size_t kMaxHttpHeaderBytes = 16 * 1024;
inline constexpr size_t kMaxHttpBodyBytes = 512 * 1024;

inline std::string asciiLower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

inline std::string_view trimHttpOws(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

/// 常量时间字节序列比较：长度不匹配或内容不匹配均不提前退出，防止时序侧信道泄露。
inline bool constantTimeEqual(std::string_view a, std::string_view b) noexcept {
    volatile unsigned char diff = static_cast<unsigned char>(a.size() != b.size() ? 1u : 0u);
    const size_t maxLen = std::max(a.size(), b.size());
    for (size_t i = 0; i < maxLen; ++i) {
        const unsigned char ca = (i < a.size()) ? static_cast<unsigned char>(a[i]) : 0u;
        const unsigned char cb = (i < b.size()) ? static_cast<unsigned char>(b[i]) : 0u;
        diff = static_cast<unsigned char>(diff | static_cast<unsigned char>(ca ^ cb));
    }
    return diff == 0u;
}

/// 校验高熵 Bearer Token 格式（长度 32..256，仅允许 URL/HTTP 安全字符，拒绝空白与控制字符）。
inline bool isValidHookBearerToken(std::string_view token) noexcept {
    if (token.size() < kMinBearerTokenLength || token.size() > kMaxBearerTokenLength) {
        return false;
    }
    for (unsigned char ch : token) {
        const bool ok = (ch >= '0' && ch <= '9') ||
                        (ch >= 'a' && ch <= 'z') ||
                        (ch >= 'A' && ch <= 'Z') ||
                        ch == '-' || ch == '_' || ch == '.';
        if (!ok) return false;
    }
    return true;
}

/// 使用操作系统加密安全随机源生成高熵随机十六进制 Token（默认 256-bit / 64 hex 字符）。
inline std::string generateRandomHexToken(size_t byteCount = kDefaultTokenBytes) {
    const size_t n = std::clamp<size_t>(byteCount, 16, 64);
    std::vector<uint8_t> buf(n, 0);
    bool filled = false;

#ifdef _WIN32
    if (HMODULE bcryptMod = island::system_loader::loadSystemLibraryW(L"bcrypt.dll")) {
        using BCryptGenRandomFn = LONG(WINAPI*)(void*, uint8_t*, ULONG, ULONG);
        auto fn = reinterpret_cast<BCryptGenRandomFn>(
            reinterpret_cast<void*>(GetProcAddress(bcryptMod, "BCryptGenRandom")));
        constexpr ULONG kUseSystemPreferredRng = 0x00000002UL;
        if (fn && fn(nullptr, buf.data(), static_cast<ULONG>(buf.size()), kUseSystemPreferredRng) == 0) {
            filled = true;
        }
        FreeLibrary(bcryptMod);
    }
    if (!filled) {
        if (HMODULE advMod = GetModuleHandleW(L"advapi32.dll")) {
            using RtlGenRandomFn = BOOLEAN(WINAPI*)(void*, ULONG);
            auto fn = reinterpret_cast<RtlGenRandomFn>(
                reinterpret_cast<void*>(GetProcAddress(advMod, "SystemFunction036")));
            if (fn && fn(buf.data(), static_cast<ULONG>(buf.size()))) {
                filled = true;
            }
        }
    }
#else
    {
        std::ifstream urandom("/dev/urandom", std::ios::binary);
        if (urandom) {
            urandom.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
            if (urandom.gcount() == static_cast<std::streamsize>(buf.size())) {
                filled = true;
            }
        }
    }
#endif

    if (!filled) {
        std::random_device rd;
        for (size_t i = 0; i < buf.size(); ++i) {
            buf[i] = static_cast<uint8_t>(rd() & 0xFFu);
        }
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(buf.size() * 2);
    for (uint8_t b : buf) {
        out.push_back(kHex[(b >> 4) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

/// 严格校验 Host 请求头：仅允许 127.0.0.1:<port>、localhost:<port>（忽略大小写）或 [::1]:<port>。
inline bool isAllowedLoopbackHost(std::string_view hostHeader, uint16_t boundPort) noexcept {
    if (boundPort == 0 || hostHeader.empty()) return false;
    for (unsigned char ch : hostHeader) {
        if (ch <= 0x20 || ch == 0x7f) return false;
    }
    const std::string portSuffix = ":" + std::to_string(boundPort);
    const std::string lower = asciiLower(hostHeader);
    return lower == ("127.0.0.1" + portSuffix) ||
           lower == ("localhost" + portSuffix) ||
           lower == ("[::1]" + portSuffix);
}

/// 严格校验 Content-Type 是否为 application/json（允许合法参数如 ; charset=utf-8）。
inline bool isJsonContentType(std::string_view contentType) noexcept {
    const std::string_view trimmed = trimHttpOws(contentType);
    if (trimmed.empty()) return false;
    const size_t semi = trimmed.find(';');
    const std::string_view mediaType = trimHttpOws(semi == std::string_view::npos ? trimmed : trimmed.substr(0, semi));
    return asciiLower(mediaType) == "application/json";
}

/// 解析并校验 Authorization: Bearer <token>（常量时间比对）。
inline bool matchesBearerAuthorization(std::string_view authHeader, std::string_view expectedToken) noexcept {
    if (!isValidHookBearerToken(expectedToken)) return false;
    const std::string_view trimmed = trimHttpOws(authHeader);
    const size_t sp = trimmed.find(' ');
    if (sp == std::string_view::npos || sp == 0) return false;
    const std::string_view scheme = trimmed.substr(0, sp);
    if (asciiLower(scheme) != "bearer") return false;
    // 严格要求单空格后紧跟 token，不允许额外空白注入
    const std::string_view token = trimmed.substr(sp + 1);
    if (token.empty() || token.front() == ' ' || token.front() == '\t') return false;
    if (!isValidHookBearerToken(token)) return false;
    return constantTimeEqual(token, expectedToken);
}

struct ParsedHttpHead {
    bool valid = false;
    std::string errorCode;
    int errorStatus = 400;
    std::string errorStatusText = "Bad Request";

    std::string method;
    std::string target;
    std::string version;

    std::vector<std::string> hosts;
    std::vector<std::string> authorizations;
    std::vector<std::string> origins;
    std::vector<std::string> contentTypes;
    bool hasTransferEncoding = false;
    bool hasContentLength = false;
    size_t contentLength = 0;
};

/// 纯 C++23 HTTP/1.1 请求头解析器（不含 \r\n\r\n 尾分隔符）。
inline ParsedHttpHead parseHttpRequestHead(std::string_view rawHead) {
    ParsedHttpHead out{};
    if (rawHead.empty() || rawHead.size() > kMaxHttpHeaderBytes) {
        out.errorCode = "header_too_large";
        out.errorStatus = rawHead.empty() ? 400 : 431;
        out.errorStatusText = rawHead.empty() ? "Bad Request" : "Request Header Fields Too Large";
        return out;
    }

    const size_t firstEol = rawHead.find("\r\n");
    const std::string_view reqLine = (firstEol == std::string_view::npos) ? rawHead : rawHead.substr(0, firstEol);
    if (reqLine.empty() || reqLine.find('\r') != std::string_view::npos || reqLine.find('\n') != std::string_view::npos) {
        out.errorCode = "malformed_request_line";
        return out;
    }

    const size_t sp1 = reqLine.find(' ');
    const size_t sp2 = (sp1 == std::string_view::npos) ? std::string_view::npos : reqLine.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos || sp1 == 0 || sp2 == sp1 + 1 || sp2 + 1 >= reqLine.size()) {
        out.errorCode = "malformed_request_line";
        return out;
    }
    if (reqLine.find(' ', sp2 + 1) != std::string_view::npos) {
        out.errorCode = "malformed_request_line";
        return out;
    }

    out.method = std::string(reqLine.substr(0, sp1));
    out.target = std::string(reqLine.substr(sp1 + 1, sp2 - sp1 - 1));
    out.version = std::string(reqLine.substr(sp2 + 1));
    if (out.version != "HTTP/1.1" && out.version != "HTTP/1.0") {
        out.errorCode = "unsupported_http_version";
        return out;
    }

    size_t pos = (firstEol == std::string_view::npos) ? rawHead.size() : (firstEol + 2);
    while (pos < rawHead.size()) {
        const size_t eol = rawHead.find("\r\n", pos);
        const std::string_view line = (eol == std::string_view::npos) ? rawHead.substr(pos) : rawHead.substr(pos, eol - pos);
        pos = (eol == std::string_view::npos) ? rawHead.size() : (eol + 2);
        if (line.empty()) continue;
        // 拒绝 obs-fold 与裸 CR/LF
        if (line.front() == ' ' || line.front() == '\t' ||
            line.find('\r') != std::string_view::npos || line.find('\n') != std::string_view::npos) {
            out.errorCode = "malformed_header";
            return out;
        }
        const size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            out.errorCode = "malformed_header";
            return out;
        }
        const std::string_view rawName = line.substr(0, colon);
        // Header 字段名不得包含空白或控制字符
        for (unsigned char ch : rawName) {
            if (ch <= 0x20 || ch == 0x7f) {
                out.errorCode = "malformed_header_name";
                return out;
            }
        }
        const std::string name = asciiLower(rawName);
        const std::string_view val = trimHttpOws(line.substr(colon + 1));
        for (unsigned char ch : val) {
            if ((ch < 0x20 && ch != '\t') || ch == 0x7f) {
                out.errorCode = "malformed_header_value";
                return out;
            }
        }

        if (name == "host") {
            out.hosts.emplace_back(val);
        } else if (name == "authorization") {
            out.authorizations.emplace_back(val);
        } else if (name == "origin") {
            out.origins.emplace_back(val);
        } else if (name == "content-type") {
            out.contentTypes.emplace_back(val);
        } else if (name == "transfer-encoding") {
            out.hasTransferEncoding = true;
        } else if (name == "content-length") {
            if (val.empty()) {
                out.errorCode = "invalid_content_length";
                return out;
            }
            size_t parsedLen = 0;
            const auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), parsedLen);
            if (ec != std::errc{} || ptr != val.data() + val.size()) {
                out.errorCode = "invalid_content_length";
                return out;
            }
            if (out.hasContentLength && out.contentLength != parsedLen) {
                out.errorCode = "conflicting_content_length";
                return out;
            }
            out.hasContentLength = true;
            out.contentLength = parsedLen;
        }
    }

    if (out.hasTransferEncoding) {
        out.errorCode = "transfer_encoding_not_allowed";
        return out;
    }
    if (out.contentLength > kMaxHttpBodyBytes) {
        out.errorCode = "payload_too_large";
        out.errorStatus = 413;
        out.errorStatusText = "Payload Too Large";
        return out;
    }

    out.valid = true;
    return out;
}

enum class HookRoute {
    None,
    Health,
    Hook,
};

struct HttpHookValidationResult {
    bool ok = false;
    HookRoute route = HookRoute::None;
    int statusCode = 403;
    std::string statusText = "Forbidden";
    std::string errorCode;
};

/// 校验本地 HTTP Hook 请求：防 CSRF（拒绝 Origin）、防 DNS Rebinding（严格 Host）、强 Bearer Token 鉴权、强制 JSON Content-Type。
inline HttpHookValidationResult validateHttpHookRequest(const ParsedHttpHead& head,
                                                        uint16_t boundPort,
                                                        std::string_view expectedToken) {
    HttpHookValidationResult res{};
    if (!head.valid) {
        res.statusCode = head.errorStatus;
        res.statusText = head.errorStatusText;
        res.errorCode = head.errorCode.empty() ? "bad_request" : head.errorCode;
        return res;
    }
    if (!isValidHookBearerToken(expectedToken)) {
        res.statusCode = 500;
        res.statusText = "Internal Server Error";
        res.errorCode = "server_token_uninitialized";
        return res;
    }
    // 1. 严格拒绝任何携带 Origin 头的浏览器跨站请求（CSRF 防护）
    if (!head.origins.empty()) {
        res.statusCode = 403;
        res.statusText = "Forbidden";
        res.errorCode = "cross_origin_forbidden";
        return res;
    }
    // 2. 严格要求单一合法环回 Host:<port>（DNS Rebinding 防护）
    if (head.hosts.size() != 1 || !isAllowedLoopbackHost(head.hosts.front(), boundPort)) {
        res.statusCode = 403;
        res.statusText = "Forbidden";
        res.errorCode = "invalid_host";
        return res;
    }
    // 3. 严格要求单一 Authorization: Bearer <token>（常量时间比对）
    if (head.authorizations.size() != 1 || !matchesBearerAuthorization(head.authorizations.front(), expectedToken)) {
        res.statusCode = 401;
        res.statusText = "Unauthorized";
        res.errorCode = "unauthorized";
        return res;
    }

    // 4. 路由与 Content-Type 校验
    if (head.method == "GET" && (head.target == "/health" || head.target == "/agent/health")) {
        res.ok = true;
        res.route = HookRoute::Health;
        res.statusCode = 200;
        res.statusText = "OK";
        return res;
    }
    if (head.target == "/hook" || head.target == "/agent/hook") {
        if (head.method != "POST") {
            res.statusCode = 405;
            res.statusText = "Method Not Allowed";
            res.errorCode = "method_not_allowed";
            return res;
        }
        if (head.contentTypes.size() != 1 || !isJsonContentType(head.contentTypes.front())) {
            res.statusCode = 415;
            res.statusText = "Unsupported Media Type";
            res.errorCode = "unsupported_media_type";
            return res;
        }
        res.ok = true;
        res.route = HookRoute::Hook;
        res.statusCode = 200;
        res.statusText = "OK";
        return res;
    }

    res.statusCode = 404;
    res.statusText = "Not Found";
    res.errorCode = "not_found";
    return res;
}

enum class BodyReadOutcome : uint8_t {
    Complete = 0,
    TimedOut = 1,
    PrematureEofOrError = 2,
    ServerStopped = 3,
};

struct HttpBodyCompletenessResult {
    bool ok = false;
    int statusCode = 200;
    std::string statusText = "OK";
    std::string errorCode;
};

/// 严格校验已读取请求体长度是否满足 Content-Length 声明：
/// - 读齐（含 Content-Length: 0）返回 ok=true；
/// - 读取超时返回 408 Request Timeout；
/// - 提前断连或底层读错返回 400 Bad Request；
/// - 服务端停机返回 503 Service Unavailable。
inline HttpBodyCompletenessResult validateHttpBodyCompleteness(
    size_t declaredContentLength,
    size_t receivedBodyBytes,
    BodyReadOutcome readOutcome) {
    HttpBodyCompletenessResult res{};
    if (readOutcome == BodyReadOutcome::ServerStopped) {
        res.statusCode = 503;
        res.statusText = "Service Unavailable";
        res.errorCode = "server_stopping";
        return res;
    }
    if (receivedBodyBytes >= declaredContentLength) {
        res.ok = true;
        return res;
    }
    if (readOutcome == BodyReadOutcome::TimedOut) {
        res.statusCode = 408;
        res.statusText = "Request Timeout";
        res.errorCode = "request_body_timeout";
        return res;
    }
    res.statusCode = 400;
    res.statusText = "Bad Request";
    res.errorCode = "incomplete_request_body";
    return res;
}

/// 生成供 curl -K 使用的独立鉴权配置文件内容，避免将 Bearer Token 暴露在进程命令行参数中。
inline std::string formatCurlAuthConfig(std::string_view token) {
    if (!isValidHookBearerToken(token)) return {};
    return std::string("header = \"Authorization: Bearer ") + std::string(token) + "\"\n";
}

/// 构造带 curl 配置文件认证的本地 Hook 命令（供 Claude Code / Cursor / Gemini CLI 写入）。
inline std::wstring buildAuthenticatedHookCurlCommand(std::wstring_view authConfigPath, uint16_t port = 19876) {
    std::wstring cmd = L"curl -sS --connect-timeout 5 -m 310 -X POST";
    if (!authConfigPath.empty()) {
        cmd += L" -K \"";
        cmd.append(authConfigPath);
        cmd += L"\"";
    }
    cmd += L" -H \"Content-Type: application/json\" --data-binary @- http://127.0.0.1:";
    cmd += std::to_wstring(port);
    cmd += L"/hook";
    return cmd;
}

inline std::string buildAuthenticatedHookCurlCommand(std::string_view authConfigPath, uint16_t port = 19876) {
    std::string cmd = "curl -sS --connect-timeout 5 -m 310 -X POST";
    if (!authConfigPath.empty()) {
        cmd += " -K \"";
        cmd.append(authConfigPath);
        cmd += "\"";
    }
    cmd += " -H \"Content-Type: application/json\" --data-binary @- http://127.0.0.1:";
    cmd += std::to_string(port);
    cmd += "/hook";
    return cmd;
}

#ifdef _WIN32
namespace detail_win32 {

struct LocalFreeDeleter {
    void operator()(void* p) const noexcept {
        if (p) LocalFree(p);
    }
};

inline bool isReparsePointWin32(const std::filesystem::path& p) noexcept {
    const DWORD attrs = GetFileAttributesW(p.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

inline std::optional<std::wstring> queryCurrentProcessUserSidW() {
    HANDLE rawToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawToken) || !rawToken) {
        return std::nullopt;
    }
    DWORD needed = 0;
    GetTokenInformation(rawToken, TokenUser, nullptr, 0, &needed);
    if (needed == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        CloseHandle(rawToken);
        return std::nullopt;
    }
    std::vector<BYTE> buf(needed);
    if (!GetTokenInformation(rawToken, TokenUser, buf.data(), needed, &needed)) {
        CloseHandle(rawToken);
        return std::nullopt;
    }
    CloseHandle(rawToken);
    const auto* tu = reinterpret_cast<const TOKEN_USER*>(buf.data());
    if (!tu || !tu->User.Sid || !IsValidSid(tu->User.Sid)) {
        return std::nullopt;
    }
    LPWSTR sidStr = nullptr;
    if (!ConvertSidToStringSidW(tu->User.Sid, &sidStr) || !sidStr) {
        return std::nullopt;
    }
    std::wstring out(sidStr);
    LocalFree(sidStr);
    return out;
}

inline bool volumeSupportsPersistentAcls(const std::filesystem::path& targetPath) noexcept {
    const std::wstring root = targetPath.root_path().wstring();
    if (root.empty()) return true;
    DWORD fsFlags = 0;
    if (!GetVolumeInformationW(root.c_str(), nullptr, 0, nullptr, nullptr, &fsFlags, nullptr, 0)) {
        return true; // 无法探测时按 NTFS 严格 fail-closed 处理
    }
    return (fsFlags & FILE_PERSISTENT_ACLS) != 0;
}

inline bool applyProtectedPrivateDacl(const std::filesystem::path& targetPath, PSECURITY_DESCRIPTOR sd) {
    if (!sd) return false;
    const DWORD attrs = GetFileAttributesW(targetPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return false;
    }
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL pDacl = nullptr;
    if (!GetSecurityDescriptorDacl(sd, &daclPresent, &pDacl, &daclDefaulted) || !daclPresent || !pDacl) {
        return false;
    }
    std::wstring mutablePath = targetPath.wstring();
    const DWORD err = SetNamedSecurityInfoW(
        mutablePath.data(),
        SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        nullptr,
        nullptr,
        pDacl,
        nullptr);
    if (err == ERROR_SUCCESS) {
        return true;
    }
    // 仅在明确为无持久 ACL 的文件系统（如 FAT32/exFAT U 盘）且系统返回不支持时容忍；NTFS 严格 fail-closed
    if ((err == ERROR_INVALID_FUNCTION || err == ERROR_NOT_SUPPORTED) && !volumeSupportsPersistentAcls(targetPath)) {
        return true;
    }
    return false;
}

} // namespace detail_win32
#endif

/// 持久化高熵 Bearer Token 与 curl 认证配置文件到 <dataDir>/ai-sessions/（拒绝符号链接，私有权限 + 随机独占临时文件原子写入）。
inline std::string loadOrCreatePersistedHookToken(const std::filesystem::path& dataDir,
                                                  std::filesystem::path* outCurlConfigPath = nullptr) {
    if (dataDir.empty()) {
        return generateRandomHexToken(kDefaultTokenBytes);
    }
    std::error_code ec;
    const std::filesystem::path dir = dataDir / "ai-sessions";
    const std::filesystem::path tokenFile = dir / "hook.token";
    const std::filesystem::path curlCfgFile = dir / "hook-auth.curl";
    if (outCurlConfigPath) *outCurlConfigPath = curlCfgFile;

    if (std::filesystem::is_symlink(dir, ec) ||
        std::filesystem::is_symlink(tokenFile, ec) ||
        std::filesystem::is_symlink(curlCfgFile, ec)) {
        return {};
    }

#ifdef _WIN32
    if (detail_win32::isReparsePointWin32(dir) ||
        detail_win32::isReparsePointWin32(tokenFile) ||
        detail_win32::isReparsePointWin32(curlCfgFile)) {
        return {};
    }

    const auto userSidOpt = detail_win32::queryCurrentProcessUserSidW();
    if (!userSidOpt) {
        return {};
    }
    const auto sddlOpt = island::pipe_security::buildRestrictedFileSddl(*userSidOpt);
    if (!sddlOpt || !island::pipe_security::verifyRestrictedFileSddlPolicy(*sddlOpt, *userSidOpt)) {
        return {};
    }
    PSECURITY_DESCRIPTOR rawSd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddlOpt->c_str(), SDDL_REVISION_1, &rawSd, nullptr) ||
        !rawSd) {
        return {};
    }
    std::unique_ptr<void, detail_win32::LocalFreeDeleter> sdGuard(rawSd);
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = rawSd;
    sa.bInheritHandle = FALSE;

    if (!std::filesystem::exists(dataDir, ec)) {
        ec.clear();
        std::filesystem::create_directories(dataDir, ec);
        if (ec) return {};
    }
    if (detail_win32::isReparsePointWin32(dataDir)) {
        return {};
    }
    if (!std::filesystem::exists(dir, ec)) {
        if (!CreateDirectoryW(dir.c_str(), &sa)) {
            const DWORD createErr = GetLastError();
            if (createErr != ERROR_ALREADY_EXISTS) {
                return {};
            }
        }
    }
    if (detail_win32::isReparsePointWin32(dir)) {
        return {};
    }
    if (!detail_win32::applyProtectedPrivateDacl(dir, rawSd)) {
        return {};
    }
#else
    std::filesystem::create_directories(dir, ec);
    if (ec) return {};
    if (std::filesystem::is_symlink(dir, ec)) return {};
    (void)::chmod(dir.c_str(), 0700);
#endif

    std::string token;
    bool loadedExisting = false;
    if (std::filesystem::is_regular_file(tokenFile, ec) && !ec) {
        std::ifstream in(tokenFile, std::ios::binary);
        std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n' || raw.back() == ' ' || raw.back() == '\t')) {
            raw.pop_back();
        }
        if (isValidHookBearerToken(raw)) {
            token = std::move(raw);
            loadedExisting = true;
        }
    }
    if (token.empty()) {
        token = generateRandomHexToken(kDefaultTokenBytes);
    }

    auto writeAtomic = [&](const std::filesystem::path& target, std::string_view content) -> bool {
        std::error_code wec;
        if (std::filesystem::is_symlink(target, wec)) return false;
        const std::string randSuffix = generateRandomHexToken(8);
        const std::string tmpName = "." + target.filename().string() + "-" + randSuffix + ".tmp";
        const std::filesystem::path tmp = target.parent_path() / tmpName;

#ifdef _WIN32
        if (detail_win32::isReparsePointWin32(target)) return false;
        HANDLE hFile = CreateFileW(
            tmp.c_str(),
            GENERIC_WRITE,
            0,
            &sa,
            CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr);
        if (hFile == INVALID_HANDLE_VALUE) {
            return false;
        }
        bool writeOk = true;
        size_t offset = 0;
        while (offset < content.size()) {
            DWORD written = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(content.size() - offset, 65536u));
            if (!WriteFile(hFile, content.data() + offset, chunk, &written, nullptr) || written == 0) {
                writeOk = false;
                break;
            }
            offset += written;
        }
        if (writeOk && !FlushFileBuffers(hFile)) {
            writeOk = false;
        }
        CloseHandle(hFile);
        if (!writeOk) {
            DeleteFileW(tmp.c_str());
            return false;
        }
        if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmp.c_str());
            return false;
        }
        return true;
#else
        const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (fd < 0) {
            return false;
        }
        bool writeOk = (::fchmod(fd, 0600) == 0);
        size_t offset = 0;
        while (writeOk && offset < content.size()) {
            const ssize_t n = ::write(fd, content.data() + offset, content.size() - offset);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                writeOk = false;
                break;
            }
            offset += static_cast<size_t>(n);
        }
        if (writeOk && ::fsync(fd) != 0) {
            writeOk = false;
        }
        if (::close(fd) != 0) {
            writeOk = false;
        }
        if (!writeOk) {
            (void)::unlink(tmp.c_str());
            return false;
        }
        if (::rename(tmp.c_str(), target.c_str()) != 0) {
            (void)::unlink(tmp.c_str());
            return false;
        }
        return true;
#endif
    };

    if (!loadedExisting) {
        if (!writeAtomic(tokenFile, token + "\n")) {
            return {};
        }
    } else {
        // 存量升级兼容：对已存在且有效的 hook.token 自动收敛为受保护私有权限（不破坏原有令牌值）
#ifdef _WIN32
        if (!detail_win32::applyProtectedPrivateDacl(tokenFile, rawSd)) {
            return {};
        }
#else
        struct stat st{};
        if (::lstat(tokenFile.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
            return {};
        }
        if (::chmod(tokenFile.c_str(), 0600) != 0) {
            return {};
        }
#endif
    }
    const std::string curlCfg = formatCurlAuthConfig(token);
    if (curlCfg.empty() || !writeAtomic(curlCfgFile, curlCfg)) {
        return {};
    }
    return token;
}

} // namespace island::ai_session::http_security
