#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace island::module_mgmt {

inline constexpr std::uintmax_t kMaxModuleDllBytes = 64u * 1024u * 1024u;
inline constexpr std::string_view kBuiltinModuleVersion = "6.0.0";

struct ModuleDescriptor {
    std::string_view id;
    std::string_view fileName;
    bool standaloneDll = false;
};

inline constexpr std::array<ModuleDescriptor, 15> kModuleCatalog = {{
    {"core", "dotisle_core.dll", true},
    {"desktop", "dotisle_desktop.dll", true},
    {"focus", "dotisle_focus.dll", false},
    {"todos", "dotisle_todos.dll", false},
    {"music", "dotisle_music.dll", false},
    {"lyrics", "dotisle_lyrics.dll", false},
    {"notifications", "dotisle_notifications.dll", false},
    {"history", "dotisle_history.dll", false},
    {"automation", "dotisle_automation.dll", false},
    {"devices", "dotisle_devices.dll", false},
    {"osd", "dotisle_osd.dll", false},
    {"sound", "dotisle_sound.dll", false},
    {"widgets", "dotisle_widgets.dll", false},
    {"themes", "dotisle_themes.dll", false},
    {"glow", "dotisle_glow.dll", false},
}};

inline const ModuleDescriptor* findModule(std::string_view id) noexcept {
    for (const auto& entry : kModuleCatalog) {
        if (entry.id == id) return &entry;
    }
    return nullptr;
}

inline bool isKnownModuleId(std::string_view id) noexcept {
    return findModule(id) != nullptr;
}

namespace detail {

inline bool isAsciiAlphaChar(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

inline bool isPathSepChar(char ch) noexcept {
    return ch == '\\' || ch == '/';
}

inline std::string asciiLowerStr(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

inline bool hasPathControlChar(std::string_view sv) noexcept {
    for (unsigned char ch : sv) {
        if (ch < 0x20u || ch == 0x7Fu) return true;
    }
    return false;
}

inline bool isUncOrDevicePrefix(std::string_view sv) noexcept {
    if (sv.size() >= 2 && isPathSepChar(sv[0]) && isPathSepChar(sv[1])) {
        return true; // \\server\share, //server/share, \/..., /\..., \\?\..., \\.\...
    }
    if (sv.size() >= 4 && isPathSepChar(sv[0]) && sv[1] == '?' && sv[2] == '?' && isPathSepChar(sv[3])) {
        return true; // \??\...
    }
    return false;
}

inline bool isWindowsDrivePrefix(std::string_view sv) noexcept {
    return sv.size() >= 3 &&
           isAsciiAlphaChar(static_cast<unsigned char>(sv[0])) &&
           sv[1] == ':' &&
           isPathSepChar(sv[2]);
}

/// 纯 C++23 安全路径词法校验（先于任何文件系统调用，阻断 UNC/NTLM 外泄、设备路径与 NTFS ADS）。
inline bool isSafeLocalFilePathString(std::string_view utf8Path,
                                      bool allowPosixAbsolute,
                                      bool requireFileNotDir,
                                      std::string* errorOut = nullptr) {
    if (utf8Path.empty() || utf8Path.size() > 2048u) {
        if (errorOut) *errorOut = "路径为空或超出长度限制";
        return false;
    }
    if (hasPathControlChar(utf8Path)) {
        if (errorOut) *errorOut = "路径包含非法控制字符";
        return false;
    }
    if (utf8Path.front() == ' ' || utf8Path.back() == ' ' || utf8Path.back() == '.') {
        if (errorOut) *errorOut = "路径包含非法首尾空白或点号";
        return false;
    }
    if (isUncOrDevicePrefix(utf8Path)) {
        if (errorOut) *errorOut = "禁止使用 UNC 网络路径、设备路径或 NT 命名空间路径";
        return false;
    }

    size_t scanStart = 0;
    const bool winDrive = isWindowsDrivePrefix(utf8Path);
    if (winDrive) {
        scanStart = 3;
    } else if (allowPosixAbsolute && utf8Path.front() == '/') {
        if (utf8Path.find('\\') != std::string_view::npos) {
            if (errorOut) *errorOut = "POSIX 绝对路径包含非法反斜杠";
            return false;
        }
        scanStart = 1;
    } else {
        if (errorOut) *errorOut = "路径必须为合法本地绝对路径（拒绝相对路径与盘符相对路径）";
        return false;
    }

    // 盘符之后（或 POSIX 路径全程）严禁出现 ':'（阻断 NTFS ADS）及非法 Windows 路径字符
    for (size_t i = scanStart; i < utf8Path.size(); ++i) {
        const char ch = utf8Path[i];
        if (ch == ':' || ch == '<' || ch == '>' || ch == '"' || ch == '|' || ch == '?' || ch == '*') {
            if (errorOut) *errorOut = "路径包含 NTFS 备用数据流冒号或非法字符";
            return false;
        }
    }

    if (requireFileNotDir && isPathSepChar(utf8Path.back())) {
        if (errorOut) *errorOut = "路径必须指向具体文件而非目录";
        return false;
    }

    size_t pos = scanStart;
    while (pos < utf8Path.size()) {
        while (pos < utf8Path.size() && isPathSepChar(utf8Path[pos])) ++pos;
        if (pos >= utf8Path.size()) break;
        size_t next = pos;
        while (next < utf8Path.size() && !isPathSepChar(utf8Path[next])) ++next;
        const std::string_view seg = utf8Path.substr(pos, next - pos);
        if (seg == "." || seg == "..") {
            if (errorOut) *errorOut = "路径禁止包含相对目录穿越段";
            return false;
        }
        if (winDrive && (seg.back() == ' ' || seg.back() == '.')) {
            if (errorOut) *errorOut = "路径段包含非法尾随空白或点号";
            return false;
        }
        pos = next;
    }
    return true;
}

inline std::string pathToUtf8String(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

inline std::string normalizePathForComparison(std::string_view utf8Path, bool caseInsensitive) {
    std::string out;
    out.reserve(utf8Path.size());
    bool prevSep = false;
    for (unsigned char ch : utf8Path) {
        char c = (ch == '\\') ? '/' : static_cast<char>(ch);
        if (c == '/') {
            if (prevSep) continue;
            prevSep = true;
        } else {
            prevSep = false;
        }
        if (caseInsensitive) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        out.push_back(c);
    }
    while (out.size() > 1 && out.back() == '/') {
        // 保留 Windows 盘符根 "c:/"
        if (out.size() == 3 && out[1] == ':') break;
        out.pop_back();
    }
    return out;
}

inline std::string sha256HexBytes(std::span<const uint8_t> data) {
    static constexpr std::array<uint32_t, 64> kK = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    auto rotr = [](uint32_t x, unsigned n) noexcept -> uint32_t {
        return (x >> n) | (x << (32u - n));
    };

    std::array<uint32_t, 8> h = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    auto processBlock = [&](const uint8_t block[64]) noexcept {
        uint32_t w[64]{};
        for (size_t i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4 + 0]) << 24u) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16u) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8u) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
        }
        for (size_t i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (size_t i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + S1 + ch + kK[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };

    const size_t total = data.size();
    size_t offset = 0;
    while (offset + 64u <= total) {
        processBlock(data.data() + offset);
        offset += 64u;
    }

    uint8_t tail[128]{};
    const size_t rem = total - offset;
    if (rem > 0) {
        std::memcpy(tail, data.data() + offset, rem);
    }
    tail[rem] = 0x80u;
    const size_t padBlocks = (rem + 1u + 8u <= 64u) ? 1u : 2u;
    const uint64_t totalBits = static_cast<uint64_t>(total) * 8ULL;
    const size_t lenOffset = padBlocks * 64u - 8u;
    for (size_t i = 0; i < 8; ++i) {
        tail[lenOffset + i] = static_cast<uint8_t>((totalBits >> (56u - i * 8u)) & 0xFFu);
    }
    processBlock(tail);
    if (padBlocks == 2u) {
        processBlock(tail + 64u);
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (uint32_t word : h) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            out.push_back(kHex[(word >> static_cast<unsigned>(shift)) & 0x0Fu]);
        }
    }
    return out;
}

} // namespace detail

