#pragma once

// DotIsle AI Relay URL SSRF 防护与明文凭证治理核心（纯 C++23，零 Win32/WinRT 依赖）。
// 职责：
// 1. 强制校验 AI Relay URL：仅允许 https://，拒绝 userinfo/query/fragment/路径穿越/控制字符；
// 2. 纯 C++23 IPv4/IPv6 解析与公网地址判定，彻底阻断 loopback、私有内网、链路本地、云元数据、
//    未指定地址、IPv4-mapped/IPv4-compatible/NAT64/6to4/Teredo IPv6，以及十进制/八进制/十六进制/缩写 IP 绕过；
// 3. 审计并拦截配置或 IPC 载荷中的明文 Token 字段，提供旧明文配置向 DPAPI 迁移或安全拒绝的确定性策略。

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::ai_quota {

inline constexpr size_t kMaxRelayUrlLength = 1024;
inline constexpr size_t kMaxRelayHostLength = 253;

struct ParsedRelayUrl {
    std::string host;           // 小写规范化主机名（IPv6 不含方括号）
    uint16_t port = 443;
    std::string basePath;       // 空或以 '/' 开头、无尾随 '/'、不含 /v1 尾缀的基础路径
    bool isIpv6Literal = false;
    bool isIpLiteral = false;
    std::string normalizedBase; // 规范化后的 https://host[:port][basePath]
};

struct RelayUrlValidationResult {
    bool ok = false;
    std::wstring error;
    ParsedRelayUrl parsed{};
};

namespace detail {

inline std::string asciiLower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

inline bool isAsciiDigit(char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

inline bool isAsciiHexDigit(char ch) noexcept {
    return (ch >= '0' && ch <= '9') ||
           (ch >= 'a' && ch <= 'f') ||
           (ch >= 'A' && ch <= 'F');
}

inline bool isAsciiAlphaNum(char ch) noexcept {
    return (ch >= '0' && ch <= '9') ||
           (ch >= 'a' && ch <= 'z') ||
           (ch >= 'A' && ch <= 'Z');
}

inline bool wideToAsciiStrict(std::wstring_view w, std::string& out) {
    out.clear();
    out.reserve(w.size());
    for (wchar_t ch : w) {
        const auto code = static_cast<uint32_t>(ch);
        if (code <= 0x20u || code >= 0x7fu) {
            return false;
        }
        out.push_back(static_cast<char>(code));
    }
    return true;
}

inline bool parseStrictPort(std::string_view text, uint16_t& outPort) noexcept {
    if (text.empty() || text.size() > 5) return false;
    if (text.size() > 1 && text.front() == '0') return false;
    uint32_t value = 0;
    for (char ch : text) {
        if (!isAsciiDigit(ch)) return false;
        value = value * 10u + static_cast<uint32_t>(ch - '0');
        if (value > 65535u) return false;
    }
    if (value == 0u) return false;
    outPort = static_cast<uint16_t>(value);
    return true;
}

/// 严格解析规范十进制点分四段 IPv4（禁止前导零，每段 0..255）。
inline bool parseCanonicalIpv4(std::string_view text, std::array<uint8_t, 4>& out) noexcept {
    size_t pos = 0;
    for (int part = 0; part < 4; ++part) {
        if (pos >= text.size()) return false;
        size_t dot = (part < 3) ? text.find('.', pos) : text.size();
        if (part < 3 && dot == std::string_view::npos) return false;
        std::string_view seg = text.substr(pos, dot - pos);
        if (seg.empty() || seg.size() > 3) return false;
        if (seg.size() > 1 && seg.front() == '0') return false; // 拒绝八进制/前导零
        uint32_t v = 0;
        for (char ch : seg) {
            if (!isAsciiDigit(ch)) return false;
            v = v * 10u + static_cast<uint32_t>(ch - '0');
        }
        if (v > 255u) return false;
        out[static_cast<size_t>(part)] = static_cast<uint8_t>(v);
        pos = (part < 3) ? (dot + 1) : text.size();
    }
    return pos == text.size();
}

/// 判断某段是否可能是十进制/八进制/十六进制数值 IP 片段（如 2130706433、0x7f、0177、0）。
inline bool isNumericIpv4Segment(std::string_view seg) noexcept {
    if (seg.empty()) return false;
    if (seg.size() >= 2 && seg[0] == '0' && (seg[1] == 'x' || seg[1] == 'X')) {
        if (seg.size() == 2) return false;
        for (size_t i = 2; i < seg.size(); ++i) {
            if (!isAsciiHexDigit(seg[i])) return false;
        }
        return true;
    }
    for (char ch : seg) {
        if (!isAsciiDigit(ch)) return false;
    }
    return true;
}

/// 检测所有非规范数值 IPv4 绕过形式：
/// - 单整数十进制/十六进制/八进制（如 2130706433、0x7f000001、017700000001、0）
/// - 2..4 段混合十进制/八进制/十六进制或带前导零（如 127.1、127.0.1、0177.0.0.1、0x7f.0.0.1）
/// - 任何全数值 TLD（RFC 1123 / ICANN 不允许纯数字顶级域，防止 127.1 / 0177.1 绕过）
inline bool isSuspiciousNumericIpv4Host(std::string_view host) noexcept {
    if (host.empty()) return false;
    std::vector<std::string_view> labels;
    size_t pos = 0;
    while (pos <= host.size()) {
        size_t dot = host.find('.', pos);
        if (dot == std::string_view::npos) {
            labels.push_back(host.substr(pos));
            break;
        }
        labels.push_back(host.substr(pos, dot - pos));
        pos = dot + 1;
    }
    if (labels.empty()) return false;

    // 全部段都是数值（1..4 段）：除规范点分四段外全部视为绕过
    bool allNumeric = true;
    for (auto seg : labels) {
        if (!isNumericIpv4Segment(seg)) {
            allNumeric = false;
            break;
        }
    }
    if (allNumeric) {
        return true;
    }
    // 末段（TLD）若是纯数字或 0x 十六进制，也拒绝（合法 DNS TLD 必含字母或 xn--）
    if (isNumericIpv4Segment(labels.back())) {
        return true;
    }
    return false;
}

/// 纯 C++23 严格 IPv6 字面量解析（支持 :: 压缩与末尾点分四段 IPv4，如 ::ffff:127.0.0.1）。
inline bool parseIpv6Bytes(std::string_view text, std::array<uint8_t, 16>& out) noexcept {
    out.fill(0);
    if (text.empty() || text.size() > 45) return false;
    if (text.find('%') != std::string_view::npos) return false; // 拒绝作用域 ID

    size_t doubleColon = text.find("::");
    if (doubleColon != std::string_view::npos) {
        if (text.find("::", doubleColon + 2) != std::string_view::npos) {
            return false; // 最多允许一个 "::"
        }
    }

    auto parseSide = [](std::string_view side, std::vector<uint16_t>& words, bool allowIpv4Tail) -> bool {
        if (side.empty()) return true;
        size_t pos = 0;
        while (pos < side.size()) {
            size_t colon = side.find(':', pos);
            std::string_view part = (colon == std::string_view::npos)
                                        ? side.substr(pos)
                                        : side.substr(pos, colon - pos);
            if (part.empty()) return false;
            if (part.find('.') != std::string_view::npos) {
                // 内嵌 IPv4 只能出现在最后一个部分
                if (!allowIpv4Tail || colon != std::string_view::npos) return false;
                std::array<uint8_t, 4> v4{};
                if (!parseCanonicalIpv4(part, v4)) return false;
                words.push_back(static_cast<uint16_t>((static_cast<uint16_t>(v4[0]) << 8) | v4[1]));
                words.push_back(static_cast<uint16_t>((static_cast<uint16_t>(v4[2]) << 8) | v4[3]));
                return true;
            }
            if (part.size() > 4) return false;
            uint16_t val = 0;
            for (char ch : part) {
                if (!isAsciiHexDigit(ch)) return false;
                uint16_t d = 0;
                if (ch >= '0' && ch <= '9') d = static_cast<uint16_t>(ch - '0');
                else if (ch >= 'a' && ch <= 'f') d = static_cast<uint16_t>(ch - 'a' + 10);
                else d = static_cast<uint16_t>(ch - 'A' + 10);
                val = static_cast<uint16_t>((val << 4) | d);
            }
            words.push_back(val);
            if (colon == std::string_view::npos) break;
            pos = colon + 1;
            if (pos == side.size()) return false; // 尾部多余 ':'
        }
        return true;
    };

    std::vector<uint16_t> head;
    std::vector<uint16_t> tail;
    if (doubleColon == std::string_view::npos) {
        if (!parseSide(text, head, true)) return false;
        if (head.size() != 8) return false;
        for (size_t i = 0; i < 8; ++i) {
            out[i * 2] = static_cast<uint8_t>(head[i] >> 8);
            out[i * 2 + 1] = static_cast<uint8_t>(head[i] & 0xffu);
        }
        return true;
    }

    std::string_view left = text.substr(0, doubleColon);
    std::string_view right = text.substr(doubleColon + 2);
    if (!parseSide(left, head, false)) return false;
    if (!parseSide(right, tail, true)) return false;
    if (head.size() + tail.size() >= 8) return false; // "::" 至少压缩 1 个 16-bit 组

    const size_t zeroCount = 8 - head.size() - tail.size();
    size_t idx = 0;
    for (uint16_t w : head) {
        out[idx * 2] = static_cast<uint8_t>(w >> 8);
        out[idx * 2 + 1] = static_cast<uint8_t>(w & 0xffu);
        ++idx;
    }
    idx += zeroCount;
    for (uint16_t w : tail) {
        out[idx * 2] = static_cast<uint8_t>(w >> 8);
        out[idx * 2 + 1] = static_cast<uint8_t>(w & 0xffu);
        ++idx;
    }
    return true;
}

} // namespace detail

/// 判断 4 字节 IPv4 地址是否为可路由公网地址（拒绝未指定/回环/私网/CGNAT/链路本地/元数据/组播/保留/文档段）。
inline bool isPublicIpv4Bytes(const uint8_t b[4]) noexcept {
    if (b[0] == 0) return false;                                     // 0.0.0.0/8 (unspecified / this-network)
    if (b[0] == 10) return false;                                    // 10.0.0.0/8 (RFC1918)
    if (b[0] == 100 && (b[1] & 0xc0u) == 64u) return false;          // 100.64.0.0/10 (CGNAT)
    if (b[0] == 127) return false;                                   // 127.0.0.0/8 (loopback)
    if (b[0] == 169 && b[1] == 254) return false;                    // 169.254.0.0/16 (link-local & cloud metadata)
    if (b[0] == 172 && b[1] >= 16 && b[1] <= 31) return false;       // 172.16.0.0/12 (RFC1918)
    if (b[0] == 192 && b[1] == 0 && b[2] == 0) return false;         // 192.0.0.0/24 (IETF protocol assignments)
    if (b[0] == 192 && b[1] == 0 && b[2] == 2) return false;         // 192.0.2.0/24 (TEST-NET-1)
    if (b[0] == 192 && b[1] == 168) return false;                    // 192.168.0.0/16 (RFC1918)
    if (b[0] == 198 && (b[1] == 18 || b[1] == 19)) return false;     // 198.18.0.0/15 (benchmarking)
    if (b[0] == 198 && b[1] == 51 && b[2] == 100) return false;      // 198.51.100.0/24 (TEST-NET-2)
    if (b[0] == 203 && b[1] == 0 && b[2] == 113) return false;       // 203.0.113.0/24 (TEST-NET-3)
    if (b[0] >= 224) return false;                                   // 224.0.0.0/4 multicast + 240.0.0.0/4 reserved/broadcast
    return true;
}

/// 判断 16 字节 IPv6 地址是否为可路由公网地址（含 IPv4-mapped / IPv4-compatible / NAT64 / 6to4 / Teredo 解包校验）。
inline bool isPublicIpv6Bytes(const uint8_t b[16]) noexcept {
    bool allZero = true;
    for (int i = 0; i < 16; ++i) {
        if (b[i] != 0) {
            allZero = false;
            break;
        }
    }
    if (allZero) return false; // :: (unspecified)

    // ::1 (loopback)
    bool loopback = true;
    for (int i = 0; i < 15; ++i) {
        if (b[i] != 0) {
            loopback = false;
            break;
        }
    }
    if (loopback && b[15] == 1) return false;

    // IPv4-mapped IPv6 ::ffff:a.b.c.d/96
    bool zeroPrefix10 = true;
    for (int i = 0; i < 10; ++i) {
        if (b[i] != 0) {
            zeroPrefix10 = false;
            break;
        }
    }
    if (zeroPrefix10 && b[10] == 0xff && b[11] == 0xff) {
        return isPublicIpv4Bytes(b + 12);
    }

    // IPv4-compatible IPv6 ::a.b.c.d/96
    if (zeroPrefix10 && b[10] == 0 && b[11] == 0) {
        return isPublicIpv4Bytes(b + 12);
    }

    // IPv4-translated IPv6 ::ffff:0:a.b.c.d/96 (RFC 2765)
    bool zeroPrefix8 = true;
    for (int i = 0; i < 8; ++i) {
        if (b[i] != 0) {
            zeroPrefix8 = false;
            break;
        }
    }
    if (zeroPrefix8 && b[8] == 0xff && b[9] == 0xff && b[10] == 0 && b[11] == 0) {
        return isPublicIpv4Bytes(b + 12);
    }

    // NAT64 well-known prefix 64:ff9b::/96 & local-use 64:ff9b:1::/48 (RFC 8215)
    if (b[0] == 0x00 && b[1] == 0x64 && b[2] == 0xff && b[3] == 0x9b) {
        if (b[4] == 0x00 && b[5] == 0x01) return false;
        bool zeroMid = true;
        for (int i = 4; i < 12; ++i) {
            if (b[i] != 0) {
                zeroMid = false;
                break;
            }
        }
        if (zeroMid) return isPublicIpv4Bytes(b + 12);
    }

    // 6to4 2002::/16 (embedded IPv4 at bytes 2..5)
    if (b[0] == 0x20 && b[1] == 0x02) {
        return isPublicIpv4Bytes(b + 2);
    }

    // Teredo 2001:0000::/32 (隧道穿透绕过风险，直接阻断)
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x00 && b[3] == 0x00) {
        return false;
    }

    if ((b[0] & 0xfeu) == 0xfcu) return false;                       // fc00::/7 (ULA)
    if (b[0] == 0xfe && (b[1] & 0xc0u) == 0x80u) return false;       // fe80::/10 (link-local)
    if (b[0] == 0xfe && (b[1] & 0xc0u) == 0xc0u) return false;       // fec0::/10 (site-local)
    if (b[0] == 0xff) return false;                                  // ff00::/8 (multicast)
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0x0d && b[3] == 0xb8) return false; // 2001:db8::/32 (docs)
    return true;
}

