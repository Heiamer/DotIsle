#include "ai_quota.h"
#include <windows.h>
#undef GetObject
#include <wincrypt.h>
#include <winhttp.h>
#include "handles.h"
#include "utf8_util.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>

namespace island {
namespace {

using namespace winrt::Windows::Data::Json;
constexpr size_t kMaxReadBytes = 2 * 1024 * 1024;
constexpr size_t kMaxHttpResponseBytes = 512 * 1024;
constexpr size_t kMaxDpapiEncodedChars = 64 * 1024;
constexpr int64_t kFreshSeconds = 6 * 3600;

struct ApartmentGuard {
    bool initialized = false;
    ApartmentGuard() {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            initialized = true;
        } catch (...) {}
    }
    ~ApartmentGuard() {
        if (initialized) {
            winrt::uninit_apartment();
        }
    }
    ApartmentGuard(const ApartmentGuard&) = delete;
    ApartmentGuard& operator=(const ApartmentGuard&) = delete;
};

void secureZeroString(std::string& s) {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size());
        s.clear();
    }
}

void secureZeroWString(std::wstring& s) {
    if (!s.empty()) {
        SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t));
        s.clear();
    }
}

std::wstring asciiLowerW(std::wstring_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c >= L'A' && c <= L'Z') {
            out.push_back(static_cast<wchar_t>(c - L'A' + L'a'));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

bool hasControlCharsW(std::wstring_view s) {
    for (wchar_t c : s) {
        if (c <= 0x1F || c == 0x7F) return true;
    }
    return false;
}

std::optional<uint32_t> parseDecimalDigitsW(std::wstring_view s) {
    if (s.empty() || s.size() > 10) return std::nullopt;
    uint64_t val = 0;
    for (wchar_t c : s) {
        if (c < L'0' || c > L'9') return std::nullopt;
        val = val * 10 + static_cast<uint64_t>(c - L'0');
        if (val > 0xFFFFFFFFULL) return std::nullopt;
    }
    return static_cast<uint32_t>(val);
}

bool isValidPortDigitsW(std::wstring_view portStr) {
    if (portStr.empty() || portStr.size() > 5) return false;
    auto p = parseDecimalDigitsW(portStr);
    return p.has_value() && *p >= 1 && *p <= 65535;
}

bool parseCanonicalIpv4W(std::wstring_view host, std::array<uint8_t, 4>& out) {
    size_t start = 0;
    for (size_t part = 0; part < 4; ++part) {
        size_t dot = (part < 3) ? host.find(L'.', start) : std::wstring_view::npos;
        if (part < 3 && dot == std::wstring_view::npos) return false;
        if (part == 3 && host.find(L'.', start) != std::wstring_view::npos) return false;
        std::wstring_view seg = (dot == std::wstring_view::npos) ? host.substr(start) : host.substr(start, dot - start);
        if (seg.empty() || seg.size() > 3) return false;
        if (seg.size() > 1 && seg[0] == L'0') return false;
        auto num = parseDecimalDigitsW(seg);
        if (!num || *num > 255) return false;
        out[part] = static_cast<uint8_t>(*num);
        start = dot + 1;
    }
    return true;
}

bool isBlockedIpv4(const std::array<uint8_t, 4>& ip) {
    const uint8_t a = ip[0], b = ip[1], c = ip[2];
    if (a == 0) return true;                                   // 0.0.0.0/8
    if (a == 10) return true;                                  // 10.0.0.0/8 RFC1918
    if (a == 100 && (b & 0xC0) == 64) return true;             // 100.64.0.0/10 CGNAT
    if (a == 127) return true;                                 // 127.0.0.0/8 loopback
    if (a == 169 && b == 254) return true;                     // 169.254.0.0/16 link-local & cloud metadata
    if (a == 172 && b >= 16 && b <= 31) return true;           // 172.16.0.0/12 RFC1918
    if (a == 192 && b == 0 && (c == 0 || c == 2)) return true; // 192.0.0.0/24, 192.0.2.0/24
    if (a == 192 && b == 168) return true;                     // 192.168.0.0/16 RFC1918
    if (a == 198 && (b == 18 || b == 19)) return true;         // 198.18.0.0/15 benchmarking
    if (a == 198 && b == 51 && c == 100) return true;          // 198.51.100.0/24 TEST-NET-2
    if (a == 203 && b == 0 && c == 113) return true;           // 203.0.113.0/24 TEST-NET-3
    if (a >= 224) return true;                                 // 224.0.0.0/4 multicast & 240.0.0.0/4 reserved
    return false;
}

bool parseIpv6BytesW(std::wstring_view host, std::array<uint8_t, 16>& out) {
    out.fill(0);
    if (host.empty() || host.size() > 64) return false;
    // Strip zone ID if present — reject zone IDs in URLs as non-public
    if (host.find(L'%') != std::wstring_view::npos) return false;

    std::vector<uint16_t> head;
    std::vector<uint16_t> tail;
    bool seenDoubleColon = false;
    size_t i = 0;

    auto parseHexGroup = [&](std::wstring_view seg) -> std::optional<uint16_t> {
        if (seg.empty() || seg.size() > 4) return std::nullopt;
        uint32_t v = 0;
        for (wchar_t ch : seg) {
            v <<= 4;
            if (ch >= L'0' && ch <= L'9')
                v |= static_cast<uint32_t>(ch - L'0');
            else if (ch >= L'a' && ch <= L'f')
                v |= static_cast<uint32_t>(ch - L'a' + 10);
            else if (ch >= L'A' && ch <= L'F')
                v |= static_cast<uint32_t>(ch - L'A' + 10);
            else
                return std::nullopt;
        }
        return static_cast<uint16_t>(v);
    };

    if (host.starts_with(L"::")) {
        seenDoubleColon = true;
        i = 2;
    } else if (host.starts_with(L":")) {
        return false;
    }

    while (i < host.size()) {
        auto& target = seenDoubleColon ? tail : head;
        size_t colon = host.find(L':', i);
        std::wstring_view seg = (colon == std::wstring_view::npos) ? host.substr(i) : host.substr(i, colon - i);
        if (seg.find(L'.') != std::wstring_view::npos) {
            if (colon != std::wstring_view::npos) return false;
            std::array<uint8_t, 4> v4{};
            if (!parseCanonicalIpv4W(seg, v4)) return false;
            target.push_back(static_cast<uint16_t>((static_cast<uint16_t>(v4[0]) << 8) | v4[1]));
            target.push_back(static_cast<uint16_t>((static_cast<uint16_t>(v4[2]) << 8) | v4[3]));
            break;
        }
        auto grp = parseHexGroup(seg);
        if (!grp) return false;
        target.push_back(*grp);
        if (colon == std::wstring_view::npos) break;
        if (colon + 1 < host.size() && host[colon + 1] == L':') {
            if (seenDoubleColon) return false;
            seenDoubleColon = true;
            i = colon + 2;
        } else {
            i = colon + 1;
            if (i >= host.size()) return false;
        }
    }

    if (seenDoubleColon) {
        if (head.size() + tail.size() >= 8) return false;
        const size_t zeros = 8 - head.size() - tail.size();
        size_t idx = 0;
        for (uint16_t g : head) {
            out[idx * 2] = static_cast<uint8_t>(g >> 8);
            out[idx * 2 + 1] = static_cast<uint8_t>(g & 0xFF);
            ++idx;
        }
        idx += zeros;
        for (uint16_t g : tail) {
            out[idx * 2] = static_cast<uint8_t>(g >> 8);
            out[idx * 2 + 1] = static_cast<uint8_t>(g & 0xFF);
            ++idx;
        }
    } else {
        if (head.size() != 8) return false;
        for (size_t idx = 0; idx < 8; ++idx) {
            out[idx * 2] = static_cast<uint8_t>(head[idx] >> 8);
            out[idx * 2 + 1] = static_cast<uint8_t>(head[idx] & 0xFF);
        }
    }
    return true;
}

bool isBlockedIpv6(const std::array<uint8_t, 16>& ip) {
    bool allZero = true;
    for (uint8_t b : ip) {
        if (b != 0) {
            allZero = false;
            break;
        }
    }
    if (allZero) return true; // :: unspecified

    bool isLoopback = true;
    for (size_t i = 0; i < 15; ++i) {
        if (ip[i] != 0) {
            isLoopback = false;
            break;
        }
    }
    if (isLoopback && ip[15] == 1) return true; // ::1 loopback

    if ((ip[0] & 0xFE) == 0xFC) return true;                  // fc00::/7 unique local
    if (ip[0] == 0xFE && (ip[1] & 0xC0) == 0x80) return true; // fe80::/10 link-local
    if (ip[0] == 0xFE && (ip[1] & 0xC0) == 0xC0) return true; // fec0::/10 site-local
    if (ip[0] == 0xFF) return true;                           // ff00::/8 multicast

    // ::ffff:a.b.c.d (IPv4-mapped)
    bool isV4Mapped = true;
    for (size_t i = 0; i < 10; ++i) {
        if (ip[i] != 0) {
            isV4Mapped = false;
            break;
        }
    }
    if (isV4Mapped && ip[10] == 0xFF && ip[11] == 0xFF) {
        return isBlockedIpv4({ip[12], ip[13], ip[14], ip[15]});
    }

    // ::a.b.c.d (IPv4-compatible)
    bool isV4Compat = true;
    for (size_t i = 0; i < 12; ++i) {
        if (ip[i] != 0) {
            isV4Compat = false;
            break;
        }
    }
    if (isV4Compat) {
        return isBlockedIpv4({ip[12], ip[13], ip[14], ip[15]});
    }

    // 2002::/16 (6to4)
    if (ip[0] == 0x20 && ip[1] == 0x02) {
        return isBlockedIpv4({ip[2], ip[3], ip[4], ip[5]});
    }

    return false;
}

bool isAllNumericHostLabelsW(std::wstring_view host) {
    if (host.empty()) return false;
    size_t start = 0;
    while (start < host.size()) {
        size_t dot = host.find(L'.', start);
        std::wstring_view seg = (dot == std::wstring_view::npos) ? host.substr(start) : host.substr(start, dot - start);
        if (seg.empty()) return true;
        if (seg.starts_with(L"0x") || seg.starts_with(L"0X")) {
            if (seg.size() <= 2) return true;
            for (size_t i = 2; i < seg.size(); ++i) {
                wchar_t c = seg[i];
                bool isHex = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
                if (!isHex) return false;
            }
        } else {
            for (wchar_t c : seg) {
                if (c < L'0' || c > L'9') return false;
            }
        }
        if (dot == std::wstring_view::npos) break;
        start = dot + 1;
    }
    return true;
}

bool isBlockedSsrfHostW(std::wstring_view rawHost, bool isIpv6Bracketed) {
    std::wstring host = asciiLowerW(rawHost);
    while (!host.empty() && host.back() == L'.') {
        host.pop_back();
    }
    if (host.empty() || host.size() > 253) return true;

    if (isIpv6Bracketed) {
        std::array<uint8_t, 16> v6{};
        if (!parseIpv6BytesW(host, v6)) return true;
        return isBlockedIpv6(v6);
    }

    for (wchar_t c : host) {
        bool ok = (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'.';
        if (!ok) return true;
    }

    if (host == L"localhost" || host.ends_with(L".localhost") || host.ends_with(L".local") ||
        host.ends_with(L".internal") || host == L"metadata.google.internal" || host == L"metadata.goog" ||
        host == L"instance-data") {
        return true;
    }

    std::array<uint8_t, 4> v4{};
    if (parseCanonicalIpv4W(host, v4)) {
        return isBlockedIpv4(v4);
    }

    // 拦截非规范数字/十六进制/八进制 IPv4 混淆（例如 2130706433、0x7f000001、0177.0.0.1、127.1）
    if (isAllNumericHostLabelsW(host)) {
        return true;
    }

    return false;
}

bool parseAndValidateUrlW(std::wstring_view url, bool allowLoopbackHttp, bool forbidQueryAndFragment,
                          std::wstring* errorOut) {
    if (url.empty() || url.size() > 2048 || hasControlCharsW(url)) {
        if (errorOut) *errorOut = L"中转站地址包含非法控制字符或长度无效";
        return false;
    }
    for (wchar_t c : url) {
        if (c == L' ' || c == L'\t' || c == L'\\' || c == L'"' || c == L'\'' || c == L'<' || c == L'>') {
            if (errorOut) *errorOut = L"中转站地址包含非法空白或特殊字符";
            return false;
        }
    }

    bool isHttps = false;
    size_t prefixLen = 0;
    if (url.size() > 8 && asciiLowerW(url.substr(0, 8)) == L"https://") {
        isHttps = true;
        prefixLen = 8;
    } else if (allowLoopbackHttp && url.size() > 7 && asciiLowerW(url.substr(0, 7)) == L"http://") {
        prefixLen = 7;
    } else {
        if (errorOut) *errorOut = L"中转站地址仅允许使用 https:// 协议";
        return false;
    }

    const std::wstring_view rest = url.substr(prefixLen);
    if (forbidQueryAndFragment &&
        (rest.find(L'?') != std::wstring_view::npos || rest.find(L'#') != std::wstring_view::npos)) {
        if (errorOut) *errorOut = L"中转站基础地址不允许包含查询参数或锚点";
        return false;
    }

    const size_t authEnd = rest.find_first_of(L"/?#");
    const std::wstring_view authority = (authEnd == std::wstring_view::npos) ? rest : rest.substr(0, authEnd);
    if (authority.empty() || authority.find(L'@') != std::wstring_view::npos) {
        if (errorOut) *errorOut = L"中转站地址主机段无效或不允许内嵌认证信息";
        return false;
    }

    std::wstring_view host;
    bool isIpv6Bracketed = false;
    if (authority.front() == L'[') {
        const size_t closeBracket = authority.find(L']');
        if (closeBracket == std::wstring_view::npos) {
            if (errorOut) *errorOut = L"中转站 IPv6 地址格式无效";
            return false;
        }
        host = authority.substr(1, closeBracket - 1);
        isIpv6Bracketed = true;
        if (closeBracket + 1 < authority.size()) {
            if (authority[closeBracket + 1] != L':' || !isValidPortDigitsW(authority.substr(closeBracket + 2))) {
                if (errorOut) *errorOut = L"中转站端口无效";
                return false;
            }
        }
    } else {
        if (authority.find(L'[') != std::wstring_view::npos || authority.find(L']') != std::wstring_view::npos) {
            if (errorOut) *errorOut = L"中转站地址格式无效";
            return false;
        }
        if (const size_t colon = authority.find(L':'); colon != std::wstring_view::npos) {
            if (authority.substr(colon + 1).find(L':') != std::wstring_view::npos ||
                !isValidPortDigitsW(authority.substr(colon + 1))) {
                if (errorOut) *errorOut = L"中转站端口无效";
                return false;
            }
            host = authority.substr(0, colon);
        } else {
            host = authority;
        }
    }

    if (host.empty()) {
        if (errorOut) *errorOut = L"中转站主机名为空";
        return false;
    }

    if (allowLoopbackHttp && host == L"127.0.0.1") {
        return true;
    }
    if (!isHttps) {
        if (errorOut) *errorOut = L"中转站地址仅允许使用 https:// 协议";
        return false;
    }
    if (isBlockedSsrfHostW(host, isIpv6Bracketed)) {
        if (errorOut) *errorOut = L"拒绝访问本地回环、内网或云元数据地址";
        return false;
    }

    // 拦截路径中的 ".." 段
    if (authEnd != std::wstring_view::npos && rest[authEnd] == L'/') {
        const std::wstring_view pathPart = rest.substr(authEnd);
        const size_t pathEnd = pathPart.find_first_of(L"?#");
        const std::wstring_view purePath =
            (pathEnd == std::wstring_view::npos) ? pathPart : pathPart.substr(0, pathEnd);
        size_t segStart = 0;
        for (size_t i = 0; i <= purePath.size(); ++i) {
            if (i == purePath.size() || purePath[i] == L'/') {
                if (purePath.substr(segStart, i - segStart) == L"..") {
                    if (errorOut) *errorOut = L"中转站地址路径不允许包含上级目录跳转";
                    return false;
                }
                segStart = i + 1;
            }
        }
    }

    return true;
}

bool isSafeHttpMethod(std::wstring_view method) {
    return method == L"GET" || method == L"POST" || method == L"HEAD";
}

bool validateHeaders(const std::vector<std::pair<std::wstring, std::wstring>>& headers) {
    for (const auto& [k, v] : headers) {
        if (!AiQuotaMonitor::isSafeHeaderName(k) || !AiQuotaMonitor::isSafeHeaderValue(v)) {
            return false;
        }
    }
    return true;
}

JsonObject protectJsonObjectSecrets(const JsonObject& src, bool* migratedOut);
JsonArray protectJsonArraySecrets(const JsonArray& src, bool* migratedOut);

JsonObject protectJsonObjectSecrets(const JsonObject& src, bool* migratedOut) {
    JsonObject out;
    if (!src) return out;
    for (const auto& kv : src) {
        const std::wstring key(kv.Key());
        const auto val = kv.Value();
        if (!val) {
            out.SetNamedValue(key, JsonValue::CreateNullValue());
            continue;
        }
        if (val.ValueType() == JsonValueType::String && AiQuotaMonitor::isSensitiveFieldKey(key)) {
            std::wstring raw(val.GetString());
            if (!raw.empty() && !AiQuotaMonitor::isProtectedSecret(raw)) {
                auto enc = AiQuotaMonitor::protectSecret(raw);
                secureZeroWString(raw);
                if (enc) {
                    out.SetNamedValue(key, JsonValue::CreateStringValue(*enc));
                    if (migratedOut) *migratedOut = true;
                    continue;
                }
            }
            out.SetNamedValue(key, val);
        } else if (val.ValueType() == JsonValueType::Object) {
            out.SetNamedValue(key, protectJsonObjectSecrets(val.GetObject(), migratedOut));
        } else if (val.ValueType() == JsonValueType::Array) {
            out.SetNamedValue(key, protectJsonArraySecrets(val.GetArray(), migratedOut));
        } else {
            out.SetNamedValue(key, val);
        }
    }
    return out;
}

JsonArray protectJsonArraySecrets(const JsonArray& src, bool* migratedOut) {
    JsonArray out;
    if (!src) return out;
    for (const auto& item : src) {
        if (!item) {
            out.Append(JsonValue::CreateNullValue());
        } else if (item.ValueType() == JsonValueType::Object) {
            out.Append(protectJsonObjectSecrets(item.GetObject(), migratedOut));
        } else if (item.ValueType() == JsonValueType::Array) {
            out.Append(protectJsonArraySecrets(item.GetArray(), migratedOut));
        } else {
            out.Append(item);
        }
    }
    return out;
}

JsonObject sanitizeJsonObjectForSnapshot(const JsonObject& src);
JsonArray sanitizeJsonArrayForSnapshot(const JsonArray& src);

JsonObject sanitizeJsonObjectForSnapshot(const JsonObject& src) {
    JsonObject out;
    if (!src) return out;
    for (const auto& kv : src) {
        const std::wstring key(kv.Key());
        if (AiQuotaMonitor::isSensitiveFieldKey(key)) {
            continue;
        }
        const auto val = kv.Value();
        if (!val) {
            out.SetNamedValue(key, JsonValue::CreateNullValue());
        } else if (val.ValueType() == JsonValueType::Object) {
            out.SetNamedValue(key, sanitizeJsonObjectForSnapshot(val.GetObject()));
        } else if (val.ValueType() == JsonValueType::Array) {
            out.SetNamedValue(key, sanitizeJsonArrayForSnapshot(val.GetArray()));
        } else {
            out.SetNamedValue(key, val);
        }
    }
    return out;
}

JsonArray sanitizeJsonArrayForSnapshot(const JsonArray& src) {
    JsonArray out;
    if (!src) return out;
    for (const auto& item : src) {
        if (!item) {
            out.Append(JsonValue::CreateNullValue());
        } else if (item.ValueType() == JsonValueType::Object) {
            out.Append(sanitizeJsonObjectForSnapshot(item.GetObject()));
        } else if (item.ValueType() == JsonValueType::Array) {
            out.Append(sanitizeJsonArrayForSnapshot(item.GetArray()));
        } else {
            out.Append(item);
        }
    }
    return out;
}

struct SourceTypeInfo {
    const wchar_t* id;
    const wchar_t* name;
    const wchar_t* mode;
    const wchar_t* suggestedAgent;
};

constexpr SourceTypeInfo kRegistry[] = {
    {L"codex", L"Codex", L"local", L"codex"},
    {L"claude", L"Claude", L"local", L"claude"},
    {L"antigravity", L"Antigravity", L"local", L"antigravity"},
    {L"cursor", L"Cursor", L"profile", L"cursor"},
    {L"grokbot", L"Grok Bot", L"profile", nullptr},
    {L"zcode", L"ZCode", L"profile", nullptr},
    {L"dsh", L"DeepSeek Harness", L"profile", nullptr},
    {L"kimi", L"Kimi Code", L"profile", nullptr},
    {L"opencode", L"OpenCode", L"profile", nullptr},
    {L"codeagent", L"CodeAgent", L"profile", nullptr},
    {L"commandcode", L"Command Code", L"profile", nullptr},
    {L"workbuddy", L"WorkBuddy", L"browser", nullptr},
    {L"workbuddy-ai", L"WorkBuddy AI", L"browser", nullptr},
    {L"mimo", L"Xiaomi MiMo 桌面订阅", L"browser", nullptr},
    {L"mimo-linked", L"Xiaomi MiMo 已关联套餐", L"profile", nullptr},
    {L"qoder", L"Qoder", L"profile", nullptr},
    {L"qoder-cn", L"Qoder CN", L"profile", nullptr},
    {L"qwenwork-cn", L"千问办公", L"profile", nullptr},
    {L"qwenwork", L"QwenWork", L"profile", nullptr},
    {L"trae", L"TRAE", L"profile", L"trae"},
    {L"trae-cn", L"TRAE CN", L"profile", L"trae"},
    {L"qianwen", L"千问", L"browser", nullptr},
    {L"qwencloud", L"QwenCloud", L"browser", nullptr},
    {L"doubao", L"豆包", L"browser", nullptr},
    {L"dola", L"Dola", L"browser", nullptr},
    {L"glm-cn", L"智谱 GLM", L"key", nullptr},
    {L"glm-global", L"Z.ai GLM", L"key", nullptr},
    {L"mimo-api", L"Xiaomi MiMo API", L"key", nullptr},
    {L"mimo-token-plan", L"Xiaomi MiMo Token Plan", L"key", nullptr},
    {L"deepseek", L"DeepSeek", L"key", nullptr},
    {L"kimi-api", L"Kimi Code API", L"key", nullptr},
    {L"kimi-platform", L"Kimi 开放平台", L"key", nullptr},
    {L"opencode-go", L"OpenCode Go", L"key", nullptr},
    {L"commandcode-api", L"Command Code API", L"key", nullptr},
    {L"openrouter", L"OpenRouter", L"key", nullptr},
    {L"newapi", L"New API 中转站", L"relay", nullptr},
    {L"sub2api", L"Sub2API 中转站", L"relay", nullptr},
    {L"volcengine-ark", L"火山方舟", L"cloud-ak", nullptr},
    {L"byteplus-ark", L"BytePlus ModelArk", L"cloud-ak", nullptr},
    {L"aliyun-bss", L"阿里云账户余额", L"cloud-ak", nullptr},
    {L"custom", L"自定义 JavaScript", L"custom", nullptr},
};

const SourceTypeInfo* findProvider(std::wstring_view id) {
    for (const auto& item : kRegistry) {
        if (id == item.id) return &item;
    }
    return nullptr;
}

int64_t unixNowSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::wstring envVar(const wchar_t* name) {
    wchar_t buf[32768]{};
    DWORD n = GetEnvironmentVariableW(name, buf, ARRAYSIZE(buf));
    return (n > 0 && n < ARRAYSIZE(buf)) ? std::wstring(buf, n) : std::wstring{};
}

std::wstring formatPercentLeft(double left) {
    return std::format(L"剩余 {:.1f}%", std::clamp(left, 0.0, 100.0));
}

std::wstring formatMoney(double amount, const std::wstring& currency) {
    if (currency == L"USD") return std::format(L"${:.2f}", amount);
    if (currency == L"CNY") return std::format(L"¥{:.2f}", amount);
    return std::format(L"{:.2f} {}", amount, currency);
}

std::optional<int64_t> parseStampSec(const IJsonValue& v) {
    if (!v) return std::nullopt;
    if (v.ValueType() == JsonValueType::Number) {
        double d = v.GetNumber();
        if (!std::isfinite(d) || d <= 0.0) return std::nullopt;
        int64_t n = static_cast<int64_t>(d);
        return (n >= 100000000000LL) ? (n / 1000) : n;
    }
    if (v.ValueType() == JsonValueType::String) {
        std::wstring s(v.GetString());
        if (s.size() >= 19 && s[4] == L'-' && s[7] == L'-' && (s[10] == L'T' || s[10] == L' ')) {
            std::tm tm{};
            int y = 0, mo = 0, d = 0, h = 0, mi = 0, sc = 0;
            if (swscanf_s(s.c_str(), L"%d-%d-%d%*c%d:%d:%d", &y, &mo, &d, &h, &mi, &sc) == 6) {
                tm.tm_year = y - 1900;
                tm.tm_mon = mo - 1;
                tm.tm_mday = d;
                tm.tm_hour = h;
                tm.tm_min = mi;
                tm.tm_sec = sc;
                time_t t = _mkgmtime(&tm);
                if (t > 0) return static_cast<int64_t>(t);
            }
        }
        try {
            int64_t n = std::stoll(s);
            if (n > 0) return (n >= 100000000000LL) ? (n / 1000) : n;
        } catch (...) {}
    }
    return std::nullopt;
}

std::optional<double> jsonNum(const JsonObject& obj, std::wstring_view key) {
    if (!obj) return std::nullopt;
    auto v = obj.TryLookup(key);
    if (!v) return std::nullopt;
    if (v.ValueType() == JsonValueType::Number) {
        double d = v.GetNumber();
        return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
    }
    if (v.ValueType() == JsonValueType::String) {
        try {
            double d = std::stod(std::wstring(v.GetString()));
            return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
        } catch (...) {}
    }
    return std::nullopt;
}

std::wstring jsonStr(const JsonObject& obj, std::wstring_view key) {
    if (!obj) return {};
    auto v = obj.TryLookup(key);
    return (v && v.ValueType() == JsonValueType::String) ? std::wstring(v.GetString()) : std::wstring{};
}

// ---------- WinHTTP 轻量请求（用于外部 API 与 Antigravity 本机守护进程） ----------

std::optional<std::string> httpRequest(HINTERNET hSession, const std::wstring& url, const std::wstring& method,
                                       const std::vector<std::pair<std::wstring, std::wstring>>& headers,
                                       const std::string& body, bool ignoreSelfSigned = false, int timeoutMs = 2500,
                                       bool allowLoopbackHttp = false) {
    if (!hSession) return std::nullopt;
    if (!AiQuotaMonitor::isSafeRequestUrl(url, allowLoopbackHttp) || !isSafeHttpMethod(method) ||
        !validateHeaders(headers)) {
        return std::nullopt;
    }

    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &uc)) return std::nullopt;
    if (uc.dwHostNameLength == 0 || uc.dwUserNameLength > 0 || uc.dwPasswordLength > 0) return std::nullopt;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && !(allowLoopbackHttp && uc.nScheme == INTERNET_SCHEME_HTTP)) {
        return std::nullopt;
    }

    UniqueWinHttp hConnect(WinHttpConnect(hSession, host, uc.nPort, 0));
    if (!hConnect) return std::nullopt;

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    const wchar_t* reqPath = (uc.dwUrlPathLength > 0) ? path : L"/";
    UniqueWinHttp hReq(WinHttpOpenRequest(hConnect.get(), method.c_str(), reqPath, nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    if (!hReq) return std::nullopt;

    WinHttpSetTimeouts(hReq.get(), timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    DWORD optDisableRedirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(hReq.get(), WINHTTP_OPTION_REDIRECT_POLICY, &optDisableRedirect,
                          sizeof(optDisableRedirect))) {
        return std::nullopt;
    }
    if (ignoreSelfSigned && allowLoopbackHttp && uc.nScheme == INTERNET_SCHEME_HTTPS) {
        DWORD secFlags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                         SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
        WinHttpSetOption(hReq.get(), WINHTTP_OPTION_SECURITY_FLAGS, &secFlags, sizeof(secFlags));
    }

    for (const auto& [k, v] : headers) {
        std::wstring hdr = k + L": " + v + L"\r\n";
        BOOL added = WinHttpAddRequestHeaders(hReq.get(), hdr.c_str(), static_cast<DWORD>(hdr.size()),
                                              WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        secureZeroWString(hdr);
        if (!added) return std::nullopt;
    }

    BOOL ok = WinHttpSendRequest(hReq.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                 body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
                                 static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
    if (ok) ok = WinHttpReceiveResponse(hReq.get(), nullptr);

    std::optional<std::string> out;
    if (ok) {
        DWORD statusCode = 0, statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hReq.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
        if (statusCode >= 200 && statusCode < 300) {
            std::string resp;
            bool exceededCap = false;
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(hReq.get(), &avail) || avail == 0) break;
                if (avail > kMaxHttpResponseBytes || resp.size() > kMaxHttpResponseBytes - avail) {
                    exceededCap = true;
                    break;
                }
                const DWORD toRead = std::min<DWORD>(avail, 16384);
                size_t cur = resp.size();
                resp.resize(cur + toRead);
                DWORD got = 0;
                if (!WinHttpReadData(hReq.get(), resp.data() + cur, toRead, &got)) {
                    exceededCap = true;
                    break;
                }
                resp.resize(cur + got);
                if (resp.size() > kMaxHttpResponseBytes) {
                    exceededCap = true;
                    break;
                }
                if (got == 0) break;
            }
            if (!exceededCap) {
                out = std::move(resp);
            }
        }
    }
    return out;
}

// ---------- DPAPI 凭证解密（对照 ai_quota_sources.rs） ----------

struct DecryptedCred {
    std::wstring provider;
    std::wstring site;
    std::wstring token;
    ~DecryptedCred() { secureZeroWString(token); }
};

std::optional<DecryptedCred> readDpapiCredential(const std::filesystem::path& dataDir, const std::wstring& id,
                                                 const std::wstring& expectedProvider,
                                                 const std::wstring& expectedSite) {
    if (dataDir.empty() || !AiQuotaMonitor::isValidProfileId(id)) return std::nullopt;
    auto p = dataDir / L"ai-quota" / (id + L".dpapi");
    std::error_code ec;
    if (!std::filesystem::is_regular_file(p, ec)) return std::nullopt;
    auto sz = std::filesystem::file_size(p, ec);
    if (ec || sz == 0 || sz > 48 * 1024) return std::nullopt;
    std::ifstream f(p, std::ios::binary);
    std::vector<uint8_t> enc(static_cast<size_t>(sz));
    if (!f.read(reinterpret_cast<char*>(enc.data()), static_cast<std::streamsize>(sz))) return std::nullopt;

    std::wstring widePlain;
    std::string_view rawView(reinterpret_cast<const char*>(enc.data()), enc.size());
    if (rawView.starts_with("dpapi:v1:")) {
        auto dec = AiQuotaMonitor::unprotectSecret(utf8ToWide(rawView));
        if (!dec) return std::nullopt;
        widePlain = std::move(*dec);
    } else {
        DATA_BLOB inBlob{static_cast<DWORD>(enc.size()), enc.data()};
        DATA_BLOB outBlob{};
        if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
            return std::nullopt;
        }
        std::string plain(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
        SecureZeroMemory(outBlob.pbData, outBlob.cbData);
        LocalFree(outBlob.pbData);
        widePlain = utf8ToWide(plain);
        secureZeroString(plain);
    }

    JsonObject obj{nullptr};
    const bool parsed = JsonObject::TryParse(widePlain, obj) && obj;
    secureZeroWString(widePlain);
    if (!parsed) return std::nullopt;
    DecryptedCred c{jsonStr(obj, L"provider"), jsonStr(obj, L"site"), jsonStr(obj, L"token")};
    if (c.provider != expectedProvider || c.site != expectedSite || c.token.empty()) return std::nullopt;
    return c;
}

// ---------- 1. Codex 本机日志 + app-server 读取 ----------

struct LocalReading {
    std::wstring id, provider, name, status, plan;
    double fiveHour = -1.0, weekly = -1.0;
    int64_t sampledAt = 0;
    struct M {
        std::wstring label, value;
        int64_t resetAt = 0;
        uint64_t window = 0;
        double remaining = -1.0;
    };
    std::vector<M> metrics;
};

std::optional<LocalReading> parseCodexLimits(const JsonObject& limits, int64_t at, int64_t nowSec) {
    if (!limits) return std::nullopt;
    auto lid = jsonStr(limits, L"limit_id");
    if (!lid.empty() && lid != L"codex") return std::nullopt;
    LocalReading r;
    r.id = L"codex-local";
    r.provider = L"codex";
    r.name = L"Codex";
    r.sampledAt = at;
    r.status = L"暂无额度记录";

    for (auto key : {L"primary", L"secondary"}) {
        auto wVal = limits.TryLookup(key);
        if (!wVal || wVal.ValueType() != JsonValueType::Object) continue;
        auto w = wVal.GetObject();
        auto used = jsonNum(w, L"used_percent");
        if (!used) used = jsonNum(w, L"usedPercent");
        auto mins = jsonNum(w, L"window_minutes");
        if (!mins) mins = jsonNum(w, L"windowDurationMins");
        int64_t resetAt = 0;
        if (auto rv = w.TryLookup(L"resets_at"); rv) {
            if (auto ts = parseStampSec(rv)) resetAt = *ts;
        } else if (auto rv2 = w.TryLookup(L"resetsAt"); rv2) {
            if (auto ts = parseStampSec(rv2)) resetAt = *ts;
        } else if (auto ra = jsonNum(w, L"reset_after_seconds"); ra && *ra >= 0 && *ra < 31536000) {
            resetAt = at + static_cast<int64_t>(*ra);
        }
        if (resetAt > 0 && resetAt <= nowSec) continue;
        if (used && mins && *mins > 0) {
            double left = 100.0 - std::clamp(*used, 0.0, 100.0);
            uint64_t wm = static_cast<uint64_t>(*mins);
            std::wstring label = (wm == 300) ? L"5 小时" : (wm == 10080 ? L"每周" : (std::to_wstring(wm) + L" 分钟"));
            r.metrics.push_back({label, formatPercentLeft(left), resetAt, wm, left});
            if (wm == 300 && (r.fiveHour < 0.0 || left < r.fiveHour)) r.fiveHour = left;
            if (wm == 10080 && (r.weekly < 0.0 || left < r.weekly)) r.weekly = left;
        }
    }
    if (!r.metrics.empty()) r.status = L"本机记录";
    return r;
}

std::optional<LocalReading> readCodexAppServer(std::stop_token stop, int64_t nowSec) {
    std::filesystem::path exe;
    auto localApp = envVar(L"LOCALAPPDATA");
    if (!localApp.empty()) {
        std::error_code ec;
        auto root = std::filesystem::path(localApp) / L"OpenAI" / L"Codex" / L"bin";
        std::filesystem::file_time_type bestTime{};
        if (std::filesystem::is_directory(root, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
                auto p = entry.path() / L"codex.exe";
                if (std::filesystem::is_regular_file(p, ec)) {
                    auto wt = std::filesystem::last_write_time(p, ec);
                    if (!ec && (exe.empty() || wt > bestTime)) {
                        bestTime = wt;
                        exe = p;
                    }
                }
            }
        }
    }
    if (exe.empty()) {
        wchar_t found[MAX_PATH]{};
        if (SearchPathW(nullptr, L"codex.exe", nullptr, MAX_PATH, found, nullptr) > 0) exe = found;
    }
    if (exe.empty() || stop.stop_requested()) return std::nullopt;

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    UniqueHandle inR, inW, outR, outW;
    if (!CreatePipe(inR.put(), inW.put(), &sa, 0)) return std::nullopt;
    if (!CreatePipe(outR.put(), outW.put(), &sa, 0)) return std::nullopt;
    SetHandleInformation(inW.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(outR.get(), HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = inR.get();
    si.hStdOutput = outW.get();
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe.wstring() + L"\" app-server --listen stdio://";
    BOOL ok =
        CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    inR.reset();
    outW.reset();
    if (!ok) return std::nullopt;
    UniqueHandle proc(pi.hProcess);
    UniqueHandle thread(pi.hThread);
    thread.reset();

    auto writeLine = [&](std::string_view s) {
        std::string buf(s);
        buf.push_back('\n');
        DWORD w = 0;
        return WriteFile(inW.get(), buf.data(), static_cast<DWORD>(buf.size()), &w, nullptr) && w == buf.size();
    };

    std::optional<LocalReading> result;
    if (writeLine(R"({"id":1,"method":"initialize","params":{"clientInfo":{"name":"dotisle","version":"5.6.3"}}})")) {
        std::string buf;
        const ULONGLONG deadline = GetTickCount64() + 7000;
        while (!stop.stop_requested() && GetTickCount64() < deadline) {
            DWORD avail = 0;
            if (!PeekNamedPipe(outR.get(), nullptr, 0, nullptr, &avail, nullptr)) break;
            if (avail == 0) {
                Sleep(30);
                continue;
            }
            char chunk[4096];
            DWORD got = 0;
            if (!ReadFile(outR.get(), chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0) break;
            buf.append(chunk, got);
            size_t nl = 0;
            while ((nl = buf.find('\n')) != std::string::npos) {
                std::string line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                JsonObject reply{nullptr};
                if (!JsonObject::TryParse(utf8ToWide(line), reply) || !reply) continue;
                auto id = jsonNum(reply, L"id");
                if (id && static_cast<int>(*id) == 1) {
                    writeLine(R"({"method":"initialized"})");
                    writeLine(R"({"id":2,"method":"account/rateLimits/read"})");
                } else if (id && static_cast<int>(*id) == 2) {
                    auto resVal = reply.TryLookup(L"result");
                    if (resVal && resVal.ValueType() == JsonValueType::Object) {
                        auto rlVal = resVal.GetObject().TryLookup(L"rateLimits");
                        if (rlVal && rlVal.ValueType() == JsonValueType::Object) {
                            result = parseCodexLimits(rlVal.GetObject(), nowSec, nowSec);
                        }
                    }
                    goto done_codex;
                }
            }
        }
    }
done_codex:
    inW.reset();
    outR.reset();
    TerminateProcess(proc.get(), 0);
    WaitForSingleObject(proc.get(), 300);
    return result;
}

LocalReading sampleCodex(std::stop_token stop, int64_t nowSec) {
    std::filesystem::path home = envVar(L"CODEX_HOME");
    if (home.empty()) {
        auto up = envVar(L"USERPROFILE");
        if (!up.empty()) home = std::filesystem::path(up) / L".codex";
    }
    std::optional<LocalReading> best;
    if (!home.empty()) {
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        std::error_code ec;
        for (int dayOffset = -2; dayOffset <= 1; ++dayOffset) {
            time_t t = static_cast<time_t>(nowSec + dayOffset * 86400);
            std::tm lt{};
            localtime_s(&lt, &t);
            const auto sub = std::format(L"{:04}\\{:02}\\{:02}", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
            auto dir = home / L"sessions" / sub;
            if (!std::filesystem::is_directory(dir, ec)) continue;
            int cnt = 0;
            for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
                if (++cnt > 1024) break;
                auto fn = e.path().filename().wstring();
                if (fn.starts_with(L"rollout-") && fn.ends_with(L".jsonl") && e.is_regular_file(ec)) {
                    auto wt = e.last_write_time(ec);
                    if (!ec) files.emplace_back(wt, e.path());
                }
            }
        }
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < files.size() && i < 24 && !stop.stop_requested(); ++i) {
            std::ifstream f(files[i].second, std::ios::binary | std::ios::ate);
            if (!f) continue;
            auto sz = f.tellg();
            if (sz <= 0) continue;
            uint64_t start =
                (static_cast<uint64_t>(sz) > kMaxReadBytes) ? (static_cast<uint64_t>(sz) - kMaxReadBytes) : 0;
            size_t toRead = static_cast<size_t>(static_cast<uint64_t>(sz) - start);
            f.seekg(static_cast<std::streamoff>(start));
            std::string buf(toRead, '\0');
            if (!f.read(buf.data(), static_cast<std::streamsize>(toRead))) continue;
            size_t pos = (start != 0) ? (buf.find('\n') + 1) : 0;
            while (pos < buf.size() && pos != std::string::npos) {
                auto nl = buf.find('\n', pos);
                std::string_view line = (nl == std::string::npos) ? std::string_view(buf).substr(pos)
                                                                  : std::string_view(buf).substr(pos, nl - pos);
                pos = (nl == std::string::npos) ? buf.size() : nl + 1;
                if (!line.contains("rate_limits")) continue;
                JsonObject ev{nullptr};
                if (!JsonObject::TryParse(utf8ToWide(line), ev) || !ev) continue;
                if (jsonStr(ev, L"type") != L"event_msg") continue;
                auto pVal = ev.TryLookup(L"payload");
                if (!pVal || pVal.ValueType() != JsonValueType::Object) continue;
                auto p = pVal.GetObject();
                if (jsonStr(p, L"type") != L"token_count") continue;
                auto ts = parseStampSec(ev.TryLookup(L"timestamp"));
                if (!ts || *ts < nowSec - kFreshSeconds || *ts > nowSec + 300) continue;
                auto rlVal = p.TryLookup(L"rate_limits");
                if (!rlVal || rlVal.ValueType() != JsonValueType::Object) continue;
                if (auto rec = parseCodexLimits(rlVal.GetObject(), *ts, nowSec)) {
                    if (!best || rec->sampledAt > best->sampledAt) best = std::move(*rec);
                }
            }
        }
    }
    if (!best || best->metrics.empty()) {
        if (auto rpc = readCodexAppServer(stop, nowSec); rpc && !rpc->metrics.empty()) {
            best = std::move(*rpc);
        }
    }
    if (best) return *best;
    return LocalReading{L"codex-local", L"codex", L"Codex", L"暂无额度记录", L"", -1.0, -1.0, nowSec, {}};
}

// ---------- 2. Claude 本机历史读取 ----------

LocalReading sampleClaude(int64_t nowSec) {
    std::vector<std::filesystem::path> dirs;
    if (auto ap = envVar(L"APPDATA"); !ap.empty()) dirs.push_back(std::filesystem::path(ap) / L"Claude");
    if (auto lp = envVar(L"LOCALAPPDATA"); !lp.empty()) {
        std::error_code ec;
        auto cd = std::filesystem::path(lp) / L"Claude-Data";
        if (std::filesystem::is_directory(cd, ec)) {
            for (const auto& e : std::filesystem::directory_iterator(cd, ec)) {
                if (e.is_directory(ec) && std::filesystem::is_regular_file(e.path() / L"config.json", ec))
                    dirs.push_back(e.path());
            }
        }
        auto pkgs = std::filesystem::path(lp) / L"Packages";
        if (std::filesystem::is_directory(pkgs, ec)) {
            for (const auto& e : std::filesystem::directory_iterator(pkgs, ec)) {
                auto fn = e.path().filename().wstring();
                if (fn.starts_with(L"Claude_") || fn.starts_with(L"AnthropicPBC.Claude_")) {
                    dirs.push_back(e.path() / L"LocalCache" / L"Roaming" / L"Claude");
                }
            }
        }
    }
    std::optional<LocalReading> best;
    std::error_code ec;
    for (const auto& dir : dirs) {
        auto p = dir / L"plan-usage-history.json";
        if (!std::filesystem::is_regular_file(p, ec)) continue;
        auto sz = std::filesystem::file_size(p, ec);
        if (ec || sz == 0 || sz > kMaxReadBytes) continue;
        std::ifstream f(p, std::ios::binary);
        std::string raw(static_cast<size_t>(sz), '\0');
        if (!f.read(raw.data(), static_cast<std::streamsize>(sz))) continue;
        JsonObject doc{nullptr};
        if (!JsonObject::TryParse(utf8ToWide(raw), doc) || !doc) continue;
        auto arrVal = doc.TryLookup(L"samples");
        if (!arrVal || arrVal.ValueType() != JsonValueType::Array) continue;
        for (const auto& itemVal : arrVal.GetArray()) {
            if (itemVal.ValueType() != JsonValueType::Object) continue;
            auto item = itemVal.GetObject();
            auto at = parseStampSec(item.TryLookup(L"t"));
            if (!at || nowSec - *at > 1800 || *at > nowSec + 300) continue;
            auto uVal = item.TryLookup(L"u");
            if (!uVal || uVal.ValueType() != JsonValueType::Object) continue;
            auto u = uVal.GetObject();
            auto fh = jsonNum(u, L"fh");
            auto sd = jsonNum(u, L"sd");
            if (!fh && !sd) continue;
            LocalReading r{L"claude-local", L"claude", L"Claude", L"本机记录", L"", -1.0, -1.0, *at, {}};
            if (fh) {
                double left = 100.0 - std::clamp(*fh, 0.0, 100.0);
                r.fiveHour = left;
                r.metrics.push_back({L"5 小时", formatPercentLeft(left), 0, 300, left});
            }
            if (sd) {
                double left = 100.0 - std::clamp(*sd, 0.0, 100.0);
                r.weekly = left;
                r.metrics.push_back({L"每周", formatPercentLeft(left), 0, 10080, left});
            }
            if (!best || r.sampledAt > best->sampledAt) best = std::move(r);
        }
    }
    if (best) return *best;
    return LocalReading{L"claude-local", L"claude", L"Claude", L"暂无额度记录", L"", -1.0, -1.0, nowSec, {}};
}

// ---------- 3. Antigravity 本机守护进程 + agy CLI 额度读取 ----------

bool isProcessAlive(DWORD pid) {
    if (pid == 0) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD code = 0;
    bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

bool parseAntigravityJson(const JsonObject& root, LocalReading& r) {
    // 优先解析新版 groups / buckets 结构（对应 ai_quota_antigravity.rs）
    JsonArray groupsArr{nullptr};
    if (auto rv = root.TryLookup(L"response"); rv && rv.ValueType() == JsonValueType::Object) {
        if (auto gv = rv.GetObject().TryLookup(L"groups"); gv && gv.ValueType() == JsonValueType::Array)
            groupsArr = gv.GetArray();
    }
    if (!groupsArr) {
        if (auto gv = root.TryLookup(L"groups"); gv && gv.ValueType() == JsonValueType::Array)
            groupsArr = gv.GetArray();
    }
    if (!groupsArr) {
        if (auto cv = root.TryLookup(L"command"); cv && cv.ValueType() == JsonValueType::Object) {
            if (auto dv = cv.GetObject().TryLookup(L"data"); dv && dv.ValueType() == JsonValueType::Object) {
                if (auto gv = dv.GetObject().TryLookup(L"groups"); gv && gv.ValueType() == JsonValueType::Array)
                    groupsArr = gv.GetArray();
            }
        }
    }
    if (groupsArr) {
        for (const auto& gv : groupsArr) {
            if (gv.ValueType() != JsonValueType::Object) continue;
            auto grp = gv.GetObject();
            auto gName = jsonStr(grp, L"displayName");
            if (gName.empty()) gName = jsonStr(grp, L"name");
            auto bv = grp.TryLookup(L"buckets");
            if (!bv || bv.ValueType() != JsonValueType::Array) continue;
            for (const auto& itemV : bv.GetArray()) {
                if (itemV.ValueType() != JsonValueType::Object) continue;
                auto bk = itemV.GetObject();
                if (bk.GetNamedBoolean(L"disabled", false)) continue;
                auto frac = jsonNum(bk, L"remainingFraction");
                if (!frac) frac = jsonNum(bk, L"remaining_fraction");
                if (!frac || *frac < 0.0 || *frac > 1.0) continue;
                double left = (*frac) * 100.0;
                auto bid = jsonStr(bk, L"bucketId");
                if (bid.empty()) bid = jsonStr(bk, L"id");
                auto win = jsonStr(bk, L"window");
                uint64_t wm = 0;
                std::wstring period = jsonStr(bk, L"displayName");
                if (win == L"5h" || bid.ends_with(L"-5h")) {
                    period = L"5 小时";
                    wm = 300;
                } else if (win == L"weekly" || win == L"7d" || bid.ends_with(L"-weekly")) {
                    period = L"每周";
                    wm = 10080;
                } else if (win == L"daily" || win == L"1d" || bid.ends_with(L"-daily")) {
                    period = L"每日";
                    wm = 1440;
                }
                if (period.empty()) period = bid.empty() ? L"额度" : bid;
                std::wstring label = gName.empty() ? period : (gName + L" · " + period);
                int64_t reset = 0;
                if (auto ts = parseStampSec(bk.TryLookup(L"resetTime")))
                    reset = *ts;
                else if (auto ts2 = parseStampSec(bk.TryLookup(L"reset_time")))
                    reset = *ts2;
                r.metrics.push_back({label, formatPercentLeft(left), reset, wm, left});
                if (wm == 300 && (r.fiveHour < 0.0 || left < r.fiveHour)) r.fiveHour = left;
                if (wm == 10080 && (r.weekly < 0.0 || left < r.weekly)) r.weekly = left;
            }
        }
    }
    if (r.metrics.empty()) {
        auto usVal = root.TryLookup(L"userStatus");
        if (usVal && usVal.ValueType() == JsonValueType::Object) {
            auto cmVal = usVal.GetObject().TryLookup(L"cascadeModelConfigData");
            if (cmVal && cmVal.ValueType() == JsonValueType::Object) {
                auto arrVal = cmVal.GetObject().TryLookup(L"clientModelConfigs");
                if (arrVal && arrVal.ValueType() == JsonValueType::Array) {
                    for (const auto& mv : arrVal.GetArray()) {
                        if (mv.ValueType() != JsonValueType::Object) continue;
                        auto m = mv.GetObject();
                        auto label = jsonStr(m, L"label");
                        auto qiVal = m.TryLookup(L"quotaInfo");
                        if (label.empty() || !qiVal || qiVal.ValueType() != JsonValueType::Object) continue;
                        auto frac = jsonNum(qiVal.GetObject(), L"remainingFraction");
                        if (!frac || *frac < 0.0 || *frac > 1.0) continue;
                        double left = (*frac) * 100.0;
                        int64_t reset = 0;
                        if (auto ts = parseStampSec(qiVal.GetObject().TryLookup(L"resetTime"))) reset = *ts;
                        r.metrics.push_back({label, formatPercentLeft(left), reset, 0, left});
                        if (r.fiveHour < 0.0 || left < r.fiveHour) r.fiveHour = left;
                    }
                }
            }
        }
    }
    return !r.metrics.empty();
}

std::optional<LocalReading> readAntigravityCli(int64_t nowSec) {
    std::filesystem::path exe;
    if (auto lp = envVar(L"LOCALAPPDATA"); !lp.empty()) {
        auto cand = std::filesystem::path(lp) / L"agy" / L"bin" / L"agy.exe";
        std::error_code ec;
        if (std::filesystem::is_regular_file(cand, ec)) exe = cand;
    }
    if (exe.empty()) {
        wchar_t found[MAX_PATH]{};
        if (SearchPathW(nullptr, L"agy.exe", nullptr, MAX_PATH, found, nullptr) > 0) exe = found;
    }
    if (exe.empty()) return std::nullopt;

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    UniqueHandle outR, outW;
    if (!CreatePipe(outR.put(), outW.put(), &sa, 0)) return std::nullopt;
    SetHandleInformation(outR.get(), HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = outW.get();
    si.hStdError = outW.get();
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe.wstring() + L"\" usage --json";
    BOOL ok =
        CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    outW.reset();
    if (!ok) return std::nullopt;
    UniqueHandle proc(pi.hProcess);
    UniqueHandle thread(pi.hThread);
    thread.reset();

    std::string out;
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (GetTickCount64() < deadline) {
        DWORD avail = 0;
        if (!PeekNamedPipe(outR.get(), nullptr, 0, nullptr, &avail, nullptr)) break;
        if (avail == 0) {
            if (WaitForSingleObject(proc.get(), 40) == WAIT_OBJECT_0) {
                while (PeekNamedPipe(outR.get(), nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    char chunk[4096];
                    DWORD got = 0;
                    if (!ReadFile(outR.get(), chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0)
                        break;
                    out.append(chunk, got);
                }
                break;
            }
            continue;
        }
        char chunk[4096];
        DWORD got = 0;
        if (!ReadFile(outR.get(), chunk, std::min<DWORD>(avail, sizeof(chunk)), &got, nullptr) || got == 0) break;
        out.append(chunk, got);
        if (out.size() > 512 * 1024) break;
    }
    outR.reset();
    if (WaitForSingleObject(proc.get(), 100) != WAIT_OBJECT_0) TerminateProcess(proc.get(), 0);

    auto start = out.find('{');
    if (start == std::string::npos) return std::nullopt;
    JsonObject root{nullptr};
    if (!JsonObject::TryParse(utf8ToWide(out.substr(start)), root) || !root) return std::nullopt;
    LocalReading r{
        L"antigravity-local", L"antigravity", L"Antigravity", L"已连接", L"Antigravity CLI", -1.0, -1.0, nowSec, {}};
    if (parseAntigravityJson(root, r)) return r;
    return std::nullopt;
}

std::optional<std::string> invokeHttp(HINTERNET hSession, const AiQuotaMonitor::HttpHook& hook, const std::wstring& url,
                                      const std::wstring& method,
                                      const std::vector<std::pair<std::wstring, std::wstring>>& headers,
                                      const std::string& body, bool ignoreSelfSigned = false, int timeoutMs = 2500,
                                      bool allowLoopbackHttp = false) {
    if (!AiQuotaMonitor::isSafeRequestUrl(url, allowLoopbackHttp) || !isSafeHttpMethod(method) ||
        !validateHeaders(headers)) {
        return std::nullopt;
    }
    if (hook) {
        return hook(hSession, url, method, headers, body, ignoreSelfSigned && allowLoopbackHttp, timeoutMs);
    }
    return httpRequest(hSession, url, method, headers, body, ignoreSelfSigned, timeoutMs, allowLoopbackHttp);
}

LocalReading sampleAntigravity(HINTERNET hSession, const AiQuotaMonitor::HttpHook& hook, int64_t nowSec) {
    LocalReading blank{
        L"antigravity-local", L"antigravity", L"Antigravity", L"等待 Antigravity 启动", L"", -1.0, -1.0, nowSec, {}};
    auto up = envVar(L"USERPROFILE");
    if (!up.empty()) {
        std::error_code ec;
        auto daemonDir = std::filesystem::path(up) / L".gemini" / L"antigravity" / L"daemon";
        if (std::filesystem::is_directory(daemonDir, ec)) {
            // 按最后修改时间从新到旧排序，避免几十个历史残留 hub_*.json 拖慢连接
            std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
            for (const auto& entry : std::filesystem::directory_iterator(daemonDir, ec)) {
                if (!entry.is_regular_file(ec) || entry.path().extension() != L".json") continue;
                auto wt = entry.last_write_time(ec);
                if (!ec) files.emplace_back(wt, entry.path());
            }
            std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

            int probed = 0;
            for (const auto& [wt, path] : files) {
                if (probed >= 5) break;
                auto sz = std::filesystem::file_size(path, ec);
                if (ec || sz == 0 || sz > 64 * 1024) continue;
                std::ifstream f(path, std::ios::binary);
                std::string raw(static_cast<size_t>(sz), '\0');
                if (!f.read(raw.data(), static_cast<std::streamsize>(sz))) continue;
                JsonObject d{nullptr};
                if (!JsonObject::TryParse(utf8ToWide(raw), d) || !d) continue;
                // 若文件包含 pid 字段，直接跳过已退出的历史残留进程
                if (auto pid = jsonNum(d, L"pid"); pid && *pid > 0 && !isProcessAlive(static_cast<DWORD>(*pid))) {
                    continue;
                }
                auto token = jsonStr(d, L"csrfToken");
                auto httpPort = jsonNum(d, L"httpPort");
                auto httpsPort = jsonNum(d, L"httpsPort");
                if (token.empty() || !AiQuotaMonitor::isSafeHeaderValue(token) || (!httpPort && !httpsPort)) continue;
                ++probed;

                std::vector<std::wstring> urls;
                if (httpsPort && *httpsPort > 0 && *httpsPort <= 65535) {
                    urls.push_back(L"https://127.0.0.1:" + std::to_wstring(static_cast<int>(*httpsPort)) +
                                   L"/exa.language_server_pb.LanguageServerService/GetUserStatus");
                }
                if (httpPort && *httpPort > 0 && *httpPort <= 65535) {
                    urls.push_back(L"http://127.0.0.1:" + std::to_wstring(static_cast<int>(*httpPort)) +
                                   L"/exa.language_server_pb.LanguageServerService/GetUserStatus");
                }
                for (const auto& u : urls) {
                    auto resp = invokeHttp(hSession, hook, u, L"POST",
                                           {{L"Content-Type", L"application/json"},
                                            {L"Connect-Protocol-Version", L"1"},
                                            {L"X-Codeium-Csrf-Token", token}},
                                           "{}", true, 1200, true);
                    if (!resp) continue;
                    JsonObject root{nullptr};
                    if (!JsonObject::TryParse(utf8ToWide(*resp), root) || !root) continue;
                    LocalReading r{L"antigravity-local",
                                   L"antigravity",
                                   L"Antigravity",
                                   L"已连接",
                                   L"本机守护进程",
                                   -1.0,
                                   -1.0,
                                   nowSec,
                                   {}};
                    if (parseAntigravityJson(root, r)) return r;
                }
            }
        }
    }
    // 守护进程未返回时自动回退 agy.exe usage --json CLI
    if (auto cli = readAntigravityCli(nowSec)) return *cli;
    return blank;
}

LocalReading sampleCursor(int64_t nowSec) {
    LocalReading r{L"cursor-local", L"cursor", L"Cursor", L"未检测到 Cursor", L"", -1.0, -1.0, nowSec, {}};
    auto ap = envVar(L"APPDATA");
    if (ap.empty()) return r;
    std::error_code ec;
    auto db = std::filesystem::path(ap) / L"Cursor" / L"User" / L"globalStorage" / L"state.vscdb";
    if (std::filesystem::is_regular_file(db, ec)) {
        r.status = L"已检测到本机 Cursor";
        r.plan = L"需在来源中配置凭据";
    }
    return r;
}

// ---------- 4. 外部 API Key / 中转站采样 ----------

LocalReading sampleExternalProfile(HINTERNET hSession, const AiQuotaMonitor::HttpHook& hook, const std::wstring& id,
                                   const std::wstring& provider, const std::wstring& site, const std::wstring& name,
                                   const std::wstring& inlineToken, const std::filesystem::path& dataDir,
                                   int64_t nowSec) {
    auto* info = findProvider(provider);
    std::wstring displayName = !name.empty() ? name : (info ? std::wstring(info->name) : provider);
    LocalReading r{id, provider, displayName, L"等待检测", L"", -1.0, -1.0, nowSec, {}};

    std::wstring resolvedToken;
    if (auto cred = readDpapiCredential(dataDir, id, provider, site)) {
        resolvedToken = cred->token;
    } else if (!inlineToken.empty()) {
        if (auto dec = AiQuotaMonitor::unprotectSecret(inlineToken); dec && !dec->empty()) {
            resolvedToken = std::move(*dec);
        }
    }
    struct TokenGuard {
        std::wstring& t;
        ~TokenGuard() { secureZeroWString(t); }
    } tokenGuard{resolvedToken};

    if (resolvedToken.empty()) {
        r.status = L"未配置凭据或需重新登录";
        return r;
    }
    if (!AiQuotaMonitor::isSafeHeaderValue(resolvedToken)) {
        r.status = L"凭据格式无效";
        return r;
    }

    std::wstring bearer = L"Bearer " + resolvedToken;
    struct BearerGuard {
        std::wstring& b;
        ~BearerGuard() { secureZeroWString(b); }
    } bearerGuard{bearer};

    if (provider == L"deepseek") {
        auto resp = invokeHttp(hSession, hook, L"https://api.deepseek.com/user/balance", L"GET",
                               {{L"Authorization", bearer}}, "");
        if (!resp) {
            r.status = L"请求失败";
            return r;
        }
        JsonObject doc{nullptr};
        if (JsonObject::TryParse(utf8ToWide(*resp), doc) && doc) {
            auto arrVal = doc.TryLookup(L"balance_infos");
            if (arrVal && arrVal.ValueType() == JsonValueType::Array) {
                for (const auto& iv : arrVal.GetArray()) {
                    if (iv.ValueType() != JsonValueType::Object) continue;
                    auto obj = iv.GetObject();
                    auto cur = jsonStr(obj, L"currency");
                    if (auto v = jsonNum(obj, L"total_balance"))
                        r.metrics.push_back({L"账户余额", formatMoney(*v, cur), 0, 0, -1.0});
                    if (auto v = jsonNum(obj, L"granted_balance"))
                        r.metrics.push_back({L"赠送余额", formatMoney(*v, cur), 0, 0, -1.0});
                    if (auto v = jsonNum(obj, L"topped_up_balance"))
                        r.metrics.push_back({L"充值余额", formatMoney(*v, cur), 0, 0, -1.0});
                }
            }
        }
        r.status = r.metrics.empty() ? L"余额暂不可用" : L"已连接";
        return r;
    }

    if (provider == L"openrouter") {
        auto resp = invokeHttp(hSession, hook, L"https://openrouter.ai/api/v1/credits", L"GET",
                               {{L"Authorization", bearer}}, "");
        if (resp) {
            JsonObject doc{nullptr};
            if (JsonObject::TryParse(utf8ToWide(*resp), doc) && doc) {
                auto dv = doc.TryLookup(L"data");
                if (dv && dv.ValueType() == JsonValueType::Object) {
                    auto total = jsonNum(dv.GetObject(), L"total_credits");
                    auto usage = jsonNum(dv.GetObject(), L"total_usage");
                    if (total && usage) {
                        r.metrics.push_back(
                            {L"账户余额", formatMoney(std::max(0.0, *total - *usage), L"USD"), 0, 0, -1.0});
                    }
                }
            }
        }
        r.status = r.metrics.empty() ? L"请求失败" : L"已连接";
        return r;
    }

    if (provider == L"kimi-platform") {
        auto resp = invokeHttp(hSession, hook, L"https://api.moonshot.cn/v1/users/me/balance", L"GET",
                               {{L"Authorization", bearer}}, "");
        if (resp) {
            JsonObject doc{nullptr};
            if (JsonObject::TryParse(utf8ToWide(*resp), doc) && doc) {
                auto dv = doc.TryLookup(L"data");
                if (dv && dv.ValueType() == JsonValueType::Object) {
                    if (auto v = jsonNum(dv.GetObject(), L"available_balance"))
                        r.metrics.push_back({L"账户余额", formatMoney(*v, L"CNY"), 0, 0, -1.0});
                    if (auto v = jsonNum(dv.GetObject(), L"voucher_balance"))
                        r.metrics.push_back({L"赠送余额", formatMoney(*v, L"CNY"), 0, 0, -1.0});
                }
            }
        }
        r.status = r.metrics.empty() ? L"请求失败" : L"已连接";
        return r;
    }

    if (provider == L"newapi" || provider == L"sub2api") {
        if (!AiQuotaMonitor::validateRelayUrl(site)) {
            r.status = L"中转站地址不安全或无效";
            return r;
        }
        std::wstring base = site;
        while (!base.empty() && base.back() == L'/')
            base.pop_back();
        if (base.ends_with(L"/v1")) base.resize(base.size() - 3);
        const std::wstring subUrl = base + L"/v1/dashboard/billing/subscription";
        const std::wstring usgUrl = base + L"/v1/dashboard/billing/usage";
        std::optional<std::string> usg;
        std::jthread usageThread(
            [&]() { usg = invokeHttp(hSession, hook, usgUrl, L"GET", {{L"Authorization", bearer}}, ""); });
        auto sub = invokeHttp(hSession, hook, subUrl, L"GET", {{L"Authorization", bearer}}, "");
        usageThread.join();
        if (sub && usg) {
            JsonObject sd{nullptr}, ud{nullptr};
            if (JsonObject::TryParse(utf8ToWide(*sub), sd) && JsonObject::TryParse(utf8ToWide(*usg), ud)) {
                auto limit = jsonNum(sd, L"hard_limit_usd");
                auto usedCents = jsonNum(ud, L"total_usage");
                if (limit && usedCents) {
                    double left = std::max(0.0, *limit - (*usedCents / 100.0));
                    r.metrics.push_back({L"密钥余额", formatMoney(left, L"USD"), 0, 0, -1.0});
                }
            }
        }
        r.status = r.metrics.empty() ? L"余额暂不可用" : L"已连接";
        return r;
    }

    r.status = L"已配置";
    return r;
}

} // namespace

AiQuotaMonitor::~AiQuotaMonitor() {
    stop();
}

void AiQuotaMonitor::stop() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    cv.notify_all();
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
    {
        std::lock_guard sessionLock(sessionMutex);
        if (httpSession) {
            WinHttpCloseHandle(static_cast<HINTERNET>(httpSession));
            httpSession = nullptr;
        }
    }
}

void AiQuotaMonitor::setHttpHookForTest(HttpHook hook) {
    std::lock_guard lock(mutex);
    httpHook = std::move(hook);
}

void* AiQuotaMonitor::ensureHttpSession() {
    std::lock_guard sessionLock(sessionMutex);
    if (!httpSession) {
        httpSession = WinHttpOpen(L"DotIsle/5.6.3", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS, 0);
    }
    return httpSession;
}

AiQuotaMonitor::Array AiQuotaMonitor::catalog() {
    Array arr;
    for (const auto& item : kRegistry) {
        Object row;
        row.SetNamedValue(L"id", JsonValue::CreateStringValue(item.id));
        row.SetNamedValue(L"name", JsonValue::CreateStringValue(item.name));
        row.SetNamedValue(L"mode", JsonValue::CreateStringValue(item.mode));
        if (item.suggestedAgent)
            row.SetNamedValue(L"suggestedAgent", JsonValue::CreateStringValue(item.suggestedAgent));
        arr.Append(row);
    }
    return arr;
}

bool AiQuotaMonitor::isSensitiveFieldKey(std::wstring_view key) {
    const std::wstring lower = asciiLowerW(key);
    return lower == L"token" || lower == L"apikey" || lower == L"api_key" || lower == L"relaytoken" ||
           lower == L"relay_token" || lower == L"cookie" || lower == L"sessioncookie" || lower == L"session_cookie" ||
           lower == L"secret" || lower == L"secretkey" || lower == L"secret_key" || lower == L"accesskey" ||
           lower == L"access_key" || lower == L"password" || lower == L"authorization" || lower == L"auth" ||
           lower == L"credential" || lower == L"credentials" || lower == L"bearer" || lower == L"csrftoken" ||
           lower == L"csrf_token";
}

bool AiQuotaMonitor::isProtectedSecret(std::wstring_view value) {
    return value.starts_with(kDpapiPrefix);
}

std::optional<std::wstring> AiQuotaMonitor::protectSecret(std::wstring_view plaintext) {
    if (plaintext.empty()) return std::wstring{};
    if (isProtectedSecret(plaintext)) return std::wstring(plaintext);

    std::string utf8 = wideToUtf8(plaintext);
    if (utf8.size() > 32 * 1024) {
        secureZeroString(utf8);
        return std::nullopt;
    }

    DATA_BLOB inBlob{static_cast<DWORD>(utf8.size()), reinterpret_cast<BYTE*>(utf8.data())};
    DATA_BLOB outBlob{};
    BOOL ok = CryptProtectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob);
    secureZeroString(utf8);
    if (!ok || !outBlob.pbData || outBlob.cbData == 0) {
        if (outBlob.pbData) LocalFree(outBlob.pbData);
        return std::nullopt;
    }

    DWORD b64Chars = 0;
    const DWORD b64Flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    std::optional<std::wstring> result;
    if (CryptBinaryToStringW(outBlob.pbData, outBlob.cbData, b64Flags, nullptr, &b64Chars) && b64Chars > 1) {
        std::wstring b64(b64Chars, L'\0');
        if (CryptBinaryToStringW(outBlob.pbData, outBlob.cbData, b64Flags, b64.data(), &b64Chars)) {
            while (!b64.empty() && b64.back() == L'\0')
                b64.pop_back();
            result = std::wstring(kDpapiPrefix) + b64;
        }
    }
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return result;
}

std::optional<std::wstring> AiQuotaMonitor::unprotectSecret(std::wstring_view stored, bool* wasPlaintextOut) {
    if (wasPlaintextOut) *wasPlaintextOut = false;
    if (stored.empty()) return std::wstring{};

    if (!isProtectedSecret(stored)) {
        if (wasPlaintextOut) *wasPlaintextOut = true;
        return std::wstring(stored);
    }

    const std::wstring_view payload = stored.substr(kDpapiPrefix.size());
    if (payload.empty() || payload.size() > kMaxDpapiEncodedChars || hasControlCharsW(payload)) {
        return std::nullopt;
    }

    DWORD binLen = 0;
    if (!CryptStringToBinaryW(payload.data(), static_cast<DWORD>(payload.size()), CRYPT_STRING_BASE64, nullptr, &binLen,
                              nullptr, nullptr) ||
        binLen == 0 || binLen > 48 * 1024) {
        return std::nullopt;
    }
    std::vector<BYTE> enc(binLen);
    if (!CryptStringToBinaryW(payload.data(), static_cast<DWORD>(payload.size()), CRYPT_STRING_BASE64, enc.data(),
                              &binLen, nullptr, nullptr)) {
        return std::nullopt;
    }

    DATA_BLOB inBlob{binLen, enc.data()};
    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob) ||
        !outBlob.pbData) {
        return std::nullopt;
    }
    std::string plainUtf8(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
    SecureZeroMemory(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);

    std::wstring plainWide = utf8ToWide(plainUtf8);
    secureZeroString(plainUtf8);
    return plainWide;
}

AiQuotaMonitor::Object AiQuotaMonitor::protectConfigSecrets(const Object& settingsObj, bool* migratedOut) {
    if (migratedOut) *migratedOut = false;
    return protectJsonObjectSecrets(settingsObj, migratedOut);
}

AiQuotaMonitor::Array AiQuotaMonitor::protectProfilesSecrets(const Array& profilesArr, bool* migratedOut) {
    if (migratedOut) *migratedOut = false;
    return protectJsonArraySecrets(profilesArr, migratedOut);
}

AiQuotaMonitor::Array AiQuotaMonitor::sanitizeProfilesForSnapshot(const Array& profilesArr) {
    return sanitizeJsonArrayForSnapshot(profilesArr);
}

bool AiQuotaMonitor::isSafeHeaderName(std::wstring_view name) {
    if (name.empty() || name.size() > 128) return false;
    for (wchar_t c : name) {
        if (c > 0x7E || c <= 0x20) return false;
        const bool isAlphaNum = (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9');
        const bool isTokenSym = c == L'!' || c == L'#' || c == L'$' || c == L'%' || c == L'&' || c == L'\'' ||
                                c == L'*' || c == L'+' || c == L'-' || c == L'.' || c == L'^' || c == L'_' ||
                                c == L'`' || c == L'|' || c == L'~';
        if (!isAlphaNum && !isTokenSym) return false;
    }
    return true;
}

bool AiQuotaMonitor::isSafeHeaderValue(std::wstring_view value) {
    if (value.size() > 8192) return false;
    for (wchar_t c : value) {
        if (c == L'\r' || c == L'\n' || c == L'\0' || c == 0x7F) return false;
        if (c < 0x20 && c != L'\t') return false;
    }
    return true;
}

bool AiQuotaMonitor::validateRelayUrl(std::wstring_view url, std::wstring* errorOut) {
    return parseAndValidateUrlW(url, false, true, errorOut);
}

bool AiQuotaMonitor::isSafeRequestUrl(std::wstring_view url, bool allowLoopbackHttp) {
    return parseAndValidateUrlW(url, allowLoopbackHttp, false, nullptr);
}

bool AiQuotaMonitor::isValidProfileId(std::wstring_view id) {
    return id.size() == 32 &&
           std::ranges::all_of(id, [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'); });
}

bool AiQuotaMonitor::validateProfile(const Object& profile, std::wstring* errorOut) {
    if (!profile) {
        if (errorOut) *errorOut = L"参数为空";
        return false;
    }
    auto id = jsonStr(profile, L"id");
    auto prov = jsonStr(profile, L"provider");
    auto site = jsonStr(profile, L"site");
    auto name = jsonStr(profile, L"name");
    if (!isValidProfileId(id)) {
        if (errorOut) *errorOut = L"来源 ID 格式无效";
        return false;
    }
    auto* info = findProvider(prov);
    if (!info) {
        if (errorOut) *errorOut = L"不支持的来源类型";
        return false;
    }
    if (name.size() > 50 || hasControlCharsW(name)) {
        if (errorOut) *errorOut = L"来源名称过长或包含非法字符";
        return false;
    }
    if (std::wstring_view(info->mode) == L"relay") {
        if (!validateRelayUrl(site, errorOut)) {
            return false;
        }
    } else if (!site.empty()) {
        if (!validateRelayUrl(site, errorOut)) {
            return false;
        }
    }
    for (const auto& kv : profile) {
        if (!kv.Value() || kv.Value().ValueType() != JsonValueType::String) continue;
        const std::wstring key(kv.Key());
        if (isSensitiveFieldKey(key)) {
            const std::wstring val(kv.Value().GetString());
            if (!isSafeHeaderValue(val)) {
                if (errorOut) *errorOut = L"凭据包含非法换行或控制字符";
                return false;
            }
        }
    }
    return true;
}

AiQuotaMonitor::Object AiQuotaMonitor::readingToJson(const Reading& r) {
    Object obj;
    obj.SetNamedValue(L"id", JsonValue::CreateStringValue(r.id));
    obj.SetNamedValue(L"provider", JsonValue::CreateStringValue(r.provider));
    obj.SetNamedValue(L"name", JsonValue::CreateStringValue(r.name));
    obj.SetNamedValue(L"status", JsonValue::CreateStringValue(r.status));
    obj.SetNamedValue(L"plan", JsonValue::CreateStringValue(r.plan));
    if (r.fiveHour >= 0.0) obj.SetNamedValue(L"fiveHour", JsonValue::CreateNumberValue(r.fiveHour));
    if (r.weekly >= 0.0) obj.SetNamedValue(L"weekly", JsonValue::CreateNumberValue(r.weekly));
    obj.SetNamedValue(L"sampledAt", JsonValue::CreateNumberValue(static_cast<double>(r.sampledAt)));
    Array ms;
    for (const auto& m : r.metrics) {
        Object mo;
        mo.SetNamedValue(L"label", JsonValue::CreateStringValue(m.label));
        mo.SetNamedValue(L"value", JsonValue::CreateStringValue(m.value));
        if (m.resetAt > 0) mo.SetNamedValue(L"resetAt", JsonValue::CreateNumberValue(static_cast<double>(m.resetAt)));
        if (m.window > 0) mo.SetNamedValue(L"window", JsonValue::CreateNumberValue(static_cast<double>(m.window)));
        if (m.remaining >= 0.0) mo.SetNamedValue(L"remaining", JsonValue::CreateNumberValue(m.remaining));
        ms.Append(mo);
    }
    obj.SetNamedValue(L"metrics", ms);
    return obj;
}

void AiQuotaMonitor::removeSource(const std::wstring& id, const std::filesystem::path& dataDir) {
    if (!isValidProfileId(id)) return;
    {
        std::lock_guard lock(mutex);
        removedAtGen[id] = latestGen;
        std::erase_if(readings, [&](const Reading& r) { return r.id == id; });
    }
    if (dataDir.empty()) return;
    std::error_code ec;
    std::filesystem::remove(dataDir / L"ai-quota" / (id + L".dpapi"), ec);
}

void AiQuotaMonitor::triggerRefresh(const Object& settingsObj, const Array& profilesArr,
                                    const std::filesystem::path& dataDir, bool force) {
    bool enabled = settingsObj && settingsObj.GetNamedBoolean(L"enabled", false);
    if (!enabled) {
        std::lock_guard lock(mutex);
        readings.clear();
        nextJob.enabled = false;
        pending.store(false, std::memory_order_release);
        return;
    }
    int64_t nowSec = unixNowSec();
    if (!force && (pending.load(std::memory_order_acquire) || (nowSec - lastPollSec < 60))) return;

    Job job;
    job.enabled = true;
    job.codex = settingsObj.GetNamedBoolean(L"codex", false);
    job.claude = settingsObj.GetNamedBoolean(L"claude", false);
    job.antigravity = settingsObj.GetNamedBoolean(L"antigravity", false);
    job.cursor = settingsObj.GetNamedBoolean(L"cursor", false);
    job.dataDir = dataDir;
    if (profilesArr) {
        for (const auto& item : profilesArr) {
            if (item.ValueType() != JsonValueType::Object) continue;
            auto o = item.GetObject();
            std::wstring inlineTok = jsonStr(o, L"token");
            if (inlineTok.empty()) inlineTok = jsonStr(o, L"apiKey");
            if (inlineTok.empty()) inlineTok = jsonStr(o, L"relayToken");
            if (inlineTok.empty()) inlineTok = jsonStr(o, L"cookie");
            if (inlineTok.empty()) inlineTok = jsonStr(o, L"sessionCookie");
            job.profiles.push_back(
                {jsonStr(o, L"id"), jsonStr(o, L"provider"), jsonStr(o, L"site"), jsonStr(o, L"name"), inlineTok});
        }
    }

    // 绝不在 IPC 管道线程里 join() 后台线程，改用常驻线程 + 条件变量瞬时唤醒
    {
        std::lock_guard lock(mutex);
        lastPollSec = nowSec;
        job.gen = ++latestGen;
        latestGenAtomic.store(job.gen, std::memory_order_release);
        nextJob = std::move(job);
        pending.store(true, std::memory_order_release);
        if (!worker.joinable()) {
            stopping = false;
            worker = std::jthread([this](std::stop_token st) { workerLoop(st); });
        }
    }
    cv.notify_one();
}

AiQuotaMonitor::PrimarySummary AiQuotaMonitor::computePrimarySummary(const std::vector<Reading>& list, bool configured,
                                                                     int64_t nowSec) {
    PrimarySummary picked{};
    picked.configured = configured;
    for (const auto& r : list) {
        double pct = r.fiveHour >= 0.0 ? r.fiveHour : r.weekly;
        if (pct < 0.0) {
            for (const auto& m : r.metrics) {
                if (m.remaining >= 0.0) {
                    pct = m.remaining;
                    break;
                }
            }
        }
        if (pct >= 0.0) {
            picked.available = true;
            picked.provider = r.provider;
            picked.name = r.name.empty() ? r.provider : r.name;
            picked.remainingPct = static_cast<int>(std::clamp(std::lround(pct), 0l, 100l));
            for (const auto& m : r.metrics) {
                if (m.resetAt > nowSec) {
                    int64_t diff = m.resetAt - nowSec;
                    int64_t hours = diff / 3600;
                    int64_t mins = (diff % 3600) / 60;
                    picked.resetLabel = hours > 0
                                            ? (std::to_wstring(hours) + L"h " + std::to_wstring(mins) + L"m 后重置")
                                            : (std::to_wstring(std::max<int64_t>(1, mins)) + L"m 后重置");
                    break;
                }
            }
            break;
        }
    }
    return picked;
}

void AiQuotaMonitor::workerLoop(std::stop_token stop) {
    ApartmentGuard mainApt;
    uint64_t doneGen = 0;
    while (!stop.stop_requested()) {
        Job job;
        HttpHook activeHook;
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return stopping || stop.stop_requested() || nextJob.gen != doneGen; });
            if (stopping || stop.stop_requested()) break;
            job = nextJob;
            activeHook = httpHook;
            doneGen = job.gen;
        }

        const bool configured =
            job.enabled && (job.codex || job.claude || job.antigravity || job.cursor || !job.profiles.empty());

        struct ProbeTask {
            enum class Kind { Codex, Claude, Antigravity, Cursor, External };
            Kind kind = Kind::External;
            std::wstring id;
            std::wstring provider;
            std::wstring site;
            std::wstring name;
            std::wstring inlineToken;
        };

        std::vector<ProbeTask> tasks;
        if (job.enabled && !stop.stop_requested()) {
            if (job.codex) tasks.push_back({ProbeTask::Kind::Codex, L"codex-local", L"codex", L"", L"Codex", L""});
            if (job.claude) tasks.push_back({ProbeTask::Kind::Claude, L"claude-local", L"claude", L"", L"Claude", L""});
            if (job.antigravity)
                tasks.push_back(
                    {ProbeTask::Kind::Antigravity, L"antigravity-local", L"antigravity", L"", L"Antigravity", L""});
            if (job.cursor) tasks.push_back({ProbeTask::Kind::Cursor, L"cursor-local", L"cursor", L"", L"Cursor", L""});
            for (const auto& prof : job.profiles) {
                tasks.push_back(
                    {ProbeTask::Kind::External, prof.id, prof.provider, prof.site, prof.name, prof.inlineToken});
            }
        }

        const int64_t nowSec = unixNowSec();
        HINTERNET session = static_cast<HINTERNET>(ensureHttpSession());

        std::vector<std::optional<Reading>> slotReadings(tasks.size());
        {
            std::lock_guard lock(mutex);
            for (size_t i = 0; i < tasks.size(); ++i) {
                if (auto rit = removedAtGen.find(tasks[i].id); rit != removedAtGen.end() && rit->second >= job.gen) {
                    continue;
                }
                for (const auto& existing : readings) {
                    if (existing.id == tasks[i].id) {
                        slotReadings[i] = existing;
                        break;
                    }
                }
            }
        }

        auto convert = [](const LocalReading& lr) {
            Reading r{lr.id, lr.provider, lr.name, lr.status, lr.plan, lr.fiveHour, lr.weekly, lr.sampledAt, {}};
            for (const auto& m : lr.metrics)
                r.metrics.push_back({m.label, m.value, m.resetAt, m.window, m.remaining});
            return r;
        };

        auto rebuildReadingsLocked = [&]() {
            std::vector<Reading> ordered;
            ordered.reserve(slotReadings.size());
            for (const auto& slot : slotReadings) {
                if (!slot.has_value()) continue;
                if (auto rit = removedAtGen.find(slot->id); rit != removedAtGen.end() && rit->second >= job.gen) {
                    continue;
                }
                ordered.push_back(*slot);
            }
            return ordered;
        };

        auto executeTask = [&](size_t idx) {
            const auto& t = tasks[idx];
            LocalReading lr;
            switch (t.kind) {
            case ProbeTask::Kind::Codex:
                lr = sampleCodex(stop, nowSec);
                break;
            case ProbeTask::Kind::Claude:
                lr = sampleClaude(nowSec);
                break;
            case ProbeTask::Kind::Antigravity:
                lr = sampleAntigravity(session, activeHook, nowSec);
                break;
            case ProbeTask::Kind::Cursor:
                lr = sampleCursor(nowSec);
                break;
            case ProbeTask::Kind::External:
                lr = sampleExternalProfile(session, activeHook, t.id, t.provider, t.site, t.name, t.inlineToken,
                                           job.dataDir, nowSec);
                break;
            }
            Reading converted = convert(lr);
            std::lock_guard lock(mutex);
            if (stopping || job.gen != latestGen) return;
            if (auto rit = removedAtGen.find(converted.id); rit != removedAtGen.end() && rit->second >= job.gen) {
                return;
            }
            slotReadings[idx] = std::move(converted);
            readings = rebuildReadingsLocked();
            lastConfigured = configured;
            PrimarySummary picked = computePrimarySummary(readings, configured, unixNowSec());
            if (picked.available) {
                picked.consecutiveFailures = 0;
                lastValidSummary = picked;
            }
        };

        constexpr size_t kMaxConcurrentProbes = 6;
        const size_t poolSize = std::min(tasks.size(), kMaxConcurrentProbes);
        if (poolSize == 1) {
            if (!stop.stop_requested() && latestGenAtomic.load(std::memory_order_acquire) == job.gen) {
                executeTask(0);
            }
        } else if (poolSize > 1) {
            std::atomic<size_t> nextIdx{0};
            std::vector<std::jthread> pool;
            pool.reserve(poolSize);
            for (size_t w = 0; w < poolSize; ++w) {
                pool.emplace_back([&]() {
                    ApartmentGuard workerApt;
                    for (;;) {
                        if (stop.stop_requested() || latestGenAtomic.load(std::memory_order_acquire) != job.gen) {
                            break;
                        }
                        const size_t idx = nextIdx.fetch_add(1, std::memory_order_relaxed);
                        if (idx >= tasks.size()) break;
                        executeTask(idx);
                    }
                });
            }
            pool.clear(); // join all probe workers before finalizing this cycle
        }

        {
            std::lock_guard lock(mutex);
            if (!stopping && job.gen == latestGen) {
                readings = rebuildReadingsLocked();
                lastConfigured = configured;
                PrimarySummary picked = computePrimarySummary(readings, configured, unixNowSec());
                if (!configured) {
                    consecutiveFailures = 0;
                    lastValidSummary = {};
                } else if (picked.available) {
                    consecutiveFailures = 0;
                    picked.consecutiveFailures = 0;
                    lastValidSummary = picked;
                } else {
                    consecutiveFailures = std::min(consecutiveFailures + 1, 999);
                    lastValidSummary.consecutiveFailures = consecutiveFailures;
                }
                pending.store(false, std::memory_order_release);
            }
        }
    }
}

AiQuotaMonitor::Object AiQuotaMonitor::snapshot(const Object& settingsObj, const Array& profilesArr,
                                                const std::filesystem::path& dataDir) {
    // 归一化 settings 缺省字段
    Object s;
    s.SetNamedValue(L"enabled",
                    JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"enabled", false)));
    s.SetNamedValue(L"codex",
                    JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"codex", false)));
    s.SetNamedValue(L"claude",
                    JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"claude", false)));
    s.SetNamedValue(L"antigravity",
                    JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"antigravity", false)));
    s.SetNamedValue(L"cursor",
                    JsonValue::CreateBooleanValue(settingsObj && settingsObj.GetNamedBoolean(L"cursor", false)));
    s.SetNamedValue(L"codexQuestions", JsonValue::CreateBooleanValue(
                                           settingsObj && settingsObj.GetNamedBoolean(L"codexQuestions", false)));
    s.SetNamedValue(L"fiveHour",
                    JsonValue::CreateNumberValue(settingsObj ? settingsObj.GetNamedNumber(L"fiveHour", 20) : 20));
    s.SetNamedValue(L"weekly",
                    JsonValue::CreateNumberValue(settingsObj ? settingsObj.GetNamedNumber(L"weekly", 10) : 10));
    auto cur = settingsObj ? jsonStr(settingsObj, L"relayCurrency") : L"";
    if (cur != L"USD" && cur != L"CNY" && cur != L"POINTS") cur = L"USD";
    s.SetNamedValue(L"relayCurrency", JsonValue::CreateStringValue(cur));

    // 若已启用且距离上次刷新 >= 60s，后台静默触发周期刷新
    if (s.GetNamedBoolean(L"enabled", false)) {
        triggerRefresh(s, profilesArr, dataDir, false);
    }

    Object out;
    out.SetNamedValue(L"settings", s);
    Array rArr;
    {
        std::lock_guard lock(mutex);
        for (const auto& r : readings)
            rArr.Append(readingToJson(r));
    }
    const bool isPending = pending.load(std::memory_order_acquire);
    out.SetNamedValue(L"readings", rArr);
    out.SetNamedValue(L"pending", JsonValue::CreateBooleanValue(isPending));
    out.SetNamedValue(L"status", JsonValue::CreateStringValue(!s.GetNamedBoolean(L"enabled", false)
                                                                  ? L"未启用"
                                                                  : (isPending ? L"正在读取…" : L"就绪")));
    out.SetNamedValue(L"nativeSources", JsonValue::CreateBooleanValue(true));
    out.SetNamedValue(L"catalog", catalog());
    out.SetNamedValue(L"profiles", sanitizeProfilesForSnapshot(profilesArr));
    return out;
}