/// 严格校验模块 DLL 路径词法安全性：
/// - 严格拒绝 UNC 路径（\\...、//...、\/...、/\...、\\?\UNC\...）；
/// - 严格拒绝设备路径与 NT 命名空间（\\?\、\\.\、\??\）；
/// - 严格拒绝 NTFS 备用数据流（ADS `:`）、盘符相对路径、`.`/`..` 穿越与控制字符；
/// - 强制要求非空文件名主体与 `.dll` 扩展名（忽略大小写）。
inline bool isSafeModulePathString(std::string_view utf8Path,
                                   bool allowPosixAbsolute =
#ifdef _WIN32
                                       false,
#else
                                       true,
#endif
                                   std::string* errorOut = nullptr) {
    if (!detail::isSafeLocalFilePathString(utf8Path, allowPosixAbsolute, true, errorOut)) {
        return false;
    }
    const size_t lastSep = utf8Path.find_last_of("\\/");
    const std::string_view fileName = (lastSep == std::string_view::npos) ? utf8Path : utf8Path.substr(lastSep + 1);
    const size_t dot = fileName.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        if (errorOut) *errorOut = "模块文件必须为有效的 .dll 文件";
        return false;
    }
    if (detail::asciiLowerStr(fileName.substr(dot)) != ".dll") {
        if (errorOut) *errorOut = "模块文件扩展名必须为 .dll";
        return false;
    }
    return true;
}

inline bool isSafeModulePath(const std::filesystem::path& p) {
    if (p.empty()) return false;
    return isSafeModulePathString(detail::pathToUtf8String(p));
}

struct PeValidationResult {
    bool valid = false;
    bool is64Bit = false;
    std::string errorZh;
};

struct PeStaticInspectResult {
    bool valid = false;
    bool is64Bit = false;
    std::vector<std::string> exports;
    std::string sha256Hex;
    std::string errorZh;
};

struct ModuleTrustPolicy {
    bool requireTrustedModule = true;
    bool allowAuthenticode = true;
    std::vector<std::string> allowedSha256Hex;
};

inline bool isValidSha256HexString(std::string_view sv) noexcept {
    if (sv.size() != 64u) return false;
    for (unsigned char ch : sv) {
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
        if (!ok) return false;
    }
    return true;
}

inline std::string normalizeSha256HexString(std::string_view sv) {
    if (!isValidSha256HexString(sv)) return {};
    return detail::asciiLowerStr(sv);
}

inline bool isSha256InWhitelist(std::string_view actualSha256Hex,
                                const std::vector<std::string>& whitelist) noexcept {
    if (!isValidSha256HexString(actualSha256Hex)) return false;
    const std::string normActual = detail::asciiLowerStr(actualSha256Hex);
    for (const auto& entry : whitelist) {
        if (entry.size() != 64u) continue;
        unsigned char diff = 0;
        for (size_t i = 0; i < 64u; ++i) {
            const unsigned char a = static_cast<unsigned char>(normActual[i]);
            const unsigned char b = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(entry[i])));
            diff |= static_cast<unsigned char>(a ^ b);
        }
        if (diff == 0) return true;
    }
    return false;
}

inline bool evaluateModuleTrust(bool authenticodeValid,
                                std::string_view fileSha256Hex,
                                const ModuleTrustPolicy& policy,
                                std::string& errorZh) {
    errorZh.clear();
    if (!policy.requireTrustedModule) return true;
    if (policy.allowAuthenticode && authenticodeValid) return true;
    if (isSha256InWhitelist(fileSha256Hex, policy.allowedSha256Hex)) return true;
    errorZh = "模块 DLL 未通过 Authenticode 签名或白名单 SHA-256 校验，已拒绝加载";
    return false;
}