/// 纯 C++23 判断 IP 文本（IPv4 或 IPv6，可带方括号或 %zone）是否为合法公网 IP。
inline bool isPublicIpAddress(std::string_view ipText) noexcept {
    std::string_view cleaned = ipText;
    if (cleaned.size() >= 2 && cleaned.front() == '[' && cleaned.back() == ']') {
        cleaned = cleaned.substr(1, cleaned.size() - 2);
    }
    // 带作用域 ID 的地址（如 fe80::1%eth0）一律为非公网
    if (cleaned.find('%') != std::string_view::npos) {
        return false;
    }
    std::array<uint8_t, 4> v4{};
    if (detail::parseCanonicalIpv4(cleaned, v4)) {
        return isPublicIpv4Bytes(v4.data());
    }
    std::array<uint8_t, 16> v6{};
    if (detail::parseIpv6Bytes(cleaned, v6)) {
        return isPublicIpv6Bytes(v6.data());
    }
    return false;
}

/// 检查域名是否为本机/内网/云元数据保留主机名。
inline bool isBlockedRelayHostname(std::string_view host) {
    std::string lower = detail::asciiLower(host);
    while (!lower.empty() && lower.back() == '.') lower.pop_back();
    if (lower.empty()) return true;
    if (lower == "localhost" || lower == "ip6-localhost" || lower == "ip6-loopback" ||
        lower == "broadcasthost" || lower == "metadata.google.internal" || lower == "metadata.goog" ||
        lower == "metadata" || lower == "instance-data") {
        return true;
    }
    if (lower.ends_with(".localhost") || lower.ends_with(".local") || lower.ends_with(".internal") ||
        lower.ends_with(".home.arpa") || lower.ends_with(".localdomain") || lower.ends_with(".lan") ||
        lower.ends_with(".corp") || lower.ends_with(".intranet")) {
        return true;
    }
    return false;
}