AiQuotaMonitor::PrimarySummary AiQuotaMonitor::primarySummary(int failureTolerance) const {
    std::lock_guard lock(mutex);
    PrimarySummary out = lastValidSummary;
    out.configured = lastConfigured;
    out.consecutiveFailures = consecutiveFailures;
    int tol = std::clamp(failureTolerance, 1, 10);
    // 连续失败未达容错上限时沿用最近一次有效快照；达到上限或未配置则判定不可用
    out.available = lastConfigured && lastValidSummary.available && (consecutiveFailures < tol);
    return out;
}

std::vector<ai_session::QuotaSummaryInput> AiQuotaMonitor::quotaInputs() const {
    std::lock_guard lock(mutex);
    std::vector<ai_session::QuotaSummaryInput> out;
    out.reserve(readings.size());
    for (const auto& r : readings) {
        ai_session::QuotaSummaryInput item;
        item.id = wideToUtf8(r.id);
        item.provider = wideToUtf8(r.provider);
        item.name = wideToUtf8(r.name);
        item.status = wideToUtf8(r.status);
        item.fiveHourPct = r.fiveHour;
        item.weeklyPct = r.weekly;
        double pct = r.fiveHour >= 0.0 ? r.fiveHour : r.weekly;
        if (pct < 0.0) {
            for (const auto& m : r.metrics) {
                if (m.remaining >= 0.0) {
                    pct = m.remaining;
                    break;
                }
            }
        }
        item.remainingPct = pct;
        if (!r.metrics.empty()) {
            item.detail = wideToUtf8(r.metrics.front().value);
        } else {
            item.detail = item.status;
        }
        out.push_back(std::move(item));
    }
    return out;
}

} // namespace island