/// 从 Assets/RuntimeFiles.json 中提取全部 .dll 文件的 64 位 SHA-256 白名单哈希。
inline std::vector<std::string> parseRuntimeFilesModuleHashes(std::string_view jsonText) {
    std::vector<std::string> hashes;
    const size_t filesPos = jsonText.find("\"files\"");
    if (filesPos == std::string_view::npos) return hashes;
    const size_t braceStart = jsonText.find('{', filesPos);
    if (braceStart == std::string_view::npos) return hashes;
    const size_t braceEnd = jsonText.find('}', braceStart);
    if (braceEnd == std::string_view::npos) return hashes;

    std::string_view body = jsonText.substr(braceStart + 1, braceEnd - braceStart - 1);
    size_t pos = 0;
    while (pos < body.size()) {
        const size_t kStart = body.find('"', pos);
        if (kStart == std::string_view::npos) break;
        const size_t kEnd = body.find('"', kStart + 1);
        if (kEnd == std::string_view::npos) break;
        const std::string_view key = body.substr(kStart + 1, kEnd - kStart - 1);
        const size_t colon = body.find(':', kEnd + 1);
        if (colon == std::string_view::npos) break;
        const size_t vStart = body.find('"', colon + 1);
        if (vStart == std::string_view::npos) break;
        const size_t vEnd = body.find('"', vStart + 1);
        if (vEnd == std::string_view::npos) break;
        const std::string_view val = body.substr(vStart + 1, vEnd - vStart - 1);
        pos = vEnd + 1;

        const std::string keyLower = detail::asciiLowerStr(key);
        if (keyLower.ends_with(".dll")) {
            const std::string norm = normalizeSha256HexString(val);
            if (!norm.empty()) hashes.push_back(norm);
        }
    }
    return hashes;
}

inline void appendAllowlistTokens(std::string_view text, std::vector<std::string>& out) {
    size_t pos = 0;
    while (pos < text.size()) {
        size_t lineEnd = text.find('\n', pos);
        std::string_view line = (lineEnd == std::string_view::npos) ? text.substr(pos) : text.substr(pos, lineEnd - pos);
        pos = (lineEnd == std::string_view::npos) ? text.size() : lineEnd + 1;
        const size_t comment = line.find('#');
        if (comment != std::string_view::npos) line = line.substr(0, comment);
        size_t tokStart = 0;
        while (tokStart < line.size()) {
            while (tokStart < line.size() &&
                   (line[tokStart] == ' ' || line[tokStart] == '\t' || line[tokStart] == '\r' ||
                    line[tokStart] == ',' || line[tokStart] == ';')) {
                ++tokStart;
            }
            if (tokStart >= line.size()) break;
            size_t tokEnd = tokStart;
            while (tokEnd < line.size() &&
                   line[tokEnd] != ' ' && line[tokEnd] != '\t' && line[tokEnd] != '\r' &&
                   line[tokEnd] != ',' && line[tokEnd] != ';') {
                ++tokEnd;
            }
            const std::string norm = normalizeSha256HexString(line.substr(tokStart, tokEnd - tokStart));
            if (!norm.empty()) out.push_back(norm);
            tokStart = tokEnd;
        }
    }
}

inline std::vector<std::string> loadModuleSha256Whitelist(const std::filesystem::path& appDir,
                                                          const std::filesystem::path& dataDir,
                                                          std::string_view envAllowlist = {}) {
    std::vector<std::string> out;
    auto readSmallRegularFile = [](const std::filesystem::path& p, size_t maxBytes) -> std::string {
        if (p.empty()) return {};
        std::error_code ec;
        const auto st = std::filesystem::symlink_status(p, ec);
        if (ec || !std::filesystem::exists(st) || std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st)) {
            return {};
        }
        const auto sz = std::filesystem::file_size(p, ec);
        if (ec || sz == 0 || sz > maxBytes) return {};
        std::ifstream in(p, std::ios::binary);
        if (!in) return {};
        std::string content(static_cast<size_t>(sz), '\0');
        in.read(content.data(), static_cast<std::streamsize>(content.size()));
        if (!in || static_cast<size_t>(in.gcount()) != content.size()) return {};
        return content;
    };

    if (!appDir.empty()) {
        const auto invText = readSmallRegularFile(appDir / "Assets" / "RuntimeFiles.json", 2u * 1024u * 1024u);
        if (!invText.empty()) {
            auto fromInv = parseRuntimeFilesModuleHashes(invText);
            out.insert(out.end(), fromInv.begin(), fromInv.end());
        }
    }
    if (!dataDir.empty()) {
        const auto allowText = readSmallRegularFile(dataDir / "module-allowlist.txt", 256u * 1024u);
        if (!allowText.empty()) {
            appendAllowlistTokens(allowText, out);
        }
    }
    if (!envAllowlist.empty()) {
        appendAllowlistTokens(envAllowlist, out);
    }
    return out;
}

inline uint16_t readLe16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8u);
}

inline uint32_t readLe32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

inline PeValidationResult validatePeDllBytes(const std::vector<uint8_t>& bytes) {
    PeValidationResult res{};
    if (bytes.size() < 64u) {
        res.errorZh = "文件不是有效的 PE DLL（长度不足）";
        return res;
    }
    if (bytes[0] != 'M' || bytes[1] != 'Z') {
        res.errorZh = "文件不是有效的 PE DLL（缺少 MZ 签名）";
        return res;
    }
    const uint32_t peOffset = readLe32(bytes.data() + 0x3Cu);
    if (peOffset < 0x40u || static_cast<std::size_t>(peOffset) + 26u > bytes.size()) {
        res.errorZh = "文件不是有效的 PE DLL（PE 头偏移越界）";
        return res;
    }
    if (bytes[peOffset + 0] != 'P' || bytes[peOffset + 1] != 'E' ||
        bytes[peOffset + 2] != 0 || bytes[peOffset + 3] != 0) {
        res.errorZh = "文件不是有效的 PE DLL（缺少 PE 签名）";
        return res;
    }
    const uint16_t machine = readLe16(bytes.data() + peOffset + 4u);
    const uint16_t optSize = readLe16(bytes.data() + peOffset + 20u);
    const uint16_t characteristics = readLe16(bytes.data() + peOffset + 22u);
    constexpr uint16_t kImageFileDll = 0x2000u;
    if ((characteristics & kImageFileDll) == 0u) {
        res.errorZh = "目标 PE 文件不是动态链接库（缺少 DLL 标志）";
        return res;
    }
    if (optSize < 2u || static_cast<std::size_t>(peOffset) + 24u + optSize > bytes.size()) {
        res.errorZh = "PE 可选头不完整";
        return res;
    }
    const uint16_t optMagic = readLe16(bytes.data() + peOffset + 24u);
    if (optMagic != 0x20Bu && optMagic != 0x10Bu) {
        res.errorZh = "不支持的 PE 可选头格式";
        return res;
    }
    res.is64Bit = (machine == 0x8664u || machine == 0xAA64u || optMagic == 0x20Bu);
    res.valid = true;
    return res;
}