/// 严格校验 AI Relay 基础 URL（UTF-8 版本）：
/// - 仅允许 https://（拒绝 http:// 明文传输 Bearer Token 及其他协议）
/// - 拒绝 userinfo (@)、query (?)、fragment (#)、反斜杠 (\)、百分号编码 (%)、路径穿越 (.. / .) 与双斜杠 (//)
/// - 拒绝所有回环、私网、链路本地、云元数据、未指定、IPv4-mapped IPv6 及十进制/八进制/十六进制/缩写 IP 绕过
/// - 规范化输出 normalizedBase（去除尾随 '/' 与末尾 '/v1'，便于统一拼接 API 路径）
inline RelayUrlValidationResult validateRelayUrlUtf8(std::string_view url) {
    RelayUrlValidationResult res{};
    if (url.empty() || url.size() > kMaxRelayUrlLength) {
        res.error = L"中转站地址为空或超过安全长度上限";
        return res;
    }
    for (unsigned char ch : url) {
        if (ch <= 0x20u || ch >= 0x7fu) {
            res.error = L"中转站地址包含非法空白、控制字符或非 ASCII 字符";
            return res;
        }
    }

    const size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos) {
        res.error = L"中转站地址必须以 https:// 开头";
        return res;
    }
    const std::string scheme = detail::asciiLower(url.substr(0, schemeEnd));
    if (scheme != "https") {
        res.error = L"仅允许使用 https:// 安全协议，禁止明文 http:// 传输密钥";
        return res;
    }

    const std::string_view rest = url.substr(schemeEnd + 3);
    if (rest.empty()) {
        res.error = L"中转站地址缺少服务器主机名";
        return res;
    }

    // 显式拒绝 query、fragment、反斜杠与百分号编码绕过
    if (rest.find('?') != std::string_view::npos || rest.find('#') != std::string_view::npos) {
        res.error = L"中转站地址不允许包含查询参数 (?) 或片段 (#)";
        return res;
    }
    if (rest.find('\\') != std::string_view::npos) {
        res.error = L"中转站地址不允许包含反斜杠";
        return res;
    }
    if (rest.find('%') != std::string_view::npos) {
        res.error = L"中转站地址不允许包含百分号转义字符";
        return res;
    }

    const size_t slashPos = rest.find('/');
    const std::string_view authority = (slashPos == std::string_view::npos) ? rest : rest.substr(0, slashPos);
    const std::string_view rawPath = (slashPos == std::string_view::npos) ? std::string_view{} : rest.substr(slashPos);

    if (authority.empty()) {
        res.error = L"中转站地址缺少服务器主机名";
        return res;
    }
    if (authority.find('@') != std::string_view::npos) {
        res.error = L"中转站地址禁止包含用户信息 (user:pass@host)";
        return res;
    }

    std::string host;
    uint16_t port = 443;
    bool isIpv6 = false;
    bool isIpLiteral = false;

    if (authority.front() == '[') {
        const size_t closeBracket = authority.find(']');
        if (closeBracket == std::string_view::npos) {
            res.error = L"中转站 IPv6 主机格式无效";
            return res;
        }
        host = detail::asciiLower(authority.substr(1, closeBracket - 1));
        isIpv6 = true;
        isIpLiteral = true;
        const std::string_view after = authority.substr(closeBracket + 1);
        if (!after.empty()) {
            if (after.front() != ':' || !detail::parseStrictPort(after.substr(1), port)) {
                res.error = L"中转站端口号格式无效";
                return res;
            }
        }
        std::array<uint8_t, 16> v6{};
        if (!detail::parseIpv6Bytes(host, v6)) {
            res.error = L"中转站 IPv6 地址格式无效";
            return res;
        }
        if (!isPublicIpv6Bytes(v6.data())) {
            res.error = L"禁止访问回环、内网、链路本地或保留 IPv6 地址";
            return res;
        }
    } else {
        // 检查是否存在多个 ':'（未加括号的 IPv6 或畸形端口）
        const size_t firstColon = authority.find(':');
        const size_t lastColon = authority.rfind(':');
        if (firstColon != lastColon) {
            res.error = L"中转站主机与端口格式无效";
            return res;
        }
        if (firstColon != std::string_view::npos) {
            host = detail::asciiLower(authority.substr(0, firstColon));
            if (!detail::parseStrictPort(authority.substr(firstColon + 1), port)) {
                res.error = L"中转站端口号格式无效";
                return res;
            }
        } else {
            host = detail::asciiLower(authority);
        }

        if (host.empty() || host.size() > kMaxRelayHostLength) {
            res.error = L"中转站主机名无效或过长";
            return res;
        }
        // 拒绝首尾点号、连续点号（如 example..com 或 localhost.）
        if (host.front() == '.' || host.back() == '.' || host.find("..") != std::string::npos) {
            res.error = L"中转站主机名格式无效";
            return res;
        }
        if (isBlockedRelayHostname(host)) {
            res.error = L"禁止访问本机、内网或云元数据保留域名";
            return res;
        }

        std::array<uint8_t, 4> v4{};
        if (detail::parseCanonicalIpv4(host, v4)) {
            isIpLiteral = true;
            if (!isPublicIpv4Bytes(v4.data())) {
                res.error = L"禁止访问回环、私有内网、链路本地或保留 IPv4 地址";
                return res;
            }
        } else if (detail::isSuspiciousNumericIpv4Host(host)) {
            res.error = L"禁止使用十进制、八进制、十六进制或缩写数值 IP 地址";
            return res;
        } else {
            // 必须是包含至少一个点号的合法公网 DNS 域名
            if (host.find('.') == std::string::npos) {
                res.error = L"禁止访问无后缀单标签内网主机名";
                return res;
            }
            const std::string_view hostView(host);
            size_t lpos = 0;
            while (lpos < hostView.size()) {
                size_t dot = hostView.find('.', lpos);
                std::string_view label = (dot == std::string_view::npos)
                                             ? hostView.substr(lpos)
                                             : hostView.substr(lpos, dot - lpos);
                if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') {
                    res.error = L"中转站域名标签格式无效";
                    return res;
                }
                for (char ch : label) {
                    if (!detail::isAsciiAlphaNum(ch) && ch != '-') {
                        res.error = L"中转站域名包含非法字符";
                        return res;
                    }
                }
                if (dot == std::string_view::npos) break;
                lpos = dot + 1;
            }
        }
    }

    // 校验基础路径：拒绝双斜杠、"." / ".." 路径穿越段与非安全字符
    std::string cleanPath;
    if (!rawPath.empty()) {
        if (rawPath.find("//") != std::string_view::npos) {
            res.error = L"中转站路径不允许包含连续斜杠";
            return res;
        }
        size_t pos = 1; // 跳过首 '/'
        while (pos < rawPath.size()) {
            size_t next = rawPath.find('/', pos);
            std::string_view seg = (next == std::string_view::npos)
                                       ? rawPath.substr(pos)
                                       : rawPath.substr(pos, next - pos);
            if (seg.empty()) {
                // 仅允许末尾单个尾随 '/'
                if (next == std::string_view::npos) break;
                res.error = L"中转站路径包含非法空段";
                return res;
            }
            if (seg == "." || seg == ".." || seg.find("..") != std::string_view::npos) {
                res.error = L"中转站路径禁止包含路径穿越片段";
                return res;
            }
            for (char ch : seg) {
                const bool allowed = detail::isAsciiAlphaNum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~';
                if (!allowed) {
                    res.error = L"中转站路径包含非法字符";
                    return res;
                }
            }
            cleanPath.push_back('/');
            cleanPath.append(seg);
            if (next == std::string_view::npos) break;
            pos = next + 1;
        }
    }

    // 去掉末尾 /v1（保持与 New API / Sub2API 拼接 /v1/dashboard/billing/* 一致）
    if (cleanPath == "/v1") {
        cleanPath.clear();
    } else if (cleanPath.ends_with("/v1")) {
        cleanPath.resize(cleanPath.size() - 3);
    }

    std::string normalized = "https://";
    if (isIpv6) {
        normalized.push_back('[');
        normalized.append(host);
        normalized.push_back(']');
    } else {
        normalized.append(host);
    }
    if (port != 443) {
        normalized.push_back(':');
        normalized.append(std::to_string(port));
    }
    normalized.append(cleanPath);

    res.ok = true;
    res.parsed.host = std::move(host);
    res.parsed.port = port;
    res.parsed.basePath = std::move(cleanPath);
    res.parsed.isIpv6Literal = isIpv6;
    res.parsed.isIpLiteral = isIpLiteral;
    res.parsed.normalizedBase = std::move(normalized);
    return res;
}