inline bool processIs64Bit() noexcept {
#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__)
    return true;
#else
    return false;
#endif
}

inline std::vector<std::string_view> requiredExportsForModule(std::string_view expectedId) {
    if (expectedId == "desktop") {
        return {"dotisle_desktop_abi", "dotisle_desktop_run"};
    }
    if (expectedId == "core") {
        return {"dotisle_module_abi", "dotisle_module_kind", "dotisle_service_call", "dotisle_service_free"};
    }
    return {"dotisle_module_abi", "dotisle_service_call", "dotisle_service_free"};
}

/// 纯 C++23 静态 PE 导出表解析（零 LoadLibrary / 零 DllMain 执行）。
inline PeStaticInspectResult inspectPeExportsFromBytes(const std::vector<uint8_t>& bytes,
                                                       std::string_view expectedId = {}) {
    PeStaticInspectResult out{};
    const auto pe = validatePeDllBytes(bytes);
    out.is64Bit = pe.is64Bit;
    if (!pe.valid) {
        out.errorZh = pe.errorZh;
        return out;
    }

    const size_t peOff = static_cast<size_t>(readLe32(bytes.data() + 0x3Cu));
    const uint16_t numSections = readLe16(bytes.data() + peOff + 6u);
    const uint16_t optSize = readLe16(bytes.data() + peOff + 20u);
    const size_t optOff = peOff + 24u;
    const uint16_t optMagic = readLe16(bytes.data() + optOff);
    const size_t dataDirOffset = (optMagic == 0x20Bu) ? 112u : 96u;
    const size_t numRvaOffset = (optMagic == 0x20Bu) ? 108u : 92u;
    if (optSize < dataDirOffset + 8u || optOff + optSize > bytes.size()) {
        out.errorZh = "PE 可选头缺少导出数据目录";
        return out;
    }
    const uint32_t numRva = readLe32(bytes.data() + optOff + numRvaOffset);
    if (numRva == 0u) {
        out.errorZh = "PE 文件未声明导出目录";
        return out;
    }
    const uint32_t exportRva = readLe32(bytes.data() + optOff + dataDirOffset);
    const uint32_t exportSize = readLe32(bytes.data() + optOff + dataDirOffset + 4u);
    if (exportRva == 0u || exportSize < 40u) {
        out.errorZh = "PE 文件缺少有效导出表";
        return out;
    }

    const size_t secTableOff = optOff + optSize;
    if (numSections == 0u || numSections > 96u ||
        secTableOff + static_cast<size_t>(numSections) * 40u > bytes.size()) {
        out.errorZh = "PE 节表不完整或越界";
        return out;
    }

    auto rvaToFileOffset = [&](uint32_t rva, size_t& fileOff) -> bool {
        for (uint16_t i = 0; i < numSections; ++i) {
            const size_t sOff = secTableOff + static_cast<size_t>(i) * 40u;
            const uint32_t virtSize = readLe32(bytes.data() + sOff + 8u);
            const uint32_t virtAddr = readLe32(bytes.data() + sOff + 12u);
            const uint32_t rawSize = readLe32(bytes.data() + sOff + 16u);
            const uint32_t rawPtr = readLe32(bytes.data() + sOff + 20u);
            const uint32_t span = std::max(virtSize, rawSize);
            if (rva >= virtAddr && rva < virtAddr + span) {
                const uint32_t delta = rva - virtAddr;
                if (delta >= rawSize) return false;
                const size_t candidate = static_cast<size_t>(rawPtr) + delta;
                if (candidate >= bytes.size()) return false;
                fileOff = candidate;
                return true;
            }
        }
        return false;
    };

    size_t exportOff = 0;
    if (!rvaToFileOffset(exportRva, exportOff) || exportOff + 40u > bytes.size()) {
        out.errorZh = "PE 导出目录 RVA 映射失败";
        return out;
    }

    const uint32_t numberOfNames = readLe32(bytes.data() + exportOff + 24u);
    const uint32_t addressOfNamesRva = readLe32(bytes.data() + exportOff + 32u);
    if (numberOfNames == 0u || numberOfNames > 4096u) {
        out.errorZh = "PE 导出符号数量无效";
        return out;
    }
    size_t namesOff = 0;
    if (!rvaToFileOffset(addressOfNamesRva, namesOff) ||
        namesOff + static_cast<size_t>(numberOfNames) * 4u > bytes.size()) {
        out.errorZh = "PE 导出名称表越界";
        return out;
    }

    out.exports.reserve(numberOfNames);
    for (uint32_t i = 0; i < numberOfNames; ++i) {
        const uint32_t nameRva = readLe32(bytes.data() + namesOff + static_cast<size_t>(i) * 4u);
        size_t strOff = 0;
        if (!rvaToFileOffset(nameRva, strOff)) continue;
        size_t endOff = strOff;
        const size_t maxEnd = std::min(bytes.size(), strOff + 256u);
        while (endOff < maxEnd && bytes[endOff] != 0u) ++endOff;
        if (endOff > strOff && endOff < bytes.size() && bytes[endOff] == 0u) {
            out.exports.emplace_back(reinterpret_cast<const char*>(bytes.data() + strOff), endOff - strOff);
        }
    }

    if (!expectedId.empty()) {
        const auto required = requiredExportsForModule(expectedId);
        for (const auto req : required) {
            if (std::find(out.exports.begin(), out.exports.end(), req) == out.exports.end()) {
                out.errorZh = std::string("静态 PE 校验失败：模块缺少必需导出符号 ") + std::string(req);
                return out;
            }
        }
    }

    out.sha256Hex = detail::sha256HexBytes(bytes);
    out.valid = true;
    return out;
}

inline PeStaticInspectResult inspectPeModuleStatic(const std::filesystem::path& filePath,
                                                   std::string_view expectedId = {}) {
    PeStaticInspectResult out{};
    std::string pathErr;
    if (!isSafeModulePathString(detail::pathToUtf8String(filePath),
#ifdef _WIN32
                                false,
#else
                                true,
#endif
                                &pathErr)) {
        out.errorZh = pathErr.empty() ? "模块文件路径无效（仅支持安全的 .dll 文件路径）" : pathErr;
        return out;
    }
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(filePath, ec);
    if (ec || !std::filesystem::exists(st) || std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st)) {
        out.errorZh = "找不到指定的模块 DLL 文件或目标为符号链接";
        return out;
    }
    const auto sz = std::filesystem::file_size(filePath, ec);
    if (ec || sz < 64u || sz > kMaxModuleDllBytes) {
        out.errorZh = "模块 DLL 文件大小超出合法范围";
        return out;
    }
    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        out.errorZh = "无法读取模块 DLL 文件";
        return out;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in || static_cast<size_t>(in.gcount()) != bytes.size()) {
        out.errorZh = "读取模块 DLL 内容失败";
        return out;
    }
    return inspectPeExportsFromBytes(bytes, expectedId);
}

inline PeValidationResult validatePeDllFile(const std::filesystem::path& filePath) {
    PeValidationResult res{};
    std::string pathErr;
    if (!isSafeModulePathString(detail::pathToUtf8String(filePath),
#ifdef _WIN32
                                false,
#else
                                true,
#endif
                                &pathErr)) {
        res.errorZh = pathErr.empty() ? "模块文件路径无效（仅支持安全的 .dll 文件路径）" : pathErr;
        return res;
    }
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(filePath, ec);
    if (ec || !std::filesystem::exists(st) || std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st)) {
        res.errorZh = "找不到指定的模块 DLL 文件或目标为符号链接";
        return res;
    }
    const auto sz = std::filesystem::file_size(filePath, ec);
    if (ec || sz < 64u || sz > kMaxModuleDllBytes) {
        res.errorZh = "模块 DLL 文件大小超出合法范围";
        return res;
    }
    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        res.errorZh = "无法读取模块 DLL 文件";
        return res;
    }
    const std::size_t headerBytes = static_cast<std::size_t>(std::min<std::uintmax_t>(sz, 4096u));
    std::vector<uint8_t> buf(headerBytes);
    if (!in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(headerBytes))) {
        res.errorZh = "读取模块 DLL 头部失败";
        return res;
    }
    return validatePeDllBytes(buf);
}

struct ModuleItemStatus {
    std::string id;
    std::string fileName;
    std::string version;
    bool present = false;
    bool standaloneDll = false;
    bool staged = false;
    bool rollbackAvailable = false;
};

struct ModuleManagementState {
    std::string phase = "idle"; // idle | staged | applying | failed
    std::string message = "模块状态已就绪";
    std::string stagedId;
    std::string stagedPath;
    bool stagedIsRollback = false;
    std::vector<ModuleItemStatus> items;
};

struct CommandOutcome {
    bool success = false;
    std::string messageZh;
    bool shouldExitForApply = false;
};

class ModuleManager {
public:
    ModuleManager() {
        refresh({}, {});
    }

    void refresh(const std::filesystem::path& appDir, const std::filesystem::path& dataDir) {
        state_.items.clear();
        state_.items.reserve(kModuleCatalog.size());
        std::size_t dllCount = 0;
        for (const auto& desc : kModuleCatalog) {
            ModuleItemStatus item{};
            item.id = std::string(desc.id);
            item.fileName = std::string(desc.fileName);
            item.standaloneDll = desc.standaloneDll;

            std::error_code ec;
            const bool fileExists = !appDir.empty() &&
                                    std::filesystem::is_regular_file(appDir / desc.fileName, ec);
            item.present = fileExists || !desc.standaloneDll;
            if (fileExists) ++dllCount;
            item.version = item.present ? std::string(kBuiltinModuleVersion) : std::string{};
            item.staged = (state_.phase == "staged" && state_.stagedId == item.id);
            if (!dataDir.empty()) {
                const auto bak = backupPath(dataDir, item.id);
                item.rollbackAvailable = std::filesystem::is_regular_file(bak, ec);
            }
            state_.items.push_back(std::move(item));
        }
        if (state_.phase != "staged") {
            state_.phase = "idle";
            state_.message = dllCount > 0
                                 ? "已加载本地原生模块，可校验并暂存替换"
                                 : "模块目录已刷新（内置核心模块就绪）";
        }
    }

    CommandOutcome stage(const std::filesystem::path& appDir,
                         const std::filesystem::path& dataDir,
                         std::string_view id,
                         const std::filesystem::path& sourcePath) {
        if (!isKnownModuleId(id)) {
            state_.phase = "failed";
            state_.message = "未知模块标识";
            return {false, state_.message, false};
        }
        const auto pe = validatePeDllFile(sourcePath);
        if (!pe.valid) {
            state_.phase = "failed";
            state_.stagedId.clear();
            state_.stagedPath.clear();
            state_.stagedIsRollback = false;
            state_.message = pe.errorZh;
            refreshItemsFlags(appDir, dataDir);
            return {false, pe.errorZh, false};
        }
        if (pe.is64Bit != processIs64Bit()) {
            state_.phase = "failed";
            state_.stagedId.clear();
            state_.stagedPath.clear();
            state_.stagedIsRollback = false;
            state_.message = "模块 DLL 架构与当前进程不匹配";
            refreshItemsFlags(appDir, dataDir);
            return {false, state_.message, false};
        }

        std::filesystem::path finalStagePath = sourcePath;
        if (!dataDir.empty()) {
            std::error_code ec;
            const auto stageDir = dataDir / "Cache" / "ModuleStage" / std::string(id);
            std::filesystem::create_directories(stageDir, ec);
            if (ec) {
                state_.phase = "failed";
                state_.message = "无法创建模块暂存目录";
                return {false, state_.message, false};
            }
            const auto dst = stageDir / "staged.dll";
            std::filesystem::copy_file(sourcePath, dst,
                                       std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) {
                state_.phase = "failed";
                state_.message = "复制暂存模块文件失败";
                return {false, state_.message, false};
            }
            finalStagePath = dst;
        }

        state_.phase = "staged";
        state_.stagedId = std::string(id);
        state_.stagedPath = finalStagePath.string();
        state_.stagedIsRollback = false;
        state_.message = "已校验并暂存模块 " + state_.stagedId + "，等待安装并重启";
        refresh(appDir, dataDir);
        return {true, state_.message, false};
    }