/// 严格校验 AI Relay 基础 URL（宽字符串版本，供 ai_quota_catalog.h / ai_quota.cpp 直接调用）。
inline RelayUrlValidationResult validateRelayUrl(std::wstring_view url) {
    std::string ascii;
    if (!detail::wideToAsciiStrict(url, ascii)) {
        RelayUrlValidationResult res{};
        res.error = url.empty()
                        ? L"中转站地址为空"
                        : L"中转站地址包含非法空白、控制字符或非 ASCII 字符";
        return res;
    }
    return validateRelayUrlUtf8(ascii);
}

/// 校验 DNS 解析返回的全部 IP 列表：必须非空且每一项都是公网 IP。
inline bool areAllResolvedIpsPublic(const std::vector<std::string>& resolvedIps) noexcept {
    if (resolvedIps.empty()) return false;
    for (const auto& ip : resolvedIps) {
        if (!isPublicIpAddress(ip)) {
            return false;
        }
    }
    return true;
}

/// 判断 JSON 字段名是否属于禁止明文持久化/IPC 传递的凭据键名（忽略大小写）。
inline bool isForbiddenPlaintextCredentialKey(std::wstring_view key) {
    std::string lower;
    lower.reserve(key.size());
    for (wchar_t ch : key) {
        if (ch >= L'A' && ch <= L'Z') lower.push_back(static_cast<char>(ch - L'A' + L'a'));
        else if (static_cast<uint32_t>(ch) < 128u) lower.push_back(static_cast<char>(ch));
        else return false;
    }
    return lower == "token" || lower == "apikey" || lower == "api_key" ||
           lower == "secret" || lower == "bearer" || lower == "authorization" ||
           lower == "password" || lower == "accesskey" || lower == "access_key" ||
           lower == "cookie" || lower == "credentials" || lower == "key";
}