    CommandOutcome cancel(const std::filesystem::path& appDir,
                          const std::filesystem::path& dataDir) {
        if (!dataDir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dataDir / "Cache" / "ModuleStage", ec);
        }
        state_.phase = "idle";
        state_.stagedId.clear();
        state_.stagedPath.clear();
        state_.stagedIsRollback = false;
        state_.message = "已取消暂存的模块更新";
        refreshItemsFlags(appDir, dataDir);
        return {true, state_.message, false};
    }

    CommandOutcome rollback(const std::filesystem::path& appDir,
                            const std::filesystem::path& dataDir,
                            std::string_view id) {
        if (!isKnownModuleId(id)) {
            state_.phase = "failed";
            state_.message = "未知模块标识";
            return {false, state_.message, false};
        }
        if (dataDir.empty()) {
            state_.phase = "failed";
            state_.message = "未启用持久化数据目录，无可用模块回滚备份";
            return {false, state_.message, false};
        }
        const auto bak = backupPath(dataDir, id);
        const auto pe = validatePeDllFile(bak);
        if (!pe.valid) {
            state_.phase = "failed";
            state_.message = "未找到该模块的有效上一版本备份";
            refreshItemsFlags(appDir, dataDir);
            return {false, state_.message, false};
        }
        auto staged = stage(appDir, dataDir, id, bak);
        if (staged.success) {
            state_.stagedIsRollback = true;
            state_.message = "已暂存模块 " + state_.stagedId + " 的上一版本备份，等待安装并重启";
            staged.messageZh = state_.message;
        }
        return staged;
    }

    CommandOutcome apply(const std::filesystem::path& appDir,
                         const std::filesystem::path& dataDir,
                         bool isTestPipe) {
        if (state_.phase != "staged" || state_.stagedId.empty() || state_.stagedPath.empty()) {
            return {false, "当前没有已暂存的模块更新", false};
        }
        const auto stagedPath = std::filesystem::path(state_.stagedPath);
        const auto pe = validatePeDllFile(stagedPath);
        if (!pe.valid) {
            state_.phase = "failed";
            state_.message = "暂存模块校验失败：" + pe.errorZh;
            return {false, state_.message, false};
        }
        if (pe.is64Bit != processIs64Bit()) {
            state_.phase = "failed";
            state_.message = "暂存模块架构与当前进程不匹配";
            return {false, state_.message, false};
        }
        const auto* desc = findModule(state_.stagedId);
        if (!desc) {
            state_.phase = "failed";
            state_.message = "未知模块标识";
            return {false, state_.message, false};
        }
        if (dataDir.empty()) {
            state_.phase = "failed";
            state_.message = "未启用持久化数据目录，无法安装模块";
            return {false, state_.message, false};
        }
        std::error_code ec;
        if (!appDir.empty()) {
            const auto liveDll = appDir / desc->fileName;
            if (std::filesystem::is_regular_file(liveDll, ec)) {
                const auto bak = backupPath(dataDir, desc->id);
                std::filesystem::create_directories(bak.parent_path(), ec);
                if (ec) {
                    state_.phase = "failed";
                    state_.message = "无法创建模块备份目录";
                    return {false, state_.message, false};
                }
                ec.clear();
                std::filesystem::copy_file(liveDll, bak,
                                           std::filesystem::copy_options::overwrite_existing, ec);
                if (ec) {
                    state_.phase = "failed";
                    state_.message = "备份当前模块 DLL 失败";
                    return {false, state_.message, false};
                }
            }
        }
        if (!writePendingApply(dataDir, appDir, desc->id, desc->fileName, stagedPath, state_.stagedIsRollback)) {
            state_.phase = "failed";
            state_.message = "无法写入模块安装事务文件";
            return {false, state_.message, false};
        }
        writeJournal(dataDir, "applying", state_.stagedId, "正在准备重启并安装模块");
        state_.phase = "applying";
        state_.message = "正在准备重启并安装模块 " + state_.stagedId;
        (void)isTestPipe;
        return {true, state_.message, true};
    }

    bool completeStartup(const std::filesystem::path& appDir,
                         const std::filesystem::path& dataDir,
                         bool modulesReady,
                         std::string_view errorZh) {
        if (dataDir.empty()) return modulesReady;
        const auto pending = pendingApplyPath(dataDir);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(pending, ec)) {
            return modulesReady;
        }
        const auto parsed = readPendingApply(dataDir);
        if (modulesReady) {
            writeJournal(dataDir, parsed.rollbackFailed ? "failed" : "completed",
                         parsed.id, parsed.rollbackFailed ? "启动失败已自动回滚到上一版本模块" : "模块安装完成");
            std::filesystem::remove(pending, ec);
            std::filesystem::remove_all(dataDir / "Cache" / "ModuleStage", ec);
            state_.phase = "idle";
            state_.stagedId.clear();
            state_.stagedPath.clear();
            state_.stagedIsRollback = false;
            state_.message = parsed.rollbackFailed ? "模块启动失败，已恢复上一版本" : "模块安装完成";
            refresh(appDir, dataDir);
            return true;
        }
        if (!parsed.id.empty() && !parsed.backup.empty() &&
            std::filesystem::is_regular_file(parsed.backup, ec) && !appDir.empty()) {
            const auto* desc = findModule(parsed.id);
            if (desc) {
                const auto liveDll = appDir / desc->fileName;
                ec.clear();
                std::filesystem::copy_file(parsed.backup, liveDll,
                                           std::filesystem::copy_options::overwrite_existing, ec);
            }
        }
        writePendingApply(dataDir, appDir, parsed.id, parsed.fileName, parsed.backup, true, true,
                          parsed.exe, parsed.args, parsed.cwd);
        writeJournal(dataDir, "rolling_back", parsed.id,
                     errorZh.empty() ? "新模块启动失败，正在回滚" : std::string(errorZh));
        return false;
    }

    void markFailed(std::string message) {
        state_.phase = "failed";
        state_.stagedId.clear();
        state_.stagedPath.clear();
        state_.stagedIsRollback = false;
        state_.message = std::move(message);
    }

    const ModuleManagementState& state() const noexcept { return state_; }

    static std::filesystem::path backupPath(const std::filesystem::path& dataDir,
                                            std::string_view id) {
        return dataDir / "Cache" / "ModuleBackups" / std::string(id) / "previous.dll";
    }

    static std::filesystem::path pendingApplyPath(const std::filesystem::path& dataDir) {
        return dataDir / "Cache" / "ModuleStage" / "pending-apply.txt";
    }

    struct PendingApply {
        std::string id;
        std::string fileName;
        std::string staged;
        std::string live;
        std::string backup;
        std::string exe;
        std::string args;
        std::string cwd;
        bool rollback = false;
        bool rollbackFailed = false;
    };

    static PendingApply readPendingApply(const std::filesystem::path& dataDir) {
        PendingApply out{};
        std::ifstream in(pendingApplyPath(dataDir), std::ios::binary);
        if (!in) return out;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const auto key = line.substr(0, eq);
            const auto value = line.substr(eq + 1);
            if (key == "id") out.id = value;
            else if (key == "fileName") out.fileName = value;
            else if (key == "staged") out.staged = value;
            else if (key == "live") out.live = value;
            else if (key == "backup") out.backup = value;
            else if (key == "exe") out.exe = value;
            else if (key == "args") out.args = value;
            else if (key == "cwd") out.cwd = value;
            else if (key == "rollback") out.rollback = (value == "1");
            else if (key == "rollbackFailed") out.rollbackFailed = (value == "1");
        }
        return out;
    }

    static bool writePendingApply(const std::filesystem::path& dataDir,
                                  const std::filesystem::path& appDir,
                                  std::string_view id,
                                  std::string_view fileName,
                                  const std::filesystem::path& staged,
                                  bool rollback,
                                  bool rollbackFailed = false,
                                  std::string_view exe = {},
                                  std::string_view args = {},
                                  std::string_view cwd = {}) {
        std::error_code ec;
        const auto stageDir = dataDir / "Cache" / "ModuleStage";
        std::filesystem::create_directories(stageDir, ec);
        if (ec) return false;
        std::ofstream out(pendingApplyPath(dataDir), std::ios::binary | std::ios::trunc);
        if (!out) return false;
        const auto live = appDir.empty() ? std::filesystem::path{} : (appDir / std::string(fileName));
        out << "id=" << id << "\n"
            << "fileName=" << fileName << "\n"
            << "staged=" << staged.string() << "\n"
            << "live=" << live.string() << "\n"
            << "backup=" << backupPath(dataDir, id).string() << "\n"
            << "exe=" << exe << "\n"
            << "args=" << args << "\n"
            << "cwd=" << cwd << "\n"
            << "rollback=" << (rollback ? "1" : "0") << "\n"
            << "rollbackFailed=" << (rollbackFailed ? "1" : "0") << "\n";
        return static_cast<bool>(out);
    }

    static bool applyPendingFiles(const std::filesystem::path& dataDir, std::string& errorZh) {
        const auto pending = readPendingApply(dataDir);
        if (pending.staged.empty() || pending.live.empty()) {
            errorZh = "模块安装事务缺少暂存或目标路径";
            return false;
        }
        std::error_code ec;
        const auto live = std::filesystem::path(pending.live);
        std::filesystem::create_directories(live.parent_path(), ec);
        for (int attempt = 0; attempt < 40; ++attempt) {
            ec.clear();
            std::filesystem::copy_file(pending.staged, live,
                                       std::filesystem::copy_options::overwrite_existing, ec);
            if (!ec) return true;
            SleepMs(50);
        }
        errorZh = "替换模块 DLL 失败";
        return false;
    }

private:
    void refreshItemsFlags(const std::filesystem::path& appDir,
                           const std::filesystem::path& dataDir) {
        if (state_.items.empty()) {
            refresh(appDir, dataDir);
            return;
        }
        std::error_code ec;
        for (auto& item : state_.items) {
            item.staged = (state_.phase == "staged" && state_.stagedId == item.id);
            if (!dataDir.empty()) {
                item.rollbackAvailable = std::filesystem::is_regular_file(backupPath(dataDir, item.id), ec);
            }
        }
    }

    static void SleepMs(unsigned ms) {
#ifdef _WIN32
        Sleep(ms);
#else
        (void)ms;
#endif
    }

public:
    static void writeJournal(const std::filesystem::path& dataDir,
                             std::string_view phase,
                             std::string_view id,
                             std::string_view message) {
        std::error_code ec;
        std::filesystem::create_directories(dataDir, ec);
        std::ofstream out(dataDir / "module-update-result.json", std::ios::binary | std::ios::trunc);
        if (!out) return;
        const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
        out << "{\"phase\":\"" << phase << "\",\"id\":\"" << id
            << "\",\"message\":\"" << message << "\",\"stamp\":" << stamp << "}\n";
    }

private:

    ModuleManagementState state_;
};

struct PendingApplyValidationResult {
    bool valid = false;
    std::string moduleId;
    std::string fileName;
    std::string errorZh;
};