/// 旧版明文凭据处理决策（绝不允许静默回退明文保存或直接明文使用）。
enum class LegacyCredentialAction {
    UseDpapiOnly,           // 正常路径：已有有效 DPAPI 凭据
    MigrateToDpapi,         // 检测到旧明文凭据且配置合法：先 DPAPI 加密落盘，成功后仅用 DPAPI
    RejectUnsafePlaintext,  // 检测到旧明文凭据但配置非法或不允许明文回退：安全拒绝
    MissingCredential,      // 无 DPAPI 且无旧明文：提示未配置凭据
};

struct LegacyCredentialDecision {
    LegacyCredentialAction action = LegacyCredentialAction::MissingCredential;
    const wchar_t* status = L"未配置凭据或需重新登录";
};

inline LegacyCredentialDecision decideLegacyPlaintextCredentialAction(bool hasDpapiCredential,
                                                                      bool hasLegacyPlaintextToken,
                                                                      bool profileAndUrlValid,
                                                                      bool canPersistDpapi) noexcept {
    if (hasDpapiCredential) {
        return {LegacyCredentialAction::UseDpapiOnly, L"等待检测"};
    }
    if (!hasLegacyPlaintextToken) {
        return {LegacyCredentialAction::MissingCredential, L"未配置凭据或需重新登录"};
    }
    if (profileAndUrlValid && canPersistDpapi) {
        return {LegacyCredentialAction::MigrateToDpapi, L"正在迁移凭据至 DPAPI 安全存储"};
    }
    return {LegacyCredentialAction::RejectUnsafePlaintext, L"检测到不安全的明文凭据，已拒绝使用，请重新配置"};
}

} // namespace island::ai_quota