/// 纯 C++23 `pending-apply.txt` 同源白名单校验（供 launcher.cpp::applyModuleUpdate 与跨平台单测共用）：
/// - 严格校验 staged/live/exe/cwd 不含 UNC、设备路径、NTFS ADS、控制字符与路径穿越；
/// - 强制要求 staged 位于 `<dataDir>/Cache/ModuleStage/<knownId>/staged.dll` 或 `<dataDir>/Cache/ModuleBackups/<knownId>/previous.dll`；
/// - 强制要求 live 直接位于 `<appDir>/<catalogFileName>` 且与模块白名单一致；
/// - 强制要求 exe 与当前 `LyricIsland.exe` 同源一致；
/// - 强制要求 cwd 为空或与 `appDir` 同源一致；
/// - 强制要求 args 无控制字符、长度受限且不包含 `--apply-module-update` 递归标志。
inline PendingApplyValidationResult validatePendingApplyManifest(
    const ModuleManager::PendingApply& pending,
    const std::filesystem::path& dataDir,
    const std::filesystem::path& appDir,
    const std::filesystem::path& currentExePath,
    bool allowPosixAbsolute =
#ifdef _WIN32
        false,
#else
        true,
#endif
    bool caseInsensitivePaths =
#ifdef _WIN32
        true
#else
        false
#endif
) {
    PendingApplyValidationResult res{};
    if (dataDir.empty() || appDir.empty() || currentExePath.empty()) {
        res.errorZh = "模块应用上下文目录无效";
        return res;
    }
    if (pending.staged.empty() || pending.live.empty() || pending.exe.empty()) {
        res.errorZh = "模块安装清单缺少必要字段";
        return res;
    }

    std::string pathErr;
    if (!isSafeModulePathString(pending.staged, allowPosixAbsolute, &pathErr)) {
        res.errorZh = "staged 路径未通过安全校验：" + pathErr;
        return res;
    }
    if (!isSafeModulePathString(pending.live, allowPosixAbsolute, &pathErr)) {
        res.errorZh = "live 路径未通过安全校验：" + pathErr;
        return res;
    }
    if (!detail::isSafeLocalFilePathString(pending.exe, allowPosixAbsolute, true, &pathErr)) {
        res.errorZh = "exe 路径未通过安全校验：" + pathErr;
        return res;
    }
    if (!pending.cwd.empty() && !detail::isSafeLocalFilePathString(pending.cwd, allowPosixAbsolute, false, &pathErr)) {
        res.errorZh = "cwd 路径未通过安全校验：" + pathErr;
        return res;
    }

    // 校验 args：禁止控制字符、过长参数与递归调用 --apply-module-update
    if (pending.args.size() > 2048u || detail::hasPathControlChar(pending.args)) {
        res.errorZh = "args 参数包含非法控制字符或超出长度限制";
        return res;
    }
    const std::string argsLower = detail::asciiLowerStr(pending.args);
    if (argsLower.find("--apply-module-update") != std::string::npos) {
        res.errorZh = "args 参数禁止包含递归 --apply-module-update 标志";
        return res;
    }

    // 1. 校验 exe 必须严格等于当前运行中的 LyricIsland.exe 同源路径
    const std::string normExe = detail::normalizePathForComparison(pending.exe, caseInsensitivePaths);
    const std::string normCurrentExe = detail::normalizePathForComparison(
        detail::pathToUtf8String(currentExePath), caseInsensitivePaths);
    if (normExe.empty() || normExe != normCurrentExe) {
        res.errorZh = "exe 路径与当前主程序不同源，已拒绝执行";
        return res;
    }

    // 2. 校验 cwd 必须为空或与 appDir 同源
    const std::string normAppDir = detail::normalizePathForComparison(
        detail::pathToUtf8String(appDir), caseInsensitivePaths);
    if (!pending.cwd.empty()) {
        const std::string normCwd = detail::normalizePathForComparison(pending.cwd, caseInsensitivePaths);
        if (normCwd != normAppDir) {
            res.errorZh = "cwd 工作目录与程序安装目录不同源，已拒绝执行";
            return res;
        }
    }

    // 3. 校验 live 必须直接位于 appDir 下且为 kModuleCatalog 白名单中的合法模块 DLL
    const std::string normLive = detail::normalizePathForComparison(pending.live, caseInsensitivePaths);
    const ModuleDescriptor* matchedDesc = nullptr;
    for (const auto& desc : kModuleCatalog) {
        const std::string expectedLive = detail::normalizePathForComparison(
            detail::pathToUtf8String(appDir / desc.fileName), caseInsensitivePaths);
        if (normLive == expectedLive) {
            matchedDesc = &desc;
            break;
        }
    }
    if (!matchedDesc) {
        res.errorZh = "live 目标路径不在受信任的模块目录与白名单中，已拒绝覆盖";
        return res;
    }
    if (!pending.id.empty() && pending.id != matchedDesc->id) {
        res.errorZh = "模块清单 id 与 live 目标文件不匹配";
        return res;
    }
    if (!pending.fileName.empty() &&
        detail::asciiLowerStr(pending.fileName) != detail::asciiLowerStr(matchedDesc->fileName)) {
        res.errorZh = "模块清单 fileName 与 live 目标文件不匹配";
        return res;
    }

    // 4. 校验 staged 必须严格位于 dataDir/Cache/ModuleStage/<id>/staged.dll 或 dataDir/Cache/ModuleBackups/<id>/previous.dll
    const std::string normStaged = detail::normalizePathForComparison(pending.staged, caseInsensitivePaths);
    const std::string expectedStaged = detail::normalizePathForComparison(
        detail::pathToUtf8String(dataDir / "Cache" / "ModuleStage" / std::string(matchedDesc->id) / "staged.dll"),
        caseInsensitivePaths);
    const std::string expectedBackup = detail::normalizePathForComparison(
        detail::pathToUtf8String(ModuleManager::backupPath(dataDir, matchedDesc->id)),
        caseInsensitivePaths);
    if (normStaged != expectedStaged && normStaged != expectedBackup) {
        res.errorZh = "staged 源路径不在同源暂存/备份白名单目录中，已拒绝复制";
        return res;
    }

    res.valid = true;
    res.moduleId = std::string(matchedDesc->id);
    res.fileName = std::string(matchedDesc->fileName);
    return res;
}

} // namespace island::module_mgmt
